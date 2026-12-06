/* mb.cue_impl.cpp — разбор cue-листа в CueSheet.
 *
 * MOD-1-1 (спайк implementation partition, GCC 16.2): схема «интерфейс
 * `import :impl;` + partition `module mb.cue:impl;` с `import mb.cue;`»
 * нереализуема — циклическая зависимость CMI: CMake «Circular dependency
 * detected in the C++ module import graph. See modules named: "mb.cue",
 * "mb.cue:impl", "mb.library"»; GCC для обеих сторон — «imports must be built
 * before being imported». Размещение `import :impl;` в конце интерфейса
 * вдобавок нарушает contiguous-правило импортов (GCC «post-module-declaration
 * imports must be contiguous»). Поэтому остаётся implementation unit
 * `module mb.cue;`; измерения и разбор — в ADR-0012.
 */
module mb.cue;

import std;

namespace {

using Mb::CueSheet;
using Mb::CueTrack;

std::string trimmed(const std::string& line) {
    const auto first = line.find_first_not_of(" \t\r");
    if (first == std::string::npos) return {};
    const auto last = line.find_last_not_of(" \t\r");
    return line.substr(first, last - first + 1);
}

std::string quoted(const std::string& line, const std::string& keyword) {
    // KEYWORD "value" ...
    if (!line.starts_with(keyword)) return {};
    const auto quote = line.find('"');
    if (quote == std::string::npos) return {};
    const auto end = line.find('"', quote + 1);
    if (end == std::string::npos) return {};
    return line.substr(quote + 1, end - quote - 1);
}

// "mm:ss:ff" → секунды (75 кадров/сек); при ошибке — nullopt.
std::optional<double> timecode(const std::string& value) {
    int minutes = 0;
    int seconds = 0;
    int frames = 0;
    const int fields = std::sscanf(value.c_str(), "%d:%d:%d", &minutes, &seconds, &frames);
    if (fields < 2) return std::nullopt;
    if (fields == 2) return minutes * 60.0 + seconds;
    return minutes * 60.0 + seconds + frames / 75.0;
}

// Структура встроенного CUESHEET (FLAC metadata block type 5, RFC 9639 §8.7):
//   128 байт — media catalog number; 8 — lead-in (сэмплы);
//   1+258 — флаг CD + reserved; 1 — число треков;
//   трек: 8 offset, 1 number, 12 ISRC, 1 type/pre-emphasis/reserved,
//         13 reserved, 1 число index points;
//   index point: 8 offset, 1 number, 3 reserved.
// TITLE/PERFORMER в блоке отсутствуют — только ISRC и номера.
constexpr std::size_t FLAC_CUESHEET_FIXED = 128 + 8 + 1 + 258 + 1;  // 396
constexpr std::size_t FLAC_TRACK_FIXED = 8 + 1 + 12 + 1 + 13 + 1;    // 36
constexpr std::size_t FLAC_INDEX_POINT_FIXED = 8 + 1 + 3;             // 12
constexpr std::uint8_t FLAC_LEAD_OUT_TRACK = 170;                     // 0xAA

std::uint64_t readBigEndian(const std::uint8_t* data, std::size_t bytes) {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < bytes; ++i) value = (value << 8) | data[i];
    return value;
}

}  // namespace

std::optional<CueSheet> Mb::parseCue(const std::string& text) {
    CueSheet sheet;
    std::string current_file;
    std::optional<CueTrack> current;
    std::string warnings;

    std::istringstream input(text);
    std::string line;
    while (std::getline(input, line)) {
        const std::string t = trimmed(line);
        if (t.empty() || t[0] == '#') continue;

        if (const auto name = quoted(t, "FILE"); !name.empty()) {
            current_file = name;
            continue;
        }
        if (const auto album = quoted(t, "TITLE"); !album.empty() && !current) {
            sheet.album_title = album;
            continue;
        }
        if (const auto performer = quoted(t, "PERFORMER"); !performer.empty() && !current) {
            sheet.album_performer = performer;
            continue;
        }
        if (t.starts_with("TRACK ")) {
            if (current) sheet.tracks.push_back(*current);
            CueTrack track;
            track.number = std::atoi(t.c_str() + 6);
            track.file = current_file;
            current = track;
            continue;
        }
        if (!current) continue;

        if (const auto title = quoted(t, "TITLE"); !title.empty()) {
            current->title = title;
        } else if (const auto performer = quoted(t, "PERFORMER"); !performer.empty()) {
            current->performer = performer;
        } else if (t.starts_with("INDEX 01 ")) {
            const auto index = t.substr(9);
            if (const auto seconds = timecode(index)) {
                current->start = *seconds;
            } else {
                warnings += "bad INDEX for track " + std::to_string(current->number) + "; ";
            }
        }
    }
    if (current) sheet.tracks.push_back(*current);

    // Длительности: до следующего INDEX 01.
    for (std::size_t i = 0; i < sheet.tracks.size(); ++i) {
        auto& track = sheet.tracks[i];
        if (i + 1 < sheet.tracks.size()) {
            const auto& next = sheet.tracks[i + 1];
            if (next.start > track.start) track.duration = next.start - track.start;
        }
    }

    if (sheet.tracks.empty()) return std::nullopt;
    sheet.warnings = warnings;
    return sheet;
}

std::optional<CueSheet> Mb::parseFlacCuesheet(const std::uint8_t* data, std::size_t size,
                                             int sample_rate, const std::string& file_name) {
    if (data == nullptr || sample_rate <= 0 || size < FLAC_CUESHEET_FIXED) return std::nullopt;

    std::size_t pos = 0;
    pos += 128;  // media catalog number — не используется
    const std::uint64_t lead_in = readBigEndian(data + pos, 8);
    pos += 8;
    pos += 1 + 258;  // флаг CD (1 бит) + reserved (7 бит) + 258 байт reserved
    const std::uint8_t track_count = data[pos];
    ++pos;
    if (track_count == 0) return std::nullopt;

    const double rate = static_cast<double>(sample_rate);
    CueSheet sheet;
    for (std::uint8_t i = 0; i < track_count; ++i) {
        if (pos + FLAC_TRACK_FIXED > size) return std::nullopt;
        const std::uint64_t offset = readBigEndian(data + pos, 8);
        pos += 8;
        const std::uint8_t number = data[pos];
        ++pos;
        pos += 12;  // ISRC
        ++pos;      // type (1 бит) + pre-emphasis (1 бит) + reserved (6 бит)
        pos += 13;  // reserved
        const std::uint8_t index_count = data[pos];
        ++pos;

        // Индексные точки для разбиения не нужны, но должны уместиться в блок.
        const std::size_t index_bytes =
            static_cast<std::size_t>(index_count) * FLAC_INDEX_POINT_FIXED;
        if (pos + index_bytes > size) return std::nullopt;
        pos += index_bytes;
        if (number == FLAC_LEAD_OUT_TRACK) continue;  // lead-out — не музыкальный трек

        CueTrack track;
        track.number = number;
        track.file = file_name;  // аудиоисточник встроенного cue — сам FLAC-файл
        // По спецификации FLAC CUESHEET offset'ы треков относительны началу
        // аудиопотока: leadIn (обычно 2 с пре-гап CD) в позицию трека не входит.
        // Иначе сплит реальных CD-рипов сдвигался бы на +leadIn.
        (void)lead_in;
        track.start = static_cast<double>(offset) / rate;
        sheet.tracks.push_back(std::move(track));
    }

    if (sheet.tracks.empty()) return std::nullopt;

    // Длительности: до следующего трека, последний — до конца файла (-1).
    for (std::size_t i = 0; i + 1 < sheet.tracks.size(); ++i) {
        const double delta = sheet.tracks[i + 1].start - sheet.tracks[i].start;
        if (delta > 0.0) sheet.tracks[i].duration = delta;
    }
    return sheet;
}

std::optional<CueSheet> Mb::readEmbeddedCuesheet(const std::filesystem::path& flac_path) {
    std::ifstream in(flac_path, std::ios::binary);
    if (!in) return std::nullopt;

    std::array<char, 4> magic{};
    if (!in.read(magic.data(), static_cast<std::streamsize>(magic.size()))) return std::nullopt;
    if (std::string_view(magic.data(), magic.size()) != "fLaC") return std::nullopt;

    std::optional<int> sample_rate;
    std::optional<std::vector<std::uint8_t>> cuesheet;

    // Обход блоков метаданных: 1 байт (last-flag в старшем бите + тип в 7 младших)
    // и 3 байта длины BE. Читаем только STREAMINFO (0) и CUESHEET (5), остальные пропускаем.
    bool last = false;
    while (!last) {
        std::array<std::uint8_t, 4> header{};
        if (!in.read(reinterpret_cast<char*>(header.data()),
                     static_cast<std::streamsize>(header.size()))) {
            return std::nullopt;
        }
        last = (header[0] & 0x80u) != 0;
        const std::uint8_t type = header[0] & 0x7fu;
        const std::size_t length = (static_cast<std::size_t>(header[1]) << 16) |
                                   (static_cast<std::size_t>(header[2]) << 8) |
                                   static_cast<std::size_t>(header[3]);

        if (type == 0) {  // STREAMINFO: sample_rate — 20 бит, байты 10..12 блока
            if (length < 34) return std::nullopt;
            std::vector<std::uint8_t> block(length);
            if (!in.read(reinterpret_cast<char*>(block.data()),
                         static_cast<std::streamsize>(length))) {
                return std::nullopt;
            }
            const int rate = (static_cast<int>(block[10]) << 12) |
                             (static_cast<int>(block[11]) << 4) |
                             (static_cast<int>(block[12]) >> 4);
            if (rate > 0) sample_rate = rate;
        } else if (type == 5) {  // CUESHEET
            if (length < FLAC_CUESHEET_FIXED) return std::nullopt;
            std::vector<std::uint8_t> block(length);
            if (!in.read(reinterpret_cast<char*>(block.data()),
                         static_cast<std::streamsize>(length))) {
                return std::nullopt;
            }
            cuesheet = std::move(block);
        } else {
            // APIC/PADDING могут быть большими — пропускаем без чтения в память.
            in.seekg(static_cast<std::streamoff>(length), std::ios::cur);
            if (!in) return std::nullopt;
        }
    }

    if (!cuesheet || !sample_rate) return std::nullopt;
    return Mb::parseFlacCuesheet(cuesheet->data(), cuesheet->size(), *sample_rate,
                                 flac_path.filename().string());
}
