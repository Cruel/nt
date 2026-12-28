#pragma once

#include "noveltea/core/material_parameter_lut.hpp"

#include <jsoncons/json.hpp>

#include <optional>
#include <string_view>

namespace noveltea::core {

namespace detail {
template<typename Json>
[[nodiscard]] const Json* material_lut_member(const Json& object, std::string_view key)
{
    const auto found = object.find(key);
    return found == object.object_range().end() ? nullptr : &found->value();
}
} // namespace detail

// The one strict JSON shape of Curve and Gradient values: an array of stops.
template<typename Json>
[[nodiscard]] std::optional<MaterialCurveValue> material_curve_from_json(const Json& value)
{
    if (!value.is_array() || value.size() > material_lut_max_stops)
        return std::nullopt;
    MaterialCurveValue curve;
    for (const auto& item : value.array_range()) {
        if (!item.is_object() || item.size() != 3)
            return std::nullopt;
        const auto* t = detail::material_lut_member(item, "t");
        const auto* level = detail::material_lut_member(item, "value");
        const auto* mode = detail::material_lut_member(item, "mode");
        if (!t || !t->is_number() || !level || !level->is_number() || !mode || !mode->is_string())
            return std::nullopt;
        const auto mode_name = mode->as_string_view();
        if (mode_name != "linear" && mode_name != "smooth")
            return std::nullopt;
        curve.stops.push_back(
            {t->template as<double>(), level->template as<double>(),
             mode_name == "smooth" ? MaterialCurveMode::Smooth : MaterialCurveMode::Linear});
    }
    if (!valid_material_curve(curve))
        return std::nullopt;
    return curve;
}

template<typename Json>
[[nodiscard]] std::optional<MaterialGradientValue> material_gradient_from_json(const Json& value)
{
    if (!value.is_array() || value.size() > material_lut_max_stops)
        return std::nullopt;
    MaterialGradientValue gradient;
    for (const auto& item : value.array_range()) {
        if (!item.is_object() || item.size() != 2)
            return std::nullopt;
        const auto* t = detail::material_lut_member(item, "t");
        const auto* rgba = detail::material_lut_member(item, "rgba");
        if (!t || !t->is_number() || !rgba || !rgba->is_array() || rgba->size() != 4)
            return std::nullopt;
        MaterialGradientStop stop{.t = t->template as<double>()};
        std::size_t index = 0;
        for (const auto& channel : rgba->array_range()) {
            if (!channel.is_number())
                return std::nullopt;
            stop.rgba[index++] = channel.template as<double>();
        }
        gradient.stops.push_back(stop);
    }
    if (!valid_material_gradient(gradient))
        return std::nullopt;
    return gradient;
}

[[nodiscard]] inline jsoncons::json material_curve_to_json(const MaterialCurveValue& curve)
{
    jsoncons::json stops = jsoncons::json::array();
    for (const auto& stop : curve.stops)
        stops.push_back(jsoncons::json::object(
            {{"t", stop.t},
             {"value", stop.value},
             {"mode", stop.mode == MaterialCurveMode::Smooth ? "smooth" : "linear"}}));
    return stops;
}

[[nodiscard]] inline jsoncons::json material_gradient_to_json(const MaterialGradientValue& gradient)
{
    jsoncons::json stops = jsoncons::json::array();
    for (const auto& stop : gradient.stops)
        stops.push_back(jsoncons::json::object(
            {{"t", stop.t},
             {"rgba",
              jsoncons::json::array({stop.rgba[0], stop.rgba[1], stop.rgba[2], stop.rgba[3]})}}));
    return stops;
}

// Used when a Material declares the type without a value.
[[nodiscard]] inline jsoncons::json default_material_lut_json(std::string_view type)
{
    if (type == "curve")
        return material_curve_to_json({{{0.0, 0.0}, {1.0, 1.0}}});
    return material_gradient_to_json({{{0.0, {0.0, 0.0, 0.0, 1.0}}, {1.0, {1.0, 1.0, 1.0, 1.0}}}});
}

} // namespace noveltea::core
