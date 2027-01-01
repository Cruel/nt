#include "noveltea/core/deferred_video.hpp"
#include "noveltea/stage_transition.hpp"
#include "stage_realizers.hpp"

#include "noveltea/presentation/presentation_operation_requests.hpp"
#include "noveltea/render/material_parameter_value.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <numbers>
#include <tuple>

namespace noveltea {
namespace {

core::Diagnostic diagnostic(std::string code, std::string message)
{
    return {.code = std::move(code), .message = std::move(message)};
}

std::optional<Color> parse_transition_color(std::string_view text)
{
    if ((text.size() != 7 && text.size() != 9) || text.front() != '#')
        return std::nullopt;
    unsigned rgba = 0;
    const auto result = std::from_chars(text.data() + 1, text.data() + text.size(), rgba, 16);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size())
        return std::nullopt;
    if (text.size() == 7)
        rgba = (rgba << 8) | 255;
    return Color::from_rgba8(rgba >> 24, (rgba >> 16) & 255, (rgba >> 8) & 255, rgba & 255);
}

animation::TweenEasing easing(core::PresentationEasing value)
{
    switch (value) {
    case core::PresentationEasing::EaseIn:
        return animation::TweenEasing::QuadraticIn;
    case core::PresentationEasing::EaseOut:
        return animation::TweenEasing::QuadraticOut;
    case core::PresentationEasing::EaseInOut:
        return animation::TweenEasing::QuadraticInOut;
    case core::PresentationEasing::Linear:
        return animation::TweenEasing::Linear;
    }
    return animation::TweenEasing::Linear;
}

ShaderUniformValue interpolate_uniform(const ShaderUniformValue& source,
                                       const ShaderUniformValue& target, float t)
{
    return std::visit(
        [&](const auto& from) -> ShaderUniformValue {
            using T = std::decay_t<decltype(from)>;
            const auto* to = std::get_if<T>(&target);
            if (!to)
                return target;
            if constexpr (std::is_same_v<T, float>)
                return std::lerp(from, *to, t);
            else if constexpr (std::is_same_v<T, int>)
                return static_cast<int>(
                    std::lround(std::lerp(static_cast<double>(from), static_cast<double>(*to), t)));
            else if constexpr (std::is_same_v<T, ShaderColor>)
                return ShaderColor{std::lerp(from.r, to->r, t), std::lerp(from.g, to->g, t),
                                   std::lerp(from.b, to->b, t), std::lerp(from.a, to->a, t)};
            else if constexpr (std::is_same_v<T, std::array<float, 2>> ||
                               std::is_same_v<T, std::array<float, 3>> ||
                               std::is_same_v<T, std::array<float, 4>>) {
                auto value = from;
                for (std::size_t i = 0; i < value.size(); ++i)
                    value[i] = std::lerp(from[i], (*to)[i], t);
                return value;
            } else
                return t < 1 ? source : target;
        },
        source);
}

std::optional<core::compiled::MaterialParameterValue>
literal_parameter(const StageSpriteResource& sprite, std::string_view name)
{
    if (!sprite.visual.material)
        return std::nullopt;
    const auto& parameters = sprite.visual.material->parameters;
    const auto parameter =
        std::ranges::find_if(parameters, [&](const auto& value) { return value.name == name; });
    if (parameter == parameters.end())
        return std::nullopt;
    if (const auto* literal =
            std::get_if<core::compiled::MaterialApplicationLiteralSource>(&parameter->source))
        return literal->value;
    return std::nullopt;
}

const core::MountedStage* mounted(const RealizedStageFrame& frame, const core::StageMountKey& key)
{
    const auto found = std::ranges::find_if(frame.snapshot->stages,
                                            [&](const auto& stage) { return stage.key == key; });
    return found == frame.snapshot->stages.end() ? nullptr : &*found;
}

const core::MountedStageNode* node(const core::MountedStage& stage, core::StageOccurrenceId id)
{
    const auto found = std::ranges::find_if(
        stage.nodes, [&](const auto& value) { return value.occurrence == id; });
    return found == stage.nodes.end() ? nullptr : &*found;
}

const core::MountedStageNode* operation_node(const RealizedStageFrame& frame,
                                             const core::MountedStage& stage,
                                             const core::StageNodeOperationTarget& target)
{
    core::StageNodeKey key{target.mount.value_or(stage.key), target.address};
    if (const auto alias = frame.snapshot->operation_aliases.find(key);
        alias != frame.snapshot->operation_aliases.end())
        key = alias->second;
    if (key.mount != stage.key)
        return nullptr;
    const auto found =
        std::ranges::find_if(stage.nodes, [&](const auto& value) { return value.key == key; });
    return found == stage.nodes.end() ? nullptr : &*found;
}

std::pair<const core::MountedStage*, const core::MountedStageNode*>
find_operation_node(const RealizedStageFrame& frame, const core::StageNodeOperationTarget& target)
{
    for (const auto& stage : frame.snapshot->stages)
        if (const auto* found = operation_node(frame, stage, target))
            return {&stage, found};
    return {};
}

// The committed pose with ambient replace tracks: what a Node shows without any finite operation.
std::optional<core::Transform> underlying_transform(const core::MountedStageNode& node,
                                                    const core::StageDesiredState& desired,
                                                    const core::StageEvaluationSamples& samples)
{
    const auto saved = desired.find(node.key);
    const auto ambient = samples.motion_replace.find(node.occurrence);
    const auto evaluated = core::evaluate_transform(
        core::committed_transform(
            node, saved == desired.end() ? core::TransformOverride{} : saved->second, samples),
        {}, ambient == samples.motion_replace.end() ? core::TransformOverride{} : ambient->second,
        {}, {}, {}, core::identity_matrix);
    return evaluated ? std::optional{evaluated->local} : std::nullopt;
}

bool owns_input(const core::MountedStageNode& mount, const std::string& name, std::uint64_t serial)
{
    const auto latest = mount.composition_input_writes.find(name);
    return latest != mount.composition_input_writes.end() && latest->second == serial;
}

bool descendant(const core::MountedStage& stage, core::StageOccurrenceId id,
                const core::MountedStageNode* root)
{
    if (!root)
        return false;
    for (auto* value = node(stage, id); value;
         value = value->parent ? node(stage, *value->parent) : nullptr)
        if (value->occurrence == root->occurrence)
            return true;
    return false;
}

core::Diagnostic turned_clip_diagnostic()
{
    return diagnostic("spatial.clip_requires_isolation",
                      "This animation would turn a child clip away from the axes. Flatten the "
                      "clipped node and give it bounds.");
}

bool camera_turns_clip(const RealizedStageFrame& frame)
{
    return std::ranges::any_of(frame.outputs, [&](const auto& output) {
        const auto* stage = mounted(frame, output.geometry.stage);
        return stage && core::rotates_canvas_clip(*stage, output.geometry.camera);
    });
}

bool slide_turns_clip(const RealizedStageFrame& source, const RealizedStageFrame& target,
                      const core::StageNodeOperationTarget& operation)
{
    const auto rotation = [&](const RealizedStageFrame& frame) -> std::optional<core::Quaternion> {
        for (const auto& stage : frame.snapshot->stages) {
            const auto* moved = operation_node(frame, stage, operation);
            if (!moved || !core::rotates_canvas_clip(stage, moved->occurrence))
                continue;
            if (const auto evaluated = core::evaluate_stage(stage, frame.snapshot->desired, {}, {}))
                for (const auto& pose : evaluated.value())
                    if (pose.occurrence == moved->occurrence)
                        return pose.transform.local.rotation;
        }
        return std::nullopt;
    };
    const auto from = rotation(source), to = rotation(target);
    return from && to && *from != *to;
}

// A slide changes the root placement/visibility only. Compare the mounted
// subtree even when one endpoint is hidden, before admitting any operation.
bool slide_compatible(const core::MountedStage& source, const core::MountedStageNode& from,
                      const core::MountedStage& target, const core::MountedStageNode& to)
{
    std::size_t matched = 0;
    for (const auto& before : source.nodes) {
        if (!descendant(source, before.occurrence, &from))
            continue;
        const auto after = std::ranges::find_if(target.nodes, [&](const auto& candidate) {
            return candidate.key.address == before.key.address &&
                   descendant(target, candidate.occurrence, &to);
        });
        if (after == target.nodes.end())
            return false;
        const bool root = before.occurrence == from.occurrence;
        if (before.canvas != after->canvas || before.attachments != after->attachments ||
            before.canvas_bounds != after->canvas_bounds || before.flatten != after->flatten ||
            before.flatten_bounds != after->flatten_bounds ||
            before.grid_mesh != after->grid_mesh ||
            before.flatten_material != after->flatten_material ||
            (!root && (before.authored_transform != after->authored_transform ||
                       before.visible != after->visible)))
            return false;
        ++matched;
    }
    return matched ==
           static_cast<std::size_t>(std::ranges::count_if(target.nodes, [&](const auto& candidate) {
               return descendant(target, candidate.occurrence, &to);
           }));
}

const RealizedStageOutput* matching_output(const RealizedStageFrame& frame,
                                           const RealizedStageOutput& output)
{
    const auto found = std::ranges::find_if(frame.outputs, [&](const auto& candidate) {
        return candidate.geometry.stage == output.geometry.stage &&
               candidate.geometry.camera == output.geometry.camera &&
               candidate.geometry.viewport == output.geometry.viewport &&
               candidate.surface_id == output.surface_id;
    });
    return found == frame.outputs.end() ? nullptr : &*found;
}

struct Draw {
    core::CanvasSpriteDraw sprite;
    QuadCommand command;
    std::size_t order;
};

std::vector<Draw> draws(const RealizedStageOutput& output)
{
    std::vector<Draw> result;
    const auto& commands = output.batch.commands();
    const auto& sprites = output.geometry.sprites;
    result.reserve(std::min(commands.size(), sprites.size()));
    for (std::size_t index = 0; index < commands.size() && index < sprites.size(); ++index) {
        auto sprite = sprites[index];
        if (commands[index].affine_corners)
            sprite.corners = *commands[index].affine_corners;
        result.push_back({std::move(sprite), commands[index], index});
    }
    return result;
}

void set_corners(Draw& draw, const std::array<Vec2, 4>& corners)
{
    if (draw.command.text && draw.sprite.text) {
        const auto& b = draw.sprite.visual.bounds;
        auto& matrix = draw.command.text->transform;
        // Transition corners can carry an offscreen endpoint into view.
        // Disable stale culling for disposable corner interpolation.
        draw.command.text->culled = false;
        matrix[0] = (corners[1].x - corners[0].x) / b.width;
        matrix[1] = (corners[1].y - corners[0].y) / b.width;
        matrix[4] = (corners[3].x - corners[0].x) / b.height;
        matrix[5] = (corners[3].y - corners[0].y) / b.height;
        matrix[12] = corners[0].x - matrix[0] * b.x - matrix[4] * b.y;
        matrix[13] = corners[0].y - matrix[1] * b.x - matrix[5] * b.y;
    }
    if (draw.command.particles && draw.sprite.particles) {
        const auto& b = draw.sprite.visual.bounds;
        auto matrix = core::identity_matrix;
        matrix[0] = (corners[1].x - corners[0].x) / b.width;
        matrix[1] = (corners[1].y - corners[0].y) / b.width;
        matrix[4] = (corners[3].x - corners[0].x) / b.height;
        matrix[5] = (corners[3].y - corners[0].y) / b.height;
        matrix[12] = corners[0].x - matrix[0] * b.x - matrix[4] * b.y;
        matrix[13] = corners[0].y - matrix[1] * b.x - matrix[5] * b.y;
        stage_detail::place_canvas_particles(*draw.command.particles, matrix,
                                             draw.command.particles->simulation);
    }
    draw.sprite.corners = corners;
    draw.command.affine_corners = corners;
    draw.command.rect = {corners[0].x, corners[0].y,
                         std::hypot(corners[1].x - corners[0].x, corners[1].y - corners[0].y),
                         std::hypot(corners[3].x - corners[0].x, corners[3].y - corners[0].y)};
}

std::array<Vec2, 4> interpolate(const std::array<Vec2, 4>& from, const std::array<Vec2, 4>& to,
                                float progress)
{
    auto result = from;
    for (std::size_t i = 0; i < result.size(); ++i)
        result[i] = {std::lerp(from[i].x, to[i].x, progress),
                     std::lerp(from[i].y, to[i].y, progress)};
    return result;
}

std::array<Vec2, 4> offscreen(const std::array<Vec2, 4>& corners, Rect viewport)
{
    auto result = corners;
    const auto [left, right] = std::ranges::minmax_element(corners, {}, &Vec2::x);
    const float center = (left->x + right->x) * 0.5f;
    const float offset = center < viewport.x + viewport.width * 0.5f
                             ? viewport.x - right->x
                             : viewport.x + viewport.width - left->x;
    for (auto& corner : result)
        corner.x += offset;
    return result;
}

core::compiled::CameraView interpolate_camera(const core::compiled::CameraView& a,
                                              const core::compiled::CameraView& b, float t)
{
    return {{std::lerp(a.center.x, b.center.x, t), std::lerp(a.center.y, b.center.y, t)},
            std::lerp(a.zoom, b.zoom, t),
            std::lerp(a.rotation_degrees, b.rotation_degrees, t)};
}

core::TransformOverride interpolate_transform(const core::Transform& from,
                                              const core::Transform& to, float t)
{
    const auto lerp = [t](Vec3 a, Vec3 b) {
        return Vec3{std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t), std::lerp(a.z, b.z, t)};
    };
    return {.position = lerp(from.position, to.position),
            .rotation = core::slerp(from.rotation, to.rotation, t),
            .scale = lerp(from.scale, to.scale),
            .pivot = lerp(from.pivot, to.pivot),
            .billboard = std::nullopt};
}

core::Result<void, core::Diagnostics> sample_world_camera(const RealizedStageFrame& frame,
                                                          const core::MountedStage& stage,
                                                          RealizedStageOutput::World& output,
                                                          const core::StageViewOverride& view)
{
    using Result = core::Result<void, core::Diagnostics>;
    const Rect target = std::holds_alternative<core::SurfaceOutput>(output.definition.target)
                            ? output.geometry.viewport
                            : Rect{0, 0, frame.viewport.width, frame.viewport.height};
    auto geometry =
        core::evaluate_world_output(stage, output.definition, target, frame.snapshot->desired,
                                    frame.ambient_samples.eval, &view);
    if (!geometry)
        return Result::failure(std::move(geometry).error());

    auto& batch = std::get<WorldMeshBatch>(output.pass.content);
    const auto key = [](const core::WorldDraw& draw) {
        const auto* part = std::get_if<core::WorldModelPrimitive>(&draw.attachment);
        return std::tuple{draw.node, draw.attachment_index, part ? part->node : 0u,
                          part ? part->primitive : 0u};
    };
    std::map<decltype(key(std::declval<core::WorldDraw>())), std::size_t> previous_order;
    for (std::size_t index = 0; index < output.geometry.draws.size(); ++index) {
        const auto& draw = output.geometry.draws[index];
        previous_order.emplace(key(draw), index);
    }
    WorldMeshBatch sampled{
        geometry.value().matrices, {}, geometry.value().lighting, geometry.value().tone_mapping};
    sampled.shadow_stage = batch.shadow_stage;
    sampled.shadow_revision = batch.shadow_revision;
    sampled.retain_mtoon_clock(batch);
    for (const auto& draw : geometry.value().draws) {
        const auto previous = previous_order.find(key(draw));
        if (previous == previous_order.end() || previous->second >= batch.commands.size())
            return Result::failure({diagnostic("stage.transition_world_draw_missing",
                                               "Camera sample has no retained mesh command")});
        auto command = batch.commands[previous->second];
        command.world = draw.world;
        if (command.text) {
            const auto& text = std::get<core::StageText>(draw.attachment);
            auto logical_to_world = core::identity_matrix;
            logical_to_world[0] = static_cast<float>(1 / text.pixels_per_meter);
            logical_to_world[5] = -logical_to_world[0];
            command.text->transform = core::multiply(draw.world, logical_to_world);
            command.text->culled = draw.text_culled;
        }
        if (command.particles)
            stage_detail::place_world_particles(*command.particles, draw,
                                                geometry.value().projection,
                                                geometry.value().camera_world);
        sampled.commands.push_back(std::move(command));
    }
    output.geometry = std::move(geometry).value();
    batch = std::move(sampled);
    return Result::success();
}

const core::StageOutputSnapshot* output_definition(const RealizedStageFrame& frame,
                                                   const RealizedStageOutput& output)
{
    if (const auto* found = stage_detail::output_definition(
            *frame.snapshot, output, {0, 0, frame.viewport.width, frame.viewport.height}))
        return found;
    const auto fallback = std::ranges::find_if(frame.snapshot->outputs, [&](const auto& item) {
        return item.stage == output.geometry.stage && item.camera == output.geometry.camera;
    });
    return fallback == frame.snapshot->outputs.end() ? nullptr : &*fallback;
}

core::StageViewOverride realized_view(const RealizedStageOutput& output)
{
    return output.world
               ? core::StageViewOverride{output.world->geometry.projection,
                                         output.world->geometry.camera_world}
               : core::StageViewOverride{output.geometry.projection, output.geometry.camera_world};
}

core::Result<core::StageViewOverride, core::Diagnostics>
camera_view_override(core::Canvas2D projection, const core::compiled::CameraView& view)
{
    using Result = core::Result<core::StageViewOverride, core::Diagnostics>;
    projection.zoom = static_cast<float>(view.zoom);
    core::Transform transform;
    transform.position =
        Vec3{static_cast<float>(view.center.x) - projection.reference_size.width / 2,
             static_cast<float>(view.center.y) - projection.reference_size.height / 2, 0};
    transform.rotation = core::euler_yxz_degrees({0, 0, static_cast<float>(view.rotation_degrees)});
    const auto world = core::local_matrix(transform);
    if (!world)
        return Result::failure({diagnostic("stage.transition_camera_invalid",
                                           "Sampled Canvas Camera pose is invalid")});
    // The pose is in Stage world coordinates, not the camera's local parent
    // coordinates. Use the same evaluated-view seam as focused preview.
    return Result::success(core::StageViewOverride{projection, *world});
}

// Re-evaluate the camera feature against the same retained Stage graph; the
// renderer receives exact affine geometry (including zpos/zzoom), not an
// interpolation of unrelated axis-aligned legacy rectangles.
core::Result<core::CanvasStageOutputFrame, core::Diagnostics>
camera_geometry(const RealizedStageFrame& frame, const RealizedStageOutput& output,
                const core::StageViewOverride& sampled)
{
    using Result = core::Result<core::CanvasStageOutputFrame, core::Diagnostics>;
    const auto* original = mounted(frame, output.geometry.stage);
    if (!original)
        return Result::failure({diagnostic("stage.transition_camera_missing",
                                           "Camera output lost its mounted Stage")});
    const auto* definition = output_definition(frame, output);
    if (!definition)
        return Result::failure(
            {diagnostic("stage.transition_camera_missing", "Camera output definition is missing")});
    const Rect target_rect = output.surface_id
                                 ? output.geometry.viewport
                                 : Rect{0, 0, frame.viewport.width, frame.viewport.height};
    return core::evaluate_canvas_output(*original, *definition, target_rect,
                                        frame.snapshot->desired, frame.ambient_samples.eval,
                                        &sampled);
}

void apply_commit_source_desired(const core::MountedStage& current_stage,
                                 const RealizedStageFrame* source_frame,
                                 core::StageOccurrenceId binding_node,
                                 core::MotionTrackRefKind track_kind,
                                 const core::MotionTrackSampleView& sample, std::uint64_t serial,
                                 core::StageDesiredState& effective_desired,
                                 core::StageEvaluationSamples& evaluation)
{
    auto& model_inputs = evaluation.model_pose_inputs;
    for (const auto& [channel_ptr, ch_sample] : sample.channels) {
        const auto& channel = *channel_ptr;
        if (ch_sample.space != core::MotionSpace::Local)
            continue;
        if (channel.property != core::MotionProperty::Position &&
            channel.property != core::MotionProperty::Rotation &&
            channel.property != core::MotionProperty::Scale &&
            channel.property != core::MotionProperty::Pivot &&
            channel.property != core::MotionProperty::ModelMorphWeight &&
            channel.property != core::MotionProperty::CompositionInput &&
            !core::is_attachment_motion_property(channel.property))
            continue;
        const auto occ = stage_detail::resolve_motion_target_occurrence(current_stage, binding_node,
                                                                        track_kind, channel.target);
        if (!occ)
            continue;
        const auto* current_node = node(current_stage, *occ);
        // Restoring a lane that a direct write took over would undo the newer value.
        if (!current_node || core::motion_channel_superseded(current_stage, *occ, channel, serial))
            continue;
        if (channel.property == core::MotionProperty::CompositionInput) {
            const auto* previous =
                source_frame ? core::mounted_stage_node(*source_frame->snapshot, current_node->key)
                             : nullptr;
            if (!previous)
                continue;
            if (const auto source = previous->composition_inputs.find(channel.parameter);
                source != previous->composition_inputs.end())
                evaluation.input_motion[*occ][channel.parameter].source =
                    core::input_motion_value(source->second);
            continue;
        }
        if (channel.property == core::MotionProperty::StageParameter) {
            const auto* previous =
                source_frame ? core::mounted_stage_node(*source_frame->snapshot, current_node->key)
                             : nullptr;
            auto& desired = evaluation.parameter_source_desired
                                .try_emplace(*occ, current_node->desired_parameters)
                                .first->second;
            const auto source = previous ? previous->desired_parameters.find(channel.parameter)
                                         : core::StageParameterOverride::const_iterator{};
            if (previous && source != previous->desired_parameters.end())
                desired.insert_or_assign(channel.parameter, source->second);
            else
                desired.erase(channel.parameter);
            continue;
        }
        if (core::is_light_motion_property(channel.property)) {
            const auto* previous =
                source_frame ? core::mounted_stage_node(*source_frame->snapshot, current_node->key)
                             : nullptr;
            const auto source = previous ? previous->desired_light : core::LightOverride{};
            auto& desired =
                evaluation.light_source_desired.try_emplace(*occ, current_node->desired_light)
                    .first->second;
            using P = core::MotionProperty;
            switch (channel.property) {
            case P::LightColor:
                desired.color = source.color;
                break;
            case P::LightGroundColor:
                desired.ground_color = source.ground_color;
                break;
            case P::LightIntensity:
                desired.intensity = source.intensity;
                break;
            case P::LightRange:
                desired.range = source.range;
                break;
            case P::LightInnerConeAngle:
                desired.inner_cone_angle_deg = source.inner_cone_angle_deg;
                break;
            case P::LightOuterConeAngle:
                desired.outer_cone_angle_deg = source.outer_cone_angle_deg;
                // An outer-angle commit may also have clamped the inner angle.
                desired.inner_cone_angle_deg = source.inner_cone_angle_deg;
                break;
            default:
                break;
            }
            continue;
        }
        if (channel.model_node) {
            const auto current = model_inputs.find(*occ);
            if (current == model_inputs.end())
                continue;
            auto pose = std::make_shared<core::ModelPoseInputs>(*current->second);
            if (channel.property == core::MotionProperty::ModelMorphWeight) {
                pose->morph_weights.erase(*channel.model_node);
                if (source_frame) {
                    const auto found =
                        source_frame->snapshot->model_playback.find(current_node->key);
                    if (found != source_frame->snapshot->model_playback.end()) {
                        const auto& weights = found->second.morph_weights();
                        if (const auto entry = weights.find(*channel.model_node);
                            entry != weights.end())
                            pose->morph_weights.insert_or_assign(entry->first, entry->second);
                    }
                }
                current->second = std::move(pose);
                continue;
            }
            const auto* model = [&]() -> const core::Model* {
                for (const auto& attachment : current_node->attachments)
                    if (const auto* found = std::get_if<core::Model>(&attachment))
                        return found;
                return nullptr;
            }();
            const auto index =
                model ? model->resolve_writable_node(*channel.model_node) : std::nullopt;
            if (!index)
                continue;
            // The target revision already contains the durable terminal write.
            // Restore only this animated channel's predecessor policy before
            // sampling the finite effect, so additive writes are not doubled.
            const auto restore_channel = [&](core::ModelNodeOverride& dst,
                                             const core::ModelNodeOverride& src) {
                auto normalize = [](core::ModelNodeOverride value) {
                    if (value.additive) {
                        value.additive_delta = value.transform;
                        value.transform = {};
                        value.additive = false;
                    }
                    return value;
                };
                dst = normalize(dst);
                const auto source = normalize(src);
                if (channel.property == core::MotionProperty::Position) {
                    dst.transform.position = source.transform.position;
                    dst.additive_delta.position = source.additive_delta.position;
                } else if (channel.property == core::MotionProperty::Rotation) {
                    dst.transform.rotation = source.transform.rotation;
                    dst.additive_delta.rotation = source.additive_delta.rotation;
                } else if (channel.property == core::MotionProperty::Scale) {
                    dst.transform.scale = source.transform.scale;
                    dst.additive_delta.scale = source.additive_delta.scale;
                }
            };
            core::ModelNodeOverride previous;
            if (source_frame) {
                const auto found = source_frame->snapshot->model_playback.find(current_node->key);
                if (found != source_frame->snapshot->model_playback.end())
                    if (const auto entry = found->second.overrides().find(*index);
                        entry != found->second.overrides().end())
                        previous = entry->second;
            }
            auto& desired = pose->desired[*index];
            restore_channel(desired, previous);
            if (desired.transform == core::TransformOverride{} &&
                desired.additive_delta == core::TransformOverride{})
                pose->desired.erase(*index);
            current->second = std::move(pose);
            continue;
        }
        const auto* previous =
            source_frame ? core::mounted_stage_node(*source_frame->snapshot, current_node->key)
                         : nullptr;
        if (previous && channel.property == core::MotionProperty::Position)
            evaluation.inherited_offset_source.insert_or_assign(*occ,
                                                                previous->inherited_camera_offset);
        core::TransformOverride source;
        if (source_frame)
            if (const auto found = source_frame->snapshot->desired.find(current_node->key);
                found != source_frame->snapshot->desired.end())
                source = found->second;
        // Only the animated channel returns. Another writer may own the rest of the override.
        auto& target = effective_desired[current_node->key];
        if (channel.property == core::MotionProperty::Position)
            target.position = source.position;
        else if (channel.property == core::MotionProperty::Rotation)
            target.rotation = source.rotation;
        else if (channel.property == core::MotionProperty::Scale)
            target.scale = source.scale;
        else
            target.pivot = source.pivot;
        if (target == core::TransformOverride{})
            effective_desired.erase(current_node->key);
    }
}

std::vector<Draw> rebuild_canvas_items(const RealizedStageFrame& frame,
                                       const RealizedStageOutput& output,
                                       const core::CanvasStageOutputFrame& geometry,
                                       const std::optional<core::RuntimeClockUpdate>& clock,
                                       const StageMotionNodeSamples& samples,
                                       core::StageMaterialReadback* readback = nullptr)
{
    std::vector<Draw> result;
    result.reserve(geometry.sprites.size());
    core::Diagnostics ignored;
    for (const auto& draw : geometry.sprites) {
        if (draw.text) {
            const auto found = frame.texts.find({draw.node, draw.attachment_index});
            if (found != frame.texts.end())
                result.push_back({draw,
                                  stage_detail::canvas_text(draw, found->second, clock, &samples),
                                  result.size()});
            continue;
        }
        if (draw.particles) {
            result.push_back(
                {draw, stage_detail::canvas_particles(draw, output, &samples), result.size()});
            continue;
        }
        const auto found = frame.sprites.find({draw.node, draw.attachment_index});
        if (found == frame.sprites.end())
            continue;
        auto sprite = found->second;
        auto command = stage_detail::canvas_sprite(draw, sprite, geometry, frame.viewport, clock,
                                                   ignored, false, &samples, readback);
        stage_detail::bind_stage_surface(command, draw.visual.surface, output);
        if (draw.emission)
            command.emission = stage_detail::emission_draw(output, draw.node, *draw.emission);
        if (draw.visual_mask)
            stage_detail::mask_canvas_draw(
                command, output, draw.node, *draw.visual_mask, draw.visual.bounds,
                sprite.resource.video_content_rect.value_or(Rect{0, 0, 1, 1}));
        if (draw.deformation) {
            const auto fit = sprite.resource.video_content_rect.value_or(Rect{0, 0, 1, 1});
            command.deformation = stage_detail::deformation_draw(
                output, draw.node, *draw.deformation,
                {draw.visual.bounds.width * fit.width, draw.visual.bounds.height * fit.height},
                false, &samples);
        }
        auto sprite_draw = draw;
        if (command.affine_corners)
            sprite_draw.corners = *command.affine_corners;
        result.push_back({std::move(sprite_draw), std::move(command), result.size()});
    }
    return result;
}

void rebuild(RealizedStageOutput& output, std::vector<Draw> items)
{
    std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
        return std::tie(a.sprite.canvas.plane, a.sprite.canvas.painter_order, a.order) <
               std::tie(b.sprite.canvas.plane, b.sprite.canvas.painter_order, b.order);
    });
    output.geometry.sprites.clear();
    output.batch.clear();
    for (auto& item : items) {
        output.geometry.sprites.push_back(std::move(item.sprite));
        output.batch.draw(std::move(item.command));
    }
}

} // namespace

animation::TweenService& StageTransitionBackend::clock(core::LayoutClockDomain domain) noexcept
{
    return domain == core::LayoutClockDomain::Gameplay ? m_gameplay : m_unscaled;
}
const animation::TweenService&
StageTransitionBackend::clock(core::LayoutClockDomain domain) const noexcept
{
    return domain == core::LayoutClockDomain::Gameplay ? m_gameplay : m_unscaled;
}
float StageTransitionBackend::progress(const Active& active) const noexcept
{
    const auto sample = clock(active.common.clock).sample(active.tween);
    return sample ? sample->value : 1.0f;
}

core::Result<StageTransitionBackend::RoomCameraEffect, core::Diagnostics>
StageTransitionBackend::prepare_room_camera(const RealizedStageFrame& source,
                                            const RealizedStageFrame& target,
                                            const core::WholeStageFiniteEffect& effect) const
{
    using Result = core::Result<RoomCameraEffect, core::Diagnostics>;
    auto selection =
        core::resolve_retained_room_camera(*source.snapshot, *target.snapshot, effect.camera_stage);
    if (!selection)
        return Result::failure(std::move(selection).error());
    const auto endpoint = [&](const RealizedStageFrame& frame,
                              core::StageOccurrenceId camera) -> const RealizedStageOutput* {
        const auto found = std::ranges::find_if(frame.outputs, [&](const auto& output) {
            return !output.surface_id && output.geometry.stage == selection.value().stage &&
                   output.geometry.camera == camera;
        });
        return found == frame.outputs.end() ? nullptr : &*found;
    };
    const auto* from = endpoint(source, selection.value().source_camera);
    const auto* to = endpoint(target, selection.value().target_camera);
    if (!from || !to)
        return Result::failure({diagnostic("room_navigation.camera_output_missing",
                                           "Retained primary Camera has no realized output")});
    const auto view = [](const RealizedStageOutput& output) -> core::StageViewOverride {
        if (output.world)
            return {output.world->geometry.projection, output.world->geometry.camera_world};
        return {output.geometry.projection, output.geometry.camera_world};
    };
    auto displayed = active_selection_view(source, *from);
    if (!displayed)
        return Result::failure(std::move(displayed).error());
    // A Camera Selection blend that the navigation interrupts hands over its current view.
    const auto start = displayed.value().value_or(view(*from));
    const auto source_pose = core::camera_world_pose(start.world);
    const auto target_pose = core::camera_world_pose(view(*to).world);
    if (source_pose && target_pose && source_pose->rotation != target_pose->rotation)
        if (const auto* stage = mounted(target, to->geometry.stage);
            stage && core::rotates_canvas_clip(*stage, to->geometry.camera))
            return Result::failure({turned_clip_diagnostic()});
    RoomCameraEffect prepared{selection.value(), to->authored_index, start};
    if (!core::camera_world_pose(prepared.source.world) ||
        !core::camera_world_pose(view(*to).world))
        return Result::failure({diagnostic("room_navigation.camera_pose_invalid",
                                           "Retained Camera has an invalid world pose")});
    if (effect.kind == core::compiled::TransitionKind::CameraTrack) {
        const auto found = effect.camera_track
                               ? target.snapshot->motion_tracks.find(*effect.camera_track)
                               : target.snapshot->motion_tracks.end();
        if (found == target.snapshot->motion_tracks.end())
            return Result::failure(
                {diagnostic("room_navigation.camera_track_missing",
                            "Camera Track is not available in the target snapshot")});
        auto valid = core::validate_room_camera_track(found->second);
        if (!valid)
            return Result::failure(std::move(valid).error());
        auto track = core::prepare_motion_track(found->second);
        if (!track)
            return Result::failure(std::move(track).error());
        prepared.track.emplace(std::move(track).value());
        prepared.track_duration_ms =
            static_cast<double>(found->second.duration_ms) / found->second.playback_rate;
    }
    auto initial =
        room_camera_sample(target, realized_view(*to), target.ambient_samples, prepared, 0);
    if (!initial)
        return Result::failure(std::move(initial).error());
    return Result::success(std::move(prepared));
}

core::Result<core::StageViewOverride, core::Diagnostics> StageTransitionBackend::room_camera_sample(
    const RealizedStageFrame& frame, const core::StageViewOverride& target,
    const StageMotionNodeSamples& ambient, const RoomCameraEffect& effect, float t) const
{
    using Result = core::Result<core::StageViewOverride, core::Diagnostics>;
    if (t >= 1)
        return Result::success(target);
    if (effect.track) {
        const auto* stage = mounted(frame, effect.selection.stage);
        if (!stage)
            return Result::failure({diagnostic("room_navigation.camera_stage_not_retained",
                                               "Camera Track target Stage is no longer mounted")});
        const auto camera = effect.selection.target_camera;
        auto samples = ambient;
        // The transition owns the Camera, including channels the Track does not
        // animate. Ancestor and non-Camera ambient motion remains live.
        samples.eval.motion_replace.erase(camera);
        samples.eval.motion_additive.erase(camera);
        samples.eval.disposable.erase(camera);
        samples.eval.finite.erase(camera);
        samples.eval.controllers.erase(camera);
        auto sample = effect.track->sample_at(effect.track_duration_ms * t);
        if (!sample)
            return Result::failure(std::move(sample).error());
        stage_detail::accumulate_motion_track_sample(
            *stage, camera, core::MotionTrackRefKind::Record, sample.value(), true, samples);
        core::resolve_stage_input_motion(*stage, samples);
        auto evaluated = core::evaluate_stage(*stage, frame.snapshot->desired, samples.eval);
        if (!evaluated)
            return Result::failure(std::move(evaluated).error());
        const auto pose =
            std::ranges::find(evaluated.value(), camera, &core::EvaluatedStageNode::occurrence);
        if (pose == evaluated.value().end())
            return Result::failure({diagnostic("room_navigation.camera_pose_invalid",
                                               "Camera Track lost its Camera node")});
        return Result::success({target.projection, pose->transform.world});
    }
    if (t <= 0)
        return Result::success(effect.source);
    const auto from = core::camera_world_pose(effect.source.world);
    const auto to = core::camera_world_pose(target.world);
    const auto projection =
        core::interpolate_camera_projection(effect.source.projection, target.projection, t);
    if (from && to && projection) {
        auto pose = core::evaluate_transform(*from, {}, interpolate_transform(*from, *to, t), {});
        if (pose)
            return Result::success({*projection, pose->world});
    }
    return Result::failure({diagnostic("room_navigation.camera_pose_invalid",
                                       "Retained Camera blend could not sample compatible poses")});
}

bool StageTransitionBackend::room_camera_owns(const RoomCameraEffect& effect,
                                              const RealizedStageOutput& output) noexcept
{
    if (output.surface_id || effect.selection.stage != output.geometry.stage)
        return false;
    // A selection made during the navigation changes only where it lands.
    const auto& projection = output.world ? output.world->geometry.projection
                                          : core::CameraProjection{output.geometry.projection};
    return effect.selection.target_camera == output.geometry.camera ||
           (effect.output == output.authored_index &&
            effect.source.projection.index() == projection.index());
}

bool StageTransitionBackend::blends_output(const CameraSelectionBlend& blend,
                                           const RealizedStageOutput& output) noexcept
{
    return blend.target.mount == output.geometry.stage &&
           blend.target.output == output.authored_index && blend.camera == output.geometry.camera;
}

core::Result<core::StageViewOverride, core::Diagnostics>
StageTransitionBackend::neutral_camera_view(const RealizedStageFrame& frame,
                                            const RealizedStageOutput& output,
                                            StageMotionNodeSamples samples,
                                            const core::StageDesiredState& desired)
{
    using Result = core::Result<core::StageViewOverride, core::Diagnostics>;
    const auto* stage = mounted(frame, output.geometry.stage);
    const auto definition = std::ranges::find_if(frame.snapshot->outputs, [&](const auto& item) {
        return item.stage == output.geometry.stage && item.authored_index == output.authored_index;
    });
    if (stage && definition != frame.snapshot->outputs.end()) {
        samples.eval.controllers.clear();
        samples.eval.disposable.clear();
        core::resolve_stage_input_motion(*stage, samples);
        const auto evaluated = core::evaluate_stage(*stage, desired, samples.eval);
        if (!evaluated)
            return Result::failure(evaluated.error());
        const auto camera = std::ranges::find(evaluated.value(), definition->camera,
                                              &core::EvaluatedStageNode::occurrence);
        if (camera != evaluated.value().end())
            if (auto lens = core::sample_camera_lens(*stage, *definition, samples.eval,
                                                     camera->transform.world))
                return Result::success({lens->projection, lens->world});
    }
    return Result::failure({diagnostic("spatial.invalid_camera_selection",
                                       "A Camera Selection blend lost its Camera")});
}

core::Result<core::StageViewOverride, core::Diagnostics>
StageTransitionBackend::camera_selection_sample(const CameraSelectionBlend& blend,
                                                const core::StageViewOverride& live, float t)
{
    using Result = core::Result<core::StageViewOverride, core::Diagnostics>;
    if (t >= 1)
        return Result::success(live);
    if (t <= 0)
        return Result::success(blend.source);
    const auto from = core::camera_world_pose(blend.source.world);
    const auto to = core::camera_world_pose(live.world);
    const auto projection =
        core::interpolate_camera_projection(blend.source.projection, live.projection, t);
    if (from && to && projection)
        if (const auto pose =
                core::evaluate_transform(*from, {}, interpolate_transform(*from, *to, t), {}))
            return Result::success({*projection, pose->world});
    return Result::failure({diagnostic("spatial.camera_blend_pose_invalid",
                                       "A Camera Selection blend has an invalid Camera pose")});
}

core::Result<std::optional<core::StageViewOverride>, core::Diagnostics>
StageTransitionBackend::active_selection_view(const RealizedStageFrame& frame,
                                              const RealizedStageOutput& output) const
{
    using Result = core::Result<std::optional<core::StageViewOverride>, core::Diagnostics>;
    const auto found = std::ranges::find_if(m_active, [&](const auto& active) {
        const auto* blend = std::get_if<CameraSelectionBlend>(&active.effect);
        return blend && blends_output(*blend, output);
    });
    const auto* stage = found == m_active.end() ? nullptr : mounted(frame, output.geometry.stage);
    if (!stage)
        return Result::success(std::nullopt);
    auto samples = frame.ambient_samples;
    auto desired = frame.snapshot->desired;
    for (const auto& active : m_active)
        if (auto sampled = accumulate_finite(frame, *stage, active, samples, desired); !sampled)
            return Result::failure(std::move(sampled).error());
    const auto live = neutral_camera_view(frame, output, std::move(samples), desired);
    if (!live)
        return Result::failure(live.error());
    auto view = camera_selection_sample(std::get<CameraSelectionBlend>(found->effect), live.value(),
                                        progress(*found));
    if (!view)
        return Result::failure(std::move(view).error());
    return Result::success(std::move(view).value());
}

core::Result<core::StageViewOverride, core::Diagnostics>
StageTransitionBackend::displayed_camera_view(const RealizedStageFrame& frame,
                                              const RealizedStageOutput& output) const
{
    using Result = core::Result<core::StageViewOverride, core::Diagnostics>;
    auto blended = active_selection_view(frame, output);
    if (!blended)
        return Result::failure(std::move(blended).error());
    if (blended.value())
        return Result::success(std::move(*blended.value()));
    if (!output.world)
        for (const auto& active : m_active)
            if (const auto* pan = std::get_if<CameraBlend>(&active.effect))
                return camera_view_override(
                    output.geometry.projection,
                    interpolate_camera(pan->source, pan->target, progress(active)));
    auto samples = frame.ambient_samples;
    auto desired = frame.snapshot->desired;
    if (const auto* stage = mounted(frame, output.geometry.stage))
        for (const auto& active : m_active)
            if (auto sampled = accumulate_finite(frame, *stage, active, samples, desired); !sampled)
                return Result::failure(std::move(sampled).error());
    return neutral_camera_view(frame, output, std::move(samples), desired);
}

core::Result<StageTransitionBackend::PreparedCameraSelection, core::Diagnostics>
StageTransitionBackend::prepare_camera_selection(
    const RealizedStageFrame& source, const RealizedStageFrame& target,
    const core::StageOutputOperationTarget& selected) const
{
    using Result = core::Result<PreparedCameraSelection, core::Diagnostics>;
    const auto realized = [&](const RealizedStageFrame& frame) -> const RealizedStageOutput* {
        const auto found = std::ranges::find_if(frame.outputs, [&](const auto& output) {
            return output.geometry.stage == selected.mount &&
                   output.authored_index == selected.output;
        });
        return found == frame.outputs.end() ? nullptr : &*found;
    };
    const auto* before = realized(source);
    const auto* after = realized(target);
    // Nothing shows this output, or a Room navigation already moves it.
    if (!before || !after || std::ranges::any_of(m_active, [&](const auto& active) {
            const auto* room = std::get_if<RoomCameraEffect>(&active.effect);
            return room && room_camera_owns(*room, *after);
        }))
        return Result::success({});
    auto from = displayed_camera_view(source, *before);
    if (!from)
        return Result::failure(std::move(from).error());

    auto samples = target.ambient_samples;
    auto desired = target.snapshot->desired;
    const auto* stage = mounted(target, selected.mount);
    if (stage)
        for (const auto& active : m_active)
            if (auto sampled = accumulate_finite(target, *stage, active, samples, desired);
                !sampled)
                return Result::failure(std::move(sampled).error());
    const auto to = neutral_camera_view(target, *after, std::move(samples), desired);
    if (!to)
        return Result::failure(to.error());
    if (from.value().projection.index() != to.value().projection.index()) {
        auto advisory = diagnostic("spatial.camera_blend_projection_incompatible",
                                   "A Camera Selection cannot blend between perspective and "
                                   "orthographic Cameras, so it cuts");
        advisory.severity = core::ErrorSeverity::Warning;
        return Result::success({.advisory = std::move(advisory)});
    }
    const auto from_pose = core::camera_world_pose(from.value().world);
    const auto to_pose = core::camera_world_pose(to.value().world);
    if (!from_pose || !to_pose)
        return Result::failure({diagnostic("spatial.camera_blend_pose_invalid",
                                           "A Camera Selection blend has an invalid Camera pose")});
    const auto turned = [&] {
        // Opposite quaternions are one orientation.
        const auto &a = from_pose->rotation, &b = to_pose->rotation;
        return std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w) < 1 - 1e-6f;
    };
    if (turned() && core::rotates_canvas_clip(*stage, after->geometry.camera))
        return Result::failure({turned_clip_diagnostic()});
    if (from.value().world == to.value().world && from.value().projection == to.value().projection)
        return Result::success({});
    return Result::success(
        {.blend = CameraSelectionBlend{selected, after->geometry.camera, std::move(from).value()}});
}

core::Result<std::optional<core::StageViewOverride>, core::Diagnostics>
StageTransitionBackend::canvas_camera_effect(const core::MountedStage& stage,
                                             core::StageOccurrenceId camera_node,
                                             const core::Canvas2D& projection,
                                             const core::Mat4& world, const Active& active,
                                             bool blended) const
{
    using Result = core::Result<std::optional<core::StageViewOverride>, core::Diagnostics>;
    const float t = progress(active);
    std::optional<core::compiled::CameraView> view;
    const core::compiled::CameraView base{{projection.reference_size.width / 2.0 + world[12],
                                           projection.reference_size.height / 2.0 + world[13]},
                                          projection.zoom,
                                          std::atan2(world[1], world[0]) * 180.0 /
                                              std::numbers::pi};
    if (const auto* blend = std::get_if<CameraBlend>(&active.effect)) {
        // The Camera Selection blend already started from this view.
        if (blended)
            return Result::success(std::nullopt);
        view = interpolate_camera(blend->source, blend->target, t);
    } else {
        const auto envelope = std::sin(std::numbers::pi_v<double> * t);
        if (const auto* focus = std::get_if<CameraFocus>(&active.effect)) {
            auto focused = base;
            focused.center = {focus->bounds.x + focus->bounds.width * 0.5,
                              focus->bounds.y + focus->bounds.height * 0.5};
            focused.zoom = std::min(projection.reference_size.width / focus->bounds.width,
                                    projection.reference_size.height / focus->bounds.height);
            view = interpolate_camera(base, focused, static_cast<float>(envelope));
        } else if (const auto* shake = std::get_if<CameraShake>(&active.effect)) {
            view = base;
            const auto phase = 2 * std::numbers::pi_v<double> * shake->frequency_hz *
                               std::chrono::duration<double>(active.common.duration).count() * t;
            view->center.x += shake->amplitude.x * std::sin(phase) * envelope;
            view->center.y += shake->amplitude.y * std::cos(phase) * envelope;
        } else if (const auto* punch = std::get_if<CameraPunch>(&active.effect)) {
            view = base;
            view->center.x -= punch->translation.x * envelope;
            view->center.y -= punch->translation.y * envelope;
            view->zoom = std::max(0.001, view->zoom + punch->zoom_delta * envelope);
            view->rotation_degrees += punch->rotation_degrees * envelope;
        }
    }
    if (!view)
        return Result::success(std::nullopt);
    if (const auto* camera = node(stage, camera_node))
        for (const auto& attachment : camera->attachments)
            if (const auto* lens = std::get_if<core::Camera>(&attachment);
                lens && lens->canvas_containment) {
                const core::compiled::WorldPresentationSpace space{
                    .size = {projection.reference_size.width, projection.reference_size.height},
                    .bounds = lens->canvas_containment,
                    .edge_policy = core::compiled::WorldPresentationEdgePolicy::Contain,
                    .views = {}};
                *view = core::resolve_canvas_camera_view(space, *view);
            }
    auto sampled = camera_view_override(projection, *view);
    if (!sampled)
        return Result::failure(std::move(sampled).error());
    return Result::success(std::move(sampled).value());
}

const RealizedStageOutput*
StageTransitionBackend::realized_output(const core::StageOutputSnapshot& output) const
{
    const auto* frame = m_stages.frame();
    if (!frame)
        return nullptr;
    const auto found = std::ranges::find_if(frame->outputs, [&](const auto& item) {
        return item.geometry.stage == output.stage && item.authored_index == output.authored_index;
    });
    return found == frame->outputs.end() ? nullptr : &*found;
}

bool StageTransitionBackend::animates_view(const core::StageOutputSnapshot& output) const
{
    if (m_active.empty())
        return false;
    const auto* realized = realized_output(output);
    return realized && std::ranges::any_of(m_active, [&](const auto& active) {
               if (const auto* room = std::get_if<RoomCameraEffect>(&active.effect))
                   return room_camera_owns(*room, *realized);
               if (const auto* blend = std::get_if<CameraSelectionBlend>(&active.effect))
                   return blends_output(*blend, *realized);
               return !realized->world && (std::holds_alternative<CameraBlend>(active.effect) ||
                                           std::holds_alternative<CameraFocus>(active.effect) ||
                                           std::holds_alternative<CameraShake>(active.effect) ||
                                           std::holds_alternative<CameraPunch>(active.effect));
           });
}

// Follows the precedence of compose(): Room navigation, then a selection blend with any Canvas
// emphasis over it.
std::optional<core::StageViewOverride>
StageTransitionBackend::logical_view(const core::StageOutputSnapshot& output,
                                     const core::StageViewOverride& live,
                                     const core::StageEvaluationSamples& samples) const
{
    const auto* frame = m_stages.frame();
    const auto* realized = realized_output(output);
    const auto* stage = realized ? mounted(*frame, output.stage) : nullptr;
    if (!stage)
        return std::nullopt;
    StageMotionNodeSamples logical;
    logical.eval = samples;
    std::optional<core::StageViewOverride> view;
    for (const auto& active : m_active)
        if (const auto* room = std::get_if<RoomCameraEffect>(&active.effect);
            room && room_camera_owns(*room, *realized)) {
            auto sampled = room_camera_sample(*frame, live, logical, *room, progress(active));
            if (!sampled)
                return std::nullopt;
            view = std::move(sampled).value();
        }
    if (view)
        return view;
    for (const auto& active : m_active)
        if (const auto* blend = std::get_if<CameraSelectionBlend>(&active.effect);
            blend && blends_output(*blend, *realized)) {
            const auto neutral =
                neutral_camera_view(*frame, *realized, logical, frame->snapshot->desired);
            auto sampled = neutral
                               ? camera_selection_sample(*blend, neutral.value(), progress(active))
                               : neutral;
            if (!sampled)
                return std::nullopt;
            view = std::move(sampled).value();
            break;
        }
    const bool blended = view.has_value();
    if (!view)
        view = live;
    for (const auto& active : m_active) {
        const auto* canvas = std::get_if<core::Canvas2D>(&view->projection);
        if (!canvas)
            break;
        auto sampled =
            canvas_camera_effect(*stage, output.camera, *canvas, view->world, active, blended);
        if (!sampled)
            return std::nullopt;
        if (sampled.value())
            view = std::move(*sampled.value());
    }
    return view;
}

std::optional<core::StageEvaluationSamples> StageTransitionBackend::logical_samples() const
{
    const auto moves = [](const Active& active) {
        return std::holds_alternative<CompositionInputEase>(active.effect) ||
               std::holds_alternative<DirectTransformEase>(active.effect) ||
               std::holds_alternative<StageMotionEffect>(active.effect);
    };
    const auto* frame = m_stages.frame();
    if (!frame || std::ranges::none_of(m_active, moves))
        return std::nullopt;
    auto samples = frame->ambient_samples;
    auto desired = frame->snapshot->desired;
    bool changed = false;
    for (const auto& stage : frame->snapshot->stages) {
        bool matched = false;
        for (const auto& active : m_active) {
            const auto sampled = accumulate_finite(*frame, stage, active, samples, desired);
            // The draw of this frame reports the failure.
            if (!sampled)
                return std::nullopt;
            matched |= sampled.value();
        }
        if (!matched)
            continue;
        changed = true;
        core::resolve_stage_input_motion(stage, samples);
        // Readers keep the published desired state. Carry the restored commit predecessors, which
        // stand in until their channel starts, in the finite layer.
        const core::TransformOverride none;
        for (const auto& item : stage.nodes) {
            const auto source = desired.find(item.key);
            const auto published = frame->snapshot->desired.find(item.key);
            const auto& before = source == desired.end() ? none : source->second;
            const auto& after =
                published == frame->snapshot->desired.end() ? none : published->second;
            if (before == after)
                continue;
            const auto committed = core::committed_transform(item, before, samples.eval);
            const auto replaced = samples.eval.motion_replace.find(item.occurrence);
            const auto& beneath =
                replaced == samples.eval.motion_replace.end() ? none : replaced->second;
            auto& finite = samples.eval.finite[item.occurrence];
            if (before.position != after.position && !finite.position && !beneath.position)
                finite.position = committed.position;
            if (before.rotation != after.rotation && !finite.rotation && !beneath.rotation)
                finite.rotation = committed.rotation;
            if (before.scale != after.scale && !finite.scale && !beneath.scale)
                finite.scale = committed.scale;
            if (before.pivot != after.pivot && !finite.pivot && !beneath.pivot)
                finite.pivot = committed.pivot;
        }
    }
    return changed ? std::optional{std::move(samples.eval)} : std::nullopt;
}

core::Result<void, core::Diagnostics>
StageTransitionBackend::apply_room_camera_sample(const RealizedStageFrame& frame,
                                                 RealizedStageOutput& output,
                                                 const core::StageViewOverride& view) const
{
    using Result = core::Result<void, core::Diagnostics>;
    if (output.world) {
        const auto* stage = mounted(frame, output.geometry.stage);
        if (!stage)
            return Result::failure({diagnostic("room_navigation.camera_stage_not_retained",
                                               "Retained Camera output lost its Stage")});
        return sample_world_camera(frame, *stage, *output.world, view);
    }
    auto geometry = camera_geometry(frame, output, view);
    if (!geometry)
        return Result::failure(std::move(geometry).error());
    if (output.material_readback)
        output.material_readback->clear();
    auto items = rebuild_canvas_items(
        frame, output, geometry.value(), m_stages.m_clock, frame.ambient_samples,
        output.material_readback ? &*output.material_readback : nullptr);
    output.geometry = std::move(geometry).value();
    rebuild(output, std::move(items));
    stage_detail::sample_output_postprocess(frame, output, m_stages.m_clock);
    output.input_transforms_sampled = output.geometry.admits_input;
    return Result::success();
}

bool StageTransitionBackend::accumulate_input_ease(const RealizedStageFrame& frame,
                                                   const core::MountedStage& stage,
                                                   const CompositionInputEase& ease,
                                                   double progress, StageMotionNodeSamples& samples)
{
    const auto* mount = operation_node(frame, stage, ease.target);
    if (!mount)
        return false;
    bool changed = false;
    for (const auto& [name, input] : ease.inputs) {
        if (!input.from || !owns_input(*mount, name, input.serial))
            continue;
        changed = true;
        auto& layers = samples.eval.input_motion[mount->occurrence][name];
        layers.finite.reset();
        layers.ease = core::StageInputMotion::Ease{*input.from, input.to, progress};
    }
    return changed;
}

bool StageTransitionBackend::replaced(const Active& active) const
{
    const auto revision = m_stages.revision();
    const auto* frame = revision ? m_stages.frame(*revision) : nullptr;
    if (!frame)
        return false;
    const auto check = [&](const core::StageNodeOperationTarget& target, const auto& taken_over) {
        for (const auto& stage : frame->snapshot->stages)
            if (const auto* bound = operation_node(*frame, stage, target))
                return static_cast<bool>(taken_over(stage, *bound));
        return false;
    };
    if (const auto* ease = std::get_if<CompositionInputEase>(&active.effect))
        return check(ease->target, [&](const auto&, const auto& mount) {
            return std::ranges::none_of(ease->inputs, [&](const auto& item) {
                return owns_input(mount, item.first, item.second.serial);
            });
        });
    if (const auto* ease = std::get_if<DirectTransformEase>(&active.effect))
        return check(ease->target, [&](const auto&, const auto& bound) {
            const auto lost = [&](core::StageNodeChannel channel) {
                return bound.channel_writes.superseded(channel, ease->write.serial,
                                                       core::StageChannelWriter::Direct);
            };
            return std::ranges::all_of(ease->write.set, lost) &&
                   std::ranges::all_of(ease->write.clear, lost);
        });
    if (const auto* blend = std::get_if<CameraSelectionBlend>(&active.effect)) {
        const auto output = std::ranges::find_if(frame->outputs, [&](const auto& candidate) {
            return candidate.geometry.stage == blend->target.mount &&
                   candidate.authored_index == blend->target.output;
        });
        return output == frame->outputs.end() || !blends_output(*blend, *output) ||
               std::ranges::any_of(m_active, [&](const auto& other) {
                   const auto* room = std::get_if<RoomCameraEffect>(&other.effect);
                   return room && room_camera_owns(*room, *output);
               });
    }
    const auto* motion = std::get_if<StageMotionEffect>(&active.effect);
    // A marker-only track has no channel to lose.
    if (!motion || motion->channels.empty())
        return false;
    return check(motion->target, [&](const auto& stage, const auto& bound) {
        return std::ranges::all_of(motion->channels, [&](const auto& channel) {
            const auto occurrence = core::resolve_motion_target_occurrence(
                stage, bound.occurrence, motion->track_kind, channel.target);
            return occurrence &&
                   core::motion_channel_superseded(stage, *occurrence, channel, motion->serial);
        });
    });
}

void StageTransitionBackend::retire_replaced()
{
    std::erase_if(m_active, [&](const Active& active) {
        if (!replaced(active))
            return false;
        (void)clock(active.common.clock).cancel(active.tween);
        acknowledge(active.metadata,
                    std::holds_alternative<CompositionInputEase>(active.effect)
                        ? core::BackendOperationFact{core::BackendOperationCompleted{}}
                        : core::BackendOperationFact{core::BackendOperationReplaced{}});
        return true;
    });
}

core::Result<bool, core::Diagnostics> StageTransitionBackend::accumulate_stage_motion(
    const RealizedStageFrame& frame, const core::MountedStage& stage,
    const StageMotionEffect& motion, core::PresentationSnapshotRevision source, double progress,
    StageMotionNodeSamples& samples, core::StageDesiredState& desired) const
{
    using Result = core::Result<bool, core::Diagnostics>;
    const auto* bound = operation_node(frame, stage, motion.target);
    if (!bound)
        return Result::success(false);
    const double end_ms =
        static_cast<double>(motion.track.duration_ms) / motion.track.playback_rate;
    if (motion.persistence == core::compiled::StageMotionPersistence::Commit) {
        // Restore even channels whose first segment has not begun.
        // The target revision already contains their terminal values.
        auto terminal = motion.prepared.sample_at(end_ms);
        if (!terminal)
            return Result::failure(std::move(terminal).error());
        apply_commit_source_desired(stage, m_stages.frame(source), bound->occurrence,
                                    motion.track_kind, terminal.value(), motion.serial, desired,
                                    samples.eval);
    }
    auto sampled = motion.prepared.sample_at(end_ms * progress);
    if (!sampled)
        return Result::failure(std::move(sampled).error());
    stage_detail::accumulate_motion_track_sample(stage, bound->occurrence, motion.track_kind,
                                                 sampled.value(), true, samples, motion.serial);
    samples.eval.finite_motion_libraries.insert(motion.clip_libraries.begin(),
                                                motion.clip_libraries.end());
    return Result::success(true);
}

core::Result<bool, core::Diagnostics> StageTransitionBackend::accumulate_transform_ease(
    const RealizedStageFrame& frame, const core::MountedStage& stage,
    const DirectTransformEase& ease, float progress, StageMotionNodeSamples& samples,
    const core::StageDesiredState& desired)
{
    using Result = core::Result<bool, core::Diagnostics>;
    const auto* bound = ease.from ? operation_node(frame, stage, ease.target) : nullptr;
    if (!bound)
        return Result::success(false);
    const auto owns = [&](core::StageNodeChannel channel) {
        return ease.write.names(channel) &&
               !bound->channel_writes.superseded(channel, ease.write.serial,
                                                 core::StageChannelWriter::Direct);
    };
    const auto& from = *ease.from;
    auto to = ease.to;
    // A cleared channel lands on the live value underneath.
    if (!ease.write.clear.empty()) {
        const auto beneath = underlying_transform(*bound, desired, samples.eval);
        if (!beneath)
            return Result::failure({diagnostic("spatial.invalid_transform",
                                               "An eased Stage Node has an invalid transform")});
        if (ease.write.clear.contains(core::StageNodeChannel::Position))
            to.position = beneath->position;
        if (ease.write.clear.contains(core::StageNodeChannel::Rotation))
            to.rotation = beneath->rotation;
        if (ease.write.clear.contains(core::StageNodeChannel::Scale))
            to.scale = beneath->scale;
    }
    const auto eased = interpolate_transform(from, to, progress);
    core::TransformOverride owned;
    if (owns(core::StageNodeChannel::Position))
        owned.position = eased.position;
    if (owns(core::StageNodeChannel::Rotation))
        owned.rotation = eased.rotation;
    if (owns(core::StageNodeChannel::Scale))
        owned.scale = eased.scale;
    bool lens_changed = false;
    if (ease.from_lens && owns(core::StageNodeChannel::Lens))
        if (const auto* camera = core::stage_camera(bound->attachments)) {
            auto lens = core::camera_lens(camera->projection);
            if (lens.kind == ease.from_lens->kind) {
                lens.value = std::lerp(ease.from_lens->value, lens.value, progress);
                samples.eval.lens_finite.insert_or_assign(bound->occurrence, lens);
                lens_changed = true;
            }
        }
    if (owned == core::TransformOverride{})
        return Result::success(lens_changed);
    // No channel names the pivot, but a request can still replace it.
    if (from.pivot != to.pivot)
        owned.pivot = eased.pivot;
    auto& finite = samples.eval.finite[bound->occurrence];
    if (owned.position)
        finite.position = owned.position;
    if (owned.rotation)
        finite.rotation = owned.rotation;
    if (owned.scale)
        finite.scale = owned.scale;
    if (owned.pivot)
        finite.pivot = owned.pivot;
    return Result::success(true);
}

core::Result<bool, core::Diagnostics> StageTransitionBackend::accumulate_finite(
    const RealizedStageFrame& frame, const core::MountedStage& stage, const Active& active,
    StageMotionNodeSamples& samples, core::StageDesiredState& desired) const
{
    if (const auto* ease = std::get_if<CompositionInputEase>(&active.effect))
        return core::Result<bool, core::Diagnostics>::success(
            accumulate_input_ease(frame, stage, *ease, progress(active), samples));
    if (const auto* ease = std::get_if<DirectTransformEase>(&active.effect))
        return accumulate_transform_ease(frame, stage, *ease, progress(active), samples, desired);
    if (const auto* motion = std::get_if<StageMotionEffect>(&active.effect))
        return accumulate_stage_motion(frame, stage, *motion, active.common.revisions.source,
                                       progress(active), samples, desired);
    return core::Result<bool, core::Diagnostics>::success(false);
}

core::Result<StageTransitionBackend::DirectTransformEase, core::Diagnostics>
StageTransitionBackend::prepare_transform_ease(const RealizedStageFrame& source,
                                               const RealizedStageFrame& target,
                                               const core::StageNodeOperationTarget& target_node,
                                               const core::StageDirectWrite& write) const
{
    using Result = core::Result<DirectTransformEase, core::Diagnostics>;
    const auto [target_stage, bound] = find_operation_node(target, target_node);
    if (!bound)
        return Result::failure({diagnostic("stage.transition_node_missing",
                                           "Direct transform ease has no mounted Stage Node")});
    const auto invalid = [] {
        return Result::failure({diagnostic("spatial.invalid_transform",
                                           "An eased Stage Node has an invalid transform")});
    };
    DirectTransformEase effect{target_node, write};
    const auto committed = target.snapshot->desired.find(bound->key);
    effect.to = core::committed_transform(
        *bound,
        committed == target.snapshot->desired.end() ? core::TransformOverride{} : committed->second,
        target.ambient_samples.eval);
    const auto [source_stage, previous] = find_operation_node(source, target_node);
    // Without a predecessor picture there is no displayed pose to ease from.
    if (!previous)
        return Result::success(std::move(effect));

    // The finite layer alone: ambient additive tracks, Controllers and Reactive Drivers keep
    // playing over the ease. A finite additive track stays in, because this write takes it over.
    auto samples = source.ambient_samples;
    samples.eval.motion_additive.clear();
    auto desired = source.snapshot->desired;
    for (const auto& active : m_active)
        if (auto sampled = accumulate_finite(source, *source_stage, active, samples, desired);
            !sampled)
            return Result::failure(std::move(sampled).error());
    const auto override = [](const auto& layer, core::StageOccurrenceId node) {
        const auto found = layer.find(node);
        return found == layer.end() ? core::TransformOverride{} : found->second;
    };
    const auto beneath = underlying_transform(*previous, desired, samples.eval);
    const auto displayed =
        beneath
            ? core::evaluate_transform(*beneath, {}, {},
                                       override(samples.eval.finite, previous->occurrence),
                                       override(samples.eval.motion_additive, previous->occurrence),
                                       {}, core::identity_matrix)
            : std::nullopt;
    if (!displayed)
        return invalid();
    effect.from = displayed->local;
    if (write.names(core::StageNodeChannel::Lens))
        if (const auto* camera = core::stage_camera(previous->attachments)) {
            const auto eased = samples.eval.lens_finite.find(previous->occurrence);
            effect.from_lens = eased == samples.eval.lens_finite.end()
                                   ? core::camera_lens(camera->projection)
                                   : eased->second;
        }

    auto landing = effect.to;
    if (!write.clear.empty()) {
        const auto live =
            underlying_transform(*bound, target.snapshot->desired, target.ambient_samples.eval);
        if (!live)
            return invalid();
        if (write.clear.contains(core::StageNodeChannel::Rotation))
            landing.rotation = live->rotation;
        if (write.clear.contains(core::StageNodeChannel::Scale))
            landing.scale = live->scale;
    }
    if (auto valid = core::validate_stage_transform_ease(*target_stage, bound->occurrence,
                                                         *effect.from, landing, write);
        !valid)
        return Result::failure(std::move(valid).error());
    return Result::success(std::move(effect));
}

core::Result<StageTransitionBackend::CompositionInputEase, core::Diagnostics>
StageTransitionBackend::prepare_input_ease(const RealizedStageFrame& source,
                                           const RealizedStageFrame& target,
                                           const core::StageNodeOperationTarget& target_node,
                                           const core::CompositionInputEasing& easing) const
{
    using Result = core::Result<CompositionInputEase, core::Diagnostics>;
    const auto* mount = find_operation_node(target, target_node).second;
    if (!mount)
        return Result::failure({diagnostic("stage.transition_node_missing",
                                           "Composition Input easing has no mounted Stage Node")});
    CompositionInputEase effect{target_node};
    for (const auto& [name, input] : easing.inputs)
        effect.inputs[name].serial = input.serial;
    const auto [source_stage, previous] = find_operation_node(source, target_node);
    // Without a predecessor picture there is no displayed value to ease from.
    if (!previous)
        return Result::success(std::move(effect));

    auto samples = source.ambient_samples;
    auto desired = source.snapshot->desired;
    for (const auto& active : m_active)
        if (auto sampled = accumulate_finite(source, *source_stage, active, samples, desired);
            !sampled)
            return Result::failure(std::move(sampled).error());
    const auto animated = samples.eval.input_motion.find(previous->occurrence);
    for (const auto& [name, input] : easing.inputs) {
        const auto before = previous->composition_inputs.find(name);
        const auto after = mount->composition_inputs.find(name);
        if (before == previous->composition_inputs.end() ||
            after == mount->composition_inputs.end())
            continue;
        core::StageInputMotion layers;
        if (animated != samples.eval.input_motion.end())
            if (const auto found = animated->second.find(name); found != animated->second.end())
                layers = found->second;
        // Additive tracks keep playing over the easing.
        layers.additive.reset();
        const auto displayed = layers.apply(core::input_motion_value(before->second));
        auto& eased = effect.inputs[name];
        if (input.to)
            eased.to = core::input_motion_value(*input.to);
        // Easing toward the value that is already underneath would freeze its track.
        else if (displayed == layers.replace.value_or(core::input_motion_value(after->second)))
            continue;
        eased.from = displayed;
    }
    return Result::success(std::move(effect));
}

void StageTransitionBackend::acknowledge(const core::PresentationOperationMetadata& metadata,
                                         core::BackendOperationFact fact)
{
    m_acknowledgements.push_back(
        {metadata.operation, metadata.sequence, metadata.owner, std::move(fact)});
}

core::Result<void, core::Diagnostics>
StageTransitionBackend::realize(const core::CoordinatedOperationDelivery& delivery)
{
    auto realized = realize_with_admission(delivery, nullptr, nullptr, {});
    if (!realized)
        acknowledge(delivery.metadata,
                    core::BackendOperationFailed{core::PresentationFailureDomain::WorldPresentation,
                                                 std::move(realized).error().front()});
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> StageTransitionBackend::realize_candidate(
    const core::CoordinatedOperationDelivery& delivery, const RealizedStageFrame& target,
    const core::RuntimePresentationSnapshot& snapshot, const PublicationAdmission& admit)
{
    return realize_with_admission(delivery, &target, &snapshot, admit);
}

core::Result<void, core::Diagnostics> StageTransitionBackend::realize_candidate_group(
    const core::CoordinatedOperationDelivery& primary,
    std::span<const core::CoordinatedOperationDelivery> layouts, const RealizedStageFrame& target,
    const core::RuntimePresentationSnapshot& snapshot, const PublicationAdmission& admit)
{
    using Result = core::Result<void, core::Diagnostics>;
    std::vector<Active> prepared;
    if (layouts.empty())
        return realize_candidate(primary, target, snapshot, admit);
    const auto* main = std::get_if<core::FinitePresentationOperation>(&primary.operation);
    if (!main)
        return Result::failure({diagnostic("stage.invalid_layout_operation_group",
                                           "Grouped fades require a finite primary operation")});
    prepared.reserve(layouts.size());
    const auto discard = [&] {
        for (const auto& active : prepared)
            (void)clock(active.common.clock).cancel(active.tween);
    };
    for (const auto& delivery : layouts) {
        const auto* operation = std::get_if<core::FinitePresentationOperation>(&delivery.operation);
        const auto* layout =
            operation ? std::get_if<core::LayoutFiniteEffect>(&operation->effect) : nullptr;
        if (!layout || operation->common.revisions != main->common.revisions ||
            operation->common.id == main->common.id ||
            std::ranges::any_of(prepared,
                                [&](const auto& active) {
                                    return active.common.id == operation->common.id ||
                                           active.target == core::operation_target(*operation);
                                }) ||
            core::operation_target(*main) == core::operation_target(*operation) ||
            operation->common.revisions.target != snapshot.revision ||
            !m_stages.frame(operation->common.revisions.source)) {
            discard();
            return Result::failure({diagnostic(
                "stage.invalid_layout_operation_group",
                "Grouped Layout fades require the exact candidate and retained predecessor")});
        }
        const auto& common = operation->common;
        auto started =
            clock(common.clock)
                .start_scalar({.from = 0,
                               .to = 1,
                               .duration = std::chrono::duration_cast<std::chrono::microseconds>(
                                   common.duration),
                               .easing = easing(common.easing)});
        if (!started) {
            discard();
            return Result::failure({started.error()});
        }
        prepared.push_back({delivery.metadata, common, core::operation_target(*operation),
                            layout->target, started.value()});
    }
    auto accepted = realize_candidate(primary, target, snapshot, admit);
    if (!accepted) {
        discard();
        return accepted;
    }
    // No earlier Layout animation is replaced until the entire publication
    // has been admitted. All prepared clocks share the primary's start tick.
    for (auto& active : prepared) {
        for (auto it = m_active.begin(); it != m_active.end();) {
            if (it->target == active.target) {
                (void)clock(it->common.clock).cancel(it->tween);
                it = m_active.erase(it);
            } else {
                ++it;
            }
        }
        acknowledge(active.metadata, core::BackendOperationRunning{});
        m_active.push_back(std::move(active));
    }
    return Result::success();
}

std::optional<StageTransitionBackend::Effect> StageTransitionBackend::prepare_material_blend(
    const RealizedStageFrame& source, const RealizedStageFrame& target,
    const core::MaterialParameterFiniteEffect& value) const
{
    const auto from = render_material_parameter_value(value.source_value);
    const auto to = render_material_parameter_value(value.target_value);
    if (!from || !to || from->index() != to->index())
        return std::nullopt;
    MaterialBlend blend{{}, value.target.parameter, *from, *to, std::nullopt};
    if (std::holds_alternative<core::MaterialWideMaterialOccurrence>(value.target.occurrence))
        blend.material_wide = value.target.material;
    const auto keys = core::stage_material_operation_nodes(*target.snapshot, value.target);
    for (const auto& key : keys) {
        const auto* stage = mounted(target, key.mount);
        if (!stage)
            continue;
        const auto selected =
            std::ranges::find_if(stage->nodes, [&](const auto& node) { return node.key == key; });
        if (selected == stage->nodes.end())
            continue;
        const auto matches_material = [&](const StageSpriteResource& sprite) {
            return sprite.visual.material &&
                   sprite.visual.material->material == value.target.material;
        };
        for (const auto& [sprite_key, sprite] : target.sprites) {
            if (sprite_key.node != selected->occurrence || !matches_material(sprite) ||
                literal_parameter(sprite, value.target.parameter) !=
                    std::optional<core::compiled::MaterialParameterValue>{value.target_value})
                continue;
            const auto before = source.sprites.find(sprite_key);
            // A more specific override can suppress an inherited
            // material-wide/definition update. Do not tween it.
            if (before != source.sprites.end() && matches_material(before->second) &&
                literal_parameter(before->second, value.target.parameter) ==
                    std::optional<core::compiled::MaterialParameterValue>{value.source_value})
                blend.sprites.push_back(sprite_key);
        }
    }
    return blend;
}

core::Result<void, core::Diagnostics> StageTransitionBackend::realize_with_admission(
    const core::CoordinatedOperationDelivery& delivery, const RealizedStageFrame* candidate,
    const core::RuntimePresentationSnapshot* snapshot, const PublicationAdmission& admit)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto reject = [&](std::string code, std::string message) {
        return Result::failure({diagnostic(std::move(code), std::move(message))});
    };
    if (std::ranges::any_of(m_active, [&](const auto& active) {
            return active.metadata.operation == delivery.metadata.operation;
        })) {
        if (admit) {
            auto admitted = admit();
            if (!admitted)
                return admitted;
        }
        acknowledge(delivery.metadata, core::BackendOperationRunning{});
        return Result::success();
    }
    const auto* request = std::get_if<core::FinitePresentationOperation>(&delivery.operation);
    if (!request)
        return reject("stage.operation_unsupported",
                      "Stage backend requires a finite visual operation");
    auto common = request->common;
    const auto* source = m_stages.frame(common.revisions.source);
    const auto* target = candidate ? candidate : m_stages.frame(common.revisions.target);
    if (snapshot && snapshot->revision != common.revisions.target)
        return reject("stage.transition_revision_mismatch",
                      "Finite operation does not name the candidate revision");
    if (!source || !target)
        return reject("stage.transition_revision_missing",
                      "Stage transition requires both exact retained revisions");
    auto domain = core::operation_target(*request);
    std::optional<core::Diagnostics> preparation_failure;
    std::optional<RoomCameraEffect> prepared_room_camera;
    std::optional<CameraSelectionBlend> prepared_selection;
    // The target revision already shows the result, so the operation starts and completes at once.
    const auto settle_cut = [&](std::optional<core::Diagnostic> advisory) {
        if (admit) {
            auto admitted = admit();
            if (!admitted)
                return admitted;
        }
        for (auto it = m_active.begin(); it != m_active.end();) {
            if (it->target == domain) {
                (void)clock(it->common.clock).cancel(it->tween);
                it = m_active.erase(it);
            } else {
                ++it;
            }
        }
        update_whole_stage();
        acknowledge(delivery.metadata, core::BackendOperationRunning{});
        acknowledge(delivery.metadata, core::BackendOperationCompleted{std::move(advisory)});
        return Result::success();
    };
    // A camera policy that cannot retain a compatible Stage is a Cut, not
    // cancellation or a failed Room switch. Admission remains transactional.
    if (const auto* whole = std::get_if<core::WholeStageFiniteEffect>(&request->effect);
        whole && core::compiled::is_room_camera_transition(whole->kind)) {
        auto prepared = prepare_room_camera(*source, *target, *whole);
        if (!prepared) {
            auto advisory = std::move(prepared).error().front();
            advisory.severity = core::ErrorSeverity::Warning;
            return settle_cut(std::move(advisory));
        }
        prepared_room_camera = std::move(prepared).value();
    }
    if (const auto* selection = std::get_if<core::CameraSelectionFiniteEffect>(&request->effect)) {
        auto prepared = prepare_camera_selection(*source, *target, selection->target);
        if (!prepared)
            return Result::failure(std::move(prepared).error());
        if (!prepared.value().blend)
            return settle_cut(std::move(prepared).value().advisory);
        prepared_selection = std::move(prepared).value().blend;
    }
    const auto prepare_effect = [&](const auto& value) -> std::optional<Effect> {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, core::WholeStageFiniteEffect>) {
            if (core::compiled::is_room_camera_transition(value.kind)) {
                return std::move(*prepared_room_camera);
            }
            if (value.kind == core::compiled::TransitionKind::Dissolve)
                return WholeStage{WorldTransitionVisualKind::Dissolve, {}};
            if (value.kind == core::compiled::TransitionKind::Material && value.material)
                return WholeStage{WorldTransitionVisualKind::Material, {}, value.material};
            if (value.kind != core::compiled::TransitionKind::Fade)
                return std::nullopt;
            if (const auto color = parse_transition_color(value.color.value_or("#000000")))
                return WholeStage{WorldTransitionVisualKind::Fade, *color};
            return std::nullopt;
        } else if constexpr (std::is_same_v<T, core::StageNodeBlendKind>) {
            const auto* selected = std::get_if<core::StageNodeOperationTarget>(&domain);
            if (!selected)
                return std::nullopt;
            if (value == core::StageNodeBlendKind::Slide &&
                slide_turns_clip(*source, *target, *selected)) {
                preparation_failure = core::Diagnostics{turned_clip_diagnostic()};
                return std::nullopt;
            }
            return NodeBlend{*selected, value == core::StageNodeBlendKind::Slide};
        } else if constexpr (std::is_same_v<T, core::StageDirectWrite>) {
            const auto& node = std::get<core::StageNodeFiniteEffect>(request->effect).target;
            auto ease = prepare_transform_ease(*source, *target, node, value);
            if (!ease) {
                preparation_failure = std::move(ease).error();
                return std::nullopt;
            }
            return std::move(ease).value();
        } else if constexpr (std::is_same_v<T, core::CameraViewBlend>) {
            if (value.source_view.rotation_degrees != value.target_view.rotation_degrees &&
                camera_turns_clip(*target)) {
                preparation_failure = core::Diagnostics{turned_clip_diagnostic()};
                return std::nullopt;
            }
            return CameraBlend{value.source_view, value.target_view};
        } else if constexpr (std::is_same_v<T, core::CameraFocusEffect>) {
            return CameraFocus{value.bounds};
        } else if constexpr (std::is_same_v<T, core::CameraShakeEffect>) {
            return CameraShake{value.amplitude, value.frequency_hz};
        } else if constexpr (std::is_same_v<T, core::CameraPunchEffect>) {
            if (value.rotation_degrees != 0 && camera_turns_clip(*target)) {
                preparation_failure = core::Diagnostics{turned_clip_diagnostic()};
                return std::nullopt;
            }
            return CameraPunch{value.translation, value.zoom_delta, value.rotation_degrees};
        } else if constexpr (std::is_same_v<T, core::CameraFlashEffect>) {
            if (const auto color = parse_transition_color(value.color))
                return CameraFlash{*color, value.opacity};
            return std::nullopt;
        } else if constexpr (std::is_same_v<T, core::LayoutFiniteEffect>) {
            return value.target;
        } else if constexpr (std::is_same_v<T, core::SpriteTrackPlayback>) {
            const auto* selected = std::get_if<core::StageNodeOperationTarget>(&domain);
            if (!selected || value.clip.has_value() == value.model.has_value())
                return std::nullopt;
            bool found = false;
            for (const auto& output : target->outputs) {
                const auto* stage = mounted(*target, output.geometry.stage);
                const auto* root = stage ? operation_node(*target, *stage, *selected) : nullptr;
                if (!root)
                    continue;
                if (value.model) {
                    if (!output.world)
                        continue;
                    const auto state = target->character_model_playbacks.find(root->occurrence);
                    if (state == target->character_model_playbacks.end())
                        continue;
                    const auto attachment =
                        std::ranges::find_if(root->attachments, [](const auto& item) {
                            const auto* model = std::get_if<core::Model>(&item);
                            return model && model->character && model->playback_catalog;
                        });
                    if (attachment == root->attachments.end())
                        return std::nullopt;
                    const auto& model = std::get<core::Model>(*attachment);
                    auto playback = state->second.playback;
                    if (!playback.play(model.effective_playback_catalog(),
                                       {.clip = value.model->clip,
                                        .layer = 4,
                                        .layer_settings =
                                            core::ModelLayerSettings{core::ModelLayerMode::Override,
                                                                     1, value.model->mask},
                                        .clip_asset = value.model->clip_asset},
                                       true))
                        return std::nullopt;
                    found = true;
                    continue;
                }
                for (const auto& sprite : output.geometry.sprites) {
                    if (!descendant(*stage, sprite.node, root))
                        continue;
                    found = true;
                    const auto resource =
                        target->sprites.find({sprite.node, sprite.attachment_index});
                    if (resource == target->sprites.end() ||
                        std::ranges::none_of(resource->second.tracks, [&](const auto& track) {
                            return track.id == value.clip->text();
                        }))
                        return std::nullopt;
                }
            }
            if (found)
                return SpriteTrackEffect{
                    *selected,   value.clip ? value.clip->text() : std::string{},
                    value.cues,  {},
                    value.model, value.audio_owner};
            return std::nullopt;
        } else if constexpr (std::is_same_v<T, core::RasterMotionPlayback>) {
            const auto* selected = std::get_if<core::StageNodeOperationTarget>(&domain);
            if (!selected)
                return std::nullopt;
            for (const auto& output : target->outputs) {
                const auto* stage = mounted(*target, output.geometry.stage);
                const auto* target_node =
                    stage ? operation_node(*target, *stage, *selected) : nullptr;
                if (!target_node)
                    continue;
                for (const auto& sprite : output.geometry.sprites) {
                    if (sprite.node != target_node->occurrence || !sprite.visual.source ||
                        !std::holds_alternative<core::compiled::AnimationVisual>(
                            *sprite.visual.source))
                        continue;
                    const auto* before_stage = mounted(*source, output.geometry.stage);
                    const auto* before_node =
                        before_stage ? operation_node(*source, *before_stage, *selected) : nullptr;
                    const auto before = before_node
                                            ? source->sprites.find({before_node->occurrence,
                                                                    sprite.attachment_index})
                                            : source->sprites.end();
                    const auto* before_animation =
                        before != source->sprites.end() && before->second.visual.source
                            ? std::get_if<core::compiled::AnimationVisual>(
                                  &*before->second.visual.source)
                            : nullptr;
                    const auto& after_animation =
                        std::get<core::compiled::AnimationVisual>(*sprite.visual.source);
                    if (value.target_motion) {
                        if (!before_animation ||
                            before_animation->animation != after_animation.animation ||
                            after_animation.motion != value.target_motion) {
                            preparation_failure = core::Diagnostics{diagnostic(
                                "presentation.transition_motion_target_mismatch",
                                "Transition Motion requires its durable target motion in the "
                                "exact target revision")};
                            return std::nullopt;
                        }
                    } else if (!before_animation || *before_animation != after_animation) {
                        preparation_failure = core::Diagnostics{diagnostic(
                            "presentation.play_motion_desired_state_changed",
                            "Play Motion requires unchanged underlying desired Animation Visual")};
                        return std::nullopt;
                    }
                    auto motion =
                        m_stages.prepare_motion(*target, {sprite.node, sprite.attachment_index},
                                                value.motion, value.playback);
                    if (!motion) {
                        preparation_failure = std::move(motion).error();
                        return std::nullopt;
                    }
                    if (common.duration == core::deferred_video_duration)
                        common.duration = motion.value().duration;
                    if (motion.value().duration != common.duration) {
                        preparation_failure = core::Diagnostics{
                            diagnostic("stage.motion_duration_mismatch",
                                       "Finite motion duration must match its prepared endpoint")};
                        return std::nullopt;
                    }
                    return std::move(motion).value();
                }
            }
            return std::nullopt;
        } else if constexpr (std::is_same_v<T, core::StageMotionTrackPlayback>) {
            const auto* selected = std::get_if<core::StageNodeOperationTarget>(&domain);
            if (!selected)
                return std::nullopt;
            if (value.track.loop != core::MotionTrackLoop::Once) {
                preparation_failure = core::Diagnostics{
                    diagnostic("stage.motion_invalid",
                               "Finite stage-motion requires a once-mode Motion Track")};
                return std::nullopt;
            }
            for (const auto& stage : target->snapshot->stages) {
                const auto* target_node = operation_node(*target, stage, *selected);
                if (!target_node)
                    continue;
                auto targets = stage_detail::validate_text_reveal_targets(
                    stage, target_node->occurrence, value.track_kind, value.track);
                if (!targets) {
                    preparation_failure = std::move(targets).error();
                    return std::nullopt;
                }
                auto checked = core::prepare_mounted_motion_track(stage, target_node->occurrence,
                                                                  value.track_kind, value.track);
                if (!checked) {
                    preparation_failure = std::move(checked).error();
                    return std::nullopt;
                }
                if (auto aligned = core::validate_canvas_clip_track(stage, target_node->occurrence,
                                                                    value.track_kind, value.track);
                    !aligned) {
                    preparation_failure = std::move(aligned).error();
                    return std::nullopt;
                }
                // Filter surfaces are admitted with the revision, never while a sample draws.
                const auto channels = core::motion_track_channels(value.track);
                if (!channels) {
                    preparation_failure = channels.error();
                    return std::nullopt;
                }
                if (value.persistence == core::compiled::StageMotionPersistence::Commit &&
                    std::ranges::any_of(channels.value(), [](const auto& channel) {
                        return core::is_avatar_motion_property(channel.property);
                    })) {
                    preparation_failure = core::Diagnostics{
                        diagnostic("motion.avatar_commit",
                                   "Avatar Motion Tracks require transient persistence.")};
                    return std::nullopt;
                }
                for (const auto& channel : channels.value()) {
                    if (channel.property != core::MotionProperty::StageParameter ||
                        channel.parameter != core::stage_blur_parameter)
                        continue;
                    const auto occurrence = core::resolve_motion_target_occurrence(
                        stage, target_node->occurrence, value.track_kind, channel.target);
                    for (const auto& output : target->outputs)
                        for (const auto& group : output.groups)
                            if (occurrence == group.node &&
                                group.blur_range.maximum < unbounded_stage_blur.maximum) {
                                preparation_failure = core::Diagnostics{
                                    diagnostic("stage.motion_blur_unreserved",
                                               "Blur motion needs a Stage revision that reserved "
                                               "its filter surfaces")};
                                return std::nullopt;
                            }
                }
                StageMotionEffect effect{*selected,
                                         target_node->key,
                                         value.track,
                                         value.track_kind,
                                         value.persistence,
                                         0,
                                         false,
                                         {},
                                         {},
                                         std::move(checked).value(),
                                         value.serial,
                                         channels.value()};
                for (const auto& clip : core::motion_track_clips(value.track)) {
                    if (effect.clip_libraries.contains(clip.asset))
                        continue;
                    auto library = m_stages.m_resources.resolve_animation_library(clip.asset);
                    if (!library) {
                        preparation_failure = core::Diagnostics{library.error()};
                        return std::nullopt;
                    }
                    effect.clip_libraries.emplace(clip.asset, std::move(library).value());
                }
                for (std::size_t index = 0; index < value.track.markers.size(); ++index) {
                    const auto& marker = value.track.markers[index];
                    if (!marker.composition_signal)
                        continue;
                    // Inline tracks are owned by the containing record. Record
                    // tracks can target a public Composition mount directly.
                    const bool source_is_mount =
                        value.track_kind == core::MotionTrackRefKind::Record &&
                        target_node->composition.has_value();
                    auto signal = core::resolve_mounted_composition_signal(
                        *target->snapshot, target_node->key, *marker.composition_signal,
                        source_is_mount);
                    if (!signal || delivery.metadata.checkpoint_class !=
                                       core::CheckpointClass::CausalBarrier) {
                        preparation_failure =
                            core::Diagnostics{diagnostic("composition.invalid_marker_owner",
                                                         "Gameplay marker requires a causal finite "
                                                         "operation on a mounted Composition")};
                        return std::nullopt;
                    }
                    effect.composition_signals.emplace(index, std::move(*signal));
                }
                return effect;
            }
            preparation_failure = core::Diagnostics{
                diagnostic("stage.transition_node_missing",
                           "Finite stage-motion target has no mounted Stage Node")};
            return std::nullopt;
        } else if constexpr (std::is_same_v<T, core::CompositionInputEasing>) {
            const auto& node = std::get<core::StageNodeFiniteEffect>(request->effect).target;
            auto ease = prepare_input_ease(*source, *target, node, value);
            if (!ease) {
                preparation_failure = std::move(ease).error();
                return std::nullopt;
            }
            return std::move(ease).value();
        } else {
            return std::nullopt;
        }
    };
    // Keep the five operation domains explicit. In particular, MSVC 14.52
    // crashes instantiating Material preparation through the nested generic
    // visitors in optimized DevTools builds. Only the two subdomains need
    // variant visitation; Material preparation is an ordinary typed call.
    auto effect = [&]() -> std::optional<Effect> {
        if (prepared_selection)
            return std::move(*prepared_selection);
        if (const auto* value = std::get_if<core::WholeStageFiniteEffect>(&request->effect))
            return prepare_effect(*value);
        if (const auto* value = std::get_if<core::StageNodeFiniteEffect>(&request->effect))
            return std::visit(prepare_effect, value->effect);
        if (const auto* value = std::get_if<core::CameraFiniteEffect>(&request->effect))
            return std::visit(prepare_effect, value->effect);
        if (const auto* value = std::get_if<core::LayoutFiniteEffect>(&request->effect))
            return prepare_effect(*value);
        if (const auto* value = std::get_if<core::MaterialParameterFiniteEffect>(&request->effect))
            return prepare_material_blend(*source, *target, *value);
        return std::nullopt;
    }();
    if (preparation_failure && !preparation_failure->empty())
        return Result::failure(std::move(*preparation_failure));
    if (!effect)
        return reject("stage.operation_unsupported",
                      "Finite operation has no Stage feature realization");
    if (const auto* blend = std::get_if<NodeBlend>(&*effect)) {
        const auto exists = [&](const RealizedStageFrame& frame) {
            return std::ranges::any_of(frame.outputs, [&](const auto& output) {
                const auto* stage = mounted(frame, output.geometry.stage);
                return stage && operation_node(frame, *stage, blend->target);
            });
        };
        if (!exists(*source) && !exists(*target))
            return reject("stage.transition_node_missing",
                          "Finite operation target has no mounted Stage Node");
        if (blend->slide) {
            for (const auto& from_stage : source->snapshot->stages) {
                const auto* from = operation_node(*source, from_stage, blend->target);
                const auto* to_stage = mounted(*target, from_stage.key);
                const auto* to =
                    to_stage ? operation_node(*target, *to_stage, blend->target) : nullptr;
                if (from && to && !slide_compatible(from_stage, *from, *to_stage, *to))
                    return reject("stage.transition_slide_semantics_invalid",
                                  "Node slide may change root placement or visibility, not "
                                  "subtree geometry, Visuals, Materials, or painter order");
            }
        }
    }
    std::vector<core::MotionMarkerCrossing> start_markers;
    if (auto* motion = std::get_if<StageMotionEffect>(&*effect)) {
        auto crossings = motion->prepared.marker_crossings(0, 0, true);
        if (!crossings)
            return Result::failure(std::move(crossings).error());
        start_markers = std::move(crossings).value();
    }
    const auto started =
        clock(common.clock)
            .start_scalar(
                {.from = 0,
                 .to = 1,
                 .duration = std::chrono::duration_cast<std::chrono::microseconds>(common.duration),
                 .easing = easing(common.easing)});
    if (!started)
        return Result::failure({started.error()});
    auto admission = Result::success();
    const auto commit = [&]() {
        if (admit)
            admission = admit();
        return static_cast<bool>(admission);
    };
    const auto* whole = std::get_if<WholeStage>(&*effect);
    const bool admitted =
        whole && m_admit_whole_stage ? m_admit_whole_stage(whole->kind, commit) : commit();
    if (!admitted) {
        (void)clock(common.clock).cancel(started.value());
        if (!admission)
            return admission;
        return reject("presentation.world_transition_surface_failed",
                      "Failed to reserve all candidate transition surface generations");
    }
    // Replacement is admitted only after the new operation prepared successfully.
    for (auto it = m_active.begin(); it != m_active.end();) {
        if (it->target == domain) {
            (void)clock(it->common.clock).cancel(it->tween);
            it = m_active.erase(it);
        } else {
            ++it;
        }
    }
    m_active.push_back(
        {delivery.metadata, common, std::move(domain), std::move(*effect), started.value()});
    emit_cues(m_active.back(), 0);
    publish_motion_markers(m_active.back(), 0, start_markers);
    update_whole_stage();
    acknowledge(delivery.metadata, core::BackendOperationRunning{});
    return Result::success();
}

void StageTransitionBackend::advance(const core::RuntimeClockUpdate& clocks)
{
    m_gameplay.advance(clocks.gameplay_delta);
    m_unscaled.advance(clocks.unscaled_presentation_delta);
    retire_replaced();
    for (auto it = m_active.begin(); it != m_active.end();) {
        const auto sample = clock(it->common.clock).sample(it->tween);
        if (sample) {
            emit_cues(*it,
                      sample->completed
                          ? static_cast<std::uint64_t>(it->common.duration.count())
                          : static_cast<std::uint64_t>(
                                static_cast<double>(it->common.duration.count()) * sample->value));
            if (auto* stage_motion = std::get_if<StageMotionEffect>(&it->effect)) {
                const std::int64_t current_ms =
                    sample->completed
                        ? stage_motion->track.duration_ms
                        : std::clamp<std::int64_t>(
                              static_cast<std::int64_t>(std::llround(
                                  static_cast<double>(stage_motion->track.duration_ms) *
                                  sample->value)),
                              0, stage_motion->track.duration_ms);
                if (auto failure =
                        emit_motion_markers(*it, current_ms, !stage_motion->started_emitted)) {
                    const auto metadata = it->metadata;
                    (void)clock(it->common.clock).cancel(it->tween);
                    acknowledge(metadata, core::BackendOperationFailed{
                                              core::PresentationFailureDomain::WorldPresentation,
                                              std::move(*failure)});
                    it = m_active.erase(it);
                    continue;
                }
            }
            if (auto* motion = std::get_if<PreparedStageMotion>(&it->effect)) {
                const auto elapsed =
                    std::chrono::duration_cast<std::chrono::microseconds>(it->common.duration);
                auto sampled = StagePresentationBackend::sample_motion(
                    *motion, std::chrono::microseconds{
                                 static_cast<std::int64_t>(elapsed.count() * sample->value)});
                if (!sampled) {
                    const auto metadata = it->metadata;
                    (void)clock(it->common.clock).release(it->tween);
                    acknowledge(metadata, core::BackendOperationFailed{
                                              core::PresentationFailureDomain::WorldPresentation,
                                              std::move(sampled).error().front()});
                    it = m_active.erase(it);
                    continue;
                }
                it->motion_sample_ready = sampled.value();
                if (!it->motion_sample_ready || (sample->completed && !it->endpoint_submitted)) {
                    ++it;
                    continue;
                }
            }
        }
        if (sample && !sample->completed) {
            ++it;
            continue;
        }
        if (sample) {
            (void)clock(it->common.clock).release(it->tween);
            acknowledge(it->metadata, core::BackendOperationCompleted{});
        } else {
            acknowledge(it->metadata, core::BackendOperationFailed{
                                          core::PresentationFailureDomain::WorldPresentation,
                                          diagnostic("stage.transition_sample_missing",
                                                     "Stage operation lost its finite clock")});
        }
        it = m_active.erase(it);
    }
    update_whole_stage();
}

void StageTransitionBackend::snap_to_target(core::PresentationOperationRef operation)
{
    const auto found = std::ranges::find_if(
        m_active, [&](const auto& active) { return active.metadata.operation == operation; });
    if (found != m_active.end()) {
        (void)clock(found->common.clock).cancel(found->tween);
        m_active.erase(found);
    }
    update_whole_stage();
}
void StageTransitionBackend::snap_disposable_model_state() noexcept
{
    m_stages.reset_reactive();
    m_stages.reset_model_springs();
    m_stages.reset_output_clocks();
    m_stages.reset_simulations();
}

void StageTransitionBackend::skip_operation(core::PresentationOperationRef operation)
{
    // The presentation bridge calls this only after an accepted semantic Skip.
    snap_disposable_model_state();
    const auto found = std::ranges::find_if(
        m_active, [&](const auto& active) { return active.metadata.operation == operation; });
    if (found != m_active.end()) {
        if (auto* stage_motion = std::get_if<StageMotionEffect>(&found->effect)) {
            if (auto failure = emit_motion_markers(*found, stage_motion->track.duration_ms,
                                                   !stage_motion->started_emitted)) {
                acknowledge(found->metadata, core::BackendOperationFailed{
                                                 core::PresentationFailureDomain::WorldPresentation,
                                                 std::move(*failure)});
            }
        }
        (void)clock(found->common.clock).cancel(found->tween);
        m_active.erase(found);
    }
    update_whole_stage();
}
void StageTransitionBackend::fail_active(core::Diagnostic failure)
{
    if (m_whole_stage)
        fail_operation(m_whole_stage->operation, std::move(failure));
}
void StageTransitionBackend::fail_operation(core::PresentationOperationRef operation,
                                            core::Diagnostic failure)
{
    const auto found = std::ranges::find_if(
        m_active, [&](const auto& active) { return active.metadata.operation == operation; });
    if (found == m_active.end())
        return;
    const auto metadata = found->metadata;
    snap_to_target(operation);
    acknowledge(metadata,
                core::BackendOperationFailed{core::PresentationFailureDomain::WorldPresentation,
                                             std::move(failure)});
}
void StageTransitionBackend::reset(core::PresentationCancellationReason)
{
    m_active.clear();
    m_whole_stage.reset();
    m_acknowledgements.clear();
    m_gesture_cues.clear();
    m_motion_markers.clear();
    m_gameplay.reset();
    m_unscaled.reset();
}
std::vector<core::BackendOperationAcknowledgement> StageTransitionBackend::take_acknowledgements()
{
    // A takeover ends with the publication that carries it, so no Skip can find it still live.
    retire_replaced();
    return std::exchange(m_acknowledgements, {});
}
std::vector<CharacterGestureCueCrossing> StageTransitionBackend::take_gesture_cues()
{
    return std::exchange(m_gesture_cues, {});
}
std::vector<StageMotionMarkerCrossing> StageTransitionBackend::take_motion_markers()
{
    return std::exchange(m_motion_markers, {});
}
std::optional<core::Diagnostic> StageTransitionBackend::emit_motion_markers(Active& active,
                                                                            std::int64_t current_ms,
                                                                            bool include_start)
{
    auto* stage_motion = std::get_if<StageMotionEffect>(&active.effect);
    if (!stage_motion)
        return std::nullopt;
    auto crossings = stage_motion->prepared.marker_crossings(stage_motion->last_sample_ms,
                                                             current_ms, include_start);
    if (!crossings)
        return std::move(crossings).error().front();
    publish_motion_markers(active, current_ms, crossings.value());
    return std::nullopt;
}
void StageTransitionBackend::publish_motion_markers(
    Active& active, std::int64_t current_ms, std::span<const core::MotionMarkerCrossing> crossings)
{
    auto* stage_motion = std::get_if<StageMotionEffect>(&active.effect);
    if (!stage_motion)
        return;
    for (const auto& crossing : crossings) {
        if (!stage_motion->emitted_markers.insert(crossing.authored_index).second)
            continue;
        const auto signal = stage_motion->composition_signals.find(crossing.authored_index);
        m_motion_markers.push_back({active.metadata.operation, stage_motion->resolved_key,
                                    crossing.authored_index, crossing.marker,
                                    signal == stage_motion->composition_signals.end()
                                        ? std::nullopt
                                        : std::optional{signal->second}});
    }
    stage_motion->last_sample_ms = std::max(stage_motion->last_sample_ms, current_ms);
    stage_motion->started_emitted = true;
}
void StageTransitionBackend::emit_cues(Active& active, std::uint64_t elapsed_ms)
{
    auto* gesture = std::get_if<SpriteTrackEffect>(&active.effect);
    if (!gesture)
        return;
    for (const auto& cue : gesture->cues) {
        const auto at = std::visit([](const auto& value) { return value.at_ms; }, cue);
        const auto id = std::visit([](const auto& value) { return value.id; }, cue);
        if (at > elapsed_ms || std::ranges::find(gesture->emitted, id) != gesture->emitted.end())
            continue;
        gesture->emitted.push_back(id);
        m_gesture_cues.push_back({active.metadata.operation, id, cue, gesture->audio_owner});
    }
}
void StageTransitionBackend::update_whole_stage()
{
    m_whole_stage.reset();
    for (const auto& active : m_active)
        if (const auto* whole = std::get_if<WholeStage>(&active.effect)) {
            m_whole_stage = WorldTransitionRenderState{active.metadata.operation,
                                                       active.common.revisions.source,
                                                       active.common.revisions.target,
                                                       whole->kind,
                                                       whole->color,
                                                       progress(active),
                                                       whole->material};
            return;
        }
}
std::vector<LayoutTransitionRenderState> StageTransitionBackend::layout_render_states() const
{
    std::vector<LayoutTransitionRenderState> result;
    for (const auto& active : m_active)
        if (const auto* layout = std::get_if<core::LayoutOperationTarget>(&active.effect))
            result.push_back(
                {active.metadata.operation, *layout, active.common.revisions, progress(active)});
    return result;
}
std::vector<core::PresentationSnapshotRevision> StageTransitionBackend::active_revisions() const
{
    std::vector<core::PresentationSnapshotRevision> result;
    for (const auto& active : m_active) {
        const auto revisions = active.common.revisions;
        for (const auto revision : {revisions.source, revisions.target}) {
            if ((std::holds_alternative<RoomCameraEffect>(active.effect) ||
                 std::holds_alternative<CameraSelectionBlend>(active.effect)) &&
                revision == revisions.source && revision != revisions.target)
                continue;
            if (std::ranges::find(result, revision) == result.end())
                result.push_back(revision);
        }
    }
    return result;
}
bool StageTransitionBackend::has_targeted_operations() const noexcept
{
    return std::ranges::any_of(m_active, [](const auto& active) {
        return !std::holds_alternative<WholeStage>(active.effect);
    });
}

DirectCanvasDemand StageTransitionBackend::direct_canvas_demand(
    const RealizedStageFrame& candidate, std::optional<core::PresentationSnapshotRevision> revision,
    const core::CoordinatedOperationDelivery* pending) const
{
    DirectCanvasDemand demand;
    std::vector<const RealizedStageFrame*> frames{&candidate};
    const auto resolve = [&](core::PresentationSnapshotRevision key) {
        return revision == key ? &candidate : m_stages.frame(key);
    };
    const auto add_frame = [&](core::PresentationSnapshotRevision key) {
        if (const auto* frame = resolve(key);
            frame && std::ranges::find(frames, frame) == frames.end())
            frames.push_back(frame);
    };
    const auto* finite =
        pending ? std::get_if<core::FinitePresentationOperation>(&pending->operation) : nullptr;
    const auto* pending_node =
        finite ? std::get_if<core::StageNodeFiniteEffect>(&finite->effect) : nullptr;
    const auto* pending_camera =
        finite ? std::get_if<core::CameraFiniteEffect>(&finite->effect) : nullptr;
    for (const auto& active : m_active)
        if (std::holds_alternative<WholeStage>(active.effect)) {
            add_frame(active.common.revisions.source);
            add_frame(active.common.revisions.target);
        }
    const auto* whole =
        finite ? std::get_if<core::WholeStageFiniteEffect>(&finite->effect) : nullptr;
    if (whole && !core::compiled::is_room_camera_transition(whole->kind)) {
        add_frame(finite->common.revisions.source);
        add_frame(finite->common.revisions.target);
    }
    for (const auto* frame : frames) {
        demand.add_frame(*frame);
        for (const auto& output : frame->outputs) {
            if (output.world || output.surface)
                continue;
            const bool direct = direct_canvas_output(output);
            const auto add_blend = [&](const auto& revisions) {
                for (const auto key : {revisions.source, revisions.target})
                    if (const auto* endpoint = resolve(key))
                        if (const auto* match = matching_output(*endpoint, output);
                            match && !match->world) {
                            if (direct)
                                demand.add_output(*endpoint, *match);
                            else
                                demand.add_grids(*endpoint, *match);
                        }
            };
            for (const auto& active : m_active) {
                if (std::holds_alternative<NodeBlend>(active.effect))
                    add_blend(active.common.revisions);
                else if (direct && std::holds_alternative<CameraFlash>(active.effect))
                    demand.add_quads(1);
            }
            if (pending_node &&
                std::holds_alternative<core::StageNodeBlendKind>(pending_node->effect))
                add_blend(finite->common.revisions);
            if (direct && pending_camera &&
                std::holds_alternative<core::CameraFlashEffect>(pending_camera->effect))
                demand.add_quads(1);
        }
    }
    return demand;
}

core::Result<StageMotionPosition, core::Diagnostics> StageTransitionBackend::stage_playback(
    const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
    const PlaybackIdentity* expected, const StageMotionControl* control,
    const core::RuntimeClockUpdate& clock)
{
    using Result = core::Result<StageMotionPosition, core::Diagnostics>;
    const auto* frame = m_stages.frame();
    const auto* node =
        frame && frame->snapshot ? core::mounted_stage_node(*frame->snapshot, key) : nullptr;
    if (node && node->occurrence == occurrence) {
        for (std::size_t i = 0; i < node->attachments.size(); ++i) {
            if (!std::holds_alternative<core::Visual>(node->attachments[i]))
                continue;
            StageSpriteKey sprite{occurrence, i};
            auto position = m_stages.motion_position(sprite, clock);
            if (!position || !position.value().identity ||
                (expected && position.value().identity.get() != expected))
                break;
            if (control) {
                auto changed = control_motion(sprite, *control, clock);
                if (!changed) {
                    switch (changed.error()) {
                    case StageMotionControlError::FiniteOperationActive:
                        return Result::failure(
                            {{"playback.busy", "A finite operation owns this visual."}});
                    case StageMotionControlError::InvalidPosition:
                        return Result::failure(
                            {{"playback.invalid", "Invalid playback position, range or speed."}});
                    default:
                        return Result::failure(
                            {{"playback.unsupported", "Unsupported Stage playback request."}});
                    }
                }
                position = m_stages.motion_position(sprite, clock);
            }
            if (position)
                return Result::success(position.value());
        }
    }
    return Result::failure({{"playback.stale", "Stage playback is absent or has been replaced."}});
}
core::Result<bool, StageMotionControlError>
StageTransitionBackend::control_motion(StageSpriteKey key, const StageMotionControl& control,
                                       const core::RuntimeClockUpdate& clock)
{
    if (std::ranges::any_of(m_active, [&](const auto& active) {
            const auto* motion = std::get_if<PreparedStageMotion>(&active.effect);
            return motion && motion->key == key;
        }))
        return core::Result<bool, StageMotionControlError>::failure(
            StageMotionControlError::FiniteOperationActive);
    return m_stages.control_motion(key, control, clock);
}
std::vector<core::PresentationOperationRef>
StageTransitionBackend::active_targeted_operations() const
{
    std::vector<core::PresentationOperationRef> result;
    for (const auto& active : m_active)
        if (!std::holds_alternative<WholeStage>(active.effect))
            result.push_back(active.metadata.operation);
    return result;
}

core::Result<std::vector<RealizedStageOutput>, core::Diagnostics>
StageTransitionBackend::sample_active_world_outputs(
    const RealizedStageFrame& candidate, const core::CoordinatedOperationDelivery* pending) const
{
    using Result = core::Result<std::vector<RealizedStageOutput>, core::Diagnostics>;
    const auto* finite =
        pending ? std::get_if<core::FinitePresentationOperation>(&pending->operation) : nullptr;
    const auto* node_effect =
        finite ? std::get_if<core::StageNodeFiniteEffect>(&finite->effect) : nullptr;
    const auto* pending_track =
        node_effect ? std::get_if<core::StageMotionTrackPlayback>(&node_effect->effect) : nullptr;
    std::optional<CompositionInputEase> pending_ease;
    if (const auto* easing =
            node_effect ? std::get_if<core::CompositionInputEasing>(&node_effect->effect) : nullptr)
        if (const auto* source = m_stages.frame(finite->common.revisions.source)) {
            auto prepared = prepare_input_ease(*source, candidate, node_effect->target, *easing);
            if (!prepared)
                return Result::failure(std::move(prepared).error());
            pending_ease = std::move(prepared).value();
        }
    std::optional<DirectTransformEase> pending_transform;
    if (const auto* write =
            node_effect ? std::get_if<core::StageDirectWrite>(&node_effect->effect) : nullptr) {
        const auto* source = m_stages.frame(finite->common.revisions.source);
        if (!source)
            return Result::failure({diagnostic("stage.transition_revision_missing",
                                               "Direct transform ease lost its predecessor")});
        auto prepared = prepare_transform_ease(*source, candidate, node_effect->target, *write);
        if (!prepared)
            return Result::failure(std::move(prepared).error());
        pending_transform = std::move(prepared).value();
    }
    std::optional<core::StageOutputOperationTarget> pending_output;
    std::optional<CameraSelectionBlend> pending_blend;
    if (const auto* selection =
            finite ? std::get_if<core::CameraSelectionFiniteEffect>(&finite->effect) : nullptr) {
        const auto* source = m_stages.frame(finite->common.revisions.source);
        if (!source)
            return Result::failure({diagnostic("stage.transition_revision_missing",
                                               "Camera Selection blend lost its predecessor")});
        auto prepared = prepare_camera_selection(*source, candidate, selection->target);
        if (!prepared)
            return Result::failure(std::move(prepared).error());
        pending_output = selection->target;
        pending_blend = std::move(prepared).value().blend;
    }
    const bool has_stage_motion =
        pending_track || pending_ease || pending_transform ||
        std::ranges::any_of(m_active, [](const auto& active) {
            return std::holds_alternative<StageMotionEffect>(active.effect) ||
                   std::holds_alternative<DirectTransformEase>(active.effect) ||
                   std::holds_alternative<CompositionInputEase>(active.effect);
        });
    using Sampled = core::Result<bool, core::Diagnostics>;
    // Every finite operation at this instant, with the pending one at its start.
    const auto accumulate = [&](const core::MountedStage* stage, StageMotionNodeSamples& samples,
                                core::StageDesiredState& desired) -> Sampled {
        bool has_motion = false;
        for (const auto& active : m_active) {
            auto sampled = accumulate_finite(candidate, *stage, active, samples, desired);
            if (!sampled)
                return Sampled::failure(std::move(sampled).error());
            has_motion |= sampled.value();
        }
        if (pending_track) {
            if (const auto* target = operation_node(candidate, *stage, node_effect->target)) {
                auto prepared = core::prepare_mounted_motion_track(
                    *stage, target->occurrence, pending_track->track_kind, pending_track->track);
                if (!prepared)
                    return Sampled::failure(std::move(prepared).error());
                StageMotionEffect motion{.target = node_effect->target,
                                         .resolved_key = target->key,
                                         .track = pending_track->track,
                                         .track_kind = pending_track->track_kind,
                                         .persistence = pending_track->persistence,
                                         .prepared = std::move(prepared).value(),
                                         .serial = pending_track->serial};
                for (const auto& clip : core::motion_track_clips(pending_track->track)) {
                    if (motion.clip_libraries.contains(clip.asset))
                        continue;
                    auto library = m_stages.m_resources.resolve_animation_library(clip.asset);
                    if (!library)
                        return Sampled::failure({library.error()});
                    motion.clip_libraries.emplace(clip.asset, std::move(library).value());
                }
                auto sampled =
                    accumulate_stage_motion(candidate, *stage, motion,
                                            finite->common.revisions.source, 0, samples, desired);
                if (!sampled)
                    return Sampled::failure(std::move(sampled).error());
                has_motion = true;
            }
        }
        if (pending_ease)
            has_motion |= accumulate_input_ease(candidate, *stage, *pending_ease, 0, samples);
        if (pending_transform) {
            auto sampled = accumulate_transform_ease(candidate, *stage, *pending_transform, 0,
                                                     samples, desired);
            if (!sampled)
                return Sampled::failure(std::move(sampled).error());
            has_motion |= sampled.value();
        }
        return Sampled::success(has_motion);
    };
    auto outputs = candidate.outputs;
    for (auto& output : outputs) {
        std::optional<core::StageViewOverride> camera_view;
        for (const auto& active : m_active) {
            const auto* camera = std::get_if<RoomCameraEffect>(&active.effect);
            if (!camera || !room_camera_owns(*camera, output))
                continue;
            auto view = room_camera_sample(candidate, realized_view(output),
                                           candidate.ambient_samples, *camera, progress(active));
            if (!view)
                return Result::failure(std::move(view).error());
            camera_view = view.value();
            auto sampled = apply_room_camera_sample(candidate, output, view.value());
            if (!sampled)
                return Result::failure(std::move(sampled).error());
        }
        if (!camera_view) {
            const auto matches = [&](const Active& active) {
                const auto* blend = std::get_if<CameraSelectionBlend>(&active.effect);
                return blend && blends_output(*blend, output);
            };
            const auto running = std::ranges::find_if(m_active, matches);
            const bool pending_here = pending_output &&
                                      pending_output->mount == output.geometry.stage &&
                                      pending_output->output == output.authored_index;
            if (pending_here) {
                if (pending_blend)
                    camera_view = pending_blend->source;
            } else if (const auto* stage = running == m_active.end()
                                               ? nullptr
                                               : mounted(candidate, output.geometry.stage)) {
                auto samples = candidate.ambient_samples;
                auto desired = candidate.snapshot->desired;
                if (auto sampled = accumulate(stage, samples, desired); !sampled)
                    return Result::failure(std::move(sampled).error());
                const auto live =
                    neutral_camera_view(candidate, output, std::move(samples), desired);
                if (!live)
                    return Result::failure(live.error());
                auto view = camera_selection_sample(std::get<CameraSelectionBlend>(running->effect),
                                                    live.value(), progress(*running));
                if (!view)
                    return Result::failure(std::move(view).error());
                camera_view = std::move(view).value();
            }
            if (camera_view)
                if (auto sampled = apply_room_camera_sample(candidate, output, *camera_view);
                    !sampled)
                    return Result::failure(std::move(sampled).error());
        }
        if (!output.world || !has_stage_motion)
            continue;
        const auto* stage = mounted(candidate, output.geometry.stage);
        const auto* camera = stage ? node(*stage, output.geometry.camera) : nullptr;
        if (!camera)
            continue;
        StageMotionNodeSamples samples = candidate.ambient_samples;
        auto desired = candidate.snapshot->desired;
        auto accumulated = accumulate(stage, samples, desired);
        if (!accumulated)
            return Result::failure(std::move(accumulated).error());
        const bool has_motion = accumulated.value();
        if (has_motion) {
            core::resolve_stage_input_motion(*stage, samples);
            const Rect target_rect =
                output.surface_id ? output.geometry.viewport
                                  : Rect{0, 0, candidate.viewport.width, candidate.viewport.height};
            auto geometry =
                core::evaluate_world_output(*stage, output.world->definition, target_rect, desired,
                                            samples.eval, camera_view ? &*camera_view : nullptr);
            if (!geometry)
                return Result::failure(std::move(geometry).error());
            output.world->geometry = std::move(geometry).value();
            std::get<WorldMeshBatch>(output.world->pass.content).camera =
                output.world->geometry.matrices;
            output.batch.clear();
            auto materials = candidate.layout_surface_materials;
            if (output.material_readback)
                output.material_readback->clear();
            stage_detail::rebuild_world(
                output, candidate.sprites, candidate.texts, candidate.models,
                candidate.layout_surfaces, materials, m_stages.m_clock, &samples,
                output.material_readback ? &*output.material_readback : nullptr, nullptr, false,
                &*stage);
            for (const auto& draw : output.world->geometry.draws) {
                const auto material = materials.find(draw.node);
                if (material != materials.end())
                    output.world->layout_material_samples.insert_or_assign(draw.node,
                                                                           material->second);
            }
        }
    }
    return Result::success(std::move(outputs));
}

core::Result<std::vector<RealizedStageOutput>, core::Diagnostics>
StageTransitionBackend::initial_candidate_outputs(
    const RealizedStageFrame& candidate, const core::CoordinatedOperationDelivery& delivery) const
{
    using Result = core::Result<std::vector<RealizedStageOutput>, core::Diagnostics>;
    auto active = sample_active_world_outputs(candidate, &delivery);
    if (!active)
        return active;
    auto outputs = std::move(active).value();
    const auto* finite = std::get_if<core::FinitePresentationOperation>(&delivery.operation);
    if (const auto* whole =
            finite ? std::get_if<core::WholeStageFiniteEffect>(&finite->effect) : nullptr;
        whole && core::compiled::is_room_camera_transition(whole->kind)) {
        const auto* source = m_stages.frame(finite->common.revisions.source);
        if (!source)
            return Result::success(candidate.outputs);
        auto prepared = prepare_room_camera(*source, candidate, *whole);
        // Realization will emit the typed fallback advisory and settle Cut.
        if (!prepared)
            return Result::success(candidate.outputs);
        for (std::size_t index = 0; index < outputs.size(); ++index) {
            auto& output = outputs[index];
            if (!room_camera_owns(prepared.value(), output))
                continue;
            output = candidate.outputs[index];
            auto view = room_camera_sample(candidate, realized_view(output),
                                           candidate.ambient_samples, prepared.value(), 0);
            if (!view)
                return Result::failure(std::move(view).error());
            auto sampled = apply_room_camera_sample(candidate, output, view.value());
            if (!sampled)
                return Result::failure(std::move(sampled).error());
        }
        return Result::success(std::move(outputs));
    }
    return Result::success(std::move(outputs));
}

core::Result<std::vector<RealizedStageOutput>, core::Diagnostics>
StageTransitionBackend::compose(core::PresentationSnapshotRevision revision) const
{
    using Result = core::Result<std::vector<RealizedStageOutput>, core::Diagnostics>;
    const auto* current = m_stages.frame(revision);
    if (!current)
        return Result::failure(
            {diagnostic("stage.transition_revision_missing", "Sampled Stage revision is missing")});
    auto outputs = current->outputs;
    for (auto& output : outputs) {
        const auto* current_stage = mounted(*current, output.geometry.stage);
        if (!current_stage)
            continue;
        std::optional<core::StageViewOverride> camera_view;
        for (const auto& active : m_active) {
            const auto* camera = std::get_if<RoomCameraEffect>(&active.effect);
            if (!camera || !room_camera_owns(*camera, output))
                continue;
            auto sampled = room_camera_sample(*current, realized_view(output),
                                              current->ambient_samples, *camera, progress(active));
            if (!sampled)
                return Result::failure(std::move(sampled).error());
            camera_view = std::move(sampled).value();
        }
        const bool room_navigates = camera_view.has_value();
        if (!room_navigates) {
            auto blended = active_selection_view(*current, output);
            if (!blended)
                return Result::failure(std::move(blended).error());
            camera_view = std::move(blended).value();
        }
        const auto accumulate_stage_motions = [&](StageMotionNodeSamples& merged_samples,
                                                  core::StageDesiredState& effective_desired)
            -> core::Result<bool, core::Diagnostics> {
            bool matched = false;
            for (const auto& active : m_active) {
                if (const auto* gesture = std::get_if<SpriteTrackEffect>(&active.effect);
                    gesture && gesture->model) {
                    const auto* root = operation_node(*current, *current_stage, gesture->target);
                    if (!root)
                        continue;
                    const auto state = current->character_model_playbacks.find(root->occurrence);
                    const auto input = merged_samples.eval.model_pose_inputs.find(root->occurrence);
                    const auto attachment =
                        std::ranges::find_if(root->attachments, [](const auto& item) {
                            const auto* model = std::get_if<core::Model>(&item);
                            return model && model->character && model->playback_catalog;
                        });
                    if (state == current->character_model_playbacks.end() ||
                        input == merged_samples.eval.model_pose_inputs.end() || !input->second ||
                        attachment == root->attachments.end())
                        return core::Result<bool, core::Diagnostics>::failure(
                            {diagnostic("model.character_gesture_unavailable",
                                        "Model Gesture lost its Character occurrence")});
                    const auto& model = std::get<core::Model>(*attachment);
                    const auto elapsed =
                        static_cast<double>(active.common.duration.count()) * progress(active);
                    const auto remaining =
                        static_cast<double>(active.common.duration.count()) - elapsed;
                    const auto& mapping = *gesture->model;
                    const double weight = std::clamp(
                        std::min(mapping.fade_in_ms
                                     ? elapsed / static_cast<double>(mapping.fade_in_ms)
                                     : 1.0,
                                 mapping.fade_out_ms
                                     ? remaining / static_cast<double>(mapping.fade_out_ms)
                                     : 1.0),
                        0.0, 1.0);
                    auto playback = state->second.playback;
                    const auto entry = playback.play(
                        model.effective_playback_catalog(),
                        {.clip = mapping.clip,
                         .layer = 4,
                         .layer_settings = core::ModelLayerSettings{core::ModelLayerMode::Override,
                                                                    weight, mapping.mask},
                         .clip_asset = mapping.clip_asset},
                        true);
                    if (!entry || !playback.seek(entry.value(), elapsed / 1000.0))
                        return core::Result<bool, core::Diagnostics>::failure(
                            {diagnostic("model.character_gesture_invalid",
                                        "Model Gesture could not be sampled")});
                    auto sampled = std::make_shared<core::ModelPoseInputs>(*input->second);
                    if (!stage_detail::sample_realized_character_model_pose(*sampled, state->second,
                                                                            playback))
                        return core::Result<bool, core::Diagnostics>::failure(
                            {diagnostic("model.character_gesture_invalid",
                                        "Model Gesture pose could not be evaluated")});
                    input->second = std::move(sampled);
                    matched = true;
                    continue;
                }
                auto sampled = accumulate_finite(*current, *current_stage, active, merged_samples,
                                                 effective_desired);
                if (!sampled)
                    return sampled;
                matched |= sampled.value();
            }
            core::resolve_stage_input_motion(*current_stage, merged_samples);
            return core::Result<bool, core::Diagnostics>::success(matched);
        };
        if (output.world) {
            const auto sample_material_blends = [&] {
                auto& batch = std::get<WorldMeshBatch>(output.world->pass.content);
                const auto& draws = output.world->geometry.draws;
                for (const auto& active : m_active) {
                    const auto* material = std::get_if<MaterialBlend>(&active.effect);
                    if (!material)
                        continue;
                    const auto value =
                        interpolate_uniform(material->source, material->target, progress(active));
                    for (std::size_t i = 0; i < batch.commands.size() && i < draws.size(); ++i) {
                        auto& binding = batch.commands[i].material_binding;
                        const StageSpriteKey key{draws[i].node, draws[i].attachment_index};
                        if (!binding ||
                            std::ranges::find(material->sprites, key) == material->sprites.end())
                            continue;
                        if (output.material_readback) {
                            (*output.material_readback)[key.node].erase(material->parameter);
                            QuadCommand sampled;
                            sampled.material_uniform_overrides.push_back(
                                {material->parameter, value});
                            stage_detail::record_material_readback(&*output.material_readback,
                                                                   key.node, sampled);
                        }
                        if (const auto controller =
                                current->ambient_samples.eval.controllers.find(key.node);
                            controller != current->ambient_samples.eval.controllers.end() &&
                            controller->second.material_parameters.contains(material->parameter))
                            continue;
                        auto& uniforms = binding->material_uniform_overrides;
                        const auto found = std::ranges::find_if(uniforms, [&](const auto& uniform) {
                            return uniform.name == material->parameter;
                        });
                        if (found != uniforms.end())
                            found->value = value;
                        else
                            uniforms.push_back({material->parameter, value});
                    }
                }
            };
            const auto* camera = node(*current_stage, output.geometry.camera);
            if (!camera)
                continue;
            StageMotionNodeSamples merged_samples = current->ambient_samples;
            auto effective_desired = current->snapshot->desired;
            auto has_stage_motion = accumulate_stage_motions(merged_samples, effective_desired);
            if (!has_stage_motion)
                return Result::failure(std::move(has_stage_motion).error());
            if (has_stage_motion.value()) {
                const Rect target_rect = output.surface_id ? output.geometry.viewport
                                                           : Rect{0, 0, current->viewport.width,
                                                                  current->viewport.height};
                auto geometry = core::evaluate_world_output(
                    *current_stage, output.world->definition, target_rect, effective_desired,
                    merged_samples.eval, camera_view ? &*camera_view : nullptr);
                if (!geometry)
                    return Result::failure(std::move(geometry).error());
                output.world->geometry = std::move(geometry).value();
                std::get<WorldMeshBatch>(output.world->pass.content).camera =
                    output.world->geometry.matrices;
                output.batch.clear();
                auto materials = current->layout_surface_materials;
                if (output.material_readback)
                    output.material_readback->clear();
                stage_detail::rebuild_world(
                    output, current->sprites, current->texts, current->models,
                    current->layout_surfaces, materials, m_stages.m_clock, &merged_samples,
                    output.material_readback ? &*output.material_readback : nullptr, nullptr, false,
                    &*current_stage);
                for (const auto& draw : output.world->geometry.draws) {
                    const auto material = materials.find(draw.node);
                    if (material != materials.end())
                        output.world->layout_material_samples.insert_or_assign(draw.node,
                                                                               material->second);
                }
                sample_material_blends();
                continue;
            }
            if (camera_view) {
                auto sampled = apply_room_camera_sample(*current, output, *camera_view);
                if (!sampled)
                    return Result::failure(std::move(sampled).error());
                sample_material_blends();
                continue;
            }
            sample_material_blends();
            continue;
        }
        if (camera_view) {
            auto sampled = apply_room_camera_sample(*current, output, *camera_view);
            if (!sampled)
                return Result::failure(std::move(sampled).error());
        }
        auto items = draws(output);
        std::optional<core::StageViewOverride> active_view_override = camera_view;
        // Camera features are sampled before node blend effects so every draw
        // shares the same output geometry.
        for (const auto& active : m_active) {
            if (room_navigates)
                break;
            auto view_override = canvas_camera_effect(
                *current_stage, output.geometry.camera, output.geometry.projection,
                output.geometry.camera_world, active, camera_view.has_value());
            if (!view_override)
                return Result::failure(std::move(view_override).error());
            if (!view_override.value())
                continue;
            active_view_override = view_override.value();
            auto geometry = camera_geometry(*current, output, *active_view_override);
            if (!geometry)
                return Result::failure(std::move(geometry).error());
            if (output.material_readback) {
                output.material_readback->clear();
                items = rebuild_canvas_items(*current, output, geometry.value(), m_stages.m_clock,
                                             current->ambient_samples, &*output.material_readback);
            } else
                for (auto& item : items) {
                    const auto found =
                        std::ranges::find_if(geometry.value().sprites, [&](const auto& sprite) {
                            return sprite.node == item.sprite.node &&
                                   sprite.attachment_index == item.sprite.attachment_index;
                        });
                    if (found != geometry.value().sprites.end()) {
                        item.sprite.projected = found->projected;
                        item.sprite.clip = item.command.clip = found->clip;
                        set_corners(item, found->corners);
                    }
                }
            output.geometry.regions = std::move(geometry.value().regions);
            output.geometry.camera_zoom = geometry.value().camera_zoom;
            output.geometry.projection = geometry.value().projection;
            output.geometry.camera_world = geometry.value().camera_world;
            output.geometry.groups = std::move(geometry.value().groups);
            stage_detail::refresh_canvas_groups(output, &current->ambient_samples);
            output.geometry.evaluated_nodes = std::move(geometry.value().evaluated_nodes);
        }
        {
            StageMotionNodeSamples merged_samples = current->ambient_samples;
            auto effective_desired = current->snapshot->desired;
            auto has_stage_motion = accumulate_stage_motions(merged_samples, effective_desired);
            if (!has_stage_motion)
                return Result::failure(std::move(has_stage_motion).error());
            if (has_stage_motion.value()) {
                const auto* definition = output_definition(*current, output);
                if (!definition)
                    return Result::failure({diagnostic("stage.transition_output_missing",
                                                       "Canvas output definition is missing")});
                const Rect target_rect = output.surface_id ? output.geometry.viewport
                                                           : Rect{0, 0, current->viewport.width,
                                                                  current->viewport.height};
                auto evaluated = core::evaluate_canvas_output(
                    *current_stage, *definition, target_rect, effective_desired,
                    merged_samples.eval, active_view_override ? &*active_view_override : nullptr);
                if (!evaluated)
                    return Result::failure(std::move(evaluated).error());
                if (output.material_readback)
                    output.material_readback->clear();
                items = rebuild_canvas_items(
                    *current, output, evaluated.value(), m_stages.m_clock, merged_samples,
                    output.material_readback ? &*output.material_readback : nullptr);
                for (auto& group : output.groups) {
                    group.motion_parameters.clear();
                    if (const auto found = merged_samples.material_parameters.find(group.node);
                        found != merged_samples.material_parameters.end())
                        group.motion_parameters = found->second;
                }
                output.geometry.regions = std::move(evaluated.value().regions);
                output.geometry.camera_zoom = evaluated.value().camera_zoom;
                output.geometry.projection = evaluated.value().projection;
                output.geometry.camera_world = evaluated.value().camera_world;
                output.geometry.groups = std::move(evaluated.value().groups);
                stage_detail::refresh_canvas_groups(output, &merged_samples);
                output.geometry.evaluated_nodes = std::move(evaluated.value().evaluated_nodes);
            }
        }
        for (const auto& active : m_active) {
            if (const auto* material = std::get_if<MaterialBlend>(&active.effect)) {
                const auto value =
                    interpolate_uniform(material->source, material->target, progress(active));
                for (auto& item : items) {
                    const StageSpriteKey key{item.sprite.node, item.sprite.attachment_index};
                    if (std::ranges::find(material->sprites, key) == material->sprites.end())
                        continue;
                    if (output.material_readback) {
                        auto& parameters = (*output.material_readback)[key.node];
                        parameters.erase(material->parameter);
                        QuadCommand sampled;
                        sampled.material_uniform_overrides.push_back({material->parameter, value});
                        stage_detail::record_material_readback(&*output.material_readback, key.node,
                                                               sampled);
                    }
                    if (const auto controller =
                            current->ambient_samples.eval.controllers.find(key.node);
                        controller != current->ambient_samples.eval.controllers.end() &&
                        controller->second.material_parameters.contains(material->parameter))
                        continue;
                    auto& uniforms = item.command.material_uniform_overrides;
                    const auto found = std::ranges::find_if(uniforms, [&](const auto& uniform) {
                        return uniform.name == material->parameter;
                    });
                    if (found != uniforms.end())
                        found->value = value;
                    else
                        uniforms.push_back({material->parameter, value});
                }
                continue;
            }
            if (const auto* gesture = std::get_if<SpriteTrackEffect>(&active.effect)) {
                if (gesture->model)
                    continue;
                const auto* root = operation_node(*current, *current_stage, gesture->target);
                const auto elapsed = static_cast<std::uint64_t>(
                    static_cast<double>(active.common.duration.count()) * progress(active));
                for (auto& item : items) {
                    if (!descendant(*current_stage, item.sprite.node, root))
                        continue;
                    auto sampled = m_stages.sample_track(
                        revision, {item.sprite.node, item.sprite.attachment_index}, gesture->track,
                        elapsed, item.sprite, item.command);
                    if (!sampled)
                        return Result::failure(std::move(sampled).error());
                    if (item.command.affine_corners)
                        item.sprite.corners = *item.command.affine_corners;
                }
                continue;
            }
            if (const auto* motion = std::get_if<PreparedStageMotion>(&active.effect)) {
                for (auto& item : items) {
                    if (motion->key ==
                        StageSpriteKey{item.sprite.node, item.sprite.attachment_index}) {
                        StagePresentationBackend::apply_motion(*motion, item.command);
                        const auto& sprite = motion->sprite;
                        output.motion_samples.insert_or_assign(
                            motion->key,
                            RealizedStageOutput::MotionSample{
                                sprite.resource.animation_motion, sprite.motion_phase_ms,
                                sprite.displayed_lease, sprite.resource.video_stream,
                                sprite.resource.video_highlights});
                        const auto sample = clock(active.common.clock).sample(active.tween);
                        if (sample && sample->completed && active.motion_sample_ready)
                            active.endpoint_submitted = true;
                    }
                }
                continue;
            }
            const auto* blend = std::get_if<NodeBlend>(&active.effect);
            if (!blend)
                continue;
            const auto* source = m_stages.frame(active.common.revisions.source);
            const auto* target = m_stages.frame(active.common.revisions.target);
            if (!source || !target)
                return Result::failure(
                    {diagnostic("stage.transition_revision_missing",
                                "Node operation lost an exact retained Stage revision")});
            const auto* source_output = matching_output(*source, output);
            const auto* target_output = matching_output(*target, output);
            const auto* source_stage =
                source_output ? mounted(*source, source_output->geometry.stage) : nullptr;
            const auto* target_stage =
                target_output ? mounted(*target, target_output->geometry.stage) : nullptr;
            const auto* source_node =
                source_stage ? operation_node(*source, *source_stage, blend->target) : nullptr;
            const auto* target_node =
                target_stage ? operation_node(*target, *target_stage, blend->target) : nullptr;
            const auto* current_node = operation_node(*current, *current_stage, blend->target);
            auto old_items = source_output ? draws(*source_output) : std::vector<Draw>{};
            auto new_items = target_output ? draws(*target_output) : std::vector<Draw>{};
            std::erase_if(old_items, [&](const auto& item) {
                return !source_stage || !descendant(*source_stage, item.sprite.node, source_node);
            });
            std::erase_if(new_items, [&](const auto& item) {
                return !target_stage || !descendant(*target_stage, item.sprite.node, target_node);
            });
            // Both endpoints show the live image. The outgoing revision's producer is not drawn
            // here, and a surface that no longer exists has nothing safe to show.
            const auto rebind_surfaces = [&](Draw& item, const RealizedStageOutput& endpoint) {
                if (const auto& source = item.sprite.visual.surface) {
                    const auto* lease = stage_detail::find_stage_surface(output, *source, endpoint);
                    if (!lease)
                        return true;
                    item.command.surface_source = (*lease)->surface;
                    output.samples_surfaces = true;
                }
                const auto& mask = item.sprite.visual_mask;
                if (mask && mask->surface() && item.command.visual_mask) {
                    const auto* lease =
                        stage_detail::find_stage_surface(output, *mask->surface(), endpoint);
                    if (!lease)
                        return true;
                    item.command.visual_mask->surface = (*lease)->surface;
                    output.samples_surfaces = true;
                }
                return false;
            };
            std::erase_if(old_items,
                          [&](Draw& item) { return rebind_surfaces(item, *source_output); });
            std::erase_if(new_items,
                          [&](Draw& item) { return rebind_surfaces(item, *target_output); });
            std::erase_if(items, [&](const auto& item) {
                return descendant(*current_stage, item.sprite.node, current_node);
            });
            const float t = progress(active);
            if (!blend->slide) {
                for (auto& item : old_items) {
                    item.command.color.a *= 1 - t;
                    items.push_back(std::move(item));
                }
                for (auto& item : new_items) {
                    item.command.color.a *= t;
                    items.push_back(std::move(item));
                }
            } else if (new_items.empty()) {
                for (auto& item : old_items) {
                    set_corners(
                        item,
                        interpolate(item.sprite.corners,
                                    offscreen(item.sprite.corners, output.geometry.viewport), t));
                    items.push_back(std::move(item));
                }
            } else if (!old_items.empty() && source_node && target_node && current_node &&
                       !current->ambient_motions.empty()) {
                for (const auto& item : new_items) {
                    const auto* identity = node(*target_stage, item.sprite.node);
                    const auto old = std::ranges::find_if(old_items, [&](const auto& candidate) {
                        const auto* previous = node(*source_stage, candidate.sprite.node);
                        return identity && previous && identity->key == previous->key &&
                               item.sprite.attachment_index == candidate.sprite.attachment_index;
                    });
                    if (old == old_items.end())
                        return Result::failure({diagnostic(
                            "stage.transition_slide_mismatch",
                            "Node slide requires stable Sprite identities across revisions")});
                }
                const auto from_eval =
                    core::evaluate_stage(*source_stage, source->snapshot->desired, {}, {});
                const auto to_eval =
                    core::evaluate_stage(*target_stage, target->snapshot->desired, {}, {});
                const auto* definition = output_definition(*current, output);
                if (!from_eval || !to_eval || !definition)
                    return Result::failure({diagnostic(
                        "stage.transition_slide_mismatch",
                        "Node slide could not evaluate endpoints for ambient composition")});
                const auto from_index =
                    static_cast<std::size_t>(source_node - source_stage->nodes.data());
                const auto to_index =
                    static_cast<std::size_t>(target_node - target_stage->nodes.data());
                StageMotionNodeSamples slide_samples = current->ambient_samples;
                slide_samples.eval.finite[current_node->occurrence] =
                    interpolate_transform(from_eval.value()[from_index].transform.local,
                                          to_eval.value()[to_index].transform.local, t);
                const Rect target_rect = output.surface_id ? output.geometry.viewport
                                                           : Rect{0, 0, current->viewport.width,
                                                                  current->viewport.height};
                auto evaluated = core::evaluate_canvas_output(
                    *current_stage, *definition, target_rect, current->snapshot->desired,
                    slide_samples.eval, active_view_override ? &*active_view_override : nullptr);
                if (!evaluated)
                    return Result::failure(std::move(evaluated).error());
                auto rebuilt = rebuild_canvas_items(*current, output, evaluated.value(),
                                                    m_stages.m_clock, slide_samples);
                for (const auto& sample : evaluated.value().evaluated_nodes) {
                    if (!descendant(*current_stage, sample.occurrence, current_node))
                        continue;
                    const auto destination =
                        std::ranges::find(output.geometry.evaluated_nodes, sample.occurrence,
                                          &core::EvaluatedStageNode::occurrence);
                    if (destination != output.geometry.evaluated_nodes.end())
                        *destination = sample;
                }
                for (auto& item : rebuilt) {
                    if (descendant(*current_stage, item.sprite.node, current_node))
                        items.push_back(std::move(item));
                }
            } else {
                // Legacy slides interpolate projected corners rather than
                // local matrices. Sample the pre-disposable local trajectory
                // separately for filters, without changing the neutral pixels
                // or input geometry when a driver is present.
                if (!old_items.empty() && source_node && target_node && current_node &&
                    std::ranges::any_of(current_stage->nodes, [](const auto& candidate) {
                        return !candidate.reactive_drivers.empty();
                    })) {
                    const auto from =
                        core::evaluate_stage(*source_stage, source->snapshot->desired, {}, {});
                    const auto to =
                        core::evaluate_stage(*target_stage, target->snapshot->desired, {}, {});
                    if (from && to) {
                        const auto from_index =
                            static_cast<std::size_t>(source_node - source_stage->nodes.data());
                        const auto to_index =
                            static_cast<std::size_t>(target_node - target_stage->nodes.data());
                        const core::StageTransformSamples finite{
                            {current_node->occurrence,
                             interpolate_transform(from.value()[from_index].transform.local,
                                                   to.value()[to_index].transform.local, t)}};
                        const auto evaluated = core::evaluate_stage(
                            *current_stage, current->snapshot->desired, finite, {});
                        if (evaluated)
                            for (const auto& sample : evaluated.value()) {
                                if (!descendant(*current_stage, sample.occurrence, current_node))
                                    continue;
                                const auto destination = std::ranges::find(
                                    output.geometry.evaluated_nodes, sample.occurrence,
                                    &core::EvaluatedStageNode::occurrence);
                                if (destination != output.geometry.evaluated_nodes.end())
                                    destination->transform = sample.transform;
                            }
                    }
                }
                for (auto& item : new_items) {
                    const auto* identity = node(*target_stage, item.sprite.node);
                    const auto old = std::ranges::find_if(old_items, [&](const auto& candidate) {
                        const auto* previous = node(*source_stage, candidate.sprite.node);
                        return identity && previous && identity->key == previous->key &&
                               item.sprite.attachment_index == candidate.sprite.attachment_index;
                    });
                    if (!old_items.empty() && old == old_items.end())
                        return Result::failure({diagnostic(
                            "stage.transition_slide_mismatch",
                            "Node slide requires stable Sprite identities across revisions")});
                    const auto from = old == old_items.end()
                                          ? offscreen(item.sprite.corners, output.geometry.viewport)
                                          : old->sprite.corners;
                    set_corners(item, interpolate(from, item.sprite.corners, t));
                    items.push_back(std::move(item));
                }
            }
        }
        rebuild(output, std::move(items));
        if (output.material_readback && !output.groups.empty()) {
            for (const auto& group : output.groups)
                output.material_readback->erase(group.node);
            (void)compose_canvas_groups(output, nullptr, &*output.material_readback);
        }
        output.input_transforms_sampled = output.geometry.admits_input;
        for (const auto& active : m_active)
            if (const auto* flash = std::get_if<CameraFlash>(&active.effect)) {
                auto color = flash->color;
                color.a *= static_cast<float>(
                    flash->opacity * std::sin(std::numbers::pi_v<double> * progress(active)));
                output.batch.draw_colored_quad(output.geometry.viewport, color);
            }
    }
    for (auto& output : outputs) {
        stage_detail::sample_output_postprocess(*current, output, m_stages.m_clock);
        auto& effect = output.world ? output.world->pass.effect : output.output_effect;
        if (!effect || effect->postprocess.size() != output.postprocess_passes.size())
            continue;
        for (const auto& active : m_active) {
            const auto* material = std::get_if<MaterialBlend>(&active.effect);
            if (!material || !material->material_wide)
                continue;
            for (std::size_t i = 0; i < output.postprocess_passes.size(); ++i) {
                const auto& pass = output.postprocess_passes[i];
                if (pass.material != *material->material_wide ||
                    !pass.material_wide.contains(material->parameter))
                    continue;
                for (auto& uniform : effect->postprocess[i].material_uniform_overrides)
                    if (uniform.name == material->parameter)
                        uniform.value = interpolate_uniform(material->source, material->target,
                                                            progress(active));
            }
        }
    }
    return Result::success(std::move(outputs));
}

} // namespace noveltea
