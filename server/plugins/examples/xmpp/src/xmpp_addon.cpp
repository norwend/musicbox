/* xmpp_addon.cpp — bridge.xmpp: «сейчас играет» как XEP-0118 user-tune.
 *
 * Два режима:
 *   - без кредов (jid/password пусты) — stanza уходит в лог ядра: test/mode для E2E;
 *   - с кредами — минимальный реальный XMPP-транспорт:
 *       TCP(host:5222) → <stream:stream> → SASL PLAIN → новый stream →
 *       resource bind → <presence/> → <presence><tune>… (XEP-0118) → </stream:stream>.
 *
 * Транспорт — сырые POSIX-сокеты (getaddrinfo/connect/poll/recv/send), один файл,
 * без внешних зависимостей; base64 — своя маленькая функция.
 *
 * ВАЖНО (MVP): STARTTLS не реализован (TODO). Пароль и присутствие идут открытым
 * текстом, поэтому соединение допустимо только с доверенным сервером (или через
 * localhost/ssh-туннель). Сетевой транспорт не блокирует ядро дольше таймаутов
 * шага (5 с), на любой ошибке notify бросает std::runtime_error("xmpp: …") —
 * мост превратит это в err ядра.
 */
#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <initializer_list>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

import mb.kit;

namespace {

using nlohmann::json;

/* Таймаут одного шага рукопожатия (соединение/чтение/запись). */
constexpr int STEP_TIMEOUT_MS = 5000;

std::string xmlEscape(const std::string& value) {
    std::string out;
    for (const char c : value) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out.push_back(c);
        }
    }
    return out;
}

/* base64 (RFC 4648) — SASL PLAIN передаёт \0jid\0password только в base64. */
std::string base64Encode(const std::string& data) {
    static constexpr char BASE64_TABLE[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    std::size_t i = 0;
    while (i + 2 < data.size()) {
        const auto b0 = static_cast<std::uint8_t>(data[i]);
        const auto b1 = static_cast<std::uint8_t>(data[i + 1]);
        const auto b2 = static_cast<std::uint8_t>(data[i + 2]);
        out.push_back(BASE64_TABLE[b0 >> 2]);
        out.push_back(BASE64_TABLE[((b0 & 0x03U) << 4) | (b1 >> 4)]);
        out.push_back(BASE64_TABLE[((b1 & 0x0FU) << 2) | (b2 >> 6)]);
        out.push_back(BASE64_TABLE[b2 & 0x3FU]);
        i += 3;
    }
    const std::size_t rest = data.size() - i;
    if (rest == 1) {
        const auto b0 = static_cast<std::uint8_t>(data[i]);
        out.push_back(BASE64_TABLE[b0 >> 2]);
        out.push_back(BASE64_TABLE[(b0 & 0x03U) << 4]);
        out += "==";
    } else if (rest == 2) {
        const auto b0 = static_cast<std::uint8_t>(data[i]);
        const auto b1 = static_cast<std::uint8_t>(data[i + 1]);
        out.push_back(BASE64_TABLE[b0 >> 2]);
        out.push_back(BASE64_TABLE[((b0 & 0x03U) << 4) | (b1 >> 4)]);
        out.push_back(BASE64_TABLE[(b1 & 0x0FU) << 2]);
        out.push_back('=');
    }
    return out;
}

/* Креды: из configure() (конфиг аддона в БД) и/или event.credentials.xmpp. */
struct Credentials {
    std::string jid;
    std::string password;
    std::string host;
    int port = 5222;
};

std::string jidBare(const std::string& jid) { return jid.substr(0, jid.find('/')); }

std::string jidDomain(const std::string& jid) {
    const std::string bare = jidBare(jid);
    const auto at = bare.rfind('@');
    return at == std::string::npos ? std::string{} : bare.substr(at + 1);
}

std::string jidLocalPart(const std::string& jid) {
    const std::string bare = jidBare(jid);
    const auto at = bare.rfind('@');
    return at == std::string::npos ? bare : bare.substr(0, at);
}

/* --- сеть: неблокирующий сокет + poll на каждом шаге ------------------------- */

class Connection {
public:
    Connection(const std::string& host, int port) : fd_(connectTcp(host, port)) {}
    ~Connection() { close(); }

    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    void send(const std::string& data) { writeAll(data); }

    /* Читает до marker (marker остаётся в результате), возвращает весь накопленный
       буфер и очищает его: следующий шаг начинает с чистого листа. */
    std::string readUntil(const std::string& marker, const std::string& what) {
        return readUntilAny({marker}, what);
    }

    /* Ждёт любой из маркеров (например, <success> или <failure>). */
    std::string readUntilAny(std::initializer_list<std::string> markers,
                             const std::string& what) {
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(STEP_TIMEOUT_MS);
        while (true) {
            for (const auto& marker : markers) {
                if (buffer_.find(marker) != std::string::npos) {
                    std::string result = std::move(buffer_);
                    buffer_.clear();
                    return result;
                }
            }
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  deadline - std::chrono::steady_clock::now())
                                  .count();
            if (left <= 0) {
                throw std::runtime_error("xmpp: timeout waiting for " + what);
            }
            fill(static_cast<int>(left));
        }
    }

    void close() {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

private:
    static int connectTcp(const std::string& host, int port) {
        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;

        const std::string port_text = std::to_string(port);
        addrinfo* addresses = nullptr;
        const int gai = ::getaddrinfo(host.c_str(), port_text.c_str(), &hints, &addresses);
        if (gai != 0) {
            throw std::runtime_error("xmpp: cannot resolve " + host + " (" +
                                     ::gai_strerror(gai) + ")");
        }

        int fd = -1;
        std::string last_error;
        for (addrinfo* ai = addresses; ai != nullptr; ai = ai->ai_next) {
            fd = ::socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
            if (fd < 0) {
                last_error = std::strerror(errno);
                continue;
            }
            const int flags = ::fcntl(fd, F_GETFL, 0);
            if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
                last_error = std::strerror(errno);
                ::close(fd);
                fd = -1;
                continue;
            }
            if (::connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) break;

            if (errno != EINPROGRESS) {
                last_error = std::strerror(errno);
                ::close(fd);
                fd = -1;
                continue;
            }
            pollfd p{fd, POLLOUT, 0};
            int rc = 0;
            do {
                rc = ::poll(&p, 1, STEP_TIMEOUT_MS);
            } while (rc < 0 && errno == EINTR);
            if (rc == 0) {
                last_error = "connect timeout";
            } else if (rc < 0) {
                last_error = std::strerror(errno);
            } else {
                int socket_error = 0;
                socklen_t length = sizeof socket_error;
                if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &length) == 0 &&
                    socket_error == 0) {
                    break;  // соединение установлено
                }
                last_error =
                    std::strerror(socket_error != 0 ? socket_error : errno);
            }
            ::close(fd);
            fd = -1;
        }
        ::freeaddrinfo(addresses);

        if (fd < 0) {
            throw std::runtime_error("xmpp: connect to " + host + ":" + port_text +
                                     " failed (" + last_error + ")");
        }
        return fd;
    }

    void fill(int timeout_ms) {
        pollfd p{fd_, POLLIN, 0};
        int rc = 0;
        do {
            rc = ::poll(&p, 1, timeout_ms);
        } while (rc < 0 && errno == EINTR);
        if (rc == 0) throw std::runtime_error("xmpp: read timeout");
        if (rc < 0) {
            throw std::runtime_error(std::string("xmpp: poll failed (") + std::strerror(errno) +
                                     ")");
        }
        char chunk[4096];
        ssize_t n = 0;
        do {
            n = ::recv(fd_, chunk, sizeof chunk, 0);
        } while (n < 0 && errno == EINTR);
        if (n > 0) {
            buffer_.append(chunk, static_cast<std::size_t>(n));
            return;
        }
        if (n == 0) throw std::runtime_error("xmpp: connection closed by server");
        if (errno == EAGAIN || errno == EWOULDBLOCK) return;  // poll сработал, но данных ещё нет
        throw std::runtime_error(std::string("xmpp: read failed (") + std::strerror(errno) + ")");
    }

    void writeAll(const std::string& data) {
        std::size_t sent = 0;
        while (sent < data.size()) {
            pollfd p{fd_, POLLOUT, 0};
            int rc = 0;
            do {
                rc = ::poll(&p, 1, STEP_TIMEOUT_MS);
            } while (rc < 0 && errno == EINTR);
            if (rc == 0) throw std::runtime_error("xmpp: write timeout");
            if (rc < 0) {
                throw std::runtime_error(std::string("xmpp: poll failed (") +
                                         std::strerror(errno) + ")");
            }
            const ssize_t n =
                ::send(fd_, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
            if (n > 0) {
                sent += static_cast<std::size_t>(n);
                continue;
            }
            if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
            throw std::runtime_error(std::string("xmpp: write failed (") + std::strerror(errno) +
                                     ")");
        }
    }

    int fd_ = -1;
    std::string buffer_;
};

/* --- XMPP: stream → SASL PLAIN → bind → presence tune ----------------------- */

void openStream(Connection& conn, const std::string& host) {
    conn.send("<stream:stream to='" + xmlEscape(host) +
              "' xmlns='jabber:client' xmlns:stream='http://etherx.jabber.org/streams' "
              "version='1.0'>");
}

/* Ждём конец <stream:features>; заодно отсекаем серверы без SASL PLAIN. */
std::string readFeatures(Connection& conn, const std::string& what) {
    const std::string features =
        conn.readUntilAny({"</stream:features>", "<stream:features/>"}, what);
    if (features.find("<mechanisms") == std::string::npos) {
        throw std::runtime_error("xmpp: no SASL mechanisms in stream features");
    }
    if (features.find("PLAIN") == std::string::npos) {
        throw std::runtime_error("xmpp: server does not offer SASL PLAIN");
    }
    return features;
}

void authenticate(Connection& conn, const Credentials& creds) {
    std::string payload;
    payload.push_back('\0');
    payload += jidLocalPart(creds.jid);
    payload.push_back('\0');
    payload += creds.password;

    conn.send("<auth xmlns='urn:ietf:params:xml:ns:xmpp-sasl' mechanism='PLAIN'>" +
              base64Encode(payload) + "</auth>");
    const std::string result =
        conn.readUntilAny({"<success", "<failure", "<stream:error"}, "SASL PLAIN result");
    if (result.find("<success") == std::string::npos) {
        // Открытым текстом в err не светим ни пароль, ни серверный текст с деталями.
        throw std::runtime_error("xmpp: SASL PLAIN authentication failed");
    }
}

/* Новый stream после SASL + resource bind; ждём <jid>…</jid> в результате. */
void bindResource(Connection& conn, const std::string& host) {
    openStream(conn, host);
    conn.readUntilAny({"</stream:features>", "<stream:features/>"},
                      "stream features after SASL");
    conn.send("<iq type='set' id='bind1'>"
              "<bind xmlns='urn:ietf:params:xml:ns:xmpp-bind'/></iq>");
    const std::string result = conn.readUntil("</iq>", "resource bind result");
    if (result.find("<jid>") == std::string::npos) {
        throw std::runtime_error("xmpp: resource bind failed");
    }
}

std::string tunePresence(const std::string& artist, const std::string& title) {
    std::string stanza =
        "<presence><tune xmlns='http://jabber.org/protocol/tune'>";
    if (!artist.empty()) stanza += "<artist>" + xmlEscape(artist) + "</artist>";
    stanza += "<title>" + xmlEscape(title) + "</title>";
    stanza += "</tune></presence>";
    return stanza;
}

/* Полный best-effort проход: на любой ошибке — std::runtime_error("xmpp: …"). */
void sendTune(const Credentials& creds, const std::string& artist, const std::string& title) {
    Connection conn(creds.host, creds.port);
    openStream(conn, creds.host);
    readFeatures(conn, "stream features (SASL)");
    authenticate(conn, creds);
    bindResource(conn, creds.host);

    // available + XEP-0118 user-tune одним presence (для клиентов без PEP).
    conn.send("<presence/>");
    conn.send(tunePresence(artist, title));
    conn.send("</stream:stream>");
    conn.close();
}

class XmppBridge : public Mb::Addon {
public:
    std::string id() const override { return "org.musicbox.bridge.xmpp"; }

    std::string manifest() const override {
        return R"({
  "schema": 1,
  "abi": 3,
  "id": "org.musicbox.bridge.xmpp",
  "name": "XMPP bridge",
  "version": "0.2.0",
  "capabilities": ["bridge.xmpp"],
  "formSchema": {
    "type": "object",
    "properties": {
      "jid": {"type": "string"},
      "password": {"type": "string"},
      "host": {"type": "string"},
      "port": {"type": "integer", "default": 5222}
    }
  },
  "permissions": ["network"],
  "runtime": "shared",
  "defaultEnabled": false
})";
    }

    // Креды аддона из конфига в БД; пустые jid/password → лог-режим (test/mode).
    void configure(const std::string& config_json) override {
        if (config_json.empty()) return;
        const json config = json::parse(config_json);
        if (config.contains("jid") && config["jid"].is_string()) {
            jid_ = config["jid"].get<std::string>();
        }
        if (config.contains("password") && config["password"].is_string()) {
            password_ = config["password"].get<std::string>();
        }
        if (config.contains("host") && config["host"].is_string()) {
            host_ = config["host"].get<std::string>();
        }
        if (config.contains("port") && config["port"].is_number_integer()) {
            port_ = config["port"].get<int>();
        }
    }

    // {"type":"listen","activity":{...},"credentials":{"xmpp":{jid,password,host,port?}}}
    void notify(const std::string& event_json) override {
        const json event = json::parse(event_json);
        std::string artist;
        std::string title;
        if (event.contains("activity") && event["activity"].contains("object") &&
            event["activity"]["object"].is_object()) {
            const auto& object = event["activity"]["object"];
            title = object.value("name", "");
            if (object.contains("artist_credit") && object["artist_credit"].is_array() &&
                !object["artist_credit"].empty()) {
                artist = object["artist_credit"][0].value("name", "");
            }
        }
        if (title.empty()) return;

        // Креды из события (если ядро их передало) приоритетнее сохранённого конфига.
        Credentials creds{jid_, password_, host_, port_};
        if (event.contains("credentials") && event["credentials"].is_object() &&
            event["credentials"].contains("xmpp") &&
            event["credentials"]["xmpp"].is_object()) {
            const auto& xmpp = event["credentials"]["xmpp"];
            if (xmpp.contains("jid") && xmpp["jid"].is_string() &&
                !xmpp["jid"].get<std::string>().empty()) {
                creds.jid = xmpp["jid"].get<std::string>();
            }
            if (xmpp.contains("password") && xmpp["password"].is_string() &&
                !xmpp["password"].get<std::string>().empty()) {
                creds.password = xmpp["password"].get<std::string>();
            }
            if (xmpp.contains("host") && xmpp["host"].is_string() &&
                !xmpp["host"].get<std::string>().empty()) {
                creds.host = xmpp["host"].get<std::string>();
            }
            if (xmpp.contains("port") && xmpp["port"].is_number_integer()) {
                creds.port = xmpp["port"].get<int>();
            }
        }
        if (creds.host.empty()) creds.host = jidDomain(creds.jid);
        if (creds.port <= 0 || creds.port > 65535) creds.port = 5222;

        const std::string stanza = tunePresence(artist, title);

        // Без кредов сетевой транспорт не поднимаем: stanza — в лог ядра (E2E).
        if (creds.jid.empty() || creds.password.empty()) {
            log(0, "xmpp tune: " + stanza);
            return;
        }
        if (creds.host.empty()) {
            throw std::runtime_error("xmpp: host is not configured");
        }

        sendTune(creds, artist, title);
        log(0, "xmpp: sent tune for " + title);
    }

private:
    std::string jid_;
    std::string password_;
    std::string host_;
    int port_ = 5222;
};

}  // namespace

extern "C" __attribute__((visibility("default")))
const MbPluginV1* mbPluginEntry() {
    return Mb::Bridge<XmppBridge>::vtable();
}
