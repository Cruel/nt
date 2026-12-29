#pragma once
#include <filesystem>
#include <jsoncons/json.hpp>

namespace noveltea::cli {
// Uses the explicit override or the installation beside the CLI.
std::filesystem::path native_media_tool_path();

// Throws for missing or unsupported FFmpeg installations.
jsoncons::json inspect_native_media_tool();
} // namespace noveltea::cli
