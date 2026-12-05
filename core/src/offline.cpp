#include "mbcore/offline.hpp"

#include <nlohmann/json.hpp>

#include <charconv>
#include <fstream>
#include <system_error>

namespace MBCore {

namespace {

using nlohmann::json;

constexpr const char* STATE_READY = "ready";
constexpr const char* STATE_FAILED = "failed";
constexpr std::string_view MANIFEST_TMP_NAME = "manifest.json.tmp";

std::int64_t fileSize(const std::filesystem::path& path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) return 0;
    return static_cast<std::int64_t>(size);
}

std::optional<std::int64_t> parseInt64(std::string_view text) {
    std::int64_t value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) return std::nullopt;
    return value;
}

// "bytes 0-399/1000" → {0, 399, 1000}; "bytes */1000" (416) → {-1, -1, 1000}.
struct ContentRange {
    std::int64_t start = -1;
    std::int64_t end = -1;
    std::int64_t total = 0;
};

std::optional<ContentRange> parseContentRange(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    constexpr std::string_view prefix = "bytes ";
    if (!text.starts_with(prefix)) return std::nullopt;
    text.remove_prefix(prefix.size());
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    const auto dash = text.find('-');
    const auto slash = text.find('/');
    if (dash == std::string_view::npos || slash == std::string_view::npos || slash <= dash) {
        return std::nullopt;
    }
    ContentRange range;
    const std::string_view start_text = text.substr(0, dash);
    if (start_text == "*") {
        range.start = -1;
        range.end = -1;
    } else {
        const auto start = parseInt64(start_text);
        const auto end = parseInt64(text.substr(dash + 1, slash - dash - 1));
        if (!start || !end) return std::nullopt;
        range.start = *start;
        range.end = *end;
    }
    const auto total = parseInt64(text.substr(slash + 1));
    if (!total) return std::nullopt;
    range.total = *total;
    return range;
}

std::string statusText(int status) {
    switch (status) {
        case 200: return "OK";
        case 206: return "Partial Content";
        case 416: return "Range Not Satisfiable";
        case 507: return "Insufficient Storage";
        default: return "HTTP " + std::to_string(status);
    }
}

}  // namespace

OfflineManager::OfflineManager(std::shared_ptr<HttpClient> http, std::filesystem::path dir,
                               std::int64_t quota_bytes)
    : http_(std::move(http)), dir_(std::move(dir)), quota_bytes_(quota_bytes) {}

std::filesystem::path OfflineManager::trackFilePath(const OfflineTrack& track) const {
    const std::filesystem::path stored(track.path);
    if (stored.is_absolute()) return stored;
    return dir_ / stored;
}

std::expected<void, ApiError> OfflineManager::validateTrackId(std::string_view track_id) {
    if (track_id.empty() || track_id == "." || track_id == ".." ||
        track_id.find('/') != std::string_view::npos ||
        track_id.find('\\') != std::string_view::npos) {
        return std::unexpected(ApiError{"offline: invalid track id", 400});
    }
    return {};
}

std::expected<std::vector<OfflineTrack>, ApiError> OfflineManager::readManifest() const {
    std::error_code ec;
    if (!std::filesystem::exists(manifestPath(), ec)) return std::vector<OfflineTrack>{};
    std::ifstream in(manifestPath());
    if (!in) return std::unexpected(ApiError{"offline: cannot read manifest", 0});
    try {
        const auto parsed = json::parse(in);
        if (!parsed.is_array()) return std::unexpected(ApiError{"offline: manifest is not an array", 0});
        std::vector<OfflineTrack> tracks;
        tracks.reserve(parsed.size());
        for (const auto& item : parsed) {
            OfflineTrack track;
            track.track_id = item.value("track_id", std::string{});
            track.title = item.value("title", std::string{});
            track.artist = item.value("artist", std::string{});
            track.album = item.value("album", std::string{});
            track.path = item.value("path", std::string{});
            track.total_bytes = item.value("total_bytes", std::int64_t{0});
            track.downloaded_bytes = item.value("downloaded_bytes", std::int64_t{0});
            track.state = item.value("state", std::string{STATE_READY});
            track.etag = item.value("etag", std::string{});
            tracks.push_back(std::move(track));
        }
        return tracks;
    } catch (const std::exception& e) {
        return std::unexpected(ApiError{std::string("offline: bad manifest: ") + e.what(), 0});
    }
}

std::expected<void, ApiError> OfflineManager::writeManifest(const std::vector<OfflineTrack>& tracks) const {
    std::error_code ec;
    std::filesystem::create_directories(dir_, ec);
    if (ec) return std::unexpected(ApiError{"offline: cannot create dir: " + ec.message(), 0});

    json items = json::array();
    for (const auto& track : tracks) {
        items.push_back(json{
            {"track_id", track.track_id},
            {"title", track.title},
            {"artist", track.artist},
            {"album", track.album},
            {"path", track.path},
            {"total_bytes", track.total_bytes},
            {"downloaded_bytes", track.downloaded_bytes},
            {"etag", track.etag},
            {"state", track.state},
        });
    }

    const auto tmp_path = dir_ / MANIFEST_TMP_NAME;
    {
        std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out) return std::unexpected(ApiError{"offline: cannot write manifest", 0});
        out << items.dump(2) << "\n";
        out.close();
        if (!out) {
            std::filesystem::remove(tmp_path, ec);
            return std::unexpected(ApiError{"offline: cannot write manifest", 0});
        }
    }
    // Атомарная замена: временный файл + rename (POSIX-rename поверх существующего).
    std::filesystem::rename(tmp_path, manifestPath(), ec);
    if (ec) {
        std::filesystem::remove(tmp_path);
        return std::unexpected(ApiError{"offline: cannot commit manifest: " + ec.message(), 0});
    }
    return {};
}

std::int64_t OfflineManager::usedBytesExcept(std::string_view skip_track_id) const {
    auto tracks = readManifest();
    if (!tracks) return 0;
    std::int64_t total = 0;
    for (const auto& track : *tracks) {
        if (track.track_id == skip_track_id) continue;
        total += fileSize(trackFilePath(track));
    }
    return total;
}

std::expected<std::vector<OfflineTrack>, ApiError> OfflineManager::list() const {
    return readManifest();
}

std::int64_t OfflineManager::used_bytes() const { return usedBytesExcept({}); }

std::expected<OfflineTrack, ApiError> OfflineManager::download(
    const std::string& track_id, const std::string& title, const std::string& artist,
    const std::string& album, const std::string& stream_url) {
    if (auto valid = validateTrackId(track_id); !valid) return std::unexpected(valid.error());

    auto tracks = readManifest();
    if (!tracks) return std::unexpected(tracks.error());

    OfflineTrack* existing = nullptr;
    for (auto& track : *tracks) {
        if (track.track_id == track_id) {
            existing = &track;
            break;
        }
    }

    const auto file_path = existing ? trackFilePath(*existing) : dir_ / track_id;

    // Идемпотентность: файл уже полный (манифест может отставать — чиним запись).
    if (existing && existing->total_bytes > 0) {
        const auto size = fileSize(file_path);
        if (size == existing->total_bytes) {
            bool dirty = false;
            if (existing->downloaded_bytes != size) {
                existing->downloaded_bytes = size;
                dirty = true;
            }
            if (existing->state != STATE_READY) {
                existing->state = STATE_READY;
                dirty = true;
            }
            if (dirty) {
                if (auto written = writeManifest(*tracks); !written) return std::unexpected(written.error());
            }
            return *existing;
        }
    }

    // Докачка: файл частичный, total из манифеста или ещё не известен.
    const std::int64_t on_disk = fileSize(file_path);
    std::int64_t resume_from = 0;
    if (on_disk > 0 && (!existing || existing->total_bytes <= 0 || on_disk < existing->total_bytes)) {
        resume_from = on_disk;  // on_disk >= total → файл битый, начнём заново
    }

    // Квота (предварительно, когда total известен из манифеста).
    if (existing && existing->total_bytes > 0) {
        const std::int64_t used_others = usedBytesExcept(track_id);
        if (used_others + existing->total_bytes > quota_bytes_) {
            return std::unexpected(ApiError{
                "offline quota exceeded: need " + std::to_string(existing->total_bytes) +
                    " bytes, " + std::to_string(quota_bytes_ - used_others) + " available",
                507});
        }
    }

    HttpRequest request;
    request.url = stream_url;
    request.headers["Accept"] = "*/*";
    if (resume_from > 0) request.headers["Range"] = "bytes=" + std::to_string(resume_from) + "-";

    auto response = http_->send(request);
    if (!response) {
        return std::unexpected(ApiError{"download failed: " + response.error().message, 0});
    }

    const auto etag = response->header("etag").value_or("");

    // 416: сервер говорит, что диапазон не существует — файл, возможно, уже полный.
    if (response->status == 416) {
        const auto range = parseContentRange(response->header("content-range").value_or(""));
        if (range && range->total > 0 && fileSize(file_path) == range->total) {
            OfflineTrack entry;
            entry.track_id = track_id;
            entry.title = title;
            entry.artist = artist;
            entry.album = album;
            entry.path = existing ? existing->path : track_id;
            entry.total_bytes = range->total;
            entry.downloaded_bytes = range->total;
            entry.state = STATE_READY;
            entry.etag = etag;
            if (existing) *existing = entry; else tracks->push_back(std::move(entry));
            if (auto written = writeManifest(*tracks); !written) return std::unexpected(written.error());
            return existing ? *existing : tracks->back();
        }
        return std::unexpected(ApiError{"download failed: HTTP 416 (range not satisfiable)", 416});
    }

    const bool partial = response->status == 206;
    const bool full = response->status == 200;
    if (!partial && !full) {
        const std::string detail = response->body.empty() ? statusText(response->status) : response->body;
        return std::unexpected(ApiError{"download failed: " + detail, response->status});
    }

    std::int64_t total = 0;
    if (partial) {
        const auto range = parseContentRange(response->header("content-range").value_or(""));
        if (!range || range->start < 0 || range->end < range->start || range->total <= 0) {
            return std::unexpected(ApiError{"download failed: bad Content-Range", response->status});
        }
        if (range->start != resume_from) {
            return std::unexpected(
                ApiError{"download failed: Content-Range start " + std::to_string(range->start) +
                             " != requested " + std::to_string(resume_from),
                         response->status});
        }
        total = range->total;
    } else {
        // 200: сервер проигнорировал Range — пишем заново с нуля.
        resume_from = 0;
        total = parseInt64(response->header("content-length").value_or(""))
                    .value_or(static_cast<std::int64_t>(response->body.size()));
        if (total <= 0) total = static_cast<std::int64_t>(response->body.size());
    }

    // Квота (после ответа — total мог быть известен только из Content-Range/Content-Length).
    const std::int64_t used_others = usedBytesExcept(track_id);
    if (used_others + total > quota_bytes_) {
        return std::unexpected(ApiError{
            "offline quota exceeded: need " + std::to_string(total) + " bytes, " +
                std::to_string(quota_bytes_ - used_others) + " available",
            507});
    }

    // Пишем тело: докачка — append, полный ответ — с нуля.
    {
        const auto mode = partial ? (std::ios::binary | std::ios::app) : (std::ios::binary | std::ios::trunc);
        if (partial && fileSize(file_path) != resume_from) {
            return std::unexpected(ApiError{"offline: file changed on disk, restart download", 0});
        }
        std::ofstream out(file_path, mode);
        if (!out) return std::unexpected(ApiError{"offline: cannot open file for writing", 0});
        out.write(response->body.data(), static_cast<std::streamsize>(response->body.size()));
        out.close();
        if (!out) return std::unexpected(ApiError{"offline: write failed", 0});
    }

    const std::int64_t written = fileSize(file_path);
    const bool complete = total > 0 && written == total;

    // Обновляем манифест в обоих случаях: failed сохраняет точку докачки.
    OfflineTrack entry;
    entry.track_id = track_id;
    entry.title = title;
    entry.artist = artist;
    entry.album = album;
    entry.path = existing ? existing->path : track_id;
    entry.total_bytes = total;
    entry.downloaded_bytes = written;
    entry.state = complete ? STATE_READY : STATE_FAILED;
    entry.etag = etag;
    if (existing) *existing = entry; else tracks->push_back(std::move(entry));
    if (auto saved = writeManifest(*tracks); !saved) return std::unexpected(saved.error());

    if (!complete) {
        return std::unexpected(ApiError{"offline download incomplete: got " + std::to_string(written) +
                                            " of " + std::to_string(total) + " bytes for '" + track_id + "'",
                                        0});
    }
    return existing ? *existing : tracks->back();
}

std::expected<void, ApiError> OfflineManager::remove(const std::string& track_id) {
    auto tracks = readManifest();
    if (!tracks) return std::unexpected(tracks.error());

    const auto found = std::find_if(tracks->begin(), tracks->end(),
                                    [&](const OfflineTrack& track) { return track.track_id == track_id; });
    if (found == tracks->end()) {
        return std::unexpected(ApiError{"offline track not found: " + track_id, 404});
    }

    std::error_code ec;
    std::filesystem::remove(trackFilePath(*found), ec);  // отсутствующий файл — не ошибка
    tracks->erase(found);
    return writeManifest(*tracks);
}

}  // namespace MBCore
