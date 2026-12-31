#pragma once

#include <noveltea/core/displayed_text.hpp>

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
};

[[nodiscard]] PseudoLocalizedText pseudo_localize_text(std::string_view source);
// Maps each authored displayed boundary to its transformed boundary, after the opening delimiter.
[[nodiscard]] std::vector<std::size_t>
pseudo_localized_boundaries(std::string_view source, bool has_arguments, core::TextMarkup markup);
[[nodiscard]] std::string
pseudo_localize_rml_messages(std::string_view source,
                             const std::map<std::string, std::string>& named_sources);

} // namespace noveltea::authoring
