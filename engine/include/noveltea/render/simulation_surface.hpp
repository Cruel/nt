#pragma once
#ifndef NOVELTEA_RENDER_SIMULATION_SURFACE_HPP
#define NOVELTEA_RENDER_SIMULATION_SURFACE_HPP

#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/render/render_surface.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>

namespace noveltea {

inline constexpr std::uint8_t simulation_max_attachments = 4;
inline constexpr std::uint16_t simulation_max_prewarm_steps = 240;

// Generation-checked identity in the persistent simulation pool, unrelated to RenderSurface.
struct SimulationSurface {
    std::uint16_t slot = UINT16_MAX;
    std::uint64_t generation = 0;
    bool operator==(const SimulationSurface&) const = default;
};

struct SimulationSurfaceDesc {
    RenderSurfaceExtent extent;
    std::uint8_t attachments = 1;
    // Worst-case substeps in one frame. Admission reserves this many views.
    std::uint16_t max_substeps = 1;
    std::uint16_t prewarm_steps = 0;
    // Some consumer samples the published result with linear filtering.
    bool linear_consumer = false;
    bool operator==(const SimulationSurfaceDesc&) const = default;
};

struct SimulationFloatCapability {
    bool rgba32f = false; // Renderable
    bool rgba16f = false; // Renderable
    bool rgba32f_linear = false;
    bool rgba16f_linear = false;
    std::uint8_t max_attachments = 0;
};

struct SimulationStorage {
    // Empty when the device renders to no float format. Nothing is then allocated or stepped.
    std::optional<RenderSurfaceFormat> format;
    // Effective filter for consumers. State reads always use points.
    bool linear = false;
    bool operator==(const SimulationStorage&) const = default;
};

[[nodiscard]] constexpr SimulationStorage
select_simulation_storage(const SimulationFloatCapability& capability, std::uint8_t attachments,
                          bool linear_consumer) noexcept
{
    if (attachments > capability.max_attachments)
        return {};
    if (linear_consumer && capability.rgba32f && capability.rgba32f_linear)
        return {RenderSurfaceFormat::Rgba32f, true};
    if (linear_consumer && capability.rgba16f && capability.rgba16f_linear)
        return {RenderSurfaceFormat::Rgba16f, true};
    if (capability.rgba32f)
        return {RenderSurfaceFormat::Rgba32f, false};
    if (capability.rgba16f)
        return {RenderSurfaceFormat::Rgba16f, false};
    return {};
}

// Seconds in one stored particle age unit. Half floats count whole steps, which stay exact where
// accumulated seconds would drift.
[[nodiscard]] constexpr float particle_age_unit(const SimulationStorage& storage,
                                                std::uint16_t fixed_fps) noexcept
{
    return storage.format == RenderSurfaceFormat::Rgba16f && fixed_fps != 0
               ? 1.0f / static_cast<float>(fixed_fps)
               : 1.0f;
}

struct RetainedSimulationSurface {
    SimulationSurface surface;
    SimulationSurfaceDesc desc;
    SimulationStorage storage;
};

// Owns one pool slot. Releasing the last lease retires that exact generation.
using SimulationSurfaceLease = std::shared_ptr<const RetainedSimulationSurface>;

// One member of the complete active set being admitted.
struct SimulationAdmissionEntry {
    SimulationSurfaceDesc desc; // Ignored for a continuing occurrence.
    SimulationSurfaceLease continuing;
};

struct SimulationSubstep {
    std::uint16_t view = 0;
    std::uint16_t index = 0;
    std::uint16_t count = 0;
    RenderSurfaceExtent extent;
    // One texture per attachment. Before the first commit these are a 1x1 zero texture, so
    // shaders must address state with normalized coordinates. The textures carry POINT | CLAMP
    // as their own sampler flags. Do not override them.
    std::span<const std::uint16_t> state;
};

// Binds uniforms and textures for one substep and returns the program to run. The renderer
// supplies the target, full-target geometry and unblended replacement writes.
using SimulationSubstepBinder =
    std::function<core::Result<std::uint16_t, core::Diagnostics>(const SimulationSubstep&)>;

struct SimulationStepRequest {
    SimulationSurfaceLease target;
    std::uint16_t substeps = 0;
    SimulationSubstepBinder bind;
};

enum class SimulationFrameDecision : std::uint8_t {
    Commit,
    Discard
};

// Runs exactly once per step call, when the frame ends or the renderer shuts down.
using SimulationFrameResolved = std::function<void(SimulationFrameDecision)>;

struct SimulationTextureBinding {
    std::uint16_t texture = UINT16_MAX;
    std::uint32_t sampler_flags = 0;
};

struct SimulationDiagnostics {
    std::uint16_t slots = 0;
    std::uint16_t float_textures = 0;
    std::uint16_t frame_views = 0;
    std::uint64_t bytes = 0;
};

} // namespace noveltea

#endif // NOVELTEA_RENDER_SIMULATION_SURFACE_HPP
