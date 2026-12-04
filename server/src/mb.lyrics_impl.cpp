/* mb.lyrics_impl.cpp — клиент LRCLIB. */
module;

#include <nlohmann/json.hpp>

module mb.lyrics;

import std;
import mb.net;

namespace {

using nlohmann::json;

std::string urlEncode(const std::string& value) {
    std::string out;
    out.reserve(value.size() * 3);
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

}  // namespace

std::optional<Mb::LyricsResult> Mb::parseLrclib(const std::string& json_text) {
    try {
        const json document = json::parse(json_text);
        if (!document.is_array() || document.empty()) return std::nullopt;
        const auto& item = document[0];
        LyricsResult result;
        if (item.contains("syncedLyrics") && item["syncedLyrics"].is_string()) {
            result.synced = item["syncedLyrics"].get<std::string>();
        }
        if (item.contains("plainLyrics") && item["plainLyrics"].is_string()) {
            result.plain = item["plainLyrics"].get<std::string>();
        }
        result.source = "lrclib";
        if (result.synced.empty() && result.plain.empty()) return std::nullopt;
        return result;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<Mb::LyricsResult> Mb::fetchLyrics(const std::string& base_url, const std::string& artist,
                                                const std::string& title, const std::string& album) {
    std::string base = base_url;
    while (!base.empty() && base.back() == '/') base.pop_back();
    std::string url = base + "/api/search?track_name=" + urlEncode(title) +
                      "&artist_name=" + urlEncode(artist);
    if (!album.empty()) url += "&album_name=" + urlEncode(album);

    const auto response = Mb::httpGet(url);
    if (response.status != 200) {
        throw std::runtime_error("lrclib responded with status " +
                                 std::to_string(response.status));
    }
    return parseLrclib(response.body);
}
