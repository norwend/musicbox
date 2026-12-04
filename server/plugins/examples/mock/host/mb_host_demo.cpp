/* mb_host_demo.cpp — мини-«ядро»: dlopen/dlsym и вызовы через vtable.
 * Демонстрирует, что граница работает так, как описано в docs/addons.md §4.
 */
import mb.plugin;
import std;

#include <dlfcn.h>

namespace {

void log_cb(mb_ctx_v1*, int level, const char* msg) {
    std::printf("  [log %d] %s\n", level, msg);
}

int json_emit_cb(mb_ctx_v1*, const char* json) {
    std::printf("  [event] %s\n", json);
    return 0;
}

const char* get_param_cb(mb_ctx_v1*, const char* key) {
    return (key && std::strcmp(key, "url") == 0) ? "https://example.invalid/album" : nullptr;
}

}  // namespace

int main(int argc, char* argv[]) {
    const char* path = argc > 1 ? argv[1] : "build/libmock_addon.so";
    void* handle = dlopen(path, RTLD_NOW);
    if (!handle) {
        std::cerr << "dlopen failed: " << dlerror() << "\n";
        return 1;
    }
    auto* entry = reinterpret_cast<mb_plugin_entry_fn>(dlsym(handle, "mb_plugin_entry"));
    if (!entry) {
        std::cerr << "dlsym failed: " << dlerror() << "\n";
        return 1;
    }

    const mb_plugin_v1* plugin = entry();
    std::printf("abi = %d\nmanifest:\n%s\n", mb_plugin_abi, plugin->manifest_json());

    mb_ctx_v1 ctx{nullptr, log_cb, json_emit_cb, get_param_cb};

    if (plugin->init(&ctx) != 0) { std::cerr << "init failed\n"; return 1; }
    plugin->configure(&ctx, R"({"greeting":"bonjour"})");

    char* out = nullptr;
    if (plugin->ops.metadata_search(&ctx, R"({"query":"mock rock"})", &out) == 0 && out) {
        std::printf("metadata_search ->\n%s\n", out);
        std::free(out);
    }
    out = nullptr;
    if (plugin->ops.import_submit(&ctx, R"({"url":"https://example.invalid/album"})", &out) == 0 && out) {
        std::printf("import_submit ->\n%s\n", out);
        std::free(out);
    }
    plugin->shutdown(&ctx);
    dlclose(handle);
    std::printf("OK\n");
    return 0;
}
