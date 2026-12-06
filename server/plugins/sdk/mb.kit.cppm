/* mb.kit.cppm — эргономичный слой SDK для авторов аддонов.
 *
 * ABI — в `mb.plugin` (C-граница, extern "C" точка входа); здесь — C++-удобства:
 *   - автор наследуется от Mb::Addon и переопределяет нужные методы (std::string, JSON);
 *   - исключения не пересекают границу — мост Mb::Bridge ловит, пишет текст в err и коды;
 *   - память (malloc/free для char**) — за мостом;
 *   - `export import std;` и `export import mb.json;` — аддону достаточно
 *     одного `import mb.kit;`, чтобы получить и std, и имя `json`.
 */
export module mb.kit;

export import mb.plugin;
export import mb.json;
export import std;

export namespace Mb {

/* Псевдоним ABI-контекста для авторского кода: переопределение init() и доступ
   к ctx без C-имени MbCtxV1 — у автора аддона нулевой C-код (MOD-3). */
using Ctx = MbCtxV1;

/* MD5-хэш строки в hex, строчными буквами — для подписей last.fm (api_sig)
   и других legacy-API. Реализация — implementation unit `host/mb.kit_host.cpp`
   (OpenSSL в GMF): её линкует только тот аддон, которому нужен md5; остальным
   примерам OpenSSL не нужен. */
std::string kitMd5Hex(std::string_view input);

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

    virtual std::string id() const = 0;                    /* для логов */
    virtual std::string manifest() const { return "{}"; }  /* JSON-манифест §3 */

    virtual void init(MbCtxV1* ctx) { ctx_ = ctx; }
    virtual void configure(const std::string& config_json) { (void)config_json; }
    virtual void shutdown() {}

    virtual std::string metadataSearch(const std::string& query_json) {
        (void)query_json;
        return {};
    }
    virtual std::string metadataFetch(const std::string& mbids_json) {
        (void)mbids_json;
        return {};
    }
    virtual std::string importSubmit(const std::string& params_json, const std::string& staging_dir) {
        (void)params_json;
        (void)staging_dir;
        return {};
    }
    virtual void scrobble(const std::string& event_json) { (void)event_json; }
    virtual void notify(const std::string& event_json) { (void)event_json; }
    virtual std::string recommend(const std::string& query_json) {
        (void)query_json;
        return {};
    }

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

    /* Сеть через ядро (колбэк httpGet); бросает std::runtime_error при ошибке. */
    struct HttpResult {
        int status = 0;
        std::string body;
    };
    HttpResult httpGet(const std::string& url, const std::string& user_agent = {}) {
        if (!ctx_ || !ctx_->httpGet) throw std::runtime_error("no network in addon ctx");
        char* body = nullptr;
        std::size_t body_len = 0;
        int status = 0;
        char* err = nullptr;
        const int rc = ctx_->httpGet(ctx_, url.c_str(),
                                     user_agent.empty() ? nullptr : user_agent.c_str(),
                                     &body, &body_len, &status, &err);
        if (rc != 0 || !body) {
            const std::string message = err ? err : "httpGet failed rc=" + std::to_string(rc);
            if (err) std::free(err);
            throw std::runtime_error(message);
        }
        HttpResult result{status, std::string(body, body_len)};
        std::free(body);
        if (err) std::free(err);
        return result;
    }

    /* Общий HTTP-запрос через ядро (метод/url/заголовки/тело) — без собственного
       TLS в аддоне. Бросает std::runtime_error при сетевой ошибке. */
    struct HttpRequestResult {
        int status = 0;
        std::string body;
    };
    HttpRequestResult httpRequest(const std::string& method, const std::string& url,
                                  const std::string& body = {},
                                  const std::vector<std::pair<std::string, std::string>>& headers = {},
                                  int timeout_seconds = 60) {
        if (!ctx_ || !ctx_->httpRequest) throw std::runtime_error("no network in addon ctx");
        std::string headers_json = "{}";
        if (!headers.empty()) {
            std::string out = "{";
            for (std::size_t i = 0; i < headers.size(); ++i) {
                if (i) out += ',';
                out += '"';
                out += escapeJson(headers[i].first);
                out += "\":\"";
                out += escapeJson(headers[i].second);
                out += '"';
            }
            out += '}';
            headers_json = std::move(out);
        }
        char* out_body = nullptr;
        std::size_t out_len = 0;
        int status = 0;
        char* err = nullptr;
        const int rc = ctx_->httpRequest(ctx_, method.c_str(), url.c_str(), headers_json.c_str(),
                                         body.empty() ? nullptr : body.data(), body.size(),
                                         timeout_seconds, &out_body, &out_len, &status, &err);
        if (rc != 0) {
            const std::string message = err ? err : "httpRequest failed rc=" + std::to_string(rc);
            if (err) std::free(err);
            throw std::runtime_error(message);
        }
        HttpRequestResult result{status, out_body ? std::string(out_body, out_len) : std::string{}};
        if (out_body) std::free(out_body);
        if (err) std::free(err);
        return result;
    }

protected:
    MbCtxV1* ctx_ = nullptr;

private:
    static std::string escapeJson(const std::string& value) {
        std::string out;
        for (const char c : value) {
            if (c == '"' || c == '\\') out.push_back('\\');
            out.push_back(c);
        }
        return out;
    }
};

/* Мост класс → vtable: исключения конвертируются в коды + текст err. */
template <class T>
class Bridge {
    static T& instance() { static T t; return t; }

    static int report(const char* what, char** err) {
        instance().log(2, std::string("exception: ") + what);
        if (err) *err = take(what);
        return -3;
    }

    static const char* manifestCb() {
        static std::string s;
        try { s = instance().manifest(); } catch (...) { s = "{}"; }
        return s.c_str();
    }

    static int initCb(MbCtxV1* ctx) {
        try { instance().init(ctx); return 0; }
        catch (const std::exception& e) { return report(e.what(), nullptr); }
        catch (...) { return report("unknown error", nullptr); }
    }

    static int configureCb(MbCtxV1* ctx, const char* json) {
        (void)ctx;
        try { instance().configure(json ? json : ""); return 0; }
        catch (const std::exception& e) { return report(e.what(), nullptr); }
        catch (...) { return report("unknown error", nullptr); }
    }

    static void shutdownCb(MbCtxV1* ctx) {
        (void)ctx;
        try { instance().shutdown(); } catch (...) {}
    }

    static int searchCb(MbCtxV1* ctx, const char* query, char** out, char** err) {
        (void)ctx;
        if (!out) return -1;
        *out = nullptr;
        try {
            std::string r = instance().metadataSearch(query ? query : "");
            if (!r.empty()) *out = take(std::move(r));
            return 0;   /* пустой результат — штатно */
        }
        catch (const std::exception& e) { return report(e.what(), err); }
        catch (...) { return report("unknown error", err); }
    }

    static int fetchCb(MbCtxV1* ctx, const char* mbids, char** out, char** err) {
        (void)ctx;
        if (!out) return -1;
        *out = nullptr;
        try {
            std::string r = instance().metadataFetch(mbids ? mbids : "");
            if (!r.empty()) *out = take(std::move(r));
            return 0;
        }
        catch (const std::exception& e) { return report(e.what(), err); }
        catch (...) { return report("unknown error", err); }
    }

    static int importCb(MbCtxV1* ctx, const char* params, const char* staging,
                        char** out, char** err) {
        (void)ctx;
        if (!out) return -1;
        *out = nullptr;
        try {
            std::string r = instance().importSubmit(params ? params : "", staging ? staging : "");
            if (!r.empty()) *out = take(std::move(r));
            return 0;
        }
        catch (const std::exception& e) { return report(e.what(), err); }
        catch (...) { return report("unknown error", err); }
    }

    static int scrobbleCb(MbCtxV1* ctx, const char* event, char** err) {
        (void)ctx;
        try { instance().scrobble(event ? event : ""); return 0; }
        catch (const std::exception& e) { return report(e.what(), err); }
        catch (...) { return report("unknown error", err); }
    }

    static int notifyCb(MbCtxV1* ctx, const char* event, char** err) {
        (void)ctx;
        try {
            instance().notify(event ? event : "");
            return 0;
        } catch (const std::exception& e) {
            return report(e.what(), err);
        } catch (...) {
            return report("unknown error", err);
        }
    }

    static int recommendCb(MbCtxV1* ctx, const char* query, char** out, char** err) {
        (void)ctx;
        if (!out) return -1;
        *out = nullptr;
        try {
            std::string r = instance().recommend(query ? query : "");
            if (!r.empty()) *out = take(std::move(r));
            return 0;
        }
        catch (const std::exception& e) { return report(e.what(), err); }
        catch (...) { return report("unknown error", err); }
    }

public:
    static const MbPluginV1* vtable() {
        static const MbPluginV1 v{manifestCb, initCb, configureCb, shutdownCb,
                                  {searchCb, fetchCb, importCb, scrobbleCb, recommendCb, notifyCb}};
        return &v;
    }
};

}  // namespace Mb
