#pragma once
#ifndef NOVELTEA_CORE_TYPOGRAPHY_HPP
#define NOVELTEA_CORE_TYPOGRAPHY_HPP

#include "noveltea/core/compiled_types.hpp"
#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/result.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace noveltea::core::compiled {

struct Localization;

struct FontFamilyDefinition {
    AssetId regular;
    std::optional<AssetId> bold;
    std::optional<AssetId> italic;
    std::optional<AssetId> bold_italic;
    bool synthetic_styles = true;
};

struct TextOutline {
    MaterialColorValue color;
    double size = 0;
};
struct TextShadow {
    MaterialColorValue color;
    Vector2 offset{};
    double softness = 0;
};
struct TextGlow {
    MaterialColorValue color;
    double radius = 0;
    double intensity = 1;
};
struct SpeechBlipConfig {
    AssetId asset;
    double gain = 1.0;
    std::uint32_t cadence_graphemes = 1;
    std::uint32_t min_interval_ms = 45;
    double pitch_jitter = 0.05;
    bool skip_whitespace = true;
    bool skip_punctuation = true;
    bool operator==(const SpeechBlipConfig&) const = default;
};
struct SpeechBlipDisabled {
    bool operator==(const SpeechBlipDisabled&) const = default;
};
using SpeechBlipOverride = std::variant<SpeechBlipDisabled, SpeechBlipConfig>;

struct TextStyleFields {
    std::optional<FontFamilyId> font_family;
    std::optional<double> size;
    std::optional<MaterialColorValue> color;
    std::optional<double> line_height;
    std::optional<double> letter_spacing;
    std::map<std::string, std::uint32_t> open_type_features;
    std::optional<TextOutline> outline;
    std::optional<TextShadow> shadow;
    std::optional<TextGlow> glow;
    std::optional<MaterialApplication> material;
    std::optional<SpeechBlipConfig> speech_blip;
};

struct TextLocaleOverride {
    std::optional<FontFamilyId> font_family;
    std::optional<double> size_scale;
    std::optional<double> line_height;
    std::optional<double> letter_spacing;
};

struct TextStyleDefinition {
    std::optional<TextStyleId> extends;
    TextStyleFields fields;
    std::map<std::string, TextLocaleOverride> locale_overrides;
};

struct Typography {
    std::optional<FontFamilyId> default_font_family;
    std::optional<TextStyleId> default_style;
    std::vector<FontFamilyId> fallback_font_stack;
    std::map<FontFamilyId, FontFamilyDefinition> font_families;
    std::map<TextStyleId, TextStyleDefinition> styles;
};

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
    std::optional<SpeechBlipConfig> speech_blip{};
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

[[nodiscard]] std::optional<SpeechBlipConfig>
resolve_speech_blip(const std::optional<SpeechBlipConfig>& style_blip,
                    const std::optional<SpeechBlipOverride>& character_override) noexcept;

} // namespace noveltea::core::compiled

#endif // NOVELTEA_CORE_TYPOGRAPHY_HPP
