#pragma once

#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>

namespace noveltea::cli {

inline constexpr std::string_view prepared_audio_package_prefix = "assets/.prepared-audio/";

[[nodiscard]] inline bool requires_prepared_audio(std::string_view source_path)
{
    const auto dot = source_path.rfind('.');
    if (dot == std::string_view::npos)
        return false;
    std::string extension(source_path.substr(dot));
    for (auto& ch : extension)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return extension == ".ogg" || extension == ".m4a";
}

// Where a package holds an Audio Asset. A recording with a Speech Sidecar always gets a path made
// from its ID, because that path also locates its timing.
[[nodiscard]] inline std::string
packaged_audio_path(std::string_view asset_id, std::string_view source_path, bool speech_sidecar)
{
    if (requires_prepared_audio(source_path))
        return std::string(prepared_audio_package_prefix) + std::string(asset_id) + ".flac";
    const auto dot = source_path.rfind('.');
    if (!speech_sidecar || dot == std::string_view::npos)
        return std::string(source_path);
    return std::string(prepared_audio_package_prefix) + std::string(asset_id) +
           std::string(source_path.substr(dot));
}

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
