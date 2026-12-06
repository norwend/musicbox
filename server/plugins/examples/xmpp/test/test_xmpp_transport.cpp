/* test_xmpp_transport.cpp — самотест реального XMPP-транспорта без внешнего сервера.
 *
 * Сам тест .so не грузит: он поднимает mock-XMPP на 127.0.0.1:0, пишет декларативный
 * tests.txt (configure + notify) и запускает общий SDK-харнесс `mb_harness`, который
 * загружает собранный libxmpp_addon.so. Загрузка .so — только в mb_harness и ядре
 * (MOD-3-2); сам тест работает через процесс харнесса.
 *
 * Проверяется:
 *   1) полный handshake и корректный base64 в <auth mechanism='PLAIN'>;
 *   2) resource bind с <jid> в ответе;
 *   3) <presence/> (available) + presence с <tune> (XEP-0118), xml-экранирование;
 *   4) ошибка подключения → harness завершается кодом != 0, в выводе err с префиксом "xmpp:";
 *   5) лог-режим без кредов — stanza в лог, без сети.
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace {

/* --- сокеты для mock-сервера ------------------------------------------------ */

void sendAll(int fd, const std::string& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += static_cast<std::size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        throw std::runtime_error(std::string("mock: send failed (") +
                                 std::strerror(errno) + ")");
    }
}

/* Читает до marker включительно и вырезает прочитанное из buffer. */
std::string readUntil(int fd, std::string& buffer, const std::string& marker, int timeout_ms) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (true) {
        const auto position = buffer.find(marker);
        if (position != std::string::npos) {
            std::string result = buffer.substr(0, position + marker.size());
            buffer.erase(0, position + marker.size());
            return result;
        }
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                              deadline - std::chrono::steady_clock::now())
                              .count();
        if (left <= 0) throw std::runtime_error("mock: timeout waiting for " + marker);
        pollfd p{fd, POLLIN, 0};
        int rc = 0;
        do {
            rc = ::poll(&p, 1, static_cast<int>(left));
        } while (rc < 0 && errno == EINTR);
        if (rc == 0) throw std::runtime_error("mock: timeout waiting for " + marker);
        if (rc < 0) {
            throw std::runtime_error(std::string("mock: poll failed (") +
                                     std::strerror(errno) + ")");
        }
        char chunk[4096];
        ssize_t n = 0;
        do {
            n = ::recv(fd, chunk, sizeof chunk, 0);
        } while (n < 0 && errno == EINTR);
        if (n > 0) {
            buffer.append(chunk, static_cast<std::size_t>(n));
        } else if (n == 0) {
            throw std::runtime_error("mock: client closed connection");
        } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
            throw std::runtime_error(std::string("mock: recv failed (") +
                                     std::strerror(errno) + ")");
        }
    }
}

/* base64-декодер только для проверки SASL PLAIN в mock-сервере. */
std::string base64Decode(const std::string& text) {
    auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::string out;
    unsigned accumulator = 0;
    int bits = 0;
    for (const char c : text) {
        if (c == '=') break;
        const int digit = value(c);
        if (digit < 0) continue;
        accumulator = (accumulator << 6U) | static_cast<unsigned>(digit);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((accumulator >> bits) & 0xFFU));
        }
    }
    return out;
}

/* --- mock-XMPP: один клиент, минимальный RFC 6120-сценарий ------------------- */

class MockServer {
public:
    MockServer() = default;
    ~MockServer() { join(); }

    MockServer(const MockServer&) = delete;
    MockServer& operator=(const MockServer&) = delete;

    void start() {
        listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listen_fd_ < 0) {
            throw std::runtime_error(std::string("mock: socket failed (") +
                                     std::strerror(errno) + ")");
        }
        int reuse = 1;
        ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof reuse);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(0);
        if (::bind(listen_fd_, reinterpret_cast<const sockaddr*>(&address), sizeof address) <
            0) {
            throw std::runtime_error(std::string("mock: bind failed (") +
                                     std::strerror(errno) + ")");
        }
        if (::listen(listen_fd_, 1) < 0) {
            throw std::runtime_error(std::string("mock: listen failed (") +
                                     std::strerror(errno) + ")");
        }
        socklen_t length = sizeof address;
        if (::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&address), &length) < 0) {
            throw std::runtime_error(std::string("mock: getsockname failed (") +
                                     std::strerror(errno) + ")");
        }
        port_ = ntohs(address.sin_port);
        thread_ = std::thread([this] { run(); });
    }

    void join() {
        if (thread_.joinable()) thread_.join();
        if (listen_fd_ >= 0) {
            ::close(listen_fd_);
            listen_fd_ = -1;
        }
    }

    std::uint16_t port() const { return port_; }

    bool auth_ok = false;
    bool bind_ok = false;
    bool tune_ok = false;
    std::string error;

private:
    void run() {
        int fd = -1;
        try {
            // Ждём клиента не бесконечно: при ошибке загрузки/configure тест не зависнет.
            pollfd p{listen_fd_, POLLIN, 0};
            int rc = 0;
            do {
                rc = ::poll(&p, 1, 5000);
            } while (rc < 0 && errno == EINTR);
            if (rc <= 0) {
                throw std::runtime_error(rc == 0 ? "mock: no client connected"
                                                 : "mock: accept poll failed");
            }
            fd = ::accept(listen_fd_, nullptr, nullptr);
            if (fd < 0) {
                throw std::runtime_error(std::string("mock: accept failed (") +
                                         std::strerror(errno) + ")");
            }
            timeval timeout{5, 0};
            ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
            ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
            runSession(fd);
            ::close(fd);
            fd = -1;
        } catch (const std::exception& exception) {
            error = exception.what();
        }
    }

    void runSession(int fd) {
        std::string buffer;

        // 1. Заголовок стрима клиента.
        const std::string header = readUntil(fd, buffer, ">", 5000);
        if (header.find("<stream:stream") == std::string::npos) {
            throw std::runtime_error("mock: client did not open stream: " + header);
        }
        sendAll(fd,
                "<stream:stream xmlns='jabber:client' "
                "xmlns:stream='http://etherx.jabber.org/streams' id='mock1' "
                "from='localhost' version='1.0'>"
                "<stream:features><mechanisms "
                "xmlns='urn:ietf:params:xml:ns:xmpp-sasl'>"
                "<mechanism>PLAIN</mechanism></mechanisms></stream:features>");

        // 2. SASL PLAIN: payload = \0localpart\0password.
        const std::string auth = readUntil(fd, buffer, "</auth>", 5000);
        const auto auth_open = auth.find("<auth");
        const auto auth_gt = auth_open == std::string::npos ? std::string::npos
                                                            : auth.find('>', auth_open);
        const auto auth_gt_end = auth.find("</auth>", auth_gt == std::string::npos ? 0 : auth_gt);
        if (auth_gt == std::string::npos || auth_gt_end == std::string::npos) {
            throw std::runtime_error("mock: malformed <auth>: " + auth);
        }
        const std::string payload = auth.substr(auth_gt + 1, auth_gt_end - auth_gt - 1);
        std::string expected;
        expected.push_back('\0');
        expected += "tester";
        expected.push_back('\0');
        expected += "secret";
        auth_ok = base64Decode(payload) == expected;
        if (!auth_ok) throw std::runtime_error("mock: bad SASL PLAIN payload");
        if (auth.find("mechanism='PLAIN'") == std::string::npos) {
            throw std::runtime_error("mock: auth without mechanism='PLAIN'");
        }
        sendAll(fd, "<success xmlns='urn:ietf:params:xml:ns:xmpp-sasl'/>");

        // 3. Клиент открывает новый стрим; отдаём features с bind.
        const std::string header2 = readUntil(fd, buffer, ">", 5000);
        if (header2.find("<stream:stream") == std::string::npos) {
            throw std::runtime_error("mock: client did not restart stream");
        }
        sendAll(fd,
                "<stream:stream xmlns='jabber:client' "
                "xmlns:stream='http://etherx.jabber.org/streams' id='mock2' "
                "from='localhost' version='1.0'>"
                "<stream:features><bind "
                "xmlns='urn:ietf:params:xml:ns:xmpp-bind'/></stream:features>");

        // 4. Resource bind.
        const std::string bind = readUntil(fd, buffer, "</iq>", 5000);
        bind_ok = bind.find("id='bind1'") != std::string::npos &&
                  bind.find("urn:ietf:params:xml:ns:xmpp-bind") != std::string::npos;
        if (!bind_ok) throw std::runtime_error("mock: bad bind iq: " + bind);
        sendAll(fd,
                "<iq type='result' id='bind1'><bind "
                "xmlns='urn:ietf:params:xml:ns:xmpp-bind'>"
                "<jid>tester@localhost/musicbox</jid></bind></iq>");

        // 5. available presence + presence с tune (XEP-0118).
        const std::string presence = readUntil(fd, buffer, "</presence>", 5000);
        tune_ok = presence.find("<presence/>") != std::string::npos &&
                  presence.find("<tune xmlns='http://jabber.org/protocol/tune'>") !=
                      std::string::npos &&
                  presence.find("<artist>Test &amp; Artist</artist>") !=
                      std::string::npos &&
                  presence.find("<title>Alpha</title>") != std::string::npos;
        if (!tune_ok) throw std::runtime_error("mock: bad tune presence: " + presence);

        // 6. Закрытие стрима.
        readUntil(fd, buffer, "</stream:stream>", 5000);
    }

    int listen_fd_ = -1;
    std::uint16_t port_ = 0;
    std::thread thread_;
};


/* --- запуск общего SDK-харнесса -------------------------------------------- */

struct HarnessRun {
    int exit_code{-1};
    std::string output;
};

/* Пишет декларативный tests.txt и гоняет `mb_harness <addon.so> <tests.txt>`,
   собирая stdout+stderr и код возврата (формат tests.txt — как у харнесса). */
HarnessRun runHarness(const std::string& harness, const std::string& addon,
                      const std::string& tag, const std::string& tests) {
    const std::string tests_path = "xmpp-selftest-" + tag + ".tests";
    FILE* file = std::fopen(tests_path.c_str(), "w");
    if (file == nullptr) throw std::runtime_error("cannot write " + tests_path);
    std::fputs(tests.c_str(), file);
    std::fclose(file);

    const std::string command =
        "\"" + harness + "\" \"" + addon + "\" \"" + tests_path + "\" 2>&1";
    FILE* pipe = ::popen(command.c_str(), "r");
    if (pipe == nullptr) throw std::runtime_error("popen failed: " + command);
    std::string output;
    char buffer[4096];
    while (std::fgets(buffer, sizeof buffer, pipe) != nullptr) output += buffer;
    const int status = ::pclose(pipe);
    std::remove(tests_path.c_str());

    HarnessRun run;
    run.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    run.output = std::move(output);
    return run;
}

/* --- тест ------------------------------------------------------------------- */

int run(int argc, char** argv) {
    const std::string addon = argc > 1 ? argv[1] : "libxmpp_addon.so";
    const std::string harness = argc > 2 ? argv[2] : "mb_harness";
    int failures = 0;
    const auto check = [&failures](bool condition, const std::string& message) {
        if (!condition) {
            std::fprintf(stderr, "FAIL: %s\n", message.c_str());
            ++failures;
        }
    };
    const std::string event =
        R"({"type":"listen","activity":{"object":{"name":"Alpha","artist_credit":[{"name":"Test & Artist"}]}}})";

    // 1. Успешный транспорт: mock-XMPP + harness (configure + notify).
    MockServer server;
    server.start();
    const std::string config = "{\"jid\":\"tester@localhost\",\"password\":\"secret\"," +
                               std::string("\"host\":\"127.0.0.1\",\"port\":") +
                               std::to_string(server.port()) + "}";
    const HarnessRun success = runHarness(
        harness, addon, "success",
        "configure\t" + config + "\nnotify\t" + event + "\n");
    server.join();

    check(success.exit_code == 0, "harness failed (success): " + success.output);
    check(success.output.find("xmpp: sent tune for Alpha") != std::string::npos,
          "harness output has no 'xmpp: sent tune for Alpha'");
    check(server.error.empty(), "mock server error: " + server.error);
    check(server.auth_ok, "SASL PLAIN payload was not \\0tester\\0secret");
    check(server.bind_ok, "resource bind iq was wrong");
    check(server.tune_ok, "presence tune was wrong (available/tune/escaping)");

    // 2. Ошибка соединения: недоступный порт → harness падает, err с префиксом "xmpp:".
    const HarnessRun failed = runHarness(
        harness, addon, "error",
        "configure\t{\"jid\":\"tester@localhost\",\"password\":\"secret\",\"host\":\"127.0.0.1\",\"port\":1}\n"
        "notify\t" + event + "\n");
    check(failed.exit_code != 0, "harness should fail for unreachable port");
    check(failed.output.find("xmpp:") != std::string::npos,
          "error text does not contain 'xmpp:': " + failed.output);

    // 3. Лог-режим без кредов: stanza в лог, без сети, успех.
    const HarnessRun logged = runHarness(
        harness, addon, "logmode",
        "configure\t{\"jid\":\"\",\"password\":\"\"}\nnotify\t" + event + "\n");
    check(logged.exit_code == 0, "harness failed (log mode): " + logged.output);
    check(logged.output.find("xmpp tune:") != std::string::npos,
          "log mode does not contain 'xmpp tune:'");
    check(logged.output.find("<title>Alpha</title>") != std::string::npos,
          "log mode stanza does not contain <title>Alpha</title>");

    if (failures != 0) {
        std::fprintf(stderr, "--- success (exit %d) ---\n%s", success.exit_code,
                     success.output.c_str());
        std::fprintf(stderr, "--- error (exit %d) ---\n%s", failed.exit_code,
                     failed.output.c_str());
        std::fprintf(stderr, "--- logmode (exit %d) ---\n%s", logged.exit_code,
                     logged.output.c_str());
    } else {
        std::printf("xmpp transport self-test OK\n");
    }
    return failures == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& exception) {
        std::fprintf(stderr, "FAIL: %s\n", exception.what());
        return 1;
    }
}
