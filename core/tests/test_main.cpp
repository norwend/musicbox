// mbcore: юнит-тесты (без внешних зависимостей, запускаются ctest).

#include "fake_http.hpp"
#include "mbcore/api.hpp"
#include "mbcore/capi.h"
#include "mbcore/library.hpp"
#include "mbcore/queue.hpp"

#include <iostream>
#include <set>
#include <string>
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

MBCore::Track makeTrack(std::int64_t id, std::string title) {
    MBCore::Track t;
    t.id = id;
    t.title = std::move(title);
    t.album_id = 1;
    t.artist = "Artist";
    t.album = "Album";
    t.duration = 100;
    t.format = "flac";
    t.playable_formats = {"original"};
    return t;
}

MBCore::HttpResponse jsonResponse(std::string body, int status = 200) {
    MBCore::HttpResponse r;
    r.status = status;
    r.body = std::move(body);
    return r;
}

void testQueueBasic() {
    MBCore::Queue q;
    q.setTracks({makeTrack(1, "A"), makeTrack(2, "B"), makeTrack(3, "C")});

    auto first = q.next();
    CHECK(first && first->id == 1);
    CHECK(q.currentIndex() == 0);
    CHECK(q.current() && q.current()->id == 1);

    auto second = q.next();
    CHECK(second && second->id == 2);

    auto prev = q.previous();
    CHECK(prev && prev->id == 1);

    CHECK(q.select(2));
    CHECK(q.current() && q.current()->id == 3);

    // Конец очереди без повтора — стоп.
    CHECK(!q.next().has_value());
}

void testQueueRepeatAll() {
    MBCore::Queue q;
    q.setTracks({makeTrack(1, "A"), makeTrack(2, "B")});
    q.setRepeat(MBCore::RepeatMode::all);
    CHECK(q.next() && q.next());
    CHECK(q.currentIndex() == 1);
    auto wrapped = q.next();
    CHECK(wrapped && wrapped->id == 1);
}

void testQueueRepeatOne() {
    MBCore::Queue q;
    q.setTracks({makeTrack(1, "A"), makeTrack(2, "B")});
    CHECK(q.select(0));
    q.setRepeat(MBCore::RepeatMode::one);
    auto same = q.advanceAfterFinish();
    CHECK(same && same->id == 1);
    CHECK(q.currentIndex() == 0);
}

void testQueueShuffleDeterministic() {
    std::vector<MBCore::Track> tracks;
    for (int i = 1; i <= 20; ++i) tracks.push_back(makeTrack(i, "T" + std::to_string(i)));

    auto collect = [&] {
        MBCore::Queue q;
        q.setShuffle(true, 12345);
        q.setTracks(tracks);
        std::vector<std::int64_t> order;
        q.setRepeat(MBCore::RepeatMode::all);
        for (int i = 0; i < 20; ++i) {
            auto t = q.next();
            if (!t) break;
            order.push_back(t->id);
        }
        return order;
    };

    const auto first = collect();
    const auto second = collect();
    CHECK(first.size() == 20);
    CHECK(first == second);
}

void testQueueShuffleCompositionNoDuplicates() {
    std::vector<MBCore::Track> tracks;
    for (int i = 1; i <= 20; ++i) tracks.push_back(makeTrack(i, "T" + std::to_string(i)));

    MBCore::Queue q;
    q.setTracks(tracks);
    q.setShuffle(true, 54321);
    q.setRepeat(MBCore::RepeatMode::all);

    std::vector<std::int64_t> order;
    std::set<std::int64_t> ids;
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        auto track = q.next();
        CHECK(track.has_value());
        if (!track) break;
        order.push_back(track->id);
        ids.insert(track->id);
    }

    // Состав тот же: все треки исходного списка ровно по одному разу.
    CHECK(order.size() == tracks.size());
    CHECK(ids.size() == tracks.size());
    for (const auto& track : tracks) CHECK(ids.contains(track.id));

    // Порядок изменён (seed фиксирован — тест детерминирован).
    bool same_order = true;
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (order[i] != tracks[i].id) same_order = false;
    }
    CHECK(!same_order);

    // Круг завершён: следующий next() снова начинает перемешанный порядок.
    const auto wrapped = q.next();
    CHECK(!order.empty() && wrapped && wrapped->id == order.front());
}

void testQueueRemove() {
    MBCore::Queue q;
    q.setTracks({makeTrack(1, "A"), makeTrack(2, "B"), makeTrack(3, "C")});
    CHECK(q.select(1));
    q.remove(0);
    CHECK(q.currentIndex() == 0);
    CHECK(q.current() && q.current()->id == 2);
    CHECK(q.tracks().size() == 2);
}

void testApiAlbums() {
    MBCore::FakeHttpClient fake({
        {"http://x/api/v1/library/albums?sort=year",
         jsonResponse(R"({"items":[
            {"id":1,"title":"Test Album","artist":"Test Artist","year":2020,"genre":"rock","track_count":2,"cover_url":null},
            {"id":2,"title":"Loose","artist":"Other","year":2021,"genre":"","track_count":1,"cover_url":"https://example.invalid/c.jpg"}
         ]})")},
    });
    MBCore::ApiClient api(fake, "http://x/", "tok");
    auto albums = api.albums("year");
    CHECK(albums.has_value());
    if (albums) {
        CHECK(albums->size() == 2);
        CHECK((*albums)[0].id == 1);
        CHECK((*albums)[0].title == "Test Album");
        CHECK(!(*albums)[0].cover_url.has_value());
        CHECK((*albums)[1].cover_url && *(*albums)[1].cover_url == "https://example.invalid/c.jpg");
    }
    CHECK(fake.requests == 1);
    CHECK(fake.last.headers.contains("Authorization"));
}

void testApiAlbumDetail() {
    MBCore::FakeHttpClient fake({
        {"http://x/api/v1/library/albums/7",
         jsonResponse(R"({"id":7,"title":"Alb","artist":"Art","year":1999,"genre":"","track_count":1,
            "cover_url":null,
            "tracks":[{"id":70,"album_id":7,"title":"Tr","artist":"Art","album":"Alb","track_no":1,
                       "duration":123,"format":"flac","playable_formats":["original"],"cover_url":null}]})")},
    });
    MBCore::ApiClient api(fake, "http://x", "");
    auto detail = api.album(7);
    CHECK(detail.has_value());
    if (detail) {
        CHECK(detail->album.id == 7);
        CHECK(detail->tracks.size() == 1);
        CHECK(detail->tracks[0].id == 70);
        CHECK(detail->tracks[0].duration == 123);
    }
}

void testApiSearchEncoding() {
    MBCore::FakeHttpClient fake({
        {"http://x/api/v1/search?q=a%20b%26c",
         jsonResponse(R"({"items":[{"id":1,"album_id":1,"title":"a b","artist":"A","album":"Al","track_no":1,"duration":1,"format":"flac","playable_formats":["original"]}]})")},
    });
    MBCore::ApiClient api(fake, "http://x", "");
    auto tracks = api.search("a b&c");
    CHECK(tracks.has_value());
    if (tracks) CHECK(tracks->size() == 1);
}

void testApiErrorStatus() {
    MBCore::FakeHttpClient fake({
        {"http://x/api/v1/library/albums?sort=year", jsonResponse("unauthorized", 401)},
    });
    MBCore::ApiClient api(fake, "http://x", "");
    auto albums = api.albums();
    CHECK(!albums.has_value());
    if (!albums) CHECK(albums.error().status == 401);
}

void testApiTransportError() {
    MBCore::FakeHttpClient fake({});
    MBCore::ApiClient api(fake, "http://x", "");
    auto albums = api.albums();
    CHECK(!albums.has_value());
    if (!albums) CHECK(albums.error().status == 0);
}

// API-3 (repair, t18 API3-1/API3-3): mbcoreQueueSetShuffle — чистая обёртка
// Queue::setShuffle: точный JSON, ошибки NULL+out_err и НЕТ side effect на current.
void testCapiQueueSetShuffle() {
    MbcoreClient* client = mbcoreClientCreate("http://127.0.0.1:1/", "");
    CHECK(client != nullptr);
    if (!client) return;
    char* err = nullptr;

    char* set = mbcoreQueueSetTracks(client, R"([{"id":1},{"id":2},{"id":3}])", &err);
    CHECK(set != nullptr);
    CHECK(err == nullptr);
    if (set) {
        CHECK(std::string(set).find("\"count\":3") != std::string::npos);
        mbFree(set);
    }

    // До shuffle current пуст → "null".
    char* before = mbcoreQueueCurrent(client, &err);
    CHECK(before != nullptr && std::string(before) == "null");
    if (before) mbFree(before);

    // Включение shuffle не должно менять current (нет side effect).
    char* on = mbcoreQueueSetShuffle(client, 1, &err);
    CHECK(on != nullptr);
    CHECK(err == nullptr);
    if (on) {
        CHECK(std::string(on) == R"({"status":"updated"})");
        mbFree(on);
    }
    char* after = mbcoreQueueCurrent(client, &err);
    CHECK(after != nullptr && std::string(after) == "null");
    if (after) mbFree(after);

    // Выключение shuffle также не трогает current.
    char* off = mbcoreQueueSetShuffle(client, 0, &err);
    CHECK(off != nullptr);
    if (off) mbFree(off);
    char* after_off = mbcoreQueueCurrent(client, &err);
    CHECK(after_off != nullptr && std::string(after_off) == "null");
    if (after_off) mbFree(after_off);

    // Ошибка: NULL client → NULL + out_err.
    err = nullptr;
    CHECK(mbcoreQueueSetShuffle(nullptr, 1, &err) == nullptr);
    CHECK(err != nullptr);
    if (err) mbFree(err);

    mbcoreClientDestroy(client);
}

// API-3 (repair, t18 API3-2/API3-3): цепочка playShuffle на уровне C-API —
// стартовый трек задаётся явным queueNext() (обёртка current не ставит), затем
// перемешанный порядок фиксируется, и current/next совпадают со стартовым треком.
void testCapiQueueShufflePlayChain() {
    MbcoreClient* client = mbcoreClientCreate("http://127.0.0.1:1/", "");
    CHECK(client != nullptr);
    if (!client) return;
    char* err = nullptr;
    constexpr int kCount = 5;

    char* set = mbcoreQueueSetTracks(
        client, R"([{"id":1},{"id":2},{"id":3},{"id":4},{"id":5}])", &err);
    CHECK(set != nullptr);
    if (set) mbFree(set);

    char* on = mbcoreQueueSetShuffle(client, 1, &err);
    CHECK(on != nullptr);
    if (on) mbFree(on);

    // Явный queueNext вместо queueCurrent: чистая обёртка current не ставит.
    std::vector<std::string> shuffled;
    char* first = mbcoreQueueNext(client, &err);
    CHECK(first != nullptr && std::string(first) != "null");
    if (first) {
        shuffled.emplace_back(first);
        mbFree(first);
    }
    for (int i = 1; i < kCount; ++i) {
        char* next = mbcoreQueueNext(client, &err);
        CHECK(next != nullptr && std::string(next) != "null");
        if (next) {
            shuffled.emplace_back(next);
            mbFree(next);
        }
    }
    CHECK(shuffled.size() == static_cast<std::size_t>(kCount));
    if (shuffled.size() != static_cast<std::size_t>(kCount)) {
        mbcoreClientDestroy(client);
        return;
    }
    // Состав тот же, без дубликатов.
    CHECK(std::set<std::string>(shuffled.begin(), shuffled.end()).size() ==
          static_cast<std::size_t>(kCount));

    // Фиксация порядка: shuffle off + tracks = перемешанный список.
    char* off = mbcoreQueueSetShuffle(client, 0, &err);
    CHECK(off != nullptr);
    if (off) mbFree(off);
    std::string shuffled_json = "[";
    for (std::size_t i = 0; i < shuffled.size(); ++i) {
        if (i > 0) shuffled_json += ",";
        shuffled_json += shuffled[i];
    }
    shuffled_json += "]";
    char* reset = mbcoreQueueSetTracks(client, shuffled_json.c_str(), &err);
    CHECK(reset != nullptr);
    if (reset) mbFree(reset);

    // current и next совпадают с запущенным (стартовым) треком.
    char* start = mbcoreQueueNext(client, &err);
    CHECK(start != nullptr && std::string(start) == shuffled[0]);
    if (start) mbFree(start);
    char* current = mbcoreQueueCurrent(client, &err);
    CHECK(current != nullptr && std::string(current) == shuffled[0]);
    if (current) mbFree(current);
    char* next = mbcoreQueueNext(client, &err);
    CHECK(next != nullptr && std::string(next) == shuffled[1]);
    if (next) mbFree(next);

    mbcoreClientDestroy(client);
}

void testLibrary() {
    MBCore::FakeHttpClient fake({
        {"http://x/api/v1/library/albums?sort=artist",
         jsonResponse(R"({"items":[{"id":1,"title":"A","artist":"B","year":2000,"genre":"","track_count":1,"cover_url":null}]})")},
    });
    MBCore::ApiClient api(fake, "http://x", "");
    MBCore::Library library(api);
    auto refreshed = library.refreshAlbums("artist");
    CHECK(refreshed.has_value());
    CHECK(library.albums().size() == 1);
    CHECK(!library.isFavorite(5));
    library.toggleFavorite(5);
    CHECK(library.isFavorite(5));
    library.toggleFavorite(5);
    CHECK(!library.isFavorite(5));
}

}  // namespace

int main() {
    testQueueBasic();
    testQueueRepeatAll();
    testQueueRepeatOne();
    testQueueShuffleDeterministic();
    testQueueShuffleCompositionNoDuplicates();
    testQueueRemove();
    testApiAlbums();
    testApiAlbumDetail();
    testApiSearchEncoding();
    testApiErrorStatus();
    testApiTransportError();
    testCapiQueueSetShuffle();
    testCapiQueueShufflePlayChain();
    testLibrary();

    if (g_failures == 0) {
        std::cout << "mbcore-tests: all checks passed\n";
        return 0;
    }
    std::cerr << "mbcore-tests: " << g_failures << " check(s) failed\n";
    return 1;
}
