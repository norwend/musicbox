/* xmpp_addon.cpp — bridge.xmpp: публикация «сейчас играет» как XEP-0118 user-tune.
 *
 * Собирает stanza <iq><pubsub><publish node='.../tune'>… и, при отсутствии сетевого
 * транспорта, пишет её в лог (testable). Полноценный TCP+TLS+SASL транспорт —
 * отдельная задача (нужен живой Jabber-сервер); интерфейс и формат stanza — здесь.
 */
#include <nlohmann/json.hpp>

import mb.kit;

namespace {

using nlohmann::json;

std::string xmlEscape(const std::string& value) {
    std::string out;
    for (const char c : value) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out.push_back(c);
        }
    }
    return out;
}

class XmppBridge : public Mb::Addon {
public:
    std::string id() const override { return "org.musicbox.bridge.xmpp"; }

    std::string manifest() const override {
        return R"({
  "schema": 1,
  "id": "org.musicbox.bridge.xmpp",
  "name": "XMPP bridge",
  "version": "0.1.0",
  "capabilities": ["bridge.xmpp"],
  "configSchema": {
    "type": "object",
    "properties": {
      "jid": {"type": "string"},
      "password": {"type": "string"},
      "host": {"type": "string"}
    }
  },
  "permissions": ["network"],
  "runtime": "shared",
  "defaultEnabled": false
})";
    }

    // {"type":"listen","activity":{...},"credentials":{"xmpp":{jid,password,host}}}
    void notify(const std::string& event_json) override {
        const json event = json::parse(event_json);
        std::string artist;
        std::string title;
        if (event.contains("activity") && event["activity"].contains("object") &&
            event["activity"]["object"].is_object()) {
            const auto& object = event["activity"]["object"];
            title = object.value("name", "");
            if (object.contains("artist_credit") && object["artist_credit"].is_array() &&
                !object["artist_credit"].empty()) {
                artist = object["artist_credit"][0].value("name", "");
            }
        }
        if (title.empty()) return;

        std::string stanza =
            "<iq type='set' id='tune1'>"
            "<pubsub xmlns='http://jabber.org/protocol/pubsub'>"
            "<publish node='http://jabber.org/protocol/tune'><item>"
            "<tune xmlns='http://jabber.org/protocol/tune'>";
        if (!artist.empty()) stanza += "<artist>" + xmlEscape(artist) + "</artist>";
        stanza += "<title>" + xmlEscape(title) + "</title>";
        stanza += "</tune></item></publish></pubsub></iq>";

        // Транспорт (TCP+TLS+SASL PLAIN) — TODO; пока stanza уходит в лог ядра.
        log(0, "xmpp tune: " + stanza);
    }
};

}  // namespace

extern "C" __attribute__((visibility("default")))
const MbPluginV1* mbPluginEntry() {
    return Mb::Bridge<XmppBridge>::vtable();
}
