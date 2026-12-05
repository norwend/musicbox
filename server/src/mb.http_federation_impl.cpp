/* mb.http_federation_impl.cpp — маршруты ActivityPub в HTTP API.
 *
 * Публичная часть (webfinger/actor/nodeinfo/inbox) обрабатывается до проверки
 * /api/v1 и до Bearer-авторизации (routeFederationPublic); API федерации
 * (/api/v1/federation/...) — под Bearer (routeFederationApi). Там же рядом с
 * настройками живёт профиль владельца (/api/v1/profile): display_name хранится
 * в таблице settings, actor/instance берутся из конфига.
 *
 * Implementation unit модуля mb.http; общие помощники — в партиции mb.http:shared.
 */

module;

#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <nlohmann/json.hpp>

module mb.http;

import std;
import mb.core;
import mb.db;
import mb.plugins;
import mb.federation;
import mb.delivery;
import mb.net;
import mb.events;
import :shared;
#include "mb.http_shared.hpp"

namespace Mb::httpd {

namespace {

// Целочисленное поле JSON (отсутствующее/нечисловое → fallback).
int jsonIntField(const json& j, const char* key, int fallback) {
    return (j.contains(key) && (j[key].is_number_integer() || j[key].is_number_unsigned()))
               ? j[key].get<int>()
               : fallback;
}

// Год из "YYYY-MM-DD" (album.released); при ошибке — 0.
int yearFromReleased(const std::string& released) {
    if (released.size() < 4) return 0;
    try {
        return std::stoi(released.substr(0, 4));
    } catch (const std::exception&) {
        return 0;
    }
}

// ---- SSRF-защита при фетче внешних keyId/actor (H3) ----

std::string urlHost(const std::string& url) {
    const auto scheme = url.find("://");
    std::string rest = scheme == std::string::npos ? url : url.substr(scheme + 3);
    const auto stop = rest.find_first_of("/:?");
    return stop == std::string::npos ? rest : rest.substr(0, stop);
}

// true, если host — IP-литерал из непубличного диапазона (loopback/private/
// link-local/metadata). Hostname возвращает false (резолвит DNS).
bool isPrivateAddress(const std::string& host) {
    boost::system::error_code ec;
    const auto addr = boost::asio::ip::make_address(host, ec);
    if (ec) return false;
    if (addr.is_loopback() || addr.is_unspecified() || addr.is_multicast()) return true;
    if (addr.is_v4()) {
        const auto bytes = addr.to_v4().to_bytes();
        if (bytes[0] == 169 && bytes[1] == 254) return true;  // link-local/метаданные
        if (bytes[0] == 10) return true;
        if (bytes[0] == 172 && (bytes[1] & 0xF0) == 16) return true;
        if (bytes[0] == 192 && bytes[1] == 168) return true;
        if (bytes[0] == 127) return true;
        return false;
    }
    if (addr.is_v6()) {
        const auto bytes = addr.to_v6().to_bytes();
        if ((bytes[0] & 0xFE) == 0xFC) return true;                 // ULA fc00::/7
        if (bytes[0] == 0xFE && (bytes[1] & 0xC0) == 0xC0) return true;  // site-local fec0::/10
    }
    return false;
}

// Разрешён ли федеративный фетч URL: локальный инстанс (self/peers) — да,
// IP-литералы непубличных диапазонов — нет.
bool federationFetchAllowed(const std::string& url, const Mb::Config& cfg) {
    const std::string host = urlHost(url);
    if (host.empty()) return false;
    if (host == cfg.instance_host) return true;
    if (!cfg.public_url.empty() && host == urlHost(cfg.public_url)) return true;
    return !isPrivateAddress(host);
}

struct CachedActor {
    json document;
    std::chrono::steady_clock::time_point fetched_at;
};

// Фетчит actor-документ с guard SSRF и TTL-кэшем (5 мин).
std::optional<json> fetchActorDocument(const std::string& actor_url, const Mb::Config& cfg,
                                       std::string& error) {
    if (!federationFetchAllowed(actor_url, cfg)) {
        error = "refusing to fetch non-public actor URL";
        return std::nullopt;
    }
    static std::mutex cache_mu;
    static std::unordered_map<std::string, CachedActor> cache;
    {
        std::lock_guard lock(cache_mu);
        if (const auto it = cache.find(actor_url); it != cache.end()) {
            if (std::chrono::steady_clock::now() - it->second.fetched_at <
                std::chrono::minutes(5)) {
                return it->second.document;
            }
        }
    }
    const auto response = Mb::httpGet(actor_url, {{"Accept", "application/activity+json"}});
    if (response.status != 200) {
        error = "cannot fetch actor (status " + std::to_string(response.status) + ")";
        return std::nullopt;
    }
    try {
        json document = json::parse(response.body);
        std::lock_guard lock(cache_mu);
        cache[actor_url] = CachedActor{document, std::chrono::steady_clock::now()};
        return document;
    } catch (const std::exception& e) {
        error = std::string("actor fetch failed: ") + e.what();
        return std::nullopt;
    }
}

// Профиль владельца: display_name — из settings (default — имя актора),
// actor/instance — из конфига сервера.
json profileJson(const Mb::Config& cfg, const std::string& display_name) {
    return makeObject({{"display_name", display_name},
                       {"actor", cfg.actor_name},
                       {"instance", cfg.instance_host}});
}

// Длина строки в символах UTF-8: байты продолжения (10xxxxxx) не считаются.
// Нужно для лимита display_name «≤100 символов» (кириллица занимает 2 байта).
std::size_t utf8Length(const std::string& text) {
    std::size_t count = 0;
    for (const unsigned char byte : text) {
        if ((byte & 0xC0) != 0x80) ++count;
    }
    return count;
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
        std::string fetch_error;
        const auto document = fetchActorDocument(actor_url, cfg, fetch_error);
        if (!document) {
            return sendError(sock, req, http::status::forbidden, fetch_error);
        }
        if (!document->contains("publicKey") ||
            !(*document)["publicKey"].contains("publicKeyPem")) {
            return sendError(sock, req, http::status::unauthorized, "actor has no publicKey");
        }
        public_pem = (*document)["publicKey"]["publicKeyPem"].get<std::string>();
        if (document->contains("inbox") && (*document)["inbox"].is_string()) {
            actor_inbox = (*document)["inbox"].get<std::string>();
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
    // Create/Update/Delete обрабатываем объект ДО сохранения активности (direction "in");
    // остальные (Follow/Undo/неизвестные) — как раньше: сначала в payload-хранилище.
    if (type == "Create") {
        const json& object = activity["object"];
        if (object.is_object() && object.value("type", "") == "Track") {
            const std::string external_id = object.value("id", "");
            const std::string name = object.value("name", "");
            if (!external_id.empty() && !name.empty()) {
                const std::string provenance = "federated:" + actor;
                std::string artist = "Unknown Artist";
                if (object.contains("artist_credit") && object["artist_credit"].is_array() &&
                    !object["artist_credit"].empty() && object["artist_credit"][0].is_object()) {
                    artist = object["artist_credit"][0].value("name", "Unknown Artist");
                }
                std::string album = "Unknown Album";
                int year = 0;
                if (object.contains("album") && object["album"].is_object()) {
                    album = object["album"].value("name", "Unknown Album");
                    year = yearFromReleased(object["album"].value("released", ""));
                }
                const int duration = jsonIntField(object, "duration", 0);
                std::int64_t size_bytes = 0;
                if (object.contains("size_bytes") &&
                    (object["size_bytes"].is_number_integer() ||
                     object["size_bytes"].is_number_unsigned())) {
                    size_bytes = object["size_bytes"].get<std::int64_t>();
                }
                // Идемпотентность: тот же внешний id у этого актора → обновить, а не дублировать.
                if (const auto existing = database.trackByExternalId(provenance, external_id)) {
                    database.updateFederatedTrack(existing->id, name, album, year);
                } else {
                    // Файла нет (файлы активностями не передаются): только метаданные.
                    const auto artist_id = database.getOrCreateArtist(artist);
                    const auto album_id = database.getOrCreateAlbum(artist_id, album, year, "");
                    const std::string path = "federated://" + external_id;
                    database.insertTrack(album_id, artist_id, name, 0, duration, "", path,
                                         provenance, size_bytes, external_id);
                }
            }
        }
        database.saveActivity(id, type, actor, req.body(), "in");
    } else if (type == "Update") {
        const json& object = activity["object"];
        if (object.is_object() && object.value("type", "") == "Track") {
            const std::string external_id = object.value("id", "");
            const std::string provenance = "federated:" + actor;
            if (const auto existing = database.trackByExternalId(provenance, external_id)) {
                const std::string name = object.value("name", existing->title);
                std::string album = existing->album;
                int year = 0;
                if (object.contains("album") && object["album"].is_object()) {
                    album = object["album"].value("name", existing->album);
                    year = yearFromReleased(object["album"].value("released", ""));
                }
                database.updateFederatedTrack(existing->id, name, album, year);
            }
            // Не найден → просто сохраняем активность, без ошибки (202 как обычно).
        }
        database.saveActivity(id, type, actor, req.body(), "in");
    } else if (type == "Delete") {
        const json& object = activity["object"];
        std::string target_id;
        bool track_like = true;
        if (object.is_string()) {
            target_id = object.get<std::string>();
        } else if (object.is_object()) {
            target_id = object.value("id", "");
            // Явный тип, отличный от Track, — ссылка на активность (например Listen).
            track_like = !(object.contains("type") && object["type"].is_string() &&
                           object["type"].get<std::string>() != "Track");
        }
        if (!target_id.empty()) {
            bool handled = false;
            if (track_like) {
                const auto track = database.trackByExternalId("federated:" + actor, target_id);
                if (track) {
                    if (track->provenance == "local") {
                        // «своё — никогда»: локальный трек не удаляем по внешнему Delete.
                    } else {
                        database.deleteTrack(track->id);
                    }
                    handled = true;
                }
            }
            if (!handled) {
                // Активность (например Listen) по id → удаляем из activities.
                database.deleteActivity(target_id);
            }
        }
        // Ничего не найдено → просто сохраняем активность.
        database.saveActivity(id, type, actor, req.body(), "in");
    } else {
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
    }
    return sendJson(sock, req, http::status::accepted,
                    makeObject({{"status", "accepted"}, {"type", type}}));
}

}  // namespace

// Подписанный доступ к аудио (federation.md §6). Аналогичен верификации во
// входящем inbox (handleInboxRequest), но для GET без тела: актор подписанта
// должен быть одобренным подписчиком. Возвращает true при успехе, на каждом
// отказе заполняет reason и возвращает false.
bool signedApprovedFollower(const http::request<http::string_body>& req, const Mb::Config& cfg,
                            Mb::Db& db, std::string& reason) {
    const auto sig_header = req.find("Signature");
    const auto digest_header = req.find("Digest");
    const auto date_header = req.find(http::field::date);
    const auto host_header = req.find(http::field::host);
    if (sig_header == req.end() || digest_header == req.end() || date_header == req.end() ||
        host_header == req.end()) {
        reason = "http signature required (Signature/Digest/Date/Host)";
        return false;
    }
    const std::string signature = std::string(sig_header->value());
    const auto key_id = Mb::signatureKeyId(signature);
    if (!key_id) {
        reason = "signature keyId missing";
        return false;
    }

    if (!Mb::isDateFresh(std::string(date_header->value()))) {
        reason = "stale or malformed Date";
        return false;
    }

    // Резолв ключа по keyId: локальный актор → ключ из конфига, внешний →
    // фетч actor-документа (как в handleInboxRequest).
    std::string public_pem;
    if (key_id->rfind(cfg.public_url + "/federation/actors/", 0) == 0) {
        public_pem = cfg.federation_public_key_pem;
    } else {
        const auto hash = key_id->find('#');
        const std::string actor_url = hash == std::string::npos ? *key_id : key_id->substr(0, hash);
        std::string fetch_error;
        const auto document = fetchActorDocument(actor_url, cfg, fetch_error);
        if (!document) {
            reason = fetch_error;
            return false;
        }
        if (!document->contains("publicKey") ||
            !(*document)["publicKey"].contains("publicKeyPem")) {
            reason = "actor has no publicKey";
            return false;
        }
        public_pem = (*document)["publicKey"]["publicKeyPem"].get<std::string>();
    }

    // GET-стрим: тело пустое, подписанные заголовки (request-target) host date digest.
    const auto check = Mb::verifyRequest(public_pem, signature, std::string(digest_header->value()),
                                         "GET", std::string(req.target()),
                                         std::string(host_header->value()),
                                         std::string(date_header->value()), req.body());
    if (!check.valid) {
        reason = check.reason;
        return false;
    }

    // Актор подписанта: keyId без «#...» → actor URL.
    const auto hash = key_id->find('#');
    const std::string actor = hash == std::string::npos ? *key_id : key_id->substr(0, hash);
    if (!db.isApprovedFollower(actor)) {
        reason = "not an approved follower";
        return false;
    }
    return true;
}

bool routeFederationPublic(Ctx& ctx) {
    if (!ctx.cfg.federation_enabled) return false;

    auto& sock = ctx.sock;
    const auto& req = ctx.req;
    const auto& r = ctx.route;
    const auto& seg = r.segments;
    const auto& cfg = ctx.cfg;
    auto& database = ctx.database;

    const Mb::FederationConfig federation{cfg.instance_host, cfg.actor_name, cfg.public_url,
                                          cfg.federation_public_key_pem, cfg.federation_enabled};

    if (seg.size() == 2 && seg[0] == ".well-known" && seg[1] == "webfinger" &&
        req.method() == http::verb::get) {
        const auto resource = queryParam(r.query, "resource");
        if (!resource) {
            sendError(sock, req, http::status::bad_request, "resource is required");
            return true;
        }
        const auto body = Mb::webfinger(federation, *resource);
        if (body.empty()) {
            sendError(sock, req, http::status::not_found, "unknown resource");
            return true;
        }
        sendTypedJson(sock, req, http::status::ok, "application/jrd+json", body);
        return true;
    }
    if (seg.size() == 3 && seg[0] == "federation" && seg[1] == "actors" &&
        req.method() == http::verb::get) {
        if (seg[2] != cfg.actor_name) {
            sendError(sock, req, http::status::not_found, "unknown actor");
            return true;
        }
        sendTypedJson(sock, req, http::status::ok, "application/activity+json",
                      Mb::actorDocument(federation));
        return true;
    }
    if (seg.size() == 2 && seg[0] == "federation" && seg[1] == "inbox" &&
        req.method() == http::verb::post) {
        handleInboxRequest(sock, req, cfg, database);
        return true;
    }
    if (seg.size() == 4 && seg[0] == "federation" && seg[1] == "actors" && seg[3] == "inbox" &&
        req.method() == http::verb::post) {
        if (seg[2] != cfg.actor_name) {
            sendError(sock, req, http::status::not_found, "unknown actor");
            return true;
        }
        handleInboxRequest(sock, req, cfg, database);
        return true;
    }
    if (seg.size() == 4 && seg[0] == "federation" && seg[1] == "actors" && seg[3] == "outbox" &&
        req.method() == http::verb::get) {
        if (seg[2] != cfg.actor_name) {
            sendError(sock, req, http::status::not_found, "unknown actor");
            return true;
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
        sendTypedJson(sock, req, http::status::ok, "application/activity+json",
                      document.dump());
        return true;
    }
    if (seg.size() == 4 && seg[0] == "federation" && seg[1] == "actors" && seg[3] == "followers" &&
        req.method() == http::verb::get) {
        if (seg[2] != cfg.actor_name) {
            sendError(sock, req, http::status::not_found, "unknown actor");
            return true;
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
        sendTypedJson(sock, req, http::status::ok, "application/activity+json",
                      document.dump());
        return true;
    }
    if (seg.size() == 2 && seg[0] == ".well-known" && seg[1] == "nodeinfo" &&
        req.method() == http::verb::get) {
        sendTypedJson(sock, req, http::status::ok, "application/json",
                      Mb::nodeinfoDiscovery(federation));
        return true;
    }
    if (seg.size() == 2 && seg[0] == "nodeinfo" && seg[1] == "2.1" &&
        req.method() == http::verb::get) {
        const auto albums = static_cast<int>(database.albums("added").size());
        int tracks = 0;
        for (const auto& album : database.albums("added")) tracks += album.track_count;
        sendTypedJson(sock, req, http::status::ok, "application/json",
                      Mb::nodeinfoDocument(federation, std::string(Mb::version), albums, tracks));
        return true;
    }

    return false;
}

bool routeFederationApi(Ctx& ctx) {
    auto& sock = ctx.sock;
    const auto& req = ctx.req;
    const auto& r = ctx.route;
    const auto& seg = r.segments;
    const auto& cfg = ctx.cfg;
    auto& database = ctx.database;
    auto& plugins = ctx.plugins;

    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "settings" &&
        req.method() == http::verb::get) {
        sendJson(sock, req, http::status::ok,
                 makeObject({{"now_playing_audience",
                              database.setting("now_playing_audience", "followers")}}));
        return true;
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "settings" &&
        req.method() == http::verb::patch) {
        const auto body = parseBody(sock, req);
        if (!body) return true;
        if (!body->contains("now_playing_audience") ||
            !(*body)["now_playing_audience"].is_string()) {
            sendError(sock, req, http::status::bad_request,
                      "now_playing_audience is required");
            return true;
        }
        const std::string audience = (*body)["now_playing_audience"].get<std::string>();
        if (audience != "public" && audience != "followers" && audience != "off") {
            sendError(sock, req, http::status::bad_request,
                      "now_playing_audience must be public|followers|off");
            return true;
        }
        database.setSetting("now_playing_audience", audience);
        sendJson(sock, req, http::status::ok,
                 makeObject({{"now_playing_audience", audience}}));
        return true;
    }
    // Профиль владельца: единственное поле display_name живёт в settings
    // (default — имя актора из конфига), actor/instance — всегда из конфига.
    if (seg.size() == 3 && seg[2] == "profile" && req.method() == http::verb::get) {
        sendJson(sock, req, http::status::ok,
                 profileJson(cfg, database.setting("profile.display_name", cfg.actor_name)));
        return true;
    }
    if (seg.size() == 3 && seg[2] == "profile" && req.method() == http::verb::patch) {
        const auto body = parseBody(sock, req);
        if (!body) return true;
        if (!body->contains("display_name") || !(*body)["display_name"].is_string()) {
            sendError(sock, req, http::status::bad_request, "display_name is required");
            return true;
        }
        const std::string display_name = (*body)["display_name"].get<std::string>();
        if (display_name.empty()) {
            sendError(sock, req, http::status::bad_request, "display_name must not be empty");
            return true;
        }
        if (utf8Length(display_name) > 100) {
            sendError(sock, req, http::status::bad_request,
                      "display_name is too long (max 100 characters)");
            return true;
        }
        database.setSetting("profile.display_name", display_name);
        sendJson(sock, req, http::status::ok, profileJson(cfg, display_name));
        return true;
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "publish" &&
        req.method() == http::verb::post) {
        const auto body = parseBody(sock, req);
        if (!body) return true;
        const std::string type = body->value("type", "");
        if (type != "Listen" && type != "Like") {
            sendError(sock, req, http::status::bad_request, "type must be Listen or Like");
            return true;
        }
        if (!cfg.federation_enabled) {
            sendError(sock, req, http::status::conflict, "federation is disabled");
            return true;
        }
        const std::string actor_url = cfg.public_url + "/federation/actors/" + cfg.actor_name;
        std::string audience;
        if (type == "Listen") {
            // Аудитория «сейчас играет»: public → to: Public, followers → to: followers,
            // off → публикация запрещена. Like от настройки не зависит.
            audience = database.setting("now_playing_audience", "followers");
            if (audience == "off") {
                sendError(sock, req, http::status::conflict, "now playing disabled");
                return true;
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
                sendError(sock, req, http::status::too_many_requests,
                          "listen throttled (1 per 5 min per track)");
                return true;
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
        sendJson(sock, req, http::status::accepted,
                 makeObject({{"id", id}, {"type", type}}));
        return true;
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "follow" &&
        req.method() == http::verb::post) {
        const auto body = parseBody(sock, req);
        if (!body) return true;
        if (!body->contains("actor") || !(*body)["actor"].is_string()) {
            sendError(sock, req, http::status::bad_request, "actor is required");
            return true;
        }
        if (!cfg.federation_enabled) {
            sendError(sock, req, http::status::conflict, "federation is disabled");
            return true;
        }
        const std::string remote_actor = (*body)["actor"].get<std::string>();
        std::string remote_inbox;
        std::string fetch_error;
        const auto document = fetchActorDocument(remote_actor, cfg, fetch_error);
        if (!document) {
            sendError(sock, req, http::status::forbidden, fetch_error);
            return true;
        }
        if (!document->contains("inbox") || !(*document)["inbox"].is_string()) {
            sendError(sock, req, http::status::bad_gateway, "remote actor has no inbox");
            return true;
        }
        remote_inbox = (*document)["inbox"].get<std::string>();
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
        sendJson(sock, req, http::status::accepted,
                 makeObject({{"id", id}, {"type", "Follow"}}));
        return true;
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "activities" &&
        req.method() == http::verb::get) {
        const auto direction = queryParam(r.query, "direction");
        const std::string dir = direction.value_or("in");
        if (dir != "in" && dir != "out") {
            sendError(sock, req, http::status::bad_request, "direction must be in or out");
            return true;
        }
        json items = json::array();
        for (const auto& payload : database.activityPayloads(dir)) {
            try {
                items.push_back(json::parse(payload));
            } catch (const std::exception&) {
                // битую нагрузку пропускаем
            }
        }
        sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
        return true;
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "followers" &&
        req.method() == http::verb::get) {
        json items = json::array();
        for (const auto& row : database.followerRows()) {
            items.push_back(makeObject({{"actor", row.actor},
                                        {"inbox", row.inbox},
                                        {"approved", row.approved}}));
        }
        sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
        return true;
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "followers" &&
        req.method() == http::verb::patch) {
        const auto body = parseBody(sock, req);
        if (!body) return true;
        if (!body->contains("actor") || !(*body)["actor"].is_string() ||
            !body->contains("approved") || !(*body)["approved"].is_boolean()) {
            sendError(sock, req, http::status::bad_request,
                      "actor and approved are required");
            return true;
        }
        database.setFollowerApproved((*body)["actor"].get<std::string>(),
                                     (*body)["approved"].get<bool>());
        sendJson(sock, req, http::status::ok, makeObject({{"status", "updated"}}));
        return true;
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "queue" &&
        req.method() == http::verb::get) {
        json items = json::array();
        for (const auto& line : database.queueSummary()) items.push_back(line);
        sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
        return true;
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "blocked" &&
        req.method() == http::verb::get) {
        json items = json::array();
        for (const auto& domain : database.blockedDomains()) items.push_back(domain);
        sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
        return true;
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "blocked" &&
        req.method() == http::verb::post) {
        const auto body = parseBody(sock, req);
        if (!body) return true;
        if (!body->contains("domain") || !(*body)["domain"].is_string()) {
            sendError(sock, req, http::status::bad_request, "domain is required");
            return true;
        }
        database.blockDomain((*body)["domain"].get<std::string>());
        sendJson(sock, req, http::status::accepted, makeObject({{"status", "blocked"}}));
        return true;
    }
    // «Семя» federated-трека: плейсхолдер до обработки входящего Create(Track) в inbox —
    // файла ещё нет, в БД хранятся только метаданные/provenance/size (для квот и GC).
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "tracks" &&
        req.method() == http::verb::post) {
        const auto body = parseBody(sock, req);
        if (!body) return true;
        const std::string actor = body->value("actor", "");
        const json track = (body->contains("track") && (*body)["track"].is_object())
                               ? (*body)["track"]
                               : json::object();
        const std::string title = track.value("title", "");
        if (actor.empty() || title.empty()) {
            sendError(sock, req, http::status::bad_request,
                      "actor and track.title are required");
            return true;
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
        sendJson(sock, req, http::status::created, trackJson(row));
        return true;
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "quotas" &&
        req.method() == http::verb::get) {
        json items = json::array();
        for (const auto& [actor, max_bytes] : database.quotas()) {
            items.push_back(makeObject({{"actor", actor}, {"max_bytes", max_bytes}}));
        }
        sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
        return true;
    }
    if (seg.size() == 4 && seg[2] == "federation" && seg[3] == "quotas" &&
        req.method() == http::verb::patch) {
        const auto body = parseBody(sock, req);
        if (!body) return true;
        if (!body->contains("actor") || !(*body)["actor"].is_string() ||
            (*body)["actor"].get<std::string>().empty() ||
            !body->contains("max_bytes") ||
            !((*body)["max_bytes"].is_number_integer() || (*body)["max_bytes"].is_number_unsigned())) {
            sendError(sock, req, http::status::bad_request,
                      "actor and max_bytes (>= 0) are required");
            return true;
        }
        const std::string actor = (*body)["actor"].get<std::string>();
        const std::int64_t max_bytes = (*body)["max_bytes"].get<std::int64_t>();
        if (max_bytes < 0) {
            sendError(sock, req, http::status::bad_request, "max_bytes must be >= 0");
            return true;
        }
        database.setQuota(actor, max_bytes);
        sendJson(sock, req, http::status::ok,
                 makeObject({{"actor", actor}, {"max_bytes", max_bytes}}));
        return true;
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
        sendJson(sock, req, http::status::ok,
                 makeObject({{"deleted", deleted},
                              {"freed_bytes", freed},
                              {"actors", actors}}));
        return true;
    }

    return false;
}

}  // namespace Mb::httpd
