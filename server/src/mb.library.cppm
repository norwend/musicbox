/* mb.library.cppm — сканирование библиотеки: TagLib → SQLite. */
module;

#include <taglib/fileref.h>
#include <taglib/tag.h>
#include <taglib/audioproperties.h>

export module mb.library;

export import std;
import mb.db;
import mb.cue;

export namespace Mb {

struct ScanStats {
    int files{};
    int added{};
    int skipped{};
    int failed{};
    int warnings{};
};

ScanStats scan(Db& database, const std::vector<std::filesystem::path>& roots);

// split_dir: куда ffmpeg складывает части cue-файлов; пустой путь — cue не обрабатывать.
// provenance: источник индексируемых треков ("local" — владелец, "federated:<actor>" — друг).
ScanStats scan(Db& database, const std::vector<std::filesystem::path>& roots,
               const std::filesystem::path& split_dir,
               const std::string& provenance = "local");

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

namespace {

std::string safePart(std::string name) {
    std::string out;
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '-' || c == '_';
        out.push_back(ok ? c : '_');
    }
    return out.empty() ? "track" : out;
}

std::string fnv1aHex(const std::string& value) {
    std::uint64_t hash = 1469598103934665603ull;
    for (const unsigned char c : value) {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    std::ostringstream hex;
    hex << std::hex << hash;
    return hex.str();
}

std::string shellQuote(const std::string& value) {
    std::string out = "\"";
    for (const char c : value) {
        if (c == '"' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

void indexFile(Mb::Db& database, const std::filesystem::path& path, Mb::ScanStats& stats,
               const std::string& provenance) {
    const std::string path_str = path.string();
    try {
        if (database.trackExists(path_str)) {
            ++stats.skipped;
            return;
        }
        TagLib::FileRef file(path_str.c_str());
        if (file.isNull() || !file.tag() || !file.audioProperties()) {
            ++stats.failed;
            return;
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

        // Размер файла для квот/GC; при ошибке (файл исчез) считаем 0.
        std::error_code size_ec;
        const auto file_size = std::filesystem::file_size(path, size_ec);
        const std::int64_t size_bytes = size_ec ? 0 : static_cast<std::int64_t>(file_size);

        const auto artist_id = database.getOrCreateArtist(artist);
        const auto album_id = database.getOrCreateAlbum(artist_id, album, year, genre);
        database.insertTrack(album_id, artist_id, title, track_no,
                             file.audioProperties()->lengthInSeconds(), formatOf(path), path_str,
                             provenance, size_bytes);
        ++stats.added;
    } catch (const std::exception&) {
        ++stats.failed;
    }
}

struct CueEntry {
    std::filesystem::path cue_path;
    Mb::CueSheet sheet;
};

}  // namespace

Mb::ScanStats Mb::scan(Mb::Db& database, const std::vector<std::filesystem::path>& roots) {
    return scan(database, roots, {});
}

Mb::ScanStats Mb::scan(Mb::Db& database, const std::vector<std::filesystem::path>& roots,
                       const std::filesystem::path& split_dir, const std::string& provenance) {
    ScanStats stats;

    // 1) Собрать cue-листы и «занятые» ими аудиофайлы.
    std::vector<CueEntry> cues;
    std::unordered_set<std::string> claimed;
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
            if (path.extension() != ".cue") continue;
            std::ifstream in(path);
            if (!in) continue;
            const std::string text((std::istreambuf_iterator<char>(in)),
                                   std::istreambuf_iterator<char>());
            const auto sheet = Mb::parseCue(text);
            if (!sheet) {
                ++stats.warnings;
                std::cerr << "[warn] bad cue: " << path.string() << '\n';
                continue;
            }
            for (const auto& track : sheet->tracks) {
                if (!track.file.empty()) {
                    claimed.insert((path.parent_path() / track.file).string());
                }
            }
            cues.push_back(CueEntry{path, *sheet});
        }
    }

    // 2) Обычный импорт; файлы, описанные в cue (внешнем или встроенном), целиком не импортируем.
    for (const auto& root : roots) {
        std::error_code ec;
        if (!std::filesystem::exists(root, ec)) continue;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(
                 root, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (ec) break;
            if (!entry.is_regular_file(ec)) continue;
            const auto path = entry.path();
            if (!hasAudioExtension(path)) continue;
            ++stats.files;
            if (claimed.contains(path.string())) continue;  // обработает cue-пайплайн

            // Встроенный CUESHEET (FLAC metadata block type 5). Внешний .cue имеет
            // приоритет: если файл им описан, он уже в claimed и сюда не попадёт.
            // Без split_dir разбиения нет — файл импортируется целиком, как раньше.
            if (!split_dir.empty() && formatOf(path) == "flac") {
                if (auto embedded = Mb::readEmbeddedCuesheet(path)) {
                    for (auto& track : embedded->tracks) {
                        track.file = path.filename().string();  // источник — сам FLAC
                    }
                    claimed.insert(path.string());
                    cues.push_back(CueEntry{path, std::move(*embedded)});
                    continue;
                }
            }
            indexFile(database, path, stats, provenance);
        }
    }

    // 3) Разбиение cue через ffmpeg и индексация частей.
    if (!split_dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(split_dir, ec);
        for (const auto& entry : cues) {
            const std::string prefix = fnv1aHex(entry.cue_path.string());
            for (std::size_t i = 0; i < entry.sheet.tracks.size(); ++i) {
                const auto& track = entry.sheet.tracks[i];
                if (track.file.empty()) {
                    ++stats.warnings;
                    continue;
                }
                const auto audio = entry.cue_path.parent_path() / track.file;
                if (!std::filesystem::exists(audio, ec)) {
                    ++stats.warnings;
                    continue;
                }
                const std::string title =
                    track.title.empty() ? "Track " + std::to_string(track.number) : track.title;
                const std::string artist =
                    track.performer.empty()
                        ? (entry.sheet.album_performer.empty() ? "Unknown Artist"
                                                               : entry.sheet.album_performer)
                        : track.performer;
                const std::string album =
                    entry.sheet.album_title.empty()
                        ? entry.cue_path.parent_path().filename().string()
                        : entry.sheet.album_title;

                std::ostringstream num;
                num << std::setw(2) << std::setfill('0') << track.number;
                const auto out_path = split_dir /
                                      (prefix + "-" + num.str() + "-" + safePart(title) + ".flac");
                if (!std::filesystem::exists(out_path, ec)) {
                    std::ostringstream cmd;
                    cmd << "ffmpeg -hide_banner -loglevel error -y -i "
                        << shellQuote(audio.string()) << " -ss " << track.start;
                    if (track.duration > 0) cmd << " -t " << track.duration;
                    cmd << " -map 0:a:0 -map_metadata -1 -c:a flac"
                        << " -metadata title=" << shellQuote(title)
                        << " -metadata artist=" << shellQuote(artist)
                        << " -metadata album=" << shellQuote(album)
                        << " -metadata track=" << track.number << " "
                        << shellQuote(out_path.string());
                    if (std::system(cmd.str().c_str()) != 0) {
                        ++stats.warnings;
                        std::cerr << "[warn] cue split failed: " << entry.cue_path.string()
                                  << " track " << track.number << '\n';
                        // Fallback по доке: файл целиком.
                        indexFile(database, audio, stats, provenance);
                        continue;
                    }
                }
                indexFile(database, out_path, stats, provenance);
            }
        }
    }
    return stats;
}
