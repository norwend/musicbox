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
#include <nlohmann/json.hpp>

module mb.http;

import std;
import mb.core;
import mb.db;
import mb.library;
import mb.plugins;

namespace {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
using tcp = asio::ip::tcp;
using json = nlohmann::json;

json make_object(std::initializer_list<std::pair<const char*, json>> fields) {
    json j = json::object();
    for (const auto& [key, value] : fields) j[key] = value;
    return j;
}

struct route {
    std::vector<std::string> segments;
    std::string query;
};

route parse_target(std::string_view target) {
    route r;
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

std::optional<std::string> query_param(const std::string& query, const std::string& key) {
    std::size_t pos = 0;
    while (pos <= query.size()) {
        const auto amp = query.find('&', pos);
        const auto end = amp == std::string::npos ? query.size() : amp;
        const auto eq = query.find('=', pos);
        if (eq != std::string::npos && eq < end && query.compare(pos, eq - pos, key) == 0) {
            return query.substr(eq + 1, end - eq - 1);
        }
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    return std::nullopt;
}

void send_json(tcp::socket& sock, const http::request<http::string_body>& req,
               http::status status, const json& body) {
    http::response<http::string_body> res{status, req.version()};
    res.set(http::field::content_type, "application/json");
    res.set(http::field::server, "musicbox/" + std::string(mb::version));
    res.body() = body.dump();
    res.prepare_payload();
    res.keep_alive(false);
    http::write(sock, res);
}

void send_error(tcp::socket& sock, const http::request<http::string_body>& req,
                http::status status, std::string_view detail) {
    send_json(sock, req, status,
              make_object({{"type", "about:blank"},
                           {"title", std::string(beast::http::obsolete_reason(status))},
                           {"status", static_cast<int>(status)},
                           {"detail", std::string(detail)}}));
}

bool authorized(const mb::config& cfg, const http::request<http::string_body>& req) {
    if (!cfg.auth_required) return true;
    const auto it = req.find(http::field::authorization);
    if (it == req.end()) return false;
    return std::string(it->value()) == "Bearer " + cfg.token;
}

json album_json(const mb::album_row& a) {
    return make_object({{"id", a.id}, {"title", a.title}, {"artist", a.artist},
                        {"year", a.year}, {"genre", a.genre}, {"track_count", a.track_count},
                        {"cover_url", nullptr}});
}

json track_json(const mb::track_row& t) {
    return make_object({{"id", t.id}, {"album_id", t.album_id}, {"title", t.title},
                        {"artist", t.artist}, {"album", t.album}, {"track_no", t.track_no},
                        {"duration", t.duration}, {"format", t.format},
                        {"playable_formats", json::array({"original"})}, {"cover_url", nullptr}});
}

std::string content_type_for(const std::string& format) {
    if (format == "flac") return "audio/flac";
    if (format == "mp3") return "audio/mpeg";
    if (format == "wav") return "audio/wav";
    if (format == "aiff" || format == "aif") return "audio/aiff";
    if (format == "ogg" || format == "opus") return "audio/ogg";
    if (format == "m4a" || format == "alac") return "audio/mp4";
    if (format == "aac") return "audio/aac";
    return "application/octet-stream";
}

bool parse_range(const std::string& header, std::uint64_t total,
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

void stream_track(tcp::socket& sock, const http::request<http::string_body>& req,
                  std::int64_t track_id, mb::db& database) {
    auto t = database.track(track_id);
    if (!t) return send_error(sock, req, http::status::not_found, "track not found");

    std::error_code ec;
    const auto total = std::filesystem::file_size(t->path, ec);
    if (ec) return send_error(sock, req, http::status::not_found, "file missing");

    std::uint64_t start = 0;
    std::uint64_t end = total - 1;
    bool partial = false;
    if (const auto it = req.find(http::field::range); it != req.end()) {
        if (!parse_range(std::string(it->value()), total, start, end)) {
            http::response<http::string_body> res{http::status::range_not_satisfiable, req.version()};
            res.set(http::field::content_range, "bytes */" + std::to_string(total));
            res.set(http::field::content_type, "application/json");
            res.body() = make_object({{"type", "about:blank"},
                                      {"title", "Range Not Satisfiable"},
                                      {"status", 416}}).dump();
            res.prepare_payload();
            res.keep_alive(false);
            http::write(sock, res);
            return;
        }
        partial = true;
    }

    std::ifstream file(t->path, std::ios::binary);
    if (!file) return send_error(sock, req, http::status::internal_server_error, "cannot open file");
    file.seekg(static_cast<std::streamoff>(start));

    http::response<http::buffer_body> res{partial ? http::status::partial_content : http::status::ok,
                                          req.version()};
    res.set(http::field::content_type, content_type_for(t->format));
    res.set(http::field::accept_ranges, "bytes");
    if (partial) {
        res.set(http::field::content_range, "bytes " + std::to_string(start) + "-" +
                                                std::to_string(end) + "/" + std::to_string(total));
    }
    res.content_length(end - start + 1);
    res.keep_alive(false);

    http::response_serializer<http::buffer_body> sr{res};
    http::write_header(sock, sr);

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
        http::write(sock, sr);
    }
}

json provider_json(const mb::plugin_info& p) {
    json caps = json::array();
    for (const auto& cap : p.capabilities) caps.push_back(cap);
    return make_object({{"id", p.id},
                        {"name", p.name},
                        {"version", p.version},
                        {"capabilities", caps},
                        {"enabled", p.enabled},
                        {"status", p.status}});
}

void route_request(tcp::socket& sock, const http::request<http::string_body>& req,
                   const route& r, const mb::config& cfg, mb::db& database,
                   mb::plugin_host& plugins) {
    const auto& seg = r.segments;
    if (seg.size() < 3 || seg[0] != "api" || seg[1] != "v1") {
        return send_error(sock, req, http::status::not_found, "unknown endpoint");
    }

    const bool health = seg.size() == 3 && seg[2] == "healthz";
    if (!health && !authorized(cfg, req)) {
        return send_error(sock, req, http::status::unauthorized, "bearer token required");
    }

    if (health && req.method() == http::verb::get) {
        return send_json(sock, req, http::status::ok,
                         make_object({{"status", "ok"}, {"version", std::string(mb::version)}}));
    }

    if (seg[2] == "library") {
        if (seg.size() == 4 && seg[3] == "albums" && req.method() == http::verb::get) {
            std::string sort = "year";
            if (const auto s = query_param(r.query, "sort")) sort = *s;
            json items = json::array();
            for (const auto& a : database.albums(sort)) items.push_back(album_json(a));
            return send_json(sock, req, http::status::ok, make_object({{"items", items}}));
        }
        if (seg.size() == 5 && seg[3] == "albums" && req.method() == http::verb::get) {
            std::int64_t id = 0;
            try { id = std::stoll(seg[4]); }
            catch (const std::exception&) { return send_error(sock, req, http::status::bad_request, "bad album id"); }
            auto album = database.album(id);
            if (!album) return send_error(sock, req, http::status::not_found, "album not found");
            json j = album_json(*album);
            json tracks = json::array();
            for (const auto& t : database.tracks_of_album(id)) tracks.push_back(track_json(t));
            j["tracks"] = tracks;
            return send_json(sock, req, http::status::ok, j);
        }
        if (seg.size() == 4 && seg[3] == "artists" && req.method() == http::verb::get) {
            json items = json::array();
            for (const auto& [id, name] : database.artists())
                items.push_back(make_object({{"id", id}, {"name", name}}));
            return send_json(sock, req, http::status::ok, make_object({{"items", items}}));
        }
        if (seg.size() == 4 && seg[3] == "scan" && req.method() == http::verb::post) {
            const auto stats = mb::scan(database, cfg.library_roots);
            return send_json(sock, req, http::status::ok,
                             make_object({{"files", stats.files}, {"added", stats.added},
                                          {"skipped", stats.skipped}, {"failed", stats.failed}}));
        }
    }

    if (seg.size() == 3 && seg[2] == "search" && req.method() == http::verb::get) {
        const auto q = query_param(r.query, "q");
        if (!q || q->empty()) return send_error(sock, req, http::status::bad_request, "q is required");
        json items = json::array();
        for (const auto& t : database.search(*q)) items.push_back(track_json(t));
        return send_json(sock, req, http::status::ok, make_object({{"items", items}}));
    }

    if (seg.size() == 5 && seg[2] == "tracks" && seg[4] == "stream" && req.method() == http::verb::get) {
        std::int64_t id = 0;
        try { id = std::stoll(seg[3]); }
        catch (const std::exception&) { return send_error(sock, req, http::status::bad_request, "bad track id"); }
        return stream_track(sock, req, id, database);
    }

    if (seg.size() == 3 && seg[2] == "providers" && req.method() == http::verb::get) {
        std::string capability;
        if (const auto cap = query_param(r.query, "capability")) capability = *cap;
        json items = json::array();
        for (const auto& p : plugins.list(capability)) items.push_back(provider_json(p));
        return send_json(sock, req, http::status::ok, make_object({{"items", items}}));
    }
    if (seg.size() == 4 && seg[2] == "providers" && req.method() == http::verb::patch) {
        json body;
        try { body = json::parse(req.body()); }
        catch (const std::exception&) { return send_error(sock, req, http::status::bad_request, "bad json body"); }
        if (!body.contains("enabled") || !body["enabled"].is_boolean()) {
            return send_error(sock, req, http::status::bad_request, "enabled (bool) is required");
        }
        if (!plugins.set_enabled(seg[3], body["enabled"].get<bool>())) {
            return send_error(sock, req, http::status::not_found, "provider not found");
        }
        const auto info = plugins.get(seg[3]);
        if (!info) return send_error(sock, req, http::status::not_found, "provider not found");
        return send_json(sock, req, http::status::ok, provider_json(*info));
    }
    if (seg.size() == 5 && seg[2] == "providers" && seg[4] == "search" &&
        req.method() == http::verb::post) {
        json body;
        try { body = json::parse(req.body()); }
        catch (const std::exception&) { return send_error(sock, req, http::status::bad_request, "bad json body"); }
        const std::string query = body.value("query", "");
        if (query.empty()) return send_error(sock, req, http::status::bad_request, "query is required");
        auto result = plugins.metadata_search(seg[3], make_object({{"query", query}}).dump());
        if (!result) return send_error(sock, req, http::status::bad_gateway, result.error());
        try {
            return send_json(sock, req, http::status::ok, json::parse(*result));
        } catch (const std::exception&) {
            return send_json(sock, req, http::status::ok, make_object({{"raw", *result}}));
        }
    }

    send_error(sock, req, http::status::not_found, "unknown endpoint");
}

void handle_connection(tcp::socket sock, const mb::config& cfg, mb::db& database,
                       mb::plugin_host& plugins) {
    beast::error_code ec;
    beast::flat_buffer buffer;
    http::request<http::string_body> req;
    http::read(sock, buffer, req, ec);
    if (ec) return;
    try {
        route_request(sock, req, parse_target(req.target()), cfg, database, plugins);
    } catch (const std::exception& e) {
        send_error(sock, req, http::status::internal_server_error, e.what());
    }
    sock.shutdown(tcp::socket::shutdown_send, ec);
}

}  // namespace

void mb::run_http_server(const mb::config& cfg, mb::db& database, mb::plugin_host& plugins) {
    asio::io_context io;
    tcp::acceptor acceptor{io, tcp::endpoint{asio::ip::make_address(cfg.host), cfg.port}};
    mb::log_info("listening on " + cfg.host + ":" + std::to_string(cfg.port));
    for (;;) {
        tcp::socket socket{io};
        beast::error_code ec;
        acceptor.accept(socket, ec);
        if (ec) {
            mb::log_error("accept: " + ec.message());
            continue;
        }
        std::thread([sock = std::move(socket), cfg, &database, &plugins]() mutable {
            handle_connection(std::move(sock), cfg, database, plugins);
        }).detach();
    }
}
