// mb-search-tests: /api/v1/search — BUG-18, поиск без учёта регистра.
// SQLite LIKE регистронезависим только для ASCII, поэтому Database::search
// приводит обе стороны сравнения к нижнему регистру Unicode-функцией mb_lower().
// Здесь проверяем кириллицу (заголовок/исполнитель/альбом), латиницу с
// диакритикой, прежнее ASCII-поведение, LIMIT 100, ORDER BY и то, что запрос
// остаётся bind-параметром (инъекция ничего не ломает).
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
    dir /= "mb-search-tests-" +
           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    Mb::Db database(dir / "search.sqlite");

    // --- Кириллица в title: «нон» находит «Нон стоп» (владелец, m01138/m01140).
    const auto ru_artist = database.getOrCreateArtist("Русские");
    const auto ru_album = database.getOrCreateAlbum(ru_artist, "Сборник", 2005, "pop");
    const auto non_stop = database.insertTrack(ru_album, ru_artist, "Нон стоп", 1, 200, "mp3",
                                               (dir / "01-non-stop.mp3").string(), "local", 0);
    const auto other_song = database.insertTrack(ru_album, ru_artist, "Другая песня", 2, 180, "mp3",
                                                 (dir / "02-other.mp3").string(), "local", 0);

    for (const char* query : {"нон", "Нон", "НОН", "стоп", "НОН СТОП"}) {
        const auto found = database.search(query);
        check(found.size() == 1 && found[0].id == non_stop,
              "Cyrillic title search is case-insensitive");
    }
    check(database.search("такая").empty(), "Cyrillic title search is still substring-exact");

    // --- Кириллица в исполнителе и альбоме.
    const auto mt_artist = database.getOrCreateArtist("Мумий Тролль");
    const auto mt_album = database.getOrCreateAlbum(mt_artist, "Морская", 1997, "rock");
    const auto mt_track = database.insertTrack(mt_album, mt_artist, "Владивосток 2000", 1, 250,
                                               "mp3", (dir / "03-vladivostok.mp3").string(),
                                               "local", 0);
    check(database.search("мумий").size() == 1 && database.search("мумий")[0].id == mt_track,
          "Cyrillic artist search is case-insensitive (lower)");
    check(database.search("МУМИЙ").size() == 1 && database.search("МУМИЙ")[0].id == mt_track,
          "Cyrillic artist search is case-insensitive (upper)");
    check(database.search("морская").size() == 1 && database.search("морская")[0].id == mt_track,
          "Cyrillic album search is case-insensitive (lower)");
    check(database.search("МОРСКАЯ").size() == 1 && database.search("МОРСКАЯ")[0].id == mt_track,
          "Cyrillic album search is case-insensitive (upper)");

    // Ё — не в основном блоке кириллицы, проверяем отдельно.
    const auto elka_artist = database.getOrCreateArtist("Ёлка");
    const auto elka_album = database.getOrCreateAlbum(elka_artist, "Ёлки-палки", 2010, "pop");
    const auto elka_track = database.insertTrack(elka_album, elka_artist, "Ёлочка", 1, 190, "mp3",
                                                 (dir / "04-elochka.mp3").string(), "local", 0);
    check(database.search("ёлочка").size() == 1 && database.search("ёлочка")[0].id == elka_track,
          "Cyrillic Ё title search is case-insensitive");
    check(database.search("ЁЛКА").size() == 1, "Cyrillic Ё artist search is case-insensitive");

    // --- Латиница: ASCII работал и раньше, поведение не меняем.
    const auto alpha_artist = database.getOrCreateArtist("Alpha Artist");
    const auto alpha_album = database.getOrCreateAlbum(alpha_artist, "Beta Album", 1999, "rock");
    const auto alpha_track = database.insertTrack(alpha_album, alpha_artist, "Gamma Ray", 1, 210,
                                                  "flac", (dir / "05-gamma.flac").string(),
                                                  "local", 0);
    check(database.search("gamma").size() == 1 && database.search("gamma")[0].id == alpha_track,
          "ASCII title search still works (lower)");
    check(database.search("GAMMA").size() == 1 && database.search("GAMMA")[0].id == alpha_track,
          "ASCII title search still works (upper)");
    check(database.search("alpha").size() == 1, "ASCII artist search still works");
    check(database.search("Beta").size() == 1, "ASCII album search still works");

    // Латиница с диакритикой — тоже Unicode, не только кириллица.
    const auto edith_artist = database.getOrCreateArtist("Édith");
    const auto edith_album = database.getOrCreateAlbum(edith_artist, "Chanson", 1963, "chanson");
    const auto edith_track = database.insertTrack(edith_album, edith_artist, "Édith Chante", 1, 200,
                                                  "mp3", (dir / "06-edith.mp3").string(), "local", 0);
    check(database.search("édith").size() == 1 && database.search("édith")[0].id == edith_track,
          "accented Latin title search is case-insensitive (lower)");
    check(database.search("ÉDITH").size() == 1 && database.search("ÉDITH")[0].id == edith_track,
          "accented Latin title search is case-insensitive (upper)");

    // --- ORDER BY ar.name, a.year, t.track_no сохранён.
    const auto order_beta = database.getOrCreateArtist("Бета");
    const auto order_beta_album = database.getOrCreateAlbum(order_beta, "Второй", 2010, "pop");
    database.insertTrack(order_beta_album, order_beta, "Хит", 2, 200, "mp3",
                         (dir / "07-hit-beta.mp3").string(), "local", 0);
    const auto order_alpha = database.getOrCreateArtist("Альфа");
    const auto order_alpha_late = database.getOrCreateAlbum(order_alpha, "Позже", 2015, "pop");
    database.insertTrack(order_alpha_late, order_alpha, "Хит", 1, 200, "mp3",
                         (dir / "08-hit-alpha-late.mp3").string(), "local", 0);
    const auto order_alpha_early = database.getOrCreateAlbum(order_alpha, "Раньше", 2001, "pop");
    database.insertTrack(order_alpha_early, order_alpha, "Хит", 1, 200, "mp3",
                         (dir / "09-hit-alpha-early.mp3").string(), "local", 0);
    const auto hits = database.search("хит");
    check(hits.size() == 3 && hits[0].album == "Раньше" && hits[1].album == "Позже" &&
              hits[2].album == "Второй",
          "ORDER BY artist, year, track_no preserved");

    // --- LIMIT 100: 105 совпадений → ровно 100, порядок по track_no.
    const auto limit_artist = database.getOrCreateArtist("Лимитер");
    const auto limit_album = database.getOrCreateAlbum(limit_artist, "Лимиты", 2020, "pop");
    for (int n = 1; n <= 105; ++n) {
        const std::string name = "Лимит " + (n < 100 ? std::string("0") : std::string("")) +
                                 (n < 10 ? std::string("0") : std::string("")) + std::to_string(n);
        database.insertTrack(limit_album, limit_artist, name, n, 100, "mp3",
                             (dir / ("10-limit-" + std::to_string(n) + ".mp3")).string(), "local", 0);
    }
    const auto limited = database.search("лимит");
    check(limited.size() == 100, "LIMIT 100 preserved");
    check(!limited.empty() && limited.front().track_no == 1 && limited.back().track_no == 100,
          "LIMIT 100 keeps the first 100 rows in ORDER BY order");

    // --- Запрос — bind-параметр: SQL-инъекция не выполняется и не ломает БД.
    check(database.search("'; DROP TABLE tracks; --").empty(),
          "SQL injection stays a literal search pattern");
    check(database.track(non_stop).has_value(), "tracks table survived injection-shaped query");
    check(database.track(other_song).has_value(), "unrelated track still present");

    // Пустой запрос маршрут отсекает (400), но Db::search не должен падать.
    check(!database.search("").empty(), "empty query matches like '%%' without crashing");

    std::filesystem::remove_all(dir, ec);

    if (failures == 0) {
        std::cout << "mb-search-tests: OK\n";
        return 0;
    }
    std::cerr << "mb-search-tests: " << failures << " failure(s)\n";
    return 1;
}
