/* mb.http_impl.cpp — точка сборки HTTP-модуля: соединение, WS-шина и
 * диспетчеризация маршрутов.
 *
 * Реализации групп маршрутов — в mb.http_core_impl.cpp, mb.http_media_impl.cpp и
 * mb.http_federation_impl.cpp; общие помощники — в партиции mb.http:shared.
 * Boost.Beast живёт в implementation units: интерфейс модуля остаётся тонким.
 */

module;

#include <sys/socket.h>
#include <sys/time.h>

#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>
#include <nlohmann/json.hpp>

module mb.http;

import std;
import mb.core;
import mb.db;
import mb.plugins;
import mb.jobs;
import mb.events;
import mb.auth;
import :shared;
#include "mb.http_shared.hpp"

namespace Mb::httpd {

// ---- ASYNC-3: ограниченный пул потоков ----

ThreadPool::ThreadPool(std::size_t threads, std::size_t max_pending)
    : max_pending_(max_pending == 0 ? 1 : max_pending) {
    if (threads == 0) threads = 1;
    workers_.reserve(threads);
    for (std::size_t i = 0; i < threads; ++i) {
        workers_.emplace_back([this] { workerLoop(); });
    }
}

ThreadPool::~ThreadPool() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    for (auto& worker : workers_) {
        if (worker.joinable()) worker.join();
    }
}

void ThreadPool::submit(Task task, OverflowHandler on_overflow) {
    bool overflow = false;
    std::size_t pending_now = 0;
    {
        std::lock_guard lock(mutex_);
        if (queue_.size() >= max_pending_) {
            overflow = true;
            pending_now = queue_.size();
        } else {
            queue_.push_back(std::move(task));
        }
    }
    if (overflow) {
        if (on_overflow) on_overflow(pending_now);
        return;
    }
    wake_.notify_one();
}

std::size_t ThreadPool::pending() const {
    std::lock_guard lock(mutex_);
    return queue_.size();
}

void ThreadPool::workerLoop() {
    for (;;) {
        Task task;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            if (queue_.empty()) {
                if (stopping_) return;
                continue;
            }
            task = std::move(queue_.front());
            queue_.pop_front();
        }
        // Задача не должна убивать воркер исключением (как и detached-поток раньше).
        try {
            task();
        } catch (const std::exception& e) {
            std::cerr << "[http] pool task error: " << e.what() << '\n';
        } catch (...) {
            std::cerr << "[http] pool task error: unknown\n";
        }
    }
}

namespace {

// Сессия WS-шины: все операции с сокетом — только из этого потока (io.run_for()).
// Подписка на шину лишь кладёт сообщения в очередь; цикл раз в ~500 мс выгружает
// очередь и пишет клиенту, сообщения клиента игнорируем, close/ошибка → выход.
//
// NB: beast-дедлайны (tcp_stream::expires_after и idle_timeout) на таймауте
// ЗАКРЫВАЮТ сокет, а синхронные чтения их вовсе не видят (basic_stream::read_some
// зовёт read_some сырого сокета), поэтому опрос построен на перманентном
// async_read + io_context::run_for(500мс): он обрабатывает обработчики и
// возвращается по таймауту, не трогая висящий read.
void handleWebSocketSession(tcp::socket sock, const http::request<http::string_body>& req) {
    asio::io_context io;  // свой контекст сессии: все ws-обработчики — в этом потоке
    beast::websocket::stream<tcp::socket> ws{io};
    ws.next_layer().assign(asio::ip::tcp::v4(), sock.release());

    beast::error_code ec;
    ws.accept(req, ec);
    if (ec) return;
    ws.binary(false);
    ws.auto_fragment(false);
    ws.text(true);

    std::deque<std::string> queue;
    std::mutex queue_mu;
    const std::uint64_t sub_id = Mb::EventBus::instance().subscribe(
        [&queue, &queue_mu](std::string_view json) {
            std::lock_guard lock(queue_mu);
            queue.emplace_back(json);
        });

    beast::flat_buffer buffer;
    bool closed = false;
    bool writing = false;
    // Перманентное чтение: данные клиента выбрасываем, close/ошибка → флаг.
    std::function<void()> arm_read = [&]() {
        ws.async_read(buffer, [&](beast::error_code read_ec, std::size_t) {
            if (read_ec) {
                closed = true;
                return;
            }
            buffer.consume(buffer.size());
            arm_read();
        });
    };
    arm_read();

    // Цепочка записи: по одному сообщению из очереди; буфер живёт в shared_ptr
    // до завершения async_write.
    std::function<void()> pump = [&]() {
        if (writing || closed) return;
        std::lock_guard lock(queue_mu);
        if (queue.empty()) return;
        auto message = std::make_shared<std::string>(std::move(queue.front()));
        queue.pop_front();
        writing = true;
        ws.async_write(asio::buffer(*message),
                       [&, message](beast::error_code write_ec, std::size_t) {
                           writing = false;
                           if (write_ec) {
                               closed = true;
                               return;
                           }
                           pump();
                       });
    };

    while (!closed) {
        pump();
        io.run_for(std::chrono::milliseconds(500));  // опрос очереди и чтения
    }
    Mb::EventBus::instance().unsubscribe(sub_id);
}

// Диспетчеризация: сначала публичная федерация (до /api/v1 и до Bearer),
// затем guard (healthz без токена), затем группы маршрутов.
void routeRequest(tcp::socket& sock, const http::request<http::string_body>& req,
                  const Route& r, const Mb::Config& cfg, Mb::Db& database,
                  Mb::PluginHost& plugins, Mb::JobStore& jobs) {
    Ctx ctx{sock, req, r, cfg, database, plugins, jobs};

    if (routeFederationPublic(ctx)) return;

    const auto& seg = r.segments;
    if (seg.size() < 3 || seg[0] != "api" || seg[1] != "v1") {
        return sendError(sock, req, http::status::not_found, "unknown endpoint");
    }

    const bool health = seg.size() == 3 && seg[2] == "healthz";

    // AUTH-3/4: публичный вход — POST /api/v1/auth/login (без Bearer).
    const bool login_post = seg.size() == 4 && seg[2] == "auth" && seg[3] == "login" &&
                            req.method() == http::verb::post;

    // Публичное медиа (GET stream/preview) пускаем мимо Bearer-gate двумя
    // способами: подпись федерации (federation.md §6, одобренный подписчик) и
    // ?token= для headerless-клиентов. Остальные API — только Bearer. Порядок
    // проверок: Bearer (AUTH-3) → подпись → query-токен.
    const bool media_get = seg.size() == 5 && seg[2] == "tracks" &&
                           (seg[4] == "stream" || seg[4] == "preview") &&
                           req.method() == http::verb::get;
    bool bearer_ok = false;
    Mb::Auth::AuthResult auth;
    if (!cfg.auth_required || health || login_post) {
        bearer_ok = true;
    } else {
        std::string authorization;
        if (const auto it = req.find(http::field::authorization); it != req.end()) {
            authorization = std::string(it->value());
        }
        auth = Mb::Auth::authenticate(cfg, database, authorization);
        bearer_ok = auth.status == Mb::Auth::TokenStatus::ok;
    }
    bool media_signed = false;
    bool media_token = false;
    if (!bearer_ok && media_get) {
        // Проверяем ДО gate, но только когда Bearer не сработал: подписанный GET
        // не должен требовать токен владельца.
        std::string reason;
        media_signed = signedApprovedFollower(req, cfg, database, reason);
        media_token = mediaQueryTokenAuthorized(cfg, req);
    }

    if (!bearer_ok && !media_signed && !media_token) {
        const char* error = "invalid_token";
        switch (auth.status) {
            case Mb::Auth::TokenStatus::missing_token: error = "missing_token"; break;
            case Mb::Auth::TokenStatus::invalid_token: error = "invalid_token"; break;
            case Mb::Auth::TokenStatus::session_expired: error = "session_expired"; break;
            case Mb::Auth::TokenStatus::ok: break;
        }
        return sendJson(sock, req, http::status::unauthorized, json{{"error", error}});
    }

    // Группы маршрутов не пересекаются; short-circuit фиксирует порядок проверок.
    if (routeCore(ctx) || routeMedia(ctx) || routePlugins(ctx) ||
        routeFederationApi(ctx)) return;

    sendError(sock, req, http::status::not_found, "unknown endpoint");
}

// LOG-2: в access-лог не должны попадать токены из query (?token=... — WS и
// публичное медиа): значение параметра token маскируется, остальной target
// (включая прочие query-параметры) пишется как в запросе.
std::string redactAccessTarget(std::string target) {
    constexpr std::string_view key = "token=";
    std::size_t pos = 0;
    while ((pos = target.find(key.data(), pos, key.size())) != std::string::npos) {
        const bool at_boundary = pos == 0 || target[pos - 1] == '?' || target[pos - 1] == '&';
        if (!at_boundary) {
            pos += key.size();
            continue;
        }
        const auto value_start = pos + key.size();
        const auto value_end = target.find('&', value_start);
        const auto end = value_end == std::string::npos ? target.size() : value_end;
        target.replace(value_start, end - value_start, "***");
        pos = value_start + 3;
    }
    return target;
}

// ASYNC-3: переполнение пула — немедленный 503 {"error":"overloaded"} на сокете
// с SO_SNDTIMEO = 5 c и закрытие; лог [warn] overloaded: N pending.
void sendOverloaded(tcp::socket& sock, std::size_t pending) {
    Mb::logWarn("overloaded: " + std::to_string(pending) + " pending");
    timeval timeout{5, 0};
    ::setsockopt(sock.native_handle(), SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
    http::request<http::string_body> req;  // версия ответа — HTTP/1.1, keep_alive(false)
    sendJson(sock, req, http::status::service_unavailable, json{{"error", "overloaded"}});
    beast::error_code ignored;
    sock.shutdown(tcp::socket::shutdown_both, ignored);
    sock.close(ignored);
}

// ASYNC-5: обработка запроса на текущем потоке (API-пул или медиа-пул):
// маршрут + shutdown + одна строка access-лога.
void serveRequest(const std::shared_ptr<tcp::socket>& sock,
                  http::request<http::string_body> req, const Route& route,
                  const Mb::Config& cfg, Mb::Db& database, Mb::PluginHost& plugins,
                  Mb::JobStore& jobs, std::chrono::steady_clock::time_point started,
                  std::string client_addr) {
    auto& socket = *sock;
    // LOG-2: одна строка access-лога на запрос: [access] METHOD target status ms ip:port.
    // Токены в query (?token=) маскируются — см. redactAccessTarget.
    const std::string access_target = redactAccessTarget(std::string(req.target()));
    std::string access_status = "error";
    try {
        routeRequest(socket, req, route, cfg, database, plugins, jobs);
        access_status = "200";
    } catch (const std::exception& e) {
        std::cerr << "[http] route error: " << e.what() << '\n';
        sendError(socket, req, http::status::internal_server_error, e.what());
        access_status = "error";
    }
    beast::error_code ec;
    socket.shutdown(tcp::socket::shutdown_send, ec);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started);
    Mb::logInfo("access " + std::string(req.method_string()) + " " + access_target + " " +
                access_status + " " + std::to_string(elapsed.count()) + "ms " + client_addr);
}

}  // namespace

void handleConnection(std::shared_ptr<tcp::socket> sock, const Mb::Config& cfg, Mb::Db& database,
                      Mb::PluginHost& plugins, Mb::JobStore& jobs,
                      Mb::httpd::ThreadPool& media_pool) {
    const auto started = std::chrono::steady_clock::now();
    auto& socket = *sock;
    beast::error_code ec;
    beast::flat_buffer buffer;
    http::request_parser<http::string_body> parser;
    parser.body_limit(Mb::httpd::kMaxRequestBodyBytes);  // ASYNC-4: POST /upload до 512 МБ
    http::read(socket, buffer, parser, ec);
    if (ec) return;
    auto req = parser.release();

    // LOG-2: адрес клиента для access-лога (ip:port; при ошибке — пусто).
    std::string client_addr;
    {
        beast::error_code endpoint_ec;
        const auto endpoint = socket.remote_endpoint(endpoint_ec);
        if (!endpoint_ec) {
            client_addr = endpoint.address().to_string() + ":" +
                          std::to_string(endpoint.port());
        }
    }

    const Route route = parseTarget(req.target());
    const auto& seg = route.segments;
    // ASYNC-5: GET /api/v1/tracks/*/stream|preview (та же проверка, что и у
    // авторизации медиа) обрабатывается на медиа-пуле; остальное — на API-пуле.
    const bool media_route = seg.size() == 5 && seg[0] == "api" && seg[1] == "v1" &&
                             seg[2] == "tracks" && (seg[4] == "stream" || seg[4] == "preview") &&
                             req.method() == http::verb::get;

    // BUG-17: защита по периметру — любое исключение после чтения запроса
    // (включая запись ответа на уже оборванный клиентом сокет) не должно
    // выходить из потока пула и приводить к std::terminate.
    try {
        // WebSocket-шина событий: GET /ws, токен в query (?token=...). Не медиа-
        // роут: сессия остаётся на API-пуле (полный async — вне этой фазы).
        if (beast::websocket::is_upgrade(req)) {
            // LOG-2: access-строка ws пишется в момент апгрейда.
            const std::string access_target = redactAccessTarget(std::string(req.target()));
            const std::string access_status = "ws";
            const auto log_access = [&]() {
                const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - started);
                Mb::logInfo("access " + std::string(req.method_string()) + " " + access_target +
                            " " + access_status + " " + std::to_string(elapsed.count()) + "ms " +
                            client_addr);
            };
            if (route.segments.size() != 1 || route.segments[0] != "ws") {
                sendError(socket, req, http::status::not_found, "unknown endpoint");
                log_access();
                return;
            }
            if (cfg.auth_required) {
                const auto token = queryParam(route.query, "token");
                if (!token || *token != cfg.token) {
                    sendError(socket, req, http::status::unauthorized, "bad ws token");
                    log_access();
                    return;
                }
            }
            log_access();
            handleWebSocketSession(std::move(socket), req);
            return;
        }

        if (media_route) {
            // ASYNC-5: routeRequest для stream/preview — на медиа-пуле; при его
            // переполнении отвечает тот же overflow-503 и сокет закрывается.
            media_pool.submit(
                [sock, req = std::move(req), route, cfg, &database, &plugins, &jobs, started,
                 client_addr = std::move(client_addr)]() mutable {
                    try {
                        serveRequest(sock, std::move(req), route, cfg, database, plugins, jobs,
                                     started, std::move(client_addr));
                    } catch (...) {
                        std::cerr << "[http] media task error\n";
                    }
                },
                [sock](std::size_t pending) { sendOverloaded(*sock, pending); });
            return;
        }

        serveRequest(sock, std::move(req), route, cfg, database, plugins, jobs, started,
                     std::move(client_addr));
    } catch (const std::exception& e) {
        std::cerr << "[http] connection error: " << e.what() << '\n';
    } catch (...) {
        std::cerr << "[http] connection error: unknown\n";
    }
}

}  // namespace Mb::httpd

void Mb::runHttpServer(const Mb::Config& cfg, Mb::Db& database, Mb::PluginHost& plugins,
                       Mb::JobStore& jobs) {
    // ASYNC-3/5: api_threads = max(4, cores*2), media_threads = max(8, cores*4),
    // max_pending = api_threads*8; CLI --threads/--media-threads переопределяют.
    const auto cores = std::max(1u, std::thread::hardware_concurrency());
    const std::size_t api_threads =
        cfg.threads != 0 ? cfg.threads : std::max<std::size_t>(4, cores * 2);
    const std::size_t media_threads =
        cfg.media_threads != 0 ? cfg.media_threads : std::max<std::size_t>(8, cores * 4);
    const std::size_t max_pending = api_threads * 8;
    Mb::logInfo("http pool: api threads=" + std::to_string(api_threads) +
                " media threads=" + std::to_string(media_threads) +
                " max_pending=" + std::to_string(max_pending));
    Mb::httpd::ThreadPool api_pool(api_threads, max_pending);
    Mb::httpd::ThreadPool media_pool(media_threads, max_pending);

    boost::asio::io_context io;
    boost::asio::ip::tcp::acceptor acceptor{
        io, boost::asio::ip::tcp::endpoint{boost::asio::ip::make_address(cfg.host), cfg.port}};
    Mb::logInfo("listening on " + cfg.host + ":" + std::to_string(cfg.port));
    for (;;) {
        // Общий владелец сокета: задача пула и overflow-политика получают копию
        // shared_ptr, поэтому соединение живёт до конца обработки (ASYNC-3/5).
        auto socket = std::make_shared<boost::asio::ip::tcp::socket>(io);
        boost::beast::error_code ec;
        acceptor.accept(*socket, ec);
        if (ec) {
            Mb::logError("accept: " + ec.message());
            continue;
        }
        // LOG-2: событие принятого соединения (адрес — если удалось получить).
        {
            boost::beast::error_code endpoint_ec;
            const auto endpoint = socket->remote_endpoint(endpoint_ec);
            if (!endpoint_ec) {
                Mb::logInfo("conn accept from " + endpoint.address().to_string() + ":" +
                            std::to_string(endpoint.port()));
            } else {
                Mb::logInfo("conn accept");
            }
        }
        // Таймауты чтения/записи на соединение: молчащий/медленный клиент не
        // держит поток вечно (M3). 30 c достаточно для long-poll-подобных
        // медиа-потоков; WS-сессия дальше работает через async + run_for().
        timeval timeout{30, 0};
        ::setsockopt(socket->native_handle(), SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
        ::setsockopt(socket->native_handle(), SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
        // ASYNC-3: поток на соединение больше не создаётся — задача уходит в
        // ограниченный пул; при переполнении политика отвечает 503 и закрывает.
        api_pool.submit(
            [socket, cfg, &database, &plugins, &jobs, &media_pool]() mutable {
                // BUG-17, второй рубеж: исключение не должно убить воркер.
                try {
                    Mb::httpd::handleConnection(std::move(socket), cfg, database, plugins, jobs,
                                                media_pool);
                } catch (...) {
                    std::cerr << "[http] connection task error\n";
                }
            },
            [socket](std::size_t pending) {
                Mb::httpd::sendOverloaded(*socket, pending);
            });
    }
}
