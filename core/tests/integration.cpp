// mbcore: интеграционный тест против живого musicbox-server.
//   MBCORE_BASE_URL=http://127.0.0.1:18080 MBCORE_TOKEN=musicbox-dev ./mbcore-integration

#include "mbcore/api.hpp"
#include "mbcore/http_posix.hpp"
#include "mbcore/library.hpp"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

int main() {
    const char* base = std::getenv("MBCORE_BASE_URL");
    const char* token = std::getenv("MBCORE_TOKEN");
    if (!base) {
        std::cerr << "MBCORE_BASE_URL is required\n";
        return 2;
    }
    const std::string token_value = token ? token : "";

    mbcore::PosixHttpClient http;
    mbcore::ApiClient api(http, base, token_value);
    mbcore::Library library(api);

    auto albums = api.albums("title");
    if (!albums) {
        std::cerr << "albums failed: " << albums.error().message << " (status " << albums.error().status << ")\n";
        return 1;
    }
    std::cout << "albums: " << albums->size() << "\n";
    if (albums->empty()) return 1;

    auto detail = api.album(albums->front().id);
    if (!detail) {
        std::cerr << "album failed: " << detail.error().message << "\n";
        return 1;
    }
    std::cout << "album '" << detail->album.title << "': " << detail->tracks.size() << " track(s)\n";
    if (detail->tracks.empty()) return 1;

    auto tracks = api.search("alpha");
    if (!tracks || tracks->empty()) {
        std::cerr << "search failed\n";
        return 1;
    }
    std::cout << "search 'alpha': " << tracks->size() << " track(s)\n";

    // Range-запрос через транспорт: 206 и ровно 100 байт.
    mbcore::HttpRequest request;
    request.url = api.stream_url(detail->tracks.front().id);
    request.headers["Range"] = "bytes=0-99";
    if (!token_value.empty()) request.headers["Authorization"] = "Bearer " + token_value;
    auto response = http.send(request);
    if (!response) {
        std::cerr << "stream failed: " << response.error().message << "\n";
        return 1;
    }
    if (response->status != 206 || response->body.size() != 100) {
        std::cerr << "stream: expected 206/100 bytes, got " << response->status << "/"
                  << response->body.size() << " bytes\n";
        return 1;
    }
    const auto content_range = response->header("content-range");
    if (!content_range || content_range->find("bytes 0-99/") == std::string::npos) {
        std::cerr << "stream: unexpected content-range: "
                  << (content_range ? *content_range : "(missing)") << "\n";
        return 1;
    }
    std::cout << "stream range: 206, " << response->body.size() << " bytes, " << *content_range << "\n";

    std::cout << "mbcore-integration: OK\n";
    return 0;
}
