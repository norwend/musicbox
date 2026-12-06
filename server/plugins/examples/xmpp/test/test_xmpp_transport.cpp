/* test_xmpp_transport.cpp — самотест реального XMPP-транспорта без внешнего сервера.
 *
 * В потоке поднимается mock-XMPP на 127.0.0.1:0 (stream → SASL PLAIN → bind →
 * presence tune), main dlopen-ит собранный build/libxmpp_addon.so, передаёт креды
 * через configure() и гоняет notify. Проверяются:
 *   1) полный handshake и корректный base64 в <auth mechanism='PLAIN'>;
 *   2) resource bind с <jid> в ответе;
 *   3) <presence/> (available) + presence с <tune> (XEP-0118), xml-экранирование;
 *   4) ошибка подключения → rc != 0 и err с префиксом "xmpp:";
 *   5) лог-режим без кредов — stanza в лог, без сети.
 *
 * ABI-структуры ниже — локальная POD-копия mb.plugin (v1): тесту не нужны модули,
 * достаточно раскладки указателей (мост dlopen-ит настоящий .so).
 */
#include <arpa/inet.h>
#include <dlfcn.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace {

/* --- POD-копия ABI mb.plugin v1 (порядок полей обязан совпадать) ------------ */

struct TestContext;
using HttpGetFn =
    int (*)(TestContext*, const char*, const char*, char**, std::size_t*, int*, char**);
using HttpRequestFn = int (*)(TestContext*, const char*, const char*, const char*, const char*,
                              std::size_t, int, char**, std::size_t*, int*, char**);
struct TestContext {
    void* user_data;
    HttpGetFn httpGet;
    HttpRequestFn httpRequest;
    void (*log)(TestContext*, int, const char*);
    int (*jsonEmit)(TestContext*, const char*);
    const char* (*getParam)(TestContext*, const char*);
};

struct TestOps {
    int (*metadataSearch)(TestContext*, const char*, char**, char**);
    int (*metadataFetch)(TestContext*, const char*, char**, char**);
    int (*importSubmit)(TestContext*, const char*, const char*, char**, char**);
    int (*scrobble)(TestContext*, const char*, char**);
    int (*recommend)(TestContext*, const char*, char**, char**);
    int (*notify)(TestContext*, const char*, char**);
};

struct TestPlugin {
    const char* (*manifestJson)();
    int (*init)(TestContext*);
    int (*configure)(TestContext*, const char*);
    void (*shutdown)(TestContext*);
    TestOps ops;
};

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
            // Ждём клиента не бесконечно: при ошибке dlopen/configure тест не зависнет.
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

/* --- тест ------------------------------------------------------------------- */

struct NotifyResult {
    int rc = -1;
    std::string err;
};

int run(int argc, char** argv) {
    const std::string library = argc > 1 ? argv[1] : "build/libxmpp_addon.so";
    int failures = 0;
    const auto check = [&failures](bool condition, const std::string& message) {
        if (!condition) {
            std::fprintf(stderr, "FAIL: %s\n", message.c_str());
            ++failures;
        }
    };

    void* handle = ::dlopen(library.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        std::fprintf(stderr, "FAIL: dlopen %s: %s\n", library.c_str(), ::dlerror());
        return 1;
    }
    const auto entry =
        reinterpret_cast<const TestPlugin* (*)()>(::dlsym(handle, "mbPluginEntry"));
    if (!entry) {
        std::fprintf(stderr, "FAIL: dlsym mbPluginEntry: %s\n", ::dlerror());
        ::dlclose(handle);
        return 1;
    }
    const TestPlugin* plugin = entry();
    if (!plugin || !plugin->init || !plugin->configure || !plugin->ops.notify) {
        std::fprintf(stderr, "FAIL: incomplete plugin vtable\n");
        ::dlclose(handle);
        return 1;
    }

    MockServer server;
    server.start();

    std::string logs;
    auto log_callback = [](TestContext* context, int level, const char* message) {
        auto* out = static_cast<std::string*>(context->user_data);
        *out += "[" + std::to_string(level) + "] " + (message ? message : "") + "\n";
    };
    auto http_get = [](TestContext*, const char*, const char*, char**, std::size_t*, int*,
                       char**) { return -1; };
    // ABI v1: httpRequest появился после httpGet — поле обязано быть на своём месте.
    auto http_request = [](TestContext*, const char*, const char*, const char*, const char*,
                           std::size_t, int, char**, std::size_t*, int*, char**) { return -1; };
    auto json_emit = [](TestContext*, const char*) { return 0; };
    auto get_param = [](TestContext*, const char*) -> const char* { return nullptr; };
    TestContext context{&logs, http_get, http_request, log_callback, json_emit, get_param};

    const auto notify = [&](const std::string& event_json) {
        char* err = nullptr;
        NotifyResult result;
        result.rc = plugin->ops.notify(&context, event_json.c_str(), &err);
        if (err) {
            result.err = err;
            std::free(err);
        }
        return result;
    };

    check(plugin->init(&context) == 0, "init failed");

    // 1. Успешный транспорт: креды из configure(), event — обычный listen.
    const std::string config = "{\"jid\":\"tester@localhost\",\"password\":\"secret\"," +
                               std::string("\"host\":\"127.0.0.1\",\"port\":") +
                               std::to_string(server.port()) + "}";
    check(plugin->configure(&context, config.c_str()) == 0, "configure failed");

    const std::string event =
        R"({"type":"listen","activity":{"object":{"name":"Alpha","artist_credit":[{"name":"Test & Artist"}]}}})";
    const NotifyResult sent = notify(event);
    server.join();

    check(sent.rc == 0, "notify with creds returned rc=" + std::to_string(sent.rc) +
                            " err=" + sent.err);
    check(sent.err.empty(), "notify with creds returned err: " + sent.err);
    check(logs.find("xmpp: sent tune for Alpha") != std::string::npos,
          "log does not contain 'xmpp: sent tune for Alpha'");
    check(server.error.empty(), "mock server error: " + server.error);
    check(server.auth_ok, "SASL PLAIN payload was not \\0tester\\0secret");
    check(server.bind_ok, "resource bind iq was wrong");
    check(server.tune_ok, "presence tune was wrong (available/tune/escaping)");

    // 2. Ошибка соединения: недоступный порт → rc != 0 и err с префиксом "xmpp:".
    logs.clear();
    check(plugin->configure(
              &context, R"({"jid":"tester@localhost","password":"secret","host":"127.0.0.1","port":1})") ==
              0,
          "configure (bad port) failed");
    const NotifyResult failed = notify(event);
    check(failed.rc != 0, "notify to unreachable port should fail");
    check(failed.err.rfind("xmpp:", 0) == 0, "error does not start with 'xmpp:': " + failed.err);

    // 3. Лог-режим без кредов: stanza в лог, без сети, успех.
    logs.clear();
    check(plugin->configure(&context, R"({"jid":"","password":""})") == 0,
          "configure (log mode) failed");
    const NotifyResult logged = notify(event);
    check(logged.rc == 0, "notify without creds should succeed (log mode)");
    check(logs.find("xmpp tune:") != std::string::npos,
          "log mode does not contain 'xmpp tune:'");
    check(logs.find("<title>Alpha</title>") != std::string::npos,
          "log mode stanza does not contain <title>Alpha</title>");

    if (failures != 0) {
        std::fprintf(stderr, "--- logs ---\n%s", logs.c_str());
    } else {
        std::printf("xmpp transport self-test OK\n");
    }
    ::dlclose(handle);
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
