/* mb.plugins_impl.cpp — загрузка аддонов через dlopen и вызовы их операций. */
module;

#include <dlfcn.h>
#include <nlohmann/json.hpp>

module mb.plugins;

import std;
import mb.plugin;
import mb.db;

struct mb::plugin_host::impl {
    struct loaded {
        void* handle = nullptr;
        const mb_plugin_v1* vtable = nullptr;
        mb::plugin_info info;
        mb_ctx_v1 ctx{};
        bool initialized = false;

        ~loaded() {
            if (handle) dlclose(handle);
        }
    };

    mb::db& database;
    std::filesystem::path dir;
    std::vector<std::unique_ptr<loaded>> plugins;

    impl(mb::db& database, std::filesystem::path dir) : database(database), dir(std::move(dir)) {}

    void load_file(const std::filesystem::path& path) {
        using json = nlohmann::json;
        void* handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!handle) {
            std::cerr << "[plugins] dlopen failed for " << path << ": " << dlerror() << '\n';
            return;
        }
        auto* entry = reinterpret_cast<mb_plugin_entry_fn>(dlsym(handle, "mb_plugin_entry"));
        if (!entry) {
            std::cerr << "[plugins] no mb_plugin_entry in " << path << '\n';
            dlclose(handle);
            return;
        }
        const mb_plugin_v1* vtable = entry();
        if (!vtable || !vtable->manifest_json) {
            std::cerr << "[plugins] invalid vtable in " << path << '\n';
            dlclose(handle);
            return;
        }

        json manifest;
        try {
            manifest = json::parse(std::string(vtable->manifest_json()));
        } catch (const std::exception& e) {
            std::cerr << "[plugins] bad manifest in " << path << ": " << e.what() << '\n';
            dlclose(handle);
            return;
        }

        auto plugin = std::make_unique<loaded>();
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
        plugin->info.manifest_json = manifest.dump();

        plugin->ctx.user_data = plugin.get();
        plugin->ctx.log = [](mb_ctx_v1*, int level, const char* msg) {
            std::cerr << "[plugin:" << (level >= 2 ? "error" : level == 1 ? "warn" : "info") << "] "
                      << msg << '\n';
        };
        plugin->ctx.json_emit = [](mb_ctx_v1*, const char*) { return 0; };
        plugin->ctx.get_param = [](mb_ctx_v1*, const char*) -> const char* { return nullptr; };

        const auto stored = database.plugin_enabled(plugin->info.id);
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
        std::cerr << "[plugins] loaded " << plugin->info.id << " (" << plugin->info.status << ")\n";
        plugins.push_back(std::move(plugin));
    }

    loaded* find(const std::string& id) {
        for (auto& p : plugins) {
            if (p->info.id == id) return p.get();
        }
        return nullptr;
    }

    static void shutdown(loaded& p) {
        if (p.initialized && p.vtable->shutdown) p.vtable->shutdown(&p.ctx);
        p.initialized = false;
    }
};

mb::plugin_host::plugin_host(db& database, std::filesystem::path dir)
    : impl_(std::make_unique<impl>(database, std::move(dir))) {}

mb::plugin_host::~plugin_host() {
    for (auto& p : impl_->plugins) impl::shutdown(*p);
}

void mb::plugin_host::load_all() {
    std::error_code ec;
    if (!std::filesystem::is_directory(impl_->dir, ec)) {
        std::cerr << "[plugins] directory not found: " << impl_->dir << '\n';
        return;
    }
    for (const auto& entry : std::filesystem::directory_iterator(impl_->dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (entry.path().extension() != ".so") continue;
        impl_->load_file(entry.path());
    }
}

std::vector<mb::plugin_info> mb::plugin_host::list(const std::string& capability) const {
    std::vector<mb::plugin_info> out;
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

std::optional<mb::plugin_info> mb::plugin_host::get(const std::string& id) const {
    for (const auto& p : impl_->plugins) {
        if (p->info.id == id) return p->info;
    }
    return std::nullopt;
}

bool mb::plugin_host::set_enabled(const std::string& id, bool enabled) {
    impl::loaded* p = impl_->find(id);
    if (!p) return false;
    if (enabled && !p->initialized) {
        const int rc = p->vtable->init(&p->ctx);
        p->initialized = rc == 0;
        p->info.status = p->initialized ? "active" : "error";
    } else if (!enabled && p->initialized) {
        impl::shutdown(*p);
        p->info.status = "disabled";
    }
    p->info.enabled = enabled;
    impl_->database.set_plugin_enabled(id, enabled);
    return true;
}

std::expected<std::string, std::string> mb::plugin_host::metadata_search(
    const std::string& id, const std::string& query_json) {
    impl::loaded* p = impl_->find(id);
    if (!p) return std::unexpected("provider not found: " + id);
    if (!p->info.enabled) return std::unexpected("provider disabled: " + id);
    if (!p->vtable->ops.metadata_search) return std::unexpected("provider has no metadata_search");

    char* out = nullptr;
    const int rc = p->vtable->ops.metadata_search(&p->ctx, query_json.c_str(), &out);
    if (rc != 0 || !out) {
        if (out) std::free(out);
        return std::unexpected("provider error (rc=" + std::to_string(rc) + ")");
    }
    std::string result(out);
    std::free(out);
    return result;
}
