/* mb.http_impl.cpp — реализация HTTP-модуля.
 *
 * Boost.Beast живёт в implementation unit: интерфейс модуля остаётся тонким,
 * и никакие boost-сущности не участвуют в экспорте (GCC 16 строг к TU-local
 * утечкам из модулей).
 */
module;

#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>
#include <nlohmann/json.hpp>

module mb.http;

import std;
import mb.core;
import mb.db;
import mb.library;
import mb.plugins;
import mb.jobs;
import mb.federation;
import mb.delivery;
import mb.net;
import mb.events;

namespace {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
using tcp = asio::ip::tcp;
using json = nlohmann::json;

json makeObject(std::initializer_list<std::pair<const char*, json>> fields) {
    json j = json::object();
    for (const auto& [key, value] : fields) j[key] = value;
    return j;
}

struct Route {
    std::vector<std::string> segments;
    std::string query;
};

Route parseTarget(std::string_view target) {
    Route r;
    std::string_view path = target;
    if (const auto qpos = target.find('?'); qpos != std::string_view::npos) {
        r.query = std::string(target.substr(qpos + 1));
        path = target.substr(0, qpos);
    }
    std::size_t start = 0;
    while (start <= path.size()) {
        const auto slash = path.find('/', start);
        const auto end = slash == std::string_view::npos ? path.size() : slash;
        if (end > start) r.segments.emplace_back(path.substr(start, end - start));
        if (slash == std::string_view::npos) break;
        start = slash + 1;
    }
    return r;
}

// Декодирует form-encoded значение: %XX → байт, '+' → пробел.
std::string urlDecode(const std::string& value) {
    const auto hexDigit = [](char h) -> int {
        if (h >= '0' && h <= '9') return h - '0';
        if (h >= 'a' && h <= 'f') return h - 'a' + 10;
        return h - 'A' + 10;
    };
    std::string out;
    out.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        const char c = value[i];
        if (c == '+') {
            out.push_back(' ');
        } else if (c == '%' && i + 2 < value.size() &&
                   std::isxdigit(static_cast<unsigned char>(value[i + 1])) &&
                   std::isxdigit(static_cast<unsigned char>(value[i + 2]))) {
            out.push_back(static_cast<char>(hexDigit(value[i + 1]) * 16 +
                                            hexDigit(value[i + 2])));
            i += 2;
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::optional<std::string> queryParam(const std::string& query, const std::string& key) {
    std::size_t pos = 0;
    while (pos <= query.size()) {
        const auto amp = query.find('&', pos);
        const auto end = amp == std::string::npos ? query.size() : amp;
        const auto eq = query.find('=', pos);
        if (eq != std::string::npos && eq < end && query.compare(pos, eq - pos, key) == 0) {
            return urlDecode(query.substr(eq + 1, end - eq - 1));
        }
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    return std::nullopt;
}

void sendJson(tcp::socket& sock, const http::request<http::string_body>& req,
               http::status status, const json& body) {
    http::response<http::string_body> res{status, req.version()};
    res.set(http::field::content_type, "application/json");
    res.set(http::field::server, "musicbox/" + std::string(Mb::version));
    res.body() = body.dump();
    res.prepare_payload();
    res.keep_alive(false);
    http::write(sock, res);
}

void sendTypedJson(tcp::socket& sock, const http::request<http::string_body>& req,
                   http::status status, const std::string& content_type, const std::string& body) {
    http::response<http::string_body> res{status, req.version()};
    res.set(http::field::content_type, content_type);
    res.set(http::field::server, "musicbox/" + std::string(Mb::version));
    res.body() = body;
    res.prepare_payload();
    res.keep_alive(false);
    http::write(sock, res);
}

void sendError(tcp::socket& sock, const http::request<http::string_body>& req,
                http::status status, std::string_view detail) {
    sendJson(sock, req, status,
              makeObject({{"type", "about:blank"},
                           {"title", std::string(beast::http::obsolete_reason(status))},
                           {"status", static_cast<int>(status)},
                           {"detail", std::string(detail)}}));
}

void sendEmpty(tcp::socket& sock, const http::request<http::string_body>& req,
               http::status status) {
    http::response<http::empty_body> res{status, req.version()};
    res.keep_alive(false);
    http::write(sock, res);
}

void sendBytes(tcp::socket& sock, const http::request<http::string_body>& req,
               const std::string& content_type, const std::string& body) {
    http::response<http::string_body> res{http::status::ok, req.version()};
    res.set(http::field::content_type, content_type);
    res.set(http::field::server, "musicbox/" + std::string(Mb::version));
    res.body() = body;
    res.prepare_payload();
    res.keep_alive(false);
    http::write(sock, res);
}

bool authorized(const Mb::Config& cfg, const http::request<http::string_body>& req) {
    if (!cfg.auth_required) return true;
    const auto it = req.find(http::field::authorization);
    if (it == req.end()) return false;
    return std::string(it->value()) == "Bearer " + cfg.token;
}

std::string shellQuote(const std::string& value) {
    std::string out = "\"";
    for (const char c : value) {
        if (c == '"' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

// Разбирает :id из пути; при неудаче шлёт 400 и возвращает nullopt.
std::optional<std::int64_t> pathId(tcp::socket& sock, const http::request<http::string_body>& req,
                                   const std::string& value) {
    try {
        return std::stoll(value);
    } catch (const std::exception&) {
        sendError(sock, req, http::status::bad_request, "bad id");
        return std::nullopt;
    }
}

// Разбирает JSON-тело; при неудаче шлёт 400 и возвращает nullopt.
std::optional<json> parseBody(tcp::socket& sock, const http::request<http::string_body>& req) {
    try {
        return json::parse(req.body());
    } catch (const std::exception&) {
        sendError(sock, req, http::status::bad_request, "bad json body");
        return std::nullopt;
    }
}

// ---- multipart/form-data (загрузка файлов через POST /upload) ----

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

json albumJson(const Mb::AlbumRow& a) {
    const json cover = a.cover_path.empty()
                           ? json(nullptr)
                           : json("/api/v1/artwork/" + std::to_string(a.id));
    return makeObject({{"id", a.id}, {"title", a.title}, {"artist", a.artist},
                        {"year", a.year}, {"genre", a.genre}, {"track_count", a.track_count},
                        {"cover_url", cover}});
}

json trackJson(const Mb::TrackRow& t) {
    return makeObject({{"id", t.id}, {"album_id", t.album_id}, {"title", t.title},
                        {"artist", t.artist}, {"album", t.album}, {"track_no", t.track_no},
                        {"duration", t.duration}, {"format", t.format},
                        {"playable_formats", json::array({"original", "alac", "aac256", "aac128"})},
                        {"cover_url", nullptr}});
}

std::string contentTypeFor(const std::string& format) {
    if (format == "flac") return "audio/flac";
    if (format == "mp3") return "audio/mpeg";
    if (format == "wav") return "audio/wav";
    if (format == "aiff" || format == "aif") return "audio/aiff";
    if (format == "ogg" || format == "opus") return "audio/ogg";
    if (format == "m4a" || format == "alac") return "audio/mp4";
    if (format == "aac") return "audio/aac";
    return "application/octet-stream";
}

bool parseRange(const std::string& header, std::uint64_t total,
                 std::uint64_t& start, std::uint64_t& end) {
    const auto eq = header.find('=');
    if (eq == std::string::npos) return false;
    std::string spec = header.substr(eq + 1);
    if (const auto comma = spec.find(','); comma != std::string::npos) spec = spec.substr(0, comma);
    const auto dash = spec.find('-');
    if (dash == std::string::npos) return false;
    const std::string first = spec.substr(0, dash);
    const std::string second = spec.substr(dash + 1);
    try {
        if (first.empty()) {
            const auto suffix = std::stoull(second);
            if (suffix == 0) return false;
            start = total > suffix ? total - suffix : 0;
            end = total - 1;
            return true;
        }
        start = std::stoull(first);
        if (start >= total) return false;
        end = second.empty() ? total - 1 : std::min<std::uint64_t>(std::stoull(second), total - 1);
        return end >= start;
    } catch (const std::exception&) {
        return false;
    }
}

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

json providerJson(const Mb::PluginInfo& p) {
    json caps = json::array();
    for (const auto& cap : p.capabilities) caps.push_back(cap);
    return makeObject({{"id", p.id},
                        {"name", p.name},
                        {"version", p.version},
                        {"capabilities", caps},
                        {"enabled", p.enabled},
                        {"status", p.status}});
}

json jobJson(const Mb::Job& job) {
    json log = json::array();
    for (const auto& line : job.log) log.push_back(line);
    json value = makeObject({{"id", job.id},
                             {"kind", job.kind},
                             {"status", job.status},
                             {"progress", job.progress},
                             {"log", log}});
    if (!job.result_json.empty()) {
        try {
            value["result"] = json::parse(job.result_json);
        } catch (const std::exception&) {
            value["result"] = job.result_json;
        }
    }
    if (!job.error.empty()) value["error"] = job.error;
    return value;
}

void handleInboxRequest(tcp::socket& sock, const http::request<http::string_body>& req,
                        const Mb::Config& cfg, Mb::Db& database) {
    const auto sig_header = req.find("Signature");
    const auto digest_header = req.find("Digest");
    const auto date_header = req.find(http::field::date);
    const auto host_header = req.find(http::field::host);
    if (sig_header == req.end() || digest_header == req.end() || date_header == req.end() ||
        host_header == req.end()) {
        return sendError(sock, req, http::status::unauthorized,
                         "http signature required (Signature/Digest/Date/Host)");
    }
    const std::string signature = std::string(sig_header->value());
    const auto key_id = Mb::signatureKeyId(signature);
    if (!key_id) return sendError(sock, req, http::status::unauthorized, "signature keyId missing");

    if (!Mb::isDateFresh(std::string(date_header->value()))) {
        return sendError(sock, req, http::status::unauthorized, "stale or malformed Date");
    }

    std::string public_pem;
    std::string actor_inbox;
    if (key_id->rfind(cfg.public_url + "/federation/actors/", 0) == 0) {
        public_pem = cfg.federation_public_key_pem;  // наш актор: локальный ключ
        actor_inbox = cfg.public_url + "/federation/actors/" + cfg.actor_name + "/inbox";
    } else {
        // Внешний актор: фетчим его документ и берём publicKey.publicKeyPem.
        const auto hash = key_id->find('#');
        const std::string actor_url = hash == std::string::npos ? *key_id : key_id->substr(0, hash);
        try {
            const auto response =
                Mb::httpGet(actor_url, {{"Accept", "application/activity+json"}});
            if (response.status != 200) {
                return sendError(sock, req, http::status::unauthorized, "cannot fetch actor key");
            }
            const auto document = json::parse(response.body);
            if (!document.contains("publicKey") ||
                !document["publicKey"].contains("publicKeyPem")) {
                return sendError(sock, req, http::status::unauthorized, "actor has no publicKey");
            }
            public_pem = document["publicKey"]["publicKeyPem"].get<std::string>();
            if (document.contains("inbox") && document["inbox"].is_string()) {
                actor_inbox = document["inbox"].get<std::string>();
            }
        } catch (const std::exception& e) {
            return sendError(sock, req, http::status::unauthorized,
                             std::string("actor fetch failed: ") + e.what());
        }
    }

    const auto check = Mb::verifyRequest(public_pem, signature, std::string(digest_header->value()),
                                         std::string(req.method_string()), std::string(req.target()),
                                         std::string(host_header->value()),
                                         std::string(date_header->value()), req.body());
    if (!check.valid) return sendError(sock, req, http::status::unauthorized, check.reason);

    json activity;
    try {
        activity = json::parse(req.body());
    } catch (const std::exception&) {
        return sendError(sock, req, http::status::bad_request, "body is not JSON");
    }
    const std::string id = activity.value("id", "");
    const std::string type = activity.value("type", "");
    const std::string actor = activity.value("actor", "");
    if (id.empty() || type.empty() || actor.empty()) {
        return sendError(sock, req, http::status::bad_request, "activity needs id/type/actor");
    }
    // Подпись должна принадлежать актору активности (иначе любой мог бы действовать от чужого имени).
    const auto key_hash = key_id->find('#');
    const std::string signer_actor =
        key_hash == std::string::npos ? *key_id : key_id->substr(0, key_hash);
    if (actor != signer_actor) {
        return sendError(sock, req, http::status::forbidden,
                         "activity actor does not match signature key");
    }
    if (database.hasActivity(id)) {
        return sendJson(sock, req, http::status::ok, makeObject({{"status", "duplicate"}}));
    }
    if (database.isDomainBlocked(actor)) {
        return sendError(sock, req, http::status::forbidden, "domain is blocked");
    }
    database.saveActivity(id, type, actor, req.body(), "in");

    if (type == "Follow") {
        // allowlist: одобрение вручную; Accept доставляем лучшим усилием.
        database.addFollower(actor, actor_inbox, false);
        if (!actor_inbox.empty()) {
            const Mb::FederationIdentity identity{cfg.federation_private_key_pem,
                                                  cfg.federation_public_key_pem};
            const std::string key_id =
                cfg.public_url + "/federation/actors/" + cfg.actor_name + "#main-key";
            json accept;
            accept["@context"] = "https://www.w3.org/ns/activitystreams";
            accept["id"] = cfg.public_url + "/federation/activities/accept-" +
                           std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
            accept["type"] = "Accept";
            accept["actor"] = cfg.public_url + "/federation/actors/" + cfg.actor_name;
            accept["object"] = activity;
            const std::string payload = accept.dump();
            database.saveActivity(accept["id"].get<std::string>(), "Accept",
                                  accept["actor"].get<std::string>(), payload, "out");
            (void)identity;
            (void)key_id;
            database.enqueueDelivery(actor_inbox, payload);
        }
    } else if (type == "Undo") {
        database.removeFollower(actor);
    }
    return sendJson(sock, req, http::status::accepted,
                    makeObject({{"status", "accepted"}, {"type", type}}));
}

void routeRequest(tcp::socket& sock, const http::request<http::string_body>& req,
                   const Route& r, const Mb::Config& cfg, Mb::Db& database,
                   Mb::PluginHost& plugins, Mb::JobStore& jobs) {
    const auto& seg = r.segments;

    // ---- Публичные эндпоинты федерации (без Bearer) ----
    const Mb::FederationConfig federation{cfg.instance_host, cfg.actor_name, cfg.public_url,
                                          cfg.federation_public_key_pem, cfg.federation_enabled};
    if (cfg.federation_enabled) {
        if (seg.size() == 2 && seg[0] == ".well-known" && seg[1] == "webfinger" &&
            req.method() == http::verb::get) {
            const auto resource = queryParam(r.query, "resource");
            if (!resource) return sendError(sock, req, http::status::bad_request, "resource is required");
            const auto body = Mb::webfinger(federation, *resource);
            if (body.empty()) return sendError(sock, req, http::status::not_found, "unknown resource");
            return sendTypedJson(sock, req, http::status::ok, "application/jrd+json", body);
        }
        if (seg.size() == 3 && seg[0] == "federation" && seg[1] == "actors" &&
            req.method() == http::verb::get) {
            if (seg[2] != cfg.actor_name) {
                return sendError(sock, req, http::status::not_found, "unknown actor");
            }
            return sendTypedJson(sock, req, http::status::ok, "application/activity+json",
                                 Mb::actorDocument(federation));
        }
        if (seg.size() == 2 && seg[0] == "federation" && seg[1] == "inbox" &&
            req.method() == http::verb::post) {
            return handleInboxRequest(sock, req, cfg, database);
        }
        if (seg.size() == 4 && seg[0] == "federation" && seg[1] == "actors" && seg[3] == "inbox" &&
            req.method() == http::verb::post) {
            if (seg[2] != cfg.actor_name) {
                return sendError(sock, req, http::status::not_found, "unknown actor");
            }
            return handleInboxRequest(sock, req, cfg, database);
        }
        if (seg.size() == 4 && seg[0] == "federation" && seg[1] == "actors" && seg[3] == "outbox" &&
            req.method() == http::verb::get) {
            if (seg[2] != cfg.actor_name) {
                return sendError(sock, req, http::status::not_found, "unknown actor");
            }
            json items = json::array();
            for (const auto& payload : database.activityPayloads("out")) {
                try {
                    items.push_back(json::parse(payload));
                } catch (const std::exception&) {
                    // битую полезную нагрузку пропускаем
                }
            }
            json document;
            document["@context"] = "https://www.w3.org/ns/activitystreams";
            document["id"] = federation.public_url + "/federation/actors/" + cfg.actor_name +
                             "/outbox";
            document["type"] = "OrderedCollection";
            document["totalItems"] = items.size();
            document["orderedItems"] = items;
            return sendTypedJson(sock, req, http::status::ok, "application/activity+json",
                                 document.dump());
        }
        if (seg.size() == 4 && seg[0] == "federation" && seg[1] == "actors" && seg[3] == "followers" &&
            req.method() == http::verb::get) {
            if (seg[2] != cfg.actor_name) {
                return sendError(sock, req, http::status::not_found, "unknown actor");
            }
            json items = json::array();
            for (const auto& follower : database.followers()) items.push_back(follower);
            json document;
            document["@context"] = "https://www.w3.org/ns/activitystreams";
            document["id"] = federation.public_url + "/federation/actors/" + cfg.actor_name +
                             "/followers";
            document["type"] = "OrderedCollection";
            document["totalItems"] = items.size();
            document["orderedItems"] = items;
            return sendTypedJson(sock, req, http::status::ok, "application/activity+json",
                                 document.dump());
        }
        if (seg.size() == 2 && seg[0] == ".well-known" && seg[1] == "nodeinfo" &&
            req.method() == http::verb::get) {
            return sendTypedJson(sock, req, http::status::ok, "application/json",
                                 Mb::nodeinfoDiscovery(federation));
        }
        if (seg.size() == 2 && seg[0] == "nodeinfo" && seg[1] == "2.1" &&
            req.method() == http::verb::get) {
            const auto albums = static_cast<int>(database.albums("added").size());
            int tracks = 0;
            for (const auto& album : database.albums("added")) tracks += album.track_count;
            return sendTypedJson(sock, req, http::status::ok, "application/json",
                                 Mb::nodeinfoDocument(federation, albums, tracks));
        }
    }

    if (seg.size() < 3 || seg[0] != "api" || seg[1] != "v1") {
        return sendError(sock, req, http::status::not_found, "unknown endpoint");
    }

    const bool health = seg.size() == 3 && seg[2] == "healthz";
    if (!health && !authorized(cfg, req)) {
        return sendError(sock, req, http::status::unauthorized, "bearer token required");
    }

    if (health && req.method() == http::verb::get) {
        return sendJson(sock, req, http::status::ok,
                         makeObject({{"status", "ok"}, {"version", std::string(Mb::version)}}));
    }

    if (seg[2] == "library") {
        if (seg.size() == 4 && seg[3] == "albums" && req.method() == http::verb::get) {
            std::string sort = "year";
            if (const auto s = queryParam(r.query, "sort")) sort = *s;
            json items = json::array();
            for (const auto& a : database.albums(sort)) items.push_back(albumJson(a));
            return sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
        }
        if (seg.size() == 5 && seg[3] == "albums" && req.method() == http::verb::get) {
            const auto id = pathId(sock, req, seg[4]);
            if (!id) return;
            auto album = database.album(*id);
            if (!album) return sendError(sock, req, http::status::not_found, "album not found");
            json j = albumJson(*album);
            json tracks = json::array();
            for (const auto& t : database.tracksOfAlbum(*id)) tracks.push_back(trackJson(t));
            j["tracks"] = tracks;
            return sendJson(sock, req, http::status::ok, j);
        }
        if (seg.size() == 4 && seg[3] == "artists" && req.method() == http::verb::get) {
            json items = json::array();
            for (const auto& [id, name] : database.artists())
                items.push_back(makeObject({{"id", id}, {"name", name}}));
            return sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
        }
        if (seg.size() == 4 && seg[3] == "scan" && req.method() == http::verb::post) {
            const auto stats = Mb::scan(database, cfg.library_roots, cfg.data_dir / "split");
            return sendJson(sock, req, http::status::ok,
                             makeObject({{"files", stats.files}, {"added", stats.added},
                                          {"skipped", stats.skipped}, {"failed", stats.failed},
                                          {"warnings", stats.warnings}}));
        }
    }

    if (seg.size() == 3 && seg[2] == "search" && req.method() == http::verb::get) {
        const auto q = queryParam(r.query, "q");
        if (!q || q->empty()) return sendError(sock, req, http::status::bad_request, "q is required");
        json items = json::array();
        for (const auto& t : database.search(*q)) items.push_back(trackJson(t));
        return sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
    }

    if (seg.size() == 5 && seg[2] == "tracks" && seg[4] == "stream" && req.method() == http::verb::get) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return;
        const auto fmt = queryParam(r.query, "fmt").value_or("original");
        if (fmt != "original" && fmt != "alac" && fmt != "aac256" && fmt != "aac128") {
            return sendError(sock, req, http::status::bad_request,
                             "fmt must be original|alac|aac256|aac128");
        }
        return streamTrack(sock, req, *id, database, fmt);
    }

    if (seg.size() == 5 && seg[2] == "tracks" && seg[4] == "metadata" &&
        req.method() == http::verb::patch) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return;
        const auto body = parseBody(sock, req);
        if (!body) return;
        if (!database.track(*id)) {
            return sendError(sock, req, http::status::not_found, "track not found");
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
        if (!updated) return sendError(sock, req, http::status::not_found, "track not found");
        return sendJson(sock, req, http::status::ok, trackJson(*updated));
    }

    if (seg.size() == 5 && seg[2] == "tracks" && seg[4] == "enrich" &&
        req.method() == http::verb::post) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return;
        const auto track = database.track(*id);
        if (!track) return sendError(sock, req, http::status::not_found, "track not found");
        const std::string job_id = jobs.create("enrich:track:" + std::to_string(*id));
        std::thread([job_id, song = *track, &jobs, &database, &plugins,
                     art_dir = cfg.data_dir / "art"]() {
            jobs.markRunning(job_id);
            try {
                json merged = json::array();
                for (const auto& provider : plugins.list("metadata.lookup")) {
                    if (!provider.enabled) continue;
                    const auto result = plugins.metadataSearch(
                        provider.id,
                        makeObject({{"query", song.title + " " + song.artist}}).dump());
                    if (!result) {
                        jobs.appendLog(job_id, "provider " + provider.id + ": " + result.error());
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
                        jobs.appendLog(job_id, "provider " + provider.id + ": bad JSON");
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
                    for (const auto& provider : plugins.list("metadata.artwork")) {
                        if (!provider.enabled) continue;
                        const auto cover = plugins.metadataFetch(
                            provider.id,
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
                            jobs.appendLog(job_id, "cover via " + provider.id + " (" +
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
        return sendJson(sock, req, http::status::accepted,
                        makeObject({{"id", job_id}, {"status", "queued"}}));
    }

    if (seg.size() == 4 && seg[2] == "artwork" && req.method() == http::verb::get) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return;
        const auto album = database.album(*id);
        if (!album || album->cover_path.empty()) {
            return sendError(sock, req, http::status::not_found, "artwork not found");
        }
        std::ifstream file(album->cover_path, std::ios::binary);
        if (!file) return sendError(sock, req, http::status::not_found, "artwork file missing");
        const std::string bytes((std::istreambuf_iterator<char>(file)),
                                std::istreambuf_iterator<char>());
        return sendBytes(sock, req, "image/jpeg", bytes);
    }

    if (seg.size() == 5 && seg[2] == "tracks" && seg[4] == "lyrics" && req.method() == http::verb::get) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return;
        const auto track = database.track(*id);
        if (!track) return sendError(sock, req, http::status::not_found, "track not found");
        std::optional<json> lyrics;
        for (const auto& provider : plugins.list("metadata.lyrics")) {
            if (!provider.enabled) continue;
            const auto result = plugins.metadataFetch(
                provider.id,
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
            return sendError(sock, req, http::status::not_found, "no lyrics provider answer");
        }
        return sendJson(sock, req, http::status::ok,
                        makeObject({{"plain", (*lyrics).value("plain", json(nullptr))},
                                    {"synced", (*lyrics).value("synced", json(nullptr))},
                                    {"source", (*lyrics).value("source", "provider")}}));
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
        return sendJson(sock, req, http::status::ok, items);
    }
    if (seg.size() == 3 && seg[2] == "playlists" && req.method() == http::verb::post) {
        const auto body = parseBody(sock, req);
        if (!body) return;
        const std::string name = body->value("name", "");
        if (name.empty()) return sendError(sock, req, http::status::bad_request, "name is required");
        const std::string description = body->value("description", "");
        const std::string visibility = body->value("visibility", "private");
        if (visibility != "private" && visibility != "friends" && visibility != "public") {
            return sendError(sock, req, http::status::bad_request, "bad visibility");
        }
        const auto id = database.createPlaylist(name, description, visibility);
        const auto playlist = database.playlist(id);
        if (!playlist) return sendError(sock, req, http::status::internal_server_error, "create failed");
        return sendJson(sock, req, http::status::created,
                        makeObject({{"id", playlist->id},
                                    {"name", playlist->name},
                                    {"description", playlist->description},
                                    {"visibility", playlist->visibility},
                                    {"track_count", playlist->track_count},
                                    {"cover_url", nullptr},
                                    {"shared", false}}));
    }
    if (seg.size() == 4 && seg[2] == "playlists" && req.method() == http::verb::get) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return;
        const auto playlist = database.playlist(*id);
        if (!playlist) return sendError(sock, req, http::status::not_found, "playlist not found");
        json tracks = json::array();
        for (const auto track_id : database.playlistTrackIds(*id)) {
            if (const auto track = database.track(track_id)) tracks.push_back(trackJson(*track));
        }
        return sendJson(sock, req, http::status::ok,
                        makeObject({{"id", playlist->id},
                                    {"name", playlist->name},
                                    {"description", playlist->description},
                                    {"visibility", playlist->visibility},
                                    {"track_count", playlist->track_count},
                                    {"cover_url", nullptr},
                                    {"shared", false},
                                    {"tracks", tracks}}));
    }
    if (seg.size() == 4 && seg[2] == "playlists" && req.method() == http::verb::patch) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return;
        const auto body = parseBody(sock, req);
        if (!body) return;
        if (!database.playlist(*id)) {
            return sendError(sock, req, http::status::not_found, "playlist not found");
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
        return sendJson(sock, req, http::status::ok,
                        makeObject({{"id", playlist->id},
                                    {"name", playlist->name},
                                    {"description", playlist->description},
                                    {"visibility", playlist->visibility},
                                    {"track_count", playlist->track_count},
                                    {"cover_url", nullptr},
                                    {"shared", false}}));
    }
    if (seg.size() == 4 && seg[2] == "playlists" && req.method() == http::verb::delete_) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return;
        if (!database.playlist(*id)) {
            return sendError(sock, req, http::status::not_found, "playlist not found");
        }
        database.deletePlaylist(*id);
        return sendEmpty(sock, req, http::status::no_content);
    }
    if (seg.size() == 5 && seg[2] == "playlists" && seg[4] == "items" &&
        req.method() == http::verb::post) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return;
        if (!database.playlist(*id)) {
            return sendError(sock, req, http::status::not_found, "playlist not found");
        }
        const auto body = parseBody(sock, req);
        if (!body) return;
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
            return sendError(sock, req, http::status::bad_request, "track_ids are required");
        }
        for (const auto track_id : track_ids) {
            if (!database.track(track_id)) {
                return sendError(sock, req, http::status::not_found, "track not found");
            }
        }
        database.addPlaylistTracks(*id, track_ids);
        return sendEmpty(sock, req, http::status::no_content);
    }
    if (seg.size() == 5 && seg[2] == "playlists" && seg[4] == "items" &&
        req.method() == http::verb::delete_) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return;
        if (!database.playlist(*id)) {
            return sendError(sock, req, http::status::not_found, "playlist not found");
        }
        const auto body = parseBody(sock, req);
        if (!body) return;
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
            return sendError(sock, req, http::status::bad_request, "track_ids are required");
        }
        database.removePlaylistTracks(*id, track_ids);
        return sendEmpty(sock, req, http::status::no_content);
    }

    if (seg.size() == 3 && seg[2] == "providers" && req.method() == http::verb::get) {
        // ?capability=... — фильтр по capability (если не задан — все).
        const auto capability = queryParam(r.query, "capability").value_or("");
        json items = json::array();
        for (const auto& p : plugins.list(capability)) items.push_back(providerJson(p));
        return sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
    }
    if (seg.size() == 4 && seg[2] == "providers" && req.method() == http::verb::patch) {
        const auto body = parseBody(sock, req);
        if (!body) return;
        if (!body->contains("enabled") || !(*body)["enabled"].is_boolean()) {
            return sendError(sock, req, http::status::bad_request, "enabled (bool) is required");
        }
        if (!plugins.setEnabled(seg[3], (*body)["enabled"].get<bool>())) {
            return sendError(sock, req, http::status::not_found, "provider not found");
        }
        const auto info = plugins.get(seg[3]);
        if (!info) return sendError(sock, req, http::status::not_found, "provider not found");
        return sendJson(sock, req, http::status::ok, providerJson(*info));
    }
    // Конфиг провайдера: хранится в БД и применяется через configure() аддона.
    if (seg.size() == 5 && seg[2] == "providers" && seg[4] == "config" &&
        req.method() == http::verb::get) {
        if (!plugins.get(seg[3])) {
            return sendError(sock, req, http::status::not_found, "provider not found");
        }
        json config = nullptr;
        if (const auto stored = plugins.getConfig(seg[3]); stored && !stored->empty()) {
            try {
                config = json::parse(*stored);
            } catch (const std::exception&) {
                config = *stored;  // не-JSON в БД — отдаём как есть
            }
        }
        return sendJson(sock, req, http::status::ok, makeObject({{"config", config}}));
    }
    if (seg.size() == 5 && seg[2] == "providers" && seg[4] == "config" &&
        req.method() == http::verb::patch) {
        const auto body = parseBody(sock, req);
        if (!body) return;
        if (!body->contains("config") || !(*body)["config"].is_object()) {
            return sendError(sock, req, http::status::bad_request, "config (object) is required");
        }
        if (!plugins.get(seg[3])) {
            return sendError(sock, req, http::status::not_found, "provider not found");
        }
        const auto applied = plugins.setConfig(seg[3], (*body)["config"].dump());
        if (!applied) {
            return sendError(sock, req, http::status::bad_request, applied.error());
        }
        const auto info = plugins.get(seg[3]);
        if (!info) return sendError(sock, req, http::status::not_found, "provider not found");
        return sendJson(sock, req, http::status::ok, providerJson(*info));
    }
    if (seg.size() == 5 && seg[2] == "providers" && seg[4] == "search" &&
        req.method() == http::verb::post) {
        const auto body = parseBody(sock, req);
        if (!body) return;
        const std::string query = body->value("query", "");
        if (query.empty()) {
            return sendError(sock, req, http::status::bad_request, "query is required");
        }
        const auto info = plugins.get(seg[3]);
        if (!info) return sendError(sock, req, http::status::not_found, "provider not found");
        if (!info->enabled) return sendError(sock, req, http::status::conflict, "provider disabled");
        const auto result = plugins.metadataSearch(seg[3], makeObject({{"query", query}}).dump());
        if (!result) return sendError(sock, req, http::status::bad_gateway, result.error());
        try {
            return sendJson(sock, req, http::status::ok, json::parse(*result));
        } catch (const std::exception&) {
            return sendJson(sock, req, http::status::ok, makeObject({{"raw", *result}}));
        }
    }

    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "settings" &&
        req.method() == http::verb::get) {
        return sendJson(sock, req, http::status::ok,
                        makeObject({{"now_playing_audience",
                                     database.setting("now_playing_audience", "followers")}}));
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "settings" &&
        req.method() == http::verb::patch) {
        const auto body = parseBody(sock, req);
        if (!body) return;
        if (!body->contains("now_playing_audience") ||
            !(*body)["now_playing_audience"].is_string()) {
            return sendError(sock, req, http::status::bad_request,
                             "now_playing_audience is required");
        }
        const std::string audience = (*body)["now_playing_audience"].get<std::string>();
        if (audience != "public" && audience != "followers" && audience != "off") {
            return sendError(sock, req, http::status::bad_request,
                             "now_playing_audience must be public|followers|off");
        }
        database.setSetting("now_playing_audience", audience);
        return sendJson(sock, req, http::status::ok,
                        makeObject({{"now_playing_audience", audience}}));
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "publish" &&
        req.method() == http::verb::post) {
        const auto body = parseBody(sock, req);
        if (!body) return;
        const std::string type = body->value("type", "");
        if (type != "Listen" && type != "Like") {
            return sendError(sock, req, http::status::bad_request, "type must be Listen or Like");
        }
        if (!cfg.federation_enabled) {
            return sendError(sock, req, http::status::conflict, "federation is disabled");
        }
        const std::string actor_url = cfg.public_url + "/federation/actors/" + cfg.actor_name;
        std::string audience;
        if (type == "Listen") {
            // Аудитория «сейчас играет»: public → to: Public, followers → to: followers,
            // off → публикация запрещена. Like от настройки не зависит.
            audience = database.setting("now_playing_audience", "followers");
            if (audience == "off") {
                return sendError(sock, req, http::status::conflict, "now playing disabled");
            }
        }
        const std::string object_key =
            body->contains("object") && (*body)["object"].is_object() &&
                    (*body)["object"].contains("id")
                ? (*body)["object"]["id"].get<std::string>()
                : ((*body)["object"].is_string() ? (*body)["object"].get<std::string>() : "");
        if (type == "Listen" && !object_key.empty()) {
            const auto last = database.lastListenAt(object_key);
            const auto now_epoch = static_cast<std::int64_t>(std::time(nullptr));
            if (last > 0 && now_epoch - last < 300) {
                return sendError(sock, req, http::status::too_many_requests,
                                 "listen throttled (1 per 5 min per track)");
            }
        }
        const std::string id = cfg.public_url + "/federation/activities/" +
                               std::to_string(
                                   std::chrono::system_clock::now().time_since_epoch().count());
        json activity;
        activity["@context"] = "https://www.w3.org/ns/activitystreams";
        activity["id"] = id;
        activity["type"] = type;
        activity["actor"] = actor_url;
        activity["to"] = json::array({actor_url + "/followers"});
        if (type == "Listen" && audience == "public") {
            activity["to"] = json::array({std::string("https://www.w3.org/ns/activitystreams#Public")});
        }
        activity["object"] = body->contains("object") ? (*body)["object"] : json::object();
        const std::string payload = activity.dump();
        database.saveActivity(id, type, actor_url, payload, "out", object_key);
        if (type == "Listen") {
            Mb::EventBus::instance().publish("listen", activity.dump());
        }
        Mb::enqueueToFollowers(database, payload);
        if (type == "Listen") {
            json bridge_event;
            bridge_event["type"] = "listen";
            bridge_event["activity"] = activity;
            plugins.notifyAll(bridge_event.dump());
        }
        return sendJson(sock, req, http::status::accepted,
                        makeObject({{"id", id}, {"type", type}}));
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "follow" &&
        req.method() == http::verb::post) {
        const auto body = parseBody(sock, req);
        if (!body) return;
        if (!body->contains("actor") || !(*body)["actor"].is_string()) {
            return sendError(sock, req, http::status::bad_request, "actor is required");
        }
        if (!cfg.federation_enabled) {
            return sendError(sock, req, http::status::conflict, "federation is disabled");
        }
        const std::string remote_actor = (*body)["actor"].get<std::string>();
        std::string remote_inbox;
        try {
            const auto response =
                Mb::httpGet(remote_actor, {{"Accept", "application/activity+json"}});
            if (response.status != 200) {
                return sendError(sock, req, http::status::bad_gateway, "cannot fetch remote actor");
            }
            const auto document = json::parse(response.body);
            if (!document.contains("inbox") || !document["inbox"].is_string()) {
                return sendError(sock, req, http::status::bad_gateway, "remote actor has no inbox");
            }
            remote_inbox = document["inbox"].get<std::string>();
        } catch (const std::exception& e) {
            return sendError(sock, req, http::status::bad_gateway,
                             std::string("actor fetch failed: ") + e.what());
        }
        const std::string actor_url = cfg.public_url + "/federation/actors/" + cfg.actor_name;
        const std::string id = cfg.public_url + "/federation/activities/follow-" +
                               std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
        json activity;
        activity["@context"] = "https://www.w3.org/ns/activitystreams";
        activity["id"] = id;
        activity["type"] = "Follow";
        activity["actor"] = actor_url;
        activity["object"] = remote_actor;
        const std::string payload = activity.dump();
        database.saveActivity(id, "Follow", actor_url, payload, "out", remote_actor);
        database.enqueueDelivery(remote_inbox, payload);
        return sendJson(sock, req, http::status::accepted,
                        makeObject({{"id", id}, {"type", "Follow"}}));
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "activities" &&
        req.method() == http::verb::get) {
        const auto direction = queryParam(r.query, "direction");
        const std::string dir = direction.value_or("in");
        if (dir != "in" && dir != "out") {
            return sendError(sock, req, http::status::bad_request, "direction must be in or out");
        }
        json items = json::array();
        for (const auto& payload : database.activityPayloads(dir)) {
            try {
                items.push_back(json::parse(payload));
            } catch (const std::exception&) {
                // битую нагрузку пропускаем
            }
        }
        return sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "followers" &&
        req.method() == http::verb::get) {
        json items = json::array();
        for (const auto& row : database.followerRows()) {
            items.push_back(makeObject({{"actor", row.actor},
                                        {"inbox", row.inbox},
                                        {"approved", row.approved}}));
        }
        return sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "followers" &&
        req.method() == http::verb::patch) {
        const auto body = parseBody(sock, req);
        if (!body) return;
        if (!body->contains("actor") || !(*body)["actor"].is_string() ||
            !body->contains("approved") || !(*body)["approved"].is_boolean()) {
            return sendError(sock, req, http::status::bad_request,
                             "actor and approved are required");
        }
        database.setFollowerApproved((*body)["actor"].get<std::string>(),
                                     (*body)["approved"].get<bool>());
        return sendJson(sock, req, http::status::ok, makeObject({{"status", "updated"}}));
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "queue" &&
        req.method() == http::verb::get) {
        json items = json::array();
        for (const auto& line : database.queueSummary()) items.push_back(line);
        return sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "blocked" &&
        req.method() == http::verb::get) {
        json items = json::array();
        for (const auto& domain : database.blockedDomains()) items.push_back(domain);
        return sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "blocked" &&
        req.method() == http::verb::post) {
        const auto body = parseBody(sock, req);
        if (!body) return;
        if (!body->contains("domain") || !(*body)["domain"].is_string()) {
            return sendError(sock, req, http::status::bad_request, "domain is required");
        }
        database.blockDomain((*body)["domain"].get<std::string>());
        return sendJson(sock, req, http::status::accepted, makeObject({{"status", "blocked"}}));
    }
    // «Семя» federated-трека: плейсхолдер до обработки входящего Create(Track) в inbox —
    // файла ещё нет, в БД хранятся только метаданные/provenance/size (для квот и GC).
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "tracks" &&
        req.method() == http::verb::post) {
        const auto body = parseBody(sock, req);
        if (!body) return;
        const std::string actor = body->value("actor", "");
        const json track = (body->contains("track") && (*body)["track"].is_object())
                               ? (*body)["track"]
                               : json::object();
        const std::string title = track.value("title", "");
        if (actor.empty() || title.empty()) {
            return sendError(sock, req, http::status::bad_request,
                             "actor and track.title are required");
        }
        // Числовые поля необязательны; мусорные значения отбрасываем в дефолты.
        const auto intField = [](const json& j, const char* key, int fallback) {
            return (j.contains(key) &&
                    (j[key].is_number_integer() || j[key].is_number_unsigned()))
                       ? j[key].get<int>()
                       : fallback;
        };
        const std::string artist = track.value("artist", "Unknown Artist");
        const std::string album = track.value("album", "Unknown Album");
        const int year = intField(track, "year", 0);
        const int track_no = intField(track, "track_no", 0);
        const int duration = intField(track, "duration", 0);
        const std::string format = track.value("format", "");
        std::int64_t size_bytes = 0;
        if (body->contains("size_bytes") &&
            ((*body)["size_bytes"].is_number_integer() || (*body)["size_bytes"].is_number_unsigned())) {
            size_bytes = (*body)["size_bytes"].get<std::int64_t>();
        }
        const std::string provenance = "federated:" + actor;
        // Плейсхолдерный путь уникален; настоящий файл появится при обработке Create(Track).
        const std::string path = "federated://" + actor + "/" +
                                 std::to_string(
                                     std::chrono::system_clock::now().time_since_epoch().count());
        const auto artist_id = database.getOrCreateArtist(artist);
        const auto album_id = database.getOrCreateAlbum(artist_id, album, year, "");
        const auto track_id = database.insertTrack(album_id, artist_id, title, track_no, duration,
                                                   format, path, provenance, size_bytes);
        Mb::TrackRow row;
        row.id = track_id;
        row.album_id = album_id;
        row.title = title;
        row.artist = artist;
        row.album = album;
        row.track_no = track_no;
        row.duration = duration;
        row.format = format;
        row.path = path;
        row.provenance = provenance;
        row.size_bytes = size_bytes;
        return sendJson(sock, req, http::status::created, trackJson(row));
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "quotas" &&
        req.method() == http::verb::get) {
        json items = json::array();
        for (const auto& [actor, max_bytes] : database.quotas()) {
            items.push_back(makeObject({{"actor", actor}, {"max_bytes", max_bytes}}));
        }
        return sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "quotas" &&
        req.method() == http::verb::patch) {
        const auto body = parseBody(sock, req);
        if (!body) return;
        if (!body->contains("actor") || !(*body)["actor"].is_string() ||
            (*body)["actor"].get<std::string>().empty() ||
            !body->contains("max_bytes") ||
            !((*body)["max_bytes"].is_number_integer() || (*body)["max_bytes"].is_number_unsigned())) {
            return sendError(sock, req, http::status::bad_request,
                             "actor and max_bytes (>= 0) are required");
        }
        const std::string actor = (*body)["actor"].get<std::string>();
        const std::int64_t max_bytes = (*body)["max_bytes"].get<std::int64_t>();
        if (max_bytes < 0) {
            return sendError(sock, req, http::status::bad_request, "max_bytes must be >= 0");
        }
        database.setQuota(actor, max_bytes);
        return sendJson(sock, req, http::status::ok,
                        makeObject({{"actor", actor}, {"max_bytes", max_bytes}}));
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "gc" &&
        req.method() == http::verb::post) {
        // Квоты: actor → max_bytes (ключи таблицы quotas — акторы без префикса).
        std::map<std::string, std::int64_t> quota_by_actor;
        for (const auto& [actor, max_bytes] : database.quotas()) quota_by_actor[actor] = max_bytes;
        // Группируем по provenance; nonLocalTracks уже отсортированы по id (старые первыми).
        std::map<std::string, std::vector<Mb::TrackRow>> groups;
        for (const auto& t : database.nonLocalTracks()) groups[t.provenance].push_back(t);

        std::int64_t deleted = 0;
        std::int64_t freed = 0;
        json actors = json::object();
        for (auto& [key, group] : groups) {
            // Ключ квоты для группы: сам provenance либо actor-часть после "federated:".
            std::int64_t max_bytes = 0;
            if (const auto it = quota_by_actor.find(key); it != quota_by_actor.end()) {
                max_bytes = it->second;
            } else if (key.starts_with("federated:")) {
                const std::string actor = key.substr(std::string("federated:").size());
                if (const auto it = quota_by_actor.find(actor); it != quota_by_actor.end()) {
                    max_bytes = it->second;
                }
            }
            if (max_bytes <= 0) continue;
            std::int64_t sum = 0;
            for (const auto& t : group) sum += t.size_bytes;
            std::int64_t group_deleted = 0;
            std::int64_t group_freed = 0;
            for (const auto& track : group) {
                if (sum <= max_bytes) break;
                if (track.provenance == "local") continue;  // «своё — никогда»: local не трогаем
                std::error_code ec;
                std::filesystem::remove(track.path, ec);  // ошибки удаления файла игнорируем
                database.deleteTrack(track.id);
                sum -= track.size_bytes;
                ++group_deleted;
                group_freed += track.size_bytes;
            }
            if (group_deleted > 0) {
                deleted += group_deleted;
                freed += group_freed;
                actors[key] = makeObject({{"deleted", group_deleted}, {"freed", group_freed}});
            }
        }
        return sendJson(sock, req, http::status::ok,
                        makeObject({{"deleted", deleted},
                                     {"freed_bytes", freed},
                                     {"actors", actors}}));
    }

    if (seg.size() == 5 && seg[2] == "tracks" && seg[4] == "scrobble" &&
        req.method() == http::verb::post) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return;
        const auto track = database.track(*id);
        if (!track) return sendError(sock, req, http::status::not_found, "track not found");
        const auto body = parseBody(sock, req);
        if (!body) return;
        const std::string event = body->value("event", "");
        if (event != "start" && event != "play" && event != "pause" && event != "complete") {
            return sendError(sock, req, http::status::bad_request,
                             "event must be start|play|pause|complete");
        }
        const double duration =
            body->value("duration", static_cast<double>(track->duration));
        const double position = body->value("position", 0.0);
        const bool eligible =
            event == "complete" || (duration > 0 && position >= duration * 0.5);
        if (!eligible) {
            return sendJson(sock, req, http::status::accepted,
                            makeObject({{"scrobbled", false}}));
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
        for (const auto& provider : plugins.list("scrobble")) {
            if (!provider.enabled) continue;
            std::string error;
            if (plugins.scrobble(provider.id, payload.dump(), error)) {
                providers.push_back(provider.id);
            } else {
                errors.push_back(provider.id + ": " + error);
            }
        }
        return sendJson(sock, req, http::status::accepted,
                        makeObject({{"scrobbled", !providers.empty()},
                                    {"providers", providers},
                                    {"errors", errors}}));
    }
    if (seg.size() == 3 && seg[2] == "recommendations" && req.method() == http::verb::get) {
        const auto track_id_param = queryParam(r.query, "track_id");
        if (!track_id_param) {
            return sendError(sock, req, http::status::bad_request, "track_id is required");
        }
        std::int64_t track_id = 0;
        try {
            track_id = std::stoll(*track_id_param);
        } catch (const std::exception&) {
            return sendError(sock, req, http::status::bad_request, "bad track_id");
        }
        const auto track = database.track(track_id);
        if (!track) return sendError(sock, req, http::status::not_found, "track not found");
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
        for (const auto& provider : plugins.list("recommend")) {
            if (!provider.enabled) continue;
            const auto result = plugins.recommend(provider.id, query.dump());
            if (!result) {
                errors.push_back(provider.id + ": " + result.error());
                continue;
            }
            try {
                const json document = json::parse(*result);
                if (document.contains("cards") && document["cards"].is_array()) {
                    for (const auto& card : document["cards"]) cards.push_back(card);
                }
            } catch (const std::exception&) {
                errors.push_back(provider.id + ": bad JSON");
            }
        }
        return sendJson(sock, req, http::status::ok,
                        makeObject({{"items", cards}, {"errors", errors}}));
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
        return sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
    }

    if (seg.size() == 3 && seg[2] == "upload" && req.method() == http::verb::post) {
        const auto ctype = req.find(http::field::content_type);
        if (ctype == req.end()) {
            return sendError(sock, req, http::status::bad_request, "multipart/form-data required");
        }
        const auto boundary = boundaryOf(std::string(ctype->value()));
        if (!boundary) return sendError(sock, req, http::status::bad_request, "boundary missing");
        auto parts = parseMultipart(req.body(), *boundary);
        if (parts.empty()) return sendError(sock, req, http::status::bad_request, "no files in upload");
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
        return sendJson(sock, req, http::status::accepted,
                        makeObject({{"id", job_id}, {"status", "queued"}}));
    }

    if (seg.size() == 3 && seg[2] == "import" && req.method() == http::verb::post) {
        const auto body = parseBody(sock, req);
        if (!body) return;
        const std::string source = body->value("source", "");
        if (source.empty()) return sendError(sock, req, http::status::bad_request, "source is required");
        const auto info = plugins.get(source);
        if (!info) return sendError(sock, req, http::status::not_found, "provider not found");
        if (!info->enabled) return sendError(sock, req, http::status::conflict, "provider disabled");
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
        return sendJson(sock, req, http::status::accepted,
                        makeObject({{"id", job_id}, {"status", "queued"}}));
    }

    if (seg.size() == 4 && seg[2] == "jobs" && req.method() == http::verb::get) {
        const auto job = jobs.get(seg[3]);
        if (!job) return sendError(sock, req, http::status::not_found, "job not found");
        return sendJson(sock, req, http::status::ok, jobJson(*job));
    }

    if (seg.size() == 3 && seg[2] == "jobs" && req.method() == http::verb::get) {
        json items = json::array();
        for (const auto& job : jobs.list()) items.push_back(jobJson(job));
        return sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
    }

    sendError(sock, req, http::status::not_found, "unknown endpoint");
}

// Сессия WS-шины: все операции с сокетом — только из этого потока (io.run_for()).
// Подписка на шину лишь кладёт сообщения в очередь; цикл раз в ~500 мс выгружает
// очередь и пишет клиенту, сообщения клиента игнорируем, close/ошибка → выход.
//
// NB: beast-дедлайны (tcp_stream::expires_after и idle_timeout) на таймауте
// ЗАКРЫВАЮТ сокет, а синхронные чтения их вовсе не видят (basic_stream::read_some
// зовёт read_some сырого сокета), поэтому опрос построен на перманентном
// async_read + io_context::run_for(500мс): он обрабатывает обработчики и
// возвращается по таймауту, не трогая висящий read.
void handleWebSocketSession(tcp::socket sock, const http::request<http::string_body>& req) {
    asio::io_context io;  // свой контекст сессии: все ws-обработчики — в этом потоке
    beast::websocket::stream<tcp::socket> ws{io};
    ws.next_layer().assign(asio::ip::tcp::v4(), sock.release());

    beast::error_code ec;
    ws.accept(req, ec);
    if (ec) return;
    ws.binary(false);
    ws.auto_fragment(false);
    ws.text(true);

    std::deque<std::string> queue;
    std::mutex queue_mu;
    const std::uint64_t sub_id = Mb::EventBus::instance().subscribe(
        [&queue, &queue_mu](std::string_view json) {
            std::lock_guard lock(queue_mu);
            queue.emplace_back(json);
        });

    beast::flat_buffer buffer;
    bool closed = false;
    bool writing = false;
    // Перманентное чтение: данные клиента выбрасываем, close/ошибка → флаг.
    std::function<void()> arm_read = [&]() {
        ws.async_read(buffer, [&](beast::error_code read_ec, std::size_t) {
            if (read_ec) {
                closed = true;
                return;
            }
            buffer.consume(buffer.size());
            arm_read();
        });
    };
    arm_read();

    // Цепочка записи: по одному сообщению из очереди; буфер живёт в shared_ptr
    // до завершения async_write.
    std::function<void()> pump = [&]() {
        if (writing || closed) return;
        std::lock_guard lock(queue_mu);
        if (queue.empty()) return;
        auto message = std::make_shared<std::string>(std::move(queue.front()));
        queue.pop_front();
        writing = true;
        ws.async_write(asio::buffer(*message),
                       [&, message](beast::error_code write_ec, std::size_t) {
                           writing = false;
                           if (write_ec) {
                               closed = true;
                               return;
                           }
                           pump();
                       });
    };

    while (!closed) {
        pump();
        io.run_for(std::chrono::milliseconds(500));  // опрос очереди и чтения
    }
    Mb::EventBus::instance().unsubscribe(sub_id);
}

void handleConnection(tcp::socket sock, const Mb::Config& cfg, Mb::Db& database,
                       Mb::PluginHost& plugins, Mb::JobStore& jobs) {
    beast::error_code ec;
    beast::flat_buffer buffer;
    http::request_parser<http::string_body> parser;
    parser.body_limit(512 * 1024 * 1024);  // POST /upload: до 512 МБ на запрос
    http::read(sock, buffer, parser, ec);
    if (ec) return;
    const auto req = parser.release();

    // WebSocket-шина событий: GET /ws, токен в query (?token=...).
    if (beast::websocket::is_upgrade(req)) {
        const Route ws_route = parseTarget(req.target());
        if (ws_route.segments.size() != 1 || ws_route.segments[0] != "ws") {
            return sendError(sock, req, http::status::not_found, "unknown endpoint");
        }
        if (cfg.auth_required) {
            const auto token = queryParam(ws_route.query, "token");
            if (!token || *token != cfg.token) {
                return sendError(sock, req, http::status::unauthorized, "bad ws token");
            }
        }
        handleWebSocketSession(std::move(sock), req);
        return;
    }

    try {
        routeRequest(sock, req, parseTarget(req.target()), cfg, database, plugins, jobs);
    } catch (const std::exception& e) {
        std::cerr << "[http] route error: " << e.what() << '\n';
        sendError(sock, req, http::status::internal_server_error, e.what());
    }
    sock.shutdown(tcp::socket::shutdown_send, ec);
}

}  // namespace

void Mb::runHttpServer(const Mb::Config& cfg, Mb::Db& database, Mb::PluginHost& plugins,
                       Mb::JobStore& jobs) {
    asio::io_context io;
    tcp::acceptor acceptor{io, tcp::endpoint{asio::ip::make_address(cfg.host), cfg.port}};
    Mb::logInfo("listening on " + cfg.host + ":" + std::to_string(cfg.port));
    for (;;) {
        tcp::socket socket{io};
        beast::error_code ec;
        acceptor.accept(socket, ec);
        if (ec) {
            Mb::logError("accept: " + ec.message());
            continue;
        }
        std::thread([sock = std::move(socket), cfg, &database, &plugins, &jobs]() mutable {
            handleConnection(std::move(sock), cfg, database, plugins, jobs);
        }).detach();
    }
}
