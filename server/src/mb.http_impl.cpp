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
import :shared;
#include "mb.http_shared.hpp"

namespace Mb::httpd {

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

    // Публичное медиа (GET stream/preview) пускаем мимо Bearer-gate двумя
    // способами: подпись федерации (federation.md §6, одобренный подписчик) и
    // ?token= для headerless-клиентов. Остальные API — только Bearer. Порядок
    // проверок: Bearer (authorized) → подпись → query-токен.
    const bool media_get = seg.size() == 5 && seg[2] == "tracks" &&
                           (seg[4] == "stream" || seg[4] == "preview") &&
                           req.method() == http::verb::get;
    const bool bearer_ok = authorized(cfg, req);
    bool media_signed = false;
    bool media_token = false;
    if (!bearer_ok && media_get) {
        // Проверяем ДО gate, но только когда Bearer не сработал: подписанный GET
        // не должен требовать токен владельца.
        std::string reason;
        media_signed = signedApprovedFollower(req, cfg, database, reason);
        media_token = mediaQueryTokenAuthorized(cfg, req);
    }

    if (!health && !bearer_ok && !media_signed && !media_token) {
        return sendError(sock, req, http::status::unauthorized, "bearer token required");
    }

    // Группы маршрутов не пересекаются; short-circuit фиксирует порядок проверок.
    if (routeCore(ctx) || routeMedia(ctx) || routeFederationApi(ctx)) return;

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

}  // namespace

void handleConnection(tcp::socket sock, const Mb::Config& cfg, Mb::Db& database,
                       Mb::PluginHost& plugins, Mb::JobStore& jobs) {
    const auto started = std::chrono::steady_clock::now();
    beast::error_code ec;
    beast::flat_buffer buffer;
    http::request_parser<http::string_body> parser;
    parser.body_limit(512 * 1024 * 1024);  // POST /upload: до 512 МБ на запрос
    http::read(sock, buffer, parser, ec);
    if (ec) return;
    const auto req = parser.release();

    // LOG-2: адрес клиента для access-лога (ip:port; при ошибке — пусто).
    std::string client_addr;
    {
        beast::error_code endpoint_ec;
        const auto endpoint = sock.remote_endpoint(endpoint_ec);
        if (!endpoint_ec) {
            client_addr = endpoint.address().to_string() + ":" +
                          std::to_string(endpoint.port());
        }
    }
    // LOG-2: одна строка access-лога на запрос: [access] METHOD target status ms ip:port.
    // Токены в query (?token=) маскируются — см. redactAccessTarget.
    const std::string access_target = redactAccessTarget(std::string(req.target()));
    std::string access_status = "error";
    const auto log_access = [&]() {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started);
        Mb::logInfo("access " + std::string(req.method_string()) + " " + access_target +
                    " " + access_status + " " + std::to_string(elapsed.count()) + "ms " +
                    client_addr);
    };

    // BUG-17: защита по периметру — любое исключение после чтения запроса
    // (включая запись ответа на уже оборванный клиентом сокет) не должно
    // выходить из detached-потока и приводить к std::terminate.
    try {
        // WebSocket-шина событий: GET /ws, токен в query (?token=...).
        if (beast::websocket::is_upgrade(req)) {
            access_status = "ws";
            const Route ws_route = parseTarget(req.target());
            if (ws_route.segments.size() != 1 || ws_route.segments[0] != "ws") {
                sendError(sock, req, http::status::not_found, "unknown endpoint");
                log_access();
                return;
            }
            if (cfg.auth_required) {
                const auto token = queryParam(ws_route.query, "token");
                if (!token || *token != cfg.token) {
                    sendError(sock, req, http::status::unauthorized, "bad ws token");
                    log_access();
                    return;
                }
            }
            // Решение владельца 2026-12-06: access-строка ws пишется в момент
            // апгрейда, до блокирующего цикла сессии.
            log_access();
            handleWebSocketSession(std::move(sock), req);
            return;
        }

        try {
            routeRequest(sock, req, parseTarget(req.target()), cfg, database, plugins, jobs);
            access_status = "200";
        } catch (const std::exception& e) {
            std::cerr << "[http] route error: " << e.what() << '\n';
            sendError(sock, req, http::status::internal_server_error, e.what());
            access_status = "error";
        }
        sock.shutdown(tcp::socket::shutdown_send, ec);
    } catch (const std::exception& e) {
        std::cerr << "[http] connection error: " << e.what() << '\n';
        access_status = "error";
    } catch (...) {
        std::cerr << "[http] connection error: unknown\n";
        access_status = "error";
    }
    log_access();
}

}  // namespace Mb::httpd

void Mb::runHttpServer(const Mb::Config& cfg, Mb::Db& database, Mb::PluginHost& plugins,
                       Mb::JobStore& jobs) {
    boost::asio::io_context io;
    boost::asio::ip::tcp::acceptor acceptor{
        io, boost::asio::ip::tcp::endpoint{boost::asio::ip::make_address(cfg.host), cfg.port}};
    Mb::logInfo("listening on " + cfg.host + ":" + std::to_string(cfg.port));
    for (;;) {
        boost::asio::ip::tcp::socket socket{io};
        boost::beast::error_code ec;
        acceptor.accept(socket, ec);
        if (ec) {
            Mb::logError("accept: " + ec.message());
            continue;
        }
        // LOG-2: событие принятого соединения (адрес — если удалось получить).
        {
            boost::beast::error_code endpoint_ec;
            const auto endpoint = socket.remote_endpoint(endpoint_ec);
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
        ::setsockopt(socket.native_handle(), SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
        ::setsockopt(socket.native_handle(), SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
        std::thread([sock = std::move(socket), cfg, &database, &plugins, &jobs]() mutable {
            // BUG-17, второй рубеж: исключение не должно убить процесс.
            try {
                Mb::httpd::handleConnection(std::move(sock), cfg, database, plugins, jobs);
            } catch (...) {
                std::cerr << "[http] connection thread error\n";
            }
        }).detach();
    }
}
