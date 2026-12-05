/* telegrambot_addon.cpp — bot.telegram: инлайн-поиск треков MusicBox в Telegram.
 *
 * Пользователь пишет в любом чате `@musicbox-server-bot <запрос>` — над строкой
 * ввода появляются результаты (inline query), тап по треку присылает аудио-плашку
 * с 10-секундным превью и кнопкой «Открыть на сервере».
 *
 * Как работает:
 *   getUpdates (long-poll 25 c) → update.inline_query → GET /api/v1/search
 *   MusicBox → answerInlineQuery с InlineQueryResultAudio:
 *     audio_url = <public_url>/api/v1/tracks/<id>/preview?token=<server_token>
 *     кнопка    = <public_url>/api/v1/tracks/<id>/stream?token=<server_token>
 *
 * Транспорт к api.telegram.org — собственный минимальный HTTP/1.1-клиент на
 * OpenSSL (TLS 1.2+, SNI, проверка сертификата default-путями, таймауты сокета
 * 60 c — long-poll 25 c укладывается с запасом). Свой клиент нужен потому, что
 * ABI ядра (ctx.httpGet) умеет только GET без заголовков, а Bot API требует
 * POST, а поиск по MusicBox — Bearer-токен.
 *
 * Поток поллинга стартует только при непустом token; без него аддон живёт в
 * лог-режиме («no token, idle») и в сеть не ходит. shutdown() выставляет флаг,
 * прерывает текущее соединение (shutdown(fd)) и join'ит поток — выход сервера
 * не ждёт 25-секундный long-poll.
 */
#include <nlohmann/json.hpp>

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

import mb.kit;

namespace {

using nlohmann::json;

/* Таймауты сокета: 60 c достаточно и для long-poll (25 c), и для больших ответов. */
constexpr int kIoTimeoutSeconds = 60;
/* Неблокирующий connect: опрос раз в 200 мс, суммарно не дольше 10 c — чтобы
   shutdown() не ждал TCP-таймаут. */
constexpr int kConnectTimeoutMs = 10000;
constexpr int kConnectPollMs = 200;
/* getUpdates: сервер держит запрос до 25 c (меньше таймаута сокета). */
constexpr int kLongPollSeconds = 25;
/* Пауза между неудачными попытками поллинга (сеть/Telegram недоступны). */
constexpr int kRetryDelayMs = 3000;
/* Защита от бесконечного ответа (8 МиБ — с запасом для JSON Bot API). */
constexpr std::size_t kMaxResponseBytes = 8 * 1024 * 1024;
/* Сколько треков отдаём в инлайн-выдачу (контракт /search?limit=). */
constexpr int kSearchLimit = 10;

std::string trimTrailingSlashes(std::string value) {
    while (!value.empty() && value.back() == '/') value.pop_back();
    return value;
}

std::string urlEncode(const std::string& value) {
    std::string out;
    out.reserve(value.size());
    for (const unsigned char c : value) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            char buffer[4];
            std::snprintf(buffer, sizeof buffer, "%%%02X", c);
            out += buffer;
        }
    }
    return out;
}

std::string trim(const std::string& value) {
    std::size_t begin = 0;
    while (begin < value.size() && std::isspace(static_cast<unsigned char>(value[begin]))) ++begin;
    std::size_t end = value.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1]))) --end;
    return value.substr(begin, end - begin);
}

/* Фрагмент текста для логов/ошибок: целиком тело ответа в лог не льём. */
std::string snippet(const std::string& value, std::size_t limit = 300) {
    if (value.size() <= limit) return value;
    return value.substr(0, limit) + "...";
}

std::string opensslErrorText() {
    std::string out;
    unsigned long code = 0;
    while ((code = ERR_get_error()) != 0) {
        char buffer[256];
        ERR_error_string_n(code, buffer, sizeof buffer);
        if (!out.empty()) out += "; ";
        out += buffer;
    }
    return out.empty() ? "unknown TLS error" : out;
}

/* --- разбор базового URL (endpoint Bot API и server_url MusicBox) ----------- */

struct BaseUrl {
    bool tls = true;
    std::string host;
    int port = 443;
    std::string prefix;  // путь из URL без завершающего '/', обычно пустой
};

bool isIpLiteral(const std::string& host) {
    unsigned char buffer[16];
    return ::inet_pton(AF_INET, host.c_str(), buffer) == 1 ||
           ::inet_pton(AF_INET6, host.c_str(), buffer) == 1;
}

int parsePort(const std::string& text) {
    try {
        return std::stoi(text);
    } catch (const std::exception&) {
        throw std::runtime_error("telegrambot: bad port '" + text + "' in url");
    }
}

BaseUrl parseBaseUrl(const std::string& url) {
    BaseUrl base;
    std::string rest;
    if (url.rfind("https://", 0) == 0) {
        base.tls = true;
        base.port = 443;
        rest = url.substr(8);
    } else if (url.rfind("http://", 0) == 0) {
        base.tls = false;
        base.port = 80;
        rest = url.substr(7);
    } else {
        throw std::runtime_error("telegrambot: url must start with http:// or https://: " + url);
    }

    const auto slash = rest.find('/');
    const std::string authority = rest.substr(0, slash);
    if (slash != std::string::npos) {
        base.prefix = trimTrailingSlashes(rest.substr(slash));
    }
    if (authority.empty()) throw std::runtime_error("telegrambot: url has no host: " + url);

    if (authority.front() == '[') {  // IPv6: [::1]:8080
        const auto close = authority.find(']');
        if (close == std::string::npos) {
            throw std::runtime_error("telegrambot: bad IPv6 host in url: " + url);
        }
        base.host = authority.substr(1, close - 1);
        if (close + 1 < authority.size() && authority[close + 1] == ':') {
            base.port = parsePort(authority.substr(close + 2));
        }
    } else {
        const auto colon = authority.rfind(':');
        if (colon != std::string::npos) {
            base.host = authority.substr(0, colon);
            base.port = parsePort(authority.substr(colon + 1));
        } else {
            base.host = authority;
        }
    }
    if (base.host.empty()) throw std::runtime_error("telegrambot: url has no host: " + url);
    if (base.port <= 0 || base.port > 65535) {
        throw std::runtime_error("telegrambot: bad port in url: " + url);
    }
    return base;
}

/* --- HTTP-ответ: статус, заголовки, тело (в т.ч. chunked) ------------------- */

struct HttpResponse {
    int status = 0;
    std::string body;
};

std::string decodeChunked(const std::string& data) {
    std::string out;
    std::size_t pos = 0;
    while (pos < data.size()) {
        const auto eol = data.find("\r\n", pos);
        if (eol == std::string::npos) {
            throw std::runtime_error("telegrambot: malformed chunked response (size line)");
        }
        std::string size_text = data.substr(pos, eol - pos);
        if (const auto ext = size_text.find(';'); ext != std::string::npos) {
            size_text.resize(ext);
        }
        unsigned long long size = 0;
        try {
            size = std::stoull(size_text, nullptr, 16);
        } catch (const std::exception&) {
            throw std::runtime_error("telegrambot: malformed chunked response (bad size)");
        }
        pos = eol + 2;
        if (size == 0) break;  // последний чанк
        if (size > data.size() - pos) {
            throw std::runtime_error("telegrambot: truncated chunked response");
        }
        out.append(data, pos, static_cast<std::size_t>(size));
        pos += static_cast<std::size_t>(size);
        if (data.compare(pos, 2, "\r\n") == 0) pos += 2;
    }
    return out;
}

HttpResponse parseHttpResponse(const std::string& raw) {
    const auto header_end = raw.find("\r\n\r\n");
    if (header_end == std::string::npos) {
        throw std::runtime_error("telegrambot: malformed HTTP response (no headers)");
    }
    const std::string head = raw.substr(0, header_end);
    const std::string rest = raw.substr(header_end + 4);

    HttpResponse response;
    const auto first_space = head.find(' ');
    if (first_space == std::string::npos || head.size() < first_space + 4) {
        throw std::runtime_error("telegrambot: malformed HTTP status line");
    }
    try {
        response.status = std::stoi(head.substr(first_space + 1, 3));
    } catch (const std::exception&) {
        throw std::runtime_error("telegrambot: malformed HTTP status code");
    }

    std::string lower_head = head;
    for (char& c : lower_head) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    if (lower_head.find("\r\ntransfer-encoding:") != std::string::npos &&
        lower_head.find("chunked") != std::string::npos) {
        response.body = decodeChunked(rest);
        return response;
    }
    const auto content_length = lower_head.find("\r\ncontent-length:");
    if (content_length != std::string::npos) {
        const auto value_begin = content_length + std::strlen("\r\ncontent-length:");
        const auto value_end = lower_head.find("\r\n", value_begin);
        const std::string value = lower_head.substr(
            value_begin, value_end == std::string::npos ? std::string::npos : value_end - value_begin);
        std::size_t length = 0;
        try {
            length = static_cast<std::size_t>(std::stoull(trim(value)));
        } catch (const std::exception&) {
            throw std::runtime_error("telegrambot: malformed Content-Length");
        }
        response.body = rest.size() <= length ? rest : rest.substr(0, length);
        return response;
    }
    response.body = rest;
    return response;
}

/* Признак полного HTTP-ответа (заголовки + тело по Content-Length/chunked).
   Читаем до него, а не только до закрытия сокета: сервер может держать
   keep-alive дольше, чем SO_RCVTIMEO. */
bool responseComplete(const std::string& raw) {
    const auto header_end = raw.find("\r\n\r\n");
    if (header_end == std::string::npos) return false;
    std::string head = raw.substr(0, header_end);
    for (char& c : head) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    const std::string body = raw.substr(header_end + 4);
    if (head.find("\r\ntransfer-encoding:") != std::string::npos &&
        head.find("chunked") != std::string::npos) {
        // Последний чанк: "0\r\n\r\n" в самом конце тела.
        return body.size() >= 5 && body.compare(body.size() - 5, 5, "0\r\n\r\n") == 0;
    }
    const auto content_length = head.find("\r\ncontent-length:");
    if (content_length == std::string::npos) return false;
    const auto value_begin = content_length + std::strlen("\r\ncontent-length:");
    const auto value_end = head.find("\r\n", value_begin);
    const std::string value = head.substr(
        value_begin, value_end == std::string::npos ? std::string::npos : value_end - value_begin);
    try {
        return body.size() >= static_cast<std::size_t>(std::stoull(trim(value)));
    } catch (const std::exception&) {
        return false;
    }
}

/* --- минимальный HTTP/1.1-клиент (TLS через OpenSSL) ----------------------- */

class HttpClient {
public:
    explicit HttpClient(const std::atomic<bool>* stop) : stop_(stop) {}
    ~HttpClient() { closeSocket(); }

    HttpClient(const HttpClient&) = delete;
    HttpClient& operator=(const HttpClient&) = delete;

    /* Прерывает текущее соединение из другого потока (shutdown сокета): так
       shutdown() аддона не ждёт long-poll. */
    void abort() {
        std::lock_guard lock(fd_mu_);
        if (fd_ >= 0) ::shutdown(fd_, SHUT_RDWR);
    }

    /* Контракт транспорта: `httpsRequest(host, path, method, body, extra_headers)`.
       HTTPS, порт 443, SNI и проверка сертификата по default-путям.
       Возвращает тело ответа; на сетевой ошибке или статусе вне 2xx бросает. */
    std::string httpsRequest(const std::string& host, const std::string& path,
                             const std::string& method, const std::string& body,
                             const std::vector<std::string>& extra_headers) {
        BaseUrl base;
        base.tls = true;
        base.host = host;
        base.port = 443;
        return request(base, path, method, body, extra_headers);
    }

    /* Общий HTTP/1.1-запрос: https — TLS, http — только для локальных stub'ов
       в тестах (боевой Bot API и MusicBox ходят по своим URL). */
    std::string request(const BaseUrl& base, const std::string& path, const std::string& method,
                        const std::string& body,
                        const std::vector<std::string>& extra_headers = {}) {
        const int fd = openConnection(base);
        try {
            TlsSession tls;
            SSL* ssl = nullptr;
            if (base.tls) {
                tls.ctx = createTlsContext();
                tls.ssl = SSL_new(tls.ctx);
                if (!tls.ssl) throw std::runtime_error("telegrambot: SSL_new failed");
                if (SSL_set_fd(tls.ssl, fd) != 1) {
                    throw std::runtime_error("telegrambot: SSL_set_fd failed");
                }
                configurePeer(tls.ssl, base.host);
                const int handshake = SSL_connect(tls.ssl);
                if (handshake != 1) {
                    const int ssl_error = SSL_get_error(tls.ssl, handshake);
                    const int saved_errno = errno;
                    const long verify = SSL_get_verify_result(tls.ssl);
                    throw std::runtime_error(
                        "telegrambot: TLS handshake with " + base.host + " failed (ssl_error=" +
                        std::to_string(ssl_error) + ", errno=" + std::to_string(saved_errno) +
                        ", " + opensslErrorText() + ", verify=" + std::to_string(verify) + ")");
                }
                const long verify = SSL_get_verify_result(tls.ssl);
                if (verify != X509_V_OK) {
                    throw std::runtime_error("telegrambot: TLS certificate of " + base.host +
                                             " rejected: " + X509_verify_cert_error_string(verify));
                }
                ssl = tls.ssl;
            }

            const std::string request_text =
                buildRequest(base, path, method, body, extra_headers);
            writeAll(fd, ssl, request_text);
            const std::string raw = readAll(fd, ssl);
            closeSocket();

            const HttpResponse response = parseHttpResponse(raw);
            if (response.status < 200 || response.status >= 300) {
                throw std::runtime_error("telegrambot: HTTP " + std::to_string(response.status) +
                                         " from " + base.host + ": " + snippet(response.body));
            }
            return response.body;
        } catch (...) {
            closeSocket();
            throw;
        }
    }

private:
    struct TlsSession {
        SSL_CTX* ctx = nullptr;
        SSL* ssl = nullptr;
        TlsSession() = default;
        TlsSession(const TlsSession&) = delete;
        TlsSession& operator=(const TlsSession&) = delete;
        ~TlsSession() {
            if (ssl) SSL_free(ssl);  // SSL_set_fd ставит BIO_NOCLOSE — fd закроем сами
            if (ctx) SSL_CTX_free(ctx);
        }
    };

    static SSL_CTX* createTlsContext() {
        SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
        if (!ctx) throw std::runtime_error("telegrambot: SSL_CTX_new failed");
        SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
        SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
        if (SSL_CTX_set_default_verify_paths(ctx) != 1) {
            SSL_CTX_free(ctx);
            throw std::runtime_error("telegrambot: cannot load default CA certificates");
        }
        return ctx;
    }

    /* SNI + проверка имени (для IP-литералов — проверка IP, без SNI). */
    static void configurePeer(SSL* ssl, const std::string& host) {
        if (isIpLiteral(host)) {
            if (X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl), host.c_str()) != 1) {
                throw std::runtime_error("telegrambot: cannot set TLS IP for " + host);
            }
            return;
        }
        if (SSL_set_tlsext_host_name(ssl, host.c_str()) != 1) {
            throw std::runtime_error("telegrambot: cannot set TLS SNI for " + host);
        }
        if (SSL_set1_host(ssl, host.c_str()) != 1) {
            throw std::runtime_error("telegrambot: cannot set TLS hostname for " + host);
        }
    }

    bool stopRequested() const { return stop_ != nullptr && stop_->load(); }

    static std::string buildRequest(const BaseUrl& base, const std::string& path,
                                    const std::string& method, const std::string& body,
                                    const std::vector<std::string>& extra_headers) {
        std::string target = base.prefix;
        if (path.empty() || path.front() != '/') target += '/';
        target += path;

        std::string out;
        out += method;
        out += ' ';
        out += target;
        out += " HTTP/1.1\r\n";
        // IPv6-литерал в Host-заголовке — в квадратных скобках (RFC 3986).
        out += "Host: ";
        out += base.host.find(':') != std::string::npos ? "[" + base.host + "]" : base.host;
        if ((base.tls && base.port != 443) || (!base.tls && base.port != 80)) {
            out += ":";
            out += std::to_string(base.port);
        }
        out += "\r\n";
        out += "User-Agent: MusicBox-TelegramBot/0.1\r\n";
        out += "Accept: application/json\r\n";
        out += "Connection: close\r\n";
        for (const auto& header : extra_headers) {
            out += header;
            out += "\r\n";
        }
        if (!body.empty()) {
            out += "Content-Type: application/json\r\n";
            out += "Content-Length: ";
            out += std::to_string(body.size());
            out += "\r\n";
        }
        out += "\r\n";
        out += body;
        return out;
    }

    /* Блокирующий connect с опросом: остановку замечаем раз в 200 мс. */
    int openConnection(const BaseUrl& base) {
        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;

        const std::string port_text = std::to_string(base.port);
        addrinfo* addresses = nullptr;
        const int gai = ::getaddrinfo(base.host.c_str(), port_text.c_str(), &hints, &addresses);
        if (gai != 0) {
            throw std::runtime_error("telegrambot: cannot resolve " + base.host + ": " +
                                     ::gai_strerror(gai));
        }

        int fd = -1;
        std::string last_error = "no addresses";
        for (addrinfo* ai = addresses; ai != nullptr; ai = ai->ai_next) {
            if (stopRequested()) break;
            fd = ::socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
            if (fd < 0) {
                last_error = ::strerror(errno);
                continue;
            }
            {
                std::lock_guard lock(fd_mu_);
                fd_ = fd;
            }
            // Таймауты ввода-вывода: 60 c (long-poll 25 c укладывается с запасом).
            timeval timeout{kIoTimeoutSeconds, 0};
            ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
            ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);

            const int flags = ::fcntl(fd, F_GETFL, 0);
            if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
                last_error = ::strerror(errno);
                closeSocket();
                fd = -1;
                continue;
            }
            int rc = ::connect(fd, ai->ai_addr, ai->ai_addrlen);
            bool connected = rc == 0;
            if (rc < 0 && errno == EINPROGRESS) {
                for (int waited = 0; waited < kConnectTimeoutMs; waited += kConnectPollMs) {
                    if (stopRequested()) break;
                    pollfd entry{fd, POLLOUT, 0};
                    const int poll_rc = ::poll(&entry, 1, kConnectPollMs);
                    if (poll_rc == 0) continue;
                    if (poll_rc < 0) {
                        if (errno == EINTR) continue;
                        last_error = ::strerror(errno);
                        break;
                    }
                    int socket_error = 0;
                    socklen_t length = sizeof socket_error;
                    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &length) == 0 &&
                        socket_error == 0) {
                        connected = true;
                    } else {
                        last_error =
                            ::strerror(socket_error != 0 ? socket_error : errno);
                    }
                    break;
                }
            } else if (rc < 0) {
                last_error = ::strerror(errno);
            }
            if (!connected) {
                closeSocket();
                fd = -1;
                continue;
            }
            if (flags >= 0) ::fcntl(fd, F_SETFL, flags);  // обратно в блокирующий режим
            ::freeaddrinfo(addresses);
            return fd;
        }
        ::freeaddrinfo(addresses);
        if (stopRequested()) throw std::runtime_error("telegrambot: request aborted by shutdown");
        throw std::runtime_error("telegrambot: connect to " + base.host + ":" + port_text +
                                 " failed (" + last_error + ")");
    }

    void closeSocket() {
        std::lock_guard lock(fd_mu_);
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

    void writeAll(int fd, SSL* ssl, const std::string& data) {
        std::size_t sent = 0;
        while (sent < data.size()) {
            if (ssl != nullptr) {
                const int written = SSL_write(
                    ssl, data.data() + sent, static_cast<int>(data.size() - sent));
                if (written <= 0) {
                    const int error = SSL_get_error(ssl, written);
                    if (error == SSL_ERROR_WANT_WRITE || error == SSL_ERROR_WANT_READ) continue;
                    throw std::runtime_error("telegrambot: TLS write failed (" +
                                             opensslErrorText() + ")");
                }
                sent += static_cast<std::size_t>(written);
                continue;
            }
            const ssize_t written =
                ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
            if (written > 0) {
                sent += static_cast<std::size_t>(written);
                continue;
            }
            if (written < 0 && errno == EINTR) continue;
            throw std::runtime_error("telegrambot: write failed (" +
                                     std::string(::strerror(errno)) + ")");
        }
    }

    std::string readAll(int fd, SSL* ssl) {
        std::string raw;
        while (true) {
            char buffer[16384];
            int received = 0;
            if (ssl != nullptr) {
                received = SSL_read(ssl, buffer, sizeof buffer);
            } else {
                const ssize_t n = ::recv(fd, buffer, sizeof buffer, 0);
                received = static_cast<int>(n);
            }
            if (received > 0) {
                raw.append(buffer, static_cast<std::size_t>(received));
                if (raw.size() > kMaxResponseBytes) {
                    throw std::runtime_error("telegrambot: response is too large");
                }
                if (responseComplete(raw)) break;  // не ждём закрытия сокета
                continue;
            }
            if (received == 0) break;  // сервер закрыл соединение (Connection: close)
            if (ssl != nullptr) {
                const int error = SSL_get_error(ssl, received);
                if (error == SSL_ERROR_ZERO_RETURN) break;
                if (error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE) continue;
                throw std::runtime_error("telegrambot: TLS read failed (" +
                                         opensslErrorText() + ")");
            }
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                throw std::runtime_error("telegrambot: read timeout");
            }
            throw std::runtime_error("telegrambot: read failed (" +
                                     std::string(::strerror(errno)) + ")");
        }
        return raw;
    }

    const std::atomic<bool>* stop_ = nullptr;
    std::mutex fd_mu_;
    int fd_ = -1;
};

/* --- конфиг аддона --------------------------------------------------------- */

struct Config {
    std::string endpoint{"https://api.telegram.org"};  // Bot API (в тестах — stub)
    std::string token;                                 // bot token от @BotFather
    std::string server_url;                            // http://192.168.1.10:18080
    std::string server_token;                          // Bearer MusicBox
    std::string public_url;                            // публичный адрес для ссылок

    /* База для ссылок в плашке: public_url, иначе server_url. */
    std::string publicBase() const {
        return trimTrailingSlashes(public_url.empty() ? server_url : public_url);
    }
};

/* Конфиг приходит через configure(); отсутствующие поля сохраняют прежние
   значения — PATCH /providers/{id}/config может присылать частичный JSON. */
Config parseConfig(const std::string& text, const Config& previous) {
    Config cfg = previous;
    if (text.empty()) return cfg;
    json document;
    try {
        document = json::parse(text);
    } catch (const std::exception& e) {
        throw std::runtime_error("telegrambot: bad config json: " + std::string(e.what()));
    }
    if (!document.is_object()) {
        throw std::runtime_error("telegrambot: config must be a json object");
    }
    const auto take = [&document](const char* key, std::string& target) {
        if (document.contains(key) && document[key].is_string()) {
            target = document[key].get<std::string>();
        }
    };
    take("endpoint", cfg.endpoint);
    take("token", cfg.token);
    take("server_url", cfg.server_url);
    take("server_token", cfg.server_token);
    take("public_url", cfg.public_url);
    cfg.endpoint = trimTrailingSlashes(cfg.endpoint);
    cfg.server_url = trimTrailingSlashes(cfg.server_url);
    cfg.public_url = trimTrailingSlashes(cfg.public_url);
    return cfg;
}

/* id трека в MusicBox — число в JSON, но принимаем и строку. */
std::string scalarId(const json& value) {
    if (value.is_string()) return value.get<std::string>();
    if (value.is_number_integer()) return std::to_string(value.get<long long>());
    if (value.is_number_unsigned()) return std::to_string(value.get<unsigned long long>());
    return {};
}

/* --- аддон ----------------------------------------------------------------- */

class TelegramBotAddon : public Mb::Addon {
public:
    TelegramBotAddon() : client_(&stop_) {}
    ~TelegramBotAddon() override {
        // Страховка на случай выгрузки без shutdown(): поток поллинга не должен
        // пережить .so (dlclose с живым потоком = падение).
        std::lock_guard lock(life_mu_);
        stopPollingLocked();
    }

    std::string id() const override { return "org.musicbox.telegrambot"; }

    std::string manifest() const override {
        return R"json({
  "schema": 1,
  "abi": 3,
  "id": "org.musicbox.telegrambot",
  "name": "Telegram Bot",
  "version": "0.1.0",
  "capabilities": ["bot.telegram"],
  "configSchema": {
    "type": "object",
    "properties": {
      "token": {"type": "string", "description": "Токен бота из @BotFather"},
      "server_url": {"type": "string", "description": "Адрес MusicBox для поиска, напр. http://192.168.1.10:18080"},
      "server_token": {"type": "string", "description": "Bearer-токен MusicBox"},
      "public_url": {"type": "string", "description": "Публичный адрес сервера для ссылок (по умолчанию server_url)"},
      "endpoint": {"type": "string", "default": "https://api.telegram.org"}
    },
    "required": ["token", "server_url"]
  },
  "permissions": ["network"],
  "runtime": "shared",
  "defaultEnabled": false
})json";
    }

    void init(MbCtxV1* ctx) override {
        Mb::Addon::init(ctx);

        // Ядро передаёт конфиг через configure() сразу после init; параметры job
        // (getParam) — запасной канал для ручного запуска/тестов.
        Config loaded = cfg_;
        const std::string config_json = param("config_json");
        if (!config_json.empty()) {
            loaded = parseConfig(config_json, loaded);
        } else {
            const auto take_param = [this](const char* key, std::string& target) {
                const std::string value = param(key);
                if (!value.empty()) target = value;
            };
            take_param("endpoint", loaded.endpoint);
            take_param("token", loaded.token);
            take_param("server_url", loaded.server_url);
            take_param("server_token", loaded.server_token);
            take_param("public_url", loaded.public_url);
        }

        std::lock_guard lock(life_mu_);
        cfg_ = std::move(loaded);
        if (cfg_.token.empty()) {
            // Лог-режим: поток не запускаем, в сеть не ходим.
            log(0, "telegrambot: no token, idle");
            return;
        }
        startPollingLocked();
    }

    void configure(const std::string& config_json) override {
        if (config_json.empty()) return;
        Config parsed = parseConfig(config_json, cfg_);

        std::lock_guard lock(life_mu_);
        cfg_ = std::move(parsed);
        // Токен/адреса могли измениться — перезапускаем поллинг с новым снимком.
        stopPollingLocked();
        if (cfg_.token.empty()) {
            log(0, "telegrambot: no token, idle");
            return;
        }
        startPollingLocked();
    }

    void shutdown() override {
        std::lock_guard lock(life_mu_);
        const bool running = worker_.joinable();
        stopPollingLocked();
        log(0, running ? "telegrambot: stopped" : "telegrambot: idle at shutdown");
    }

    /* События шины (listen/import/...) бот не рассылает: инлайн-поиск запрашивает
       сам пользователь в Telegram. Метод зарегистрирован, чтобы события были
       видны в логе, когда аддон включён. */
    void notify(const std::string& event_json) override {
        try {
            const json event = json::parse(event_json);
            if (!event.is_object()) return;
            log(0, "telegrambot: bus event '" + event.value("type", std::string("unknown")) + "'");
        } catch (const std::exception&) {
            log(1, "telegrambot: bad event json");
        }
    }

private:
    /* --- жизненный цикл потока (всегда под life_mu_) ---------------------- */

    void startPollingLocked() {
        if (worker_.joinable()) return;  // поллинг уже идёт
        try {
            (void)parseBaseUrl(cfg_.endpoint);
            if (cfg_.server_url.empty()) {
                throw std::runtime_error("server_url is not configured");
            }
            (void)parseBaseUrl(cfg_.server_url);
        } catch (const std::exception& e) {
            log(2, std::string("telegrambot: cannot start polling: ") + e.what());
            return;
        }

        stop_.store(false);
        try {
            worker_ = std::thread([this, config = cfg_] { pollLoop(std::move(config)); });
        } catch (const std::exception& e) {
            log(2, std::string("telegrambot: cannot start polling thread: ") + e.what());
            return;
        }
        log(0, "telegrambot: polling started for " + cfg_.server_url +
                   (cfg_.server_token.empty() ? " (without bearer)" : " (bearer auth)"));
    }

    void stopPollingLocked() {
        stop_.store(true);
        client_.abort();  // прерываем текущий long-poll через shutdown(fd)
        if (worker_.joinable()) worker_.join();
    }

    void pollLoop(Config cfg) {
        blockSigpipe();
        log(0, "telegrambot: poll loop started (getUpdates timeout=" +
                   std::to_string(kLongPollSeconds) + "s)");
        long long offset = 0;
        while (!stop_.load()) {
            try {
                const json updates = getUpdates(cfg, offset);
                for (const auto& update : updates) {
                    if (stop_.load()) break;
                    if (!update.is_object()) continue;
                    // Следующий getUpdates начинается после последнего update_id.
                    const long long update_id = update.value("update_id", 0LL);
                    if (update_id >= offset) offset = update_id + 1;
                    if (!update.contains("inline_query") || !update["inline_query"].is_object()) {
                        continue;
                    }
                    try {
                        handleInlineQuery(cfg, update["inline_query"]);
                    } catch (const std::exception& e) {
                        log(1, std::string("telegrambot: inline query failed: ") + e.what());
                    }
                }
            } catch (const std::exception& e) {
                if (stop_.load()) break;
                log(1, std::string("telegrambot: poll failed: ") + e.what());
                sleepInterruptible(kRetryDelayMs);  // backoff 3 c
            }
        }
        log(0, "telegrambot: poll loop stopped");
    }

    /* --- Bot API ----------------------------------------------------------- */

    std::string callTelegram(const Config& cfg, const std::string& method,
                             const std::string& query, const std::string& body) {
        const BaseUrl base = parseBaseUrl(cfg.endpoint);
        std::string path = "/bot" + cfg.token + "/" + method;
        if (!query.empty()) path += "?" + query;
        const std::string http_method = body.empty() ? "GET" : "POST";
        if (base.tls && base.port == 443 && base.prefix.empty()) {
            return client_.httpsRequest(base.host, path, http_method, body, {});
        }
        return client_.request(base, path, http_method, body, {});
    }

    static json parseTelegramResponse(const std::string& body, const std::string& method) {
        json document;
        try {
            document = json::parse(body);
        } catch (const std::exception& e) {
            throw std::runtime_error("telegrambot: " + method + ": bad json: " + e.what());
        }
        if (!document.is_object()) {
            throw std::runtime_error("telegrambot: " + method + ": unexpected response");
        }
        if (!document.value("ok", false)) {
            throw std::runtime_error("telegrambot: " + method + ": " +
                                     document.value("description", std::string("telegram api error")));
        }
        return document;
    }

    json getUpdates(const Config& cfg, long long offset) {
        const std::string query =
            "timeout=" + std::to_string(kLongPollSeconds) +
            "&offset=" + std::to_string(offset) +
            "&allowed_updates=" + urlEncode("[\"inline_query\"]");
        const std::string body = callTelegram(cfg, "getUpdates", query, "");
        const json document = parseTelegramResponse(body, "getUpdates");
        if (!document.contains("result") || !document["result"].is_array()) return json::array();
        return document["result"];
    }

    /* --- инлайн-запрос: поиск по MusicBox → answerInlineQuery -------------- */

    void handleInlineQuery(const Config& cfg, const json& query) {
        const std::string inline_id =
            query.contains("id") && query["id"].is_string() ? query["id"].get<std::string>() : "";
        if (inline_id.empty()) return;
        const std::string raw_text =
            query.contains("query") && query["query"].is_string()
                ? query["query"].get<std::string>()
                : "";
        const std::string text = trim(raw_text);
        log(0, "telegrambot: inline query '" + snippet(text, 120) + "'");

        // Пустой текст — пользователь только открыл инлайн-режим; отвечаем пустым
        // списком, чтобы UI не висел в спиннере. Ошибки поиска тоже дают пустой
        // ответ: пользователь увидит «ничего не найдено», а бот продолжит работу.
        json results = json::array();
        if (!text.empty()) {
            try {
                results = searchInlineResults(cfg, text);
            } catch (const std::exception& e) {
                log(1, std::string("telegrambot: search failed: ") + e.what());
            }
        }
        const std::size_t found = results.size();

        json payload;
        payload["inline_query_id"] = inline_id;
        payload["cache_time"] = 5;
        // Результаты персонализированы (ссылки содержат токен сервера) — не даём
        // Telegram кэшировать их между пользователями.
        payload["is_personal"] = true;
        payload["results"] = std::move(results);

        const std::string body =
            callTelegram(cfg, "answerInlineQuery", "", payload.dump());
        (void)parseTelegramResponse(body, "answerInlineQuery");
        log(0, "telegrambot: answered inline query, results=" + std::to_string(found));
    }

    json searchInlineResults(const Config& cfg, const std::string& text) {
        const std::string public_base = cfg.publicBase();
        if (public_base.empty()) {
            throw std::runtime_error("public_url/server_url is not configured");
        }
        const std::string path =
            "/api/v1/search?q=" + urlEncode(text) + "&limit=" + std::to_string(kSearchLimit);

        std::string body;
        if (cfg.server_token.empty()) {
            // Сеть ядра: ABI ctx.httpGet умеет только GET без заголовков. Подходит,
            // если сервер не требует Bearer; с токеном идём своим транспортом.
            const auto response = httpGet(cfg.server_url + path, "MusicBox-TelegramBot/0.1");
            if (response.status != 200) {
                throw std::runtime_error("MusicBox search status " +
                                         std::to_string(response.status));
            }
            body = response.body;
        } else {
            const BaseUrl base = parseBaseUrl(cfg.server_url);
            body = client_.request(base, path, "GET", "",
                                   {"Authorization: Bearer " + cfg.server_token});
        }

        json document;
        try {
            document = json::parse(body);
        } catch (const std::exception& e) {
            throw std::runtime_error("MusicBox search: bad json: " + std::string(e.what()));
        }
        if (!document.is_object() || !document.contains("items") ||
            !document["items"].is_array()) {
            throw std::runtime_error("MusicBox search: unexpected response");
        }

        json results = json::array();
        int count = 0;
        for (const auto& item : document["items"]) {
            if (count >= kSearchLimit) break;
            if (!item.is_object()) continue;
            const std::string track_id =
                scalarId(item.contains("id") ? item["id"] : json());
            if (track_id.empty()) continue;
            results.push_back(makeInlineAudio(cfg, public_base, item, track_id));
            ++count;
        }
        return results;
    }

    /* InlineQueryResultAudio: 10-секундное превью + кнопка на трек сервера. */
    static json makeInlineAudio(const Config& cfg, const std::string& public_base,
                                const json& item, const std::string& track_id) {
        const std::string token_query =
            cfg.server_token.empty() ? std::string{} : "?token=" + urlEncode(cfg.server_token);
        const std::string track_path = "/api/v1/tracks/" + urlEncode(track_id);

        const auto text_field = [&item](const char* key) {
            return item.contains(key) && item[key].is_string()
                       ? item[key].get<std::string>()
                       : std::string{};
        };
        std::string title = text_field("title");
        if (title.empty()) title = "Трек #" + track_id;
        const std::string artist = text_field("artist");
        const std::string album = text_field("album");

        json result;
        result["type"] = "audio";
        // id результата: 1..64 байта, уникален в пределах ответа.
        std::string result_id = "mb-" + track_id;
        if (result_id.size() > 64) result_id.resize(64);
        result["id"] = result_id;
        result["audio_url"] = public_base + track_path + "/preview" + token_query;
        result["title"] = title;
        if (!artist.empty()) result["performer"] = artist;
        result["caption"] = album.empty() ? "10-сек превью" : album + " · 10-сек превью";

        json button;
        button["text"] = "Открыть на сервере";
        button["url"] = public_base + track_path + "/stream" + token_query;
        result["reply_markup"]["inline_keyboard"] =
            json::array({json::array({std::move(button)})});
        return result;
    }

    /* --- служебное --------------------------------------------------------- */

    /* SIGPIPE блокируем в потоке поллинга: shutdown(fd) из shutdown() может
       прервать SSL_write, и без блокировки процесс получил бы SIGPIPE. */
    static void blockSigpipe() {
        sigset_t set;
        ::sigemptyset(&set);
        ::sigaddset(&set, SIGPIPE);
        ::pthread_sigmask(SIG_BLOCK, &set, nullptr);
    }

    void sleepInterruptible(int milliseconds) {
        constexpr int kStepMs = 100;
        for (int waited = 0; waited < milliseconds && !stop_.load(); waited += kStepMs) {
            std::this_thread::sleep_for(std::chrono::milliseconds(kStepMs));
        }
    }

    Config cfg_;
    std::atomic<bool> stop_{false};
    HttpClient client_;
    std::mutex life_mu_;
    std::thread worker_;
};

}  // namespace

extern "C" __attribute__((visibility("default")))
const MbPluginV1* mbPluginEntry() {
    return Mb::Bridge<TelegramBotAddon>::vtable();
}
