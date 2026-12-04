/* mb.plugin.cppm — SDK аддонов MusicBox, ABI v1.
 *
 * Обычный именованный модуль: без C-заголовка, без фасада, без макросов.
 * Правила границы (docs/addons.md §4):
 *   - через неё не ходят STL-объекты и исключения — только POD-типы и C-строки;
 *   - память, которую аддон вернул через char**, освобождает вызывающий (free());
 *   - C-линковка — только у точки входа mbPluginEntry (иначе dlsym не найдёт символ);
 *   - visibility-атрибут пишется прямо в коде (сервер — Linux, макрос не нужен).
 */
export module mb.plugin;

export inline constexpr int mb_plugin_abi = 1;

export struct MbCtxV1 {
    void* user_data;
    void (*log)(MbCtxV1* ctx, int level, const char* msg);   /* 0=info 1=warn 2=error */
    int (*jsonEmit)(MbCtxV1* ctx, const char* json);        /* событие в mb.events */
    const char* (*getParam)(MbCtxV1* ctx, const char* key); /* параметр job (nullptr если нет) */
};

export struct MbPluginV1 {
    const char* (*manifestJson)(void);
    int (*init)(MbCtxV1* ctx);
    int (*configure)(MbCtxV1* ctx, const char* json);
    void (*shutdown)(MbCtxV1* ctx);
    struct {
        /* metadata.search: query_json -> SearchResults (docs/addons.md §6) */
        int (*metadataSearch)(MbCtxV1* ctx, const char* query_json, char** out_json);
        /* import.submit: params_json -> список ReleaseCard для «Добавить музыку» */
        int (*importSubmit)(MbCtxV1* ctx, const char* params_json, char** out_json);
    } ops;
};

export using MbPluginEntryFn = const MbPluginV1* (*)(void);

export {
    extern "C" const MbPluginV1* mbPluginEntry(void);
}
