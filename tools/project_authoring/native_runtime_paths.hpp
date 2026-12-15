#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace noveltea::cli {

// The runtime preparation wire and package paths are UTF-8, independently of
// the host's native filesystem character encoding.
inline std::filesystem::path runtime_path_from_utf8(std::string_view text)
{
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

inline std::string runtime_path_to_utf8(const std::filesystem::path& path)
{
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

} // namespace noveltea::cli
