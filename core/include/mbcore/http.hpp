#pragma once
// mbcore: HTTP-транспорт (абстракция).
// Платформа приносит реализацию: POSIX-сокеты (Linux/Android), URLSession (iOS).
// mbcore не знает о TLS — это забота транспорта.

#include <expected>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace MBCore {

struct HttpRequest {
    std::string method = "GET";
    std::string url;
    std::map<std::string, std::string> headers;
    std::string body;
};

struct HttpResponse {
    int status = 0;
    std::map<std::string, std::string, std::less<>> headers;
    std::string body;

    [[nodiscard]] bool ok() const { return status >= 200 && status < 300; }
    [[nodiscard]] std::optional<std::string> header(std::string_view name) const;
};

struct TransportError {
    std::string message;
};

class HttpClient {
public:
    virtual ~HttpClient() = default;
    virtual std::expected<HttpResponse, TransportError> send(const HttpRequest& request) = 0;
};

}  // namespace mbcore
