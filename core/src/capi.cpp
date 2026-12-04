#include "mbcore/capi.h"

#include "mbcore/api.hpp"
#include "mbcore/http_posix.hpp"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <cstring>
#include <string>

namespace {

using nlohmann::json;

struct ClientImpl {
    MBCore::PosixHttpClient http;
    MBCore::ApiClient api;

    ClientImpl(std::string baseUrl, std::string token)
        : http(), api(http, std::move(baseUrl), std::move(token)) {}
};

char* dupString(std::string_view value) {
    auto* buffer = static_cast<char*>(std::malloc(value.size() + 1));
    if (!buffer) return nullptr;
    std::memcpy(buffer, value.data(), value.size());
    buffer[value.size()] = '\0';
    return buffer;
}

json albumJson(const MBCore::Album& album) {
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

json trackJson(const MBCore::Track& track) {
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

json albumsJson(const std::vector<MBCore::Album>& albums) {
    json items = json::array();
    for (const auto& album : albums) items.push_back(albumJson(album));
    return json{{"items", items}};
}

json tracksJson(const std::vector<MBCore::Track>& tracks) {
    json items = json::array();
    for (const auto& track : tracks) items.push_back(trackJson(track));
    return json{{"items", items}};
}

int finishError(const MBCore::ApiError& error, char** out_err) {
    if (out_err) *out_err = dupString(error.message);
    return error.status == 0 ? MBCORE_ERR_TRANSPORT : MBCORE_ERR_HTTP;
}

int finishJson(const json& value, char** out_json, char** out_err) {
    if (!out_json) return MBCORE_ERR_INVALID_ARG;
    *out_json = dupString(value.dump());
    if (!*out_json) {
        if (out_err) *out_err = dupString("out of memory");
        return MBCORE_ERR_INTERNAL;
    }
    return MBCORE_OK;
}

}  // namespace

extern "C" {

MbcoreClient* mbcoreClientCreate(const char* baseUrl, const char* token) {
    if (!baseUrl) return nullptr;
    try {
        return reinterpret_cast<MbcoreClient*>(
            new ClientImpl(baseUrl, token ? token : ""));
    } catch (...) {
        return nullptr;
    }
}

void mbcoreClientDestroy(MbcoreClient* client) {
    delete reinterpret_cast<ClientImpl*>(client);
}

int mbcoreAlbums(MbcoreClient* client, const char* sort, char** out_json, char** out_err) {
    if (!client || !out_json) return MBCORE_ERR_INVALID_ARG;
    *out_json = nullptr;
    if (out_err) *out_err = nullptr;
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.albums(sort ? sort : "year");
    if (!result) return finishError(result.error(), out_err);
    return finishJson(albumsJson(*result), out_json, out_err);
}

int mbcoreAlbum(MbcoreClient* client, int64_t album_id, char** out_json, char** out_err) {
    if (!client || !out_json) return MBCORE_ERR_INVALID_ARG;
    *out_json = nullptr;
    if (out_err) *out_err = nullptr;
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.album(album_id);
    if (!result) return finishError(result.error(), out_err);
    json value = albumJson(result->album);
    json tracks = json::array();
    for (const auto& track : result->tracks) tracks.push_back(trackJson(track));
    value["tracks"] = tracks;
    return finishJson(value, out_json, out_err);
}

int mbcoreArtists(MbcoreClient* client, char** out_json, char** out_err) {
    if (!client || !out_json) return MBCORE_ERR_INVALID_ARG;
    *out_json = nullptr;
    if (out_err) *out_err = nullptr;
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.artists();
    if (!result) return finishError(result.error(), out_err);
    json items = json::array();
    for (const auto& artist : *result) items.push_back(json{{"id", artist.id}, {"name", artist.name}});
    return finishJson(json{{"items", items}}, out_json, out_err);
}

int mbcoreSearch(MbcoreClient* client, const char* query, char** out_json, char** out_err) {
    if (!client || !out_json || !query) return MBCORE_ERR_INVALID_ARG;
    *out_json = nullptr;
    if (out_err) *out_err = nullptr;
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.search(query);
    if (!result) return finishError(result.error(), out_err);
    return finishJson(tracksJson(*result), out_json, out_err);
}

int mbcoreStreamUrl(MbcoreClient* client, int64_t track_id, char** out_url, char** out_err) {
    if (!client || !out_url) return MBCORE_ERR_INVALID_ARG;
    *out_url = nullptr;
    if (out_err) *out_err = nullptr;
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    *out_url = dupString(impl->api.streamUrl(track_id));
    if (!*out_url) {
        if (out_err) *out_err = dupString("out of memory");
        return MBCORE_ERR_INTERNAL;
    }
    return MBCORE_OK;
}

void mbFree(char* ptr) { std::free(ptr); }

const char* mbcoreVersion(void) { return "0.1.0"; }

}  // extern "C"
