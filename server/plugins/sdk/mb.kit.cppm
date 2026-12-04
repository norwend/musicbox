/* mb.kit.cppm — эргономичный слой SDK для авторов аддонов.
 *
 * ABI остаётся из `mb.plugin` (C-граница, extern "C" точка входа); здесь — C++-удобства:
 *   - автор наследуется от mb::addon и переопределяет нужные методы (std::string, JSON);
 *   - исключения не пересекают границу — мост mb::bridge ловит и превращает в коды ошибок;
 *   - память (malloc/free для char**) — за мостом;
 *   - `export import std;` — аддону достаточно одного `import mb.kit;`.
 */
export module mb.kit;

export import mb.plugin;
export import std;

export namespace mb {

/* То, что аддон вернул через char**, освобождает вызывающий — мост делает это за автора. */
inline char* take(std::string s) {
    auto* p = static_cast<char*>(std::malloc(s.size() + 1));
    if (p) std::memcpy(p, s.c_str(), s.size() + 1);
    return p;
}

/* Базовый класс аддона: переопределяете то, что нужно. Пустая строка = пустой результат. */
class addon {
public:
    virtual ~addon() = default;

    virtual std::string id() const = 0;                 /* для логов */
    virtual std::string manifest() const { return "{}"; } /* JSON-манифест §3 */

    virtual void init(mb_ctx_v1* ctx) { ctx_ = ctx; }
    virtual void configure(const std::string& config_json) { (void)config_json; }
    virtual void shutdown() {}

    virtual std::string metadata_search(const std::string& query_json) { (void)query_json; return {}; }
    virtual std::string import_submit(const std::string& params_json) { (void)params_json; return {}; }

public:
    /* Вспомогательные методы (используются и аддоном, и мостом): */
    void log(int level, const std::string& msg) {
        if (ctx_ && ctx_->log) ctx_->log(ctx_, level, msg.c_str());
    }
    void emit(const std::string& json) {
        if (ctx_ && ctx_->json_emit) ctx_->json_emit(ctx_, json.c_str());
    }
    std::string param(const std::string& key) {
        if (!ctx_ || !ctx_->get_param) return {};
        const char* v = ctx_->get_param(ctx_, key.c_str());
        return v ? std::string(v) : std::string{};
    }

protected:
    mb_ctx_v1* ctx_ = nullptr;
};

/* Мост класс → vtable. Всё, что бросает исключение, конвертируется в код ошибки + лог. */
template<class T>
class bridge {
    static T& instance() { static T t; return t; }

    static int report(const char* what) {
        instance().log(2, std::string("exception: ") + what);
        return -3;
    }

    static const char* manifest_c() {
        static std::string s;
        try { s = instance().manifest(); } catch (...) { s = "{}"; }
        return s.c_str();
    }

    static int init_c(mb_ctx_v1* ctx) {
        try { instance().init(ctx); return 0; }
        catch (const std::exception& e) { return report(e.what()); }
        catch (...) { return report("unknown error"); }
    }

    static int configure_c(mb_ctx_v1* ctx, const char* json) {
        try { instance().configure(json ? json : ""); return 0; }
        catch (const std::exception& e) { return report(e.what()); }
        catch (...) { return report("unknown error"); }
    }

    static void shutdown_c(mb_ctx_v1* ctx) {
        (void)ctx;
        try { instance().shutdown(); } catch (...) {}
    }

    static int search_c(mb_ctx_v1* ctx, const char* query, char** out) {
        (void)ctx;
        if (!out) return -1;
        *out = nullptr;
        try {
            std::string r = instance().metadata_search(query ? query : "");
            if (!r.empty()) *out = take(std::move(r));
            return 0;   /* пустой результат — штатно */
        }
        catch (const std::exception& e) { return report(e.what()); }
        catch (...) { return report("unknown error"); }
    }

    static int import_c(mb_ctx_v1* ctx, const char* params, char** out) {
        (void)ctx;
        if (!out) return -1;
        *out = nullptr;
        try {
            std::string r = instance().import_submit(params ? params : "");
            if (!r.empty()) *out = take(std::move(r));
            return 0;
        }
        catch (const std::exception& e) { return report(e.what()); }
        catch (...) { return report("unknown error"); }
    }

public:
    static const mb_plugin_v1* vtable() {
        static const mb_plugin_v1 v{manifest_c, init_c, configure_c, shutdown_c,
                                    {search_c, import_c}};
        return &v;
    }
};

}  // namespace mb
