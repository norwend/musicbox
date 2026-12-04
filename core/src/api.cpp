#include "mbcore/api.hpp"

#include <nlohmann/json.hpp>

#include <cctype>
#include <charconv>
#include <cstdio>

namespace mbcore {

namespace {

std::string url_encode(std::string_view value) {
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

}  // namespace

std::string ApiClient::trim_slash(std::string url) {
    while (!url.empty() && url.back() == '/') url.pop_back();
    return url;
}

std::expected<HttpResponse, ApiError> ApiClient::send(const HttpRequest& request) {
    auto response = http_.send(request);
    if (!response) return std::unexpected(ApiError{response.error().message, 0});
    if (!response->ok()) return std::unexpected(ApiError{response->body, response->status});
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
    auto response = get("/api/v1/library/albums", "sort=" + url_encode(sort));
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
    auto response = get("/api/v1/search", "q=" + url_encode(query));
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

std::string ApiClient::stream_url(std::int64_t track_id) const {
    return base_url_ + "/api/v1/tracks/" + std::to_string(track_id) + "/stream";
}

}  // namespace mbcore
