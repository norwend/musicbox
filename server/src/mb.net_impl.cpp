/* mb.net_impl.cpp — HTTP/HTTPS клиент на Boost.Beast + OpenSSL (с редиректами). */
module;

#include <boost/asio/connect.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <openssl/ssl.h>

module mb.net;

import std;

namespace {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
using tcp = asio::ip::tcp;

struct ParsedUrl {
    bool https = false;
    std::string host;
    std::string port;
    std::string target;
};

ParsedUrl parseUrl(const std::string& url) {
    ParsedUrl parsed;
    std::string_view rest = url;
    if (rest.starts_with("https://")) {
        parsed.https = true;
        parsed.port = "443";
        rest.remove_prefix(8);
    } else if (rest.starts_with("http://")) {
        parsed.port = "80";
        rest.remove_prefix(7);
    } else {
        throw std::runtime_error("unsupported URL scheme: " + url);
    }
    const auto slash = rest.find('/');
    const std::string_view authority = slash == std::string_view::npos ? rest : rest.substr(0, slash);
    if (const auto colon = authority.rfind(':'); colon != std::string_view::npos) {
        parsed.host = std::string(authority.substr(0, colon));
        parsed.port = std::string(authority.substr(colon + 1));
    } else {
        parsed.host = std::string(authority);
    }
    parsed.target = slash == std::string_view::npos ? "/" : std::string(rest.substr(slash));
    return parsed;
}

http::request<http::string_body> buildRequest(http::verb method, const std::string& host_header,
                                             const std::string& target, const std::string& body,
                                             const std::vector<std::pair<std::string, std::string>>& headers) {
    http::request<http::string_body> req{method, target, 11};
    req.set(http::field::host, host_header);
    req.set(http::field::user_agent, "MusicBox/0.1 (https://github.com/example/musicbox)");
    req.set(http::field::accept, "application/json");
    req.set(http::field::connection, "close");
    if (!body.empty()) {
        req.body() = body;
        req.prepare_payload();
    }
    for (const auto& [name, value] : headers) req.set(name, value);
    return req;
}

struct InternalResult {
    int status = 0;
    std::string body;
    std::string location;
};

template <class Stream>
InternalResult doRequest(Stream& stream, http::verb method, const std::string& host_header,
                         const std::string& target, const std::string& body,
                         const std::vector<std::pair<std::string, std::string>>& headers) {
    beast::error_code ec;
    const auto req = buildRequest(method, host_header, target, body, headers);
    http::write(stream, req, ec);
    if (ec) throw std::runtime_error("http write failed: " + ec.message());

    beast::flat_buffer buffer;
    http::response_parser<http::string_body> parser;
    parser.body_limit(5 * 1024 * 1024);  // 5 МБ: защита от ответа без разумного Content-Length
    http::read(stream, buffer, parser, ec);
    if (ec) throw std::runtime_error("http read failed: " + ec.message());
    http::response<http::string_body> res = parser.release();

    InternalResult result;
    result.status = static_cast<int>(res.result_int());
    result.body = std::move(res.body());
    if (const auto it = res.find(http::field::location); it != res.end()) {
        result.location = std::string(it->value());
    }
    return result;
}

std::string absoluteLocation(const ParsedUrl& base, const std::string& location) {
    if (location.starts_with("http://") || location.starts_with("https://")) return location;
    const std::string scheme = base.https ? "https://" : "http://";
    return scheme + base.host + ":" + base.port +
           (location.starts_with("/") ? location : "/" + location);
}

}  // namespace

namespace {

Mb::GetResult request(const std::string& method, const std::string& url, const std::string& body,
                      const std::vector<std::pair<std::string, std::string>>& headers,
                      std::chrono::seconds timeout) {
    const http::verb verb = http::string_to_verb(method);
    if (verb == http::verb::unknown) {
        throw std::runtime_error("unsupported HTTP method: " + method);
    }
    // TODO: добавить таймаут DNS-резолва (asio::async_resolve + таймер) —
    // в некоторых окружениях getaddrinfo может висеть дольше IO-таймаутов.
    std::string current = url;
    for (int attempt = 0; attempt < 5; ++attempt) {
        const ParsedUrl parsed = parseUrl(current);
        asio::io_context io;
        tcp::resolver resolver{io};
        const auto endpoints = resolver.resolve(parsed.host, parsed.port);
        const std::string host_header = parsed.host + ":" + parsed.port;

        InternalResult result;
        if (!parsed.https) {
            beast::tcp_stream socket{io};
            socket.expires_after(timeout);
            socket.connect(endpoints);
            result = doRequest(socket, verb, host_header, parsed.target, body, headers);
        } else {
            asio::ssl::context ctx{asio::ssl::context::tls_client};
            ctx.set_default_verify_paths();
            ctx.set_verify_mode(asio::ssl::verify_peer);

            beast::ssl_stream<beast::tcp_stream> stream{io, ctx};
            stream.next_layer().expires_after(timeout);
            stream.next_layer().connect(endpoints);
            if (SSL_set_tlsext_host_name(stream.native_handle(), parsed.host.c_str()) != 1) {
                throw std::runtime_error("TLS SNI failed");
            }
            stream.set_verify_callback(asio::ssl::host_name_verification(parsed.host));
            stream.handshake(asio::ssl::stream_base::client);
            result = doRequest(stream, verb, host_header, parsed.target, body, headers);
        }

        if (result.status >= 300 && result.status < 400 && !result.location.empty()) {
            current = absoluteLocation(parsed, result.location);
            continue;
        }
        return Mb::GetResult{result.status, std::move(result.body)};
    }
    throw std::runtime_error("too many redirects");
}

}  // namespace

Mb::GetResult Mb::httpGet(const std::string& url,
                          const std::vector<std::pair<std::string, std::string>>& headers) {
    return request("GET", url, {}, headers, std::chrono::seconds(60));
}

Mb::GetResult Mb::httpPost(const std::string& url, const std::string& body,
                           const std::vector<std::pair<std::string, std::string>>& headers) {
    auto with_type = headers;
    with_type.emplace_back("Content-Type", "application/activity+json");
    return request("POST", url, body, with_type, std::chrono::seconds(60));
}

Mb::GetResult Mb::httpRequest(const std::string& method, const std::string& url,
                              const std::string& body,
                              const std::vector<std::pair<std::string, std::string>>& headers,
                              std::chrono::seconds timeout) {
    return request(method, url, body, headers, timeout);
}
