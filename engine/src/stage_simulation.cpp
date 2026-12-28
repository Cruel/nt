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

core::StageNodeKey producer_key(const core::MountedStageNode& consumer,
                                const core::compiled::MaterialApplicationSimulationOverride& ref)
{
    return core::StageNodeKey{
        consumer.key.mount,
        core::StageNodeAddress{consumer.key.address.composition_instances, ref.node}};
}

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
    const core::compiled::MaterialApplication& application, const core::MountedStageNode& consumer,
    const std::map<core::StageNodeKey, const RealizedStageSimulation*>& by_key,
    std::vector<MaterialTextureOverride>& target)
{
    for (const auto& binding : application.simulations) {
        const auto found = by_key.find(producer_key(consumer, binding));
        if (found == by_key.end() || !found->second->cell || !found->second->cell->lease)
            continue;
        upsert_simulation_override(target, binding.name, found->second->cell->lease,
                                   binding.attachment, binding.linear);
    }
}

void reset_cell(StageSimulationCell& cell, const core::SimulationAttachment& config) noexcept
{
    cell.step_index = 0;
    cell.accumulator_steps = 0.0;
    cell.seed = config.seed;
    cell.sampled_at.reset();
    cell.needs_reset = true;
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
        if (consumer.key.mount != producer.key.mount ||
            consumer.key.address.composition_instances !=
                producer.key.address.composition_instances)
            continue;
        for (const auto* application : core::stage_node_materials(consumer))
            for (const auto& binding : application->simulations)
                if (binding.linear && binding.node == producer.key.address.terminal)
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
    refresh_stage_simulation_time_scales(candidate);
    return Result::success();
}

void bind_stage_simulation_textures(RealizedStageFrame& frame)
{
    if (!frame.snapshot || frame.simulations.empty())
        return;
    std::map<core::StageNodeKey, const RealizedStageSimulation*> by_key;
    for (const auto& stage : frame.snapshot->stages) {
        for (const auto& node : stage.nodes) {
            if (const auto found = frame.simulations.find(node.occurrence);
                found != frame.simulations.end())
                by_key.emplace(node.key, &found->second);
        }
    }
    if (by_key.empty())
        return;
    for (const auto& stage : frame.snapshot->stages) {
        for (const auto& node : stage.nodes) {
            for (std::size_t i = 0; i < node.attachments.size(); ++i) {
                const auto& attachment = node.attachments[i];
                if (const auto* visual = std::get_if<core::Visual>(&attachment)) {
                    if (visual->material && !visual->material->simulations.empty()) {
                        if (const auto sprite = frame.sprites.find({node.occurrence, i});
                            sprite != frame.sprites.end())
                            bind_application_overrides(*visual->material, node, by_key,
                                                       sprite->second.texture_bindings);
                    }
                } else if (const auto* mesh = std::get_if<core::Mesh>(&attachment)) {
                    if (mesh->material && !mesh->material->simulations.empty()) {
                        if (const auto sprite = frame.sprites.find({node.occurrence, i});
                            sprite != frame.sprites.end())
                            bind_application_overrides(*mesh->material, node, by_key,
                                                       sprite->second.texture_bindings);
                    }
                } else if (const auto* surface = std::get_if<core::LayoutSurface>(&attachment)) {
                    if (surface->material && !surface->material->simulations.empty()) {
                        if (const auto sprite = frame.sprites.find({node.occurrence, i});
                            sprite != frame.sprites.end())
                            bind_application_overrides(*surface->material, node, by_key,
                                                       sprite->second.texture_bindings);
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
                            bind_application_overrides(*override.application, node, by_key,
                                                       material->second.texture_bindings);
                    }
                }
            }
            if (node.flatten_material && !node.flatten_material->simulations.empty()) {
                for (auto& output : frame.outputs) {
                    for (auto& group : output.groups) {
                        if (group.node == node.occurrence)
                            bind_application_overrides(*node.flatten_material, node, by_key,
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

core::Result<void, core::Diagnostics> admit_stage_simulations(RealizedStageFrame& candidate,
                                                              Renderer& renderer)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (candidate.simulations.empty())
        return Result::success();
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
            entries.push_back({SimulationSurfaceDesc{
                                   .extent = {sim.config.width, sim.config.height},
                                   .attachments = sim.config.attachment_count,
                                   .max_substeps = sim.config.max_substeps,
                                   .prewarm_steps = sim.config.prewarm_steps,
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

core::Result<void, core::Diagnostics> prewarm_stage_simulations(const RealizedStageFrame& frame,
                                                                Renderer& renderer)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (frame.simulations.empty())
        return Result::success();
    std::vector<SimulationStepRequest> requests;
    std::vector<std::pair<std::shared_ptr<StageSimulationCell>, std::uint64_t>> completed;
    for (const auto& [_, sim] : frame.simulations) {
        if (!sim.cell || !sim.cell->lease || !sim.cell->needs_reset)
            continue;
        renderer.clear_simulation(sim.cell->lease);
        if (sim.config.prewarm_steps == 0) {
            sim.cell->needs_reset = false;
            continue;
        }
        const auto config = sim.config;
        const auto uniforms = sim.uniforms;
        const auto textures = sim.textures;
        const auto seed = sim.cell->seed;
        requests.push_back(SimulationStepRequest{
            .target = sim.cell->lease,
            .substeps = config.prewarm_steps,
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
        completed.emplace_back(sim.cell, config.prewarm_steps);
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
                       const std::map<core::StageOccurrenceId, float>* reactive_time_scales)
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
    };
    std::vector<SimulationStepRequest> requests;
    std::vector<PendingClock> pending;
    requests.reserve(frame.simulations.size());
    pending.reserve(frame.simulations.size());

    for (const auto& [occurrence, sim] : frame.simulations) {
        if (!sim.cell || !sim.cell->lease || sim.cell->needs_reset)
            continue;
        const auto now = clock_time(clock, sim.config.pause_policy);
        PendingClock next{.cell = sim.cell,
                          .step_index = sim.cell->step_index,
                          .accumulator_steps = sim.cell->accumulator_steps,
                          .seed = sim.cell->seed,
                          .sampled_at = now};
        std::uint16_t substeps = 0;
        if (!sim.cell->sampled_at) {
            next.sampled_at = now;
        } else if (now < *sim.cell->sampled_at) {
            next.accumulator_steps = 0.0;
            next.sampled_at = now;
        } else {
            const double dt_sec =
                std::chrono::duration<double>(now - *sim.cell->sampled_at).count();
            const auto& driven_scales = reactive_time_scales
                                            ? *reactive_time_scales
                                            : frame.reactive_simulation_time_scales;
            const double base_scale = [&] {
                if (const auto driven = driven_scales.find(occurrence);
                    driven != driven_scales.end())
                    return static_cast<double>(driven->second);
                return static_cast<double>(sim.time_scale);
            }();
            const double scale = std::clamp(base_scale, 0.0, 4.0);
            if (dt_sec > 0.0 && scale > 0.0) {
                double acc = sim.cell->accumulator_steps +
                             dt_sec * static_cast<double>(sim.config.fixed_fps) * scale;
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
            const auto seed = sim.cell->seed;
            requests.push_back(SimulationStepRequest{
                .target = sim.cell->lease,
                .substeps = substeps,
                .bind = [config, uniforms, textures, base_step, seed,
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
                    };
                    return renderer.bind_simulation_step(request, substep);
                }});
        }
        pending.push_back(std::move(next));
    }

    if (pending.empty())
        return Result::success();
    auto resolved = [pending = std::move(pending)](SimulationFrameDecision decision) {
        if (decision != SimulationFrameDecision::Commit)
            return;
        for (const auto& entry : pending) {
            entry.cell->step_index = entry.step_index;
            entry.cell->accumulator_steps = entry.accumulator_steps;
            entry.cell->seed = entry.seed;
            entry.cell->sampled_at = entry.sampled_at;
        }
    };
    return renderer.step_simulations(requests, std::move(resolved));
}

} // namespace noveltea::stage_detail
