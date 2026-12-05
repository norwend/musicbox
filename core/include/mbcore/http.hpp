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
    // Значения стабильны, используются для ретраев в ApiClient.
    // 0 — generic; 1 — connect_timeout; 2 — send_timeout; 3 — recv_timeout;
    // 4 — dns; 5 — io (соединение закрыто/разорвано).
    int kind = 0;

    static constexpr int kGeneric = 0;
    static constexpr int kConnectTimeout = 1;
    static constexpr int kSendTimeout = 2;
    static constexpr int kRecvTimeout = 3;
    static constexpr int kDns = 4;
    static constexpr int kIo = 5;
};

class HttpClient {
public:
    virtual ~HttpClient() = default;
    virtual std::expected<HttpResponse, TransportError> send(const HttpRequest& request) = 0;
};

}  // namespace mbcore
