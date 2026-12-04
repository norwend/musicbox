#include "mbcore/capi.h"

#include "mbcore/api.hpp"
#include "mbcore/http_posix.hpp"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <cstring>
#include <string>

namespace {

using nlohmann::json;

struct mbcore_client_impl {
    mbcore::PosixHttpClient http;
    mbcore::ApiClient api;

    mbcore_client_impl(std::string base_url, std::string token)
        : http(), api(http, std::move(base_url), std::move(token)) {}
};

char* dup_string(std::string_view value) {
    auto* buffer = static_cast<char*>(std::malloc(value.size() + 1));
    if (!buffer) return nullptr;
    std::memcpy(buffer, value.data(), value.size());
    buffer[value.size()] = '\0';
    return buffer;
}

json album_json(const mbcore::Album& album) {
    json j;
    j["id"] = album.id;
    j["title"] = album.title;
    j["artist"] = album.artist;
    j["year"] = album.year;
    j["genre"] = album.genre;
    j["track_count"] = album.track_count;
    j["cover_url"] = album.cover_url ? json(*album.cover_url) : json(nullptr);
    return j;
}

json track_json(const mbcore::Track& track) {
    json j;
    j["id"] = track.id;
    j["album_id"] = track.album_id;
    j["title"] = track.title;
    j["artist"] = track.artist;
    j["album"] = track.album;
    j["track_no"] = track.track_no;
    j["duration"] = track.duration;
    j["format"] = track.format;
    j["playable_formats"] = track.playable_formats;
    j["cover_url"] = nullptr;
    return j;
}

json albums_json(const std::vector<mbcore::Album>& albums) {
    json items = json::array();
    for (const auto& album : albums) items.push_back(album_json(album));
    return json{{"items", items}};
}

json tracks_json(const std::vector<mbcore::Track>& tracks) {
    json items = json::array();
    for (const auto& track : tracks) items.push_back(track_json(track));
    return json{{"items", items}};
}

int finish_error(const mbcore::ApiError& error, char** out_err) {
    if (out_err) *out_err = dup_string(error.message);
    return error.status == 0 ? MBCORE_ERR_TRANSPORT : MBCORE_ERR_HTTP;
}

int finish_json(const json& value, char** out_json, char** out_err) {
    if (!out_json) return MBCORE_ERR_INVALID_ARG;
    *out_json = dup_string(value.dump());
    if (!*out_json) {
        if (out_err) *out_err = dup_string("out of memory");
        return MBCORE_ERR_INTERNAL;
    }
    return MBCORE_OK;
}

}  // namespace

extern "C" {

mbcore_client* mbcore_client_create(const char* base_url, const char* token) {
    if (!base_url) return nullptr;
    try {
        return reinterpret_cast<mbcore_client*>(
            new mbcore_client_impl(base_url, token ? token : ""));
    } catch (...) {
        return nullptr;
    }
}

void mbcore_client_destroy(mbcore_client* client) {
    delete reinterpret_cast<mbcore_client_impl*>(client);
}

int mbcore_albums(mbcore_client* client, const char* sort, char** out_json, char** out_err) {
    if (!client || !out_json) return MBCORE_ERR_INVALID_ARG;
    *out_json = nullptr;
    if (out_err) *out_err = nullptr;
    auto* impl = reinterpret_cast<mbcore_client_impl*>(client);
    auto result = impl->api.albums(sort ? sort : "year");
    if (!result) return finish_error(result.error(), out_err);
    return finish_json(albums_json(*result), out_json, out_err);
}

int mbcore_album(mbcore_client* client, int64_t album_id, char** out_json, char** out_err) {
    if (!client || !out_json) return MBCORE_ERR_INVALID_ARG;
    *out_json = nullptr;
    if (out_err) *out_err = nullptr;
    auto* impl = reinterpret_cast<mbcore_client_impl*>(client);
    auto result = impl->api.album(album_id);
    if (!result) return finish_error(result.error(), out_err);
    json value = album_json(result->album);
    json tracks = json::array();
    for (const auto& track : result->tracks) tracks.push_back(track_json(track));
    value["tracks"] = tracks;
    return finish_json(value, out_json, out_err);
}

int mbcore_artists(mbcore_client* client, char** out_json, char** out_err) {
    if (!client || !out_json) return MBCORE_ERR_INVALID_ARG;
    *out_json = nullptr;
    if (out_err) *out_err = nullptr;
    auto* impl = reinterpret_cast<mbcore_client_impl*>(client);
    auto result = impl->api.artists();
    if (!result) return finish_error(result.error(), out_err);
    json items = json::array();
    for (const auto& artist : *result) items.push_back(json{{"id", artist.id}, {"name", artist.name}});
    return finish_json(json{{"items", items}}, out_json, out_err);
}

int mbcore_search(mbcore_client* client, const char* query, char** out_json, char** out_err) {
    if (!client || !out_json || !query) return MBCORE_ERR_INVALID_ARG;
    *out_json = nullptr;
    if (out_err) *out_err = nullptr;
    auto* impl = reinterpret_cast<mbcore_client_impl*>(client);
    auto result = impl->api.search(query);
    if (!result) return finish_error(result.error(), out_err);
    return finish_json(tracks_json(*result), out_json, out_err);
}

int mbcore_stream_url(mbcore_client* client, int64_t track_id, char** out_url, char** out_err) {
    if (!client || !out_url) return MBCORE_ERR_INVALID_ARG;
    *out_url = nullptr;
    if (out_err) *out_err = nullptr;
    auto* impl = reinterpret_cast<mbcore_client_impl*>(client);
    *out_url = dup_string(impl->api.stream_url(track_id));
    if (!*out_url) {
        if (out_err) *out_err = dup_string("out of memory");
        return MBCORE_ERR_INTERNAL;
    }
    return MBCORE_OK;
}

void mb_free(char* ptr) { std::free(ptr); }

const char* mbcore_version(void) { return "0.1.0"; }

}  // extern "C"
