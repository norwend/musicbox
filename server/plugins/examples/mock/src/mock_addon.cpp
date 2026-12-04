/* mock_addon.cpp — пример аддона на C++23 с модулями.
 *
 * Реализация — обычный TU-потребитель модуля SDK: `import mb.plugin;`.
 * Экспортируемая точка входа остаётся extern "C" (нет стабильного C++ ABI
 * через dlopen — см. docs/addons.md §4). Внутри — обычный C++23.
 *
 * Важно: макросы не экспортируются из модулей, поэтому MB_PLUGIN_EXPORT
 * берём из отдельного mb_export.h, а типы — из `import mb.plugin;`.
 */
import mb.plugin;

#include "mb_export.h"

#include <cstdlib>
#include <cstring>
#include <string>

namespace {

constexpr const char* kManifest = R"({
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

constexpr const char* kCards = R"({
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

char* dup_string(const std::string& s) {
    auto* p = static_cast<char*>(std::malloc(s.size() + 1));
    if (p) std::memcpy(p, s.c_str(), s.size() + 1);
    return p;
}

mb_ctx_v1* g_ctx = nullptr;   /* контекст ядра — для log/json_emit в операциях */

const char* manifest_json() { return kManifest; }

int metadata_search(mb_ctx_v1* ctx, const char* query_json, char** out_json) {
    (void)ctx;
    if (!query_json || !out_json) return -1;
    const std::string q = query_json;
    if (q.find("mock") == std::string::npos) {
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

/* --- C ABI: ровно то, что ждёт загрузчик ядра --- */

extern "C" MB_PLUGIN_EXPORT const mb_plugin_v1* mb_plugin_entry(void) {
    static const mb_plugin_v1 vtable{manifest_json,
                                     init,
                                     configure,
                                     shutdown,
                                     {metadata_search, import_submit}};
    return &vtable;
}
