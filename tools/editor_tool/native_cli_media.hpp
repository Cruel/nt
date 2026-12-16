#pragma once
#include <jsoncons/json.hpp>

namespace noveltea::cli {
// Throws for missing or unsupported FFmpeg installations.
jsoncons::json inspect_native_media_tool();
} // namespace noveltea::cli
