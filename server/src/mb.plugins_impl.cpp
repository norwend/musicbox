/* mb.plugins_impl.cpp — загрузка аддонов через dlopen, события и точки
 * расширения ABI v4 (docs/specs/plugins-v4.md).
 *
 * dlopen/dlsym — только здесь и в SDK-харнессе (MOD-3-2).
 */
module;

#include <dlfcn.h>
#include <nlohmann/json.hpp>

module mb.plugins:impl;
import mb.plugins;

import std;
import mb.plugin;
import mb.net;
import mb.db;
import mb.events;
import mb.core;

namespace {

/* Строки, которые ядро отдаёт аддону через колбэки (malloc), освобождает аддон (free). */
char* copyString(std::string_view value) {
    auto* p = static_cast<char*>(std::malloc(value.size() + 1));
    if (p) {
        std::memcpy(p, value.data(), value.size());
        p[value.size()] = '\0';
    }
    return p;
}

// Экранирование кавычек для JSON-строки (id/status/capabilities — ASCII).
std::string escapeJson(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    for (const char c : value) {
        if (c == '"') out += "\\\"";
        else out.push_back(c);
    }
    return out;
}

// Ручной JSON события providers: {"id","enabled","status","capabilities":[...]}.
void publishProviders(const Mb::PluginInfo& info) {
    std::string json = "{\"id\":\"";
    json += escapeJson(info.id);
    json += "\",\"enabled\":";
    json += info.enabled ? "true" : "false";
    json += ",\"status\":\"";
    json += escapeJson(info.status);
    json += "\",\"capabilities\":[";
    for (std::size_t i = 0; i < info.capabilities.size(); ++i) {
        if (i > 0) json += ',';
        json += '"';
        json += escapeJson(info.capabilities[i]);
        json += '"';
    }
    json += "]}";
    Mb::EventBus::instance().publish("providers", json);
}

std::string pluginIdOrFallback(const nlohmann::json& manifest,
                               const std::filesystem::path& path) {
    if (manifest.contains("id") && manifest["id"].is_string()) {
        const auto id = manifest["id"].get<std::string>();
        if (!id.empty()) return id;
    }
    return path.filename().string();
}

}  // namespace

struct Mb::PluginHost::Impl {
    struct Loaded {
        void* handle = nullptr;
        const MbPluginV2* vtable = nullptr;
        Mb::PluginInfo info;
        MbCtxV1 ctx{};
        bool initialized = false;
        std::string config;  // JSON-конфиг провайдера из БД ('' = не задан)
        std::string import_params;  // JSON-параметры текущего importSubmit (для getParam)
        std::string param_cache;    // результат последнего getParam (для c_str())

        ~Loaded() {
            if (handle) dlclose(handle);
        }
    };

    Mb::Db& database;
    std::filesystem::path dir;
    std::vector<std::unique_ptr<Loaded>> plugins;
    mutable std::mutex mu;  // вызовы приходят из потоков HTTP
    std::uint64_t bus_subscription = 0;

    Impl(Mb::Db& database, std::filesystem::path dir) : database(database), dir(std::move(dir)) {
        bus_subscription = Mb::EventBus::instance().subscribe(
            [this](std::string_view message) { dispatchEvent(message); });
    }

    ~Impl() { unsubscribe(); }

    void unsubscribe() {
        if (bus_subscription != 0) {
            Mb::EventBus::instance().unsubscribe(bus_subscription);
            bus_subscription = 0;
        }
    }

    // PLUG-3: синхронная доставка события подписчикам в потоке публикатора.
    // Ядро фильтрует по манифесту (events) и enabled; ошибки/превышение 1 c — лог.
    void dispatchEvent(std::string_view message) {
        nlohmann::json parsed;
        try {
            parsed = nlohmann::json::parse(message);
        } catch (const std::exception&) {
            return;
        }
        if (!parsed.is_object() || !parsed.contains("type") || !parsed["type"].is_string()) return;
        const std::string type = parsed["type"].get<std::string>();
        if (type.empty()) return;
        const nlohmann::json data = parsed.contains("data") ? parsed["data"] : nlohmann::json::object();
        const std::string data_json = data.dump();

        std::vector<Loaded*> targets;
        {
            std::lock_guard lock(mu);
            for (auto& plugin : plugins) {
                if (!plugin->info.enabled || !plugin->vtable->event) continue;
                if (std::ranges::find(plugin->info.events, type) == plugin->info.events.end()) continue;
                targets.push_back(plugin.get());
            }
        }
        for (Loaded* plugin : targets) {
            const auto started = std::chrono::steady_clock::now();
            char* err = nullptr;
            int rc = -1;
            try {
                rc = plugin->vtable->event(type.c_str(), data_json.c_str(), &err);
            } catch (const std::exception& e) {
                setStatus(plugin, "crashed");
                Mb::logWarn("plugins: " + plugin->info.id + " event " + type + " failed: " + e.what());
                if (err) std::free(err);
                continue;
            } catch (...) {
                setStatus(plugin, "crashed");
                Mb::logWarn("plugins: " + plugin->info.id + " event " + type + " failed: unknown error");
                if (err) std::free(err);
                continue;
            }
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - started);
            if (elapsed >= std::chrono::seconds(1)) {
                Mb::logWarn("plugins: " + plugin->info.id + " event " + type + " slow");
            }
            if (rc != 0) {
                const std::string detail =
                    err ? std::string(err)
                        : std::string("provider error (rc=") + std::to_string(rc) + ")";
                Mb::logWarn("plugins: " + plugin->info.id + " event " + type + " failed: " + detail);
            }
            if (err) std::free(err);
        }
    }

    void loadFile(const std::filesystem::path& path) {
        using json = nlohmann::json;
        void* handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!handle) {
            std::cerr << "[plugins] dlopen failed for " << path << ": " << dlerror() << '\n';
            return;
        }
        auto* entry = reinterpret_cast<MbPluginEntryFn>(dlsym(handle, "mbPluginEntry"));
        if (!entry) {
            std::cerr << "[plugins] no mbPluginEntry in " << path << '\n';
            dlclose(handle);
            return;
        }
        const MbPluginV2* vtable = entry();
        if (!vtable || !vtable->manifest) {
            std::cerr << "[plugins] invalid vtable in " << path << '\n';
            dlclose(handle);
            return;
        }

        char* manifest_text = nullptr;
        int manifest_rc = -1;
        try {
            manifest_rc = vtable->manifest(&manifest_text);
        } catch (const std::exception& e) {
            std::cerr << "[plugins] manifest threw in " << path << ": " << e.what() << '\n';
            if (manifest_text) std::free(manifest_text);
            dlclose(handle);
            return;
        } catch (...) {
            std::cerr << "[plugins] manifest threw in " << path << '\n';
            if (manifest_text) std::free(manifest_text);
            dlclose(handle);
            return;
        }
        if (manifest_rc != 0 || !manifest_text) {
            std::cerr << "[plugins] bad manifest in " << path << ": manifest callback failed\n";
            if (manifest_text) std::free(manifest_text);
            dlclose(handle);
            return;
        }
        json manifest;
        try {
            manifest = json::parse(std::string(manifest_text));
        } catch (const std::exception& e) {
            std::cerr << "[plugins] bad manifest in " << path << ": " << e.what() << '\n';
            std::free(manifest_text);
            dlclose(handle);
            return;
        }
        std::free(manifest_text);
        if (!manifest.is_object()) {
            std::cerr << "[plugins] bad manifest in " << path << ": not an object\n";
            dlclose(handle);
            return;
        }

        auto plugin = std::make_unique<Loaded>();
        plugin->handle = handle;
        plugin->vtable = vtable;
        plugin->info.id = pluginIdOrFallback(manifest, path);
        const auto stringField = [&manifest](const char* key,
                                             const std::string& fallback) -> std::string {
            if (manifest.contains(key) && manifest[key].is_string()) {
                return manifest[key].get<std::string>();
            }
            return fallback;
        };
        plugin->info.name = stringField("name", plugin->info.id);
        plugin->info.version = stringField("version", "0.0.0");

        // PLUG-1: abi 4 обязателен; другой abi → плагин не загружается.
        int abi = 0;
        if (manifest.contains("abi") && manifest["abi"].is_number_integer()) {
            abi = manifest["abi"].get<int>();
        }
        if (abi != mb_plugin_abi) {
            Mb::logWarn("plugins: " + plugin->info.id + " abi " + std::to_string(abi) +
                        " unsupported (need " + std::to_string(mb_plugin_abi) + ")");
            return;
        }

        // PLUG-1 (уточнено 2026-12-16): schema 2 обязательна наравне с abi 4.
        int schema = 0;
        if (manifest.contains("schema") && manifest["schema"].is_number_integer()) {
            schema = manifest["schema"].get<int>();
        }
        if (schema != 2) {
            Mb::logWarn("plugins: " + plugin->info.id + " schema " + std::to_string(schema) +
                        " unsupported (need 2)");
            return;
        }

        // PLUG-1: events — список имён событий шины (пустой допустим).
        if (manifest.contains("events")) {
            if (!manifest["events"].is_array()) {
                std::cerr << "[plugins] bad manifest in " << path
                          << ": events must be an array\n";
                return;
            }
            for (const auto& event : manifest["events"]) {
                if (!event.is_string()) {
                    std::cerr << "[plugins] bad manifest in " << path
                              << ": event must be a string\n";
                    return;
                }
                plugin->info.events.push_back(event.get<std::string>());
            }
        }

        // PLUG-1: contributes — какие точки расширения заполняет плагин;
        // отсутствие ключа = false.
        if (manifest.contains("contributes")) {
            if (!manifest["contributes"].is_object()) {
                std::cerr << "[plugins] bad manifest in " << path
                          << ": contributes must be an object\n";
                return;
            }
            const auto& contributes = manifest["contributes"];
            bool bad = false;
            const auto take = [&contributes, &bad](const char* key, bool& target) {
                if (!contributes.contains(key)) return;
                if (!contributes[key].is_boolean()) {
                    bad = true;
                    return;
                }
                target = contributes[key].get<bool>();
            };
            take("feed", plugin->info.contributes.feed);
            take("trackMenu", plugin->info.contributes.trackMenu);
            take("profileMenu", plugin->info.contributes.profileMenu);
            take("serverMenu", plugin->info.contributes.serverMenu);
            if (bad) {
                std::cerr << "[plugins] bad manifest in " << path
                          << ": contributes values must be boolean\n";
                return;
            }
        }

        // PLUG-8: capabilities в /providers — информационный массив, производный
        // от contributes+events (типов плагинов больше нет).
        if (plugin->info.contributes.feed) plugin->info.capabilities.push_back("feed");
        if (plugin->info.contributes.trackMenu) plugin->info.capabilities.push_back("trackMenu");
        if (plugin->info.contributes.profileMenu) plugin->info.capabilities.push_back("profileMenu");
        if (plugin->info.contributes.serverMenu) plugin->info.capabilities.push_back("serverMenu");
        for (const auto& event : plugin->info.events) plugin->info.capabilities.push_back(event);

        plugin->info.manifestJson = manifest.dump();

        // formSchema — JSON Schema конфиг-формы (манифест formSchema, объект или строка).
        if (manifest.contains("formSchema") && manifest["formSchema"].is_string()) {
            plugin->info.formSchema = manifest["formSchema"].get<std::string>();
        } else if (manifest.contains("formSchema") && manifest["formSchema"].is_object()) {
            plugin->info.formSchema = manifest["formSchema"].dump();
        }

        plugin->ctx.user_data = plugin.get();
        plugin->ctx.log = [](MbCtxV1*, int level, const char* msg) {
            std::cerr << "[plugin:" << (level >= 2 ? "error" : level == 1 ? "warn" : "info") << "] "
                      << msg << '\n';
        };
        plugin->ctx.jsonEmit = [](MbCtxV1*, const char* json) {
            Mb::EventBus::instance().publish("provider.event", json ? json : "null");
            return 0;
        };
        plugin->ctx.httpGet = [](MbCtxV1*, const char* url, const char* user_agent,
                                 char** body, size_t* body_len, int* status, char** err) -> int {
            try {
                std::vector<std::pair<std::string, std::string>> headers;
                if (user_agent && *user_agent) headers.emplace_back("User-Agent", user_agent);
                const auto response = Mb::httpGet(url, headers);
                if (status) *status = response.status;
                if (body_len) *body_len = response.body.size();
                if (body) {
                    *body = static_cast<char*>(std::malloc(response.body.size() + 1));
                    if (!*body) return -1;
                    std::memcpy(*body, response.body.data(), response.body.size());
                    (*body)[response.body.size()] = '\0';
                }
                return 0;
            } catch (const std::exception& e) {
                if (err) *err = copyString(e.what());
                return -1;
            }
        };
        // Общий HTTP-запрос (method/url/headers/body) через сетевой клиент ядра
        // с таймаутами и проверкой сертификатов — аддону не нужен свой TLS.
        plugin->ctx.httpRequest = [](MbCtxV1*, const char* method, const char* url,
                                     const char* headers_json, const char* body,
                                     size_t body_len, int timeout_seconds,
                                     char** out_body, size_t* out_body_len, int* status,
                                     char** err) -> int {
            try {
                if (!method || !url) throw std::runtime_error("httpRequest: method/url required");
                std::vector<std::pair<std::string, std::string>> headers;
                if (headers_json && *headers_json) {
                    const json document = json::parse(headers_json);
                    if (!document.is_object()) {
                        throw std::runtime_error("httpRequest: headers must be a json object");
                    }
                    for (auto it = document.begin(); it != document.end(); ++it) {
                        if (it.value().is_string()) {
                            headers.emplace_back(it.key(), it.value().get<std::string>());
                        }
                    }
                }
                const int timeout = timeout_seconds > 0 ? timeout_seconds : 60;
                const std::string body_text = body ? std::string(body, body_len) : std::string{};
                const auto response = Mb::httpRequest(method, url, body_text, headers,
                                                      std::chrono::seconds(timeout));
                if (status) *status = response.status;
                if (out_body_len) *out_body_len = response.body.size();
                if (out_body) {
                    *out_body = static_cast<char*>(std::malloc(response.body.size() + 1));
                    if (!*out_body) return -1;
                    std::memcpy(*out_body, response.body.data(), response.body.size());
                    (*out_body)[response.body.size()] = '\0';
                }
                return 0;
            } catch (const std::exception& e) {
                if (err) *err = copyString(e.what());
                return -1;
            }
        };
        // Параметры job импорта доступны аддону через getParam(key) во время
        // вызова importSubmit: значение строкового поля или сырой JSON не-строки.
        plugin->ctx.getParam = [](MbCtxV1* ctx, const char* key) -> const char* {
            if (!ctx || !key) return nullptr;
            auto* loaded = static_cast<Impl::Loaded*>(ctx->user_data);
            if (!loaded || loaded->import_params.empty()) return nullptr;
            try {
                const json params = json::parse(loaded->import_params);
                if (!params.is_object() || !params.contains(key)) return nullptr;
                const auto& value = params[key];
                loaded->param_cache = value.is_string() ? value.get<std::string>() : value.dump();
                return loaded->param_cache.c_str();
            } catch (const std::exception&) {
                return nullptr;
            }
        };

        const auto stored = database.pluginEnabled(plugin->info.id);
        plugin->config = database.pluginConfig(plugin->info.id);
        bool default_enabled = false;
        if (manifest.contains("defaultEnabled") && manifest["defaultEnabled"].is_boolean()) {
            default_enabled = manifest["defaultEnabled"].get<bool>();
        }
        plugin->info.enabled = stored.value_or(default_enabled);
        if (plugin->info.enabled) {
            try {
                const int rc =
                    plugin->vtable->init ? plugin->vtable->init(&plugin->ctx) : 0;
                plugin->initialized = rc == 0;
                plugin->info.status = plugin->initialized ? "active" : "crashed";
                // Конфиг применяется сразу после init, если он сохранён в БД.
                if (plugin->initialized && !applyConfig(*plugin)) {
                    plugin->info.status = "crashed";
                }
            } catch (const std::exception& e) {
                plugin->info.status = "crashed";
                std::cerr << "[plugins] init failed for " << plugin->info.id << ": " << e.what() << '\n';
            } catch (...) {
                plugin->info.status = "crashed";
                std::cerr << "[plugins] init failed for " << plugin->info.id << ": unknown error\n";
            }
        } else {
            plugin->info.status = "disabled";
        }
        std::cerr << "[plugins] Loaded " << plugin->info.id << " (" << plugin->info.status << ")\n";
        Loaded* registered = plugin.get();
        plugins.push_back(std::move(plugin));
        publishProviders(registered->info);
    }

    Loaded* find(const std::string& id) {
        for (auto& p : plugins) {
            if (p->info.id == id) return p.get();
        }
        return nullptr;
    }

    static void shutdown(Loaded& p) {
        if (p.initialized && p.vtable->shutdown) p.vtable->shutdown();
        p.initialized = false;
    }

    // Применяет сохранённый конфиг к инициализированному аддону (мост ловит
    // исключения и возвращает код); false — аддон конфиг отверг.
    static bool applyConfig(Loaded& p) {
        if (p.config.empty() || !p.vtable->configure) return true;
        try {
            const int rc = p.vtable->configure(p.config.c_str());
            if (rc != 0) {
                std::cerr << "[plugins] configure failed for " << p.info.id
                          << " (rc=" << rc << ")\n";
                return false;
            }
            return true;
        } catch (const std::exception& e) {
            std::cerr << "[plugins] configure threw for " << p.info.id << ": " << e.what() << '\n';
            return false;
        }
    }

    // Безопасная запись статуса аддона из потоков операций: list/get читают
    // PluginInfo под mu, поэтому статус меняем тоже под mu.
    void setStatus(Loaded* p, const std::string& status) {
        std::lock_guard lock(mu);
        p->info.status = status;
    }

    // Общий вызов ABI-колбэка, возвращающего строку. allow_empty — пустой
    // результат штатный (feed/меню: пусто = секции/пунктов нет).
    template <class Call>
    std::expected<std::string, std::string> runOutOp(Loaded* p, const char* op_name,
                                                     Call&& call, bool allow_empty) {
        if (!p->info.enabled) return std::unexpected("provider disabled: " + p->info.id);
        char* out = nullptr;
        char* err = nullptr;
        int rc = -1;
        try {
            rc = call(&out, &err);
        } catch (const std::exception& e) {
            setStatus(p, "crashed");
            if (out) std::free(out);
            if (err) std::free(err);
            return std::unexpected(std::string("provider crashed: ") + e.what());
        } catch (...) {
            setStatus(p, "crashed");
            if (out) std::free(out);
            if (err) std::free(err);
            return std::unexpected("provider crashed: unknown error");
        }
        if (rc != 0 || (!out && !allow_empty)) {
            const std::string message =
                err ? std::string(err)
                    : std::string("provider error (rc=") + std::to_string(rc) + ")";
            if (out) std::free(out);
            if (err) std::free(err);
            return std::unexpected(message);
        }
        std::string result = out ? std::string(out) : std::string{};
        if (out) std::free(out);
        if (err) std::free(err);
        (void)op_name;
        return result;
    }

    std::expected<std::string, std::string> runTextOp(Loaded* p, const char* op_name,
                                                      int (*op)(const char*, char**, char**),
                                                      const std::string& input,
                                                      bool allow_empty = false) {
        if (!p->info.enabled) return std::unexpected("provider disabled: " + p->info.id);
        if (!op) return std::unexpected(std::string("provider has no ") + op_name);
        return runOutOp(p, op_name,
                        [&](char** out, char** err) { return op(input.c_str(), out, err); },
                        allow_empty);
    }
};

Mb::PluginHost::PluginHost(Db& database, std::filesystem::path dir)
    : impl_(std::make_unique<Impl>(database, std::move(dir))) {}

Mb::PluginHost::~PluginHost() {
    impl_->unsubscribe();
    for (auto& p : impl_->plugins) Impl::shutdown(*p);
}

void Mb::PluginHost::loadAll() {
    std::error_code ec;
    if (!std::filesystem::is_directory(impl_->dir, ec)) {
        std::cerr << "[plugins] directory not found: " << impl_->dir << '\n';
        return;
    }
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(impl_->dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (entry.path().extension() != ".so") continue;
        files.push_back(entry.path());
    }
    std::ranges::sort(files);
    for (const auto& file : files) impl_->loadFile(file);
    // PLUG-4-2: порядок секций/пунктов — по имени id, независимо от порядка ФС.
    std::lock_guard lock(impl_->mu);
    std::ranges::sort(impl_->plugins, [](const auto& a, const auto& b) {
        return a->info.id < b->info.id;
    });
}

std::vector<Mb::PluginInfo> Mb::PluginHost::list(const std::string& capability) const {
    std::lock_guard lock(impl_->mu);
    std::vector<PluginInfo> out;
    for (const auto& p : impl_->plugins) {
        if (!capability.empty()) {
            bool has = false;
            for (const auto& cap : p->info.capabilities) has = has || cap == capability;
            if (!has) continue;
        }
        out.push_back(p->info);
    }
    return out;
}

std::optional<Mb::PluginInfo> Mb::PluginHost::get(const std::string& id) const {
    std::lock_guard lock(impl_->mu);
    for (const auto& p : impl_->plugins) {
        if (p->info.id == id) return p->info;
    }
    return std::nullopt;
}

std::optional<std::string> Mb::PluginHost::getConfig(const std::string& id) const {
    std::lock_guard lock(impl_->mu);
    Impl::Loaded* p = impl_->find(id);
    if (!p || p->config.empty()) return std::nullopt;
    return p->config;
}

std::expected<bool, std::string> Mb::PluginHost::setConfig(const std::string& id,
                                                           const std::string& json) {
    std::lock_guard lock(impl_->mu);
    Impl::Loaded* p = impl_->find(id);
    if (!p) return std::unexpected("provider not found: " + id);
    // Инициализированный аддон получает конфиг сразу; код != 0 (или исключение
    // от чужого vtable) — конфиг отвергнут, в БД не сохраняем.
    if (p->initialized && p->vtable->configure) {
        try {
            const int rc = p->vtable->configure(json.c_str());
            if (rc != 0) {
                return std::unexpected("provider rejected config (rc=" + std::to_string(rc) + ")");
            }
        } catch (const std::exception& e) {
            return std::unexpected(std::string("provider configure failed: ") + e.what());
        }
    }
    // Сначала фиксируем enabled (создаёт строку, если её ещё нет — важно для
    // defaultEnabled-аддонов), затем сам конфиг.
    impl_->database.setPluginEnabled(id, p->info.enabled);
    impl_->database.setPluginConfig(id, json);
    p->config = json;
    return true;
}

bool Mb::PluginHost::setEnabled(const std::string& id, bool enabled) {
    PluginInfo snapshot;
    bool changed = false;
    {
        std::lock_guard lock(impl_->mu);
        Impl::Loaded* p = impl_->find(id);
        if (!p) return false;
        const bool was_enabled = p->info.enabled;
        if (enabled && !p->initialized) {
            try {
                const int rc = p->vtable->init ? p->vtable->init(&p->ctx) : 0;
                p->initialized = rc == 0;
                p->info.status = p->initialized ? "active" : "crashed";
                // Сохранённый конфиг применяется при включении (как и при загрузке).
                if (p->initialized && !Impl::applyConfig(*p)) {
                    p->info.status = "crashed";
                }
            } catch (const std::exception&) {
                p->initialized = false;
                p->info.status = "crashed";
            } catch (...) {
                p->initialized = false;
                p->info.status = "crashed";
            }
        } else if (!enabled && p->initialized) {
            Impl::shutdown(*p);
            p->info.status = "disabled";
        }
        p->info.enabled = enabled;
        impl_->database.setPluginEnabled(id, enabled);
        changed = was_enabled != enabled;
        snapshot = p->info;
    }
    publishProviders(snapshot);
    if (changed) {
        const nlohmann::json data{{"provider_id", id}};
        Mb::EventBus::instance().publish(enabled ? "provider.enabled" : "provider.disabled",
                                         data.dump());
    }
    return true;
}

std::expected<std::string, std::string> Mb::PluginHost::metadataSearch(
    const std::string& id, const std::string& query_json) {
    Impl::Loaded* p = nullptr;
    {
        std::lock_guard lock(impl_->mu);
        p = impl_->find(id);
        if (!p || !p->info.enabled) return std::unexpected("provider not found or disabled: " + id);
    }
    return impl_->runTextOp(p, "metadataSearch", p->vtable->metadataSearch, query_json);
}

std::expected<std::string, std::string> Mb::PluginHost::metadataFetch(
    const std::string& id, const std::string& mbids_json) {
    Impl::Loaded* p = nullptr;
    {
        std::lock_guard lock(impl_->mu);
        p = impl_->find(id);
        if (!p || !p->info.enabled) return std::unexpected("provider not found or disabled: " + id);
    }
    return impl_->runTextOp(p, "metadataFetch", p->vtable->metadataFetch, mbids_json);
}

std::expected<std::string, std::string> Mb::PluginHost::feed(const std::string& id,
                                                             const std::string& query_json) {
    Impl::Loaded* p = nullptr;
    {
        std::lock_guard lock(impl_->mu);
        p = impl_->find(id);
        if (!p || !p->info.enabled) return std::unexpected("provider not found or disabled: " + id);
        if (!p->vtable->feed) return std::unexpected("provider has no feed");
    }
    return impl_->runOutOp(
        p, "feed",
        [p, &query_json](char** out, char** err) {
            return p->vtable->feed(query_json.c_str(), out, err);
        },
        /*allow_empty=*/true);
}

std::expected<std::string, std::string> Mb::PluginHost::trackMenu(
    const std::string& id, const std::string& track_json) {
    Impl::Loaded* p = nullptr;
    {
        std::lock_guard lock(impl_->mu);
        p = impl_->find(id);
        if (!p || !p->info.enabled) return std::unexpected("provider not found or disabled: " + id);
        if (!p->vtable->trackMenu) return std::unexpected("provider has no trackMenu");
    }
    return impl_->runOutOp(
        p, "trackMenu",
        [p, &track_json](char** out, char** err) {
            return p->vtable->trackMenu(track_json.c_str(), out, err);
        },
        /*allow_empty=*/true);
}

std::expected<std::string, std::string> Mb::PluginHost::profileMenu(const std::string& id) {
    Impl::Loaded* p = nullptr;
    {
        std::lock_guard lock(impl_->mu);
        p = impl_->find(id);
        if (!p || !p->info.enabled) return std::unexpected("provider not found or disabled: " + id);
        if (!p->vtable->profileMenu) return std::unexpected("provider has no profileMenu");
    }
    return impl_->runOutOp(
        p, "profileMenu",
        [p](char** out, char** err) { return p->vtable->profileMenu(out, err); },
        /*allow_empty=*/true);
}

std::expected<std::string, std::string> Mb::PluginHost::serverMenu(const std::string& id) {
    Impl::Loaded* p = nullptr;
    {
        std::lock_guard lock(impl_->mu);
        p = impl_->find(id);
        if (!p || !p->info.enabled) return std::unexpected("provider not found or disabled: " + id);
        if (!p->vtable->serverMenu) return std::unexpected("provider has no serverMenu");
    }
    return impl_->runOutOp(
        p, "serverMenu",
        [p](char** out, char** err) { return p->vtable->serverMenu(out, err); },
        /*allow_empty=*/true);
}

std::expected<std::string, std::string> Mb::PluginHost::action(const std::string& id,
                                                               const std::string& action_id,
                                                               const std::string& payload_json) {
    Impl::Loaded* p = nullptr;
    {
        std::lock_guard lock(impl_->mu);
        p = impl_->find(id);
        if (!p || !p->info.enabled) return std::unexpected("provider not found or disabled: " + id);
        if (!p->vtable->action) return std::unexpected("provider has no action");
    }
    return impl_->runOutOp(
        p, "action",
        [p, &action_id, &payload_json](char** out, char** err) {
            return p->vtable->action(action_id.c_str(), payload_json.c_str(), out, err);
        },
        /*allow_empty=*/true);
}

std::vector<std::string> Mb::PluginHost::eventSubscribers(const std::string& type) const {
    std::lock_guard lock(impl_->mu);
    std::vector<std::string> ids;
    for (const auto& plugin : impl_->plugins) {
        if (!plugin->info.enabled || !plugin->vtable->event) continue;
        if (std::ranges::find(plugin->info.events, type) == plugin->info.events.end()) continue;
        ids.push_back(plugin->info.id);
    }
    return ids;
}

std::vector<std::string> Mb::PluginHost::enabledWithMetadataSearch() const {
    std::lock_guard lock(impl_->mu);
    std::vector<std::string> ids;
    for (const auto& plugin : impl_->plugins) {
        if (plugin->info.enabled && plugin->vtable->metadataSearch) ids.push_back(plugin->info.id);
    }
    return ids;
}

std::vector<std::string> Mb::PluginHost::enabledWithMetadataFetch() const {
    std::lock_guard lock(impl_->mu);
    std::vector<std::string> ids;
    for (const auto& plugin : impl_->plugins) {
        if (plugin->info.enabled && plugin->vtable->metadataFetch) ids.push_back(plugin->info.id);
    }
    return ids;
}

std::expected<std::string, std::string> Mb::PluginHost::importSubmit(
    const std::string& id, const std::string& params_json, const std::string& staging_dir) {
    Impl::Loaded* p = nullptr;
    {
        std::lock_guard lock(impl_->mu);
        p = impl_->find(id);
        if (!p || !p->info.enabled) return std::unexpected("provider not found or disabled: " + id);
        if (!p->vtable->importSubmit) return std::unexpected("provider has no importSubmit");
        p->import_params = params_json;  // доступно аддону через getParam()
    }
    return impl_->runOutOp(
        p, "importSubmit",
        [p, &params_json, &staging_dir](char** out, char** err) {
            return p->vtable->importSubmit(params_json.c_str(), staging_dir.c_str(), out, err);
        },
        /*allow_empty=*/false);
}
