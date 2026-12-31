#include "noveltea/core/rich_text_codec.hpp"

#include "noveltea/core/json_access.hpp"
#include "material_parameter_lut_json.hpp"

#include <jsoncons/json.hpp>

#include <array>
#include <cstdint>
#include <cmath>
#include <string>
#include <type_traits>
#include <utility>

namespace noveltea::core {
namespace {

jsoncons::json encode_color(const RichTextColor& color)
{
    return jsoncons::json::object({{"r", color.r}, {"g", color.g}, {"b", color.b}, {"a", color.a}});
}

jsoncons::json encode_material_value(const RichTextMaterialValue& value)
{
    return std::visit(
        [](const auto& item) -> jsoncons::json {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, RichTextMaterialColor>)
                return jsoncons::json::object(
                    {{"kind", "color"},
                     {"value", jsoncons::json::array({item.r, item.g, item.b, item.a})}});
            else if constexpr (std::is_same_v<T, std::array<float, 2>> ||
                               std::is_same_v<T, std::array<float, 3>> ||
                               std::is_same_v<T, std::array<float, 4>>)
                return jsoncons::json::object(
                    {{"kind", "vector"},
                     {"value",
                      jsoncons::json(jsoncons::json_array_arg, item.begin(), item.end())}});
            else if constexpr (std::is_same_v<T, bool>)
                return jsoncons::json::object({{"kind", "bool"}, {"value", item}});
            else if constexpr (std::is_same_v<T, int>)
                return jsoncons::json::object({{"kind", "int"}, {"value", item}});
            else if constexpr (std::is_same_v<T, MaterialCurveValue>)
                return jsoncons::json::object(
                    {{"kind", "curve"}, {"value", material_curve_to_json(item)}});
            else if constexpr (std::is_same_v<T, MaterialGradientValue>)
                return jsoncons::json::object(
                    {{"kind", "gradient"}, {"value", material_gradient_to_json(item)}});
            else
                return jsoncons::json::object({{"kind", "float"}, {"value", item}});
        },
        value);
}

jsoncons::json encode_style(const RichTextStyle& style)
{
    jsoncons::json attributes = jsoncons::json::array();
    for (const auto& attribute : style.material_attributes)
        attributes.push_back(
            jsoncons::json::object({{"name", attribute.name}, {"value", attribute.value}}));
    jsoncons::json overrides = jsoncons::json::array();
    for (const auto& override_value : style.material_overrides) {
        overrides.push_back(
            jsoncons::json::object({{"name", override_value.name},
                                    {"value", encode_material_value(override_value.value)}}));
    }
    return jsoncons::json::object({
        {"style_id", style.style_id},
        {"font_alias", style.font_alias},
        {"material_id", style.material_id},
        {"material_attributes", std::move(attributes)},
        {"material_overrides", std::move(overrides)},
        {"object_id", style.object_id},
        {"font_size", style.font_size},
        {"explicit_size", style.explicit_size},
        {"font_style", style.font_style},
        {"color", encode_color(style.color)},
        {"explicit_color", style.explicit_color},
        {"outline_color", encode_color(style.outline_color)},
        {"outline_thickness", style.outline_thickness},
        {"diff", style.diff},
    });
}

jsoncons::json encode_run(const RichTextRun& run)
{
    jsoncons::json encoded = jsoncons::json::object({
        {"text", run.text},
        {"style", encode_style(run.style)},
        {"beat", static_cast<int>(run.beat)},
        {"duration_ms", run.duration_ms},
        {"speed", run.speed},
        {"absolute_speed", run.absolute_speed},
        {"new_group", run.new_group},
        {"start_on_new_line", run.start_on_new_line},
    });
    if (run.icon)
        encoded["icon"] = jsoncons::json::object({{"asset_id", run.icon->asset_id.text()},
                                                  {"scale", run.icon->scale},
                                                  {"align", run.icon->align},
                                                  {"tint", run.icon->tint}});
    if (run.pronunciation)
        encoded["pronunciation"] = jsoncons::json::object(
            {{"span_id", run.pronunciation->span_id}, {"text", run.pronunciation->text}});
    return encoded;
}

std::optional<RichTextMaterialValue> decode_material_value(const jsoncons::json& value)
{
    if (!value.is_object())
        return std::nullopt;
    const std::string kind = json_access::value_or(value, "kind", std::string());
    const auto* payload = json_access::member(value, "value");
    if (payload == nullptr)
        return std::nullopt;
    if (kind == "float") {
        if (const auto parsed = json_access::get<float>(*payload))
            return RichTextMaterialValue{*parsed};
        return std::nullopt;
    }
    if (kind == "int") {
        if (const auto parsed = json_access::get<int>(*payload))
            return RichTextMaterialValue{*parsed};
        return std::nullopt;
    }
    if (kind == "bool") {
        if (const auto parsed = json_access::get<bool>(*payload))
            return RichTextMaterialValue{*parsed};
        return std::nullopt;
    }
    if (kind == "curve") {
        if (auto curve = material_curve_from_json(*payload))
            return RichTextMaterialValue{std::move(*curve)};
        return std::nullopt;
    }
    if (kind == "gradient") {
        if (auto gradient = material_gradient_from_json(*payload))
            return RichTextMaterialValue{std::move(*gradient)};
        return std::nullopt;
    }
    if ((kind == "vector" || kind == "color") && payload->is_array()) {
        const auto component = [&](std::size_t index) -> std::optional<float> {
            const auto* element = json_access::element(*payload, index);
            return element == nullptr ? std::nullopt : json_access::get<float>(*element);
        };
        if (payload->size() < 2 || payload->size() > 4)
            return std::nullopt;
        const auto x = component(0);
        const auto y = component(1);
        if (!x || !y)
            return std::nullopt;
        if (payload->size() == 2 && kind == "vector")
            return RichTextMaterialValue{std::array<float, 2>{*x, *y}};
        const auto z = component(2);
        if (!z)
            return std::nullopt;
        if (payload->size() == 3 && kind == "vector")
            return RichTextMaterialValue{std::array<float, 3>{*x, *y, *z}};
        const auto w = component(3);
        if (!w)
            return std::nullopt;
        if (payload->size() == 4 && kind == "color")
            return RichTextMaterialValue{RichTextMaterialColor{*x, *y, *z, *w}};
        if (payload->size() == 4 && kind == "vector")
            return RichTextMaterialValue{std::array<float, 4>{*x, *y, *z, *w}};
    }
    return std::nullopt;
}

template<class T> bool read_optional(const jsoncons::json& object, std::string_view key, T& out)
{
    const auto* value = json_access::member(object, key);
    if (!value)
        return true;
    auto parsed = json_access::get<T>(*value);
    if (!parsed)
        return false;
    out = std::move(*parsed);
    return true;
}

template<class T> bool read_required(const jsoncons::json& object, std::string_view key, T& out)
{
    return json_access::member(object, key) != nullptr && read_optional(object, key, out);
}

bool decode_color(const jsoncons::json& value, RichTextColor& color)
{
    return value.is_object() && read_optional(value, "r", color.r) &&
           read_optional(value, "g", color.g) && read_optional(value, "b", color.b) &&
           read_optional(value, "a", color.a);
}

} // namespace

jsoncons::json encode_rich_text_document(const RichTextDocument& document)
{
    jsoncons::json runs = jsoncons::json::array();
    for (const auto& run : document.runs)
        runs.push_back(encode_run(run));
    jsoncons::json breaks = jsoncons::json::array();
    for (const auto& page_break : document.page_breaks) {
        breaks.push_back(jsoncons::json::object(
            {{"run_index", page_break.run_index}, {"delay_ms", page_break.delay_ms}}));
    }
    return jsoncons::json::object({{"source", document.source},
                                   {"plain_text", document.plain_text},
                                   {"runs", std::move(runs)},
                                   {"page_breaks", std::move(breaks)}});
}

jsoncons::json encode_rich_text_page(const RichTextPage& page)
{
    jsoncons::json runs = jsoncons::json::array();
    for (const auto& run : page.runs)
        runs.push_back(encode_run(run));
    return jsoncons::json::object({{"plain_text", page.plain_text}, {"runs", std::move(runs)}});
}

jsoncons::json encode_rich_text_timeline_item(const RichTextTimelineItem& item)
{
    if (item.type == RichTextTimelineItem::Type::PageBreak)
        return jsoncons::json::object({{"type", "page_break"}, {"delay_ms", item.delay_ms}});
    return jsoncons::json::object({{"type", "text"}, {"page", encode_rich_text_page(item.page)}});
}

bool decode_rich_text_document(const jsoncons::json& value, RichTextDocument& out)
{
    if (!value.is_object())
        return false;

    RichTextDocument document;
    if (!read_required(value, "source", document.source) ||
        !read_required(value, "plain_text", document.plain_text))
        return false;

    const auto* runs = json_access::member(value, "runs");
    if (!runs)
        return false;
    {
        if (!runs->is_array())
            return false;
        for (const auto& run_value : runs->array_range()) {
            if (!run_value.is_object())
                return false;
            RichTextRun run;
            if (!read_required(run_value, "text", run.text) ||
                !read_required(run_value, "new_group", run.new_group) ||
                !read_required(run_value, "start_on_new_line", run.start_on_new_line))
                return false;

            const auto* style_value = json_access::member(run_value, "style");
            if (style_value) {
                if (!style_value->is_object() ||
                    !read_optional(*style_value, "style_id", run.style.style_id) ||
                    !read_optional(*style_value, "font_alias", run.style.font_alias) ||
                    !read_optional(*style_value, "material_id", run.style.material_id))
                    return false;
                if (const auto* attributes =
                        json_access::member(*style_value, "material_attributes")) {
                    if (!attributes->is_array())
                        return false;
                    for (const auto& attribute : attributes->array_range()) {
                        if (!attribute.is_object())
                            return false;
                        RichTextMaterialAttribute item;
                        if (!read_optional(attribute, "name", item.name) ||
                            !read_optional(attribute, "value", item.value))
                            return false;
                        run.style.material_attributes.push_back(std::move(item));
                    }
                }
                if (const auto* overrides =
                        json_access::member(*style_value, "material_overrides")) {
                    if (!overrides->is_array())
                        return false;
                    for (const auto& override_value : overrides->array_range()) {
                        if (!override_value.is_object())
                            return false;
                        const auto* payload = json_access::member(override_value, "value");
                        const auto decoded =
                            payload ? decode_material_value(*payload) : std::nullopt;
                        std::string name;
                        if (!decoded || !read_optional(override_value, "name", name))
                            return false;
                        run.style.material_overrides.push_back(
                            RichTextMaterialOverride{std::move(name), *decoded});
                    }
                }
                if (!read_optional(*style_value, "object_id", run.style.object_id) ||
                    !read_optional(*style_value, "font_size", run.style.font_size) ||
                    !read_optional(*style_value, "explicit_size", run.style.explicit_size) ||
                    !read_optional(*style_value, "explicit_color", run.style.explicit_color) ||
                    !read_optional(*style_value, "font_style", run.style.font_style) ||
                    !read_optional(*style_value, "outline_thickness",
                                   run.style.outline_thickness) ||
                    !std::isfinite(run.style.outline_thickness) ||
                    !read_optional(*style_value, "diff", run.style.diff))
                    return false;
                if (const auto* color = json_access::member(*style_value, "color");
                    color && !decode_color(*color, run.style.color))
                    return false;
                if (const auto* color = json_access::member(*style_value, "outline_color");
                    color && !decode_color(*color, run.style.outline_color))
                    return false;
            }

            if (run_value.contains("animation"))
                return false;
            const auto beat = json_access::member(run_value, "beat");
            const auto duration = json_access::member(run_value, "duration_ms");
            const auto speed = json_access::member(run_value, "speed");
            const auto absolute = json_access::member(run_value, "absolute_speed");
            if (!beat || !duration || !speed || !absolute)
                return false;
            const auto kind = json_access::get<int>(*beat);
            const auto milliseconds = json_access::get<int>(*duration);
            const auto rate = json_access::get<float>(*speed);
            const auto is_absolute = json_access::get<bool>(*absolute);
            if (!kind || *kind < 0 || *kind > static_cast<int>(RichTextBeat::NoWait) ||
                !milliseconds || *milliseconds < 0 || *milliseconds > 60000 || !rate ||
                !std::isfinite(*rate) || !is_absolute || *rate < (*is_absolute ? 1.0f : 0.1f) ||
                *rate > (*is_absolute ? 1000.0f : 10.0f))
                return false;
            run.beat = static_cast<RichTextBeat>(*kind);
            run.duration_ms = *milliseconds;
            run.speed = *rate;
            run.absolute_speed = *is_absolute;
            const bool pause =
                run.beat == RichTextBeat::Pause || run.beat == RichTextBeat::LockedPause;
            if ((pause != (run.duration_ms > 0)) ||
                (run.beat != RichTextBeat::None && !run.text.empty()))
                return false;
            if (const auto* icon_value = json_access::member(run_value, "icon")) {
                std::string asset_id;
                std::string align;
                std::string tint;
                float scale = 0.0f;
                if (!icon_value->is_object() || !read_required(*icon_value, "asset_id", asset_id) ||
                    !read_required(*icon_value, "scale", scale) ||
                    !read_required(*icon_value, "align", align) ||
                    !read_required(*icon_value, "tint", tint) || icon_value->size() != 4 ||
                    run.text != kRichTextIconPlaceholder || run.beat != RichTextBeat::None ||
                    !std::isfinite(scale) || scale < 0.25f || scale > 4.0f ||
                    align.find_first_of(" \t\r\n[]") != std::string::npos ||
                    tint.find_first_of(" \t\r\n[]") != std::string::npos)
                    return false;
                const auto id = AssetId::create(asset_id);
                if (!id)
                    return false;
                const auto parsed = parse_rich_text("[icon=" + asset_id + " align=" + align +
                                                    " tint=" + tint + "]");
                if (!parsed.diagnostics.empty() || parsed.runs.size() != 1 ||
                    !parsed.runs.front().icon)
                    return false;
                run.icon = RichTextIcon{.asset_id = id.value(),
                                        .scale = scale,
                                        .align = std::move(align),
                                        .tint = std::move(tint)};
            }
            if (const auto* pronunciation_value = json_access::member(run_value, "pronunciation")) {
                std::uint32_t span_id = 0;
                std::string text;
                if (!pronunciation_value->is_object() || pronunciation_value->size() != 2 ||
                    !read_required(*pronunciation_value, "span_id", span_id) ||
                    !read_required(*pronunciation_value, "text", text) || span_id == 0 ||
                    text.empty() || run.beat != RichTextBeat::None || run.icon)
                    return false;
                run.pronunciation = RichTextPronunciation{
                    .span_id = span_id,
                    .text = std::move(text),
                };
            }
            document.runs.push_back(std::move(run));
        }
    }

    const auto* page_breaks = json_access::member(value, "page_breaks");
    if (!page_breaks)
        return false;
    {
        if (!page_breaks->is_array())
            return false;
        for (const auto& break_value : page_breaks->array_range()) {
            if (!break_value.is_object())
                return false;
            RichTextPageBreak page;
            if (!read_required(break_value, "run_index", page.run_index) ||
                !read_required(break_value, "delay_ms", page.delay_ms) ||
                page.run_index > document.runs.size() || page.delay_ms < 0 ||
                page.delay_ms > 60000 ||
                (!document.page_breaks.empty() &&
                 page.run_index < document.page_breaks.back().run_index))
                return false;
            document.page_breaks.push_back(page);
        }
    }

    out = std::move(document);
    return true;
}

} // namespace noveltea::core
