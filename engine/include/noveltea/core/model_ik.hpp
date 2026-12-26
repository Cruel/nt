#pragma once
#ifndef NOVELTEA_CORE_MODEL_IK_HPP
#define NOVELTEA_CORE_MODEL_IK_HPP

#include "noveltea/core/spatial_math.hpp"

#include <array>
#include <functional>
#include <optional>

namespace noveltea::core {

// Matrices and targets are in the same Model space. Corrections post-multiply
// the existing local rotations; no Ozz types cross this boundary.
struct ModelTwoBoneIkInput {
    Mat4 start = identity_matrix;
    Mat4 mid = identity_matrix;
    Mat4 end = identity_matrix;
    Vec3 target = {};
    Vec3 pole{0, 1, 0};
    Vec3 mid_axis{0, 0, 1};
    float weight = 1;
    float twist_angle_deg = 0;
    float soften = 1;
};
struct ModelTwoBoneIkResult {
    Quaternion start;
    Quaternion mid;
    bool reached = false;
};

struct ModelAimJoint {
    Mat4 joint = identity_matrix;
    Vec3 forward{0, 0, 1};
    Vec3 up{0, 1, 0};
    float weight = 1;
    float max_yaw_deg = 60;
    float max_pitch_deg = 45;
};
struct ModelAimInput {
    // Ancestors in chest, neck, head order. Missing joints are skipped.
    std::array<std::optional<ModelAimJoint>, 3> joints;
    Vec3 target = {};
    Vec3 pole{0, 1, 0};
};
using ModelAimResult = std::array<std::optional<Quaternion>, 3>;

struct ModelIkEvaluator {
    std::function<std::optional<ModelTwoBoneIkResult>(const ModelTwoBoneIkInput&)> two_bone;
    std::function<std::optional<ModelAimResult>(const ModelAimInput&)> aim;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_MODEL_IK_HPP
