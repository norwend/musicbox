// mb-auth-tests: AUTH-1/2/3/4/5/9 — KDF, схема users/sessions, login/logout/
// change-password и Bearer-гейт через loopback HTTP.
//
// HTTP-сервер запускается в дочернем процессе (fork) на том же loopback-порту;
// это позволяет штатно остановить его в конце теста и не трогать production-API.

#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

import std;
import mb.auth;
import mb.core;
import mb.db;
import mb.http;
import mb.jobs;
import mb.plugins;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                     \
    do {                                                                                \
        if (!(cond)) {                                                                  \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK " #cond " failed\n";  \
            ++g_failures;                                                               \
        }                                                                               \
    } while (false)

struct HttpResult {
    int status = 0;
    std::string body;
};

HttpResult request(int port, const std::string& method, const std::string& path,
                   const std::string& bearer = {}, const std::string& body = {}) {
    HttpResult result;
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return result;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        ::close(fd);
        return result;
    }
    std::string raw = method + " " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n";
    raw += "Connection: close\r\n";
    if (!body.empty() || method == "POST" || method == "PATCH") {
        raw += "Content-Type: application/json\r\n";
        raw += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    }
    if (!bearer.empty()) raw += "Authorization: Bearer " + bearer + "\r\n";
    raw += "\r\n";
    raw += body;
    std::size_t sent = 0;
    while (sent < raw.size()) {
        const auto n = ::send(fd, raw.data() + sent, raw.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) break;
        sent += static_cast<std::size_t>(n);
    }
    std::string response;
    char buffer[8192];
    for (;;) {
        const auto n = ::recv(fd, buffer, sizeof buffer, 0);
        if (n <= 0) break;
        response.append(buffer, static_cast<std::size_t>(n));
    }
    ::close(fd);
    const auto line_end = response.find("\r\n");
    if (line_end == std::string::npos) return result;
    const auto first = response.substr(0, line_end);
    const auto space = first.find(' ');
    if (space == std::string::npos || space + 3 >= first.size()) return result;
    try {
        result.status = std::stoi(first.substr(space + 1, 3));
    } catch (const std::exception&) {
        return result;
    }
    const auto body_start = response.find("\r\n\r\n");
    if (body_start != std::string::npos) result.body = response.substr(body_start + 4);
    return result;
}

int pickPort() {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return 0;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        ::close(fd);
        return 0;
    }
    socklen_t len = sizeof addr;
    ::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len);
    const int port = ntohs(addr.sin_port);
    ::close(fd);
    return port;
}

bool waitForServer(int port) {
    for (int attempt = 0; attempt < 100; ++attempt) {
        const auto health = request(port, "GET", "/api/v1/healthz");
        if (health.status == 200) return true;
        ::usleep(50 * 1000);
    }
    return false;
}

struct ChildServer {
    pid_t pid = -1;

    ChildServer() = default;
    ChildServer(const ChildServer&) = delete;
    ChildServer& operator=(const ChildServer&) = delete;

    ~ChildServer() {
        if (pid > 0) {
            ::kill(pid, SIGTERM);
            int status = 0;
            ::waitpid(pid, &status, 0);
            pid = -1;
        }
    }
};

// Запускает сервер в дочернем процессе; возвращает pid (0 в потомке не бывает).
pid_t startServer(const Mb::Config& cfg, const std::filesystem::path& db_path,
                  const std::filesystem::path& plugins_dir) {
    std::fflush(nullptr);
    const pid_t pid = ::fork();
    if (pid != 0) return pid;
    try {
        Mb::Db child_db(db_path);
        Mb::PluginHost plugins(child_db, plugins_dir);
        Mb::JobStore jobs(child_db);
        Mb::runHttpServer(cfg, child_db, plugins, jobs);
    } catch (const std::exception& e) {
        std::cerr << "test auth server fatal: " << e.what() << '\n';
    }
    std::_Exit(1);
}

std::string jsonField(const HttpResult& result, const char* key) {
    try {
        const auto json = nlohmann::json::parse(result.body);
        if (json.contains(key) && json[key].is_string()) return json[key].get<std::string>();
    } catch (const std::exception&) {
        // не JSON/нет поля
    }
    return {};
}

std::string errorField(const HttpResult& result) {
    try {
        const auto json = nlohmann::json::parse(result.body);
        if (json.contains("error") && json["error"].is_string()) {
            return json["error"].get<std::string>();
        }
    } catch (const std::exception&) {
        // не JSON
    }
    return {};
}

void testKdf() {
    const std::string password = "correct horse battery staple";
    const auto argon = Mb::Auth::hashPassword(password);
    CHECK(argon.starts_with("argon2id$m=65536,t=3,p=1$"));
    CHECK(Mb::Auth::verifyPassword(password, argon));
    CHECK(!Mb::Auth::verifyPassword("wrong password", argon));
    // Соль свежая при каждой установке.
    CHECK(Mb::Auth::hashPassword(password) != argon);

    const auto scrypt = Mb::Auth::hashPassword(password, true);
    CHECK(scrypt.starts_with("scrypt$N=32768,r=8,p=1$"));
    CHECK(Mb::Auth::verifyPassword(password, scrypt));
    CHECK(!Mb::Auth::verifyPassword("wrong password", scrypt));

    CHECK(Mb::Auth::validNewPassword("12345678"));
    CHECK(!Mb::Auth::validNewPassword("1234567"));
    CHECK(Mb::Auth::validNewPassword(std::string(128, 'x')));
    CHECK(!Mb::Auth::validNewPassword(std::string(129, 'x')));
    // Длина считается в символах UTF-8.
    CHECK(Mb::Auth::validNewPassword("пароль123"));
}

void testHttpAuth(int port, Mb::Db& database, const Mb::Config& cfg) {
    // AUTH-4: без настроенного пароля login → 503.
    auto response = request(port, "POST", "/api/v1/auth/login", {},
                            R"({"username":"owner","password":"secret123"})");
    CHECK(response.status == 503);
    CHECK(errorField(response) == "auth_not_configured");

    // AUTH-followup (2026-12-16): change-password без настроенного пользователя → 503.
    response = request(port, "POST", "/api/v1/auth/change-password", "musicbox-dev",
                       R"({"old_password":"secret123","new_password":"newsecret456"})");
    CHECK(response.status == 503);
    CHECK(errorField(response) == "auth_not_configured");

    // AUTH-5: configureOwner создаёт пользователя и хэш.
    CHECK(Mb::Auth::configureOwner(database, cfg));
    const auto user = database.userByUsername("owner");
    CHECK(user.has_value());
    if (user) {
        CHECK(!user->password_hash.empty());
        CHECK(user->password_hash.starts_with("argon2id$"));
        CHECK(user->password_hash.find("secret123") == std::string::npos);
    }

    // AUTH-4: неверные креды и валидация запроса.
    response = request(port, "POST", "/api/v1/auth/login", {},
                       R"({"username":"owner","password":"wrong"})");
    CHECK(response.status == 401);
    CHECK(errorField(response) == "invalid_credentials");

    response = request(port, "POST", "/api/v1/auth/login", {}, R"({"username":"owner"})");
    CHECK(response.status == 400);
    CHECK(errorField(response) == "invalid_request");

    response = request(port, "POST", "/api/v1/auth/login", {},
                       R"({"username":"","password":"secret123"})");
    CHECK(response.status == 400);
    CHECK(errorField(response) == "invalid_request");

    // AUTH-followup: пустые/пробельные username или password → 400 invalid_request.
    response = request(port, "POST", "/api/v1/auth/login", {},
                       R"({"username":"owner","password":""})");
    CHECK(response.status == 400);
    CHECK(errorField(response) == "invalid_request");
    response = request(port, "POST", "/api/v1/auth/login", {},
                       R"({"username":"   ","password":"secret123"})");
    CHECK(response.status == 400);
    CHECK(errorField(response) == "invalid_request");
    response = request(port, "POST", "/api/v1/auth/login", {},
                       R"({"username":"owner","password":"   "})");
    CHECK(response.status == 400);
    CHECK(errorField(response) == "invalid_request");

    response = request(port, "POST", "/api/v1/auth/login", {},
                       R"({"username":123,"password":"secret123"})");
    CHECK(response.status == 400);
    CHECK(errorField(response) == "invalid_request");

    // AUTH-A: login с верными креденшелами → токен и профиль.
    response = request(port, "POST", "/api/v1/auth/login", {},
                       R"({"username":"owner","password":"secret123"})");
    CHECK(response.status == 200);
    const auto first_token = jsonField(response, "token");
    CHECK(!first_token.empty());
    try {
        const auto json = nlohmann::json::parse(response.body);
        CHECK(json.contains("expires_at"));
        if (json.contains("expires_at") && json["expires_at"].is_number_integer()) {
            const auto expires_at = json["expires_at"].get<std::int64_t>();
            const auto now = Mb::Auth::nowUnix();
            CHECK(expires_at > now + 29LL * 24 * 60 * 60);
            CHECK(expires_at <= now + 31LL * 24 * 60 * 60);
        }
        CHECK(json.contains("profile"));
        if (json.contains("profile")) {
            CHECK(json["profile"].value("display_name", "") == "owner");
            CHECK(json["profile"].value("actor", "") == "owner");
            CHECK(json["profile"].value("instance", "") == "music.example.test");
        }
    } catch (const std::exception& e) {
        CHECK(false);
        std::cerr << "login response is not JSON: " << e.what() << '\n';
    }

    // AUTH-B: сессионный токен работает на существующих Bearer-маршрутах.
    response = request(port, "GET", "/api/v1/library/albums", first_token);
    CHECK(response.status == 200);
    response = request(port, "GET", "/api/v1/profile", first_token);
    CHECK(response.status == 200);

    // AUTH-3: коды ошибок Bearer-гейта.
    response = request(port, "GET", "/api/v1/library/albums");
    CHECK(response.status == 401);
    CHECK(errorField(response) == "missing_token");
    response = request(port, "GET", "/api/v1/library/albums", "garbage-token");
    CHECK(response.status == 401);
    CHECK(errorField(response) == "invalid_token");

    // AUTH-C: logout отзывает сессию; bootstrap-токен продолжает работать.
    response = request(port, "POST", "/api/v1/auth/logout", first_token);
    CHECK(response.status == 204);
    response = request(port, "GET", "/api/v1/library/albums", first_token);
    CHECK(response.status == 401);
    CHECK(errorField(response) == "invalid_token");
    response = request(port, "POST", "/api/v1/auth/logout", "musicbox-dev");
    CHECK(response.status == 204);
    response = request(port, "GET", "/api/v1/library/albums", "musicbox-dev");
    CHECK(response.status == 200);

    // AUTH-D: change-password.
    response = request(port, "POST", "/api/v1/auth/login", {},
                       R"({"username":"owner","password":"secret123"})");
    CHECK(response.status == 200);
    const auto session_a = jsonField(response, "token");
    CHECK(!session_a.empty());
    response = request(port, "POST", "/api/v1/auth/login", {},
                       R"({"username":"owner","password":"secret123"})");
    CHECK(response.status == 200);
    const auto session_b = jsonField(response, "token");
    CHECK(!session_b.empty());

    // Старый пароль неверен → 401, сессия остаётся.
    response = request(port, "POST", "/api/v1/auth/change-password", session_a,
                       R"({"old_password":"wrong","new_password":"newsecret456"})");
    CHECK(response.status == 401);
    CHECK(errorField(response) == "invalid_credentials");
    response = request(port, "GET", "/api/v1/library/albums", session_a);
    CHECK(response.status == 200);

    // Короткий новый пароль → 400 invalid_password, сессия остаётся.
    response = request(port, "POST", "/api/v1/auth/change-password", session_a,
                       R"({"old_password":"secret123","new_password":"short"})");
    CHECK(response.status == 400);
    CHECK(errorField(response) == "invalid_password");
    response = request(port, "GET", "/api/v1/library/albums", session_a);
    CHECK(response.status == 200);

    // Отсутствуют поля → 400 invalid_request.
    response = request(port, "POST", "/api/v1/auth/change-password", session_a,
                       R"({"old_password":"secret123"})");
    CHECK(response.status == 400);
    CHECK(errorField(response) == "invalid_request");

    // Успешная смена: новый токен; все прежние сессии отозваны (включая текущую).
    response = request(port, "POST", "/api/v1/auth/change-password", session_a,
                       R"({"old_password":"secret123","new_password":"newsecret456"})");
    CHECK(response.status == 200);
    const auto new_token = jsonField(response, "token");
    CHECK(!new_token.empty());
    CHECK(new_token != session_a);
    try {
        const auto json = nlohmann::json::parse(response.body);
        CHECK(json.contains("expires_at"));
        CHECK(!json.contains("profile"));
    } catch (const std::exception&) {
        CHECK(false);
    }
    response = request(port, "GET", "/api/v1/library/albums", session_a);
    CHECK(response.status == 401);
    CHECK(errorField(response) == "invalid_token");
    response = request(port, "GET", "/api/v1/library/albums", session_b);
    CHECK(response.status == 401);
    CHECK(errorField(response) == "invalid_token");
    response = request(port, "GET", "/api/v1/library/albums", new_token);
    CHECK(response.status == 200);

    // Логин старым паролем больше не работает, новым — работает.
    response = request(port, "POST", "/api/v1/auth/login", {},
                       R"({"username":"owner","password":"secret123"})");
    CHECK(response.status == 401);
    response = request(port, "POST", "/api/v1/auth/login", {},
                       R"({"username":"owner","password":"newsecret456"})");
    CHECK(response.status == 200);

    // AUTH-3: просроченная сессия → 401 session_expired.
    const auto owner = database.userByUsername("owner");
    CHECK(owner.has_value());
    if (owner) {
        const auto expired_token = Mb::Auth::generateToken();
        database.createSession(owner->id, Mb::Auth::tokenHash(expired_token),
                               Mb::Auth::nowUnix() - 10);
        response = request(port, "GET", "/api/v1/library/albums", expired_token);
        CHECK(response.status == 401);
        CHECK(errorField(response) == "session_expired");
    }

    // AUTH-3: bootstrap валиден всегда (в т.ч. после change-password).
    response = request(port, "GET", "/api/v1/library/albums", "musicbox-dev");
    CHECK(response.status == 200);

    // AUTH-5: без --password, но с существующим пользователем — login разрешён.
    Mb::Config no_password = cfg;
    no_password.password.reset();
    CHECK(Mb::Auth::configureOwner(database, no_password));
}

}  // namespace

int main() {
    testKdf();

    std::error_code ec;
    auto dir = std::filesystem::temp_directory_path(ec);
    if (ec) dir = std::filesystem::current_path();
    dir /= "mb-auth-tests-" +
           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir / "plugins", ec);
    const auto db_path = dir / "auth.sqlite";

    {
        Mb::Db database(db_path);
        Mb::Config cfg;
        cfg.host = "127.0.0.1";
        cfg.port = static_cast<std::uint16_t>(pickPort());
        cfg.token = "musicbox-dev";
        cfg.username = "owner";
        cfg.actor_name = "owner";
        cfg.instance_host = "music.example.test";
        cfg.password = "secret123";
        CHECK(cfg.port != 0);

        // Без --password и без пользователя login невозможен (AUTH-5 warning-условие).
        Mb::Config no_password = cfg;
        no_password.password.reset();
        CHECK(!Mb::Auth::configureOwner(database, no_password));

        ChildServer server;
        server.pid = startServer(cfg, db_path, dir / "plugins");
        CHECK(server.pid > 0);
        if (waitForServer(cfg.port)) {
            testHttpAuth(cfg.port, database, cfg);
        } else {
            CHECK(false);
            std::cerr << "auth test server did not start\n";
        }
    }

    std::filesystem::remove_all(dir, ec);

    if (g_failures == 0) {
        std::cout << "mb-auth-tests: all checks passed\n";
        return 0;
    }
    std::cerr << "mb-auth-tests: " << g_failures << " check(s) failed\n";
    return 1;
}
