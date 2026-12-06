#pragma once
// mbcore: HTTP-транспорт на POSIX-сокетах (Linux/Android, dev).
// Только http:// — TLS отдаётся платформе (iOS: URLSession; Android: OkHttp).

#include "http.hpp"

#include <chrono>

namespace MBCore {

class PosixHttpClient final : public HttpClient {
public:
    // BUG-1: операции ограничены по времени. BUG-19: дефолты сокращены (было 10/30 c) —
    // локальный сервер отвечает < 100 мс; ретрай в ApiClient остался только для
    // connect_timeout, поэтому одна заморозка ограничена ioTimeout (8 c).
    explicit PosixHttpClient(std::chrono::milliseconds connectTimeout = std::chrono::seconds(5),
                             std::chrono::milliseconds ioTimeout = std::chrono::seconds(8))
        : connect_timeout_(connectTimeout), io_timeout_(ioTimeout) {}

    std::expected<HttpResponse, TransportError> send(const HttpRequest& request) override;

private:
    std::chrono::milliseconds connect_timeout_;
    std::chrono::milliseconds io_timeout_;
};

}  // namespace mbcore
