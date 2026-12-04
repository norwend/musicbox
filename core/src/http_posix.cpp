#include "mbcore/http_posix.hpp"

#include <array>
#include <cctype>
#include <optional>

#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

#include <charconv>
#include <cstring>

namespace mbcore {

namespace {

struct ParsedUrl {
    std::string host;
    std::string port{"80"};
    std::string target;
};

std::optional<ParsedUrl> parse_http_url(std::string_view url) {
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

bool write_all(int fd, std::string_view data) {
    while (!data.empty()) {
        const auto written = ::send(fd, data.data(), data.size(), MSG_NOSIGNAL);
        if (written <= 0) return false;
        data.remove_prefix(static_cast<std::size_t>(written));
    }
    return true;
}

std::optional<std::string> read_all(int fd) {
    std::string out;
    std::array<char, 64 * 1024> buffer{};
    for (;;) {
        const auto got = ::recv(fd, buffer.data(), buffer.size(), 0);
        if (got < 0) return std::nullopt;
        if (got == 0) break;
        out.append(buffer.data(), static_cast<std::size_t>(got));
    }
    return out;
}

HttpResponse parse_response(const std::string& raw) {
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
    const auto parsed = parse_http_url(request.url);
    if (!parsed) return std::unexpected(TransportError{"PosixHttpClient supports only http:// URLs"});

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* resolved = nullptr;
    if (getaddrinfo(parsed->host.c_str(), parsed->port.c_str(), &hints, &resolved) != 0 || !resolved) {
        return std::unexpected(TransportError{"getaddrinfo failed"});
    }

    int fd = -1;
    for (addrinfo* ai = resolved; ai != nullptr; ai = ai->ai_next) {
        fd = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) continue;
        if (::connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) break;
        ::close(fd);
        fd = -1;
    }
    freeaddrinfo(resolved);
    if (fd < 0) return std::unexpected(TransportError{"connect failed"});

    std::string wire = request.method + " " + parsed->target + " HTTP/1.1\r\n";
    wire += "Host: " + parsed->host + ":" + parsed->port + "\r\n";
    wire += "Connection: close\r\n";
    for (const auto& [name, value] : request.headers) wire += name + ": " + value + "\r\n";
    if (!request.body.empty()) wire += "Content-Length: " + std::to_string(request.body.size()) + "\r\n";
    wire += "\r\n";
    wire += request.body;

    if (!write_all(fd, wire)) {
        ::close(fd);
        return std::unexpected(TransportError{"send failed"});
    }
    auto raw = read_all(fd);
    ::close(fd);
    if (!raw) return std::unexpected(TransportError{"recv failed"});

    return parse_response(*raw);
}

}  // namespace mbcore
