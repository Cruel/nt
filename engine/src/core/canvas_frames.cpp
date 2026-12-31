#include "canvas_frames.hpp"

#include "noveltea/core/stage_motion.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace noveltea::core {
namespace {

Result<void, Diagnostics> fail(std::string code, std::string message)
{
    return Result<void, Diagnostics>::failure(
        {{.code = std::move(code), .message = std::move(message)}});
}

Result<void, Diagnostics> needs_isolation(const MountedStageNode& node)
{
    std::string name;
    for (const auto& segment : node.key.address.terminal)
        name += (name.empty() ? "" : "/") + segment.text();
    return fail("spatial.clip_requires_isolation",
                "The child clip of Stage Node '" + name +
                    "' can turn away from the axes. Flatten the node and give it bounds.");
}

const Rect* child_clip(const MountedStageNode& node) noexcept
{
    const auto* compositing = stage_compositing(node.attachments);
    return compositing && compositing->clip ? &*compositing->clip : nullptr;
}

bool isolates(const MountedStageNode& node) noexcept { return node.flatten && node.flatten_bounds; }

std::array<Vec2, 4> transformed_corners(const Mat4& matrix, Rect rect)
{
    const auto point = [&](float x, float y) {
        const auto p = transform_point(matrix, {x, y, 0});
        return Vec2{p.x, p.y};
    };
    return {point(rect.x, rect.y), point(rect.x + rect.width, rect.y),
            point(rect.x + rect.width, rect.y + rect.height), point(rect.x, rect.y + rect.height)};
}

bool finite(const std::array<Vec2, 4>& corners)
{
    return std::ranges::all_of(corners,
                               [](Vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); });
}

// Empty unless every edge stays on an axis, allowing quarter turns and mirrors.
std::optional<Rect> aligned_rectangle(const std::array<Vec2, 4>& p)
{
    if (!finite(p))
        return std::nullopt;
    const Vec2 across{p[1].x - p[0].x, p[1].y - p[0].y}, down{p[3].x - p[0].x, p[3].y - p[0].y};
    const float reach =
        std::max({std::abs(p[0].x), std::abs(p[0].y), std::abs(p[2].x), std::abs(p[2].y)});
    const float tolerance = std::max(0.01f, reach * 2e-6f);
    const auto small = [&](float a, float b) {
        return std::abs(a) <= tolerance && std::abs(b) <= tolerance;
    };
    if (!small(across.y, down.x) && !small(across.x, down.y))
        return std::nullopt;
    const auto [left, right] = std::minmax({p[0].x, p[1].x, p[2].x, p[3].x});
    const auto [top, bottom] = std::minmax({p[0].y, p[1].y, p[2].y, p[3].y});
    return Rect{left, top, right - left, bottom - top};
}

Rect intersect(Rect a, Rect b)
{
    const float left = std::max(a.x, b.x), top = std::max(a.y, b.y);
    return {left, top, std::max(0.0f, std::min(a.x + a.width, b.x + b.width) - left),
            std::max(0.0f, std::min(a.y + a.height, b.y + b.height) - top)};
}

const MountedStageNode* find_node(const MountedStage& stage, StageOccurrenceId id)
{
    const auto found = std::ranges::find(stage.nodes, id, &MountedStageNode::occurrence);
    return found == stage.nodes.end() ? nullptr : &*found;
}

const MountedStageNode* parent_of(const MountedStage& stage, const MountedStageNode& node)
{
    return node.parent ? find_node(stage, *node.parent) : nullptr;
}

template<class Visitor>
void visit_chain(const MountedStage& stage, const MountedStageNode* node, Visitor visit)
{
    for (; node; node = parent_of(stage, *node))
        visit(*node);
}

// Every node whose pose decides whether this clip is axis-aligned.
template<class Visitor>
void visit_clip_poses(const MountedStage& stage, const MountedStageNode& owner, Visitor visit)
{
    const auto* node = &owner;
    for (; node && !isolates(*node); node = parent_of(stage, *node))
        visit(*node);
    if (node)
        return;
    for (const auto& candidate : stage.nodes)
        if (std::ranges::any_of(candidate.attachments, [](const auto& attachment) {
                return std::holds_alternative<Camera>(attachment);
            }))
            visit_chain(stage, &candidate, visit);
}

bool tilted(const MountedStageNode& node)
{
    const auto& q = node.authored_transform.rotation;
    return std::abs(1 - 2 * (q.y * q.y + q.z * q.z)) > 1e-4f &&
           std::abs(2 * (q.x * q.y + q.w * q.z)) > 1e-4f;
}

// A turn always breaks alignment. A changing scale does so only below a tilted ancestor.
const MountedStageNode* turned_clip(const MountedStage& stage, StageOccurrenceId moved,
                                    bool scale_only)
{
    if (stage.space != StageSpace::Canvas2D)
        return nullptr;
    for (const auto& owner : stage.nodes) {
        if (!child_clip(owner))
            continue;
        bool reached = false, tilt = false;
        visit_clip_poses(stage, owner, [&](const auto& node) {
            reached |= node.occurrence == moved;
            tilt |= tilted(node);
        });
        if (reached && (!scale_only || tilt))
            return &owner;
    }
    return nullptr;
}

bool has_child_clip(const MountedStage& stage) noexcept
{
    return stage.space == StageSpace::Canvas2D &&
           std::ranges::any_of(stage.nodes,
                               [](const auto& node) { return child_clip(node) != nullptr; });
}

} // namespace

bool uses_canvas_frames(const MountedStage& stage) noexcept
{
    return has_child_clip(stage) || std::ranges::any_of(stage.nodes, isolates);
}

bool rotates_canvas_clip(const MountedStage& stage, StageOccurrenceId node)
{
    return turned_clip(stage, node, false) != nullptr;
}

Result<void, Diagnostics> validate_stage_transform_ease(const MountedStage& stage,
                                                        StageOccurrenceId node,
                                                        const Transform& from, const Transform& to,
                                                        const StageDirectWrite& write)
{
    if (write.names(StageNodeChannel::Scale)) {
        const auto crosses = [](float a, float b) { return !(a * b > 0); };
        if (crosses(from.scale.x, to.scale.x) || crosses(from.scale.y, to.scale.y) ||
            crosses(from.scale.z, to.scale.z))
            return fail("spatial.scale_crosses_zero",
                        "An eased scale cannot reach or cross zero. Change its sign instantly.");
        if (from.scale != to.scale)
            if (const auto* owner = turned_clip(stage, node, true))
                return needs_isolation(*owner);
    }
    if (write.names(StageNodeChannel::Rotation)) {
        // Opposite quaternions are one orientation.
        const auto &a = from.rotation, &b = to.rotation;
        const auto near = [&](float sign) {
            return std::max({std::abs(a.x - sign * b.x), std::abs(a.y - sign * b.y),
                             std::abs(a.z - sign * b.z), std::abs(a.w - sign * b.w)}) <= 1e-6f;
        };
        if (!near(1) && !near(-1))
            if (const auto* owner = turned_clip(stage, node, false))
                return needs_isolation(*owner);
    }
    return Result<void, Diagnostics>::success();
}

Result<std::vector<std::optional<Rect>>, Diagnostics>
resolve_canvas_frames(const MountedStage& stage, std::span<const Mat4> projected,
                      std::map<StageOccurrenceId, CanvasGroupFrame>& groups)
{
    using Output = Result<std::vector<std::optional<Rect>>, Diagnostics>;
    // The frame a subtree draws in, and the clips accumulated inside that frame.
    struct Scope {
        std::optional<Mat4> inverse = identity_matrix;
        Mat4 frame = identity_matrix;
        std::optional<Rect> bounds, clip;
    };
    std::map<StageOccurrenceId, Scope> scopes;
    std::vector<std::optional<Rect>> clips;
    clips.reserve(stage.nodes.size());
    for (std::size_t i = 0; i < stage.nodes.size(); ++i) {
        const auto& node = stage.nodes[i];
        Scope scope;
        if (node.parent) {
            const auto parent = scopes.find(*node.parent);
            if (parent == scopes.end())
                return Output::failure({{.code = "spatial.missing_parent",
                                         .message = "Canvas node precedes its parent"}});
            scope = parent->second;
        }
        if (node.flatten) {
            CanvasGroupFrame group{.clip = scope.clip};
            if (node.flatten_bounds) {
                if (!finite(transformed_corners(projected[i], *node.flatten_bounds)))
                    return Output::failure(
                        {{.code = "spatial.invalid_flatten_bounds",
                          .message = "Flatten bounds have no finite projected extent"}});
                scope.frame = projected[i];
                // A collapsed pose has no inverse and draws nothing.
                scope.inverse = inverse_affine(projected[i]);
                scope.bounds = group.bounds = node.flatten_bounds;
            } else {
                group.shared_bounds = scope.bounds;
            }
            group.frame = scope.frame;
            group.frame_inverse = scope.inverse;
            groups.insert_or_assign(node.occurrence, group);
            scope.clip.reset();
        }
        clips.push_back(scope.clip);
        if (const auto* clip = child_clip(node); clip && scope.inverse) {
            // An isolated owner reads its clip in its own frame, free of round-off.
            const auto local = isolates(node) ? std::optional{*clip}
                                              : aligned_rectangle(transformed_corners(
                                                    multiply(*scope.inverse, projected[i]), *clip));
            if (!local)
                return Output::failure(needs_isolation(node).error());
            scope.clip = scope.clip ? intersect(*scope.clip, *local) : *local;
        }
        scopes.emplace(node.occurrence, std::move(scope));
    }
    return Output::success(std::move(clips));
}

Result<void, Diagnostics>
validate_canvas_clip_alignment(const MountedStage& stage,
                               std::span<const StageOutputSnapshot> outputs,
                               std::span<const EvaluatedStageNode> evaluated)
{
    if (!has_child_clip(stage))
        return Result<void, Diagnostics>::success();
    for (const auto& output : outputs) {
        if (output.stage != stage.key)
            continue;
        const auto camera =
            std::ranges::find(evaluated, output.camera, &EvaluatedStageNode::occurrence);
        const auto view = camera == evaluated.end() ? std::optional<Mat4>{}
                                                    : inverse_affine(camera->transform.world);
        if (!view)
            continue;
        std::vector<Mat4> projected;
        projected.reserve(evaluated.size());
        for (const auto& node : evaluated)
            projected.push_back(multiply(*view, node.transform.world));
        std::map<StageOccurrenceId, CanvasGroupFrame> groups;
        if (auto resolved = resolve_canvas_frames(stage, projected, groups); !resolved)
            return Result<void, Diagnostics>::failure(std::move(resolved).error());
    }
    return Result<void, Diagnostics>::success();
}

static Result<void, Diagnostics> validate_track(const MountedStage& stage,
                                                StageOccurrenceId binding, MotionTrackRefKind kind,
                                                const MotionTrack& track, bool bound)
{
    if (!has_child_clip(stage))
        return Result<void, Diagnostics>::success();
    auto channels = motion_track_channels(track);
    if (!channels)
        return Result<void, Diagnostics>::failure(std::move(channels).error());
    for (const auto& channel : channels.value()) {
        if (channel.model_node ||
            (channel.property != MotionProperty::Rotation &&
             channel.property != MotionProperty::Scale) ||
            (!bound && channel.target.empty()))
            continue;
        const auto target = resolve_motion_target_occurrence(stage, binding, kind, channel.target);
        if (!target)
            continue;
        if (const auto* owner =
                turned_clip(stage, *target, channel.property == MotionProperty::Scale))
            return needs_isolation(*owner);
    }
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> validate_canvas_clip_track(const MountedStage& stage,
                                                     StageOccurrenceId binding,
                                                     MotionTrackRefKind kind,
                                                     const MotionTrack& track)
{
    return validate_track(stage, binding, kind, track, true);
}

Result<void, Diagnostics> validate_canvas_clip_motion(const StageSnapshot& snapshot,
                                                      const MountedStage& stage)
{
    if (!has_child_clip(stage))
        return Result<void, Diagnostics>::success();
    auto evaluated = evaluate_stage(stage, {}, {}, {});
    if (!evaluated)
        return Result<void, Diagnostics>::failure(std::move(evaluated).error());
    if (auto aligned = validate_canvas_clip_alignment(stage, snapshot.outputs, evaluated.value());
        !aligned)
        return aligned;
    for (const auto& node : stage.nodes) {
        for (const auto& driver : node.reactive_drivers)
            if (driver.property == ReactiveProperty::Rotation ||
                driver.property == ReactiveProperty::Scale)
                if (const auto* owner = turned_clip(stage, node.occurrence,
                                                    driver.property == ReactiveProperty::Scale))
                    return needs_isolation(*owner);
        if (node.ambient_motion)
            if (auto valid = validate_canvas_clip_track(
                    stage, node.occurrence, MotionTrackRefKind::Inline, *node.ambient_motion);
                !valid)
                return valid;
        for (const auto& entry : node.motion) {
            if (!entry.track)
                continue;
            if (const auto* track = find_motion_track(
                    snapshot.motion_tracks, inline_motion_tracks(stage, node), *entry.track))
                if (auto valid = validate_canvas_clip_track(stage, node.occurrence,
                                                            entry.track->kind, *track);
                    !valid)
                    return valid;
        }
        // An inline track may start at any time, so an unbound one counts too, except for the
        // channels that only a binding can give a target.
        const auto* composition = std::get_if<CompositionId>(&node.authored.record);
        const std::vector<MotionTrack>* tracks = &stage.motion_tracks;
        if (composition) {
            const auto found = stage.composition_motion_tracks.find(*composition);
            tracks = found == stage.composition_motion_tracks.end() ? nullptr : &found->second;
        }
        if (tracks)
            for (const auto& track : *tracks)
                if (auto valid = validate_track(
                        stage, node.occurrence, MotionTrackRefKind::Inline, track,
                        std::ranges::any_of(node.motion,
                                            [&](const auto& entry) {
                                                return entry.track ==
                                                       MotionTrackRef{MotionTrackRefKind::Inline,
                                                                      track.id};
                                            }));
                    !valid)
                    return valid;
    }
    return Result<void, Diagnostics>::success();
}

} // namespace noveltea::core
