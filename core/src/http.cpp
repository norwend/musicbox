#include "mbcore/http.hpp"

#include <algorithm>
#include <cctype>

namespace MBCore {

std::optional<std::string> HttpResponse::header(std::string_view name) const {
    std::string key(name);
    std::transform(key.begin(), key.end(), key.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto it = headers.find(key);
    if (it == headers.end()) return std::nullopt;
    return it->second;
}

}  // namespace mbcore
