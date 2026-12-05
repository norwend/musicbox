// mb-cover-tests: извлечение встроенных обложек из тегов при скане (BUG-5).
// Фикстура генерируется тут же: минимальный MP3 (кадры MPEG-1 Layer III) с
// ID3v2.3-тегом и APIC-кадром (JPEG) — без ffmpeg и бинарных файлов в
// репозитории. Проверяем data/art/{album_id}.jpg, cover_path в БД,
// альбом без обложки и бэкфилл уже проиндексированной библиотеки.
import std;
import mb.db;
import mb.library;

namespace {

// ID3v2.3 frame: 4-байтовый id, plain big-endian размер, 2 байта флагов.
void pushFrame(std::vector<std::uint8_t>& tag, const char (&id)[5],
               const std::vector<std::uint8_t>& data) {
    for (int i = 0; i < 4; ++i) tag.push_back(static_cast<std::uint8_t>(id[i]));
    for (int shift = 24; shift >= 0; shift -= 8) {
        tag.push_back(static_cast<std::uint8_t>((data.size() >> shift) & 0xffu));
    }
    tag.push_back(0);  // flags
    tag.push_back(0);
    tag.insert(tag.end(), data.begin(), data.end());
}

void pushTextFrame(std::vector<std::uint8_t>& tag, const char (&id)[5],
                   const std::string& value) {
    std::vector<std::uint8_t> data{0};  // ISO-8859-1
    data.insert(data.end(), value.begin(), value.end());
    pushFrame(tag, id, data);
}

}  // namespace

int main() {
    int failures = 0;
    const auto check = [&](bool ok, const char* what) {
        if (!ok) {
            std::cerr << "FAIL: " << what << '\n';
            ++failures;
        }
    };

    // Валидный JPEG 8×8 (JPEG SOI ... EOI) — тем же байтовым массивом
    // проверяем, что скан сохраняет обложку байт-в-байт.
    static constexpr unsigned char COVER_JPEG[] = {
        0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01,
        0x02, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0xff, 0xfe, 0x00, 0x0f,
        0x4c, 0x61, 0x76, 0x63, 0x36, 0x33, 0x2e, 0x31, 0x2e, 0x31, 0x30, 0x32,
        0x00, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x08, 0x04, 0x04, 0x04, 0x04, 0x04,
        0x05, 0x05, 0x05, 0x05, 0x05, 0x05, 0x06, 0x06, 0x06, 0x06, 0x06, 0x06,
        0x06, 0x06, 0x06, 0x06, 0x06, 0x06, 0x06, 0x07, 0x07, 0x07, 0x08, 0x08,
        0x08, 0x07, 0x07, 0x07, 0x06, 0x06, 0x07, 0x07, 0x08, 0x08, 0x08, 0x08,
        0x09, 0x09, 0x09, 0x08, 0x08, 0x08, 0x08, 0x09, 0x09, 0x0a, 0x0a, 0x0a,
        0x0c, 0x0c, 0x0b, 0x0b, 0x0e, 0x0e, 0x0e, 0x11, 0x11, 0x14, 0xff, 0xc4,
        0x00, 0x4c, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x01, 0x01, 0x01,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x06, 0x07, 0x10, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x11, 0x01,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0xff, 0xc0, 0x00, 0x11, 0x08, 0x00, 0x08, 0x00,
        0x08, 0x03, 0x01, 0x22, 0x00, 0x02, 0x11, 0x00, 0x03, 0x11, 0x00, 0xff,
        0xda, 0x00, 0x0c, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3f,
        0x00, 0x8b, 0x00, 0x4d, 0x7f, 0x7f, 0xff, 0xd9};

    // Минимальный MP3: 40 кадров MPEG-1 Layer III, 44.1 кГц, 32 кбит/с
    // (длина кадра 144 * 32000 / 44100 = 104 байта). Данные не декодируются,
    // TagLib нужен только достоверный заголовок и audioProperties.
    const auto writeMp3 = [&](const std::filesystem::path& path, const char* title,
                              const char* album, bool with_cover) {
        std::vector<std::uint8_t> tag;
        pushTextFrame(tag, "TIT2", title);
        pushTextFrame(tag, "TPE1", "Cover Artist");
        pushTextFrame(tag, "TALB", album);
        pushTextFrame(tag, "TRCK", "1");
        pushTextFrame(tag, "TYER", "2024");
        if (with_cover) {
            std::vector<std::uint8_t> picture{0};  // ISO-8859-1
            const std::string mime = "image/jpeg";
            picture.insert(picture.end(), mime.begin(), mime.end());
            picture.push_back(0);     // конец mime
            picture.push_back(0x03);  // FrontCover
            picture.push_back(0);     // пустое описание
            picture.insert(picture.end(), COVER_JPEG, COVER_JPEG + sizeof(COVER_JPEG));
            pushFrame(tag, "APIC", picture);
        }

        std::ofstream out(path, std::ios::binary);
        if (!out) return false;
        out.write("ID3", 3);
        out.put(0x03);  // ID3v2.3
        out.put(0x00);  // flags
        out.put(0x00);  // размер — syncsafe, 4 байта по 7 бит
        for (int shift = 21; shift >= 0; shift -= 7) {
            out.put(static_cast<char>((tag.size() >> shift) & 0x7fu));
        }
        out.write(reinterpret_cast<const char*>(tag.data()),
                  static_cast<std::streamsize>(tag.size()));
        const std::array<unsigned char, 4> header{0xff, 0xfb, 0x10, 0x00};
        std::array<char, 100> silence{};
        for (int frame = 0; frame < 40; ++frame) {
            out.write(reinterpret_cast<const char*>(header.data()),
                      static_cast<std::streamsize>(header.size()));
            out.write(silence.data(), static_cast<std::streamsize>(silence.size()));
        }
        return static_cast<bool>(out);
    };

    const auto readBytes = [](const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(in)),
                                         std::istreambuf_iterator<char>());
    };

    std::error_code ec;
    auto dir = std::filesystem::temp_directory_path(ec);
    if (ec) dir = std::filesystem::current_path();
    dir /= "mb-cover-tests-" +
           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    const auto library = dir / "library";
    const auto data_dir = dir / "data";
    const auto art_dir = data_dir / "art";
    std::filesystem::create_directories(library / "Cover Artist" / "Cover Album", ec);
    std::filesystem::create_directories(library / "Cover Artist" / "Plain Album", ec);
    std::filesystem::create_directories(data_dir, ec);

    check(writeMp3(library / "Cover Artist" / "Cover Album" / "01-with-cover.mp3",
                   "With Cover", "Cover Album", true),
          "fixture: mp3 with ID3v2 APIC written");
    check(writeMp3(library / "Cover Artist" / "Plain Album" / "01-no-cover.mp3",
                   "No Cover", "Plain Album", false),
          "fixture: mp3 without cover written");

    Mb::Db database(data_dir / "musicbox.db");
    auto stats = Mb::scan(database, {library}, {}, "local", art_dir);
    check(stats.added == 2 && stats.failed == 0, "scan imports both fixture tracks");

    const auto albumByTitle = [&](const std::string& title) -> std::optional<Mb::AlbumRow> {
        for (const auto& album : database.albums("title")) {
            if (album.title == title) return album;
        }
        return std::nullopt;
    };
    const auto with_cover = albumByTitle("Cover Album");
    const auto plain = albumByTitle("Plain Album");
    check(with_cover.has_value() && plain.has_value(), "albums created by scan");

    if (with_cover) {
        const auto expected_path = art_dir / (std::to_string(with_cover->id) + ".jpg");
        check(with_cover->cover_path == expected_path.string(),
              "cover_path points to data/art/{album_id}.jpg");
        check(std::filesystem::exists(expected_path), "art file extracted from ID3v2 APIC");
        const auto bytes = readBytes(expected_path);
        check(bytes.size() == sizeof(COVER_JPEG), "art file has embedded picture size");
        check(!bytes.empty() && bytes.front() == 0xff && bytes[1] == 0xd8,
              "art file is a JPEG (SOI marker)");
        check(bytes == std::vector<std::uint8_t>(COVER_JPEG, COVER_JPEG + sizeof(COVER_JPEG)),
              "art bytes equal the embedded picture");
    }

    if (plain) {
        check(plain->cover_path.empty(), "album without embedded cover keeps cover_path empty");
        check(!std::filesystem::exists(art_dir / (std::to_string(plain->id) + ".jpg")),
              "album without embedded cover writes no art file");
    }

    // Бэкфилл: существующая библиотека (рескан пропускает треки) должна
    // восстановить обложку, если cover_path пуст.
    if (with_cover) {
        std::filesystem::remove(art_dir / (std::to_string(with_cover->id) + ".jpg"), ec);
        database.setAlbumCover(with_cover->id, "");
        stats = Mb::scan(database, {library}, {}, "local", art_dir);
        check(stats.added == 0 && stats.skipped == 2, "rescan skips existing tracks");
        const auto restored = database.album(with_cover->id);
        check(restored && !restored->cover_path.empty(),
              "rescan backfills cover_path for existing albums");
        check(std::filesystem::exists(art_dir / (std::to_string(with_cover->id) + ".jpg")),
              "rescan restores art file for existing albums");
    }

    // Вызов без явного art_dir (как в watch/import/rescan) использует
    // <каталог БД>/art — data_dir/art в этой фикстуре.
    if (with_cover) {
        std::filesystem::remove(art_dir / (std::to_string(with_cover->id) + ".jpg"), ec);
        database.setAlbumCover(with_cover->id, "");
        Mb::scan(database, {library}, {});
        const auto restored = database.album(with_cover->id);
        check(restored && restored->cover_path ==
                              (art_dir / (std::to_string(with_cover->id) + ".jpg")).string(),
              "default art dir is <db dir>/art");
    }

    std::filesystem::remove_all(dir, ec);
    if (failures == 0) {
        std::cout << "mb-cover-tests: OK\n";
        return 0;
    }
    std::cerr << "mb-cover-tests: " << failures << " failure(s)\n";
    return 1;
}
