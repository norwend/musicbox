/* mb.library.cppm — сканирование библиотеки: TagLib → SQLite. */
module;

#include <taglib/fileref.h>
#include <taglib/tag.h>
#include <taglib/audioproperties.h>
#include <taglib/mpegfile.h>
#include <taglib/id3v2tag.h>
#include <taglib/attachedpictureframe.h>
#include <taglib/flacfile.h>
#include <taglib/flacpicture.h>

export module mb.library;

export import std;
import mb.db;
import mb.cue;
import mb.proc;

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
// art_dir: куда сохранять встроенные обложки (data/art). Пусто — <каталог БД>/art.
ScanStats scan(Db& database, const std::vector<std::filesystem::path>& roots,
               const std::filesystem::path& split_dir,
               const std::string& provenance = "local",
               const std::filesystem::path& art_dir = {});

}  // namespace Mb

namespace {

bool hasAudioExtension(const std::filesystem::path& p) {
    static constexpr std::array<std::string_view, 9> AUDIO_EXTENSIONS = {
        ".flac", ".mp3", ".wav", ".aiff", ".aif", ".ogg", ".opus", ".m4a", ".aac"};
    std::string ext = p.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (auto e : AUDIO_EXTENSIONS) if (ext == e) return true;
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

// Встроенная обложка из тегов: ID3v2 APIC (MP3) или FLAC PICTURE. Предпочитаем
// FrontCover, иначе — первую картинку. Пустой вектор — обложки нет.
std::vector<std::uint8_t> embeddedCover(TagLib::File* file) {
    if (!file) return {};
    if (auto* flac = dynamic_cast<TagLib::FLAC::File*>(file)) {
        const auto pictures = flac->pictureList();
        const TagLib::FLAC::Picture* chosen = nullptr;
        for (const auto* picture : pictures) {
            if (!picture) continue;
            if (picture->type() == TagLib::FLAC::Picture::FrontCover) {
                chosen = picture;
                break;
            }
            if (!chosen) chosen = picture;
        }
        if (!chosen) return {};
        const TagLib::ByteVector bytes = chosen->data();
        return std::vector<std::uint8_t>(bytes.data(), bytes.data() + bytes.size());
    }
    if (auto* mpeg = dynamic_cast<TagLib::MPEG::File*>(file)) {
        const TagLib::ID3v2::Tag* tag = mpeg->ID3v2Tag();
        if (!tag) return {};
        const TagLib::ID3v2::FrameList& frames = tag->frameList("APIC");
        const TagLib::ID3v2::AttachedPictureFrame* chosen = nullptr;
        for (const auto* frame : frames) {
            const auto* picture =
                dynamic_cast<const TagLib::ID3v2::AttachedPictureFrame*>(frame);
            if (!picture) continue;
            if (picture->type() == TagLib::ID3v2::AttachedPictureFrame::FrontCover) {
                chosen = picture;
                break;
            }
            if (!chosen) chosen = picture;
        }
        if (!chosen) return {};
        const TagLib::ByteVector bytes = chosen->picture();
        return std::vector<std::uint8_t>(bytes.data(), bytes.data() + bytes.size());
    }
    return {};
}

// Сохраняет обложку как data/art/{album_id}.jpg (BUG-5) и пишет cover_path в БД.
bool saveAlbumCover(Mb::Db& database, std::int64_t album_id,
                    const std::filesystem::path& art_dir,
                    const std::vector<std::uint8_t>& bytes) {
    if (bytes.empty() || art_dir.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(art_dir, ec);
    if (ec) return false;
    const auto cover_path = art_dir / (std::to_string(album_id) + ".jpg");
    std::ofstream out(cover_path, std::ios::binary);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (!out) return false;
    database.setAlbumCover(album_id, cover_path.string());
    return true;
}

// Заполняет cover_path встроенной обложкой, если он ещё пуст (обложку от
// аддона-обогащения не перезаписываем). Открывает файл заново — используется
// для уже проиндексированных треков, которые рескан пропускает.
void ensureAlbumCover(Mb::Db& database, std::int64_t album_id,
                      const std::filesystem::path& track_path,
                      const std::filesystem::path& art_dir) {
    if (art_dir.empty()) return;
    const auto album = database.album(album_id);
    if (!album || !album->cover_path.empty()) return;
    TagLib::FileRef file(track_path.string().c_str());
    if (file.isNull() || !file.file()) return;
    saveAlbumCover(database, album_id, art_dir, embeddedCover(file.file()));
}

void indexFile(Mb::Db& database, const std::filesystem::path& path, Mb::ScanStats& stats,
               const std::string& provenance, const std::filesystem::path& art_dir) {
    const std::string path_str = path.string();
    try {
        if (database.trackExists(path_str)) {
            ++stats.skipped;
            // Бэкфилл для библиотек, проиндексированных до фикса BUG-5.
            if (const auto album_id = database.albumIdForTrackPath(path_str)) {
                ensureAlbumCover(database, *album_id, path, art_dir);
            }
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
        // Встроенная обложка из тегов (ID3v2 APIC / FLAC PICTURE) → data/art/{album_id}.jpg.
        if (!art_dir.empty()) {
            if (const auto album_row = database.album(album_id);
                !album_row || album_row->cover_path.empty()) {
                saveAlbumCover(database, album_id, art_dir, embeddedCover(file.file()));
            }
        }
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
                       const std::filesystem::path& split_dir, const std::string& provenance,
                       const std::filesystem::path& art_dir) {
    ScanStats stats;
    // По умолчанию обложки лежат рядом с БД: <data>/art (так их создаёт main.cpp).
    const std::filesystem::path covers_dir =
        art_dir.empty() ? database.dataDir() / "art" : art_dir;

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
            indexFile(database, path, stats, provenance, covers_dir);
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
                    std::vector<std::string> argv{"ffmpeg", "-hide_banner", "-loglevel",
                                                  "error", "-y", "-i", audio.string(),
                                                  "-ss", std::to_string(track.start)};
                    if (track.duration > 0) {
                        argv.push_back("-t");
                        argv.push_back(std::to_string(track.duration));
                    }
                    argv.insert(argv.end(),
                                {"-map", "0:a:0", "-map_metadata", "-1", "-c:a", "flac",
                                 "-metadata", "title=" + title, "-metadata",
                                 "artist=" + artist, "-metadata", "album=" + album,
                                 "-metadata", "track=" + std::to_string(track.number),
                                 out_path.string()});
                    if (Mb::runProcess(argv) != 0) {
                        ++stats.warnings;
                        std::cerr << "[warn] cue split failed: " << entry.cue_path.string()
                                  << " track " << track.number << '\n';
                        // Fallback по доке: файл целиком.
                        indexFile(database, audio, stats, provenance, covers_dir);
                        continue;
                    }
                }
                indexFile(database, out_path, stats, provenance, covers_dir);
            }
        }
    }
    return stats;
}
