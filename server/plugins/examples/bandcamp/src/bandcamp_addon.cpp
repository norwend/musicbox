/* bandcamp_addon.cpp — import.source: разбор страницы Bandcamp и загрузка аудио в staging.
 *
 * Вход: {"url":"https://artist.bandcamp.com/track/xxx"}.
 * Страницу качаем через сеть ядра (ABI httpGet), HTML разбираем строковым поиском
 * без внешних зависимостей: Open Graph (og:title/description/image/audio) и встроенный
 * JSON `data-tralbum="{...}"` (trackinfo[0].title/artist/album_title/file.mp3-128).
 *
 * Приоритет источника аудио: og:audio (если есть) → trackinfo[0].file["mp3-128"].
 * Сейчас берётся только первый трек страницы (trackinfo[0]): для /track/... это и есть
 * запрошенный трек, для /album/... — только первая композиция (TODO: обход trackinfo).
 * Файл кладём в staging_dir (его передаёт ядро) и возвращаем манифест задачи.
 * После importSubmit ядро само сканирует staging (TagLib) и индексирует треки,
 * поэтому контракт повторяет urlimport: поля downloaded/files/failed + метаданные.
 *
 * Ошибки (не Bandcamp / нет аудио / сеть) — {"ok":false,"error":"..."}, чтобы задача
 * импорта получала понятную причину, а не исключение через ABI-границу.
 */
#include <nlohmann/json.hpp>

import mb.kit;

namespace {

using nlohmann::json;

// UA важен: Bandcamp отдаёт разную версию страницы. С этим UA на странице трека
// присутствует classic-разметка data-tralbum с trackinfo[0].file["mp3-128"].
constexpr const char* USER_AGENT = "MusicBox/0.1 (bandcamp import addon)";

// ---------------------------------------------------------------------------
// Разбор HTML (строковый поиск, без внешних зависимостей)
// ---------------------------------------------------------------------------

std::string toLower(std::string value) {
    for (char& c : value) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return value;
}

std::string trim(const std::string& value) {
    std::size_t begin = 0;
    std::size_t end = value.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(value[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1]))) --end;
    return value.substr(begin, end - begin);
}

// Дописывает Unicode-кодпойнт в UTF-8 (для числовых HTML-сущностей).
void appendUtf8(std::string& out, unsigned codepoint) {
    if (codepoint <= 0x7F) {
        out.push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else {
        out.push_back('?');
    }
}

// Раскрывает HTML-сущности в значении атрибута: &quot; &#39; &amp; и т.п.
// Нужно до json::parse для data-tralbum (Bandcamp экранирует кавычки как &quot;).
std::string htmlUnescape(const std::string& input) {
    std::string out;
    out.reserve(input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        const char c = input[i];
        if (c != '&') {
            out.push_back(c);
            continue;
        }
        const std::size_t semicolon = input.find(';', i + 1);
        if (semicolon == std::string::npos || semicolon - i > 12) {
            out.push_back('&');
            continue;
        }
        const std::string name = input.substr(i + 1, semicolon - i - 1);
        bool decoded = true;
        if (name == "amp") {
            out.push_back('&');
        } else if (name == "lt") {
            out.push_back('<');
        } else if (name == "gt") {
            out.push_back('>');
        } else if (name == "quot") {
            out.push_back('"');
        } else if (name == "apos") {
            out.push_back('\'');
        } else if (name == "nbsp") {
            out.push_back(' ');
        } else if (name.size() > 1 && name[0] == '#') {
            unsigned codepoint = 0;
            bool valid = false;
            if (name[1] == 'x' || name[1] == 'X') {
                for (std::size_t k = 2; k < name.size(); ++k) {
                    const char h = name[k];
                    unsigned digit = 0;
                    if (h >= '0' && h <= '9') digit = static_cast<unsigned>(h - '0');
                    else if (h >= 'a' && h <= 'f') digit = static_cast<unsigned>(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') digit = static_cast<unsigned>(h - 'A' + 10);
                    else { valid = false; break; }
                    codepoint = codepoint * 16 + digit;
                    valid = true;
                }
            } else {
                for (std::size_t k = 1; k < name.size(); ++k) {
                    const char d = name[k];
                    if (d < '0' || d > '9') { valid = false; break; }
                    codepoint = codepoint * 10 + static_cast<unsigned>(d - '0');
                    valid = true;
                }
            }
            if (valid && codepoint <= 0x10FFFF) appendUtf8(out, codepoint);
            else decoded = false;
        } else {
            decoded = false;
        }
        if (!decoded) out.append(input, i, semicolon - i + 1);
        i = semicolon;
    }
    return out;
}

// Значение атрибута name="..." / name='...' внутри фрагмента (например, <meta ...>).
std::string attributeValue(const std::string& text, const std::string& name) {
    std::size_t pos = 0;
    while ((pos = text.find(name, pos)) != std::string::npos) {
        if (pos > 0) {
            const char prev = text[pos - 1];
            if (!(prev == ' ' || prev == '\t' || prev == '\n' || prev == '\r' || prev == '<')) {
                pos += name.size();
                continue;
            }
        }
        std::size_t i = pos + name.size();
        while (i < text.size() &&
               (text[i] == ' ' || text[i] == '\t' || text[i] == '\n' || text[i] == '\r')) {
            ++i;
        }
        if (i >= text.size() || text[i] != '=') {
            pos += name.size();
            continue;
        }
        ++i;
        while (i < text.size() &&
               (text[i] == ' ' || text[i] == '\t' || text[i] == '\n' || text[i] == '\r')) {
            ++i;
        }
        if (i >= text.size()) return {};
        const char quote = text[i];
        if (quote != '"' && quote != '\'') return {};  // без кавычек Bandcamp не отдаёт
        ++i;
        const std::size_t end = text.find(quote, i);
        if (end == std::string::npos) return {};
        return text.substr(i, end - i);
    }
    return {};
}

// content у <meta>, у которого встречается property/name (ищем по всему тегу,
// поэтому порядок атрибутов property/content не важен).
std::string metaContent(const std::string& html, const std::string& property) {
    std::size_t pos = 0;
    while ((pos = html.find("<meta", pos)) != std::string::npos) {
        const std::size_t end = html.find('>', pos);
        if (end == std::string::npos) break;
        const std::string tag = html.substr(pos, end - pos);
        if (tag.find(property) != std::string::npos) {
            const std::string value = attributeValue(tag, "content");
            if (!value.empty()) return htmlUnescape(value);
        }
        pos = end + 1;
    }
    return {};
}

// ---------------------------------------------------------------------------
// Метаданные страницы
// ---------------------------------------------------------------------------

struct PageMeta {
    std::string title;
    std::string artist;
    std::string album;
    std::string description;
    std::string artwork_url;
    std::string og_audio;
    std::string tralbum_mp3;
    bool has_tralbum = false;
};

// og:title у Bandcamp вида "Трек, by Исполнитель" — отделяем исполнителя.
std::pair<std::string, std::string> splitOgTitle(const std::string& og_title) {
    const std::string marker = ", by ";
    const std::size_t pos = og_title.rfind(marker);
    if (pos == std::string::npos) return {og_title, {}};
    return {trim(og_title.substr(0, pos)), trim(og_title.substr(pos + marker.size()))};
}

PageMeta parseBandcampPage(const std::string& html) {
    PageMeta page;
    page.description = trim(metaContent(html, "og:description"));
    page.artwork_url = metaContent(html, "og:image");
    page.og_audio = trim(metaContent(html, "og:audio"));
    const std::string og_title = trim(metaContent(html, "og:title"));

    // Встроенный JSON страницы: <... data-tralbum="{&quot;...&quot;}">.
    const std::string raw_tralbum = attributeValue(html, "data-tralbum");
    if (!raw_tralbum.empty()) {
        const json tralbum = json::parse(htmlUnescape(raw_tralbum), nullptr, false);
        if (tralbum.is_object()) {
            page.has_tralbum = true;
            if (tralbum.contains("artist") && tralbum["artist"].is_string()) {
                page.artist = trim(tralbum["artist"].get<std::string>());
            }
            if (tralbum.contains("album_title") && tralbum["album_title"].is_string()) {
                page.album = trim(tralbum["album_title"].get<std::string>());
            }
            if (tralbum.contains("trackinfo") && tralbum["trackinfo"].is_array() &&
                !tralbum["trackinfo"].empty()) {
                const auto& first = tralbum["trackinfo"][0];
                if (first.is_object()) {
                    if (first.contains("title") && first["title"].is_string()) {
                        page.title = trim(first["title"].get<std::string>());
                    }
                    if (page.artist.empty() && first.contains("artist") &&
                        first["artist"].is_string()) {
                        page.artist = trim(first["artist"].get<std::string>());
                    }
                    if (page.album.empty() && first.contains("album_title") &&
                        first["album_title"].is_string()) {
                        page.album = trim(first["album_title"].get<std::string>());
                    }
                    if (first.contains("file") && first["file"].is_object()) {
                        const auto& file = first["file"];
                        const auto mp3 = file.find("mp3-128");
                        if (mp3 != file.end() && mp3->is_string()) {
                            page.tralbum_mp3 = trim(mp3->get<std::string>());
                        }
                    }
                }
            }
            // trackinfo иногда пуст — заголовок продублирован в current.title.
            if (page.title.empty() && tralbum.contains("current") &&
                tralbum["current"].is_object()) {
                const auto& current = tralbum["current"];
                if (current.contains("title") && current["title"].is_string()) {
                    page.title = trim(current["title"].get<std::string>());
                }
            }
        }
    }

    const auto [og_title_text, og_artist] = splitOgTitle(og_title);
    if (page.title.empty()) page.title = og_title_text;
    if (page.artist.empty()) page.artist = og_artist;
    return page;
}

// ---------------------------------------------------------------------------
// URL и имя файла
// ---------------------------------------------------------------------------

struct ParsedUrl {
    std::string scheme;
    std::string host;
};

std::optional<ParsedUrl> parseHttpUrl(const std::string& url) {
    const std::size_t scheme_end = url.find("://");
    if (scheme_end == std::string::npos) return std::nullopt;
    const std::string scheme = toLower(url.substr(0, scheme_end));
    if (scheme != "http" && scheme != "https") return std::nullopt;

    const std::size_t host_begin = scheme_end + 3;
    const std::size_t host_end = url.find_first_of("/?#", host_begin);
    std::string authority =
        url.substr(host_begin, host_end == std::string::npos ? std::string::npos
                                                            : host_end - host_begin);
    if (const std::size_t at = authority.rfind('@'); at != std::string::npos) {
        authority = authority.substr(at + 1);
    }
    std::string host = authority;
    if (!host.empty() && host.front() == '[') {  // IPv6-литерал
        const std::size_t close = host.find(']');
        if (close == std::string::npos) return std::nullopt;
        host.resize(close + 1);
    } else if (const std::size_t colon = host.rfind(':'); colon != std::string::npos) {
        host.resize(colon);
    }
    host = toLower(host);
    if (host.empty()) return std::nullopt;
    return ParsedUrl{scheme, host};
}

bool isLoopbackHost(const std::string& host) {
    return host == "127.0.0.1" || host == "localhost" || host == "::1" || host == "0.0.0.0";
}

bool isBandcampHost(const std::string& host) {
    if (host == "bandcamp.com") return true;
    const std::string suffix = ".bandcamp.com";
    return host.size() > suffix.size() &&
           host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// Оставляет буквы/цифры/UTF-8, остальное — '_'; схлопывает и обрезает повторы.
std::string sanitizePart(const std::string& value) {
    std::string out;
    out.reserve(value.size());
    bool last_underscore = false;
    for (const unsigned char c : value) {
        const bool keep = c >= 0x80 || std::isalnum(c) || c == '-' || c == '.' || c == '_';
        const char ch = keep ? static_cast<char>(c) : '_';
        if (ch == '_') {
            if (last_underscore) continue;
            last_underscore = true;
        } else {
            last_underscore = false;
        }
        out.push_back(ch);
    }
    while (!out.empty() && (out.back() == '_' || out.back() == '.')) out.pop_back();
    std::size_t begin = 0;
    while (begin < out.size() && (out[begin] == '_' || out[begin] == '.')) ++begin;
    out.erase(0, begin);
    if (out.size() > 80) {
        out.resize(80);
        // не разрезаем UTF-8-кодпойнт посередине
        while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80) {
            out.pop_back();
        }
    }
    return out;
}

std::string makeUuid() {
    std::random_device device;
    std::mt19937_64 generator(device());
    std::uniform_int_distribution<unsigned> byte(0, 255);
    unsigned char bytes[16]{};
    for (auto& b : bytes) b = static_cast<unsigned char>(byte(generator));
    bytes[6] = static_cast<unsigned char>((bytes[6] & 0x0F) | 0x40);  // версия 4
    bytes[8] = static_cast<unsigned char>((bytes[8] & 0x3F) | 0x80);  // вариант RFC 4122
    static constexpr char HEX_CHARS[] = "0123456789abcdef";
    std::string out;
    out.reserve(36);
    for (int i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) out.push_back('-');
        out.push_back(HEX_CHARS[bytes[i] >> 4]);
        out.push_back(HEX_CHARS[bytes[i] & 0x0F]);
    }
    return out;
}

std::string makeFilename(const PageMeta& page, const std::string& uuid) {
    const std::string artist = sanitizePart(page.artist);
    const std::string title = sanitizePart(page.title);
    std::string base;
    if (!artist.empty() && !title.empty()) base = artist + "-" + title;
    else if (!title.empty()) base = title;
    else if (!artist.empty()) base = artist;
    else base = "bandcamp-track";
    return base + "-" + uuid + ".mp3";
}

std::string errorJson(const std::string& message) {
    json result;
    result["ok"] = false;
    result["error"] = message;
    return result.dump();
}

// ---------------------------------------------------------------------------
// Аддон
// ---------------------------------------------------------------------------

class BandcampAddon : public Mb::Addon {
public:
    std::string id() const override { return "org.musicbox.bandcamp"; }

    std::string manifest() const override {
        return R"({
  "schema": 1,
  "abi": 3,
  "id": "org.musicbox.bandcamp",
  "name": "Bandcamp",
  "version": "0.1.0",
  "capabilities": ["import.source"],
  "formSchema": {
    "type": "object",
    "properties": {
      "enabled": {"type": "boolean", "default": true}
    }
  },
  "permissions": ["network"],
  "runtime": "shared",
  "defaultEnabled": false
})";
    }

    std::string importSubmit(const std::string& params_json,
                             const std::string& staging_dir) override {
        // params: {"url":"https://artist.bandcamp.com/track/xxx"}
        const json params = json::parse(params_json, nullptr, false);
        if (params.is_discarded() || !params.is_object()) {
            return errorJson("params must be a JSON object");
        }
        std::string url;
        if (params.contains("url") && params["url"].is_string()) {
            url = trim(params["url"].get<std::string>());
        }
        if (url.empty()) return errorJson("url is required");
        if (staging_dir.empty()) return errorJson("staging_dir is required");

        // Проверяем, что это Bandcamp. Локальные адреса разрешаем для офлайн-проверки
        // и stub-серверов: страница всё равно должна содержать Bandcamp-разметку.
        const auto parsed = parseHttpUrl(url);
        if (!parsed) return errorJson("url must be an absolute http(s) URL");
        if (!isBandcampHost(parsed->host) && !isLoopbackHost(parsed->host)) {
            return errorJson("not a bandcamp.com URL: " + parsed->host);
        }

        // 1) Страница трека/альбома.
        HttpResult response;
        try {
            response = httpGet(url, USER_AGENT);
        } catch (const std::exception& e) {
            return errorJson(std::string("network error: ") + e.what());
        }
        if (response.status != 200) {
            return errorJson("bandcamp page HTTP " + std::to_string(response.status));
        }
        if (response.body.empty()) return errorJson("bandcamp page is empty");

        const PageMeta page = parseBandcampPage(response.body);

        // 2) Источник аудио: og:audio в приоритете, затем data-tralbum mp3-128.
        std::vector<std::pair<std::string, std::string>> candidates;
        if (!page.og_audio.empty()) candidates.emplace_back(page.og_audio, "og:audio");
        if (!page.tralbum_mp3.empty() && page.tralbum_mp3 != page.og_audio) {
            candidates.emplace_back(page.tralbum_mp3, "trackinfo.file.mp3-128");
        }
        if (candidates.empty()) {
            return errorJson(
                "no audio on page: no og:audio and no data-tralbum "
                "trackinfo[0].file[\"mp3-128\"]");
        }

        // 3) Скачивание в staging. Пробуем кандидатов по приоритету; если первый
        // недоступен, переходим к следующему.
        std::error_code ec;
        std::filesystem::create_directories(staging_dir, ec);
        if (ec) return errorJson("cannot create staging dir: " + ec.message());

        const std::string filename = makeFilename(page, makeUuid());
        const std::filesystem::path destination = std::filesystem::path(staging_dir) / filename;
        std::vector<std::string> failures;
        std::string audio_source;
        std::size_t body_size = 0;
        for (const auto& [audio_url, kind] : candidates) {
            try {
                const HttpResult audio = httpGet(audio_url, USER_AGENT);
                if (audio.status != 200) {
                    failures.push_back(kind + ": HTTP " + std::to_string(audio.status));
                    continue;
                }
                if (audio.body.empty()) {
                    failures.push_back(kind + ": empty body");
                    continue;
                }
                std::ofstream out(destination, std::ios::binary);
                if (!out) {
                    failures.push_back(kind + ": cannot open " + destination.string());
                    continue;
                }
                out.write(audio.body.data(), static_cast<std::streamsize>(audio.body.size()));
                out.close();
                if (!out) {
                    failures.push_back(kind + ": write failed");
                    std::filesystem::remove(destination, ec);
                    continue;
                }
                audio_source = kind;
                body_size = audio.body.size();
                break;
            } catch (const std::exception& e) {
                failures.push_back(kind + ": " + e.what());
            }
        }
        if (audio_source.empty()) {
            std::string message = "cannot download audio";
            for (const auto& failure : failures) message += "; " + failure;
            return errorJson(message);
        }

        // 4) Манифест задачи. Контракт ядра (как у urlimport): файл лежит в staging,
        // ядро после importSubmit сканирует каталог и индексирует трек. Поэтому
        // downloaded/files/failed — основной контракт, остальное — метаданные для UI.
        json staging;
        staging["audio"] = destination.string();
        staging["title"] = page.title;
        staging["artist"] = page.artist;
        staging["album"] = page.album;
        staging["artwork_url"] = page.artwork_url;
        staging["source"] = "bandcamp";
        staging["source_url"] = url;
        staging["audio_source"] = audio_source;
        if (!page.description.empty()) staging["description"] = page.description;

        json result;
        result["ok"] = true;
        result["staging"] = staging;
        result["downloaded"] = 1;
        result["files"] = json::array({filename});
        result["failed"] = json::array();
        log(0, "bandcamp: staged " + filename + " (" + std::to_string(body_size) +
                   " bytes) from " + audio_source);
        return result.dump();
    }
};

}  // namespace

extern "C" __attribute__((visibility("default")))
const MbPluginV1* mbPluginEntry() {
    return Mb::Bridge<BandcampAddon>::vtable();
}
