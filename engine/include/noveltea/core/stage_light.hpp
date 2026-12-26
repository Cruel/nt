#pragma once
#ifndef NOVELTEA_CORE_STAGE_LIGHT_HPP
#define NOVELTEA_CORE_STAGE_LIGHT_HPP

#include "noveltea/math/geometry.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace noveltea::core {

enum class LightKind {
    Hemisphere,
    Directional,
    Point,
    Spot
};

struct Light {
    LightKind kind;
    bool enabled = true;
    Color color{};
    std::optional<Color> ground_color = std::nullopt;
    float intensity = 1;
    float range = 10;
    float inner_cone_angle_deg = 0;
    float outer_cone_angle_deg = 45;
    bool cast_shadows = false;
    float shadow_extent = 10;
    float shadow_near = .1f;
    float shadow_far = 40;
    std::uint32_t shadow_resolution = 1024;
    float shadow_bias = .001f;
    float shadow_normal_bias = .02f;
    bool operator==(const Light&) const = default;
};

// Sparse durable channels, independent of authored kind and shadow configuration.
struct LightOverride {
    std::optional<bool> enabled;
    std::optional<Color> color;
    std::optional<Color> ground_color;
    std::optional<float> intensity;
    std::optional<float> range;
    std::optional<float> inner_cone_angle_deg;
    std::optional<float> outer_cone_angle_deg;
    bool operator==(const LightOverride&) const = default;
};

[[nodiscard]] bool valid_light_override(const LightOverride& value);
// Disposable channels may overshoot the durable domain before final blending.
[[nodiscard]] bool valid_sampled_light_override(LightKind kind, const LightOverride& value);
void merge_light_override(LightOverride& target, const LightOverride& patch);
[[nodiscard]] bool valid_light(const Light& light);
// Sampled desired values may collapse the spot shadow frustum. Retain the
// authored shadow flag here; final lighting evaluation demotes it as needed.
enum class LightOverridePolicy {
    Strict,
    Sampled
};
[[nodiscard]] std::optional<Light> apply_light_override(const Light& light,
                                                        const LightOverride& patch);
[[nodiscard]] std::optional<Light>
apply_light_override(const Light& light, const LightOverride& patch, LightOverridePolicy policy);
[[nodiscard]] std::optional<Color> parse_light_color(std::string_view text);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_STAGE_LIGHT_HPP
