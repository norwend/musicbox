/* coverart_addon.cpp — провайдер обложек (metadata.artwork): URL обложки из CAA. */
#include <nlohmann/json.hpp>

import mb.kit;

namespace {

using nlohmann::json;

class CoverArtAddon : public Mb::Addon {
public:
    std::string id() const override { return "org.musicbox.coverart"; }

    std::string manifest() const override {
        return R"({
  "schema": 1,
  "id": "org.musicbox.coverart",
  "name": "Cover Art Archive",
  "version": "0.1.0",
  "capabilities": ["metadata.artwork"],
  "configSchema": {"type": "object", "properties": {"endpoint": {"type": "string"}}},
  "permissions": ["network"],
  "runtime": "shared",
  "defaultEnabled": true
})";
    }

    // {"kind":"cover","release_mbid":"...","endpoint":"https://coverartarchive.org"}
    // -> {"cover_url":"..."} — байты скачивает ядро (единый кэш/хранилище обложек).
    std::string metadataFetch(const std::string& request_json) override {
        const json request = json::parse(request_json);
        const std::string release_mbid = request.value("release_mbid", "");
        const std::string endpoint = request.value("endpoint", "https://coverartarchive.org");
        if (release_mbid.empty()) return R"({"cover_url":null})";
        json result;
        result["cover_url"] = endpoint + "/release/" + release_mbid + "/front-500";
        return result.dump();
    }
};

}  // namespace

extern "C" __attribute__((visibility("default")))
const MbPluginV1* mbPluginEntry() {
    return Mb::Bridge<CoverArtAddon>::vtable();
}
