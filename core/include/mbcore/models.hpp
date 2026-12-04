#pragma once
// mbcore: модели, зеркалящие JSON-схемы API (docs/api/openapi.yaml).

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace MBCore {

struct Artist {
    std::int64_t id{};
    std::string name;
};

struct Album {
    std::int64_t id{};
    std::string title;
    std::string artist;
    int year{};
    std::string genre;
    int track_count{};
    std::optional<std::string> cover_url;
};

struct Track {
    std::int64_t id{};
    std::int64_t album_id{};
    std::string title;
    std::string artist;
    std::string album;
    int track_no{};
    int duration{};
    std::string format;
    std::vector<std::string> playable_formats;
};

}  // namespace mbcore
