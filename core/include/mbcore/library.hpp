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

namespace MBCore {

class Library {
public:
    explicit Library(ApiClient& api) : api_(api) {}

    std::expected<std::vector<Album>, ApiError> refreshAlbums(std::string_view sort = "year");
    std::expected<AlbumDetail, ApiError> loadAlbum(std::int64_t id);
    std::expected<std::vector<Track>, ApiError> search(std::string_view query);

    [[nodiscard]] const std::vector<Album>& albums() const { return albums_; }

    void toggleFavorite(std::int64_t track_id);
    [[nodiscard]] bool isFavorite(std::int64_t track_id) const;

private:
    ApiClient& api_;
    std::vector<Album> albums_;
    std::set<std::int64_t> favorites_;
};

}  // namespace mbcore
