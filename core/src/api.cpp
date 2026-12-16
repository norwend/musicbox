#include "mbcore/api.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdio>

namespace MBCore {

namespace {

std::string urlEncode(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    for (unsigned char c : value) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            char buf[4];
            std::snprintf(buf, sizeof buf, "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

// Случайный multipart-boundary: "mbcore-" + монотонный таймстамп + счётчик
// (уникален в пределах процесса, серверу важен только совпадающий маркер в теле).
std::string makeBoundary() {
    static std::atomic<std::uint64_t> counter{0};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    return "mbcore-" + std::to_string(stamp) + "-" + std::to_string(counter.fetch_add(1));
}

Album parse_album(const nlohmann::json& j) {
    Album a;
    a.id = j.value("id", 0);
    a.title = j.value("title", "");
    a.artist = j.value("artist", "");
    a.year = j.value("year", 0);
    a.genre = j.value("genre", "");
    a.track_count = j.value("track_count", 0);
    if (j.contains("cover_url") && !j["cover_url"].is_null()) {
        a.cover_url = j["cover_url"].get<std::string>();
    }
    return a;
}

Track parse_track(const nlohmann::json& j) {
    Track t;
    t.id = j.value("id", 0);
    t.album_id = j.value("album_id", 0);
    t.title = j.value("title", "");
    t.artist = j.value("artist", "");
    t.album = j.value("album", "");
    t.track_no = j.value("track_no", 0);
    t.duration = j.value("duration", 0);
    t.format = j.value("format", "");
    if (j.contains("playable_formats")) {
        for (const auto& item : j["playable_formats"]) t.playable_formats.push_back(item.get<std::string>());
    }
    return t;
}

Artist parse_artist(const nlohmann::json& j) {
    Artist a;
    a.id = j.value("id", 0);
    a.name = j.value("name", "");
    return a;
}

Playlist parse_playlist(const nlohmann::json& j) {
    Playlist p;
    // id может быть числом (сервер) или строкой — нормализуем к строке.
    if (j.contains("id")) {
        if (j["id"].is_number_integer()) p.id = std::to_string(j["id"].get<std::int64_t>());
        else if (j["id"].is_string()) p.id = j["id"].get<std::string>();
    }
    p.name = j.value("name", "");
    p.description = j.value("description", "");
    p.visibility = j.value("visibility", "");
    p.track_count = j.value("track_count", 0);
    return p;
}

Provider parse_provider(const nlohmann::json& j) {
    Provider p;
    p.id = j.value("id", "");
    p.name = j.value("name", "");
    p.version = j.value("version", "");
    p.status = j.value("status", "");
    p.enabled = j.value("enabled", false);
    if (j.contains("capabilities") && j["capabilities"].is_array()) {
        for (const auto& item : j["capabilities"]) {
            if (item.is_string()) p.capabilities.push_back(item.get<std::string>());
        }
    }
    return p;
}

Profile parse_profile(const nlohmann::json& j) {
    Profile p;
    p.display_name = j.value("display_name", "");
    p.actor = j.value("actor", "");
    p.instance = j.value("instance", "");
    return p;
}

// AUTH-6: expires_at приходит числом (unix-секунды), в LoginResult — строкой.
std::string parse_expires_at(const nlohmann::json& j) {
    if (!j.contains("expires_at")) return {};
    const auto& value = j["expires_at"];
    if (value.is_string()) return value.get<std::string>();
    if (value.is_number_integer()) return std::to_string(value.get<std::int64_t>());
    if (value.is_number_unsigned()) return std::to_string(value.get<std::uint64_t>());
    if (value.is_number_float()) {
        return std::to_string(static_cast<std::int64_t>(value.get<double>()));
    }
    return {};
}

LoginResult parse_login_result(const nlohmann::json& j) {
    LoginResult r;
    r.token = j.value("token", "");
    r.expires_at = parse_expires_at(j);
    if (j.contains("profile") && j["profile"].is_object()) {
        r.profile = parse_profile(j["profile"]);
    }
    return r;
}

// BUG-1: ретраить можно только безопасные GET без тела.
bool isRetryableRequest(const HttpRequest& request) {
    return (request.method.empty() || request.method == "GET") && request.body.empty();
}

// BUG-19: ретраить имеет смысл только неудачное соединение (connect timeout).
// При send/recv_timeout и io первая попытка уже не получила байт — повтор лишь
// удваивает заморозку. DNS (4) и generic (0) тоже не ретраим.
bool isRetryableTransportKind(int kind) {
    return kind == TransportError::kConnectTimeout;
}

}  // namespace

std::string ApiClient::trimSlash(std::string url) {
    while (!url.empty() && url.back() == '/') url.pop_back();
    return url;
}

std::expected<HttpResponse, ApiError> ApiClient::send(const HttpRequest& request) {
    // BUG-1/BUG-19: ровно один повтор только для безопасного GET без тела и только
    // при connect timeout (kind 1): сервер не ответил на connect. recv/send_timeout
    // (2/3) и io (5) не ретраим — первая попытка не получила байт, повтор удваивает
    // заморозку. DNS (4) и generic (0) не ретраим.
    auto response = http_.send(request);
    int attempts = 1;
    if (!response && isRetryableRequest(request) && isRetryableTransportKind(response.error().kind)) {
        response = http_.send(request);
        ++attempts;
    }
    if (!response) {
        std::string message = "transport: " + response.error().message;
        if (attempts > 1) message += " (после 1 повтора)";
        return std::unexpected(ApiError{std::move(message), 0});
    }
    if (!response->ok()) {
        // BUG-5 C1: пустое тело ошибки не оставляем пустым сообщением.
        const std::string message = response->body.empty()
                                        ? "http " + std::to_string(response->status)
                                        : response->body;
        return std::unexpected(ApiError{message, response->status});
    }
    return std::move(*response);
}

std::expected<HttpResponse, ApiError> ApiClient::get(std::string_view path, std::string_view query) {
    HttpRequest req;
    req.url = base_url_ + std::string(path);
    if (!query.empty()) req.url += "?" + std::string(query);
    if (!token_.empty()) req.headers["Authorization"] = "Bearer " + token_;
    req.headers["Accept"] = "application/json";
    return send(req);
}

std::expected<std::vector<Album>, ApiError> ApiClient::albums(std::string_view sort) {
    auto response = get("/api/v1/library/albums", "sort=" + urlEncode(sort));
    if (!response) return std::unexpected(response.error());
    try {
        const auto j = nlohmann::json::parse(response->body);
        std::vector<Album> out;
        for (const auto& item : j.at("items")) out.push_back(parse_album(item));
        return out;
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}

std::expected<AlbumDetail, ApiError> ApiClient::album(std::int64_t id) {
    const std::string path = "/api/v1/library/albums/" + std::to_string(id);
    auto response = get(path);
    if (!response) return std::unexpected(response.error());
    try {
        const auto j = nlohmann::json::parse(response->body);
        AlbumDetail detail;
        detail.album = parse_album(j);
        if (j.contains("tracks")) {
            for (const auto& t : j["tracks"]) detail.tracks.push_back(parse_track(t));
        }
        return detail;
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}

std::expected<std::vector<Artist>, ApiError> ApiClient::artists() {
    auto response = get("/api/v1/library/artists");
    if (!response) return std::unexpected(response.error());
    try {
        const auto j = nlohmann::json::parse(response->body);
        std::vector<Artist> out;
        for (const auto& item : j.at("items")) out.push_back(parse_artist(item));
        return out;
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}

std::expected<std::vector<Track>, ApiError> ApiClient::search(std::string_view query) {
    auto response = get("/api/v1/search", "q=" + urlEncode(query));
    if (!response) return std::unexpected(response.error());
    try {
        const auto j = nlohmann::json::parse(response->body);
        std::vector<Track> out;
        for (const auto& item : j.at("items")) out.push_back(parse_track(item));
        return out;
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}

std::string ApiClient::streamUrl(std::int64_t track_id) const {
    return base_url_ + "/api/v1/tracks/" + std::to_string(track_id) + "/stream";
}

std::expected<std::vector<Track>, ApiError> ApiClient::tracks() {
    auto response = get("/api/v1/library/tracks");
    if (!response) return std::unexpected(response.error());
    try {
        const auto j = nlohmann::json::parse(response->body);
        std::vector<Track> out;
        for (const auto& item : j.at("items")) out.push_back(parse_track(item));
        return out;
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}

std::expected<std::vector<Playlist>, ApiError> ApiClient::playlists() {
    auto response = get("/api/v1/playlists");
    if (!response) return std::unexpected(response.error());
    try {
        const auto j = nlohmann::json::parse(response->body);
        std::vector<Playlist> out;
        // Сервер отдаёт GET /api/v1/playlists голым JSON-массивом (см. openapi.yaml),
        // а не {"items":[...]} — итерируем массив напрямую.
        if (!j.is_array()) {
            return std::unexpected(ApiError{"bad json: playlists is not an array", response->status});
        }
        for (const auto& item : j) out.push_back(parse_playlist(item));
        return out;
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}

std::expected<PlaylistDetail, ApiError> ApiClient::playlist(std::int64_t id) {
    auto response = get("/api/v1/playlists/" + std::to_string(id));
    if (!response) return std::unexpected(response.error());
    try {
        const auto j = nlohmann::json::parse(response->body);
        PlaylistDetail detail;
        detail.playlist = parse_playlist(j);
        // API-1: треки плейлиста — в поле items (Track как в /library/tracks).
        if (j.contains("items") && j["items"].is_array()) {
            for (const auto& item : j["items"]) detail.tracks.push_back(parse_track(item));
        }
        return detail;
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}

std::expected<Playlist, ApiError> ApiClient::playlistCreate(const std::string& name,
                                                           const std::string& description) {
    HttpRequest req;
    req.method = "POST";
    req.url = base_url_ + "/api/v1/playlists";
    if (!token_.empty()) req.headers["Authorization"] = "Bearer " + token_;
    req.headers["Accept"] = "application/json";
    req.headers["Content-Type"] = "application/json";
    req.body = nlohmann::json{{"name", name}, {"description", description}}.dump();
    auto response = send(req);
    if (!response) return std::unexpected(response.error());
    try {
        return parse_playlist(nlohmann::json::parse(response->body));
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}

std::expected<void, ApiError> ApiClient::playlistAddTrack(std::int64_t playlist_id,
                                                          std::int64_t track_id) {
    HttpRequest req;
    req.method = "POST";
    req.url = base_url_ + "/api/v1/playlists/" + std::to_string(playlist_id) + "/items";
    if (!token_.empty()) req.headers["Authorization"] = "Bearer " + token_;
    req.headers["Accept"] = "application/json";
    req.headers["Content-Type"] = "application/json";
    // API-5: сервер ждёт track_ids массивом строк.
    req.body = nlohmann::json{{"track_ids", {std::to_string(track_id)}}}.dump();
    auto response = send(req);
    if (!response) return std::unexpected(response.error());
    return {};
}

std::expected<void, ApiError> ApiClient::playlistRemoveTrack(std::int64_t playlist_id,
                                                             std::int64_t track_id) {
    HttpRequest req;
    req.method = "DELETE";
    req.url = base_url_ + "/api/v1/playlists/" + std::to_string(playlist_id) + "/items";
    if (!token_.empty()) req.headers["Authorization"] = "Bearer " + token_;
    req.headers["Accept"] = "application/json";
    req.headers["Content-Type"] = "application/json";
    // API-5: DELETE-контракт сервера — тело {"track_ids":["…"]} (как у POST).
    req.body = nlohmann::json{{"track_ids", {std::to_string(track_id)}}}.dump();
    auto response = send(req);
    if (!response) return std::unexpected(response.error());
    return {};
}

std::expected<std::vector<Provider>, ApiError> ApiClient::providers() {
    auto response = get("/api/v1/providers");
    if (!response) return std::unexpected(response.error());
    try {
        const auto j = nlohmann::json::parse(response->body);
        std::vector<Provider> out;
        for (const auto& item : j.at("items")) out.push_back(parse_provider(item));
        return out;
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}

std::expected<void, ApiError> ApiClient::providerSetEnabled(const std::string& id, bool enabled) {
    HttpRequest req;
    req.method = "PATCH";
    req.url = base_url_ + "/api/v1/providers/" + urlEncode(id);
    if (!token_.empty()) req.headers["Authorization"] = "Bearer " + token_;
    req.headers["Accept"] = "application/json";
    req.headers["Content-Type"] = "application/json";
    req.body = nlohmann::json{{"enabled", enabled}}.dump();
    auto response = send(req);
    if (!response) return std::unexpected(response.error());
    return {};
}

std::expected<Favorites, ApiError> ApiClient::favorites() {
    auto response = get("/api/v1/favorites");
    if (!response) return std::unexpected(response.error());
    try {
        const auto j = nlohmann::json::parse(response->body);
        Favorites out;
        if (j.contains("tracks") && j["tracks"].is_array()) {
            for (const auto& item : j["tracks"]) out.tracks.push_back(parse_track(item));
        }
        if (j.contains("albums") && j["albums"].is_array()) {
            for (const auto& item : j["albums"]) out.albums.push_back(parse_album(item));
        }
        if (j.contains("playlists") && j["playlists"].is_array()) {
            for (const auto& item : j["playlists"]) out.playlists.push_back(parse_playlist(item));
        }
        return out;
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}

std::expected<void, ApiError> ApiClient::favoriteSet(const std::string& kind,
                                                     const std::string& id, bool on) {
    // Мапа kind → путь переключателя избранного (см. docs/api и server/README.md).
    std::string path;
    if (kind == "track") path = "/api/v1/tracks/" + urlEncode(id) + "/favorite";
    else if (kind == "album") path = "/api/v1/library/albums/" + urlEncode(id) + "/favorite";
    else if (kind == "playlist") path = "/api/v1/playlists/" + urlEncode(id) + "/favorite";
    else return std::unexpected(ApiError{"unknown favorite kind: " + kind, 0});

    HttpRequest req;
    req.method = on ? "POST" : "DELETE";
    req.url = base_url_ + path;
    if (!token_.empty()) req.headers["Authorization"] = "Bearer " + token_;
    req.headers["Accept"] = "application/json";
    auto response = send(req);
    if (!response) return std::unexpected(response.error());
    return {};
}

std::expected<std::vector<RecentPlay>, ApiError> ApiClient::playsRecent(int limit) {
    auto response = get("/api/v1/plays/recent", "limit=" + std::to_string(limit));
    if (!response) return std::unexpected(response.error());
    try {
        const auto j = nlohmann::json::parse(response->body);
        std::vector<RecentPlay> out;
        for (const auto& item : j.at("items")) {
            RecentPlay play;
            play.track = parse_track(item.at("track"));
            play.played_at = item.value("played_at", "");
            out.push_back(std::move(play));
        }
        return out;
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}

std::expected<Profile, ApiError> ApiClient::profile() {
    auto response = get("/api/v1/profile");
    if (!response) return std::unexpected(response.error());
    try {
        return parse_profile(nlohmann::json::parse(response->body));
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}

std::expected<Profile, ApiError> ApiClient::profileSet(const std::string& display_name) {
    HttpRequest req;
    req.method = "PATCH";
    req.url = base_url_ + "/api/v1/profile";
    if (!token_.empty()) req.headers["Authorization"] = "Bearer " + token_;
    req.headers["Accept"] = "application/json";
    req.headers["Content-Type"] = "application/json";
    req.body = nlohmann::json{{"display_name", display_name}}.dump();
    auto response = send(req);
    if (!response) return std::unexpected(response.error());
    try {
        return parse_profile(nlohmann::json::parse(response->body));
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}

std::expected<LoginResult, ApiError> ApiClient::login(const std::string& username,
                                                      const std::string& password) {
    // AUTH-6: login — без Bearer (на сервере публичный POST /auth/login).
    HttpRequest req;
    req.method = "POST";
    req.url = base_url_ + "/api/v1/auth/login";
    req.headers["Accept"] = "application/json";
    req.headers["Content-Type"] = "application/json";
    req.body = nlohmann::json{{"username", username}, {"password", password}}.dump();
    auto response = send(req);
    if (!response) return std::unexpected(response.error());
    try {
        return parse_login_result(nlohmann::json::parse(response->body));
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}

std::expected<void, ApiError> ApiClient::logout() {
    // POST → одна попытка (BUG-1); Bearer — текущий токен.
    HttpRequest req;
    req.method = "POST";
    req.url = base_url_ + "/api/v1/auth/logout";
    if (!token_.empty()) req.headers["Authorization"] = "Bearer " + token_;
    req.headers["Accept"] = "application/json";
    auto response = send(req);
    if (!response) return std::unexpected(response.error());
    return {};
}

std::expected<LoginResult, ApiError> ApiClient::changePassword(const std::string& old_password,
                                                               const std::string& new_password) {
    // POST → одна попытка (BUG-1); Bearer — текущий токен.
    HttpRequest req;
    req.method = "POST";
    req.url = base_url_ + "/api/v1/auth/change-password";
    if (!token_.empty()) req.headers["Authorization"] = "Bearer " + token_;
    req.headers["Accept"] = "application/json";
    req.headers["Content-Type"] = "application/json";
    req.body = nlohmann::json{{"old_password", old_password},
                              {"new_password", new_password}}.dump();
    auto response = send(req);
    if (!response) return std::unexpected(response.error());
    try {
        return parse_login_result(nlohmann::json::parse(response->body));
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}

std::expected<UploadJob, ApiError> ApiClient::upload(const std::string& filename,
                                                     const std::string& data) {
    const std::string boundary = makeBoundary();
    HttpRequest req;
    req.method = "POST";
    req.url = base_url_ + "/api/v1/upload";
    if (!token_.empty()) req.headers["Authorization"] = "Bearer " + token_;
    req.headers["Accept"] = "application/json";
    req.headers["Content-Type"] = "multipart/form-data; boundary=" + boundary;
    // Тело multipart: одна часть "files" с сырыми байтами файла (data может содержать \0).
    // filename передаём как есть — путь санитизирует сервер (safeFilename).
    std::string body;
    body += "--" + boundary + "\r\n";
    body += "Content-Disposition: form-data; name=\"files\"; filename=\"" + filename + "\"\r\n";
    body += "Content-Type: application/octet-stream\r\n";
    body += "\r\n";
    body += data;
    body += "\r\n";
    body += "--" + boundary + "--\r\n";
    req.body = std::move(body);
    auto response = send(req);
    if (!response) return std::unexpected(response.error());
    try {
        const auto j = nlohmann::json::parse(response->body);
        UploadJob out;
        out.id = j.value("id", "");
        out.status = j.value("status", "");
        return out;
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}

std::expected<Job, ApiError> ApiClient::job(const std::string& id) {
    auto response = get("/api/v1/jobs/" + urlEncode(id));
    if (!response) return std::unexpected(response.error());
    try {
        const auto j = nlohmann::json::parse(response->body);
        Job out;
        out.id = j.value("id", "");
        out.kind = j.value("kind", "");
        out.status = j.value("status", "");
        out.progress = j.value("progress", 0);
        if (j.contains("log") && j["log"].is_array()) {
            for (const auto& line : j["log"]) {
                if (line.is_string()) out.log.push_back(line.get<std::string>());
            }
        }
        // result: объект/массив — сырой JSON, строка — как есть, отсутствует — пусто.
        if (j.contains("result") && !j["result"].is_null()) {
            if (j["result"].is_string()) out.result_json = j["result"].get<std::string>();
            else out.result_json = j["result"].dump();
        }
        out.error = j.value("error", "");
        return out;
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}


std::expected<std::vector<RecommendationCard>, ApiError> ApiClient::recommendations(
    std::int64_t track_id, int limit) {
    const auto response = get("/api/v1/recommendations",
                              "track_id=" + std::to_string(track_id) +
                                  "&limit=" + std::to_string(limit));
    if (!response) return std::unexpected(response.error());
    if (!response->ok()) return std::unexpected(ApiError{response->body, response->status});
    try {
        const auto document = nlohmann::json::parse(response->body);
        std::vector<RecommendationCard> out;
        if (document.contains("items") && document["items"].is_array()) {
            for (const auto& item : document["items"]) {
                RecommendationCard card;
                card.source = item.value("source", "");
                card.track = item.value("track", "");
                card.artist = item.value("artist", "");
                card.reason = item.value("reason", "");
                if (item.contains("actions") && item["actions"].is_array()) {
                    for (const auto& action : item["actions"]) {
                        card.actions.push_back(action.get<std::string>());
                    }
                }
                out.push_back(std::move(card));
            }
        }
        return out;
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("bad json: ") + e.what(), response->status});
    }
}

std::expected<std::vector<RecommendationCard>, ApiError> ApiClient::recommendationsForLibrary(
    int limit) {
    auto library = tracks();
    if (!library) return std::unexpected(library.error());
    if (library->empty()) return std::vector<RecommendationCard>{};
    return recommendations(library->front().id, limit);
}

std::expected<std::string, ApiError> ApiClient::scrobble(std::int64_t track_id,
                                                         const std::string& event,
                                                         double position, double duration) {
    HttpRequest req;
    req.method = "POST";
    req.url = base_url_ + "/api/v1/tracks/" + std::to_string(track_id) + "/scrobble";
    if (!token_.empty()) req.headers["Authorization"] = "Bearer " + token_;
    req.headers["Accept"] = "application/json";
    req.headers["Content-Type"] = "application/json";
    req.body = nlohmann::json{{"event", event}, {"position", position}, {"duration", duration}}.dump();
    auto response = send(req);
    if (!response) return std::unexpected(response.error());
    return response->body;
}

// PLUG-10: GET /api/v1/feed — агрегированная лента (ядро + секции плагинов).
std::expected<std::string, ApiError> ApiClient::feed() {
    auto response = get("/api/v1/feed");
    if (!response) return std::unexpected(response.error());
    return std::move(response->body);
}

// PLUG-10: GET /api/v1/tracks/{id}/menu.
std::expected<std::string, ApiError> ApiClient::trackMenu(std::int64_t track_id) {
    auto response = get("/api/v1/tracks/" + std::to_string(track_id) + "/menu");
    if (!response) return std::unexpected(response.error());
    return std::move(response->body);
}

// PLUG-10: GET /api/v1/plugins/menu/profile.
std::expected<std::string, ApiError> ApiClient::profileMenu() {
    auto response = get("/api/v1/plugins/menu/profile");
    if (!response) return std::unexpected(response.error());
    return std::move(response->body);
}

// PLUG-10: GET /api/v1/plugins/menu/server.
std::expected<std::string, ApiError> ApiClient::serverMenu() {
    auto response = get("/api/v1/plugins/menu/server");
    if (!response) return std::unexpected(response.error());
    return std::move(response->body);
}

// PLUG-10: POST /api/v1/plugins/{plugin_id}/actions/{action_id}.
std::expected<std::string, ApiError> ApiClient::pluginAction(const std::string& plugin_id,
                                                             const std::string& action_id,
                                                             const std::string& payload_json) {
    HttpRequest req;
    req.method = "POST";
    req.url = base_url_ + "/api/v1/plugins/" + urlEncode(plugin_id) + "/actions/" +
              urlEncode(action_id);
    if (!token_.empty()) req.headers["Authorization"] = "Bearer " + token_;
    req.headers["Accept"] = "application/json";
    req.headers["Content-Type"] = "application/json";
    req.body = payload_json.empty() ? "{}" : payload_json;
    auto response = send(req);
    if (!response) return std::unexpected(response.error());
    return std::move(response->body);
}

std::expected<std::string, ApiError> ApiClient::getBytes(std::string_view path) {
    HttpRequest req;
    req.url = base_url_ + std::string(path);
    if (!token_.empty()) req.headers["Authorization"] = "Bearer " + token_;
    req.headers["Accept"] = "*/*";
    auto response = send(req);
    if (!response) return std::unexpected(response.error());
    // BUG-5 C1: тело отдаём только при 2xx; ответ-ошибку не маскируем телом.
    if (!response->ok()) {
        const std::string message = response->body.empty()
                                        ? "http " + std::to_string(response->status)
                                        : response->body;
        return std::unexpected(ApiError{message, response->status});
    }
    return std::move(response->body);
}

}  // namespace mbcore
