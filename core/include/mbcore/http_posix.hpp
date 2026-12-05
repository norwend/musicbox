#pragma once
// mbcore: HTTP-транспорт на POSIX-сокетах (Linux/Android, dev).
// Только http:// — TLS отдаётся платформе (iOS: URLSession; Android: OkHttp).

#include "http.hpp"

#include <chrono>

namespace MBCore {

class PosixHttpClient final : public HttpClient {
public:
    // Дефолты сохраняют совместимость: PosixHttpClient() работает как раньше,
    // но операции ограничены по времени (BUG-1).
    explicit PosixHttpClient(std::chrono::milliseconds connectTimeout = std::chrono::seconds(10),
                             std::chrono::milliseconds ioTimeout = std::chrono::seconds(30))
        : connect_timeout_(connectTimeout), io_timeout_(ioTimeout) {}

    std::expected<HttpResponse, TransportError> send(const HttpRequest& request) override;

private:
    std::chrono::milliseconds connect_timeout_;
    std::chrono::milliseconds io_timeout_;
};

}  // namespace mbcore
