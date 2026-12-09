#pragma once

#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/checkpoint_contracts.hpp"
#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/feature_view.hpp"
#include "noveltea/core/flow.hpp"
#include "noveltea/core/presentation_contracts.hpp"
#include "noveltea/core/presentation_operation_contracts.hpp"
#include "noveltea/core/runtime_value.hpp"
#include "noveltea/core/session_operation_id.hpp"
#include "noveltea/core/session_state.hpp"
#include "noveltea/core/typed_save_slot_store.hpp"
#include "noveltea/core/spatial_stage.hpp"

#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace noveltea::core {

struct StartRuntimeInput {
    auto operator<=>(const StartRuntimeInput&) const = default;
};
struct StopRuntimeInput {
    auto operator<=>(const StopRuntimeInput&) const = default;
};
struct ResetRuntimeInput {
    PersistableValue startup_context{PersistableValue::Object{}};
    bool show_title = false;
    bool operator==(const ResetRuntimeInput&) const = default;
};
struct AdvanceTimeInput {
    std::chrono::microseconds elapsed{0};
    // Headless semantic advances default both clocks to the supplied logical delta.
    std::optional<std::chrono::microseconds> unscaled_elapsed = std::nullopt;
    auto operator<=>(const AdvanceTimeInput&) const = default;
};
struct ContinueInput {
    auto operator<=>(const ContinueInput&) const = default;
};
struct FastForwardInput {
    auto operator<=>(const FastForwardInput&) const = default;
};
struct AdvanceDialogueRevealInput {
    FlowFrameId frame;
    DialogueId dialogue;
    DialogueSegmentId segment;
    double progress = 0.0;
    bool skipping = false;
    std::optional<std::size_t> page = std::nullopt;
    auto operator<=>(const AdvanceDialogueRevealInput&) const = default;
};
struct SelectSceneChoiceInput {
    SceneChoiceOptionId option;
    auto operator<=>(const SelectSceneChoiceInput&) const = default;
};
struct SelectDialogueChoiceInput {
    DialogueEdgeId edge;
    auto operator<=>(const SelectDialogueChoiceInput&) const = default;
};
struct NavigateRoomInput {
    RoomExitId exit;
    std::optional<RoomId> owner = std::nullopt;
    auto operator<=>(const NavigateRoomInput&) const = default;
};
struct BlendWorldCameraInput {
    StageNodeKey camera;
    TransformOverride transform;
    std::chrono::milliseconds duration{0};
    bool skippable = true;
    PresentationEasing easing = PresentationEasing::Linear;
    bool operator==(const BlendWorldCameraInput&) const = default;
};
struct SelectInteractionSubjectsInput {
    std::vector<compiled::InteractionSubject> subjects;
    bool operator==(const SelectInteractionSubjectsInput&) const = default;
};
struct ClearInteractionSubjectSelectionInput {
    auto operator<=>(const ClearInteractionSubjectSelectionInput&) const = default;
};
struct PrimaryActivateInput {
    compiled::InteractionSubject subject;
    std::optional<TriggerContext> trigger_context = std::nullopt;
    std::optional<LayoutPresentationParent> presentation_parent = std::nullopt;
    bool operator==(const PrimaryActivateInput&) const = default;
};
struct OpenVerbMenuInput {
    compiled::InteractionSubject subject;
    std::optional<TriggerContext> trigger_context = std::nullopt;
    std::optional<LayoutPresentationParent> presentation_parent = std::nullopt;
    bool operator==(const OpenVerbMenuInput&) const = default;
};
struct PresentInventoryInput {
    compiled::InventoryRef inventory;
    std::optional<LayoutId> layout;
    std::optional<TriggerContext> trigger_context;
    std::optional<LayoutPresentationParent> presentation_parent;
    bool coexist = false;
    bool operator==(const PresentInventoryInput&) const = default;
};
struct PresentContextualLayoutInput {
    LayoutId layout;
    std::optional<ScopedLayoutInstanceId> instance;
    std::optional<TriggerContext> trigger_context;
    LayoutPresentationParent presentation_parent;
    bool operator==(const PresentContextualLayoutInput&) const = default;
};
struct InvokeInteractionInput {
    VerbId verb;
    std::vector<InteractionSubjectBinding> bindings;
    bool operator==(const InvokeInteractionInput&) const = default;
};
struct BeginCommandBuilderInput {
    std::vector<compiled::InteractionSubject> watched_subjects;
    bool operator==(const BeginCommandBuilderInput&) const = default;
};
struct CommandBuilderSubjectPressInput {
    CommandBuilderOccurrenceId occurrence;
    compiled::InteractionSubject subject;
    bool operator==(const CommandBuilderSubjectPressInput&) const = default;
};
struct UpdateCommandBuilderWatchInput {
    CommandBuilderOccurrenceId occurrence;
    std::vector<compiled::InteractionSubject> watched_subjects;
    bool operator==(const UpdateCommandBuilderWatchInput&) const = default;
};
struct SubmitCommandBuilderInput {
    CommandBuilderOccurrenceId occurrence;
    VerbId verb;
    std::vector<InteractionSubjectBinding> bindings;
    bool operator==(const SubmitCommandBuilderInput&) const = default;
};
struct CancelCommandBuilderInput {
    CommandBuilderOccurrenceId occurrence;
    bool operator==(const CancelCommandBuilderInput&) const = default;
};
struct SetVariableDebugInput {
    PropertyId variable;
    std::optional<RuntimeValue> value;
    bool operator==(const SetVariableDebugInput&) const = default;
};
struct SetPropertyDebugInput {
    PropertyOwnerRef owner;
    PropertyId property;
    RuntimeValue value;
    bool operator==(const SetPropertyDebugInput&) const = default;
};
// A controller callback's gameplay writes cross the runtime boundary together.
// A missing owner denotes a Global Property; a missing value denotes unset.
struct ControllerPropertyCommand {
    std::optional<PropertyOwnerRef> owner;
    PropertyId property;
    std::optional<RuntimeValue> value;
    bool operator==(const ControllerPropertyCommand&) const = default;
};
struct ControllerTransformCommand {
    StageOccurrenceId occurrence;
    StageNodeKey key;
    TransformOverride transform;
    bool operator==(const ControllerTransformCommand&) const = default;
};
struct ControllerMoveInteractable {
    InteractableInstanceId instance;
    compiled::InteractableLocation location;
    bool operator==(const ControllerMoveInteractable&) const = default;
};
struct ControllerMoveCharacter {
    CharacterId character;
    CharacterWorldLocation location;
    bool operator==(const ControllerMoveCharacter&) const = default;
};
struct ControllerMountStage {
    DesiredMountedStage mount;
    bool operator==(const ControllerMountStage&) const = default;
};
struct ControllerUnmountStage {
    StageMountKey key;
    bool operator==(const ControllerUnmountStage&) const = default;
};
struct ControllerMountLayout {
    DesiredMountedLayout mount;
    bool operator==(const ControllerMountLayout&) const = default;
};
struct ControllerUnmountLayout {
    MountedLayoutPresentationKey key;
    PresentationOwner owner;
    bool operator==(const ControllerUnmountLayout&) const = default;
};
struct ControllerReservedLayout {
    compiled::LayoutSlot slot;
    std::optional<LayoutId> layout;
    bool operator==(const ControllerReservedLayout&) const = default;
};
struct ControllerSetAudio {
    DesiredAudioInstance value;
    bool operator==(const ControllerSetAudio&) const = default;
};
struct ControllerRemoveAudio {
    DesiredAudioInstanceId instance;
    PresentationOwner owner;
    bool operator==(const ControllerRemoveAudio&) const = default;
};
struct ControllerRemoveAudioPurpose {
    compiled::AudioPurpose purpose;
    PresentationOwner owner;
    bool operator==(const ControllerRemoveAudioPurpose&) const = default;
};
// Closed state-only vocabulary. External operations require their own admission seam.
using ControllerStateCommand =
    std::variant<ControllerMoveInteractable, ControllerMoveCharacter, ControllerMountStage,
                 ControllerUnmountStage, ControllerMountLayout, ControllerUnmountLayout,
                 ControllerReservedLayout, ControllerSetAudio, ControllerRemoveAudio,
                 ControllerRemoveAudioPurpose>;
struct ControllerNavigate {
    compiled::RoomExitRef exit;
    bool operator==(const ControllerNavigate&) const = default;
};
struct ControllerStartTransient {
    std::variant<SceneId, DialogueId> target;
    bool operator==(const ControllerStartTransient&) const = default;
};
struct ControllerCallChild {
    std::variant<SceneId, DialogueId> target;
    bool operator==(const ControllerCallChild&) const = default;
};
struct ControllerReplaceFlow {
    FlowTarget target;
    bool operator==(const ControllerReplaceFlow&) const = default;
};
using ControllerTransition = std::variant<ControllerNavigate, ControllerStartTransient,
                                          ControllerCallChild, ControllerReplaceFlow>;
using ControllerCommand =
    std::variant<ControllerPropertyCommand, ControllerTransformCommand, ControllerStateCommand,
                 ControllerTransition, MountedCompositionSignal>;
struct ControllerCommandBatchInput {
    StageOccurrenceId occurrence;
    StageNodeKey key;
    std::vector<ControllerCommand> commands;
    // Only the Replay driver supplies an ordinal. Live callbacks never do.
    std::optional<std::size_t> replay_ordinal = std::nullopt;
    bool operator==(const ControllerCommandBatchInput&) const = default;
};
struct RecordedControllerBatch {
    std::size_t ordinal;
    std::size_t step_index;
    ControllerCommandBatchInput input;
    [[nodiscard]] ControllerCommandBatchInput replay_input() const
    {
        auto result = input;
        result.replay_ordinal = ordinal;
        return result;
    }
    bool operator==(const RecordedControllerBatch&) const = default;
};
struct LayoutSignalInput {
    PresentationOwner owner;
    MountedLayoutPresentationKey key;
    LayoutMountOccurrenceId occurrence;
    LayoutSignalId signal;
    std::vector<LayoutSignalFieldValue> fields;
    bool operator==(const LayoutSignalInput&) const = default;
};
struct CompositionSignalInput {
    MountedCompositionSignal emission;
    // Only finite presentation markers supply a causal operation identity.
    std::optional<PresentationOperationId> operation = std::nullopt;
    std::optional<std::size_t> marker_index = std::nullopt;
    bool operator==(const CompositionSignalInput&) const = default;
};
struct CommitLayoutStateInput {
    PresentationOwner owner;
    MountedLayoutPresentationKey key;
    LayoutMountOccurrenceId occurrence;
    LayoutStateScope scope = LayoutStateScope::Session;
    PersistableValue value;
    bool operator==(const CommitLayoutStateInput&) const = default;
};
struct ClearLayoutStateInput {
    PresentationOwner owner;
    MountedLayoutPresentationKey key;
    LayoutMountOccurrenceId occurrence;
    LayoutStateScope scope = LayoutStateScope::Session;
    bool operator==(const ClearLayoutStateInput&) const = default;
};
struct DismissLayoutInput {
    PresentationOwner owner;
    MountedLayoutPresentationKey key;
    LayoutMountOccurrenceId occurrence;
    bool operator==(const DismissLayoutInput&) const = default;
};
struct SaveRuntimeInput {
    TypedSaveSlotId slot;
    auto operator<=>(const SaveRuntimeInput&) const = default;
};
struct LoadRuntimeInput {
    TypedSaveSlotId slot;
    auto operator<=>(const LoadRuntimeInput&) const = default;
};
struct BeginPlaybackInput {
    auto operator<=>(const BeginPlaybackInput&) const = default;
};
struct EndPlaybackInput {
    auto operator<=>(const EndPlaybackInput&) const = default;
};
struct ClearPlaybackInput {
    auto operator<=>(const ClearPlaybackInput&) const = default;
};
struct UndoPlaybackStepInput {
    auto operator<=>(const UndoPlaybackStepInput&) const = default;
};
struct ReplayPlaybackInput {
    auto operator<=>(const ReplayPlaybackInput&) const = default;
};
struct CompletePresentationInput {
    PresentationOperationId operation;
    FlowFrameId owner;
    PresentationFlowBlockerHandle completion;
    auto operator<=>(const CompletePresentationInput&) const = default;
};
struct CancelPresentationInput {
    PresentationOperationId operation;
    FlowFrameId owner;
    PresentationFlowBlockerHandle completion;
    auto operator<=>(const CancelPresentationInput&) const = default;
};
struct CompleteAudioInput {
    AudioOperationId operation;
    FlowFrameId owner;
    AudioCompletionHandle completion;
    auto operator<=>(const CompleteAudioInput&) const = default;
};
struct CancelAudioInput {
    AudioOperationId operation;
    FlowFrameId owner;
    AudioCompletionHandle completion;
    auto operator<=>(const CancelAudioInput&) const = default;
};
struct AcknowledgeAudioTerminationInput {
    AudioOperationId operation;
    auto operator<=>(const AcknowledgeAudioTerminationInput&) const = default;
};
using RuntimeInputMessage = std::variant<
    StartRuntimeInput, StopRuntimeInput, ResetRuntimeInput, AdvanceTimeInput, ContinueInput,
    FastForwardInput, AdvanceDialogueRevealInput, SelectSceneChoiceInput, SelectDialogueChoiceInput,
    NavigateRoomInput, BlendWorldCameraInput, SelectInteractionSubjectsInput,
    ClearInteractionSubjectSelectionInput, PrimaryActivateInput, OpenVerbMenuInput,
    PresentInventoryInput, PresentContextualLayoutInput, InvokeInteractionInput,
    BeginCommandBuilderInput, CommandBuilderSubjectPressInput, UpdateCommandBuilderWatchInput,
    SubmitCommandBuilderInput, CancelCommandBuilderInput, SetVariableDebugInput,
    SetPropertyDebugInput, LayoutSignalInput, CompositionSignalInput, CommitLayoutStateInput,
    ClearLayoutStateInput, DismissLayoutInput, SaveRuntimeInput, LoadRuntimeInput,
    BeginPlaybackInput, EndPlaybackInput, ClearPlaybackInput, UndoPlaybackStepInput,
    ReplayPlaybackInput, CompletePresentationInput, CancelPresentationInput, CompleteAudioInput,
    CancelAudioInput, AcknowledgeAudioTerminationInput, ControllerCommandBatchInput>;

using PresentationOperation = AuthoredPresentationOperation;

struct NewAudioPlaybackTarget {
    auto operator<=>(const NewAudioPlaybackTarget&) const = default;
};
struct AudioPlaybackOperationTarget {
    AudioOperationId operation;
    auto operator<=>(const AudioPlaybackOperationTarget&) const = default;
};
struct DesiredAudioOperationTarget {
    DesiredAudioInstanceId instance;
    PresentationOwner owner;
    bool operator==(const DesiredAudioOperationTarget&) const = default;
};
struct AudioPurposeOperationTarget {
    compiled::AudioPurpose purpose;
    PresentationOwner owner;
    bool operator==(const AudioPurposeOperationTarget&) const = default;
};
using AudioOperationTarget = std::variant<NewAudioPlaybackTarget, AudioPlaybackOperationTarget,
                                          DesiredAudioOperationTarget, AudioPurposeOperationTarget>;

struct AudioOperation {
    AudioOperationId id;
    compiled::AudioAction action;
    compiled::AudioPurpose purpose = compiled::AudioPurpose::SoundEffect;
    compiled::AudioPausePolicy pause_policy = compiled::AudioPausePolicy::Gameplay;
    std::optional<PresentationOwner> audio_owner;
    std::optional<AssetId> asset;
    std::chrono::milliseconds fade{0};
    double gain = 1.0;
    double pan = 0.0;
    std::optional<compiled::AudioPanSource> pan_source;
    std::optional<FlowFrameId> completion_owner;
    std::optional<AudioCompletionHandle> completion;
    AudioOperationTarget target = NewAudioPlaybackTarget{};
    compiled::AudioCausality causality = compiled::AudioCausality::Causal;
    bool synchronized = false;
    compiled::AudioSkipBehavior skip_behavior = compiled::AudioSkipBehavior::Suppress;
    bool operator==(const AudioOperation&) const = default;
};

enum class SaveOutcomeStatus : std::uint8_t {
    Saved,
    Loaded,
    Deleted,
    Failed
};
struct SaveOutcome {
    TypedSaveSlotId slot;
    SaveOutcomeStatus status = SaveOutcomeStatus::Saved;
    bool autosave = false;
    auto operator<=>(const SaveOutcome&) const = default;
};

struct PlaybackObservation {
    std::size_t step_index = 0;
    bool handled = false;
    auto operator<=>(const PlaybackObservation&) const = default;
};
struct DebuggerObservation {
    std::optional<FlowFrameId> active_frame;
    bool operator==(const DebuggerObservation&) const = default;
};
struct RuntimeStateObservation {
    RuntimeMode mode;
    std::optional<FlowFrameId> active_frame;
    std::optional<FlowBlockerKind> blocker;
    bool game_completed = false;
    bool operator==(const RuntimeStateObservation&) const = default;
};
struct RoomPresentationDiagnosticObservation {
    RoomId room;
    Diagnostics diagnostics;
    bool operator==(const RoomPresentationDiagnosticObservation&) const = default;
};
struct VerbOfferAmbiguityObservation {
    compiled::InteractionSubject subject;
    std::vector<VerbId> primary_verbs;
    bool operator==(const VerbOfferAmbiguityObservation&) const = default;
};
struct LayoutSignalObservation {
    PresentationOwner owner;
    MountedLayoutPresentationKey key;
    LayoutMountOccurrenceId occurrence;
    LayoutSignalId signal;
    std::vector<LayoutSignalFieldValue> fields;
    bool operator==(const LayoutSignalObservation&) const = default;
};
using RuntimeObservation =
    std::variant<PlaybackObservation, DebuggerObservation, RuntimeStateObservation,
                 RoomPresentationDiagnosticObservation, VerbOfferAmbiguityObservation,
                 LayoutSignalObservation, CheckpointRuntimeObservation>;

} // namespace noveltea::core
