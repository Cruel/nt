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
[[nodiscard]] bool valid_model_ik_chains(std::span<const ModelIkChain> chains);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_MODEL_HUMANOID_INTENT_HPP
