/* telegram_addon.cpp — bridge.telegram: доставка событий в Telegram (Bot API, HTTP).
 *
 * Музыку не скачивает и в ядро не входит: получает событие шины (listen/import/…)
 * и отправляет уведомление через Bot API. Креды приходят из ядра в событии.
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

    // {"type":"listen","activity":{...},"credentials":{endpoint,token,chat_id}}
    void notify(const std::string& event_json) override {
        const json event = json::parse(event_json);
        const json credentials = event.value("credentials", json::object());
        const std::string endpoint =
            credentials.value("endpoint", "https://api.telegram.org");
        const std::string token = credentials.value("token", "");
        const std::string chat_id = credentials.value("chat_id", "");
        if (token.empty() || chat_id.empty()) {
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

        const std::string url = endpoint + "/bot" + token + "/sendMessage?chat_id=" +
                                urlEncode(chat_id) + "&text=" + urlEncode(text);
        const auto response = httpGet(url, "MusicBox/0.1");
        if (response.status != 200) {
            throw std::runtime_error("telegram status " + std::to_string(response.status));
        }
    }
};

}  // namespace

extern "C" __attribute__((visibility("default")))
const MbPluginV1* mbPluginEntry() {
    return Mb::Bridge<TelegramBridge>::vtable();
}
