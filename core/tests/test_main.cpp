// mbcore: юнит-тесты (без внешних зависимостей, запускаются ctest).

#include "fake_http.hpp"
#include "mbcore/api.hpp"
#include "mbcore/library.hpp"
#include "mbcore/queue.hpp"

#include <iostream>
#include <string>

namespace {

int g_failures = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK " #cond " failed\n"; \
            ++g_failures;                                                 \
        }                                                                 \
    } while (false)

mbcore::Track make_track(std::int64_t id, std::string title) {
    mbcore::Track t;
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

mbcore::HttpResponse json_response(std::string body, int status = 200) {
    mbcore::HttpResponse r;
    r.status = status;
    r.body = std::move(body);
    return r;
}

void test_queue_basic() {
    mbcore::Queue q;
    q.set_tracks({make_track(1, "A"), make_track(2, "B"), make_track(3, "C")});

    auto first = q.next();
    CHECK(first && first->id == 1);
    CHECK(q.current_index() == 0);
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

void test_queue_repeat_all() {
    mbcore::Queue q;
    q.set_tracks({make_track(1, "A"), make_track(2, "B")});
    q.set_repeat(mbcore::RepeatMode::all);
    CHECK(q.next() && q.next());
    CHECK(q.current_index() == 1);
    auto wrapped = q.next();
    CHECK(wrapped && wrapped->id == 1);
}

void test_queue_repeat_one() {
    mbcore::Queue q;
    q.set_tracks({make_track(1, "A"), make_track(2, "B")});
    CHECK(q.select(0));
    q.set_repeat(mbcore::RepeatMode::one);
    auto same = q.advance_after_finish();
    CHECK(same && same->id == 1);
    CHECK(q.current_index() == 0);
}

void test_queue_shuffle_deterministic() {
    std::vector<mbcore::Track> tracks;
    for (int i = 1; i <= 20; ++i) tracks.push_back(make_track(i, "T" + std::to_string(i)));

    auto collect = [&] {
        mbcore::Queue q;
        q.set_shuffle(true, 12345);
        q.set_tracks(tracks);
        std::vector<std::int64_t> order;
        q.set_repeat(mbcore::RepeatMode::all);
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

void test_queue_remove() {
    mbcore::Queue q;
    q.set_tracks({make_track(1, "A"), make_track(2, "B"), make_track(3, "C")});
    CHECK(q.select(1));
    q.remove(0);
    CHECK(q.current_index() == 0);
    CHECK(q.current() && q.current()->id == 2);
    CHECK(q.tracks().size() == 2);
}

void test_api_albums() {
    mbcore::FakeHttpClient fake({
        {"http://x/api/v1/library/albums?sort=year",
         json_response(R"({"items":[
            {"id":1,"title":"Test Album","artist":"Test Artist","year":2020,"genre":"rock","track_count":2,"cover_url":null},
            {"id":2,"title":"Loose","artist":"Other","year":2021,"genre":"","track_count":1,"cover_url":"https://example.invalid/c.jpg"}
         ]})")},
    });
    mbcore::ApiClient api(fake, "http://x/", "tok");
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

void test_api_album_detail() {
    mbcore::FakeHttpClient fake({
        {"http://x/api/v1/library/albums/7",
         json_response(R"({"id":7,"title":"Alb","artist":"Art","year":1999,"genre":"","track_count":1,
            "cover_url":null,
            "tracks":[{"id":70,"album_id":7,"title":"Tr","artist":"Art","album":"Alb","track_no":1,
                       "duration":123,"format":"flac","playable_formats":["original"],"cover_url":null}]})")},
    });
    mbcore::ApiClient api(fake, "http://x", "");
    auto detail = api.album(7);
    CHECK(detail.has_value());
    if (detail) {
        CHECK(detail->album.id == 7);
        CHECK(detail->tracks.size() == 1);
        CHECK(detail->tracks[0].id == 70);
        CHECK(detail->tracks[0].duration == 123);
    }
}

void test_api_search_encoding() {
    mbcore::FakeHttpClient fake({
        {"http://x/api/v1/search?q=a%20b%26c",
         json_response(R"({"items":[{"id":1,"album_id":1,"title":"a b","artist":"A","album":"Al","track_no":1,"duration":1,"format":"flac","playable_formats":["original"]}]})")},
    });
    mbcore::ApiClient api(fake, "http://x", "");
    auto tracks = api.search("a b&c");
    CHECK(tracks.has_value());
    if (tracks) CHECK(tracks->size() == 1);
}

void test_api_error_status() {
    mbcore::FakeHttpClient fake({
        {"http://x/api/v1/library/albums?sort=year", json_response("unauthorized", 401)},
    });
    mbcore::ApiClient api(fake, "http://x", "");
    auto albums = api.albums();
    CHECK(!albums.has_value());
    if (!albums) CHECK(albums.error().status == 401);
}

void test_api_transport_error() {
    mbcore::FakeHttpClient fake({});
    mbcore::ApiClient api(fake, "http://x", "");
    auto albums = api.albums();
    CHECK(!albums.has_value());
    if (!albums) CHECK(albums.error().status == 0);
}

void test_library() {
    mbcore::FakeHttpClient fake({
        {"http://x/api/v1/library/albums?sort=artist",
         json_response(R"({"items":[{"id":1,"title":"A","artist":"B","year":2000,"genre":"","track_count":1,"cover_url":null}]})")},
    });
    mbcore::ApiClient api(fake, "http://x", "");
    mbcore::Library library(api);
    auto refreshed = library.refresh_albums("artist");
    CHECK(refreshed.has_value());
    CHECK(library.albums().size() == 1);
    CHECK(!library.is_favorite(5));
    library.toggle_favorite(5);
    CHECK(library.is_favorite(5));
    library.toggle_favorite(5);
    CHECK(!library.is_favorite(5));
}

}  // namespace

int main() {
    test_queue_basic();
    test_queue_repeat_all();
    test_queue_repeat_one();
    test_queue_shuffle_deterministic();
    test_queue_remove();
    test_api_albums();
    test_api_album_detail();
    test_api_search_encoding();
    test_api_error_status();
    test_api_transport_error();
    test_library();

    if (g_failures == 0) {
        std::cout << "mbcore-tests: all checks passed\n";
        return 0;
    }
    std::cerr << "mbcore-tests: " << g_failures << " check(s) failed\n";
    return 1;
}
