/* telegram_addon.cpp — bridge.telegram: доставка событий в Telegram (Bot API, HTTP).
 *
 * Музыку не скачивает и в ядро не входит: получает событие шины (listen/import/…)
 * и отправляет уведомление через Bot API. Креды приходят через configure()
 * из конфига аддона в БД (endpoint/token/chat_id) и хранятся у нас.
 */
#include <nlohmann/json.hpp>

import mb.kit;

namespace {

using nlohmann::json;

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
  "schema": 1,
  "abi": 3,
  "id": "org.musicbox.bridge.telegram",
  "name": "Telegram bridge",
  "version": "0.1.0",
  "capabilities": ["bridge.telegram"],
  "configSchema": {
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

    // {"type":"listen","activity":{...}}
    void notify(const std::string& event_json) override {
        const json event = json::parse(event_json);
        if (token_.empty() || chat_id_.empty()) {
            throw std::runtime_error("telegram token/chat_id are not configured");
        }

        std::string text = "♪ MusicBox";
        if (event.contains("activity") && event["activity"].contains("object") &&
            event["activity"]["object"].is_object()) {
            const auto& object = event["activity"]["object"];
            const std::string name = object.value("name", "");
            const std::string artist =
                object.contains("artist_credit") && object["artist_credit"].is_array() &&
                        !object["artist_credit"].empty()
                    ? object["artist_credit"][0].value("name", "")
                    : "";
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

extern "C" __attribute__((visibility("default")))
const MbPluginV1* mbPluginEntry() {
    return Mb::Bridge<TelegramBridge>::vtable();
}
