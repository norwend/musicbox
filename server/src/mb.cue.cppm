/* mb.cue.cppm — парсер cue-листов: внешний .cue (одно-/мультифайловый)
 * и встроенный FLAC CUESHEET (metadata block type 5).
 *
 * Внешний .cue: FILE "…" <тип>, TRACK nn AUDIO, TITLE/PERFORMER
 * (до трека — альбомные, после — трековые), INDEX 01 mm:ss:ff (INDEX 00 = pregap, пропускаем).
 * Встроенный CUESHEET: leadIn/offset — в сэмплах, переводим в секунды через sample_rate
 * из STREAMINFO; TITLE/PERFORMER в блоке нет (только ISRC/номера) → названия «Track N».
 * Разбиение по таймкодам делает mb.library (ffmpeg -ss/-t).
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

// Разбор встроенного FLAC CUESHEET (metadata block type 5) в CueSheet.
// lead_in_seconds — из leadIn (сэмплы при sample_rate); известен только после чтения STREAMINFO.
// data/size — тело блока CUESHEET (без заголовка блока); file_name подставляется в CueTrack::file.
// Каждое чтение проверяется по bounds; nullopt — блок битый/короче минимального размера.
std::optional<CueSheet> parseFlacCuesheet(const std::uint8_t* data, std::size_t size,
                                          int sample_rate, const std::string& file_name);

// Найти/прочитать CUESHEET-блок из FLAC-файла; nullopt если блока нет или он битый.
// sample_rate берётся из STREAMINFO (type 0); без него смещения в секунды не перевести.
std::optional<CueSheet> readEmbeddedCuesheet(const std::filesystem::path& flac_path);

}  // namespace Mb
