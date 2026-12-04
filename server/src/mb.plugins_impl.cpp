/* mb.plugins_impl.cpp — загрузка аддонов через dlopen и вызовы их операций. */
module;

#include <dlfcn.h>
#include <nlohmann/json.hpp>

module mb.plugins;

import std;
import mb.plugin;
import mb.db;

struct Mb::PluginHost::Impl {
    struct Loaded {
        void* handle = nullptr;
        const MbPluginV1* vtable = nullptr;
        Mb::PluginInfo info;
        MbCtxV1 ctx{};
        bool initialized = false;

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
            for (const auto& cap : manifest["capabilities"]) {
                plugin->info.capabilities.push_back(cap.get<std::string>());
            }
        }
        plugin->info.manifestJson = manifest.dump();

        plugin->ctx.user_data = plugin.get();
        plugin->ctx.log = [](MbCtxV1*, int level, const char* msg) {
            std::cerr << "[plugin:" << (level >= 2 ? "error" : level == 1 ? "warn" : "info") << "] "
                      << msg << '\n';
        };
        plugin->ctx.jsonEmit = [](MbCtxV1*, const char*) { return 0; };
        plugin->ctx.getParam = [](MbCtxV1*, const char*) -> const char* { return nullptr; };

        const auto stored = database.pluginEnabled(plugin->info.id);
        plugin->info.enabled = stored.value_or(manifest.value("defaultEnabled", false));
        if (plugin->info.enabled) {
            try {
                const int rc = plugin->vtable->init(&plugin->ctx);
                plugin->initialized = rc == 0;
                plugin->info.status = plugin->initialized ? "active" : "error";
            } catch (const std::exception& e) {
                plugin->info.status = "error";
                std::cerr << "[plugins] init failed for " << plugin->info.id << ": " << e.what() << '\n';
            }
        } else {
            plugin->info.status = "disabled";
        }
        std::cerr << "[plugins] Loaded " << plugin->info.id << " (" << plugin->info.status << ")\n";
        plugins.push_back(std::move(plugin));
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

    // Общий вызов операции ABI: проверка enabled/наличия op + перехват ошибок.
    std::expected<std::string, std::string> runOp(Loaded* p, const char* op_name,
                                                  int (*op)(MbCtxV1*, const char*, char**),
                                                  const std::string& input) {
        if (!p->info.enabled) return std::unexpected("provider disabled: " + p->info.id);
        if (!op) return std::unexpected(std::string("provider has no ") + op_name);
        char* out = nullptr;
        const int rc = op(&p->ctx, input.c_str(), &out);
        if (rc != 0 || !out) {
            if (out) std::free(out);
            return std::unexpected(std::string("provider error (rc=") + std::to_string(rc) + ")");
        }
        std::string result(out);
        std::free(out);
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

bool Mb::PluginHost::setEnabled(const std::string& id, bool enabled) {
    std::lock_guard lock(impl_->mu);
    Impl::Loaded* p = impl_->find(id);
    if (!p) return false;
    if (enabled && !p->initialized) {
        const int rc = p->vtable->init(&p->ctx);
        p->initialized = rc == 0;
        p->info.status = p->initialized ? "active" : "error";
    } else if (!enabled && p->initialized) {
        Impl::shutdown(*p);
        p->info.status = "disabled";
    }
    p->info.enabled = enabled;
    impl_->database.setPluginEnabled(id, enabled);
    return true;
}

std::expected<std::string, std::string> Mb::PluginHost::metadataSearch(
    const std::string& id, const std::string& query_json) {
    std::lock_guard lock(impl_->mu);
    Impl::Loaded* p = impl_->find(id);
    if (!p) return std::unexpected("provider not found: " + id);
    return impl_->runOp(p, "metadataSearch", p->vtable->ops.metadataSearch, query_json);
}

std::expected<std::string, std::string> Mb::PluginHost::importSubmit(
    const std::string& id, const std::string& params_json) {
    std::lock_guard lock(impl_->mu);
    Impl::Loaded* p = impl_->find(id);
    if (!p) return std::unexpected("provider not found: " + id);
    return impl_->runOp(p, "importSubmit", p->vtable->ops.importSubmit, params_json);
}
