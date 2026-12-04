/* mb.cue.cppm — парсер cue-листов (внешний .cue, одно-/мультифайловый).
 *
 * Поддерживается: FILE "…" <тип>, TRACK nn AUDIO, TITLE/PERFORMER
 * (до трека — альбомные, после — трековые), INDEX 01 mm:ss:ff (INDEX 00 = pregap, пропускаем).
 * Разбиение по таймкодам INDEX 01 делает mb.library (ffmpeg -ss/-t).
 */
export module mb.cue;

export import std;

export namespace Mb {

struct CueTrack {
    int number{};
    std::string title;
    std::string performer;
    std::string file;      // имя файла из FILE-секции (у трека всегда заполнено)
    double start{0.0};     // секунды от INDEX 01
    double duration{-1.0}; // до следующего INDEX 01; -1 = до конца файла
};

struct CueSheet {
    std::string album_title;
    std::string album_performer;
    std::vector<CueTrack> tracks;
    std::string warnings;
};

// nullopt — файл не похож на cue (нет TRACK/INDEX 01).
std::optional<CueSheet> parseCue(const std::string& text);

}  // namespace Mb
