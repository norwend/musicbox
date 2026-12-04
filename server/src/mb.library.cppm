/* mb.library.cppm — сканирование библиотеки: TagLib → SQLite. */
module;

#include <taglib/fileref.h>
#include <taglib/tag.h>
#include <taglib/audioproperties.h>

export module mb.library;

export import std;
import mb.Db;

export namespace Mb {

struct ScanStats {
    int files{};
    int added{};
    int skipped{};
    int failed{};
};

ScanStats scan(Db& database, const std::vector<std::filesystem::path>& roots);

}  // namespace Mb

namespace {

bool hasAudioExtension(const std::filesystem::path& p) {
    static constexpr std::array<std::string_view, 9> k_extensions = {
        ".flac", ".mp3", ".wav", ".aiff", ".aif", ".ogg", ".opus", ".m4a", ".aac"};
    std::string ext = p.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (auto e : k_extensions) if (ext == e) return true;
    return false;
}

std::string formatOf(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (!ext.empty() && ext.front() == '.') ext.erase(ext.begin());
    return ext;
}

std::string utf8(const TagLib::String& s) { return s.to8Bit(true); }

}  // namespace

Mb::ScanStats Mb::scan(Db& database, const std::vector<std::filesystem::path>& roots) {
    ScanStats stats;
    for (const auto& root : roots) {
        std::error_code ec;
        if (!std::filesystem::exists(root, ec)) {
            std::cerr << "[warn] library root not found: " << root.string() << '\n';
            continue;
        }
        for (const auto& entry : std::filesystem::recursive_directory_iterator(
                 root, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (ec) break;
            if (!entry.is_regular_file(ec)) continue;
            const auto path = entry.path();
            if (!hasAudioExtension(path)) continue;
            ++stats.files;
            const std::string path_str = path.string();
            try {
                if (database.trackExists(path_str)) { ++stats.skipped; continue; }

                TagLib::FileRef file(path_str.c_str());
                if (file.isNull() || !file.tag() || !file.audioProperties()) {
                    ++stats.failed;
                    continue;
                }
                const TagLib::Tag* tag = file.tag();
                std::string title = utf8(tag->title());
                std::string artist = utf8(tag->artist());
                std::string album = utf8(tag->album());
                std::string genre = utf8(tag->genre());
                const int year = static_cast<int>(tag->year());
                const int track_no = static_cast<int>(tag->track());
                if (title.empty()) title = path.stem().string();
                if (artist.empty()) artist = "Unknown Artist";
                if (album.empty()) album = "Unknown Album";

                const auto artist_id = database.getOrCreateArtist(artist);
                const auto album_id = database.getOrCreateAlbum(artist_id, album, year, genre);
                database.insertTrack(album_id, artist_id, title, track_no,
                                      file.audioProperties()->lengthInSeconds(),
                                      formatOf(path), path_str);
                ++stats.added;
            } catch (const std::exception&) {
                ++stats.failed;
            }
        }
    }
    return stats;
}
