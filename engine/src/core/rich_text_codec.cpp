#include "noveltea/core/rich_text_codec.hpp"

#include "noveltea/core/json_access.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <cmath>
#include <string>
#include <type_traits>
#include <utility>

namespace noveltea::core {
namespace {

nlohmann::json encode_color(const RichTextColor& color)
{
    return {{"r", color.r}, {"g", color.g}, {"b", color.b}, {"a", color.a}};
}

nlohmann::json encode_material_value(const RichTextMaterialValue& value)
{
    return std::visit(
        [](const auto& item) -> nlohmann::json {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, RichTextMaterialColor>)
                return nlohmann::json{{"kind", "color"},
                                      {"value", {item.r, item.g, item.b, item.a}}};
            else if constexpr (std::is_same_v<T, std::array<float, 2>> ||
                               std::is_same_v<T, std::array<float, 3>> ||
                               std::is_same_v<T, std::array<float, 4>>)
                return nlohmann::json{{"kind", "vector"}, {"value", item}};
            else if constexpr (std::is_same_v<T, bool>)
                return nlohmann::json{{"kind", "bool"}, {"value", item}};
            else if constexpr (std::is_same_v<T, int>)
                return nlohmann::json{{"kind", "int"}, {"value", item}};
            else
                return nlohmann::json{{"kind", "float"}, {"value", item}};
        },
        value);
}

nlohmann::json encode_style(const RichTextStyle& style)
{
    nlohmann::json attributes = nlohmann::json::array();
    for (const auto& attribute : style.material_attributes)
        attributes.push_back({{"name", attribute.name}, {"value", attribute.value}});
    nlohmann::json overrides = nlohmann::json::array();
    for (const auto& override_value : style.material_overrides) {
        overrides.push_back({{"name", override_value.name},
                             {"value", encode_material_value(override_value.value)}});
    }
    return {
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
    };
}

nlohmann::json encode_run(const RichTextRun& run)
{
    return {
        {"text", run.text},
        {"style", encode_style(run.style)},
        {"beat", static_cast<int>(run.beat)},
        {"duration_ms", run.duration_ms},
        {"speed", run.speed},
        {"absolute_speed", run.absolute_speed},
        {"new_group", run.new_group},
        {"start_on_new_line", run.start_on_new_line},
    };
}

std::optional<RichTextMaterialValue> decode_material_value(const nlohmann::json& value)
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

void decode_color(const nlohmann::json& value, RichTextColor& color)
{
    if (!value.is_object())
        return;
    color.r = static_cast<std::uint8_t>(json_access::value_or(value, "r", 0));
    color.g = static_cast<std::uint8_t>(json_access::value_or(value, "g", 0));
    color.b = static_cast<std::uint8_t>(json_access::value_or(value, "b", 0));
    color.a = static_cast<std::uint8_t>(json_access::value_or(value, "a", 255));
}

} // namespace

nlohmann::json encode_rich_text_document(const RichTextDocument& document)
{
    nlohmann::json runs = nlohmann::json::array();
    for (const auto& run : document.runs)
        runs.push_back(encode_run(run));
    nlohmann::json breaks = nlohmann::json::array();
    for (const auto& page_break : document.page_breaks) {
        breaks.push_back({{"run_index", page_break.run_index}, {"delay_ms", page_break.delay_ms}});
    }
    return {{"source", document.source},
            {"plain_text", document.plain_text},
            {"runs", std::move(runs)},
            {"page_breaks", std::move(breaks)}};
}

nlohmann::json encode_rich_text_page(const RichTextPage& page)
{
    nlohmann::json runs = nlohmann::json::array();
    for (const auto& run : page.runs)
        runs.push_back(encode_run(run));
    return {{"plain_text", page.plain_text}, {"runs", std::move(runs)}};
}

nlohmann::json encode_rich_text_timeline_item(const RichTextTimelineItem& item)
{
    if (item.type == RichTextTimelineItem::Type::PageBreak)
        return {{"type", "page_break"}, {"delay_ms", item.delay_ms}};
    return {{"type", "text"}, {"page", encode_rich_text_page(item.page)}};
}

bool decode_rich_text_document(const nlohmann::json& value, RichTextDocument& out)
{
    if (!value.is_object())
        return false;

    RichTextDocument document;
    document.source = json_access::value_or(value, "source", std::string());
    document.plain_text = json_access::value_or(value, "plain_text", std::string());

    const auto runs = value.find("runs");
    if (runs != value.end()) {
        if (!runs->is_array())
            return false;
        for (const auto& run_value : *runs) {
            if (!run_value.is_object())
                return false;
            RichTextRun run;
            run.text = json_access::value_or(run_value, "text", std::string());
            run.new_group = json_access::value_or(run_value, "new_group", false);
            run.start_on_new_line = json_access::value_or(run_value, "start_on_new_line", false);

            const auto style_value = run_value.find("style");
            if (style_value != run_value.end() && style_value->is_object()) {
                run.style.style_id = style_value->value("style_id", "");
                run.style.font_alias = style_value->value("font_alias", "");
                run.style.material_id = style_value->value("material_id", "");
                if (const auto attributes = style_value->find("material_attributes");
                    attributes != style_value->end() && attributes->is_array()) {
                    for (const auto& attribute : *attributes) {
                        if (!attribute.is_object())
                            return false;
                        run.style.material_attributes.push_back(RichTextMaterialAttribute{
                            attribute.value("name", ""), attribute.value("value", "")});
                    }
                }
                if (const auto overrides = style_value->find("material_overrides");
                    overrides != style_value->end() && overrides->is_array()) {
                    for (const auto& override_value : *overrides) {
                        if (!override_value.is_object())
                            return false;
                        const auto decoded =
                            decode_material_value(override_value.value("value", nlohmann::json{}));
                        if (!decoded)
                            return false;
                        run.style.material_overrides.push_back(
                            RichTextMaterialOverride{override_value.value("name", ""), *decoded});
                    }
                }
                run.style.object_id = style_value->value("object_id", "");
                run.style.font_size = style_value->value("font_size", 12u);
                run.style.explicit_size = style_value->value("explicit_size", false);
                run.style.explicit_color = style_value->value("explicit_color", false);
                run.style.font_style = style_value->value("font_style", 0u);
                run.style.outline_thickness = style_value->value("outline_thickness", 0.0f);
                run.style.diff = style_value->value("diff", false);
                if (const auto color = style_value->find("color"); color != style_value->end())
                    decode_color(*color, run.style.color);
                if (const auto color = style_value->find("outline_color");
                    color != style_value->end()) {
                    decode_color(*color, run.style.outline_color);
                }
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
            document.runs.push_back(std::move(run));
        }
    }

    const auto page_breaks = value.find("page_breaks");
    if (page_breaks != value.end()) {
        if (!page_breaks->is_array())
            return false;
        for (const auto& break_value : *page_breaks) {
            if (!break_value.is_object())
                return false;
            document.page_breaks.push_back(RichTextPageBreak{
                json_access::value_or(break_value, "run_index", std::size_t{}),
                json_access::value_or(break_value, "delay_ms", 0),
            });
        }
    }

    out = std::move(document);
    return true;
}

} // namespace noveltea::core
