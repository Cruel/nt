#pragma once
#ifndef NOVELTEA_CORE_STAGE_FEATURE_STATE_HPP
#define NOVELTEA_CORE_STAGE_FEATURE_STATE_HPP

#include "noveltea/core/feature_state.hpp"
#include "noveltea/core/stage_node_key.hpp"

#include <map>
#include <ranges>
#include <variant>

namespace noveltea::core {

// Semantic feature state belongs to the same durable node address as spatial
// overrides. There is exactly one desired feature record per addressed node.
using DesiredStageFeature =
    std::variant<DesiredBackgroundOverride, DesiredCameraView, DesiredActorPresentation,
                 DesiredPresentationProp, DesiredPresentationEnvironment>;
using StageFeatureState = std::map<StageNodeKey, DesiredStageFeature>;

[[nodiscard]] StageNodeKey stage_feature_key(const PresentationOwner& owner,
                                             const StageNodeMaterialOccurrence& occurrence);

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
[[nodiscard]] StageNodeKey stage_feature_key(const DesiredStageFeature& feature);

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

} // namespace noveltea::core

#endif // NOVELTEA_CORE_STAGE_FEATURE_STATE_HPP
