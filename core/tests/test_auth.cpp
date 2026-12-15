// mbcore: юнит-тесты AUTH-6/9 — login/logout/change-password (FakeHttp) и
// C-API mbcoreLogin/mbcoreLogout/mbcoreChangePassword через мини-HTTP-сервер.

#include "fake_http.hpp"
#include "mbcore/api.hpp"
#include "mbcore/capi.h"

#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
#include <utility>

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                     \
    do {                                                                                \
        if (!(cond)) {                                                                  \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK " #cond " failed\n";  \
            ++g_failures;                                                               \
        }                                                                               \
    } while (false)

MBCore::HttpResponse jsonResponse(std::string body, int status = 200) {
    MBCore::HttpResponse r;
    r.status = status;
    r.body = std::move(body);
    return r;
}

// Мини-HTTP-сервер на loopback (как в test_mvp): responder получает сырой запрос
// (заголовки + тело по Content-Length) и возвращает (status, body).
class MiniServer {
public:
    using Responder = std::function<std::pair<int, std::string>(const std::string& request)>;

    explicit MiniServer(Responder responder) : responder_(std::move(responder)) {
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
        thread_ = std::thread([this] { serve(); });
    }

    MiniServer(const MiniServer&) = delete;
    MiniServer& operator=(const MiniServer&) = delete;

    ~MiniServer() {
        stop_ = true;
        if (fd_ >= 0) {
            ::shutdown(fd_, SHUT_RDWR);
            ::close(fd_);
        }
        if (thread_.joinable()) thread_.join();
    }

    [[nodiscard]] int port() const { return port_; }

private:
    void serve() {
        while (!stop_) {
            sockaddr_in peer{};
            socklen_t len = sizeof peer;
            const int conn = ::accept(fd_, reinterpret_cast<sockaddr*>(&peer), &len);
            if (conn < 0) continue;
            std::string raw;
            char buffer[4096];
            while (!stop_) {
                const auto header_end = raw.find("\r\n\r\n");
                if (header_end != std::string::npos) {
                    std::size_t content_length = 0;
                    const auto cl = raw.find("Content-Length:");
                    if (cl != std::string::npos && cl < header_end) {
                        constexpr std::size_t prefix_len = std::strlen("Content-Length:");
                        const auto value_end = raw.find("\r\n", cl);
                        if (value_end != std::string::npos) {
                            try {
                                content_length = std::stoul(raw.substr(
                                    cl + prefix_len, value_end - (cl + prefix_len)));
                            } catch (...) {
                                content_length = 0;
                            }
                        }
                    }
                    if (raw.size() >= header_end + 4 + content_length) break;
                }
                const auto got = ::recv(conn, buffer, sizeof buffer, 0);
                if (got <= 0) break;
                raw.append(buffer, static_cast<std::size_t>(got));
            }
            auto [status, body] = responder_(raw);
            std::string response = "HTTP/1.1 " + std::to_string(status) + " Mini\r\n";
            response += "Content-Type: application/json\r\n";
            response += "Connection: close\r\n";
            response += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
            response += body;
            ::send(conn, response.data(), response.size(), MSG_NOSIGNAL);
            ::close(conn);
        }
    }

    Responder responder_;
    int fd_ = -1;
    int port_ = 0;
    std::thread thread_;
    std::atomic<bool> stop_{false};
};

void testApiLogin() {
    MBCore::FakeHttpClient fake({});
    fake.methodResponse(
        "POST", "http://x/api/v1/auth/login",
        jsonResponse(
            R"({"token":"tok-1","expires_at":1700000000,"profile":{"display_name":"Owner","actor":"me","instance":"music.example.test"}})",
            200));
    MBCore::ApiClient api(fake, "http://x", "");
    auto result = api.login("owner", "secret123");
    CHECK(result.has_value());
    if (result) {
        CHECK(result->token == "tok-1");
        CHECK(result->expires_at == "1700000000");
        CHECK(result->profile.display_name == "Owner");
        CHECK(result->profile.actor == "me");
        CHECK(result->profile.instance == "music.example.test");
    }
    CHECK(fake.requests == 1);
    CHECK(fake.last.method == "POST");
    CHECK(fake.last.url == "http://x/api/v1/auth/login");
    CHECK(fake.last.headers.contains("Content-Type"));
    CHECK(!fake.last.headers.contains("Authorization"));  // login без Bearer
    const auto body = nlohmann::json::parse(fake.last.body);
    CHECK(body.value("username", "") == "owner");
    CHECK(body.value("password", "") == "secret123");
}

void testApiLoginError() {
    MBCore::FakeHttpClient fake({});
    fake.methodResponse("POST", "http://x/api/v1/auth/login",
                        jsonResponse(R"({"error":"invalid_credentials"})", 401));
    MBCore::ApiClient api(fake, "http://x", "");
    auto result = api.login("owner", "wrong");
    CHECK(!result.has_value());
    if (!result) {
        CHECK(result.error().status == 401);
        CHECK(result.error().message.find("invalid_credentials") != std::string::npos);
    }
    CHECK(fake.requests == 1);  // POST не ретраится
}

void testApiLogout() {
    MBCore::FakeHttpClient fake({});
    fake.methodResponse("POST", "http://x/api/v1/auth/logout", jsonResponse("", 204));
    MBCore::ApiClient api(fake, "http://x", "session-token");
    auto result = api.logout();
    CHECK(result.has_value());
    CHECK(fake.requests == 1);
    CHECK(fake.last.method == "POST");
    CHECK(fake.last.url == "http://x/api/v1/auth/logout");
    CHECK(fake.last.body.empty());
    CHECK(fake.last.headers.contains("Authorization"));
    CHECK(fake.last.headers.at("Authorization") == "Bearer session-token");
}

void testApiChangePassword() {
    MBCore::FakeHttpClient fake({});
    fake.methodResponse("POST", "http://x/api/v1/auth/change-password",
                        jsonResponse(R"({"token":"new-token","expires_at":1700003600})", 200));
    MBCore::ApiClient api(fake, "http://x", "old-token");
    auto result = api.changePassword("old-secret", "new-secret");
    CHECK(result.has_value());
    if (result) {
        CHECK(result->token == "new-token");
        CHECK(result->expires_at == "1700003600");
    }
    CHECK(fake.requests == 1);
    CHECK(fake.last.method == "POST");
    CHECK(fake.last.url == "http://x/api/v1/auth/change-password");
    CHECK(fake.last.headers.at("Authorization") == "Bearer old-token");
    const auto body = nlohmann::json::parse(fake.last.body);
    CHECK(body.value("old_password", "") == "old-secret");
    CHECK(body.value("new_password", "") == "new-secret");

    // 400 invalid_password → ApiError со статусом 400.
    MBCore::FakeHttpClient bad_fake({});
    bad_fake.methodResponse("POST", "http://x/api/v1/auth/change-password",
                            jsonResponse(R"({"error":"invalid_password"})", 400));
    MBCore::ApiClient bad_api(bad_fake, "http://x", "token");
    auto bad = bad_api.changePassword("old-secret", "short");
    CHECK(!bad.has_value());
    if (!bad) {
        CHECK(bad.error().status == 400);
        CHECK(bad.error().message.find("invalid_password") != std::string::npos);
    }
    CHECK(bad_fake.requests == 1);
}

void testCapiAuth() {
    std::string last_request;
    MiniServer server([&](const std::string& request) -> std::pair<int, std::string> {
        last_request = request;
        if (request.starts_with("POST /api/v1/auth/login ")) {
            if (request.find("\"password\":\"wrong\"") != std::string::npos) {
                return {401, R"({"error":"invalid_credentials"})"};
            }
            return {200,
                    R"({"token":"capi-token","expires_at":1700000000,"profile":{"display_name":"Owner","actor":"me","instance":"music.example.test"}})"};
        }
        if (request.starts_with("POST /api/v1/auth/logout ")) return {204, ""};
        if (request.starts_with("POST /api/v1/auth/change-password ")) {
            return {200, R"({"token":"new-capi-token","expires_at":1700003600})"};
        }
        return {404, R"({"error":"not found"})"};
    });
    const std::string base = "http://127.0.0.1:" + std::to_string(server.port());
    MbcoreClient* probe = mbcoreClientCreate(base.c_str(), "");
    CHECK(probe != nullptr);
    char* err = nullptr;

    char* login = mbcoreLogin(probe, "owner", "secret123", &err);
    CHECK(login != nullptr);
    CHECK(err == nullptr);
    if (login) {
        const auto json = nlohmann::json::parse(login);
        CHECK(json.value("token", "") == "capi-token");
        CHECK(json.contains("expires_at"));
        if (json.contains("expires_at") && json["expires_at"].is_number_integer()) {
            CHECK(json["expires_at"].get<std::int64_t>() == 1700000000);
        }
        CHECK(json["profile"].value("display_name", "") == "Owner");
        mbFree(login);
    }
    CHECK(last_request.find("POST /api/v1/auth/login ") != std::string::npos);
    CHECK(last_request.find("\"username\":\"owner\"") != std::string::npos);
    CHECK(last_request.find("\"password\":\"secret123\"") != std::string::npos);
    CHECK(last_request.find("Authorization:") == std::string::npos);

    // Ошибка 401 → NULL + out_err.
    char* failed = mbcoreLogin(probe, "owner", "wrong", &err);
    CHECK(failed == nullptr);
    CHECK(err != nullptr);
    if (err) {
        CHECK(std::string(err).find("invalid_credentials") != std::string::npos);
        mbFree(err);
        err = nullptr;
    }
    mbcoreClientDestroy(probe);

    MbcoreClient* client = mbcoreClientCreate(base.c_str(), "capi-token");
    CHECK(client != nullptr);

    char* logout = mbcoreLogout(client, &err);
    CHECK(logout != nullptr);
    CHECK(err == nullptr);
    if (logout) {
        CHECK(std::string(logout) == R"({"status":"updated"})");
        mbFree(logout);
    }
    CHECK(last_request.find("POST /api/v1/auth/logout ") != std::string::npos);
    CHECK(last_request.find("Authorization: Bearer capi-token") != std::string::npos);

    char* changed = mbcoreChangePassword(client, "old-secret", "new-secret", &err);
    CHECK(changed != nullptr);
    CHECK(err == nullptr);
    if (changed) {
        const auto json = nlohmann::json::parse(changed);
        CHECK(json.value("token", "") == "new-capi-token");
        CHECK(json.contains("expires_at"));
        mbFree(changed);
    }
    CHECK(last_request.find("POST /api/v1/auth/change-password ") != std::string::npos);
    CHECK(last_request.find("Authorization: Bearer capi-token") != std::string::npos);
    CHECK(last_request.find("\"old_password\":\"old-secret\"") != std::string::npos);
    CHECK(last_request.find("\"new_password\":\"new-secret\"") != std::string::npos);

    // NULL-аргументы → NULL + out_err.
    CHECK(mbcoreLogin(client, nullptr, "secret", &err) == nullptr);
    CHECK(err != nullptr);
    if (err) {
        mbFree(err);
        err = nullptr;
    }
    CHECK(mbcoreChangePassword(client, "old", nullptr, &err) == nullptr);
    CHECK(err != nullptr);
    if (err) mbFree(err);

    mbcoreClientDestroy(client);
}

}  // namespace

int main() {
    testApiLogin();
    testApiLoginError();
    testApiLogout();
    testApiChangePassword();
    testCapiAuth();

    if (g_failures == 0) {
        std::cout << "mbcore-auth-tests: all checks passed\n";
        return 0;
    }
    std::cerr << "mbcore-auth-tests: " << g_failures << " check(s) failed\n";
    return 1;
}
