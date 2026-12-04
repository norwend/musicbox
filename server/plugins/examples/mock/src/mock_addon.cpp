/* mock_addon.cpp — пример аддона на C++23, поверх эргономичного mb.kit.
 *
 * Весь boilerplate ABI (vtable, extern "C", исключения, владение памятью)
 * за модулем mb.kit: автор пишет только класс. Единственное, что остаётся
 * «ручным» — три строки точки входа внизу.
 */
import mb.kit;

namespace {

class mock_addon : public mb::addon {
public:
    std::string id() const override { return "org.musicbox.example.mock"; }

    std::string manifest() const override {
        return R"({
  "schema": 1,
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

    std::string metadata_search(const std::string& query_json) override {
        if (query_json.find("mock") == std::string::npos) return {};   // пусто = нет результатов
        log(0, "mock: metadata_search hit");
        return std::string(kCards);
    }

    std::string import_submit(const std::string& params_json) override {
        (void)params_json;
        const std::string url = param("url");                          // параметры job от ядра
        if (!url.empty()) emit(std::string(R"({"event":"import.start","url":")") + url + "\"}");
        return std::string(kCards);
    }

private:
    static constexpr std::string_view kCards = R"({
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
const mb_plugin_v1* mb_plugin_entry() {
    return mb::bridge<mock_addon>::vtable();
}
