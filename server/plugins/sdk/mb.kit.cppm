/* mb.kit.cppm — эргономичный слой SDK для авторов аддонов.
 *
 * ABI остаётся из `mb.plugin` (C-граница, extern "C" точка входа); здесь — C++-удобства:
 *   - автор наследуется от Mb::Addon и переопределяет нужные методы (std::string, JSON);
 *   - исключения не пересекают границу — мост Mb::Bridge ловит и превращает в коды ошибок;
 *   - память (malloc/free для char**) — за мостом;
 *   - `export import std;` — аддону достаточно одного `import mb.kit;`.
 */
export module mb.kit;

export import mb.plugin;
export import std;

export namespace Mb {

/* То, что аддон вернул через char**, освобождает вызывающий — мост делает это за автора. */
inline char* take(std::string s) {
    auto* p = static_cast<char*>(std::malloc(s.size() + 1));
    if (p) std::memcpy(p, s.c_str(), s.size() + 1);
    return p;
}

/* Базовый класс аддона: переопределяете то, что нужно. Пустая строка = пустой результат. */
class Addon {
public:
    virtual ~Addon() = default;

    virtual std::string id() const = 0;                 /* для логов */
    virtual std::string manifest() const { return "{}"; } /* JSON-манифест §3 */

    virtual void init(MbCtxV1* ctx) { ctx_ = ctx; }
    virtual void configure(const std::string& config_json) { (void)config_json; }
    virtual void shutdown() {}

    virtual std::string metadataSearch(const std::string& query_json) { (void)query_json; return {}; }
    virtual std::string importSubmit(const std::string& params_json) { (void)params_json; return {}; }

public:
    /* Вспомогательные методы (используются и аддоном, и мостом): */
    void log(int level, const std::string& msg) {
        if (ctx_ && ctx_->log) ctx_->log(ctx_, level, msg.c_str());
    }
    void emit(const std::string& json) {
        if (ctx_ && ctx_->jsonEmit) ctx_->jsonEmit(ctx_, json.c_str());
    }
    std::string param(const std::string& key) {
        if (!ctx_ || !ctx_->getParam) return {};
        const char* v = ctx_->getParam(ctx_, key.c_str());
        return v ? std::string(v) : std::string{};
    }

protected:
    MbCtxV1* ctx_ = nullptr;
};

/* Мост класс → vtable. Всё, что бросает исключение, конвертируется в код ошибки + лог. */
template<class T>
class Bridge {
    static T& instance() { static T t; return t; }

    static int report(const char* what) {
        instance().log(2, std::string("exception: ") + what);
        return -3;
    }

    static const char* manifestCb() {
        static std::string s;
        try { s = instance().manifest(); } catch (...) { s = "{}"; }
        return s.c_str();
    }

    static int initCb(MbCtxV1* ctx) {
        try { instance().init(ctx); return 0; }
        catch (const std::exception& e) { return report(e.what()); }
        catch (...) { return report("unknown error"); }
    }

    static int configureCb(MbCtxV1* ctx, const char* json) {
        (void)ctx;
        try { instance().configure(json ? json : ""); return 0; }
        catch (const std::exception& e) { return report(e.what()); }
        catch (...) { return report("unknown error"); }
    }

    static void shutdownCb(MbCtxV1* ctx) {
        (void)ctx;
        try { instance().shutdown(); } catch (...) {}
    }

    static int searchCb(MbCtxV1* ctx, const char* query, char** out) {
        (void)ctx;
        if (!out) return -1;
        *out = nullptr;
        try {
            std::string r = instance().metadataSearch(query ? query : "");
            if (!r.empty()) *out = take(std::move(r));
            return 0;   /* пустой результат — штатно */
        }
        catch (const std::exception& e) { return report(e.what()); }
        catch (...) { return report("unknown error"); }
    }

    static int importCb(MbCtxV1* ctx, const char* params, char** out) {
        (void)ctx;
        if (!out) return -1;
        *out = nullptr;
        try {
            std::string r = instance().importSubmit(params ? params : "");
            if (!r.empty()) *out = take(std::move(r));
            return 0;
        }
        catch (const std::exception& e) { return report(e.what()); }
        catch (...) { return report("unknown error"); }
    }

public:
    static const MbPluginV1* vtable() {
        static const MbPluginV1 v{manifestCb, initCb, configureCb, shutdownCb,
                                    {searchCb, importCb}};
        return &v;
    }
};

}  // namespace mb
