#pragma once
// mbcore: HTTP-транспорт на POSIX-сокетах (Linux/Android, dev).
// Только http:// — TLS отдаётся платформе (iOS: URLSession; Android: OkHttp).

#include "http.hpp"

namespace mbcore {

class PosixHttpClient final : public HttpClient {
public:
    std::expected<HttpResponse, TransportError> send(const HttpRequest& request) override;
};

}  // namespace mbcore
