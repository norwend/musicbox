/* musicbrainz_addon.cpp — провайдер метаданных (metadata.lookup) из MusicBrainz. */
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

int yearOf(const std::string& date) {
    if (date.size() < 4) return 0;
    try {
        return std::stoi(date.substr(0, 4));
    } catch (const std::exception&) {
        return 0;
    }
}

class MusicBrainzAddon : public Mb::Addon {
public:
    std::string id() const override { return "org.musicbox.musicbrainz"; }

    std::string manifest() const override {
        return R"({
  "schema": 1,
  "abi": 3,
  "id": "org.musicbox.musicbrainz",
  "name": "MusicBrainz",
  "version": "0.1.0",
  "capabilities": ["metadata.lookup"],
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

    // {"query":"artist title"} -> {"results":[...]} (нормализованный контракт
    // MetadataCandidate: id/title/artist/album/year/external_id/source).
    std::string metadataSearch(const std::string& query_json) override {
        const json request = json::parse(query_json);
        const std::string query = request.value("query", "");
        if (query.empty()) return R"({"results":[]})";

        const auto response = httpGet(endpoint_ + "/ws/2/recording/?query=" + urlEncode(query) +
                                          "&fmt=json&limit=5",
                                      "MusicBox/0.1");
        if (response.status != 200) {
            throw std::runtime_error("musicbrainz status " + std::to_string(response.status));
        }
        return candidatesFrom(response.body);
    }

private:
    std::string endpoint_{"https://musicbrainz.org"};

    static std::string candidatesFrom(const std::string& body) {
        json out = json::array();
        const json document = json::parse(body);
        if (document.contains("recordings") && document["recordings"].is_array()) {
            for (const auto& recording : document["recordings"]) {
                if (out.size() >= 5) break;
                json candidate;
                candidate["id"] = recording.value("id", "");
                candidate["title"] = recording.value("title", "");
                candidate["artist"] = "";
                if (recording.contains("artist-credit") &&
                    recording["artist-credit"].is_array() && !recording["artist-credit"].empty()) {
                    candidate["artist"] = recording["artist-credit"][0].value("name", "");
                }
                candidate["album"] = "";
                candidate["year"] = 0;
                candidate["external_id"] = "";
                if (recording.contains("releases") && recording["releases"].is_array() &&
                    !recording["releases"].empty()) {
                    const auto& release = recording["releases"][0];
                    candidate["external_id"] = release.value("id", "");
                    candidate["album"] = release.value("title", "");
                    candidate["year"] = yearOf(release.value("date", ""));
                }
                candidate["source"] = "musicbrainz";
                out.push_back(candidate);
            }
        }
        json result;
        result["results"] = out;
        return result.dump();
    }
};

}  // namespace

extern "C" __attribute__((visibility("default")))
const MbPluginV1* mbPluginEntry() {
    return Mb::Bridge<MusicBrainzAddon>::vtable();
}
