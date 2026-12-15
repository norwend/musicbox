/* mb.telegrambot.cppm — bot.telegram: инлайн-поиск треков MusicBox в Telegram.
 *
 * Пользователь пишет в любом чате `@musicbox-server-bot <запрос>` — над строкой
 * ввода появляются результаты (inline query), тап по треку присылает аудио-плашку
 * с 10-секундным превью и кнопкой «Открыть на сервере».
 *
 * Как работает:
 *   getUpdates (long-poll 25 c) → update.inline_query → GET /api/v1/search
 *   MusicBox → answerInlineQuery с InlineQueryResultAudio:
 *     audio_url = <public_url>/api/v1/tracks/<id>/preview?token=<server_token>
 *     кнопка    = <public_url>/api/v1/tracks/<id>/stream?token=<server_token>
 *
 * Транспорт к api.telegram.org и MusicBox — ABI ядра ctx.httpRequest (method/url/
 * headers/body): TLS 1.2+, SNI, проверка сертификата и таймауты — в ядре.
 *
 * Модуль примера: C-заголовок <signal.h> живёт только в GMF ниже, JSON приходит
 * из mb.kit (`export import mb.json;`); в бизнес-коде ни одной include-директивы
 * (docs/specs/modules.md MOD-2-4). Точка входа — одна строка MB_PLUGIN(TelegramBotAddon);
 * внизу: макрос из sdk/mb_kit_entry.h (его include — только в GMF, fallback
 * вместо header unit: CMake 4.5 header units не поддерживает, ADR-0013).
 */
module;

#include <signal.h>
#include <mb_kit_entry.h>

export module mb.telegrambot;

import mb.kit;

namespace {

/* Таймауты/лимиты поллинга. Транспорт — ABI ctx.httpRequest (сеть ядра: TLS, SNI, проверка сертификата, таймауты). */
constexpr int LONG_POLL_SECONDS = 25;
constexpr int RETRY_DELAY_MS = 3000;
constexpr int SEARCH_LIMIT = 10;
constexpr int HTTP_TIMEOUT_SECONDS = 60;

std::string trimTrailingSlashes(std::string value) {
    while (!value.empty() && value.back() == '/') value.pop_back();
    return value;
}

std::string urlEncode(const std::string& value) {
    std::string out;
    out.reserve(value.size());
    for (const unsigned char c : value) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            char buffer[4];
            std::snprintf(buffer, sizeof buffer, "%%%02X", c);
            out += buffer;
        }
    }
    return out;
}

std::string trim(const std::string& value) {
    std::size_t begin = 0;
    while (begin < value.size() && std::isspace(static_cast<unsigned char>(value[begin]))) ++begin;
    std::size_t end = value.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1]))) --end;
    return value.substr(begin, end - begin);
}

/* Фрагмент текста для логов/ошибок: целиком тело ответа в лог не льём. */
std::string snippet(const std::string& value, std::size_t limit = 300) {
    if (value.size() <= limit) return value;
    return value.substr(0, limit) + "...";
}

}  // namespace

/* --- аддон ----------------------------------------------------------------- */

export class TelegramBotAddon : public Mb::Addon {

private:
    /* Конфиг аддона — внутренний тип: приходит через configure(),
       отсутствующие поля сохраняют прежние значения (partial PATCH). */

    struct Config {
        std::string endpoint{"https://api.telegram.org"};  // Bot API (в тестах — stub)
        std::string token;                                 // bot token от @BotFather
        std::string server_url;                            // http://192.168.1.10:18080
        std::string server_token;                          // Bearer MusicBox
        std::string public_url;                            // публичный адрес для ссылок

        /* База для ссылок в плашке: public_url, иначе server_url. */
        std::string publicBase() const {
            return trimTrailingSlashes(public_url.empty() ? server_url : public_url);
        }
    };

    /* Конфиг приходит через configure(); отсутствующие поля сохраняют прежние
       значения — PATCH /providers/{id}/config может присылать частичный JSON. */
    static Config parseConfig(const std::string& text, const Config& previous) {
        Config cfg = previous;
        if (text.empty()) return cfg;
        json document;
        try {
            document = json::parse(text);
        } catch (const std::exception& e) {
            throw std::runtime_error("telegrambot: bad config json: " + std::string(e.what()));
        }
        if (!document.is_object()) {
            throw std::runtime_error("telegrambot: config must be a json object");
        }
        const auto take = [&document](const char* key, std::string& target) {
            if (document.contains(key) && document[key].is_string()) {
                target = document[key].get<std::string>();
            }
        };
        take("endpoint", cfg.endpoint);
        take("token", cfg.token);
        take("server_url", cfg.server_url);
        take("server_token", cfg.server_token);
        take("public_url", cfg.public_url);
        cfg.endpoint = trimTrailingSlashes(cfg.endpoint);
        cfg.server_url = trimTrailingSlashes(cfg.server_url);
        cfg.public_url = trimTrailingSlashes(cfg.public_url);
        return cfg;
    }

    /* id трека в MusicBox — число в JSON, но принимаем и строку. */
    std::string scalarId(const json& value) {
        if (value.is_string()) return value.get<std::string>();
        if (value.is_number_integer()) return std::to_string(value.get<long long>());
        if (value.is_number_unsigned()) return std::to_string(value.get<unsigned long long>());
        return {};
    }

    /* Минимальная валидация URL: транспорт ядра сам обрабатывает TLS/SNI/сертификаты. */
    bool looksLikeHttpUrl(const std::string& value) {
        return value.starts_with("http://") || value.starts_with("https://");
    }
public:
    TelegramBotAddon() = default;
    ~TelegramBotAddon() override {
        // Страховка на случай выгрузки без shutdown(): поток поллинга не должен
        // пережить .so (dlclose с живым потоком = падение).
        std::lock_guard lock(life_mu_);
        stopPollingLocked();
    }

    std::string id() const override { return "org.musicbox.telegrambot"; }

    std::string manifest() const override {
        return R"json({
  "schema": 2,
  "abi": 4,
  "id": "org.musicbox.telegrambot",
  "name": "Telegram Bot",
  "version": "0.1.0",
  "events": ["listen.play", "listen.complete", "library.imported"],
  "contributes": {},
  "formSchema": {
    "type": "object",
    "properties": {
      "token": {"type": "string", "description": "Токен бота из @BotFather"},
      "server_url": {"type": "string", "description": "Адрес MusicBox для поиска, напр. http://192.168.1.10:18080"},
      "server_token": {"type": "string", "description": "Bearer-токен MusicBox"},
      "public_url": {"type": "string", "description": "Публичный адрес сервера для ссылок (по умолчанию server_url)"},
      "endpoint": {"type": "string", "default": "https://api.telegram.org"}
    },
    "required": ["token", "server_url"]
  },
  "permissions": ["network"],
  "runtime": "shared",
  "defaultEnabled": false
})json";
    }

    void init(Mb::Ctx* ctx) override {
        Mb::Addon::init(ctx);

        // Ядро передаёт конфиг через configure() сразу после init; параметры job
        // (getParam) — запасной канал для ручного запуска/тестов.
        Config loaded = cfg_;
        const std::string config_json = param("config_json");
        if (!config_json.empty()) {
            loaded = parseConfig(config_json, loaded);
        } else {
            const auto take_param = [this](const char* key, std::string& target) {
                const std::string value = param(key);
                if (!value.empty()) target = value;
            };
            take_param("endpoint", loaded.endpoint);
            take_param("token", loaded.token);
            take_param("server_url", loaded.server_url);
            take_param("server_token", loaded.server_token);
            take_param("public_url", loaded.public_url);
        }

        std::lock_guard lock(life_mu_);
        cfg_ = std::move(loaded);
        if (cfg_.token.empty()) {
            // Лог-режим: поток не запускаем, в сеть не ходим.
            log(0, "telegrambot: no token, idle");
            return;
        }
        startPollingLocked();
    }

    void configure(const std::string& config_json) override {
        if (config_json.empty()) return;
        Config parsed = parseConfig(config_json, cfg_);

        std::lock_guard lock(life_mu_);
        cfg_ = std::move(parsed);
        // Токен/адреса могли измениться — перезапускаем поллинг с новым снимком.
        stopPollingLocked();
        if (cfg_.token.empty()) {
            log(0, "telegrambot: no token, idle");
            return;
        }
        startPollingLocked();
    }

    void shutdown() override {
        std::lock_guard lock(life_mu_);
        const bool running = worker_.joinable();
        stopPollingLocked();
        log(0, running ? "telegrambot: stopped" : "telegrambot: idle at shutdown");
    }

    /* PLUG-2/PLUG-8: события шины (listen.play/listen.complete/library.imported)
       бот не рассылает: инлайн-поиск запрашивает сам пользователь в Telegram.
       Метод зарегистрирован, чтобы события были видны в логе, когда аддон включён. */
    void onEvent(const std::string& type, const std::string& data_json) override {
        try {
            const json data = json::parse(data_json);
            if (!data.is_object()) return;
            log(0, "telegrambot: bus event '" + type + "'");
        } catch (const std::exception&) {
            log(1, "telegrambot: bad event json");
        }
    }

private:
    /* --- жизненный цикл потока (всегда под life_mu_) ---------------------- */

    void startPollingLocked() {
        if (worker_.joinable()) return;  // поллинг уже идёт
        try {
            if (!looksLikeHttpUrl(cfg_.endpoint)) {
                throw std::runtime_error("endpoint must be http(s) URL");
            }
            if (cfg_.server_url.empty()) {
                throw std::runtime_error("server_url is not configured");
            }
            if (!looksLikeHttpUrl(cfg_.server_url)) {
                throw std::runtime_error("server_url must be http(s) URL");
            }
        } catch (const std::exception& e) {
            log(2, std::string("telegrambot: cannot start polling: ") + e.what());
            return;
        }

        stop_.store(false);
        try {
            worker_ = std::thread([this, config = cfg_] { pollLoop(std::move(config)); });
        } catch (const std::exception& e) {
            log(2, std::string("telegrambot: cannot start polling thread: ") + e.what());
            return;
        }
        log(0, "telegrambot: polling started for " + cfg_.server_url +
                   (cfg_.server_token.empty() ? " (without bearer)" : " (bearer auth)"));
    }

    void stopPollingLocked() {
        stop_.store(true);
        // Собственного fd больше нет (сеть — через ядро): текущий long-poll
        // (до LONG_POLL_SECONDS) завершится сам, поток выйдет по флагу stop_.
        if (worker_.joinable()) worker_.join();
    }

    void pollLoop(Config cfg) {
        blockSigpipe();
        log(0, "telegrambot: poll loop started (getUpdates timeout=" +
                   std::to_string(LONG_POLL_SECONDS) + "s)");
        long long offset = 0;
        while (!stop_.load()) {
            try {
                const json updates = getUpdates(cfg, offset);
                for (const auto& update : updates) {
                    if (stop_.load()) break;
                    if (!update.is_object()) continue;
                    // Следующий getUpdates начинается после последнего update_id.
                    const long long update_id = update.value("update_id", 0LL);
                    if (update_id >= offset) offset = update_id + 1;
                    if (!update.contains("inline_query") || !update["inline_query"].is_object()) {
                        continue;
                    }
                    try {
                        handleInlineQuery(cfg, update["inline_query"]);
                    } catch (const std::exception& e) {
                        log(1, std::string("telegrambot: inline query failed: ") + e.what());
                    }
                }
            } catch (const std::exception& e) {
                if (stop_.load()) break;
                log(1, std::string("telegrambot: poll failed: ") + e.what());
                sleepInterruptible(RETRY_DELAY_MS);  // backoff 3 c
            }
        }
        log(0, "telegrambot: poll loop stopped");
    }

    /* --- Bot API ----------------------------------------------------------- */

    std::string callTelegram(const Config& cfg, const std::string& method,
                             const std::string& query, const std::string& body) {
        std::string url = cfg.endpoint + "/bot" + cfg.token + "/" + method;
        if (!query.empty()) url += "?" + query;
        const std::string http_method = body.empty() ? "GET" : "POST";
        const auto response =
            httpRequest(http_method, url, body, {}, HTTP_TIMEOUT_SECONDS);
        if (response.status < 200 || response.status >= 300) {
            throw std::runtime_error("telegrambot: HTTP " + std::to_string(response.status) +
                                     " from " + url + ": " + snippet(response.body));
        }
        return response.body;
    }

    static json parseTelegramResponse(const std::string& body, const std::string& method) {
        json document;
        try {
            document = json::parse(body);
        } catch (const std::exception& e) {
            throw std::runtime_error("telegrambot: " + method + ": bad json: " + e.what());
        }
        if (!document.is_object()) {
            throw std::runtime_error("telegrambot: " + method + ": unexpected response");
        }
        if (!document.value("ok", false)) {
            throw std::runtime_error("telegrambot: " + method + ": " +
                                     document.value("description", std::string("telegram api error")));
        }
        return document;
    }

    json getUpdates(const Config& cfg, long long offset) {
        const std::string query =
            "timeout=" + std::to_string(LONG_POLL_SECONDS) +
            "&offset=" + std::to_string(offset) +
            "&allowed_updates=" + urlEncode("[\"inline_query\"]");
        const std::string body = callTelegram(cfg, "getUpdates", query, "");
        const json document = parseTelegramResponse(body, "getUpdates");
        if (!document.contains("result") || !document["result"].is_array()) return json::array();
        return document["result"];
    }

    /* --- инлайн-запрос: поиск по MusicBox → answerInlineQuery -------------- */

    void handleInlineQuery(const Config& cfg, const json& query) {
        const std::string inline_id =
            query.contains("id") && query["id"].is_string() ? query["id"].get<std::string>() : "";
        if (inline_id.empty()) return;
        const std::string raw_text =
            query.contains("query") && query["query"].is_string()
                ? query["query"].get<std::string>()
                : "";
        const std::string text = trim(raw_text);
        log(0, "telegrambot: inline query '" + snippet(text, 120) + "'");

        // Пустой текст — пользователь только открыл инлайн-режим; отвечаем пустым
        // списком, чтобы UI не висел в спиннере. Ошибки поиска тоже дают пустой
        // ответ: пользователь увидит «ничего не найдено», а бот продолжит работу.
        json results = json::array();
        if (!text.empty()) {
            try {
                results = searchInlineResults(cfg, text);
            } catch (const std::exception& e) {
                log(1, std::string("telegrambot: search failed: ") + e.what());
            }
        }
        const std::size_t found = results.size();

        json payload;
        payload["inline_query_id"] = inline_id;
        payload["cache_time"] = 5;
        // Результаты персонализированы (ссылки содержат токен сервера) — не даём
        // Telegram кэшировать их между пользователями.
        payload["is_personal"] = true;
        payload["results"] = std::move(results);

        const std::string body =
            callTelegram(cfg, "answerInlineQuery", "", payload.dump());
        (void)parseTelegramResponse(body, "answerInlineQuery");
        log(0, "telegrambot: answered inline query, results=" + std::to_string(found));
    }

    json searchInlineResults(const Config& cfg, const std::string& text) {
        const std::string public_base = cfg.publicBase();
        if (public_base.empty()) {
            throw std::runtime_error("public_url/server_url is not configured");
        }
        const std::string path =
            "/api/v1/search?q=" + urlEncode(text) + "&limit=" + std::to_string(SEARCH_LIMIT);

        std::string body;
        std::vector<std::pair<std::string, std::string>> headers;
        if (!cfg.server_token.empty()) {
            headers.emplace_back("Authorization", "Bearer " + cfg.server_token);
        }
        const auto response =
            httpRequest("GET", cfg.server_url + path, "", headers, HTTP_TIMEOUT_SECONDS);
        if (response.status != 200) {
            throw std::runtime_error("MusicBox search status " + std::to_string(response.status));
        }
        body = response.body;

        json document;
        try {
            document = json::parse(body);
        } catch (const std::exception& e) {
            throw std::runtime_error("MusicBox search: bad json: " + std::string(e.what()));
        }
        if (!document.is_object() || !document.contains("items") ||
            !document["items"].is_array()) {
            throw std::runtime_error("MusicBox search: unexpected response");
        }

        json results = json::array();
        int count = 0;
        for (const auto& item : document["items"]) {
            if (count >= SEARCH_LIMIT) break;
            if (!item.is_object()) continue;
            const std::string track_id =
                scalarId(item.contains("id") ? item["id"] : json());
            if (track_id.empty()) continue;
            results.push_back(makeInlineAudio(cfg, public_base, item, track_id));
            ++count;
        }
        return results;
    }

    /* InlineQueryResultAudio: 10-секундное превью + кнопка на трек сервера. */
    static json makeInlineAudio(const Config& cfg, const std::string& public_base,
                                const json& item, const std::string& track_id) {
        const std::string token_query =
            cfg.server_token.empty() ? std::string{} : "?token=" + urlEncode(cfg.server_token);
        const std::string track_path = "/api/v1/tracks/" + urlEncode(track_id);

        const auto text_field = [&item](const char* key) {
            return item.contains(key) && item[key].is_string()
                       ? item[key].get<std::string>()
                       : std::string{};
        };
        std::string title = text_field("title");
        if (title.empty()) title = "Трек #" + track_id;
        const std::string artist = text_field("artist");
        const std::string album = text_field("album");

        json result;
        result["type"] = "audio";
        // id результата: 1..64 байта, уникален в пределах ответа.
        std::string result_id = "mb-" + track_id;
        if (result_id.size() > 64) result_id.resize(64);
        result["id"] = result_id;
        result["audio_url"] = public_base + track_path + "/preview" + token_query;
        result["title"] = title;
        if (!artist.empty()) result["performer"] = artist;
        result["caption"] = album.empty() ? "10-сек превью" : album + " · 10-сек превью";

        json button;
        button["text"] = "Открыть на сервере";
        button["url"] = public_base + track_path + "/stream" + token_query;
        result["reply_markup"]["inline_keyboard"] =
            json::array({json::array({std::move(button)})});
        return result;
    }

    /* --- служебное --------------------------------------------------------- */

    /* SIGPIPE блокируем в потоке поллинга: сеть теперь через ядро, но лишняя
       защита от сигнала не мешает (собственного сокета нет). */
    static void blockSigpipe() {
        sigset_t set;
        ::sigemptyset(&set);
        ::sigaddset(&set, SIGPIPE);
        ::pthread_sigmask(SIG_BLOCK, &set, nullptr);
    }

    void sleepInterruptible(int milliseconds) {
        constexpr int STEP_MS = 100;
        for (int waited = 0; waited < milliseconds && !stop_.load(); waited += STEP_MS) {
            std::this_thread::sleep_for(std::chrono::milliseconds(STEP_MS));
        }
    }

    Config cfg_;
    std::atomic<bool> stop_{false};
    std::mutex life_mu_;
    std::thread worker_;
};

MB_PLUGIN(TelegramBotAddon);
