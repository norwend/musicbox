// mb-tags-tests: авто-теги (POST /api/v1/library/enrich) — офлайн-проверка
// выборки кандидатов (scope missing/all) и применения метаданных к БД
// (updateTrackMetadata/updateAlbumMetadata) без сервера и сети.
import std;
import mb.db;

int main() {
    int failures = 0;
    const auto check = [&](bool ok, const char* what) {
        if (!ok) {
            std::cerr << "FAIL: " << what << '\n';
            ++failures;
        }
    };

    std::error_code ec;
    auto dir = std::filesystem::temp_directory_path(ec);
    if (ec) dir = std::filesystem::current_path();
    dir /= "mb-tags-tests-" +
           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    Mb::Db database(dir / "tags.sqlite");

    // Скан без тегов пишет служебные "Unknown Artist"/"Unknown Album" — их и
    // считаем отсутствующими для scope:"missing".
    const auto unknown_artist = database.getOrCreateArtist("Unknown Artist");
    const auto unknown_album = database.getOrCreateAlbum(unknown_artist, "Unknown Album", 0, "");
    const auto track_id = database.insertTrack(unknown_album, unknown_artist, "01-alpha", 1, 10,
                                               "flac", (dir / "01-alpha.flac").string(), "local", 0);

    const auto missing = database.tracksForEnrich("missing", 50);
    check(missing.size() == 1 && missing[0].id == track_id,
          "scope=missing picks track with Unknown tags");
    check(database.tracksForEnrich("all", 50).size() == 1, "scope=all picks every track");
    check(database.tracksForEnrich("missing", 0).empty(), "limit=0 selects nothing");

    // scope=missing: заполняем только пустые/служебные поля.
    auto changed = database.updateTrackMetadata(track_id, "Alpha", "Test Artist", "Test Album",
                                                2020, "rock", false);
    // Название трека уже непустое (скан подставил имя файла) — missing его не
    // трогает; исполнитель/альбом служебные, поэтому заполняются.
    check(!changed.title && changed.artist && changed.album && changed.year && changed.genre,
          "missing: only missing fields changed");

    auto track = database.track(track_id);
    check(track && track->title == "01-alpha" && track->artist == "Test Artist" &&
              track->album == "Test Album",
          "missing: track metadata written");
    check(track && track->album_id == unknown_album, "missing: album row updated in place");
    std::optional<Mb::AlbumRow> album;
    if (track) album = database.album(track->album_id);
    check(album && album->title == "Test Album" && album->artist == "Test Artist" &&
              album->year == 2020 && album->genre == "rock",
          "missing: album metadata written");

    // Повторное применение в missing не перезаписывает непустые поля.
    changed = database.updateTrackMetadata(track_id, "Beta", "Other Artist", "Other Album", 2021,
                                           "pop", false);
    check(!changed.any(), "missing: existing fields untouched");
    track = database.track(track_id);
    check(track && track->title == "01-alpha" && track->artist == "Test Artist",
          "missing: values preserved");

    // scope=all: перезапись; строка альбома правится на месте (id не меняется).
    const auto album_id = track ? track->album_id : 0;
    changed = database.updateTrackMetadata(track_id, "Alpha 2", "Other Artist", "Other Album",
                                           2021, "pop", true);
    check(changed.title && changed.artist && changed.album && changed.year && changed.genre,
          "all: all fields changed");
    track = database.track(track_id);
    check(track && track->title == "Alpha 2" && track->artist == "Other Artist" &&
              track->album == "Other Album" && track->album_id == album_id,
          "all: metadata overwritten");
    album = database.album(album_id);
    check(album && album->title == "Other Album" && album->artist == "Other Artist" &&
              album->year == 2021 && album->genre == "pop",
          "all: album overwritten in place");

    // Полностью размеченный трек в missing больше не попадает.
    check(database.tracksForEnrich("missing", 50).empty(),
          "missing: fully tagged track not selected");

    // Пустые значения от провайдера означают «нет данных» и не стирают поля.
    changed = database.updateTrackMetadata(track_id, "", "", "", 0, "", true);
    check(!changed.any(), "empty provider values never erase fields");

    // updateAlbumMetadata напрямую (album-scope авто-тегов).
    const auto album_changed =
        database.updateAlbumMetadata(album_id, "Third Album", "Third Artist", 1999, "jazz", true);
    check(album_changed.album && album_changed.artist && album_changed.year &&
              album_changed.genre,
          "updateAlbumMetadata: all fields changed");
    album = database.album(album_id);
    check(album && album->title == "Third Album" && album->artist == "Third Artist" &&
              album->year == 1999 && album->genre == "jazz",
          "updateAlbumMetadata: written");

    // Кэш текстов (track_lyrics): вставка, чтение, upsert.
    check(!database.lyrics(track_id).has_value(), "lyrics: cache starts empty");
    database.saveLyrics(track_id, "line 1", "[00:01.00]line 1", "lrclib");
    auto lyrics = database.lyrics(track_id);
    check(lyrics && lyrics->plain == "line 1" && lyrics->synced == "[00:01.00]line 1" &&
              lyrics->source == "lrclib",
          "lyrics: cache roundtrip");
    database.saveLyrics(track_id, "line 2", "", "provider");
    lyrics = database.lyrics(track_id);
    check(lyrics && lyrics->plain == "line 2" && lyrics->synced.empty(),
          "lyrics: cache upsert");

    std::filesystem::remove_all(dir, ec);

    if (failures == 0) {
        std::cout << "mb-tags-tests: OK\n";
        return 0;
    }
    std::cerr << "mb-tags-tests: " << failures << " failure(s)\n";
    return 1;
}
