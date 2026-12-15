#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::authoring {

inline constexpr std::string_view pseudo_preview_locale = "__noveltea_pseudo__";
[[nodiscard]] std::string pseudo_runtime_locale(std::string_view source_locale);

struct PseudoLocalizedText {
    std::string text;
    // Source code-point boundary -> transformed code-point boundary,
    // including the opening delimiter but not the final delimiter.
    std::vector<std::size_t> boundary_offsets;
};

[[nodiscard]] PseudoLocalizedText pseudo_localize_text(std::string_view source);
[[nodiscard]] std::string
pseudo_localize_rml_messages(std::string_view source,
                             const std::map<std::string, std::string>& named_sources);

} // namespace noveltea::authoring
