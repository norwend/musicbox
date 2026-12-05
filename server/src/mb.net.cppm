/* mb.net.cppm — HTTP/HTTPS GET-клиент для сервера (метаданные, обложки).
 *
 * Интерфейс тонкий; Boost.Beast/OpenSSL — в mb.net_impl.cpp. Поддерживаются
 * http:// и https:// (проверка сертификата, SNI). Для тестов URL можно
 * подменить на локальный stub (конфигом аддона-провайдера).
 */
export module mb.net;

export import std;

export namespace Mb {

struct GetResult {
    int status = 0;
    std::string body;
};

// Бросает std::runtime_error при сетевой ошибке/неверном URL.
GetResult httpGet(const std::string& url,
                  const std::vector<std::pair<std::string, std::string>>& headers = {});

// POST с JSON-телом (ActivityPub-доставка); Content-Type задаётся заголовками.
GetResult httpPost(const std::string& url, const std::string& body,
                   const std::vector<std::pair<std::string, std::string>>& headers = {});

// Общий HTTP-запрос (method/url/headers/body) с таймаутом; используется
// аддонами через ABI httpRequest (POST + заголовки без собственного TLS).
GetResult httpRequest(const std::string& method, const std::string& url, const std::string& body,
                      const std::vector<std::pair<std::string, std::string>>& headers = {},
                      std::chrono::seconds timeout = std::chrono::seconds(60));

}  // namespace Mb
