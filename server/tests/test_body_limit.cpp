// mb-body-limit-tests: ASYNC-4 — лимит тела запроса 512 МБ остаётся в силе.
//
// Тело читается целиком (http::string_body), лимит — осознанный компромисс;
// стриминг multipart на диск отложен (ADR-0014, ASYNC-FUTURE-UPLOAD).
// Тест проверяет production-константу kMaxRequestBodyBytes парсером Beast:
// заголовок Content-Length = лимит+1 отклоняется с error::body_limit, а
// Content-Length = лимит — нет.
#include <cstring>

#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>

import std;
import mb.http;

int main() {
    namespace beast = boost::beast;
    namespace http = beast::http;

    int failures = 0;
    const auto check = [&](bool ok, const char* what) {
        if (!ok) {
            std::cerr << "FAIL: " << what << '\n';
            ++failures;
        }
    };

    check(Mb::httpd::kMaxRequestBodyBytes == 512ULL * 1024 * 1024,
          "kMaxRequestBodyBytes == 512 MiB");

    // Заголовок запроса с заданным Content-Length прогоняется через parser с
    // production-лимитом; возвращается ошибка парсера (body_limit на заголовке).
    const auto header_error = [](std::uint64_t content_length) {
        http::request_parser<http::string_body> parser;
        parser.body_limit(Mb::httpd::kMaxRequestBodyBytes);
        std::string header = "POST /api/v1/upload HTTP/1.1\r\nHost: x\r\n";
        header += "Content-Length: " + std::to_string(content_length) + "\r\n\r\n";
        beast::flat_buffer buffer;
        auto dest = buffer.prepare(header.size());
        std::memcpy(dest.data(), header.data(), header.size());
        buffer.commit(header.size());
        beast::error_code ec;
        parser.put(buffer.data(), ec);
        return ec;
    };

    check(header_error(Mb::httpd::kMaxRequestBodyBytes + 1) == http::error::body_limit,
          "body larger than 512 MiB is rejected");
    check(!header_error(Mb::httpd::kMaxRequestBodyBytes),
          "body exactly at the 512 MiB limit is accepted (header phase)");

    if (failures == 0) {
        std::cout << "mb-body-limit-tests: all checks passed\n";
        return 0;
    }
    std::cerr << "mb-body-limit-tests: " << failures << " check(s) failed\n";
    return 1;
}
