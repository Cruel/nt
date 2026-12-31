#pragma once
#ifndef NOVELTEA_VRM_HUMANOID_HPP
#define NOVELTEA_VRM_HUMANOID_HPP

#include "noveltea/core/character_blink_policy.hpp"
#include "noveltea/core/model_humanoid_intent.hpp"
#include "noveltea/core/prepared_model.hpp"

namespace noveltea::vrm {

using ExpressionWeights = std::map<std::string, float, std::less<>>;
using NodeOverrides = std::vector<core::TransformOverride>;

[[nodiscard]] const core::PreparedHumanoidBone* find_bone(const core::PreparedHumanoidRig& rig,
                                                          std::string_view name);
[[nodiscard]] bool is_required_bone(std::string_view name);
[[nodiscard]] bool is_optional_bone(std::string_view name);
[[nodiscard]] bool has_positive_rest_scales(const core::PreparedModel& model,
                                            const core::PreparedHumanoidRig& rig);

// Sampled source channels are absolute local TRS, indexed by asset node.
// Only mapped rotation channels and the hips translation are transferred.
[[nodiscard]] std::optional<NodeOverrides>
retarget(const core::PreparedModel& source, const core::PreparedModel& target,
         std::span<const core::TransformOverride> sampled);

template<typename Bind> struct WeightedBind {
    const Bind* bind;
    float weight;
};
struct ExpressionResult {
    ExpressionWeights weights;
    core::ModelMorphPose morphs;
    // The part of `morphs` that comes from the `automatic` weights.
    core::ModelMorphPose automatic_morphs;
    // Each contribution interpolates from the material's immutable base value.
    // The owning PreparedVrm must outlive the result.
    std::vector<WeightedBind<core::PreparedExpressionColorBind>> colors;
    std::vector<WeightedBind<core::PreparedExpressionTextureBind>> textures;
};
[[nodiscard]] bool blink_blocked(const core::PreparedVrm& vrm, const ExpressionWeights& desired,
                                 core::CharacterExpressionBlinkPolicy blink_policy =
                                     core::CharacterExpressionBlinkPolicy::Inherit);
// Characters ignore `overrideMouth`, because their mouthPolicy decides instead. `automatic` names
// the blink and speech weights already merged into `desired`.
[[nodiscard]] ExpressionResult
evaluate_expressions(const core::PreparedVrm& vrm, const ExpressionWeights& desired,
                     core::CharacterExpressionBlinkPolicy blink_policy =
                         core::CharacterExpressionBlinkPolicy::Inherit,
                     bool ignore_override_mouth = false, const ExpressionWeights& automatic = {});

// Sum each active bind's delta from the immutable prepared material value.
[[nodiscard]] std::optional<std::map<std::uint32_t, core::ModelMaterialExpressionSample>>
sample_expression_materials(const core::PreparedModel& model, const ExpressionResult& expressions);

struct LookAtResult {
    float yaw_degrees = 0;
    float pitch_degrees = 0;
    std::map<std::uint32_t, core::Quaternion> eye_rotations;
    ExpressionWeights expressions;
};
// Head transform and target are in model space, not camera space. Supply the
// composed head rotation independently of scale/shear in its model matrix.
[[nodiscard]] std::optional<LookAtResult>
evaluate_look_at(const core::PreparedVrm& vrm, const core::Mat4& head,
                 core::Quaternion head_orientation, Vec3 target,
                 core::ModelGazeEyeOffset eye_offset_deg = {});

} // namespace noveltea::vrm

#endif // NOVELTEA_VRM_HUMANOID_HPP
