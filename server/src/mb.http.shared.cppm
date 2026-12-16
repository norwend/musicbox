/* mb.http.shared.cppm — интерфейс партиции mb.http:shared.
 *
 * Партиция не экспортируется из mb.http: снаружи по-прежнему виден только
 * Mb::runHttpServer. Здесь — boost-независимый контракт модуля: разобранный
 * target и объявления групп маршрутов, которые implementation units вызывают
 * через routeRequest.
 *
 * Всё, что ссылается на boost-типы (Ctx и помощники), живёт в
 * mb.http_shared.hpp: GCC 16 «выставляет» TU-local сущности boost из
 * экспортируемого интерфейса партиции и ломает STB_GNU_UNIQUE у boost::asio.
 */

export module mb.http:shared;

export import std;

export namespace Mb::httpd {

// Разобранный target: сегменты пути и query-строка.
struct Route {
    std::vector<std::string> segments;
    std::string query;
};

// Контекст обработки одного запроса; определён в mb.http_shared.hpp.
struct Ctx;

// Обработчики-группы маршрутов; возвращают true, если запрос обработан
// (ответ уже отправлен), и false, если ни один маршрут группы не совпал.
// Порядок вызова задаёт routeRequest в mb.http_impl.cpp.
bool routeCore(Ctx& ctx);              // healthz, library, search, stream, artwork, lyrics, packs
bool routeMedia(Ctx& ctx);             // providers, playlists, upload/import, jobs, scrobble, enrich
bool routePlugins(Ctx& ctx);           // feed, track menu, plugin menus/actions, legacy recommendations
bool routeFederationPublic(Ctx& ctx);  // webfinger, actor, nodeinfo, inbox (без Bearer)
bool routeFederationApi(Ctx& ctx);     // /api/v1/federation/*: settings, publish, quotas, gc; профиль

}  // namespace Mb::httpd
