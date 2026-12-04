/* mb.plugin.cppm — SDK аддонов MusicBox, ABI v1.
 *
 * Обычный именованный модуль: без C-заголовка, без фасада, без макросов.
 * Правила границы (docs/addons.md §4):
 *   - через неё не ходят STL-объекты и исключения — только POD-типы и C-строки;
 *   - память, которую аддон вернул через char**, освобождает вызывающий (free());
 *   - C-линковка — только у точки входа mb_plugin_entry (иначе dlsym не найдёт символ);
 *   - visibility-атрибут пишется прямо в коде (сервер — Linux, макрос не нужен).
 */
export module mb.plugin;

export inline constexpr int mb_plugin_abi = 1;

export struct mb_ctx_v1 {
    void* user_data;
    void (*log)(mb_ctx_v1* ctx, int level, const char* msg);   /* 0=info 1=warn 2=error */
    int (*json_emit)(mb_ctx_v1* ctx, const char* json);        /* событие в mb.events */
    const char* (*get_param)(mb_ctx_v1* ctx, const char* key); /* параметр job (nullptr если нет) */
};

export struct mb_plugin_v1 {
    const char* (*manifest_json)(void);
    int (*init)(mb_ctx_v1* ctx);
    int (*configure)(mb_ctx_v1* ctx, const char* json);
    void (*shutdown)(mb_ctx_v1* ctx);
    struct {
        /* metadata.search: query_json -> SearchResults (docs/addons.md §6) */
        int (*metadata_search)(mb_ctx_v1* ctx, const char* query_json, char** out_json);
        /* import.submit: params_json -> список ReleaseCard для «Добавить музыку» */
        int (*import_submit)(mb_ctx_v1* ctx, const char* params_json, char** out_json);
    } ops;
};

export using mb_plugin_entry_fn = const mb_plugin_v1* (*)(void);

export {
    extern "C" const mb_plugin_v1* mb_plugin_entry(void);
}
