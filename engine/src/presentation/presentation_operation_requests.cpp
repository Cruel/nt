#include "noveltea/presentation/presentation_operation_requests.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/stage_motion.hpp"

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

FinitePresentationOperation lower_finite_operation(const AuthoredPresentationOperation& request)
{
    return std::visit(
        [](const auto& value) -> FinitePresentationOperation {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, SceneTransitionGroupOperation>)
                return {value.common, WholeStageFiniteEffect{value.kind, value.color}};
            else if constexpr (std::is_same_v<T, RoomNavigationTransitionOperation>)
                return {value.common,
                        WholeStageFiniteEffect{value.kind, value.color, value.material,
                                               value.camera_stage, value.camera_track}};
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
                            SpriteTrackPlayback{value.clip, value.cues, value.model,
                                                value.audio_owner}}};
            else if constexpr (std::is_same_v<T, PlayMotionOperation>)
                return {value.common,
                        StageNodeFiniteEffect{
                            StageNodeOperationTarget{stage_motion_address(value.target)},
                            RasterMotionPlayback{value.motion, value.playback}}};
            else if constexpr (std::is_same_v<T, TransitionMotionOperation>)
                return {
                    value.common,
                    StageNodeFiniteEffect{
                        StageNodeOperationTarget{stage_motion_address(value.target)},
                        RasterMotionPlayback{value.motion, value.playback, value.target_motion}}};
            else if constexpr (std::is_same_v<T, DirectTransformOperation>)
                return {value.common, StageNodeFiniteEffect{value.target, value.write}};
            else if constexpr (std::is_same_v<T, CameraSelectionOperation>)
                return {value.common, CameraSelectionFiniteEffect{value.target}};
            else if constexpr (std::is_same_v<T, StageMotionOperation>)
                return {value.common,
                        StageNodeFiniteEffect{value.target, StageMotionTrackPlayback{
                                                                value.track, value.track_kind,
                                                                value.persistence, value.serial}}};
            else if constexpr (std::is_same_v<T, CompositionInputOperation>)
                return {value.common, StageNodeFiniteEffect{value.target, value.easing}};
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
            else if constexpr (std::is_same_v<T, PlayVideoOperation>)
                return {value.common,
                        CinematicVideoFiniteEffect{
                            value.common.id, value.owner, value.video, value.audio_source,
                            value.audio_asset, value.volume, value.muted,
                            value.background_audio_mix, value.presentation, value.identity,
                            value.initial_controls, value.restored}};
            else
                return {value.common, MaterialParameterFiniteEffect{
                                          value.target, value.source_value, value.target_value}};
        },
        request.value);
}

FinitePresentationOperationTarget operation_target(const FinitePresentationOperation& operation)
{
    return std::visit(
        [&](const auto& value) -> FinitePresentationOperationTarget {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, WholeStageFiniteEffect>)
                return WholeStageOperationTarget{};
            else if constexpr (std::is_same_v<T, CameraFiniteEffect>)
                return CameraOperationTarget{};
            else if constexpr (std::is_same_v<T, CinematicVideoFiniteEffect>)
                return CinematicVideoOperationTarget{value.id};
            else if constexpr (std::is_same_v<T, StageNodeFiniteEffect>)
                return std::holds_alternative<CompositionInputEasing>(value.effect) ||
                               std::holds_alternative<StageDirectWrite>(value.effect)
                           ? FinitePresentationOperationTarget{StageChannelOperationTarget{
                                 operation.common.id}}
                           : FinitePresentationOperationTarget{value.target};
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

Result<CameraFocusCapture, Diagnostics>
capture_camera_focus(const RuntimePresentationSnapshot& snapshot, const CameraFocusSource& source)
{
    using Result = noveltea::core::Result<CameraFocusCapture, Diagnostics>;
    if (!snapshot.stages)
        return Result::failure({diagnostic("presentation.camera_focus_unavailable",
                                           "Focus capture requires a mounted Canvas Camera")});
    const auto& graph = *snapshot.stages;
    std::optional<compiled::WorldPresentationRect> captured;
    for (const auto& stage : graph.stages) {
        if (stage.space != StageSpace::Canvas2D || !stage_has_visible_viewport(stage))
            continue;
        const auto address = std::visit(
            [&](const auto& value) -> std::optional<StageNodeAddress> {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, ActorPresentationKey>) {
                    for (const auto& node : stage.nodes) {
                        const auto found = graph.semantic_bindings.find(node.key);
                        if (found == graph.semantic_bindings.end())
                            continue;
                        const auto* actor = std::get_if<StageCharacterBinding>(&found->second);
                        if (actor && actor->actor == value && actor->placement &&
                            stage_node_visible(stage, node))
                            return StageNodeAddress{
                                {},
                                {stage_semantic_node("placement", actor->placement->placement_id)}};
                    }
                    return std::nullopt;
                } else {
                    const auto* owner = std::get_if<CurrentRoomPresentationOwner>(&stage.key.owner);
                    if (snapshot.current_room != value.room ||
                        ((!owner || owner->room != value.room) &&
                         !std::holds_alternative<ContinuousStagePresentationOwner>(
                             stage.key.owner)))
                        return std::nullopt;
                    if constexpr (std::is_same_v<T, compiled::RoomPlacementRef>)
                        return StageNodeAddress{
                            {}, {stage_semantic_node("placement", value.placement_id)}};
                    else
                        return StageNodeAddress{{}, {stage_semantic_node("anchor", value.anchor)}};
                }
            },
            source);
        if (!address)
            continue;
        // Semantic placement/anchor aliases are qualified by the active Room
        // mount, not by the internal authored node ID or continuous owner.
        const auto* node = mounted_stage_node(graph, {stage.key, *address});
        if (!node)
            for (const auto& [alias, actual] : graph.operation_aliases) {
                const auto* room = std::get_if<CurrentRoomPresentationOwner>(&alias.mount.owner);
                if (!room || room->room != snapshot.current_room || alias.address != *address ||
                    actual.mount != stage.key)
                    continue;
                node = mounted_stage_node(graph, actual);
                break;
            }
        if (!node || !node->canvas_bounds || !stage_node_visible(stage, *node))
            continue;
        auto evaluated = evaluate_stage(stage, graph.desired, {}, {});
        if (!evaluated)
            return Result::failure(std::move(evaluated).error());
        const auto pose =
            std::ranges::find(evaluated.value(), node->occurrence, &EvaluatedStageNode::occurrence);
        if (pose == evaluated.value().end())
            continue;
        const auto& bounds = *node->canvas_bounds;
        const auto point = [&](float x, float y) {
            return transform_point(pose->transform.world, {x, y, 0});
        };
        const std::array corners{point(bounds.x, bounds.y),
                                 point(bounds.x + bounds.width, bounds.y),
                                 point(bounds.x, bounds.y + bounds.height),
                                 point(bounds.x + bounds.width, bounds.y + bounds.height)};
        const auto [left, right] = std::ranges::minmax_element(corners, {}, &Vec3::x);
        const auto [top, bottom] = std::ranges::minmax_element(corners, {}, &Vec3::y);
        if (captured)
            return Result::failure({diagnostic("presentation.camera_focus_source_unavailable",
                                               "Focus source is ambiguous across visible Stages")});
        captured = compiled::WorldPresentationRect{left->x, top->y, right->x - left->x,
                                                   bottom->y - top->y};
    }
    if (!captured)
        return Result::failure({diagnostic("presentation.camera_focus_source_unavailable",
                                           "Focus source has no mounted Canvas bounds")});
    return Result::success(CameraFocusCapture{source, *captured});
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
