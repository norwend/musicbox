/* urlimport_addon.cpp — import.source: скачивает аудио по ссылкам в staging.
 *
 * params: {"urls":["https://.../track.flac", ...]} либо {"url":"..."}.
 * Работает для прямых ссылок (Bandcamp-файлы, ссылки на файлы из Telegram и т.п.);
 * ядро после импорта само индексирует staging.
 */
#include <nlohmann/json.hpp>

import mb.kit;

namespace {

using nlohmann::json;

std::string basenameOf(const std::string& url) {
    std::string name = url;
    if (const auto query = name.find('?'); query != std::string::npos) name.resize(query);
    if (const auto slash = name.find_last_of('/'); slash != std::string::npos) {
        name = name.substr(slash + 1);
    }
    std::string out;
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
        out.push_back(ok ? c : '_');
    }
    if (out.empty()) out = "download.bin";
    return out;
}

class UrlImportAddon : public Mb::Addon {
public:
    std::string id() const override { return "org.musicbox.urlimport"; }

    std::string manifest() const override {
        return R"({
  "schema": 1,
  "abi": 3,
  "id": "org.musicbox.urlimport",
  "name": "URL Import",
  "version": "0.1.0",
  "capabilities": ["import.source"],
  "configSchema": {"type": "object", "properties": {"urls": {"type": "array"}}},
  "permissions": ["network"],
  "runtime": "shared",
  "defaultEnabled": false
})";
    }

    std::string importSubmit(const std::string& params_json, const std::string& staging_dir) override {
        const json params = json::parse(params_json);
        std::vector<std::string> urls;
        if (params.contains("urls") && params["urls"].is_array()) {
            for (const auto& url : params["urls"]) {
                if (url.is_string()) urls.push_back(url.get<std::string>());
            }
        }
        if (params.contains("url") && params["url"].is_string()) {
            urls.push_back(params["url"].get<std::string>());
        }
        if (urls.empty()) return R"({"error":"urls are required"})";

        json files = json::array();
        json failed = json::array();
        for (const auto& url : urls) {
            try {
                const auto response = httpGet(url, "MusicBox/0.1");
                if (response.status != 200) {
                    throw std::runtime_error("status " + std::to_string(response.status));
                }
                const auto path = std::filesystem::path(staging_dir) / basenameOf(url);
                std::ofstream out(path, std::ios::binary);
                out.write(response.body.data(),
                          static_cast<std::streamsize>(response.body.size()));
                out.close();
                files.push_back(path.filename().string());
            } catch (const std::exception& e) {
                failed.push_back(url + ": " + e.what());
            }
        }
        json result;
        result["downloaded"] = files.size();
        result["files"] = files;
        result["failed"] = failed;
        return result.dump();
    }
};

}  // namespace

extern "C" __attribute__((visibility("default")))
const MbPluginV1* mbPluginEntry() {
    return Mb::Bridge<UrlImportAddon>::vtable();
}
