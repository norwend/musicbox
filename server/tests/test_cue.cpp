// mb-cue-tests: офлайн-разбор cue-листов (один и несколько файлов, битый ввод).
import std;
import mb.cue;

int main() {
    int failures = 0;
    const auto check = [&](bool ok, const char* what) {
        if (!ok) {
            std::cerr << "FAIL: " << what << '\n';
            ++failures;
        }
    };

    const std::string single = R"cue(PERFORMER "Cue Artist"
TITLE "Cue Album"
FILE "demo.flac" WAVE
  TRACK 01 AUDIO
    TITLE "Part One"
    PERFORMER "Cue Artist"
    INDEX 01 00:00:00
  TRACK 02 AUDIO
    TITLE "Part Two"
    INDEX 01 00:10:00
  TRACK 03 AUDIO
    TITLE "Part Three"
    INDEX 01 00:20:00
)cue";
    const auto sheet = Mb::parseCue(single);
    check(sheet.has_value(), "single-file cue parsed");
    if (sheet) {
        check(sheet->album_title == "Cue Album", "album title");
        check(sheet->album_performer == "Cue Artist", "album performer");
        check(sheet->tracks.size() == 3, "three tracks");
        check(sheet->tracks[0].start == 0.0 && sheet->tracks[1].start == 10.0 &&
                  sheet->tracks[2].start == 20.0,
              "track starts");
        check(sheet->tracks[0].duration == 10.0 && sheet->tracks[1].duration == 10.0,
              "track durations");
        check(sheet->tracks[2].duration < 0.0, "last track until EOF");
        check(sheet->tracks[0].file == "demo.flac", "file inherited");
    }

    const std::string multi = R"cue(FILE "disc1.flac" WAVE
  TRACK 01 AUDIO
    TITLE "One"
    INDEX 01 00:00:00
FILE "disc2.flac" WAVE
  TRACK 02 AUDIO
    TITLE "Two"
    INDEX 01 00:00:00
)cue";
    const auto multi_sheet = Mb::parseCue(multi);
    check(multi_sheet.has_value(), "multi-file cue parsed");
    if (multi_sheet) {
        check(multi_sheet->tracks.size() == 2, "two tracks");
        check(multi_sheet->tracks[0].file == "disc1.flac" &&
                  multi_sheet->tracks[1].file == "disc2.flac",
              "per-track files");
    }

    check(!Mb::parseCue("no tracks here").has_value(), "bad input rejected");

    if (failures == 0) {
        std::cout << "mb-cue-tests: OK\n";
        return 0;
    }
    std::cerr << "mb-cue-tests: " << failures << " failure(s)\n";
    return 1;
}
