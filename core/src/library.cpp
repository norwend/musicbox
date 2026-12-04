#include "mbcore/library.hpp"

#include <utility>

namespace MBCore {

std::expected<std::vector<Album>, ApiError> Library::refreshAlbums(std::string_view sort) {
    auto result = api_.albums(sort);
    if (result) albums_ = *result;
    return result;
}

std::expected<AlbumDetail, ApiError> Library::loadAlbum(std::int64_t id) {
    return api_.album(id);
}

std::expected<std::vector<Track>, ApiError> Library::search(std::string_view query) {
    return api_.search(query);
}

void Library::toggleFavorite(std::int64_t track_id) {
    if (const auto it = favorites_.find(track_id); it != favorites_.end()) {
        favorites_.erase(it);
    } else {
        favorites_.insert(track_id);
    }
}

bool Library::isFavorite(std::int64_t track_id) const {
    return favorites_.contains(track_id);
}

}  // namespace mbcore
