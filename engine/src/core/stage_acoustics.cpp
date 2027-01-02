#include "noveltea/core/stage_acoustics.hpp"

#include "noveltea/core/runtime_presentation_contracts.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace noveltea::core {
namespace {

std::optional<Mat4> world_matrix(const MountedStage& stage, std::span<const Transform> locals,
                                 std::size_t index)
{
    if (locals.size() != stage.nodes.size())
        return std::nullopt;
    auto world = local_matrix(locals[index]);
    // Parents always precede their children.
    for (auto parent = stage.nodes[index].parent; world && parent;) {
        const auto found = std::ranges::find(stage.nodes, *parent, &MountedStageNode::occurrence);
        if (found == stage.nodes.end())
            return std::nullopt;
        const auto local =
            local_matrix(locals[static_cast<std::size_t>(found - stage.nodes.begin())]);
        if (!local)
            return std::nullopt;
        world = multiply(*local, *world);
        parent = found->parent;
    }
    return world;
}

const MountedStage* mounted_stage(const StageSnapshot& snapshot, const StageMountKey& key)
{
    const auto found = std::ranges::find(snapshot.stages, key, &MountedStage::key);
    return found == snapshot.stages.end() ? nullptr : &*found;
}

std::optional<AcousticPose> source_pose(const Mat4& world, Vec3 origin)
{
    if (auto pose = acoustic_pose(world, origin))
        return pose;
    // A flattened or mirrored drawing still has a position.
    const auto position = transform_point(world, origin);
    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
        return std::nullopt;
    return AcousticPose{.position = position};
}

Vec3 source_origin(const MountedStageNode& node, const Transform& local, AcousticSourcePoint point)
{
    if (point == AcousticSourcePoint::BoundsCenter && node.canvas_bounds)
        return {node.canvas_bounds->x + node.canvas_bounds->width / 2,
                node.canvas_bounds->y + node.canvas_bounds->height / 2, 0};
    return point == AcousticSourcePoint::Placement ? Vec3{} : local.pivot;
}

std::optional<AcousticPose> canvas_listener_pose(const Mat4& world, Vec3 pivot,
                                                 const CanvasPlacement& placement,
                                                 const Canvas2D& lens)
{
    const auto position = transform_point(world, pivot);
    // A Camera pan is scaled by parallax, so undo it for a listener drawn off the zero plane.
    const float depth =
        (lens.parallax_reference_distance + placement.zpos) / lens.parallax_reference_distance;
    const float angle = std::atan2(world[1], world[0]);
    AcousticPose pose{.position = {(position.x - lens.reference_size.width / 2) * depth,
                                   (position.y - lens.reference_size.height / 2) * depth, 0},
                      .rotation = {0, 0, std::sin(angle / 2), std::cos(angle / 2)}};
    if (!std::isfinite(pose.position.x) || !std::isfinite(pose.position.y) ||
        !std::isfinite(angle) || depth <= 0)
        return std::nullopt;
    return pose;
}

Quaternion rotate(Quaternion a, Quaternion b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Transform with_driver_offset(Transform pose, const Transform& logical, const Transform& final)
{
    const auto shift = [](Vec3& value, Vec3 from, Vec3 to) {
        value = {value.x + to.x - from.x, value.y + to.y - from.y, value.z + to.z - from.z};
    };
    auto result = pose;
    shift(result.position, logical.position, final.position);
    shift(result.scale, logical.scale, final.scale);
    shift(result.pivot, logical.pivot, final.pivot);
    if (logical.rotation != final.rotation) {
        const auto& q = logical.rotation;
        result.rotation = rotate(rotate(pose.rotation, {-q.x, -q.y, -q.z, q.w}), final.rotation);
    }
    return local_matrix(result) ? result : pose;
}

struct LogicalSample {
    std::vector<Transform> poses;
    std::map<StageOccurrenceId, StageAudioLevels> levels;
};

std::optional<LogicalSample> logical_sample(const MountedStage& stage,
                                            const StageDesiredState& desired,
                                            const StageEvaluationSamples& samples)
{
    auto evaluated = evaluate_stage(stage, desired, samples);
    if (!evaluated)
        return std::nullopt;
    LogicalSample result;
    result.poses.reserve(evaluated.value().size());
    for (const auto& node : evaluated.value()) {
        result.poses.push_back(node.transform.local);
        if (node.audio)
            result.levels.emplace(node.occurrence, *node.audio);
    }
    return result;
}

StageAudioLevels with_driver_offset(const StageAudioLevels& levels, const StageAcousticLevels& live)
{
    const auto shift = [](std::string_view path, float value, float from, float to) {
        return static_cast<float>(std::get<double>(
            constrain_stage_parameter(path, double{value + to - from}, double{value})));
    };
    return {shift("audioSource.gain", levels.gain, live.logical.gain, live.final.gain),
            shift("audioSource.pitch", levels.pitch, live.logical.pitch, live.final.pitch)};
}

const Camera* node_lens(const MountedStage& stage, StageOccurrenceId camera)
{
    const auto node = std::ranges::find(stage.nodes, camera, &MountedStageNode::occurrence);
    if (node == stage.nodes.end())
        return nullptr;
    for (const auto& attachment : node->attachments)
        if (const auto* lens = std::get_if<Camera>(&attachment))
            return lens;
    return nullptr;
}

// Whether the view still matches a committed Camera pose, lens and rectangle.
bool same_camera(const MountedStage& before, std::span<const Transform> before_poses,
                 const StageOutputSnapshot* before_output, const MountedStage& after,
                 std::span<const Transform> after_poses, const StageOutputSnapshot& output)
{
    if (!before_output || before_output->camera != output.camera ||
        before_output->target != output.target)
        return false;
    const auto* old_lens = node_lens(before, output.camera);
    const auto* new_lens = node_lens(after, output.camera);
    if (!old_lens || !new_lens || *old_lens != *new_lens)
        return false;
    const auto world = [&](const MountedStage& stage, std::span<const Transform> poses) {
        const auto node =
            std::ranges::find(stage.nodes, output.camera, &MountedStageNode::occurrence);
        return world_matrix(stage, poses, static_cast<std::size_t>(node - stage.nodes.begin()));
    };
    const auto old_world = world(before, before_poses);
    return old_world && old_world == world(after, after_poses);
}

} // namespace

StageEvaluationSamples stage_acoustic_inputs(const StageEvaluationSamples& samples)
{
    StageEvaluationSamples result;
    result.motion_replace = samples.motion_replace;
    result.finite = samples.finite;
    result.lens_finite = samples.lens_finite;
    result.motion_additive = samples.motion_additive;
    result.disposable = samples.disposable;
    result.inputs = samples.inputs;
    const auto audio_only = [](const StageParameterOverride& values) {
        StageParameterOverride kept;
        for (const auto& [path, value] : values)
            if (path.starts_with("audioSource."))
                kept.emplace(path, value);
        return kept;
    };
    const auto copy = [&](const auto& from, auto& to) {
        for (const auto& [node, values] : from)
            if (auto kept = audio_only(values); !kept.empty())
                to.emplace(node, std::move(kept));
    };
    copy(samples.parameter_motion_replace, result.parameter_motion_replace);
    copy(samples.parameter_motion_finite, result.parameter_motion_finite);
    copy(samples.parameter_motion_additive, result.parameter_motion_additive);
    for (const auto& [node, sample] : samples.controllers) {
        auto parameters = audio_only(sample.stage_parameters);
        if (sample.transform != TransformOverride{} || sample.camera_zoom || sample.camera_fov ||
            !parameters.empty())
            result.controllers.emplace(
                node, StageControllerSample{.transform = sample.transform,
                                            .camera_zoom = sample.camera_zoom,
                                            .camera_fov = sample.camera_fov,
                                            .stage_parameters = std::move(parameters)});
    }
    return result;
}

const StageOutputSnapshot* default_listening_output(const StageSnapshot& snapshot,
                                                    const StageMountKey& mount)
{
    const StageOutputSnapshot* selected = nullptr;
    for (const auto& output : snapshot.outputs) {
        const auto* viewport = std::get_if<ViewportOutput>(&output.target);
        if (output.stage == mount && viewport && viewport->visible &&
            (!selected || output.authored_index < selected->authored_index))
            selected = &output;
    }
    return selected;
}

void elect_stage_listener(const MountedStage& stage, Size reference_size, StageAcousticMount& mount)
{
    mount.listener.reset();
    mount.listener_unavailable = false;
    if (!stage.audio_listener) {
        if (mount.view)
            if (const auto pose = acoustic_pose(mount.view->camera_world))
                mount.listener = {*pose, mount.view->projection, mount.view->viewport};
        return;
    }
    const auto node = std::ranges::find_if(stage.nodes, [&](const auto& candidate) {
        return !candidate.transient && candidate.key.address == *stage.audio_listener;
    });
    const Rect whole{0, 0, reference_size.width, reference_size.height};
    AcousticListener listener{{},
                              stage.space == StageSpace::Canvas2D
                                  ? CameraProjection{Canvas2D{.reference_size = reference_size}}
                                  : CameraProjection{Perspective3D{}},
                              whole};
    if (mount.view) {
        listener.projection = mount.view->projection;
        listener.viewport = mount.view->viewport;
    }
    std::optional<AcousticPose> pose;
    if (node != stage.nodes.end()) {
        const auto index = static_cast<std::size_t>(node - stage.nodes.begin());
        const bool suppressed = index < mount.suppressed.size() && mount.suppressed[index];
        if (!suppressed)
            if (const auto world = world_matrix(stage, mount.final, index)) {
                const auto pivot = mount.final[index].pivot;
                const auto* canvas = std::get_if<Canvas2D>(&listener.projection);
                pose = canvas ? canvas_listener_pose(*world, pivot, node->canvas, *canvas)
                              : acoustic_pose(*world, pivot);
            }
    }
    if (!pose) {
        mount.listener_unavailable = true;
        return;
    }
    listener.pose = *pose;
    mount.listener = listener;
}

StageAcousticFrame refresh_stage_acoustics(const StageAcousticFrame& live,
                                           std::shared_ptr<const StageSnapshot> snapshot)
{
    StageAcousticFrame result{.snapshot = std::move(snapshot),
                              .reference_size = live.reference_size,
                              .inputs = live.inputs,
                              .mounts = {},
                              .videos = live.videos};
    if (!result.snapshot)
        return result;
    const Rect whole{0, 0, live.reference_size.width, live.reference_size.height};
    for (const auto& stage : result.snapshot->stages) {
        const auto next = logical_sample(stage, result.snapshot->desired, live.inputs);
        if (!next)
            continue;
        const auto* poses = &next->poses;
        StageAcousticMount mount{
            .key = stage.key, .logical = *poses, .final = *poses, .view = {}, .listener = {}};
        const auto sampled = std::ranges::find(live.mounts, stage.key, &StageAcousticMount::key);
        const auto* before = live.snapshot ? mounted_stage(*live.snapshot, stage.key) : nullptr;
        std::optional<LogicalSample> old_sample;
        if (sampled != live.mounts.end() && before && sampled->final.size() == before->nodes.size())
            old_sample = logical_sample(*before, live.snapshot->desired, live.inputs);
        const auto* committed = old_sample ? &old_sample->poses : nullptr;
        for (const auto& [node, levels] : next->levels) {
            StageAcousticLevels mixed{levels, levels};
            if (old_sample) {
                const auto was = old_sample->levels.find(node);
                const auto now = sampled->levels.find(node);
                if (was != old_sample->levels.end() && now != sampled->levels.end())
                    mixed =
                        was->second == levels
                            ? now->second
                            : StageAcousticLevels{levels, with_driver_offset(levels, now->second)};
            }
            mount.levels.emplace(node, mixed);
        }
        if (committed)
            for (std::size_t i = 0; i < stage.nodes.size(); ++i) {
                // Nodes rarely move between revisions, so check the same index first.
                std::size_t old = i;
                if (old >= before->nodes.size() ||
                    before->nodes[old].occurrence != stage.nodes[i].occurrence)
                    old = static_cast<std::size_t>(
                        std::ranges::find(before->nodes, stage.nodes[i].occurrence,
                                          &MountedStageNode::occurrence) -
                        before->nodes.begin());
                if (old == before->nodes.size())
                    continue;
                if (old < sampled->suppressed.size() && sampled->suppressed[old]) {
                    if (mount.suppressed.empty())
                        mount.suppressed.resize(stage.nodes.size(), false);
                    mount.suppressed[i] = true;
                }
                if ((*committed)[old] == (*poses)[i]) {
                    mount.logical[i] = sampled->logical[old];
                    mount.final[i] = sampled->final[old];
                } else {
                    mount.final[i] =
                        with_driver_offset((*poses)[i], sampled->logical[old], sampled->final[old]);
                }
            }
        if (const auto* output = default_listening_output(*result.snapshot, stage.key)) {
            if (committed && sampled->view &&
                same_camera(*before, *committed,
                            default_listening_output(*live.snapshot, stage.key), stage, *poses,
                            *output)) {
                mount.view = sampled->view;
            } else {
                const auto camera =
                    std::ranges::find(stage.nodes, output->camera, &MountedStageNode::occurrence);
                if (camera != stage.nodes.end())
                    if (const auto world =
                            world_matrix(stage, mount.final,
                                         static_cast<std::size_t>(camera - stage.nodes.begin())))
                        if (const auto lens =
                                sample_camera_lens(stage, *output, live.inputs, *world))
                            mount.view = StageAcousticView{
                                output->camera, lens->projection, lens->world,
                                viewport_output_rect(std::get<ViewportOutput>(output->target),
                                                     whole)};
            }
        }
        elect_stage_listener(stage, result.reference_size, mount);
        result.mounts.push_back(std::move(mount));
    }
    return result;
}

std::optional<StageAcousticTarget> resolve_stage_acoustic_target(const StageAcousticFrame& frame,
                                                                 const std::optional<RoomId>& room,
                                                                 const AudioSpatialOrigin& origin)
{
    if (!frame.snapshot)
        return std::nullopt;
    const auto& snapshot = *frame.snapshot;
    const auto* exact = std::get_if<StageNodeKey>(&origin);
    const auto* actor = std::get_if<ActorAudioOrigin>(&origin);
    const auto* anchor = std::get_if<compiled::RoomAnchorAudioSpatialBinding>(&origin);
    if (anchor && room != anchor->room)
        return std::nullopt;
    const auto point = exact    ? AcousticSourcePoint::Pivot
                       : anchor ? AcousticSourcePoint::BoundsCenter
                                : AcousticSourcePoint::Placement;

    const auto matches = [&](const MountedStageNode& node) {
        if (node.transient)
            return false;
        if (exact)
            return node.key == *exact;
        if (actor) {
            if (actor->mount && node.key.mount != *actor->mount)
                return false;
            const auto found = snapshot.semantic_bindings.find(node.key);
            const auto* character = found == snapshot.semantic_bindings.end()
                                        ? nullptr
                                        : std::get_if<StageCharacterBinding>(&found->second);
            return character && character->actor == actor->actor;
        }
        const auto* mount = std::get_if<CurrentRoomPresentationOwner>(&node.key.mount.owner);
        if (mount ? mount->room != anchor->room
                  : !std::holds_alternative<ContinuousStagePresentationOwner>(node.key.mount.owner))
            return false;
        const StageNodeAddress semantic{{}, {stage_semantic_node("anchor", anchor->anchor)}};
        return node.key.address == semantic ||
               (node.anchor && node.key.address.composition_instances.empty() &&
                !node.key.address.terminal.empty() &&
                node.key.address.terminal.back().text() == anchor->anchor.text());
    };
    std::optional<StageAcousticTarget> result;
    for (const auto& mount : frame.mounts) {
        const auto* stage = mounted_stage(snapshot, mount.key);
        if (!stage)
            continue;
        const auto node = std::ranges::find_if(stage->nodes, matches);
        if (node == stage->nodes.end())
            continue;
        const auto index = static_cast<std::size_t>(node - stage->nodes.begin());
        if (index < mount.suppressed.size() && mount.suppressed[index])
            continue;
        const auto world = world_matrix(*stage, mount.final, index);
        const auto pose = world
                              ? source_pose(*world, source_origin(*node, mount.final[index], point))
                              : std::nullopt;
        if (!pose)
            continue;
        const auto canvas =
            stage->space == StageSpace::Canvas2D
                ? std::optional{AcousticCanvasPlacement{node->canvas.zpos, node->canvas.zzoom}}
                : std::nullopt;
        // Prefer a Stage that can be heard when one target is presented on several.
        if (!result || mount.listener)
            result.emplace(StageAcousticTarget{mount.key, stage->reset, node->occurrence, *pose,
                                               canvas, point});
        if (mount.listener)
            break;
    }
    return result;
}

std::optional<StageAcousticTarget>
resolve_stage_acoustic_occurrence(const StageAcousticFrame& frame, StageOccurrenceId id)
{
    if (!frame.snapshot)
        return std::nullopt;
    for (const auto& mount : frame.mounts) {
        const auto* stage = mounted_stage(*frame.snapshot, mount.key);
        if (!stage)
            continue;
        const auto node = std::ranges::find(stage->nodes, id, &MountedStageNode::occurrence);
        if (node == stage->nodes.end())
            continue;
        const auto index = static_cast<std::size_t>(node - stage->nodes.begin());
        if (index < mount.suppressed.size() && mount.suppressed[index])
            return std::nullopt;
        const auto world = world_matrix(*stage, mount.final, index);
        const auto pose = world ? source_pose(*world, source_origin(*node, mount.final[index],
                                                                    AcousticSourcePoint::Pivot))
                                : std::nullopt;
        if (!pose)
            return std::nullopt;
        return StageAcousticTarget{
            mount.key,
            stage->reset,
            id,
            *pose,
            stage->space == StageSpace::Canvas2D
                ? std::optional{AcousticCanvasPlacement{node->canvas.zpos, node->canvas.zzoom}}
                : std::nullopt,
            AcousticSourcePoint::Pivot};
    }
    return std::nullopt;
}

const StageAcousticMount* find_acoustic_mount(const StageAcousticFrame& frame,
                                              const StageAcousticTarget& target)
{
    const auto* stage = frame.snapshot ? mounted_stage(*frame.snapshot, target.mount) : nullptr;
    if (!stage || stage->reset != target.mount_reset)
        return nullptr;
    const auto mount = std::ranges::find(frame.mounts, target.mount, &StageAcousticMount::key);
    return mount == frame.mounts.end() ? nullptr : &*mount;
}

bool track_stage_acoustic_target(const StageAcousticFrame& frame, StageAcousticTarget& target)
{
    const auto* mount = find_acoustic_mount(frame, target);
    const auto* stage = mount ? mounted_stage(*frame.snapshot, target.mount) : nullptr;
    if (!stage)
        return false;
    const auto node = std::ranges::find(stage->nodes, target.node, &MountedStageNode::occurrence);
    if (node == stage->nodes.end())
        return false;
    const auto index = static_cast<std::size_t>(node - stage->nodes.begin());
    if (index < mount->suppressed.size() && mount->suppressed[index])
        return false;
    const auto world = world_matrix(*stage, mount->final, index);
    const auto pose =
        world ? source_pose(*world, source_origin(*node, mount->final[index], target.point))
              : std::nullopt;
    if (!pose)
        return true; // Still present, but momentarily unusable. Keep the last pose.
    target.pose = *pose;
    if (target.canvas)
        target.canvas = AcousticCanvasPlacement{node->canvas.zpos, node->canvas.zzoom};
    return true;
}

} // namespace noveltea::core
