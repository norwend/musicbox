/* mb_host_demo.cpp — мини-«ядро»: dlopen аддона, dlsym точки входа,
 * вызов операций через C-ABI. Демонстрирует, что граница работает
 * так, как описано в docs/addons.md §4.
 */
import mb.plugin;  /* тот же модуль SDK, что использует аддон */

#include <dlfcn.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

void log_cb(mb_ctx_v1* ctx, int level, const char* msg) {
    (void)ctx;
    std::printf("  [log %d] %s\n", level, msg);
}

int json_emit_cb(mb_ctx_v1* ctx, const char* json) {
    (void)ctx;
    std::printf("  [event] %s\n", json);
    return 0;
}

const char* get_param_cb(mb_ctx_v1* ctx, const char* key) {
    (void)ctx;
    if (key && std::strcmp(key, "url") == 0) return "https://example.invalid/album";
    return nullptr;
}

}  // namespace

int main(int argc, char* argv[]) {
    const char* path = argc > 1 ? argv[1] : "build/libmock_addon.so";
    void* handle = dlopen(path, RTLD_NOW);
    if (!handle) {
        std::fprintf(stderr, "dlopen failed: %s\n", dlerror());
        return 1;
    }
    auto entry = reinterpret_cast<mb_plugin_entry_fn>(dlsym(handle, "mb_plugin_entry"));
    if (!entry) {
        std::fprintf(stderr, "dlsym failed: %s\n", dlerror());
        return 1;
    }

    const mb_plugin_v1* plugin = entry();
    std::printf("manifest:\n%s\n", plugin->manifest_json());

    mb_ctx_v1 ctx{};
    ctx.user_data = nullptr;
    ctx.log = log_cb;
    ctx.json_emit = json_emit_cb;
    ctx.get_param = get_param_cb;

    if (plugin->init(&ctx) != 0) { std::fprintf(stderr, "init failed\n"); return 1; }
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
