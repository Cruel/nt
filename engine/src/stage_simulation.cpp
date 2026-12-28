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
        std::span<const core::compiled::MaterialApplicationSimulationOverride> inputs;
    };
    std::vector<SimNodeRef> nodes;
    std::map<core::StageOccurrenceId, std::size_t> index_by_occ;
    for (const auto& stage : frame.snapshot->stages) {
        for (const auto& node : stage.nodes) {
            if (!frame.simulations.contains(node.occurrence))
                continue;
            // Drawing never feeds back into state, so only the process Material orders an emitter.
            const auto* simulation = core::stage_simulation(node.attachments);
            const auto* emitter = core::stage_particle_emitter(node.attachments);
            if (!simulation && !emitter)
                continue;
            index_by_occ.emplace(node.occurrence, nodes.size());
            nodes.push_back({&stage, &node,
                             simulation ? simulation->material.simulations
                                        : emitter->process_material.simulations});
        }
    }

    std::vector<std::vector<std::size_t>> inputs(nodes.size());
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        for (const auto& binding : nodes[i].inputs) {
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

// The pool is as square as possible: one texel per particle.
core::SimulationAttachment particle_simulation(const core::ParticleEmitter& emitter)
{
    std::uint32_t width = 1;
    while (width * width < emitter.max_particles)
        ++width;
    return {.material = emitter.process_material,
            .width = static_cast<std::uint16_t>(width),
            .height = static_cast<std::uint16_t>((emitter.max_particles + width - 1) / width),
            .attachment_count = 3,
            .fixed_fps = emitter.fixed_fps,
            .max_substeps = emitter.max_substeps,
            .seed = emitter.seed,
            .prewarm_steps = emitter.prewarm_steps,
            .pause_policy = emitter.pause_policy,
            .pointer_brush = emitter.pointer_brush};
}

core::ParticleSpawnSettings spawn_settings(const RealizedStageFrame::RealizedParticles& particles,
                                           float rate_scale)
{
    return {.capacity = particles.emitter.max_particles,
            .burst_count = particles.emitter.burst_count.value_or(particles.emitter.max_particles),
            .rate = particles.emitter.rate * std::clamp(rate_scale, 0.0f, 16.0f),
            .fixed_fps = particles.emitter.fixed_fps,
            .emitting = particles.emitting,
            .one_shot = particles.emitter.one_shot};
}

// World transforms of the emitters that simulate in world space.
std::map<core::StageOccurrenceId, core::Mat4>
emitter_transforms(const RealizedStageFrame& frame,
                   const std::map<core::StageOccurrenceId, core::Mat4>* driven)
{
    std::map<core::StageOccurrenceId, core::Mat4> result;
    if (!frame.snapshot)
        return result;
    for (const auto& stage : frame.snapshot->stages) {
        const auto wanted = [&](const core::MountedStageNode& node) {
            const auto found = frame.simulations.find(node.occurrence);
            return found != frame.simulations.end() && found->second.particles &&
                   !found->second.particles->emitter.local_space;
        };
        if (std::ranges::none_of(stage.nodes, wanted))
            continue;
        const auto evaluated =
            core::evaluate_stage(stage, frame.snapshot->desired, frame.ambient_samples.eval);
        for (std::size_t i = 0; i < stage.nodes.size(); ++i) {
            const auto occurrence = stage.nodes[i].occurrence;
            if (!wanted(stage.nodes[i]))
                continue;
            if (evaluated)
                result.insert_or_assign(occurrence, evaluated.value()[i].transform.world);
            if (driven)
                if (const auto found = driven->find(occurrence); found != driven->end())
                    result.insert_or_assign(occurrence, found->second);
        }
    }
    return result;
}

// Queued impulses use the unit square of the interaction bounds. Particle shaders want simulation
// space, where lengths and velocities follow the shorter side.
RealizedStageFrame::SpatialImpulseQueue
particle_impulses(const RealizedStageFrame::SpatialImpulseQueue& queue, Rect bounds, bool y_up,
                  const core::Mat4& transform)
{
    auto result = queue;
    const float up = y_up ? -1.f : 1.f;
    const float scale = std::min(bounds.width, bounds.height) *
                        std::hypot(transform[0], transform[1], transform[2]);
    for (std::size_t i = 0; i < queue.count; ++i) {
        auto* position = result.positions.data() + 4 * i;
        auto* direction = result.directions.data() + 4 * i;
        const float v = y_up ? 1 - position[1] : position[1];
        const auto center = core::transform_point(
            transform, {bounds.x + position[0] * bounds.width, bounds.y + v * bounds.height, 0});
        const Vec3 local{direction[0] * bounds.width, up * direction[1] * bounds.height,
                         direction[2] * std::min(bounds.width, bounds.height)};
        const auto origin = core::transform_point(transform, {});
        const auto tip = core::transform_point(transform, local);
        const Vec3 along{tip.x - origin.x, tip.y - origin.y, tip.z - origin.z};
        const float length = std::hypot(along.x, along.y, along.z);
        const float strength = position[3] * scale;
        position[0] = center.x;
        position[1] = center.y;
        position[2] = center.z;
        position[3] = queue.positions[4 * i + 2] * scale;
        direction[0] = length > 0 ? along.x / length : 0;
        direction[1] = length > 0 ? along.y / length : 0;
        direction[2] = length > 0 ? along.z / length : 0;
        direction[3] = strength;
    }
    return result;
}

// The spawn windows and emitter transform of one frame's steps.
struct ParticleStep {
    std::vector<core::ParticleSpawnWindow> windows;
    std::uint32_t capacity = 1;
    core::Mat4 transform = core::identity_matrix;
    float age_unit = 1;

    [[nodiscard]] SimulationStepProgramRequest::Particles at(std::size_t substep) const
    {
        return {.window = windows[substep],
                .capacity = capacity,
                .transform = transform,
                .age_unit = age_unit};
    }
};

// Advances `spawn` by `steps`. The caller commits it once the steps themselves commit.
std::shared_ptr<const ParticleStep>
particle_step(const RealizedStageSimulation& sim, core::StageOccurrenceId occurrence,
              const std::map<core::StageOccurrenceId, core::Mat4>& transforms,
              core::ParticleSpawnState& spawn, std::uint16_t steps, float rate_scale)
{
    if (!sim.particles)
        return nullptr;
    const auto settings = spawn_settings(*sim.particles, rate_scale);
    auto result = std::make_shared<ParticleStep>();
    result->capacity = settings.capacity;
    result->age_unit = particle_age_unit(sim.cell->lease->storage, settings.fixed_fps);
    if (const auto found = transforms.find(occurrence); found != transforms.end())
        result->transform = found->second;
    result->windows.reserve(steps);
    for (std::uint16_t i = 0; i < steps; ++i)
        result->windows.push_back(spawn.advance(settings));
    return result;
}

bool in_world_stage(const RealizedStageFrame& frame, core::StageOccurrenceId node)
{
    return frame.snapshot && std::ranges::any_of(frame.snapshot->stages, [&](const auto& stage) {
               return stage.space == core::StageSpace::World3D &&
                      std::ranges::find(stage.nodes, node, &core::MountedStageNode::occurrence) !=
                          stage.nodes.end();
           });
}

bool compatible_particles(const RealizedStageSimulation& left, const RealizedStageSimulation& right)
{
    if (left.particles.has_value() != right.particles.has_value())
        return false;
    return !left.particles ||
           (left.particles->emitter.local_space == right.particles->emitter.local_space &&
            left.particles->emitter.max_particles == right.particles->emitter.max_particles);
}

core::Result<void, core::Diagnostics>
resolve_textures(const core::compiled::MaterialApplication& application,
                 SpriteResourceResolver& resources, std::vector<MaterialTextureOverride>& textures,
                 std::vector<assets::AssetLease<assets::TextureAsset>>& leases)
{
    using Result = core::Result<void, core::Diagnostics>;
    for (const auto& texture : application.textures) {
        auto resolved = resources.resolve(texture.source, std::nullopt, "stage/simulation");
        if (!resolved)
            return Result::failure(std::move(resolved).error());
        if (!resolved.value().texture || !resolved.value().texture_lease)
            return failure<void>("stage.simulation_texture_missing",
                                 "Simulation Material texture has no resident lease");
        textures.push_back(
            {texture.name, resolved.value().texture->path, resolved.value().texture->sampler});
        leases.push_back(*resolved.value().texture_lease);
    }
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
    cell.spawn = {};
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
            const auto* emitter = core::stage_particle_emitter(node.attachments);
            if (!simulation && !emitter)
                continue;
            const auto context = "stage/simulation/" + std::to_string(node.occurrence.number());
            RealizedStageSimulation realized{.config = simulation ? *simulation
                                                                  : particle_simulation(*emitter)};
            auto material = resources.resolve_simulation(realized.config.material.material, context,
                                                         simulation ? ShaderRole::Simulation
                                                                    : ShaderRole::ParticleProcess);
            if (!material)
                return Result::failure(std::move(material).error());
            realized.linear_consumer = simulation && simulation_has_linear_consumer(stage, node);
            realized.time_scale = realized.config.time_scale;
            realized.material_lease = material.value().material_lease;
            realized.uniforms = build_simulation_uniforms(realized.config.material);
            if (auto textures = resolve_textures(realized.config.material, resources,
                                                 realized.textures, realized.texture_leases);
                !textures)
                return textures;
            if (emitter) {
                auto draw = resources.resolve_simulation(emitter->draw_material.material, context,
                                                         ShaderRole::ParticleDraw);
                if (!draw)
                    return Result::failure(std::move(draw).error());
                auto& particles = realized.particles.emplace(
                    RealizedStageFrame::RealizedParticles{.emitter = *emitter,
                                                          .emitting = emitter->emitting,
                                                          .rate_scale = emitter->rate_scale,
                                                          .speed_scale = emitter->speed_scale});
                particles.material_lease = draw.value().material_lease;
                particles.uniforms = build_simulation_uniforms(emitter->draw_material);
                if (auto textures = resolve_textures(emitter->draw_material, resources,
                                                     particles.textures, realized.texture_leases);
                    !textures)
                    return textures;
            }
            if (previous) {
                if (const auto old = previous->simulations.find(node.occurrence);
                    old != previous->simulations.end() && old->second.cell &&
                    compatible_simulation_config(old->second.config, realized.config,
                                                 old->second.linear_consumer,
                                                 realized.linear_consumer) &&
                    compatible_particles(old->second, realized)) {
                    realized.cell = old->second.cell;
                    // Rearm oneShot strictly on resolved emitting: false -> true transitions.
                    if (old->second.particles && realized.particles &&
                        !old->second.particles->emitting && realized.particles->emitting)
                        realized.cell->spawn.one_shot_fired = false;
                }
            }
            if (!realized.cell) {
                realized.cell = std::make_shared<StageSimulationCell>();
                realized.cell->seed = realized.config.seed;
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
                } else if (const auto* emitter = std::get_if<core::ParticleEmitter>(&attachment)) {
                    if (const auto realized = frame.simulations.find(node.occurrence);
                        realized != frame.simulations.end() && realized->second.particles) {
                        bind_application_overrides(stage, emitter->process_material, node,
                                                   frame.simulations, realized->second.textures);
                        bind_application_overrides(stage, emitter->draw_material, node,
                                                   frame.simulations,
                                                   realized->second.particles->textures);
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
    std::map<core::StageOccurrenceId, std::shared_ptr<const ParticleDrawSource>> particles;
    for (const auto& [occurrence, sim] : frame.simulations)
        if (sim.particles)
            particles.emplace(
                occurrence,
                std::make_shared<const ParticleDrawSource>(ParticleDrawSource{
                    .material = MaterialId(sim.particles->emitter.draw_material.material.text()),
                    .uniforms = sim.particles->uniforms,
                    .textures = sim.particles->textures,
                    .pool = sim.cell ? sim.cell->lease : nullptr,
                    .capacity = sim.particles->emitter.max_particles,
                    .fixed_fps = sim.particles->emitter.fixed_fps,
                    .local_space = sim.particles->emitter.local_space,
                }));
    for (auto& output : frame.outputs)
        output.particles = particles;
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
                if (found->second.particles) {
                    const bool was_emitting = found->second.particles->emitting;
                    if (const auto& pe = evaluated.value()[i].particle_emitter) {
                        found->second.particles->rate_scale =
                            std::clamp(pe->rate_scale, 0.0f, 16.0f);
                        found->second.particles->speed_scale =
                            std::clamp(pe->speed_scale, 0.0f, 16.0f);
                    }
                    if (const auto* emitter =
                            core::stage_particle_emitter(stage.nodes[i].attachments)) {
                        found->second.particles->emitting = emitter->emitting;
                        if (!was_emitting && emitter->emitting && found->second.cell)
                            found->second.cell->spawn.one_shot_fired = false;
                    }
                }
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
    struct Completed {
        std::shared_ptr<StageSimulationCell> cell;
        std::uint64_t steps = 0;
        core::ParticleSpawnState spawn = {};
    };
    std::vector<Completed> completed;
    const auto transforms = emitter_transforms(frame, &frame.reactive_emitter_transforms);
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
        const auto count =
            steps.value_or(sim.particles && !sim.particles->emitting ? std::uint16_t{0}
                                                                     : sim.config.prewarm_steps);
        sim.cell->seed = seed_override.value_or(sim.config.seed);
        if (count == 0) {
            sim.cell->needs_reset = false;
            continue;
        }
        const auto config = sim.config;
        const auto uniforms = sim.uniforms;
        const auto textures = sim.textures;
        const auto seed = sim.cell->seed;
        const float rate_scale = sim.particles ? sim.particles->rate_scale : 1.0f;
        const float speed_scale = sim.particles ? sim.particles->speed_scale : 1.0f;
        // A burst requested before the first frame belongs to that frame, not to the prewarm.
        auto spawn = sim.cell->spawn;
        spawn.pending_bursts = 0;
        const auto particles = particle_step(sim, occurrence, transforms, spawn, count, rate_scale);
        requests.push_back(SimulationStepRequest{
            .target = sim.cell->lease,
            .substeps = count,
            .bind = [config, uniforms, textures, seed, particles, speed_scale,
                     &renderer](const SimulationSubstep& substep) {
                const std::uint64_t step_index = substep.index;
                SimulationStepProgramRequest request{
                    .material = MaterialId(config.material.material.text()),
                    .uniforms = uniforms,
                    .textures = textures,
                    .delta_seconds = speed_scale / static_cast<float>(config.fixed_fps),
                    .time_seconds = static_cast<float>(static_cast<double>(step_index) /
                                                       static_cast<double>(config.fixed_fps)),
                    .step_index = step_index,
                    .seed = seed,
                };
                if (particles)
                    request.particles = particles->at(substep.index);
                return renderer.bind_simulation_step(request, substep);
            }});
        completed.push_back({sim.cell, count, spawn});
    }
    if (requests.empty())
        return Result::success();
    auto prewarmed = renderer.prewarm_simulations(requests);
    if (!prewarmed)
        return Result::failure(std::move(prewarmed).error());
    for (auto& [cell, steps, spawn] : completed) {
        spawn.pending_bursts = cell->spawn.pending_bursts;
        cell->spawn = spawn;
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
                       const SimulationPreviewStep* preview,
                       const std::map<core::StageOccurrenceId, core::Mat4>* driven_transforms,
                       const std::map<core::StageOccurrenceId, core::EvaluatedParticleEmitter>*
                           reactive_particle_scales)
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
        core::ParticleSpawnState spawn = {};
        std::uint64_t consumed_bursts = 0;
    };
    const auto transforms = emitter_transforms(
        frame, driven_transforms ? driven_transforms : &frame.reactive_emitter_transforms);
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
                          .sampled_at = now,
                          .spawn = sim.cell->spawn};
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
            auto impulses = sim.cell->impulses;
            next.consumed_impulses = impulses.count != 0;
            next.consumed_bursts = next.spawn.pending_bursts;
            float rate_scale = sim.particles ? sim.particles->rate_scale : 1.0f;
            float speed_scale = sim.particles ? sim.particles->speed_scale : 1.0f;
            if (sim.particles) {
                const auto& driven_particles = reactive_particle_scales
                                                   ? *reactive_particle_scales
                                                   : frame.reactive_particle_scales;
                if (const auto dp = driven_particles.find(occurrence);
                    dp != driven_particles.end()) {
                    rate_scale = std::clamp(dp->second.rate_scale, 0.0f, 16.0f);
                    speed_scale = std::clamp(dp->second.speed_scale, 0.0f, 16.0f);
                }
            }
            const auto particles =
                particle_step(sim, occurrence, transforms, next.spawn, substeps, rate_scale);
            if (particles && impulses.count != 0 && sim.config.pointer_brush)
                impulses = particle_impulses(
                    impulses,
                    sim.config.pointer_brush->interaction_bounds.value_or(Rect{0, 0, 1, 1}),
                    in_world_stage(frame, occurrence), particles->transform);
            const auto seed = sim.cell->seed;
            requests.push_back(SimulationStepRequest{
                .target = sim.cell->lease,
                .substeps = substeps,
                .bind = [config, uniforms, textures, base_step, seed, impulses, pointer, particles,
                         speed_scale, &renderer](const SimulationSubstep& substep) {
                    const std::uint64_t step_index = base_step + substep.index;
                    SimulationStepProgramRequest request{
                        .material = MaterialId(config.material.material.text()),
                        .uniforms = uniforms,
                        .textures = textures,
                        .delta_seconds = speed_scale / static_cast<float>(config.fixed_fps),
                        .time_seconds = static_cast<float>(static_cast<double>(step_index) /
                                                           static_cast<double>(config.fixed_fps)),
                        .step_index = step_index,
                        .seed = seed,
                        .local_pointer = pointer.position,
                        .local_pointer_state = pointer.state,
                    };
                    if (particles)
                        request.particles = particles->at(substep.index);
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
            // Bursts requested while this frame was in flight stay pending.
            const auto pending_bursts =
                entry.cell->spawn.pending_bursts -
                std::min(entry.cell->spawn.pending_bursts, entry.consumed_bursts);
            entry.cell->spawn = entry.spawn;
            entry.cell->spawn.pending_bursts = pending_bursts;
            if (entry.consumed_impulses)
                entry.cell->impulses = {};
        }
        if (committed_step)
            committed_step();
    };
    return renderer.step_simulations(requests, std::move(resolved));
}

bool request_particle_burst(const RealizedStageFrame& frame, core::StageOccurrenceId node,
                            std::optional<std::uint32_t> count)
{
    const auto found = frame.simulations.find(node);
    if (found == frame.simulations.end() || !found->second.particles || !found->second.cell)
        return false;
    const auto& emitter = found->second.particles->emitter;
    const auto amount = count.value_or(emitter.burst_count.value_or(emitter.max_particles));
    if (amount < 1 || amount > emitter.max_particles)
        return false;
    found->second.cell->spawn.pending_bursts += amount;
    return true;
}

} // namespace noveltea::stage_detail
