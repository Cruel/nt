#include "render/bgfx/bgfx_stage_surface_executor.hpp"

#include "render/bgfx/bgfx_geometry_submission.hpp"
#include "render/bgfx/render_host.hpp"

#include <SDL3/SDL_log.h>

namespace noveltea::bgfx_backend {
namespace {

core::Diagnostic invalid_simulation(std::string message)
{
    return {.code = "stage.simulation_invalid", .message = std::move(message)};
}

std::uint32_t device_view_count()
{
    const auto* caps = bgfx::getCaps();
    return caps ? caps->limits.maxViews : 0;
}

} // namespace

void StageSurfaceExecutor::warn_once(std::string code, std::string message)
{
    if (!m_warnings.insert(code).second)
        return;
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "[%s] %s", code.c_str(), message.c_str());
    m_diagnostics.push_back({.code = std::move(code),
                             .message = std::move(message),
                             .severity = core::ErrorSeverity::Warning});
}

void StageSurfaceExecutor::retire_simulation_charges(EffectWorkingSet& effects) const
{
    const auto live = m_render_host->simulations.allocations();
    effects.release_if([&](const auto& allocation) {
        return allocation.is_simulation() && std::ranges::find(live, allocation) == live.end();
    });
}

core::Result<std::vector<SimulationSurfaceLease>, core::Diagnostics>
StageSurfaceExecutor::admit_simulations(std::span<const SimulationAdmissionEntry> entries)
{
    using Result = core::Result<std::vector<SimulationSurfaceLease>, core::Diagnostics>;
    auto& pool = m_render_host->simulations;
    if (entries.empty())
        return Result::success({});
    if (!m_initialized)
        return Result::failure({{.code = "render_host.uninitialized",
                                 .message = "Simulation RenderHost is not initialized"}});
    const auto* caps = bgfx::getCaps();
    const std::uint32_t max_size =
        caps ? std::min<std::uint32_t>(caps->limits.maxTextureSize, UINT16_MAX) : 0;

    // Check the complete active set before allocating any of it.
    std::uint64_t views = 0;
    std::size_t candidates = 0;
    std::vector<SimulationSurface> continuing;
    for (const auto& entry : entries) {
        if (entry.continuing) {
            const auto surface = entry.continuing->surface;
            if (!pool.live(surface))
                return Result::failure({invalid_simulation("Continuing simulation is stale")});
            if (std::ranges::find(continuing, surface) != continuing.end())
                continue;
            continuing.push_back(surface);
            views += entry.continuing->desc.max_substeps;
            continue;
        }
        const auto& desc = entry.desc;
        if (!desc.extent.width || !desc.extent.height || desc.extent.width > max_size ||
            desc.extent.height > max_size)
            return Result::failure(
                {invalid_simulation("Simulation extent is unavailable on this device")});
        if (!desc.attachments || desc.attachments > simulation_max_attachments)
            return Result::failure({invalid_simulation("Simulation needs 1 to 4 attachments")});
        if (!desc.max_substeps)
            return Result::failure({invalid_simulation("Simulation needs at least one substep")});
        if (desc.prewarm_steps > simulation_max_prewarm_steps)
            return Result::failure({invalid_simulation("Simulation prewarm exceeds 240 steps")});
        views += desc.max_substeps;
        ++candidates;
    }
    if (views > simulation_view_capacity)
        return Result::failure({SimulationViewLedger::capacity_error(views)});
    if (candidates > pool.free_slots())
        return Result::failure(
            {{.code = "stage.simulation_pool_capacity",
              .message = "Persistent simulation pool is full, counting slots that are still "
                         "retained during replacement"}});

    auto effects = m_effect_memory;
    effects.set_device_limit(m_render_host->effect_memory_limit());
    effects.release_if([&](const auto& allocation) {
        return allocation.kind == EffectSurfaceAllocation::Kind::Output &&
               !m_render_host->live(allocation.surface);
    });
    retire_simulation_charges(effects);
    const auto capability = m_render_host->probe_simulation_capability();
    std::vector<SimulationStorage> storages;
    storages.reserve(entries.size());
    for (const auto& entry : entries) {
        auto& storage = storages.emplace_back();
        if (entry.continuing)
            continue;
        const auto& desc = entry.desc;
        storage = select_simulation_storage(capability, desc.attachments, desc.linear_consumer);
        if (!storage.format)
            continue;
        // The slot is unknown until allocation, so give each candidate a distinct identity.
        const SimulationSurface provisional{static_cast<std::uint16_t>(storages.size()), 0};
        if (auto charged = effects.charge(
                SimulationSurfacePool::slot_allocation(provisional, desc, *storage.format));
            !charged)
            return Result::failure({charged.error()});
        for (const auto& scratch :
             SimulationSurfacePool::scratch_allocations(desc, *storage.format))
            if (auto charged = effects.charge(scratch); !charged)
                return Result::failure({charged.error()});
    }

    if (!m_surface_lifetime)
        m_surface_lifetime = std::make_shared<int>(0);
    std::vector<SimulationSurfaceLease> leases;
    leases.reserve(entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].continuing) {
            leases.push_back(entries[i].continuing);
            continue;
        }
        // Dropping `leases` on failure returns every slot this admission already took.
        const auto acquired = pool.acquire(entries[i].desc, storages[i]);
        if (!acquired)
            return Result::failure({acquired.error()});
        const std::weak_ptr<int> lifetime = m_surface_lifetime;
        leases.push_back(SimulationSurfaceLease(
            new RetainedSimulationSurface{acquired.value(), entries[i].desc, storages[i]},
            [host = m_render_host, lifetime](const RetainedSimulationSurface* retained) {
                if (!lifetime.expired())
                    host->simulations.release(retained->surface);
                delete retained;
            }));
    }
    // Replace the provisional charges with the identities that now exist.
    retire_simulation_charges(effects);
    for (const auto& allocation : pool.allocations())
        if (auto charged = effects.charge(allocation); !charged)
            return Result::failure({charged.error()});
    m_effect_memory = std::move(effects);

    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].continuing)
            continue;
        if (!storages[i].format)
            warn_once("stage.simulation_float_unavailable",
                      "This device cannot render to float textures. Simulations are not stepped "
                      "and read as zero.");
        else if (entries[i].desc.linear_consumer && !storages[i].linear)
            warn_once("stage.simulation_linear_filter_unavailable",
                      "This device cannot filter the simulation float format. Simulation "
                      "consumers use point sampling.");
    }
    return Result::success(std::move(leases));
}

void StageSurfaceExecutor::activate_simulations(std::span<const SimulationSurfaceLease> active)
{
    m_render_host->simulations.set_active(active);
}

core::Result<std::uint32_t, core::Diagnostics>
StageSurfaceExecutor::check_simulation_steps(std::span<const SimulationStepRequest> requests,
                                             bool prewarm) const
{
    using Result = core::Result<std::uint32_t, core::Diagnostics>;
    const auto& pool = m_render_host->simulations;
    std::uint32_t steps = 0;
    for (std::size_t i = 0; i < requests.size(); ++i) {
        const auto& request = requests[i];
        if (!request.target || !pool.live(request.target->surface))
            return Result::failure({invalid_simulation("Simulation generation is unavailable")});
        const auto same_target = [&](const auto& other) {
            return other.target->surface == request.target->surface;
        };
        if (pool.stepped(request.target->surface) ||
            std::ranges::any_of(requests.first(i), same_target))
            return Result::failure({invalid_simulation("Simulation was already stepped")});
        if (!request.substeps)
            continue;
        if (pool.frozen(request.target->surface))
            return Result::failure({invalid_simulation("Simulation is frozen")});
        const auto& desc = request.target->desc;
        if (request.substeps > (prewarm ? desc.prewarm_steps : desc.max_substeps))
            return Result::failure(
                {invalid_simulation("Simulation exceeds its admitted substeps")});
        if (!request.bind)
            return Result::failure({invalid_simulation("Simulation has no program binder")});
        if (request.target->storage.format)
            steps += request.substeps;
    }
    return Result::success(steps);
}

core::Result<void, core::Diagnostics>
StageSurfaceExecutor::submit_simulation_substep(const SimulationStepRequest& request,
                                                std::uint16_t index, std::uint16_t view)
{
    using Result = core::Result<void, core::Diagnostics>;
    auto& pool = m_render_host->simulations;
    const auto surface = request.target->surface;
    const auto& desc = request.target->desc;
    const auto input = pool.substep_input(surface, index);
    const auto output = pool.substep_output(surface, index, request.substeps);
    auto program = request.bind({.view = view,
                                 .index = index,
                                 .count = request.substeps,
                                 .extent = desc.extent,
                                 .state = std::span(input.textures).first(desc.attachments)});
    QuadCommand quad;
    quad.rect = {0, 0, 1, 1};
    quad.uv = RenderHost::surface_uv();
    if (!program || !bgfx::isValid(bgfx::ProgramHandle{program.value()}) ||
        !m_render_host->bind_surface_quad(quad)) {
        bgfx::discard();
        return Result::failure(
            program ? core::Diagnostics{{.code = "stage.simulation_program_unavailable",
                                         .message = "Simulation program is unavailable"}}
                    : std::move(program).error());
    }
    constexpr float ortho[16]{2, 0, 0, 0, 0, -2, 0, 0, 0, 0, 1, 0, -1, 1, 0, 1};
    bgfx::setViewFrameBuffer(view, bgfx::FrameBufferHandle{output.framebuffer});
    bgfx::setViewRect(view, 0, 0, desc.extent.width, desc.extent.height);
    bgfx::setViewScissor(view);
    bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
    bgfx::setViewClear(view, BGFX_CLEAR_NONE);
    bgfx::setViewTransform(view, nullptr, ortho);
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
    m_render_host->record_view(view);
    m_render_host->pass(view).submit(bgfx::ProgramHandle{program.value()});
    return Result::success();
}

core::Result<void, core::Diagnostics>
StageSurfaceExecutor::step_simulations(std::span<const SimulationStepRequest> requests,
                                       SimulationFrameResolved resolved)
{
    using Result = core::Result<void, core::Diagnostics>;
    auto& pool = m_render_host->simulations;
    if (resolved)
        m_simulation_resolved.push_back(std::move(resolved));
    const auto fail = [&](core::Diagnostics errors) {
        pool.fail_frame();
        return Result::failure(std::move(errors));
    };
    if (pool.failed())
        return fail({{.code = "stage.simulation_frame_failed",
                      .message = "This frame's simulation was already discarded"}});
    auto steps = check_simulation_steps(requests, false);
    if (!steps)
        return fail(std::move(steps).error());
    if (!steps.value())
        return Result::success();
    const auto reserved = pool.views.reserve(steps.value(), device_view_count());
    if (!reserved)
        return fail({reserved.error()});
    auto view = reserved.value();
    for (const auto& request : requests) {
        if (!request.substeps || !request.target->storage.format)
            continue;
        for (std::uint16_t index = 0; index < request.substeps; ++index)
            if (auto submitted = submit_simulation_substep(request, index, view++); !submitted)
                return fail(std::move(submitted).error());
        pool.mark_stepped(request.target->surface);
    }
    return Result::success();
}

core::Result<std::uint32_t, core::Diagnostics>
StageSurfaceExecutor::prewarm_simulations(std::span<const SimulationStepRequest> requests)
{
    using Result = core::Result<std::uint32_t, core::Diagnostics>;
    auto& pool = m_render_host->simulations;
    // A silent frame submits everything queued so far, so none of a real frame may be pending.
    if (m_render_host->frame_open())
        return Result::failure({invalid_simulation("Simulation prewarm must run between frames")});
    auto steps = check_simulation_steps(requests, true);
    if (!steps)
        return Result::failure(std::move(steps).error());
    if (!steps.value())
        return Result::success(0);
    const auto device_views = device_view_count();
    std::uint32_t frames = 0;
    const auto submit_chunk = [&] {
        m_render_host->silent_frame();
        pool.views.reset();
        ++frames;
    };
    const auto finish = [&](SimulationFrameDecision decision) {
        // Also flushes the substeps of a failed prewarm, whose views the next frame reuses.
        if (pool.views.views())
            submit_chunk();
        pool.resolve(decision);
        // Silent frames consumed the transient storage reserved for the next real frame.
        m_geometry.renew_direct_canvas_reservation();
    };
    for (const auto& request : requests) {
        if (!request.substeps || !request.target->storage.format)
            continue;
        for (std::uint16_t index = 0; index < request.substeps; ++index) {
            if (pool.views.views() == simulation_view_capacity)
                submit_chunk();
            const auto view = pool.views.reserve(1, device_views);
            auto submitted = view ? submit_simulation_substep(request, index, view.value())
                                  : core::Result<void, core::Diagnostics>::failure({view.error()});
            if (!submitted) {
                finish(SimulationFrameDecision::Discard);
                return Result::failure(std::move(submitted).error());
            }
        }
        pool.mark_stepped(request.target->surface);
    }
    finish(SimulationFrameDecision::Commit);
    return Result::success(frames);
}

SimulationTextureBinding
StageSurfaceExecutor::simulation_texture(const SimulationSurfaceLease& target,
                                         std::uint8_t attachment)
{
    if (!target)
        return {};
    return {.texture = m_render_host->simulations.texture(target->surface, attachment),
            .sampler_flags = static_cast<std::uint32_t>(
                BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP |
                (target->storage.linear ? BGFX_SAMPLER_NONE : BGFX_SAMPLER_POINT))};
}

void StageSurfaceExecutor::record_live_stage_result(bool complete) noexcept
{
    if (complete)
        m_simulation_stage_complete = true;
    else
        m_render_host->simulations.fail_frame();
}

void StageSurfaceExecutor::resolve_simulation_frame(bool submitted)
{
    auto& pool = m_render_host->simulations;
    // A frame whose Stage was never drawn has nothing to publish its state with.
    const auto decision = submitted && m_simulation_stage_complete && !pool.failed()
                              ? SimulationFrameDecision::Commit
                              : SimulationFrameDecision::Discard;
    pool.resolve(decision);
    pool.views.reset();
    m_simulation_stage_complete = false;
    // Observers may release leases or queue work for the next frame.
    for (const auto& resolved : std::exchange(m_simulation_resolved, {}))
        resolved(decision);
}

} // namespace noveltea::bgfx_backend
