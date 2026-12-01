#include "noveltea/presentation/presentation_operation_requests.hpp"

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

template<class Value, class Key, class KeyOf>
void upsert(std::vector<Value>& values, Value value, const Key& key, KeyOf key_of)
{
    const auto found = std::find_if(values.begin(), values.end(),
                                    [&](const Value& current) { return key_of(current) == key; });
    if (found == values.end())
        values.push_back(std::move(value));
    else
        *found = std::move(value);
}
} // namespace

StageNodeId stage_qualified_node_id(std::string_view kind,
                                    std::span<const std::string_view> components)
{
    std::string name(kind);
    for (const auto component : components)
        name += "-" + std::to_string(component.size()) + "-" + std::string(component);
    return StageNodeId::create(std::move(name)).value();
}

namespace {
template<class... Ids> StageNodeId semantic_node(std::string_view kind, const Ids&... ids)
{
    const std::array<std::string_view, sizeof...(Ids)> components{ids.text()...};
    return stage_qualified_node_id(kind, components);
}
} // namespace

StageNodeAddress stage_actor_address(const ActorPresentationKey& key)
{
    const auto node = std::visit(
        [](const auto& value) -> StageNodeId {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, CharacterActorKey>)
                return semantic_node("character", value.character);
            else if constexpr (std::is_same_v<T, RoomCastActorKey>)
                return semantic_node("cast", value.room, value.entry);
            else if constexpr (std::is_same_v<T, SceneActorKey>)
                return StageNodeId::create(
                           semantic_node("scene-actor", value.owner.scene, value.slot).text() +
                           "-" + std::to_string(value.owner.invocation.number()))
                    .value();
            else
                return semantic_node("scoped-actor", value.instance);
        },
        key);
    return {{}, {node}};
}

StageNodeAddress stage_actor_layer_address(const ActorPresentationKey& key,
                                           const CharacterPresentationLayerId& layer)
{
    auto address = stage_actor_address(key);
    address.terminal.push_back(semantic_node("layer", layer));
    return address;
}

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

FinitePresentationOperationTarget operation_target(const FinitePresentationOperation& operation)
{
    return std::visit(
        [](const auto& value) -> FinitePresentationOperationTarget {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, SceneTransitionGroupOperation> ||
                          std::is_same_v<T, RoomNavigationTransitionOperation>)
                return WholeStageOperationTarget{};
            else if constexpr (std::is_same_v<T, BackgroundPresentationOperation>)
                return StageNodeOperationTarget{{{}, {StageNodeId::create("background").value()}}};
            else if constexpr (std::is_same_v<T, ActorPresentationOperation> ||
                               std::is_same_v<T, CharacterGestureOperation>)
                return StageNodeOperationTarget{stage_actor_address(value.target.actor)};
            else if constexpr (std::is_same_v<T, PlayMotionOperation> ||
                               std::is_same_v<T, TransitionMotionOperation>)
                return StageNodeOperationTarget{stage_motion_address(value.target)};
            else
                return value.target;
        },
        operation);
}

bool operation_skippable(const FinitePresentationOperation& operation) noexcept
{
    return std::visit([](const auto& value) { return value.common.skippable; }, operation);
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
                if constexpr (std::is_same_v<T, TransitionGroupUpsertBackgroundTarget>) {
                    if (!gameplay_owner(value.value.owner))
                        return Result<void, Diagnostics>::failure({diagnostic(
                            "presentation.invalid_transition_group_owner",
                            "TransitionGroup background mutations require gameplay authority")});
                    upsert(target.background_overrides, value.value, value.value.owner,
                           [](const DesiredBackgroundOverride& current) { return current.owner; });
                } else if constexpr (std::is_same_v<T, TransitionGroupClearBackgroundTarget>) {
                    if (!gameplay_owner(value.owner))
                        return Result<void, Diagnostics>::failure({diagnostic(
                            "presentation.invalid_transition_group_owner",
                            "TransitionGroup background mutations require gameplay authority")});
                    std::erase_if(target.background_overrides,
                                  [&](const DesiredBackgroundOverride& current) {
                                      return current.owner == value.owner;
                                  });
                } else if constexpr (std::is_same_v<T, TransitionGroupUpsertCameraTarget>) {
                    if (!gameplay_owner(value.value.owner) ||
                        !std::isfinite(value.value.view.center.x) ||
                        !std::isfinite(value.value.view.center.y) ||
                        !std::isfinite(value.value.view.zoom) || value.value.view.zoom <= 0.0 ||
                        !std::isfinite(value.value.view.rotation_degrees))
                        return Result<void, Diagnostics>::failure(
                            {diagnostic("presentation.invalid_transition_group_camera",
                                        "TransitionGroup Camera View targets require gameplay "
                                        "authority and finite logical framing")});
                    upsert(target.camera_views, value.value, value.value.owner,
                           [](const DesiredCameraView& current) { return current.owner; });
                } else if constexpr (std::is_same_v<T, TransitionGroupClearCameraTarget>) {
                    if (!gameplay_owner(value.owner))
                        return Result<void, Diagnostics>::failure({diagnostic(
                            "presentation.invalid_transition_group_owner",
                            "TransitionGroup Camera View mutations require gameplay authority")});
                    std::erase_if(target.camera_views, [&](const DesiredCameraView& current) {
                        return current.owner == value.owner;
                    });
                } else if constexpr (std::is_same_v<T, TransitionGroupUpsertActorTarget>) {
                    if (!gameplay_owner(value.value.owner) ||
                        !std::isfinite(value.value.placement.offset.x) ||
                        !std::isfinite(value.value.placement.offset.y) ||
                        !std::isfinite(value.value.placement.scale) ||
                        value.value.placement.scale <= 0.0 || !value.value.presentation_complete)
                        return Result<void, Diagnostics>::failure({diagnostic(
                            "presentation.invalid_transition_group_actor",
                            "TransitionGroup actor targets require gameplay authority, finite "
                            "placement, and a durable completed target")});
                    upsert(target.actors, value.value, value.value.key,
                           [](const DesiredActorPresentation& current) { return current.key; });
                } else if constexpr (std::is_same_v<T, TransitionGroupRemoveActorTarget>) {
                    if (!gameplay_owner(value.owner))
                        return Result<void, Diagnostics>::failure({diagnostic(
                            "presentation.invalid_transition_group_owner",
                            "TransitionGroup actor mutations require gameplay authority")});
                    std::erase_if(target.actors, [&](const DesiredActorPresentation& current) {
                        return current.key == value.key && current.owner == value.owner;
                    });
                } else if constexpr (std::is_same_v<T, TransitionGroupUpsertLayoutTarget>) {
                    if (!gameplay_owner(value.value.owner) ||
                        value.value.policy.plane != PresentationPlane::WorldOverlay ||
                        value.value.composition_group != PresentationCompositionGroup::World)
                        return Result<void, Diagnostics>::failure({diagnostic(
                            "presentation.excluded_transition_group_plane",
                            "TransitionGroup Layout targets require gameplay-owned WorldOverlay "
                            "participation")});
                    upsert(target.layouts, value.value, value.value.key,
                           [](const DesiredMountedLayout& current) { return current.key; });
                } else {
                    if (!gameplay_owner(value.owner))
                        return Result<void, Diagnostics>::failure({diagnostic(
                            "presentation.invalid_transition_group_owner",
                            "TransitionGroup Layout mutations require gameplay authority")});
                    std::erase_if(target.layouts, [&](const DesiredMountedLayout& current) {
                        return current.key == value.key && current.owner == value.owner;
                    });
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
