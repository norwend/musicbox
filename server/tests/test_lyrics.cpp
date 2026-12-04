// mb-lyrics-tests: офлайн-проверка разбора ответа LRCLIB (без сети).
import std;
import mb.lyrics;

int main() {
    int failures = 0;
    const auto check = [&](bool ok, const char* what) {
        if (!ok) {
            std::cerr << "FAIL: " << what << '\n';
            ++failures;
        }
    };

    const std::string json = R"([{
        "id": 1, "trackName": "Alpha", "artistName": "Test Artist",
        "plainLyrics": "first line\nsecond line",
        "syncedLyrics": "[00:01.00]first line\n[00:05.00]second line"
    }])";
    const auto lyrics = Mb::parseLrclib(json);
    check(lyrics.has_value(), "lyrics parsed");
    if (lyrics) {
        check(lyrics->source == "lrclib", "source");
        check(lyrics->synced.find("[00:01.00]") != std::string::npos, "synced lrc");
        check(lyrics->plain.find("second line") != std::string::npos, "plain text");
    }

    check(!Mb::parseLrclib("[]").has_value(), "empty result");
    check(!Mb::parseLrclib(R"([{"id":2,"plainLyrics":null,"syncedLyrics":null}])").has_value(),
          "no text");

    if (failures == 0) {
        std::cout << "mb-lyrics-tests: OK\n";
        return 0;
    }
    std::cerr << "mb-lyrics-tests: " << failures << " failure(s)\n";
    return 1;
}
