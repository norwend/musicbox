/* mock_addon.cpp — пример аддона на C++23 с модулями.
 *
 * Реализация — обычный потребитель SDK: `import mb.plugin;` + `import std;`.
 * Точка входа — extern "C" (нет стабильного C++ ABI через dlopen, docs/addons.md §4);
 * внутри — обычный C++23.
 */
import mb.plugin;
import std;

namespace {

constexpr std::string_view kManifest = R"({
  "schema": 1,
  "id": "org.musicbox.example.mock",
  "name": "Mock Source",
  "version": "0.1.0",
  "capabilities": ["import.source", "metadata.lookup"],
  "configSchema": {
    "type": "object",
    "properties": {
      "greeting": {"type": "string", "default": "hello"}
    }
  },
  "permissions": [],
  "runtime": "shared",
  "defaultEnabled": false
})";

constexpr std::string_view kCards = R"({
  "cards": [
    {
      "id": "mock-album-1",
      "type": "album",
      "title": "Mock Album",
      "artist": "Mock Artist",
      "year": 2026,
      "cover_url": "https://example.invalid/cover.jpg",
      "free": true,
      "actions": ["import"]
    }
  ]
})";

char* dup_string(std::string_view s) {
    auto* p = static_cast<char*>(std::malloc(s.size() + 1));
    if (p) std::memcpy(p, s.data(), s.size() + 1);
    return p;
}

mb_ctx_v1* g_ctx = nullptr;   /* контекст ядра — для log/json_emit в операциях */

const char* manifest_json() { return kManifest.data(); }

int metadata_search(mb_ctx_v1* ctx, const char* query_json, char** out_json) {
    (void)ctx;
    if (!query_json || !out_json) return -1;
    if (std::string_view(query_json).find("mock") == std::string_view::npos) {
        *out_json = nullptr;  /* пустой результат — штатная ситуация */
        return 0;
    }
    if (g_ctx && g_ctx->log) g_ctx->log(g_ctx, 0, "mock: metadata_search hit");
    *out_json = dup_string(kCards);
    return *out_json ? 0 : -2;
}

int import_submit(mb_ctx_v1* ctx, const char* params_json, char** out_json) {
    (void)params_json;
    if (!out_json) return -1;
    if (ctx && ctx->get_param) {
        const char* url = ctx->get_param(ctx, "url");  /* параметры job от ядра */
        if (url) {
            const std::string payload = std::string(R"({"event":"import.start","url":")") + url + "\"}";
            if (ctx->json_emit) ctx->json_emit(ctx, payload.c_str());
        }
    }
    *out_json = dup_string(kCards);
    return *out_json ? 0 : -2;
}

int init(mb_ctx_v1* ctx) {
    g_ctx = ctx;
    return 0;
}

int configure(mb_ctx_v1* ctx, const char* json) {
    (void)json;
    if (ctx && ctx->log) ctx->log(ctx, 0, "mock: configure() called");
    return 0;
}

void shutdown(mb_ctx_v1* ctx) {
    if (ctx && ctx->log) ctx->log(ctx, 0, "mock: shutdown()");
}

}  // namespace

/* --- точка входа: ровно то, что ждёт загрузчик ядра --- */

extern "C" __attribute__((visibility("default"))) const mb_plugin_v1* mb_plugin_entry(void) {
    static const mb_plugin_v1 vtable{manifest_json, init, configure, shutdown,
                                     {metadata_search, import_submit}};
    return &vtable;
}
