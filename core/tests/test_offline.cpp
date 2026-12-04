// mbcore: юнит-тесты офлайн-менеджера (докачка через Range, квота, манифест,
// целостность, remove) + C-API поверх него. Без сети: FakeRangeHttpClient.

#include "fake_http.hpp"
#include "mbcore/capi.h"
#include "mbcore/offline.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <string>

namespace {

namespace fs = std::filesystem;

int g_failures = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK " #cond " failed\n"; \
            ++g_failures;                                                 \
        }                                                                 \
    } while (false)

// Каталог для временных файлов теста; устойчив к протухшему $TMPDIR.
fs::path testBaseDir() {
    try {
        const auto tmp = fs::temp_directory_path();
        if (fs::exists(tmp)) return tmp;
    } catch (const std::exception&) {
    }
    return fs::current_path();
}

fs::path uniqueTempDir(const std::string& tag) {
    static std::atomic<int> counter{0};
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    auto dir = testBaseDir() /
               ("mbcore-offline-" + tag + "-" + std::to_string(now) + "-" +
                std::to_string(counter++));
    fs::create_directories(dir);
    return dir;
}

std::string fileContents(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::int64_t fileSize(const fs::path& path) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    return ec ? 0 : static_cast<std::int64_t>(size);
}

// Докачка: первый ответ оборван на 400 байт (206 0-399/1000) → failed;
// второй вызов докачивает 400-999; третий — идемпотентный ready без HTTP.
void testDownloadResume() {
    const fs::path dir = uniqueTempDir("resume");
    const std::string content(1000, 'x');

    auto fake = std::make_shared<MBCore::FakeRangeHttpClient>(
        std::map<std::string, std::string>{{"http://stream/t1", content}});
    fake->interruptAfter(1, 400);  // первый ответ: только 400 байт, но total=1000 известен

    MBCore::OfflineManager manager(fake, dir);

    auto first = manager.download("t1", "Title", "Artist", "Album", "http://stream/t1");
    CHECK(!first.has_value());  // неполная закачка → ошибка, state failed
    if (!first) CHECK(first.error().message.find("incomplete") != std::string::npos);
    CHECK(fileSize(dir / "t1") == 400);
    CHECK(fake->requests == 1);

    // Манифест запомнил точку докачки.
    auto after_fail = manager.list();
    CHECK(after_fail.has_value());
    if (after_fail) {
        CHECK(after_fail->size() == 1);
        CHECK((*after_fail)[0].track_id == "t1");
        CHECK((*after_fail)[0].state == "failed");
        CHECK((*after_fail)[0].total_bytes == 1000);
        CHECK((*after_fail)[0].downloaded_bytes == 400);
    }

    // Второй вызов: Range: bytes=400- → 206 400-999/1000 → файл собран.
    auto second = manager.download("t1", "Title", "Artist", "Album", "http://stream/t1");
    CHECK(second.has_value());
    if (second) {
        CHECK(second->state == "ready");
        CHECK(second->total_bytes == 1000);
        CHECK(second->downloaded_bytes == 1000);
        CHECK(second->etag == "\"v1\"");
        CHECK(second->path == "t1");
        CHECK(second->artist == "Artist");
    }
    CHECK(fake->requests == 2);
    CHECK(fake->last.headers.contains("Range"));
    if (fake->last.headers.contains("Range")) {
        CHECK(fake->last.headers.at("Range") == "bytes=400-");
    }
    CHECK(fileSize(dir / "t1") == 1000);
    CHECK(fileContents(dir / "t1") == content);

    // Третий вызов: идемпотентность — ready без HTTP-запросов.
    auto third = manager.download("t1", "Title", "Artist", "Album", "http://stream/t1");
    CHECK(third.has_value());
    if (third) CHECK(third->state == "ready");
    CHECK(fake->requests == 2);

    std::error_code ec;
    fs::remove_all(dir, ec);
}

// Квота: 1000 байт при квоте 100 → ошибка 507, файл не создан, манифест пуст.
void testQuota() {
    const fs::path dir = uniqueTempDir("quota");
    const std::string content(1000, 'q');

    auto fake = std::make_shared<MBCore::FakeRangeHttpClient>(
        std::map<std::string, std::string>{{"http://stream/q", content}});
    MBCore::OfflineManager manager(fake, dir, /*quota_bytes=*/100);

    auto result = manager.download("q", "T", "A", "Al", "http://stream/q");
    CHECK(!result.has_value());
    if (!result) {
        CHECK(result.error().status == 507);
        CHECK(result.error().message.find("quota") != std::string::npos);
    }
    CHECK(!fs::exists(dir / "q"));
    CHECK(fake->requests == 1);
    CHECK(manager.used_bytes() == 0);

    auto list = manager.list();
    CHECK(list.has_value());
    if (list) CHECK(list->empty());

    std::error_code ec;
    fs::remove_all(dir, ec);
}

// Успешная закачка → список (1 трек ready) → remove: файл и запись исчезли.
void testListAndRemove() {
    const fs::path dir = uniqueTempDir("remove");
    const std::string content(500, 'r');

    auto fake = std::make_shared<MBCore::FakeRangeHttpClient>(
        std::map<std::string, std::string>{{"http://stream/r", content}});
    MBCore::OfflineManager manager(fake, dir);

    auto downloaded = manager.download("r", "T", "A", "Al", "http://stream/r");
    CHECK(downloaded.has_value());
    if (downloaded) CHECK(downloaded->state == "ready");
    CHECK(manager.used_bytes() == 500);

    auto list = manager.list();
    CHECK(list.has_value());
    if (list) {
        CHECK(list->size() == 1);
        CHECK((*list)[0].track_id == "r");
        CHECK((*list)[0].state == "ready");
        CHECK((*list)[0].total_bytes == 500);
        CHECK((*list)[0].downloaded_bytes == 500);
    }

    auto removed = manager.remove("r");
    CHECK(removed.has_value());
    CHECK(!fs::exists(dir / "r"));
    CHECK(manager.used_bytes() == 0);

    auto after = manager.list();
    CHECK(after.has_value());
    if (after) CHECK(after->empty());

    // Повторный remove неизвестного трека — ошибка 404.
    auto again = manager.remove("r");
    CHECK(!again.has_value());
    if (!again) CHECK(again.error().status == 404);

    std::error_code ec;
    fs::remove_all(dir, ec);
}

// Сервер проигнорировал Range (200 вместо 206): файл переписывается с нуля.
void testResumeServerIgnoresRange() {
    const fs::path dir = uniqueTempDir("ignore-range");
    const std::string content(1000, 'i');

    auto fake = std::make_shared<MBCore::FakeRangeHttpClient>(
        std::map<std::string, std::string>{{"http://stream/i", content}});
    fake->interruptAfter(1, 400);
    MBCore::OfflineManager manager(fake, dir);

    auto first = manager.download("i", "T", "A", "Al", "http://stream/i");
    CHECK(!first.has_value());
    CHECK(fileSize(dir / "i") == 400);

    fake->setIgnoreRange(true);  // дальше сервер отвечает 200 целиком
    auto second = manager.download("i", "T", "A", "Al", "http://stream/i");
    CHECK(second.has_value());
    if (second) {
        CHECK(second->state == "ready");
        CHECK(second->total_bytes == 1000);
    }
    CHECK(fileSize(dir / "i") == 1000);
    CHECK(fileContents(dir / "i") == content);
    CHECK(fake->requests == 2);

    std::error_code ec;
    fs::remove_all(dir, ec);
}

// Некорректный track_id отклоняется до любых запросов.
void testInvalidTrackId() {
    const fs::path dir = uniqueTempDir("bad-id");
    auto fake = std::make_shared<MBCore::FakeRangeHttpClient>(
        std::map<std::string, std::string>{});
    MBCore::OfflineManager manager(fake, dir);

    auto result = manager.download("../evil", "T", "A", "Al", "http://stream/x");
    CHECK(!result.has_value());
    if (!result) CHECK(result.error().status == 400);
    CHECK(fake->requests == 0);

    std::error_code ec;
    fs::remove_all(dir, ec);
}

// ---- C-API (без сети: список/remove читают только диск) ----

void testCapiListAndRemove() {
    const fs::path dir = uniqueTempDir("capi");
    {
        std::ofstream out(dir / "c1", std::ios::binary | std::ios::trunc);
        out << "0123456789";  // 10 байт
        std::ofstream manifest(dir / "manifest.json");
        manifest << R"([{"track_id":"c1","title":"T","artist":"A","album":"Al","path":"c1",)"
                    R"("total_bytes":10,"downloaded_bytes":10,"etag":"\"e\"","state":"ready"}])";
    }

    MbcoreClient* client = mbcoreClientCreate("http://127.0.0.1:1/", "");
    CHECK(client != nullptr);

    char* err = nullptr;
    char* json = mbcoreOfflineList(client, dir.c_str(), &err);
    CHECK(json != nullptr);
    CHECK(err == nullptr);
    if (json) {
        const std::string text(json);
        CHECK(text.find("\"items\"") != std::string::npos);
        CHECK(text.find("\"c1\"") != std::string::npos);
        CHECK(text.find("\"ready\"") != std::string::npos);
        CHECK(text.find("\"etag\"") != std::string::npos);
        mbFree(json);
    }

    char* after = mbcoreOfflineRemove(client, dir.c_str(), "c1", &err);
    CHECK(after != nullptr);
    if (after) {
        const std::string text(after);
        CHECK(text.find("\"items\":[]") != std::string::npos);
        mbFree(after);
    }
    CHECK(!fs::exists(dir / "c1"));

    char* empty = mbcoreOfflineList(client, dir.c_str(), &err);
    CHECK(empty != nullptr);
    if (empty) {
        CHECK(std::string(empty).find("\"items\":[]") != std::string::npos);
        mbFree(empty);
    }

    mbcoreClientDestroy(client);
    std::error_code ec;
    fs::remove_all(dir, ec);
}

void testCapiDownloadTransportError() {
    MbcoreClient* client = mbcoreClientCreate("http://127.0.0.1:1/", "");
    CHECK(client != nullptr);
    const fs::path dir = uniqueTempDir("capi-dl");

    char* err = nullptr;
    char* json = mbcoreOfflineDownload(client, "t", "T", "A", "Al", "http://127.0.0.1:1/x",
                                       dir.c_str(), &err);
    CHECK(json == nullptr);
    CHECK(err != nullptr);
    if (err) mbFree(err);

    mbcoreClientDestroy(client);
    std::error_code ec;
    fs::remove_all(dir, ec);
}

void testCapiInvalidArgs() {
    char* err = nullptr;
    CHECK(mbcoreOfflineDownload(nullptr, "t", "T", "A", "Al", "http://x", "/tmp", &err) == nullptr);
    CHECK(err != nullptr);
    if (err) mbFree(err);

    err = nullptr;
    CHECK(mbcoreOfflineList(nullptr, "/tmp", &err) == nullptr);
    CHECK(err != nullptr);
    if (err) mbFree(err);

    err = nullptr;
    CHECK(mbcoreOfflineRemove(nullptr, "/tmp", "t", &err) == nullptr);
    CHECK(err != nullptr);
    if (err) mbFree(err);
}

}  // namespace

int main() {
    testDownloadResume();
    testQuota();
    testListAndRemove();
    testResumeServerIgnoresRange();
    testInvalidTrackId();
    testCapiListAndRemove();
    testCapiDownloadTransportError();
    testCapiInvalidArgs();

    if (g_failures == 0) {
        std::cout << "mbcore-offline-tests: all checks passed\n";
        return 0;
    }
    std::cerr << "mbcore-offline-tests: " << g_failures << " check(s) failed\n";
    return 1;
}
