#pragma once
#ifndef NOVELTEA_CORE_PATH_UTF8_HPP
#define NOVELTEA_CORE_PATH_UTF8_HPP

#include <filesystem>
#include <string>

namespace noveltea::core {

// MSVC's narrow path accessors convert through the ANSI code page and fail for characters outside
// it, which terminates a player built without exceptions. Install and save directories carry user
// names and game titles, so runtime text and UTF-8 APIs must use this instead.
[[nodiscard]] inline std::string path_to_utf8(const std::filesystem::path& path)
{
    const auto encoded = path.generic_u8string();
    return {encoded.begin(), encoded.end()};
}

} // namespace noveltea::core

#endif // NOVELTEA_CORE_PATH_UTF8_HPP
