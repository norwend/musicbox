/* mb.plugin.cppm — SDK аддонов MusicBox, ABI v4 (docs/specs/plugins-v4.md PLUG-7).
 *
 * Обычный именованный модуль: без C-заголовка, без фасада, без макросов.
 * Правила границы:
 *   - через неё не ходят STL-объекты и исключения — только POD-типы и C-строки;
 *   - строки, отданные аддоном через char**, освобождает вызывающий (free());
 *   - строки, отданные ядром через колбэки (httpGet body/err), освобождает аддон (free());
 *   - ошибки — коды возврата + текст в char** err;
 *   - C-линковка — только у точки входа mbPluginEntry (иначе dlsym не найдёт символ).
 *
 * PLUG-3: ABI-колбэк event() вызывается ЯДРОМ СИНХРОННО в потоке публикатора.
 * Колбэк обязан вернуться менее чем за 1 секунду; сеть — только через httpGet/
 * httpRequest (короткие запросы), долгую работу — в фоновый поток аддона или job.
 * Превышение — не падение, ядро пишет в лог `[warn] plugins: <id> event <type> slow`.
 */
module;

#include <cstddef>

export module mb.plugin;

export inline constexpr int mb_plugin_abi = 4;  // PLUG-7: ABI v4 (события + точки расширения)

export struct MbCtxV1 {
    void* user_data;
    /* Сеть для аддона: выполняет GET, возвращает 0 и malloc-тело (освобождает аддон)
       либо -1 и malloc-текст ошибки в err. */
    int (*httpGet)(MbCtxV1* ctx, const char* url, const char* user_agent,
                   char** body, size_t* body_len, int* status, char** err);
    /* Общий HTTP-запрос: method, url, headers_json (JSON-объект "Name":"value"),
       body (body_len байт), timeout_seconds. Возвращает 0 + malloc-тело/status
       либо -1 + malloc-err. Тело/err освобождает аддон (free). */
    int (*httpRequest)(MbCtxV1* ctx, const char* method, const char* url,
                       const char* headers_json, const char* body, size_t body_len,
                       int timeout_seconds,
                       char** out_body, size_t* out_body_len, int* status, char** err);
    void (*log)(MbCtxV1* ctx, int level, const char* msg);   /* 0=info 1=warn 2=error */
    int (*jsonEmit)(MbCtxV1* ctx, const char* json);         /* событие в mb.events */
    const char* (*getParam)(MbCtxV1* ctx, const char* key);  /* параметр job (nullptr если нет) */
};

/* v4: манифест schema 2, подписки на события шины и вклад в точки расширения.
 * Порядок полей фиксирован (PLUG-7); старые scrobble/recommend/notify удалены. */
export struct MbPluginV2 {
    int (*manifest)(char** out_json);                     /* манифест schema 2 */
    int (*init)(MbCtxV1* ctx);
    int (*configure)(const char* config_json);
    void (*shutdown)(void);
    /* прежние конвейеры (metadata.lookup/artwork/lyrics, import.source) */
    int (*metadataSearch)(const char* q, char** out, char** err);
    int (*metadataFetch)(const char* mbids, char** out, char** err);
    int (*importSubmit)(const char* params, const char* staging, char** out, char** err);
    /* НОВОЕ (PLUG-2…PLUG-6): события и точки расширения */
    int (*event)(const char* type, const char* data_json, char** err);      /* PLUG-3 */
    int (*feed)(const char* query_json, char** out, char** err);            /* PLUG-4 */
    int (*trackMenu)(const char* track_json, char** out, char** err);       /* PLUG-5 */
    int (*profileMenu)(char** out, char** err);                             /* PLUG-6 */
    int (*serverMenu)(char** out, char** err);                              /* PLUG-6 */
    int (*action)(const char* action_id, const char* payload_json, char** out, char** err);
};

export using MbPluginEntryFn = const MbPluginV2* (*)(void);

export {
    extern "C" const MbPluginV2* mbPluginEntry(void);   /* C-линковка — только здесь */
}
