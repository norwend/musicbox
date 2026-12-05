/* mb.http_media_impl.cpp — медиа-маршруты HTTP API: провайдеры, плейлисты,
 * избранное (favorites), история прослушиваний (plays/recent),
 * загрузка и импорт, фоновые задачи, scrobble, рекомендации, обогащение.
 *
 * Implementation unit модуля mb.http; общие помощники — в партиции mb.http:shared.
 */

module;

#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <nlohmann/json.hpp>

module mb.http;

import std;
import mb.core;
import mb.db;
import mb.library;
import mb.net;
import mb.plugins;
import mb.jobs;
import :shared;
#include "mb.http_shared.hpp"

namespace Mb::httpd {

namespace {

std::optional<std::string> boundaryOf(const std::string& content_type) {
    const std::string key = "boundary=";
    const auto pos = content_type.find(key);
    if (pos == std::string::npos) return std::nullopt;
    std::string boundary = content_type.substr(pos + key.size());
    if (!boundary.empty() && boundary.front() == '"') boundary.erase(boundary.begin());
    if (!boundary.empty() && boundary.back() == '"') boundary.pop_back();
    if (boundary.empty()) return std::nullopt;
    return boundary;
}

// Имя файла из браузера/клиента: только basename и безопасные символы.
std::string safeFilename(std::string name) {
    if (const auto slash = name.find_last_of("/\\"); slash != std::string::npos) {
        name = name.substr(slash + 1);
    }
    std::string out;
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
        out.push_back(ok ? c : '_');
    }
    if (out.empty()) out = "upload.bin";
    return out;
}

struct UploadPart {
    std::string filename;
    std::string data;
};

std::vector<UploadPart> parseMultipart(const std::string& body, const std::string& boundary) {
    std::vector<UploadPart> parts;
    const std::string delimiter = "--" + boundary;
    std::size_t pos = 0;
    while (true) {
        const auto delim_pos = body.find(delimiter, pos);
        if (delim_pos == std::string::npos) break;
        std::size_t part_start = delim_pos + delimiter.size();
        const bool final_part = part_start + 1 < body.size() && body[part_start] == '-' &&
                                body[part_start + 1] == '-';
        if (final_part) break;
        if (part_start + 1 < body.size() && body[part_start] == '\r' && body[part_start + 1] == '\n') {
            part_start += 2;
        }
        const auto headers_end = body.find("\r\n\r\n", part_start);
        if (headers_end == std::string::npos) break;
        const std::string headers = body.substr(part_start, headers_end - part_start);
        std::string filename;
        if (const auto cd = headers.find("Content-Disposition:"); cd != std::string::npos) {
            const auto line_end = headers.find("\r\n", cd);
            const std::string line = headers.substr(
                cd, line_end == std::string::npos ? std::string::npos : line_end - cd);
            if (const auto fpos = line.find("filename=\""); fpos != std::string::npos) {
                const auto start = fpos + std::string("filename=\"").size();
                if (const auto end = line.find('"', start); end != std::string::npos) {
                    filename = line.substr(start, end - start);
                }
            }
        }
        const auto data_start = headers_end + 4;
        const auto next_delim = body.find(delimiter, data_start);
        if (next_delim == std::string::npos) break;
        std::size_t data_end = next_delim;
        if (data_end >= 2 && body.compare(data_end - 2, 2, "\r\n") == 0) data_end -= 2;
        if (!filename.empty()) parts.push_back({filename, body.substr(data_start, data_end - data_start)});
        pos = next_delim;
    }
    return parts;
}

}  // namespace

bool routeMedia(Ctx& ctx) {
    auto& sock = ctx.sock;
    const auto& req = ctx.req;
    const auto& r = ctx.route;
    const auto& seg = r.segments;
    const auto& cfg = ctx.cfg;
    auto& database = ctx.database;
    auto& plugins = ctx.plugins;
    auto& jobs = ctx.jobs;

    if (seg.size() == 5 && seg[2] == "tracks" && seg[4] == "enrich" &&
        req.method() == http::verb::post) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return true;
        const auto track = database.track(*id);
        if (!track) {
            sendError(sock, req, http::status::not_found, "track not found");
            return true;
        }
        const std::string job_id = jobs.create("enrich:track:" + std::to_string(*id));
        std::thread([job_id, song = *track, &jobs, &database, &plugins,
                     art_dir = cfg.data_dir / "art"]() {
            jobs.markRunning(job_id);
            try {
                json merged = json::array();
                for (const auto& provider_id : enabledProviderIds(plugins, "metadata.lookup")) {
                    const auto result = plugins.metadataSearch(
                        provider_id,
                        makeObject({{"query", song.title + " " + song.artist}}).dump());
                    if (!result) {
                        jobs.appendLog(job_id, "provider " + provider_id + ": " + result.error());
                        continue;
                    }
                    try {
                        const json document = json::parse(*result);
                        if (document.contains("candidates") && document["candidates"].is_array()) {
                            for (const auto& candidate : document["candidates"]) {
                                merged.push_back(candidate);
                            }
                        }
                    } catch (const std::exception&) {
                        jobs.appendLog(job_id, "provider " + provider_id + ": bad JSON");
                    }
                }
                if (merged.empty()) throw std::runtime_error("no candidates from metadata providers");

                json result = makeObject(
                    {{"track", makeObject({{"id", song.id},
                                           {"title", song.title},
                                           {"artist", song.artist},
                                           {"album", song.album}})},
                     {"candidates", merged}});

                if (merged[0].contains("release_mbid") &&
                    merged[0]["release_mbid"].is_string() &&
                    !merged[0]["release_mbid"].get<std::string>().empty()) {
                    const std::string release_mbid = merged[0]["release_mbid"].get<std::string>();
                    for (const auto& provider_id : enabledProviderIds(plugins, "metadata.artwork")) {
                        const auto cover = plugins.metadataFetch(
                            provider_id,
                            makeObject({{"kind", "cover"},
                                        {"release_mbid", release_mbid}}).dump());
                        if (!cover) continue;
                        try {
                            const json document = json::parse(*cover);
                            if (!document.contains("cover_url") ||
                                !document["cover_url"].is_string()) {
                                continue;
                            }
                            const auto response =
                                Mb::httpGet(document["cover_url"].get<std::string>());
                            if (response.status != 200) continue;
                            std::filesystem::create_directories(art_dir);
                            const auto cover_path = art_dir / (std::to_string(song.album_id) + ".jpg");
                            std::ofstream out(cover_path, std::ios::binary);
                            out.write(response.body.data(),
                                      static_cast<std::streamsize>(response.body.size()));
                            out.close();
                            database.setAlbumCover(song.album_id, cover_path.string());
                            result["cover_url"] =
                                "/api/v1/artwork/" + std::to_string(song.album_id);
                            jobs.appendLog(job_id, "cover via " + provider_id + " (" +
                                                       std::to_string(response.body.size()) +
                                                       " bytes)");
                            break;
                        } catch (const std::exception&) {
                            // мусор от провайдера — пробуем следующий
                        }
                    }
                }
                jobs.finish(job_id, result.dump());
            } catch (const std::exception& e) {
                jobs.fail(job_id, std::string("enrich failed: ") + e.what());
            }
        }).detach();
        sendJson(sock, req, http::status::accepted,
                 makeObject({{"id", job_id}, {"status", "queued"}}));
        return true;
    }

    if (seg.size() == 3 && seg[2] == "playlists" && req.method() == http::verb::get) {
        json items = json::array();
        for (const auto& playlist : database.playlists()) {
            items.push_back(makeObject({{"id", playlist.id},
                                        {"name", playlist.name},
                                        {"description", playlist.description},
                                        {"visibility", playlist.visibility},
                                        {"track_count", playlist.track_count},
                                        {"cover_url", nullptr},
                                        {"shared", false}}));
        }
        sendJson(sock, req, http::status::ok, items);
        return true;
    }
    if (seg.size() == 3 && seg[2] == "playlists" && req.method() == http::verb::post) {
        const auto body = parseBody(sock, req);
        if (!body) return true;
        const std::string name = body->value("name", "");
        if (name.empty()) {
            sendError(sock, req, http::status::bad_request, "name is required");
            return true;
        }
        const std::string description = body->value("description", "");
        const std::string visibility = body->value("visibility", "private");
        if (visibility != "private" && visibility != "friends" && visibility != "public") {
            sendError(sock, req, http::status::bad_request, "bad visibility");
            return true;
        }
        const auto id = database.createPlaylist(name, description, visibility);
        const auto playlist = database.playlist(id);
        if (!playlist) {
            sendError(sock, req, http::status::internal_server_error, "create failed");
            return true;
        }
        sendJson(sock, req, http::status::created,
                 makeObject({{"id", playlist->id},
                             {"name", playlist->name},
                             {"description", playlist->description},
                             {"visibility", playlist->visibility},
                             {"track_count", playlist->track_count},
                             {"cover_url", nullptr},
                             {"shared", false}}));
        return true;
    }
    if (seg.size() == 4 && seg[2] == "playlists" && req.method() == http::verb::get) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return true;
        const auto playlist = database.playlist(*id);
        if (!playlist) {
            sendError(sock, req, http::status::not_found, "playlist not found");
            return true;
        }
        json tracks = json::array();
        for (const auto track_id : database.playlistTrackIds(*id)) {
            if (const auto track = database.track(track_id)) tracks.push_back(trackJson(*track));
        }
        sendJson(sock, req, http::status::ok,
                 makeObject({{"id", playlist->id},
                             {"name", playlist->name},
                             {"description", playlist->description},
                             {"visibility", playlist->visibility},
                             {"track_count", playlist->track_count},
                             {"cover_url", nullptr},
                             {"shared", false},
                             {"tracks", tracks}}));
        return true;
    }
    if (seg.size() == 4 && seg[2] == "playlists" && req.method() == http::verb::patch) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return true;
        const auto body = parseBody(sock, req);
        if (!body) return true;
        if (!database.playlist(*id)) {
            sendError(sock, req, http::status::not_found, "playlist not found");
            return true;
        }
        std::optional<std::string> name;
        std::optional<std::string> description;
        std::optional<std::string> visibility;
        if (body->contains("name") && (*body)["name"].is_string()) name = (*body)["name"].get<std::string>();
        if (body->contains("description") && (*body)["description"].is_string()) {
            description = (*body)["description"].get<std::string>();
        }
        if (body->contains("visibility") && (*body)["visibility"].is_string()) {
            visibility = (*body)["visibility"].get<std::string>();
        }
        database.updatePlaylist(*id, name, description, visibility);
        const auto playlist = database.playlist(*id);
        sendJson(sock, req, http::status::ok,
                 makeObject({{"id", playlist->id},
                             {"name", playlist->name},
                             {"description", playlist->description},
                             {"visibility", playlist->visibility},
                             {"track_count", playlist->track_count},
                             {"cover_url", nullptr},
                             {"shared", false}}));
        return true;
    }
    if (seg.size() == 4 && seg[2] == "playlists" && req.method() == http::verb::delete_) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return true;
        if (!database.playlist(*id)) {
            sendError(sock, req, http::status::not_found, "playlist not found");
            return true;
        }
        database.deletePlaylist(*id);
        sendEmpty(sock, req, http::status::no_content);
        return true;
    }
    if (seg.size() == 5 && seg[2] == "playlists" && seg[4] == "items" &&
        req.method() == http::verb::post) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return true;
        if (!database.playlist(*id)) {
            sendError(sock, req, http::status::not_found, "playlist not found");
            return true;
        }
        const auto body = parseBody(sock, req);
        if (!body) return true;
        std::vector<std::int64_t> track_ids;
        if (body->contains("track_ids") && (*body)["track_ids"].is_array()) {
            for (const auto& item : (*body)["track_ids"]) {
                try {
                    track_ids.push_back(std::stoll(item.get<std::string>()));
                } catch (const std::exception&) {
                    // не число — игнорируем
                }
            }
        }
        if (track_ids.empty()) {
            sendError(sock, req, http::status::bad_request, "track_ids are required");
            return true;
        }
        for (const auto track_id : track_ids) {
            if (!database.track(track_id)) {
                sendError(sock, req, http::status::not_found, "track not found");
                return true;
            }
        }
        database.addPlaylistTracks(*id, track_ids);
        sendEmpty(sock, req, http::status::no_content);
        return true;
    }
    if (seg.size() == 5 && seg[2] == "playlists" && seg[4] == "items" &&
        req.method() == http::verb::delete_) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return true;
        if (!database.playlist(*id)) {
            sendError(sock, req, http::status::not_found, "playlist not found");
            return true;
        }
        const auto body = parseBody(sock, req);
        if (!body) return true;
        std::vector<std::int64_t> track_ids;
        if (body->contains("track_ids") && (*body)["track_ids"].is_array()) {
            for (const auto& item : (*body)["track_ids"]) {
                try {
                    track_ids.push_back(std::stoll(item.get<std::string>()));
                } catch (const std::exception&) {
                    // пропускаем
                }
            }
        }
        if (track_ids.empty()) {
            sendError(sock, req, http::status::bad_request, "track_ids are required");
            return true;
        }
        database.removePlaylistTracks(*id, track_ids);
        sendEmpty(sock, req, http::status::no_content);
        return true;
    }
    // Переключатель избранного плейлиста: POST — добавить, DELETE — убрать.
    if (seg.size() == 5 && seg[2] == "playlists" && seg[4] == "favorite" &&
        (req.method() == http::verb::post || req.method() == http::verb::delete_)) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return true;
        if (!database.playlist(*id)) {
            sendError(sock, req, http::status::not_found, "playlist not found");
            return true;
        }
        if (req.method() == http::verb::post) database.addFavorite("playlist", *id);
        else database.removeFavorite("playlist", *id);
        sendEmpty(sock, req, http::status::no_content);
        return true;
    }
    // Переключатель избранного альбома (путь library/albums/{id}/favorite).
    if (seg.size() == 6 && seg[2] == "library" && seg[3] == "albums" && seg[5] == "favorite" &&
        (req.method() == http::verb::post || req.method() == http::verb::delete_)) {
        const auto id = pathId(sock, req, seg[4]);
        if (!id) return true;
        if (!database.album(*id)) {
            sendError(sock, req, http::status::not_found, "album not found");
            return true;
        }
        if (req.method() == http::verb::post) database.addFavorite("album", *id);
        else database.removeFavorite("album", *id);
        sendEmpty(sock, req, http::status::no_content);
        return true;
    }

    // Избранное по видам: id берём из favorites (свежие первыми), сами объекты —
    // из библиотеки; удалённые id пропускаются.
    if (seg.size() == 3 && seg[2] == "favorites" && req.method() == http::verb::get) {
        json tracks = json::array();
        for (const auto id : database.favoriteIds("track")) {
            if (const auto track = database.track(id)) tracks.push_back(trackJson(*track));
        }
        json albums = json::array();
        for (const auto id : database.favoriteIds("album")) {
            if (const auto album = database.album(id)) albums.push_back(albumJson(*album));
        }
        json playlists = json::array();
        for (const auto id : database.favoriteIds("playlist")) {
            if (const auto playlist = database.playlist(id)) {
                playlists.push_back(makeObject({{"id", playlist->id},
                                                {"name", playlist->name},
                                                {"description", playlist->description},
                                                {"visibility", playlist->visibility},
                                                {"track_count", playlist->track_count},
                                                {"cover_url", nullptr},
                                                {"shared", false}}));
            }
        }
        sendJson(sock, req, http::status::ok,
                 makeObject({{"tracks", tracks},
                             {"albums", albums},
                             {"playlists", playlists}}));
        return true;
    }

    // Недавние прослушивания: limit default 20, clamp 1..50; дедуп по треку в БД.
    if (seg.size() == 4 && seg[2] == "plays" && seg[3] == "recent" &&
        req.method() == http::verb::get) {
        int limit = 20;
        if (const auto value = queryParam(r.query, "limit")) {
            try {
                limit = std::clamp(std::stoi(*value), 1, 50);
            } catch (const std::exception&) {
                // не число — остаётся дефолт
            }
        }
        json items = json::array();
        for (const auto& [track_id, played_at] : database.recentPlays(limit)) {
            if (const auto track = database.track(track_id)) {
                items.push_back(makeObject({{"track", trackJson(*track)},
                                            {"played_at", played_at}}));
            }
        }
        sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
        return true;
    }

    if (seg.size() == 3 && seg[2] == "providers" && req.method() == http::verb::get) {
        // ?capability=... — фильтр по capability (если не задан — все).
        const auto capability = queryParam(r.query, "capability").value_or("");
        json items = json::array();
        for (const auto& p : plugins.list(capability)) items.push_back(providerJson(p));
        sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
        return true;
    }
    if (seg.size() == 4 && seg[2] == "providers" && req.method() == http::verb::patch) {
        const auto body = parseBody(sock, req);
        if (!body) return true;
        if (!body->contains("enabled") || !(*body)["enabled"].is_boolean()) {
            sendError(sock, req, http::status::bad_request, "enabled (bool) is required");
            return true;
        }
        if (!plugins.setEnabled(seg[3], (*body)["enabled"].get<bool>())) {
            sendError(sock, req, http::status::not_found, "provider not found");
            return true;
        }
        const auto info = plugins.get(seg[3]);
        if (!info) {
            sendError(sock, req, http::status::not_found, "provider not found");
            return true;
        }
        sendJson(sock, req, http::status::ok, providerJson(*info));
        return true;
    }
    // Конфиг провайдера: хранится в БД и применяется через configure() аддона.
    if (seg.size() == 5 && seg[2] == "providers" && seg[4] == "config" &&
        req.method() == http::verb::get) {
        if (!plugins.get(seg[3])) {
            sendError(sock, req, http::status::not_found, "provider not found");
            return true;
        }
        json config = nullptr;
        if (const auto stored = plugins.getConfig(seg[3]); stored && !stored->empty()) {
            try {
                config = json::parse(*stored);
            } catch (const std::exception&) {
                config = *stored;  // не-JSON в БД — отдаём как есть
            }
        }
        sendJson(sock, req, http::status::ok, makeObject({{"config", config}}));
        return true;
    }
    if (seg.size() == 5 && seg[2] == "providers" && seg[4] == "config" &&
        req.method() == http::verb::patch) {
        const auto body = parseBody(sock, req);
        if (!body) return true;
        if (!body->contains("config") || !(*body)["config"].is_object()) {
            sendError(sock, req, http::status::bad_request, "config (object) is required");
            return true;
        }
        if (!plugins.get(seg[3])) {
            sendError(sock, req, http::status::not_found, "provider not found");
            return true;
        }
        const auto applied = plugins.setConfig(seg[3], (*body)["config"].dump());
        if (!applied) {
            sendError(sock, req, http::status::bad_request, applied.error());
            return true;
        }
        const auto info = plugins.get(seg[3]);
        if (!info) {
            sendError(sock, req, http::status::not_found, "provider not found");
            return true;
        }
        sendJson(sock, req, http::status::ok, providerJson(*info));
        return true;
    }
    if (seg.size() == 5 && seg[2] == "providers" && seg[4] == "search" &&
        req.method() == http::verb::post) {
        const auto body = parseBody(sock, req);
        if (!body) return true;
        const std::string query = body->value("query", "");
        if (query.empty()) {
            sendError(sock, req, http::status::bad_request, "query is required");
            return true;
        }
        const auto info = plugins.get(seg[3]);
        if (!info) {
            sendError(sock, req, http::status::not_found, "provider not found");
            return true;
        }
        if (!info->enabled) {
            sendError(sock, req, http::status::conflict, "provider disabled");
            return true;
        }
        const auto result = plugins.metadataSearch(seg[3], makeObject({{"query", query}}).dump());
        if (!result) {
            sendError(sock, req, http::status::bad_gateway, result.error());
            return true;
        }
        try {
            sendJson(sock, req, http::status::ok, json::parse(*result));
            return true;
        } catch (const std::exception&) {
            sendJson(sock, req, http::status::ok, makeObject({{"raw", *result}}));
            return true;
        }
    }

    // Переключатель избранного трека: POST — добавить, DELETE — убрать.
    if (seg.size() == 5 && seg[2] == "tracks" && seg[4] == "favorite" &&
        (req.method() == http::verb::post || req.method() == http::verb::delete_)) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return true;
        if (!database.track(*id)) {
            sendError(sock, req, http::status::not_found, "track not found");
            return true;
        }
        if (req.method() == http::verb::post) database.addFavorite("track", *id);
        else database.removeFavorite("track", *id);
        sendEmpty(sock, req, http::status::no_content);
        return true;
    }

    if (seg.size() == 5 && seg[2] == "tracks" && seg[4] == "scrobble" &&
        req.method() == http::verb::post) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return true;
        const auto track = database.track(*id);
        if (!track) {
            sendError(sock, req, http::status::not_found, "track not found");
            return true;
        }
        const auto body = parseBody(sock, req);
        if (!body) return true;
        const std::string event = body->value("event", "");
        if (event != "start" && event != "play" && event != "pause" && event != "complete") {
            sendError(sock, req, http::status::bad_request,
                      "event must be start|play|pause|complete");
            return true;
        }
        const double duration =
            body->value("duration", static_cast<double>(track->duration));
        const double position = body->value("position", 0.0);
        // История прослушиваний: старт (play с позиции ≤ 1 с) и завершение трека.
        // Повторы допустимы — recentPlays дедуплицирует по track_id.
        if ((event == "play" && position <= 1) || event == "complete") {
            database.recordPlay(*id, static_cast<int>(position));
        }
        const bool eligible =
            event == "complete" || (duration > 0 && position >= duration * 0.5);
        if (!eligible) {
            sendJson(sock, req, http::status::accepted,
                     makeObject({{"scrobbled", false}}));
            return true;
        }
        json payload;
        payload["event"] = event;
        payload["timestamp"] =
            static_cast<std::int64_t>(std::time(nullptr));
        payload["position"] = position;
        payload["track"] = makeObject({{"id", track->id},
                                       {"title", track->title},
                                       {"artist", track->artist},
                                       {"album", track->album}});

        json providers = json::array();
        json errors = json::array();
        for (const auto& provider_id : enabledProviderIds(plugins, "scrobble")) {
            std::string error;
            if (plugins.scrobble(provider_id, payload.dump(), error)) {
                providers.push_back(provider_id);
            } else {
                errors.push_back(provider_id + ": " + error);
            }
        }
        sendJson(sock, req, http::status::accepted,
                 makeObject({{"scrobbled", !providers.empty()},
                             {"providers", providers},
                             {"errors", errors}}));
        return true;
    }

    if (seg.size() == 3 && seg[2] == "recommendations" && req.method() == http::verb::get) {
        const auto track_id_param = queryParam(r.query, "track_id");
        if (!track_id_param) {
            sendError(sock, req, http::status::bad_request, "track_id is required");
            return true;
        }
        std::int64_t track_id = 0;
        try {
            track_id = std::stoll(*track_id_param);
        } catch (const std::exception&) {
            sendError(sock, req, http::status::bad_request, "bad track_id");
            return true;
        }
        const auto track = database.track(track_id);
        if (!track) {
            sendError(sock, req, http::status::not_found, "track not found");
            return true;
        }
        int limit = 5;
        if (const auto quota = queryParam(r.query, "limit")) {
            try {
                limit = std::clamp(std::stoi(*quota), 1, 50);
            } catch (const std::exception&) {
                // оставляем дефолт
            }
        }
        const json query =
            makeObject({{"track", makeObject({{"artist", track->artist},
                                              {"title", track->title}})},
                        {"limit", limit}});
        json cards = json::array();
        json errors = json::array();
        for (const auto& provider_id : enabledProviderIds(plugins, "recommend")) {
            const auto result = plugins.recommend(provider_id, query.dump());
            if (!result) {
                errors.push_back(provider_id + ": " + result.error());
                continue;
            }
            try {
                const json document = json::parse(*result);
                if (document.contains("cards") && document["cards"].is_array()) {
                    for (const auto& card : document["cards"]) cards.push_back(card);
                }
            } catch (const std::exception&) {
                errors.push_back(provider_id + ": bad JSON");
            }
        }
        sendJson(sock, req, http::status::ok,
                 makeObject({{"items", cards}, {"errors", errors}}));
        return true;
    }

    if (seg.size() == 3 && seg[2] == "upload" && req.method() == http::verb::post) {
        const auto ctype = req.find(http::field::content_type);
        if (ctype == req.end()) {
            sendError(sock, req, http::status::bad_request, "multipart/form-data required");
            return true;
        }
        const auto boundary = boundaryOf(std::string(ctype->value()));
        if (!boundary) {
            sendError(sock, req, http::status::bad_request, "boundary missing");
            return true;
        }
        auto parts = parseMultipart(req.body(), *boundary);
        if (parts.empty()) {
            sendError(sock, req, http::status::bad_request, "no files in upload");
            return true;
        }
        const std::string job_id = jobs.create("upload");
        std::thread([job_id, parts = std::move(parts), &jobs, &database,
                     staging = cfg.staging_dir]() {
            jobs.markRunning(job_id);
            std::error_code fs_ec;
            std::filesystem::create_directories(staging, fs_ec);
            int saved = 0;
            std::uint64_t saved_bytes = 0;
            for (std::size_t i = 0; i < parts.size(); ++i) {
                const auto dest = std::filesystem::path(staging) /
                                  (job_id + "-" + std::to_string(i) + "-" + safeFilename(parts[i].filename));
                std::ofstream out(dest, std::ios::binary);
                out.write(parts[i].data.data(), static_cast<std::streamsize>(parts[i].data.size()));
                if (out) {
                    ++saved;
                    saved_bytes += parts[i].data.size();
                }
            }
            const auto stats = Mb::scan(database, {staging});
            jobs.appendLog(job_id, "saved " + std::to_string(saved) + " file(s), imported " +
                                       std::to_string(stats.added));
            jobs.finish(job_id, makeObject({{"saved", saved},
                                            {"saved_bytes", saved_bytes},
                                            {"imported", stats.added}}).dump());
        }).detach();
        sendJson(sock, req, http::status::accepted,
                 makeObject({{"id", job_id}, {"status", "queued"}}));
        return true;
    }

    if (seg.size() == 3 && seg[2] == "import" && req.method() == http::verb::post) {
        const auto body = parseBody(sock, req);
        if (!body) return true;
        const std::string source = body->value("source", "");
        if (source.empty()) {
            sendError(sock, req, http::status::bad_request, "source is required");
            return true;
        }
        const auto info = plugins.get(source);
        if (!info) {
            sendError(sock, req, http::status::not_found, "provider not found");
            return true;
        }
        if (!info->enabled) {
            sendError(sock, req, http::status::conflict, "provider disabled");
            return true;
        }
        const std::string params =
        (body->contains("params") ? (*body)["params"] : json::object()).dump();

        const std::string job_id = jobs.create("import:" + source);
        std::thread([job_id, source, params, &plugins, &jobs, &database, staging = cfg.staging_dir]() {
            jobs.markRunning(job_id);
            auto result = plugins.importSubmit(source, params, staging.string());
            if (!result) {
                jobs.fail(job_id, result.error());
                return;
            }
            // Всё, что аддон скачал в staging, индексируем в библиотеку.
            const auto stats = Mb::scan(database, {staging});
            jobs.appendLog(job_id, "imported " + std::to_string(stats.added) +
                                       " track(s) from staging");
            json merged;
            try {
                merged = json::parse(*result);
            } catch (const std::exception&) {
                merged = makeObject({{"raw", *result}});
            }
            merged["imported"] = stats.added;
            merged["staging"] = staging.string();
            jobs.finish(job_id, merged.dump());
        }).detach();
        sendJson(sock, req, http::status::accepted,
                 makeObject({{"id", job_id}, {"status", "queued"}}));
        return true;
    }

    if (seg.size() == 4 && seg[2] == "jobs" && req.method() == http::verb::get) {
        const auto job = jobs.get(seg[3]);
        if (!job) {
            sendError(sock, req, http::status::not_found, "job not found");
            return true;
        }
        sendJson(sock, req, http::status::ok, jobJson(*job));
        return true;
    }

    if (seg.size() == 3 && seg[2] == "jobs" && req.method() == http::verb::get) {
        json items = json::array();
        for (const auto& job : jobs.list()) items.push_back(jobJson(job));
        sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
        return true;
    }

    return false;
}

}  // namespace Mb::httpd
