#pragma once

#include "noveltea/core/compiled_project.hpp"

#include <map>

namespace noveltea::core::compiled {

struct TypographyInlineOverride {
    std::optional<TextStyleId> style;
    TextStyleFields fields;
};

struct ResolvedTypography {
    FontFamilyId font_family;
    double size = 24;
    MaterialColorValue color{};
    double line_height = 1.2;
    double letter_spacing = 0;
    std::map<std::string, std::uint32_t> open_type_features{};
    std::optional<TextOutline> outline{};
    std::optional<TextShadow> shadow{};
    std::optional<TextGlow> glow{};
    std::optional<MaterialApplication> material{};
    bool synthetic_styles = true;
};

struct TypographyFaceSelection {
    AssetId asset;
    bool synthetic_bold = false;
    bool synthetic_italic = false;
    bool unsatisfied_style = false;
};

// Resolve from project defaults or a named style, then locale and outer-to-inner spans.
[[nodiscard]] Result<ResolvedTypography, Diagnostics>
resolve_typography(const Typography& typography, const Localization& localization,
                   std::string_view locale, const std::optional<TextStyleId>& style,
                   const std::vector<TypographyInlineOverride>& inline_overrides = {});

[[nodiscard]] TypographyFaceSelection select_typography_face(const FontFamilyDefinition& family,
                                                             bool bold, bool italic);

} // namespace noveltea::core::compiled
