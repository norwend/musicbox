/* mb.plugins_impl.cpp — загрузка аддонов через dlopen и вызовы их операций. */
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
void publishProviders(const std::string& id, bool enabled, const std::string& status,
                      const std::vector<std::string>& capabilities) {
    std::string json = "{\"id\":\"";
    json += escapeJson(id);
    json += "\",\"enabled\":";
    json += enabled ? "true" : "false";
    json += ",\"status\":\"";
    json += escapeJson(status);
    json += "\",\"capabilities\":[";
    for (std::size_t i = 0; i < capabilities.size(); ++i) {
        if (i > 0) json += ',';
        json += '"';
        json += escapeJson(capabilities[i]);
        json += '"';
    }
    json += "]}";
    Mb::EventBus::instance().publish("providers", json);
}

}  // namespace

struct Mb::PluginHost::Impl {
    struct Loaded {
        void* handle = nullptr;
        const MbPluginV1* vtable = nullptr;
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

    Impl(Mb::Db& database, std::filesystem::path dir) : database(database), dir(std::move(dir)) {}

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
        const MbPluginV1* vtable = entry();
        if (!vtable || !vtable->manifestJson) {
            std::cerr << "[plugins] invalid vtable in " << path << '\n';
            dlclose(handle);
            return;
        }

        json manifest;
        try {
            manifest = json::parse(std::string(vtable->manifestJson()));
        } catch (const std::exception& e) {
            std::cerr << "[plugins] bad manifest in " << path << ": " << e.what() << '\n';
            dlclose(handle);
            return;
        }

        auto plugin = std::make_unique<Loaded>();
        plugin->handle = handle;
        plugin->vtable = vtable;
        plugin->info.id = manifest.value("id", "");
        plugin->info.name = manifest.value("name", plugin->info.id);
        plugin->info.version = manifest.value("version", "0.0.0");
        if (manifest.contains("capabilities")) {
            if (!manifest["capabilities"].is_array()) {
                std::cerr << "[plugins] bad manifest in " << path
                          << ": capabilities must be an array\n";
                dlclose(handle);
                return;
            }
            for (const auto& cap : manifest["capabilities"]) {
                if (!cap.is_string()) {
                    std::cerr << "[plugins] bad manifest in " << path
                              << ": capability must be a string\n";
                    dlclose(handle);
                    return;
                }
                plugin->info.capabilities.push_back(cap.get<std::string>());
            }
        }
        // ABI-версия в манифесте (N-1 допускается): отклоняем несовместимую.
        const int abi = manifest.value("abi", 0);
        if (abi < mb_plugin_abi - 1 || abi > mb_plugin_abi) {
            std::cerr << "[plugins] incompatible ABI in " << path << " (abi=" << abi
                      << ", core=" << mb_plugin_abi << ")\n";
            dlclose(handle);
            return;
        }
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
        plugin->info.enabled = stored.value_or(manifest.value("defaultEnabled", false));
        if (plugin->info.enabled) {
            try {
                const int rc = plugin->vtable->init(&plugin->ctx);
                plugin->initialized = rc == 0;
                plugin->info.status = plugin->initialized ? "active" : "crashed";
                // Конфиг применяется сразу после init, если он сохранён в БД.
                if (plugin->initialized && !applyConfig(*plugin)) {
                    plugin->info.status = "crashed";
                }
            } catch (const std::exception& e) {
                plugin->info.status = "crashed";
                std::cerr << "[plugins] init failed for " << plugin->info.id << ": " << e.what() << '\n';
            }
        } else {
            plugin->info.status = "disabled";
        }
        std::cerr << "[plugins] Loaded " << plugin->info.id << " (" << plugin->info.status << ")\n";
        Loaded* registered = plugin.get();
        plugins.push_back(std::move(plugin));
        publishProviders(registered->info.id, registered->info.enabled, registered->info.status,
                         registered->info.capabilities);
    }

    Loaded* find(const std::string& id) {
        for (auto& p : plugins) {
            if (p->info.id == id) return p.get();
        }
        return nullptr;
    }

    static void shutdown(Loaded& p) {
        if (p.initialized && p.vtable->shutdown) p.vtable->shutdown(&p.ctx);
        p.initialized = false;
    }

    // Применяет сохранённый конфиг к инициализированному аддону (мост ловит
    // исключения и возвращает код); false — аддон конфиг отверг.
    static bool applyConfig(Loaded& p) {
        if (p.config.empty() || !p.vtable->configure) return true;
        try {
            const int rc = p.vtable->configure(&p.ctx, p.config.c_str());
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
    // PluginInfo под mu, поэтому статус меняем тоже под mu (без гонки между
    // «crashed»-записью и снимком в list/get).
    void setStatus(Loaded* p, const std::string& status) {
        std::lock_guard lock(mu);
        p->info.status = status;
    }

    // Общий вызов операции ABI: проверка enabled/наличия op + перехват ошибок.
    // Исключения из чужого vtable не должны покидать поток (H2/C22): помечаем
    // аддон crashed и возвращаем текстовую ошибку.
    std::expected<std::string, std::string> runOp(Loaded* p, const char* op_name,
                                                  int (*op)(MbCtxV1*, const char*, char**, char**),
                                                  const std::string& input) {
        if (!p->info.enabled) return std::unexpected("provider disabled: " + p->info.id);
        if (!op) return std::unexpected(std::string("provider has no ") + op_name);
        char* out = nullptr;
        char* err = nullptr;
        int rc = -1;
        try {
            rc = op(&p->ctx, input.c_str(), &out, &err);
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
        if (rc != 0 || !out) {
            const std::string message =
                err ? err : std::string("provider error (rc=") + std::to_string(rc) + ")";
            if (out) std::free(out);
            if (err) std::free(err);
            return std::unexpected(message);
        }
        std::string result(out);
        std::free(out);
        if (err) std::free(err);
        return result;
    }
};

Mb::PluginHost::PluginHost(Db& database, std::filesystem::path dir)
    : impl_(std::make_unique<Impl>(database, std::move(dir))) {}

Mb::PluginHost::~PluginHost() {
    for (auto& p : impl_->plugins) Impl::shutdown(*p);
}

void Mb::PluginHost::loadAll() {
    std::error_code ec;
    if (!std::filesystem::is_directory(impl_->dir, ec)) {
        std::cerr << "[plugins] directory not found: " << impl_->dir << '\n';
        return;
    }
    for (const auto& entry : std::filesystem::directory_iterator(impl_->dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (entry.path().extension() != ".so") continue;
        impl_->loadFile(entry.path());
    }
}

std::vector<Mb::PluginInfo> Mb::PluginHost::list(const std::string& capability) const {
    std::lock_guard lock(impl_->mu);
    std::vector<Mb::PluginInfo> out;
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
            const int rc = p->vtable->configure(&p->ctx, json.c_str());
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
    std::lock_guard lock(impl_->mu);
    Impl::Loaded* p = impl_->find(id);
    if (!p) return false;
    if (enabled && !p->initialized) {
        const int rc = p->vtable->init(&p->ctx);
        p->initialized = rc == 0;
        p->info.status = p->initialized ? "active" : "crashed";
        // Сохранённый конфиг применяется при включении (как и при загрузке).
        if (p->initialized && !Impl::applyConfig(*p)) {
            p->info.status = "crashed";
        }
    } else if (!enabled && p->initialized) {
        Impl::shutdown(*p);
        p->info.status = "disabled";
    }
    p->info.enabled = enabled;
    impl_->database.setPluginEnabled(id, enabled);
    publishProviders(p->info.id, p->info.enabled, p->info.status, p->info.capabilities);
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
    return impl_->runOp(p, "metadataSearch", p->vtable->ops.metadataSearch, query_json);
}

std::expected<std::string, std::string> Mb::PluginHost::metadataFetch(
    const std::string& id, const std::string& mbids_json) {
    Impl::Loaded* p = nullptr;
    {
        std::lock_guard lock(impl_->mu);
        p = impl_->find(id);
        if (!p || !p->info.enabled) return std::unexpected("provider not found or disabled: " + id);
    }
    return impl_->runOp(p, "metadataFetch", p->vtable->ops.metadataFetch, mbids_json);
}

std::expected<std::string, std::string> Mb::PluginHost::recommend(
    const std::string& id, const std::string& query_json) {
    Impl::Loaded* p = nullptr;
    {
        std::lock_guard lock(impl_->mu);
        p = impl_->find(id);
        if (!p || !p->info.enabled) return std::unexpected("provider not found or disabled: " + id);
    }
    return impl_->runOp(p, "recommend", p->vtable->ops.recommend, query_json);
}

bool Mb::PluginHost::scrobble(const std::string& id, const std::string& event_json,
                              std::string& error) {
    Impl::Loaded* p = nullptr;
    {
        std::lock_guard lock(impl_->mu);
        p = impl_->find(id);
        if (!p) {
            error = "provider not found: " + id;
            return false;
        }
        if (!p->info.enabled) {
            error = "provider disabled: " + id;
            return false;
        }
        if (!p->vtable->ops.scrobble) {
            error = "provider has no scrobble";
            return false;
        }
    }
    char* err = nullptr;
    int rc = -1;
    try {
        rc = p->vtable->ops.scrobble(&p->ctx, event_json.c_str(), &err);
    } catch (const std::exception& e) {
        impl_->setStatus(p, "crashed");
        error = std::string("provider crashed: ") + e.what();
        if (err) std::free(err);
        return false;
    } catch (...) {
        impl_->setStatus(p, "crashed");
        error = "provider crashed: unknown error";
        if (err) std::free(err);
        return false;
    }
    if (rc != 0) {
        error = err ? err : "provider error (rc=" + std::to_string(rc) + ")";
        if (err) std::free(err);
        return false;
    }
    if (err) std::free(err);
    return true;
}

void Mb::PluginHost::notifyAll(const std::string& event_json) {
    // Снимок bridge-аддонов под mu; вызовы notify выполняются без глобальной
    // блокировки (bridge может делать сетевой I/O). Уведомления получают только
    // capability bridge.* — bot.telegram и прочие не-bridge аддоны не получают.
    std::vector<Impl::Loaded*> bridges;
    {
        std::lock_guard lock(impl_->mu);
        for (auto& plugin : impl_->plugins) {
            if (!plugin->info.enabled || !plugin->vtable->ops.notify) continue;
            bool is_bridge = false;
            for (const auto& cap : plugin->info.capabilities) {
                if (cap.starts_with("bridge.")) {
                    is_bridge = true;
                    break;
                }
            }
            if (is_bridge) bridges.push_back(plugin.get());
        }
    }
    for (auto* plugin : bridges) {
        char* err = nullptr;
        int rc = -1;
        try {
            rc = plugin->vtable->ops.notify(&plugin->ctx, event_json.c_str(), &err);
        } catch (const std::exception& e) {
            std::cerr << "[bridge] " << plugin->info.id
                      << " crashed: " << e.what() << '\n';
            impl_->setStatus(plugin, "crashed");
            if (err) std::free(err);
            continue;
        } catch (...) {
            std::cerr << "[bridge] " << plugin->info.id << " crashed: unknown\n";
            impl_->setStatus(plugin, "crashed");
            if (err) std::free(err);
            continue;
        }
        if (rc != 0) {
            std::cerr << "[bridge] " << plugin->info.id
                      << " failed: " << (err ? err : "unknown") << '\n';
            if (err) std::free(err);
        } else if (err) {
            std::free(err);
        }
    }
}

std::expected<std::string, std::string> Mb::PluginHost::importSubmit(
    const std::string& id, const std::string& params_json, const std::string& staging_dir) {
    Impl::Loaded* p = nullptr;
    {
        std::lock_guard lock(impl_->mu);
        p = impl_->find(id);
        if (!p || !p->info.enabled) return std::unexpected("provider not found or disabled: " + id);
        if (!p->vtable->ops.importSubmit) return std::unexpected("provider has no importSubmit");
        p->import_params = params_json;  // доступно аддону через getParam()
    }
    char* out = nullptr;
    char* err = nullptr;
    int rc = -1;
    try {
        rc = p->vtable->ops.importSubmit(&p->ctx, params_json.c_str(), staging_dir.c_str(), &out,
                                         &err);
    } catch (const std::exception& e) {
        impl_->setStatus(p, "crashed");
        if (out) std::free(out);
        if (err) std::free(err);
        return std::unexpected(std::string("provider crashed: ") + e.what());
    } catch (...) {
        impl_->setStatus(p, "crashed");
        if (out) std::free(out);
        if (err) std::free(err);
        return std::unexpected("provider crashed: unknown error");
    }
    if (rc != 0 || !out) {
        const std::string message =
            err ? err : std::string("provider error (rc=") + std::to_string(rc) + ")";
        if (out) std::free(out);
        if (err) std::free(err);
        return std::unexpected(message);
    }
    std::string result(out);
    std::free(out);
    if (err) std::free(err);
    return result;
}
