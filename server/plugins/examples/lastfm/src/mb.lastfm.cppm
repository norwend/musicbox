/* mb.lastfm.cppm — last.fm на ABI v4: скробблинг по событиям и секция ленты.
 *
 * onEvent: listen.play → track.updateNowPlaying, listen.complete → track.scrobble
 *   (подпись api_sig — MD5 отсортированных параметров + secret).
 * feed(query): track.getSimilar для последнего прослушанного трека (seed из
 *   события) → секция ленты «Рекомендации last.fm» (PLUG-4/PLUG-8).
 * Креды приходят через configure() из конфига аддона в БД
 * (endpoint/api_key/api_secret/session) и хранятся у нас.
 *
 * MD5 считает SDK: `Mb::kitMd5Hex` из mb.kit (OpenSSL живёт в sdk/host/mb.kit_host.cpp
 * за GMF) — в авторском коде ни OpenSSL, ни include-директив.
 */

module;

#include <mb_kit_entry.h>

export module mb.lastfm;

import mb.kit;

namespace {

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

class LastfmAddon : public Mb::Addon {
public:
    std::string id() const override { return "org.musicbox.lastfm"; }

    std::string manifest() const override {
        return R"({
  "schema": 2,
  "abi": 4,
  "id": "org.musicbox.lastfm",
  "name": "last.fm",
  "version": "0.1.0",
  "events": ["listen.play", "listen.complete"],
  "contributes": {"feed": true},
  "formSchema": {
    "type": "object",
    "properties": {
      "api_key": {"type": "string"},
      "api_secret": {"type": "string"},
      "session": {"type": "string"},
      "endpoint": {"type": "string", "default": "https://ws.audioscrobbler.com"}
    }
  },
  "permissions": ["network"],
  "runtime": "shared",
  "defaultEnabled": false
})";
    }

    // Конфиг аддона ({"endpoint","api_key","api_secret","session"}) приходит
    // через configure() и хранится у нас; пустые креды — ошибка при вызове.
    void configure(const std::string& config_json) override {
        if (config_json.empty()) return;
        const json config = json::parse(config_json);
        endpoint_ = config.value("endpoint", endpoint_);
        api_key_ = config.value("api_key", api_key_);
        api_secret_ = config.value("api_secret", api_secret_);
        session_ = config.value("session", session_);
    }

    // PLUG-2/PLUG-8: listen.play → track.updateNowPlaying, listen.complete →
    // track.scrobble (уточнено 2026-12-16: на трек только один скроббл).
    void onEvent(const std::string& type, const std::string& data_json) override {
        if (type != "listen.play" && type != "listen.complete") return;
        const json event = json::parse(data_json);
        const json track = event.value("track", json::object());
        const std::string artist = track.value("artist", "");
        const std::string title = track.value("title", "");
        if (!artist.empty() && !title.empty()) {
            std::lock_guard lock(seed_mutex_);
            seed_artist_ = artist;
            seed_title_ = title;
        }
        if (type == "listen.play") updateNowPlaying(track);
        else scrobble(event, track);
    }

    // PLUG-4: секция «Рекомендации last.fm» для последнего прослушанного трека.
    std::string feed(const std::string& query_json) override {
        const json request = query_json.empty() ? json::object() : json::parse(query_json);
        const int limit = std::clamp(request.value("limit", 10), 1, 50);
        std::string seed_artist;
        std::string seed_title;
        {
            std::lock_guard lock(seed_mutex_);
            seed_artist = seed_artist_;
            seed_title = seed_title_;
        }
        // До первого события-прослушивания seed ещё не известен — секции нет.
        if (seed_artist.empty() || seed_title.empty()) return {};
        if (api_key_.empty()) throw std::runtime_error("last.fm api_key is not configured");

        const std::string url = endpoint_ + "/2.0/?method=track.getSimilar&artist=" +
                                urlEncode(seed_artist) + "&track=" + urlEncode(seed_title) +
                                "&api_key=" + urlEncode(api_key_) + "&format=json&limit=" +
                                std::to_string(limit);
        const auto response = httpGet(url, "MusicBox/0.1");
        if (response.status != 200) {
            throw std::runtime_error("last.fm status " + std::to_string(response.status));
        }
        const json document = json::parse(response.body);
        json items = json::array();
        if (document.contains("similartracks") &&
            document["similartracks"].contains("track") &&
            document["similartracks"]["track"].is_array()) {
            int index = 0;
            for (const auto& item : document["similartracks"]["track"]) {
                json card;
                card["type"] = "track";
                card["id"] = "lastfm-" + std::to_string(++index);
                card["title"] = item.value("name", "");
                card["artist"] = item.contains("artist") && item["artist"].is_object()
                                     ? item["artist"].value("name", "")
                                     : "";
                card["subtitle"] = "last.fm";
                card["extra"] = "similar to " + seed_title;
                card["artwork_url"] = nullptr;
                // Совместимость: старый /recommendations читает source.
                card["source"] = "lastfm";
                items.push_back(std::move(card));
            }
        }
        if (items.empty()) return {};
        json result;
        result["title"] = "Рекомендации last.fm";
        result["items"] = items;
        return result.dump();
    }

private:
    // Общий вызов write-метода last.fm с подписью api_sig (MD5 отсортированных
    // параметров + secret); ошибки сервера/сети — исключением через ABI-мост.
    void callApi(const std::map<std::string, std::string>& params) {
        std::string signature_base;
        std::string query;
        for (const auto& [name, value] : params) {
            signature_base += name + value;
            if (!query.empty()) query += "&";
            query += urlEncode(name) + "=" + urlEncode(value);
        }
        const std::string api_sig = Mb::kitMd5Hex(signature_base + api_secret_);
        const auto response =
            httpGet(endpoint_ + "/2.0/?" + query + "&api_sig=" + api_sig, "MusicBox/0.1");
        if (response.status != 200) {
            throw std::runtime_error("last.fm status " + std::to_string(response.status));
        }
        const json document = json::parse(response.body);
        if (document.contains("error")) {
            throw std::runtime_error("last.fm error: " + document.value("message", "unknown"));
        }
    }

    static void requireCredentials(const std::string& api_key, const std::string& secret,
                                   const std::string& session) {
        if (api_key.empty() || secret.empty() || session.empty()) {
            throw std::runtime_error("last.fm credentials are not configured");
        }
    }

    // listen.play: «сейчас играет» (без timestamp и без записи скроббла).
    void updateNowPlaying(const json& track) {
        requireCredentials(api_key_, api_secret_, session_);
        const std::string artist = track.value("artist", "");
        const std::string title = track.value("title", "");
        if (artist.empty() || title.empty()) throw std::runtime_error("track has no artist/title");
        const std::map<std::string, std::string> params{{"method", "track.updateNowPlaying"},
                                                        {"artist", artist},
                                                        {"track", title},
                                                        {"api_key", api_key_},
                                                        {"sk", session_},
                                                        {"format", "json"}};
        callApi(params);
    }

    // listen.complete: track.scrobble (timestamp — из события или текущее время).
    void scrobble(const json& event, const json& track) {
        requireCredentials(api_key_, api_secret_, session_);
        const std::string artist = track.value("artist", "");
        const std::string title = track.value("title", "");
        if (artist.empty() || title.empty()) throw std::runtime_error("track has no artist/title");
        std::int64_t timestamp = event.value("timestamp", static_cast<std::int64_t>(0));
        if (timestamp <= 0) {
            timestamp = std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
        }
        const std::map<std::string, std::string> params{{"method", "track.scrobble"},
                                                        {"artist", artist},
                                                        {"track", title},
                                                        {"timestamp", std::to_string(timestamp)},
                                                        {"api_key", api_key_},
                                                        {"sk", session_},
                                                        {"format", "json"}};
        callApi(params);
    }

    std::string endpoint_{"https://ws.audioscrobbler.com"};
    std::string api_key_;
    std::string api_secret_;
    std::string session_;
    std::mutex seed_mutex_;
    std::string seed_artist_;
    std::string seed_title_;
};

}  // namespace

MB_PLUGIN(LastfmAddon);
