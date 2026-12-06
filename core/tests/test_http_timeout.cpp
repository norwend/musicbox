// mbcore: тесты BUG-1/BUG-19 — таймауты POSIX-транспорта и ровно один ретрай
// безопасного GET в ApiClient только при connect timeout
// (docs/specs/bugs.md §BUG-1, §BUG-19).

#include "mbcore/api.hpp"
#include "mbcore/http_posix.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <expected>
#include <iostream>
#include <string>
#include <thread>
#include <utility>

namespace {

int g_failures = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK " #cond " failed\n"; \
            ++g_failures;                                                 \
        }                                                                 \
    } while (false)

// Тест 2: TCP-сервер на loopback, который принимает соединение и молчит
// (не отправляет ни байта ответа) — проверка recv-таймаута.
class SilentServer {
public:
    SilentServer() {
        fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        CHECK(fd_ >= 0);
        int yes = 1;
        ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        CHECK(::bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0);
        CHECK(::listen(fd_, 4) == 0);
        socklen_t len = sizeof addr;
        ::getsockname(fd_, reinterpret_cast<sockaddr*>(&addr), &len);
        port_ = ntohs(addr.sin_port);
        thread_ = std::thread([this] {
            const int conn = ::accept(fd_, nullptr, nullptr);
            if (conn < 0) return;
            // Читаем запрос и молчим, пока клиент не закроет соединение.
            char buffer[4096];
            while (::recv(conn, buffer, sizeof buffer, 0) > 0) {
            }
            ::close(conn);
        });
    }

    SilentServer(const SilentServer&) = delete;
    SilentServer& operator=(const SilentServer&) = delete;

    ~SilentServer() {
        if (fd_ >= 0) {
            ::shutdown(fd_, SHUT_RDWR);
            ::close(fd_);
        }
        if (thread_.joinable()) thread_.join();
    }

    [[nodiscard]] int port() const { return port_; }

private:
    int fd_ = -1;
    int port_ = 0;
    std::thread thread_;
};

// Тесты 3–5: скриптованный транспорт с настраиваемым kind транспортной ошибки
// (класс в стиле tests/fake_http.hpp). succeed_on_request == 0 — всегда ошибка.
class ScriptedHttpClient final : public MBCore::HttpClient {
public:
    ScriptedHttpClient(int fail_kind, int succeed_on_request)
        : fail_kind_(fail_kind), succeed_on_request_(succeed_on_request) {}

    std::expected<MBCore::HttpResponse, MBCore::TransportError> send(
        const MBCore::HttpRequest&) override {
        ++requests;
        if (succeed_on_request_ > 0 && requests >= succeed_on_request_) {
            MBCore::HttpResponse response;
            response.status = 200;
            response.body = R"({"items":[]})";
            return response;
        }
        return std::unexpected(MBCore::TransportError{"x", fail_kind_});
    }

    int requests = 0;

private:
    int fail_kind_;
    int succeed_on_request_;
};

// Обёртка над транспортом со счётчиком попыток: BUG-19 проверяет, что при
// recv/send timeout ApiClient НЕ делает второй попытки.
class CountingHttpClient final : public MBCore::HttpClient {
public:
    explicit CountingHttpClient(MBCore::HttpClient& inner) : inner_(inner) {}

    std::expected<MBCore::HttpResponse, MBCore::TransportError> send(
        const MBCore::HttpRequest& request) override {
        ++requests;
        return inner_.send(request);
    }

    int requests = 0;

private:
    MBCore::HttpClient& inner_;
};

// 1. Недостижимый адрес: connect завершается по connectTimeout (kind 1; при
// ICMP reject окружение может дать kind 5) и не висит дольше 5 c.
void testConnectTimeoutFailsFast() {
    MBCore::PosixHttpClient http(std::chrono::seconds(1), std::chrono::seconds(1));
    MBCore::HttpRequest request;
    request.url = "http://10.255.255.1:9/";

    const auto started = std::chrono::steady_clock::now();
    auto result = http.send(request);
    const auto elapsed = std::chrono::steady_clock::now() - started;

    CHECK(!result.has_value());
    if (!result) {
        CHECK(result.error().kind == MBCore::TransportError::kConnectTimeout ||
              result.error().kind == MBCore::TransportError::kIo);
        std::cerr << "connect_timeout: kind=" << result.error().kind
                  << " message=" << result.error().message << "\n";
    }
    CHECK(elapsed < std::chrono::seconds(5));
}

// 2. Молчащий сервер: recv-таймаут kind 3, вызов завершается < 5 c.
void testRecvTimeoutOnSilentServer() {
    SilentServer server;
    MBCore::PosixHttpClient http(std::chrono::seconds(1), std::chrono::seconds(1));
    MBCore::HttpRequest request;
    request.url = "http://127.0.0.1:" + std::to_string(server.port()) + "/x";

    const auto started = std::chrono::steady_clock::now();
    auto result = http.send(request);
    const auto elapsed = std::chrono::steady_clock::now() - started;

    CHECK(!result.has_value());
    if (!result) CHECK(result.error().kind == MBCore::TransportError::kRecvTimeout);
    CHECK(elapsed < std::chrono::seconds(5));
}

// 3. BUG-19-A: молчащий сервер через ApiClient — recv timeout НЕ ретраится:
// ровно одна попытка, ошибка kind 3, вызов завершается < 5 c. Таймауты заданы
// явно (1 c) — тест не завязан на дефолт 30 c из BUG-1.
void testGetDoesNotRetryOnRecvTimeout() {
    SilentServer server;
    MBCore::PosixHttpClient http(std::chrono::seconds(1), std::chrono::seconds(1));
    CountingHttpClient counting(http);
    MBCore::ApiClient api(counting, "http://127.0.0.1:" + std::to_string(server.port()), "tok");

    const auto started = std::chrono::steady_clock::now();
    auto albums = api.albums();
    const auto elapsed = std::chrono::steady_clock::now() - started;

    CHECK(!albums.has_value());
    CHECK(counting.requests == 1);
    CHECK(elapsed < std::chrono::seconds(5));
    if (!albums) {
        CHECK(albums.error().status == 0);
        CHECK(albums.error().message.find("transport:") != std::string::npos);
        CHECK(albums.error().message.find("recv timeout") != std::string::npos);
        CHECK(albums.error().message.find("после 1 повтора") == std::string::npos);
    }
}

// 4. BUG-19-A: send/recv_timeout и io (kind 2/3/5) в GET не ретраятся —
// ровно одна попытка и сообщение без «(после 1 повтора)».
void testGetDoesNotRetryOnIoKinds() {
    for (const int kind : {MBCore::TransportError::kSendTimeout,
                           MBCore::TransportError::kRecvTimeout,
                           MBCore::TransportError::kIo}) {
        ScriptedHttpClient fake(kind, 0);
        MBCore::ApiClient api(fake, "http://x", "tok");

        auto albums = api.albums();
        CHECK(!albums.has_value());
        CHECK(fake.requests == 1);
        if (!albums) {
            CHECK(albums.error().status == 0);
            CHECK(albums.error().message.find("transport:") != std::string::npos);
            CHECK(albums.error().message.find("после 1 повтора") == std::string::npos);
        }
    }
}

// 5. BUG-19-B: GET ретраится ровно один раз только при connect timeout
// (kind 1): первый — ошибка соединения, второй — успех.
void testGetRetriesOnceOnConnectTimeout() {
    ScriptedHttpClient fake(MBCore::TransportError::kConnectTimeout, 2);
    MBCore::ApiClient api(fake, "http://x", "tok");

    auto albums = api.albums();
    CHECK(albums.has_value());
    CHECK(fake.requests == 2);

    // Повтор был и снова connect timeout — «(после 1 повтора)» есть.
    ScriptedHttpClient failing(MBCore::TransportError::kConnectTimeout, 0);
    MBCore::ApiClient failingApi(failing, "http://x", "tok");
    auto failed = failingApi.albums();
    CHECK(!failed.has_value());
    CHECK(failing.requests == 2);
    if (!failed) {
        CHECK(failed.error().status == 0);
        CHECK(failed.error().message.find("после 1 повтора") != std::string::npos);
    }
}

// 6. POST не ретраится: recv-таймаут → одна попытка и ошибка.
void testPostNeverRetries() {
    ScriptedHttpClient fake(MBCore::TransportError::kRecvTimeout, 0);
    MBCore::ApiClient api(fake, "http://x", "tok");

    auto result = api.favoriteSet("track", "1", true);
    CHECK(!result.has_value());
    CHECK(fake.requests == 1);
    if (!result) {
        CHECK(result.error().status == 0);
        CHECK(result.error().message.find("transport:") != std::string::npos);
        CHECK(result.error().message.find("после 1 повтора") == std::string::npos);
    }
}

// 7. DNS-ошибка (kind 4) не ретраится: одна попытка.
void testDnsErrorNotRetried() {
    ScriptedHttpClient fake(MBCore::TransportError::kDns, 0);
    MBCore::ApiClient api(fake, "http://x", "tok");

    auto albums = api.albums();
    CHECK(!albums.has_value());
    CHECK(fake.requests == 1);
    if (!albums) {
        CHECK(albums.error().status == 0);
        CHECK(albums.error().message.find("после 1 повтора") == std::string::npos);
    }
}

}  // namespace

int main() {
    testConnectTimeoutFailsFast();
    testRecvTimeoutOnSilentServer();
    testGetDoesNotRetryOnRecvTimeout();
    testGetDoesNotRetryOnIoKinds();
    testGetRetriesOnceOnConnectTimeout();
    testPostNeverRetries();
    testDnsErrorNotRetried();

    if (g_failures == 0) {
        std::cout << "mbcore-http-timeout-tests: all checks passed\n";
        return 0;
    }
    std::cerr << "mbcore-http-timeout-tests: " << g_failures << " check(s) failed\n";
    return 1;
}
