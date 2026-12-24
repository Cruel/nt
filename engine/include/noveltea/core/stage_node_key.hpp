#pragma once

#include "noveltea/core/composition_value.hpp"
#include "noveltea/core/feature_state.hpp"
#include "noveltea/core/spatial_math.hpp"
#include "noveltea/core/stage_light.hpp"
#include "noveltea/core/stage_parameter.hpp"
#include "noveltea/core/stage_playback.hpp"

#include <cmath>
#include <cstddef>
#include <map>
#include <ranges>

namespace noveltea::core {

inline constexpr std::size_t max_composition_depth = 16;
inline constexpr std::size_t max_stage_node_depth = 128;

struct DisabledStageNodeMotion {
    auto operator<=>(const DisabledStageNodeMotion&) const = default;
};
struct BoundStageNodeMotion {
    MotionTrackRef track;
    bool enabled = true;
    double playback_rate = 1.0;
    bool operator==(const BoundStageNodeMotion&) const = default;
};
using DesiredStageNodeMotion = std::variant<DisabledStageNodeMotion, BoundStageNodeMotion>;

[[nodiscard]] inline StageMountKey continuous_stage_mount_key(const StageId& stage)
{
    return {ContinuousStagePresentationOwner{stage},
            StageMountSlotId::create("continuous").value()};
}

struct StageNodeKey {
    StageMountKey mount;
    StageNodeAddress address;
    auto operator<=>(const StageNodeKey&) const = default;
};

using StageDesiredState = std::map<StageNodeKey, TransformOverride>;
using StageLightState = std::map<StageNodeKey, LightOverride>;
using StageParameterState = std::map<StageNodeKey, StageParameterOverride>;
using ControlledStagePlaybackState = std::map<StageNodeKey, ControlledStagePlayback>;
using StageMotionState = std::map<StageNodeKey, DesiredStageNodeMotion>;
// Only gameplay-clock Model-targeted bound tracks carry durable elapsed phase.
// Store the binding identity as well as phase so a replacement cannot inherit
// the predecessor's elapsed time.
struct ModelMotionPhase {
    MotionTrackRef track;
    double playback_rate = 1.0;
    std::int64_t elapsed_us = 0;
    bool operator==(const ModelMotionPhase&) const = default;
};
using ModelMotionPhaseState = std::map<StageNodeKey, ModelMotionPhase>;
using CompositionDesiredInputs = std::map<StageNodeKey, CompositionInputs>;

// Semantic feature state belongs to the same durable node address as spatial
// overrides. There is exactly one desired feature record per addressed node.
using DesiredStageFeature =
    std::variant<DesiredBackgroundOverride, DesiredCameraView, DesiredActorPresentation,
                 DesiredPresentationProp, DesiredPresentationEnvironment>;
using StageFeatureState = std::map<StageNodeKey, DesiredStageFeature>;

[[nodiscard]] inline StageNodeKey stage_feature_key(const PresentationOwner& owner,
                                                    const StageNodeMaterialOccurrence& occurrence)
{
    return {{owner, occurrence.slot}, occurrence.address};
}

[[nodiscard]] inline StageNodeKey stage_background_key(const PresentationOwner& owner)
{
    return stage_feature_key(owner, stage_background_material());
}
[[nodiscard]] inline StageNodeKey stage_camera_key(const PresentationOwner& owner)
{
    return stage_feature_key(
        owner, stage_material_occurrence({{}, {StageNodeId::create("camera").value()}}));
}
[[nodiscard]] inline StageNodeKey stage_actor_key(const PresentationOwner& owner,
                                                  const ActorPresentationKey& key)
{
    return stage_feature_key(owner, stage_material_occurrence(stage_actor_address(key)));
}
[[nodiscard]] inline StageNodeKey stage_prop_key(const PresentationOwner& owner,
                                                 const PresentationPropInstanceId& instance)
{
    return stage_feature_key(owner, stage_prop_material(instance));
}
[[nodiscard]] inline StageNodeKey
stage_environment_key(const PresentationOwner& owner,
                      const PresentationEnvironmentInstanceId& instance)
{
    return stage_feature_key(owner, stage_environment_material(instance));
}
[[nodiscard]] inline StageNodeKey stage_feature_key(const DesiredStageFeature& feature)
{
    return std::visit(
        [](const auto& value) -> StageNodeKey {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, DesiredBackgroundOverride>)
                return stage_background_key(value.owner);
            else if constexpr (std::is_same_v<T, DesiredCameraView>)
                return stage_camera_key(value.owner);
            else if constexpr (std::is_same_v<T, DesiredActorPresentation>)
                return stage_actor_key(value.owner, value.key);
            else if constexpr (std::is_same_v<T, DesiredPresentationProp>)
                return stage_prop_key(value.owner, value.instance);
            else
                return stage_environment_key(value.owner, value.instance);
        },
        feature);
}

template<class Feature, class Store> [[nodiscard]] auto stage_features(Store& store)
{
    return store | std::views::filter([](const auto& entry) {
               return std::holds_alternative<Feature>(entry.second);
           }) |
           std::views::transform(
               [](auto& entry) -> decltype(auto) { return *std::get_if<Feature>(&entry.second); });
}

template<class Feature, class Store>
[[nodiscard]] auto stage_feature(Store& store, const StageNodeKey& key)
{
    const auto found = store.find(key);
    return found == store.end() ? nullptr : std::get_if<Feature>(&found->second);
}

[[nodiscard]] inline bool valid_stage_node_address(const StageNodeAddress& address) noexcept
{
    const auto valid_path = [](const StageNodePath& path) {
        return !path.empty() && path.size() <= max_stage_node_depth;
    };
    if (!valid_path(address.terminal) ||
        address.composition_instances.size() > max_composition_depth)
        return false;
    for (const auto& path : address.composition_instances)
        if (!valid_path(path))
            return false;
    return true;
}

[[nodiscard]] inline bool valid_stage_transform_override(const TransformOverride& value)
{
    return (!value.billboard || *value.billboard <= Billboard::Full) &&
           evaluate_transform({}, value, {}, {}).has_value();
}

[[nodiscard]] inline bool valid_stage_node_motion(const DesiredStageNodeMotion& value) noexcept
{
    if (const auto* bound = std::get_if<BoundStageNodeMotion>(&value))
        return bound->track.kind <= MotionTrackRefKind::Inline &&
               std::isfinite(bound->playback_rate) && bound->playback_rate > 0.0 &&
               bound->playback_rate <= 64.0;
    return true;
}

} // namespace noveltea::core
