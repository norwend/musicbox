#pragma once
// mbcore: модель библиотеки — альбомы, поиск, избранное.

#include "api.hpp"
#include "models.hpp"

#include <cstdint>
#include <expected>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace mbcore {

class Library {
public:
    explicit Library(ApiClient& api) : api_(api) {}

    std::expected<std::vector<Album>, ApiError> refresh_albums(std::string_view sort = "year");
    std::expected<AlbumDetail, ApiError> load_album(std::int64_t id);
    std::expected<std::vector<Track>, ApiError> search(std::string_view query);

    [[nodiscard]] const std::vector<Album>& albums() const { return albums_; }

    void toggle_favorite(std::int64_t track_id);
    [[nodiscard]] bool is_favorite(std::int64_t track_id) const;

private:
    ApiClient& api_;
    std::vector<Album> albums_;
    std::set<std::int64_t> favorites_;
};

}  // namespace mbcore
