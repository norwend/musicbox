/* mb.db.cppm — SQLite: схема, вставки с параметрами, выборки для API. */
module;

#include <sqlite3.h>

// POSIX-локаль для Unicode-фолдинга регистра (SQLite LIKE сам по себе
// регистронезависим только для ASCII, см. search()).
#include <locale.h>

#include <cwctype>

export module mb.db;

export import std;
import mb.core;

export namespace Mb {

namespace detail {

// Локаль C.UTF-8 только для towlower_l(): newlocale() не меняет глобальную
// локаль процесса, поэтому сервер (многопоточный) не задевается.
locale_t foldLocale() {
    static const locale_t loc = [] {
        if (locale_t l = ::newlocale(LC_CTYPE_MASK, "C.UTF-8", nullptr)) return l;
        if (locale_t l = ::newlocale(LC_CTYPE_MASK, "C.utf8", nullptr)) return l;
        return static_cast<locale_t>(nullptr);
    }();
    return loc;
}

// Один code point UTF-8. Некорректная последовательность возвращается как есть
// (побайтно) — поиск не должен падать на битом тексте в БД.
char32_t decodeUtf8(std::string_view text, std::size_t& i) {
    const auto b0 = static_cast<unsigned char>(text[i]);
    if (b0 < 0x80) {
        ++i;
        return b0;
    }
    int len = 0;
    char32_t cp = 0;
    if ((b0 & 0xE0) == 0xC0) {
        len = 2;
        cp = b0 & 0x1F;
    } else if ((b0 & 0xF0) == 0xE0) {
        len = 3;
        cp = b0 & 0x0F;
    } else if ((b0 & 0xF8) == 0xF0) {
        len = 4;
        cp = b0 & 0x07;
    } else {
        ++i;
        return b0;
    }
    if (i + static_cast<std::size_t>(len) > text.size()) {
        ++i;
        return b0;
    }
    for (int k = 1; k < len; ++k) {
        const auto b = static_cast<unsigned char>(text[i + static_cast<std::size_t>(k)]);
        if ((b & 0xC0) != 0x80) {
            ++i;
            return b0;
        }
        cp = (cp << 6) | (b & 0x3F);
    }
    const bool overlong = (len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) ||
                          (len == 4 && cp < 0x10000);
    if (overlong || (cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) {
        ++i;
        return b0;
    }
    i += static_cast<std::size_t>(len);
    return cp;
}

void appendUtf8(std::string& out, char32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

char32_t lowerCodePoint(char32_t cp) {
    if (cp < 0x80) return (cp >= 'A' && cp <= 'Z') ? cp + 0x20 : cp;
    if (const locale_t loc = foldLocale()) {
        const wint_t lowered = ::towlower_l(static_cast<wint_t>(cp), loc);
        if (lowered != WEOF) return static_cast<char32_t>(lowered);
    }
    return cp;
}

// Unicode-нижний регистр для строки UTF-8 (кириллица, латиница, греческий и
// т.д.): им пользуется SQL-функция mb_lower(), см. Db::search().
std::string foldCase(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        const char32_t cp = decodeUtf8(text, i);
        appendUtf8(out, lowerCodePoint(cp));
    }
    return out;
}

// mb_lower(text): SQLite-функция для регистронезависимого LIKE в Unicode.
void mbLowerFunc(sqlite3_context* ctx, int argc, sqlite3_value** argv) {
    try {
        if (argc != 1 || sqlite3_value_type(argv[0]) == SQLITE_NULL) {
            sqlite3_result_null(ctx);
            return;
        }
        const auto* raw = sqlite3_value_text(argv[0]);
        const int bytes = sqlite3_value_bytes(argv[0]);
        if (raw == nullptr || bytes <= 0) {
            sqlite3_result_text(ctx, "", 0, SQLITE_STATIC);
            return;
        }
        const std::string folded = foldCase(
            std::string_view(reinterpret_cast<const char*>(raw), static_cast<std::size_t>(bytes)));
        sqlite3_result_text(ctx, folded.data(), static_cast<int>(folded.size()), SQLITE_TRANSIENT);
    } catch (const std::exception& e) {
        sqlite3_result_error(ctx, e.what(), -1);
    } catch (...) {
        sqlite3_result_error(ctx, "mb_lower failed", -1);
    }
}

}  // namespace detail

struct AlbumRow {
    std::int64_t id{};
    std::string title;
    std::string artist;
    int year{};
    std::string genre;
    int track_count{};
    std::string cover_path;  // путь к файлу обложки в data/art (пусто = нет)
};

struct TrackRow {
    std::int64_t id{};
    std::int64_t album_id{};
    std::string title;
    std::string artist;
    std::string album;
    int track_no{};
    int duration{};
    std::string format;
    std::string path;
    std::string provenance;       // источник: "local" (владелец) или "federated:<actor>"
    std::int64_t size_bytes{0};   // размер файла для квот/GC
    std::string external_id;      // внешний URL трека (для federated); '' = локальный
};

struct JobRow {
    std::string id;
    std::string kind;
    std::string status;
    int progress{};
    std::string log;  // строки через '\n'
    std::string result_json;
    std::string error;
};

// Текст песни из кэша track_lyrics ('' = провайдер не дал этого варианта).
struct LyricsRow {
    std::string plain;
    std::string synced;
    std::string source;
    std::string fetched;
};

// Результат применения внешних метаданных: какие поля реально изменились.
struct TagUpdate {
    bool title = false;   // название трека (tracks.title)
    bool artist = false;  // исполнитель (tracks.artist_id / albums.artist_id)
    bool album = false;   // название альбома (albums.title)
    bool year = false;    // год альбома (albums.year)
    bool genre = false;   // жанр альбома (albums.genre)
    [[nodiscard]] bool any() const { return title || artist || album || year || genre; }
};

// AUTH-1/3: владелец и его сессия.
struct UserRow {
    std::int64_t id{};
    std::string username;
    std::string password_hash;
};

struct SessionRow {
    std::int64_t id{};
    std::int64_t user_id{};
    std::string token_hash;
    std::int64_t expires_at{};
    bool revoked{};
};

class Db {
public:
    explicit Db(const std::filesystem::path& file)
        : data_dir_(file.parent_path()), db_(open(file)) {
        registerFunctions(db_);
        // ASYNC-6: WAL + busy_timeout + synchronous=NORMAL — параллельные пишущий
        // и читающий не получают «database is locked»; файлы -wal/-shm штатны.
        // Ошибки PRAGMA — лог, не падать (БД уже открыта).
        for (const char* pragma : {"PRAGMA journal_mode=WAL;", "PRAGMA busy_timeout=5000;",
                                   "PRAGMA synchronous=NORMAL;"}) {
            try {
                exec(pragma);
            } catch (const std::exception& e) {
                Mb::logWarn(std::string("sqlite: ") + pragma + " failed: " + e.what());
            }
        }
        exec("PRAGMA foreign_keys=ON;");
        exec(R"(
            CREATE TABLE IF NOT EXISTS artists (
                id INTEGER PRIMARY KEY,
                name TEXT NOT NULL UNIQUE
            );
            CREATE TABLE IF NOT EXISTS albums (
                id INTEGER PRIMARY KEY,
                artist_id INTEGER NOT NULL REFERENCES artists(id),
                title TEXT NOT NULL,
                year INTEGER NOT NULL DEFAULT 0,
                genre TEXT NOT NULL DEFAULT '',
                cover_path TEXT NOT NULL DEFAULT ''
            );
            CREATE TABLE IF NOT EXISTS tracks (
                id INTEGER PRIMARY KEY,
                album_id INTEGER NOT NULL REFERENCES albums(id),
                artist_id INTEGER NOT NULL REFERENCES artists(id),
                title TEXT NOT NULL,
                track_no INTEGER NOT NULL DEFAULT 0,
                duration INTEGER NOT NULL DEFAULT 0,
                format TEXT NOT NULL DEFAULT '',
                path TEXT NOT NULL UNIQUE,
                provenance TEXT NOT NULL DEFAULT 'local',
                size_bytes INTEGER NOT NULL DEFAULT 0,
                external_id TEXT NOT NULL DEFAULT ''
            );
            CREATE INDEX IF NOT EXISTS idx_tracks_album ON tracks(album_id);
            CREATE INDEX IF NOT EXISTS idx_tracks_artist ON tracks(artist_id);
            -- Кэш текстов песен: заполняется авто-обогащением (apply:"lyrics"),
            -- GET /tracks/{id}/lyrics сначала читает его, затем идёт к провайдеру.
            CREATE TABLE IF NOT EXISTS track_lyrics (
                track_id INTEGER PRIMARY KEY REFERENCES tracks(id) ON DELETE CASCADE,
                plain TEXT NOT NULL DEFAULT '',
                synced TEXT NOT NULL DEFAULT '',
                source TEXT NOT NULL DEFAULT '',
                fetched TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP
            );
            CREATE TABLE IF NOT EXISTS activities (
                id TEXT PRIMARY KEY,
                type TEXT NOT NULL,
                actor TEXT NOT NULL,
                payload TEXT NOT NULL,
                direction TEXT NOT NULL DEFAULT 'in',
                object_key TEXT NOT NULL DEFAULT '',
                created TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP
            );
            CREATE TABLE IF NOT EXISTS deliveries (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                inbox TEXT NOT NULL,
                payload TEXT NOT NULL,
                attempts INTEGER NOT NULL DEFAULT 0,
                next_at INTEGER NOT NULL DEFAULT 0,
                last_error TEXT NOT NULL DEFAULT ''
            );
            CREATE TABLE IF NOT EXISTS blocked_domains (
                domain TEXT PRIMARY KEY
            );
            CREATE TABLE IF NOT EXISTS playlists (
                id INTEGER PRIMARY KEY,
                name TEXT NOT NULL,
                description TEXT NOT NULL DEFAULT '',
                visibility TEXT NOT NULL DEFAULT 'private',
                created TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP
            );
            CREATE TABLE IF NOT EXISTS playlist_items (
                playlist_id INTEGER NOT NULL REFERENCES playlists(id) ON DELETE CASCADE,
                position INTEGER NOT NULL,
                track_id INTEGER NOT NULL REFERENCES tracks(id) ON DELETE CASCADE,
                PRIMARY KEY (playlist_id, track_id)
            );
            CREATE TABLE IF NOT EXISTS followers (
                actor TEXT PRIMARY KEY,
                inbox TEXT NOT NULL DEFAULT '',
                approved INTEGER NOT NULL DEFAULT 0,
                created TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP
            );
            CREATE TABLE IF NOT EXISTS jobs (
                id TEXT PRIMARY KEY,
                kind TEXT NOT NULL,
                status TEXT NOT NULL,
                progress INTEGER NOT NULL DEFAULT 0,
                log_text TEXT NOT NULL DEFAULT '',
                result_json TEXT NOT NULL DEFAULT '',
                error TEXT NOT NULL DEFAULT ''
            );
            CREATE TABLE IF NOT EXISTS plugins (
                id TEXT PRIMARY KEY,
                enabled INTEGER NOT NULL DEFAULT 0,
                config_json TEXT NOT NULL DEFAULT ''
            );
            CREATE TABLE IF NOT EXISTS settings (
                key TEXT PRIMARY KEY,
                value TEXT NOT NULL DEFAULT ''
            );
            -- AUTH-1: владелец и сессии (sessions хранит только SHA-256 токена).
            CREATE TABLE IF NOT EXISTS users (
                id            INTEGER PRIMARY KEY AUTOINCREMENT,
                username      TEXT NOT NULL UNIQUE,
                password_hash TEXT NOT NULL,
                created       TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%SZ','now'))
            );
            CREATE TABLE IF NOT EXISTS sessions (
                id         INTEGER PRIMARY KEY AUTOINCREMENT,
                user_id    INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
                token_hash TEXT NOT NULL UNIQUE,
                created    TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%SZ','now')),
                expires_at INTEGER NOT NULL,
                revoked    INTEGER NOT NULL DEFAULT 0
            );
            CREATE TABLE IF NOT EXISTS quotas (
                actor TEXT PRIMARY KEY,
                max_bytes INTEGER NOT NULL DEFAULT 0
            );
            CREATE TABLE IF NOT EXISTS favorites (
                kind TEXT NOT NULL,           -- track | album | playlist
                item_id INTEGER NOT NULL,
                created TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,
                PRIMARY KEY (kind, item_id)
            );
            CREATE TABLE IF NOT EXISTS plays (
                id INTEGER PRIMARY KEY,
                track_id INTEGER NOT NULL REFERENCES tracks(id) ON DELETE CASCADE,
                position INTEGER NOT NULL DEFAULT 0,
                played_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP
            );
        )");
        // Миграции старых БД (инкременты 10+).
        const auto tryAlter = [this](const char* sql) {
            try {
                exec(sql);
            } catch (const std::exception&) {
                // колонка уже есть — штатно
            }
        };
        tryAlter("ALTER TABLE albums ADD COLUMN cover_path TEXT NOT NULL DEFAULT '';");
        tryAlter("ALTER TABLE followers ADD COLUMN inbox TEXT NOT NULL DEFAULT '';");
        tryAlter("ALTER TABLE activities ADD COLUMN direction TEXT NOT NULL DEFAULT 'in';");
        tryAlter("ALTER TABLE activities ADD COLUMN object_key TEXT NOT NULL DEFAULT '';");
        tryAlter("ALTER TABLE plugins ADD COLUMN config_json TEXT NOT NULL DEFAULT '';");
        tryAlter("ALTER TABLE tracks ADD COLUMN provenance TEXT NOT NULL DEFAULT 'local';");
        tryAlter("ALTER TABLE tracks ADD COLUMN size_bytes INTEGER NOT NULL DEFAULT 0;");
        tryAlter("ALTER TABLE tracks ADD COLUMN external_id TEXT NOT NULL DEFAULT '';");
        // metadata_source: 'scan' (теги при скане), 'auto' (аддон-обогащение),
        // 'manual' (ручной PATCH). Ручные правки автообогащение не перезаписывает.
        tryAlter("ALTER TABLE tracks ADD COLUMN metadata_source TEXT NOT NULL DEFAULT 'scan';");
        tryAlter("ALTER TABLE albums ADD COLUMN metadata_source TEXT NOT NULL DEFAULT 'scan';");
    }

    ~Db() { sqlite3_close(db_); }
    Db(const Db&) = delete;
    Db& operator=(const Db&) = delete;

    void exec(const std::string& sql) {
        std::lock_guard lock(mu_);
        char* err = nullptr;
        if (sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &err) != SQLITE_OK) {
            std::string message = err ? err : "sqlite error";
            sqlite3_free(err);
            throw std::runtime_error(message);
        }
    }

    std::int64_t getOrCreateArtist(const std::string& name) {
        std::lock_guard lock(mu_);
        if (const auto id = queryId("SELECT id FROM artists WHERE name = ?;", name)) return *id;
        return insert("INSERT INTO artists(name) VALUES (?);", {name});
    }

    std::int64_t getOrCreateAlbum(std::int64_t artist_id, const std::string& title,
                                     int year, const std::string& genre) {
        std::lock_guard lock(mu_);
        if (const auto id = queryId("SELECT id FROM albums WHERE artist_id = ? AND title = ?;",
                                     std::to_string(artist_id), title)) return *id;
        return insert("INSERT INTO albums(artist_id, title, year, genre) VALUES (?, ?, ?, ?);",
                      {std::to_string(artist_id), title, std::to_string(year), genre});
    }

    bool trackExists(const std::string& path) {
        std::lock_guard lock(mu_);
        return queryId("SELECT id FROM tracks WHERE path = ?;", path).has_value();
    }

    // Альбом уже проиндексированного трека: нужен сканеру, чтобы дозаполнить
    // обложку у существующей библиотеки (trackExists короткозамыкает импорт).
    std::optional<std::int64_t> albumIdForTrackPath(const std::string& path) {
        std::lock_guard lock(mu_);
        return queryId("SELECT album_id FROM tracks WHERE path = ?;", path);
    }

    // Каталог данных сервера (data/): родитель файла БД. Сканер использует его
    // как каталог обложек по умолчанию (data/art), чтобы вызовы scan() без
    // явного art_dir (watch, import, rescan) тоже извлекали встроенные обложки.
    [[nodiscard]] const std::filesystem::path& dataDir() const { return data_dir_; }

    std::int64_t insertTrack(std::int64_t album_id, std::int64_t artist_id, const std::string& title,
                              int track_no, int duration, const std::string& format, const std::string& path,
                              const std::string& provenance, std::int64_t size_bytes,
                              const std::string& external_id = "") {
        std::lock_guard lock(mu_);
        return insert("INSERT INTO tracks(album_id, artist_id, title, track_no, duration, format, path, "
                      "provenance, size_bytes, external_id) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?);",
                      {std::to_string(album_id), std::to_string(artist_id), title, std::to_string(track_no),
                       std::to_string(duration), format, path, provenance, std::to_string(size_bytes),
                       external_id});
    }

    // ---- квоты и GC ----

    void setQuota(const std::string& actor, std::int64_t max_bytes) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "INSERT INTO quotas(actor, max_bytes) VALUES (?, ?) "
                    "ON CONFLICT(actor) DO UPDATE SET max_bytes = excluded.max_bytes;");
        s.bindText(1, actor);
        s.bindInt64(2, max_bytes);
        s.exec();
    }

    std::vector<std::pair<std::string, std::int64_t>> quotas() {
        std::lock_guard lock(mu_);
        std::vector<std::pair<std::string, std::int64_t>> out;
        Stmt s(db_, "SELECT actor, max_bytes FROM quotas ORDER BY actor;");
        while (s.step()) out.emplace_back(s.colText(0), s.colInt64(1));
        return out;
    }

    // Треки не-владельца (provenance != 'local') — кандидаты на удаление GC,
    // самые старые (наименьший id) первыми.
    std::vector<TrackRow> nonLocalTracks() {
        std::lock_guard lock(mu_);
        std::vector<TrackRow> rows;
        Stmt s(db_, "SELECT t.id, t.album_id, t.title, ar.name, a.title, t.track_no, t.duration, "
                    "t.format, t.path, t.provenance, t.size_bytes, t.external_id "
                    "FROM tracks t JOIN albums a ON a.id = t.album_id "
                    "JOIN artists ar ON ar.id = t.artist_id "
                    "WHERE t.provenance != 'local' ORDER BY t.id;");
        while (s.step()) rows.push_back(readTrack(s));
        return rows;
    }

    // Удаляет строку трека; playlist_items подчищаются каскадом (foreign_keys ON),
    // а запись избранного — явно (favorites не имеет FK на tracks).
    void deleteTrack(std::int64_t id) {
        std::lock_guard lock(mu_);
        Stmt fav(db_, "DELETE FROM favorites WHERE kind = 'track' AND item_id = ?;");
        fav.bindInt64(1, id);
        fav.exec();
        Stmt s(db_, "DELETE FROM tracks WHERE id = ?;");
        s.bindInt64(1, id);
        s.exec();
    }

    std::vector<AlbumRow> albums(const std::string& sort) {
        std::lock_guard lock(mu_);
        const std::string order = sort == "artist"   ? "ar.name ASC"
                                  : sort == "title"  ? "a.title ASC"
                                  : sort == "added"  ? "a.id DESC"
                                                     : "a.year DESC, ar.name ASC";
        const std::string sql =
            "SELECT a.id, a.title, ar.name, a.year, a.genre, COUNT(t.id), a.cover_path "
            "FROM albums a JOIN artists ar ON ar.id = a.artist_id "
            "LEFT JOIN tracks t ON t.album_id = a.id "
            "GROUP BY a.id, a.title, ar.name, a.year, a.genre, a.cover_path ORDER BY " + order + ";";
        std::vector<AlbumRow> rows;
        Stmt s(db_, sql.c_str());
        while (s.step()) rows.push_back(readAlbum(s));
        return rows;
    }

    std::optional<AlbumRow> album(std::int64_t id) {
        std::lock_guard lock(mu_);
        Stmt s(db_,
               "SELECT a.id, a.title, ar.name, a.year, a.genre, COUNT(t.id), a.cover_path "
               "FROM albums a JOIN artists ar ON ar.id = a.artist_id "
               "LEFT JOIN tracks t ON t.album_id = a.id WHERE a.id = ? "
               "GROUP BY a.id, a.title, ar.name, a.year, a.genre, a.cover_path;");
        s.bindInt64(1, id);
        if (!s.step()) return std::nullopt;
        return readAlbum(s);
    }

    std::vector<TrackRow> tracksOfAlbum(std::int64_t album_id) {
        std::lock_guard lock(mu_);
        return queryTracks("SELECT t.id, t.album_id, t.title, ar.name, a.title, t.track_no, "
                            "t.duration, t.format, t.path, t.provenance, t.size_bytes, t.external_id "
                            "FROM tracks t JOIN albums a ON a.id = t.album_id "
                            "JOIN artists ar ON ar.id = t.artist_id "
                            "WHERE t.album_id = ? ORDER BY t.track_no;",
                            std::to_string(album_id));
    }

    // Все треки библиотеки (витрина для iOS-клиента): ORDER BY album_id, track_no,
    // LIMIT задаёт вызывающий (маршрут клампит 1..500).
    std::vector<TrackRow> allTracks(int limit) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "SELECT t.id, t.album_id, t.title, ar.name, a.title, t.track_no, "
                    "t.duration, t.format, t.path, t.provenance, t.size_bytes, t.external_id "
                    "FROM tracks t JOIN albums a ON a.id = t.album_id "
                    "JOIN artists ar ON ar.id = t.artist_id "
                    "ORDER BY t.album_id, t.track_no LIMIT ?;");
        s.bindInt64(1, limit);
        std::vector<TrackRow> rows;
        while (s.step()) rows.push_back(readTrack(s));
        return rows;
    }

    // /library/tracks?filter=: recent|favorites|needs_enrich|missing.
    std::vector<TrackRow> tracksFiltered(const std::string& filter, int limit) {
        std::lock_guard lock(mu_);
        const char* columns =
            "SELECT t.id, t.album_id, t.title, ar.name, a.title, t.track_no, "
            "t.duration, t.format, t.path, t.provenance, t.size_bytes, t.external_id "
            "FROM tracks t JOIN albums a ON a.id = t.album_id "
            "JOIN artists ar ON ar.id = t.artist_id ";
        std::string sql;
        if (filter == "favorites") {
            sql = std::string(columns) +
                  "JOIN favorites f ON f.kind = 'track' AND f.item_id = t.id "
                  "ORDER BY f.created DESC LIMIT ?;";
        } else if (filter == "recent") {
            sql = std::string(columns) +
                  "JOIN (SELECT track_id, MAX(played_at) AS mp FROM plays GROUP BY track_id) p "
                  "ON p.track_id = t.id ORDER BY p.mp DESC LIMIT ?;";
        } else if (filter == "needs_enrich") {
            sql = std::string(columns) +
                  "WHERE ar.name IN ('', 'Unknown Artist') OR a.title IN ('', 'Unknown Album') "
                  "ORDER BY t.id LIMIT ?;";
        } else {
            // missing и неизвестные фильтры — честный пустой ответ в MVP.
            return {};
        }
        Stmt s(db_, sql.c_str());
        s.bindInt64(1, limit);
        std::vector<TrackRow> rows;
        while (s.step()) rows.push_back(readTrack(s));
        return rows;
    }

    std::vector<TrackRow> search(const std::string& q) {
        std::lock_guard lock(mu_);
        // SQLite LIKE регистронезависим только для ASCII: кириллицу («нон» не
        // находил «Нон стоп») приводим к нижнему регистру Unicode-функцией
        // mb_lower() по обе стороны сравнения. Запрос остаётся bind-параметром,
        // LIMIT/ORDER BY — прежние.
        const std::string pattern = "%" + q + "%";
        return queryTracks("SELECT t.id, t.album_id, t.title, ar.name, a.title, t.track_no, "
                            "t.duration, t.format, t.path, t.provenance, t.size_bytes, t.external_id "
                            "FROM tracks t JOIN albums a ON a.id = t.album_id "
                            "JOIN artists ar ON ar.id = t.artist_id "
                            "WHERE mb_lower(t.title) LIKE mb_lower(?) "
                            "OR mb_lower(ar.name) LIKE mb_lower(?) "
                            "OR mb_lower(a.title) LIKE mb_lower(?) "
                            "ORDER BY ar.name, a.year, t.track_no LIMIT 100;",
                            pattern, pattern, pattern);
    }

    std::optional<TrackRow> track(std::int64_t id) {
        std::lock_guard lock(mu_);
        Stmt s(db_,
               "SELECT t.id, t.album_id, t.title, ar.name, a.title, t.track_no, t.duration, "
               "t.format, t.path, t.provenance, t.size_bytes, t.external_id "
               "FROM tracks t JOIN albums a ON a.id = t.album_id "
               "JOIN artists ar ON ar.id = t.artist_id WHERE t.id = ?;");
        s.bindInt64(1, id);
        if (!s.step()) return std::nullopt;
        return readTrack(s);
    }

    // Federated-трек по внешнему id и provenance актора (для идемпотентного Create/Update/Delete).
    std::optional<TrackRow> trackByExternalId(const std::string& provenance,
                                              const std::string& external_id) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "SELECT t.id, t.album_id, t.title, ar.name, a.title, t.track_no, t.duration, "
                    "t.format, t.path, t.provenance, t.size_bytes, t.external_id "
                    "FROM tracks t JOIN albums a ON a.id = t.album_id "
                    "JOIN artists ar ON ar.id = t.artist_id "
                    "WHERE t.provenance = ? AND t.external_id = ?;");
        s.bindText(1, provenance);
        s.bindText(2, external_id);
        if (!s.step()) return std::nullopt;
        return readTrack(s);
    }

    std::vector<std::pair<std::int64_t, std::string>> artists() {
        std::lock_guard lock(mu_);
        std::vector<std::pair<std::int64_t, std::string>> out;
        Stmt s(db_, "SELECT id, name FROM artists ORDER BY name;");
        while (s.step()) out.emplace_back(s.colInt64(0), s.colText(1));
        return out;
    }

    std::optional<bool> pluginEnabled(const std::string& id) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "SELECT enabled FROM plugins WHERE id = ?;");
        s.bindText(1, id);
        if (!s.step()) return std::nullopt;
        return s.colInt64(0) != 0;
    }

    void setPluginEnabled(const std::string& id, bool enabled) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "INSERT INTO plugins(id, enabled) VALUES (?, ?) "
                    "ON CONFLICT(id) DO UPDATE SET enabled = excluded.enabled;");
        s.bindText(1, id);
        s.bindInt64(2, enabled ? 1 : 0);
        s.exec();
    }

    // Конфиг провайдера (JSON-строка; '' = не задан), живёт в аддоне, а не в ядре.
    std::string pluginConfig(const std::string& id) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "SELECT config_json FROM plugins WHERE id = ?;");
        s.bindText(1, id);
        if (!s.step()) return {};
        return s.colText(0);
    }

    void setPluginConfig(const std::string& id, const std::string& json) {
        std::lock_guard lock(mu_);
        // Только config_json: enabled сохраняется отдельно (setPluginEnabled),
        // чтобы конфиг не «включал» аддон и не создавал строку с enabled=0
        // у defaultEnabled-аддона без записи в БД.
        Stmt s(db_, "INSERT INTO plugins(id, config_json) VALUES (?, ?) "
                    "ON CONFLICT(id) DO UPDATE SET config_json = excluded.config_json;");
        s.bindText(1, id);
        s.bindText(2, json);
        s.exec();
    }

    // PATCH /tracks/{id}/metadata: название трека + год/жанр его альбома.
    void updateTrackMetadata(std::int64_t track_id, const std::optional<std::string>& title,
                             const std::optional<int>& year, const std::optional<std::string>& genre) {        std::lock_guard lock(mu_);
        if (title) {
            Stmt s(db_, "UPDATE tracks SET title = ? WHERE id = ?;");
            s.bindText(1, *title);
            s.bindInt64(2, track_id);
            s.exec();
        }
        if (year || genre) {
            Stmt s(db_, "UPDATE albums SET year = COALESCE(?, year), genre = COALESCE(?, genre) "
                        "WHERE id = (SELECT album_id FROM tracks WHERE id = ?);");
            if (year) s.bindInt64(1, static_cast<std::int64_t>(*year));
            else s.bindNull(1);
            if (genre) s.bindText(2, *genre);
            else s.bindNull(2);
            s.bindInt64(3, track_id);
            s.exec();
        }
    }

    // ---- авто-теги: применение метаданных из аддонов к БД ----

    // Кандидаты для POST /api/v1/library/enrich.
    // scope="missing" — треки с пустым или служебным artist/album (скан без
    // тегов пишет "Unknown Artist"/"Unknown Album", их считаем отсутствующими);
    // scope="all" — все треки. Порядок стабильный (id), limit — максимум строк.
    std::vector<TrackRow> tracksForEnrich(const std::string& scope, int limit) {
        std::lock_guard lock(mu_);
        const std::string where =
            scope == "all" ? std::string{}
                           : std::string("WHERE ar.name IN ('', 'Unknown Artist') "
                                         "OR a.title IN ('', 'Unknown Album') ");
        const std::string sql =
            "SELECT t.id, t.album_id, t.title, ar.name, a.title, t.track_no, t.duration, "
            "t.format, t.path, t.provenance, t.size_bytes, t.external_id "
            "FROM tracks t JOIN albums a ON a.id = t.album_id "
            "JOIN artists ar ON ar.id = t.artist_id " + where + "ORDER BY t.id LIMIT ?;";
        Stmt s(db_, sql.c_str());
        s.bindInt64(1, limit);
        std::vector<TrackRow> rows;
        while (s.step()) rows.push_back(readTrack(s));
        return rows;
    }

    // Ручная правка (PATCH /tracks/{id}/metadata): применяет поля и помечает
    // трек+альбом metadata_source='manual' — автообогащение их не перезапишет.
    void markManualMetadata(std::int64_t track_id) {
        std::lock_guard lock(mu_);
        Stmt t(db_, "UPDATE tracks SET metadata_source = 'manual' WHERE id = ?;");
        t.bindInt64(1, track_id);
        t.exec();
        Stmt a(db_, "UPDATE albums SET metadata_source = 'manual' "
                    "WHERE id = (SELECT album_id FROM tracks WHERE id = ?);");
        a.bindInt64(1, track_id);
        a.exec();
    }

    bool isManualTrack(std::int64_t track_id) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "SELECT metadata_source FROM tracks WHERE id = ?;");
        s.bindInt64(1, track_id);
        return s.step() && s.colText(0) == "manual";
    }

    bool isManualAlbum(std::int64_t album_id) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "SELECT metadata_source FROM albums WHERE id = ?;");
        s.bindInt64(1, album_id);
        return s.step() && s.colText(0) == "manual";
    }

    // Авто-теги: применяет метаданные внешнего источника к треку.
    // Название трека пишется в tracks.title; исполнитель — в tracks.artist_id;
    // альбомные поля (title/artist/year/genre) — в существующую строку albums
    // через updateAlbumMetadata (альбом не пересоздаётся, чтобы не рвать связь
    // с остальными треками). overwrite=false — заполняем только пустые/служебные
    // поля (scope:"missing"), true — перезаписываем непустые (scope:"all").
    // respect_manual=true — ручные правки (metadata_source='manual') не трогаем.
    // Пустая строка/0 во входе означает «провайдер не дал данных» — не стирает.
    TagUpdate updateTrackMetadata(std::int64_t track_id, const std::string& title,
                                  const std::string& artist, const std::string& album,
                                  int year, const std::string& genre,
                                  bool overwrite = true, bool respect_manual = true) {
        if (respect_manual && isManualTrack(track_id)) return {};  // ручное — не трогаем
        std::string current_title;
        std::string current_artist;
        std::int64_t album_id = 0;
        {
            std::lock_guard lock(mu_);
            Stmt s(db_, "SELECT t.title, ar.name, t.album_id FROM tracks t "
                        "JOIN artists ar ON ar.id = t.artist_id WHERE t.id = ?;");
            s.bindInt64(1, track_id);
            if (!s.step()) return {};
            current_title = s.colText(0);
            current_artist = s.colText(1);
            album_id = s.colInt64(2);
        }

        TagUpdate changed;
        if (!title.empty() && (overwrite || isMissingTag(current_title))) {
            std::lock_guard lock(mu_);
            Stmt s(db_, "UPDATE tracks SET title = ? WHERE id = ?;");
            s.bindText(1, title);
            s.bindInt64(2, track_id);
            s.exec();
            changed.title = true;
        }
        if (!artist.empty() && (overwrite || isMissingTag(current_artist))) {
            const std::int64_t artist_id = getOrCreateArtist(artist);
            std::lock_guard lock(mu_);
            Stmt s(db_, "UPDATE tracks SET artist_id = ? WHERE id = ?;");
            s.bindInt64(1, artist_id);
            s.bindInt64(2, track_id);
            s.exec();
            changed.artist = true;
        }
        const TagUpdate album_changed =
            updateAlbumMetadata(album_id, album, artist, year, genre, overwrite, respect_manual);
        changed.album = album_changed.album;
        changed.year = album_changed.year;
        changed.genre = album_changed.genre;
        changed.artist = changed.artist || album_changed.artist;
        return changed;
    }

    // Авто-теги: обновляет метаданные альбома на месте (albums.title/artist/year/genre).
    // Пустые значения не применяются; overwrite=false — только пустые/служебные поля.
    TagUpdate updateAlbumMetadata(std::int64_t album_id, const std::string& title,
                                  const std::string& artist, int year,
                                  const std::string& genre, bool overwrite = false,
                                  bool respect_manual = true) {
        if (respect_manual && isManualAlbum(album_id)) return {};  // ручное — не трогаем
        std::string current_title;
        std::string current_artist;
        std::string current_genre;
        int current_year = 0;
        {
            std::lock_guard lock(mu_);
            Stmt s(db_, "SELECT a.title, ar.name, a.year, a.genre FROM albums a "
                        "JOIN artists ar ON ar.id = a.artist_id WHERE a.id = ?;");
            s.bindInt64(1, album_id);
            if (!s.step()) return {};
            current_title = s.colText(0);
            current_artist = s.colText(1);
            current_year = static_cast<int>(s.colInt64(2));
            current_genre = s.colText(3);
        }

        TagUpdate changed;
        if (!artist.empty() && (overwrite || isMissingTag(current_artist))) {
            const std::int64_t artist_id = getOrCreateArtist(artist);
            std::lock_guard lock(mu_);
            Stmt s(db_, "UPDATE albums SET artist_id = ? WHERE id = ?;");
            s.bindInt64(1, artist_id);
            s.bindInt64(2, album_id);
            s.exec();
            changed.artist = true;
        }
        if (!title.empty() && (overwrite || isMissingTag(current_title))) {
            std::lock_guard lock(mu_);
            Stmt s(db_, "UPDATE albums SET title = ? WHERE id = ?;");
            s.bindText(1, title);
            s.bindInt64(2, album_id);
            s.exec();
            changed.album = true;
        }
        if (year > 0 && (overwrite || current_year == 0)) {
            std::lock_guard lock(mu_);
            Stmt s(db_, "UPDATE albums SET year = ? WHERE id = ?;");
            s.bindInt64(1, year);
            s.bindInt64(2, album_id);
            s.exec();
            changed.year = true;
        }
        if (!genre.empty() && (overwrite || current_genre.empty())) {
            std::lock_guard lock(mu_);
            Stmt s(db_, "UPDATE albums SET genre = ? WHERE id = ?;");
            s.bindText(1, genre);
            s.bindInt64(2, album_id);
            s.exec();
            changed.genre = true;
        }
        return changed;
    }

    // ---- кэш текстов (track_lyrics) ----

    std::optional<LyricsRow> lyrics(std::int64_t track_id) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "SELECT plain, synced, source, fetched FROM track_lyrics WHERE track_id = ?;");
        s.bindInt64(1, track_id);
        if (!s.step()) return std::nullopt;
        return LyricsRow{s.colText(0), s.colText(1), s.colText(2), s.colText(3)};
    }

    void saveLyrics(std::int64_t track_id, const std::string& plain, const std::string& synced,
                    const std::string& source) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "INSERT INTO track_lyrics(track_id, plain, synced, source) VALUES (?, ?, ?, ?) "
                    "ON CONFLICT(track_id) DO UPDATE SET plain = excluded.plain, "
                    "synced = excluded.synced, source = excluded.source, "
                    "fetched = CURRENT_TIMESTAMP;");
        s.bindInt64(1, track_id);
        s.bindText(2, plain);
        s.bindText(3, synced);
        s.bindText(4, source);
        s.exec();
    }

    // Обновление метаданных federated-трека (Update(Track)): title трека + альбом/год.
    // Альбом резолвим по artist_id трека (getOrCreateAlbum сам берёт блокировку — её
    // здесь не держим); год проставляем явно (getOrCreateAlbum не меняет год существующего).
    void updateFederatedTrack(std::int64_t id, const std::string& title, const std::string& album,
                              int year) {
        std::int64_t artist_id = 0;
        {
            std::lock_guard lock(mu_);
            Stmt cur(db_, "SELECT artist_id FROM tracks WHERE id = ?;");
            cur.bindInt64(1, id);
            if (!cur.step()) return;
            artist_id = cur.colInt64(0);
        }
        const std::int64_t album_id = getOrCreateAlbum(artist_id, album, year, "");
        std::lock_guard lock(mu_);
        Stmt s(db_, "UPDATE tracks SET title = ?, album_id = ? WHERE id = ?;");
        s.bindText(1, title);
        s.bindInt64(2, album_id);
        s.bindInt64(3, id);
        s.exec();
        if (year > 0) {
            Stmt y(db_, "UPDATE albums SET year = ? WHERE id = ?;");
            y.bindInt64(1, static_cast<std::int64_t>(year));
            y.bindInt64(2, album_id);
            y.exec();
        }
    }

    void setAlbumCover(std::int64_t album_id, const std::string& path) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "UPDATE albums SET cover_path = ? WHERE id = ?;");
        s.bindText(1, path);
        s.bindInt64(2, album_id);
        s.exec();
    }

    // Персистентность фоновых задач (write-through из JobStore).
    void saveJob(const std::string& id, const std::string& kind, const std::string& status,
                 int progress, const std::string& log, const std::string& result_json,
                 const std::string& error) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "INSERT INTO jobs(id, kind, status, progress, log_text, result_json, error) "
                    "VALUES (?, ?, ?, ?, ?, ?, ?) "
                    "ON CONFLICT(id) DO UPDATE SET kind = excluded.kind, status = excluded.status, "
                    "progress = excluded.progress, log_text = excluded.log_text, "
                    "result_json = excluded.result_json, error = excluded.error;");
        s.bindText(1, id);
        s.bindText(2, kind);
        s.bindText(3, status);
        s.bindInt64(4, progress);
        s.bindText(5, log);
        s.bindText(6, result_json);
        s.bindText(7, error);
        s.exec();
    }

    bool hasActivity(const std::string& id) {
        std::lock_guard lock(mu_);
        return queryId("SELECT 1 FROM activities WHERE id = ?;", id).has_value();
    }

    void saveActivity(const std::string& id, const std::string& type, const std::string& actor,
                      const std::string& payload, const std::string& direction,
                      const std::string& object_key = "") {
        std::lock_guard lock(mu_);
        Stmt s(db_,
               "INSERT OR IGNORE INTO activities(id, type, actor, payload, direction, object_key) "
               "VALUES (?, ?, ?, ?, ?, ?);");
        s.bindText(1, id);
        s.bindText(2, type);
        s.bindText(3, actor);
        s.bindText(4, payload);
        s.bindText(5, direction);
        s.bindText(6, object_key);
        s.exec();
    }

    // Удаление активности по id (Delete(Listen) и пр.).
    void deleteActivity(const std::string& id) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "DELETE FROM activities WHERE id = ?;");
        s.bindText(1, id);
        s.exec();
    }

    // Троттлинг Listen: время последней такой активности для object_key (epoch, 0 = нет).
    std::int64_t lastListenAt(const std::string& object_key) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "SELECT COALESCE(MAX(CAST(strftime('%s', created) AS INTEGER)), 0) "
                    "FROM activities WHERE type = 'Listen' AND object_key = ?;");
        s.bindText(1, object_key);
        if (!s.step()) return 0;
        return s.colInt64(0);
    }

    std::vector<std::string> activityPayloads(const std::string& direction) {
        std::lock_guard lock(mu_);
        std::vector<std::string> out;
        Stmt s(db_, "SELECT payload FROM activities WHERE direction = ? ORDER BY created;");
        s.bindText(1, direction);
        while (s.step()) out.push_back(s.colText(0));
        return out;
    }

    void setFollowerApproved(const std::string& actor, bool approved) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "UPDATE followers SET approved = ? WHERE actor = ?;");
        s.bindInt64(1, approved ? 1 : 0);
        s.bindText(2, actor);
        s.exec();
    }

    struct FollowerRow {
        std::string actor;
        std::string inbox;
        bool approved = false;
    };

    std::vector<FollowerRow> followerRows() {
        std::lock_guard lock(mu_);
        std::vector<FollowerRow> out;
        Stmt s(db_, "SELECT actor, inbox, approved FROM followers ORDER BY actor;");
        while (s.step()) {
            out.push_back({s.colText(0), s.colText(1), s.colInt64(2) != 0});
        }
        return out;
    }

    void addFollower(const std::string& actor, const std::string& inbox, bool approved) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "INSERT INTO followers(actor, inbox, approved) VALUES (?, ?, ?) "
                    "ON CONFLICT(actor) DO UPDATE SET inbox = excluded.inbox, "
                    "approved = excluded.approved;");
        s.bindText(1, actor);
        s.bindText(2, inbox);
        s.bindInt64(3, approved ? 1 : 0);
        s.exec();
    }

    void removeFollower(const std::string& actor) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "DELETE FROM followers WHERE actor = ?;");
        s.bindText(1, actor);
        s.exec();
    }

    std::vector<std::string> followers() {
        std::lock_guard lock(mu_);
        std::vector<std::string> out;
        Stmt s(db_, "SELECT actor FROM followers ORDER BY actor;");
        while (s.step()) out.push_back(s.colText(0));
        return out;
    }

    // Одобренный подписчик? (federation.md §6: подписанный доступ к аудио только
    // для акторов с одобренным Follow.) true, если строка есть и approved = 1.
    bool isApprovedFollower(const std::string& actor) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "SELECT approved FROM followers WHERE actor = ?;");
        s.bindText(1, actor);
        if (!s.step()) return false;
        return s.colInt64(0) != 0;
    }

    std::vector<std::pair<std::string, std::string>> approvedFollowerInboxes() {
        std::lock_guard lock(mu_);
        std::vector<std::pair<std::string, std::string>> out;
        Stmt s(db_, "SELECT actor, inbox FROM followers WHERE approved = 1 AND inbox != '';");
        while (s.step()) {
            if (!isDomainBlockedLocked(s.colText(1))) out.emplace_back(s.colText(0), s.colText(1));
        }
        return out;
    }

    std::string hostOf(const std::string& url) {
        const auto scheme = url.find("://");
        std::string rest = scheme == std::string::npos ? url : url.substr(scheme + 3);
        const auto stop = rest.find_first_of("/:?");
        return stop == std::string::npos ? rest : rest.substr(0, stop);
    }

    // Без блокировки (вызывать под mu_).
    bool isDomainBlockedLocked(const std::string& url) {
        const std::string host = hostOf(url);
        if (host.empty()) return false;
        Stmt s(db_, "SELECT 1 FROM blocked_domains WHERE domain = ?;");
        s.bindText(1, host);
        return s.step();
    }

    bool isDomainBlocked(const std::string& url) {
        std::lock_guard lock(mu_);
        return isDomainBlockedLocked(url);
    }

    // ---- настройки (таблица settings) ----

    // Чтение строки из settings; nullopt — ключа нет.
    std::optional<std::string> setting(std::string_view key) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "SELECT value FROM settings WHERE key = ?;");
        s.bindText(1, std::string(key));
        if (!s.step()) return std::nullopt;
        return s.colText(0);
    }

    // Совместимость со старыми вызовами: значение ключа или fallback.
    std::string setting(std::string_view key, std::string_view fallback) {
        return setting(key).value_or(std::string(fallback));
    }

    // Запись/перезапись ключа settings (INSERT OR REPLACE по ключу).
    void setSetting(std::string_view key, std::string_view value) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "INSERT INTO settings(key, value) VALUES (?, ?) "
                    "ON CONFLICT(key) DO UPDATE SET value = excluded.value;");
        s.bindText(1, std::string(key));
        s.bindText(2, std::string(value));
        s.exec();
    }

    // ---- AUTH-1/3: владелец и сессии ----

    std::optional<UserRow> userByUsername(std::string_view username) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "SELECT id, username, password_hash FROM users WHERE username = ?;");
        s.bindText(1, std::string(username));
        if (!s.step()) return std::nullopt;
        return UserRow{s.colInt64(0), s.colText(1), s.colText(2)};
    }

    std::optional<UserRow> userById(std::int64_t id) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "SELECT id, username, password_hash FROM users WHERE id = ?;");
        s.bindInt64(1, id);
        if (!s.step()) return std::nullopt;
        return UserRow{s.colInt64(0), s.colText(1), s.colText(2)};
    }

    // Есть ли в БД хотя бы один пользователь с настроенным хэшем (AUTH-4: иначе 503).
    bool hasConfiguredUser() {
        std::lock_guard lock(mu_);
        Stmt s(db_, "SELECT 1 FROM users WHERE password_hash <> '' LIMIT 1;");
        return s.step();
    }

    // AUTH-5: создать пользователя или обновить его хэш (повторный --password).
    std::int64_t saveUserPassword(const std::string& username, const std::string& password_hash) {
        std::lock_guard lock(mu_);
        {
            Stmt s(db_, "SELECT id FROM users WHERE username = ?;");
            s.bindText(1, username);
            if (s.step()) {
                const auto id = s.colInt64(0);
                Stmt u(db_, "UPDATE users SET password_hash = ? WHERE id = ?;");
                u.bindText(1, password_hash);
                u.bindInt64(2, id);
                u.exec();
                return id;
            }
        }
        Stmt ins(db_, "INSERT INTO users(username, password_hash) VALUES (?, ?);");
        ins.bindText(1, username);
        ins.bindText(2, password_hash);
        ins.exec();
        return sqlite3_last_insert_rowid(db_);
    }

    std::optional<SessionRow> sessionByTokenHash(std::string_view token_hash) {
        std::lock_guard lock(mu_);
        Stmt s(db_,
               "SELECT id, user_id, token_hash, expires_at, revoked FROM sessions "
               "WHERE token_hash = ?;");
        s.bindText(1, std::string(token_hash));
        if (!s.step()) return std::nullopt;
        return SessionRow{s.colInt64(0), s.colInt64(1), s.colText(2), s.colInt64(3),
                          s.colInt64(4) != 0};
    }

    std::int64_t createSession(std::int64_t user_id, std::string_view token_hash,
                               std::int64_t expires_at) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "INSERT INTO sessions(user_id, token_hash, expires_at) VALUES (?, ?, ?);");
        s.bindInt64(1, user_id);
        s.bindText(2, std::string(token_hash));
        s.bindInt64(3, expires_at);
        s.exec();
        return sqlite3_last_insert_rowid(db_);
    }

    void revokeSessionByHash(std::string_view token_hash) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "UPDATE sessions SET revoked = 1 WHERE token_hash = ?;");
        s.bindText(1, std::string(token_hash));
        s.exec();
    }

    void revokeAllSessions(std::int64_t user_id) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "UPDATE sessions SET revoked = 1 WHERE user_id = ?;");
        s.bindInt64(1, user_id);
        s.exec();
    }

    // AUTH-4 change-password: новый хэш и отзыв ВСЕХ сессий пользователя одной
    // транзакцией (текущая сессия тоже отзывается; новая выдаётся отдельно).
    void updatePasswordAndRevokeSessions(std::int64_t user_id, std::string_view password_hash) {
        std::lock_guard lock(mu_);
        const auto run = [this](const char* sql) {
            char* err = nullptr;
            if (sqlite3_exec(db_, sql, nullptr, nullptr, &err) != SQLITE_OK) {
                std::string message = err ? err : "sqlite error";
                sqlite3_free(err);
                throw std::runtime_error(message);
            }
        };
        run("BEGIN IMMEDIATE;");
        try {
            {
                Stmt s(db_, "UPDATE users SET password_hash = ? WHERE id = ?;");
                s.bindText(1, std::string(password_hash));
                s.bindInt64(2, user_id);
                s.exec();
            }
            {
                Stmt s(db_, "UPDATE sessions SET revoked = 1 WHERE user_id = ?;");
                s.bindInt64(1, user_id);
                s.exec();
            }
            run("COMMIT;");
        } catch (...) {
            try {
                run("ROLLBACK;");
            } catch (...) {
                // ошибку отката не маскируем исходную
            }
            throw;
        }
    }

    // Полный сброс контента библиотеки (REMARK-3): дочерние таблицы — строго
    // перед tracks (FK); settings/quotas/followers/activities/deliveries/
    // blocked_domains/plugins не трогаем. VACUUM не выполняем.
    void resetLibrary() {
        std::lock_guard lock(mu_);
        static constexpr std::array<const char*, 9> statements = {
            "DELETE FROM playlist_items;",
            "DELETE FROM playlists;",
            "DELETE FROM favorites;",
            "DELETE FROM plays;",
            "DELETE FROM jobs;",
            "DELETE FROM track_lyrics;",
            "DELETE FROM tracks;",
            "DELETE FROM albums;",
            "DELETE FROM artists;",
        };
        for (const char* sql : statements) {
            Stmt s(db_, sql);
            s.exec();
        }
    }

    // ---- плейлисты ----

    struct PlaylistRow {
        std::int64_t id{};
        std::string name;
        std::string description;
        std::string visibility;
        int track_count{};
    };

    std::int64_t createPlaylist(const std::string& name, const std::string& description,
                                const std::string& visibility) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "INSERT INTO playlists(name, description, visibility) VALUES (?, ?, ?);");
        s.bindText(1, name);
        s.bindText(2, description);
        s.bindText(3, visibility);
        s.exec();
        return sqlite3_last_insert_rowid(db_);
    }

    std::vector<PlaylistRow> playlists() {
        std::lock_guard lock(mu_);
        std::vector<PlaylistRow> out;
        Stmt s(db_, "SELECT p.id, p.name, p.description, p.visibility, COUNT(i.track_id) "
                    "FROM playlists p LEFT JOIN playlist_items i ON i.playlist_id = p.id "
                    "GROUP BY p.id ORDER BY p.created, p.id;");
        while (s.step()) {
            out.push_back({s.colInt64(0), s.colText(1), s.colText(2), s.colText(3),
                           static_cast<int>(s.colInt64(4))});
        }
        return out;
    }

    std::optional<PlaylistRow> playlist(std::int64_t id) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "SELECT p.id, p.name, p.description, p.visibility, COUNT(i.track_id) "
                    "FROM playlists p LEFT JOIN playlist_items i ON i.playlist_id = p.id "
                    "WHERE p.id = ? GROUP BY p.id;");
        s.bindInt64(1, id);
        if (!s.step()) return std::nullopt;
        return PlaylistRow{s.colInt64(0), s.colText(1), s.colText(2), s.colText(3),
                           static_cast<int>(s.colInt64(4))};
    }

    void updatePlaylist(std::int64_t id, const std::optional<std::string>& name,
                        const std::optional<std::string>& description,
                        const std::optional<std::string>& visibility) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "UPDATE playlists SET name = COALESCE(?, name), "
                    "description = COALESCE(?, description), "
                    "visibility = COALESCE(?, visibility) WHERE id = ?;");
        if (name) s.bindText(1, *name);
        else s.bindNull(1);
        if (description) s.bindText(2, *description);
        else s.bindNull(2);
        if (visibility) s.bindText(3, *visibility);
        else s.bindNull(3);
        s.bindInt64(4, id);
        s.exec();
    }

    void deletePlaylist(std::int64_t id) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "DELETE FROM playlists WHERE id = ?;");
        s.bindInt64(1, id);
        s.exec();
    }

    void addPlaylistTracks(std::int64_t playlist_id, const std::vector<std::int64_t>& track_ids,
                           std::optional<int> position = std::nullopt) {
        std::lock_guard lock(mu_);
        std::int64_t pos = 0;
        if (position && *position >= 0) {
            // Вставка по позиции: сдвигаем существующие элементы, начиная с position.
            Stmt shift(db_, "UPDATE playlist_items SET position = position + ? "
                            "WHERE playlist_id = ? AND position >= ?;");
            shift.bindInt64(1, static_cast<std::int64_t>(track_ids.size()));
            shift.bindInt64(2, playlist_id);
            shift.bindInt64(3, *position);
            shift.exec();
            pos = static_cast<std::int64_t>(*position) - 1;
        } else {
            Stmt max_pos(db_, "SELECT COALESCE(MAX(position), 0) FROM playlist_items WHERE playlist_id = ?;");
            max_pos.bindInt64(1, playlist_id);
            if (max_pos.step()) pos = max_pos.colInt64(0);
        }
        for (const auto track_id : track_ids) {
            Stmt s(db_, "INSERT OR IGNORE INTO playlist_items(playlist_id, position, track_id) "
                        "VALUES (?, ?, ?);");
            s.bindInt64(1, playlist_id);
            s.bindInt64(2, ++pos);
            s.bindInt64(3, track_id);
            s.exec();
        }
    }

    void removePlaylistTracks(std::int64_t playlist_id, const std::vector<std::int64_t>& track_ids) {
        std::lock_guard lock(mu_);
        for (const auto track_id : track_ids) {
            Stmt s(db_, "DELETE FROM playlist_items WHERE playlist_id = ? AND track_id = ?;");
            s.bindInt64(1, playlist_id);
            s.bindInt64(2, track_id);
            s.exec();
        }
    }

    std::vector<std::int64_t> playlistTrackIds(std::int64_t playlist_id) {
        std::lock_guard lock(mu_);
        std::vector<std::int64_t> out;
        Stmt s(db_, "SELECT track_id FROM playlist_items WHERE playlist_id = ? ORDER BY position;");
        s.bindInt64(1, playlist_id);
        while (s.step()) out.push_back(s.colInt64(0));
        return out;
    }

    // ---- избранное и история прослушиваний ----

    // Идемпотентно: повторное добавление существующей пары (kind, item_id) — no-op.
    void addFavorite(const std::string& kind, std::int64_t item_id) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "INSERT OR IGNORE INTO favorites(kind, item_id) VALUES (?, ?);");
        s.bindText(1, kind);
        s.bindInt64(2, item_id);
        s.exec();
    }

    void removeFavorite(const std::string& kind, std::int64_t item_id) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "DELETE FROM favorites WHERE kind = ? AND item_id = ?;");
        s.bindText(1, kind);
        s.bindInt64(2, item_id);
        s.exec();
    }

    bool isFavorite(const std::string& kind, std::int64_t item_id) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "SELECT 1 FROM favorites WHERE kind = ? AND item_id = ?;");
        s.bindText(1, kind);
        s.bindInt64(2, item_id);
        return s.step();
    }

    // id избранных заданного вида, свежие первыми.
    std::vector<std::int64_t> favoriteIds(const std::string& kind) {
        std::lock_guard lock(mu_);
        std::vector<std::int64_t> out;
        Stmt s(db_, "SELECT item_id FROM favorites WHERE kind = ? ORDER BY created DESC;");
        s.bindText(1, kind);
        while (s.step()) out.push_back(s.colInt64(0));
        return out;
    }

    void recordPlay(std::int64_t track_id, int position) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "INSERT INTO plays(track_id, position) VALUES (?, ?);");
        s.bindInt64(1, track_id);
        s.bindInt64(2, position);
        s.exec();
    }

    // Последние прослушивания: дедуп по track_id (самое свежее на трек),
    // свежие первыми, не более limit строк.
    std::vector<std::pair<std::int64_t, std::string>> recentPlays(int limit) {
        std::lock_guard lock(mu_);
        std::vector<std::pair<std::int64_t, std::string>> out;
        Stmt s(db_, "SELECT track_id, MAX(played_at) FROM plays GROUP BY track_id "
                    "ORDER BY MAX(played_at) DESC LIMIT ?;");
        s.bindInt64(1, limit);
        while (s.step()) out.emplace_back(s.colInt64(0), s.colText(1));
        return out;
    }

    // ---- доставка (персистентная очередь) ----

    void enqueueDelivery(const std::string& inbox, const std::string& payload, std::int64_t delay_seconds = 0) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "INSERT INTO deliveries(inbox, payload, next_at) "
                    "VALUES (?, ?, CAST(strftime('%s','now') AS INTEGER) + ?);");
        s.bindText(1, inbox);
        s.bindText(2, payload);
        s.bindInt64(3, delay_seconds);
        s.exec();
    }

    struct DeliveryRow {
        std::int64_t id{};
        std::string inbox;
        std::string payload;
        int attempts{};
    };

    std::optional<DeliveryRow> claimDelivery() {
        std::lock_guard lock(mu_);
        // Атомарный claim: UPDATE ... RETURNING в одной команде резервирует строку
        // (next_at сдвигается в будущее), чтобы несколько воркеров не взяли её же.
        Stmt s(db_, "UPDATE deliveries "
                    "SET next_at = CAST(strftime('%s','now') AS INTEGER) + 3600 "
                    "WHERE id = (SELECT id FROM deliveries "
                    "            WHERE next_at <= CAST(strftime('%s','now') AS INTEGER) "
                    "              AND attempts < 5 "
                    "            ORDER BY id LIMIT 1) "
                    "RETURNING id, inbox, payload, attempts;");
        if (!s.step()) return std::nullopt;
        DeliveryRow row;
        row.id = s.colInt64(0);
        row.inbox = s.colText(1);
        row.payload = s.colText(2);
        row.attempts = static_cast<int>(s.colInt64(3));
        return row;
    }

    void finishDelivery(std::int64_t id) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "DELETE FROM deliveries WHERE id = ?;");
        s.bindInt64(1, id);
        s.exec();
    }

    void failDelivery(std::int64_t id, const std::string& error) {
        std::lock_guard lock(mu_);
        // Экспоненциальная пауза: 5, 15, 45, 135, 405 секунд (5 * 3^attempts).
        std::int64_t attempts = 0;
        {
            Stmt s(db_, "SELECT attempts FROM deliveries WHERE id = ?;");
            s.bindInt64(1, id);
            if (s.step()) attempts = s.colInt64(0);
        }
        std::int64_t delay = 5;
        for (std::int64_t i = 0; i < attempts; ++i) delay *= 3;
        Stmt s(db_, "UPDATE deliveries SET attempts = attempts + 1, last_error = ?, "
                    "next_at = CAST(strftime('%s','now') AS INTEGER) + ? "
                    "WHERE id = ?;");
        s.bindText(1, error);
        s.bindInt64(2, delay);
        s.bindInt64(3, id);
        s.exec();
    }

    std::vector<std::string> queueSummary() {
        std::lock_guard lock(mu_);
        std::vector<std::string> out;
        Stmt s(db_, "SELECT inbox, attempts, last_error FROM deliveries ORDER BY id;");
        while (s.step()) {
            out.push_back(s.colText(0) + " | attempts=" + std::to_string(s.colInt64(1)) +
                          " | " + s.colText(2));
        }
        return out;
    }

    // ---- блок-лист доменов ----

    void blockDomain(const std::string& domain) {
        std::lock_guard lock(mu_);
        Stmt s(db_, "INSERT OR IGNORE INTO blocked_domains(domain) VALUES (?);");
        s.bindText(1, domain);
        s.exec();
    }

    std::vector<std::string> blockedDomains() {
        std::lock_guard lock(mu_);
        std::vector<std::string> out;
        Stmt s(db_, "SELECT domain FROM blocked_domains ORDER BY domain;");
        while (s.step()) out.push_back(s.colText(0));
        return out;
    }

    std::vector<JobRow> loadJobs() {
        std::lock_guard lock(mu_);
        std::vector<JobRow> rows;
        Stmt s(db_, "SELECT id, kind, status, progress, log_text, result_json, error FROM jobs ORDER BY id;");
        while (s.step()) {
            JobRow row;
            row.id = s.colText(0);
            row.kind = s.colText(1);
            row.status = s.colText(2);
            row.progress = static_cast<int>(s.colInt64(3));
            row.log = s.colText(4);
            row.result_json = s.colText(5);
            row.error = s.colText(6);
            rows.push_back(std::move(row));
        }
        return rows;
    }

private:
    struct Stmt {
        sqlite3_stmt* s = nullptr;
        Stmt(sqlite3* d, const char* sql) {
            if (sqlite3_prepare_v2(d, sql, -1, &s, nullptr) != SQLITE_OK) {
                throw std::runtime_error("prepare failed: " + std::string(sqlite3_errmsg(d)));
            }
        }
        ~Stmt() { sqlite3_finalize(s); }
        void bindText(int i, const std::string& v) {
            sqlite3_bind_text(s, i, v.c_str(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
        }
        void bindInt64(int i, std::int64_t v) { sqlite3_bind_int64(s, i, v); }
        void bindNull(int i) { sqlite3_bind_null(s, i); }
        bool step() { return sqlite3_step(s) == SQLITE_ROW; }
        void exec() {
            if (sqlite3_step(s) != SQLITE_DONE) throw std::runtime_error("sqlite step failed");
        }
        std::int64_t colInt64(int i) { return sqlite3_column_int64(s, i); }
        std::string colText(int i) {
            const auto* t = sqlite3_column_text(s, i);
            return t ? reinterpret_cast<const char*>(t) : "";
        }
    };

    static sqlite3* open(const std::filesystem::path& file) {
        sqlite3* d = nullptr;
        const std::string path = file.string();
        if (sqlite3_open_v2(path.c_str(), &d, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) != SQLITE_OK) {
            std::string message = d ? sqlite3_errmsg(d) : "sqlite open failed";
            sqlite3_close(d);
            throw std::runtime_error(message);
        }
        return d;
    }

    // mb_lower() нужен только поиску, но регистрируется на соединении сразу:
    // SQLite не умеет Unicode-регистронезависимый LIKE из коробки.
    static void registerFunctions(sqlite3* d) {
        const int rc = sqlite3_create_function_v2(
            d, "mb_lower", 1, SQLITE_UTF8 | SQLITE_DETERMINISTIC, nullptr, &detail::mbLowerFunc,
            nullptr, nullptr, nullptr);
        if (rc != SQLITE_OK) {
            throw std::runtime_error("sqlite: cannot register mb_lower: " +
                                     std::string(sqlite3_errmsg(d)));
        }
    }

    std::optional<std::int64_t> queryId(const std::string& sql, const std::string& a) {
        Stmt s(db_, sql.c_str());
        s.bindText(1, a);
        if (!s.step()) return std::nullopt;
        return s.colInt64(0);
    }

    std::optional<std::int64_t> queryId(const std::string& sql, const std::string& a, const std::string& b) {
        Stmt s(db_, sql.c_str());
        s.bindText(1, a);
        s.bindText(2, b);
        if (!s.step()) return std::nullopt;
        return s.colInt64(0);
    }

    std::int64_t insert(const std::string& sql, const std::vector<std::string>& values) {
        Stmt s(db_, sql.c_str());
        for (int i = 0; i < static_cast<int>(values.size()); ++i) s.bindText(i + 1, values[static_cast<std::size_t>(i)]);
        s.exec();
        return sqlite3_last_insert_rowid(db_);
    }

    // Служебные значения «тега нет»: пусто или маркеры, которые пишет скан.
    static bool isMissingTag(std::string_view value) {
        return value.empty() || value == "Unknown Artist" || value == "Unknown Album" ||
               value == "Unknown";
    }

    static AlbumRow readAlbum(Stmt& s) {
        AlbumRow a;
        a.id = s.colInt64(0);
        a.title = s.colText(1);
        a.artist = s.colText(2);
        a.year = static_cast<int>(s.colInt64(3));
        a.genre = s.colText(4);
        a.track_count = static_cast<int>(s.colInt64(5));
        a.cover_path = s.colText(6);
        return a;
    }

    static TrackRow readTrack(Stmt& s) {
        TrackRow t;
        t.id = s.colInt64(0);
        t.album_id = s.colInt64(1);
        t.title = s.colText(2);
        t.artist = s.colText(3);
        t.album = s.colText(4);
        t.track_no = static_cast<int>(s.colInt64(5));
        t.duration = static_cast<int>(s.colInt64(6));
        t.format = s.colText(7);
        t.path = s.colText(8);
        t.provenance = s.colText(9);
        t.size_bytes = s.colInt64(10);
        t.external_id = s.colText(11);
        return t;
    }

    std::vector<TrackRow> queryTracks(const std::string& sql, const std::string& a) {
        Stmt s(db_, sql.c_str());
        s.bindText(1, a);
        std::vector<TrackRow> rows;
        while (s.step()) rows.push_back(readTrack(s));
        return rows;
    }

    std::vector<TrackRow> queryTracks(const std::string& sql, const std::string& a,
                                        const std::string& b, const std::string& c) {
        Stmt s(db_, sql.c_str());
        s.bindText(1, a);
        s.bindText(2, b);
        s.bindText(3, c);
        std::vector<TrackRow> rows;
        while (s.step()) rows.push_back(readTrack(s));
        return rows;
    }

    std::filesystem::path data_dir_;
    sqlite3* db_ = nullptr;
    std::mutex mu_;
};

}  // namespace Mb
