#include "internal.hpp"
#include "noveltea/core/compiled_project_codec.hpp"

#include <charconv>

namespace noveltea::core::compiled::wire::detail {
namespace {

using Json = jsoncons::json;

template<class F>
void optional_field(const Json& object, const char* key, const std::string& path, F decode)
{
    if (const auto* found = json_access::member(object, key))
        decode(*found, pointer_child(path, key));
}

template<class F>
void record(Decoder& decoder, const Json& value, const std::string& path, F decode)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected an object.", path);
        return;
    }
    for (const auto& entry : value.object_range())
        decode(std::string(entry.key()), entry.value(), pointer_child(path, entry.key()));
}

std::optional<MaterialColorValue> color(Decoder& decoder, const Json& value,
                                        const std::string& path)
{
    const auto text = decoder.string(value, path);
    if (!text)
        return std::nullopt;
    const auto fail = [&]() -> std::optional<MaterialColorValue> {
        decoder.error(k_code_type, "Expected a hexadecimal RGB or RGBA color.", path);
        return std::nullopt;
    };
    if ((text->size() != 4 && text->size() != 7 && text->size() != 9) || text->front() != '#')
        return fail();
    const auto width = text->size() == 4 ? 1u : 2u;
    unsigned channels[]{0, 0, 0, 255};
    for (std::size_t i = 0; i < (text->size() - 1) / width; ++i) {
        const auto* start = text->data() + 1 + i * width;
        const auto end = start + width;
        const auto parsed = std::from_chars(start, end, channels[i], 16);
        if (parsed.ec != std::errc{} || parsed.ptr != end)
            return fail();
        if (width == 1)
            channels[i] *= 17;
    }
    return MaterialColorValue{channels[0] / 255.0, channels[1] / 255.0, channels[2] / 255.0,
                              channels[3] / 255.0};
}

template<class Fields>
void metrics(Decoder& decoder, const Json& value, const std::string& path, Fields& fields)
{
    optional_field(value, "fontFamily", path, [&](const auto& item, const auto& pointer) {
        fields.font_family = decoder.id<FontFamilyId>(item, pointer);
    });
    optional_field(value, "lineHeight", path, [&](const auto& item, const auto& pointer) {
        fields.line_height = decoder.finite_number(item, pointer);
    });
    optional_field(value, "letterSpacing", path, [&](const auto& item, const auto& pointer) {
        fields.letter_spacing = decoder.finite_number(item, pointer);
    });
}

std::optional<FontFamilyDefinition> family(Decoder& decoder, const Json& value,
                                           const std::string& path)
{
    if (!decoder.object(value, path,
                        {"regular", "bold", "italic", "boldItalic", "syntheticStyles"}))
        return std::nullopt;
    const auto* regular = decoder.member(value, "regular", path);
    const auto face = [&](const Json& item, const std::string& pointer) {
        return decode_reference<AssetId>(decoder, item, pointer, "asset");
    };
    const auto id = regular ? face(*regular, pointer_child(path, "regular")) : std::nullopt;
    if (!id)
        return std::nullopt;
    FontFamilyDefinition result{*id, {}, {}, {}, true};
    optional_field(value, "bold", path, [&](const auto& item, const auto& pointer) {
        result.bold = face(item, pointer);
    });
    optional_field(value, "italic", path, [&](const auto& item, const auto& pointer) {
        result.italic = face(item, pointer);
    });
    optional_field(value, "boldItalic", path, [&](const auto& item, const auto& pointer) {
        result.bold_italic = face(item, pointer);
    });
    if (const auto* synthetic = decoder.member(value, "syntheticStyles", path))
        result.synthetic_styles =
            decoder.boolean(*synthetic, pointer_child(path, "syntheticStyles")).value_or(true);
    return result;
}

TextStyleDefinition style(Decoder& decoder, const Json& value, const std::string& path)
{
    TextStyleDefinition result;
    if (!decoder.object(value, path,
                        {"extends", "fontFamily", "size", "color", "lineHeight", "letterSpacing",
                         "openTypeFeatures", "outline", "shadow", "glow", "material", "speechBlip",
                         "localeOverrides"}))
        return result;
    auto& fields = result.fields;
    metrics(decoder, value, path, fields);
    optional_field(value, "extends", path, [&](const auto& item, const auto& pointer) {
        result.extends = decoder.id<TextStyleId>(item, pointer);
    });
    optional_field(value, "size", path, [&](const auto& item, const auto& pointer) {
        fields.size = decoder.finite_number(item, pointer);
    });
    optional_field(value, "color", path, [&](const auto& item, const auto& pointer) {
        fields.color = color(decoder, item, pointer);
    });
    optional_field(value, "openTypeFeatures", path, [&](const auto& item, const auto& pointer) {
        record(decoder, item, pointer, [&](const auto& key, const auto& setting, const auto& p) {
            if (const auto feature = decoder.unsigned_integer<std::uint32_t>(setting, p))
                fields.open_type_features.emplace(key, *feature);
        });
    });
    const auto required_color = [&](const Json& item, const std::string& p) {
        const auto* member = decoder.member(item, "color", p);
        return member ? color(decoder, *member, pointer_child(p, "color")) : std::nullopt;
    };
    const auto number = [&](const Json& item, const std::string& p, const char* name) {
        const auto* member = decoder.member(item, name, p);
        return member ? decoder.finite_number(*member, pointer_child(p, name)) : std::nullopt;
    };
    optional_field(value, "outline", path, [&](const auto& item, const auto& p) {
        if (!decoder.object(item, p, {"color", "size"}))
            return;
        const auto c = required_color(item, p);
        const auto size = number(item, p, "size");
        if (c && size)
            fields.outline = TextOutline{*c, *size};
    });
    optional_field(value, "shadow", path, [&](const auto& item, const auto& p) {
        if (!decoder.object(item, p, {"color", "offset", "softness"}))
            return;
        const auto c = required_color(item, p);
        const auto* offset = decoder.member(item, "offset", p);
        const auto vector =
            offset ? decode_vector2(decoder, *offset, pointer_child(p, "offset")) : std::nullopt;
        const auto softness = number(item, p, "softness");
        if (c && vector && softness)
            fields.shadow = TextShadow{*c, *vector, *softness};
    });
    optional_field(value, "glow", path, [&](const auto& item, const auto& p) {
        if (!decoder.object(item, p, {"color", "radius", "intensity"}))
            return;
        const auto c = required_color(item, p);
        const auto radius = number(item, p, "radius");
        const auto intensity = number(item, p, "intensity");
        if (c && radius && intensity)
            fields.glow = TextGlow{*c, *radius, *intensity};
    });
    optional_field(value, "material", path, [&](const auto& item, const auto& pointer) {
        fields.material = decode_material_application(decoder, item, pointer);
    });
    optional_field(value, "speechBlip", path, [&](const auto& item, const auto& pointer) {
        fields.speech_blip = decode_speech_blip_config(decoder, item, pointer);
    });
    optional_field(value, "localeOverrides", path, [&](const auto& item, const auto& pointer) {
        record(decoder, item, pointer, [&](const auto& key, const auto& override, const auto& p) {
            if (!decoder.object(override, p,
                                {"fontFamily", "sizeScale", "lineHeight", "letterSpacing"}))
                return;
            TextLocaleOverride fields;
            metrics(decoder, override, p, fields);
            optional_field(override, "sizeScale", p, [&](const auto& scale, const auto& s) {
                fields.size_scale = decoder.finite_number(scale, s);
            });
            result.locale_overrides.emplace(key, std::move(fields));
        });
    });
    return result;
}

} // namespace

std::optional<SpeechBlipConfig> decode_speech_blip_config(Decoder& decoder, const Json& value,
                                                          const std::string& path)
{
    if (!decoder.object(value, path,
                        {"asset", "gain", "cadenceGraphemes", "minIntervalMs", "pitchJitter",
                         "skipWhitespace", "skipPunctuation"}))
        return std::nullopt;
    const auto* asset_value = decoder.member(value, "asset", path);
    const auto asset = asset_value
                           ? decode_reference<AssetId>(decoder, *asset_value,
                                                       pointer_child(path, "asset"), "asset")
                           : std::nullopt;
    if (!asset)
        return std::nullopt;
    SpeechBlipConfig result{.asset = *asset};
    bool ok = true;
    optional_field(value, "gain", path, [&](const auto& item, const auto& pointer) {
        const auto parsed = decoder.finite_number(item, pointer);
        if (parsed)
            result.gain = *parsed;
        else
            ok = false;
    });
    optional_field(value, "cadenceGraphemes", path, [&](const auto& item, const auto& pointer) {
        const auto parsed = decoder.unsigned_integer<std::uint32_t>(item, pointer);
        if (parsed)
            result.cadence_graphemes = *parsed;
        else
            ok = false;
    });
    optional_field(value, "minIntervalMs", path, [&](const auto& item, const auto& pointer) {
        const auto parsed = decoder.unsigned_integer<std::uint32_t>(item, pointer);
        if (parsed)
            result.min_interval_ms = *parsed;
        else
            ok = false;
    });
    optional_field(value, "pitchJitter", path, [&](const auto& item, const auto& pointer) {
        const auto parsed = decoder.finite_number(item, pointer);
        if (parsed)
            result.pitch_jitter = *parsed;
        else
            ok = false;
    });
    optional_field(value, "skipWhitespace", path, [&](const auto& item, const auto& pointer) {
        const auto parsed = decoder.boolean(item, pointer);
        if (parsed)
            result.skip_whitespace = *parsed;
        else
            ok = false;
    });
    optional_field(value, "skipPunctuation", path, [&](const auto& item, const auto& pointer) {
        const auto parsed = decoder.boolean(item, pointer);
        if (parsed)
            result.skip_punctuation = *parsed;
        else
            ok = false;
    });
    if (!ok)
        return std::nullopt;
    return result;
}

std::optional<SpeechBlipOverride> decode_speech_blip_override(Decoder& decoder, const Json& value,
                                                              const std::string& path)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected an object.", path);
        return std::nullopt;
    }
    if (const auto* enabled = json_access::member(value, "enabled")) {
        if (!decoder.object(value, path, {"enabled"}))
            return std::nullopt;
        const auto parsed = decoder.boolean(*enabled, pointer_child(path, "enabled"));
        if (!parsed)
            return std::nullopt;
        if (*parsed) {
            decoder.error(k_code_type, "Speech blip disable override requires 'enabled': false.",
                          pointer_child(path, "enabled"));
            return std::nullopt;
        }
        return SpeechBlipOverride{SpeechBlipDisabled{}};
    }
    auto config = decode_speech_blip_config(decoder, value, path);
    if (!config)
        return std::nullopt;
    return SpeechBlipOverride{std::move(*config)};
}

Typography decode_typography(Decoder& decoder, const Json& document)
{
    Typography result;
    const auto* found = json_access::member(document, "typography");
    if (!found)
        return result;
    const auto& value = *found;
    const std::string path = "/typography";
    if (!decoder.object(
            value, path,
            {"defaultFontFamily", "defaultStyle", "fallbackFontStack", "fontFamilies", "styles"}))
        return result;
    optional_field(value, "defaultFontFamily", path, [&](const auto& item, const auto& p) {
        result.default_font_family = decoder.id<FontFamilyId>(item, p);
    });
    optional_field(value, "defaultStyle", path, [&](const auto& item, const auto& p) {
        result.default_style = decoder.id<TextStyleId>(item, p);
    });
    if (const auto* stack = decoder.member(value, "fallbackFontStack", path)) {
        auto decoded = decoder.array<FontFamilyId>(
            *stack, path + "/fallbackFontStack",
            [&](const auto& item, const auto& p) { return decoder.id<FontFamilyId>(item, p); });
        if (decoded)
            result.fallback_font_stack = std::move(*decoded);
    }
    if (const auto* families = decoder.member(value, "fontFamilies", path))
        record(decoder, *families, path + "/fontFamilies",
               [&](const auto& key, const auto& item, const auto& p) {
                   const auto id = decoder.id<FontFamilyId>(Json(key), p);
                   const auto decoded = family(decoder, item, p);
                   if (id && decoded)
                       result.font_families.emplace(*id, *decoded);
               });
    if (const auto* styles = decoder.member(value, "styles", path))
        record(decoder, *styles, path + "/styles",
               [&](const auto& key, const auto& item, const auto& p) {
                   if (const auto id = decoder.id<TextStyleId>(Json(key), p))
                       result.styles.emplace(*id, style(decoder, item, p));
               });
    return result;
}

} // namespace noveltea::core::compiled::wire::detail

namespace noveltea::core {

Result<compiled::Typography, Diagnostics> decode_compiled_typography(const jsoncons::json& document,
                                                                     std::string source_path)
{
    compiled::wire::detail::Decoder decoder(std::move(source_path));
    auto result = compiled::wire::detail::decode_typography(decoder, document);
    auto diagnostics = decoder.take_diagnostics();
    if (!diagnostics.empty())
        return Result<compiled::Typography, Diagnostics>::failure(std::move(diagnostics));
    return Result<compiled::Typography, Diagnostics>::success(std::move(result));
}

} // namespace noveltea::core
