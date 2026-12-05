#pragma once
// Fake-транспорт для юнит-тестов mbcore: заранее заданные ответы по URL.

#include "mbcore/http.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace MBCore {

class FakeHttpClient final : public HttpClient {
public:
    explicit FakeHttpClient(std::map<std::string, HttpResponse> responses)
        : responses_(std::move(responses)) {}

    // Отдельный ответ для PATCH по URL (проверка method/body через last).
    // Если для PATCH-запроса записи нет — фейк отвечает как раньше, по URL.
    void patchResponse(std::string url, HttpResponse response) {
        patch_responses_[std::move(url)] = std::move(response);
    }

    // Ловушка произвольного метода (POST/DELETE/...): ответ по паре (method, URL).
    // Имеет приоритет над ответами по URL и PATCH-картой.
    void methodResponse(std::string method, std::string url, HttpResponse response) {
        method_responses_[std::make_pair(std::move(method), std::move(url))] =
            std::move(response);
    }

    std::expected<HttpResponse, TransportError> send(const HttpRequest& request) override {
        ++requests;
        last = request;
        const auto trapped = method_responses_.find(std::make_pair(request.method, request.url));
        if (trapped != method_responses_.end()) return trapped->second;
        if (request.method == "PATCH") {
            const auto patch = patch_responses_.find(request.url);
            if (patch != patch_responses_.end()) return patch->second;
        }
        const auto it = responses_.find(request.url);
        if (it == responses_.end()) {
            return std::unexpected(TransportError{"no fake response for " + request.url});
        }
        return it->second;
    }

    int requests = 0;
    HttpRequest last{};

private:
    std::map<std::string, HttpResponse> responses_;
    std::map<std::string, HttpResponse> patch_responses_;
    std::map<std::pair<std::string, std::string>, HttpResponse> method_responses_;
};

namespace fake_detail {

inline std::optional<std::int64_t> parseInt64(std::string_view text) {
    std::int64_t value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) return std::nullopt;
    return value;
}

// "bytes=a-b" | "bytes=a-", диапазон включительно (конец не обрезается здесь).
inline std::optional<std::pair<std::int64_t, std::int64_t>> parseRange(std::string_view value) {
    constexpr std::string_view prefix = "bytes=";
    if (!value.starts_with(prefix)) return std::nullopt;
    value.remove_prefix(prefix.size());
    const auto dash = value.find('-');
    if (dash == std::string_view::npos) return std::nullopt;
    std::int64_t start = 0;
    if (dash > 0) {
        const auto parsed = parseInt64(value.substr(0, dash));
        if (!parsed) return std::nullopt;
        start = *parsed;
    }
    std::int64_t end = std::numeric_limits<std::int64_t>::max();
    if (dash + 1 < value.size()) {
        const auto parsed = parseInt64(value.substr(dash + 1));
        if (!parsed) return std::nullopt;
        end = *parsed;
    }
    return std::make_pair(start, end);
}

}  // namespace fake_detail

// Fake-транспорт, эмулирующий потоковый сервер с поддержкой Range: «файлы» лежат
// в памяти, заголовок Range вырезает диапазон (206 + Content-Range). interruptAfter(i, n)
// обрывает i-й ответ после n байт — заголовок Content-Range честно сообщает полный
// размер файла, тело отдаётся не до конца (симуляция обрыва соединения).
// setIgnoreRange(true) — сервер «не умеет» Range и всегда отвечает 200 целиком.
class FakeRangeHttpClient final : public HttpClient {
public:
    explicit FakeRangeHttpClient(std::map<std::string, std::string> files)
        : files_(std::move(files)) {}

    void interruptAfter(int request_index, std::size_t bytes) {
        interrupt_after_[request_index] = bytes;
    }

    void setIgnoreRange(bool value) { ignore_range_ = value; }

    std::expected<HttpResponse, TransportError> send(const HttpRequest& request) override {
        ++requests;
        last = request;
        const auto it = files_.find(request.url);
        if (it == files_.end()) {
            return std::unexpected(TransportError{"no fake file for " + request.url});
        }
        const std::string& file = it->second;
        const auto size = static_cast<std::int64_t>(file.size());

        std::optional<std::pair<std::int64_t, std::int64_t>> range;
        if (!ignore_range_) {
            const auto header = request.headers.find("Range");
            if (header != request.headers.end()) range = fake_detail::parseRange(header->second);
        }

        std::int64_t start = 0;
        std::int64_t end = size - 1;
        if (range) {
            start = range->first;
            end = std::min(range->second, size - 1);
        }

        // 416: диапазон начинается за концом файла.
        if (range && start >= size) {
            HttpResponse response;
            response.status = 416;
            response.headers["content-range"] = "bytes */" + std::to_string(size);
            return response;
        }

        const bool interrupted = interrupt_after_.contains(requests);
        if (interrupted) {
            const auto cap = static_cast<std::int64_t>(interrupt_after_.at(requests));
            end = std::min(end, start + cap - 1);
            if (end < start) end = start - 1;  // ноль байт
        }

        const std::int64_t body_len = end >= start ? end - start + 1 : 0;
        HttpResponse response;
        response.status = (range || interrupted) ? 206 : 200;
        response.headers["etag"] = "\"v1\"";
        response.headers["accept-ranges"] = "bytes";
        if (range || interrupted) {
            response.headers["content-range"] = "bytes " + std::to_string(start) + "-" +
                                                std::to_string(end) + "/" + std::to_string(size);
        }
        response.headers["content-length"] = std::to_string(body_len);
        response.body = file.substr(static_cast<std::size_t>(start), static_cast<std::size_t>(body_len));
        return response;
    }

    int requests = 0;
    HttpRequest last{};

private:
    std::map<std::string, std::string> files_;
    std::map<int, std::size_t> interrupt_after_;
    bool ignore_range_ = false;
};

}  // namespace MBCore
