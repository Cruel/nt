#include "bgfx_stage_surface_executor.hpp"

#include "bgfx_geometry_submission.hpp"
#include "bgfx_world_mesh.hpp"
#include "bgfx_material_binder.hpp"
#include "bgfx_renderer_internal.hpp"
#include "render_host.hpp"
#include "bgfx_shader_program_cache.hpp"
#include "noveltea/active_text_layout.hpp"
#include "noveltea/render/stage_blur.hpp"

#include <SDL3/SDL_log.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace noveltea::bgfx_backend {

core::Result<RenderSurfaceLease, core::Diagnostics>
StageSurfaceExecutor::allocate_stage_surface(Rect viewport, bool with_depth,
                                             RenderSurfaceFormat format)
{
    using Result = core::Result<RenderSurfaceLease, core::Diagnostics>;
    const auto& presentation =
        m_candidate_presentation ? *m_candidate_presentation : m_presentation;
    if (!m_initialized || presentation.reference.size.width <= 0 ||
        presentation.reference.size.height <= 0)
        return Result::failure({{.code = "stage.surface_renderer_unavailable",
                                 .message = "Stage RenderHost is not initialized"}});
    const auto width = std::ceil(viewport.width * presentation.world_raster.size.width /
                                 presentation.reference.size.width);
    const auto height = std::ceil(viewport.height * presentation.world_raster.size.height /
                                  presentation.reference.size.height);
    if (!std::isfinite(width) || !std::isfinite(height) || width <= 0 || height <= 0 ||
        width > UINT16_MAX || height > UINT16_MAX)
        return Result::failure({{.code = "stage.surface_extent_invalid",
                                 .message = "Invalid Stage surface raster extent"}});
    return lease_stage_surface(
        {static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height)}, with_depth, 0,
        storable_format(format));
}

core::Result<RenderSurfaceLease, core::Diagnostics>
StageSurfaceExecutor::allocate_stage_output_surface(const core::StageSurfaceSize& size,
                                                    bool with_depth, RenderSurfaceFormat format)
{
    using Result = core::Result<RenderSurfaceLease, core::Diagnostics>;
    const auto* caps = bgfx::getCaps();
    if (!m_initialized || !caps)
        return Result::failure({{.code = "stage.surface_renderer_unavailable",
                                 .message = "Stage RenderHost is not initialized"}});
    const auto& presentation =
        m_candidate_presentation ? *m_candidate_presentation : m_presentation;
    const auto resolved = core::resolve_stage_surface_extent(
        size, presentation.world_raster.size.width, presentation.world_raster.size.height,
        std::min<std::uint32_t>(caps->limits.maxTextureSize, UINT16_MAX));
    if (!resolved)
        return Result::failure({resolved.error()});
    const RenderSurfaceExtent extent{static_cast<std::uint16_t>(resolved.value().width),
                                     static_cast<std::uint16_t>(resolved.value().height)};
    // Refuse before creating the texture. Leases of the revision being replaced still count.
    format = storable_format(format);
    const EffectSurfaceAllocation output{.kind = EffectSurfaceAllocation::Kind::Output,
                                         .extent = extent,
                                         .format = format,
                                         .depth = with_depth};
    const auto bytes = output.checked_bytes();
    const auto limit = std::min(m_render_host->effect_memory_limit(), EffectWorkingSet::capacity);
    auto existing = m_render_host->simulations.allocations();
    std::uint64_t retained = *m_output_surface_bytes;
    for (const auto& allocation : existing)
        retained += allocation.bytes();
    for (const auto& allocation : m_effect_memory.allocations()) {
        if (allocation.kind == EffectSurfaceAllocation::Kind::Output || allocation.is_simulation())
            continue;
        existing.push_back(allocation);
        retained += allocation.bytes();
    }
    const auto demand = bytes ? checked_add_u64(retained, *bytes) : std::nullopt;
    if (!demand || *demand > limit)
        return Result::failure(
            {{.code = "stage.effect_memory_capacity",
              .message = EffectWorkingSet::format_capacity_error(demand, limit, existing, output,
                                                                 bytes, *m_output_surface_bytes)}});
    return lease_stage_surface(extent, with_depth, *bytes, format);
}

RenderSurfaceFormat StageSurfaceExecutor::storable_format(RenderSurfaceFormat format) const
{
    return format == RenderSurfaceFormat::Rgba16f && m_render_host->probe_hdr_capability().supported
               ? format
               : RenderSurfaceFormat::Rgba8;
}

core::Result<RenderSurfaceLease, core::Diagnostics>
StageSurfaceExecutor::lease_stage_surface(RenderSurfaceExtent extent, bool with_depth,
                                          std::uint64_t output_bytes, RenderSurfaceFormat format)
{
    using Result = core::Result<RenderSurfaceLease, core::Diagnostics>;
    auto allocated = m_render_host->create_stage_surface(extent, with_depth, format);
    if (!allocated && allocated.error().code == "render_surface.pool_exhausted" &&
        !m_idle_shadow_targets.empty()) {
        m_idle_shadow_targets.clear();
        allocated = m_render_host->create_stage_surface(extent, with_depth, format);
    }
    if (!allocated)
        return Result::failure({allocated.error()});
    if (!m_surface_lifetime)
        m_surface_lifetime = std::make_shared<int>(0);
    const std::weak_ptr<int> lifetime = m_surface_lifetime;
    *m_output_surface_bytes += output_bytes;
    return Result::success(RenderSurfaceLease(
        new RetainedRenderSurface{allocated.value(), extent, format},
        [host = m_render_host, lifetime, charged = m_output_surface_bytes,
         output_bytes](const RetainedRenderSurface* resource) {
            *charged -= output_bytes;
            if (!lifetime.expired())
                (void)host->release_stage_surface(resource->surface, resource->extent);
            delete resource;
        }));
}

namespace {
template<class Command>
std::array<std::optional<RenderSurface>, 2> sampled_surfaces(const Command& command)
{
    return {command.surface_source,
            command.visual_mask ? command.visual_mask->surface : std::nullopt};
}

bool is_shadow(const StageSurfacePass& pass)
{
    return std::holds_alternative<ShadowDepthBatch>(pass.content);
}

std::optional<core::CameraMatrices> shadow_camera(const core::EvaluatedDirectLight& entry,
                                                  float near_clip)
{
    const auto& light = entry.light;
    auto world = entry.world.value_or(core::identity_matrix);
    if (!entry.world) {
        const auto z = Vec3{-entry.direction.x, -entry.direction.y, -entry.direction.z};
        const auto up = std::abs(z.y) > .99f ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
        auto x = Vec3{up.y * z.z - up.z * z.y, up.z * z.x - up.x * z.z, up.x * z.y - up.y * z.x};
        const auto length = std::hypot(x.x, x.y, x.z);
        if (length <= 0 || !std::isfinite(length))
            return std::nullopt;
        x = {x.x / length, x.y / length, x.z / length};
        const auto y = Vec3{z.y * x.z - z.z * x.y, z.z * x.x - z.x * x.z, z.x * x.y - z.y * x.x};
        world = {x.x,
                 x.y,
                 x.z,
                 0,
                 y.x,
                 y.y,
                 y.z,
                 0,
                 z.x,
                 z.y,
                 z.z,
                 0,
                 entry.position.x,
                 entry.position.y,
                 entry.position.z,
                 1};
    }
    const core::CameraProjection projection =
        light.kind == core::LightKind::Directional
            ? core::CameraProjection{core::Orthographic3D{2 * light.shadow_extent, near_clip,
                                                          light.shadow_far}}
            : core::CameraProjection{
                  core::Perspective3D{2 * light.outer_cone_angle_deg, near_clip, light.range}};
    return core::camera_matrices(projection, world, {0, 0, 1, 1});
}

core::Mat4 shadow_sampling_matrix(const core::CameraMatrices& camera, const bgfx::Caps& caps)
{
    auto bias = core::identity_matrix;
    bias[0] = .5f;
    bias[5] = caps.originBottomLeft ? .5f : -.5f;
    bias[12] = bias[13] = .5f;
    if (caps.homogeneousDepth)
        bias[10] = bias[14] = .5f;
    const auto projection = core::projection_for_clip_depth(
        camera.projection, caps.homogeneousDepth ? core::ClipDepthRange::NegativeOneToOne
                                                 : core::ClipDepthRange::ZeroToOne);
    return core::multiply(bias, core::multiply(projection, camera.view));
}

} // namespace

bool StageSurfaceExecutor::surface_initialized(RenderSurface surface) const noexcept
{
    return std::ranges::find(m_initialized_stage_surfaces, surface) !=
           m_initialized_stage_surfaces.end();
}

StageSurfaceExecutor::EffectivePipeline
StageSurfaceExecutor::probe_effective_pipeline(const StageSurfacePass& pass) const
{
    if (!pass.effect || pass.effect->requested_pipeline != core::ColorPipeline::Hdr)
        return {};
    return effective_pipeline_for(pass, m_render_host->probe_hdr_capability());
}

StageSurfaceExecutor::EffectivePipeline
StageSurfaceExecutor::effective_pipeline_for(const StageSurfacePass& pass,
                                             const HdrCapabilityDiagnostics& capability)
{
    if (!pass.effect || pass.effect->requested_pipeline != core::ColorPipeline::Hdr)
        return {};
    // A group whose surface fell back to RGBA8 composites in display color for this frame.
    const bool storable = !pass.effect->keep_linear ||
                          (pass.target && pass.target->format == RenderSurfaceFormat::Rgba16f);
    if (storable && capability.supported)
        return {core::ColorPipeline::Hdr, core::ColorPipeline::Hdr, {}};
    return {core::ColorPipeline::Hdr, core::ColorPipeline::Sdr,
            !capability.supported ? capability.reason
                                  : "Canvas group surface has no linear storage."};
}

StageSurfaceExecutor::EffectivePipeline
StageSurfaceExecutor::resolve_effective_pipeline(const StageSurfacePass& pass,
                                                 bool record_diagnostics)
{
    auto resolved = probe_effective_pipeline(pass);
    if (record_diagnostics && resolved.requested == core::ColorPipeline::Hdr &&
        resolved.effective == core::ColorPipeline::Sdr && !resolved.fallback_reason.empty()) {
        if (m_hdr_fallback_reasons.insert(resolved.fallback_reason).second) {
            const std::string message =
                "Linear HDR output fell back to SDR: " + resolved.fallback_reason;
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "[stage.hdr_fallback] %s", message.c_str());
            m_diagnostics.push_back({.code = "stage.hdr_fallback",
                                     .message = message,
                                     .severity = core::ErrorSeverity::Warning});
        }
    }
    return resolved;
}

core::Result<void, core::Diagnostics>
StageSurfaceExecutor::validate_hdr_materials(std::span<const StageSurfacePass> passes) const
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto accepts_hdr = [&](const std::optional<ParticleDraw>& particles) {
        return !particles || !particles->source ||
               m_geometry.accepts_hdr_output(particles->source->material);
    };
    for (const auto& pass : passes) {
        if (!pass.effect || pass.effect->requested_pipeline != core::ColorPipeline::Hdr)
            continue;
        if (const auto* quads = std::get_if<QuadBatch>(&pass.content)) {
            for (const auto& command : quads->commands()) {
                if (!accepts_hdr(command.particles))
                    return Result::failure({{.code = hdr_incompatible_material.code,
                                             .message = hdr_incompatible_material.message}});
                if (command.material.valid() && !command.is_hotspot_overlay() &&
                    !m_geometry.accepts_hdr_output(command.material))
                    return Result::failure({{.code = hdr_incompatible_material.code,
                                             .message = hdr_incompatible_material.message}});
            }
        }
        if (const auto* world = std::get_if<WorldMeshBatch>(&pass.content)) {
            for (const auto& command : world->commands) {
                if (!accepts_hdr(command.particles))
                    return Result::failure({{.code = hdr_incompatible_material.code,
                                             .message = hdr_incompatible_material.message}});
                if (command.material_binding &&
                    !m_geometry.accepts_hdr_output(command.material_binding->material))
                    return Result::failure({{.code = hdr_incompatible_material.code,
                                             .message = hdr_incompatible_material.message}});
            }
        }
        if (pass.effect->blur && pass.effect->blur->shade &&
            pass.effect->blur->shade->material.valid() &&
            !m_geometry.accepts_hdr_output(pass.effect->blur->shade->material))
            return Result::failure({{.code = hdr_incompatible_material.code,
                                     .message = hdr_incompatible_material.message}});
    }
    return Result::success();
}

std::vector<EffectSurfaceAllocation> StageSurfaceExecutor::producer_allocations(
    const StageSurfacePass& pass, const EffectivePipeline& pipeline, std::uint16_t scratch_slot)
{
    const auto extent = pass.target->extent;
    const bool world = std::holds_alternative<WorldMeshBatch>(pass.content);
    const auto scratch_format =
        pipeline.storage(pass.effect ? pass.effect->scratch_format : RenderSurfaceFormat::Rgba8);
    std::vector<EffectSurfaceAllocation> result{
        {.kind = EffectSurfaceAllocation::Kind::Scratch,
         .scratch_slot = scratch_slot,
         .extent = extent,
         .format = scratch_format,
         .samples = world && scratch_format == RenderSurfaceFormat::Rgba8
                        ? RenderHost::world_scratch_samples()
                        : std::uint16_t{1},
         .depth = world}};
    if (!pass.effect)
        return result;
    const auto count = std::min(pass.effect->intermediates.size(),
                                pass.effect->intermediate_count(pipeline.effective));
    for (std::uint16_t index = 0; index < count; ++index)
        result.push_back({.kind = EffectSurfaceAllocation::Kind::Intermediate,
                          .scratch_slot = scratch_slot,
                          .index = index,
                          .extent = pass.effect->intermediates[index],
                          .format = pipeline.storage(pass.effect->intermediate_format(index))});
    if (active_bloom(pass, pipeline.effective == core::ColorPipeline::Hdr))
        for (std::uint16_t level = 0; level < stage_bloom_levels; ++level)
            result.push_back(
                {.kind = EffectSurfaceAllocation::Kind::Intermediate,
                 .scratch_slot = scratch_slot,
                 .index = static_cast<std::uint16_t>(stage_bloom_first_intermediate + level),
                 .extent = stage_bloom_level_extent(extent, level),
                 .format = RenderSurfaceFormat::Rgba16f});
    return result;
}

core::Result<StageSurfaceExecutor::SurfacePlan, core::Diagnostics>
StageSurfaceExecutor::plan_surfaces(std::span<const StageSurfacePass> passes, PlanScope scope) const
{
    using Result = core::Result<SurfacePlan, core::Diagnostics>;
    const bool whole_frame = scope == PlanScope::Frame;
    SurfacePlan plan;
    if (!whole_frame) {
        plan.producers = m_stage_producers;
        plan.shadow_producers = m_shadow_producer_count;
    }
    // Retained revisions stay allocated while their replacement is admitted.
    plan.effects = m_effect_memory;
    plan.effects.set_device_limit(m_render_host->effect_memory_limit());
    plan.effects.release_if([&](const auto& allocation) {
        return allocation.kind == EffectSurfaceAllocation::Kind::Output &&
               !m_render_host->live(allocation.surface);
    });
    retire_simulation_charges(plan.effects);
    std::vector<RenderSurface> panel_targets;
    for (const auto& pass : passes) {
        if (std::holds_alternative<LayoutSurfaceBatch>(pass.content) && pass.target &&
            std::ranges::find(panel_targets, pass.target->surface) == panel_targets.end())
            panel_targets.push_back(pass.target->surface);
    }
    for (const auto& submission : m_layout_surface_submissions) {
        if (submission.target &&
            std::ranges::find(panel_targets, submission.target->surface) == panel_targets.end())
            panel_targets.push_back(submission.target->surface);
    }
    if (panel_targets.size() > layout_surface_producer_capacity)
        return Result::failure({{.code = "stage.layout_surface_pass_capacity",
                                 .message = "LayoutSurface producer reservations are exhausted"}});
    const auto* caps = bgfx::getCaps();
    const std::uint32_t device_views = caps ? caps->limits.maxViews : 0;
    plan.declarations.reserve(passes.size());
    plan.fresh.resize(passes.size());
    for (std::size_t index = 0; index < passes.size(); ++index) {
        const auto& pass = passes[index];
        if (!pass.target || !m_render_host->live(pass.target->surface) ||
            !std::isfinite(pass.viewport.x) || !std::isfinite(pass.viewport.y) ||
            !std::isfinite(pass.viewport.width) || !std::isfinite(pass.viewport.height) ||
            pass.viewport.width <= 0 || pass.viewport.height <= 0)
            return Result::failure({{.code = "stage.surface_stale",
                                     .message = "Stage surface generation is unavailable"}});
        const auto target = pass.target->surface;
        const auto extent = pass.target->extent;
        const bool layout = std::holds_alternative<LayoutSurfaceBatch>(pass.content);
        const bool shadow = is_shadow(pass);
        const bool world = std::holds_alternative<WorldMeshBatch>(pass.content);
        RenderPassDeclaration declaration{target, {}, 0, 0};
        const auto collect = [&](const auto& commands) {
            for (const auto& command : commands)
                for (const auto& input : sampled_surfaces(command))
                    if (input &&
                        std::ranges::find(declaration.inputs, *input) == declaration.inputs.end())
                        declaration.inputs.push_back(*input);
        };
        if (const auto* batch = std::get_if<QuadBatch>(&pass.content))
            collect(batch->commands());
        else if (const auto* material = std::get_if<LayoutSurfaceMaterialBatch>(&pass.content))
            collect(material->batch.commands());
        else if (shadow) {
            if (!m_render_host->has_depth(target) ||
                m_render_host->texture_index(target) != UINT16_MAX)
                return Result::failure({{.code = "stage.shadow_depth_required",
                                         .message = "Shadow pass requires a depth-only target"}});
        } else if (world) {
            if (!m_render_host->has_depth(target))
                return Result::failure({{.code = "stage.world_depth_required",
                                         .message = "World Stage pass requires a depth target"}});
            const auto& mesh = std::get<WorldMeshBatch>(pass.content);
            collect(mesh.commands);
            for (const auto& map : mesh.shadow_maps)
                declaration.inputs.push_back(map.surface);
        }

        const auto charge = [&](EffectSurfaceAllocation allocation) {
            plan.frame_effects.push_back(allocation);
            return plan.effects.charge(allocation);
        };
        if (layout || shadow) {
            if (shadow && plan.shadow_producers >= shadow_producer_capacity)
                return Result::failure({{.code = "stage.shadow_pass_capacity",
                                         .message = "Shadow producer view budget exhausted"}});
            if (layout) {
                if (!core::valid_layout_surface_size(extent.width, extent.height))
                    return Result::failure(
                        {{.code = "spatial.invalid_layout_surface_size",
                          .message = "LayoutSurface requires integral positive width and height "
                                     "within 8192 per axis and 16777216 pixels."}});
                if (auto charged = charge({.kind = EffectSurfaceAllocation::Kind::Output,
                                           .surface = target,
                                           .extent = extent,
                                           .format = pass.target->format,
                                           .depth = false});
                    !charged)
                    return Result::failure({charged.error()});
                if (auto charged = charge({.kind = EffectSurfaceAllocation::Kind::LayoutScratch,
                                           .surface = target,
                                           .extent = extent,
                                           .format = RenderSurfaceFormat::Rgba8,
                                           .depth = false});
                    !charged)
                    return Result::failure({charged.error()});
            }
            declaration.first_view =
                layout ? layout_surface_view_begin
                       : static_cast<std::uint16_t>(shadow_producer_begin + plan.shadow_producers);
            declaration.final_view = layout ? layout_surface_view_end : declaration.first_view;
            if (declaration.final_view >= device_views)
                return Result::failure(
                    {{.code = "stage.surface_view_unavailable",
                      .message = "Stage producer view is not available on this device"}});
            if (shadow)
                ++plan.shadow_producers;
            plan.declarations.push_back(std::move(declaration));
            continue;
        }

        const bool panel_material =
            std::holds_alternative<LayoutSurfaceMaterialBatch>(pass.content);
        if (pass.effect || panel_material) {
            auto charged = charge({.kind = EffectSurfaceAllocation::Kind::Output,
                                   .surface = target,
                                   .extent = extent,
                                   .format = pass.target->format,
                                   .depth = m_render_host->has_depth(target)});
            if (!charged)
                return Result::failure({charged.error()});
        }
        const auto submitted =
            whole_frame ? m_stage_surface_submissions.end()
                        : std::ranges::find_if(m_stage_surface_submissions, [&](const auto& entry) {
                              return entry.target->surface == target;
                          });
        if (submitted != m_stage_surface_submissions.end()) {
            if (!submitted->success) {
                if (!surface_initialized(target))
                    return Result::failure(
                        {{.code = "stage.surface_submission_failed",
                          .message = "Stage candidate already failed this frame"}});
                plan.retained_sample = true;
            }
            declaration.first_view = submitted->interval.first_view;
            declaration.final_view = submitted->interval.final_view;
        } else if (scope == PlanScope::Preflight && surface_initialized(target)) {
            // Retained transition endpoints are immutable during admission.
            declaration.first_view = declaration.final_view = stage_retained_sample_view;
            declaration.inputs.clear();
        } else {
            const auto effective_pipeline = probe_effective_pipeline(pass);
            const bool blooms =
                active_bloom(pass, effective_pipeline.effective == core::ColorPipeline::Hdr);
            if (effective_pipeline.effective == core::ColorPipeline::Hdr &&
                !pass.effect->keep_linear && !m_geometry.ensure_hdr_resolve(blooms))
                return Result::failure(
                    {{.code = blooms ? "stage.bloom_program_unavailable"
                                     : "stage.hdr_resolve_unavailable",
                      .message = "Required HDR output shaders are unavailable"}});
            const auto filters = static_cast<std::uint32_t>(
                (pass.effect ? pass.effect->filter_count(effective_pipeline.effective) : 0) +
                (blooms ? stage_bloom_views : 0));
            const auto reserved = plan.producers.reserve(2 + filters, device_views);
            if (!reserved)
                return Result::failure({reserved.error()});
            const auto interval = reserved.value();
            if (pass.effect) {
                if (pass.effect->intermediates.size() >
                    (blooms ? stage_bloom_first_intermediate
                            : stage_producer_intermediate_capacity))
                    return Result::failure(
                        {{.code = "stage.scratch_capacity",
                          .message = "Stage producer intermediate budget exhausted"}});
                for (const auto& allocation :
                     producer_allocations(pass, effective_pipeline, interval.scratch_slot))
                    if (auto charged = charge(allocation); !charged)
                        return Result::failure({charged.error()});
            } else if (panel_material) {
                if (auto charged = charge({.kind = EffectSurfaceAllocation::Kind::Scratch,
                                           .scratch_slot = interval.scratch_slot,
                                           .extent = extent,
                                           .format = pass.target->format,
                                           .depth = false});
                    !charged)
                    return Result::failure({charged.error()});
            }
            declaration.first_view = interval.first_view;
            declaration.final_view = interval.final_view;
            plan.fresh[index] = interval;
        }
        plan.declarations.push_back(std::move(declaration));
    }
    return Result::success(std::move(plan));
}

core::Result<void, core::Diagnostics>
StageSurfaceExecutor::append_shadow_passes(std::vector<StageSurfacePass>& passes, bool preflight)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto* caps = bgfx::getCaps();
    const auto warn = [&](std::string code, const char* message) {
        warn_once(std::move(code), message);
    };
    std::vector<StageSurfacePass> producers;
    const auto count = passes.size();
    for (std::size_t index = 0; index < count; ++index) {
        auto& pass = passes[index];
        auto* world = std::get_if<WorldMeshBatch>(&pass.content);
        if (!world || !world->shadow_maps.empty() ||
            std::ranges::none_of(world->lighting.direct,
                                 [](const auto& entry) { return entry.light.cast_shadows; }))
            continue;
        if (std::ranges::any_of(m_stage_surface_submissions,
                                [&](const auto& submitted) {
                                    return submitted.target->surface == pass.target->surface;
                                }) ||
            (preflight && std::ranges::find(m_initialized_stage_surfaces, pass.target->surface) !=
                              m_initialized_stage_surfaces.end()))
            continue;
        // A mount and publication revision distinguish stacked Stages and
        // transition endpoints. Cameras in the admitted sample share maps.
        if (world->shadow_stage) {
            const auto prior =
                std::find_if(passes.begin(), passes.begin() + index, [&](const auto& other) {
                    const auto* batch = std::get_if<WorldMeshBatch>(&other.content);
                    return batch && batch->shadow_stage == world->shadow_stage &&
                           batch->shadow_revision == world->shadow_revision &&
                           !batch->shadow_maps.empty();
                });
            if (prior != passes.begin() + index) {
                world->shadow_maps = std::get<WorldMeshBatch>(prior->content).shadow_maps;
                continue;
            }
        }
        if (!caps || caps->limits.maxTextureSamplers <= world_vertex_data_stage ||
            !m_geometry.shadow_ready()) {
            warn("stage.shadow_unavailable", "Shadow rendering is unavailable on this device");
            continue;
        }
        for (std::size_t light_index = 0;
             light_index < world->lighting.direct.size() && world->shadow_maps.size() < 3;
             ++light_index) {
            const auto& entry = world->lighting.direct[light_index];
            const auto& light = entry.light;
            if (!light.cast_shadows ||
                (light.kind != core::LightKind::Directional && light.kind != core::LightKind::Spot))
                continue;
            if (m_shadow_producer_count + producers.size() >= shadow_producer_capacity)
                return Result::failure({{.code = "stage.shadow_pass_capacity",
                                         .message = "Shadow producer views are queued"}});
            if (light.shadow_resolution == 0 || light.shadow_resolution > UINT16_MAX) {
                warn("stage.shadow_unavailable", "Invalid shadow map resolution");
                continue;
            }
            const auto resolution = static_cast<std::uint16_t>(light.shadow_resolution);
            const RenderSurfaceExtent extent{resolution, resolution};
            RenderSurfaceLease lease;
            const auto idle = std::ranges::find_if(m_idle_shadow_targets, [&](const auto& target) {
                return target->extent.width == extent.width &&
                       target->extent.height == extent.height;
            });
            if (idle != m_idle_shadow_targets.end()) {
                lease = std::move(*idle);
                m_idle_shadow_targets.erase(idle);
            } else {
                auto allocated = m_render_host->create_shadow_surface(extent);
                if (!allocated && allocated.error().code == "render_surface.pool_exhausted" &&
                    !m_idle_shadow_targets.empty()) {
                    m_idle_shadow_targets.clear();
                    allocated = m_render_host->create_shadow_surface(extent);
                }
                if (!allocated) {
                    if (allocated.error().code == "render_surface.pool_exhausted")
                        return Result::failure({allocated.error()});
                    warn("stage.shadow_unavailable",
                         "Readable depth-only shadow target unavailable");
                    continue;
                }
                if (!m_surface_lifetime)
                    m_surface_lifetime = std::make_shared<int>(0);
                const std::weak_ptr<int> lifetime = m_surface_lifetime;
                lease = RenderSurfaceLease(
                    new RetainedRenderSurface{allocated.value(), extent},
                    [host = m_render_host, lifetime](const RetainedRenderSurface* resource) {
                        if (!lifetime.expired())
                            (void)host->release_surface(resource->surface);
                        delete resource;
                    });
            }
            auto near_clip = light.shadow_near;
            if (light.kind == core::LightKind::Spot && near_clip < .5f &&
                m_render_host->shadow_depth16(lease->surface)) {
                near_clip = .5f;
                warn("stage.shadow_d16_near", "D16 spot shadow near plane clamped to 0.5m");
            }
            const auto camera = shadow_camera(entry, near_clip);
            if (!camera) {
                warn("stage.shadow_frustum_invalid", "Shadow light frustum is invalid");
                continue;
            }
            world->shadow_maps.push_back(
                {light_index,
                 lease->surface,
                 shadow_sampling_matrix(*camera, *caps),
                 {light.shadow_bias, light.shadow_normal_bias, 1.f / resolution, 1.f}});
            ShadowDepthBatch batch{*camera, {}};
            for (const auto& command : world->commands)
                if (command.shadows.cast && !command.transparent && !command.text &&
                    !command.particles && !command.hotspot_overlay)
                    batch.commands.push_back(command);
            producers.push_back(
                {std::move(lease), {0, 0, float(resolution), float(resolution)}, std::move(batch)});
        }
    }
    passes.insert(passes.end(), std::make_move_iterator(producers.begin()),
                  std::make_move_iterator(producers.end()));
    return Result::success();
}

core::Result<void, core::Diagnostics>
StageSurfaceExecutor::validate_stage_surface_passes(std::span<const StageSurfacePass> passes) const
{
    using Result = core::Result<void, core::Diagnostics>;
    if (passes.empty())
        return Result::success();
    if (auto hdr_ok = validate_hdr_materials(passes); !hdr_ok)
        return hdr_ok;
    for (const auto& pass : passes) {
        const EffectRejection* rejected = nullptr;
        const auto check = [&](const auto& command, const MaterialId* material, bool world) {
            if (rejected || (!command.color_matrix && !command.visual_mask && !command.emission))
                return;
            if (material && !m_geometry.accepts_fragment_effects(*material, world))
                rejected = command.emission       ? &emission_custom_fragment
                           : command.color_matrix ? &color_matrix_custom_fragment
                                                  : &visual_mask_custom_fragment;
            else if (command.visual_mask && !command.visual_mask->texture.valid() &&
                     !command.visual_mask->surface)
                rejected = &visual_mask_missing;
            else if constexpr (std::is_same_v<std::decay_t<decltype(command)>, QuadCommand>)
                rejected = GeometrySubmission::reject_quad_effects(command);
        };
        if (const auto* quads = std::get_if<QuadBatch>(&pass.content))
            for (const auto& command : quads->commands()) {
                if (!rejected)
                    rejected = m_geometry.reject_deformation(command);
                check(command, command.material.valid() ? &command.material : nullptr, false);
            }
        else if (const auto* world = std::get_if<WorldMeshBatch>(&pass.content))
            for (const auto& command : world->commands) {
                if (!rejected)
                    rejected = m_geometry.reject_world_draw(command);
                check(command,
                      command.material_binding ? &command.material_binding->material : nullptr,
                      true);
            }
        if (pass.effect && pass.effect->blur && pass.effect->blur->shade) {
            const auto& shade = *pass.effect->blur->shade;
            check(shade, shade.material.valid() ? &shade.material : nullptr, false);
        }
        if (rejected)
            return Result::failure({{.code = rejected->code, .message = rejected->message}});
        const auto* material = std::get_if<LayoutSurfaceMaterialBatch>(&pass.content);
        if (!material)
            continue;
        const auto& commands = material->batch.commands();
        if (commands.size() != 1 || !commands.front().surface_source || !m_shader_materials)
            return Result::failure(
                {{.code = "stage.layout_surface_material_invalid",
                  .message = "LayoutSurface Material must bind one panel surface"}});
        const auto* definition = find_material(*m_shader_materials, commands.front().material);
        if (!definition || definition->role != ShaderRole::Engine2D)
            return Result::failure(
                {{.code = "stage.layout_surface_material_invalid",
                  .message = "LayoutSurface Material must use engine-2d shader role"}});
        const auto resolved =
            resolve_material_shader_program(*m_shader_materials, commands.front().material,
                                            m_render_host->shader_program_cache->active_variant());
        if (!resolved.program ||
            std::ranges::none_of(resolved.program->samplers,
                                 [](const auto& sampler) { return sampler.name == "s_texColor"; }))
            return Result::failure(
                {{.code = "stage.layout_surface_material_invalid",
                  .message = "LayoutSurface Material requires a resolved s_texColor sampler"}});
    }
    if (std::ranges::any_of(passes,
                            [](const auto& pass) {
                                return std::holds_alternative<WorldMeshBatch>(pass.content);
                            }) &&
        !m_geometry.world_mesh_ready())
        return Result::failure({{.code = "stage.world_shader_unavailable",
                                 .message = "Built-in World Stage shaders are unavailable"}});
    // The first live frame draws every pass, including both transition endpoints.
    auto plan = plan_surfaces(passes, PlanScope::Frame);
    if (!plan)
        return Result::failure(std::move(plan).error());
    auto valid = m_render_host->validate_passes(plan.value().declarations);
    return valid ? Result::success() : Result::failure({std::move(valid).error()});
}

bool StageSurfaceExecutor::layout_surface_slot_queued(std::uint16_t slot) const noexcept
{
    return std::ranges::find(m_layout_surface_submissions, slot, &LayoutSurfaceSubmission::slot) !=
           m_layout_surface_submissions.end();
}

core::Result<void, core::Diagnostics> StageSurfaceExecutor::render_layout_surface_transaction(
    const StageSurfacePass& pass, std::uint16_t slot, bool preflight,
    const std::function<core::Result<void, core::Diagnostics>(RenderSurfaceExtent, std::uint16_t)>&
        render)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (!pass.target || !m_render_host->live(pass.target->surface) ||
        slot >= layout_surface_producer_capacity || !render)
        return Result::failure({{.code = "stage.layout_producer_unavailable",
                                 .message = "LayoutSurface producer or target unavailable"}});
    const auto target = pass.target->surface;
    const bool initialized = std::ranges::find(m_initialized_layout_surfaces, target) !=
                             m_initialized_layout_surfaces.end();
    // Unchanged publications and retained transition sources already have a complete image.
    if (preflight && initialized)
        return Result::success();
    const auto recover = [&](core::Diagnostics errors) {
        if (!preflight && initialized) {
            for (const auto& error : errors)
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "[layout-surface] %s: %s",
                            error.code.c_str(), error.message.c_str());
            return Result::success();
        }
        return Result::failure(std::move(errors));
    };
    const auto queued =
        std::ranges::find(m_layout_surface_submissions, slot, &LayoutSurfaceSubmission::slot);
    if (queued != m_layout_surface_submissions.end()) {
        if (queued->target->surface == target && queued->errors.empty())
            return Result::success();
        return recover({{.code = "stage.layout_surface_pass_capacity",
                         .message = "LayoutSurface slot already submitted in this GPU frame"}});
    }

    const auto extent = pass.target->extent;
    const auto* caps = bgfx::getCaps();
    if (!caps || !core::valid_layout_surface_size(extent.width, extent.height) ||
        extent.width > caps->limits.maxTextureSize || extent.height > caps->limits.maxTextureSize)
        return recover({{.code = "stage.layout_surface_scratch_invalid",
                         .message = "LayoutSurface extent exceeds supported surface limits"}});
    const EffectSurfaceAllocation scratch_allocation{
        .kind = EffectSurfaceAllocation::Kind::LayoutScratch,
        .surface = target,
        .extent = extent,
        .format = RenderSurfaceFormat::Rgba8,
        .depth = false};
    if (!m_render_host->layout_surface_scratch_matches(slot, extent)) {
        auto candidate_effects = m_effect_memory;
        candidate_effects.set_device_limit(m_render_host->effect_memory_limit());
        candidate_effects.release_if([&](const auto& allocation) {
            return allocation.kind == EffectSurfaceAllocation::Kind::Output &&
                   !m_render_host->live(allocation.surface);
        });
        retire_simulation_charges(candidate_effects);
        std::uint64_t tracked_output_bytes = 0;
        for (const auto& allocation : candidate_effects.allocations()) {
            if (allocation.kind == EffectSurfaceAllocation::Kind::Output)
                tracked_output_bytes += allocation.bytes();
        }
        const std::uint64_t untracked_output_bytes =
            *m_output_surface_bytes > tracked_output_bytes
                ? *m_output_surface_bytes - tracked_output_bytes
                : 0;
        const auto limit =
            std::min(m_render_host->effect_memory_limit(), EffectWorkingSet::capacity);
        const auto scratch_bytes = scratch_allocation.checked_bytes();
        const auto demand =
            scratch_bytes ? checked_add_u64(candidate_effects.bytes() + untracked_output_bytes,
                                            *scratch_bytes)
                          : std::nullopt;
        if (!demand || *demand > limit)
            return recover({{.code = "stage.effect_memory_capacity",
                             .message = EffectWorkingSet::format_capacity_error(
                                 demand, limit, candidate_effects.allocations(), scratch_allocation,
                                 scratch_bytes, untracked_output_bytes)}});
    }
    auto allocated = m_render_host->layout_surface_scratch(slot, extent);
    if (!allocated)
        return recover({allocated.error()});
    m_effect_memory.set_device_limit(m_render_host->effect_memory_limit());
    if (auto charged = m_effect_memory.charge(scratch_allocation); !charged)
        return recover({charged.error()});
    if (std::ranges::find(m_frame_effects, scratch_allocation) == m_frame_effects.end())
        m_frame_effects.push_back(scratch_allocation);
    const auto scratch = allocated.value();
    // The host owns scratch for this slot. Retain the exact published/candidate
    // generation through bgfx::frame(), even if admission subsequently rolls back.
    const auto index = m_layout_surface_submissions.size();
    m_layout_surface_submissions.push_back({slot,
                                            pass.target,
                                            {{.code = "stage.layout_producer_failed",
                                              .message = "LayoutSurface submission pending"}}});
    auto rendered = render(extent, scratch.framebuffer);
    if (!rendered) {
        m_layout_surface_submissions[index].errors = std::move(rendered).error();
        return recover(m_layout_surface_submissions[index].errors);
    }

    const auto view = layout_surface_last_view(slot);
    const auto texture = bgfx::TextureHandle{scratch.texture};
    const auto framebuffer = bgfx::FrameBufferHandle{m_render_host->framebuffer_index(target)};
    QuadCommand copy;
    copy.rect = {0, 0, 1, 1};
    copy.uv = RenderHost::surface_uv();
    copy.texture = Texture{texture.idx};
    copy.color = {1, 1, 1, 1};
    if (!bgfx::isValid(texture) || !bgfx::isValid(framebuffer) ||
        !m_geometry.bind_resident_promotion(copy)) {
        m_layout_surface_submissions[index].errors = {
            {.code = "stage.layout_surface_promotion_failed",
             .message = "LayoutSurface copy submission unavailable"}};
        return recover(m_layout_surface_submissions[index].errors);
    }
    // The panel's dedicated final view follows every private RmlUi pass. A replace
    // copy preserves premultiplied alpha and never clears the committed target early.
    const float ortho[16]{2, 0, 0, 0, 0, -2, 0, 0, 0, 0, 1, 0, -1, 1, 0, 1};
    bgfx::setViewFrameBuffer(view, framebuffer);
    bgfx::setViewRect(view, 0, 0, extent.width, extent.height);
    bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
    bgfx::setViewClear(view, BGFX_CLEAR_NONE);
    bgfx::setViewTransform(view, nullptr, ortho);
    m_geometry.submit_promotion(view, texture.idx);
    m_layout_surface_submissions[index].errors.clear();
    if (!initialized)
        m_initialized_layout_surfaces.push_back(target);
    return Result::success();
}

namespace {
// Top-left orthographic projection of a logical rectangle.
void set_stage_viewport(bgfx::ViewId view, Rect viewport)
{
    float ortho[16]{};
    ortho[0] = 2 / viewport.width;
    ortho[5] = -2 / viewport.height;
    ortho[10] = 1;
    ortho[12] = -1 - 2 * viewport.x / viewport.width;
    ortho[13] = 1 + 2 * viewport.y / viewport.height;
    ortho[15] = 1;
    bgfx::setViewTransform(view, nullptr, ortho);
}
} // namespace

const core::StageBloom* StageSurfaceExecutor::active_bloom(const StageSurfacePass& pass,
                                                           bool effective_hdr) noexcept
{
    return effective_hdr && pass.effect && pass.effect->bloom ? &*pass.effect->bloom : nullptr;
}

core::DiagnosticResult<std::uint16_t>
StageSurfaceExecutor::bloom_stage_surface(const core::StageBloom& bloom, std::uint16_t scratch_slot,
                                          std::uint16_t first_view, std::uint16_t scene,
                                          RenderSurfaceExtent extent)
{
    using Result = core::DiagnosticResult<std::uint16_t>;
    using Step = GeometrySubmission::BloomStep;
    std::array<RenderSurfaceResource, stage_bloom_levels> levels{};
    for (std::uint16_t level = 0; level < stage_bloom_levels; ++level) {
        auto target = m_render_host->stage_surface_intermediate(
            scratch_slot, static_cast<std::uint16_t>(stage_bloom_first_intermediate + level),
            stage_bloom_level_extent(extent, level), RenderSurfaceFormat::Rgba16f);
        if (!target)
            return Result::failure(target.error());
        levels[level] = target.value();
    }
    auto view = first_view;
    const auto draw = [&](std::uint16_t source, RenderSurfaceExtent source_extent,
                          std::uint16_t target, Step step) {
        const auto area = stage_bloom_level_extent(extent, target);
        bgfx::setViewFrameBuffer(view, bgfx::FrameBufferHandle{levels[target].framebuffer});
        bgfx::setViewRect(view, 0, 0, area.width, area.height);
        bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
        // An upsample adds to the reduction already stored in its target.
        bgfx::setViewClear(view, step == Step::Up ? BGFX_CLEAR_NONE : BGFX_CLEAR_COLOR, 0);
        set_stage_viewport(view, {0, 0, 1, 1});
        touch_spatial_view(view);
        return m_geometry.submit_bloom_step(view++, source, source_extent, step, bloom);
    };
    bool submitted = draw(scene, extent, 0, Step::Extract);
    for (std::uint16_t level = 1; submitted && level < stage_bloom_levels; ++level)
        submitted = draw(levels[level - 1].texture,
                         stage_bloom_level_extent(extent, static_cast<std::uint16_t>(level - 1)),
                         level, Step::Down);
    for (std::uint16_t level = stage_bloom_levels - 1; submitted && level > 0; --level)
        submitted = draw(levels[level].texture, stage_bloom_level_extent(extent, level),
                         static_cast<std::uint16_t>(level - 1), Step::Up);
    if (!submitted)
        return Result::failure({"stage.bloom_submission_failed", "Stage bloom submission failed"});
    return Result::success(levels[0].texture);
}

void StageSurfaceExecutor::submit_resolve(std::uint16_t view, std::uint16_t scene,
                                          std::uint16_t bloom_texture, RenderSurfaceExtent extent,
                                          const StageSurfaceEffect& effect,
                                          const PreparedQuadGeometry& geometry)
{
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    if (effect.inspection == StageOutputInspection::HdrIntensity) {
        m_geometry.submit_hdr_intensity(view, scene, geometry);
        return;
    }
#endif
    if (effect.bloom && bloom_texture != UINT16_MAX)
        m_geometry.submit_bloom_resolve(view, scene, extent, bloom_texture, effect.tone_mapping,
                                        *effect.bloom, effect.inspection, geometry);
    else
        m_geometry.submit_hdr_resolve(view, scene, effect.tone_mapping, &geometry);
}

core::DiagnosticResult<StageSurfaceExecutor::FilteredImage>
StageSurfaceExecutor::filter_stage_surface(const StageSurfaceEffect& effect,
                                           std::uint16_t scratch_slot, std::uint16_t first_view,
                                           std::uint16_t scratch, std::uint16_t bloom_texture,
                                           RenderSurfaceExtent extent,
                                           const EffectivePipeline& pipeline)
{
    using Result = core::DiagnosticResult<FilteredImage>;
    const bool effective_hdr = pipeline.effective == core::ColorPipeline::Hdr;
    if (!effect.postprocess.empty()) {
        const auto count = effect.postprocess.size();
        const bool hdr_resolve_step = effective_hdr;
        const auto expected_views = effect.filter_count(effect.requested_pipeline);
        const auto expected_intermediates = effect.intermediate_count(effect.requested_pipeline);
        const auto target_count = effect.intermediate_count(pipeline.effective);
        if (count > core::max_stage_output_postprocess_passes || effect.blur ||
            effect.filter_views != expected_views ||
            effect.intermediates.size() != expected_intermediates)
            return Result::failure(
                {"stage.postprocess_reservation", "Invalid Stage postprocess reservation"});
        std::array<RenderSurfaceResource, 2> targets{};
        for (std::uint16_t index = 0; index < effect.intermediates.size(); ++index) {
            if (effect.intermediates[index] != extent ||
                effect.intermediate_format(index) != RenderSurfaceFormat::Rgba8)
                return Result::failure(
                    {"stage.postprocess_reservation", "Expected full-size RGBA8 intermediates"});
            if (index >= target_count)
                continue;
            auto target = m_render_host->stage_surface_intermediate(scratch_slot, index, extent);
            if (!target)
                return Result::failure(target.error());
            targets[index] = target.value();
        }
        auto source = scratch;
        auto view = first_view;
        std::size_t target_offset = 0;
        if (hdr_resolve_step) {
            QuadCommand resolve_quad;
            resolve_quad.rect = {0, 0, 1, 1};
            resolve_quad.uv = RenderHost::surface_uv();
            PreparedQuadGeometry resolve_geometry;
            if (!m_geometry.prepare_promotion(resolve_quad, resolve_geometry))
                return Result::failure(
                    {"stage.surface_promotion_failed", "HDR resolve buffers unavailable"});
            const float ortho[16]{2, 0, 0, 0, 0, -2, 0, 0, 0, 0, 1, 0, -1, 1, 0, 1};
            bgfx::setViewFrameBuffer(view, bgfx::FrameBufferHandle{targets[0].framebuffer});
            bgfx::setViewRect(view, 0, 0, extent.width, extent.height);
            bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
            bgfx::setViewClear(view, BGFX_CLEAR_NONE);
            bgfx::setViewTransform(view, nullptr, ortho);
            submit_resolve(view, source, bloom_texture, extent, effect, resolve_geometry);
            source = targets[0].texture;
            target_offset = 1;
            ++view;
        }
        const Rect viewport{0, 0, static_cast<float>(extent.width),
                            static_cast<float>(extent.height)};
        for (std::size_t index = 0; index < count; ++index, ++view) {
            const auto& target = targets[(index + target_offset) % target_count];
            if (source == target.texture)
                return Result::failure(
                    {"stage.surface_aliasing", "Stage postprocess cannot sample its target"});
            auto command = effect.postprocess[index];
            command.rect = viewport;
            command.uv = RenderHost::surface_uv();
            bgfx::setViewFrameBuffer(view, bgfx::FrameBufferHandle{target.framebuffer});
            bgfx::setViewRect(view, 0, 0, extent.width, extent.height);
            bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
            bgfx::setViewClear(view, BGFX_CLEAR_COLOR, 0);
            set_stage_viewport(view, viewport);
            if (!m_geometry.submit_stage_postprocess_quad(command, view,
                                                          bgfx::TextureHandle{source}))
                return Result::failure({"stage.postprocess_submission_failed",
                                        "Stage output pass " + std::to_string(index + 1) +
                                            " could not bind Material '" +
                                            command.material.string() + "'"});
            source = target.texture;
        }
        return Result::success({source, {0, 0, 1, 1}});
    }
    if (!effect.blur)
        return Result::success({scratch, {0, 0, 1, 1}});
    const auto& blur = *effect.blur;
    const auto reduced = reduced_blur_extent(extent, blur.scale);
    const bool shaded = blur.shade.has_value();
    const auto fits = [](RenderSurfaceExtent target, RenderSurfaceExtent used) {
        return target.width >= used.width && target.height >= used.height;
    };
    if (effect.filter_views != (shaded ? 3 : 2) || effect.intermediates.size() != 2 ||
        !fits(effect.intermediates[0], shaded ? extent : reduced) ||
        !fits(effect.intermediates[1], reduced))
        return Result::failure({"stage.blur_reservation", "Stage blur exceeds its reservation"});
    std::array<RenderSurfaceResource, 2> targets;
    for (std::uint16_t index = 0; index < 2; ++index) {
        auto target = m_render_host->stage_surface_intermediate(
            scratch_slot, index, effect.intermediates[index],
            pipeline.storage(effect.intermediate_format(index)));
        if (!target)
            return Result::failure(target.error());
        targets[index] = target.value();
    }
    auto view = first_view;
    const auto begin = [&](std::size_t target, RenderSurfaceExtent area, Rect viewport) {
        bgfx::setViewFrameBuffer(view, bgfx::FrameBufferHandle{targets[target].framebuffer});
        bgfx::setViewRect(view, 0, 0, area.width, area.height);
        bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
        bgfx::setViewClear(view, BGFX_CLEAR_COLOR, 0x00000000);
        set_stage_viewport(view, viewport);
        touch_spatial_view(view);
    };
    // `size` is the whole texture and `filled` its used top-left part.
    const auto filter = [&](std::uint16_t texture, RenderSurfaceExtent size,
                            RenderSurfaceExtent filled, std::uint16_t scale, bool horizontal) {
        const float width = size.width, height = size.height;
        const Rect sampled{0, 0, reduced.width * scale / width, reduced.height * scale / height};
        const auto limits =
            RenderHost::surface_uv({0.5f / width, 0.5f / height, (filled.width - 1) / width,
                                    (filled.height - 1) / height});
        const float radius = horizontal ? blur.radius.x : blur.radius.y / blur.scale;
        // Beyond 256 texels the taps spread out instead of growing in number.
        const float spacing = std::max(1.0f, radius / 256);
        // Reduced texels are centered between source texels, so their taps start half a texel out.
        const bool centered = scale == 1;
        const float across = scale == 4 ? 1.0f : 0.0f;
        const std::array<float, 12> values{horizontal ? 1 / width : 0,
                                           horizontal ? 0 : 1 / height,
                                           horizontal ? 0 : across / width,
                                           horizontal ? across / height : 0,
                                           radius,
                                           spacing,
                                           centered ? 1.0f : 0.5f,
                                           centered ? 1.0f : 0.0f,
                                           std::min(limits.x, limits.x + limits.width),
                                           std::min(limits.y, limits.y + limits.height),
                                           std::max(limits.x, limits.x + limits.width),
                                           std::max(limits.y, limits.y + limits.height)};
        return m_geometry.submit_stage_blur(view, texture, RenderHost::surface_uv(sampled), values);
    };
    const auto failed = [] {
        return Result::failure({"stage.blur_submission_failed", "Stage blur submission failed"});
    };
    auto source = scratch;
    auto source_extent = extent;
    std::size_t horizontal = 0;
    if (shaded) {
        begin(0, extent, blur.viewport);
        auto shade = *blur.shade;
        shade.texture = Texture{scratch};
        shade.linear_texture = effective_hdr;
        QuadBatch shading;
        shading.draw(std::move(shade));
        if (!m_geometry.submit_batch(
                shading, view, 1, RasterScissor{0, 0, extent.width, extent.height}, true,
                std::nullopt,
                effective_hdr ? MaterialOutputPipeline::LinearHdr : MaterialOutputPipeline::Sdr))
            return failed();
        source = targets[0].texture;
        source_extent = effect.intermediates[0];
        horizontal = 1;
        ++view;
    }
    const std::size_t vertical = 1 - horizontal;
    begin(horizontal, reduced, {0, 0, 1, 1});
    if (!filter(source, source_extent, extent, blur.scale, true))
        return failed();
    ++view;
    begin(vertical, reduced, {0, 0, 1, 1});
    if (!filter(targets[horizontal].texture, effect.intermediates[horizontal], reduced, 1, false))
        return failed();
    const auto size = effect.intermediates[vertical];
    const float scale = blur.scale;
    return Result::success(
        {targets[vertical].texture,
         {0, 0, extent.width / (scale * size.width), extent.height / (scale * size.height)}});
}

core::Result<void, core::Diagnostics> StageSurfaceExecutor::draw_stage_surface_passes(
    std::span<const StageSurfacePass> requested,
    const std::function<core::Result<void, core::Diagnostics>(
        const LayoutSurfaceBatch&, RenderSurfaceExtent, std::uint16_t)>& render_layout,
    bool preflight)
{
    using Result = core::Result<void, core::Diagnostics>;
    auto passes = requested;
    m_retained_stage_sample = false;
    if (passes.empty())
        return Result::success();
    if (!render_layout && std::ranges::any_of(passes, [](const auto& pass) {
            return std::holds_alternative<LayoutSurfaceBatch>(pass.content);
        }))
        return Result::failure({{.code = "stage.layout_producer_unavailable",
                                 .message = "LayoutSurface requires a document renderer"}});
    if (std::ranges::any_of(passes,
                            [](const auto& pass) {
                                return std::holds_alternative<WorldMeshBatch>(pass.content);
                            }) &&
        !m_geometry.world_mesh_ready())
        return Result::failure({{.code = "stage.world_shader_unavailable",
                                 .message = "Built-in World Stage shaders are unavailable"}});
    const auto scope = preflight ? PlanScope::Preflight : PlanScope::Live;
    // On live failure keep the last complete images. Nothing has written them yet, so
    // ordinary consumers can still sample them.
    const auto retain_or_fail = [&](core::Diagnostics errors) {
        bgfx::discard();
        if (preflight || !std::ranges::all_of(passes, [&](const auto& pass) {
                return std::holds_alternative<LayoutSurfaceBatch>(pass.content) ||
                       is_shadow(pass) ||
                       (pass.target && surface_initialized(pass.target->surface));
            }))
            return Result::failure(std::move(errors));
        std::vector<RenderPassDeclaration> retained;
        for (const auto& pass : passes) {
            if (is_shadow(pass) || !pass.target)
                continue;
            RenderPassDeclaration declaration{
                pass.target->surface, {}, stage_retained_sample_view, stage_retained_sample_view};
            if (!m_render_host->pass_declared(declaration))
                retained.push_back(std::move(declaration));
        }
        if (!m_render_host->declare_passes(retained))
            return Result::failure(std::move(errors));
        m_retained_stage_sample = true;
        for (const auto& error : errors)
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "[stage] %s: %s", error.code.c_str(),
                        error.message.c_str());
        return Result::success();
    };
    if (!preflight)
        m_color_pipeline_diagnostics.clear();
    if (auto hdr_ok = validate_hdr_materials(passes); !hdr_ok)
        return retain_or_fail(std::move(hdr_ok).error());
    // Refuse a malformed grid before any surface, view or transient changes.
    if (std::ranges::any_of(passes, [](const auto& pass) {
            if (const auto* world = std::get_if<WorldMeshBatch>(&pass.content))
                return !std::ranges::all_of(world->commands, [](const auto& command) {
                    return world_mesh_demand(command).has_value();
                });
            const auto* material = std::get_if<LayoutSurfaceMaterialBatch>(&pass.content);
            const auto* batch = material ? &material->batch : std::get_if<QuadBatch>(&pass.content);
            return batch && !std::ranges::all_of(batch->commands(), [](const auto& command) {
                       return !command.grid || grid_demand(*command.grid);
                   });
        }))
        return retain_or_fail({{.code = "stage.grid_mesh_invalid",
                                .message = "Stage grid subdivisions are out of range"}});
    auto planned = plan_surfaces(passes, scope);
    if (!planned)
        return retain_or_fail(std::move(planned).error());
    std::vector<StageSurfacePass> expanded;
    if (std::ranges::any_of(passes, [](const auto& pass) {
            const auto* world = std::get_if<WorldMeshBatch>(&pass.content);
            return world && std::ranges::any_of(world->commands, [](const auto& command) {
                       return command.model && (command.model->skin || command.model->morph_source);
                   });
        })) {
        expanded.assign(passes.begin(), passes.end());
        auto deformed = m_render_host->prepare_model_deformation(expanded);
        if (!deformed)
            return retain_or_fail(std::move(deformed).error());
        passes = expanded;
    }
    if (std::ranges::any_of(passes, [](const auto& pass) {
            const auto* world = std::get_if<WorldMeshBatch>(&pass.content);
            return world && std::ranges::any_of(world->lighting.direct, [](const auto& entry) {
                       return entry.light.cast_shadows;
                   });
        })) {
        if (expanded.empty())
            expanded.assign(passes.begin(), passes.end());
        auto shadows = append_shadow_passes(expanded, preflight);
        if (!shadows) {
            return retain_or_fail(std::move(shadows).error());
        }
        passes = expanded;
        planned = plan_surfaces(passes, scope);
        if (!planned)
            return retain_or_fail(std::move(planned).error());
    }
    auto& plan = planned.value();
    const auto& declarations = plan.declarations;
    // Reject oversized candidates before consuming the transient arena. In
    // particular, keep enough headroom for the already published presentation's
    // fullscreen/output composites if this candidate is rejected. Use the
    // larger vertex stride and a conservative per-command alignment allowance.
    std::uint64_t vertices = 64 + 5 * RenderSurfacePool::capacity,
                  indices = 96 + 6 * RenderSurfacePool::capacity;
    const auto account_text = [&](const StageTextPaint& paint) {
        if (paint.layout) {
            // Include full-reveal icon geometry, with the same conservative
            // allowance for the larger text vertex stride and alignment.
            const auto quads = paint.layout->full_reveal_quad_budget();
            vertices += 16 * quads;
            indices += 6 * quads;
        }
    };
    for (std::size_t index = 0; index < passes.size(); ++index) {
        const auto& pass = passes[index];
        if (const auto* shadow = std::get_if<ShadowDepthBatch>(&pass.content)) {
            for (const auto& command : shadow->commands) {
                if (command.model || command.particles)
                    continue;
                const auto demand = world_mesh_demand(command).value_or(GeometryDemand{});
                vertices += demand.vertices + 1;
                indices += demand.indices;
            }
            continue;
        }
        if (!plan.fresh[index])
            continue;
        // One fullscreen quad for the promotion and for every filter step.
        const std::uint64_t copies = plan.fresh[index]->final_view - plan.fresh[index]->first_view;
        vertices += 5 * copies;
        indices += 6 * copies;
        if (const auto* mesh = std::get_if<WorldMeshBatch>(&pass.content)) {
            for (const auto& command : mesh->commands) {
                if (command.text) {
                    account_text(*command.text);
                    continue;
                }
                if (command.model)
                    continue;
                const auto demand = world_mesh_demand(command).value_or(GeometryDemand{});
                const std::uint64_t count =
                    world_material_pipeline(m_shader_materials, command).outline ||
                            (command.surface_source && !command.transparent)
                        ? 2
                        : 1;
                vertices += count * (demand.vertices + 1);
                indices += count * demand.indices;
            }
        } else {
            const auto* material = std::get_if<LayoutSurfaceMaterialBatch>(&pass.content);
            const auto& batch = material ? material->batch : std::get<QuadBatch>(pass.content);
            for (const auto& command : batch.commands()) {
                if (command.text) {
                    account_text(*command.text);
                } else if (command.particles) {
                    continue; // Static geometry.
                } else if (command.grid) {
                    const auto demand = grid_demand(*command.grid).value_or(GeometryDemand{});
                    vertices +=
                        GeometrySubmission::canvas_grid_admission_vertices(demand.vertices) + 1;
                    indices += demand.indices;
                } else {
                    vertices += 5;
                    indices += 6;
                }
            }
        }
    }
    if (!world_transient_capacity(vertices, indices))
        return retain_or_fail({{.code = "stage.transient_capacity",
                                .message = "Stage transient geometry budget exhausted"}});
    struct Promotion {
        std::size_t submission;
        std::uint16_t view;
        std::uint16_t texture;
        std::uint16_t framebuffer;
        RenderSurfaceExtent extent;
        PreparedQuadGeometry geometry;
        // Set when the promotion itself resolves linear HDR.
        const StageSurfaceEffect* resolve = nullptr;
        std::uint16_t bloom_texture = UINT16_MAX;
    };
    std::vector<Promotion> promotions;
    std::vector<std::optional<std::size_t>> submissions(passes.size());
    std::vector<RenderPassDeclaration> new_declarations;
    for (const auto& declaration : declarations)
        if (!m_render_host->pass_declared(declaration))
            new_declarations.push_back(declaration);
    // Register the complete graph before submission. Scratch writes do not
    // change the leased output; only the final promotion view may write it.
    const auto admitted = m_render_host->declare_passes(new_declarations);
    if (!admitted)
        return retain_or_fail({admitted.error()});
    // From here the reservations belong to this GPU frame, even if a submission fails.
    m_stage_producers = plan.producers;
    m_shadow_producer_count = plan.shadow_producers;
    m_effect_memory = std::move(plan.effects);
    m_frame_effects.insert(m_frame_effects.end(), plan.frame_effects.begin(),
                           plan.frame_effects.end());
    m_retained_stage_sample = plan.retained_sample;
    for (std::size_t index = 0; index < passes.size(); ++index) {
        if (is_shadow(passes[index]))
            m_shadow_submissions.push_back(passes[index].target);
        if (!plan.fresh[index])
            continue;
        submissions[index] = m_stage_surface_submissions.size();
        m_stage_surface_submissions.push_back({passes[index].target, *plan.fresh[index]});
    }
    for (std::size_t index = 0; index < passes.size(); ++index) {
        const auto& pass = passes[index];
        const auto view = declarations[index].first_view;
        const auto& extent = pass.target->extent;
        if (is_shadow(pass))
            continue;
        if (const auto* layout = std::get_if<LayoutSurfaceBatch>(&pass.content)) {
            auto rendered = render_layout(*layout, extent,
                                          m_render_host->framebuffer_index(pass.target->surface));
            if (!rendered)
                return retain_or_fail(std::move(rendered).error());
            continue;
        }
        if (!submissions[index])
            continue;
        const auto pipeline = resolve_effective_pipeline(pass, !preflight);
        const bool effective_hdr = pipeline.effective == core::ColorPipeline::Hdr;
        if (!preflight && !(pass.effect && pass.effect->keep_linear)) {
            m_color_pipeline_diagnostics.push_back(
                {.requested = pipeline.requested == core::ColorPipeline::Hdr ? "hdr" : "sdr",
                 .effective = effective_hdr ? "hdr" : "sdr",
                 .fallback_reason = pipeline.fallback_reason});
        }
        const auto scratch_format = pass.effect ? pipeline.storage(pass.effect->scratch_format)
                                                : RenderSurfaceFormat::Rgba8;
        auto scratch = m_render_host->stage_surface_scratch(
            plan.fresh[index]->scratch_slot, extent,
            std::holds_alternative<WorldMeshBatch>(pass.content), scratch_format);
        if (!scratch)
            return retain_or_fail({scratch.error()});
        FilteredImage image{scratch.value().texture, {0, 0, 1, 1}};
        const bool resolve_in_filter =
            effective_hdr && pass.effect && !pass.effect->postprocess.empty();
        const auto slot = plan.fresh[index]->scratch_slot;
        auto filter_view = static_cast<std::uint16_t>(view + 1);
        std::uint16_t bloom_texture = UINT16_MAX;
        if (const auto* bloom = active_bloom(pass, effective_hdr)) {
            auto bloomed = bloom_stage_surface(*bloom, slot, filter_view, image.texture, extent);
            if (!bloomed)
                return retain_or_fail({bloomed.error()});
            bloom_texture = bloomed.value();
            filter_view = static_cast<std::uint16_t>(filter_view + stage_bloom_views);
        }
        if (pass.effect) {
            auto filtered = filter_stage_surface(*pass.effect, slot, filter_view, image.texture,
                                                 bloom_texture, extent, pipeline);
            if (!filtered)
                return retain_or_fail({filtered.error()});
            image = filtered.value();
        }
        Promotion promotion{*submissions[index],
                            plan.fresh[index]->final_view,
                            image.texture,
                            m_render_host->framebuffer_index(pass.target->surface),
                            extent,
                            {},
                            effective_hdr && !resolve_in_filter && pass.effect &&
                                    !pass.effect->keep_linear
                                ? &*pass.effect
                                : nullptr,
                            bloom_texture};
        QuadCommand copy;
        copy.rect = {0, 0, 1, 1};
        copy.uv = RenderHost::surface_uv(image.uv);
        if (!m_geometry.prepare_promotion(copy, promotion.geometry))
            return retain_or_fail({{.code = "stage.surface_promotion_failed",
                                    .message = "Stage promotion buffers unavailable"}});
        promotions.push_back(promotion);
        bgfx::setViewFrameBuffer(view, bgfx::FrameBufferHandle{scratch.value().framebuffer});
        bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
        bgfx::setViewRect(view, 0, 0, extent.width, extent.height);
        const auto output =
            effective_hdr ? MaterialOutputPipeline::LinearHdr : MaterialOutputPipeline::Sdr;
        if (const auto* world = std::get_if<WorldMeshBatch>(&pass.content)) {
            bgfx::setViewClear(view, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x00000000, 1.0f);
            m_render_host->pass(view).set_camera(world->camera);
            touch_spatial_view(view);
            struct OrderedDraw {
                const WorldMeshCommand* command;
                WorldMaterialPipeline pipeline;
                float depth;
            };
            std::vector<OrderedDraw> ordered;
            ordered.reserve(world->commands.size());
            const auto depth = [&](const WorldMeshCommand& command) {
                const auto center = std::visit(
                    [](const auto& shape) -> Vec3 {
                        using T = std::decay_t<decltype(shape)>;
                        if constexpr (std::is_same_v<T, Rect>)
                            return {shape.x + shape.width / 2, shape.y + shape.height / 2, 0};
                        else
                            return {(shape.minimum.x + shape.maximum.x) / 2,
                                    (shape.minimum.y + shape.maximum.y) / 2,
                                    (shape.minimum.z + shape.maximum.z) / 2};
                    },
                    command.shape);
                return -core::transform_point(world->camera.view,
                                              core::transform_point(command.world, center))
                            .z;
            };
            for (const auto& command : world->commands) {
                const auto pipeline = world_material_pipeline(m_shader_materials, command);
                ordered.push_back(
                    {&command, pipeline,
                     command.transparent || pipeline.tier() >= 2 ? depth(command) : 0});
            }
            if (std::ranges::any_of(ordered, [](const auto& draw) { return draw.pipeline.mtoon; }))
                std::stable_sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) {
                    return a.pipeline.precedes(b.pipeline, a.depth, b.depth);
                });
            else if (std::ranges::any_of(ordered, [](const auto& draw) {
                         return draw.command->material_binding && draw.command->transparent;
                     }))
                std::stable_sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) {
                    if (a.command->transparent != b.command->transparent)
                        return !a.command->transparent;
                    return a.command->transparent && a.depth > b.depth;
                });
            // Fading hulls blend over the completed opaque and masked surfaces.
            const auto transparent = std::ranges::find_if(
                ordered, [](const auto& draw) { return draw.pipeline.tier() >= 2; });
            const auto failed = [&] {
                return retain_or_fail({{.code = "stage.world_submission_failed",
                                        .message = "World mesh submission failed"}});
            };
            for (auto it = ordered.begin(); it != transparent; ++it)
                if (!m_geometry.submit_world_mesh(view, *it->command, *world, false, output))
                    return failed();
            for (auto it = ordered.begin(); it != ordered.end(); ++it) {
                if (it >= transparent &&
                    !m_geometry.submit_world_mesh(view, *it->command, *world, false, output))
                    return failed();
                if (it->pipeline.outline &&
                    !m_geometry.submit_world_mesh(view, *it->command, *world, true, output))
                    return failed();
            }
            continue;
        }
        bgfx::setViewClear(view, BGFX_CLEAR_COLOR, 0x00000000);
        set_stage_viewport(view, pass.viewport);
        touch_spatial_view(view);
        const RasterScissor clip{0, 0, extent.width, extent.height};
        if (const auto* material = std::get_if<LayoutSurfaceMaterialBatch>(&pass.content)) {
            for (auto command : material->batch.commands()) {
                const auto sampled =
                    command.surface_source
                        ? m_render_host->sampler_texture(*command.surface_source, view)
                        : core::DiagnosticResult<bgfx::TextureHandle>::failure(
                              {"stage.layout_surface_material_invalid", "Missing panel surface"});
                if (!sampled)
                    return retain_or_fail({sampled.error()});
                command.texture = Texture{sampled.value().idx};
                command.uv = RenderHost::surface_uv(command.uv);
                if (!m_geometry.submit_material_quad(command, view, clip))
                    return retain_or_fail(
                        {{.code = "stage.layout_surface_material_failed",
                          .message = "LayoutSurface Material submission failed"}});
            }
            continue;
        }
        const bool complete =
            m_geometry.submit_batch(std::get<QuadBatch>(pass.content), view, 1, clip, true,
                                    StageTextRasterTarget{pass.viewport, extent}, output);
        if (!complete)
            return retain_or_fail({{.code = "stage.canvas_submission_failed",
                                    .message = "Canvas surface quad submission failed"}});
    }
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    if (!preflight)
        for (std::size_t index = 0; index < passes.size(); ++index)
            if (const auto* world = std::get_if<WorldMeshBatch>(&passes[index].content);
                world && submissions[index] && !world->shadow_maps.empty())
                m_frame_shadow_maps.emplace_back(passes[index].target->surface, world->shadow_maps);
#endif
    // Queue shadow writes only after all camera scratch submissions succeed.
    // Earlier view IDs execute before the camera draws.
    for (std::size_t index = 0; index < passes.size(); ++index) {
        const auto& pass = passes[index];
        const auto* shadow = std::get_if<ShadowDepthBatch>(&pass.content);
        if (!shadow)
            continue;
        const auto view = declarations[index].first_view;
        const auto& extent = pass.target->extent;
        auto context = m_render_host->pass(view);
        auto target = context.set_target(pass.target->surface);
        if (!target)
            return retain_or_fail({target.error()});
        bgfx::setViewRect(view, 0, 0, extent.width, extent.height);
        bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
        bgfx::setViewClear(view, BGFX_CLEAR_DEPTH, 0, 1.f);
        context.set_camera(shadow->camera);
        touch_spatial_view(view);
        for (const auto& command : shadow->commands)
            if (!m_geometry.submit_shadow_caster(view, command, shadow->camera))
                return retain_or_fail({{.code = "stage.shadow_submission_failed",
                                        .message = "Shadow caster submission failed"}});
    }
    // No public surface is touched until every fallible critical submission
    // has completed. Ordered intervals make dependency sampling ordered
    // even though the promotions are queued after all scratch draws.
    const float ortho[16]{2, 0, 0, 0, 0, -2, 0, 0, 0, 0, 1, 0, -1, 1, 0, 1};
    for (const auto& promotion : promotions) {
        const auto view = promotion.view;
        bgfx::setViewFrameBuffer(view, bgfx::FrameBufferHandle{promotion.framebuffer});
        bgfx::setViewRect(view, 0, 0, promotion.extent.width, promotion.extent.height);
        bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
        bgfx::setViewClear(view, BGFX_CLEAR_NONE);
        bgfx::setViewTransform(view, nullptr, ortho);
        if (promotion.resolve)
            submit_resolve(view, promotion.texture, promotion.bloom_texture, promotion.extent,
                           *promotion.resolve, promotion.geometry);
        else
            m_geometry.submit_promotion(view, promotion.texture, &promotion.geometry);
        auto& submission = m_stage_surface_submissions[promotion.submission];
        submission.success = true;
        if (!surface_initialized(submission.target->surface))
            m_initialized_stage_surfaces.push_back(submission.target->surface);
    }
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    if (!preflight && !m_retained_stage_sample) {
        submit_editor_masks(passes, submissions);
        submit_editor_gizmo_surfaces(passes, submissions);
    }
#endif
    return Result::success();
}

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
void submit_editor_gizmo_meshes(RenderHost& render_host, bgfx::ViewId view,
                                bgfx::ProgramHandle program, const bgfx::VertexLayout& layout,
                                const EditorGizmoDraw& draw, bool foremost, const core::Mat4& model,
                                std::span<const std::array<std::uint16_t, 4>> scissors)
{
    struct MeshBuffers {
        bgfx::TransientVertexBuffer vertices;
        bgfx::TransientIndexBuffer indices;
    };
    std::vector<MeshBuffers> buffers;
    bool translucent = false;
    for (const auto& mesh : draw.meshes) {
        if (mesh.foremost != foremost || mesh.vertices.empty() || mesh.indices.empty())
            continue;
        bgfx::TransientVertexBuffer vertices;
        bgfx::TransientIndexBuffer indices;
        if (!RenderPassContext::allocate_transient(
                layout, static_cast<std::uint32_t>(mesh.vertices.size()),
                static_cast<std::uint32_t>(mesh.indices.size()), vertices, indices))
            continue;
        for (std::size_t j = 0; j < mesh.vertices.size(); ++j) {
            auto vertex = mesh.vertices[j];
            vertex.normal = core::transform_vector(draw.camera.view, vertex.normal);
            std::memcpy(vertices.data + j * sizeof(EditorGizmoVertex), &vertex, sizeof(vertex));
        }
        std::memcpy(indices.data, mesh.indices.data(), mesh.indices.size() * sizeof(std::uint16_t));
        buffers.push_back({vertices, indices});
        translucent = translucent || std::ranges::any_of(mesh.vertices, [](const auto& vertex) {
                          return vertex.color.a < 1.f;
                      });
    }
    if (buffers.empty())
        return;
    // Resolve the nearest gizmo surface before blending so overlapping
    // translucent triangles contribute alpha once without extra targets.
    const auto submit = [&](const MeshBuffers& mesh, std::uint64_t state) {
        if (scissors.empty()) {
            bgfx::setTransform(model.data());
            bgfx::setScissor(UINT16_MAX);
            bgfx::setState(state);
            render_host.record_view(view);
            render_host.pass(view).submit_transient(program, mesh.vertices, mesh.indices);
            return;
        }
        for (const auto& rect : scissors) {
            bgfx::setTransform(model.data());
            bgfx::setScissor(rect[0], rect[1], rect[2], rect[3]);
            bgfx::setState(state);
            render_host.record_view(view);
            render_host.pass(view).submit_transient(program, mesh.vertices, mesh.indices);
        }
    };
    if (translucent)
        for (const auto& mesh : buffers)
            submit(mesh, BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LEQUAL);
    for (const auto& mesh : buffers)
        submit(mesh, BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                         (translucent ? BGFX_STATE_DEPTH_TEST_EQUAL
                                      : BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LEQUAL) |
                         BGFX_STATE_BLEND_FUNC_SEPARATE(
                             BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA,
                             BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));
}

StageOutputCost StageSurfaceExecutor::stage_output_cost(const StageSurfacePass& pass,
                                                        const HdrCapabilityDiagnostics& capability,
                                                        bool depth)
{
    const auto pipeline = effective_pipeline_for(pass, capability);
    const auto name = [](core::ColorPipeline value) {
        return value == core::ColorPipeline::Hdr ? "hdr" : "sdr";
    };
    StageOutputCost result;
    result.pipeline = {name(pipeline.requested), name(pipeline.effective),
                       pipeline.fallback_reason};
    if (!pass.target)
        return result;
    const bool hdr = pipeline.effective == core::ColorPipeline::Hdr;
    result.passes = static_cast<std::uint16_t>(
        2 + (pass.effect ? pass.effect->filter_count(pipeline.effective) : 0) +
        (active_bloom(pass, hdr) ? stage_bloom_views : 0));
    result.bytes = EffectSurfaceAllocation{.kind = EffectSurfaceAllocation::Kind::Output,
                                           .extent = pass.target->extent,
                                           .format = pass.target->format,
                                           .depth = depth}
                       .bytes();
    for (const auto& allocation : producer_allocations(pass, pipeline, 0))
        result.bytes += allocation.bytes();
    return result;
}

core::Result<void, core::Diagnostics>
StageSurfaceExecutor::draw_stage_output_inspection(StageSurfacePass pass,
                                                   RenderSurfaceLease& target)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (!m_initialized || !pass.target || !m_render_host->live(pass.target->surface))
        return Result::failure({{.code = "stage.inspection_unavailable",
                                 .message = "The inspected output has no finished image"}});
    if (pass.effect && pass.effect->inspection == StageOutputInspection::HdrIntensity &&
        !m_geometry.ensure_hdr_intensity())
        return Result::failure({{.code = "stage.inspection_unavailable",
                                 .message = "The HDR intensity program is unavailable"}});
    const auto source = pass.target;
    const bool depth = m_render_host->has_depth(source->surface);
    if (!target || !m_render_host->live(target->surface) || target->extent != source->extent ||
        target->format != source->format || m_render_host->has_depth(target->surface) != depth) {
        target.reset();
        auto allocated = lease_stage_surface(source->extent, depth, 0, source->format);
        if (!allocated)
            return Result::failure(std::move(allocated).error());
        target = std::move(allocated).value();
    }
    // Without a previous image to retain, a failed draw reports its own errors.
    std::erase(m_initialized_stage_surfaces, target->surface);
    pass.target = target;
    // The same shadows light both images, and a second set would use up their views.
    if (auto* world = std::get_if<WorldMeshBatch>(&pass.content)) {
        const auto maps = std::ranges::find(m_frame_shadow_maps, source->surface,
                                            &decltype(m_frame_shadow_maps)::value_type::first);
        if (maps != m_frame_shadow_maps.end())
            world->shadow_maps = maps->second;
    }
    const auto retained = m_retained_stage_sample;
    auto pipelines = std::move(m_color_pipeline_diagnostics);
    auto drawn = draw_stage_surface_passes(std::span{&pass, 1}, {}, false);
    m_retained_stage_sample = retained;
    m_color_pipeline_diagnostics = std::move(pipelines);
    return drawn;
}

void StageSurfaceExecutor::set_editor_world_overlays(std::vector<EditorWorldOverlayOutput> outputs,
                                                     std::vector<EditorGizmoDraw> overlapped_gizmos,
                                                     std::uint16_t gizmo_program)
{
    m_editor_overlays = std::move(outputs);
    m_editor_overlapped_gizmos = std::move(overlapped_gizmos);
    m_editor_gizmo_program = gizmo_program;
}

void StageSurfaceExecutor::draw_editor_world_grid(RenderSurface output, Rect viewport,
                                                  std::uint16_t view, RasterScissor clip)
{
    const auto request =
        std::ranges::find(m_editor_overlays, output, &EditorWorldOverlayOutput::output);
    if (request != m_editor_overlays.end() && request->grid_camera &&
        world_transient_capacity(64 + 5 * (RenderSurfacePool::capacity + 1),
                                 96 + 6 * (RenderSurfacePool::capacity + 1)))
        m_geometry.submit_editor_grid(view, viewport, clip, *request->grid_camera);
}

void StageSurfaceExecutor::submit_editor_masks(
    std::span<const StageSurfacePass> passes,
    std::span<const std::optional<std::size_t>> submissions)
{
    if (m_editor_overlays.empty() || !m_geometry.editor_outline_ready())
        return;
    // All critical runtime submissions and promotions have reserved their
    // resources first. Masks are disposable and never replace retained pixels.
    for (std::size_t index = 0; index < passes.size(); ++index) {
        const auto& pass = passes[index];
        const auto* world = std::get_if<WorldMeshBatch>(&pass.content);
        const bool submitted =
            submissions[index].has_value() ||
            std::ranges::any_of(m_stage_surface_submissions, [&](const auto& entry) {
                return entry.target->surface == pass.target->surface && entry.success;
            });
        if (!world || !submitted)
            continue;
        const auto request = std::ranges::find(m_editor_overlays, pass.target->surface,
                                               &EditorWorldOverlayOutput::output);
        if (request == m_editor_overlays.end() ||
            (request->targets.empty() && request->bounds.empty() &&
             request->light_markers.empty() && request->inspection_grids.empty()))
            continue;
        const auto target_for = [&](const WorldMeshCommand& command) {
            return std::ranges::find_if(request->targets, [&](const auto& target) {
                return command.editor_occurrence == target.occurrence &&
                       (!target.model_node || command.editor_model_node == target.model_node) &&
                       (target.selected || target.hovered);
            });
        };
        if (request->bounds.empty() && request->light_markers.empty() &&
            request->inspection_grids.empty() &&
            std::ranges::none_of(world->commands, [&](const auto& command) {
                return target_for(command) != request->targets.end();
            }))
            continue;
        // Reserve room for ordinary Stage composites even if an editor mask
        // would otherwise exhaust the transient budget.
        std::uint64_t vertices = 64 + 5 * RenderSurfacePool::capacity;
        std::uint64_t indices = 96 + 6 * RenderSurfacePool::capacity;
        for (const auto& command : world->commands) {
            const bool outlined = target_for(command) != request->targets.end();
            const std::uint64_t draws = 1 + (outlined ? 2 : 0);
            const auto demand = world_mesh_demand(command).value_or(GeometryDemand{});
            vertices += draws * (demand.vertices + 1);
            indices += draws * demand.indices;
        }
        for (const auto& grid : request->inspection_grids) {
            vertices += world_mesh_demand(grid).value_or(GeometryDemand{}).vertices + 1;
            indices += grid_line_index_count(*grid.grid);
        }
        vertices += 4 * request->bounds.size();
        indices += 4 * request->bounds.size();
        vertices += 2 * request->light_markers.size();
        indices += 2 * request->light_markers.size();
        if (!world_transient_capacity(vertices, indices))
            continue;
        // WebGL2 cannot attach the runtime write-only depth renderbuffer to
        // the mask framebuffer. Replay the exact admitted output geometry in
        // a single sequential editor view, with alpha-tested depth first.
        auto producers = m_stage_producers;
        const auto reserved = producers.reserve(1, bgfx::getCaps()->limits.maxViews);
        if (!reserved)
            continue;
        const auto mask = m_render_host->create_editor_mask_surface(pass.target->extent);
        if (!mask)
            continue;
        m_stage_producers = producers;
        const auto view = reserved.value().first_view;
        m_editor_masks.push_back({pass.target->surface, mask.value(), pass.target->extent, false});
        RenderPassDeclaration declaration{mask.value(), {}, view, view};
        for (const auto& command : world->commands)
            for (const auto& input : sampled_surfaces(command))
                if (input &&
                    std::ranges::find(declaration.inputs, *input) == declaration.inputs.end())
                    declaration.inputs.push_back(*input);
        if (!m_render_host->declare_passes(std::span{&declaration, 1}) ||
            !m_render_host->pass(view).set_target(mask.value()))
            continue;
        bgfx::setViewRect(view, 0, 0, pass.target->extent.width, pass.target->extent.height);
        bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
        bgfx::setViewClear(view, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x00000000, 1.0f);
        m_render_host->pass(view).set_camera(world->camera);
        touch_spatial_view(view);
        bool complete = true;
        for (const auto& command : world->commands) {
            if (!m_geometry.submit_editor_outline_depth(view, command)) {
                bgfx::discard();
                complete = false;
                break;
            }
        }
        if (!complete)
            continue;
        for (const auto& command : world->commands) {
            const auto target = target_for(command);
            if (target == request->targets.end())
                continue;
            if (!m_geometry.submit_editor_outline_mask(view, command, *target, false) ||
                !m_geometry.submit_editor_outline_mask(view, command, *target, true)) {
                bgfx::discard();
                complete = false;
                break;
            }
        }
        for (const auto& grid : request->inspection_grids) {
            if (!complete || !m_geometry.submit_editor_inspection_grid(view, grid)) {
                bgfx::discard();
                complete = false;
                break;
            }
        }
        if (complete)
            complete = m_geometry.submit_editor_bounds(view, request->bounds, false) &&
                       (!request->selection_style.occluded_bounds ||
                        m_geometry.submit_editor_bounds(view, request->bounds, true)) &&
                       m_geometry.submit_editor_bounds(view, request->light_markers, false);
        m_editor_masks.back().complete = complete;
    }
}

void StageSurfaceExecutor::draw_editor_world_outline(RenderSurface output, Rect viewport,
                                                     std::uint16_t view, RasterScissor clip)
{
    if (clip.empty())
        return;
    const auto fallback = [&] {
        const auto request =
            std::ranges::find(m_editor_overlays, output, &EditorWorldOverlayOutput::output);
        if (request == m_editor_overlays.end() || request->fallback.commands().empty())
            return;
        const auto count = request->fallback.commands().size();
        if (world_transient_capacity(64 + 5 * (RenderSurfacePool::capacity + count),
                                     96 + 6 * (RenderSurfacePool::capacity + count)))
            m_geometry.submit_batch(request->fallback, view, 1, clip);
    };
    const auto mask = std::ranges::find(m_editor_masks, output, &EditorMask::output);
    if (mask == m_editor_masks.end() || !mask->complete)
        return fallback();
    const auto texture = m_render_host->sampler_texture(mask->color, view);
    if (!texture)
        return fallback();
    if (!world_transient_capacity(64 + 5 * (RenderSurfacePool::capacity + 1),
                                  96 + 6 * (RenderSurfacePool::capacity + 1)))
        return fallback();
    QuadCommand quad;
    quad.rect = viewport;
    quad.uv = RenderHost::surface_uv();
    PreparedQuadGeometry geometry;
    if (!m_geometry.prepare_promotion(quad, geometry))
        return fallback();
    const auto request =
        std::ranges::find(m_editor_overlays, output, &EditorWorldOverlayOutput::output);
    if (request == m_editor_overlays.end())
        return;
    const auto& style = request->selection_style;
    // Logical screen pixels, independent of capped World raster or HiDPI.
    const auto logical = m_presentation.viewport.host_logical_rect;
    const auto reference = m_presentation.reference.size;
    const Vec2 logical_step{reference.width / (std::max(1, logical.width) * viewport.width),
                            reference.height / (std::max(1, logical.height) * viewport.height)};
    const Vec2 texel_step{
        std::max(1.f / mask->extent.width, style.outline_width * logical_step.x),
        std::max(1.f / mask->extent.height, style.outline_width * logical_step.y)};
    const Vec2 border_step{std::max(1.f / mask->extent.width, logical_step.x),
                           std::max(1.f / mask->extent.height, logical_step.y)};
    const auto bounds = m_render_host->editor_bounds_texture(mask->color);
    if (bounds == UINT16_MAX)
        return fallback();
    m_geometry.submit_editor_outline_composite(view, texture.value().idx, bounds, texel_step,
                                               border_step, style, geometry, clip);
    m_editor_outlined_outputs.push_back(output);
}

void StageSurfaceExecutor::submit_editor_gizmo_surfaces(
    std::span<const StageSurfacePass> passes,
    std::span<const std::optional<std::size_t>> submissions)
{
    const bgfx::ProgramHandle program{m_editor_gizmo_program};
    if (m_editor_overlapped_gizmos.empty() || !bgfx::isValid(program))
        return;
    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Normal, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Float)
        .end();
    for (std::size_t index = 0; index < passes.size(); ++index) {
        const auto& pass = passes[index];
        const bool submitted =
            submissions[index].has_value() ||
            std::ranges::any_of(m_stage_surface_submissions, [&](const auto& entry) {
                return entry.target->surface == pass.target->surface && entry.success;
            });
        if (!std::holds_alternative<WorldMeshBatch>(pass.content) || !submitted)
            continue;
        const auto draw =
            std::ranges::find_if(m_editor_overlapped_gizmos, [&](const EditorGizmoDraw& candidate) {
                return candidate.overlapped_world_surface == pass.target->surface &&
                       !candidate.meshes.empty();
            });
        if (draw == m_editor_overlapped_gizmos.end())
            continue;
        auto producers = m_stage_producers;
        const auto reserved = producers.reserve(2, bgfx::getCaps()->limits.maxViews);
        if (!reserved)
            continue;
        const auto allocated = m_render_host->create_color_depth_surface(pass.target->extent);
        if (!allocated)
            continue;
        m_stage_producers = producers;
        const auto surface = allocated.value();
        const auto view_base = reserved.value().first_view;
        const auto view_foremost = reserved.value().final_view;
        RenderPassDeclaration declaration{surface, {}, view_base, view_foremost};
        if (!m_render_host->declare_passes(std::span{&declaration, 1})) {
            (void)m_render_host->release_surface(surface);
            continue;
        }
        const auto model = core::multiply(draw->camera.projection, draw->camera.view);
        bool ok = true;
        for (bool foremost : {false, true}) {
            const auto view = foremost ? view_foremost : view_base;
            if (!m_render_host->pass(view).set_target(surface)) {
                ok = false;
                break;
            }
            bgfx::setViewRect(view, 0, 0, pass.target->extent.width, pass.target->extent.height);
            bgfx::setViewClear(view,
                               foremost ? BGFX_CLEAR_DEPTH : (BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH),
                               0x00000000, 1.f, 0);
            bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
            m_render_host->pass(view).set_camera({core::identity_matrix, core::identity_matrix});
            touch_spatial_view(view);
            submit_editor_gizmo_meshes(*m_render_host, view, program, layout, *draw, foremost,
                                       model);
        }
        if (ok)
            m_editor_gizmo_surfaces.push_back({pass.target->surface, surface});
        else
            (void)m_render_host->release_surface(surface);
    }
}

bool StageSurfaceExecutor::has_editor_world_gizmo(RenderSurface output) const noexcept
{
    return std::ranges::find(m_editor_gizmo_surfaces, output, &EditorGizmoSurface::output) !=
           m_editor_gizmo_surfaces.end();
}

void StageSurfaceExecutor::draw_editor_world_gizmo(RenderSurface output, Rect viewport,
                                                   std::uint16_t view, RasterScissor clip)
{
    if (clip.empty())
        return;
    const auto found =
        std::ranges::find(m_editor_gizmo_surfaces, output, &EditorGizmoSurface::output);
    if (found == m_editor_gizmo_surfaces.end())
        return;
    QuadBatch batch;
    QuadCommand quad;
    quad.rect = viewport;
    quad.surface_source = found->surface;
    batch.draw(std::move(quad));
    m_geometry.submit_batch(batch, view, 1, clip);
}

void StageSurfaceExecutor::release_editor_masks()
{
    for (const auto& mask : m_editor_masks)
        (void)m_render_host->release_surface(mask.color);
    m_editor_masks.clear();
    for (const auto& gizmo : m_editor_gizmo_surfaces)
        (void)m_render_host->release_surface(gizmo.surface);
    m_editor_gizmo_surfaces.clear();
    m_editor_outlined_outputs.clear();
    m_editor_overlays.clear();
    m_editor_overlapped_gizmos.clear();
}
#endif

void StageSurfaceExecutor::touch_spatial_view(std::uint16_t view)
{
    m_render_host->record_view(view);
    m_render_host->pass(view).touch();
}

void StageSurfaceExecutor::end_frame()
{
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    release_editor_masks();
    m_frame_shadow_maps.clear();
#endif
    m_stage_producers = {};
    resolve_simulation_frame(true);
    // Scratch unused this frame is retired below. Outputs last as long as their lease.
    retire_simulation_charges(m_effect_memory);
    m_effect_memory.release_if([this](const auto& allocation) {
        if (allocation.is_simulation())
            return false;
        if (allocation.kind == EffectSurfaceAllocation::Kind::Output)
            return !m_render_host->live(allocation.surface);
        return std::ranges::find(m_frame_effects, allocation) == m_frame_effects.end();
    });
    m_frame_effects.clear();
    m_shadow_producer_count = 0;
    m_idle_shadow_targets = std::move(m_shadow_submissions);
    m_shadow_submissions.clear();
    m_stage_surface_submissions.clear();
    std::erase_if(m_initialized_stage_surfaces,
                  [this](RenderSurface surface) { return !m_render_host->live(surface); });
    m_layout_surface_submissions.clear();
    m_render_host->retire_idle_layout_surface_scratch();
    std::erase_if(m_initialized_layout_surfaces,
                  [this](RenderSurface surface) { return !m_render_host->live(surface); });
}

core::Diagnostics StageSurfaceExecutor::take_diagnostics()
{
    return std::exchange(m_diagnostics, {});
}

void StageSurfaceExecutor::shutdown()
{
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    release_editor_masks();
#endif
    resolve_simulation_frame(false);
    m_stage_producers = {};
    m_effect_memory = {};
    m_frame_effects.clear();
    m_shadow_producer_count = 0;
    m_shadow_submissions.clear();
    m_idle_shadow_targets.clear();
    m_warnings.clear();
    m_diagnostics.clear();
    m_hdr_fallback_reasons.clear();
    m_color_pipeline_diagnostics.clear();
    m_stage_surface_submissions.clear();
    m_initialized_stage_surfaces.clear();
    m_layout_surface_submissions.clear();
    m_initialized_layout_surfaces.clear();
    m_surface_lifetime.reset();
}

} // namespace noveltea::bgfx_backend
