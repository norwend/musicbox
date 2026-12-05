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
  "abi": 3,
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

    // Конфиг аддона ({"endpoint": ...}) приходит через configure() и хранится у нас.
    void configure(const std::string& config_json) override {
        if (config_json.empty()) return;
        const json config = json::parse(config_json);
        endpoint_ = config.value("endpoint", endpoint_);
    }

    // {"kind":"cover","external_id":"..."} -> {"cover_url":"..."} —
    // байты скачивает ядро (единый кэш/хранилище обложек).
    std::string metadataFetch(const std::string& request_json) override {
        const json request = json::parse(request_json);
        const std::string external_id = request.value("external_id", "");
        if (external_id.empty()) return R"({"cover_url":null})";
        json result;
        result["cover_url"] = endpoint_ + "/release/" + external_id + "/front-500";
        return result.dump();
    }

private:
    std::string endpoint_{"https://coverartarchive.org"};
};

}  // namespace

extern "C" __attribute__((visibility("default")))
const MbPluginV1* mbPluginEntry() {
    return Mb::Bridge<CoverArtAddon>::vtable();
}
