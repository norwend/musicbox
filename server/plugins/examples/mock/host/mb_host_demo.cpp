/* mb_host_demo.cpp — мини-«ядро»: dlopen/dlsym и вызовы через vtable.
 * Демонстрирует, что граница работает так, как описано в docs/addons.md §4.
 */
import mb.plugin;
import std;

#include <dlfcn.h>

namespace {

void logCb(MbCtxV1*, int level, const char* msg) {
    std::printf("  [log %d] %s\n", level, msg);
}

int jsonEmitCb(MbCtxV1*, const char* json) {
    std::printf("  [event] %s\n", json);
    return 0;
}

const char* getParamCb(MbCtxV1*, const char* key) {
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
    auto* entry = reinterpret_cast<MbPluginEntryFn>(dlsym(handle, "mbPluginEntry"));
    if (!entry) {
        std::cerr << "dlsym failed: " << dlerror() << "\n";
        return 1;
    }

    const MbPluginV1* plugin = entry();
    std::printf("abi = %d\nmanifest:\n%s\n", mb_plugin_abi, plugin->manifestJson());

    MbCtxV1 ctx{};
    ctx.user_data = nullptr;
    ctx.httpGet = nullptr;  // демо не использует сеть
    ctx.log = logCb;
    ctx.jsonEmit = jsonEmitCb;
    ctx.getParam = getParamCb;

    if (plugin->init(&ctx) != 0) { std::cerr << "init failed\n"; return 1; }
    plugin->configure(&ctx, R"({"greeting":"bonjour"})");

    char* out = nullptr;
    char* err = nullptr;
    if (plugin->ops.metadataSearch(&ctx, R"({"query":"mock rock"})", &out, &err) == 0 && out) {
        std::printf("metadataSearch ->\n%s\n", out);
        std::free(out);
    }
    out = nullptr;
    if (plugin->ops.importSubmit(&ctx, R"({"url":"https://example.invalid/album"})",
                                 "build/staging", &out, &err) == 0 && out) {
        std::printf("importSubmit ->\n%s\n", out);
        std::free(out);
    }
    if (err) std::free(err);
    plugin->shutdown(&ctx);
    dlclose(handle);
    std::printf("OK\n");
    return 0;
}
