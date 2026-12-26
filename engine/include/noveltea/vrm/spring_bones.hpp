#pragma once
#ifndef NOVELTEA_VRM_SPRING_BONES_HPP
#define NOVELTEA_VRM_SPRING_BONES_HPP

#include "noveltea/core/prepared_model.hpp"

namespace noveltea::vrm {

struct SpringFrame {
    std::vector<core::Transform> local_pose;
    unsigned substeps = 0;
    bool reset = false;
};

// Per-occurrence disposable state. The immutable PreparedModel used for
// successive calls must outlive the simulation; changing it resets the state.
class SpringSimulation {
public:
    static constexpr double step_seconds = 1.0 / 120.0;
    static constexpr double max_frame_seconds = 0.05;
    static constexpr unsigned max_substeps = 6;
    static constexpr float teleport_distance = 2.0f;

    // Explicit discontinuities reset to the evaluated upstream pose, not bind
    // pose. A passive save must not invoke reset.
    [[nodiscard]] bool reset(const core::PreparedModel& model,
                             std::span<const core::Transform> upstream,
                             const core::Transform& model_to_world = {});

    // Dense asset-node local TRS, with a shared model-to-world transform.
    // Wind and gravity are world-space. A zero dt renders without changing
    // the retained tails, previous frame, or fractional tick time.
    [[nodiscard]] std::optional<SpringFrame> advance(const core::PreparedModel& model,
                                                     std::span<const core::Transform> upstream,
                                                     double dt, Vec3 wind = {},
                                                     const core::Transform& model_to_world = {});

private:
    const core::PreparedModel* model_ = nullptr;
    std::vector<core::Transform> previous_pose_;
    core::Transform previous_root_;
    std::vector<Vec3> previous_heads_;
    std::vector<Vec3> previous_tails_, current_tails_;
    double remainder_ = 0;
};

} // namespace noveltea::vrm

#endif // NOVELTEA_VRM_SPRING_BONES_HPP
