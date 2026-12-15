/* mb.mock.cppm — пример аддона v4 на C++23, поверх эргономичного mb.kit.
 *
 * Демо всех четырёх точек расширения PLUG-4…PLUG-6 (feed/trackMenu/profileMenu/
 * serverMenu) и событий (PLUG-2/3); конвейеры metadataSearch/importSubmit
 * сохранены для E2E.
 *
 * Весь boilerplate ABI (vtable, мост, исключения, владение памятью) и точка
 * входа живут в SDK: автор пишет класс и одну строку MB_PLUGIN(MockAddon);
 * внизу файла — ни extern-деклараций, ни структур ABI.
 */

module;

#include <mb_kit_entry.h>

export module mb.mock;

import mb.kit;

namespace {

class MockAddon : public Mb::Addon {
public:
    std::string id() const override { return "org.musicbox.example.mock"; }

    std::string manifest() const override {
        return R"({
  "schema": 2,
  "abi": 4,
  "id": "org.musicbox.example.mock",
  "name": "Mock Source",
  "version": "0.1.0",
  "events": ["listen.play", "listen.complete", "library.imported", "track.liked"],
  "contributes": {
    "feed": true,
    "trackMenu": true,
    "profileMenu": true,
    "serverMenu": true
  },
  "formSchema": {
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

    // PLUG-3: событие шины подписки (манифест events). Колбэк быстрый — только лог.
    void onEvent(const std::string& type, const std::string& data_json) override {
        (void)data_json;
        log(0, "mock: event " + type);
    }

    // PLUG-4: секция ленты (демо всех типов элементов: album/track/text).
    std::string feed(const std::string& query_json) override {
        (void)query_json;
        return std::string(k_feed);
    }

    // PLUG-5: пункты меню трека.
    std::string trackMenu(const std::string& track_json) override {
        (void)track_json;
        return R"({"items":[
  {"id":"share","title":"Поделиться","symbol":"square.and.arrow.up","action_id":"share"},
  {"id":"mock_echo","title":"Mock action","symbol":"ellipsis.circle","action_id":"mock_echo"}
]})";
    }

    // PLUG-6: пункты меню профиля/сервера.
    std::string profileMenu() override {
        return R"({"items":[
  {"id":"mock_profile","title":"Mock profile action","symbol":"person.crop.circle","action_id":"profile"}
]})";
    }

    std::string serverMenu() override {
        return R"({"items":[
  {"id":"mock_server","title":"Mock server action","symbol":"server.rack","action_id":"server"}
]})";
    }

    // PLUG-5-2: действия пунктов меню; неизвестное действие — пусто (404 unknown_action).
    std::string action(const std::string& action_id, const std::string& payload_json) override {
        (void)payload_json;
        if (action_id == "share" || action_id == "mock_echo" || action_id == "profile" ||
            action_id == "server") {
            return std::string(R"({"toast":"Mock action: )") + action_id + "\"}";
        }
        return {};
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

    static constexpr std::string_view k_feed = R"({
  "title": "Mock",
  "items": [
    {
      "type": "album",
      "id": "mock-album-1",
      "title": "Mock Album",
      "artist": "Mock Artist",
      "subtitle": "2026",
      "extra": "mock feed",
      "artwork_url": null,
      "action": {"type": "play_album", "album_id": 1}
    },
    {
      "type": "track",
      "id": "mock-track-1",
      "title": "Mock Track",
      "artist": "Mock Artist",
      "subtitle": "Mock Album",
      "extra": "mock feed",
      "artwork_url": null,
      "action": {"type": "play", "track_id": 1}
    },
    {
      "type": "text",
      "text": "Mock text section: плагины поставляют карточки и текстовые полосы в ленту.",
      "extra": null
    }
  ]
})";
};

}  // namespace

MB_PLUGIN(MockAddon);
