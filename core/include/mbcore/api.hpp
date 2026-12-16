#pragma once
// mbcore: клиент REST API MusicBox.

#include "http.hpp"
#include "models.hpp"

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace MBCore {

struct ApiError {
    std::string message;
    int status = 0;  // 0 — транспортная ошибка
};

struct AlbumDetail {
    Album album;
    std::vector<Track> tracks;
};

// Плейлист: id — строкой (сервер отдаёт число, клиент нормализует), как в API.
struct Playlist {
    std::string id;
    std::string name;
    std::string description;
    std::string visibility;
    int track_count{};
};

// Детали плейлиста (GET /api/v1/playlists/{id}, API-1): поля плейлиста + items-[Track].
struct PlaylistDetail {
    Playlist playlist;
    std::vector<Track> tracks;
};

// Провайдер (аддон) из GET /api/v1/providers.
struct Provider {
    std::string id;
    std::string name;
    std::string version;
    std::string status;
    bool enabled{};
    std::vector<std::string> capabilities;
};

// Избранное из GET /api/v1/favorites: объекты по видам.
struct Favorites {
    std::vector<Track> tracks;
    std::vector<Album> albums;
    std::vector<Playlist> playlists;
};

// Запись истории прослушиваний из GET /api/v1/plays/recent.
struct RecentPlay {
    Track track;
    std::string played_at;
};

// Профиль владельца из GET/PATCH /api/v1/profile.
struct Profile {
    std::string display_name;
    std::string actor;
    std::string instance;
};

// AUTH-6: результат login/changePassword. expires_at — unix-секунды строкой
// (как в контракте mbcore); profile заполняется только login.
struct LoginResult {
    std::string token;
    std::string expires_at;
    Profile profile;
};

// Ответ 202 от POST /api/v1/upload: созданная фоновая задача.
struct UploadJob {
    std::string id;
    std::string status;
};

struct RecommendationCard {
    std::string source;
    std::string track;
    std::string artist;
    std::string reason;
    std::vector<std::string> actions;
};

// Задача сервера из GET /api/v1/jobs/{id}.
struct Job {
    std::string id;
    std::string kind;
    std::string status;
    int progress{};
    std::vector<std::string> log;
    // result из JSON: объект/массив — сырой JSON, строка — как есть, пусто — результата нет.
    std::string result_json;
    std::string error;
};

class ApiClient {
public:
    ApiClient(HttpClient& http, std::string baseUrl, std::string token)
        : http_(http), base_url_(trimSlash(std::move(baseUrl))), token_(std::move(token)) {}

    [[nodiscard]] std::expected<std::vector<Album>, ApiError> albums(std::string_view sort = "year");
    [[nodiscard]] std::expected<AlbumDetail, ApiError> album(std::int64_t id);
    [[nodiscard]] std::expected<std::vector<Artist>, ApiError> artists();
    [[nodiscard]] std::expected<std::vector<Track>, ApiError> search(std::string_view query);
    [[nodiscard]] std::expected<std::vector<Track>, ApiError> tracks();
    [[nodiscard]] std::expected<std::vector<Playlist>, ApiError> playlists();
    // API-1: детали плейлиста с треками (items).
    [[nodiscard]] std::expected<PlaylistDetail, ApiError> playlist(std::int64_t id);
    // API-4: создание плейлиста (POST /api/v1/playlists → Playlist).
    [[nodiscard]] std::expected<Playlist, ApiError> playlistCreate(const std::string& name,
                                                                   const std::string& description);
    // API-5: добавление/удаление трека плейлиста (POST/DELETE /playlists/{id}/items).
    [[nodiscard]] std::expected<void, ApiError> playlistAddTrack(std::int64_t playlist_id,
                                                                 std::int64_t track_id);
    [[nodiscard]] std::expected<void, ApiError> playlistRemoveTrack(std::int64_t playlist_id,
                                                                    std::int64_t track_id);
    [[nodiscard]] std::expected<std::vector<Provider>, ApiError> providers();
    [[nodiscard]] std::expected<void, ApiError> providerSetEnabled(const std::string& id, bool enabled);
    [[nodiscard]] std::expected<Favorites, ApiError> favorites();
    // kind: "track" | "album" | "playlist"; on=true → POST, on=false → DELETE.
    [[nodiscard]] std::expected<void, ApiError> favoriteSet(const std::string& kind,
                                                            const std::string& id, bool on);
    [[nodiscard]] std::expected<std::vector<RecentPlay>, ApiError> playsRecent(int limit);
    // Профиль владельца: GET, затем PATCH имени (сервер валидирует 1..100 символов).
    [[nodiscard]] std::expected<Profile, ApiError> profile();
    [[nodiscard]] std::expected<Profile, ApiError> profileSet(const std::string& display_name);

    // AUTH-6: авторизация владельца. login — без Bearer; logout/changePassword —
    // POST с текущим Bearer-токеном (не ретраятся — правило BUG-1).
    [[nodiscard]] std::expected<LoginResult, ApiError> login(const std::string& username,
                                                             const std::string& password);
    [[nodiscard]] std::expected<void, ApiError> logout();
    [[nodiscard]] std::expected<LoginResult, ApiError> changePassword(
        const std::string& old_password, const std::string& new_password);
    // Загрузка файла извне: multipart/form-data, поле "files", 202 → UploadJob.
    [[nodiscard]] std::expected<UploadJob, ApiError> upload(const std::string& filename,
                                                            const std::string& data);
    [[nodiscard]] std::expected<Job, ApiError> job(const std::string& id);

    // Рекомендации от аддонов (посев — локальный трек).
    std::expected<std::vector<RecommendationCard>, ApiError> recommendations(
        std::int64_t track_id, int limit = 5);

    // Рекомендации по библиотеке: seed выбирает mbcore (первый трек библиотеки),
    // чтобы Swift не хранил выбор seed (U3).
    std::expected<std::vector<RecommendationCard>, ApiError> recommendationsForLibrary(int limit = 5);

    // Скробблинг события воспроизведения: POST /tracks/{id}/scrobble (U7).
    // Возвращает JSON-ответ сервера ({"scrobbled", "providers", "errors"}).
    std::expected<std::string, ApiError> scrobble(std::int64_t track_id, const std::string& event,
                                                  double position, double duration);

    // PLUG-10: точки расширения плагинов v4. Методы возвращают JSON-ответ
    // сервера как есть ({"sections":...}, {"items":...}, {"toast":...}) —
    // декодирование в клиенте; ошибки — ApiError (в т.ч. 404 unknown_action).
    [[nodiscard]] std::expected<std::string, ApiError> feed();
    [[nodiscard]] std::expected<std::string, ApiError> trackMenu(std::int64_t track_id);
    [[nodiscard]] std::expected<std::string, ApiError> profileMenu();
    [[nodiscard]] std::expected<std::string, ApiError> serverMenu();
    [[nodiscard]] std::expected<std::string, ApiError> pluginAction(const std::string& plugin_id,
                                                                    const std::string& action_id,
                                                                    const std::string& payload_json);

    // Сырое тело GET (Accept: */*) — для обложек и бинарных медиа.
    std::expected<std::string, ApiError> getBytes(std::string_view path);

    [[nodiscard]] std::string streamUrl(std::int64_t track_id) const;
    [[nodiscard]] const std::string& baseUrl() const { return base_url_; }

private:
    static std::string trimSlash(std::string url);
    [[nodiscard]] std::expected<HttpResponse, ApiError> get(std::string_view path,
                                                            std::string_view query = {}) ;
    [[nodiscard]] std::expected<HttpResponse, ApiError> send(const HttpRequest& request);

    HttpClient& http_;
    std::string base_url_;
    std::string token_;
};

}  // namespace mbcore
