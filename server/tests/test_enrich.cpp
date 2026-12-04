// mb-enrich-tests: офлайн-проверка разбора ответа MusicBrainz (без сети).
import std;
import mb.enrich;

int main() {
    constexpr std::string_view json = R"({"recordings":[
        {"id":"stub-mbid-1","title":"Alpha","score":100,
         "artist-credit":[{"name":"Test Artist"}],
         "releases":[{"id":"rel-mbid-1","title":"Test Album","date":"2020-05-01"}]},
        {"id":"stub-mbid-2","title":"Beta","score":80,
         "artist-credit":[{"name":"Other"}],
         "releases":[]}
    ]})";

    int failures = 0;
    const auto check = [&](bool ok, const char* what) {
        if (!ok) {
            std::cerr << "FAIL: " << what << '\n';
            ++failures;
        }
    };

    const auto candidates = Mb::parseMusicBrainzCandidates(std::string(json), 5);
    check(candidates.find("stub-mbid-1") != std::string::npos, "first candidate id");
    check(candidates.find("Test Artist") != std::string::npos, "artist");
    check(candidates.find("Test Album") != std::string::npos, "album");
    check(candidates.find("\"year\":\"2020\"") != std::string::npos, "year");
    check(candidates.find("stub-mbid-2") != std::string::npos, "second candidate");
    check(candidates.find("rel-mbid-1") != std::string::npos, "release mbid");

    const auto empty = Mb::parseMusicBrainzCandidates(R"({"recordings":[]})", 5);
    check(empty == "[]", "empty result");

    if (failures == 0) {
        std::cout << "mb-enrich-tests: OK\n";
        return 0;
    }
    std::cerr << "mb-enrich-tests: " << failures << " failure(s)\n";
    return 1;
}
