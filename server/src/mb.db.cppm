/* mb.db.cppm — SQLite: схема, вставки с параметрами, выборки для API. */
module;

#include <sqlite3.h>

export module mb.db;

export import std;

export namespace mb {

struct album_row {
    std::int64_t id{};
    std::string title;
    std::string artist;
    int year{};
    std::string genre;
    int track_count{};
};

struct track_row {
    std::int64_t id{};
    std::int64_t album_id{};
    std::string title;
    std::string artist;
    std::string album;
    int track_no{};
    int duration{};
    std::string format;
    std::string path;
};

class db {
public:
    explicit db(const std::filesystem::path& file)
        : db_(open(file)) {
        exec("PRAGMA journal_mode=WAL;");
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
                genre TEXT NOT NULL DEFAULT ''
            );
            CREATE TABLE IF NOT EXISTS tracks (
                id INTEGER PRIMARY KEY,
                album_id INTEGER NOT NULL REFERENCES albums(id),
                artist_id INTEGER NOT NULL REFERENCES artists(id),
                title TEXT NOT NULL,
                track_no INTEGER NOT NULL DEFAULT 0,
                duration INTEGER NOT NULL DEFAULT 0,
                format TEXT NOT NULL DEFAULT '',
                path TEXT NOT NULL UNIQUE
            );
            CREATE INDEX IF NOT EXISTS idx_tracks_album ON tracks(album_id);
            CREATE INDEX IF NOT EXISTS idx_tracks_artist ON tracks(artist_id);
            CREATE TABLE IF NOT EXISTS plugins (
                id TEXT PRIMARY KEY,
                enabled INTEGER NOT NULL DEFAULT 0
            );
        )");
    }

    ~db() { sqlite3_close(db_); }
    db(const db&) = delete;
    db& operator=(const db&) = delete;

    void exec(const std::string& sql) {
        std::lock_guard lock(mu_);
        char* err = nullptr;
        if (sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &err) != SQLITE_OK) {
            std::string message = err ? err : "sqlite error";
            sqlite3_free(err);
            throw std::runtime_error(message);
        }
    }

    std::int64_t get_or_create_artist(const std::string& name) {
        std::lock_guard lock(mu_);
        if (const auto id = query_id("SELECT id FROM artists WHERE name = ?;", name)) return *id;
        return insert("INSERT INTO artists(name) VALUES (?);", {name});
    }

    std::int64_t get_or_create_album(std::int64_t artist_id, const std::string& title,
                                     int year, const std::string& genre) {
        std::lock_guard lock(mu_);
        if (const auto id = query_id("SELECT id FROM albums WHERE artist_id = ? AND title = ?;",
                                     std::to_string(artist_id), title)) return *id;
        return insert("INSERT INTO albums(artist_id, title, year, genre) VALUES (?, ?, ?, ?);",
                      {std::to_string(artist_id), title, std::to_string(year), genre});
    }

    bool track_exists(const std::string& path) {
        std::lock_guard lock(mu_);
        return query_id("SELECT id FROM tracks WHERE path = ?;", path).has_value();
    }

    void insert_track(std::int64_t album_id, std::int64_t artist_id, const std::string& title,
                      int track_no, int duration, const std::string& format, const std::string& path) {
        std::lock_guard lock(mu_);
        insert("INSERT INTO tracks(album_id, artist_id, title, track_no, duration, format, path) "
               "VALUES (?, ?, ?, ?, ?, ?, ?);",
               {std::to_string(album_id), std::to_string(artist_id), title, std::to_string(track_no),
                std::to_string(duration), format, path});
    }

    std::vector<album_row> albums(const std::string& sort) {
        std::lock_guard lock(mu_);
        const std::string order = sort == "artist"   ? "ar.name ASC"
                                  : sort == "title"  ? "a.title ASC"
                                  : sort == "added"  ? "a.id DESC"
                                                     : "a.year DESC, ar.name ASC";
        const std::string sql =
            "SELECT a.id, a.title, ar.name, a.year, a.genre, COUNT(t.id) "
            "FROM albums a JOIN artists ar ON ar.id = a.artist_id "
            "LEFT JOIN tracks t ON t.album_id = a.id "
            "GROUP BY a.id, a.title, ar.name, a.year, a.genre ORDER BY " + order + ";";
        std::vector<album_row> rows;
        stmt s(db_, sql.c_str());
        while (s.step()) rows.push_back(read_album(s));
        return rows;
    }

    std::optional<album_row> album(std::int64_t id) {
        std::lock_guard lock(mu_);
        stmt s(db_,
               "SELECT a.id, a.title, ar.name, a.year, a.genre, COUNT(t.id) "
               "FROM albums a JOIN artists ar ON ar.id = a.artist_id "
               "LEFT JOIN tracks t ON t.album_id = a.id WHERE a.id = ? "
               "GROUP BY a.id, a.title, ar.name, a.year, a.genre;");
        s.bind_int64(1, id);
        if (!s.step()) return std::nullopt;
        return read_album(s);
    }

    std::vector<track_row> tracks_of_album(std::int64_t album_id) {
        std::lock_guard lock(mu_);
        return query_tracks("SELECT t.id, t.album_id, t.title, ar.name, a.title, t.track_no, "
                            "t.duration, t.format, t.path "
                            "FROM tracks t JOIN albums a ON a.id = t.album_id "
                            "JOIN artists ar ON ar.id = t.artist_id "
                            "WHERE t.album_id = ? ORDER BY t.track_no;",
                            std::to_string(album_id));
    }

    std::vector<track_row> search(const std::string& q) {
        std::lock_guard lock(mu_);
        const std::string pattern = "%" + q + "%";
        return query_tracks("SELECT t.id, t.album_id, t.title, ar.name, a.title, t.track_no, "
                            "t.duration, t.format, t.path "
                            "FROM tracks t JOIN albums a ON a.id = t.album_id "
                            "JOIN artists ar ON ar.id = t.artist_id "
                            "WHERE t.title LIKE ? OR ar.name LIKE ? OR a.title LIKE ? "
                            "ORDER BY ar.name, a.year, t.track_no LIMIT 100;",
                            pattern, pattern, pattern);
    }

    std::optional<track_row> track(std::int64_t id) {
        std::lock_guard lock(mu_);
        stmt s(db_,
               "SELECT t.id, t.album_id, t.title, ar.name, a.title, t.track_no, t.duration, "
               "t.format, t.path "
               "FROM tracks t JOIN albums a ON a.id = t.album_id "
               "JOIN artists ar ON ar.id = t.artist_id WHERE t.id = ?;");
        s.bind_int64(1, id);
        if (!s.step()) return std::nullopt;
        return read_track(s);
    }

    std::vector<std::pair<std::int64_t, std::string>> artists() {
        std::lock_guard lock(mu_);
        std::vector<std::pair<std::int64_t, std::string>> out;
        stmt s(db_, "SELECT id, name FROM artists ORDER BY name;");
        while (s.step()) out.emplace_back(s.col_int64(0), s.col_text(1));
        return out;
    }

    std::optional<bool> plugin_enabled(const std::string& id) {
        std::lock_guard lock(mu_);
        stmt s(db_, "SELECT enabled FROM plugins WHERE id = ?;");
        s.bind_text(1, id);
        if (!s.step()) return std::nullopt;
        return s.col_int64(0) != 0;
    }

    void set_plugin_enabled(const std::string& id, bool enabled) {
        std::lock_guard lock(mu_);
        stmt s(db_, "INSERT INTO plugins(id, enabled) VALUES (?, ?) "
                    "ON CONFLICT(id) DO UPDATE SET enabled = excluded.enabled;");
        s.bind_text(1, id);
        s.bind_int64(2, enabled ? 1 : 0);
        s.exec();
    }

private:
    struct stmt {
        sqlite3_stmt* s = nullptr;
        stmt(sqlite3* d, const char* sql) {
            if (sqlite3_prepare_v2(d, sql, -1, &s, nullptr) != SQLITE_OK) {
                throw std::runtime_error("prepare failed: " + std::string(sqlite3_errmsg(d)));
            }
        }
        ~stmt() { sqlite3_finalize(s); }
        void bind_text(int i, const std::string& v) {
            sqlite3_bind_text(s, i, v.c_str(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
        }
        void bind_int64(int i, std::int64_t v) { sqlite3_bind_int64(s, i, v); }
        bool step() { return sqlite3_step(s) == SQLITE_ROW; }
        void exec() {
            if (sqlite3_step(s) != SQLITE_DONE) throw std::runtime_error("sqlite step failed");
        }
        std::int64_t col_int64(int i) { return sqlite3_column_int64(s, i); }
        std::string col_text(int i) {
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

    std::optional<std::int64_t> query_id(const std::string& sql, const std::string& a) {
        stmt s(db_, sql.c_str());
        s.bind_text(1, a);
        if (!s.step()) return std::nullopt;
        return s.col_int64(0);
    }

    std::optional<std::int64_t> query_id(const std::string& sql, const std::string& a, const std::string& b) {
        stmt s(db_, sql.c_str());
        s.bind_text(1, a);
        s.bind_text(2, b);
        if (!s.step()) return std::nullopt;
        return s.col_int64(0);
    }

    std::int64_t insert(const std::string& sql, const std::vector<std::string>& values) {
        stmt s(db_, sql.c_str());
        for (int i = 0; i < static_cast<int>(values.size()); ++i) s.bind_text(i + 1, values[static_cast<std::size_t>(i)]);
        s.exec();
        return sqlite3_last_insert_rowid(db_);
    }

    static album_row read_album(stmt& s) {
        album_row a;
        a.id = s.col_int64(0);
        a.title = s.col_text(1);
        a.artist = s.col_text(2);
        a.year = static_cast<int>(s.col_int64(3));
        a.genre = s.col_text(4);
        a.track_count = static_cast<int>(s.col_int64(5));
        return a;
    }

    static track_row read_track(stmt& s) {
        track_row t;
        t.id = s.col_int64(0);
        t.album_id = s.col_int64(1);
        t.title = s.col_text(2);
        t.artist = s.col_text(3);
        t.album = s.col_text(4);
        t.track_no = static_cast<int>(s.col_int64(5));
        t.duration = static_cast<int>(s.col_int64(6));
        t.format = s.col_text(7);
        t.path = s.col_text(8);
        return t;
    }

    std::vector<track_row> query_tracks(const std::string& sql, const std::string& a) {
        stmt s(db_, sql.c_str());
        s.bind_text(1, a);
        std::vector<track_row> rows;
        while (s.step()) rows.push_back(read_track(s));
        return rows;
    }

    std::vector<track_row> query_tracks(const std::string& sql, const std::string& a,
                                        const std::string& b, const std::string& c) {
        stmt s(db_, sql.c_str());
        s.bind_text(1, a);
        s.bind_text(2, b);
        s.bind_text(3, c);
        std::vector<track_row> rows;
        while (s.step()) rows.push_back(read_track(s));
        return rows;
    }

    sqlite3* db_ = nullptr;
    std::mutex mu_;
};

}  // namespace mb
