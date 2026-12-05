// mbcore: юнит-тесты MVP-API (tracks/playlists/providers, PATCH setEnabled,
// favorites/favoriteSet/playsRecent) + C-API.
// C-API создаёт PosixHttpClient внутри, поэтому для него — мини-HTTP-сервер на loopback.

#include "fake_http.hpp"
#include "mbcore/api.hpp"
#include "mbcore/capi.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace {

int g_failures = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK " #cond " failed\n"; \
            ++g_failures;                                                 \
        }                                                                 \
    } while (false)

MBCore::HttpResponse jsonResponse(std::string body, int status = 200) {
    MBCore::HttpResponse r;
    r.status = status;
    r.body = std::move(body);
    return r;
}

// Мини-HTTP-сервер на loopback (эфемерный порт): на каждый запрос responder
// получает сырой запрос (до конца заголовков) и возвращает (status, body).
class MiniServer {
public:
    using Responder = std::function<std::pair<int, std::string>(const std::string& request)>;

    explicit MiniServer(Responder responder) : responder_(std::move(responder)) {
        fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        CHECK(fd_ >= 0);
        int yes = 1;
        ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        CHECK(::bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0);
        CHECK(::listen(fd_, 4) == 0);
        socklen_t len = sizeof addr;
        ::getsockname(fd_, reinterpret_cast<sockaddr*>(&addr), &len);
        port_ = ntohs(addr.sin_port);
        thread_ = std::thread([this] { serve(); });
    }

    MiniServer(const MiniServer&) = delete;
    MiniServer& operator=(const MiniServer&) = delete;

    ~MiniServer() {
        stop_ = true;
        if (fd_ >= 0) {
            ::shutdown(fd_, SHUT_RDWR);
            ::close(fd_);
        }
        if (thread_.joinable()) thread_.join();
    }

    [[nodiscard]] int port() const { return port_; }

private:
    void serve() {
        while (!stop_) {
            sockaddr_in peer{};
            socklen_t len = sizeof peer;
            const int conn = ::accept(fd_, reinterpret_cast<sockaddr*>(&peer), &len);
            if (conn < 0) continue;
            std::string raw;
            char buffer[4096];
            while (!stop_ && raw.find("\r\n\r\n") == std::string::npos) {
                const auto got = ::recv(conn, buffer, sizeof buffer, 0);
                if (got <= 0) break;
                raw.append(buffer, static_cast<std::size_t>(got));
            }
            auto [status, body] = responder_(raw);
            std::string response = "HTTP/1.1 " + std::to_string(status) + " Mini\r\n";
            response += "Content-Type: application/json\r\n";
            response += "Connection: close\r\n";
            response += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
            response += body;
            ::send(conn, response.data(), response.size(), MSG_NOSIGNAL);
            ::close(conn);
        }
    }

    Responder responder_;
    int fd_ = -1;
    int port_ = 0;
    std::thread thread_;
    std::atomic<bool> stop_{false};
};

void testApiTracks() {
    MBCore::FakeHttpClient fake({
        {"http://x/api/v1/library/tracks",
         jsonResponse(R"({"items":[
            {"id":1,"album_id":1,"title":"Alpha","artist":"Test Artist","album":"Test Album","track_no":1,"duration":100,"format":"flac","playable_formats":["original","alac"],"cover_url":null},
            {"id":2,"album_id":1,"title":"Beta","artist":"Test Artist","album":"Test Album","track_no":2,"duration":200,"format":"mp3","playable_formats":["original"],"cover_url":null}
         ]})")},
    });
    MBCore::ApiClient api(fake, "http://x", "tok");
    auto tracks = api.tracks();
    CHECK(tracks.has_value());
    if (tracks) {
        CHECK(tracks->size() == 2);
        CHECK((*tracks)[0].title == "Alpha");
        CHECK((*tracks)[0].album_id == 1);
        CHECK((*tracks)[1].format == "mp3");
        CHECK((*tracks)[1].duration == 200);
        CHECK((*tracks)[0].playable_formats.size() == 2);
    }
    CHECK(fake.requests == 1);
    CHECK(fake.last.method == "GET");
    CHECK(fake.last.url == "http://x/api/v1/library/tracks");
    CHECK(fake.last.headers.contains("Authorization"));
}

void testApiPlaylists() {
    MBCore::FakeHttpClient fake({
        {"http://x/api/v1/playlists",
         jsonResponse(R"({"items":[
            {"id":1,"name":"Favourites","description":"best of","visibility":"private","track_count":2,"cover_url":null,"shared":false},
            {"id":2,"name":"Party","description":"","visibility":"public","track_count":0,"cover_url":null,"shared":true}
         ]})")},
    });
    MBCore::ApiClient api(fake, "http://x", "tok");
    auto playlists = api.playlists();
    CHECK(playlists.has_value());
    if (playlists) {
        CHECK(playlists->size() == 2);
        CHECK((*playlists)[0].id == "1");
        CHECK((*playlists)[0].name == "Favourites");
        CHECK((*playlists)[0].visibility == "private");
        CHECK((*playlists)[0].track_count == 2);
        CHECK((*playlists)[1].visibility == "public");
    }
}

void testApiProviders() {
    MBCore::FakeHttpClient fake({
        {"http://x/api/v1/providers",
         jsonResponse(R"({"items":[
            {"id":"org.musicbox.example.mock","name":"Mock","version":"1.2.3","status":"ready","enabled":true,"capabilities":["metadata.lookup","search"]},
            {"id":"org.musicbox.lrclib","name":"LRCLIB","version":"0.9","status":"ready","enabled":false,"capabilities":["metadata.lyrics"]}
         ]})")},
    });
    MBCore::ApiClient api(fake, "http://x", "tok");
    auto providers = api.providers();
    CHECK(providers.has_value());
    if (providers) {
        CHECK(providers->size() == 2);
        CHECK((*providers)[0].id == "org.musicbox.example.mock");
        CHECK((*providers)[0].version == "1.2.3");
        CHECK((*providers)[0].enabled);
        CHECK((*providers)[0].capabilities.size() == 2);
        CHECK(!(*providers)[1].enabled);
        CHECK((*providers)[1].capabilities.size() == 1);
        CHECK((*providers)[1].capabilities[0] == "metadata.lyrics");
    }
}

void testApiProviderSetEnabled() {
    MBCore::FakeHttpClient fake({
        {"http://x/api/v1/providers/org.x", jsonResponse(R"({"id":"org.x"})", 200)},
    });
    fake.patchResponse("http://x/api/v1/providers/org.x", jsonResponse("ok", 200));
    MBCore::ApiClient api(fake, "http://x", "tok");

    auto result = api.providerSetEnabled("org.x", false);
    CHECK(result.has_value());
    CHECK(fake.requests == 1);
    CHECK(fake.last.method == "PATCH");
    CHECK(fake.last.url == "http://x/api/v1/providers/org.x");
    CHECK(fake.last.body == R"({"enabled":false})");
    CHECK(fake.last.body.find("enabled") != std::string::npos);
    CHECK(fake.last.headers.contains("Content-Type"));

    // HTTP 500 → ошибка со статусом.
    fake.patchResponse("http://x/api/v1/providers/org.y", jsonResponse("boom", 500));
    auto bad = api.providerSetEnabled("org.y", true);
    CHECK(!bad.has_value());
    if (!bad) CHECK(bad.error().status == 500);
}

void testApiFavorites() {
    MBCore::FakeHttpClient fake({
        {"http://x/api/v1/favorites",
         jsonResponse(R"({
            "tracks":[{"id":1,"album_id":1,"title":"Alpha","artist":"Test Artist","album":"Test Album","track_no":1,"duration":100,"format":"flac","playable_formats":["original"],"cover_url":null}],
            "albums":[{"id":1,"title":"Test Album","artist":"Test Artist","year":2020,"genre":"rock","track_count":3,"cover_url":null}],
            "playlists":[{"id":1,"name":"Favourites","description":"","visibility":"private","track_count":2,"cover_url":null,"shared":false}]
         })")},
    });
    MBCore::ApiClient api(fake, "http://x", "tok");
    auto favs = api.favorites();
    CHECK(favs.has_value());
    if (favs) {
        CHECK(favs->tracks.size() == 1);
        CHECK(favs->tracks[0].title == "Alpha");
        CHECK(favs->tracks[0].duration == 100);
        CHECK(favs->albums.size() == 1);
        CHECK(favs->albums[0].title == "Test Album");
        CHECK(favs->albums[0].year == 2020);
        CHECK(favs->albums[0].track_count == 3);
        CHECK(favs->playlists.size() == 1);
        CHECK(favs->playlists[0].id == "1");
        CHECK(favs->playlists[0].name == "Favourites");
        CHECK(favs->playlists[0].track_count == 2);
    }
    CHECK(fake.requests == 1);
    CHECK(fake.last.method == "GET");
    CHECK(fake.last.url == "http://x/api/v1/favorites");
}

void testApiFavoriteSet() {
    MBCore::FakeHttpClient fake({});
    fake.methodResponse("POST", "http://x/api/v1/tracks/1/favorite", jsonResponse("", 204));
    fake.methodResponse("DELETE", "http://x/api/v1/tracks/1/favorite", jsonResponse("", 204));
    fake.methodResponse("POST", "http://x/api/v1/library/albums/7/favorite",
                        jsonResponse("", 204));
    fake.methodResponse("POST", "http://x/api/v1/playlists/9/favorite", jsonResponse("", 204));
    MBCore::ApiClient api(fake, "http://x", "tok");

    auto on = api.favoriteSet("track", "1", true);
    CHECK(on.has_value());
    CHECK(fake.requests == 1);
    CHECK(fake.last.method == "POST");
    CHECK(fake.last.url == "http://x/api/v1/tracks/1/favorite");
    CHECK(fake.last.body.empty());
    CHECK(fake.last.headers.contains("Authorization"));

    auto off = api.favoriteSet("track", "1", false);
    CHECK(off.has_value());
    CHECK(fake.requests == 2);
    CHECK(fake.last.method == "DELETE");
    CHECK(fake.last.url == "http://x/api/v1/tracks/1/favorite");
    CHECK(fake.last.body.empty());

    CHECK(api.favoriteSet("album", "7", true).has_value());
    CHECK(fake.requests == 3);
    CHECK(fake.last.method == "POST");
    CHECK(fake.last.url == "http://x/api/v1/library/albums/7/favorite");

    CHECK(api.favoriteSet("playlist", "9", true).has_value());
    CHECK(fake.requests == 4);
    CHECK(fake.last.method == "POST");
    CHECK(fake.last.url == "http://x/api/v1/playlists/9/favorite");

    // Неизвестный kind → ошибка без сетевого запроса.
    auto bad = api.favoriteSet("artist", "1", true);
    CHECK(!bad.has_value());
    CHECK(fake.requests == 4);

    // Серверная ошибка пробрасывается со статусом.
    fake.methodResponse("POST", "http://x/api/v1/tracks/2/favorite", jsonResponse("boom", 404));
    auto gone = api.favoriteSet("track", "2", true);
    CHECK(!gone.has_value());
    if (!gone) CHECK(gone.error().status == 404);
}

void testApiPlaysRecent() {
    MBCore::FakeHttpClient fake({
        {"http://x/api/v1/plays/recent?limit=5",
         jsonResponse(R"({"items":[
            {"track":{"id":1,"album_id":1,"title":"Alpha","artist":"Test Artist","album":"Test Album","track_no":1,"duration":100,"format":"flac","playable_formats":["original"],"cover_url":null},
             "played_at":"2024-01-02 03:04:05"}
         ]})")},
    });
    MBCore::ApiClient api(fake, "http://x", "tok");
    auto recent = api.playsRecent(5);
    CHECK(recent.has_value());
    if (recent) {
        CHECK(recent->size() == 1);
        CHECK((*recent)[0].track.id == 1);
        CHECK((*recent)[0].track.title == "Alpha");
        CHECK((*recent)[0].played_at == "2024-01-02 03:04:05");
    }
    CHECK(fake.requests == 1);
    CHECK(fake.last.method == "GET");
    CHECK(fake.last.url == "http://x/api/v1/plays/recent?limit=5");
}

// ---- C-API: mbcoreClientCreate внутри создаёт PosixHttpClient → мини-сервер ----

void testCapiMvp() {
    MiniServer server([](const std::string& request) -> std::pair<int, std::string> {
        if (request.find("Bearer good-token") == std::string::npos) {
            return {401, R"({"error":"bad token"})"};
        }
        if (request.starts_with("GET /api/v1/library/tracks")) {
            return {200, R"({"items":[{"id":1,"album_id":1,"title":"Alpha","artist":"Test Artist","album":"Test Album","track_no":1,"duration":100,"format":"flac","playable_formats":["original"],"cover_url":null}]})"};
        }
        if (request.starts_with("GET /api/v1/playlists")) {
            return {200, R"({"items":[{"id":1,"name":"Favourites","description":"","visibility":"private","track_count":2,"cover_url":null,"shared":false}]})"};
        }
        if (request.starts_with("GET /api/v1/providers")) {
            return {200, R"({"items":[{"id":"org.x","name":"X","version":"1.0","status":"ready","enabled":true,"capabilities":["a"]}]})"};
        }
        if (request.starts_with("GET /api/v1/favorites")) {
            return {200, R"({
                "tracks":[{"id":1,"album_id":1,"title":"Alpha","artist":"Test Artist","album":"Test Album","track_no":1,"duration":100,"format":"flac","playable_formats":["original"],"cover_url":null}],
                "albums":[{"id":1,"title":"Test Album","artist":"Test Artist","year":2020,"genre":"rock","track_count":3,"cover_url":null}],
                "playlists":[{"id":1,"name":"Favourites","description":"","visibility":"private","track_count":2,"cover_url":null,"shared":false}]
            })"};
        }
        if (request.starts_with("GET /api/v1/plays/recent")) {
            return {200, R"({"items":[{"track":{"id":1,"album_id":1,"title":"Alpha","artist":"Test Artist","album":"Test Album","track_no":1,"duration":100,"format":"flac","playable_formats":["original"],"cover_url":null},"played_at":"2024-01-02 03:04:05"}]})"};
        }
        if (request.starts_with("POST /api/v1/tracks/1/favorite")) {
            return {204, ""};
        }
        return {200, R"({"status":"updated"})"};
    });

    const std::string base = "http://127.0.0.1:" + std::to_string(server.port()) + "/";
    MbcoreClient* client = mbcoreClientCreate(base.c_str(), "good-token");
    CHECK(client != nullptr);

    char* err = nullptr;

    char* providers = mbcoreProviders(client, &err);
    CHECK(providers != nullptr);
    CHECK(err == nullptr);
    if (providers) {
        const std::string text(providers);
        CHECK(text.find("\"items\"") != std::string::npos);
        CHECK(text.find("\"id\"") != std::string::npos);
        CHECK(text.find("org.x") != std::string::npos);
        CHECK(text.find("\"capabilities\"") != std::string::npos);
        mbFree(providers);
    }

    char* tracks = mbcoreTracks(client, &err);
    CHECK(tracks != nullptr);
    if (tracks) {
        const std::string text(tracks);
        CHECK(text.find("\"items\"") != std::string::npos);
        CHECK(text.find("Alpha") != std::string::npos);
        mbFree(tracks);
    }

    char* playlists = mbcorePlaylists(client, &err);
    CHECK(playlists != nullptr);
    if (playlists) {
        const std::string text(playlists);
        CHECK(text.find("Favourites") != std::string::npos);
        CHECK(text.find("\"track_count\":2") != std::string::npos);
        mbFree(playlists);
    }

    char* updated = mbcoreProviderSetEnabled(client, "org.x", 0, &err);
    CHECK(updated != nullptr);
    CHECK(err == nullptr);
    if (updated) {
        CHECK(std::string(updated).find("\"status\":\"updated\"") != std::string::npos);
        mbFree(updated);
    }

    char* favs = mbcoreFavorites(client, &err);
    CHECK(favs != nullptr);
    CHECK(err == nullptr);
    if (favs) {
        const std::string text(favs);
        CHECK(text.find("\"tracks\"") != std::string::npos);
        CHECK(text.find("Alpha") != std::string::npos);
        CHECK(text.find("\"albums\"") != std::string::npos);
        CHECK(text.find("\"playlists\"") != std::string::npos);
        CHECK(text.find("Favourites") != std::string::npos);
        mbFree(favs);
    }

    char* fav_set = mbcoreFavoriteSet(client, "track", "1", 1, &err);
    CHECK(fav_set != nullptr);
    CHECK(err == nullptr);
    if (fav_set) {
        CHECK(std::string(fav_set).find("\"status\":\"updated\"") != std::string::npos);
        mbFree(fav_set);
    }

    char* recent = mbcorePlaysRecent(client, 20, &err);
    CHECK(recent != nullptr);
    CHECK(err == nullptr);
    if (recent) {
        const std::string text(recent);
        CHECK(text.find("\"items\"") != std::string::npos);
        CHECK(text.find("Alpha") != std::string::npos);
        CHECK(text.find("\"played_at\"") != std::string::npos);
        mbFree(recent);
    }

    // Неверный токен → NULL + текст ошибки в out_err.
    MbcoreClient* bad = mbcoreClientCreate(base.c_str(), "wrong-token");
    CHECK(bad != nullptr);
    char* bad_err = nullptr;
    char* bad_json = mbcoreProviderSetEnabled(bad, "org.x", 1, &bad_err);
    CHECK(bad_json == nullptr);
    CHECK(bad_err != nullptr);
    if (bad_err) mbFree(bad_err);

    mbcoreClientDestroy(bad);
    mbcoreClientDestroy(client);
}

}  // namespace

int main() {
    testApiTracks();
    testApiPlaylists();
    testApiProviders();
    testApiProviderSetEnabled();
    testApiFavorites();
    testApiFavoriteSet();
    testApiPlaysRecent();
    testCapiMvp();

    if (g_failures == 0) {
        std::cout << "mbcore-mvp-tests: all checks passed\n";
        return 0;
    }
    std::cerr << "mbcore-mvp-tests: " << g_failures << " check(s) failed\n";
    return 1;
}
