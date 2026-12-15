/* mb.telegram.cppm — bridge.telegram: доставка событий в Telegram (Bot API, HTTP).
 *
 * Музыку не скачивает и в ядро не входит: получает событие шины (listen/import/…)
 * и отправляет уведомление через Bot API. Креды приходят через configure()
 * из конфига аддона в БД (endpoint/token/chat_id) и хранятся у нас.
 */

module;

#include <mb_kit_entry.h>

export module mb.telegram;

import mb.kit;

namespace {

std::string urlEncode(const std::string& value) {
    std::string out;
    for (const unsigned char c : value) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            char buf[4];
            std::snprintf(buf, sizeof buf, "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

class TelegramBridge : public Mb::Addon {
public:
    std::string id() const override { return "org.musicbox.bridge.telegram"; }

    std::string manifest() const override {
        return R"({
  "schema": 2,
  "abi": 4,
  "id": "org.musicbox.bridge.telegram",
  "name": "Telegram bridge",
  "version": "0.1.0",
  "events": ["listen.play", "listen.complete"],
  "contributes": {},
  "formSchema": {
    "type": "object",
    "properties": {
      "token": {"type": "string"},
      "chat_id": {"type": "string"},
      "endpoint": {"type": "string", "default": "https://api.telegram.org"}
    }
  },
  "permissions": ["network"],
  "runtime": "shared",
  "defaultEnabled": false
})";
    }

    // Конфиг аддона ({"endpoint","token","chat_id"}) приходит через configure()
    // и хранится у нас; пустые token/chat_id — ошибка при уведомлении.
    void configure(const std::string& config_json) override {
        if (config_json.empty()) return;
        const json config = json::parse(config_json);
        endpoint_ = config.value("endpoint", endpoint_);
        token_ = config.value("token", token_);
        chat_id_ = config.value("chat_id", chat_id_);
    }

    // PLUG-2/PLUG-8: события шины listen.play/listen.complete несут track.
    void onEvent(const std::string& type, const std::string& data_json) override {
        (void)type;
        const json event = json::parse(data_json);
        if (token_.empty() || chat_id_.empty()) {
            throw std::runtime_error("telegram token/chat_id are not configured");
        }

        std::string text = "♪ MusicBox";
        if (event.contains("track") && event["track"].is_object()) {
            const auto& track = event["track"];
            const std::string name = track.value("title", "");
            const std::string artist = track.value("artist", "");
            if (!name.empty()) text += ": " + name;
            if (!artist.empty()) text += " — " + artist;
        }

        const std::string url = endpoint_ + "/bot" + token_ + "/sendMessage?chat_id=" +
                                urlEncode(chat_id_) + "&text=" + urlEncode(text);
        const auto response = httpGet(url, "MusicBox/0.1");
        if (response.status != 200) {
            throw std::runtime_error("telegram status " + std::to_string(response.status));
        }
    }

private:
    std::string endpoint_{"https://api.telegram.org"};
    std::string token_;
    std::string chat_id_;
};

}  // namespace

MB_PLUGIN(TelegramBridge);
