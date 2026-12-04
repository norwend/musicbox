/* mb.cue_impl.cpp — разбор cue-листа в CueSheet. */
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
