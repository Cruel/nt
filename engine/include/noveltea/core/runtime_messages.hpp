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
#include <memory>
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
struct ControllerModelCommand {
    StageOccurrenceId occurrence;
    StageNodeKey key;
    compiled::ModelPlaybackCommand command;
    bool operator==(const ControllerModelCommand&) const = default;
};
struct ControllerLightCommand {
    StageOccurrenceId occurrence;
    StageNodeKey key;
    LightOverride patch;
    bool operator==(const ControllerLightCommand&) const = default;
};
struct ControllerStageParametersCommand {
    StageOccurrenceId occurrence;
    StageNodeKey key;
    StageParameterOverride patch;
    bool operator==(const ControllerStageParametersCommand&) const = default;
};
struct ControllerMoveInteractable {
    InteractableInstanceId instance;
    compiled::InteractableLocation location;
    bool require_drop = false;
    std::optional<DropSelection> drop = std::nullopt;
    bool operator==(const ControllerMoveInteractable&) const = default;
};
struct ControllerMoveOffscreen {
    InteractableInstanceId instance;
    RoomId room;
    StageMountSlotId mount;
    StageNodePath node;
    std::uint64_t revision;
    bool operator==(const ControllerMoveOffscreen&) const = default;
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
struct LayoutFadeRequest {
    std::chrono::milliseconds duration{0};
    bool skippable = true;
    bool operator==(const LayoutFadeRequest&) const = default;
};
struct ControllerMountLayout {
    DesiredMountedLayout mount;
    std::optional<LayoutFadeRequest> entrance = std::nullopt;
    bool operator==(const ControllerMountLayout&) const = default;
};
struct ControllerUnmountLayout {
    MountedLayoutPresentationKey key;
    PresentationOwner owner;
    std::optional<LayoutFadeRequest> exit = std::nullopt;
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
struct ArchetypeInstanceConfiguration {
    ArchetypeId archetype;
    bool operator==(const ArchetypeInstanceConfiguration&) const = default;
};
struct CompiledInstanceConfiguration {
    GameplayInstanceRef instance;
    bool operator==(const CompiledInstanceConfiguration&) const = default;
};
struct EffectiveInstanceConfiguration {
    GameplayInstanceRef instance;
    bool operator==(const EffectiveInstanceConfiguration&) const = default;
};
using RuntimeInstanceConfigurationRequest =
    std::variant<ArchetypeInstanceConfiguration, CompiledInstanceConfiguration,
                 EffectiveInstanceConfiguration>;

// Narrow reusable matcher for exact live Interactable Instances. Empty fields mean broad matching;
// populated fields are conjunctive rather than a second recursive boolean expression language.
struct InteractableMatcher {
    std::optional<InteractableDefinitionId> definition;
    std::vector<TraitId> traits;
    std::vector<InteractablePropertyMatch> properties;
    std::optional<InteractableInstanceId> instance;

    InteractableMatcher() = default;
    explicit InteractableMatcher(InteractableDefinitionId definition_id)
        : definition(std::move(definition_id))
    {
    }
    explicit InteractableMatcher(std::optional<InteractableDefinitionId> definition_id)
        : definition(std::move(definition_id))
    {
    }
    bool operator==(const InteractableMatcher&) const = default;
};

struct InteractableQuantityFilter {
    InteractableMatcher matcher;
    std::optional<compiled::InteractableLocation> location;

    InteractableQuantityFilter() = default;
    InteractableQuantityFilter(std::optional<InteractableDefinitionId> definition,
                               std::optional<compiled::InteractableLocation> target_location)
        : matcher(std::move(definition)), location(std::move(target_location))
    {
    }
    bool operator==(const InteractableQuantityFilter&) const = default;
};

struct InteractableQuantityMutation {
    std::uint64_t quantity = 0;
    std::vector<InteractableInstanceId> surviving;
    std::vector<InteractableInstanceId> changed;
    std::vector<InteractableInstanceId> created;
    std::vector<InteractableInstanceId> ended;
    bool operator==(const InteractableQuantityMutation&) const = default;
};

enum class InteractableRoomPresentationPolicy : std::uint8_t {
    Resolve,
    None,
    Drop
};

// World operations that return identities or quantity results carry the exact
// predicted result. Dispatch must reproduce that result before committing.
struct ControllerCreateCharacter {
    RuntimeInstanceConfigurationRequest source;
    CharacterWorldLocation location;
    bool enabled;
    bool visible;
    bool operator==(const ControllerCreateCharacter&) const = default;
};
struct ControllerCreateQuantity {
    InteractableDefinitionId definition;
    std::uint64_t quantity;
    compiled::InteractableLocation location;
    bool enabled;
    bool visible;
    InteractableRoomPresentationPolicy presentation;
    bool operator==(const ControllerCreateQuantity&) const = default;
};
struct ControllerSplitQuantity {
    InteractableInstanceId source;
    std::uint64_t quantity;
    bool operator==(const ControllerSplitQuantity&) const = default;
};
struct ControllerMergeQuantity {
    InteractableInstanceId receiver;
    InteractableInstanceId donor;
    bool operator==(const ControllerMergeQuantity&) const = default;
};
struct ControllerTransferQuantity {
    std::variant<InteractableInstanceId, InteractableQuantityFilter> source;
    std::uint64_t quantity;
    compiled::InteractableLocation location;
    bool operator==(const ControllerTransferQuantity&) const = default;
};
struct ControllerAddQuantity {
    InteractableDefinitionId definition;
    std::uint64_t quantity;
    compiled::InteractableLocation location;
    bool operator==(const ControllerAddQuantity&) const = default;
};
struct ControllerConsumeQuantity {
    std::variant<InteractableInstanceId, InteractableQuantityFilter> source;
    std::uint64_t quantity;
    bool operator==(const ControllerConsumeQuantity&) const = default;
};
struct ControllerDestroyInstance {
    GameplayInstanceRef instance;
    bool operator==(const ControllerDestroyInstance&) const = default;
};
struct ControllerReplaceConfiguration {
    GameplayInstanceRef instance;
    RuntimeInstanceConfigurationRequest source;
    bool operator==(const ControllerReplaceConfiguration&) const = default;
};
struct ControllerClearConfiguration {
    GameplayInstanceRef instance;
    bool operator==(const ControllerClearConfiguration&) const = default;
};
using ControllerWorldOperation =
    std::variant<ControllerCreateCharacter, ControllerCreateQuantity, ControllerSplitQuantity,
                 ControllerMergeQuantity, ControllerTransferQuantity, ControllerAddQuantity,
                 ControllerConsumeQuantity, ControllerDestroyInstance,
                 ControllerReplaceConfiguration, ControllerClearConfiguration>;
using ControllerWorldResult =
    std::variant<std::monostate, CharacterId, InteractableQuantityMutation>;
struct ControllerWorldCommand {
    ControllerWorldOperation operation;
    ControllerWorldResult expected;
    bool operator==(const ControllerWorldCommand&) const = default;
};

// Closed state-only vocabulary. External operations require their own admission seam.
using ControllerStateCommand =
    std::variant<ControllerMoveInteractable, ControllerMoveOffscreen, ControllerMoveCharacter,
                 ControllerMountStage, ControllerUnmountStage, ControllerMountLayout,
                 ControllerUnmountLayout, ControllerReservedLayout, ControllerSetAudio,
                 ControllerRemoveAudio, ControllerRemoveAudioPurpose, ControllerWorldCommand>;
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
struct ControllerAudioCommand {
    compiled::AudioAction action;
    compiled::AudioPurpose purpose;
    std::optional<AssetId> asset;
    std::chrono::milliseconds fade;
    double gain;
    double pan;
    compiled::AudioCausality causality;
    compiled::AudioPausePolicy pause_policy;
    compiled::AudioSkipBehavior skip_behavior;
    bool duck = true;
    bool operator==(const ControllerAudioCommand&) const = default;
};
using ControllerCommand =
    std::variant<ControllerPropertyCommand, ControllerTransformCommand, ControllerStateCommand,
                 ControllerTransition, MountedCompositionSignal, ControllerAudioCommand,
                 ControllerModelCommand, ControllerLightCommand, ControllerStageParametersCommand>;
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

struct RollbackInput {
    std::size_t steps = 1;
    auto operator<=>(const RollbackInput&) const = default;
};
struct RollforwardInput {
    std::size_t steps = 1;
    auto operator<=>(const RollforwardInput&) const = default;
};
struct TextLogJumpInput {
    std::uint64_t occurrence_id;
    auto operator<=>(const TextLogJumpInput&) const = default;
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
// Receipts contain no physical cursor or backend identity. A replay driver can
// supply them when replaying a recording in a newly constructed session.
struct RecordedAudioSeekReceipt {
    std::optional<std::size_t> matched;
    Diagnostics diagnostics;
    bool operator==(const RecordedAudioSeekReceipt&) const = default;
};
struct ReplayPlaybackInput {
    std::optional<std::vector<RecordedAudioSeekReceipt>> audio_seek_receipts = std::nullopt;
    bool operator==(const ReplayPlaybackInput&) const = default;
};
struct CompletePresentationInput {
    PresentationOperationId operation;
    FlowFrameId owner;
    PresentationFlowBlockerHandle completion;
    PlaybackWaitOutcomeKind outcome = PlaybackWaitOutcomeKind::Completed;
    auto operator<=>(const CompletePresentationInput&) const = default;
};
struct CancelPresentationInput {
    PresentationOperationId operation;
    FlowFrameId owner;
    PresentationFlowBlockerHandle completion;
    std::optional<Diagnostic> failure = std::nullopt;
    std::optional<PlaybackWaitOutcomeKind> outcome = std::nullopt;
    bool operator==(const CancelPresentationInput&) const = default;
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
enum class AudioBoundaryOutcome : std::uint8_t {
    Completed,
    Cancelled,
    Terminated
};
struct AudioReplayOperationKey {
    std::size_t ordinal;
    compiled::AudioAction action;
    compiled::AudioPurpose purpose;
    std::optional<AssetId> asset;
    std::size_t owner_kind;
    std::string owner_key;
    std::optional<std::size_t> completion_kind;
    bool operator==(const AudioReplayOperationKey&) const = default;
};
// In-process semantic replay input: identities are rebound to the current
// accepted operation and exact waiter, never copied from the old session.
struct ReplayAudioBoundaryInput {
    std::size_t ordinal;
    AudioReplayOperationKey operation;
    AudioBoundaryOutcome outcome;
    bool operator==(const ReplayAudioBoundaryInput&) const = default;
};
struct RecordedAudioBoundary {
    std::size_t step_index;
    ReplayAudioBoundaryInput input;
    bool operator==(const RecordedAudioBoundary&) const = default;
};
struct AcknowledgeAudioTerminationInput {
    AudioOperationId operation;
    auto operator<=>(const AcknowledgeAudioTerminationInput&) const = default;
};
enum class StageActivitySettlement : std::uint8_t {
    Finished,
    Cancelled,
    Faulted
};
struct CompleteStageActivityInput {
    PresentationSessionId session;
    FlowFrameId owner;
    StageActivityFlowBlockerHandle handle;
    StageActivitySettlement settlement;
    std::string outcome;
    std::optional<CompositionValue> payload;
    std::optional<CompositionInputs> expect_inputs;
    bool operator==(const CompleteStageActivityInput&) const = default;
};
// A semantic playback step binds to the currently active activity, never a persisted handle.
struct MockStageActivityOutcomeInput {
    std::string outcome;
    std::optional<CompositionValue> payload;
    std::optional<CompositionInputs> expect_inputs;
    bool operator==(const MockStageActivityOutcomeInput&) const = default;
};
// Replay rebinds the accepted semantic settlement to the new session's live
// invocation. Raw session/frame/blocker identities never enter the recording.
struct ReplayStageActivityOutcomeInput {
    std::size_t ordinal;
    SceneId scene;
    SceneStepId step;
    StageActivitySettlement settlement;
    std::string outcome;
    std::optional<CompositionValue> payload;
    CompositionInputs expect_inputs;
    bool operator==(const ReplayStageActivityOutcomeInput&) const = default;
};
struct RecordedStageActivityOutcome {
    std::size_t step_index;
    ReplayStageActivityOutcomeInput input;
    bool operator==(const RecordedStageActivityOutcome&) const = default;
};
// An in-process admission token for a callback-local Layout transaction.
// Its work belongs to the originating RuntimeSession; it has no wire form.
struct LayoutProfileEventToken {};
struct LayoutProfileEventInput {
    std::shared_ptr<const LayoutProfileEventToken> token;
    bool operator==(const LayoutProfileEventInput&) const = default;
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
    CancelAudioInput, AcknowledgeAudioTerminationInput, ReplayAudioBoundaryInput,
    ControllerCommandBatchInput, CompleteStageActivityInput, MockStageActivityOutcomeInput,
    ReplayStageActivityOutcomeInput, LayoutProfileEventInput, RollbackInput, RollforwardInput,
    TextLogJumpInput>;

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

using AudioSeekSelection = std::variant<DesiredAudioInstanceId, compiled::AudioPurpose>;
using AudioSeekTarget = std::variant<DesiredAudioOperationTarget, AudioPurposeOperationTarget>;
// Disposable presentation request, not an authored or persisted playback operation.
struct AudioSeekOperation {
    std::uint64_t generation;
    AudioSeekTarget target;
    std::uint64_t time_ms;
};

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
    std::optional<std::uint64_t> start_ms = std::nullopt;
    std::optional<CharacterId> speaker = std::nullopt;
    bool speech_sync = true;
    bool duck = true;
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
