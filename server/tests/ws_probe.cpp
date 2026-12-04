/* ws_probe.cpp — E2E-проба WebSocket-шины: подключается к /ws, печатает каждое
 * сообщение, ждёт подстроку или выходит по общему таймауту.
 *
 * usage: mb-ws-probe <port> <token> <ожидаемая подстрока> <таймаут-сек>
 * exit:  0 — подстрока найдена (печатает "WS MATCH"); 1 — таймаут/ошибка; 2 — usage.
 *
 * Опрос построен на перманентном async_read + io_context::run_for(500мс) в одном
 * потоке: beast-дедлайны на таймауте закрывают сокет, а run() не возвращается,
 * пока висит read, поэтому паузу даёт run_for.
 */
#include <boost/asio/connect.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>

import std;

int main(int argc, char** argv) {
    if (argc < 5) {
        std::cerr << "usage: mb-ws-probe <port> <token> <substring> <timeout-sec>\n";
        return 2;
    }
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = beast::websocket;
    using tcp = asio::ip::tcp;

    const std::string port = argv[1];
    const std::string token = argv[2];
    const std::string needle = argv[3];
    const int timeout_sec = std::stoi(argv[4]);
    const std::string host = "127.0.0.1";

    try {
        asio::io_context io;
        tcp::resolver resolver{io};
        const auto endpoints = resolver.resolve(host, port);
        websocket::stream<tcp::socket> ws{io};
        asio::connect(ws.next_layer(), endpoints);
        ws.handshake(host, "/ws?token=" + token);

        beast::flat_buffer buffer;
        bool closed = false;
        bool matched = false;
        std::string last_error;
        // Перманентное чтение: каждое сообщение печатаем и проверяем подстроку.
        std::function<void()> arm_read = [&]() {
            ws.async_read(buffer, [&](beast::error_code read_ec, std::size_t) {
                if (read_ec) {
                    closed = true;
                    last_error = read_ec.message();
                    return;
                }
                const std::string text = beast::buffers_to_string(buffer.data());
                buffer.consume(buffer.size());
                std::cout << text << '\n' << std::flush;
                if (text.find(needle) != std::string::npos) {
                    matched = true;
                    return;
                }
                arm_read();
            });
        };
        arm_read();

        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::seconds(timeout_sec);
        while (std::chrono::steady_clock::now() < deadline) {
            io.run_for(std::chrono::milliseconds(500));
            if (matched) {
                std::cout << "WS MATCH" << std::endl;
                return 0;
            }
            if (closed) {
                std::cerr << "ws read error: " << last_error << '\n';
                return 1;
            }
        }
        return 1;
    } catch (const std::exception& e) {
        std::cerr << "ws probe error: " << e.what() << '\n';
        return 1;
    }
}
