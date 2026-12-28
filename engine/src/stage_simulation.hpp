#pragma once

#include "noveltea/stage_presentation.hpp"

namespace noveltea {

class Renderer;

namespace stage_detail {

[[nodiscard]] bool compatible_simulation_config(const core::SimulationAttachment& left,
                                                const core::SimulationAttachment& right,
                                                bool left_linear, bool right_linear) noexcept;

// Resolves `linear_consumer` for every Simulation Surface in the snapshot by scanning all
// Material Applications in the same Stage / Composition instance scope.
[[nodiscard]] bool simulation_has_linear_consumer(const core::MountedStage& stage,
                                                  const core::MountedStageNode& producer);

// Builds or carries forward `candidate.simulations` from `previous` and resolves each simulation's
// Material and image textures.
[[nodiscard]] core::Result<void, core::Diagnostics>
prepare_stage_simulations(RealizedStageFrame& candidate, const RealizedStageFrame* previous,
                          SpriteResourceResolver& resources);

// Copies every simulation's resolved `SimulationTextureSource` lease into all consuming sprites,
// meshes, LayoutSurface materials, Model material overrides and flattened groups. Idempotent.
void bind_stage_simulation_textures(RealizedStageFrame& frame);

// Updates each simulation's effective `time_scale` from the current StageEvaluationSamples.
void refresh_stage_simulation_time_scales(RealizedStageFrame& frame);

// Marks every simulation occurrence in `frame` for clean reset + deterministic prewarm.
void mark_simulations_reset(RealizedStageFrame& frame) noexcept;

// Admits candidate simulation slots alongside currently retained slots and binds the resulting
// leases onto `candidate`. Failure changes nothing in the live pool or `previous`.
[[nodiscard]] core::Result<void, core::Diagnostics>
admit_stage_simulations(RealizedStageFrame& candidate, Renderer& renderer,
                        std::uint16_t preview_prewarm_capacity = 0);

// Activates `frame`'s simulation leases in the pool (freezing any retained outgoing slots).
void activate_stage_simulations(const RealizedStageFrame& frame, Renderer& renderer);

// Clears and runs deterministic `prewarmSteps` between frames for any simulation needing reset.
// Safe to call when no GPU frame is open; leaves `needs_reset` set if called while a frame is open.
[[nodiscard]] core::Result<void, core::Diagnostics>
prewarm_stage_simulations(const RealizedStageFrame& frame, Renderer& renderer,
                          std::optional<std::uint16_t> steps = std::nullopt,
                          std::optional<std::uint32_t> seed = std::nullopt);

struct SimulationPreviewStep {
    float speed = 1.f;
    std::function<void()> committed_step = {};
};

// Steps every active simulation in `frame` at most once for this tick using fixed-step
// accumulation bounded by `maxSubsteps`. Commits clock state atomically with GPU textures.
[[nodiscard]] core::Result<void, core::Diagnostics> step_stage_simulations(
    const RealizedStageFrame& frame, const core::RuntimeClockUpdate& clock, Renderer& renderer,
    const std::map<core::StageOccurrenceId, float>* reactive_time_scales = nullptr,
    const SimulationPreviewStep* preview = nullptr,
    const std::map<core::StageOccurrenceId, core::Mat4>* emitter_transforms = nullptr,
    const std::map<core::StageOccurrenceId, core::EvaluatedParticleEmitter>*
        reactive_particle_scales = nullptr);

// Queues one burst for the emitter's next committed step, whether or not it is emitting. Returns
// false when `node` is not a realized Particle Emitter or `count` is outside [1, maxParticles].
[[nodiscard]] bool request_particle_burst(const RealizedStageFrame& frame,
                                          core::StageOccurrenceId node,
                                          std::optional<std::uint32_t> count = std::nullopt);

} // namespace stage_detail

} // namespace noveltea
