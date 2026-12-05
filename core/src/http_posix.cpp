#include "mbcore/http_posix.hpp"

#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <optional>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <charconv>
#include <cstring>
#include <string>
#include <string_view>

namespace MBCore {

namespace {

struct ParsedUrl {
    std::string host;
    std::string port{"80"};
    std::string target;
};

std::optional<ParsedUrl> parseHttpUrl(std::string_view url) {
    constexpr std::string_view prefix = "http://";
    if (!url.starts_with(prefix)) return std::nullopt;
    url.remove_prefix(prefix.size());
    const auto slash = url.find('/');
    const std::string_view authority = slash == std::string_view::npos ? url : url.substr(0, slash);
    ParsedUrl parsed;
    if (const auto colon = authority.rfind(':'); colon != std::string_view::npos) {
        parsed.host = std::string(authority.substr(0, colon));
        parsed.port = std::string(authority.substr(colon + 1));
    } else {
        parsed.host = std::string(authority);
    }
    parsed.target = slash == std::string_view::npos ? "/" : std::string(url.substr(slash));
    return parsed;
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(std::string s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.pop_back();
    return s;
}

std::optional<TransportError> writeAll(int fd, std::string_view data) {
    while (!data.empty()) {
        const auto written = ::send(fd, data.data(), data.size(), MSG_NOSIGNAL);
        if (written < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return TransportError{"send timeout", TransportError::kSendTimeout};
            }
            return TransportError{"send failed", TransportError::kIo};
        }
        if (written == 0) return TransportError{"send failed", TransportError::kIo};
        data.remove_prefix(static_cast<std::size_t>(written));
    }
    return std::nullopt;
}

std::expected<std::string, TransportError> readAll(int fd) {
    std::string out;
    std::array<char, 64 * 1024> buffer{};
    for (;;) {
        const auto got = ::recv(fd, buffer.data(), buffer.size(), 0);
        if (got < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                // Частичный ответ при таймауте не используем: это ошибка kind 3.
                return std::unexpected(
                    TransportError{"recv timeout", TransportError::kRecvTimeout});
            }
            return std::unexpected(TransportError{"recv failed", TransportError::kIo});
        }
        if (got == 0) break;  // штатный EOF — не ошибка
        out.append(buffer.data(), static_cast<std::size_t>(got));
    }
    return out;
}

HttpResponse parseResponse(const std::string& raw) {
    HttpResponse response;
    const auto header_end = raw.find("\r\n\r\n");
    const std::string header_part = header_end == std::string::npos ? raw : raw.substr(0, header_end);
    std::string body_part = header_end == std::string::npos ? std::string{} : raw.substr(header_end + 4);

    std::size_t line_start = 0;
    bool first = true;
    while (line_start < header_part.size()) {
        const auto line_end = header_part.find("\r\n", line_start);
        const auto end = line_end == std::string::npos ? header_part.size() : line_end;
        const std::string line = header_part.substr(line_start, end - line_start);
        if (first) {
            // "HTTP/1.1 206 Partial Content"
            const auto first_space = line.find(' ');
            if (first_space != std::string::npos) {
                const auto second_space = line.find(' ', first_space + 1);
                const auto code_text = line.substr(first_space + 1, second_space - first_space - 1);
                std::from_chars(code_text.data(), code_text.data() + code_text.size(), response.status);
            }
            first = false;
        } else {
            const auto colon = line.find(':');
            if (colon != std::string::npos) {
                response.headers[lower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
            }
        }
        if (line_end == std::string::npos) break;
        line_start = line_end + 2;
    }

    const auto transfer = response.header("transfer-encoding");
    if (transfer && lower(*transfer) == "chunked") {
        std::string decoded;
        std::size_t pos = 0;
        while (pos < body_part.size()) {
            const auto line_end = body_part.find("\r\n", pos);
            if (line_end == std::string::npos) break;
            std::size_t chunk_size = 0;
            std::from_chars(body_part.data() + pos, body_part.data() + line_end, chunk_size, 16);
            pos = line_end + 2;
            if (chunk_size == 0) break;
            if (pos + chunk_size > body_part.size()) break;
            decoded.append(body_part, pos, chunk_size);
            pos += chunk_size + 2;  // "\r\n" после чанка
        }
        body_part = std::move(decoded);
    }
    response.body = std::move(body_part);
    return response;
}

}  // namespace

std::expected<HttpResponse, TransportError> PosixHttpClient::send(const HttpRequest& request) {
    const auto parsed = parseHttpUrl(request.url);
    if (!parsed) return std::unexpected(TransportError{"PosixHttpClient supports only http:// URLs"});

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* resolved = nullptr;
    const int gai = getaddrinfo(parsed->host.c_str(), parsed->port.c_str(), &hints, &resolved);
    if (gai != 0) {
        return std::unexpected(
            TransportError{"dns: " + std::string(gai_strerror(gai)), TransportError::kDns});
    }
    if (!resolved) {
        return std::unexpected(TransportError{"dns: no addresses", TransportError::kDns});
    }

    // Неблокирующий connect с дедлайном: poll(POLLOUT) + SO_ERROR.
    int fd = -1;
    bool timed_out = false;
    for (addrinfo* ai = resolved; ai != nullptr; ai = ai->ai_next) {
        fd = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) continue;
        const int flags = ::fcntl(fd, F_GETFL, 0);
        if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
            ::close(fd);
            fd = -1;
            continue;
        }
        if (::connect(fd, ai->ai_addr, ai->ai_addrlen) != 0) {
            if (errno != EINPROGRESS) {
                ::close(fd);
                fd = -1;
                continue;
            }
            pollfd wait{};
            wait.fd = fd;
            wait.events = POLLOUT;
            int ready = ::poll(&wait, 1, static_cast<int>(connect_timeout_.count()));
            while (ready < 0 && errno == EINTR) {
                ready = ::poll(&wait, 1, static_cast<int>(connect_timeout_.count()));
            }
            if (ready == 0) {
                ::close(fd);
                fd = -1;
                timed_out = true;
                break;
            }
            if (ready < 0) {
                ::close(fd);
                fd = -1;
                continue;
            }
            int so_error = 0;
            socklen_t so_len = sizeof so_error;
            if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &so_len) < 0 ||
                so_error != 0) {
                ::close(fd);
                fd = -1;
                continue;
            }
        }
        // Восстанавливаем исходный (блокирующий) режим.
        if (::fcntl(fd, F_SETFL, flags) < 0) {
            ::close(fd);
            fd = -1;
            continue;
        }
        break;
    }
    freeaddrinfo(resolved);
    if (fd < 0) {
        return std::unexpected(TransportError{timed_out ? "connect timeout" : "connect failed",
                                             TransportError::kConnectTimeout});
    }

    // Таймауты send/recv на установленном соединении.
    timeval io_timeout{};
    io_timeout.tv_sec = static_cast<time_t>(io_timeout_.count() / 1000);
    io_timeout.tv_usec = static_cast<suseconds_t>((io_timeout_.count() % 1000) * 1000);
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &io_timeout, sizeof io_timeout);
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &io_timeout, sizeof io_timeout);

    std::string wire = request.method + " " + parsed->target + " HTTP/1.1\r\n";
    wire += "Host: " + parsed->host + ":" + parsed->port + "\r\n";
    wire += "Connection: close\r\n";
    for (const auto& [name, value] : request.headers) wire += name + ": " + value + "\r\n";
    if (!request.body.empty()) wire += "Content-Length: " + std::to_string(request.body.size()) + "\r\n";
    wire += "\r\n";
    wire += request.body;

    if (const auto error = writeAll(fd, wire)) {
        ::close(fd);
        return std::unexpected(*error);
    }
    auto raw = readAll(fd);
    ::close(fd);
    if (!raw) return std::unexpected(raw.error());

    return parseResponse(*raw);
}

}  // namespace mbcore
