/* lrclib_addon.cpp — провайдер текстов (metadata.lyrics) из LRCLIB. */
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

class LrcLibAddon : public Mb::Addon {
public:
    std::string id() const override { return "org.musicbox.lrclib"; }

    std::string manifest() const override {
        return R"({
  "schema": 1,
  "abi": 3,
  "id": "org.musicbox.lrclib",
  "name": "LRCLIB",
  "version": "0.1.0",
  "capabilities": ["metadata.lyrics"],
  "configSchema": {"type": "object", "properties": {"endpoint": {"type": "string"}}},
  "permissions": ["network"],
  "runtime": "shared",
  "defaultEnabled": true
})";
    }

    // Конфиг аддона ({"endpoint": ...}) приходит через configure() и хранится у нас.
    void configure(const std::string& config_json) override {
        if (config_json.empty()) return;
        const json config = json::parse(config_json);
        endpoint_ = config.value("endpoint", endpoint_);
    }

    // {"kind":"lyrics","artist":"...","title":"...","album":"..."}
    std::string metadataFetch(const std::string& request_json) override {
        const json request = json::parse(request_json);
        const std::string artist = request.value("artist", "");
        const std::string title = request.value("title", "");
        const std::string album = request.value("album", "");
        if (title.empty()) return R"({"plain":null,"synced":null})";

        std::string url = endpoint_ + "/api/search?track_name=" + urlEncode(title) +
                          "&artist_name=" + urlEncode(artist);
        if (!album.empty()) url += "&album_name=" + urlEncode(album);
        const auto response = httpGet(url, "MusicBox/0.1");
        if (response.status != 200) {
            throw std::runtime_error("lrclib status " + std::to_string(response.status));
        }

        json result;
        result["plain"] = nullptr;
        result["synced"] = nullptr;
        result["source"] = "lrclib";
        const json document = json::parse(response.body);
        if (document.is_array() && !document.empty()) {
            const auto& item = document[0];
            if (item.contains("plainLyrics") && item["plainLyrics"].is_string()) {
                result["plain"] = item["plainLyrics"];
            }
            if (item.contains("syncedLyrics") && item["syncedLyrics"].is_string()) {
                result["synced"] = item["syncedLyrics"];
            }
        }
        return result.dump();
    }

private:
    std::string endpoint_{"https://lrclib.net"};
};

}  // namespace

extern "C" __attribute__((visibility("default")))
const MbPluginV1* mbPluginEntry() {
    return Mb::Bridge<LrcLibAddon>::vtable();
}
