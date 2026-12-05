/* mb.http_core_impl.cpp — ядро HTTP API: healthz, библиотека, поиск, стриминг,
 * метаданные треков, обложки, тексты песен и клиентские паки.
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
import mb.plugins;
import mb.jobs;
import :shared;
#include "mb.http_shared.hpp"

namespace Mb::httpd {

namespace {

void streamTranscoded(tcp::socket& sock, const http::request<http::string_body>& req,
                       const Mb::TrackRow& track, const std::string& fmt) {
    std::string codec_args;
    std::string content_type;
    if (fmt == "alac") {
        codec_args = "-c:a alac -f mp4 -movflags +frag_keyframe+empty_moov";
        content_type = "audio/mp4";
    } else if (fmt == "aac256") {
        codec_args = "-c:a aac -b:a 256k -f adts";
        content_type = "audio/aac";
    } else if (fmt == "aac128") {
        codec_args = "-c:a aac -b:a 128k -f adts";
        content_type = "audio/aac";
    } else {
        return sendError(sock, req, http::status::bad_request, "unknown fmt");
    }

    // ffmpeg пишет в stdout; тело уходит чанками (chunked) — без Content-Length/seek.
    const std::string command = "ffmpeg -hide_banner -loglevel error -i " +
                                shellQuote(track.path) + " -map 0:a:0 -map_metadata -1 " +
                                codec_args + " pipe:1";
    FILE* pipe = ::popen(command.c_str(), "r");
    if (!pipe) return sendError(sock, req, http::status::internal_server_error, "ffmpeg failed");

    http::response<http::buffer_body> res{http::status::ok, req.version()};
    res.set(http::field::content_type, content_type);
    res.set(http::field::server, "musicbox/" + std::string(Mb::version));
    res.chunked(true);
    res.keep_alive(false);

    beast::error_code stream_ec;
    http::response_serializer<http::buffer_body> sr{res};
    http::write_header(sock, sr, stream_ec);
    if (stream_ec) {
        ::pclose(pipe);
        return;
    }

    std::array<char, 64 * 1024> chunk_buffer{};
    while (true) {
        const auto got = ::fread(chunk_buffer.data(), 1, chunk_buffer.size(), pipe);
        if (got == 0) break;
        res.body().data = chunk_buffer.data();
        res.body().size = got;
        res.body().more = true;
        http::write(sock, sr, stream_ec);
        if (stream_ec == http::error::need_buffer) {
            stream_ec = {};
            continue;
        }
        if (stream_ec) break;
    }
    if (!stream_ec) {
        res.body().data = nullptr;
        res.body().size = 0;
        res.body().more = false;
        http::write(sock, sr, stream_ec);  // финализируем chunked-поток
    }
    ::pclose(pipe);
}

void streamTrack(tcp::socket& sock, const http::request<http::string_body>& req,
                  std::int64_t track_id, Mb::Db& database, const std::string& fmt) {
    auto t = database.track(track_id);
    if (!t) return sendError(sock, req, http::status::not_found, "track not found");
    if (fmt != "original") return streamTranscoded(sock, req, *t, fmt);

    std::error_code ec;
    const auto total = std::filesystem::file_size(t->path, ec);
    if (ec) return sendError(sock, req, http::status::not_found, "file missing");

    // ETag = размер + mtime: дешёвый признак «файл не менялся» для If-Range и кэшей.
    std::uint64_t mtime_ticks = 0;
    if (const auto mtime = std::filesystem::last_write_time(t->path, ec); !ec) {
        mtime_ticks = static_cast<std::uint64_t>(mtime.time_since_epoch().count());
    }
    const std::string etag = "\"" + std::to_string(total) + "-" + std::to_string(mtime_ticks) + "\"";

    std::uint64_t start = 0;
    std::uint64_t end = total - 1;
    bool partial = false;
    // If-Range: если клиент прислал чужой ETag — отдаём файл целиком (без 206).
    bool range_allowed = true;
    if (const auto it = req.find(http::field::if_range); it != req.end()) {
        range_allowed = std::string(it->value()) == etag;
    }
    if (range_allowed) {
        if (const auto it = req.find(http::field::range); it != req.end()) {
            if (!parseRange(std::string(it->value()), total, start, end)) {
                http::response<http::string_body> res{http::status::range_not_satisfiable, req.version()};
                res.set(http::field::content_range, "bytes */" + std::to_string(total));
                res.set(http::field::content_type, "application/json");
                res.body() = makeObject({{"type", "about:blank"},
                                          {"title", "Range Not Satisfiable"},
                                          {"status", 416}}).dump();
                res.prepare_payload();
                res.keep_alive(false);
                http::write(sock, res);
                return;
            }
            partial = true;
        }
    }

    std::ifstream file(t->path, std::ios::binary);
    if (!file) return sendError(sock, req, http::status::internal_server_error, "cannot open file");
    file.seekg(static_cast<std::streamoff>(start));

    http::response<http::buffer_body> res{partial ? http::status::partial_content : http::status::ok,
                                          req.version()};
    res.set(http::field::content_type, contentTypeFor(t->format));
    res.set(http::field::accept_ranges, "bytes");
    res.set(http::field::etag, etag);
    if (partial) {
        res.set(http::field::content_range, "bytes " + std::to_string(start) + "-" +
                                                std::to_string(end) + "/" + std::to_string(total));
    }
    res.content_length(end - start + 1);
    res.keep_alive(false);

    beast::error_code stream_ec;
    http::response_serializer<http::buffer_body> sr{res};
    http::write_header(sock, sr, stream_ec);
    if (stream_ec) return;

    std::array<char, 64 * 1024> chunk_buffer{};
    std::uint64_t remaining = end - start + 1;
    while (remaining > 0) {
        const auto chunk = std::min<std::uint64_t>(remaining, chunk_buffer.size());
        file.read(chunk_buffer.data(), static_cast<std::streamsize>(chunk));
        const auto got = static_cast<std::uint64_t>(file.gcount());
        if (got == 0) break;
        res.body().data = chunk_buffer.data();
        res.body().size = got;
        res.body().more = remaining > got;
        remaining -= got;
        // Beast: need_buffer — это штатный сигнал «дай следующий кусок тела».
        http::write(sock, sr, stream_ec);
        if (stream_ec == http::error::need_buffer) {
            stream_ec = {};
            continue;
        }
        if (stream_ec) return;
    }
}

}  // namespace

bool routeCore(Ctx& ctx) {
    auto& sock = ctx.sock;
    const auto& req = ctx.req;
    const auto& r = ctx.route;
    const auto& seg = r.segments;
    const auto& cfg = ctx.cfg;
    auto& database = ctx.database;
    auto& plugins = ctx.plugins;

    // healthz доступен без Bearer-токена (проверка живости).
    if (seg.size() == 3 && seg[2] == "healthz" && req.method() == http::verb::get) {
        sendJson(sock, req, http::status::ok,
                 makeObject({{"status", "ok"}, {"version", std::string(Mb::version)}}));
        return true;
    }

    if (seg[2] == "library") {
        if (seg.size() == 4 && seg[3] == "albums" && req.method() == http::verb::get) {
            std::string sort = "year";
            if (const auto s = queryParam(r.query, "sort")) sort = *s;
            json items = json::array();
            for (const auto& a : database.albums(sort)) items.push_back(albumJson(a));
            sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
            return true;
        }
        if (seg.size() == 5 && seg[3] == "albums" && req.method() == http::verb::get) {
            const auto id = pathId(sock, req, seg[4]);
            if (!id) return true;
            auto album = database.album(*id);
            if (!album) {
                sendError(sock, req, http::status::not_found, "album not found");
                return true;
            }
            json j = albumJson(*album);
            json tracks = json::array();
            for (const auto& t : database.tracksOfAlbum(*id)) tracks.push_back(trackJson(t));
            j["tracks"] = tracks;
            sendJson(sock, req, http::status::ok, j);
            return true;
        }
        if (seg.size() == 4 && seg[3] == "artists" && req.method() == http::verb::get) {
            json items = json::array();
            for (const auto& [id, name] : database.artists())
                items.push_back(makeObject({{"id", id}, {"name", name}}));
            sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
            return true;
        }
        if (seg.size() == 4 && seg[3] == "tracks" && req.method() == http::verb::get) {
            // ?limit=N — default 100, максимум 500 (значения вне диапазона клампятся).
            int limit = 100;
            if (const auto value = queryParam(r.query, "limit")) {
                try {
                    limit = std::clamp(std::stoi(*value), 1, 500);
                } catch (const std::exception&) {
                    sendError(sock, req, http::status::bad_request, "limit must be a number");
                    return true;
                }
            }
            json items = json::array();
            for (const auto& t : database.allTracks(limit)) items.push_back(trackJson(t));
            sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
            return true;
        }
        if (seg.size() == 4 && seg[3] == "scan" && req.method() == http::verb::post) {
            const auto stats = Mb::scan(database, cfg.library_roots, cfg.data_dir / "split");
            sendJson(sock, req, http::status::ok,
                      makeObject({{"files", stats.files}, {"added", stats.added},
                                   {"skipped", stats.skipped}, {"failed", stats.failed},
                                   {"warnings", stats.warnings}}));
            return true;
        }
    }

    if (seg.size() == 3 && seg[2] == "search" && req.method() == http::verb::get) {
        const auto q = queryParam(r.query, "q");
        if (!q || q->empty()) {
            sendError(sock, req, http::status::bad_request, "q is required");
            return true;
        }
        json items = json::array();
        for (const auto& t : database.search(*q)) items.push_back(trackJson(t));
        sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
        return true;
    }

    if (seg.size() == 5 && seg[2] == "tracks" && seg[4] == "stream" && req.method() == http::verb::get) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return true;
        const auto fmt = queryParam(r.query, "fmt").value_or("original");
        if (fmt != "original" && fmt != "alac" && fmt != "aac256" && fmt != "aac128") {
            sendError(sock, req, http::status::bad_request,
                      "fmt must be original|alac|aac256|aac128");
            return true;
        }
        streamTrack(sock, req, *id, database, fmt);
        return true;
    }

    if (seg.size() == 5 && seg[2] == "tracks" && seg[4] == "metadata" &&
        req.method() == http::verb::patch) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return true;
        const auto body = parseBody(sock, req);
        if (!body) return true;
        if (!database.track(*id)) {
            sendError(sock, req, http::status::not_found, "track not found");
            return true;
        }
        std::optional<std::string> title;
        std::optional<int> year;
        std::optional<std::string> genre;
        if (body->contains("title") && (*body)["title"].is_string()) {
            title = (*body)["title"].get<std::string>();
        }
        if (body->contains("year") && (*body)["year"].is_number_integer()) {
            year = (*body)["year"].get<int>();
        }
        if (body->contains("genre") && (*body)["genre"].is_string()) {
            genre = (*body)["genre"].get<std::string>();
        }
        database.updateTrackMetadata(*id, title, year, genre);
        const auto updated = database.track(*id);
        if (!updated) {
            sendError(sock, req, http::status::not_found, "track not found");
            return true;
        }
        sendJson(sock, req, http::status::ok, trackJson(*updated));
        return true;
    }

    if (seg.size() == 4 && seg[2] == "artwork" && req.method() == http::verb::get) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return true;
        const auto album = database.album(*id);
        if (!album || album->cover_path.empty()) {
            sendError(sock, req, http::status::not_found, "artwork not found");
            return true;
        }
        std::ifstream file(album->cover_path, std::ios::binary);
        if (!file) {
            sendError(sock, req, http::status::not_found, "artwork file missing");
            return true;
        }
        const std::string bytes((std::istreambuf_iterator<char>(file)),
                                std::istreambuf_iterator<char>());
        sendBytes(sock, req, "image/jpeg", bytes);
        return true;
    }

    if (seg.size() == 5 && seg[2] == "tracks" && seg[4] == "lyrics" && req.method() == http::verb::get) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return true;
        const auto track = database.track(*id);
        if (!track) {
            sendError(sock, req, http::status::not_found, "track not found");
            return true;
        }
        std::optional<json> lyrics;
        for (const auto& provider_id : enabledProviderIds(plugins, "metadata.lyrics")) {
            const auto result = plugins.metadataFetch(
                provider_id,
                makeObject({{"kind", "lyrics"},
                            {"artist", track->artist},
                            {"title", track->title},
                            {"album", track->album}}).dump());
            if (!result) continue;
            try {
                lyrics = json::parse(*result);
                break;
            } catch (const std::exception&) {
                // мусор от провайдера — пробуем следующий
            }
        }
        if (!lyrics) {
            sendError(sock, req, http::status::not_found, "no lyrics provider answer");
            return true;
        }
        sendJson(sock, req, http::status::ok,
                 makeObject({{"plain", (*lyrics).value("plain", json(nullptr))},
                             {"synced", (*lyrics).value("synced", json(nullptr))},
                             {"source", (*lyrics).value("source", "provider")}}));
        return true;
    }

    if (seg.size() == 3 && seg[2] == "packs" && req.method() == http::verb::get) {
        json items = json::array();
        std::error_code ec;
        if (std::filesystem::is_directory(cfg.packs_dir, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(cfg.packs_dir, ec)) {
                if (!entry.is_directory(ec)) continue;
                const auto manifest_path = entry.path() / "manifest.json";
                if (!std::filesystem::exists(manifest_path, ec)) continue;
                std::ifstream manifest_stream(manifest_path);
                try {
                    json manifest = json::parse(manifest_stream);
                    manifest["dir"] = entry.path().filename().string();
                    items.push_back(manifest);
                } catch (const std::exception&) {
                    // битый манифест пропускаем
                }
            }
        }
        sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
        return true;
    }

    return false;
}

}  // namespace Mb::httpd
