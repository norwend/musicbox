// mb-cue-tests: офлайн-разбор cue-листов (один и несколько файлов, битый ввод)
// и встроенного FLAC CUESHEET (metadata block type 5, сэмплы → секунды).
import std;
import mb.cue;

namespace {

using Bytes = std::vector<std::uint8_t>;

void pushBe(Bytes& out, std::uint64_t value, std::size_t bytes) {
    for (std::size_t i = bytes; i > 0; --i) {
        out.push_back(static_cast<std::uint8_t>((value >> ((i - 1) * 8)) & 0xffu));
    }
}

void pushZeros(Bytes& out, std::size_t count) {
    out.insert(out.end(), count, static_cast<std::uint8_t>(0));
}

// Один трек CUESHEET: offset 8, number 1, ISRC 12, type/pre-emph 1, reserved 13,
// число index points 1; сами точки — offset 8, number 1, reserved 3.
void pushTrack(Bytes& out, std::uint64_t offset, std::uint8_t number,
               std::initializer_list<std::uint64_t> index_points = {}) {
    pushBe(out, offset, 8);
    out.push_back(number);
    out.insert(out.end(), 12, static_cast<std::uint8_t>('0'));  // ISRC
    out.push_back(0);                                           // type/pre-emphasis/reserved
    pushZeros(out, 13);
    out.push_back(static_cast<std::uint8_t>(index_points.size()));
    for (const std::uint64_t point : index_points) {
        pushBe(out, point, 8);
        out.push_back(1);  // index point 01
        pushZeros(out, 3);
    }
}

// Минимальный валидный CUESHEET: leadIn 88200 сэмплов (2 с при 44100 Гц),
// трек 1 — 2 с, трек 2 — 5 с, lead-out — 10 с (номера 1, 2, 170).
Bytes makeCuesheet() {
    Bytes block;
    pushZeros(block, 128);    // media catalog number
    pushBe(block, 88200, 8);  // lead-in, сэмплы
    block.push_back(0);       // флаг CD (1 бит) + reserved (7 бит)
    pushZeros(block, 258);    // reserved
    block.push_back(3);       // число треков: два музыкальных + lead-out
    pushTrack(block, 0, 1, {0});
    pushTrack(block, 132300, 2, {0});
    pushTrack(block, 352800, 170);  // lead-out: 10 с, без index points
    return block;
}

// Копия блока с заменой байта (для проверки битых вариантов).
Bytes withByte(Bytes block, std::size_t pos, std::uint8_t value) {
    block[pos] = value;
    return block;
}

}  // namespace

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

    // --- встроенный FLAC CUESHEET ---
    const Bytes embedded = makeCuesheet();
    const auto flac_sheet =
        Mb::parseFlacCuesheet(embedded.data(), embedded.size(), 44100, "embedded.flac");
    check(flac_sheet.has_value(), "embedded cuesheet parsed");
    if (flac_sheet) {
        check(flac_sheet->tracks.size() == 2, "embedded: lead-out skipped, two tracks");
        if (flac_sheet->tracks.size() == 2) {
            check(flac_sheet->tracks[0].number == 1 && flac_sheet->tracks[1].number == 2,
                  "embedded: track numbers");
            check(flac_sheet->tracks[0].start == 0.0, "embedded: offsets stream-relative (track 1 at 0s)");
            check(flac_sheet->tracks[1].start == 3.0, "embedded: track 2 start 3s");
            check(flac_sheet->tracks[0].duration == 3.0, "embedded: track 1 duration 3s");
            check(flac_sheet->tracks[1].duration < 0.0, "embedded: last track until EOF");
            check(flac_sheet->tracks[0].file == "embedded.flac", "embedded: file name set");
            check(flac_sheet->tracks[0].title.empty() && flac_sheet->tracks[0].performer.empty(),
                  "embedded: no title/performer in CUESHEET");
        }
    }

    // Битая/короткая/пустая память → nullopt.
    check(!Mb::parseFlacCuesheet(nullptr, 0, 44100, "x.flac").has_value(),
          "embedded: null buffer rejected");
    check(!Mb::parseFlacCuesheet(embedded.data(), embedded.size() - 1, 44100, "x.flac")
               .has_value(),
          "embedded: truncated buffer rejected");
    check(!Mb::parseFlacCuesheet(embedded.data(), 64, 44100, "x.flac").has_value(),
          "embedded: too short buffer rejected");
    check(!Mb::parseFlacCuesheet(embedded.data(), embedded.size(), 0, "x.flac").has_value(),
          "embedded: zero sample rate rejected");

    // Число треков 0; число index points, не помещающееся в блок; обрезанный трек.
    const Bytes no_tracks = withByte(embedded, 395, 0);
    check(!Mb::parseFlacCuesheet(no_tracks.data(), no_tracks.size(), 44100, "x.flac").has_value(),
          "embedded: zero track count rejected");
    const Bytes bad_index_count = withByte(embedded, 395 + 1 + 36 - 1, 255);
    check(!Mb::parseFlacCuesheet(bad_index_count.data(), bad_index_count.size(), 44100, "x.flac")
               .has_value(),
          "embedded: index points beyond block rejected");
    const Bytes only_header(embedded.begin(), embedded.begin() + 395);
    check(!Mb::parseFlacCuesheet(only_header.data(), only_header.size(), 44100, "x.flac")
               .has_value(),
          "embedded: header without tracks rejected");

    // --- чтение CUESHEET из FLAC-файла (только metadata-блоки, без аудиокадров) ---
    Bytes flac{'f', 'L', 'a', 'C'};
    flac.push_back(0x00);  // STREAMINFO, не последний блок
    pushBe(flac, 34, 3);
    Bytes streaminfo(34, 0);
    // sample_rate 44100 (20 бит) — старшие биты байтов 10..12 блока STREAMINFO.
    streaminfo[10] = 0x0A;
    streaminfo[11] = 0xC4;
    streaminfo[12] = 0x40;
    flac.insert(flac.end(), streaminfo.begin(), streaminfo.end());
    flac.push_back(0x85);  // CUESHEET (type 5), последний блок
    pushBe(flac, embedded.size(), 3);
    flac.insert(flac.end(), embedded.begin(), embedded.end());

    std::error_code tmp_ec;
    auto temp_dir = std::filesystem::temp_directory_path(tmp_ec);
    if (tmp_ec) temp_dir = std::filesystem::current_path();
    const auto flac_path =
        temp_dir / ("mb-cue-tests-" +
                    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                    ".flac");
    {
        std::ofstream out(flac_path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(flac.data()),
                  static_cast<std::streamsize>(flac.size()));
        check(static_cast<bool>(out), "embedded: test FLAC written");
    }
    const auto file_sheet = Mb::readEmbeddedCuesheet(flac_path);
    check(file_sheet.has_value(), "embedded: cuesheet read from FLAC file");
    if (file_sheet) {
        check(file_sheet->tracks.size() == 2, "embedded: file tracks");
        check(file_sheet->tracks[0].start == 0.0 && file_sheet->tracks[1].start == 3.0,
              "embedded: file track starts (stream-relative)");
        check(file_sheet->tracks[0].file == flac_path.filename().string(),
              "embedded: file name from flac");
    }
    std::filesystem::remove(flac_path, tmp_ec);

    // Несуществующий файл и не-FLAC → nullopt.
    check(!Mb::readEmbeddedCuesheet(temp_dir / "definitely-does-not-exist.flac").has_value(),
          "embedded: missing file rejected");
    if (!tmp_ec) {
        std::ofstream out(flac_path, std::ios::binary);
        out.write("not flac", 8);
        out.close();
        check(!Mb::readEmbeddedCuesheet(flac_path).has_value(), "embedded: non-FLAC rejected");
        std::filesystem::remove(flac_path, tmp_ec);
    }

    if (failures == 0) {
        std::cout << "mb-cue-tests: OK\n";
        return 0;
    }
    std::cerr << "mb-cue-tests: " << failures << " failure(s)\n";
    return 1;
}
