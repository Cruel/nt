#pragma once
#ifndef NOVELTEA_ACTIVE_TEXT_LAYOUT_HPP
#define NOVELTEA_ACTIVE_TEXT_LAYOUT_HPP

#include <noveltea/active_text.hpp>
#include <noveltea/core/typography.hpp>
#include <noveltea/math/geometry.hpp>
#include <noveltea/text/text.hpp>
#include <noveltea/text/text_layout.hpp>
#include <noveltea/render/quad_batch.hpp>

#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace noveltea {

struct ActiveTextStyleVisual {
    Color outline{0, 0, 0, 0};
    Color shadow{0, 0, 0, 0};
    Color glow{0, 0, 0, 0};
    float outline_size = 0;
    Vec2 shadow_offset{};
    float shadow_softness = 0;
    float glow_radius = 0;
    float glow_intensity = 0;

    bool operator==(const ActiveTextStyleVisual&) const = default;
};

struct ActiveTextSpanStyle {
    std::string font_alias;
    float size = 24.0f;
    float line_spacing = 1.2f;
    float letter_spacing = 0.0f;
    std::vector<OpenTypeFeature> open_type_features{};
    Color color{1, 1, 1, 1};
    ActiveTextStyleVisual text_style{};
    std::string material_id;
    std::vector<core::RichTextMaterialOverride> material_overrides;
    std::vector<MaterialTextureOverride> material_texture_overrides;
};

[[nodiscard]] ActiveTextSpanStyle project_span_style(
    const core::compiled::ResolvedTypography& style,
    const std::map<std::string, std::pair<std::string, MaterialTextureSampler>>& textures,
    float scale = 1.0f);

struct ActiveTextLayoutOptions {
    Rect bounds{};
    std::string default_font_alias;
    std::vector<std::string> fallback_font_aliases;
    float default_text_size = 24.0f;
    float line_spacing = 1.2f;
    TextAlign alignment = TextAlign::Start;
    std::string language = "und";
    Color default_color = Color::from_rgba8(247, 244, 237);
    float reveal_progress = 1.0f;
    float alpha = 1.0f;
    std::size_t page_index = 0;
    double time_seconds = 0.0;
    std::string highlight_object_id;
    float highlight_font_size_multiplier = 1.0f;
    float letter_spacing = 0.0f;
    std::vector<OpenTypeFeature> open_type_features{};
    ActiveTextStyleVisual text_style{};
    std::string material_id;
    std::vector<core::RichTextMaterialOverride> material_overrides;
    std::vector<MaterialTextureOverride> material_texture_overrides;
    std::map<std::string, ActiveTextSpanStyle> named_styles{};
    float reveal_feather_glyphs = 1.0f;
    TextWrap wrap = TextWrap::Word;
    // Live playback advances through authored graphemes, not shaped clusters.
    bool source_range_reveal = false;
    std::function<Vec2(const core::AssetId&)> icon_dimensions{};
};

struct ActiveTextIconVisual {
    core::AssetId asset_id;
    Color tint;
    Texture texture{};
    MaterialTextureSampler sampler = MaterialTextureSampler::ClampLinear;
};

struct ActiveTextGlyphVisual {
    std::string text;
    std::size_t run_index = 0;
    std::size_t glyph_index = 0;
    std::size_t cluster_index = 0;
    float normalized_cluster_index = 0.0f;
    std::size_t line_index = 0;
    float glyph_reveal_progress = 1.0f;
    uint32_t source_byte_begin = 0;
    uint32_t source_byte_end = 0;
    Rect bounds{};
    Color color{1.0f, 1.0f, 1.0f, 1.0f};
    float alpha = 1.0f;
    std::string font_alias;
    unsigned int font_size = 12;
    unsigned int font_style = core::FontRegular;
    float scale = 1.0f;
    std::string object_id;
    std::string material_id;
    std::vector<core::RichTextMaterialOverride> material_overrides;
    std::vector<MaterialTextureOverride> material_texture_overrides;
    bool diff = false;
    PositionedGlyph shaped_glyph{};
    bool has_shaped_glyph = false;
    ActiveTextStyleVisual text_style{};
    std::size_t source_grapheme_begin = 0;
    std::size_t source_grapheme_end = 0;
    std::optional<ActiveTextIconVisual> icon = std::nullopt;
};

struct ActiveTextObjectSpan {
    std::string object_id;
    std::vector<Rect> rects;
};

struct ActiveTextPromptVisual {
    Rect bounds{};
    float alpha = 0.0f;
    bool visible = false;
    bool page_break = false;
};

struct ActiveTextLayout {
    Rect bounds{};
    TextMetrics metrics{};
    std::size_t visible_glyph_count = 0;
    std::string visible_text;
    std::vector<ActiveTextGlyphVisual> glyphs;
    std::vector<ActiveTextObjectSpan> object_spans;
    ActiveTextPromptVisual prompt;
    float alpha = 1.0f;
    std::size_t page_index = 0;
    std::size_t page_count = 1;
    bool page_break = false;
    bool awaiting_continue = false;
    bool used_shaped_layout = false;
    double time_seconds = 0.0;
    std::size_t logical_cluster_count = 0;
    std::size_t source_grapheme_count = 0;

    [[nodiscard]] std::optional<std::string> object_at(Vec2 logical_point) const;

    // Reserve the complete layout, not just currently revealed glyphs.
    // A glyph can produce fill, shadow and two decorations; an icon replaces
    // fill/shadow with one straight-RGBA quad, retaining both decorations.
    [[nodiscard]] std::size_t full_reveal_quad_budget() const noexcept
    {
        std::size_t quads = 0;
        for (const auto& glyph : glyphs) {
            const std::size_t count = glyph.icon ? 3 : 4;
            if (count > std::numeric_limits<std::size_t>::max() - quads)
                return std::numeric_limits<std::size_t>::max();
            quads += count;
        }
        return quads;
    }
};

[[nodiscard]] float active_text_cluster_reveal(double reveal, double feather, std::size_t count,
                                               std::size_t cluster) noexcept;
[[nodiscard]] float active_text_source_reveal(double reveal, std::size_t count, std::size_t begin,
                                              std::size_t end) noexcept;

[[nodiscard]] std::size_t active_text_page_count(const core::RichTextDocument& document);

[[nodiscard]] core::RichTextDocument
active_text_document_page(const core::RichTextDocument& document, std::size_t page_index);

[[nodiscard]] std::string active_text_visible_text(const core::RichTextDocument& document,
                                                   const ActiveTextLayoutOptions& options = {});

[[nodiscard]] ActiveTextLayout
build_active_text_layout(const core::RichTextDocument& document,
                         const ActiveTextLayoutOptions& options = {});

[[nodiscard]] ActiveTextLayout build_active_text_layout(const core::RichTextDocument& document,
                                                        const ActiveTextLayoutOptions& options,
                                                        const TextLayout& shaped_layout);

using ActiveTextShaper = std::function<TextLayout(const Text&)>;
using ActiveTextStyledShaper = std::function<TextLayout(const StyledText&)>;

[[nodiscard]] ActiveTextLayout build_active_text_layout(const core::RichTextDocument& document,
                                                        const ActiveTextLayoutOptions& options,
                                                        FontHandle font,
                                                        const ActiveTextShaper& shape_text);

[[nodiscard]] ActiveTextLayout build_active_text_layout(const core::RichTextDocument& document,
                                                        const ActiveTextLayoutOptions& options,
                                                        const ActiveTextStyledShaper& shape_text);

} // namespace noveltea

#endif // NOVELTEA_ACTIVE_TEXT_LAYOUT_HPP
