#pragma once
#ifndef NOVELTEA_CORE_ACOUSTIC_EVALUATOR_HPP
#define NOVELTEA_CORE_ACOUSTIC_EVALUATOR_HPP

#include "noveltea/core/spatial_math.hpp"
#include "noveltea/core/stereo_gain.hpp"

#include <cstdint>
#include <optional>

namespace noveltea::core {

inline constexpr float max_acoustic_distance = 100'000; // Metres.
inline constexpr float max_acoustic_rolloff = 16;

enum class AcousticMode : std::uint8_t {
    Pan,
    Spatial
};
enum class AcousticFalloff : std::uint8_t {
    Inverse,
    Linear,
    Exponential
};

struct AcousticAttenuation {
    AcousticFalloff model = AcousticFalloff::Inverse;
    float min_distance = 1;
    float max_distance = 100;
    std::optional<float> silence_distance{};
    float rolloff = 1;
    bool operator==(const AcousticAttenuation&) const = default;
};

// Full opening angles, unlike the half-angles of Spot Lights.
struct AcousticCone {
    float inner_degrees = 360;
    float outer_degrees = 360;
    float outer_gain = 0;
    bool operator==(const AcousticCone&) const = default;
};

// Right-handed, Y-up, facing local -Z. Holding no scale or billboard keeps both
// from affecting acoustics.
struct AcousticPose {
    Vec3 position{};
    Quaternion rotation{};
    bool operator==(const AcousticPose&) const = default;
};

// Uses the Camera's orthonormal basis rule. Pass the authored world matrix, before
// any billboard matrix.
[[nodiscard]] std::optional<AcousticPose> acoustic_pose(const Mat4& world, Vec3 local_origin = {});

struct AcousticListener {
    AcousticPose pose;
    // An explicit listener borrows this lens from the Stage's viewport Camera.
    CameraProjection projection;
    Rect viewport;
};

struct AcousticCanvasPlacement {
    float zpos = 0;
    bool zzoom = false;
};

struct AcousticSource {
    AcousticPose pose{};
    AcousticMode mode = AcousticMode::Spatial;
    AcousticAttenuation attenuation{}; // Spatial only.
    AcousticCone cone{};               // Spatial only.
    float numeric_pan = 0;             // Pan only.
    // Present exactly when the Stage is a Canvas, so the effective mode is known even
    // without a listener.
    std::optional<AcousticCanvasPlacement> canvas{};
};

struct AcousticResult {
    AcousticMode effective_mode = AcousticMode::Pan; // Canvas always uses Pan.
    std::optional<float> distance{}; // Metres. Absent on Canvas or without a listener.
    float pan = 0;
    float distance_gain = 1;
    float cone_gain = 1;
    float cutoff_gain = 1;
    // Targets before ramping, filters, ducking and volume.
    StereoGains gains{};
};

[[nodiscard]] bool valid_attenuation(const AcousticAttenuation& attenuation);
[[nodiscard]] bool valid_cone(const AcousticCone& cone);

// Without a listener the source is silent but still valid. Returns nullopt for invalid
// settings, poses or projections, a Canvas source with a World lens or the reverse, and for weights
// outside [0, 1].
[[nodiscard]] std::optional<AcousticResult>
evaluate_acoustics(const AcousticSource& source, const std::optional<AcousticListener>& listener,
                   float stage_audibility = 1, float transition_gain = 1);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_ACOUSTIC_EVALUATOR_HPP
