/* MockAddon.cpp — пример аддона на C++23, поверх эргономичного mb.kit.
 *
 * Весь boilerplate ABI (vtable, extern "C", исключения, владение памятью)
 * за модулем mb.kit: автор пишет только класс. Единственное, что остаётся
 * «ручным» — три строки точки входа внизу.
 */
import mb.kit;

namespace {

class MockAddon : public Mb::Addon {
public:
    std::string id() const override { return "org.musicbox.example.mock"; }

    std::string manifest() const override {
        return R"({
  "schema": 1,
  "abi": 3,
  "id": "org.musicbox.example.mock",
  "name": "Mock Source",
  "version": "0.1.0",
  "capabilities": ["import.source", "metadata.lookup"],
  "configSchema": {
    "type": "object",
    "properties": {
      "greeting": {"type": "string", "default": "hello"}
    }
  },
  "permissions": [],
  "runtime": "shared",
  "defaultEnabled": false
})";
    }

    std::string metadataSearch(const std::string& query_json) override {
        if (query_json.find("mock") == std::string::npos) return {};   // пусто = нет результатов
        log(0, "mock: metadataSearch hit");
        return std::string(k_cards);
    }

    std::string importSubmit(const std::string& params_json, const std::string& staging_dir) override {
        (void)params_json;
        (void)staging_dir;
        const std::string url = param("url");                          // параметры job от ядра
        if (!url.empty()) emit(std::string(R"({"event":"import.start","url":")") + url + "\"}");
        return std::string(k_cards);
    }

private:
    static constexpr std::string_view k_cards = R"({
  "cards": [
    {
      "id": "mock-album-1",
      "type": "album",
      "title": "Mock Album",
      "artist": "Mock Artist",
      "year": 2026,
      "cover_url": "https://example.invalid/cover.jpg",
      "free": true,
      "actions": ["import"]
    }
  ]
})";
};

}  // namespace

/* --- точка входа: единственный ручной boilerplate --- */

extern "C" __attribute__((visibility("default")))
const MbPluginV1* mbPluginEntry() {
    return Mb::Bridge<MockAddon>::vtable();
}
