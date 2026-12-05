// mb-dbreset-tests: REMARK-3 — полный сброс библиотечных таблиц (settings,
// конфиги провайдеров и служебные данные при этом сохраняются).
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
    dir /= "mb-dbreset-tests-" +
           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    Mb::Db database(dir / "dbreset.sqlite");

    // Settings и конфиг провайдера должны пережить сброс библиотеки.
    database.setSetting("library.roots", R"(["/a"])");
    database.setSetting("profile.display_name", "Owner");
    database.setPluginConfig("org.example.provider", R"({"token":"x"})");
    database.saveActivity("activity-1", "Listen", "me", "{}", "out", "track:1");

    // Библиотечный контент: артист/альбом/трек и все дочерние таблицы.
    const auto artist_id = database.getOrCreateArtist("Test Artist");
    const auto album_id = database.getOrCreateAlbum(artist_id, "Test Album", 2024, "rock");
    const auto track_id = database.insertTrack(album_id, artist_id, "Alpha", 1, 10, "flac",
                                               (dir / "01-alpha.flac").string(), "local", 0);
    const auto playlist_id = database.createPlaylist("Mix", "", "private");
    database.addPlaylistTracks(playlist_id, {track_id});
    database.addFavorite("track", track_id);
    database.recordPlay(track_id, 0);
    database.saveJob("job-1", "scan", "done", 100, "log", "{}", "");
    database.saveLyrics(track_id, "line", "", "test");

    check(database.setting("library.roots").value_or("") == R"(["/a"])", "setting read");
    check(database.setting("profile.display_name").value_or("") == "Owner", "profile setting read");
    check(!database.setting("missing.key").has_value(), "missing setting is nullopt");
    check(database.setting("missing.key", "fallback") == "fallback",
          "fallback overload keeps old callers working");
    check(database.setting("profile.display_name", "fallback") == "Owner",
          "fallback overload returns stored value");

    check(database.allTracks(100).size() == 1, "track present before reset");
    check(database.albums("title").size() == 1, "album present before reset");
    check(database.artists().size() == 1, "artist present before reset");
    check(database.playlists().size() == 1, "playlist present before reset");
    check(database.playlistTrackIds(playlist_id).size() == 1, "playlist item present before reset");
    check(database.favoriteIds("track").size() == 1, "favorite present before reset");
    check(database.recentPlays(10).size() == 1, "play present before reset");
    check(database.loadJobs().size() == 1, "job present before reset");
    check(database.lyrics(track_id).has_value(), "track_lyrics child present before reset");

    database.resetLibrary();

    check(database.allTracks(100).empty(), "tracks empty after reset");
    check(database.albums("title").empty(), "albums empty after reset");
    check(database.artists().empty(), "artists empty after reset");
    check(database.playlists().empty(), "playlists empty after reset");
    check(database.playlistTrackIds(playlist_id).empty(), "playlist_items empty after reset");
    check(database.favoriteIds("track").empty(), "favorites empty after reset");
    check(database.recentPlays(10).empty(), "plays empty after reset");
    check(database.loadJobs().empty(), "jobs empty after reset");
    check(!database.lyrics(track_id).has_value(), "track_lyrics child empty after reset");

    // Служебные данные не тронуты.
    check(database.setting("profile.display_name").value_or("") == "Owner",
          "profile setting survives reset");
    check(database.setting("library.roots").value_or("") == R"(["/a"])",
          "library.roots setting survives reset");
    check(database.pluginConfig("org.example.provider") == R"({"token":"x"})",
          "provider config survives reset");
    check(database.hasActivity("activity-1"), "activity survives reset");

    std::filesystem::remove_all(dir, ec);

    if (failures == 0) {
        std::cout << "mb-dbreset-tests: OK\n";
        return 0;
    }
    std::cerr << "mb-dbreset-tests: " << failures << " failure(s)\n";
    return 1;
}
