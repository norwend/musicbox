// mbcore: тесты конкурентности (ASYNC-1, docs/specs/async.md §ASYNC-1).
//
// 1. http_calls_concurrent — 8 потоков × 100 albums() через один ApiClient:
//    HTTP-вызовы конкурентны (на каждый запрос — своё соединение), счётчик == 800.
// 2. queue_concurrent — 4 потока × 500 операций над одной Queue: без крэша,
//    инварианты очереди на финальном (квiescent) состоянии.
// 3. favorites_cache_concurrent — параллельные favoriteToggle/isFavorite через
//    C-API (кэш избранного в MbcoreClient): итоговое состояние согласовано.
// 4. capi_concurrent — смешанные вызовы C-API из 4 потоков: без крэша, JSON валиден.
//
// C-API создаёт внутри PosixHttpClient, поэтому для тестов 3–4 используется
// мини-HTTP-сервер на loopback (как в test_mvp).

#include "mbcore/api.hpp"
#include "mbcore/capi.h"
#include "mbcore/queue.hpp"

#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK " #cond " failed\n"; \
            ++g_failures;                                                 \
        }                                                                 \
    } while (false)

MBCore::Track makeTrack(std::int64_t id) {
    MBCore::Track track;
    track.id = id;
    track.album_id = 1;
    track.title = "Track " + std::to_string(id);
    track.artist = "Artist";
    track.album = "Album";
    track.track_no = static_cast<int>(id);
    track.duration = 100;
    track.format = "flac";
    track.playable_formats = {"original"};
    return track;
}

MBCore::HttpResponse jsonResponse(std::string body, int status = 200) {
    MBCore::HttpResponse response;
    response.status = status;
    response.body = std::move(body);
    return response;
}

// Fake-транспорт с атомарным счётчиком: проверяет, что один ApiClient можно
// вызывать из нескольких потоков (состояния на запрос нет).
class CountingFakeHttp final : public MBCore::HttpClient {
public:
    std::expected<MBCore::HttpResponse, MBCore::TransportError> send(
        const MBCore::HttpRequest&) override {
        calls.fetch_add(1, std::memory_order_relaxed);
        return jsonResponse(
            R"({"items":[{"id":1,"title":"Concurrent","artist":"A","year":2020,"genre":"rock","track_count":1,"cover_url":null}]})");
    }

    std::atomic<int> calls{0};
};

// Мини-HTTP-сервер на loopback: каждое соединение обслуживается своим потоком,
// поэтому параллельные вызовы C-API действительно конкурентны. Responder должен
// быть потокобезопасным (состояние — под мьютексом у вызывающего).
class MiniServer {
public:
    using Responder = std::function<std::pair<int, std::string>(const std::string&)>;

    explicit MiniServer(Responder responder) : responder_(std::move(responder)) {
        fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        CHECK(fd_ >= 0);
        int yes = 1;
        ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        CHECK(::bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0);
        CHECK(::listen(fd_, 128) == 0);
        socklen_t len = sizeof addr;
        ::getsockname(fd_, reinterpret_cast<sockaddr*>(&addr), &len);
        port_ = ntohs(addr.sin_port);
        accept_thread_ = std::thread([this] { acceptLoop(); });
    }

    MiniServer(const MiniServer&) = delete;
    MiniServer& operator=(const MiniServer&) = delete;

    ~MiniServer() {
        stop_.store(true, std::memory_order_relaxed);
        if (fd_ >= 0) {
            ::shutdown(fd_, SHUT_RDWR);
            ::close(fd_);
            fd_ = -1;
        }
        if (accept_thread_.joinable()) accept_thread_.join();
        std::vector<std::thread> workers;
        {
            std::lock_guard lock(workers_mu_);
            workers.swap(workers_);
        }
        for (auto& worker : workers) {
            if (worker.joinable()) worker.join();
        }
    }

    [[nodiscard]] int port() const { return port_; }

private:
    void acceptLoop() {
        while (!stop_.load(std::memory_order_relaxed)) {
            sockaddr_in peer{};
            socklen_t len = sizeof peer;
            const int conn = ::accept(fd_, reinterpret_cast<sockaddr*>(&peer), &len);
            if (conn < 0) continue;
            std::lock_guard lock(workers_mu_);
            workers_.emplace_back([this, conn] { serveOne(conn); });
        }
    }

    void serveOne(int conn) {
        std::string raw;
        char buffer[4096];
        while (!stop_.load(std::memory_order_relaxed)) {
            const auto header_end = raw.find("\r\n\r\n");
            if (header_end != std::string::npos) {
                std::size_t content_length = 0;
                const auto cl = raw.find("Content-Length:");
                if (cl != std::string::npos && cl < header_end) {
                    constexpr std::size_t prefix_len = std::strlen("Content-Length:");
                    const auto value_end = raw.find("\r\n", cl);
                    if (value_end != std::string::npos) {
                        try {
                            content_length = std::stoul(
                                raw.substr(cl + prefix_len, value_end - (cl + prefix_len)));
                        } catch (...) {
                            content_length = 0;
                        }
                    }
                }
                if (raw.size() >= header_end + 4 + content_length) break;
            }
            const auto got = ::recv(conn, buffer, sizeof buffer, 0);
            if (got <= 0) break;
            raw.append(buffer, static_cast<std::size_t>(got));
        }
        auto [status, body] = responder_(raw);
        std::string response = "HTTP/1.1 " + std::to_string(status) + " Mini\r\n";
        response += "Content-Type: application/json\r\n";
        response += "Connection: close\r\n";
        response += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
        response += body;
        ::send(conn, response.data(), response.size(), MSG_NOSIGNAL);
        ::close(conn);
    }

    Responder responder_;
    int fd_ = -1;
    int port_ = 0;
    std::atomic<bool> stop_{false};
    std::thread accept_thread_;
    std::mutex workers_mu_;
    std::vector<std::thread> workers_;
};

// ---- 1. HTTP-вызовы конкурентны ----

void testHttpCallsConcurrent() {
    CountingFakeHttp fake;
    MBCore::ApiClient api(fake, "http://x", "tok");

    constexpr int kThreads = 8;
    constexpr int kCallsPerThread = 100;
    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < kCallsPerThread; ++i) {
                auto albums = api.albums("year");
                if (!albums || albums->size() != 1 || (*albums)[0].title != "Concurrent") {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }
    for (auto& thread : threads) thread.join();

    CHECK(failures.load() == 0);
    CHECK(fake.calls.load() == kThreads * kCallsPerThread);
}

// ---- 2. Queue: случайная смесь операций из 4 потоков ----

void testQueueConcurrent() {
    MBCore::Queue queue;
    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    threads.reserve(4);
    for (unsigned t = 0; t < 4; ++t) {
        threads.emplace_back([&queue, &failures, t] {
            std::mt19937 rng(1000 + t);
            std::uniform_int_distribution<int> operation(0, 4);
            std::uniform_int_distribution<int> size_dist(0, 8);
            std::uniform_int_distribution<int> index_dist(0, 12);
            for (int i = 0; i < 500; ++i) {
                switch (operation(rng)) {
                    case 0: {
                        std::vector<MBCore::Track> tracks;
                        const int count = size_dist(rng);
                        tracks.reserve(static_cast<std::size_t>(count));
                        for (int n = 0; n < count; ++n) {
                            tracks.push_back(makeTrack(static_cast<std::int64_t>(n) + 1));
                        }
                        queue.setTracks(std::move(tracks));
                        break;
                    }
                    case 1:
                        (void)queue.next();
                        break;
                    case 2:
                        queue.insert(static_cast<std::size_t>(index_dist(rng)),
                                     makeTrack(static_cast<std::int64_t>(index_dist(rng)) + 1));
                        break;
                    case 3:
                        queue.remove(static_cast<std::size_t>(index_dist(rng)));
                        break;
                    default:
                        (void)queue.current();
                        (void)queue.upcoming();
                        break;
                }
                if (i % 50 == 0) {
                    // Копия текущего трека валидна сама по себе (две отдельные
                    // блокировки нельзя сравнивать: между ними очередь могла
                    // измениться другим потоком).
                    const auto current = queue.current();
                    if (current && current->id <= 0) {
                        failures.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
        });
    }
    for (auto& thread : threads) thread.join();

    CHECK(failures.load() == 0);
    // Финальное состояние quiescent — инварианты проверяемы.
    const auto size = queue.tracks().size();
    const auto current_index = queue.currentIndex();
    CHECK(!current_index || *current_index < size);
    CHECK(queue.upcoming().size() <= size);
    CHECK(queue.currentIndex() == current_index);  // чтение не мутирует
}

// ---- 3. Кэш избранного: параллельные toggle/isFavorite (C-API) ----

void testFavoritesCacheConcurrent() {
    std::mutex state_mutex;
    std::set<std::int64_t> favorites;
    std::atomic<int> requests{0};

    MiniServer server([&](const std::string& request) -> std::pair<int, std::string> {
        requests.fetch_add(1, std::memory_order_relaxed);
        const auto track_id = [&request]() -> std::int64_t {
            constexpr std::string_view prefix = "/api/v1/tracks/";
            const auto pos = request.find(prefix);
            if (pos == std::string::npos) return -1;
            const auto start = pos + prefix.size();
            const auto end = request.find('/', start);
            if (end == std::string::npos) return -1;
            try {
                return std::stoll(request.substr(start, end - start));
            } catch (...) {
                return -1;
            }
        }();

        if (request.starts_with("GET /api/v1/favorites")) {
            std::lock_guard lock(state_mutex);
            std::string tracks;
            for (const auto id : favorites) {
                if (!tracks.empty()) tracks += ",";
                tracks += R"({"id":)" + std::to_string(id) +
                          R"(,"album_id":1,"title":"T","artist":"A","album":"Al","track_no":1,)"
                          R"("duration":10,"format":"flac","playable_formats":["original"],)"
                          R"("cover_url":null})";
            }
            return {200, R"({"tracks":[)" + tracks + R"(],"albums":[],"playlists":[]})"};
        }
        if (track_id >= 0) {
            std::lock_guard lock(state_mutex);
            if (request.starts_with("POST ")) favorites.insert(track_id);
            else if (request.starts_with("DELETE ")) favorites.erase(track_id);
            return {204, ""};
        }
        return {404, R"({"error":"not found"})"};
    });

    const std::string base = "http://127.0.0.1:" + std::to_string(server.port()) + "/";
    MbcoreClient* client = mbcoreClientCreate(base.c_str(), "tok");
    CHECK(client != nullptr);
    if (!client) return;

    constexpr int kThreads = 4;
    constexpr int kTogglesPerThread = 25;
    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int t = 1; t <= kThreads; ++t) {
        threads.emplace_back([&, t] {
            const std::string id = std::to_string(t);
            for (int i = 0; i < kTogglesPerThread; ++i) {
                char* err = nullptr;
                char* result = mbcoreFavoriteToggle(client, "track", id.c_str(), 1, &err);
                if (!result || err) failures.fetch_add(1, std::memory_order_relaxed);
                if (result) mbFree(result);
                if (err) mbFree(err);
            }
        });
    }
    // Читатель параллельно с писателями: кэш обязан отдавать валидный ответ.
    threads.emplace_back([&] {
        int value = -1;
        for (int i = 0; i < 100; ++i) {
            char* err = nullptr;
            if (mbcoreIsFavorite(client, "track", "1", &value, &err) == MBCORE_OK &&
                (value == 0 || value == 1)) {
                // ok
            } else {
                failures.fetch_add(1, std::memory_order_relaxed);
            }
            if (err) mbFree(err);
            char* cached = mbcoreFavoritesCached(client, &err);
            if (!cached) {
                failures.fetch_add(1, std::memory_order_relaxed);
            } else {
                try {
                    const auto document = nlohmann::json::parse(cached);
                    if (!document.contains("tracks") || !document["tracks"].is_array()) {
                        failures.fetch_add(1, std::memory_order_relaxed);
                    }
                } catch (const std::exception&) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }
                mbFree(cached);
            }
            if (err) mbFree(err);
        }
    });
    for (auto& thread : threads) thread.join();

    CHECK(failures.load() == 0);
    // На сервере — ровно 4 избранных трека (по одному на поток-писатель).
    {
        std::lock_guard lock(state_mutex);
        CHECK(favorites.size() == kThreads);
    }
    // Кэш mbcore согласован с сервером: все 4 трека — избранные.
    for (int t = 1; t <= kThreads; ++t) {
        int is_favorite = -1;
        CHECK(mbcoreIsFavorite(client, "track", std::to_string(t).c_str(), &is_favorite,
                               nullptr) == MBCORE_OK);
        CHECK(is_favorite == 1);
    }
    char* cached = mbcoreFavoritesCached(client, nullptr);
    CHECK(cached != nullptr);
    if (cached) {
        const auto document = nlohmann::json::parse(cached);
        CHECK(document["tracks"].size() == kThreads);
        mbFree(cached);
    }
    CHECK(requests.load() > kThreads * kTogglesPerThread);
    mbcoreClientDestroy(client);
}

// ---- 4. C-API: смешанные вызовы из 4 потоков ----

void testCapiConcurrent() {
    MiniServer server([](const std::string& request) -> std::pair<int, std::string> {
        if (request.find("Bearer good-token") == std::string::npos) {
            return {401, R"({"error":"bad token"})"};
        }
        if (request.starts_with("GET /api/v1/library/albums")) {
            return {200, R"({"items":[{"id":1,"title":"Concurrent","artist":"A","year":2020,"genre":"rock","track_count":1,"cover_url":null}]})"};
        }
        if (request.starts_with("GET /api/v1/library/tracks")) {
            return {200, R"({"items":[{"id":1,"album_id":1,"title":"T","artist":"A","album":"Al","track_no":1,"duration":10,"format":"flac","playable_formats":["original"],"cover_url":null}]})"};
        }
        if (request.starts_with("GET /api/v1/favorites")) {
            return {200, R"({"tracks":[],"albums":[],"playlists":[]})"};
        }
        return {200, R"({"items":[]})"};
    });

    const std::string base = "http://127.0.0.1:" + std::to_string(server.port()) + "/";
    MbcoreClient* client = mbcoreClientCreate(base.c_str(), "good-token");
    CHECK(client != nullptr);
    if (!client) return;

    const char* tracks_json = R"([
        {"id":1,"album_id":1,"title":"Alpha","artist":"A","album":"Al","track_no":1,"duration":10,"format":"flac","playable_formats":["original"],"cover_url":null},
        {"id":2,"album_id":1,"title":"Beta","artist":"A","album":"Al","track_no":2,"duration":20,"format":"flac","playable_formats":["original"],"cover_url":null}
    ])";

    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    threads.reserve(4);
    for (unsigned t = 0; t < 4; ++t) {
        threads.emplace_back([&, t] {
            std::mt19937 rng(2000 + t);
            std::uniform_int_distribution<int> operation(0, 4);
            for (int i = 0; i < 50; ++i) {
                char* err = nullptr;
                switch (operation(rng)) {
                    case 0: {
                        char* albums = nullptr;
                        const int code = mbcoreAlbums(client, "year", &albums, &err);
                        if (code != MBCORE_OK || !albums) {
                            failures.fetch_add(1, std::memory_order_relaxed);
                        } else {
                            try {
                                const auto document = nlohmann::json::parse(albums);
                                if (!document.contains("items")) {
                                    failures.fetch_add(1, std::memory_order_relaxed);
                                }
                            } catch (const std::exception&) {
                                failures.fetch_add(1, std::memory_order_relaxed);
                            }
                            mbFree(albums);
                        }
                        break;
                    }
                    case 1: {
                        char* tracks = mbcoreTracks(client, &err);
                        if (!tracks) {
                            failures.fetch_add(1, std::memory_order_relaxed);
                        } else {
                            try {
                                const auto document = nlohmann::json::parse(tracks);
                                if (!document.contains("items")) {
                                    failures.fetch_add(1, std::memory_order_relaxed);
                                }
                            } catch (const std::exception&) {
                                failures.fetch_add(1, std::memory_order_relaxed);
                            }
                            mbFree(tracks);
                        }
                        break;
                    }
                    case 2: {
                        char* set = mbcoreQueueSetTracks(client, tracks_json, &err);
                        if (!set) failures.fetch_add(1, std::memory_order_relaxed);
                        else mbFree(set);
                        char* next = mbcoreQueueNext(client, &err);
                        if (!next) failures.fetch_add(1, std::memory_order_relaxed);
                        else mbFree(next);
                        break;
                    }
                    case 3: {
                        char* favorites = mbcoreFavoritesCached(client, &err);
                        if (!favorites) failures.fetch_add(1, std::memory_order_relaxed);
                        else mbFree(favorites);
                        break;
                    }
                    default: {
                        char* current = mbcoreQueueCurrent(client, &err);
                        if (!current) failures.fetch_add(1, std::memory_order_relaxed);
                        else mbFree(current);
                        break;
                    }
                }
                if (err) {
                    mbFree(err);
                    err = nullptr;
                }
            }
        });
    }
    for (auto& thread : threads) thread.join();

    CHECK(failures.load() == 0);
    // Очередь после смешанных вызовов консистентна и читается без крэша.
    char* upcoming = mbcoreQueueUpcoming(client, nullptr);
    CHECK(upcoming != nullptr);
    if (upcoming) {
        const auto document = nlohmann::json::parse(upcoming);
        CHECK(document["items"].is_array());
        mbFree(upcoming);
    }
    mbcoreClientDestroy(client);
}

}  // namespace

int main() {
    testHttpCallsConcurrent();
    testQueueConcurrent();
    testFavoritesCacheConcurrent();
    testCapiConcurrent();

    if (g_failures == 0) {
        std::cout << "mbcore-concurrency-tests: all checks passed\n";
        return 0;
    }
    std::cerr << "mbcore-concurrency-tests: " << g_failures << " check(s) failed\n";
    return 1;
}
