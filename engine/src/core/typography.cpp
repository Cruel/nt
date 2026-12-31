#include "noveltea/core/typography.hpp"
#include "noveltea/core/compiled_project.hpp"

#include <algorithm>
#include <cmath>
#include <set>

namespace noveltea::core::compiled {
namespace {

template<class T> void replace(T& target, const std::optional<T>& value)
{
    if (value)
        target = *value;
}

template<class T> void replace(std::optional<T>& target, const std::optional<T>& value)
{
    if (value)
        target = value;
}

void apply(ResolvedTypography& target, const TextStyleFields& fields)
{
    replace(target.font_family, fields.font_family);
    replace(target.size, fields.size);
    replace(target.color, fields.color);
    replace(target.line_height, fields.line_height);
    replace(target.letter_spacing, fields.letter_spacing);
    for (const auto& [tag, value] : fields.open_type_features)
        target.open_type_features.insert_or_assign(tag, value);
    replace(target.outline, fields.outline);
    replace(target.shadow, fields.shadow);
    replace(target.glow, fields.glow);
    replace(target.material, fields.material);
    replace(target.speech_blip, fields.speech_blip);
}

void merge(TextLocaleOverride& target, const TextLocaleOverride& fields)
{
    replace(target.font_family, fields.font_family);
    replace(target.size_scale, fields.size_scale);
    replace(target.line_height, fields.line_height);
    replace(target.letter_spacing, fields.letter_spacing);
}

using Resolution = Result<ResolvedTypography, Diagnostics>;

Resolution failure(std::string code, std::string message)
{
    return Resolution::failure({Diagnostic{
        .code = std::move(code), .message = std::move(message), .source_path = "typography.yaml"}});
}

bool in_range(double value, double minimum, double maximum)
{
    return std::isfinite(value) && value >= minimum && value <= maximum;
}

bool valid_color(const MaterialColorValue& color)
{
    return in_range(color.r, 0, 1) && in_range(color.g, 0, 1) && in_range(color.b, 0, 1) &&
           in_range(color.a, 0, 1);
}

Resolution resolve_base(const Typography& typography, const Localization& localization,
                        std::string_view locale, const std::optional<TextStyleId>& style)
{
    ResolvedTypography result{
        .font_family = typography.default_font_family.value_or(FontFamilyId::create("sys").value()),
    };
    std::vector<const TextStyleDefinition*> styles;
    std::set<TextStyleId> seen_styles;
    auto current = style ? style : typography.default_style;
    while (current) {
        if (!seen_styles.insert(*current).second)
            return failure("typography.extends_cycle",
                           "Text Style inheritance cycle: " + current->text());
        const auto found = typography.styles.find(*current);
        if (found == typography.styles.end())
            return failure("typography.unknown_style", "Unknown Text Style: " + current->text());
        styles.push_back(&found->second);
        current = found->second.extends;
    }

    std::map<std::string, TextLocaleOverride> locale_overrides;
    for (auto it = styles.rbegin(); it != styles.rend(); ++it) {
        apply(result, (*it)->fields);
        for (const auto& [key, fields] : (*it)->locale_overrides)
            merge(locale_overrides[key], fields);
    }

    std::vector<std::string> locales;
    std::set<std::string> seen_locales;
    std::string active(locale.empty() ? localization.default_locale : locale);
    while (!active.empty()) {
        if (!seen_locales.insert(active).second)
            return failure("typography.locale_cycle", "Locale parent cycle: " + active);
        const auto found =
            std::find_if(localization.locales.begin(), localization.locales.end(),
                         [&](const auto& definition) { return definition.locale == active; });
        if (found == localization.locales.end())
            return failure("typography.unknown_locale", "Unknown locale: " + active);
        locales.push_back(active);
        active = found->parent_locale.value_or("");
    }
    TextLocaleOverride effective_locale;
    for (auto it = locales.rbegin(); it != locales.rend(); ++it) {
        if (const auto found = locale_overrides.find(*it); found != locale_overrides.end())
            merge(effective_locale, found->second);
    }
    replace(result.font_family, effective_locale.font_family);
    replace(result.line_height, effective_locale.line_height);
    replace(result.letter_spacing, effective_locale.letter_spacing);
    if (effective_locale.size_scale)
        result.size *= *effective_locale.size_scale;
    return Resolution::success(std::move(result));
}

} // namespace

Result<ResolvedTypography, Diagnostics>
resolve_typography(const Typography& typography, const Localization& localization,
                   std::string_view locale, const std::optional<TextStyleId>& style,
                   const std::vector<TypographyInlineOverride>& inline_overrides)
{
    auto result = resolve_base(typography, localization, locale, style);
    if (!result)
        return result;
    for (const auto& entry : inline_overrides) {
        if (entry.style) {
            result = resolve_base(typography, localization, locale, entry.style);
            if (!result)
                return result;
        }
        apply(result.value(), entry.fields);
    }
    auto& resolved = result.value();
    if (resolved.font_family.text() != "sys") {
        const auto found = typography.font_families.find(resolved.font_family);
        if (found == typography.font_families.end())
            return failure("typography.unknown_family",
                           "Unknown Font Family: " + resolved.font_family.text());
        resolved.synthetic_styles = found->second.synthetic_styles;
    }
    if (!in_range(resolved.size, 4, 512) || !std::isfinite(resolved.line_height) ||
        resolved.line_height <= 0 || !std::isfinite(resolved.letter_spacing) ||
        !valid_color(resolved.color))
        return failure("typography.invalid_style", "Invalid resolved Text Style metrics or color");
    if (resolved.outline &&
        (!in_range(resolved.outline->size, 0, 6) || !valid_color(resolved.outline->color)))
        return failure("typography.invalid_outline", "Invalid Text Style outline");
    if (resolved.shadow &&
        (!std::isfinite(resolved.shadow->offset.x) || !std::isfinite(resolved.shadow->offset.y) ||
         !std::isfinite(resolved.shadow->softness) || resolved.shadow->softness < 0 ||
         !valid_color(resolved.shadow->color)))
        return failure("typography.invalid_shadow", "Invalid Text Style shadow");
    if (resolved.glow &&
        (!in_range(resolved.glow->radius, 0, 6) || !std::isfinite(resolved.glow->intensity) ||
         resolved.glow->intensity < 0 || !valid_color(resolved.glow->color)))
        return failure("typography.invalid_glow", "Invalid Text Style glow");
    if (resolved.speech_blip && (!in_range(resolved.speech_blip->gain, 0, 1) ||
                                 resolved.speech_blip->cadence_graphemes < 1 ||
                                 resolved.speech_blip->cadence_graphemes > 64 ||
                                 resolved.speech_blip->min_interval_ms > 5000 ||
                                 !in_range(resolved.speech_blip->pitch_jitter, 0, 0.5)))
        return failure("typography.invalid_speech_blip", "Invalid Text Style speech blip");
    return result;
}

TypographyFaceSelection select_typography_face(const FontFamilyDefinition& family, bool bold,
                                               bool italic)
{
    if (bold && italic && family.bold_italic)
        return {*family.bold_italic};
    if (bold && !italic && family.bold)
        return {*family.bold};
    if (italic && !bold && family.italic)
        return {*family.italic};
    if (!bold && !italic)
        return {family.regular};
    if (!family.synthetic_styles)
        return {family.regular, false, false, true};
    if (bold && italic) {
        if (family.italic)
            return {*family.italic, true, false};
        if (family.bold)
            return {*family.bold, false, true};
    }
    return {family.regular, bold, italic};
}

std::optional<SpeechBlipConfig>
resolve_speech_blip(const std::optional<SpeechBlipConfig>& style_blip,
                    const std::optional<SpeechBlipOverride>& character_override) noexcept
{
    if (!character_override)
        return style_blip;
    if (const auto* config = std::get_if<SpeechBlipConfig>(&*character_override))
        return *config;
    return std::nullopt;
}

} // namespace noveltea::core::compiled
