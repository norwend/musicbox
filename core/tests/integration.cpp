// mbcore: интеграционный тест против живого musicbox-server.
//   MBCORE_BASE_URL=http://127.0.0.1:18080 MBCORE_TOKEN=musicbox-dev ./mbcore-integration

#include "mbcore/api.hpp"
#include "mbcore/capi.h"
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

    MBCore::PosixHttpClient http;
    MBCore::ApiClient api(http, base, token_value);
    MBCore::Library library(api);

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
    MBCore::HttpRequest request;
    request.url = api.streamUrl(detail->tracks.front().id);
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

    // ---- C-API (мост для Swift/JNI) ----
    MbcoreClient* client = mbcoreClientCreate(base, token_value.c_str());
    if (!client) {
        std::cerr << "capi: client_create failed\n";
        return 1;
    }
    char* c_json = nullptr;
    char* c_err = nullptr;
    int c_rc = mbcoreAlbums(client, "title", &c_json, &c_err);
    if (c_rc != MBCORE_OK || !c_json) {
        std::cerr << "capi: albums failed rc=" << c_rc << " err=" << (c_err ? c_err : "?") << "\n";
        return 1;
    }
    const std::string albumsJson(c_json);
    mbFree(c_json);
    if (albumsJson.find("\"items\"") == std::string::npos) {
        std::cerr << "capi: albums json has no items\n";
        return 1;
    }
    std::cout << "capi albums: " << albumsJson.size() << " bytes JSON\n";

    char* c_url = nullptr;
    c_rc = mbcoreStreamUrl(client, detail->tracks.front().id, &c_url, &c_err);
    if (c_rc != MBCORE_OK || !c_url) {
        std::cerr << "capi: streamUrl failed rc=" << c_rc << "\n";
        return 1;
    }
    const std::string streamUrl(c_url);
    mbFree(c_url);
    if (streamUrl.find("/api/v1/tracks/") == std::string::npos) {
        std::cerr << "capi: unexpected stream url " << streamUrl << "\n";
        return 1;
    }
    std::cout << "capi stream url: " << streamUrl << "\n";

    // Ошибочный токен → MBCORE_ERR_HTTP и текст ошибки.
    MbcoreClient* bad = mbcoreClientCreate(base, "wrong-token");
    char* bad_json = nullptr;
    char* bad_err = nullptr;
    c_rc = mbcoreAlbums(bad, "year", &bad_json, &bad_err);
    if (c_rc != MBCORE_ERR_HTTP || !bad_err) {
        std::cerr << "capi: expected HTTP error for bad token, got rc=" << c_rc << "\n";
        return 1;
    }
    std::cout << "capi bad-token error: rc=" << c_rc << " (" << bad_err << ")\n";
    mbFree(bad_err);
    mbcoreClientDestroy(bad);
    mbcoreClientDestroy(client);

    std::cout << "mbcore-integration: OK\n";
    return 0;
}
