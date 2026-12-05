/* mb.plugin.cppm — SDK аддонов MusicBox, ABI (целевой из docs/addons.md §4).
 *
 * Обычный именованный модуль: без C-заголовка, без фасада, без макросов.
 * Правила границы:
 *   - через неё не ходят STL-объекты и исключения — только POD-типы и C-строки;
 *   - строки, отданные аддоном через char**, освобождает вызывающий (free());
 *   - строки, отданные ядром через колбэки (httpGet body/err), освобождает аддон (free());
 *   - ошибки — коды возврата + текст в char** err;
 *   - C-линковка — только у точки входа mbPluginEntry (иначе dlsym не найдёт символ).
 */
module;

#include <cstddef>

export module mb.plugin;

export inline constexpr int mb_plugin_abi = 3;  // v1 ревизован до внешних потребителей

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

export struct MbPluginV1 {
    const char* (*manifestJson)(void);                     /* манифест §3 */
    int (*init)(MbCtxV1* ctx);                             /* 0 = ok */
    int (*configure)(MbCtxV1* ctx, const char* json);      /* конфиг из БД */
    void (*shutdown)(MbCtxV1* ctx);
    /* операции по capabilities — таблица колбэков: */
    struct {
        /* metadata.search: query_json -> SearchResults (docs/addons.md §6) */
        int (*metadataSearch)(MbCtxV1* ctx, const char* query_json, char** out_json, char** err);
        /* metadata.fetch: mbids_json ({"recordings":[...]}) -> детальные метаданные */
        int (*metadataFetch)(MbCtxV1* ctx, const char* mbids_json, char** out_json, char** err);
        /* import.submit: params_json + staging_dir -> JSON-описание задачи импорта */
        int (*importSubmit)(MbCtxV1* ctx, const char* params_json, const char* staging_dir,
                            char** job_json, char** err);
        /* last.fm (фаза 4): скробблинг события воспроизведения */
        int (*scrobble)(MbCtxV1* ctx, const char* event_json, char** err);
        /* last.fm (фаза 4): рекомендации -> RecommendationCard[] */
        int (*recommend)(MbCtxV1* ctx, const char* query_json, char** cards_json, char** err);
        /* bridge: событие шины mb.events (listen/import/...) -> внешняя система */
        int (*notify)(MbCtxV1* ctx, const char* event_json, char** err);
    } ops;
};

export using MbPluginEntryFn = const MbPluginV1* (*)(void);

export {
    extern "C" const MbPluginV1* mbPluginEntry(void);   /* C-линковка — только здесь */
}
