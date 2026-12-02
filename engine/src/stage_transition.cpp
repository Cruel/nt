#include "noveltea/stage_transition.hpp"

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
    if (target.mount && *target.mount != stage.key)
        return nullptr;
    core::StageNodeKey key{stage.key, target.address};
    if (const auto alias = frame.snapshot->operation_aliases.find(key);
        alias != frame.snapshot->operation_aliases.end())
        key = alias->second;
    const auto found =
        std::ranges::find_if(stage.nodes, [&](const auto& value) { return value.key == key; });
    return found == stage.nodes.end() ? nullptr : &*found;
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
               candidate.geometry.viewport == output.geometry.viewport;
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

struct WorldCameraEndpoint {
    core::StageNodeKey key;
    core::Transform local;
    core::Mat4 parent_world;
};

std::optional<WorldCameraEndpoint>
world_camera_endpoint(const RealizedStageFrame& frame, const core::StageNodeOperationTarget& target)
{
    for (const auto& output : frame.outputs) {
        if (!output.world)
            continue;
        const auto* stage = mounted(frame, output.geometry.stage);
        const auto* camera = stage ? operation_node(frame, *stage, target) : nullptr;
        if (!camera || camera->occurrence != output.geometry.camera)
            continue;
        const auto evaluated = core::evaluate_stage(*stage, frame.snapshot->desired, {}, {});
        if (!evaluated)
            return std::nullopt;
        const auto index = static_cast<std::size_t>(camera - stage->nodes.data());
        auto parent_world = core::identity_matrix;
        if (camera->parent)
            if (const auto* parent = node(*stage, *camera->parent))
                parent_world = evaluated.value()[parent - stage->nodes.data()].transform.world;
        return WorldCameraEndpoint{camera->key, evaluated.value()[index].transform.local,
                                   parent_world};
    }
    return std::nullopt;
}

core::TransformOverride interpolate_world_camera(const core::Transform& from,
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
                                                          core::TransformOverride pose)
{
    using Result = core::Result<void, core::Diagnostics>;
    auto geometry = core::evaluate_world_output(
        stage, output.definition, {0, 0, frame.viewport.width, frame.viewport.height},
        frame.snapshot->desired, {{output.definition.camera, std::move(pose)}});
    if (!geometry)
        return Result::failure(std::move(geometry).error());

    auto& batch = std::get<WorldMeshBatch>(output.pass.content);
    std::map<StageSpriteKey, std::size_t> previous_order;
    for (std::size_t index = 0; index < output.geometry.draws.size(); ++index) {
        const auto& draw = output.geometry.draws[index];
        previous_order.emplace(StageSpriteKey{draw.node, draw.attachment_index}, index);
    }
    WorldMeshBatch sampled{geometry.value().matrices, {}};
    for (const auto& draw : geometry.value().draws) {
        const auto previous = previous_order.find({draw.node, draw.attachment_index});
        if (previous == previous_order.end() || previous->second >= batch.commands.size())
            return Result::failure({diagnostic("stage.transition_world_draw_missing",
                                               "Camera sample has no retained mesh command")});
        auto command = batch.commands[previous->second];
        command.world = draw.world;
        sampled.commands.push_back(std::move(command));
    }
    output.geometry = std::move(geometry).value();
    batch = std::move(sampled);
    return Result::success();
}

// Re-evaluate the camera feature against the same retained Stage graph; the
// renderer receives exact affine geometry (including zpos/zzoom), not an
// interpolation of unrelated axis-aligned legacy rectangles.
core::Result<core::CanvasStageOutputFrame, core::Diagnostics>
camera_geometry(const RealizedStageFrame& frame, const RealizedStageOutput& output,
                const core::compiled::CameraView& view)
{
    using Result = core::Result<core::CanvasStageOutputFrame, core::Diagnostics>;
    const auto* original = mounted(frame, output.geometry.stage);
    if (!original)
        return Result::failure({diagnostic("stage.transition_camera_missing",
                                           "Camera output lost its mounted Stage")});
    auto projection = output.geometry.projection;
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
    const core::StageViewOverride sampled{projection, *world};
    const auto definition = std::ranges::find_if(frame.snapshot->outputs, [&](const auto& value) {
        return value.stage == output.geometry.stage && value.camera == output.geometry.camera;
    });
    if (definition == frame.snapshot->outputs.end())
        return Result::failure(
            {diagnostic("stage.transition_camera_missing", "Camera output definition is missing")});
    return core::evaluate_canvas_output(*original, *definition,
                                        {0, 0, frame.viewport.width, frame.viewport.height},
                                        frame.snapshot->desired, {}, {}, &sampled);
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
    const auto& common = request->common;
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
    const auto prepare_effect = [&](const auto& value) -> std::optional<Effect> {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, core::WholeStageFiniteEffect>) {
            if (value.kind == core::compiled::TransitionKind::Dissolve)
                return WholeStage{WorldTransitionVisualKind::Dissolve, {}};
            if (value.kind != core::compiled::TransitionKind::Fade)
                return std::nullopt;
            if (const auto color = parse_transition_color(value.color.value_or("#000000")))
                return WholeStage{WorldTransitionVisualKind::Fade, *color};
            return std::nullopt;
        } else if constexpr (std::is_same_v<T, core::StageNodeBlendKind>) {
            const auto* selected = std::get_if<core::StageNodeOperationTarget>(&domain);
            if (!selected)
                return std::nullopt;
            return NodeBlend{*selected, value == core::StageNodeBlendKind::Slide};
        } else if constexpr (std::is_same_v<T, core::WorldCameraPoseBlend>) {
            const auto* selected = std::get_if<core::StageNodeOperationTarget>(&domain);
            if (!selected || !selected->mount)
                return std::nullopt;
            const auto from = world_camera_endpoint(*source, *selected);
            const auto to = world_camera_endpoint(*target, *selected);
            if (!from || !to || from->key != to->key || from->parent_world != to->parent_world ||
                std::signbit(from->local.scale.x) != std::signbit(to->local.scale.x) ||
                std::signbit(from->local.scale.y) != std::signbit(to->local.scale.y) ||
                std::signbit(from->local.scale.z) != std::signbit(to->local.scale.z)) {
                preparation_failure = core::Diagnostics{
                    diagnostic("stage.transition_world_camera_invalid",
                               "World Camera transition requires matching camera owners, parent "
                               "poses and scale signs in both revisions")};
                return std::nullopt;
            }
            return WorldCameraBlend{to->key, from->local, to->local};
        } else if constexpr (std::is_same_v<T, core::CameraViewBlend>) {
            return CameraBlend{value.source_view, value.target_view};
        } else if constexpr (std::is_same_v<T, core::CameraFocusEffect>) {
            return CameraFocus{value.bounds};
        } else if constexpr (std::is_same_v<T, core::CameraShakeEffect>) {
            return CameraShake{value.amplitude, value.frequency_hz};
        } else if constexpr (std::is_same_v<T, core::CameraPunchEffect>) {
            return CameraPunch{value.translation, value.zoom_delta, value.rotation_degrees};
        } else if constexpr (std::is_same_v<T, core::CameraFlashEffect>) {
            if (const auto color = parse_transition_color(value.color))
                return CameraFlash{*color, value.opacity};
            return std::nullopt;
        } else if constexpr (std::is_same_v<T, core::LayoutFiniteEffect>) {
            return value.target;
        } else if constexpr (std::is_same_v<T, core::MaterialParameterFiniteEffect>) {
            const auto from = render_material_parameter_value(value.source_value);
            const auto to = render_material_parameter_value(value.target_value);
            if (!from || !to || from->index() != to->index())
                return std::nullopt;
            MaterialBlend blend{{}, value.target.parameter, *from, *to};
            const auto keys = core::stage_material_operation_nodes(*target->snapshot, value.target);
            for (const auto& key : keys) {
                const auto* stage = mounted(*target, key.mount);
                if (!stage)
                    continue;
                const auto selected = std::ranges::find_if(
                    stage->nodes, [&](const auto& node) { return node.key == key; });
                if (selected == stage->nodes.end())
                    continue;
                const auto matches_material = [&](const StageSpriteResource& sprite) {
                    return sprite.visual.material &&
                           sprite.visual.material->material == value.target.material;
                };
                for (const auto& [sprite_key, sprite] : target->sprites) {
                    if (sprite_key.node != selected->occurrence || !matches_material(sprite) ||
                        literal_parameter(sprite, value.target.parameter) !=
                            std::optional{value.target_value})
                        continue;
                    const auto before = source->sprites.find(sprite_key);
                    // A more specific override can suppress an inherited
                    // material-wide/definition update. Do not tween it.
                    if (before != source->sprites.end() && matches_material(before->second) &&
                        literal_parameter(before->second, value.target.parameter) ==
                            std::optional{value.source_value})
                        blend.sprites.push_back(sprite_key);
                }
            }
            return blend;
        } else if constexpr (std::is_same_v<T, core::SpriteTrackPlayback>) {
            const auto* selected = std::get_if<core::StageNodeOperationTarget>(&domain);
            if (!selected)
                return std::nullopt;
            bool found = false;
            for (const auto& output : target->outputs) {
                const auto* stage = mounted(*target, output.geometry.stage);
                const auto* root = stage ? operation_node(*target, *stage, *selected) : nullptr;
                if (!root)
                    continue;
                for (const auto& sprite : output.geometry.sprites) {
                    if (!descendant(*stage, sprite.node, root))
                        continue;
                    found = true;
                    const auto resource =
                        target->sprites.find({sprite.node, sprite.attachment_index});
                    if (resource == target->sprites.end() ||
                        std::ranges::none_of(resource->second.tracks, [&](const auto& track) {
                            return track.id == value.clip.text();
                        }))
                        return std::nullopt;
                }
            }
            if (found)
                return SpriteTrackEffect{*selected, value.clip.text(), value.cues, {}};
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
        } else {
            return std::nullopt;
        }
    };
    auto effect = std::visit(
        [&](const auto& value) -> std::optional<Effect> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::StageNodeFiniteEffect> ||
                          std::is_same_v<T, core::CameraFiniteEffect>)
                return std::visit(prepare_effect, value.effect);
            else
                return prepare_effect(value);
        },
        request->effect);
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
    update_whole_stage();
    acknowledge(delivery.metadata, core::BackendOperationRunning{});
    return Result::success();
}

void StageTransitionBackend::advance(const core::RuntimeClockUpdate& clocks)
{
    m_gameplay.advance(clocks.gameplay_delta);
    m_unscaled.advance(clocks.unscaled_presentation_delta);
    for (auto it = m_active.begin(); it != m_active.end();) {
        const auto sample = clock(it->common.clock).sample(it->tween);
        if (sample) {
            emit_cues(*it,
                      sample->completed
                          ? static_cast<std::uint64_t>(it->common.duration.count())
                          : static_cast<std::uint64_t>(
                                static_cast<double>(it->common.duration.count()) * sample->value));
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
    m_gameplay.reset();
    m_unscaled.reset();
}
std::vector<core::BackendOperationAcknowledgement> StageTransitionBackend::take_acknowledgements()
{
    return std::exchange(m_acknowledgements, {});
}
std::vector<CharacterGestureCueCrossing> StageTransitionBackend::take_gesture_cues()
{
    return std::exchange(m_gesture_cues, {});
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
        m_gesture_cues.push_back({active.metadata.operation, id, cue});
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
                                                       progress(active)};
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
        for (const auto revision : {active.common.revisions.source, active.common.revisions.target})
            if (std::ranges::find(result, revision) == result.end())
                result.push_back(revision);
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
    if (finite && std::holds_alternative<core::WholeStageFiniteEffect>(finite->effect)) {
        add_frame(finite->common.revisions.source);
        add_frame(finite->common.revisions.target);
    }
    for (const auto* frame : frames) {
        demand.add_frame(*frame);
        for (const auto& output : frame->outputs) {
            if (!direct_canvas_output(output))
                continue;
            const auto add_blend = [&](const auto& revisions) {
                for (const auto key : {revisions.source, revisions.target})
                    if (const auto* endpoint = resolve(key))
                        if (const auto* match = matching_output(*endpoint, output);
                            match && !match->world)
                            demand.add_output(*endpoint, *match);
            };
            for (const auto& active : m_active) {
                if (std::holds_alternative<NodeBlend>(active.effect))
                    add_blend(active.common.revisions);
                else if (std::holds_alternative<CameraFlash>(active.effect))
                    demand.add_quads(1);
            }
            if (pending_node &&
                std::holds_alternative<core::StageNodeBlendKind>(pending_node->effect))
                add_blend(finite->common.revisions);
            if (pending_camera &&
                std::holds_alternative<core::CameraFlashEffect>(pending_camera->effect))
                demand.add_quads(1);
        }
    }
    return demand;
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
StageTransitionBackend::sample_active_world_outputs(const RealizedStageFrame& candidate) const
{
    using Result = core::Result<std::vector<RealizedStageOutput>, core::Diagnostics>;
    auto outputs = candidate.outputs;
    for (auto& output : outputs) {
        if (!output.world)
            continue;
        const auto* stage = mounted(candidate, output.geometry.stage);
        const auto* camera = stage ? node(*stage, output.geometry.camera) : nullptr;
        if (!camera)
            continue;
        for (const auto& active : m_active) {
            const auto* blend = std::get_if<WorldCameraBlend>(&active.effect);
            if (!blend || blend->camera != camera->key)
                continue;
            auto sampled = sample_world_camera(
                candidate, *stage, *output.world,
                interpolate_world_camera(blend->source, blend->target, progress(active)));
            if (!sampled)
                return Result::failure(std::move(sampled).error());
        }
    }
    return Result::success(std::move(outputs));
}

core::Result<std::vector<RealizedStageOutput>, core::Diagnostics>
StageTransitionBackend::initial_candidate_outputs(
    const RealizedStageFrame& candidate, const core::CoordinatedOperationDelivery& delivery) const
{
    using Result = core::Result<std::vector<RealizedStageOutput>, core::Diagnostics>;
    auto active = sample_active_world_outputs(candidate);
    if (!active)
        return active;
    auto outputs = std::move(active).value();
    const auto* finite = std::get_if<core::FinitePresentationOperation>(&delivery.operation);
    const auto* effect =
        finite ? std::get_if<core::StageNodeFiniteEffect>(&finite->effect) : nullptr;
    if (!effect || !std::holds_alternative<core::WorldCameraPoseBlend>(effect->effect))
        return Result::success(std::move(outputs));
    const auto* source = m_stages.frame(finite->common.revisions.source);
    const auto from = source ? world_camera_endpoint(*source, effect->target) : std::nullopt;
    const auto to = world_camera_endpoint(candidate, effect->target);
    if (!from || !to || from->key != to->key)
        return Result::failure(
            {diagnostic("stage.transition_world_camera_invalid",
                        "World Camera source or candidate pose is unavailable")});
    for (auto& output : outputs) {
        const auto* stage = mounted(candidate, output.geometry.stage);
        const auto* camera = stage ? node(*stage, output.geometry.camera) : nullptr;
        if (output.world && camera && camera->key == to->key) {
            auto sampled = sample_world_camera(candidate, *stage, *output.world,
                                               interpolate_world_camera(from->local, to->local, 0));
            if (!sampled)
                return Result::failure(std::move(sampled).error());
        }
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
        if (output.world) {
            const auto* camera = node(*current_stage, output.geometry.camera);
            if (!camera)
                continue;
            for (const auto& active : m_active) {
                const auto* blend = std::get_if<WorldCameraBlend>(&active.effect);
                if (!blend || blend->camera != camera->key)
                    continue;
                auto sampled = sample_world_camera(
                    *current, *current_stage, *output.world,
                    interpolate_world_camera(blend->source, blend->target, progress(active)));
                if (!sampled)
                    return Result::failure(std::move(sampled).error());
            }
            continue;
        }
        auto items = draws(output);
        // Camera features are sampled before node blend effects so every draw
        // shares the same output geometry.
        for (const auto& active : m_active) {
            const float t = progress(active);
            std::optional<core::compiled::CameraView> view;
            const auto& projection = output.geometry.projection;
            const auto& world = output.geometry.camera_world;
            const core::compiled::CameraView base{
                {projection.reference_size.width / 2.0 + world[12],
                 projection.reference_size.height / 2.0 + world[13]},
                projection.zoom,
                std::atan2(world[1], world[0]) * 180.0 / std::numbers::pi};
            if (const auto* blend = std::get_if<CameraBlend>(&active.effect)) {
                view = interpolate_camera(blend->source, blend->target, t);
            } else {
                const auto envelope = std::sin(std::numbers::pi_v<double> * t);
                if (const auto* focus = std::get_if<CameraFocus>(&active.effect)) {
                    auto focused = base;
                    focused.center = {focus->bounds.x + focus->bounds.width * 0.5,
                                      focus->bounds.y + focus->bounds.height * 0.5};
                    focused.zoom =
                        std::min(projection.reference_size.width / focus->bounds.width,
                                 projection.reference_size.height / focus->bounds.height);
                    view = interpolate_camera(base, focused, static_cast<float>(envelope));
                } else if (const auto* shake = std::get_if<CameraShake>(&active.effect)) {
                    view = base;
                    const auto phase =
                        2 * std::numbers::pi_v<double> * shake->frequency_hz *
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
                continue;
            if (const auto* camera = node(*current_stage, output.geometry.camera))
                for (const auto& attachment : camera->attachments)
                    if (const auto* lens = std::get_if<core::Camera>(&attachment);
                        lens && lens->canvas_containment) {
                        const core::compiled::WorldPresentationSpace space{
                            .size = {projection.reference_size.width,
                                     projection.reference_size.height},
                            .bounds = lens->canvas_containment,
                            .edge_policy = core::compiled::WorldPresentationEdgePolicy::Contain,
                            .views = {}};
                        *view = core::resolve_canvas_camera_view(space, *view);
                    }
            auto geometry = camera_geometry(*current, output, *view);
            if (!geometry)
                return Result::failure(std::move(geometry).error());
            for (auto& item : items) {
                const auto found =
                    std::ranges::find_if(geometry.value().sprites, [&](const auto& sprite) {
                        return sprite.node == item.sprite.node &&
                               sprite.attachment_index == item.sprite.attachment_index;
                    });
                if (found != geometry.value().sprites.end()) {
                    item.sprite.projected = found->projected;
                    set_corners(item, found->corners);
                }
            }
            output.geometry.regions = std::move(geometry.value().regions);
            output.geometry.camera_zoom = geometry.value().camera_zoom;
            output.geometry.projection = geometry.value().projection;
            output.geometry.camera_world = geometry.value().camera_world;
        }
        for (const auto& active : m_active) {
            if (const auto* material = std::get_if<MaterialBlend>(&active.effect)) {
                const auto value =
                    interpolate_uniform(material->source, material->target, progress(active));
                for (auto& item : items) {
                    const StageSpriteKey key{item.sprite.node, item.sprite.attachment_index};
                    if (std::ranges::find(material->sprites, key) == material->sprites.end())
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
                                sprite.displayed_lease, sprite.resource.video_stream});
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
            } else {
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
        output.input_transforms_sampled = output.geometry.admits_input;
        for (const auto& active : m_active)
            if (const auto* flash = std::get_if<CameraFlash>(&active.effect)) {
                auto color = flash->color;
                color.a *= static_cast<float>(
                    flash->opacity * std::sin(std::numbers::pi_v<double> * progress(active)));
                output.batch.draw_colored_quad(output.geometry.viewport, color);
            }
    }
    return Result::success(std::move(outputs));
}

} // namespace noveltea
