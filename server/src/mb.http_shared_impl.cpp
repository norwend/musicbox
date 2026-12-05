/* mb.http_shared_impl.cpp — тела помощников HTTP-модуля (партиция mb.http:shared).
 *
 * Implementation unit модуля mb.http: определения помощников, объявленных в
 * mb.http_shared.hpp. Вынесены сюда, чтобы boost-типы не «выставлялись» из
 * экспортируемого интерфейса партиции (требование GCC 16).
 */

module;

#include <openssl/crypto.h>

#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <nlohmann/json.hpp>

module mb.http;

import std;
import mb.core;
import mb.db;
import mb.plugins;
import mb.jobs;
import :shared;
#include "mb.http_shared.hpp"

namespace Mb::httpd {

json makeObject(std::initializer_list<std::pair<const char*, json>> fields) {
    json j = json::object();
    for (const auto& [key, value] : fields) j[key] = value;
    return j;
}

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
    beast::error_code ec;
    http::write(sock, res, ec);  // разрыв соединения — штатная ситуация, не исключение
}

void sendTypedJson(tcp::socket& sock, const http::request<http::string_body>& req,
                   http::status status, const std::string& content_type, const std::string& body) {
    http::response<http::string_body> res{status, req.version()};
    res.set(http::field::content_type, content_type);
    res.set(http::field::server, "musicbox/" + std::string(Mb::version));
    res.body() = body;
    res.prepare_payload();
    res.keep_alive(false);
    beast::error_code ec;
    http::write(sock, res, ec);  // разрыв соединения — штатная ситуация, не исключение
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
    beast::error_code ec;
    http::write(sock, res, ec);  // разрыв соединения — штатная ситуация, не исключение
}

void sendBytes(tcp::socket& sock, const http::request<http::string_body>& req,
               const std::string& content_type, const std::string& body) {
    http::response<http::string_body> res{http::status::ok, req.version()};
    res.set(http::field::content_type, content_type);
    res.set(http::field::server, "musicbox/" + std::string(Mb::version));
    res.body() = body;
    res.prepare_payload();
    res.keep_alive(false);
    beast::error_code ec;
    http::write(sock, res, ec);  // разрыв соединения — штатная ситуация, не исключение
}

bool authorized(const Mb::Config& cfg, const http::request<http::string_body>& req) {
    if (!cfg.auth_required) return true;
    const auto it = req.find(http::field::authorization);
    if (it == req.end()) return false;
    const std::string expected = "Bearer " + cfg.token;
    const auto actual = it->value();
    if (actual.size() != expected.size()) return false;
    return CRYPTO_memcmp(actual.data(), expected.data(), expected.size()) == 0;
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

json albumJson(const Mb::AlbumRow& a) {
    const json cover = a.cover_path.empty()
                           ? json(nullptr)
                           : json("/api/v1/artwork/" + std::to_string(a.id));
    return makeObject({{"id", a.id}, {"title", a.title}, {"artist", a.artist},
                        {"year", a.year}, {"genre", a.genre}, {"track_count", a.track_count},
                        {"cover_url", cover}, {"mbid", nullptr}});
}

json trackJson(const Mb::TrackRow& t) {
    const bool needs_enrich = (t.artist.empty() || t.artist == "Unknown Artist") ||
                              (t.album.empty() || t.album == "Unknown Album");
    const bool remote = !t.external_id.empty();
    // Поле "favorite" здесь не заполняется: trackJson не имеет доступа к таблице
    // favorites. Состояние избранного — через GET /api/v1/favorites (дельта
    // задокументирована; см. docs/api/openapi.yaml).
    return makeObject({{"id", t.id}, {"album_id", t.album_id}, {"title", t.title},
                        {"artist", t.artist}, {"album", t.album}, {"track_no", t.track_no},
                        {"duration", t.duration}, {"format", t.format},
                        {"playable_formats", json::array({"original", "alac", "aac256", "aac128"})},
                        {"cover_url", nullptr},
                        {"provenance", t.provenance},
                        {"remote_origin", remote ? json(t.external_id) : json(nullptr)},
                        {"mbid", nullptr},
                        {"needs_enrich", needs_enrich},
                        {"import_warnings", json::array()}});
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
    constexpr std::string_view prefix = "bytes=";
    if (!header.starts_with(prefix)) return false;
    if (total == 0) return false;  // пустой файл не имеет валидного байт-диапазона
    std::string spec = header.substr(prefix.size());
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

json providerJson(const Mb::PluginInfo& p) {
    json caps = json::array();
    for (const auto& cap : p.capabilities) caps.push_back(cap);
    json form_schema = nullptr;
    if (!p.formSchema.empty()) {
        try {
            form_schema = json::parse(p.formSchema);
        } catch (const std::exception&) {
            form_schema = p.formSchema;  // не-JSON — отдаём строкой
        }
    }
    return makeObject({{"id", p.id},
                        {"name", p.name},
                        {"version", p.version},
                        {"capabilities", caps},
                        {"enabled", p.enabled},
                        {"status", p.status},
                        {"formSchema", form_schema}});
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

// id включённых провайдеров заданной capability в порядке реестра аддонов.
std::vector<std::string> enabledProviderIds(Mb::PluginHost& plugins,
                                            const std::string& capability) {
    std::vector<std::string> ids;
    for (const auto& provider : plugins.list(capability)) {
        if (provider.enabled) ids.push_back(provider.id);
    }
    return ids;
}

}  // namespace Mb::httpd
