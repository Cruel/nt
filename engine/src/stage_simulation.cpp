#include "stage_simulation.hpp"

#include "noveltea/render/material_parameter_value.hpp"
#include "noveltea/renderer.hpp"
#include "stage_realizers.hpp"

#include <algorithm>
#include <cmath>
#include <map>

namespace noveltea::stage_detail {
namespace {

using StageSimulationCell = RealizedStageFrame::StageSimulationCell;
using RealizedStageSimulation = RealizedStageFrame::RealizedStageSimulation;

void upsert_simulation_override(std::vector<MaterialTextureOverride>& target,
                                const std::string& name, const SimulationSurfaceLease& lease,
                                std::uint8_t attachment, bool linear)
{
    const auto found = std::ranges::find(target, name, &MaterialTextureOverride::name);
    MaterialTextureOverride value{.name = name,
                                  .source = {},
                                  .sampler = std::nullopt,
                                  .simulation = SimulationTextureSource{lease, attachment, linear}};
    if (found != target.end())
        *found = std::move(value);
    else
        target.push_back(std::move(value));
}

void bind_application_overrides(
    const core::MountedStage& stage, const core::compiled::MaterialApplication& application,
    const core::MountedStageNode& consumer,
    const std::map<core::StageOccurrenceId, RealizedStageSimulation>& simulations,
    std::vector<MaterialTextureOverride>& target)
{
    for (const auto& binding : application.simulations) {
        const auto producer = core::resolve_mounted_simulation_surface(stage, consumer, binding);
        if (!producer)
            continue;
        const auto found = simulations.find(*producer);
        if (found == simulations.end() || !found->second.cell || !found->second.cell->lease)
            continue;
        upsert_simulation_override(target, binding.name, found->second.cell->lease,
                                   binding.attachment, binding.linear);
    }
}

core::Result<void, core::Diagnostics>
validate_and_order_stage_simulations(RealizedStageFrame& frame)
{
    using Result = core::Result<void, core::Diagnostics>;
    frame.simulation_order.clear();
    if (frame.simulations.empty())
        return Result::success();
    if (!frame.snapshot) {
        frame.simulation_order.reserve(frame.simulations.size());
        for (const auto& [occurrence, _] : frame.simulations)
            frame.simulation_order.push_back(occurrence);
        return Result::success();
    }

    struct SimNodeRef {
        const core::MountedStage* stage = nullptr;
        const core::MountedStageNode* node = nullptr;
        const core::SimulationAttachment* attachment = nullptr;
    };
    std::vector<SimNodeRef> nodes;
    std::map<core::StageOccurrenceId, std::size_t> index_by_occ;
    for (const auto& stage : frame.snapshot->stages) {
        for (const auto& node : stage.nodes) {
            if (!frame.simulations.contains(node.occurrence))
                continue;
            const auto* simulation = core::stage_simulation(node.attachments);
            if (!simulation)
                continue;
            index_by_occ.emplace(node.occurrence, nodes.size());
            nodes.push_back({&stage, &node, simulation});
        }
    }

    std::vector<std::vector<std::size_t>> inputs(nodes.size());
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        for (const auto& binding : nodes[i].attachment->material.simulations) {
            const auto producer =
                core::resolve_mounted_simulation_surface(*nodes[i].stage, *nodes[i].node, binding);
            if (!producer)
                return failure<void>("stage.missing_simulation_surface",
                                     "Simulation Surface texture binding could not be resolved");
            const auto found = index_by_occ.find(*producer);
            if (found == index_by_occ.end())
                return failure<void>("stage.missing_simulation_surface",
                                     "Simulation Surface producer is not mounted");
            inputs[i].push_back(found->second);
        }
    }

    std::vector<std::size_t> order;
    order.reserve(nodes.size());
    std::vector<bool> placed(nodes.size(), false);
    while (order.size() < nodes.size()) {
        std::size_t next = 0;
        while (next < nodes.size() &&
               (placed[next] ||
                !std::ranges::all_of(inputs[next], [&](auto dep) { return placed[dep]; })))
            ++next;
        if (next == nodes.size())
            return failure<void>("stage.simulation_cycle",
                                 "Simulation Surfaces form a dependency cycle");
        placed[next] = true;
        order.push_back(next);
    }

    frame.simulation_order.reserve(frame.simulations.size());
    for (const auto idx : order)
        frame.simulation_order.push_back(nodes[idx].node->occurrence);
    for (const auto& [occurrence, _] : frame.simulations)
        if (!index_by_occ.contains(occurrence))
            frame.simulation_order.push_back(occurrence);
    return Result::success();
}

void reset_cell(StageSimulationCell& cell, const core::SimulationAttachment& config) noexcept
{
    cell.step_index = 0;
    cell.accumulator_steps = 0.0;
    cell.seed = config.seed;
    cell.sampled_at.reset();
    cell.needs_reset = true;
    cell.impulses = {};
    cell.brushed_at.reset();
}

std::vector<MaterialUniformOverride>
build_simulation_uniforms(const core::compiled::MaterialApplication& application)
{
    std::vector<MaterialUniformOverride> result;
    result.reserve(application.parameters.size());
    for (const auto& parameter : application.parameters) {
        if (const auto* literal =
                std::get_if<core::compiled::MaterialApplicationLiteralSource>(&parameter.source)) {
            if (auto value = render_material_parameter_value(literal->value))
                result.push_back({parameter.name, std::move(*value)});
        }
    }
    return result;
}

} // namespace

bool compatible_simulation_config(const core::SimulationAttachment& left,
                                  const core::SimulationAttachment& right, bool left_linear,
                                  bool right_linear) noexcept
{
    return left.material.material == right.material.material && left.width == right.width &&
           left.height == right.height && left.attachment_count == right.attachment_count &&
           left.fixed_fps == right.fixed_fps && left.max_substeps == right.max_substeps &&
           left.seed == right.seed && left.prewarm_steps == right.prewarm_steps &&
           left.pause_policy == right.pause_policy && left_linear == right_linear;
}

bool simulation_has_linear_consumer(const core::MountedStage& stage,
                                    const core::MountedStageNode& producer)
{
    for (const auto& consumer : stage.nodes) {
        if (consumer.key.mount != producer.key.mount)
            continue;
        for (const auto* application : core::stage_node_materials(consumer))
            for (const auto& binding : application->simulations)
                if (binding.linear && core::resolve_mounted_simulation_surface(
                                          stage, consumer, binding) == producer.occurrence)
                    return true;
    }
    return false;
}

core::Result<void, core::Diagnostics> prepare_stage_simulations(RealizedStageFrame& candidate,
                                                                const RealizedStageFrame* previous,
                                                                SpriteResourceResolver& resources)
{
    using Result = core::Result<void, core::Diagnostics>;
    candidate.simulations.clear();
    candidate.simulation_order.clear();
    if (!candidate.snapshot)
        return Result::success();
    for (const auto& stage : candidate.snapshot->stages) {
        for (const auto& node : stage.nodes) {
            const auto* simulation = core::stage_simulation(node.attachments);
            if (!simulation)
                continue;
            const bool linear = simulation_has_linear_consumer(stage, node);
            auto material = resources.resolve_simulation(
                simulation->material.material,
                "stage/simulation/" + std::to_string(node.occurrence.number()));
            if (!material)
                return Result::failure(std::move(material).error());
            RealizedStageSimulation realized{.config = *simulation};
            realized.linear_consumer = linear;
            realized.time_scale = simulation->time_scale;
            realized.material_lease = material.value().material_lease;
            realized.uniforms = build_simulation_uniforms(simulation->material);
            for (const auto& texture : simulation->material.textures) {
                auto resolved = resources.resolve(texture.source, std::nullopt, "stage/simulation");
                if (!resolved)
                    return Result::failure(std::move(resolved).error());
                if (!resolved.value().texture || !resolved.value().texture_lease)
                    return failure<void>("stage.simulation_texture_missing",
                                         "Simulation Material texture has no resident lease");
                realized.textures.push_back({texture.name, resolved.value().texture->path,
                                             resolved.value().texture->sampler});
                realized.texture_leases.push_back(*resolved.value().texture_lease);
            }
            if (previous) {
                if (const auto old = previous->simulations.find(node.occurrence);
                    old != previous->simulations.end() && old->second.cell &&
                    compatible_simulation_config(old->second.config, realized.config,
                                                 old->second.linear_consumer,
                                                 realized.linear_consumer))
                    realized.cell = old->second.cell;
            }
            if (!realized.cell) {
                realized.cell = std::make_shared<StageSimulationCell>();
                reset_cell(*realized.cell, realized.config);
            }
            candidate.simulations.emplace(node.occurrence, std::move(realized));
        }
    }
    if (auto ordered = validate_and_order_stage_simulations(candidate); !ordered) {
        candidate.simulations.clear();
        candidate.simulation_order.clear();
        return ordered;
    }
    refresh_stage_simulation_time_scales(candidate);
    return Result::success();
}

void bind_stage_simulation_textures(RealizedStageFrame& frame)
{
    if (!frame.snapshot || frame.simulations.empty())
        return;
    for (const auto& stage : frame.snapshot->stages) {
        for (const auto& node : stage.nodes) {
            for (std::size_t i = 0; i < node.attachments.size(); ++i) {
                const auto& attachment = node.attachments[i];
                if (const auto* visual = std::get_if<core::Visual>(&attachment)) {
                    if (visual->material && !visual->material->simulations.empty()) {
                        if (const auto sprite = frame.sprites.find({node.occurrence, i});
                            sprite != frame.sprites.end())
                            bind_application_overrides(stage, *visual->material, node,
                                                       frame.simulations,
                                                       sprite->second.texture_bindings);
                    }
                } else if (const auto* mesh = std::get_if<core::Mesh>(&attachment)) {
                    if (mesh->material && !mesh->material->simulations.empty()) {
                        if (const auto sprite = frame.sprites.find({node.occurrence, i});
                            sprite != frame.sprites.end())
                            bind_application_overrides(stage, *mesh->material, node,
                                                       frame.simulations,
                                                       sprite->second.texture_bindings);
                    }
                } else if (const auto* surface = std::get_if<core::LayoutSurface>(&attachment)) {
                    if (surface->material && !surface->material->simulations.empty()) {
                        if (const auto sprite = frame.sprites.find({node.occurrence, i});
                            sprite != frame.sprites.end())
                            bind_application_overrides(stage, *surface->material, node,
                                                       frame.simulations,
                                                       sprite->second.texture_bindings);
                    }
                } else if (const auto* simulation =
                               std::get_if<core::SimulationAttachment>(&attachment)) {
                    if (!simulation->material.simulations.empty()) {
                        if (const auto realized = frame.simulations.find(node.occurrence);
                            realized != frame.simulations.end())
                            bind_application_overrides(stage, simulation->material, node,
                                                       frame.simulations,
                                                       realized->second.textures);
                    }
                } else if (const auto* model = std::get_if<core::Model>(&attachment)) {
                    const auto realized = frame.models.find(node.occurrence);
                    if (realized == frame.models.end())
                        continue;
                    for (const auto& [slot, override] : model->material_overrides) {
                        if (!override.application || override.application->simulations.empty())
                            continue;
                        const auto material = realized->second.materials.find(slot);
                        if (material != realized->second.materials.end())
                            bind_application_overrides(stage, *override.application, node,
                                                       frame.simulations,
                                                       material->second.texture_bindings);
                    }
                }
            }
            if (node.flatten_material && !node.flatten_material->simulations.empty()) {
                for (auto& output : frame.outputs) {
                    for (auto& group : output.groups) {
                        if (group.node == node.occurrence)
                            bind_application_overrides(stage, *node.flatten_material, node,
                                                       frame.simulations,
                                                       group.composite.material_texture_overrides);
                    }
                }
            }
        }
    }
}

void refresh_stage_simulation_time_scales(RealizedStageFrame& frame)
{
    if (!frame.snapshot || frame.simulations.empty())
        return;
    for (const auto& stage : frame.snapshot->stages) {
        if (std::ranges::none_of(stage.nodes, [&](const auto& node) {
                return frame.simulations.contains(node.occurrence);
            }))
            continue;
        const auto evaluated =
            core::evaluate_stage(stage, frame.snapshot->desired, frame.ambient_samples.eval);
        if (!evaluated)
            continue;
        for (std::size_t i = 0; i < stage.nodes.size(); ++i) {
            if (const auto found = frame.simulations.find(stage.nodes[i].occurrence);
                found != frame.simulations.end()) {
                const float scale = evaluated.value()[i].simulation_time_scale.value_or(
                    found->second.config.time_scale);
                found->second.time_scale = std::clamp(scale, 0.0f, 4.0f);
            }
        }
    }
}

void mark_simulations_reset(RealizedStageFrame& frame) noexcept
{
    for (auto& [_, simulation] : frame.simulations)
        if (simulation.cell)
            reset_cell(*simulation.cell, simulation.config);
}

core::Result<void, core::Diagnostics>
admit_stage_simulations(RealizedStageFrame& candidate, Renderer& renderer,
                        std::uint16_t preview_prewarm_capacity)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (candidate.simulations.empty()) {
        candidate.simulation_order.clear();
        return Result::success();
    }
    if (auto ordered = validate_and_order_stage_simulations(candidate); !ordered)
        return ordered;
    std::vector<SimulationAdmissionEntry> entries;
    std::vector<StageSimulationCell*> cells;
    entries.reserve(candidate.simulations.size());
    cells.reserve(candidate.simulations.size());
    for (auto& [_, sim] : candidate.simulations) {
        if (!sim.cell)
            sim.cell = std::make_shared<StageSimulationCell>();
        cells.push_back(sim.cell.get());
        if (sim.cell->lease) {
            entries.push_back({{}, sim.cell->lease});
        } else {
            entries.push_back(
                {SimulationSurfaceDesc{
                     .extent = {sim.config.width, sim.config.height},
                     .attachments = sim.config.attachment_count,
                     .max_substeps = sim.config.max_substeps,
                     .prewarm_steps = std::max(sim.config.prewarm_steps, preview_prewarm_capacity),
                     .linear_consumer = sim.linear_consumer,
                 },
                 nullptr});
        }
    }
    auto admitted = renderer.admit_simulations(entries);
    if (!admitted)
        return Result::failure(std::move(admitted).error());
    auto& leases = admitted.value();
    for (std::size_t i = 0; i < cells.size(); ++i)
        if (!cells[i]->lease)
            cells[i]->lease = std::move(leases[i]);
    bind_stage_simulation_textures(candidate);
    return Result::success();
}

void activate_stage_simulations(const RealizedStageFrame& frame, Renderer& renderer)
{
    std::vector<SimulationSurfaceLease> active;
    active.reserve(frame.simulations.size());
    for (const auto& [_, sim] : frame.simulations)
        if (sim.cell && sim.cell->lease)
            active.push_back(sim.cell->lease);
    renderer.activate_simulations(active);
}

core::Result<void, core::Diagnostics>
prewarm_stage_simulations(const RealizedStageFrame& frame, Renderer& renderer,
                          std::optional<std::uint16_t> steps,
                          std::optional<std::uint32_t> seed_override)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (frame.simulations.empty())
        return Result::success();
    std::vector<SimulationStepRequest> requests;
    std::vector<std::pair<std::shared_ptr<StageSimulationCell>, std::uint64_t>> completed;
    std::vector<core::StageOccurrenceId> fallback_order;
    const auto& order = [&]() -> const std::vector<core::StageOccurrenceId>& {
        if (!frame.simulation_order.empty())
            return frame.simulation_order;
        fallback_order.reserve(frame.simulations.size());
        for (const auto& [occurrence, _] : frame.simulations)
            fallback_order.push_back(occurrence);
        return fallback_order;
    }();
    for (const auto occurrence : order) {
        const auto found = frame.simulations.find(occurrence);
        if (found == frame.simulations.end())
            continue;
        const auto& sim = found->second;
        if (!sim.cell || !sim.cell->lease || !sim.cell->needs_reset)
            continue;
        renderer.clear_simulation(sim.cell->lease);
        const auto count = steps.value_or(sim.config.prewarm_steps);
        sim.cell->seed = seed_override.value_or(sim.config.seed);
        if (count == 0) {
            sim.cell->needs_reset = false;
            continue;
        }
        const auto config = sim.config;
        const auto uniforms = sim.uniforms;
        const auto textures = sim.textures;
        const auto seed = sim.cell->seed;
        requests.push_back(SimulationStepRequest{
            .target = sim.cell->lease,
            .substeps = count,
            .bind = [config, uniforms, textures, seed,
                     &renderer](const SimulationSubstep& substep) {
                const std::uint64_t step_index = substep.index;
                SimulationStepProgramRequest request{
                    .material = MaterialId(config.material.material.text()),
                    .uniforms = uniforms,
                    .textures = textures,
                    .delta_seconds = 1.0f / static_cast<float>(config.fixed_fps),
                    .time_seconds = static_cast<float>(static_cast<double>(step_index) /
                                                       static_cast<double>(config.fixed_fps)),
                    .step_index = step_index,
                    .seed = seed,
                };
                return renderer.bind_simulation_step(request, substep);
            }});
        completed.emplace_back(sim.cell, count);
    }
    if (requests.empty())
        return Result::success();
    auto prewarmed = renderer.prewarm_simulations(requests);
    if (!prewarmed)
        return Result::failure(std::move(prewarmed).error());
    for (auto& [cell, steps] : completed) {
        cell->step_index = steps;
        cell->accumulator_steps = 0.0;
        cell->sampled_at.reset();
        cell->needs_reset = false;
    }
    return Result::success();
}

core::Result<void, core::Diagnostics>
step_stage_simulations(const RealizedStageFrame& frame, const core::RuntimeClockUpdate& clock,
                       Renderer& renderer,
                       const std::map<core::StageOccurrenceId, float>* reactive_time_scales,
                       const SimulationPreviewStep* preview)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (frame.simulations.empty())
        return Result::success();

    struct PendingClock {
        std::shared_ptr<StageSimulationCell> cell;
        std::uint64_t step_index = 0;
        double accumulator_steps = 0.0;
        std::uint32_t seed = 0;
        std::chrono::microseconds sampled_at{0};
        bool consumed_impulses = false;
    };
    std::vector<SimulationStepRequest> requests;
    std::vector<PendingClock> pending;
    requests.reserve(frame.simulations.size());
    pending.reserve(frame.simulations.size());

    std::vector<core::StageOccurrenceId> fallback_order;
    const auto& order = [&]() -> const std::vector<core::StageOccurrenceId>& {
        if (!frame.simulation_order.empty())
            return frame.simulation_order;
        fallback_order.reserve(frame.simulations.size());
        for (const auto& [occurrence, _] : frame.simulations)
            fallback_order.push_back(occurrence);
        return fallback_order;
    }();
    for (const auto occurrence : order) {
        const auto found = frame.simulations.find(occurrence);
        if (found == frame.simulations.end())
            continue;
        const auto& sim = found->second;
        if (!sim.cell || !sim.cell->lease || sim.cell->needs_reset)
            continue;
        const auto now = clock_time(clock, sim.config.pause_policy);
        PendingClock next{.cell = sim.cell,
                          .step_index = sim.cell->step_index,
                          .accumulator_steps = sim.cell->accumulator_steps,
                          .seed = sim.cell->seed,
                          .sampled_at = now};
        const auto& driven_scales =
            reactive_time_scales ? *reactive_time_scales : frame.reactive_simulation_time_scales;
        const auto driven = driven_scales.find(occurrence);
        const double scale =
            std::clamp(driven != driven_scales.end() ? driven->second : sim.time_scale, 0.f, 4.f);
        const bool discard_impulses =
            scale == 0.0 ||
            (clock.gameplay_paused && sim.config.pause_policy == core::LayoutClockDomain::Gameplay);
        if (discard_impulses)
            sim.cell->impulses = {};
        const auto local = frame.ambient_samples.local_pointer.find(occurrence);
        const auto pointer = local == frame.ambient_samples.local_pointer.end()
                                 ? core::LocalPointerSample{}
                                 : local->second;
        if (!discard_impulses && sim.config.pointer_brush && pointer.state[3] &&
            sim.cell->brushed_at != clock.unscaled_presentation_time) {
            const auto& brush = *sim.config.pointer_brush;
            sim.cell->impulses.push(
                {pointer.position[0], pointer.position[1], brush.radius, brush.strength},
                {pointer.position[2], pointer.position[3], 0.f, pointer.state[2]});
            sim.cell->brushed_at = clock.unscaled_presentation_time;
        }
        std::uint16_t substeps = 0;
        if (preview && preview->committed_step) {
            if (!discard_impulses) {
                substeps = 1;
                ++next.step_index;
            }
        } else if (!preview && !sim.cell->sampled_at) {
            next.sampled_at = now;
        } else if (!preview && now < *sim.cell->sampled_at) {
            next.accumulator_steps = 0.0;
            next.sampled_at = now;
        } else {
            const double dt_sec =
                std::chrono::duration<double>(preview ? clock.unscaled_presentation_delta
                                                      : now - *sim.cell->sampled_at)
                    .count();
            if (dt_sec > 0.0 && !discard_impulses) {
                double acc = sim.cell->accumulator_steps +
                             dt_sec * static_cast<double>(sim.config.fixed_fps) * scale *
                                 (preview ? preview->speed : 1.f);
                const std::uint16_t max_sub = std::max<std::uint16_t>(1, sim.config.max_substeps);
                const double whole = std::floor(acc);
                if (whole >= static_cast<double>(max_sub)) {
                    substeps = max_sub;
                    acc = 0.0;
                } else {
                    substeps = static_cast<std::uint16_t>(whole);
                    acc -= static_cast<double>(substeps);
                }
                next.accumulator_steps = acc;
                next.step_index = sim.cell->step_index + substeps;
            }
        }
        if (substeps > 0) {
            const auto config = sim.config;
            const auto uniforms = sim.uniforms;
            const auto textures = sim.textures;
            const auto base_step = sim.cell->step_index;
            const auto impulses = sim.cell->impulses;
            next.consumed_impulses = impulses.count != 0;
            const auto seed = sim.cell->seed;
            requests.push_back(SimulationStepRequest{
                .target = sim.cell->lease,
                .substeps = substeps,
                .bind = [config, uniforms, textures, base_step, seed, impulses, pointer,
                         &renderer](const SimulationSubstep& substep) {
                    const std::uint64_t step_index = base_step + substep.index;
                    SimulationStepProgramRequest request{
                        .material = MaterialId(config.material.material.text()),
                        .uniforms = uniforms,
                        .textures = textures,
                        .delta_seconds = 1.0f / static_cast<float>(config.fixed_fps),
                        .time_seconds = static_cast<float>(static_cast<double>(step_index) /
                                                           static_cast<double>(config.fixed_fps)),
                        .step_index = step_index,
                        .seed = seed,
                        .local_pointer = pointer.position,
                        .local_pointer_state = pointer.state,
                    };
                    if (substep.index == 0) {
                        request.impulse_positions = impulses.positions;
                        request.impulse_directions = impulses.directions;
                        request.impulse_count = impulses.count;
                    }
                    return renderer.bind_simulation_step(request, substep);
                }});
        }
        pending.push_back(std::move(next));
    }

    if (pending.empty())
        return Result::success();
    auto resolved = [pending = std::move(pending),
                     committed_step = preview ? preview->committed_step : std::function<void()>{}](
                        SimulationFrameDecision decision) {
        if (decision != SimulationFrameDecision::Commit)
            return;
        for (const auto& entry : pending) {
            entry.cell->step_index = entry.step_index;
            entry.cell->accumulator_steps = entry.accumulator_steps;
            entry.cell->seed = entry.seed;
            entry.cell->sampled_at = entry.sampled_at;
            if (entry.consumed_impulses)
                entry.cell->impulses = {};
        }
        if (committed_step)
            committed_step();
    };
    return renderer.step_simulations(requests, std::move(resolved));
}

} // namespace noveltea::stage_detail
