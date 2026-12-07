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

// API-3 (B): Queue::upcoming() — треки после current в порядке order_; без current —
// все треки в порядке order_; состояние не мутирует.
void testQueueUpcoming() {
    std::vector<MBCore::Track> tracks;
    for (int i = 1; i <= 6; ++i) tracks.push_back(makeTrack(i, "T" + std::to_string(i)));

    MBCore::Queue q;
    q.setTracks(tracks);
    q.setShuffle(true, 20261205);

    // Без current — все треки в порядке воспроизведения; current не появился.
    const auto all = q.upcoming();
    CHECK(all.size() == tracks.size());
    CHECK(q.currentIndex() == std::nullopt);
    CHECK(!q.current().has_value());

    // Порядок upcoming совпадает с последовательностью next().
    std::vector<std::int64_t> by_next;
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        auto track = q.next();
        CHECK(track.has_value());
        if (!track) break;
        by_next.push_back(track->id);
    }
    CHECK(by_next.size() == tracks.size());
    CHECK(all.size() == by_next.size());
    for (std::size_t i = 0; i < all.size() && i < by_next.size(); ++i) {
        CHECK(all[i].id == by_next[i]);
    }

    // С current — только треки после него; upcoming не мутирует current.
    q.setTracks(tracks);
    q.setShuffle(true, 20261205);  // тот же seed → тот же order_
    CHECK(q.next().has_value());
    CHECK(q.next().has_value());
    const auto rest = q.upcoming();
    CHECK(rest.size() == tracks.size() - 2);
    CHECK(q.currentIndex().has_value());
    if (q.current()) CHECK(q.current()->id == by_next[1]);
    CHECK(!rest.empty() && rest[0].id == by_next[2]);

    // Без shuffle — порядок tracks_, после current.
    q.setShuffle(false, 20261205);
    CHECK(q.select(3));
    const auto tail = q.upcoming();
    CHECK(tail.size() == tracks.size() - 4);
    CHECK(!tail.empty() && tail[0].id == tracks[4].id);
    CHECK(q.currentIndex() == 3);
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

// API-2: вставка «играть далее» после текущего (Queue::insert(currentIndex()+1)),
// пустая очередь — старт с одного трека.
void testQueueInsertNext() {
    // Пустая очередь: эквивалент setTracks({track}) из C-API.
    MBCore::Queue empty;
    empty.insert(0, makeTrack(1, "A"));
    CHECK(empty.tracks().size() == 1);
    CHECK(empty.tracks()[0].id == 1);

    // После текущего: A(current) → X → B → C, current не сдвигается.
    MBCore::Queue q;
    q.setTracks({makeTrack(1, "A"), makeTrack(2, "B"), makeTrack(3, "C")});
    CHECK(q.next().has_value());  // current = A
    const auto current = q.currentIndex();
    CHECK(current.has_value());
    if (current) {
        q.insert(*current + 1, makeTrack(9, "X"));
        CHECK(q.tracks().size() == 4);
        CHECK(q.tracks()[1].id == 9);
        CHECK(q.currentIndex() == current);
        auto next = q.next();
        CHECK(next && next->id == 9);  // «играть далее» — следующий X
    }

    // Текущий — последний: вставка уходит в конец.
    MBCore::Queue tail;
    tail.setTracks({makeTrack(1, "A"), makeTrack(2, "B")});
    CHECK(tail.next().has_value());
    CHECK(tail.next().has_value());  // current = B
    const auto last = tail.currentIndex();
    CHECK(last.has_value());
    if (last) {
        tail.insert(*last + 1, makeTrack(3, "C"));
        CHECK(tail.tracks().size() == 3);
        CHECK(tail.tracks()[2].id == 3);
    }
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

// API-1: ApiClient::playlist(id) — детали плейлиста, треки в поле items.
void testApiPlaylistDetail() {
    MBCore::FakeHttpClient fake({
        {"http://x/api/v1/playlists/1",
         jsonResponse(R"({"id":1,"name":"Favourites","description":"best of",
            "visibility":"private","track_count":2,"cover_url":null,"shared":false,
            "items":[
              {"id":1,"album_id":1,"title":"Alpha","artist":"Test Artist","album":"Test Album",
               "track_no":1,"duration":100,"format":"flac","playable_formats":["original"],"cover_url":null},
              {"id":2,"album_id":1,"title":"Beta","artist":"Test Artist","album":"Test Album",
               "track_no":2,"duration":200,"format":"mp3","playable_formats":["original"],"cover_url":null}
            ]})")},
        {"http://x/api/v1/playlists/2", jsonResponse("not found", 404)},
    });
    MBCore::ApiClient api(fake, "http://x", "tok");

    auto detail = api.playlist(1);
    CHECK(detail.has_value());
    if (detail) {
        CHECK(detail->playlist.id == "1");
        CHECK(detail->playlist.name == "Favourites");
        CHECK(detail->playlist.description == "best of");
        CHECK(detail->playlist.visibility == "private");
        CHECK(detail->playlist.track_count == 2);
        CHECK(detail->tracks.size() == 2);
        if (detail->tracks.size() == 2) {
            CHECK(detail->tracks[0].title == "Alpha");
            CHECK(detail->tracks[1].title == "Beta");
        }
    }
    CHECK(fake.requests == 1);
    CHECK(fake.last.method == "GET");
    CHECK(fake.last.url == "http://x/api/v1/playlists/1");
    CHECK(fake.last.headers.contains("Authorization"));

    auto missing = api.playlist(2);
    CHECK(!missing.has_value());
    if (!missing) CHECK(missing.error().status == 404);
}

// API-4: ApiClient::playlistCreate — POST /playlists с name/description → Playlist.
void testApiPlaylistCreate() {
    MBCore::FakeHttpClient fake({});
    MBCore::HttpResponse created;
    created.status = 201;
    created.body =
        R"({"id":5,"name":"New","description":"desc","visibility":"private","track_count":0,
            "cover_url":null,"shared":false})";
    fake.methodResponse("POST", "http://x/api/v1/playlists", created);

    MBCore::ApiClient api(fake, "http://x", "tok");
    auto playlist = api.playlistCreate("New", "desc");
    CHECK(playlist.has_value());
    if (playlist) {
        CHECK(playlist->id == "5");
        CHECK(playlist->name == "New");
        CHECK(playlist->description == "desc");
        CHECK(playlist->visibility == "private");
        CHECK(playlist->track_count == 0);
    }
    CHECK(fake.requests == 1);
    CHECK(fake.last.method == "POST");
    CHECK(fake.last.url == "http://x/api/v1/playlists");
    CHECK(fake.last.body.find("\"name\":\"New\"") != std::string::npos);
    CHECK(fake.last.body.find("\"description\":\"desc\"") != std::string::npos);
    CHECK(fake.last.headers.contains("Content-Type"));
    CHECK(fake.last.headers.contains("Authorization"));
}

// API-5: playlistAddTrack/playlistRemoveTrack — POST/DELETE /playlists/{id}/items
// с телом {"track_ids":["…"]} (серверный DELETE-контракт — с телом, как POST).
void testApiPlaylistAddRemoveTrack() {
    MBCore::FakeHttpClient fake({});
    fake.methodResponse("POST", "http://x/api/v1/playlists/7/items", jsonResponse("", 204));
    fake.methodResponse("DELETE", "http://x/api/v1/playlists/7/items", jsonResponse("", 204));
    fake.methodResponse("POST", "http://x/api/v1/playlists/8/items", jsonResponse("nope", 404));

    MBCore::ApiClient api(fake, "http://x", "tok");

    auto added = api.playlistAddTrack(7, 5);
    CHECK(added.has_value());
    CHECK(fake.requests == 1);
    CHECK(fake.last.method == "POST");
    CHECK(fake.last.url == "http://x/api/v1/playlists/7/items");
    CHECK(fake.last.body == R"({"track_ids":["5"]})");
    CHECK(fake.last.headers.contains("Content-Type"));
    CHECK(fake.last.headers.contains("Authorization"));

    auto removed = api.playlistRemoveTrack(7, 5);
    CHECK(removed.has_value());
    CHECK(fake.requests == 2);
    CHECK(fake.last.method == "DELETE");
    CHECK(fake.last.url == "http://x/api/v1/playlists/7/items");
    CHECK(fake.last.body == R"({"track_ids":["5"]})");

    // 404 → ApiError со статусом.
    auto missing = api.playlistAddTrack(8, 5);
    CHECK(!missing.has_value());
    if (!missing) CHECK(missing.error().status == 404);
    CHECK(fake.requests == 3);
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

// BUG-5 C1: getBytes отдаёт тело только при 2xx; иначе — ApiError{body|http <status>, status}.
void testApiGetBytesHttpStatus() {
    MBCore::FakeHttpClient fake({
        {"http://x/api/v1/artwork/5", jsonResponse(R"({"error":"not found"})", 404)},
        {"http://x/api/v1/artwork/6", jsonResponse(std::string("\xff\xd8\xffjpeg", 8), 200)},
        {"http://x/api/v1/artwork/7", jsonResponse("", 500)},
    });
    MBCore::ApiClient api(fake, "http://x", "tok");

    auto missing = api.getBytes("/api/v1/artwork/5");
    CHECK(!missing.has_value());
    if (!missing) {
        CHECK(missing.error().status == 404);
        CHECK(missing.error().message == R"({"error":"not found"})");
    }

    auto ok = api.getBytes("/api/v1/artwork/6");
    CHECK(ok.has_value());
    if (ok) CHECK(ok->size() == 8);

    // Пустое тело ошибки → синтетический текст "http <status>".
    auto empty = api.getBytes("/api/v1/artwork/7");
    CHECK(!empty.has_value());
    if (!empty) {
        CHECK(empty.error().status == 500);
        CHECK(empty.error().message == "http 500");
    }

    // lyrics/packs/quotas ходят тем же getBytes: 2xx по-прежнему отдаёт тело.
    MBCore::FakeHttpClient bytes({
        {"http://x/api/v1/tracks/7/lyrics", jsonResponse(R"({"plain":"hello"})", 200)},
        {"http://x/api/v1/packs", jsonResponse(R"({"items":[]})", 200)},
        {"http://x/api/v1/federation/quotas", jsonResponse(R"({"items":[]})", 200)},
    });
    MBCore::ApiClient api2(bytes, "http://x", "");
    CHECK(api2.getBytes("/api/v1/tracks/7/lyrics").has_value());
    CHECK(api2.getBytes("/api/v1/packs").has_value());
    CHECK(api2.getBytes("/api/v1/federation/quotas").has_value());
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

// API-3 (B): mbcoreQueueUpcoming → {"items":[Track…]}, NULL+out_err; current не меняет.
void testCapiQueueUpcoming() {
    MbcoreClient* client = mbcoreClientCreate("http://127.0.0.1:1/", "");
    CHECK(client != nullptr);
    if (!client) return;
    char* err = nullptr;

    char* set = mbcoreQueueSetTracks(
        client, R"([{"id":1},{"id":2},{"id":3},{"id":4}])", &err);
    CHECK(set != nullptr);
    if (set) mbFree(set);

    // Без current — все треки в порядке order_ (shuffle off → исходный порядок).
    char* all = mbcoreQueueUpcoming(client, &err);
    CHECK(all != nullptr);
    CHECK(err == nullptr);
    if (all) {
        const std::string json(all);
        CHECK(json.find("\"items\"") != std::string::npos);
        CHECK(json.find("\"id\":1") != std::string::npos);
        CHECK(json.find("\"id\":4") != std::string::npos);
        mbFree(all);
    }
    char* current = mbcoreQueueCurrent(client, &err);
    CHECK(current != nullptr && std::string(current) == "null");
    if (current) mbFree(current);

    // После queueNext upcoming — остаток после current, current не меняется.
    char* first = mbcoreQueueNext(client, &err);
    CHECK(first != nullptr && std::string(first) != "null");
    const std::string first_json = first ? std::string(first) : "";
    if (first) mbFree(first);

    char* rest = mbcoreQueueUpcoming(client, &err);
    CHECK(rest != nullptr);
    const std::string rest_json = rest ? std::string(rest) : "";
    if (rest) mbFree(rest);

    char* current_after = mbcoreQueueCurrent(client, &err);
    CHECK(current_after != nullptr && std::string(current_after) == first_json);
    if (current_after) mbFree(current_after);

    CHECK(rest_json.find(first_json) == std::string::npos);  // текущего нет в upcoming
    std::size_t items = 0;
    for (std::size_t pos = rest_json.find("\"id\":"); pos != std::string::npos;
         pos = rest_json.find("\"id\":", pos + 1)) {
        ++items;
    }
    CHECK(items == 3);
    char* second = mbcoreQueueNext(client, &err);
    CHECK(second != nullptr);
    if (second) {
        CHECK(rest_json.find(std::string(second)) != std::string::npos);  // upcoming[0]
        mbFree(second);
    }

    // Ошибка: NULL client → NULL + out_err.
    err = nullptr;
    CHECK(mbcoreQueueUpcoming(nullptr, &err) == nullptr);
    CHECK(err != nullptr);
    if (err) mbFree(err);

    mbcoreClientDestroy(client);
}

// API-2: mbcoreQueueInsertNext — локальная очередь (без сети): {"count":N},
// вставка после текущего, пустая очередь → старт с одного трека, NULL+out_err.
void testCapiQueueInsertNext() {
    MbcoreClient* client = mbcoreClientCreate("http://127.0.0.1:1/", "");
    CHECK(client != nullptr);
    if (!client) return;
    char* err = nullptr;

    // Пустая очередь: setTracks({track}) → count 1, current ещё не задан.
    char* first = mbcoreQueueInsertNext(client, R"({"id":8,"title":"Next"})", &err);
    CHECK(first != nullptr);
    CHECK(err == nullptr);
    if (first) {
        CHECK(std::string(first) == R"({"count":1})");
        mbFree(first);
    }
    char* current = mbcoreQueueCurrent(client, &err);
    CHECK(current != nullptr && std::string(current) == "null");
    if (current) mbFree(current);

    // Очередь с current: вставка после текущего.
    char* set = mbcoreQueueSetTracks(client, R"([{"id":1},{"id":2},{"id":3}])", &err);
    CHECK(set != nullptr);
    if (set) mbFree(set);
    char* cur = mbcoreQueueNext(client, &err);  // current = id 1
    CHECK(cur != nullptr && std::string(cur).find("\"id\":1") != std::string::npos);
    if (cur) mbFree(cur);

    char* inserted = mbcoreQueueInsertNext(client, R"({"id":9,"title":"X"})", &err);
    CHECK(inserted != nullptr);
    CHECK(err == nullptr);
    if (inserted) {
        CHECK(std::string(inserted) == R"({"count":4})");
        mbFree(inserted);
    }
    char* next = mbcoreQueueNext(client, &err);  // следующий — вставленный id 9
    CHECK(next != nullptr && std::string(next).find("\"id\":9") != std::string::npos);
    if (next) mbFree(next);

    // Ошибки: невалидный JSON / не объект / NULL-аргументы → NULL+out_err.
    err = nullptr;
    CHECK(mbcoreQueueInsertNext(client, "{bad json", &err) == nullptr);
    CHECK(err != nullptr);
    if (err) { mbFree(err); err = nullptr; }
    CHECK(mbcoreQueueInsertNext(client, "[]", &err) == nullptr);
    CHECK(err != nullptr);
    if (err) { mbFree(err); err = nullptr; }
    CHECK(mbcoreQueueInsertNext(client, nullptr, &err) == nullptr);
    CHECK(err != nullptr);
    if (err) { mbFree(err); err = nullptr; }
    CHECK(mbcoreQueueInsertNext(nullptr, R"({"id":1})", &err) == nullptr);
    CHECK(err != nullptr);
    if (err) mbFree(err);

    mbcoreClientDestroy(client);
}

// API-3 (B): цепочка playShuffle на C-API — setTracks → setShuffle(1) → queueNext
// (first) → queueUpcoming (остаток порядка); current/next совпадают, upcoming не
// мутирует current и его первый элемент == следующий next().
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

    // first = queueNext(): чистая обёртка setShuffle current не ставит.
    char* first = mbcoreQueueNext(client, &err);
    CHECK(first != nullptr && std::string(first) != "null");
    const std::string first_json = first ? std::string(first) : "";
    if (first) mbFree(first);

    // upcoming = остаток перемешанного порядка; current после него не изменился.
    char* upcoming = mbcoreQueueUpcoming(client, &err);
    CHECK(upcoming != nullptr && err == nullptr);
    const std::string upcoming_json = upcoming ? std::string(upcoming) : "";
    if (upcoming) mbFree(upcoming);
    char* current = mbcoreQueueCurrent(client, &err);
    CHECK(current != nullptr && std::string(current) == first_json);
    if (current) mbFree(current);

    std::size_t items = 0;
    for (std::size_t pos = upcoming_json.find("\"id\":"); pos != std::string::npos;
         pos = upcoming_json.find("\"id\":", pos + 1)) {
        ++items;
    }
    CHECK(items == static_cast<std::size_t>(kCount) - 1);
    CHECK(upcoming_json.find(first_json) == std::string::npos);

    // Следующий next() == upcoming[0] → current/next/upNext согласованы.
    char* second = mbcoreQueueNext(client, &err);
    CHECK(second != nullptr);
    if (second) {
        CHECK(upcoming_json.find(std::string(second)) != std::string::npos);
        mbFree(second);
    }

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
    testQueueUpcoming();
    testQueueRemove();
    testQueueInsertNext();
    testApiAlbums();
    testApiAlbumDetail();
    testApiPlaylistDetail();
    testApiPlaylistCreate();
    testApiPlaylistAddRemoveTrack();
    testApiSearchEncoding();
    testApiErrorStatus();
    testApiTransportError();
    testApiGetBytesHttpStatus();
    testCapiQueueSetShuffle();
    testCapiQueueUpcoming();
    testCapiQueueInsertNext();
    testCapiQueueShufflePlayChain();
    testLibrary();

    if (g_failures == 0) {
        std::cout << "mbcore-tests: all checks passed\n";
        return 0;
    }
    std::cerr << "mbcore-tests: " << g_failures << " check(s) failed\n";
    return 1;
}
