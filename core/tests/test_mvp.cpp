// mbcore: юнит-тесты MVP-API (tracks/playlists/providers, PATCH setEnabled,
// favorites/favoriteSet/playsRecent, profile/profileSet) + C-API.
// C-API создаёт PosixHttpClient внутри, поэтому для него — мини-HTTP-сервер на loopback.

#include "fake_http.hpp"
#include "mbcore/api.hpp"
#include "mbcore/capi.h"

#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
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
            // Читаем заголовки и тело по Content-Length (тело PATCH нужно для
            // проверок; иначе close() с непрочитанным телом шлёт RST).
            while (!stop_) {
                const auto header_end = raw.find("\r\n\r\n");
                if (header_end != std::string::npos) {
                    std::size_t content_length = 0;
                    const auto cl = raw.find("Content-Length:");
                    if (cl != std::string::npos && cl < header_end) {
                        constexpr std::size_t prefix_len = std::strlen("Content-Length:");
                        const auto value_end = raw.find("\r\n", cl);
                        if (value_end != std::string::npos) {
                            try {
                                content_length = std::stoul(
                                    raw.substr(cl + prefix_len, value_end - (cl + prefix_len)));
                            } catch (...) {
                                content_length = 0;
                            }
                        }
                    }
                    if (raw.size() >= header_end + 4 + content_length) break;
                }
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
         jsonResponse(R"([
            {"id":1,"name":"Favourites","description":"best of","visibility":"private","track_count":2,"cover_url":null,"shared":false},
            {"id":2,"name":"Party","description":"","visibility":"public","track_count":0,"cover_url":null,"shared":true}
         ])")},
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

void testApiProfile() {
    MBCore::FakeHttpClient fake({
        {"http://x/api/v1/profile",
         jsonResponse(
             R"({"display_name":"DJ Me","actor":"me","instance":"music.example.test"})")},
    });
    MBCore::ApiClient api(fake, "http://x", "tok");
    auto profile = api.profile();
    CHECK(profile.has_value());
    if (profile) {
        CHECK(profile->display_name == "DJ Me");
        CHECK(profile->actor == "me");
        CHECK(profile->instance == "music.example.test");
    }
    CHECK(fake.requests == 1);
    CHECK(fake.last.method == "GET");
    CHECK(fake.last.url == "http://x/api/v1/profile");
    CHECK(fake.last.headers.contains("Authorization"));

    // 500 → ошибка со статусом.
    MBCore::FakeHttpClient broken({{"http://x/api/v1/profile", jsonResponse("boom", 500)}});
    MBCore::ApiClient api2(broken, "http://x", "tok");
    auto bad = api2.profile();
    CHECK(!bad.has_value());
    if (!bad) CHECK(bad.error().status == 500);
}

void testApiProfileSet() {
    // methodResponse — ловушка именно на PATCH: проверяем тело и Content-Type.
    MBCore::FakeHttpClient fake({});
    fake.methodResponse(
        "PATCH", "http://x/api/v1/profile",
        jsonResponse(R"({"display_name":"X","actor":"me","instance":"music.example.test"})"));
    MBCore::ApiClient api(fake, "http://x", "tok");

    auto result = api.profileSet("X");
    CHECK(result.has_value());
    if (result) {
        CHECK(result->display_name == "X");
        CHECK(result->actor == "me");
        CHECK(result->instance == "music.example.test");
    }
    CHECK(fake.requests == 1);
    CHECK(fake.last.method == "PATCH");
    CHECK(fake.last.url == "http://x/api/v1/profile");
    CHECK(fake.last.body == R"({"display_name":"X"})");
    CHECK(fake.last.headers.contains("Authorization"));
    CHECK(fake.last.headers.contains("Content-Type"));

    // HTTP 500 → ошибка со статусом.
    fake.methodResponse("PATCH", "http://x/api/v1/profile", jsonResponse("boom", 500));
    auto bad = api.profileSet("Y");
    CHECK(!bad.has_value());
    if (!bad) CHECK(bad.error().status == 500);
    CHECK(fake.requests == 2);
    CHECK(fake.last.body == R"({"display_name":"Y"})");
}

void testApiUpload() {
    MBCore::FakeHttpClient fake({});
    fake.methodResponse("POST", "http://x/api/v1/upload",
                       jsonResponse(R"({"id":"job-7","status":"queued"})", 202));
    MBCore::ApiClient api(fake, "http://x", "tok");

    // Сырые байты FLAC-файла: внутри \0 и не-ASCII — тело multipart их не трогает.
    std::string data = "fLaC";
    data.push_back('\0');
    data += "\x01\x02\xFFraw-flac-bytes";

    auto result = api.upload("song.flac", data);
    CHECK(result.has_value());
    if (result) {
        CHECK(result->id == "job-7");
        CHECK(result->status == "queued");
    }
    CHECK(fake.requests == 1);
    CHECK(fake.last.method == "POST");
    CHECK(fake.last.url == "http://x/api/v1/upload");
    CHECK(fake.last.headers.contains("Authorization"));
    CHECK(fake.last.headers.contains("Accept"));

    // Content-Type: multipart/form-data с boundary.
    const auto ctype = fake.last.headers.find("Content-Type");
    CHECK(ctype != fake.last.headers.end());
    const std::string ctype_value = ctype != fake.last.headers.end() ? ctype->second : "";
    const std::string boundary_prefix = "multipart/form-data; boundary=";
    CHECK(ctype_value.find(boundary_prefix) != std::string::npos);
    const std::string boundary = ctype_value.substr(boundary_prefix.size());
    CHECK(boundary.starts_with("mbcore-"));

    // Тело: части "files", filename и байты как есть; рамки с boundary.
    const std::string& body = fake.last.body;
    CHECK(body.find("name=\"files\"") != std::string::npos);
    CHECK(body.find("filename=\"song.flac\"") != std::string::npos);
    CHECK(body.find("Content-Type: application/octet-stream") != std::string::npos);
    CHECK(body.find(data) != std::string::npos);
    CHECK(body.starts_with("--" + boundary + "\r\n"));
    CHECK(body.ends_with("\r\n--" + boundary + "--\r\n"));
    CHECK(body.find("Content-Disposition: form-data") != std::string::npos);

    // filename с путём передаётся как есть — санитизирует сервер.
    auto pathed = api.upload("dir/song.flac", "x");
    CHECK(pathed.has_value());
    CHECK(fake.last.body.find("filename=\"dir/song.flac\"") != std::string::npos);

    // Ошибка сервера (400) пробрасывается со статусом.
    fake.methodResponse("POST", "http://x/api/v1/upload", jsonResponse("no files", 400));
    auto bad = api.upload("a.flac", "x");
    CHECK(!bad.has_value());
    if (!bad) CHECK(bad.error().status == 400);
}

void testApiJob() {
    MBCore::FakeHttpClient fake({
        // result — объект: сохраняется сырым JSON; log — массив строк.
        {"http://x/api/v1/jobs/job-7",
         jsonResponse(R"({"id":"job-7","kind":"upload","status":"done","progress":100,
            "log":["saved 1 file(s), imported 1"],
            "result":{"saved":1,"saved_bytes":42,"imported":1}})", 200)},
        // result — строка.
        {"http://x/api/v1/jobs/job-8",
         jsonResponse(R"({"id":"job-8","kind":"import:url","status":"failed","progress":20,
            "log":[],"result":"download failed","error":"403 Forbidden"})", 200)},
        // result отсутствует; id с символами → urlEncode в пути.
        {"http://x/api/v1/jobs/job%20x%2Fy",
         jsonResponse(R"({"id":"job x/y","kind":"upload","status":"queued","progress":0,"log":[]})",
                      200)},
    });
    MBCore::ApiClient api(fake, "http://x", "tok");

    auto done = api.job("job-7");
    CHECK(done.has_value());
    if (done) {
        CHECK(done->id == "job-7");
        CHECK(done->kind == "upload");
        CHECK(done->status == "done");
        CHECK(done->progress == 100);
        CHECK(done->log.size() == 1);
        CHECK(done->log[0] == "saved 1 file(s), imported 1");
        CHECK(done->error.empty());
        const auto parsed = nlohmann::json::parse(done->result_json);
        CHECK(parsed.is_object());
        CHECK(parsed["saved"] == 1);
        CHECK(parsed["saved_bytes"] == 42);
        CHECK(parsed["imported"] == 1);
    }
    CHECK(fake.last.method == "GET");
    CHECK(fake.last.url == "http://x/api/v1/jobs/job-7");

    auto failed = api.job("job-8");
    CHECK(failed.has_value());
    if (failed) {
        CHECK(failed->status == "failed");
        CHECK(failed->progress == 20);
        CHECK(failed->log.empty());
        CHECK(failed->result_json == "download failed");
        CHECK(failed->error == "403 Forbidden");
    }

    // id с пробелом и слэшем → /api/v1/jobs/job%20x%2Fy.
    auto queued = api.job("job x/y");
    CHECK(queued.has_value());
    if (queued) {
        CHECK(queued->id == "job x/y");
        CHECK(queued->status == "queued");
        CHECK(queued->progress == 0);
        CHECK(queued->result_json.empty());
        CHECK(queued->log.empty());
    }
    CHECK(fake.last.url == "http://x/api/v1/jobs/job%20x%2Fy");
    CHECK(fake.requests == 3);

    // 404 → ошибка со статусом.
    MBCore::FakeHttpClient missing({});
    MBCore::ApiClient api2(missing, "http://x", "tok");
    auto gone = api2.job("job-404");
    CHECK(!gone.has_value());
    CHECK(gone.error().status == 0);  // транспортная ошибка: нет ответа в фейке
}

// ---- C-API: mbcoreClientCreate внутри создаёт PosixHttpClient → мини-сервер ----

void testCapiMvp() {
    std::string captured_upload;         // сырой POST /api/v1/upload (заголовки запроса)
    std::string captured_job_get;        // сырой GET /api/v1/jobs/job-9
    std::string captured_profile_patch;  // сырой PATCH /api/v1/profile (заголовки+тело)
    MiniServer server([&](const std::string& request) -> std::pair<int, std::string> {
        if (request.find("Bearer good-token") == std::string::npos) {
            return {401, R"({"error":"bad token"})"};
        }
        if (request.starts_with("POST /api/v1/upload")) {
            captured_upload = request;
            return {202, R"({"id":"job-9","status":"queued"})"};
        }
        if (request.starts_with("GET /api/v1/jobs/job-9")) {
            captured_job_get = request;
            return {200, R"({"id":"job-9","kind":"upload","status":"done","progress":100,
                "log":["saved 1 file(s), imported 1"],
                "result":{"saved":1,"saved_bytes":3,"imported":1}})"};
        }
        if (request.starts_with("GET /api/v1/library/tracks")) {
            return {200, R"({"items":[{"id":1,"album_id":1,"title":"Alpha","artist":"Test Artist","album":"Test Album","track_no":1,"duration":100,"format":"flac","playable_formats":["original"],"cover_url":null}]})"};
        }
        if (request.starts_with("GET /api/v1/playlists")) {
            return {200, R"([{"id":1,"name":"Favourites","description":"","visibility":"private","track_count":2,"cover_url":null,"shared":false}])"};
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
        if (request.starts_with("GET /api/v1/profile")) {
            return {200,
                    R"({"display_name":"DJ Me","actor":"me","instance":"music.example.test"})"};
        }
        if (request.starts_with("PATCH /api/v1/profile")) {
            captured_profile_patch = request;
            return {200,
                    R"({"display_name":"DJ Test","actor":"me","instance":"music.example.test"})"};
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

    char* profile = mbcoreProfile(client, &err);
    CHECK(profile != nullptr);
    CHECK(err == nullptr);
    if (profile) {
        const std::string text(profile);
        CHECK(text.find("\"display_name\":\"DJ Me\"") != std::string::npos);
        CHECK(text.find("\"actor\":\"me\"") != std::string::npos);
        CHECK(text.find("\"instance\":\"music.example.test\"") != std::string::npos);
        mbFree(profile);
    }

    char* profile_set = mbcoreProfileSet(client, "DJ Test", &err);
    CHECK(profile_set != nullptr);
    CHECK(err == nullptr);
    if (profile_set) {
        CHECK(std::string(profile_set).find("\"status\":\"updated\"") != std::string::npos);
        mbFree(profile_set);
    }
    CHECK(captured_profile_patch.find("PATCH /api/v1/profile") != std::string::npos);
    CHECK(captured_profile_patch.find("\"display_name\":\"DJ Test\"") != std::string::npos);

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

    // upload: data_len = 0 → пустой файл, но multipart-рамки и заголовки на месте.
    char* up = mbcoreUpload(client, "empty.bin", "", 0, &err);
    CHECK(up != nullptr);
    CHECK(err == nullptr);
    if (up) {
        const std::string text(up);
        CHECK(text.find("\"id\":\"job-9\"") != std::string::npos);
        CHECK(text.find("\"status\":\"queued\"") != std::string::npos);
        mbFree(up);
    }
    CHECK(captured_upload.find("POST /api/v1/upload") != std::string::npos);
    CHECK(captured_upload.find("Content-Type: multipart/form-data; boundary=mbcore-") !=
          std::string::npos);
    CHECK(captured_upload.find("Content-Length:") != std::string::npos);

    // job: passthrough с log и result-объектом (как у сервера).
    char* job = mbcoreJobGet(client, "job-9", &err);
    CHECK(job != nullptr);
    CHECK(err == nullptr);
    if (job) {
        const std::string text(job);
        CHECK(text.find("\"status\":\"done\"") != std::string::npos);
        CHECK(text.find("\"progress\":100") != std::string::npos);
        CHECK(text.find("\"log\":[\"saved 1 file(s), imported 1\"]") != std::string::npos);
        CHECK(text.find("\"result\":{") != std::string::npos);
        CHECK(text.find("\"saved\":1") != std::string::npos);
        mbFree(job);
    }
    CHECK(captured_job_get.find("GET /api/v1/jobs/job-9") != std::string::npos);

    // NULL display_name → NULL + текст ошибки (без сетевого запроса).
    char* profile_no_name = mbcoreProfileSet(client, nullptr, &err);
    CHECK(profile_no_name == nullptr);
    CHECK(err != nullptr);
    if (err) {
        mbFree(err);
        err = nullptr;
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

// U2/U3/U4/U7: кэш избранного + optimistic toggle, seed-рекомендации, обложка
// с дисковым кэшем, scrobble — через C-API на MiniServer.
void testCapiFavoritesAndExtras() {
    bool track1_fav = true;
    bool fail_toggle = false;
    MiniServer server([&](const std::string& request) -> std::pair<int, std::string> {
        if (request.find("Bearer good-token") == std::string::npos) {
            return {401, R"({"error":"bad token"})"};
        }
        if (request.starts_with("GET /api/v1/favorites")) {
            const std::string tracks = track1_fav
                ? R"([{"id":1,"album_id":1,"title":"Alpha","artist":"A","album":"Alb","track_no":1,"duration":100,"format":"flac","playable_formats":["original"],"cover_url":null}])"
                : R"([])";
            return {200, R"({"tracks":)" + tracks + R"(,"albums":[],"playlists":[]})"};
        }
        if (request.starts_with("POST /api/v1/tracks/1/favorite")) {
            if (fail_toggle) return {500, R"({"error":"boom"})"};
            track1_fav = true;
            return {204, ""};
        }
        if (request.starts_with("DELETE /api/v1/tracks/1/favorite")) {
            track1_fav = false;
            return {204, ""};
        }
        if (request.starts_with("GET /api/v1/library/tracks")) {
            return {200, R"({"items":[{"id":1,"album_id":1,"title":"Alpha","artist":"A","album":"Alb","track_no":1,"duration":100,"format":"flac","playable_formats":["original"],"cover_url":null}]})"};
        }
        if (request.starts_with("GET /api/v1/recommendations")) {
            return {200, R"({"items":[{"source":"lastfm","track":"Similar One","artist":"A","reason":"similar","actions":[]}]})"};
        }
        if (request.starts_with("GET /api/v1/artwork/404")) {
            return {404, R"({"error":"not found"})"};
        }
        if (request.starts_with("GET /api/v1/artwork/500")) {
            return {500, R"({"error":"boom"})"};
        }
        if (request.starts_with("GET /api/v1/artwork/5")) {
            return {200, std::string("\xff\xd8\xffstub-jpeg", 12)};
        }
        if (request.starts_with("POST /api/v1/tracks/1/scrobble")) {
            return {202, R"({"scrobbled":true,"providers":["lastfm"],"errors":[]})"};
        }
        return {200, R"({"status":"updated"})"};
    });

    const std::string base = "http://127.0.0.1:" + std::to_string(server.port()) + "/";
    MbcoreClient* client = mbcoreClientCreate(base.c_str(), "good-token");
    CHECK(client != nullptr);
    char* err = nullptr;

    // U2: кэш избранного.
    char* favs = mbcoreFavoritesCached(client, &err);
    CHECK(favs != nullptr);
    CHECK(err == nullptr);
    if (favs) {
        CHECK(std::string(favs).find("Alpha") != std::string::npos);
        mbFree(favs);
    }

    int is_fav = -1;
    CHECK(mbcoreIsFavorite(client, "track", "1", &is_fav, &err) == MBCORE_OK);
    CHECK(is_fav == 1);

    // Toggle off → сервер подтверждает, кэш resync.
    char* off = mbcoreFavoriteToggle(client, "track", "1", 0, &err);
    CHECK(off != nullptr);
    CHECK(err == nullptr);
    if (off) mbFree(off);
    CHECK(mbcoreIsFavorite(client, "track", "1", &is_fav, &err) == MBCORE_OK);
    CHECK(is_fav == 0);

    // Toggle on при ошибке сервера → откат кэша.
    fail_toggle = true;
    char* failed = mbcoreFavoriteToggle(client, "track", "1", 1, &err);
    CHECK(failed == nullptr);
    CHECK(err != nullptr);
    if (err) { mbFree(err); err = nullptr; }
    CHECK(mbcoreIsFavorite(client, "track", "1", &is_fav, &err) == MBCORE_OK);
    CHECK(is_fav == 0);

    // U3: seed-рекомендации по библиотеке.
    char* recs = mbcoreRecommendationsForLibrary(client, 3, &err);
    CHECK(recs != nullptr);
    CHECK(err == nullptr);
    if (recs) {
        CHECK(std::string(recs).find("Similar One") != std::string::npos);
        mbFree(recs);
    }

    // U4: обложка с дисковым кэшем.
    const auto art_dir = std::filesystem::temp_directory_path() / "mbcore-art-test";
    std::error_code rm_ec;
    std::filesystem::remove_all(art_dir, rm_ec);
    char* art = mbcoreArtworkFetch(client, "5", art_dir.c_str(), &err);
    CHECK(art != nullptr);
    CHECK(err == nullptr);
    if (art) {
        CHECK(std::string(art).find("\"cached\":false") != std::string::npos);
        mbFree(art);
    }
    CHECK(std::filesystem::exists(art_dir / "5.jpg"));
    char* art2 = mbcoreArtworkFetch(client, "5", art_dir.c_str(), &err);
    CHECK(art2 != nullptr);
    if (art2) {
        CHECK(std::string(art2).find("\"cached\":true") != std::string::npos);
        mbFree(art2);
    }
    std::filesystem::remove_all(art_dir, rm_ec);

    // BUG-5 C1: HTTP ≠ 2xx → NULL+out_err, cacheDir и файл {id}.jpg не создаются.
    const auto miss_dir = std::filesystem::temp_directory_path() / "mbcore-art-missing-test";
    std::filesystem::remove_all(miss_dir, rm_ec);
    char* missing = mbcoreArtworkFetch(client, "404", miss_dir.c_str(), &err);
    CHECK(missing == nullptr);
    CHECK(err != nullptr);
    if (err) { mbFree(err); err = nullptr; }
    CHECK(!std::filesystem::exists(miss_dir));
    CHECK(!std::filesystem::exists(miss_dir / "404.jpg"));

    char* server_error = mbcoreArtworkFetch(client, "500", miss_dir.c_str(), &err);
    CHECK(server_error == nullptr);
    CHECK(err != nullptr);
    if (err) { mbFree(err); err = nullptr; }
    CHECK(!std::filesystem::exists(miss_dir));
    CHECK(!std::filesystem::exists(miss_dir / "500.jpg"));
    std::filesystem::remove_all(miss_dir, rm_ec);

    // U7: scrobble.
    char* scrobble = mbcoreScrobble(client, 1, "complete", 4.0, 4.0, &err);
    CHECK(scrobble != nullptr);
    CHECK(err == nullptr);
    if (scrobble) {
        CHECK(std::string(scrobble).find("\"scrobbled\":true") != std::string::npos);
        mbFree(scrobble);
    }

    mbcoreClientDestroy(client);
}

// Очередь (next/previous, клиентская) + lyrics/packs/quotas через MiniServer.
void testCapiQueueAndExtras() {
    char* err = nullptr;

    // Очередь — чисто клиентское состояние, сеть не нужна.
    MbcoreClient* queue_client = mbcoreClientCreate("http://127.0.0.1:1/", "tok");
    CHECK(queue_client != nullptr);
    const char* tracks_json = R"([
        {"id":1,"album_id":1,"title":"Alpha","artist":"A","album":"Alb","track_no":1,"duration":100,"format":"flac","playable_formats":["original"],"cover_url":null},
        {"id":2,"album_id":1,"title":"Beta","artist":"A","album":"Alb","track_no":2,"duration":120,"format":"flac","playable_formats":["original"],"cover_url":null},
        {"id":3,"album_id":1,"title":"Gamma","artist":"A","album":"Alb","track_no":3,"duration":140,"format":"flac","playable_formats":["original"],"cover_url":null}
    ])";
    char* set = mbcoreQueueSetTracks(queue_client, tracks_json, &err);
    CHECK(set != nullptr);
    CHECK(err == nullptr);
    if (set) {
        CHECK(std::string(set).find("\"count\":3") != std::string::npos);
        mbFree(set);
    }

    // До первого next() текущего трека нет.
    char* before = mbcoreQueueCurrent(queue_client, &err);
    CHECK(before != nullptr);
    if (before) {
        CHECK(std::string(before) == "null");
        mbFree(before);
    }
    char* n1 = mbcoreQueueNext(queue_client, &err);
    CHECK(n1 != nullptr);
    if (n1) {
        CHECK(std::string(n1).find("Alpha") != std::string::npos);
        mbFree(n1);
    }
    char* n2 = mbcoreQueueNext(queue_client, &err);
    if (n2) {
        CHECK(std::string(n2).find("Beta") != std::string::npos);
        mbFree(n2);
    }
    char* prev = mbcoreQueuePrevious(queue_client, &err);
    if (prev) {
        CHECK(std::string(prev).find("Alpha") != std::string::npos);
        mbFree(prev);
    }
    char* cur = mbcoreQueueCurrent(queue_client, &err);
    if (cur) {
        CHECK(std::string(cur).find("Alpha") != std::string::npos);
        mbFree(cur);
    }
    // Ошибка аргумента: NULL + out_err.
    char* bad_queue = mbcoreQueueSetTracks(queue_client, nullptr, &err);
    CHECK(bad_queue == nullptr);
    CHECK(err != nullptr);
    if (err) { mbFree(err); err = nullptr; }
    mbcoreClientDestroy(queue_client);

    // lyrics/packs/quotas — HTTP-пасsthrough.
    MiniServer server([&](const std::string& request) -> std::pair<int, std::string> {
        if (request.find("Bearer good-token") == std::string::npos) {
            return {401, R"({"error":"bad token"})"};
        }
        if (request.starts_with("GET /api/v1/tracks/7/lyrics")) {
            return {200, R"({"plain":"hello","synced":"[00:01.00]hello","source":"lrclib"})"};
        }
        if (request.starts_with("GET /api/v1/packs")) {
            return {200, R"({"items":[{"id":"shaders-default","name":"Default shaders","kind":"shaders","version":"1.0.0"}]})"};
        }
        if (request.starts_with("GET /api/v1/federation/quotas")) {
            return {200, R"({"items":[{"actor":"bob","max_bytes":350}]})"};
        }
        return {200, R"({"status":"updated"})"};
    });

    const std::string base = "http://127.0.0.1:" + std::to_string(server.port()) + "/";
    MbcoreClient* client = mbcoreClientCreate(base.c_str(), "good-token");
    CHECK(client != nullptr);

    char* lyrics = mbcoreLyrics(client, 7, &err);
    CHECK(lyrics != nullptr);
    CHECK(err == nullptr);
    if (lyrics) {
        CHECK(std::string(lyrics).find("\"source\":\"lrclib\"") != std::string::npos);
        mbFree(lyrics);
    }

    char* packs = mbcorePacks(client, &err);
    CHECK(packs != nullptr);
    CHECK(err == nullptr);
    if (packs) {
        CHECK(std::string(packs).find("shaders-default") != std::string::npos);
        mbFree(packs);
    }

    char* quotas = mbcoreQuotas(client, &err);
    CHECK(quotas != nullptr);
    CHECK(err == nullptr);
    if (quotas) {
        CHECK(std::string(quotas).find("\"actor\":\"bob\"") != std::string::npos);
        mbFree(quotas);
    }

    // Неверный токен → NULL + текст ошибки.
    MbcoreClient* bad = mbcoreClientCreate(base.c_str(), "wrong-token");
    CHECK(bad != nullptr);
    char* bad_err = nullptr;
    char* bad_packs = mbcorePacks(bad, &bad_err);
    CHECK(bad_packs == nullptr);
    CHECK(bad_err != nullptr);
    if (bad_err) mbFree(bad_err);

    // lyrics/quotas идут тем же getBytes: non-2xx — ошибка, а не тело.
    bad_err = nullptr;
    char* bad_lyrics = mbcoreLyrics(bad, 7, &bad_err);
    CHECK(bad_lyrics == nullptr);
    CHECK(bad_err != nullptr);
    if (bad_err) mbFree(bad_err);

    bad_err = nullptr;
    char* bad_quotas = mbcoreQuotas(bad, &bad_err);
    CHECK(bad_quotas == nullptr);
    CHECK(bad_err != nullptr);
    if (bad_err) mbFree(bad_err);

    mbcoreClientDestroy(bad);
    mbcoreClientDestroy(client);
}

// API-1: mbcorePlaylistDetail — детали плейлиста с items через C-API (MiniServer).
void testCapiPlaylistDetail() {
    MiniServer server([](const std::string& request) -> std::pair<int, std::string> {
        if (request.find("Bearer good-token") == std::string::npos) {
            return {401, R"({"error":"bad token"})"};
        }
        if (request.starts_with("GET /api/v1/playlists/7")) {
            return {200, R"({"id":7,"name":"Favourites","description":"best of",
                "visibility":"private","track_count":2,"cover_url":null,"shared":false,
                "items":[
                  {"id":1,"album_id":1,"title":"Alpha","artist":"A","album":"Alb",
                   "track_no":1,"duration":100,"format":"flac","playable_formats":["original"],"cover_url":null},
                  {"id":2,"album_id":1,"title":"Beta","artist":"A","album":"Alb",
                   "track_no":2,"duration":200,"format":"flac","playable_formats":["original"],"cover_url":null}
                ]})"};
        }
        return {404, R"({"error":"playlist not found"})"};
    });
    const std::string base = "http://127.0.0.1:" + std::to_string(server.port()) + "/";
    MbcoreClient* client = mbcoreClientCreate(base.c_str(), "good-token");
    CHECK(client != nullptr);
    char* err = nullptr;

    char* detail = mbcorePlaylistDetail(client, "7", &err);
    CHECK(detail != nullptr);
    CHECK(err == nullptr);
    if (detail) {
        const std::string json(detail);
        CHECK(json.find("\"name\":\"Favourites\"") != std::string::npos);
        CHECK(json.find("\"track_count\":2") != std::string::npos);
        CHECK(json.find("\"items\"") != std::string::npos);
        CHECK(json.find("\"title\":\"Alpha\"") != std::string::npos);
        CHECK(json.find("\"title\":\"Beta\"") != std::string::npos);
        mbFree(detail);
    }

    // 404 → NULL + out_err.
    char* missing = mbcorePlaylistDetail(client, "8", &err);
    CHECK(missing == nullptr);
    CHECK(err != nullptr);
    if (err) { mbFree(err); err = nullptr; }

    // Нечисловой id → NULL + out_err.
    char* bad_id = mbcorePlaylistDetail(client, "abc", &err);
    CHECK(bad_id == nullptr);
    CHECK(err != nullptr);
    if (err) { mbFree(err); err = nullptr; }

    // NULL client → NULL + out_err.
    CHECK(mbcorePlaylistDetail(nullptr, "7", &err) == nullptr);
    CHECK(err != nullptr);
    if (err) mbFree(err);

    mbcoreClientDestroy(client);
}

// API-4: mbcorePlaylistCreate — POST /playlists через C-API (MiniServer):
// тело name/description, ответ — JSON плейлиста; ошибки NULL+out_err.
void testCapiPlaylistCreate() {
    std::string create_request;
    MiniServer server([&](const std::string& request) -> std::pair<int, std::string> {
        if (request.find("Bearer good-token") == std::string::npos) {
            return {401, R"({"error":"bad token"})"};
        }
        if (request.starts_with("POST /api/v1/playlists ")) {
            create_request = request;
            if (request.find("\"name\":\"\"") != std::string::npos) {
                return {400, R"({"error":"name is required"})"};
            }
            return {201, R"({"id":5,"name":"New","description":"desc","visibility":"private",
                "track_count":0,"cover_url":null,"shared":false})"};
        }
        return {404, R"({"error":"not found"})"};
    });
    const std::string base = "http://127.0.0.1:" + std::to_string(server.port()) + "/";
    MbcoreClient* client = mbcoreClientCreate(base.c_str(), "good-token");
    CHECK(client != nullptr);
    char* err = nullptr;

    char* created = mbcorePlaylistCreate(client, "New", "desc", &err);
    CHECK(created != nullptr);
    CHECK(err == nullptr);
    if (created) {
        const std::string json(created);
        CHECK(json.find("\"id\":\"5\"") != std::string::npos);
        CHECK(json.find("\"name\":\"New\"") != std::string::npos);
        CHECK(json.find("\"description\":\"desc\"") != std::string::npos);
        mbFree(created);
    }
    // Тело POST содержит name/description, Content-Type и Bearer.
    CHECK(create_request.find("POST /api/v1/playlists ") != std::string::npos);
    CHECK(create_request.find("\"name\":\"New\"") != std::string::npos);
    CHECK(create_request.find("\"description\":\"desc\"") != std::string::npos);
    CHECK(create_request.find("Content-Type: application/json") != std::string::npos);
    CHECK(create_request.find("Bearer good-token") != std::string::npos);

    // Пустое имя → сервер 400 → NULL+out_err.
    char* bad = mbcorePlaylistCreate(client, "", "", &err);
    CHECK(bad == nullptr);
    CHECK(err != nullptr);
    if (err) { mbFree(err); err = nullptr; }

    // NULL client / NULL name → NULL+out_err.
    CHECK(mbcorePlaylistCreate(nullptr, "x", "", &err) == nullptr);
    CHECK(err != nullptr);
    if (err) { mbFree(err); err = nullptr; }
    CHECK(mbcorePlaylistCreate(client, nullptr, "", &err) == nullptr);
    CHECK(err != nullptr);
    if (err) mbFree(err);

    mbcoreClientDestroy(client);
}

// API-5: mbcorePlaylistAddTrack/RemoveTrack — POST/DELETE /playlists/{id}/items
// через C-API (MiniServer): тело track_ids, {"status":"updated"}, ошибки NULL+out_err.
void testCapiPlaylistTracks() {
    std::string add_request;
    std::string remove_request;
    MiniServer server([&](const std::string& request) -> std::pair<int, std::string> {
        if (request.find("Bearer good-token") == std::string::npos) {
            return {401, R"({"error":"bad token"})"};
        }
        if (request.starts_with("POST /api/v1/playlists/7/items ")) {
            add_request = request;
            return {204, ""};
        }
        if (request.starts_with("DELETE /api/v1/playlists/7/items ")) {
            remove_request = request;
            return {204, ""};
        }
        return {404, R"({"error":"playlist or track not found"})"};
    });
    const std::string base = "http://127.0.0.1:" + std::to_string(server.port()) + "/";
    MbcoreClient* client = mbcoreClientCreate(base.c_str(), "good-token");
    CHECK(client != nullptr);
    char* err = nullptr;

    char* added = mbcorePlaylistAddTrack(client, "7", "5", &err);
    CHECK(added != nullptr);
    CHECK(err == nullptr);
    if (added) {
        CHECK(std::string(added) == R"({"status":"updated"})");
        mbFree(added);
    }
    CHECK(add_request.find("POST /api/v1/playlists/7/items ") != std::string::npos);
    CHECK(add_request.find("\"track_ids\":[\"5\"]") != std::string::npos);
    CHECK(add_request.find("Content-Type: application/json") != std::string::npos);

    char* removed = mbcorePlaylistRemoveTrack(client, "7", "5", &err);
    CHECK(removed != nullptr);
    CHECK(err == nullptr);
    if (removed) {
        CHECK(std::string(removed) == R"({"status":"updated"})");
        mbFree(removed);
    }
    CHECK(remove_request.find("DELETE /api/v1/playlists/7/items ") != std::string::npos);
    CHECK(remove_request.find("\"track_ids\":[\"5\"]") != std::string::npos);

    // 404 (нет плейлиста/трека) → NULL+out_err.
    char* missing = mbcorePlaylistAddTrack(client, "8", "5", &err);
    CHECK(missing == nullptr);
    CHECK(err != nullptr);
    if (err) { mbFree(err); err = nullptr; }

    // Нечисловые id / NULL-аргументы → NULL+out_err.
    CHECK(mbcorePlaylistAddTrack(client, "abc", "5", &err) == nullptr);
    CHECK(err != nullptr);
    if (err) { mbFree(err); err = nullptr; }
    CHECK(mbcorePlaylistRemoveTrack(client, "7", "xyz", &err) == nullptr);
    CHECK(err != nullptr);
    if (err) { mbFree(err); err = nullptr; }
    CHECK(mbcorePlaylistAddTrack(client, nullptr, "5", &err) == nullptr);
    CHECK(err != nullptr);
    if (err) mbFree(err);

    mbcoreClientDestroy(client);
}


// PLUG-10: feed/menu/profileMenu/serverMenu/pluginAction — FakeHttp.
void testApiPluginsV4() {
    MBCore::FakeHttpClient fake({
        {"http://x/api/v1/feed",
         jsonResponse(R"({"sections":[{"id":"recent","title":"Недавнее","kind":"recent","items":[]}]})")},
        {"http://x/api/v1/tracks/42/menu",
         jsonResponse(R"({"items":[{"plugin":"org.example.p","id":"share","title":"Share","action":{"type":"plugin_action","action_id":"share"}}]})")},
        {"http://x/api/v1/plugins/menu/profile",
         jsonResponse(R"({"items":[{"plugin":"org.example.p","id":"p1","title":"Profile"}]})")},
        {"http://x/api/v1/plugins/menu/server",
         jsonResponse(R"({"items":[{"plugin":"org.example.p","id":"s1","title":"Server"}]})")},
    });
    fake.methodResponse("POST", "http://x/api/v1/plugins/org.example.p/actions/share",
                        jsonResponse(R"({"toast":"done"})"));
    MBCore::ApiClient api(fake, "http://x", "tok");

    auto feed = api.feed();
    CHECK(feed.has_value());
    if (feed) CHECK(feed->find("\"sections\"") != std::string::npos);
    CHECK(fake.last.method == "GET");
    CHECK(fake.last.url == "http://x/api/v1/feed");
    CHECK(fake.last.headers.contains("Authorization"));

    auto menu = api.trackMenu(42);
    CHECK(menu.has_value());
    if (menu) CHECK(menu->find("\"plugin\":\"org.example.p\"") != std::string::npos);
    CHECK(fake.last.url == "http://x/api/v1/tracks/42/menu");

    auto profile = api.profileMenu();
    CHECK(profile.has_value());
    if (profile) CHECK(profile->find("\"p1\"") != std::string::npos);
    CHECK(fake.last.url == "http://x/api/v1/plugins/menu/profile");

    auto server = api.serverMenu();
    CHECK(server.has_value());
    if (server) CHECK(server->find("\"s1\"") != std::string::npos);
    CHECK(fake.last.url == "http://x/api/v1/plugins/menu/server");

    auto action = api.pluginAction("org.example.p", "share", R"({"track":{"id":1}})");
    CHECK(action.has_value());
    if (action) CHECK(action->find("\"toast\":\"done\"") != std::string::npos);
    CHECK(fake.last.method == "POST");
    CHECK(fake.last.url == "http://x/api/v1/plugins/org.example.p/actions/share");
    CHECK(fake.last.body == R"({"track":{"id":1}})");
    CHECK(fake.last.headers.contains("Content-Type"));

    // 404 unknown_action → ошибка со статусом и телом.
    fake.methodResponse("POST", "http://x/api/v1/plugins/org.example.p/actions/missing",
                        jsonResponse(R"({"error":"unknown_action"})", 404));
    auto missing = api.pluginAction("org.example.p", "missing", "{}");
    CHECK(!missing.has_value());
    if (!missing) {
        CHECK(missing.error().status == 404);
        CHECK(missing.error().message.find("unknown_action") != std::string::npos);
    }

    // Пустой payload → "{}".
    fake.methodResponse("POST", "http://x/api/v1/plugins/org.example.p/actions/share",
                        jsonResponse(R"({"toast":"done"})"));
    auto empty_payload = api.pluginAction("org.example.p", "share", "");
    CHECK(empty_payload.has_value());
    CHECK(fake.last.body == "{}");
}

// PLUG-10: C-API новых функций через мини-HTTP-сервер.
void testCapiPluginsV4() {
    std::string action_request;
    MiniServer server([&](const std::string& request) -> std::pair<int, std::string> {
        if (request.find("Bearer good-token") == std::string::npos) {
            return {401, R"({"error":"bad token"})"};
        }
        if (request.starts_with("GET /api/v1/feed ")) {
            return {200, R"({"sections":[{"id":"plugin:org.example.p","title":"P","kind":"cards","items":[]}]})"};
        }
        if (request.starts_with("GET /api/v1/tracks/42/menu ")) {
            return {200, R"({"items":[{"plugin":"org.example.p","id":"share","title":"Share","action":{"type":"plugin_action","action_id":"share"}}]})"};
        }
        if (request.starts_with("GET /api/v1/plugins/menu/profile ")) {
            return {200, R"({"items":[{"plugin":"org.example.p","id":"p1","title":"Profile"}]})"};
        }
        if (request.starts_with("GET /api/v1/plugins/menu/server ")) {
            return {200, R"({"items":[{"plugin":"org.example.p","id":"s1","title":"Server"}]})"};
        }
        if (request.starts_with("POST /api/v1/plugins/org.example.p/actions/share ")) {
            action_request = request;
            return {200, R"({"toast":"done"})"};
        }
        if (request.starts_with("POST /api/v1/plugins/org.example.p/actions/missing ")) {
            return {404, R"({"error":"unknown_action"})"};
        }
        return {404, R"({"error":"not found"})"};
    });
    const std::string base = "http://127.0.0.1:" + std::to_string(server.port()) + "/";
    MbcoreClient* client = mbcoreClientCreate(base.c_str(), "good-token");
    CHECK(client != nullptr);
    char* err = nullptr;

    char* feed = mbcoreFeed(client, &err);
    CHECK(feed != nullptr);
    CHECK(err == nullptr);
    if (feed) {
        CHECK(std::string(feed).find("plugin:org.example.p") != std::string::npos);
        mbFree(feed);
    }

    char* menu = mbcoreTrackMenu(client, 42, &err);
    CHECK(menu != nullptr);
    CHECK(err == nullptr);
    if (menu) {
        CHECK(std::string(menu).find("share") != std::string::npos);
        mbFree(menu);
    }

    char* profile = mbcoreProfileMenu(client, &err);
    CHECK(profile != nullptr);
    if (profile) {
        CHECK(std::string(profile).find("p1") != std::string::npos);
        mbFree(profile);
    }
    char* server_menu = mbcoreServerMenu(client, &err);
    CHECK(server_menu != nullptr);
    if (server_menu) {
        CHECK(std::string(server_menu).find("s1") != std::string::npos);
        mbFree(server_menu);
    }

    char* action = mbcorePluginAction(client, "org.example.p", "share",
                                      R"({"track":{"id":7}})", &err);
    CHECK(action != nullptr);
    CHECK(err == nullptr);
    if (action) {
        CHECK(std::string(action).find("\"toast\":\"done\"") != std::string::npos);
        mbFree(action);
    }
    CHECK(action_request.find("\"track\":{\"id\":7}") != std::string::npos);

    char* missing = mbcorePluginAction(client, "org.example.p", "missing", "{}", &err);
    CHECK(missing == nullptr);
    CHECK(err != nullptr);
    if (err) { mbFree(err); err = nullptr; }

    // NULL-аргументы → NULL+out_err.
    CHECK(mbcorePluginAction(nullptr, "p", "a", "{}", &err) == nullptr);
    CHECK(err != nullptr);
    if (err) mbFree(err);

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
    testApiProfile();
    testApiProfileSet();
    testApiUpload();
    testApiJob();
    testCapiMvp();
    testCapiFavoritesAndExtras();
    testCapiQueueAndExtras();
    testCapiPlaylistDetail();
    testCapiPlaylistCreate();
    testCapiPlaylistTracks();
    testApiPluginsV4();
    testCapiPluginsV4();

    if (g_failures == 0) {
        std::cout << "mbcore-mvp-tests: all checks passed\n";
        return 0;
    }
    std::cerr << "mbcore-mvp-tests: " << g_failures << " check(s) failed\n";
    return 1;
}
