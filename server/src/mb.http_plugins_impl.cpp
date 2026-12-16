/* mb.http_plugins_impl.cpp — событийные точки расширения HTTP API:
 * лента (PLUG-4), меню трека (PLUG-5), меню профиля/сервера (PLUG-6),
 * действия плагинов (PLUG-5-2) и совместимый агрегатор /recommendations.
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
import mb.plugins;
import mb.jobs;
import :shared;
#include "mb.http_shared.hpp"

namespace Mb::httpd {

namespace {

// Типы элементов ленты, известные ядру (PLUG-4-1). Неизвестный тип — не роняем,
// пропускаем с логом.
bool knownFeedItemType(const std::string& type) {
    return type == "album" || type == "track" || type == "text";
}

std::string stringField(const json& object, const char* key) {
    if (!object.is_object() || !object.contains(key) || !object[key].is_string()) return {};
    return object[key].get<std::string>();
}

// Фильтрует items секции плагина: только объекты с известным type.
json filterFeedItems(const std::string& plugin_id, const json& items) {
    json out = json::array();
    if (!items.is_array()) return out;
    for (const auto& item : items) {
        if (!item.is_object()) {
            Mb::logWarn("plugins: " + plugin_id + " feed: skip non-object item");
            continue;
        }
        const std::string type = stringField(item, "type");
        if (!knownFeedItemType(type)) {
            Mb::logWarn("plugins: " + plugin_id + " feed: skip unknown item type '" + type + "'");
            continue;
        }
        out.push_back(item);
    }
    return out;
}

// Пункты меню плагина → агрегированная схема PLUG-5-1.
void appendPluginItems(json& target, const std::string& plugin_id, const json& document) {
    if (!document.is_object() || !document.contains("items") || !document["items"].is_array()) {
        return;
    }
    for (const auto& item : document["items"]) {
        if (!item.is_object()) continue;
        const std::string id = stringField(item, "id");
        const std::string title = stringField(item, "title");
        const std::string action_id = stringField(item, "action_id");
        if (id.empty() || title.empty() || action_id.empty()) {
            Mb::logWarn("plugins: " + plugin_id + " menu: skip malformed item");
            continue;
        }
        json mapped = makeObject({{"plugin", plugin_id},
                                  {"id", id},
                                  {"title", title},
                                  {"action", makeObject({{"type", "plugin_action"},
                                                         {"action_id", action_id}})}});
        const std::string symbol = stringField(item, "symbol");
        if (!symbol.empty()) mapped["symbol"] = symbol;
        target.push_back(std::move(mapped));
    }
}

// Секция ленты плагина; bool false — секции нет/пустая.
bool buildPluginSection(const Mb::PluginInfo& plugin, const json& document,
                        json& section, json& recommendation_items) {
    if (!document.is_object()) return false;
    const std::string title = stringField(document, "title");
    if (!document.contains("items") || !document["items"].is_array()) return false;
    const json items = filterFeedItems(plugin.id, document["items"]);
    if (items.empty()) return false;
    for (const auto& item : items) {
        if (stringField(item, "type") == "track") recommendation_items.push_back(item);
    }
    section = makeObject({{"id", "plugin:" + plugin.id},
                          {"title", title.empty() ? plugin.name : title},
                          {"kind", "cards"},
                          {"items", items}});
    return true;
}

// Агрегатор совместимости /recommendations: карточки из feed-секций плагинов.
json legacyCardFromFeedItem(const std::string& plugin_id, const json& item) {
    std::string source = stringField(item, "source");
    if (source.empty()) source = plugin_id;
    std::string reason = stringField(item, "extra");
    if (reason.empty()) reason = stringField(item, "subtitle");
    return makeObject({{"source", source},
                       {"track", stringField(item, "title")},
                       {"artist", stringField(item, "artist")},
                       {"reason", reason},
                       {"actions", json::array()}});
}

}  // namespace

bool routePlugins(Ctx& ctx) {
    auto& sock = ctx.sock;
    const auto& req = ctx.req;
    const auto& r = ctx.route;
    const auto& seg = r.segments;
    auto& database = ctx.database;
    auto& plugins = ctx.plugins;

    // ---- PLUG-4-2: GET /api/v1/feed ------------------------------------------
    if (seg.size() == 3 && seg[2] == "feed" && req.method() == http::verb::get) {
        json sections = json::array();

        // recent — первые 20 как /plays/recent (iOS берёт топ-3).
        json recent_items = json::array();
        for (const auto& [track_id, played_at] : database.recentPlays(20)) {
            if (const auto track = database.track(track_id)) {
                recent_items.push_back(makeObject({{"track", trackJson(*track)},
                                                   {"played_at", played_at}}));
            }
        }
        if (!recent_items.empty()) {
            sections.push_back(makeObject({{"id", "recent"},
                                           {"title", "Недавнее"},
                                           {"kind", "recent"},
                                           {"items", recent_items}}));
        }

        // Секции плагинов в порядке регистрации (list() отсортирован по id).
        json plugin_sections = json::array();
        json recommendation_items = json::array();
        const std::string query = makeObject({{"limit", 10}}).dump();
        for (const auto& plugin : plugins.list()) {
            if (!plugin.enabled || !plugin.contributes.feed) continue;
            const auto result = plugins.feed(plugin.id, query);
            if (!result) {
                Mb::logWarn("plugins: " + plugin.id + " feed failed: " + result.error());
                continue;
            }
            if (result->empty()) continue;
            json document;
            try {
                document = json::parse(*result);
            } catch (const std::exception&) {
                Mb::logWarn("plugins: " + plugin.id + " feed: bad JSON");
                continue;
            }
            json section;
            if (buildPluginSection(plugin, document, section, recommendation_items)) {
                plugin_sections.push_back(std::move(section));
            }
        }

        // recommendations — ядровая секция, агрегирующая track-карточки feed
        // (перенос текущей recommend-логики в ленту, PLUG-8).
        if (!recommendation_items.empty()) {
            sections.push_back(makeObject({{"id", "recommendations"},
                                           {"title", "Рекомендации"},
                                           {"kind", "cards"},
                                           {"items", recommendation_items}}));
        }
        for (auto& section : plugin_sections) sections.push_back(std::move(section));
        sendJson(sock, req, http::status::ok, makeObject({{"sections", sections}}));
        return true;
    }

    // ---- PLUG-6: GET /api/v1/plugins/menu/profile ----------------------------
    if (seg.size() == 5 && seg[2] == "plugins" && seg[3] == "menu" &&
        seg[4] == "profile" && req.method() == http::verb::get) {
        json items = json::array();
        for (const auto& plugin : plugins.list()) {
            if (!plugin.enabled || !plugin.contributes.profileMenu) continue;
            const auto result = plugins.profileMenu(plugin.id);
            if (!result) {
                Mb::logWarn("plugins: " + plugin.id + " profileMenu failed: " + result.error());
                continue;
            }
            if (result->empty()) continue;
            try {
                appendPluginItems(items, plugin.id, json::parse(*result));
            } catch (const std::exception&) {
                Mb::logWarn("plugins: " + plugin.id + " profileMenu: bad JSON");
            }
        }
        sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
        return true;
    }

    // ---- PLUG-6: GET /api/v1/plugins/menu/server -----------------------------
    if (seg.size() == 5 && seg[2] == "plugins" && seg[3] == "menu" &&
        seg[4] == "server" && req.method() == http::verb::get) {
        json items = json::array();
        for (const auto& plugin : plugins.list()) {
            if (!plugin.enabled || !plugin.contributes.serverMenu) continue;
            const auto result = plugins.serverMenu(plugin.id);
            if (!result) {
                Mb::logWarn("plugins: " + plugin.id + " serverMenu failed: " + result.error());
                continue;
            }
            if (result->empty()) continue;
            try {
                appendPluginItems(items, plugin.id, json::parse(*result));
            } catch (const std::exception&) {
                Mb::logWarn("plugins: " + plugin.id + " serverMenu: bad JSON");
            }
        }
        sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
        return true;
    }

    // ---- PLUG-5-2: POST /api/v1/plugins/{plugin_id}/actions/{action_id} ------
    if (seg.size() == 6 && seg[2] == "plugins" && seg[4] == "actions" &&
        req.method() == http::verb::post) {
        json payload = json::object();
        if (!req.body().empty()) {
            try {
                payload = json::parse(req.body());
            } catch (const std::exception&) {
                sendError(sock, req, http::status::bad_request, "bad json body");
                return true;
            }
            if (!payload.is_object()) {
                sendError(sock, req, http::status::bad_request, "body must be a JSON object");
                return true;
            }
        }
        const auto result = plugins.action(seg[3], seg[5], payload.dump());
        if (!result || result->empty()) {
            sendJson(sock, req, http::status::not_found,
                     makeObject({{"error", "unknown_action"}}));
            return true;
        }
        try {
            const json response = json::parse(*result);
            if (!response.is_object()) {
                sendJson(sock, req, http::status::not_found,
                         makeObject({{"error", "unknown_action"}}));
                return true;
            }
            sendJson(sock, req, http::status::ok, response);
        } catch (const std::exception&) {
            sendJson(sock, req, http::status::not_found,
                     makeObject({{"error", "unknown_action"}}));
        }
        return true;
    }

    // ---- PLUG-5-1: GET /api/v1/tracks/{id}/menu ------------------------------
    if (seg.size() == 5 && seg[2] == "tracks" && seg[4] == "menu" &&
        req.method() == http::verb::get) {
        const auto id = pathId(sock, req, seg[3]);
        if (!id) return true;
        const auto track = database.track(*id);
        if (!track) {
            sendError(sock, req, http::status::not_found, "track not found");
            return true;
        }
        const std::string track_json = trackJson(*track).dump();
        json items = json::array();
        for (const auto& plugin : plugins.list()) {
            if (!plugin.enabled || !plugin.contributes.trackMenu) continue;
            const auto result = plugins.trackMenu(plugin.id, track_json);
            if (!result) {
                Mb::logWarn("plugins: " + plugin.id + " trackMenu failed: " + result.error());
                continue;
            }
            if (result->empty()) continue;
            try {
                appendPluginItems(items, plugin.id, json::parse(*result));
            } catch (const std::exception&) {
                Mb::logWarn("plugins: " + plugin.id + " trackMenu: bad JSON");
            }
        }
        sendJson(sock, req, http::status::ok, makeObject({{"items", items}}));
        return true;
    }

    // ---- Совместимость: GET /api/v1/recommendations --------------------------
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
        if (!database.track(track_id)) {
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
        json cards = json::array();
        json errors = json::array();
        const std::string query = makeObject({{"limit", limit}}).dump();
        for (const auto& plugin : plugins.list()) {
            if (!plugin.enabled || !plugin.contributes.feed) continue;
            const auto result = plugins.feed(plugin.id, query);
            if (!result) {
                errors.push_back(plugin.id + ": " + result.error());
                continue;
            }
            if (result->empty()) continue;
            try {
                const json document = json::parse(*result);
                if (!document.is_object() || !document.contains("items") ||
                    !document["items"].is_array()) {
                    errors.push_back(plugin.id + ": bad JSON");
                    continue;
                }
                for (const auto& item : filterFeedItems(plugin.id, document["items"])) {
                    if (stringField(item, "type") != "track") continue;
                    cards.push_back(legacyCardFromFeedItem(plugin.id, item));
                }
            } catch (const std::exception&) {
                errors.push_back(plugin.id + ": bad JSON");
            }
        }
        sendJson(sock, req, http::status::ok,
                 makeObject({{"items", cards}, {"errors", errors}}));
        return true;
    }

    return false;
}

}  // namespace Mb::httpd
