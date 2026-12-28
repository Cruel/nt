#include <noveltea/active_text_layout.hpp>

#include "text/text_breaks.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace noveltea {
namespace {
Color typography_color(const core::compiled::MaterialColorValue& color)
{
    return {static_cast<float>(color.r), static_cast<float>(color.g), static_cast<float>(color.b),
            static_cast<float>(color.a)};
}

core::RichTextMaterialValue
typography_parameter(const core::compiled::MaterialParameterValue& value)
{
    return std::visit(
        [](const auto& item) -> core::RichTextMaterialValue {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, core::compiled::MaterialColorValue>)
                return core::RichTextMaterialColor{
                    static_cast<float>(item.r), static_cast<float>(item.g),
                    static_cast<float>(item.b), static_cast<float>(item.a)};
            else if constexpr (std::is_same_v<T, double>)
                return static_cast<float>(item);
            else if constexpr (std::is_same_v<T, std::int64_t>)
                return static_cast<int>(item);
            else if constexpr (std::is_same_v<T, bool> ||
                               std::is_same_v<T, core::MaterialCurveValue> ||
                               std::is_same_v<T, core::MaterialGradientValue>)
                return item;
            else {
                std::array<float, std::tuple_size_v<T>> result{};
                std::transform(item.begin(), item.end(), result.begin(),
                               [](double component) { return static_cast<float>(component); });
                return result;
            }
        },
        value);
}
} // namespace

ActiveTextSpanStyle project_span_style(
    const core::compiled::ResolvedTypography& style,
    const std::map<std::string, std::pair<std::string, MaterialTextureSampler>>& textures,
    float scale)
{
    ActiveTextSpanStyle result;
    result.font_alias = style.font_family.text();
    result.size = static_cast<float>(style.size) * scale;
    result.line_spacing = static_cast<float>(style.line_height);
    result.letter_spacing = static_cast<float>(style.letter_spacing) * scale;
    for (const auto& [tag, value] : style.open_type_features)
        result.open_type_features.push_back({tag, value});
    result.color = typography_color(style.color);
    if (style.outline) {
        result.text_style.outline = typography_color(style.outline->color);
        result.text_style.outline_size = static_cast<float>(style.outline->size);
    }
    if (style.shadow) {
        result.text_style.shadow = typography_color(style.shadow->color);
        result.text_style.shadow_offset = {static_cast<float>(style.shadow->offset.x),
                                           static_cast<float>(style.shadow->offset.y)};
        result.text_style.shadow_softness = static_cast<float>(style.shadow->softness);
    }
    if (style.glow) {
        result.text_style.glow = typography_color(style.glow->color);
        result.text_style.glow_radius = static_cast<float>(style.glow->radius);
        result.text_style.glow_intensity = static_cast<float>(style.glow->intensity);
    }
    if (style.material) {
        result.material_id = style.material->material.text();
        for (const auto& parameter : style.material->parameters)
            if (const auto* literal = std::get_if<core::compiled::MaterialApplicationLiteralSource>(
                    &parameter.source))
                result.material_overrides.push_back(
                    {parameter.name, typography_parameter(literal->value)});
        for (const auto& texture : style.material->textures) {
            const auto source = textures.find(texture.source.text());
            // Keep an unresolved binding explicit so candidate admission fails closed.
            result.material_texture_overrides.push_back(
                source == textures.end()
                    ? MaterialTextureOverride{texture.name, {}, std::nullopt}
                    : MaterialTextureOverride{texture.name, source->second.first,
                                              source->second.second});
        }
    }
    return result;
}

namespace {

struct VisibleGlyphMetadata {
    uint32_t source_byte_begin = 0;
    uint32_t source_byte_end = 0;
    ActiveTextGlyph glyph;
    const core::RichTextIcon* icon = nullptr;
};

struct VisibleTextPlan {
    ActiveTextFrame frame;
    std::string text;
    std::vector<VisibleGlyphMetadata> glyphs;
};

struct ShapedActiveGlyph {
    const VisibleGlyphMetadata* metadata = nullptr;
    PositionedGlyph positioned{};
    float advance = 0.0f;
    float line_height = 0.0f;
    bool has_positioned = false;
};

std::vector<std::size_t> active_text_page_boundaries(const core::RichTextDocument& document)
{
    std::vector<std::size_t> boundaries{0};
    auto add_boundary = [&](std::size_t run_index) {
        run_index = std::min(run_index, document.runs.size());
        if (run_index > 0) {
            boundaries.push_back(run_index);
        }
    };

    for (const auto& page_break : document.page_breaks) {
        add_boundary(page_break.run_index);
    }
    add_boundary(document.runs.size());
    std::sort(boundaries.begin(), boundaries.end());
    boundaries.erase(std::unique(boundaries.begin(), boundaries.end()), boundaries.end());

    if (boundaries.size() == 1) {
        boundaries.push_back(document.runs.size());
    }
    return boundaries;
}

Color to_color(const core::RichTextColor& color)
{
    return Color::from_rgba8(color.r, color.g, color.b, color.a);
}

uint32_t active_text_style_bits(unsigned int style) noexcept
{
    uint32_t bits = TextFontRegular;
    if ((style & core::FontBold) != 0) {
        bits |= TextFontBold;
    }
    if ((style & core::FontItalic) != 0) {
        bits |= TextFontItalic;
    }
    if ((style & core::FontUnderlined) != 0) {
        bits |= TextFontUnderline;
    }
    if ((style & core::FontStrikeThrough) != 0) {
        bits |= TextFontStrike;
    }
    return bits;
}

const ActiveTextSpanStyle* named_style(const ActiveTextGlyph& glyph,
                                       const ActiveTextLayoutOptions& options)
{
    if (glyph.style.style_id.empty())
        return nullptr;
    const auto found = options.named_styles.find(glyph.style.style_id);
    return found == options.named_styles.end() ? nullptr : &found->second;
}

float resolved_glyph_size(const ActiveTextGlyph& glyph, const ActiveTextLayoutOptions& options)
{
    const auto* named = named_style(glyph, options);
    const float tagged = glyph.style.explicit_size
                             ? static_cast<float>(glyph.style.font_size)
                             : (named ? named->size : options.default_text_size);
    const bool highlighted = !options.highlight_object_id.empty() &&
                             glyph.style.object_id == options.highlight_object_id;
    return tagged * (highlighted ? std::max(options.highlight_font_size_multiplier, 0.01f) : 1.0f);
}

float animation_scale(const ActiveTextGlyph& glyph, const ActiveTextLayoutOptions& options)
{
    const bool highlighted = !options.highlight_object_id.empty() &&
                             glyph.style.object_id == options.highlight_object_id;
    return highlighted ? std::max(options.highlight_font_size_multiplier, 0.01f) : 1.0f;
}

VisibleTextPlan build_visible_text_plan(const core::RichTextDocument& document,
                                        const ActiveTextLayoutOptions& options,
                                        float reveal_progress)
{
    VisibleTextPlan plan;
    plan.frame =
        build_active_text_frame(document, ActiveTextOptions{.reveal_progress = reveal_progress,
                                                            .time_seconds = options.time_seconds});
    for (const auto& run_frame : plan.frame.runs) {
        for (const auto& glyph : run_frame.glyphs) {
            VisibleGlyphMetadata metadata;
            metadata.source_byte_begin = static_cast<uint32_t>(plan.text.size());
            plan.text += glyph.text;
            metadata.source_byte_end = static_cast<uint32_t>(plan.text.size());
            metadata.glyph = glyph;
            if (const auto& icon = document.runs[glyph.run_index].icon)
                metadata.icon = &*icon;
            plan.glyphs.push_back(std::move(metadata));
        }
    }
    return plan;
}

VisibleTextPlan build_visible_text_plan(const core::RichTextDocument& document,
                                        const ActiveTextLayoutOptions& options)
{
    return build_visible_text_plan(document, options, options.reveal_progress);
}

ActiveTextGlyphVisual make_visual(const ActiveTextGlyph& glyph,
                                  const ActiveTextLayoutOptions& options)
{
    ActiveTextGlyphVisual visual;
    visual.text = glyph.text;
    visual.run_index = glyph.run_index;
    visual.glyph_index = glyph.glyph_index;
    visual.cluster_index = glyph.glyph_index;
    const auto* named = named_style(glyph, options);
    visual.color = to_color(glyph.style.color);
    if (!glyph.style.explicit_color) {
        visual.color = named ? named->color : options.default_color;
    }
    visual.alpha = std::clamp(glyph.alpha, 0.0f, 1.0f);
    visual.font_alias = glyph.style.font_alias;
    if (visual.font_alias.empty() && named)
        visual.font_alias = named->font_alias;
    visual.font_size =
        static_cast<unsigned int>(std::max(std::round(resolved_glyph_size(glyph, options)), 1.0f));
    visual.font_style = glyph.style.font_style;
    visual.scale = animation_scale(glyph, options);
    visual.object_id = glyph.style.object_id;
    visual.material_id = glyph.style.material_id;
    visual.material_overrides = glyph.style.material_overrides;
    if (visual.material_id.empty()) {
        visual.material_id = named ? named->material_id : options.material_id;
        visual.material_overrides = named ? named->material_overrides : options.material_overrides;
        visual.material_texture_overrides =
            named ? named->material_texture_overrides : options.material_texture_overrides;
    }
    visual.text_style = named ? named->text_style : options.text_style;
    if (glyph.style.outline_thickness > 0.0f) {
        visual.text_style.outline = to_color(glyph.style.outline_color);
        visual.text_style.outline_size = glyph.style.outline_thickness;
    }
    visual.diff = glyph.style.diff;
    return visual;
}

const VisibleGlyphMetadata* metadata_for_range(const std::vector<VisibleGlyphMetadata>& glyphs,
                                               uint32_t begin, uint32_t end)
{
    const uint32_t resolved_end = std::max(end, static_cast<uint32_t>(begin + 1u));
    const auto found =
        std::lower_bound(glyphs.begin(), glyphs.end(), begin, [](const auto& glyph, uint32_t byte) {
            return glyph.source_byte_end <= byte;
        });
    return found != glyphs.end() && found->source_byte_begin < resolved_end ? &*found : nullptr;
}

void add_object_span_rect(ActiveTextLayout& layout,
                          std::unordered_map<std::string, std::size_t>& object_indices,
                          const ActiveTextGlyphVisual& visual)
{
    if (visual.object_id.empty()) {
        return;
    }
    auto [it, inserted] = object_indices.emplace(visual.object_id, layout.object_spans.size());
    if (inserted) {
        ActiveTextObjectSpan span;
        span.object_id = visual.object_id;
        layout.object_spans.push_back(std::move(span));
    }
    layout.object_spans[it->second].rects.push_back(visual.bounds);
}

bool is_collapsible_whitespace(const ActiveTextGlyph& glyph)
{
    return glyph.text == " " || glyph.text == "\t";
}

bool is_hard_break(const ActiveTextGlyph& glyph) { return glyph.text == "\n"; }

std::set<uint32_t> source_boundaries_for(const std::vector<VisibleGlyphMetadata>& glyphs,
                                         uint32_t text_size)
{
    std::set<uint32_t> boundaries;
    boundaries.insert(0u);
    boundaries.insert(text_size);
    for (const auto& glyph : glyphs) {
        boundaries.insert(glyph.source_byte_begin);
        boundaries.insert(glyph.source_byte_end);
    }
    return boundaries;
}

std::size_t skip_leading_collapsible_whitespace(const std::vector<ShapedActiveGlyph>& glyphs,
                                                std::size_t index)
{
    while (index < glyphs.size() && is_collapsible_whitespace(glyphs[index].metadata->glyph)) {
        ++index;
    }
    return index;
}

std::size_t trim_trailing_collapsible_whitespace(const std::vector<ShapedActiveGlyph>& glyphs,
                                                 std::size_t begin, std::size_t end)
{
    while (end > begin && is_collapsible_whitespace(glyphs[end - 1].metadata->glyph)) {
        --end;
    }
    return end;
}

ActiveTextLayout make_base_layout(const core::RichTextDocument& document,
                                  const ActiveTextLayoutOptions& options,
                                  const VisibleTextPlan& plan)
{
    ActiveTextLayout layout;
    layout.bounds = options.bounds;
    layout.page_index = std::min(options.page_index, active_text_page_count(document) - 1u);
    layout.page_count = active_text_page_count(document);
    layout.page_break = layout.page_index + 1u < layout.page_count;
    layout.awaiting_continue = layout.page_break;
    layout.visible_glyph_count = plan.frame.visible_glyphs;
    layout.visible_text = plan.text;
    layout.time_seconds = options.time_seconds;
    return layout;
}

void apply_layout_alpha(ActiveTextLayout& layout, float alpha)
{
    layout.alpha = std::clamp(alpha, 0.0f, 1.0f);
    for (auto& glyph : layout.glyphs) {
        glyph.alpha = std::clamp(glyph.alpha * layout.alpha, 0.0f, 1.0f);
    }
}

TextIcon size_icon(const core::RichTextIcon& icon, float size,
                   const ActiveTextLayoutOptions& options)
{
    const Vec2 natural = options.icon_dimensions ? options.icon_dimensions(icon.asset_id) : Vec2{};
    const float height = natural.x > 0 && natural.y > 0 ? size * icon.scale : 0;
    return {.size = {height > 0 ? height * natural.x / natural.y : 0, height},
            .align = icon.align == "baseline" ? TextIconAlign::Baseline
                     : icon.align == "bottom" ? TextIconAlign::Bottom
                                              : TextIconAlign::Center};
}

void set_icon(ActiveTextGlyphVisual& visual, const core::RichTextIcon& icon)
{
    const Color tint = icon.tint == "current" ? visual.color : to_color(core::icon_tint(icon, {}));
    visual.icon = ActiveTextIconVisual{icon.asset_id, tint};
    // Current tint already includes the run's color alpha. Playback opacity is applied later.
    if (icon.tint == "current")
        visual.alpha = 1;
    else
        visual.alpha = std::clamp(visual.color.a, 0.0f, 1.0f);
    visual.scale = 1;
}

StyledText make_styled_text(const VisibleTextPlan& plan, const ActiveTextLayoutOptions& options)
{
    StyledText text;
    text.value = plan.text;
    text.fallback_font_aliases = options.fallback_font_aliases;
    text.bounds = options.bounds;
    text.align = options.alignment;
    text.wrap = options.wrap;
    text.language = options.language;

    text.spans.reserve(plan.glyphs.size());
    std::optional<std::size_t> previous_run;
    for (const auto& metadata : plan.glyphs) {
        if (metadata.glyph.text == "\n") {
            continue;
        }
        TextSpan span;
        const auto* named = named_style(metadata.glyph, options);
        span.source_byte_begin = metadata.source_byte_begin;
        span.source_byte_end = metadata.source_byte_end;
        span.font_alias = metadata.glyph.style.font_alias.empty()
                              ? (named ? named->font_alias : options.default_font_alias)
                              : metadata.glyph.style.font_alias;
        span.font_style = active_text_style_bits(metadata.glyph.style.font_style);
        span.size = resolved_glyph_size(metadata.glyph, options);
        if (metadata.icon)
            span.icon = size_icon(*metadata.icon, span.size, options);
        span.letter_spacing = named ? named->letter_spacing : options.letter_spacing;
        span.open_type_features = named ? named->open_type_features : options.open_type_features;
        span.line_height = named ? named->line_spacing : options.line_spacing;
        span.color = to_color(metadata.glyph.style.color);
        if (!metadata.glyph.style.explicit_color) {
            span.color = named ? named->color : options.default_color;
        }
        span.alpha = std::clamp(metadata.glyph.alpha, 0.0f, 1.0f);
        // A ligature may not consume text across an authored formatting or
        // pacing boundary: its single glyph cannot represent both metadata sets.
        if (!span.icon && !text.spans.empty()) {
            auto& previous = text.spans.back();
            if (previous.source_byte_end == span.source_byte_begin &&
                previous_run == metadata.glyph.run_index &&
                previous.font_alias == span.font_alias && previous.font_style == span.font_style &&
                previous.size == span.size && previous.letter_spacing == span.letter_spacing &&
                previous.open_type_features == span.open_type_features &&
                previous.line_height == span.line_height) {
                previous.source_byte_end = span.source_byte_end;
                continue;
            }
        }
        text.spans.push_back(std::move(span));
        previous_run = metadata.glyph.run_index;
    }
    if (text.spans.empty() && !text.value.empty()) {
        TextSpan span;
        span.source_byte_begin = 0;
        span.source_byte_end = static_cast<uint32_t>(text.value.size());
        span.font_alias = options.default_font_alias;
        span.size = options.default_text_size;
        span.letter_spacing = options.letter_spacing;
        span.open_type_features = options.open_type_features;
        span.line_height = options.line_spacing;
        span.color = options.default_color;
        text.spans.push_back(std::move(span));
    }
    return text;
}

} // namespace

std::size_t active_text_page_count(const core::RichTextDocument& document)
{
    const auto boundaries = active_text_page_boundaries(document);
    return std::max<std::size_t>(boundaries.size() - 1u, 1u);
}

core::RichTextDocument active_text_document_page(const core::RichTextDocument& document,
                                                 std::size_t page_index)
{
    const auto boundaries = active_text_page_boundaries(document);
    const std::size_t page_count = std::max<std::size_t>(boundaries.size() - 1u, 1u);
    page_index = std::min(page_index, page_count - 1u);
    const std::size_t begin = boundaries[page_index];
    const std::size_t end = std::min(boundaries[page_index + 1u], document.runs.size());

    core::RichTextDocument page;
    for (std::size_t index = begin; index < end; ++index) {
        page.runs.push_back(document.runs[index]);
        page.plain_text += document.runs[index].text;
    }
    if (end < document.runs.size()) {
        const auto authored =
            std::find_if(document.page_breaks.begin(), document.page_breaks.end(),
                         [end](const auto& page_break) { return page_break.run_index == end; });
        page.page_breaks.push_back(core::RichTextPageBreak{
            page.runs.size(), authored == document.page_breaks.end() ? 0 : authored->delay_ms});
    }
    return page;
}

std::optional<std::string> ActiveTextLayout::object_at(Vec2 logical_point) const
{
    for (const auto& span : object_spans) {
        for (const auto& rect : span.rects) {
            if (rect.contains(logical_point)) {
                return span.object_id;
            }
        }
    }
    return std::nullopt;
}

std::string active_text_visible_text(const core::RichTextDocument& document,
                                     const ActiveTextLayoutOptions& options)
{
    const auto page = active_text_document_page(document, options.page_index);
    return build_visible_text_plan(page, options).text;
}

ActiveTextLayout build_active_text_layout(const core::RichTextDocument& document,
                                          const ActiveTextLayoutOptions& options)
{
    const auto page = active_text_document_page(document, options.page_index);
    const auto plan = build_visible_text_plan(page, options);
    auto layout = make_base_layout(document, options, plan);

    std::unordered_map<std::string, std::size_t> object_indices;
    float x = options.bounds.x;
    float y = options.bounds.y;
    float line_width = 0.0f;
    float max_width = 0.0f;
    float current_line_height = std::max(options.default_text_size * options.line_spacing, 1.0f);

    const auto new_line = [&]() {
        max_width = std::max(max_width, line_width);
        x = options.bounds.x;
        y += current_line_height;
        line_width = 0.0f;
        current_line_height = std::max(options.default_text_size * options.line_spacing, 1.0f);
    };

    for (const auto& metadata : plan.glyphs) {
        const auto& glyph = metadata.glyph;
        const float size = resolved_glyph_size(glyph, options);
        const auto icon = metadata.icon ? size_icon(*metadata.icon, size, options) : TextIcon{};
        const float advance = metadata.icon        ? icon.size.x
                              : glyph.text == "\t" ? size
                                                   : size * 0.55f;
        const float line_height = std::max({size * options.line_spacing, 1.0f, icon.size.y});
        current_line_height = std::max(current_line_height, line_height);

        if (glyph.text == "\n") {
            new_line();
            continue;
        }
        if (options.bounds.width > 0.0f && x > options.bounds.x &&
            x + advance > options.bounds.x + options.bounds.width) {
            new_line();
        }
        if (options.bounds.height > 0.0f &&
            y + line_height > options.bounds.y + options.bounds.height) {
            break;
        }

        auto visual = make_visual(glyph, options);
        visual.source_byte_begin = metadata.source_byte_begin;
        visual.source_byte_end = metadata.source_byte_end;
        visual.bounds = {x, y, advance, metadata.icon ? icon.size.y : line_height};
        if (metadata.icon)
            set_icon(visual, *metadata.icon);
        add_object_span_rect(layout, object_indices, visual);

        layout.glyphs.push_back(std::move(visual));
        x += advance;
        line_width = x - options.bounds.x;
    }

    max_width = std::max(max_width, line_width);
    layout.metrics.width =
        options.bounds.width > 0.0f ? std::min(max_width, options.bounds.width) : max_width;
    layout.metrics.height =
        layout.glyphs.empty() ? 0.0f : (y - options.bounds.y) + current_line_height;
    layout.metrics.line_height = current_line_height;
    layout.metrics.line_count =
        layout.glyphs.empty()
            ? 0u
            : static_cast<uint32_t>(
                  std::floor((layout.metrics.height + 0.5f) / std::max(current_line_height, 1.0f)));
    apply_layout_alpha(layout, options.alpha);
    return layout;
}

ActiveTextLayout build_active_text_layout(const core::RichTextDocument& document,
                                          const ActiveTextLayoutOptions& options,
                                          const TextLayout& shaped_layout)
{
    const auto page = active_text_document_page(document, options.page_index);
    const auto plan = build_visible_text_plan(page, options);
    auto layout = make_base_layout(document, options, plan);
    layout.bounds = shaped_layout.bounds;
    layout.metrics = shaped_layout.metrics;
    layout.used_shaped_layout = true;

    std::unordered_map<std::string, std::size_t> object_indices;
    const float line_height =
        std::max(shaped_layout.metrics.line_height,
                 std::max(options.default_text_size * options.line_spacing, 1.0f));

    // HarfBuzz emits visual order, which differs from logical order for bidi runs.
    std::set<uint32_t> cluster_starts;
    for (const auto& line : shaped_layout.lines)
        for (const auto& run : line.visual_runs)
            for (const auto& glyph : run.glyphs)
                cluster_starts.insert(glyph.source_byte_begin);
    const std::vector<uint32_t> clusters(cluster_starts.begin(), cluster_starts.end());
    const auto full_plan = build_visible_text_plan(page, options, 1.0f);
    const float feather =
        std::isfinite(options.reveal_feather_glyphs) && options.reveal_feather_glyphs > 0.0f
            ? options.reveal_feather_glyphs
            : 1.0f;
    layout.logical_cluster_count = clusters.size();
    layout.source_grapheme_count = full_plan.glyphs.size();

    std::size_t line_index = 0;
    for (const auto& line : shaped_layout.lines) {
        for (const auto& run : line.visual_runs) {
            for (const auto& positioned : run.glyphs) {
                const auto* metadata = metadata_for_range(
                    full_plan.glyphs, positioned.source_byte_begin, positioned.source_byte_end);
                if (!metadata) {
                    continue;
                }
                if (metadata->glyph.text == "\n") {
                    continue;
                }

                const auto cluster =
                    static_cast<std::size_t>(std::lower_bound(clusters.begin(), clusters.end(),
                                                              positioned.source_byte_begin) -
                                             clusters.begin());
                float reveal = active_text_cluster_reveal(options.reveal_progress, feather,
                                                          clusters.size(), cluster);
                const auto end = std::lower_bound(
                    full_plan.glyphs.begin(), full_plan.glyphs.end(), positioned.source_byte_end,
                    [](const auto& item, uint32_t byte) { return item.source_byte_begin < byte; });
                const auto begin_grapheme =
                    static_cast<std::size_t>(metadata - full_plan.glyphs.data());
                const auto end_grapheme = static_cast<std::size_t>(end - full_plan.glyphs.begin());
                if (options.source_range_reveal)
                    reveal = active_text_source_reveal(options.reveal_progress,
                                                       layout.source_grapheme_count, begin_grapheme,
                                                       end_grapheme);
                if (reveal <= 0.0f)
                    continue;
                auto visual = make_visual(metadata->glyph, options);
                visual.source_grapheme_begin = begin_grapheme;
                visual.source_grapheme_end = end_grapheme;
                visual.cluster_index = cluster;
                visual.normalized_cluster_index =
                    static_cast<float>(cluster) /
                    static_cast<float>(std::max<std::size_t>(clusters.size() - 1, 1));
                visual.line_index = line_index;
                visual.glyph_reveal_progress = reveal;
                visual.source_byte_begin = positioned.source_byte_begin;
                visual.source_byte_end = positioned.source_byte_end;
                visual.shaped_glyph = positioned;
                visual.has_shaped_glyph = true;

                const float advance_width = std::max(positioned.advance.x, 1.0f);
                const float height = line.height > 0 ? line.height : line_height;
                visual.bounds = {positioned.position.x, line.baseline - height, advance_width,
                                 height};
                if (metadata->icon) {
                    set_icon(visual, *metadata->icon);
                    visual.bounds = {positioned.position.x, line.baseline + positioned.offset.y,
                                     positioned.advance.x,
                                     positioned.logical_pixel_size * metadata->icon->scale};
                }
                add_object_span_rect(layout, object_indices, visual);
                layout.glyphs.push_back(std::move(visual));
            }
        }
        ++line_index;
    }

    apply_layout_alpha(layout, options.alpha);
    return layout;
}

float active_text_cluster_reveal(double reveal, double feather, std::size_t count,
                                 std::size_t cluster) noexcept
{
    if (!count || cluster >= count || reveal <= 0.0)
        return 0.0f;
    if (reveal >= 1.0)
        return 1.0f;
    return static_cast<float>(std::clamp(
        (reveal * (static_cast<double>(count) + feather - 1.0) - static_cast<double>(cluster)) /
            feather,
        0.0, 1.0));
}

float active_text_source_reveal(double reveal, std::size_t count, std::size_t begin,
                                std::size_t end) noexcept
{
    if (!count || begin >= count || reveal <= 0.0)
        return 0.0f;
    if (reveal >= 1.0)
        return 1.0f;
    double cursor = reveal * count;
    if (std::abs(cursor - std::round(cursor)) < 1e-5)
        cursor = std::round(cursor);
    const double extent = end > begin ? static_cast<double>(end - begin) : 1.0;
    return static_cast<float>(std::clamp((cursor - begin) / extent, 0.0, 1.0));
}

ActiveTextLayout build_active_text_layout(const core::RichTextDocument& document,
                                          const ActiveTextLayoutOptions& options,
                                          const ActiveTextStyledShaper& shape_text)
{
    if (!shape_text) {
        return build_active_text_layout(document, options);
    }
    const auto page = active_text_document_page(document, options.page_index);
    const auto full_plan = build_visible_text_plan(page, options, 1.0f);
    auto styled = make_styled_text(full_plan, options);
    auto shaped = shape_text(styled);
    if (shaped.lines.empty()) {
        return build_active_text_layout(document, options);
    }
    return build_active_text_layout(document, options, shaped);
}

ActiveTextLayout build_active_text_layout(const core::RichTextDocument& document,
                                          const ActiveTextLayoutOptions& options, FontHandle font,
                                          const ActiveTextShaper& shape_text)
{
    const auto page = active_text_document_page(document, options.page_index);
    const auto full_plan = build_visible_text_plan(page, options, 1.0f);
    const auto visible_plan = build_visible_text_plan(page, options);
    auto layout = make_base_layout(document, options, visible_plan);
    layout.used_shaped_layout = true;

    if (!font || !shape_text) {
        return build_active_text_layout(document, options);
    }

    const std::size_t visible_glyph_count = visible_plan.frame.visible_glyphs;
    std::vector<ShapedActiveGlyph> shaped_glyphs;
    shaped_glyphs.reserve(full_plan.glyphs.size());
    const auto source_boundaries =
        source_boundaries_for(full_plan.glyphs, static_cast<uint32_t>(full_plan.text.size()));
    const auto breaks = text::collect_text_breaks(full_plan.text, options.language);

    for (const auto& metadata : full_plan.glyphs) {
        const auto& glyph = metadata.glyph;
        ShapedActiveGlyph shaped_glyph;
        shaped_glyph.metadata = &metadata;
        const float size = resolved_glyph_size(glyph, options);
        shaped_glyph.line_height = std::max(size * options.line_spacing, 1.0f);

        if (metadata.icon) {
            const auto icon = size_icon(*metadata.icon, size, options);
            shaped_glyph.advance = icon.size.x;
            shaped_glyph.line_height = std::max(shaped_glyph.line_height, icon.size.y);
        } else if (!is_hard_break(glyph)) {
            Text text;
            text.value = glyph.text;
            text.font = font;
            text.bounds = {0.0f, 0.0f, 0.0f, 0.0f};
            text.style.size = size;
            text.style.letter_spacing = options.letter_spacing;
            text.style.open_type_features = options.open_type_features;
            text.style.line_height = options.line_spacing;
            text.wrap = TextWrap::NoWrap;
            text.align = TextAlign::Start;
            text.language = options.language;
            const auto shaped = shape_text(text);

            shaped_glyph.advance = glyph.text == "\t" ? size : size * 0.55f;
            if (!shaped.lines.empty() && !shaped.lines.front().visual_runs.empty() &&
                !shaped.lines.front().visual_runs.front().glyphs.empty()) {
                shaped_glyph.positioned = shaped.lines.front().visual_runs.front().glyphs.front();
                shaped_glyph.advance = std::max(shaped_glyph.positioned.advance.x, 1.0f);
                shaped_glyph.has_positioned = true;
            }
        }
        shaped_glyphs.push_back(shaped_glyph);
    }

    std::unordered_map<std::string, std::size_t> object_indices;
    float y = options.bounds.y;
    float max_width = 0.0f;
    float max_line_height = std::max(options.default_text_size * options.line_spacing, 1.0f);
    uint32_t line_count = 0;

    const auto emit_line = [&](std::size_t begin, std::size_t end) {
        begin = skip_leading_collapsible_whitespace(shaped_glyphs, begin);
        end = trim_trailing_collapsible_whitespace(shaped_glyphs, begin, end);
        if (begin >= end) {
            return;
        }

        float x = options.bounds.x;
        float line_height = std::max(options.default_text_size * options.line_spacing, 1.0f);
        for (std::size_t i = begin; i < end; ++i) {
            line_height = std::max(line_height, shaped_glyphs[i].line_height);
        }
        for (std::size_t i = begin; i < end; ++i) {
            const auto& shaped_glyph = shaped_glyphs[i];
            const auto& metadata = *shaped_glyph.metadata;
            const auto& glyph = metadata.glyph;
            if (glyph.glyph_index < visible_glyph_count) {
                auto visual = make_visual(glyph, options);
                visual.source_byte_begin = metadata.source_byte_begin;
                visual.source_byte_end = metadata.source_byte_end;
                visual.bounds = {x, y, shaped_glyph.advance, line_height};
                if (metadata.icon) {
                    set_icon(visual, *metadata.icon);
                    visual.bounds.height =
                        resolved_glyph_size(glyph, options) * metadata.icon->scale;
                }
                if (shaped_glyph.has_positioned) {
                    auto positioned = shaped_glyph.positioned;
                    positioned.source_byte_begin = metadata.source_byte_begin;
                    positioned.source_byte_end = metadata.source_byte_end;
                    positioned.position = {x,
                                           y + std::max(resolved_glyph_size(glyph, options), 1.0f)};
                    positioned.synthetic_font_style =
                        active_text_style_bits(glyph.style.font_style) &
                        (TextFontBold | TextFontItalic);
                    positioned.logical_pixel_size = resolved_glyph_size(glyph, options);
                    visual.shaped_glyph = positioned;
                    visual.has_shaped_glyph = true;
                }
                add_object_span_rect(layout, object_indices, visual);
                layout.glyphs.push_back(std::move(visual));
            }
            x += shaped_glyph.advance;
        }

        max_width = std::max(max_width, x - options.bounds.x);
        max_line_height = std::max(max_line_height, line_height);
        y += line_height;
        ++line_count;
    };

    const float wrap_width = options.bounds.width;
    std::size_t line_begin = skip_leading_collapsible_whitespace(shaped_glyphs, 0);
    std::size_t candidate_break = line_begin;
    float line_width = 0.0f;

    for (std::size_t index = line_begin; index < shaped_glyphs.size(); ++index) {
        const auto& glyph = shaped_glyphs[index].metadata->glyph;
        if (is_hard_break(glyph)) {
            emit_line(line_begin, index);
            line_begin = skip_leading_collapsible_whitespace(shaped_glyphs, index + 1u);
            index = line_begin == 0 ? 0 : line_begin - 1u;
            candidate_break = line_begin;
            line_width = 0.0f;
            continue;
        }

        const float next_width = line_width + shaped_glyphs[index].advance;
        const bool legal_break_after = text::text_legal_line_break_boundary(
            full_plan.text, breaks, shaped_glyphs[index].metadata->source_byte_end,
            source_boundaries);
        if (wrap_width > 0.0f && line_width > 0.0f && next_width > wrap_width) {
            if (candidate_break > line_begin) {
                emit_line(line_begin, candidate_break);
                line_begin = skip_leading_collapsible_whitespace(shaped_glyphs, candidate_break);
                index = line_begin == 0 ? 0 : line_begin - 1u;
                candidate_break = line_begin;
                line_width = 0.0f;
                continue;
            }
            emit_line(line_begin, index);
            line_begin = index;
            candidate_break = line_begin;
            line_width = 0.0f;
            --index;
            continue;
        }

        line_width = next_width;
        if (legal_break_after) {
            candidate_break = index + 1u;
        }
        if (text::text_mandatory_line_break_boundary(full_plan.text, breaks,
                                                     shaped_glyphs[index].metadata->source_byte_end,
                                                     source_boundaries)) {
            emit_line(line_begin, index + 1u);
            line_begin = skip_leading_collapsible_whitespace(shaped_glyphs, index + 1u);
            index = line_begin == 0 ? 0 : line_begin - 1u;
            candidate_break = line_begin;
            line_width = 0.0f;
        }
    }
    emit_line(line_begin, shaped_glyphs.size());
    layout.metrics.width =
        options.bounds.width > 0.0f ? std::min(max_width, options.bounds.width) : max_width;
    layout.metrics.height = line_count == 0 ? 0.0f : (y - options.bounds.y);
    layout.metrics.line_height = max_line_height;
    layout.metrics.line_count = line_count;
    layout.bounds.height = std::max(layout.bounds.height, layout.metrics.height);
    apply_layout_alpha(layout, options.alpha);
    return layout;
}

} // namespace noveltea
