#pragma once
// mbcore: офлайн-менеджер — скачивание треков на диск с докачкой (HTTP Range),
// квотой, манифестом dir/manifest.json и проверкой целостности по размеру.
// Потокобезопасность: как и остальной mbcore — один поток на менеджер.

#include "api.hpp"
#include "http.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace MBCore {

struct OfflineTrack {
    std::string track_id;
    std::string title;
    std::string artist;
    std::string album;
    std::string path;                 // путь файла относительно dir (обычно == track_id)
    std::int64_t total_bytes{0};      // полный размер трека, известен после первого ответа
    std::int64_t downloaded_bytes{0}; // сколько лежит на диске
    std::string state{"ready"};       // "ready" | "failed"
    std::string etag;                 // ETag последнего ответа сервера (пусто — нет)
};

class OfflineManager {
public:
    static constexpr std::int64_t DEFAULT_QUOTA_BYTES = 2LL * 1024 * 1024 * 1024;  // 2 GiB

    OfflineManager(std::shared_ptr<HttpClient> http, std::filesystem::path dir,
                   std::int64_t quota_bytes = DEFAULT_QUOTA_BYTES);

    // Читает dir/manifest.json; пустая/отсутствующая директория — пустой список.
    [[nodiscard]] std::expected<std::vector<OfflineTrack>, ApiError> list() const;

    // Скачивает трек (с докачкой). Идемпотентно: если файл уже на месте и размер
    // совпадает с total_bytes — HTTP-запрос не выполняется, возвращается ready.
    // Частичный файл докачивается через `Range: bytes=<downloaded>-`; ответ 200
    // переписывает файл с нуля. По завершении манифест обновляется атомарно.
    [[nodiscard]] std::expected<OfflineTrack, ApiError> download(
        const std::string& track_id, const std::string& title, const std::string& artist,
        const std::string& album, const std::string& stream_url);

    // Удаляет файл и запись из манифеста. Неизвестный track_id — ошибка (404).
    [[nodiscard]] std::expected<void, ApiError> remove(const std::string& track_id);

    // Суммарный размер файлов из манифеста, фактически лежащих на диске.
    [[nodiscard]] std::int64_t used_bytes() const;

    [[nodiscard]] const std::filesystem::path& dir() const { return dir_; }
    [[nodiscard]] std::int64_t quotaBytes() const { return quota_bytes_; }

private:
    [[nodiscard]] std::filesystem::path manifestPath() const { return dir_ / "manifest.json"; }
    [[nodiscard]] std::filesystem::path trackFilePath(const OfflineTrack& track) const;
    [[nodiscard]] std::expected<std::vector<OfflineTrack>, ApiError> readManifest() const;
    [[nodiscard]] std::expected<void, ApiError> writeManifest(const std::vector<OfflineTrack>& tracks) const;
    [[nodiscard]] std::int64_t usedBytesExcept(std::string_view skip_track_id) const;
    [[nodiscard]] static std::expected<void, ApiError> validateTrackId(std::string_view track_id);

    std::shared_ptr<HttpClient> http_;
    std::filesystem::path dir_;
    std::int64_t quota_bytes_;
};

}  // namespace MBCore
