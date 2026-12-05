/* mb.http_shared.hpp — общие помощники HTTP-модуля (партиция mb.http:shared).
 *
 * Заголовок включается в implementation units модуля mb.http ПОСЛЕ
 * `module mb.http;`, импортов и `import :shared;`. Boost-заголовки должны быть
 * уже включены в global module fragment (см. mb.http_*_impl.cpp): сам заголовок
 * их не включает, чтобы boost-сущности не прикреплялись к модулю в одних TU и
 * оставались глобальными в других.
 *
 * Почему не в интерфейсе партиции: GCC 16 отклоняет экспорт объявлений,
 * ссылающихся на boost-типы из GMF («exposes TU-local entity»), а также
 * эмитит boost::asio не как STB_GNU_UNIQUE, что даёт повторное определение
 * keyword_tss_ptr<...>::value_ при линковке. Поэтому в mb.http.shared.cppm —
 * только boost-независимый контракт, а boost-зависимые объявления и Ctx — здесь.
 */
#ifndef MB_HTTP_SHARED_HPP
#define MB_HTTP_SHARED_HPP

namespace Mb::httpd {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
using tcp = asio::ip::tcp;
using json = nlohmann::json;

// ---- разбор target/query ----

json makeObject(std::initializer_list<std::pair<const char*, json>> fields);

Route parseTarget(std::string_view target);

// Декодирует form-encoded значение: %XX → байт, '+' → пробел.
std::string urlDecode(const std::string& value);

std::optional<std::string> queryParam(const std::string& query, const std::string& key);

// ---- ответы ----

void sendJson(tcp::socket& sock, const http::request<http::string_body>& req,
              http::status status, const json& body);

void sendTypedJson(tcp::socket& sock, const http::request<http::string_body>& req,
                   http::status status, const std::string& content_type, const std::string& body);

void sendError(tcp::socket& sock, const http::request<http::string_body>& req,
               http::status status, std::string_view detail);

void sendEmpty(tcp::socket& sock, const http::request<http::string_body>& req,
               http::status status);

void sendBytes(tcp::socket& sock, const http::request<http::string_body>& req,
               const std::string& content_type, const std::string& body);

// ---- авторизация и разбор входа ----

bool authorized(const Mb::Config& cfg, const http::request<http::string_body>& req);

// Подписанный доступ к аудио (federation.md §6): true, если запрос подписан
// актором с одобренным Follow (followers.approved = 1). reason заполняется
// внятным текстом отказа. Определение — в mb.http_federation_impl.cpp.
bool signedApprovedFollower(const http::request<http::string_body>& req, const Mb::Config& cfg,
                            Mb::Db& db, std::string& reason);

// Публичный доступ к медиа по токену в query: GET stream/preview принимает
// ?token=<cfg.token>, если заголовка Authorization нет. Нужен клиентам, которые
// не умеют передавать заголовки (например, Telegram-бот). Только для этих двух
// маршрутов; остальные API свой токен в query не принимают. Сравнение с токеном
// владельца — в постоянном времени. Определение — в mb.http_media_impl.cpp.
bool mediaQueryTokenAuthorized(const Mb::Config& cfg,
                               const http::request<http::string_body>& req);

std::string shellQuote(const std::string& value);

// Разбирает :id из пути; при неудаче шлёт 400 и возвращает nullopt.
std::optional<std::int64_t> pathId(tcp::socket& sock, const http::request<http::string_body>& req,
                                   const std::string& value);

// Разбирает JSON-тело; при неудаче шлёт 400 и возвращает nullopt.
std::optional<json> parseBody(tcp::socket& sock, const http::request<http::string_body>& req);

// ---- JSON-представления ----

json albumJson(const Mb::AlbumRow& a);

json trackJson(const Mb::TrackRow& t);

std::string contentTypeFor(const std::string& format);

bool parseRange(const std::string& header, std::uint64_t total,
                std::uint64_t& start, std::uint64_t& end);

json providerJson(const Mb::PluginInfo& p);

json jobJson(const Mb::Job& job);

// id включённых провайдеров заданной capability в порядке реестра аддонов.
std::vector<std::string> enabledProviderIds(Mb::PluginHost& plugins,
                                            const std::string& capability);

// Контекст обработки одного запроса: сокет, запрос, разобранный путь и сервисы.
struct Ctx {
    tcp::socket& sock;
    const http::request<http::string_body>& req;
    const Route& route;
    const Mb::Config& cfg;
    Mb::Db& database;
    Mb::PluginHost& plugins;
    Mb::JobStore& jobs;
};

}  // namespace Mb::httpd

#endif  // MB_HTTP_SHARED_HPP
