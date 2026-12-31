#include "noveltea/presentation/presentation_coordinator.hpp"
#include "noveltea/presentation/presentation_operation_requests.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/stage_motion.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <type_traits>

namespace noveltea::core {
namespace {
Diagnostic diagnostic(std::string code, std::string message)
{
    return Diagnostic{.code = std::move(code), .message = std::move(message)};
}

bool terminal(const PresentationOperationState& state)
{
    return !std::holds_alternative<PresentationOperationAccepted>(state) &&
           !std::holds_alternative<PresentationOperationRunning>(state);
}

Result<void, Diagnostics>
validate_finite_common(PresentationOperationId id, std::chrono::milliseconds duration,
                       LayoutClockDomain clock, const PresentationRevisionBinding& revisions,
                       PresentationEasing easing = PresentationEasing::Linear,
                       bool allow_unscaled = false)
{
    const bool valid_clock = clock == LayoutClockDomain::Gameplay ||
                             (allow_unscaled && clock == LayoutClockDomain::UnscaledPresentation);
    if (id.number() == 0 || duration.count() <= 0 || !valid_clock ||
        revisions.source.number() == 0 || revisions.target.number() == 0 ||
        revisions.target.number() <= revisions.source.number() ||
        easing > PresentationEasing::EaseInOut)
        return Result<void, Diagnostics>::failure({diagnostic(
            "presentation.invalid_finite_operation",
            "Finite presentation operations require a nonzero identity, positive duration, "
            "an admitted clock, increasing source/target revisions, and valid easing")});
    return Result<void, Diagnostics>::success();
}

PresentationCompletionTarget
completion_target(const std::optional<PresentationFlowCompletion>& completion)
{
    return completion ? PresentationCompletionTarget{*completion}
                      : PresentationCompletionTarget{NoPresentationCompletion{}};
}

Result<PresentationOperationMetadata, Diagnostics>
normalize(const SceneTransitionGroupOperation& operation)
{
    auto valid = validate_finite_common(operation.common.id, operation.common.duration,
                                        operation.common.clock, operation.common.revisions);
    if (!valid || operation.kind == compiled::TransitionKind::Cut ||
        operation.kind > compiled::TransitionKind::Dissolve ||
        (operation.kind == compiled::TransitionKind::Dissolve && operation.color))
        return Result<PresentationOperationMetadata, Diagnostics>::failure(
            valid ? Diagnostics{diagnostic(
                        "presentation.invalid_transition_group_operation",
                        "Finite TransitionGroup operations support Fade or Dissolve, and Dissolve "
                        "does not accept a color")}
                  : valid.error());
    return Result<PresentationOperationMetadata, Diagnostics>::success(
        {.operation = operation.common.id,
         .sequence = PresentationOperationSequence::from_number(1),
         .owner = PresentationOperationOwner::GameplayRuntime,
         .checkpoint_class =
             operation.completion ? CheckpointClass::CausalBarrier : CheckpointClass::Disposable,
         .completion = completion_target(operation.completion)});
}

Result<PresentationOperationMetadata, Diagnostics>
normalize(const RoomNavigationTransitionOperation& operation)
{
    auto valid = validate_finite_common(operation.common.id, operation.common.duration,
                                        operation.common.clock, operation.common.revisions);
    if (!valid || operation.kind == compiled::TransitionKind::Cut ||
        operation.kind > compiled::TransitionKind::CameraTrack ||
        (operation.kind != compiled::TransitionKind::Fade && operation.color) ||
        ((operation.kind == compiled::TransitionKind::Material) !=
         operation.material.has_value()) ||
        (operation.camera_stage && !compiled::is_room_camera_transition(operation.kind)) ||
        ((operation.kind == compiled::TransitionKind::CameraTrack) !=
         operation.camera_track.has_value()))
        return Result<PresentationOperationMetadata, Diagnostics>::failure(
            valid ? Diagnostics{diagnostic("presentation.invalid_room_navigation_operation",
                                           "Invalid finite Room-navigation transition fields")}
                  : valid.error());
    return Result<PresentationOperationMetadata, Diagnostics>::success(
        {.operation = operation.common.id,
         .sequence = PresentationOperationSequence::from_number(1),
         .owner = PresentationOperationOwner::GameplayRuntime,
         .checkpoint_class = CheckpointClass::CausalBarrier,
         .completion = operation.completion});
}

Result<PresentationOperationMetadata, Diagnostics>
normalize(const BackgroundPresentationOperation& operation)
{
    auto valid = validate_finite_common(operation.common.id, operation.common.duration,
                                        operation.common.clock, operation.common.revisions);
    if (!valid || operation.kind != BackgroundOperationKind::CrossFade)
        return Result<PresentationOperationMetadata, Diagnostics>::failure(
            valid ? Diagnostics{diagnostic("presentation.invalid_background_operation",
                                           "Background operations require CrossFade")}
                  : valid.error());
    return Result<PresentationOperationMetadata, Diagnostics>::success(
        {.operation = operation.common.id,
         .sequence = PresentationOperationSequence::from_number(1),
         .owner = PresentationOperationOwner::GameplayRuntime,
         .checkpoint_class =
             operation.completion ? CheckpointClass::CausalBarrier : CheckpointClass::Disposable,
         .completion = completion_target(operation.completion)});
}

bool valid_camera_view(const compiled::CameraView& view) noexcept
{
    return std::isfinite(view.center.x) && std::isfinite(view.center.y) &&
           std::isfinite(view.zoom) && view.zoom > 0.0 && std::isfinite(view.rotation_degrees);
}

Result<PresentationOperationMetadata, Diagnostics>
normalize_camera_common(const FinitePresentationOperationCommon& common,
                        const std::optional<PresentationFlowCompletion>& completion,
                        bool payload_valid, std::string message)
{
    auto valid = validate_finite_common(common.id, common.duration, common.clock, common.revisions,
                                        common.easing);
    if (!valid || !payload_valid)
        return Result<PresentationOperationMetadata, Diagnostics>::failure(
            valid ? Diagnostics{diagnostic("presentation.invalid_camera_operation",
                                           std::move(message))}
                  : valid.error());
    return Result<PresentationOperationMetadata, Diagnostics>::success(
        {.operation = common.id,
         .sequence = PresentationOperationSequence::from_number(1),
         .owner = PresentationOperationOwner::GameplayRuntime,
         .checkpoint_class =
             completion ? CheckpointClass::CausalBarrier : CheckpointClass::Disposable,
         .completion = completion_target(completion)});
}

Result<PresentationOperationMetadata, Diagnostics> normalize(const CameraPanOperation& operation)
{
    return normalize_camera_common(
        operation.common, operation.completion,
        valid_camera_view(operation.source_view) && valid_camera_view(operation.target_view) &&
            operation.source_view.zoom == operation.target_view.zoom &&
            operation.source_view.rotation_degrees == operation.target_view.rotation_degrees,
        "Pan requires valid Camera Views and may only change center");
}

Result<PresentationOperationMetadata, Diagnostics>
normalize(const DirectTransformOperation& operation)
{
    auto valid = validate_finite_common(operation.common.id, operation.common.duration,
                                        operation.common.clock, operation.common.revisions,
                                        operation.common.easing, true);
    const auto& write = operation.write;
    if (!valid || !operation.target.mount || !valid_stage_node_address(operation.target.address) ||
        (write.set.empty() && write.clear.empty()) ||
        std::ranges::any_of(write.set,
                            [&](const auto channel) { return write.clear.contains(channel); }))
        return Result<PresentationOperationMetadata, Diagnostics>::failure(
            valid ? Diagnostics{diagnostic(
                        "presentation.invalid_direct_transform_operation",
                        "A direct transform ease requires an exact mounted Stage Node and at least "
                        "one channel that is either set or cleared")}
                  : valid.error());
    return Result<PresentationOperationMetadata, Diagnostics>::success(
        {.operation = operation.common.id,
         .sequence = PresentationOperationSequence::from_number(1),
         .owner = PresentationOperationOwner::GameplayRuntime,
         .checkpoint_class =
             operation.completion ? CheckpointClass::CausalBarrier : CheckpointClass::Disposable,
         .completion = completion_target(operation.completion)});
}

Result<PresentationOperationMetadata, Diagnostics>
normalize(const CameraSelectionOperation& operation)
{
    auto valid = validate_finite_common(operation.common.id, operation.common.duration,
                                        operation.common.clock, operation.common.revisions,
                                        operation.common.easing, true);
    if (!valid)
        return Result<PresentationOperationMetadata, Diagnostics>::failure(valid.error());
    return Result<PresentationOperationMetadata, Diagnostics>::success(
        {.operation = operation.common.id,
         .sequence = PresentationOperationSequence::from_number(1),
         .owner = PresentationOperationOwner::GameplayRuntime,
         .checkpoint_class =
             operation.completion ? CheckpointClass::CausalBarrier : CheckpointClass::Disposable,
         .completion = completion_target(operation.completion)});
}

Result<PresentationOperationMetadata, Diagnostics> normalize(const StageMotionOperation& operation)
{
    auto valid = validate_finite_common(operation.common.id, operation.common.duration,
                                        operation.common.clock, operation.common.revisions,
                                        operation.common.easing, true);
    if (!valid)
        return Result<PresentationOperationMetadata, Diagnostics>::failure(valid.error());
    if (!valid_stage_node_address(operation.target.address) ||
        operation.track.loop != MotionTrackLoop::Once ||
        operation.common.easing != PresentationEasing::Linear) {
        return Result<PresentationOperationMetadata, Diagnostics>::failure(
            {diagnostic("presentation.invalid_stage_motion_operation",
                        "Finite stage-motion requires a valid target address, once-mode Motion "
                        "Track, and linear timeline sampling")});
    }
    auto checked = validate_motion_track(operation.track);
    if (!checked)
        return Result<PresentationOperationMetadata, Diagnostics>::failure(
            std::move(checked).error());
    // Any finite stage-motion that is awaited or declares at least one gameplay-routable marker
    // holds CheckpointClass::CausalBarrier for its entire lifetime.
    const bool causal =
        operation.completion.has_value() || motion_track_has_routable_markers(operation.track);
    return Result<PresentationOperationMetadata, Diagnostics>::success(
        {.operation = operation.common.id,
         .sequence = PresentationOperationSequence::from_number(1),
         .owner = PresentationOperationOwner::GameplayRuntime,
         .checkpoint_class = causal ? CheckpointClass::CausalBarrier : CheckpointClass::Disposable,
         .completion = completion_target(operation.completion)});
}

Result<PresentationOperationMetadata, Diagnostics>
normalize(const CompositionInputOperation& operation)
{
    auto valid = validate_finite_common(operation.common.id, operation.common.duration,
                                        operation.common.clock, operation.common.revisions,
                                        operation.common.easing, true);
    if (!valid || !operation.target.mount || !valid_stage_node_address(operation.target.address) ||
        operation.easing.inputs.empty())
        return Result<PresentationOperationMetadata, Diagnostics>::failure(
            valid ? Diagnostics{diagnostic(
                        "presentation.invalid_composition_input_operation",
                        "A Composition Input easing requires an exact mount and an input")}
                  : valid.error());
    return Result<PresentationOperationMetadata, Diagnostics>::success(
        {.operation = operation.common.id,
         .sequence = PresentationOperationSequence::from_number(1),
         .owner = PresentationOperationOwner::GameplayRuntime,
         .checkpoint_class =
             operation.completion ? CheckpointClass::CausalBarrier : CheckpointClass::Disposable,
         .completion = completion_target(operation.completion)});
}

Result<PresentationOperationMetadata, Diagnostics> normalize(const PlayVideoOperation& operation)
{
    auto valid = validate_finite_common(operation.common.id, operation.common.duration,
                                        operation.common.clock, operation.common.revisions,
                                        operation.common.easing, false);
    if (!valid)
        return Result<PresentationOperationMetadata, Diagnostics>::failure(valid.error());
    return Result<PresentationOperationMetadata, Diagnostics>::success(
        {.operation = operation.common.id,
         .sequence = PresentationOperationSequence::from_number(1),
         .owner = PresentationOperationOwner::GameplayRuntime,
         .checkpoint_class =
             operation.completion ? CheckpointClass::CausalBarrier : CheckpointClass::Disposable,
         .completion = completion_target(operation.completion)});
}

Result<PresentationOperationMetadata, Diagnostics> normalize(const CameraZoomOperation& operation)
{
    return normalize_camera_common(
        operation.common, operation.completion,
        valid_camera_view(operation.source_view) && valid_camera_view(operation.target_view) &&
            operation.source_view.center == operation.target_view.center &&
            operation.source_view.rotation_degrees == operation.target_view.rotation_degrees,
        "Zoom requires valid Camera Views and may only change zoom");
}

Result<PresentationOperationMetadata, Diagnostics>
normalize(const CameraRotationOperation& operation)
{
    return normalize_camera_common(
        operation.common, operation.completion,
        valid_camera_view(operation.source_view) && valid_camera_view(operation.target_view) &&
            operation.source_view.center == operation.target_view.center &&
            operation.source_view.zoom == operation.target_view.zoom,
        "Rotation requires valid Camera Views and may only change rotation");
}

Result<PresentationOperationMetadata, Diagnostics> normalize(const CameraFocusOperation& operation)
{
    const auto& bounds = operation.capture.bounds;
    return normalize_camera_common(
        operation.common, operation.completion,
        valid_camera_view(operation.return_view) && std::isfinite(bounds.x) &&
            std::isfinite(bounds.y) && std::isfinite(bounds.width) &&
            std::isfinite(bounds.height) && bounds.width > 0.0 && bounds.height > 0.0,
        "Focus requires captured positive finite bounds and a valid return View");
}

Result<PresentationOperationMetadata, Diagnostics> normalize(const CameraShakeOperation& operation)
{
    return normalize_camera_common(
        operation.common, operation.completion,
        std::isfinite(operation.amplitude.x) && std::isfinite(operation.amplitude.y) &&
            std::isfinite(operation.frequency_hz) && operation.frequency_hz > 0.0,
        "Shake requires finite amplitude and positive finite frequency");
}

Result<PresentationOperationMetadata, Diagnostics> normalize(const CameraPunchOperation& operation)
{
    return normalize_camera_common(
        operation.common, operation.completion,
        std::isfinite(operation.translation.x) && std::isfinite(operation.translation.y) &&
            std::isfinite(operation.zoom_delta) && std::isfinite(operation.rotation_degrees),
        "Punch requires finite translation, zoom delta, and rotation");
}

Result<PresentationOperationMetadata, Diagnostics> normalize(const CameraFlashOperation& operation)
{
    return normalize_camera_common(operation.common, operation.completion,
                                   !operation.color.empty() && std::isfinite(operation.opacity) &&
                                       operation.opacity >= 0.0 && operation.opacity <= 1.0,
                                   "Flash requires a color and opacity in [0, 1]");
}

Result<PresentationOperationMetadata, Diagnostics>
normalize(const ActorPresentationOperation& operation)
{
    auto valid = validate_finite_common(operation.common.id, operation.common.duration,
                                        operation.common.clock, operation.common.revisions);
    if (!valid || operation.kind > ActorOperationKind::Slide)
        return Result<PresentationOperationMetadata, Diagnostics>::failure(
            valid ? Diagnostics{diagnostic("presentation.invalid_actor_operation",
                                           "Actor operation kind is invalid")}
                  : valid.error());
    return Result<PresentationOperationMetadata, Diagnostics>::success(
        {.operation = operation.common.id,
         .sequence = PresentationOperationSequence::from_number(1),
         .owner = PresentationOperationOwner::GameplayRuntime,
         .checkpoint_class =
             operation.completion ? CheckpointClass::CausalBarrier : CheckpointClass::Disposable,
         .completion = completion_target(operation.completion)});
}

Result<PresentationOperationMetadata, Diagnostics>
normalize(const CharacterGestureOperation& operation)
{
    auto valid = validate_finite_common(operation.common.id, operation.common.duration,
                                        operation.common.clock, operation.common.revisions);
    if (!valid)
        return Result<PresentationOperationMetadata, Diagnostics>::failure(valid.error());
    if (operation.clip.has_value() == operation.model.has_value() ||
        (operation.model &&
         (operation.model->fade_in_ms > 10000 || operation.model->fade_out_ms > 10000 ||
          operation.model->mask.size() > 512)))
        return Result<PresentationOperationMetadata, Diagnostics>::failure({diagnostic(
            "presentation.invalid_character_gesture", "Invalid Character Gesture clip policy")});
    for (const auto& cue : operation.cues) {
        const auto at_ms = std::visit([](const auto& value) { return value.at_ms; }, cue);
        if (std::chrono::milliseconds{at_ms} > operation.common.duration) {
            return Result<PresentationOperationMetadata, Diagnostics>::failure(
                {diagnostic("presentation.invalid_character_gesture_cue",
                            "Character Gesture cue occurs after the finite gesture duration")});
        }
    }
    return Result<PresentationOperationMetadata, Diagnostics>::success(
        {.operation = operation.common.id,
         .sequence = PresentationOperationSequence::from_number(1),
         .owner = PresentationOperationOwner::GameplayRuntime,
         .checkpoint_class =
             operation.completion ? CheckpointClass::CausalBarrier : CheckpointClass::Disposable,
         .completion = completion_target(operation.completion)});
}

template<class Operation>
Result<PresentationOperationMetadata, Diagnostics> normalize_motion(const Operation& operation)
{
    auto valid = validate_finite_common(operation.common.id, operation.common.duration,
                                        operation.common.clock, operation.common.revisions,
                                        operation.common.easing, true);
    if (!valid)
        return Result<PresentationOperationMetadata, Diagnostics>::failure(valid.error());
    if (!std::isfinite(operation.playback.rate) || operation.playback.rate <= 0.0 ||
        operation.playback.repeat != MotionRepeat::Once || operation.playback.loop_range ||
        operation.playback.clock != operation.common.clock ||
        operation.common.easing != PresentationEasing::Linear) {
        return Result<PresentationOperationMetadata, Diagnostics>::failure(
            {diagnostic("presentation.invalid_motion_operation",
                        "Finite motion operations require once playback, positive finite rate, "
                        "no loop range, the operation clock, and linear timeline sampling")});
    }
    return Result<PresentationOperationMetadata, Diagnostics>::success(
        {.operation = operation.common.id,
         .sequence = PresentationOperationSequence::from_number(1),
         .owner = PresentationOperationOwner::GameplayRuntime,
         .checkpoint_class =
             operation.completion ? CheckpointClass::CausalBarrier : CheckpointClass::Disposable,
         .completion = completion_target(operation.completion)});
}

Result<PresentationOperationMetadata, Diagnostics> normalize(const PlayMotionOperation& operation)
{
    return normalize_motion(operation);
}

Result<PresentationOperationMetadata, Diagnostics>
normalize(const TransitionMotionOperation& operation)
{
    return normalize_motion(operation);
}

Result<PresentationOperationMetadata, Diagnostics>
normalize(const LayoutFinitePresentationOperation& operation)
{
    auto valid = validate_finite_common(operation.common.id, operation.common.duration,
                                        operation.common.clock, operation.common.revisions);
    if (!valid || operation.kind != LayoutOperationKind::Fade)
        return Result<PresentationOperationMetadata, Diagnostics>::failure(
            valid ? Diagnostics{diagnostic("presentation.invalid_layout_finite_operation",
                                           "Layout operations require Fade")}
                  : valid.error());
    return Result<PresentationOperationMetadata, Diagnostics>::success(
        {.operation = operation.common.id,
         .sequence = PresentationOperationSequence::from_number(1),
         .owner = PresentationOperationOwner::GameplayRuntime,
         .checkpoint_class =
             operation.completion ? CheckpointClass::CausalBarrier : CheckpointClass::Disposable,
         .completion = completion_target(operation.completion)});
}

Result<PresentationOperationMetadata, Diagnostics>
normalize(const MaterialParameterTransitionOperation& operation)
{
    auto valid = validate_finite_common(operation.common.id, operation.common.duration,
                                        operation.common.clock, operation.common.revisions,
                                        operation.common.easing);
    const auto finite_value = [](const compiled::MaterialParameterValue& value) {
        return std::visit(
            [](const auto& item) {
                using T = std::decay_t<decltype(item)>;
                if constexpr (std::is_same_v<T, double>)
                    return std::isfinite(item);
                else if constexpr (std::is_same_v<T, std::array<double, 2>> ||
                                   std::is_same_v<T, std::array<double, 3>> ||
                                   std::is_same_v<T, std::array<double, 4>>)
                    return std::ranges::all_of(
                        item, [](double component) { return std::isfinite(component); });
                else if constexpr (std::is_same_v<T, compiled::MaterialColorValue>)
                    return std::isfinite(item.r) && std::isfinite(item.g) &&
                           std::isfinite(item.b) && std::isfinite(item.a);
                else
                    return false;
            },
            value);
    };
    if (!valid || operation.target.parameter.empty() ||
        operation.source_value.index() != operation.target_value.index() ||
        !finite_value(operation.source_value) || !finite_value(operation.target_value))
        return Result<PresentationOperationMetadata, Diagnostics>::failure(
            valid ? Diagnostics{diagnostic(
                        "presentation.invalid_material_parameter_operation",
                        "Material Parameter transition requires one finite scalar/vector/color "
                        "type and a stable target")}
                  : valid.error());
    return Result<PresentationOperationMetadata, Diagnostics>::success(
        {.operation = operation.common.id,
         .sequence = PresentationOperationSequence::from_number(1),
         .owner = PresentationOperationOwner::GameplayRuntime,
         .checkpoint_class =
             operation.completion ? CheckpointClass::CausalBarrier : CheckpointClass::Disposable,
         .completion = completion_target(operation.completion)});
}

std::optional<FinitePresentationOperationTarget>
finite_target(const CoordinatedPresentationOperation& operation)
{
    if (const auto* finite = std::get_if<FinitePresentationOperation>(&operation))
        return operation_target(*finite);
    return std::nullopt;
}

std::optional<bool> finite_skippable(const CoordinatedPresentationOperation& operation)
{
    if (const auto* finite = std::get_if<FinitePresentationOperation>(&operation))
        return operation_skippable(*finite);
    if (const auto* audio = std::get_if<AudioOperation>(&operation))
        return audio->skip_behavior == compiled::AudioSkipBehavior::Stop;
    return std::nullopt;
}

const CinematicVideoFiniteEffect*
cinematic_effect(const CoordinatedPresentationOperation& operation)
{
    const auto* finite = std::get_if<FinitePresentationOperation>(&operation);
    return finite ? std::get_if<CinematicVideoFiniteEffect>(&finite->effect) : nullptr;
}

bool staged_motion(const CoordinatedPresentationOperation& operation)
{
    const auto* finite = std::get_if<FinitePresentationOperation>(&operation);
    return finite && operation_staged_motion(*finite);
}

// Legacy semantic requests name an address relative to the foreground Stage.
// Bind that address at the exact target revision, before computing replacement
// or delivering the operation. In particular, two Scene invocations may have
// identical authored paths but must never replace each other's operations.
Result<void, Diagnostics> qualify_stage_target(FinitePresentationOperation& operation,
                                               const RuntimePresentationSnapshot& snapshot)
{
    auto* effect = std::get_if<StageNodeFiniteEffect>(&operation.effect);
    if (!effect || !snapshot.stages || snapshot.revision != operation.common.revisions.target)
        return Result<void, Diagnostics>::success();
    const auto& stages = *snapshot.stages;
    if (effect->target.mount) {
        const auto alias = stages.operation_aliases.find(
            StageNodeKey{*effect->target.mount, effect->target.address});
        if (alias != stages.operation_aliases.end()) {
            effect->target.mount = alias->second.mount;
            effect->target.address = alias->second.address;
        }
        return Result<void, Diagnostics>::success();
    }
    std::set<StageMountKey> visible;
    for (const auto& output : stages.outputs)
        if (const auto* viewport = std::get_if<ViewportOutput>(&output.target);
            viewport && viewport->visible)
            visible.insert(output.stage);

    std::optional<StageNodeKey> resolved;
    for (const auto& stage : stages.stages) {
        if (!visible.contains(stage.key))
            continue;
        StageNodeKey key{stage.key, effect->target.address};
        if (const auto alias = stages.operation_aliases.find(key);
            alias != stages.operation_aliases.end())
            key = alias->second;
        if (std::ranges::none_of(stage.nodes, [&](const auto& node) { return node.key == key; }))
            continue;
        if (resolved && *resolved != key)
            return Result<void, Diagnostics>::failure(
                {diagnostic("presentation.ambiguous_stage_operation_target",
                            "A relative finite operation names more than one visible Stage Node")});
        resolved = std::move(key);
    }
    if (resolved) {
        effect->target.mount = resolved->mount;
        effect->target.address = std::move(resolved->address);
    } else if (visible.size() == 1) {
        // A disappearing node may exist only at the retained source revision.
        effect->target.mount = *visible.begin();
    } else if (!visible.empty()) {
        return Result<void, Diagnostics>::failure(
            {diagnostic("presentation.ambiguous_stage_operation_target",
                        "A relative finite operation cannot choose a unique visible Stage mount")});
    }
    return Result<void, Diagnostics>::success();
}

std::optional<AudioOperationTarget> audio_target(const CoordinatedPresentationOperation& operation)
{
    const auto* audio = std::get_if<AudioOperation>(&operation);
    if (audio == nullptr || std::holds_alternative<NewAudioPlaybackTarget>(audio->target))
        return std::nullopt;
    return audio->target;
}

Result<PresentationOperationMetadata, Diagnostics> normalize(const AudioOperation& operation)
{
    if (operation.id.number() == 0 || operation.action > compiled::AudioAction::FadeOut ||
        operation.purpose > compiled::AudioPurpose::UiSound ||
        operation.pause_policy > compiled::AudioPausePolicy::Unscaled || !operation.audio_owner ||
        operation.fade.count() < 0 || !std::isfinite(operation.gain) || operation.gain < 0.0 ||
        operation.gain > 1.0 || !std::isfinite(operation.pan) || operation.pan < -1.0 ||
        operation.pan > 1.0 ||
        operation.completion_owner.has_value() != operation.completion.has_value() ||
        operation.causality > compiled::AudioCausality::Disposable ||
        operation.skip_behavior > compiled::AudioSkipBehavior::Play)
        return Result<PresentationOperationMetadata, Diagnostics>::failure({diagnostic(
            "presentation.invalid_audio_operation", "Audio identity, Owner, Purpose, Pause Policy, "
                                                    "mix, and completion target must be valid")});
    const bool playing = operation.action == compiled::AudioAction::Play ||
                         operation.action == compiled::AudioAction::FadeIn;
    if (playing != operation.asset.has_value())
        return Result<PresentationOperationMetadata, Diagnostics>::failure({diagnostic(
            "presentation.invalid_audio_operation", "Audio action and Asset identity conflict")});
    if (playing && !std::holds_alternative<NewAudioPlaybackTarget>(operation.target))
        return Result<PresentationOperationMetadata, Diagnostics>::failure(
            {diagnostic("presentation.invalid_audio_target",
                        "New audio playback must use the new-playback target")});
    if (!playing && std::holds_alternative<NewAudioPlaybackTarget>(operation.target))
        return Result<PresentationOperationMetadata, Diagnostics>::failure({diagnostic(
            "presentation.invalid_audio_target",
            "Audio stop and fade-out operations require an explicit instance, desired record, or "
            "semantic Purpose target")});
    if ((operation.completion || operation.synchronized) &&
        operation.causality != compiled::AudioCausality::Causal)
        return Result<PresentationOperationMetadata, Diagnostics>::failure(
            {diagnostic("presentation.invalid_audio_causality",
                        "Awaited and synchronized audio operations must be causal")});
    if (operation.purpose == compiled::AudioPurpose::UiSound &&
        (!playing || operation.causality != compiled::AudioCausality::Disposable ||
         operation.completion || operation.synchronized ||
         operation.pause_policy != compiled::AudioPausePolicy::Unscaled))
        return Result<PresentationOperationMetadata, Diagnostics>::failure({diagnostic(
            "presentation.invalid_ui_sound",
            "UI Sound must be disposable, unscaled playback and cannot control gameplay")});

    PresentationCompletionTarget completion = NoPresentationCompletion{};
    if (operation.completion) {
        if (const auto* flow = std::get_if<AudioFlowBlockerHandle>(&*operation.completion))
            completion = AudioFlowCompletion{*operation.completion_owner, *flow};
        else
            completion =
                ScriptAudioCompletion{*operation.completion_owner,
                                      std::get<ScriptInvocationHandle>(*operation.completion)};
    }
    return Result<PresentationOperationMetadata, Diagnostics>::success(
        {.operation = operation.id,
         .sequence = PresentationOperationSequence::from_number(1),
         .owner = presentation_authority(*operation.audio_owner) == PresentationAuthority::Shell
                      ? PresentationOperationOwner::Shell
                      : PresentationOperationOwner::GameplayRuntime,
         .checkpoint_class = operation.causality == compiled::AudioCausality::Disposable
                                 ? CheckpointClass::Disposable
                                 : CheckpointClass::CausalBarrier,
         .completion = std::move(completion)});
}

Result<PresentationOperationMetadata, Diagnostics>
normalize(const ActiveTextPresentationOperation& operation)
{
    if (operation.id.number() == 0 || operation.phase == ActiveTextPresentationPhase::Stable ||
        operation.phase > ActiveTextPresentationPhase::Fade ||
        operation.clock > LayoutClockDomain::UnscaledPresentation)
        return Result<PresentationOperationMetadata, Diagnostics>::failure(
            {diagnostic("presentation.invalid_active_text_operation",
                        "ActiveText operation requires a nonzero identity, a causal phase, and a "
                        "valid clock domain")});
    return Result<PresentationOperationMetadata, Diagnostics>::success(
        {.operation = operation.id,
         .sequence = PresentationOperationSequence::from_number(1),
         .owner = PresentationOperationOwner::GameplayRuntime,
         .checkpoint_class = CheckpointClass::CausalBarrier,
         .completion = NoPresentationCompletion{}});
}
} // namespace

PresentationCoordinator::PresentationCoordinator(
    PresentationSnapshotBackendPort* snapshot_backend,
    PresentationOperationBackendPort* operation_backend)
    : m_snapshot_backend(snapshot_backend), m_operation_backend(operation_backend)
{
}

Result<PresentationOperationLifecycle, Diagnostics>
PresentationCoordinator::accept(const PresentationOperation& operation)
{
    return std::visit(
        [this](const auto& value) -> Result<PresentationOperationLifecycle, Diagnostics> {
            auto metadata = normalize(value);
            if (!metadata)
                return Result<PresentationOperationLifecycle, Diagnostics>::failure(
                    metadata.error());
            auto finite = lower_finite_operation(AuthoredPresentationOperation{value});
            if (m_snapshot) {
                auto qualified = qualify_stage_target(finite, *m_snapshot);
                if (!qualified)
                    return Result<PresentationOperationLifecycle, Diagnostics>::failure(
                        std::move(qualified).error());
            }
            return accept_normalized(std::move(finite), std::move(*metadata.value_if()));
        },
        operation.value);
}

Result<PresentationOperationLifecycle, Diagnostics>
PresentationCoordinator::accept(const AudioOperation& operation)
{
    auto metadata = normalize(operation);
    if (!metadata)
        return Result<PresentationOperationLifecycle, Diagnostics>::failure(metadata.error());
    return accept_normalized(operation, std::move(*metadata.value_if()));
}

Result<PresentationOperationLifecycle, Diagnostics>
PresentationCoordinator::accept(const ActiveTextPresentationOperation& operation)
{
    auto metadata = normalize(operation);
    if (!metadata)
        return Result<PresentationOperationLifecycle, Diagnostics>::failure(metadata.error());
    return accept_normalized(operation, std::move(*metadata.value_if()));
}

Result<PresentationOperationLifecycle, Diagnostics>
PresentationCoordinator::accept_normalized(CoordinatedPresentationOperation operation,
                                           PresentationOperationMetadata metadata)
{
    if (find(metadata.operation))
        return Result<PresentationOperationLifecycle, Diagnostics>::failure({diagnostic(
            "presentation.duplicate_operation", "Operation identity was already accepted")});
    std::vector<std::size_t> replacements;
    // Live finite operations replace only after all backend preparation
    // succeeds. Without a realizer, ordinary logical operations are admitted
    // synchronously; named motions retain their explicit startup barrier.
    const bool defer_replacement = m_operation_backend || staged_motion(operation);
    if (const auto target = finite_target(operation); target && !defer_replacement) {
        for (std::size_t index = 0; index < m_records.size(); ++index) {
            const auto current_target = finite_target(m_records[index].operation);
            if (!terminal(m_records[index].lifecycle.state) && current_target &&
                *current_target == *target)
                replacements.push_back(index);
        }
    }
    if (const auto target = audio_target(operation)) {
        for (std::size_t index = 0; index < m_records.size(); ++index) {
            const auto current_target = audio_target(m_records[index].operation);
            if (!terminal(m_records[index].lifecycle.state) && current_target &&
                *current_target == *target)
                replacements.push_back(index);
        }
    }
    std::uint64_t checkpoint_revision_increments =
        metadata.checkpoint_class == CheckpointClass::CausalBarrier ? 1 : 0;
    for (const auto index : replacements) {
        if (m_records[index].lifecycle.metadata.checkpoint_class == CheckpointClass::CausalBarrier)
            ++checkpoint_revision_increments;
    }
    if (checkpoint_revision_increments >
        std::numeric_limits<std::uint64_t>::max() - m_checkpoint_status.revision.number())
        return Result<PresentationOperationLifecycle, Diagnostics>::failure(
            {diagnostic("presentation.checkpoint_status_exhausted",
                        "Presentation checkpoint-status revision is exhausted")});
    if (m_next_sequence == 0 || m_next_sequence == std::numeric_limits<std::uint64_t>::max())
        return Result<PresentationOperationLifecycle, Diagnostics>::failure({diagnostic(
            "presentation.sequence_exhausted", "Presentation operation sequence is exhausted")});
    metadata.sequence = PresentationOperationSequence::from_number(m_next_sequence++);
    Record record{{metadata, PresentationOperationAccepted{}}, std::move(operation), false, false};
    m_records.push_back(std::move(record));
    if (metadata.checkpoint_class == CheckpointClass::CausalBarrier)
        add_barrier(metadata);
    const PresentationOperationRef replacement = metadata.operation;
    for (const auto index : replacements) {
        auto replaced =
            transition_terminal(m_records[index], PresentationOperationReplaced{replacement});
        if (!replaced)
            return Result<PresentationOperationLifecycle, Diagnostics>::failure(
                std::move(replaced).error());
    }
    rebuild_views();
    return Result<PresentationOperationLifecycle, Diagnostics>::success(m_records.back().lifecycle);
}

Result<void, Diagnostics>
PresentationCoordinator::acknowledge(const BackendOperationAcknowledgement& acknowledgement)
{
    auto* record = find(acknowledgement.operation);
    if (!record)
        return Result<void, Diagnostics>::failure({diagnostic(
            "presentation.stale_acknowledgement", "Acknowledgement names no accepted operation")});
    if (record->lifecycle.metadata.sequence != acknowledgement.sequence)
        return Result<void, Diagnostics>::failure(
            {diagnostic("presentation.wrong_sequence",
                        "Acknowledgement sequence does not match the operation")});
    if (record->lifecycle.metadata.owner != acknowledgement.owner)
        return Result<void, Diagnostics>::failure({diagnostic(
            "presentation.wrong_owner", "Acknowledgement owner does not match the operation")});
    if (terminal(record->lifecycle.state))
        return Result<void, Diagnostics>::failure(
            {diagnostic("presentation.operation_terminal",
                        "Acknowledgement names an already-terminal operation")});
    if (std::holds_alternative<BackendOperationRunning>(acknowledgement.fact)) {
        if (std::holds_alternative<PresentationOperationRunning>(record->lifecycle.state) &&
            !record->running_reacknowledgement_allowed)
            return Result<void, Diagnostics>::failure({diagnostic(
                "presentation.duplicate_acknowledgement", "Operation is already running")});
        if (finite_target(record->operation) &&
            (m_operation_backend || staged_motion(record->operation))) {
            const auto target = finite_target(record->operation);
            for (auto& previous : m_records) {
                if (previous.lifecycle.metadata.sequence.number() >=
                        record->lifecycle.metadata.sequence.number() ||
                    terminal(previous.lifecycle.state) ||
                    finite_target(previous.operation) != target)
                    continue;
                auto replaced = transition_terminal(
                    previous, PresentationOperationReplaced{record->lifecycle.metadata.operation});
                if (!replaced)
                    return replaced;
            }
        }
        record->running_reacknowledgement_allowed = false;
        record->lifecycle.state = PresentationOperationRunning{};
        rebuild_views();
        return Result<void, Diagnostics>::success();
    }
    if (std::holds_alternative<BackendOperationCompleted>(acknowledgement.fact))
        return transition_terminal(*record, PresentationOperationCompleted{});
    if (std::holds_alternative<BackendOperationReplaced>(acknowledgement.fact))
        return transition_terminal(*record, PresentationOperationReplaced{});
    const auto& failure = std::get<BackendOperationFailed>(acknowledgement.fact);
    return transition_terminal(*record,
                               PresentationOperationFailed{failure.domain, failure.diagnostic});
}

Result<void, Diagnostics> PresentationCoordinator::cancel(PresentationOperationRef operation,
                                                          PresentationCancellationReason reason)
{
    auto* record = find(operation);
    if (!record)
        return Result<void, Diagnostics>::failure({diagnostic(
            "presentation.unknown_operation", "Cancellation names no accepted operation")});
    return transition_terminal(*record, PresentationOperationCancelled{reason});
}

Result<void, Diagnostics> PresentationCoordinator::replace(PresentationOperationRef operation,
                                                           PresentationOperationRef replacement)
{
    auto* replacement_record = find(replacement);
    auto* record = find(operation);
    if (!record || !replacement_record || terminal(replacement_record->lifecycle.state))
        return Result<void, Diagnostics>::failure(
            {diagnostic("presentation.invalid_replacement",
                        "Replacement must name a live accepted operation")});
    if (record == replacement_record)
        return Result<void, Diagnostics>::failure(
            {diagnostic("presentation.invalid_replacement", "An operation cannot replace itself")});
    const auto current_target = finite_target(record->operation);
    const auto next_target = finite_target(replacement_record->operation);
    if (current_target.has_value() != next_target.has_value() ||
        (current_target && *current_target != *next_target))
        return Result<void, Diagnostics>::failure(
            {diagnostic("presentation.replacement_target_mismatch",
                        "Finite operations may replace only the same typed target domain")});
    return transition_terminal(*record, PresentationOperationReplaced{replacement});
}

Result<void, Diagnostics> PresentationCoordinator::skip(PresentationOperationRef operation)
{
    auto* record = find(operation);
    if (!record)
        return Result<void, Diagnostics>::failure(
            {diagnostic("presentation.unknown_operation", "Skip names no accepted operation")});
    if (terminal(record->lifecycle.state))
        return Result<void, Diagnostics>::failure(
            {diagnostic("presentation.operation_terminal", "Operation is already terminal")});
    const auto skippable = finite_skippable(record->operation);
    if (!skippable)
        return Result<void, Diagnostics>::failure(
            {diagnostic("presentation.operation_not_finite",
                        "Only finite presentation operations support skip")});
    if (!*skippable)
        return Result<void, Diagnostics>::failure(
            {diagnostic("presentation.operation_not_skippable",
                        "Fast-forward stopped at a non-skippable presentation operation")});
    return transition_terminal(*record, PresentationOperationCompleted{});
}

std::optional<CinematicSkipTarget> PresentationCoordinator::cinematic_skip_target() const noexcept
{
    const Record* foremost = nullptr;
    const Record* blocking = nullptr;
    std::int32_t foremost_order = 0;
    // Records keep start order, so an equal order replaces the earlier candidate.
    for (const auto& record : m_records) {
        const auto* cinematic = cinematic_effect(record.operation);
        if (!cinematic || terminal(record.lifecycle.state))
            continue;
        if (cinematic->presentation.allow_player_controls) {
            if (!foremost || cinematic->presentation.order >= foremost_order) {
                foremost = &record;
                foremost_order = cinematic->presentation.order;
            }
        } else if (!std::holds_alternative<NoPresentationCompletion>(
                       record.lifecycle.metadata.completion)) {
            blocking = &record;
        }
    }
    const auto* target = foremost ? foremost : blocking;
    if (!target)
        return std::nullopt;
    return CinematicSkipTarget{
        std::get<PresentationOperationId>(target->lifecycle.metadata.operation),
        foremost && finite_skippable(target->operation).value_or(false)};
}

Result<PresentationFastForwardResult, Diagnostics>
PresentationCoordinator::fast_forward_one(bool defer_causal_audio_settlement)
{
    // Cinematics cover the Stage, so their target is resolved before the operations beneath them.
    if (const auto target = cinematic_skip_target()) {
        if (!target->skippable)
            return Result<PresentationFastForwardResult, Diagnostics>::success(
                {PresentationFastForwardDisposition::StoppedAtNonSkippableOperation,
                 target->operation});
        auto skipped =
            transition_terminal(*find(target->operation), PresentationOperationCompleted{});
        if (!skipped)
            return Result<PresentationFastForwardResult, Diagnostics>::failure(
                std::move(skipped).error());
        return Result<PresentationFastForwardResult, Diagnostics>::success(
            {PresentationFastForwardDisposition::CompletedSkippableOperation, target->operation});
    }
    for (auto& record : m_records) {
        if (terminal(record.lifecycle.state) || cinematic_effect(record.operation))
            continue;
        const auto skippable = finite_skippable(record.operation);
        if (!skippable)
            continue;
        const auto operation = record.lifecycle.metadata.operation;
        if (!*skippable)
            return Result<PresentationFastForwardResult, Diagnostics>::success(
                {PresentationFastForwardDisposition::StoppedAtNonSkippableOperation, operation});
        if (defer_causal_audio_settlement && std::holds_alternative<AudioOperationId>(operation) &&
            record.lifecycle.metadata.checkpoint_class == CheckpointClass::CausalBarrier)
            return Result<PresentationFastForwardResult, Diagnostics>::success(
                {PresentationFastForwardDisposition::CompletedSkippableOperation, operation});
        auto skipped = transition_terminal(record, PresentationOperationCompleted{});
        if (!skipped)
            return Result<PresentationFastForwardResult, Diagnostics>::failure(
                std::move(skipped).error());
        return Result<PresentationFastForwardResult, Diagnostics>::success(
            {PresentationFastForwardDisposition::CompletedSkippableOperation, operation});
    }
    return Result<PresentationFastForwardResult, Diagnostics>::success(
        {PresentationFastForwardDisposition::Idle, std::nullopt});
}

void PresentationCoordinator::cancel_all(PresentationCancellationReason reason)
{
    for (auto& record : m_records) {
        if (!terminal(record.lifecycle.state))
            static_cast<void>(transition_terminal(record, PresentationOperationCancelled{reason}));
    }
}

Result<void, Diagnostics>
PresentationCoordinator::transition_terminal(Record& record, PresentationOperationState state)
{
    if (terminal(record.lifecycle.state))
        return Result<void, Diagnostics>::failure(
            {diagnostic("presentation.operation_terminal", "Operation is already terminal")});
    auto barrier = m_checkpoint_status.active_barriers.end();
    if (record.lifecycle.metadata.checkpoint_class == CheckpointClass::CausalBarrier) {
        barrier = std::find_if(
            m_checkpoint_status.active_barriers.begin(), m_checkpoint_status.active_barriers.end(),
            [&](const CheckpointBarrier& value) {
                const auto* source =
                    std::get_if<PresentationCheckpointBarrierSource>(&value.source);
                return source && source->operation == record.lifecycle.metadata.operation;
            });
        if (barrier == m_checkpoint_status.active_barriers.end())
            return Result<void, Diagnostics>::failure(
                {diagnostic("presentation.missing_checkpoint_barrier",
                            "Causal operation has no matching checkpoint barrier")});
        if (m_checkpoint_status.revision.number() == std::numeric_limits<std::uint64_t>::max())
            return Result<void, Diagnostics>::failure(
                {diagnostic("presentation.checkpoint_status_exhausted",
                            "Presentation checkpoint-status revision is exhausted")});
    }
    record.lifecycle.state = std::move(state);
    record.running_reacknowledgement_allowed = false;
    if (barrier != m_checkpoint_status.active_barriers.end()) {
        m_checkpoint_status.active_barriers.erase(barrier);
        m_checkpoint_status.revision =
            CheckpointStatusRevision::from_number(m_checkpoint_status.revision.number() + 1);
    }
    rebuild_views();
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
PresentationCoordinator::reconcile_snapshot(const RuntimePresentationSnapshot& snapshot)
{
    if (snapshot.revision.number() == 0)
        return Result<void, Diagnostics>::failure(
            {diagnostic("presentation.invalid_snapshot_revision",
                        "Presentation snapshot revision must be nonzero")});
    if (m_snapshot && m_snapshot->revision == snapshot.revision && *m_snapshot != snapshot)
        return Result<void, Diagnostics>::failure(
            {diagnostic("presentation.snapshot_revision_conflict",
                        "A snapshot revision cannot identify two different desired-state values")});
    const auto previous_activity = m_checkpoint_status.reconstructible_activity;
    const auto previous_checkpoint_revision = m_checkpoint_status.revision;
    auto activity_updated = update_reconstructible_activity(snapshot);
    if (!activity_updated)
        return activity_updated;
    if (m_snapshot_backend && m_reconciled_revision != snapshot.revision) {
        auto reconciled = m_snapshot_backend->reconcile(snapshot);
        if (!reconciled) {
            m_checkpoint_status.reconstructible_activity = previous_activity;
            m_checkpoint_status.revision = previous_checkpoint_revision;
            return reconciled;
        }
        m_reconciled_revision = snapshot.revision;
    }
    m_snapshot = snapshot;
    return Result<void, Diagnostics>::success();
}

std::optional<CoordinatedOperationDelivery>
PresentationCoordinator::pending_finite_delivery(PresentationOperationId operation) const
{
    const auto* record = find(operation);
    if (!record || record->delivered || terminal(record->lifecycle.state) ||
        !std::holds_alternative<FinitePresentationOperation>(record->operation))
        return std::nullopt;
    return CoordinatedOperationDelivery{record->lifecycle.metadata, record->operation};
}

void PresentationCoordinator::mark_delivered(PresentationOperationId operation)
{
    if (auto* record = find(operation))
        record->delivered = true;
}

void PresentationCoordinator::detach_operation_completion(
    PresentationOperationId operation) noexcept
{
    auto* record = find(operation);
    if (!record || terminal(record->lifecycle.state))
        return;
    record->lifecycle.metadata.completion = NoPresentationCompletion{};
    if (record->lifecycle.metadata.checkpoint_class == CheckpointClass::CausalBarrier) {
        record->lifecycle.metadata.checkpoint_class = CheckpointClass::Disposable;
        const auto removed =
            std::erase_if(m_checkpoint_status.active_barriers, [&](const auto& barrier) {
                const auto* src = std::get_if<PresentationCheckpointBarrierSource>(&barrier.source);
                return src && src->operation == PresentationOperationRef{operation};
            });
        if (removed > 0 &&
            m_checkpoint_status.revision.number() < std::numeric_limits<std::uint64_t>::max()) {
            m_checkpoint_status.revision =
                CheckpointStatusRevision::from_number(m_checkpoint_status.revision.number() + 1);
        }
    }
    rebuild_views();
}

Result<void, Diagnostics> PresentationCoordinator::deliver_pending()
{
    if (!m_operation_backend)
        return Result<void, Diagnostics>::success();
    for (auto& record : m_records) {
        if (record.delivered || terminal(record.lifecycle.state))
            continue;
        auto delivered =
            m_operation_backend->realize({record.lifecycle.metadata, record.operation});
        if (!delivered)
            return delivered;
        record.delivered = true;
    }
    return Result<void, Diagnostics>::success();
}

void PresentationCoordinator::reset_backends(PresentationCancellationReason reason)
{
    if (m_operation_backend)
        m_operation_backend->reset(reason);
    if (m_snapshot_backend)
        m_snapshot_backend->reset(reason);
    m_reconciled_revision.reset();
    for (auto& record : m_records) {
        if (!terminal(record.lifecycle.state))
            record.delivered = false;
        if (std::holds_alternative<PresentationOperationRunning>(record.lifecycle.state))
            record.running_reacknowledgement_allowed = true;
    }
}

void PresentationCoordinator::clear_session()
{
    m_records.clear();
    m_lifecycle_view.clear();
    m_next_sequence = 1;
    m_checkpoint_status = {CheckpointStatusRevision::from_number(1), {}, std::nullopt};
    m_snapshot.reset();
    m_reconciled_revision.reset();
}

void PresentationCoordinator::retain_cinematic_playback(const CinematicPlaybackStatus& status)
{
    auto* record = find(status.operation);
    auto* finite = record ? std::get_if<FinitePresentationOperation>(&record->operation) : nullptr;
    auto* cinematic = finite ? std::get_if<CinematicVideoFiniteEffect>(&finite->effect) : nullptr;
    if (!cinematic)
        return;
    cinematic->volume = static_cast<double>(status.volume);
    cinematic->muted = status.muted;
    cinematic->restored =
        CinematicPlaybackState{status.position.snapshot(), status.position.loop_count};
}

void PresentationCoordinator::invalidate_visual_realizations() noexcept
{
    m_reconciled_revision.reset();
    for (auto& record : m_records) {
        if (std::holds_alternative<AudioOperation>(record.operation) ||
            terminal(record.lifecycle.state))
            continue;
        record.delivered = false;
        if (std::holds_alternative<PresentationOperationRunning>(record.lifecycle.state))
            record.running_reacknowledgement_allowed = true;
    }
}

PresentationCoordinator::Record* PresentationCoordinator::find(PresentationOperationRef operation)
{
    const auto found = std::find_if(m_records.begin(), m_records.end(), [&](const Record& record) {
        return record.lifecycle.metadata.operation == operation;
    });
    return found == m_records.end() ? nullptr : &*found;
}

const PresentationCoordinator::Record*
PresentationCoordinator::find(PresentationOperationRef operation) const
{
    const auto found = std::find_if(m_records.begin(), m_records.end(), [&](const Record& record) {
        return record.lifecycle.metadata.operation == operation;
    });
    return found == m_records.end() ? nullptr : &*found;
}

void PresentationCoordinator::add_barrier(const PresentationOperationMetadata& metadata)
{
    m_checkpoint_status.active_barriers.push_back(
        {CheckpointBarrierId::from_number(metadata.sequence.number()),
         PresentationCheckpointBarrierSource{metadata.operation},
         CheckpointBarrierKind::PresentationCausalOperation});
    m_checkpoint_status.revision =
        CheckpointStatusRevision::from_number(m_checkpoint_status.revision.number() + 1);
}

Result<void, Diagnostics> PresentationCoordinator::update_reconstructible_activity(
    const RuntimePresentationSnapshot& snapshot)
{
    PresentationReconstructibleActivity activity{.snapshot = snapshot.revision,
                                                 .actor_idles = {},
                                                 .environment_loops = {},
                                                 .desired_audio = {}};
    if (snapshot.stages) {
        for (const auto& stage : snapshot.stages->stages) {
            if (!stage_has_visible_viewport(stage))
                continue;
            for (const auto& node : stage.nodes) {
                const auto binding = snapshot.stages->semantic_bindings.find(node.key);
                if (binding == snapshot.stages->semantic_bindings.end() ||
                    !stage_node_visible(stage, node))
                    continue;
                if (const auto* actor = std::get_if<StageCharacterBinding>(&binding->second)) {
                    const auto has_active_motion = [&](const MountedStageNode& target) {
                        if (!target.ambient_motion &&
                            !snapshot.stages->desired_motion.contains(target.key))
                            return false;
                        const auto motions =
                            resolve_node_ambient_motions(*snapshot.stages, stage, target);
                        return motions && !motions.value().empty();
                    };
                    // Character idle lowers to an ambient Motion Track on its Sprite layers.
                    const bool oscillates =
                        has_active_motion(node) ||
                        std::ranges::any_of(stage.nodes, [&](const auto& layer) {
                            return layer.parent == node.occurrence &&
                                   stage_node_visible(stage, layer) && has_active_motion(layer);
                        });
                    if (oscillates)
                        activity.actor_idles.push_back(actor->actor);
                } else if (const auto* environment =
                               std::get_if<PresentationEnvironmentInstanceId>(&binding->second)) {
                    activity.environment_loops.push_back(*environment);
                }
            }
        }
    }
    for (const auto& audio : snapshot.desired_audio)
        activity.desired_audio.push_back(audio.instance);

    if (m_checkpoint_status.reconstructible_activity == activity)
        return Result<void, Diagnostics>::success();
    if (m_checkpoint_status.revision.number() == std::numeric_limits<std::uint64_t>::max())
        return Result<void, Diagnostics>::failure(
            {diagnostic("presentation.checkpoint_status_exhausted",
                        "Presentation checkpoint-status revision is exhausted")});
    m_checkpoint_status.reconstructible_activity = std::move(activity);
    m_checkpoint_status.revision =
        CheckpointStatusRevision::from_number(m_checkpoint_status.revision.number() + 1);
    return Result<void, Diagnostics>::success();
}

void PresentationCoordinator::rebuild_views()
{
    m_lifecycle_view.clear();
    m_lifecycle_view.reserve(m_records.size());
    for (const auto& record : m_records)
        m_lifecycle_view.push_back(record.lifecycle);
}

const std::vector<PresentationOperationLifecycle>&
PresentationCoordinator::lifecycles() const noexcept
{
    return m_lifecycle_view;
}

bool PresentationCoordinator::has_active_visual_operation() const noexcept
{
    return std::any_of(m_records.begin(), m_records.end(), [](const Record& record) {
        if (terminal(record.lifecycle.state))
            return false;
        return finite_target(record.operation).has_value();
    });
}

bool PresentationCoordinator::stage_channel_write_active(std::uint64_t serial) const noexcept
{
    return serial != 0 && std::ranges::any_of(m_records, [&](const Record& record) {
               const auto* finite = std::get_if<FinitePresentationOperation>(&record.operation);
               const auto* node =
                   finite ? std::get_if<StageNodeFiniteEffect>(&finite->effect) : nullptr;
               if (!node || terminal(record.lifecycle.state))
                   return false;
               const auto* ease = std::get_if<StageDirectWrite>(&node->effect);
               const auto* track = std::get_if<StageMotionTrackPlayback>(&node->effect);
               return (ease && ease->serial == serial) || (track && track->serial == serial);
           });
}

const PresentationCheckpointStatus& PresentationCoordinator::checkpoint_status() const noexcept
{
    return m_checkpoint_status;
}

std::optional<RuntimePresentationSnapshot> PresentationCoordinator::desired_snapshot() const
{
    return m_snapshot;
}
} // namespace noveltea::core
