/* fixtures_addon.cpp — тестовый import.source-аддон.
 *
 * Копирует аудиофайлы из source_dir (параметр задачи) в staging_dir (каталог,
 * который сервер передаёт в params) и возвращает {"copied": N}. Далее сервер
 * сам индексирует staged-файлы в библиотеку — см. POST /import.
 */
import mb.kit;

namespace {

std::string jsonString(const std::string& json, const std::string& key) {
    const auto key_pos = json.find("\"" + key + "\"");
    if (key_pos == std::string::npos) return {};
    const auto colon = json.find(':', key_pos);
    if (colon == std::string::npos) return {};
    const auto first_quote = json.find('"', colon);
    if (first_quote == std::string::npos) return {};
    const auto second_quote = json.find('"', first_quote + 1);
    if (second_quote == std::string::npos) return {};
    return json.substr(first_quote + 1, second_quote - first_quote - 1);
}

bool isAudio(const std::filesystem::path& path) {
    static constexpr std::array<std::string_view, 6> kExtensions = {
        ".flac", ".mp3", ".wav", ".ogg", ".m4a", ".opus"};
    const auto ext = path.extension().string();
    for (const auto& candidate : kExtensions) {
        if (ext == candidate) return true;
    }
    return false;
}

class FixturesAddon : public Mb::Addon {
public:
    std::string id() const override { return "org.musicbox.example.fixtures"; }

    std::string manifest() const override {
        return R"({
  "schema": 1,
  "abi": 3,
  "id": "org.musicbox.example.fixtures",
  "name": "Fixtures Source",
  "version": "0.1.0",
  "capabilities": ["import.source"],
  "configSchema": {"type": "object", "properties": {}},
  "permissions": ["fs-ro"],
  "runtime": "shared",
  "defaultEnabled": true
})";
    }

    // Поиск: поле "query" — это URL; качаем его через сеть ядра (ABI httpGet).
    std::string metadataSearch(const std::string& query_json) override {
        const std::string url = jsonString(query_json, "query");
        if (url.empty()) return R"({"error":"query must be a URL"})";
        const auto response = httpGet(url);  // при сетевой ошибке бросает — мост отдаст err
        const bool has_recording = response.body.find("stub-mbid-1") != std::string::npos;
        return std::string(R"({"fetched":true,"status":)") + std::to_string(response.status) +
               R"(,"bytes":)" + std::to_string(response.body.size()) +
               R"(,"has_recording":)" + (has_recording ? "true" : "false") + "}";
    }

    std::string importSubmit(const std::string& params_json, const std::string& staging_dir) override {
        const std::string source_dir = jsonString(params_json, "source_dir");
        if (source_dir.empty() || staging_dir.empty()) {
            return R"({"error":"source_dir and staging_dir are required"})";
        }
        std::error_code ec;
        std::filesystem::create_directories(staging_dir, ec);
        int copied = 0;
        for (const auto& entry :
             std::filesystem::recursive_directory_iterator(source_dir, ec)) {
            if (ec) break;
            if (!entry.is_regular_file(ec) || !isAudio(entry.path())) continue;
            const auto destination = std::filesystem::path(staging_dir) / entry.path().filename();
            std::filesystem::copy_file(entry.path(), destination,
                                       std::filesystem::copy_options::overwrite_existing, ec);
            if (!ec) ++copied;
        }
        emit(std::string(R"({"event":"fixtures.copied","count":)") + std::to_string(copied) + "}");
        return std::string(R"({"copied":)") + std::to_string(copied) + "}";
    }
};

}  // namespace

extern "C" __attribute__((visibility("default")))
const MbPluginV1* mbPluginEntry() {
    return Mb::Bridge<FixturesAddon>::vtable();
}
