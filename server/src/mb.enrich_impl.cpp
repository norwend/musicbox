/* mb.enrich_impl.cpp — MusicBrainz-клиент для метаданных. */
module;

#include <nlohmann/json.hpp>

module mb.enrich;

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

std::string yearOf(const std::string& date) {
    if (date.size() >= 4) return date.substr(0, 4);
    return {};
}

}  // namespace

std::string Mb::parseMusicBrainzCandidates(const std::string& json_text, int limit) {
    json result = json::array();
    try {
        const json document = json::parse(json_text);
        if (!document.contains("recordings")) return result.dump();
        for (const auto& recording : document["recordings"]) {
            if (static_cast<int>(result.size()) >= limit) break;
            json candidate;
            candidate["mbid"] = recording.value("id", "");
            candidate["title"] = recording.value("title", "");
            candidate["score"] = recording.value("score", 0);
            if (recording.contains("artist-credit") && !recording["artist-credit"].empty()) {
                candidate["artist"] = recording["artist-credit"][0].value("name", "");
            }
            if (recording.contains("releases") && !recording["releases"].empty()) {
                const auto& release = recording["releases"][0];
                candidate["release_mbid"] = release.value("id", "");
                candidate["album"] = release.value("title", "");
                candidate["year"] = yearOf(release.value("date", ""));
            }
            result.push_back(std::move(candidate));
        }
    } catch (const std::exception&) {
        return json::array().dump();
    }
    return result.dump();
}

std::string Mb::searchCandidates(const std::string& base_url, const std::string& title,
                                 const std::string& artist) {
    std::string query;
    if (!title.empty()) query += "recording:" + urlEncode(title);
    if (!artist.empty()) {
        if (!query.empty()) query += "%20AND%20";
        query += "artist:" + urlEncode(artist);
    }
    if (query.empty()) throw std::runtime_error("empty query");

    std::string base = base_url;
    while (!base.empty() && base.back() == '/') base.pop_back();
    const std::string url = base + "/ws/2/recording?query=" + query + "&fmt=json&limit=10";

    const auto response = Mb::httpGet(url);
    if (response.status != 200) {
        throw std::runtime_error("musicbrainz responded with status " +
                                 std::to_string(response.status));
    }
    return parseMusicBrainzCandidates(response.body, 5);
}

std::string Mb::fetchCover(const std::string& base_url, const std::string& release_mbid) {
    if (release_mbid.empty()) throw std::runtime_error("empty release mbid");
    std::string base = base_url;
    while (!base.empty() && base.back() == '/') base.pop_back();
    const auto response = Mb::httpGet(base + "/release/" + release_mbid + "/front-500");
    if (response.status != 200) {
        throw std::runtime_error("coverart responded with status " +
                                 std::to_string(response.status));
    }
    return response.body;
}
