/* mb.enrich.cppm — метаданные из интернета (MusicBrainz).
 *
 * `searchCandidates` ходит в MusicBrainz (или в stub через --musicbrainz-url),
 * `parseMusicBrainzCandidates` — чистая функция разбора ответа (юнит-тест).
 */
export module mb.enrich;

export import std;

export namespace Mb {

// Ответ recording-search → JSON-массив кандидатов:
// {mbid, title, artist, album, year, score}
std::string parseMusicBrainzCandidates(const std::string& json, int limit = 5);

// Поиск кандидатов по названию/исполнителю; бросает std::runtime_error при сбое.
std::string searchCandidates(const std::string& base_url, const std::string& title,
                             const std::string& artist);

}  // namespace Mb
