/* lastfm_addon.cpp — последняя миля: скробблинг и рекомендации last.fm.
 *
 * scrobble: track.scrobble с подписью api_sig (MD5 от отсортированных параметров + secret).
 * recommend: track.getSimilar (read-метод, нужен только api_key).
 * Креды приходят из ядра в JSON (endpoint/api_key/api_secret/session).
 */
#include <nlohmann/json.hpp>
#include <openssl/evp.h>

import mb.kit;

namespace {

using nlohmann::json;

std::string md5Hex(const std::string& value) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    EVP_Digest(value.data(), value.size(), digest, &length, EVP_md5(), nullptr);
    std::string hex;
    for (unsigned i = 0; i < length; ++i) {
        char buf[3];
        std::snprintf(buf, sizeof buf, "%02x", digest[i]);
        hex += buf;
    }
    return hex;
}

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

class LastfmAddon : public Mb::Addon {
public:
    std::string id() const override { return "org.musicbox.lastfm"; }

    std::string manifest() const override {
        return R"({
  "schema": 1,
  "id": "org.musicbox.lastfm",
  "name": "last.fm",
  "version": "0.1.0",
  "capabilities": ["scrobble", "recommend"],
  "configSchema": {
    "type": "object",
    "properties": {
      "api_key": {"type": "string"},
      "api_secret": {"type": "string"},
      "session": {"type": "string"},
      "endpoint": {"type": "string", "default": "https://ws.audioscrobbler.com"}
    }
  },
  "permissions": ["network"],
  "runtime": "shared",
  "defaultEnabled": false
})";
    }

    // event_json: {"track":{title,artist,album}, "timestamp":..., "credentials":{...}}
    void scrobble(const std::string& event_json) override {
        const json event = json::parse(event_json);
        const json credentials = event.value("credentials", json::object());
        const std::string endpoint =
            credentials.value("endpoint", "https://ws.audioscrobbler.com");
        const std::string api_key = credentials.value("api_key", "");
        const std::string api_secret = credentials.value("api_secret", "");
        const std::string session = credentials.value("session", "");
        if (api_key.empty() || api_secret.empty() || session.empty()) {
            throw std::runtime_error("last.fm credentials are not configured");
        }
        const auto& track = event.at("track");
        const std::string artist = track.value("artist", "");
        const std::string title = track.value("title", "");
        if (artist.empty() || title.empty()) throw std::runtime_error("track has no artist/title");

        std::map<std::string, std::string> params{{"method", "track.scrobble"},
                                                  {"artist", artist},
                                                  {"track", title},
                                                  {"timestamp", std::to_string(event.value("timestamp", 0))},
                                                  {"api_key", api_key},
                                                  {"sk", session},
                                                  {"format", "json"}};
        std::string signature_base;
        std::string query;
        for (const auto& [name, value] : params) {
            signature_base += name + value;
            if (!query.empty()) query += "&";
            query += urlEncode(name) + "=" + urlEncode(value);
        }
        const std::string api_sig = md5Hex(signature_base + api_secret);

        const auto response =
            httpGet(endpoint + "/2.0/?" + query + "&api_sig=" + api_sig, "MusicBox/0.1");
        if (response.status != 200) {
            throw std::runtime_error("last.fm status " + std::to_string(response.status));
        }
        const json document = json::parse(response.body);
        if (document.contains("error")) {
            throw std::runtime_error("last.fm error: " + document.value("message", "unknown"));
        }
    }

    // query_json: {"track":{artist,title}, "limit":N, "credentials":{api_key,endpoint}}
    std::string recommend(const std::string& query_json) override {
        const json request = json::parse(query_json);
        const json credentials = request.value("credentials", json::object());
        const std::string endpoint =
            credentials.value("endpoint", "https://ws.audioscrobbler.com");
        const std::string api_key = credentials.value("api_key", "");
        if (api_key.empty()) throw std::runtime_error("last.fm api_key is not configured");
        const auto& track = request.value("track", json::object());
        const std::string artist = track.value("artist", "");
        const std::string title = track.value("title", "");
        if (artist.empty() || title.empty()) throw std::runtime_error("seed track is required");

        const std::string url = endpoint + "/2.0/?method=track.getSimilar&artist=" +
                                urlEncode(artist) + "&track=" + urlEncode(title) +
                                "&api_key=" + urlEncode(api_key) + "&format=json&limit=" +
                                std::to_string(request.value("limit", 5));
        const auto response = httpGet(url, "MusicBox/0.1");
        if (response.status != 200) {
            throw std::runtime_error("last.fm status " + std::to_string(response.status));
        }
        const json document = json::parse(response.body);
        json cards = json::array();
        if (document.contains("similartracks") &&
            document["similartracks"].contains("track") &&
            document["similartracks"]["track"].is_array()) {
            for (const auto& item : document["similartracks"]["track"]) {
                json card;
                card["source"] = "lastfm";
                card["track"] = item.value("name", "");
                card["artist"] = item.contains("artist") && item["artist"].is_object()
                                     ? item["artist"].value("name", "")
                                     : "";
                card["reason"] = "similar to " + title;
                card["actions"] = json::array({"import"});
                cards.push_back(card);
            }
        }
        json result;
        result["cards"] = cards;
        return result.dump();
    }
};

}  // namespace

extern "C" __attribute__((visibility("default")))
const MbPluginV1* mbPluginEntry() {
    return Mb::Bridge<LastfmAddon>::vtable();
}
