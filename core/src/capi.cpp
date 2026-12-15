#include "mbcore/capi.h"

#include "mbcore/api.hpp"
#include "mbcore/http_posix.hpp"
#include "mbcore/offline.hpp"
#include "mbcore/queue.hpp"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>

#include <unistd.h>

namespace {

using nlohmann::json;

struct ClientImpl {
    MBCore::PosixHttpClient http;
    MBCore::ApiClient api;
    // ASYNC-1: кэш избранного — общий для всех потоков; доступ только под
    // favorites_mutex (чтение — копия JSON, toggle — критическая секция целиком).
    std::optional<json> favorites_cache;  // кэш избранного (U2), заполняется по требованию
    std::mutex favorites_mutex;
    MBCore::Queue queue;  // очередь воспроизведения (next/previous), потокобезопасна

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

MBCore::Track trackFromJson(const json& j) {
    MBCore::Track track;
    track.id = j.value("id", std::int64_t{0});
    track.album_id = j.value("album_id", std::int64_t{0});
    track.title = j.value("title", "");
    track.artist = j.value("artist", "");
    track.album = j.value("album", "");
    track.track_no = j.value("track_no", 0);
    track.duration = j.value("duration", 0);
    track.format = j.value("format", "");
    if (j.contains("playable_formats") && j["playable_formats"].is_array()) {
        for (const auto& item : j["playable_formats"]) {
            if (item.is_string()) track.playable_formats.push_back(item.get<std::string>());
        }
    }
    return track;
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

json playlistJson(const MBCore::Playlist& playlist) {
    return json{{"id", playlist.id},
                {"name", playlist.name},
                {"description", playlist.description},
                {"visibility", playlist.visibility},
                {"track_count", playlist.track_count},
                {"cover_url", nullptr},
                {"shared", false}};
}

json providerJson(const MBCore::Provider& provider) {
    json capabilities = json::array();
    for (const auto& capability : provider.capabilities) capabilities.push_back(capability);
    return json{{"id", provider.id},
                {"name", provider.name},
                {"version", provider.version},
                {"status", provider.status},
                {"enabled", provider.enabled},
                {"capabilities", capabilities}};
}

json profileJson(const MBCore::Profile& profile) {
    return json{{"display_name", profile.display_name},
                {"actor", profile.actor},
                {"instance", profile.instance}};
}

// AUTH-6: в REST expires_at — число; LoginResult хранит его строкой.
json expiresAtJson(const std::string& value) {
    if (!value.empty()) {
        try {
            std::size_t pos = 0;
            const auto number = std::stoll(value, &pos);
            if (pos == value.size()) return number;
        } catch (const std::exception&) {
            // не число — отдаём строку как есть
        }
    }
    return value;
}

json favoritesJson(const MBCore::Favorites& favorites) {
    json tracks = json::array();
    for (const auto& track : favorites.tracks) tracks.push_back(trackJson(track));
    json albums = json::array();
    for (const auto& album : favorites.albums) albums.push_back(albumJson(album));
    json playlists = json::array();
    for (const auto& playlist : favorites.playlists) playlists.push_back(playlistJson(playlist));
    return json{{"tracks", tracks}, {"albums", albums}, {"playlists", playlists}};
}

int finishError(const MBCore::ApiError& error, char** out_err) {
    // BUG-1: коды возврата не меняем (MBCORE_ERR_TRANSPORT = 2), текст — ApiError.message.
    if (out_err) *out_err = dupString(error.message);
    return error.status == 0 ? MBCORE_ERR_TRANSPORT : MBCORE_ERR_HTTP;
}

// Офлайн-функции возвращают JSON напрямую (NULL + out_err при ошибке).
char* finishJsonOrError(const json& value, char** out_err) {
    char* result = dupString(value.dump());
    if (!result && out_err) *out_err = dupString("out of memory");
    return result;
}

char* finishOfflineError(const MBCore::ApiError& error, char** out_err) {
    if (out_err) *out_err = dupString(error.message);
    return nullptr;
}

json offlineTrackJson(const MBCore::OfflineTrack& track) {
    return json{
        {"track_id", track.track_id},
        {"title", track.title},
        {"artist", track.artist},
        {"album", track.album},
        {"path", track.path},
        {"total_bytes", track.total_bytes},
        {"downloaded_bytes", track.downloaded_bytes},
        {"etag", track.etag},
        {"state", track.state},
    };
}

json offlineTracksJson(const std::vector<MBCore::OfflineTrack>& tracks) {
    json items = json::array();
    for (const auto& track : tracks) items.push_back(offlineTrackJson(track));
    return json{{"items", items}};
}

// Задача сервера в формате GET /api/v1/jobs/{id}: result — объект/массив как есть,
// иначе строка; result/error опускаются, когда пустые (как у сервера).
json jobJson(const MBCore::Job& job) {
    json value = json{{"id", job.id},
                      {"kind", job.kind},
                      {"status", job.status},
                      {"progress", job.progress},
                      {"log", job.log}};
    if (!job.result_json.empty()) {
        try {
            auto parsed = json::parse(job.result_json);
            if (parsed.is_object() || parsed.is_array()) value["result"] = std::move(parsed);
            else value["result"] = job.result_json;
        } catch (const std::exception&) {
            value["result"] = job.result_json;
        }
    }
    if (!job.error.empty()) value["error"] = job.error;
    return value;
}

// OfflineManager живёт только внутри вызова; http-клиент клиента не владеется менеджером.
MBCore::OfflineManager makeOfflineManager(ClientImpl* impl, const std::string& dir) {
    std::shared_ptr<MBCore::HttpClient> http(&impl->http, [](MBCore::HttpClient*) {});
    return MBCore::OfflineManager(std::move(http), dir,
                                  MBCORE_OFFLINE_DEFAULT_QUOTA_BYTES);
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

// API-5: playlist_id/track_id приходят строками (id в JSON API — строки/числа).
std::optional<std::pair<std::int64_t, std::int64_t>> parsePlaylistTrackIds(
    const char* playlist_id, const char* track_id) {
    try {
        return std::make_pair(std::stoll(playlist_id), std::stoll(track_id));
    } catch (const std::exception&) {
        return std::nullopt;
    }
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

char* mbcoreTracks(MbcoreClient* client, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.tracks();
    if (!result) return finishOfflineError(result.error(), out_err);
    return finishJsonOrError(tracksJson(*result), out_err);
}

char* mbcorePlaylists(MbcoreClient* client, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.playlists();
    if (!result) return finishOfflineError(result.error(), out_err);
    json items = json::array();
    for (const auto& playlist : *result) items.push_back(playlistJson(playlist));
    return finishJsonOrError(json{{"items", items}}, out_err);
}

char* mbcorePlaylistDetail(MbcoreClient* client, const char* playlist_id, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !playlist_id) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    std::int64_t id = 0;
    try {
        id = std::stoll(playlist_id);
    } catch (const std::exception&) {
        if (out_err) *out_err = dupString("invalid playlist id");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.playlist(id);
    if (!result) return finishOfflineError(result.error(), out_err);
    json value = playlistJson(result->playlist);
    json items = json::array();
    for (const auto& track : result->tracks) items.push_back(trackJson(track));
    value["items"] = items;
    return finishJsonOrError(value, out_err);
}

char* mbcorePlaylistCreate(MbcoreClient* client, const char* name, const char* description,
                           char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !name) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    // API-4: POST /api/v1/playlists; пустая description — пустая строка.
    auto result = impl->api.playlistCreate(name, description ? description : "");
    if (!result) return finishOfflineError(result.error(), out_err);
    return finishJsonOrError(playlistJson(*result), out_err);
}

char* mbcorePlaylistAddTrack(MbcoreClient* client, const char* playlist_id, const char* track_id,
                             char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !playlist_id || !track_id) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    const auto ids = parsePlaylistTrackIds(playlist_id, track_id);
    if (!ids) {
        if (out_err) *out_err = dupString("invalid playlist or track id");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.playlistAddTrack(ids->first, ids->second);
    if (!result) return finishOfflineError(result.error(), out_err);
    return finishJsonOrError(json{{"status", "updated"}}, out_err);
}

char* mbcorePlaylistRemoveTrack(MbcoreClient* client, const char* playlist_id,
                                const char* track_id, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !playlist_id || !track_id) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    const auto ids = parsePlaylistTrackIds(playlist_id, track_id);
    if (!ids) {
        if (out_err) *out_err = dupString("invalid playlist or track id");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.playlistRemoveTrack(ids->first, ids->second);
    if (!result) return finishOfflineError(result.error(), out_err);
    return finishJsonOrError(json{{"status", "updated"}}, out_err);
}

char* mbcoreProviders(MbcoreClient* client, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.providers();
    if (!result) return finishOfflineError(result.error(), out_err);
    json items = json::array();
    for (const auto& provider : *result) items.push_back(providerJson(provider));
    return finishJsonOrError(json{{"items", items}}, out_err);
}

char* mbcoreProviderSetEnabled(MbcoreClient* client, const char* provider_id, int enabled,
                               char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !provider_id) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.providerSetEnabled(provider_id, enabled != 0);
    if (!result) return finishOfflineError(result.error(), out_err);
    return finishJsonOrError(json{{"status", "updated"}}, out_err);
}

char* mbcoreProfile(MbcoreClient* client, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.profile();
    if (!result) return finishOfflineError(result.error(), out_err);
    return finishJsonOrError(profileJson(*result), out_err);
}

char* mbcoreProfileSet(MbcoreClient* client, const char* display_name, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !display_name) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.profileSet(display_name);
    if (!result) return finishOfflineError(result.error(), out_err);
    return finishJsonOrError(json{{"status", "updated"}}, out_err);
}

// AUTH-6: login/logout/change-password. Ошибки — NULL + out_err (как у остальных
// char*-функций); POST не ретраится (BUG-1).
char* mbcoreLogin(MbcoreClient* client, const char* username, const char* password,
                  char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !username || !password) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.login(username, password);
    if (!result) return finishOfflineError(result.error(), out_err);
    return finishJsonOrError(json{{"token", result->token},
                                  {"expires_at", expiresAtJson(result->expires_at)},
                                  {"profile", profileJson(result->profile)}},
                             out_err);
}

char* mbcoreLogout(MbcoreClient* client, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.logout();
    if (!result) return finishOfflineError(result.error(), out_err);
    return finishJsonOrError(json{{"status", "updated"}}, out_err);
}

char* mbcoreChangePassword(MbcoreClient* client, const char* old_password,
                           const char* new_password, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !old_password || !new_password) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.changePassword(old_password, new_password);
    if (!result) return finishOfflineError(result.error(), out_err);
    return finishJsonOrError(json{{"token", result->token},
                                  {"expires_at", expiresAtJson(result->expires_at)}},
                             out_err);
}

char* mbcoreFavorites(MbcoreClient* client, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.favorites();
    if (!result) return finishOfflineError(result.error(), out_err);
    json tracks = json::array();
    for (const auto& track : result->tracks) tracks.push_back(trackJson(track));
    json albums = json::array();
    for (const auto& album : result->albums) albums.push_back(albumJson(album));
    json playlists = json::array();
    for (const auto& playlist : result->playlists) playlists.push_back(playlistJson(playlist));
    return finishJsonOrError(json{{"tracks", tracks},
                                  {"albums", albums},
                                  {"playlists", playlists}},
                             out_err);
}

char* mbcoreFavoriteSet(MbcoreClient* client, const char* kind, const char* item_id, int on,
                        char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !kind || !item_id) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.favoriteSet(kind, item_id, on != 0);
    if (!result) return finishOfflineError(result.error(), out_err);
    return finishJsonOrError(json{{"status", "updated"}}, out_err);
}

char* mbcorePlaysRecent(MbcoreClient* client, int limit, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.playsRecent(limit);
    if (!result) return finishOfflineError(result.error(), out_err);
    json items = json::array();
    for (const auto& play : *result) {
        items.push_back(json{{"track", trackJson(play.track)}, {"played_at", play.played_at}});
    }
    return finishJsonOrError(json{{"items", items}}, out_err);
}

char* mbcoreUpload(MbcoreClient* client, const char* filename, const char* data,
                   size_t data_len, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !filename || (!data && data_len > 0)) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    // data — сырые байты: длина data_len, '\0' внутри допустим (data_len == 0 → пустой файл).
    auto result = impl->api.upload(filename, data ? std::string(data, data_len) : std::string{});
    if (!result) return finishOfflineError(result.error(), out_err);
    return finishJsonOrError(json{{"id", result->id}, {"status", result->status}}, out_err);
}

char* mbcoreJobGet(MbcoreClient* client, const char* job_id, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !job_id) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.job(job_id);
    if (!result) return finishOfflineError(result.error(), out_err);
    return finishJsonOrError(jobJson(*result), out_err);
}

char* mbcoreOfflineDownload(MbcoreClient* client, const char* track_id, const char* title,
                            const char* artist, const char* album, const char* stream_url,
                            const char* dir, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !track_id || !title || !artist || !album || !stream_url || !dir) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto manager = makeOfflineManager(impl, dir);
    auto result = manager.download(track_id, title, artist, album, stream_url);
    if (!result) return finishOfflineError(result.error(), out_err);
    return finishJsonOrError(offlineTrackJson(*result), out_err);
}

char* mbcoreOfflineList(MbcoreClient* client, const char* dir, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !dir) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto manager = makeOfflineManager(impl, dir);
    auto result = manager.list();
    if (!result) return finishOfflineError(result.error(), out_err);
    return finishJsonOrError(offlineTracksJson(*result), out_err);
}

char* mbcoreOfflineRemove(MbcoreClient* client, const char* dir, const char* track_id,
                          char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !dir || !track_id) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto manager = makeOfflineManager(impl, dir);
    auto removed = manager.remove(track_id);
    if (!removed) return finishOfflineError(removed.error(), out_err);
    auto remaining = manager.list();
    if (!remaining) return finishOfflineError(remaining.error(), out_err);
    return finishJsonOrError(offlineTracksJson(*remaining), out_err);
}

void mbFree(char* ptr) { std::free(ptr); }

const char* mbcoreVersion(void) { return "0.2.0"; }

}  // extern "C"

extern "C" {

// U2: возвращает кэш избранного (при первом вызове — GET /favorites).
char* mbcoreFavoritesCached(MbcoreClient* client, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    // ASYNC-1: проверка кэша + заполнение + копия наружу — под одним замком, чтобы
    // параллельные вызовы не гоняли fetch и не читали полузаписанный json.
    std::scoped_lock lock(impl->favorites_mutex);
    if (!impl->favorites_cache) {
        auto result = impl->api.favorites();
        if (!result) return finishOfflineError(result.error(), out_err);
        impl->favorites_cache = favoritesJson(*result);
    }
    const json snapshot = *impl->favorites_cache;  // копирование под замком
    return finishJsonOrError(snapshot, out_err);
}

// U2: чтение состояния избранного из кэша (0/1), без сетевого запроса.
int mbcoreIsFavorite(MbcoreClient* client, const char* kind, const char* item_id,
                     int* out_is_favorite, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !kind || !item_id || !out_is_favorite) {
        if (out_err) *out_err = dupString("invalid argument");
        return MBCORE_ERR_INVALID_ARG;
    }
    *out_is_favorite = 0;
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    // ASYNC-1: кэш (возможно, догружаемый здесь) читается только под замком.
    std::scoped_lock lock(impl->favorites_mutex);
    if (!impl->favorites_cache) {
        auto result = impl->api.favorites();
        if (!result) return finishError(result.error(), out_err);
        impl->favorites_cache = favoritesJson(*result);
    }
    const std::string array = std::string(kind) == "track"   ? "tracks"
                              : std::string(kind) == "album" ? "albums"
                                                             : "playlists";
    const auto& cache = *impl->favorites_cache;
    if (cache.contains(array) && cache[array].is_array()) {
        for (const auto& item : cache[array]) {
            std::string id;
            if (item.contains("id")) {
                if (item["id"].is_number_integer()) id = std::to_string(item["id"].get<std::int64_t>());
                else if (item["id"].is_string()) id = item["id"].get<std::string>();
            }
            if (id == item_id) {
                *out_is_favorite = 1;
                break;
            }
        }
    }
    return MBCORE_OK;
}

// U2: оптимистичный toggle: сохраняем кэш, шлём серверу, при ошибке — откат.
char* mbcoreFavoriteToggle(MbcoreClient* client, const char* kind, const char* item_id, int on,
                           char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !kind || !item_id) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    // ASYNC-1: проверка+изменение+откат — одна критическая секция: параллельный
    // чтение/другой toggle не увидит промежуточное состояние.
    std::scoped_lock lock(impl->favorites_mutex);
    const auto previous = impl->favorites_cache;
    auto result = impl->api.favoriteSet(kind, item_id, on != 0);
    if (!result) {
        impl->favorites_cache = previous;  // откат оптимистичного состояния
        return finishOfflineError(result.error(), out_err);
    }
    // resync кэша по свежей истине сервера.
    if (auto fresh = impl->api.favorites()) {
        impl->favorites_cache = favoritesJson(*fresh);
    }
    return finishJsonOrError(json{{"status", "updated"}}, out_err);
}

// U3: рекомендации по библиотеке — seed выбирает mbcore.
char* mbcoreRecommendationsForLibrary(MbcoreClient* client, int limit, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.recommendationsForLibrary(limit);
    if (!result) return finishOfflineError(result.error(), out_err);
    json items = json::array();
    for (const auto& card : *result) {
        items.push_back(json{{"source", card.source},
                             {"track", card.track},
                             {"artist", card.artist},
                             {"reason", card.reason},
                             {"actions", card.actions}});
    }
    return finishJsonOrError(json{{"items", items}}, out_err);
}

// U4: обложка альбома с дисковым кэшем в cache_dir; возвращает {"path","cached"}.
char* mbcoreArtworkFetch(MbcoreClient* client, const char* artwork_id, const char* cache_dir,
                         char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !artwork_id || !cache_dir) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    const std::string dir(cache_dir);
    const std::string file_name = std::string(artwork_id) + ".jpg";
    const std::filesystem::path path = std::filesystem::path(dir) / file_name;
    std::error_code ec;
    if (std::filesystem::exists(path, ec) && std::filesystem::file_size(path, ec) > 0) {
        return finishJsonOrError(json{{"path", path.string()}, {"cached", true}}, out_err);
    }
    auto body = impl->api.getBytes("/api/v1/artwork/" + std::string(artwork_id));
    // BUG-5 C1: при HTTP ≠ 2xx getBytes возвращает ошибку — файл/каталог не создаём.
    if (!body) return finishOfflineError(body.error(), out_err);
    std::filesystem::create_directories(dir, ec);
    if (ec) return finishOfflineError(MBCore::ApiError{"cannot create cache dir: " + ec.message(), 0},
                                      out_err);
    // ASYNC-1: временный файл уникален для pid+потока, затем атомарный rename;
    // параллельная запись одного id безопасна — побеждает последний rename.
    const std::string tmp = path.string() + ".tmp." + std::to_string(::getpid()) + "." +
                            std::to_string(std::hash<std::thread::id>{}(
                                std::this_thread::get_id()));
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return finishOfflineError(MBCore::ApiError{"cannot write artwork cache", 0}, out_err);
        out.write(body->data(), static_cast<std::streamsize>(body->size()));
        out.close();
        if (!out) {
            std::filesystem::remove(tmp, ec);
            return finishOfflineError(MBCore::ApiError{"cannot write artwork cache", 0}, out_err);
        }
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return finishOfflineError(MBCore::ApiError{"cannot commit artwork cache", 0}, out_err);
    }
    return finishJsonOrError(json{{"path", path.string()}, {"cached", false}}, out_err);
}

// U7: скробблинг события воспроизведения.
char* mbcoreScrobble(MbcoreClient* client, int64_t track_id, const char* event,
                     double position, double duration, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !event) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.scrobble(track_id, event, position, duration);
    if (!result) return finishOfflineError(result.error(), out_err);
    // Сервер возвращает {"scrobbled","providers","errors"} — отдаём как есть.
    char* out = dupString(*result);
    if (!out && out_err) *out_err = dupString("out of memory");
    return out;
}

char* mbcoreQueueSetTracks(MbcoreClient* client, const char* tracks_json, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !tracks_json) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    try {
        const json document = json::parse(tracks_json);
        if (!document.is_array()) {
            if (out_err) *out_err = dupString("tracks must be a json array");
            return nullptr;
        }
        std::vector<MBCore::Track> tracks;
        tracks.reserve(document.size());
        for (const auto& item : document) tracks.push_back(trackFromJson(item));
        impl->queue.setTracks(std::move(tracks));
        return finishJsonOrError(json{{"count", impl->queue.tracks().size()}}, out_err);
    } catch (const std::exception& e) {
        if (out_err) *out_err = dupString(e.what());
        return nullptr;
    }
}

char* mbcoreQueueInsertNext(MbcoreClient* client, const char* track_json, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !track_json) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    try {
        const json document = json::parse(track_json);
        if (!document.is_object()) {
            if (out_err) *out_err = dupString("track must be a json object");
            return nullptr;
        }
        const MBCore::Track track = trackFromJson(document);
        // API-2: вставить после текущего; если текущего нет (пустая очередь) —
        // начать очередь с этого трека.
        if (const auto current = impl->queue.currentIndex()) {
            impl->queue.insert(*current + 1, track);
        } else {
            impl->queue.setTracks({track});
        }
        return finishJsonOrError(json{{"count", impl->queue.tracks().size()}}, out_err);
    } catch (const std::exception& e) {
        if (out_err) *out_err = dupString(e.what());
        return nullptr;
    }
}

char* mbcoreQueueCurrent(MbcoreClient* client, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    const auto current = impl->queue.current();
    if (!current) return dupString("null");
    return finishJsonOrError(trackJson(*current), out_err);
}

char* mbcoreQueueNext(MbcoreClient* client, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    const auto next = impl->queue.next();
    if (!next) return dupString("null");
    return finishJsonOrError(trackJson(*next), out_err);
}

char* mbcoreQueuePrevious(MbcoreClient* client, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    const auto previous = impl->queue.previous();
    if (!previous) return dupString("null");
    return finishJsonOrError(trackJson(*previous), out_err);
}

char* mbcoreQueueSetShuffle(MbcoreClient* client, int on, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    // Чистая обёртка Queue::setShuffle: current не меняем (API-3 / t18 finding API3-1).
    impl->queue.setShuffle(on != 0);
    return finishJsonOrError(json{{"status", "updated"}}, out_err);
}

char* mbcoreQueueUpcoming(MbcoreClient* client, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    json items = json::array();
    for (const auto& track : impl->queue.upcoming()) items.push_back(trackJson(track));
    return finishJsonOrError(json{{"items", items}}, out_err);
}

char* mbcoreLyrics(MbcoreClient* client, int64_t track_id, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto body = impl->api.getBytes("/api/v1/tracks/" + std::to_string(track_id) + "/lyrics");
    if (!body) return finishOfflineError(body.error(), out_err);
    char* out = dupString(*body);
    if (!out && out_err) *out_err = dupString("out of memory");
    return out;
}

char* mbcorePacks(MbcoreClient* client, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto body = impl->api.getBytes("/api/v1/packs");
    if (!body) return finishOfflineError(body.error(), out_err);
    char* out = dupString(*body);
    if (!out && out_err) *out_err = dupString("out of memory");
    return out;
}

char* mbcoreQuotas(MbcoreClient* client, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto body = impl->api.getBytes("/api/v1/federation/quotas");
    if (!body) return finishOfflineError(body.error(), out_err);
    char* out = dupString(*body);
    if (!out && out_err) *out_err = dupString("out of memory");
    return out;
}

}  // extern "C"

char* mbcoreRecommendations(MbcoreClient* client, int64_t track_id, int limit, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.recommendations(track_id, limit);
    if (!result) return finishOfflineError(result.error(), out_err);
    json items = json::array();
    for (const auto& card : *result) {
        json item;
        item["source"] = card.source;
        item["track"] = card.track;
        item["artist"] = card.artist;
        item["reason"] = card.reason;
        item["actions"] = card.actions;
        items.push_back(std::move(item));
    }
    return finishJsonOrError(json{{"items", items}}, out_err);
}

extern "C" {

// PLUG-10: GET /api/v1/feed.
char* mbcoreFeed(MbcoreClient* client, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.feed();
    if (!result) return finishOfflineError(result.error(), out_err);
    char* out = dupString(*result);
    if (!out && out_err) *out_err = dupString("out of memory");
    return out;
}

// PLUG-10: GET /api/v1/tracks/{id}/menu.
char* mbcoreTrackMenu(MbcoreClient* client, int64_t track_id, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.trackMenu(track_id);
    if (!result) return finishOfflineError(result.error(), out_err);
    char* out = dupString(*result);
    if (!out && out_err) *out_err = dupString("out of memory");
    return out;
}

// PLUG-10: GET /api/v1/plugins/menu/profile.
char* mbcoreProfileMenu(MbcoreClient* client, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.profileMenu();
    if (!result) return finishOfflineError(result.error(), out_err);
    char* out = dupString(*result);
    if (!out && out_err) *out_err = dupString("out of memory");
    return out;
}

// PLUG-10: GET /api/v1/plugins/menu/server.
char* mbcoreServerMenu(MbcoreClient* client, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    auto result = impl->api.serverMenu();
    if (!result) return finishOfflineError(result.error(), out_err);
    char* out = dupString(*result);
    if (!out && out_err) *out_err = dupString("out of memory");
    return out;
}

// PLUG-10: POST /api/v1/plugins/{plugin_id}/actions/{action_id}.
char* mbcorePluginAction(MbcoreClient* client, const char* plugin_id, const char* action_id,
                         const char* payload_json, char** out_err) {
    if (out_err) *out_err = nullptr;
    if (!client || !plugin_id || !action_id) {
        if (out_err) *out_err = dupString("invalid argument");
        return nullptr;
    }
    auto* impl = reinterpret_cast<ClientImpl*>(client);
    const std::string payload =
        (payload_json && *payload_json) ? std::string(payload_json) : std::string("{}");
    auto result = impl->api.pluginAction(plugin_id, action_id, payload);
    if (!result) return finishOfflineError(result.error(), out_err);
    char* out = dupString(*result);
    if (!out && out_err) *out_err = dupString("out of memory");
    return out;
}

}  // extern "C"
