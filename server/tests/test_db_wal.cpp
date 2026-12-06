// mb-db-wal-tests: ASYNC-6 — SQLite WAL/busy_timeout при открытии БД.
//
// 1. БД открыта в WAL: рядом с файлом появляется -wal.
// 2. Два потока пишут/читают через один Db — без «database is locked».
// 3. busy_timeout=5000: внешнее соединение держит write-lock 200 мс — запись
//    через Db ждёт и проходит (без таймаута SQLite ответил бы SQLITE_BUSY).
#include <sqlite3.h>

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
    dir /= "mb-db-wal-tests-" +
           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    const auto database_path = dir / "wal.sqlite";

    Mb::Db database(database_path);

    // 1. WAL включён: после создания схемы появляется файл -wal.
    check(std::filesystem::exists(std::filesystem::path(database_path.string() + "-wal")),
          "WAL file musicbox.db-wal created");

    // 2. Параллельные пишущий/читающий через один Db.
    std::atomic<int> write_failures{0};
    std::atomic<int> read_failures{0};
    std::atomic<int> writes{0};
    std::thread writer([&] {
        for (int i = 0; i < 200; ++i) {
            try {
                database.setSetting("wal.key." + std::to_string(i), "value-" + std::to_string(i));
                writes.fetch_add(1);
            } catch (const std::exception&) {
                write_failures.fetch_add(1);
            }
        }
    });
    std::thread reader([&] {
        for (int i = 0; i < 200; ++i) {
            try {
                (void)database.setting("wal.key." + std::to_string(i % 20));
            } catch (const std::exception&) {
                read_failures.fetch_add(1);
            }
        }
    });
    writer.join();
    reader.join();
    check(write_failures.load() == 0, "writer: no database is locked");
    check(read_failures.load() == 0, "reader: no database is locked");
    check(writes.load() == 200, "all writes committed");

    // 3. busy_timeout: второе (внешнее) соединение держит write-lock 200 мс.
    sqlite3* raw = nullptr;
    const auto open_rc = sqlite3_open(database_path.string().c_str(), &raw);
    check(open_rc == SQLITE_OK, "external sqlite connection opened");
    if (open_rc == SQLITE_OK) {
        char* error = nullptr;
        const auto begin_rc = sqlite3_exec(raw, "BEGIN IMMEDIATE;", nullptr, nullptr, &error);
        check(begin_rc == SQLITE_OK, "external write lock acquired");
        if (error) sqlite3_free(error);

        std::thread release([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            sqlite3_exec(raw, "COMMIT;", nullptr, nullptr, nullptr);
        });
        bool write_waited = false;
        try {
            database.setSetting("wal.key.locked", "waited");
            write_waited = true;
        } catch (const std::exception& e) {
            std::cerr << "busy_timeout write failed: " << e.what() << '\n';
        }
        release.join();
        check(write_waited, "write through Db waited for lock (busy_timeout)");
        sqlite3_close(raw);
    }

    // Данные на месте (WAL прочитан/слит).
    const auto stored = database.setting("wal.key.locked");
    check(stored.has_value() && *stored == "waited", "written key readable");

    std::filesystem::remove_all(dir, ec);
    if (failures == 0) {
        std::cout << "mb-db-wal-tests: all checks passed\n";
        return 0;
    }
    std::cerr << "mb-db-wal-tests: " << failures << " check(s) failed\n";
    return 1;
}
