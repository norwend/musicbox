/* mb.lyrics.cppm — тексты песен из LRCLIB (обычные и синхронизированные). */
export module mb.lyrics;

export import std;

export namespace Mb {

struct LyricsResult {
    std::string plain;
    std::string synced;  // LRC
    std::string source;  // "lrclib"
};

// Разбор ответа LRCLIB /api/search; nullopt — нет совпадений/пустой текст.
std::optional<LyricsResult> parseLrclib(const std::string& json);

// Поиск текста; бросает std::runtime_error при сетевой/HTTP-ошибке.
std::optional<LyricsResult> fetchLyrics(const std::string& base_url, const std::string& artist,
                                        const std::string& title, const std::string& album);

}  // namespace Mb
