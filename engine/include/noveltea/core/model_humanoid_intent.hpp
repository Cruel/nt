#pragma once
#ifndef NOVELTEA_CORE_MODEL_HUMANOID_INTENT_HPP
#define NOVELTEA_CORE_MODEL_HUMANOID_INTENT_HPP
#include "noveltea/core/domain_ids.hpp"
#include "noveltea/core/spatial_math.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <variant>

namespace noveltea::core {

inline constexpr std::size_t model_ik_chain_limit = 4;
inline constexpr float default_model_gaze_head_weight = 1.0f;
inline constexpr float default_model_gaze_neck_weight = 0.35f;
inline constexpr float default_model_gaze_chest_weight = 0.35f;
inline constexpr float model_gaze_eye_offset_limit_deg = 60.0f;

struct ModelGazeEyeOffset {
    float yaw_deg = 0.0f;
    float pitch_deg = 0.0f;
    bool operator==(const ModelGazeEyeOffset&) const = default;
};

struct ModelGazeSettings {
    std::optional<float> head_weight = std::nullopt;
    std::optional<float> neck_weight = std::nullopt;
    std::optional<float> chest_weight = std::nullopt;
    std::optional<ModelGazeEyeOffset> eye_offset_deg = std::nullopt;
    [[nodiscard]] bool empty() const noexcept
    {
        return !head_weight && !neck_weight && !chest_weight && !eye_offset_deg;
    }
    [[nodiscard]] float effective_head_weight() const noexcept
    {
        return head_weight.value_or(default_model_gaze_head_weight);
    }
    [[nodiscard]] float effective_neck_weight() const noexcept
    {
        return neck_weight.value_or(default_model_gaze_neck_weight);
    }
    [[nodiscard]] float effective_chest_weight() const noexcept
    {
        return chest_weight.value_or(default_model_gaze_chest_weight);
    }
    [[nodiscard]] ModelGazeEyeOffset effective_eye_offset() const noexcept
    {
        return eye_offset_deg.value_or(ModelGazeEyeOffset{});
    }
    bool operator==(const ModelGazeSettings&) const = default;
};

struct ModelWorldPointTarget {
    Vec3 position;
    bool operator==(const ModelWorldPointTarget&) const = default;
};
struct ModelStageNodeTarget {
    StageNodeAddress address;
    std::optional<Vec3> offset = std::nullopt;
    bool operator==(const ModelStageNodeTarget&) const = default;
};
struct ModelAnchorTarget {
    RoomAnchorId anchor;
    std::optional<Vec3> offset = std::nullopt;
    bool operator==(const ModelAnchorTarget&) const = default;
};
struct ModelGazeNone {
    bool operator==(const ModelGazeNone&) const = default;
};
struct ModelGazeActiveCamera {
    bool operator==(const ModelGazeActiveCamera&) const = default;
};
struct ModelGazePointer {
    bool operator==(const ModelGazePointer&) const = default;
};
using ModelIkTarget = std::variant<ModelWorldPointTarget, ModelStageNodeTarget, ModelAnchorTarget>;
using ModelAuthoritativeGaze =
    std::variant<ModelGazeNone, ModelGazeActiveCamera, ModelWorldPointTarget, ModelStageNodeTarget,
                 ModelAnchorTarget>;
using ModelGazeTarget = std::variant<ModelGazeNone, ModelGazeActiveCamera, ModelWorldPointTarget,
                                     ModelStageNodeTarget, ModelAnchorTarget, ModelGazePointer>;
struct ModelGazeIntent {
    ModelGazeTarget target;
    std::optional<std::uint32_t> smooth_ms = std::nullopt;
    std::optional<float> head_weight = std::nullopt;
    std::optional<float> neck_weight = std::nullopt;
    std::optional<float> chest_weight = std::nullopt;
    std::optional<ModelGazeEyeOffset> eye_offset_deg = std::nullopt;
    [[nodiscard]] ModelGazeSettings settings() const noexcept
    {
        return {head_weight, neck_weight, chest_weight, eye_offset_deg};
    }
    void set_settings(const ModelGazeSettings& value) noexcept
    {
        head_weight = value.head_weight;
        neck_weight = value.neck_weight;
        chest_weight = value.chest_weight;
        eye_offset_deg = value.eye_offset_deg;
    }
    bool operator==(const ModelGazeIntent&) const = default;
};
enum class ModelHumanoidLimb : std::uint8_t {
    LeftArm,
    RightArm,
    LeftLeg,
    RightLeg
};
struct ModelIkNodes {
    std::uint32_t start, mid, end;
    bool operator==(const ModelIkNodes&) const = default;
};
using ModelIkBinding = std::variant<ModelHumanoidLimb, ModelIkNodes>;
struct ModelIkChain {
    ModelIkBinding binding;
    ModelIkTarget target;
    // When absent, the resolved humanoid/rest chain supplies an anatomical pole.
    std::optional<Vec3> pole = std::nullopt;
    float weight = 1;
    float twist_angle_deg = 0;
    float soften = 1;
    bool operator==(const ModelIkChain&) const = default;
};
struct ModelIkIntent {
    ModelIkChain chain;
    std::optional<std::uint32_t> smooth_ms = std::nullopt;
    bool operator==(const ModelIkIntent&) const = default;
};
[[nodiscard]] bool valid_model_gaze(const ModelAuthoritativeGaze& target);
[[nodiscard]] bool valid_model_gaze_settings(const ModelGazeSettings& settings);
[[nodiscard]] ModelGazeSettings normalize_model_gaze_settings(const ModelGazeSettings& settings);
[[nodiscard]] bool valid_model_ik_chains(std::span<const ModelIkChain> chains);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_MODEL_HUMANOID_INTENT_HPP
