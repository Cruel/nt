#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace noveltea::tooling {

struct FontInspectionResult {
    std::uint64_t glyph_count = 0;
    std::string error;
};

[[nodiscard]] FontInspectionResult inspect_font_file(std::string_view path);

} // namespace noveltea::tooling
