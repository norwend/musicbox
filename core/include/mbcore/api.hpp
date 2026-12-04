#pragma once
// mbcore: клиент REST API MusicBox.

#include "http.hpp"
#include "models.hpp"

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace MBCore {

struct ApiError {
    std::string message;
    int status = 0;  // 0 — транспортная ошибка
};

struct AlbumDetail {
    Album album;
    std::vector<Track> tracks;
};

class ApiClient {
public:
    ApiClient(HttpClient& http, std::string baseUrl, std::string token)
        : http_(http), base_url_(trimSlash(std::move(baseUrl))), token_(std::move(token)) {}

    [[nodiscard]] std::expected<std::vector<Album>, ApiError> albums(std::string_view sort = "year");
    [[nodiscard]] std::expected<AlbumDetail, ApiError> album(std::int64_t id);
    [[nodiscard]] std::expected<std::vector<Artist>, ApiError> artists();
    [[nodiscard]] std::expected<std::vector<Track>, ApiError> search(std::string_view query);

    [[nodiscard]] std::string streamUrl(std::int64_t track_id) const;
    [[nodiscard]] const std::string& baseUrl() const { return base_url_; }

private:
    static std::string trimSlash(std::string url);
    [[nodiscard]] std::expected<HttpResponse, ApiError> get(std::string_view path,
                                                            std::string_view query = {}) ;
    [[nodiscard]] std::expected<HttpResponse, ApiError> send(const HttpRequest& request);

    HttpClient& http_;
    std::string base_url_;
    std::string token_;
};

}  // namespace mbcore
