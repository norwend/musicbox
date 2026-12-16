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
import mb.net;
import mb.proc;
import mb.auth;
import mb.events;
import :shared;
#include "mb.http_shared.hpp"

namespace Mb::httpd {

namespace {
constexpr std::uint64_t TRANSCODE_CACHE_MAX_BYTES = 2ull * 1024 * 1024 * 1024;  // 2 GiB

// AUTH-followup: пустое после trim значение (AUTH-4: login username/password).
bool isBlank(std::string_view value) {
    return std::ranges::all_of(value, [](unsigned char c) {
        return std::isspace(c) != 0;
    });
}

std::filesystem::path transcodeCacheDir(const std::filesystem::path& data_dir) {
    return data_dir / "cache" / "transcode";
}

std::string transcodeCacheName(std::int64_t track_id, const std::string& fmt) {
    return std::to_string(track_id) + "-" + fmt + (fmt == "alac" ? ".m4a" : ".aac");
}

bool fileReady(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) return false;
    const auto size = std::filesystem::file_size(path, ec);
    return !ec && size > 0;
}

// LRU-квота кэша транскодов: суммарный размер ≤ TRANSCODE_CACHE_MAX_BYTES,
// вытесняем самые старые (по mtime).
void maintainTranscodeCache(const std::filesystem::path& dir) {
    std::error_code ec;
    struct Entry {
        std::uint64_t size;
        std::filesystem::file_time_type mtime;
        std::filesystem::path path;
    };
    std::vector<Entry> entries;
    std::uint64_t total = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) return;
        if (!entry.is_regular_file(ec)) continue;
        const auto size = entry.file_size(ec);
        if (ec) continue;
        const auto mtime = entry.last_write_time(ec);
        total += size;
        entries.push_back(Entry{size, mtime, entry.path()});
    }
    std::sort(entries.begin(), entries.end(),
              [](const Entry& a, const Entry& b) { return a.mtime < b.mtime; });
    for (const auto& entry : entries) {
        if (total <= TRANSCODE_CACHE_MAX_BYTES) break;
        std::error_code rm_ec;
        std::filesystem::remove(entry.path, rm_ec);
        if (!rm_ec) total -= entry.size;
    }
}

// Отдаёт готовый кэш-файл целиком (200 + Content-Length; Range для транскодов
// не поддерживается — они детерминированы и кэшируются).
void sendCachedFile(tcp::socket& sock, const http::request<http::string_body>& req,
                    const std::filesystem::path& path, const std::string& content_type) {
    std::error_code ec;
    const auto total = std::filesystem::file_size(path, ec);
    if (ec) return sendError(sock, req, http::status::not_found, "file missing");
    std::ifstream file(path, std::ios::binary);
    if (!file) return sendError(sock, req, http::status::internal_server_error, "cannot open file");

    http::response<http::buffer_body> res{http::status::ok, req.version()};
    res.set(http::field::content_type, content_type);
    res.set(http::field::server, "musicbox/" + std::string(Mb::version));
    res.content_length(total);
    res.keep_alive(false);

    beast::error_code stream_ec;
    http::response_serializer<http::buffer_body> sr{res};
    http::write_header(sock, sr, stream_ec);
    if (stream_ec) return;

    std::array<char, 64 * 1024> buffer{};
    std::uint64_t remaining = total;
    while (remaining > 0) {
        const auto chunk = std::min<std::uint64_t>(remaining, buffer.size());
        file.read(buffer.data(), static_cast<std::streamsize>(chunk));
        const auto got = static_cast<std::uint64_t>(file.gcount());
        if (got == 0) break;
        res.body().data = buffer.data();
        res.body().size = got;
        res.body().more = remaining > got;
        remaining -= got;
        http::write(sock, sr, stream_ec);
        if (stream_ec == http::error::need_buffer) {
            stream_ec = {};
            continue;
        }
        if (stream_ec) return;
    }
}

void streamTranscoded(tcp::socket& sock, const http::request<http::string_body>& req,
                       const Mb::TrackRow& track, const std::string& fmt,
                       const std::filesystem::path& data_dir) {
    std::vector<std::string> codec_args;
    std::string content_type;
    if (fmt == "alac") {
        codec_args = {"-c:a", "alac", "-f", "mp4", "-movflags", "+frag_keyframe+empty_moov"};
        content_type = "audio/mp4";
    } else if (fmt == "aac256") {
        codec_args = {"-c:a", "aac", "-b:a", "256k", "-f", "adts"};
        content_type = "audio/aac";
    } else if (fmt == "aac128") {
        codec_args = {"-c:a", "aac", "-b:a", "128k", "-f", "adts"};
        content_type = "audio/aac";
    } else {
        return sendError(sock, req, http::status::bad_request, "unknown fmt");
    }

    const auto cache_dir = transcodeCacheDir(data_dir);
    const auto cache_path = cache_dir / transcodeCacheName(track.id, fmt);
    if (!fileReady(cache_path)) {
        std::error_code fs_ec;
        std::filesystem::create_directories(cache_dir, fs_ec);
        if (fs_ec) {
            return sendError(sock, req, http::status::internal_server_error,
                             "transcode cache unavailable");
        }
        // Атомарный кэш: пишем во временный файл рядом и переименовываем. Один
        // ffmpeg на (track, fmt) — параллельные запросы ждут готовый файл.
        static std::mutex transcode_mutex;
        std::lock_guard lock(transcode_mutex);
        if (!fileReady(cache_path)) {
            maintainTranscodeCache(cache_dir);
            const std::string tmp_path = cache_path.string() + ".tmp";
            std::error_code rm_ec;
            std::filesystem::remove(tmp_path, rm_ec);

            std::vector<std::string> argv{"ffmpeg", "-hide_banner", "-loglevel", "error",
                                          "-y", "-i", track.path, "-map", "0:a:0",
                                          "-map_metadata", "-1"};
            argv.insert(argv.end(), codec_args.begin(), codec_args.end());
            argv.push_back(tmp_path);
            const int rc = Mb::runProcess(argv);
            if (rc != 0 || !fileReady(tmp_path)) {
                std::filesystem::remove(tmp_path, rm_ec);
                return sendError(sock, req, http::status::internal_server_error,
                                 "transcode failed");
            }
            std::error_code rename_ec;
            std::filesystem::rename(tmp_path, cache_path, rename_ec);
            if (rename_ec) {
                std::filesystem::remove(tmp_path, rm_ec);
                return sendError(sock, req, http::status::internal_server_error,
                                 "transcode failed");
            }
        }
    }

    sendCachedFile(sock, req, cache_path, content_type);
}

void streamTrack(tcp::socket& sock, const http::request<http::string_body>& req,
                  std::int64_t track_id, Mb::Db& database, const std::string& fmt,
                  const std::filesystem::path& data_dir) {
    auto t = database.track(track_id);
    if (!t) return sendError(sock, req, http::status::not_found, "track not found");
    if (fmt != "original") return streamTranscoded(sock, req, *t, fmt, data_dir);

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
                res.set(http::field::accept_ranges, "bytes");
                res.set(http::field::content_type, "application/problem+json");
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

// ---- авто-теги (POST /api/v1/library/enrich) --------------------------------

// Служебные значения «тега нет»: скан без тегов пишет Unknown Artist/Unknown Album.
bool enrichmentMissing(const std::string& value) {
    return value.empty() || value == "Unknown Artist" || value == "Unknown Album" ||
           value == "Unknown";
}

// Нормализованный кандидат из ответа провайдера метаданных (generic-контракт:
// ядро не знает форму данных конкретного провайдера — только эти поля).
struct EnrichCandidate {
    std::string id;          // непрозрачный идентификатор кандидата у провайдера
    std::string title;
    std::string artist;
    std::string album;
    std::string genre;
    std::string external_id;  // непрозрачный ключ для провайдера обложек (не MBID ядра)
    int year = 0;
};

std::string jsonString(const json& object, const char* key) {
    if (!object.contains(key)) return {};
    const auto& value = object[key];
    if (value.is_string()) return value.get<std::string>();
    if (value.is_number_integer()) return std::to_string(value.get<std::int64_t>());
    return {};
}

// Первый пригодный кандидат: провайдер возвращает нормализованный контракт
// {"results":[{id,title,artist,album,genre,year,external_id,source}]}. Кандидат
// без названия и исполнителя считается пустым и пропускается.
std::optional<EnrichCandidate> firstEnrichCandidate(const std::string& raw) {
    const json document = json::parse(raw);
    if (!document.contains("results") || !document["results"].is_array()) return std::nullopt;
    for (const auto& item : document["results"]) {
        if (!item.is_object()) continue;
        EnrichCandidate candidate;
        candidate.id = jsonString(item, "id");
        candidate.title = jsonString(item, "title");
        candidate.artist = jsonString(item, "artist");
        candidate.album = jsonString(item, "album");
        candidate.genre = jsonString(item, "genre");
        candidate.external_id = jsonString(item, "external_id");
        if (item.contains("year") && item["year"].is_number_integer()) {
            candidate.year = item["year"].get<int>();
        }
        if (candidate.title.empty() && candidate.artist.empty()) continue;
        return candidate;
    }
    return std::nullopt;
}

// Поисковый запрос: "artist title" при известном исполнителе, иначе имя файла
// без ведущего номера трека ("01 - foo.flac" → "foo").
std::string enrichQuery(const Mb::TrackRow& track) {
    if (!enrichmentMissing(track.artist)) return track.title + " " + track.artist;
    std::string query = std::filesystem::path(track.path).stem().string();
    std::size_t pos = 0;
    while (pos < query.size() && query[pos] >= '0' && query[pos] <= '9') ++pos;
    if (pos > 0 && pos < query.size()) {
        while (pos < query.size() && (query[pos] == ' ' || query[pos] == '-' ||
                                      query[pos] == '_' || query[pos] == '.')) {
            ++pos;
        }
        if (pos < query.size()) query = query.substr(pos);
    }
    if (query.empty()) query = track.title;
    return query;
}

// Ошибки провайдеров не фатальны: пишем в лог job'а и идём к следующему.
std::optional<EnrichCandidate> lookupTrackMetadata(Mb::PluginHost& plugins, Mb::JobStore& jobs,
                                                   const std::string& job_id,
                                                   const Mb::TrackRow& track) {
    const auto providers = plugins.enabledWithMetadataSearch();
    if (providers.empty()) {
        jobs.appendLog(job_id, "track " + std::to_string(track.id) +
                                   ": нет включённых провайдеров метаданных");
        return std::nullopt;
    }
    const std::string query = enrichQuery(track);
    for (const auto& provider_id : providers) {
        const auto result =
            plugins.metadataSearch(provider_id, makeObject({{"query", query}}).dump());
        if (!result) {
            jobs.appendLog(job_id, "track " + std::to_string(track.id) + ": " + provider_id +
                                       ": " + result.error());
            continue;
        }
        try {
            if (auto candidate = firstEnrichCandidate(*result)) return candidate;
            jobs.appendLog(job_id, "track " + std::to_string(track.id) + ": " + provider_id +
                                       ": пустой ответ провайдера");
        } catch (const std::exception&) {
            jobs.appendLog(job_id, "track " + std::to_string(track.id) + ": " + provider_id +
                                       ": некорректный JSON");
        }
    }
    return std::nullopt;
}

// Обложка альбома по внешнему идентификатору через провайдера обложек; байты
// скачивает ядро и кладёт в data/art/<album_id>.jpg (как POST /tracks/{id}/enrich).
bool fetchCoverForTrack(Mb::PluginHost& plugins, Mb::Db& database, Mb::JobStore& jobs,
                        const std::string& job_id, const Mb::TrackRow& track,
                        const std::string& external_id,
                        const std::filesystem::path& art_dir) {
    if (external_id.empty()) return false;
    const auto album = database.album(track.album_id);
    if (!album || !album->cover_path.empty()) return false;  // существующую не трогаем
    for (const auto& provider_id : plugins.enabledWithMetadataFetch()) {
        const auto result = plugins.metadataFetch(
            provider_id,
            makeObject({{"kind", "cover"}, {"external_id", external_id}}).dump());
        if (!result) {
            jobs.appendLog(job_id, "track " + std::to_string(track.id) + ": " + provider_id +
                                       ": " + result.error());
            continue;
        }
        try {
            const json document = json::parse(*result);
            if (!document.contains("cover_url") || !document["cover_url"].is_string()) continue;
            const auto response = Mb::httpGet(document["cover_url"].get<std::string>());
            if (response.status != 200 || response.body.empty()) continue;
            std::error_code ec;
            std::filesystem::create_directories(art_dir, ec);
            const auto cover_path = art_dir / (std::to_string(track.album_id) + ".jpg");
            std::ofstream out(cover_path, std::ios::binary);
            if (!out) continue;
            out.write(response.body.data(), static_cast<std::streamsize>(response.body.size()));
            out.close();
            database.setAlbumCover(track.album_id, cover_path.string());
            jobs.appendLog(job_id, "track " + std::to_string(track.id) + ": обложка через " +
                                       provider_id + " (" +
                                       std::to_string(response.body.size()) + " байт)");
            return true;
        } catch (const std::exception&) {
            // мусор от провайдера — пробуем следующий
        }
    }
    return false;
}

// Текст песни через провайдера текстов; сохраняем в track_lyrics, чтобы
// GET /tracks/{id}/lyrics не ходил к провайдеру повторно.
bool fetchLyricsForTrack(Mb::PluginHost& plugins, Mb::Db& database, Mb::JobStore& jobs,
                         const std::string& job_id, const Mb::TrackRow& track) {
    const auto providers = plugins.enabledWithMetadataFetch();
    if (providers.empty()) return false;
    for (const auto& provider_id : providers) {
        const auto result = plugins.metadataFetch(
            provider_id,
            makeObject({{"kind", "lyrics"},
                        {"artist", track.artist},
                        {"title", track.title},
                        {"album", track.album}}).dump());
        if (!result) {
            jobs.appendLog(job_id, "track " + std::to_string(track.id) + ": " + provider_id +
                                       ": " + result.error());
            continue;
        }
        try {
            const json document = json::parse(*result);
            const std::string plain = jsonString(document, "plain");
            const std::string synced = jsonString(document, "synced");
            if (plain.empty() && synced.empty()) continue;
            const std::string source =
                document.contains("source") && document["source"].is_string()
                    ? document["source"].get<std::string>()
                    : provider_id;
            database.saveLyrics(track.id, plain, synced, source);
            jobs.appendLog(job_id, "track " + std::to_string(track.id) + ": текст через " +
                                       provider_id);
            return true;
        } catch (const std::exception&) {
            // мусор от провайдера — пробуем следующий
        }
    }
    return false;
}

json changedFieldsJson(const Mb::TagUpdate& changed) {
    json fields = json::array();
    if (changed.title) fields.push_back("title");
    if (changed.artist) fields.push_back("artist");
    if (changed.album) fields.push_back("album");
    if (changed.year) fields.push_back("year");
    if (changed.genre) fields.push_back("genre");
    return fields;
}

// Воркер job'а "enrich" (по потоку на задачу, как у import/upload): треки
// обрабатываются последовательно, прогресс пишется в JobStore (0..100).
void runLibraryEnrichJob(std::string job_id, std::string apply, std::string scope,
                         std::vector<Mb::TrackRow> tracks, Mb::Db& database,
                         Mb::PluginHost& plugins, Mb::JobStore& jobs,
                         std::filesystem::path art_dir) {
    jobs.markRunning(job_id);
    const int total = static_cast<int>(tracks.size());
    int done = 0;
    int updated = 0;
    int skipped = 0;
    int failed = 0;
    int covers = 0;
    int lyrics = 0;
    json items = json::array();
    try {
        for (const auto& track : tracks) {
            try {
                std::optional<EnrichCandidate> candidate;
                if (apply == "tags" || apply == "covers" || apply == "all") {
                    candidate = lookupTrackMetadata(plugins, jobs, job_id, track);
                }
                if (apply == "tags" || apply == "all") {
                    if (!candidate) {
                        ++skipped;
                        jobs.appendLog(job_id, "track " + std::to_string(track.id) +
                                                   ": совпадений нет, пропуск");
                    } else {
                        const bool overwrite = scope == "all";
                        const auto changed = database.updateTrackMetadata(
                            track.id, candidate->title, candidate->artist, candidate->album,
                            candidate->year, candidate->genre, overwrite);
                        if (changed.any()) {
                            ++updated;
                            items.push_back(makeObject({{"track_id", track.id},
                                                        {"fields", changedFieldsJson(changed)}}));
                            jobs.appendLog(job_id,
                                           "track " + std::to_string(track.id) + ": обновлено (" +
                                               changedFieldsJson(changed).dump() + ")");
                        } else {
                            ++skipped;
                            jobs.appendLog(job_id, "track " + std::to_string(track.id) +
                                                       ": без изменений");
                        }
                    }
                }
                if ((apply == "covers" || apply == "all") && candidate) {
                    if (fetchCoverForTrack(plugins, database, jobs, job_id, track,
                                           candidate->external_id, art_dir)) {
                        ++covers;
                    }
                }
                if (apply == "lyrics" || apply == "all") {
                    // После обновления тегов запрос к провайдеру текстов идёт уже
                    // по новым artist/title; повторное чтение — дешёвый SELECT.
                    const auto fresh = database.track(track.id);
                    if (fresh && fetchLyricsForTrack(plugins, database, jobs, job_id, *fresh)) {
                        ++lyrics;
                    }
                }
            } catch (const std::exception& e) {
                ++failed;
                jobs.appendLog(job_id, "track " + std::to_string(track.id) + ": ошибка: " +
                                           e.what());
            }
            ++done;
            jobs.updateProgress(job_id, total > 0 ? done * 100 / total : 100);
        }
        json result = makeObject({{"kind", "enrich"},
                                  {"apply", apply},
                                  {"scope", scope},
                                  {"tracks", total},
                                  {"updated", updated},
                                  {"skipped", skipped},
                                  {"failed", failed},
                                  {"covers", covers},
                                  {"lyrics", lyrics}});
        result["items"] = std::move(items);
        jobs.finish(job_id, result.dump());
    } catch (const std::exception& e) {
        jobs.fail(job_id, std::string("enrich failed: ") + e.what());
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
    auto& jobs = ctx.jobs;

    // healthz доступен без Bearer-токена (проверка живости).
    if (seg.size() == 3 && seg[2] == "healthz" && req.method() == http::verb::get) {
        sendJson(sock, req, http::status::ok,
                 makeObject({{"status", "ok"}, {"version", std::string(Mb::version)}}));
        return true;
    }

    // AUTH-4: авторизация владельца (вход, выход, смена пароля).
    if (seg[2] == "auth") {
        const auto authError = [&](Mb::Auth::TokenStatus status) {
            const char* error = "invalid_token";
            switch (status) {
                case Mb::Auth::TokenStatus::missing_token: error = "missing_token"; break;
                case Mb::Auth::TokenStatus::invalid_token: error = "invalid_token"; break;
                case Mb::Auth::TokenStatus::session_expired: error = "session_expired"; break;
                case Mb::Auth::TokenStatus::ok: break;
            }
            sendJson(sock, req, http::status::unauthorized, makeObject({{"error", error}}));
        };
        const auto requestAuth = [&]() {
            std::string authorization;
            if (const auto it = req.find(http::field::authorization); it != req.end()) {
                authorization = std::string(it->value());
            }
            return Mb::Auth::authenticate(cfg, database, authorization);
        };

        if (seg.size() == 4 && seg[3] == "login" && req.method() == http::verb::post) {
            json body;
            try {
                body = json::parse(req.body());
            } catch (const std::exception&) {
                sendJson(sock, req, http::status::bad_request,
                         makeObject({{"error", "invalid_request"}}));
                return true;
            }
            if (!body.is_object() || !body.contains("username") ||
                !body["username"].is_string() || !body.contains("password") ||
                !body["password"].is_string()) {
                sendJson(sock, req, http::status::bad_request,
                         makeObject({{"error", "invalid_request"}}));
                return true;
            }
            const auto username = body["username"].get<std::string>();
            const auto password = body["password"].get<std::string>();
            // AUTH-4 (уточнено 2026-12-16): пустые после trim username ИЛИ password → 400.
            // В БД username сравнивается как есть, без trim.
            if (isBlank(username) || isBlank(password)) {
                sendJson(sock, req, http::status::bad_request,
                         makeObject({{"error", "invalid_request"}}));
                return true;
            }
            const auto outcome = Mb::Auth::login(database, username, password);
            if (outcome.status == Mb::Auth::LoginStatus::auth_not_configured) {
                sendJson(sock, req, http::status::service_unavailable,
                         makeObject({{"error", "auth_not_configured"}}));
                return true;
            }
            if (outcome.status == Mb::Auth::LoginStatus::invalid_credentials) {
                sendJson(sock, req, http::status::unauthorized,
                         makeObject({{"error", "invalid_credentials"}}));
                return true;
            }
            const std::string display_name =
                database.setting("profile.display_name", cfg.actor_name);
            const json profile = makeObject({{"display_name", display_name},
                                             {"actor", cfg.actor_name},
                                             {"instance", cfg.instance_host}});
            sendJson(sock, req, http::status::ok,
                     makeObject({{"token", outcome.session.token},
                                 {"expires_at", outcome.session.expires_at},
                                 {"profile", profile}}));
            return true;
        }
        if (seg.size() == 4 && seg[3] == "logout" && req.method() == http::verb::post) {
            const auto auth = requestAuth();
            if (auth.status != Mb::Auth::TokenStatus::ok) {
                authError(auth.status);
                return true;
            }
            Mb::Auth::logout(cfg, database, auth.token);
            sendEmpty(sock, req, http::status::no_content);
            return true;
        }
        if (seg.size() == 4 && seg[3] == "change-password" &&
            req.method() == http::verb::post) {
            const auto auth = requestAuth();
            if (auth.status != Mb::Auth::TokenStatus::ok) {
                authError(auth.status);
                return true;
            }
            json body;
            try {
                body = json::parse(req.body());
            } catch (const std::exception&) {
                sendJson(sock, req, http::status::bad_request,
                         makeObject({{"error", "invalid_request"}}));
                return true;
            }
            if (!body.is_object() || !body.contains("old_password") ||
                !body["old_password"].is_string() || !body.contains("new_password") ||
                !body["new_password"].is_string()) {
                sendJson(sock, req, http::status::bad_request,
                         makeObject({{"error", "invalid_request"}}));
                return true;
            }
            const auto outcome = Mb::Auth::changePassword(
                cfg, database, auth.token, body["old_password"].get<std::string>(),
                body["new_password"].get<std::string>());
            if (outcome.status == Mb::Auth::ChangePasswordStatus::auth_not_configured) {
                sendJson(sock, req, http::status::service_unavailable,
                         makeObject({{"error", "auth_not_configured"}}));
                return true;
            }
            if (outcome.status == Mb::Auth::ChangePasswordStatus::invalid_credentials) {
                sendJson(sock, req, http::status::unauthorized,
                         makeObject({{"error", "invalid_credentials"}}));
                return true;
            }
            if (outcome.status == Mb::Auth::ChangePasswordStatus::invalid_password) {
                sendJson(sock, req, http::status::bad_request,
                         makeObject({{"error", "invalid_password"}}));
                return true;
            }
            sendJson(sock, req, http::status::ok,
                     makeObject({{"token", outcome.session.token},
                                 {"expires_at", outcome.session.expires_at}}));
            return true;
        }
    }

    if (seg[2] == "library") {
        if (seg.size() == 4 && seg[3] == "albums" && req.method() == http::verb::get) {
            std::string sort = "year";
            if (const auto s = queryParam(r.query, "sort")) sort = *s;
            int limit = 500;
            if (const auto value = queryParam(r.query, "limit")) {
                try {
                    limit = std::clamp(std::stoi(*value), 1, 500);
                } catch (const std::exception&) {
                    // не число — дефолт
                }
            }
            json items = json::array();
            int count = 0;
            for (const auto& a : database.albums(sort)) {
                if (count++ >= limit) break;
                items.push_back(albumJson(a));
            }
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
            int limit = 500;
            if (const auto value = queryParam(r.query, "limit")) {
                try {
                    limit = std::clamp(std::stoi(*value), 1, 500);
                } catch (const std::exception&) {
                    // не число — дефолт
                }
            }
            json items = json::array();
            int count = 0;
            for (const auto& [id, name] : database.artists()) {
                if (count++ >= limit) break;
                items.push_back(makeObject({{"id", id}, {"name", name}}));
            }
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
            // ?filter=recent|favorites|needs_enrich|missing.
            const auto filter = queryParam(r.query, "filter");
            json items = json::array();
            if (filter) {
                for (const auto& t : database.tracksFiltered(*filter, limit)) {
                    items.push_back(trackJson(t));
                }
            } else {
                for (const auto& t : database.allTracks(limit)) items.push_back(trackJson(t));
            }
            sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
            return true;
        }
        if (seg.size() == 4 && seg[3] == "enrich" && req.method() == http::verb::post) {
            // Тело опционально: без него — apply:"tags", scope:"missing", limit:50.
            json body = json::object();
            if (!req.body().empty()) {
                const auto parsed = parseBody(sock, req);
                if (!parsed) return true;
                body = *parsed;
                if (!body.is_object()) {
                    sendError(sock, req, http::status::bad_request,
                              "body must be a JSON object");
                    return true;
                }
            }
            std::string apply = "tags";
            if (body.contains("apply")) {
                if (!body["apply"].is_string()) {
                    sendError(sock, req, http::status::bad_request, "apply must be a string");
                    return true;
                }
                apply = body["apply"].get<std::string>();
            }
            if (apply != "tags" && apply != "covers" && apply != "lyrics" && apply != "all") {
                sendError(sock, req, http::status::bad_request,
                          "apply must be tags|covers|lyrics|all");
                return true;
            }
            std::string scope = "missing";
            if (body.contains("scope")) {
                if (!body["scope"].is_string()) {
                    sendError(sock, req, http::status::bad_request, "scope must be a string");
                    return true;
                }
                scope = body["scope"].get<std::string>();
            }
            if (scope != "missing" && scope != "all") {
                sendError(sock, req, http::status::bad_request, "scope must be missing|all");
                return true;
            }
            int limit = 50;
            if (body.contains("limit")) {
                if (!body["limit"].is_number_integer() && !body["limit"].is_number_unsigned()) {
                    sendError(sock, req, http::status::bad_request, "limit must be a number");
                    return true;
                }
                const auto raw = body["limit"].get<std::int64_t>();
                limit = static_cast<int>(std::clamp<std::int64_t>(raw, 1, 500));
            }
            const auto tracks = database.tracksForEnrich(scope, limit);
            const std::string job_id = jobs.create("enrich");
            std::thread(runLibraryEnrichJob, job_id, apply, scope, tracks, std::ref(database),
                        std::ref(plugins), std::ref(jobs), cfg.data_dir / "art")
                .detach();
            sendJson(sock, req, http::status::accepted,
                     makeObject({{"id", job_id}, {"status", "queued"}, {"kind", "enrich"}}));
            return true;
        }
        if (seg.size() == 4 && seg[3] == "scan" && req.method() == http::verb::post) {
            const std::string job_id = jobs.create("scan");
            std::thread([job_id, &database, &jobs, roots = cfg.library_roots,
                         split = cfg.data_dir / "split"]() {
                jobs.markRunning(job_id);
                try {
                    const auto stats = Mb::scan(database, roots, split);
                    // PLUG-2: library.scan_done — завершён ручной скан.
                    Mb::EventBus::instance().publish(
                        "library.scan_done",
                        makeObject({{"added", stats.added},
                                    {"skipped", stats.skipped},
                                    {"failed", stats.failed}})
                            .dump());
                    jobs.finish(job_id,
                                makeObject({{"files", stats.files},
                                            {"added", stats.added},
                                            {"skipped", stats.skipped},
                                            {"failed", stats.failed},
                                            {"warnings", stats.warnings}})
                                    .dump());
                } catch (const std::exception& e) {
                    jobs.fail(job_id, std::string("scan failed: ") + e.what());
                } catch (...) {
                    jobs.fail(job_id, "scan failed: unknown error");
                }
            }).detach();
            sendJson(sock, req, http::status::accepted,
                     makeObject({{"id", job_id}, {"status", "queued"}, {"kind", "scan"}}));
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
        streamTrack(sock, req, *id, database, fmt, cfg.data_dir);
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
        std::optional<std::string> artist;
        std::optional<std::string> album;
        std::optional<int> year;
        std::optional<std::string> genre;
        if (body->contains("title") && (*body)["title"].is_string()) {
            title = (*body)["title"].get<std::string>();
        }
        if (body->contains("artist") && (*body)["artist"].is_string()) {
            artist = (*body)["artist"].get<std::string>();
        }
        // openapi-поле "artists": массив — берём первый элемент (де-факто один
        // исполнитель на трек в схеме фазы 1).
        if (!artist && body->contains("artists") && (*body)["artists"].is_array() &&
            !(*body)["artists"].empty() && (*body)["artists"][0].is_string()) {
            artist = (*body)["artists"][0].get<std::string>();
        }
        if (body->contains("album") && (*body)["album"].is_string()) {
            album = (*body)["album"].get<std::string>();
        }
        if (body->contains("year") && (*body)["year"].is_number_integer()) {
            year = (*body)["year"].get<int>();
        }
        if (body->contains("genre") && (*body)["genre"].is_string()) {
            genre = (*body)["genre"].get<std::string>();
        }
        // Полный PATCH: artist/album тоже применяются (раньше молча игнорировались).
        // mbids/artwork_url не сохраняются в схеме фазы 1 — принимаем как no-op
        // (см. docs/metadata.md §6, дельта задокументирована). Ручные правки
        // помечаются metadata_source='manual' и не перезаписываются автообогащением.
        database.updateTrackMetadata(*id, title.value_or(""), artist.value_or(""),
                                     album.value_or(""), year.value_or(0),
                                     genre.value_or(""), /*overwrite=*/true,
                                     /*respect_manual=*/false);
        database.markManualMetadata(*id);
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
        // ?size=128|256|512|1200 принимается, но варианты не генерируются:
        // отдаём сохранённый JPEG целиком (дельта задокументирована в openapi).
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
        // Кэш track_lyrics (заполняется job'ом enrich с apply:"lyrics") —
        // не ходим к провайдеру повторно.
        if (const auto cached = database.lyrics(*id)) {
            sendJson(sock, req, http::status::ok,
                     makeObject({{"plain", cached->plain.empty() ? json(nullptr)
                                                                 : json(cached->plain)},
                                 {"synced", cached->synced.empty() ? json(nullptr)
                                                                   : json(cached->synced)},
                                 {"source", cached->source.empty() ? "cache"
                                                                   : cached->source}}));
            return true;
        }
        std::optional<json> lyrics;
        for (const auto& provider_id : plugins.enabledWithMetadataFetch()) {
            const auto result = plugins.metadataFetch(
                provider_id,
                makeObject({{"kind", "lyrics"},
                            {"artist", track->artist},
                            {"title", track->title},
                            {"album", track->album}}).dump());
            if (!result) continue;
            try {
                const json document = json::parse(*result);
                // Провайдеры обложек отвечают cover_url без текста — пропускаем
                // и идём к следующему (capabilities метаданных удалены из ядра).
                if (!jsonString(document, "plain").empty() ||
                    !jsonString(document, "synced").empty()) {
                    lyrics = document;
                    break;
                }
            } catch (const std::exception&) {
                // мусор от провайдера — пробуем следующий
            }
        }
        if (!lyrics) {
            sendError(sock, req, http::status::not_found, "no lyrics provider answer");
            return true;
        }
        // Удачный ответ кэшируем, чтобы следующие запросы не шли в сеть.
        const std::string plain = jsonString(*lyrics, "plain");
        const std::string synced = jsonString(*lyrics, "synced");
        const std::string source = jsonString(*lyrics, "source");
        if (!plain.empty() || !synced.empty()) {
            database.saveLyrics(*id, plain, synced, source.empty() ? "provider" : source);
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
