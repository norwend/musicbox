#include "mbcore/library.hpp"

#include <utility>

namespace mbcore {

std::expected<std::vector<Album>, ApiError> Library::refresh_albums(std::string_view sort) {
    auto result = api_.albums(sort);
    if (result) albums_ = *result;
    return result;
}

std::expected<AlbumDetail, ApiError> Library::load_album(std::int64_t id) {
    return api_.album(id);
}

std::expected<std::vector<Track>, ApiError> Library::search(std::string_view query) {
    return api_.search(query);
}

void Library::toggle_favorite(std::int64_t track_id) {
    if (const auto it = favorites_.find(track_id); it != favorites_.end()) {
        favorites_.erase(it);
    } else {
        favorites_.insert(track_id);
    }
}

bool Library::is_favorite(std::int64_t track_id) const {
    return favorites_.contains(track_id);
}

}  // namespace mbcore
