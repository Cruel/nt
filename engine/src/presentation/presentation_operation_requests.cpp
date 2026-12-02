#include "noveltea/presentation/presentation_operation_requests.hpp"
#include "noveltea/core/spatial_stage.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <type_traits>

namespace noveltea::core {
namespace {
Diagnostic diagnostic(std::string code, std::string message)
{
    return {.code = std::move(code), .message = std::move(message)};
}

bool gameplay_owner(const PresentationOwner& owner) noexcept
{
    return presentation_authority(owner) == PresentationAuthority::Gameplay;
}

} // namespace

namespace {
template<class... Ids> StageNodeId semantic_node(std::string_view kind, const Ids&... ids)
{
    return stage_semantic_node(kind, ids...);
}
} // namespace

StageNodeAddress stage_motion_address(const MotionOperationTarget& target)
{
    return std::visit(
        [](const auto& value) -> StageNodeAddress {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, EnvironmentMotionOperationTarget>) {
                return {{}, {semantic_node("environment", value.environment)}};
            } else if constexpr (std::is_same_v<T, ActorLayerMotionOperationTarget>) {
                return stage_actor_layer_address(value.actor, value.layer);
            } else {
                if (!value.occurrence)
                    return {{},
                            {semantic_node("interactable-placement", value.interactable,
                                           value.placement.placement_id)}};
                return std::visit(
                    [](const auto& occurrence) -> StageNodeAddress {
                        using O = std::decay_t<decltype(occurrence)>;
                        if constexpr (std::is_same_v<O, RoomInteractableEntryId>)
                            return {{}, {semantic_node("interactable-entry", occurrence)}};
                        else if constexpr (std::is_same_v<O, DynamicInteractableMotionOccurrence>)
                            return {
                                {},
                                {semantic_node("interactable-dynamic", occurrence.interactable)}};
                        else
                            return {
                                {},
                                {semantic_node("interactable-fallback", occurrence.interactable)}};
                    },
                    *value.occurrence);
            }
        },
        target);
}

namespace {
template<class Snapshot>
auto mounted_motion_visual_impl(Snapshot& snapshot, const MotionOperationTarget& target)
    -> std::conditional_t<std::is_const_v<Snapshot>, const compiled::AnimationVisual*,
                          compiled::AnimationVisual*>
{
    using Result = std::conditional_t<std::is_const_v<Snapshot>, const compiled::AnimationVisual*,
                                      compiled::AnimationVisual*>;
    const auto address = stage_motion_address(target);
    Result result = nullptr;
    bool resolved = false;
    for (auto& stage : snapshot.stages) {
        if (!std::ranges::any_of(snapshot.outputs, [&](const auto& output) {
                const auto* viewport = std::get_if<ViewportOutput>(&output.target);
                return output.stage == stage.key && viewport && viewport->visible;
            }))
            continue;
        StageNodeKey key{stage.key, address};
        if (const auto alias = snapshot.operation_aliases.find(key);
            alias != snapshot.operation_aliases.end())
            key = alias->second;
        const auto node = std::ranges::find(stage.nodes, key, &MountedStageNode::key);
        if (node == stage.nodes.end())
            continue;
        if (resolved)
            return nullptr;
        resolved = true;
        // As with evaluated output geometry, hidden ancestors suppress the
        // occurrence even if the target's own visibility flag is true.
        auto ancestor = node;
        for (;;) {
            if (!ancestor->visible)
                return nullptr;
            if (!ancestor->parent)
                break;
            ancestor =
                std::ranges::find(stage.nodes, *ancestor->parent, &MountedStageNode::occurrence);
            if (ancestor == stage.nodes.end())
                return nullptr;
        }
        for (auto& attachment : node->attachments) {
            auto* visual = std::get_if<Visual>(&attachment);
            if (!visual || !visual->source)
                continue;
            auto* animation = std::get_if<compiled::AnimationVisual>(&*visual->source);
            if (!animation)
                continue;
            if (result)
                return nullptr;
            result = animation;
        }
    }
    return result;
}
} // namespace

const compiled::AnimationVisual* mounted_motion_visual(const StageSnapshot& stages,
                                                       const MotionOperationTarget& target)
{
    return mounted_motion_visual_impl(stages, target);
}

compiled::AnimationVisual* mounted_motion_visual(StageSnapshot& stages,
                                                 const MotionOperationTarget& target)
{
    return mounted_motion_visual_impl(stages, target);
}

FinitePresentationOperation lower_finite_operation(const AuthoredPresentationOperation& request)
{
    return std::visit(
        [](const auto& value) -> FinitePresentationOperation {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, SceneTransitionGroupOperation> ||
                          std::is_same_v<T, RoomNavigationTransitionOperation>)
                return {value.common, WholeStageFiniteEffect{value.kind, value.color}};
            else if constexpr (std::is_same_v<T, BackgroundPresentationOperation>)
                return {value.common,
                        StageNodeFiniteEffect{
                            StageNodeOperationTarget{stage_background_material().address},
                            StageNodeBlendKind::CrossFade}};
            else if constexpr (std::is_same_v<T, ActorPresentationOperation>)
                return {value.common,
                        StageNodeFiniteEffect{
                            StageNodeOperationTarget{stage_actor_address(value.target.actor)},
                            value.kind == ActorOperationKind::Slide
                                ? StageNodeBlendKind::Slide
                                : StageNodeBlendKind::CrossFade}};
            else if constexpr (std::is_same_v<T, CharacterGestureOperation>)
                return {value.common,
                        StageNodeFiniteEffect{
                            StageNodeOperationTarget{stage_actor_address(value.target.actor)},
                            SpriteTrackPlayback{value.clip, value.cues}}};
            else if constexpr (std::is_same_v<T, PlayMotionOperation> ||
                               std::is_same_v<T, TransitionMotionOperation>)
                return {value.common,
                        StageNodeFiniteEffect{
                            StageNodeOperationTarget{stage_motion_address(value.target)},
                            RasterMotionPlayback{value.motion, value.playback}}};
            else if constexpr (std::is_same_v<T, WorldCameraPoseOperation>)
                return {value.common, StageNodeFiniteEffect{value.target, WorldCameraPoseBlend{}}};
            else if constexpr (std::is_same_v<T, CameraPanOperation> ||
                               std::is_same_v<T, CameraZoomOperation> ||
                               std::is_same_v<T, CameraRotationOperation>)
                return {value.common,
                        CameraFiniteEffect{CameraViewBlend{value.source_view, value.target_view}}};
            else if constexpr (std::is_same_v<T, CameraFocusOperation>)
                return {value.common, CameraFiniteEffect{CameraFocusEffect{value.capture.bounds}}};
            else if constexpr (std::is_same_v<T, CameraShakeOperation>)
                return {value.common,
                        CameraFiniteEffect{CameraShakeEffect{value.amplitude, value.frequency_hz}}};
            else if constexpr (std::is_same_v<T, CameraPunchOperation>)
                return {value.common,
                        CameraFiniteEffect{CameraPunchEffect{value.translation, value.zoom_delta,
                                                             value.rotation_degrees}}};
            else if constexpr (std::is_same_v<T, CameraFlashOperation>)
                return {value.common,
                        CameraFiniteEffect{CameraFlashEffect{value.color, value.opacity}}};
            else if constexpr (std::is_same_v<T, LayoutFinitePresentationOperation>)
                return {value.common, LayoutFiniteEffect{value.target}};
            else
                return {value.common, MaterialParameterFiniteEffect{
                                          value.target, value.source_value, value.target_value}};
        },
        request);
}

FinitePresentationOperationTarget operation_target(const FinitePresentationOperation& operation)
{
    return std::visit(
        [](const auto& value) -> FinitePresentationOperationTarget {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, WholeStageFiniteEffect>)
                return WholeStageOperationTarget{};
            else if constexpr (std::is_same_v<T, CameraFiniteEffect>)
                return CameraOperationTarget{};
            else
                return value.target;
        },
        operation.effect);
}

bool operation_staged_motion(const FinitePresentationOperation& operation) noexcept
{
    const auto* node = std::get_if<StageNodeFiniteEffect>(&operation.effect);
    return node && std::holds_alternative<RasterMotionPlayback>(node->effect);
}

bool operation_skippable(const FinitePresentationOperation& operation) noexcept
{
    return operation.common.skippable;
}

bool motion_target_occurrence_matches(
    const std::optional<ResolvedRoomInteractableOccurrenceId>& occurrence,
    const std::optional<InteractableMotionOperationOccurrence>& target) noexcept
{
    if (!occurrence || !target)
        return occurrence.has_value() == target.has_value();
    return std::visit(
        [](const auto& resolved, const auto& requested) {
            using Resolved = std::decay_t<decltype(resolved)>;
            using Requested = std::decay_t<decltype(requested)>;
            if constexpr (std::is_same_v<Resolved, RoomInteractableEntryId> &&
                          std::is_same_v<Requested, RoomInteractableEntryId>)
                return resolved == requested;
            else if constexpr (std::is_same_v<Resolved, DynamicRoomInteractableOccurrenceId> &&
                               std::is_same_v<Requested, DynamicInteractableMotionOccurrence>)
                return resolved.interactable == requested.interactable;
            else if constexpr (std::is_same_v<Resolved, FallbackRoomInteractableOccurrenceId> &&
                               std::is_same_v<Requested, FallbackInteractableMotionOccurrence>)
                return resolved.interactable == requested.interactable;
            else
                return false;
        },
        *occurrence, *target);
}

namespace {
template<class Snapshot>
auto motion_target_visual_impl(Snapshot& snapshot, const MotionOperationTarget& target) noexcept
    -> std::conditional_t<std::is_const_v<Snapshot>, const compiled::Visual*, compiled::Visual*>
{
    return std::visit(
        [&](const auto& value) -> std::conditional_t<std::is_const_v<Snapshot>,
                                                     const compiled::Visual*, compiled::Visual*> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, EnvironmentMotionOperationTarget>) {
                const auto found =
                    std::ranges::find_if(snapshot.environments, [&](const auto& candidate) {
                        return candidate.instance == value.environment &&
                               candidate.owner == value.owner;
                    });
                return found == snapshot.environments.end() || !found->visual ? nullptr
                                                                              : &*found->visual;
            } else if constexpr (std::is_same_v<T, InteractableMotionOperationTarget>) {
                const auto found =
                    std::ranges::find_if(snapshot.interactables, [&](const auto& candidate) {
                        return candidate.interactable == value.interactable &&
                               candidate.placement == value.placement &&
                               motion_target_occurrence_matches(candidate.occurrence,
                                                                value.occurrence);
                    });
                return found == snapshot.interactables.end() || !found->visual ? nullptr
                                                                               : &*found->visual;
            } else {
                const auto actor =
                    std::ranges::find_if(snapshot.actors, [&](const auto& candidate) {
                        return candidate.key == value.actor;
                    });
                if (actor == snapshot.actors.end())
                    return nullptr;
                const auto layer = std::ranges::find_if(actor->layers, [&](const auto& candidate) {
                    return candidate.id == value.layer;
                });
                return layer == actor->layers.end() || !layer->visual ? nullptr : &*layer->visual;
            }
        },
        target);
}
} // namespace

const compiled::Visual* motion_target_visual(const RuntimePresentationSnapshot& snapshot,
                                             const MotionOperationTarget& target) noexcept
{
    return motion_target_visual_impl(snapshot, target);
}

compiled::Visual* motion_target_visual(RuntimePresentationSnapshot& snapshot,
                                       const MotionOperationTarget& target) noexcept
{
    return motion_target_visual_impl(snapshot, target);
}

Result<CameraFocusCapture, Diagnostics>
capture_camera_focus(const CompiledProject& project, const RuntimePresentationSnapshot& snapshot,
                     const CameraFocusSource& source)
{
    if (!snapshot.camera)
        return Result<CameraFocusCapture, Diagnostics>::failure(
            {diagnostic("presentation.camera_focus_unavailable",
                        "Focus capture requires an effective Camera View")});

    const auto world_bounds = [&](const compiled::NormalizedRect& bounds) {
        return compiled::WorldPresentationRect{bounds.x * snapshot.camera->space.size.x,
                                               bounds.y * snapshot.camera->space.size.y,
                                               bounds.width * snapshot.camera->space.size.x,
                                               bounds.height * snapshot.camera->space.size.y};
    };
    std::optional<compiled::NormalizedRect> captured;
    auto resolved = std::visit(
        [&](const auto& value) -> bool {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, ActorPresentationKey>) {
                const auto actor = std::find_if(
                    snapshot.actors.begin(), snapshot.actors.end(),
                    [&](const PresentationActor& candidate) { return candidate.key == value; });
                if (actor != snapshot.actors.end() && actor->room_bounds)
                    captured = *actor->room_bounds;
                return captured.has_value();
            } else if constexpr (std::is_same_v<T, compiled::RoomPlacementRef>) {
                const auto actor = std::find_if(snapshot.actors.begin(), snapshot.actors.end(),
                                                [&](const PresentationActor& candidate) {
                                                    return candidate.room_placement == value &&
                                                           candidate.room_bounds.has_value();
                                                });
                if (actor != snapshot.actors.end())
                    captured = *actor->room_bounds;
                if (!captured) {
                    const auto interactable =
                        std::find_if(snapshot.interactables.begin(), snapshot.interactables.end(),
                                     [&](const PresentationInteractable& candidate) {
                                         return candidate.placement == value;
                                     });
                    if (interactable != snapshot.interactables.end())
                        captured = interactable->bounds;
                }
                if (!captured) {
                    const auto prop = std::find_if(snapshot.props.begin(), snapshot.props.end(),
                                                   [&](const PresentationProp& candidate) {
                                                       return candidate.placement == value;
                                                   });
                    if (prop != snapshot.props.end())
                        captured = prop->bounds;
                }
                return captured.has_value();
            } else {
                if (snapshot.current_room != value.room)
                    return false;
                const auto* room = project.find_room(value.room);
                if (!room)
                    return false;
                const auto anchor = std::find_if(
                    room->anchors.begin(), room->anchors.end(),
                    [&](const auto& candidate) { return candidate.id == value.anchor; });
                if (anchor != room->anchors.end())
                    captured = anchor->bounds;
                return captured.has_value();
            }
        },
        source);
    if (!resolved)
        return Result<CameraFocusCapture, Diagnostics>::failure({diagnostic(
            "presentation.camera_focus_source_unavailable",
            "Focus source is not a capturable occurrence or Anchor in the exact snapshot")});

    return Result<CameraFocusCapture, Diagnostics>::success(
        CameraFocusCapture{source, world_bounds(*captured)});
}

Result<PresentationTargetDraft, Diagnostics>
build_transition_group_target(const PresentationTargetDraft& source,
                              const std::vector<TransitionGroupTargetMutation>& mutations)
{
    if (mutations.empty())
        return Result<PresentationTargetDraft, Diagnostics>::failure(
            {diagnostic("presentation.empty_transition_group",
                        "TransitionGroup target construction requires at least one mutation")});

    PresentationTargetDraft target = source;
    for (const auto& mutation : mutations) {
        auto applied = std::visit(
            [&](const auto& value) -> Result<void, Diagnostics> {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, TransitionGroupStageNodeMutation>) {
                    if (!gameplay_owner(value.target.mount.owner) ||
                        !valid_stage_node_address(value.target.address))
                        return Result<void, Diagnostics>::failure({diagnostic(
                            "presentation.invalid_transition_group_owner",
                            "TransitionGroup requires a gameplay-owned Stage Node address")});
                    if (!value.replacement) {
                        target.nodes.erase(value.target);
                        return Result<void, Diagnostics>::success();
                    }
                    if (stage_feature_key(*value.replacement) != value.target)
                        return Result<void, Diagnostics>::failure({diagnostic(
                            "presentation.invalid_transition_group_node",
                            "TransitionGroup replacement must match its Stage Node address")});
                    if (const auto* camera = std::get_if<DesiredCameraView>(&*value.replacement)) {
                        if (!std::isfinite(camera->view.center.x) ||
                            !std::isfinite(camera->view.center.y) ||
                            !std::isfinite(camera->view.zoom) || camera->view.zoom <= 0.0 ||
                            !std::isfinite(camera->view.rotation_degrees))
                            return Result<void, Diagnostics>::failure({diagnostic(
                                "presentation.invalid_transition_group_camera",
                                "TransitionGroup Camera View requires finite logical framing")});
                    }
                    if (const auto* actor =
                            std::get_if<DesiredActorPresentation>(&*value.replacement)) {
                        if (!std::isfinite(actor->placement.offset.x) ||
                            !std::isfinite(actor->placement.offset.y) ||
                            !std::isfinite(actor->placement.scale) ||
                            actor->placement.scale <= 0.0 || !actor->presentation_complete)
                            return Result<void, Diagnostics>::failure(
                                {diagnostic("presentation.invalid_transition_group_actor",
                                            "TransitionGroup Sprite track requires finite "
                                            "placement and a durable completed target")});
                    }
                    target.nodes.insert_or_assign(value.target, *value.replacement);
                } else {
                    if (!gameplay_owner(value.target.owner))
                        return Result<void, Diagnostics>::failure({diagnostic(
                            "presentation.invalid_transition_group_owner",
                            "TransitionGroup Layout mutations require gameplay authority")});
                    const auto matches = [&](const DesiredMountedLayout& current) {
                        return current.owner == value.target.owner &&
                               current.key == value.target.layout;
                    };
                    if (!value.replacement) {
                        std::erase_if(target.layouts, matches);
                        return Result<void, Diagnostics>::success();
                    }
                    if (!matches(*value.replacement) ||
                        value.replacement->policy.plane != PresentationPlane::WorldOverlay ||
                        value.replacement->composition_group != PresentationCompositionGroup::World)
                        return Result<void, Diagnostics>::failure(
                            {diagnostic("presentation.excluded_transition_group_plane",
                                        "TransitionGroup Layout requires gameplay-owned "
                                        "WorldOverlay participation")});
                    const auto found = std::ranges::find_if(target.layouts, matches);
                    if (found == target.layouts.end())
                        target.layouts.push_back(*value.replacement);
                    else
                        *found = *value.replacement;
                }
                return Result<void, Diagnostics>::success();
            },
            mutation);
        if (!applied)
            return Result<PresentationTargetDraft, Diagnostics>::failure(applied.error());
    }
    return Result<PresentationTargetDraft, Diagnostics>::success(std::move(target));
}

} // namespace noveltea::core
