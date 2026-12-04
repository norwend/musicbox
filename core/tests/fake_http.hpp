#pragma once
// Fake-транспорт для юнит-тестов mbcore: заранее заданные ответы по URL.

#include "mbcore/http.hpp"

#include <map>
#include <string>
#include <utility>

namespace MBCore {

class FakeHttpClient final : public HttpClient {
public:
    explicit FakeHttpClient(std::map<std::string, HttpResponse> responses)
        : responses_(std::move(responses)) {}

    std::expected<HttpResponse, TransportError> send(const HttpRequest& request) override {
        ++requests;
        last = request;
        const auto it = responses_.find(request.url);
        if (it == responses_.end()) {
            return std::unexpected(TransportError{"no fake response for " + request.url});
        }
        return it->second;
    }

    int requests = 0;
    HttpRequest last{};

private:
    std::map<std::string, HttpResponse> responses_;
};

}  // namespace mbcore
