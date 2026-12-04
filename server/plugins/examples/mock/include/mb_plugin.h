/* mb_plugin.h — упрощённое подмножество аддон-SDK MusicBox (C ABI v1).
 * Полная версия — docs/addons.md §4. Здесь только то, что нужно mock-аддону.
 *
 * Правила:
 *  - через границу не ходят STL/исключения — только C-типы;
 *  - строки, возвращаемые аддоном через char**, владелец освобождает free();
 *  - колбэки ctx: log/json_emit/get_param.
 */
#pragma once
#include <stddef.h>

#include "mb_export.h"

#define MB_PLUGIN_ABI 1

typedef struct mb_ctx_v1 mb_ctx_v1;
struct mb_ctx_v1 {
    void* user_data;
    void (*log)(mb_ctx_v1* ctx, int level, const char* msg); /* level: 0=info 1=warn 2=error */
    int  (*json_emit)(mb_ctx_v1* ctx, const char* json);     /* событие/прогресс в mb.events */
    const char* (*get_param)(mb_ctx_v1* ctx, const char* key); /* параметр job (NULL если нет) */
};

typedef struct mb_plugin_v1 {
    const char* (*manifest_json)(void);
    int  (*init)(mb_ctx_v1* ctx);
    int  (*configure)(mb_ctx_v1* ctx, const char* json);
    void (*shutdown)(mb_ctx_v1* ctx);
    struct {
        /* metadata.search: query_json -> SearchResults (см. docs/addons.md §6) */
        int (*metadata_search)(mb_ctx_v1* ctx, const char* query_json, char** out_json);
        /* import.submit: params_json -> список ReleaseCard для «Добавить музыку» */
        int (*import_submit)(mb_ctx_v1* ctx, const char* params_json, char** out_json);
    } ops;
} mb_plugin_v1;

typedef const mb_plugin_v1* (*mb_plugin_entry_fn)(void);

#if defined(_WIN32)
#  define MB_PLUGIN_EXPORT __declspec(dllexport)
#else
#  define MB_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif
/* Каждый аддон экспортирует ровно эту точку входа. */
MB_PLUGIN_EXPORT const mb_plugin_v1* mb_plugin_entry(void);
#ifdef __cplusplus
}
#endif
