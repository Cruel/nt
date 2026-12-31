#pragma once
#ifndef NOVELTEA_CORE_RUNTIME_MESSAGES_HPP
#define NOVELTEA_CORE_RUNTIME_MESSAGES_HPP

#include "noveltea/core/runtime_world_types.hpp"

#include <chrono>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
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
    // Click-ahead and text returning to its Voice skip disposable cues but still queue Voices.
    bool keeps_voice = false;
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
// Identifies one visit to a waiting Line, including repeated visits to the same segment.
struct DialogueLineOccurrence {
    FlowFrameId frame;
    InputFlowBlockerHandle wait;
    auto operator<=>(const DialogueLineOccurrence&) const = default;
};
// Live sources must supply `occurrence`. Semantic playback omits it to address the current Line.
struct DialogueInterruptInput {
    DialogueInterruptId interrupt;
    std::vector<InterruptPayloadInput> payload = {};
    std::optional<DialogueLineOccurrence> occurrence = std::nullopt;
    bool operator==(const DialogueInterruptInput&) const = default;
};
struct StatementNavigationInput {
    StatementNavigationDirection direction = StatementNavigationDirection::Next;
    std::optional<DialogueLineOccurrence> occurrence = std::nullopt;
    auto operator<=>(const StatementNavigationInput&) const = default;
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
struct AcknowledgeAudioTerminationInput {
    AudioOperationId operation;
    auto operator<=>(const AcknowledgeAudioTerminationInput&) const = default;
};
// A semantic playback step binds to the currently active activity, never a persisted handle.
struct MockStageActivityOutcomeInput {
    std::string outcome;
    std::optional<CompositionValue> payload;
    std::optional<CompositionInputs> expect_inputs;
    bool operator==(const MockStageActivityOutcomeInput&) const = default;
};

using RuntimeInputMessageVariant = std::variant<
    StartRuntimeInput, StopRuntimeInput, ResetRuntimeInput, AdvanceTimeInput, ContinueInput,
    FastForwardInput, AdvanceDialogueRevealInput, SelectSceneChoiceInput, SelectDialogueChoiceInput,
    DialogueInterruptInput, StatementNavigationInput, NavigateRoomInput, BlendWorldCameraInput,
    SelectInteractionSubjectsInput, ClearInteractionSubjectSelectionInput, PrimaryActivateInput,
    OpenVerbMenuInput, PresentInventoryInput, PresentContextualLayoutInput, InvokeInteractionInput,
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

struct RuntimeInputMessage {
    RuntimeInputMessageVariant value;

    RuntimeInputMessage();
    ~RuntimeInputMessage();
    RuntimeInputMessage(const RuntimeInputMessage&);
    RuntimeInputMessage& operator=(const RuntimeInputMessage&);
    RuntimeInputMessage(RuntimeInputMessage&&) noexcept;
    RuntimeInputMessage& operator=(RuntimeInputMessage&&) noexcept;

    template<class T>
        requires(!std::same_as<std::remove_cvref_t<T>, RuntimeInputMessage>) &&
                std::constructible_from<RuntimeInputMessageVariant, T>
    RuntimeInputMessage(T&& alternative) : value(std::forward<T>(alternative))
    {
    }

    template<class T> [[nodiscard]] bool holds() const noexcept
    {
        return std::holds_alternative<T>(value);
    }
    template<class T> [[nodiscard]] T* get_if() noexcept { return std::get_if<T>(&value); }
    template<class T> [[nodiscard]] const T* get_if() const noexcept
    {
        return std::get_if<T>(&value);
    }
    template<class T> [[nodiscard]] T& get() & { return std::get<T>(value); }
    template<class T> [[nodiscard]] const T& get() const& { return std::get<T>(value); }
    template<class T> [[nodiscard]] T&& get() && { return std::get<T>(std::move(value)); }
    template<class Visitor> decltype(auto) visit(Visitor&& visitor) &
    {
        return std::visit(std::forward<Visitor>(visitor), value);
    }
    template<class Visitor> decltype(auto) visit(Visitor&& visitor) const&
    {
        return std::visit(std::forward<Visitor>(visitor), value);
    }
    template<class Visitor> decltype(auto) visit(Visitor&& visitor) &&
    {
        return std::visit(std::forward<Visitor>(visitor), std::move(value));
    }
    [[nodiscard]] std::size_t index() const noexcept { return value.index(); }

    [[nodiscard]] bool operator==(const RuntimeInputMessage&) const;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_RUNTIME_MESSAGES_HPP
