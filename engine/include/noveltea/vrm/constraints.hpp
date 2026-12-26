#pragma once
#ifndef NOVELTEA_VRM_CONSTRAINTS_HPP
#define NOVELTEA_VRM_CONSTRAINTS_HPP

#include "noveltea/core/prepared_model.hpp"

namespace noveltea::vrm {

// Poses are dense local TRS arrays in asset-node order. The model-to-world
// transform is shared by all asset roots. Invalid dependencies fail atomically.
[[nodiscard]] std::optional<std::vector<core::Transform>>
evaluate_constraints(const core::PreparedModel& model,
                     std::span<const core::Transform> pre_constraint,
                     const core::Mat4& model_to_world = core::identity_matrix);

// visual already contains the authoritative constraint results and disposable
// overrides. pre_constraint_visual contains the same upstream overrides but
// no constraint results. Revisit only changed dependencies, in the same order
// as the authoritative pass, retaining unrelated visual overrides.
[[nodiscard]] std::optional<std::vector<core::Transform>> reevaluate_visual_constraints(
    const core::PreparedModel& model, std::span<const core::Transform> pre_constraint_visual,
    std::span<const core::Transform> visual, std::span<const std::uint32_t> changed_nodes,
    const core::Mat4& model_to_world = core::identity_matrix);

} // namespace noveltea::vrm

#endif // NOVELTEA_VRM_CONSTRAINTS_HPP
