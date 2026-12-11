#pragma once

#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/message_realization.hpp"

#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace noveltea::core {

class FlowExecutor;

class FlowFrameId {
public:
    FlowFrameId() = delete;
    [[nodiscard]] std::uint64_t number() const noexcept { return m_value; }
    auto operator<=>(const FlowFrameId&) const = default;

private:
    friend class FlowExecutor;
    friend class SessionState;
    explicit FlowFrameId(std::uint64_t value) noexcept : m_value(value) {}
    std::uint64_t m_value;
};

struct CallerDestination {};
struct ResumeRoomDestination {
    RoomId room;
};
struct NoReturnDestination {};
using ReturnDestination =
    std::variant<CallerDestination, ResumeRoomDestination, NoReturnDestination>;

struct SceneStepReady {};
struct SceneConditionWaitTarget {};
struct ScenePresentationOperationWaitTarget {
    SceneStepId event;
};
struct SceneAudioOperationWaitTarget {
    SceneStepId event;
};
struct SceneLayoutSignalWaitTarget {
    compiled::ScenePresentationOwner owner = compiled::ScenePresentationOwner::Invocation;
    compiled::LayoutSlot slot = compiled::LayoutSlot::Custom;
    std::uint64_t occurrence = 0;
    LayoutSignalId signal;
};
struct SceneCompositionSignalWaitTarget {
    compiled::ScenePresentationOwner owner;
    compiled::CompositionSignalSelector target;
    std::string signal;
};
using SceneSemanticWaitTarget =
    std::variant<SceneConditionWaitTarget, ScenePresentationOperationWaitTarget,
                 SceneAudioOperationWaitTarget, SceneLayoutSignalWaitTarget,
                 SceneCompositionSignalWaitTarget>;
struct SceneInstructionCompletionPosition {
    std::optional<SceneStepId> next_step;
    bool autosave_safe_point = false;
    std::optional<SceneSemanticWaitTarget> semantic_wait;
};
struct SceneAutosavePendingPosition {
    SceneStepId completed_step;
    std::optional<SceneStepId> next_step;
};
struct SceneChoiceSelectionPosition {};
struct SceneActivityPreEntryPosition {};
struct SceneChoiceEffectPosition {
    SceneChoiceOptionId option;
    std::size_t next_effect = 0;
    bool awaiting_completion = false;
};
using SceneStepSubstate = std::variant<SceneStepReady, SceneInstructionCompletionPosition,
                                       SceneAutosavePendingPosition, SceneChoiceSelectionPosition,
                                       SceneChoiceEffectPosition, SceneActivityPreEntryPosition>;
struct SceneFramePosition {
    std::optional<SceneStepId> next_step;
    SceneStepSubstate substate = SceneStepReady{};
    bool stage_initialized = false;
};

struct DialogueFramePosition {
    DialogueBlockId block;
    std::optional<DialogueSegmentId> segment;
    std::optional<DialogueEdgeId> edge;
    enum class Stage : std::uint8_t {
        EnterBlock,
        PresentSegment,
        ApplySegmentEffects,
        PresentChoices,
        ApplyChoiceEffects,
        FollowEdge,
        Complete
    } stage = Stage::EnterBlock;
    std::size_t next_effect = 0;
    bool awaiting_completion = false;
    std::size_t next_cue = 0;
    double reveal_progress = 0.0;
    std::optional<InteractionInstructionId> effect_command;
    std::size_t reveal_page = 0;

    DialogueFramePosition(
        DialogueBlockId block_value, std::optional<DialogueSegmentId> segment_value = std::nullopt,
        std::optional<DialogueEdgeId> edge_value = std::nullopt,
        Stage stage_value = Stage::EnterBlock, std::size_t next_effect_value = 0,
        bool awaiting_completion_value = false, std::size_t next_cue_value = 0,
        double reveal_progress_value = 0.0,
        std::optional<InteractionInstructionId> effect_command_value = std::nullopt,
        std::size_t reveal_page_value = 0)
        : block(std::move(block_value)), segment(std::move(segment_value)),
          edge(std::move(edge_value)), stage(stage_value), next_effect(next_effect_value),
          awaiting_completion(awaiting_completion_value), next_cue(next_cue_value),
          reveal_progress(reveal_progress_value), effect_command(std::move(effect_command_value)),
          reveal_page(reveal_page_value)
    {
    }

    auto operator<=>(const DialogueFramePosition&) const = default;
};

struct DialogueStageSlotRuntimeState {
    DialogueStageSlotId slot;
    std::optional<compiled::DialogueStageSlotState> value;
    bool operator==(const DialogueStageSlotRuntimeState&) const = default;
};
struct DialogueMediaSlotRuntimeState {
    DialogueMediaSlotId slot;
    std::optional<compiled::DialogueMediaContent> content;
    bool visible = true;
    bool operator==(const DialogueMediaSlotRuntimeState&) const = default;
};

struct InteractionSubjectBinding {
    VerbSlotId slot_id;
    compiled::InteractionSubject subject;
    bool operator==(const InteractionSubjectBinding&) const = default;
};
struct InteractionInvocationContext {
    VerbId verb;
    std::optional<RoomId> room;
    std::vector<InteractionSubjectBinding> bindings;
};
struct InteractionRuleProgramRef {
    InteractionId interaction;
    InteractionRuleId rule;
    bool operator==(const InteractionRuleProgramRef&) const = default;
};
struct VerbDefaultProgramRef {
    VerbId verb;
    bool operator==(const VerbDefaultProgramRef&) const = default;
};
struct ProjectUndefinedProgramRef {
    bool operator==(const ProjectUndefinedProgramRef&) const = default;
};
using InteractionProgramRef =
    std::variant<InteractionRuleProgramRef, VerbDefaultProgramRef, ProjectUndefinedProgramRef>;
enum class InteractionFallbackStage : std::uint8_t {
    SelectedProgram,
    VerbDefault,
    UndefinedInteraction,
    Complete
};
enum class InteractionExecutionOutcome : std::uint8_t {
    Pending,
    Handled,
    Unhandled,
    Failed
};
struct InteractionFramePosition {
    std::optional<InteractionInstructionId> next_instruction;
    InteractionFallbackStage fallback_stage = InteractionFallbackStage::SelectedProgram;
    InteractionExecutionOutcome outcome = InteractionExecutionOutcome::Pending;
    bool awaiting_completion = false;

    auto operator<=>(const InteractionFramePosition&) const = default;
};

enum class RoomEntryCause : std::uint8_t {
    Entrypoint,
    NavigationAttempt,
    DirectedRoomChange
};

enum class RoomTransitionKind : std::uint8_t {
    NavigationAttempt,
    DirectedRoomChange
};

enum class RoomRejectionStage : std::uint8_t {
    SourceCanLeave,
    ExitEligibility,
    TargetCanEnter
};

// The active Room context identifies one continuous committed stay.
struct RoomVisitContext {
    RoomId room;
    std::optional<RoomId> source_room;
    std::optional<compiled::RoomExitRef> entry_exit;
    RoomEntryCause entry_cause = RoomEntryCause::DirectedRoomChange;
    std::uint64_t entry_sequence = 0;
    std::uint64_t visit_index = 0;
    bool operator==(const RoomVisitContext&) const = default;
};

struct RoomTransitionContext {
    std::optional<RoomId> origin;
    RoomId target;
    std::optional<compiled::RoomExitRef> selected_exit;
    RoomEntryCause entry_cause = RoomEntryCause::DirectedRoomChange;
    std::optional<RoomVisitContext> source_context;
    bool operator==(const RoomTransitionContext&) const = default;
};

enum class RoomTransitionStage : std::uint8_t {
    SourceCanLeave,
    ExitCondition,
    TargetCanEnter,
    BeforeLeave,
    BeforeEnter,
    CommitRoomSwitch,
    AfterLeave,
    AfterEnter,
    RejectionProgram,
    Complete
};
struct RoomTransitionPosition {
    RoomTransitionStage stage = RoomTransitionStage::SourceCanLeave;
    std::size_t next_effect = 0;
    bool awaiting_completion = false;

    auto operator<=>(const RoomTransitionPosition&) const = default;
};

using FlowFramePosition = std::variant<SceneFramePosition, DialogueFramePosition,
                                       InteractionFramePosition, RoomTransitionPosition>;

struct DialogueHandoffState {
    FlowFrameId dialogue_frame;
    std::optional<RuntimeValue> payload;
    bool operator==(const DialogueHandoffState&) const = default;
};

struct SceneFrame {
    FlowFrameId frame_id;
    SceneId scene;
    SceneFramePosition position;
    ReturnDestination destination;
    std::vector<compiled::SceneInputBinding> inputs;
    std::optional<SceneOutcomeId> last_child_outcome;
    std::optional<DialogueHandoffState> dialogue_handoff;
    std::optional<FlowFrameId> preserved_dialogue_caller;
};
enum class DialogueWindowEntryKind : std::uint8_t {
    Line,
    Choice,
};

struct DialogueWindowEntry {
    std::uint64_t sequence;
    DialogueWindowEntryKind kind;
    DialogueId record_id;
    std::string item_id;
    bool seen_tracking = true;
    std::optional<std::string> seen_key;
    std::optional<CharacterId> speaker;
    TextMarkup markup = TextMarkup::Plain;
    std::string raw_text;
    std::optional<CapturedMessageOccurrence> localized_message;
    std::string presentation_mode = "adv";
    PersistableValue::Object meta;
};

struct DialogueWindow {
    std::uint64_t next_sequence = 1;
    std::vector<DialogueWindowEntry> entries = {};
    // Replaced entries are presentation-only and never part of a save.
    std::optional<DialogueWindowEntry> previous_line = std::nullopt;

    void clear() noexcept;
    void retain(DialogueWindowEntry entry, compiled::DialogueWindowPolicy policy,
                std::size_t max_entries, bool clear_first = false);
};

[[nodiscard]] compiled::DialogueWindowPresentation
resolve_dialogue_window_presentation(const compiled::DialogueWindowPresentation& dialogue,
                                     const compiled::DialogueWindowPresentation& block,
                                     const compiled::DialogueWindowPresentation& line = {});

struct DialogueFrame {
    FlowFrameId frame_id;
    DialogueId dialogue;
    DialogueFramePosition position;
    std::vector<DialogueStageSlotRuntimeState> stage_slots;
    std::vector<DialogueMediaSlotRuntimeState> media_slots;
    ReturnDestination destination;
    std::vector<CommandResultBinding> command_results;
    DialogueWindow window = {};
};
struct InteractionFrame {
    FlowFrameId frame_id;
    InteractionInvocationContext invocation;
    InteractionProgramRef program;
    InteractionFramePosition position;
    ReturnDestination destination;
    std::vector<CommandResultBinding> command_results;
};
struct RoomTransitionFrame {
    FlowFrameId frame_id;
    std::optional<RoomId> source_room;
    RoomId target_room;
    std::optional<compiled::RoomExitRef> selected_exit;
    RoomTransitionKind kind = RoomTransitionKind::DirectedRoomChange;
    RoomEntryCause entry_cause = RoomEntryCause::DirectedRoomChange;
    std::optional<RoomVisitContext> source_context;
    RoomTransitionPosition position;
    ReturnDestination destination = NoReturnDestination{};
    std::optional<RoomRejectionStage> rejection_stage;
    std::vector<CommandResultBinding> command_results;
};
using FlowFrame = std::variant<SceneFrame, DialogueFrame, InteractionFrame, RoomTransitionFrame>;
using FlowStack = std::vector<FlowFrame>;

// The foreground Dialogue, or the Dialogue explicitly preserved by its child Scene.
[[nodiscard]] const DialogueFrame* presented_dialogue_frame(const FlowStack& stack) noexcept;
[[nodiscard]] const FlowFrameId& flow_frame_id(const FlowFrame& frame) noexcept;
[[nodiscard]] const ReturnDestination& flow_return_destination(const FlowFrame& frame) noexcept;
[[nodiscard]] FlowFramePosition flow_frame_position(const FlowFrame& frame);

template<class Tag> class FlowBlockerHandle {
public:
    FlowBlockerHandle() = delete;
    [[nodiscard]] std::uint64_t number() const noexcept { return m_value; }
    auto operator<=>(const FlowBlockerHandle&) const = default;

private:
    friend class FlowExecutor;
    explicit FlowBlockerHandle(std::uint64_t value) noexcept : m_value(value) {}
    std::uint64_t m_value;
};

struct InputFlowBlockerTag;
struct DurationFlowBlockerTag;
struct PresentationFlowBlockerTag;
struct AudioFlowBlockerTag;
struct StageActivityFlowBlockerTag;
using InputFlowBlockerHandle = FlowBlockerHandle<InputFlowBlockerTag>;
using DurationFlowBlockerHandle = FlowBlockerHandle<DurationFlowBlockerTag>;
using PresentationFlowBlockerHandle = FlowBlockerHandle<PresentationFlowBlockerTag>;
using AudioFlowBlockerHandle = FlowBlockerHandle<AudioFlowBlockerTag>;
using StageActivityFlowBlockerHandle = FlowBlockerHandle<StageActivityFlowBlockerTag>;
using AnyFlowBlockerHandle =
    std::variant<InputFlowBlockerHandle, DurationFlowBlockerHandle, PresentationFlowBlockerHandle,
                 AudioFlowBlockerHandle, ScriptInvocationHandle, StageActivityFlowBlockerHandle>;

enum class FlowBlockerKind : std::uint8_t {
    Input,
    Duration,
    Presentation,
    Audio,
    Script,
    StageActivity
};
struct InputFlowBlocker {
    FlowFrameId owner;
    InputFlowBlockerHandle handle;
};
struct DurationFlowBlocker {
    FlowFrameId owner;
    DurationFlowBlockerHandle handle;
    std::chrono::milliseconds remaining{0};
};
struct PresentationFlowBlocker {
    FlowFrameId owner;
    PresentationFlowBlockerHandle handle;
};
struct AudioFlowBlocker {
    FlowFrameId owner;
    AudioFlowBlockerHandle handle;
};
struct ScriptFlowBlocker {
    FlowFrameId owner;
    ScriptInvocationHandle handle;
};
struct StageActivityFlowBlocker {
    FlowFrameId owner;
    StageActivityFlowBlockerHandle handle;
    CompositionInputs inputs;
};
using FlowBlocker = std::variant<InputFlowBlocker, DurationFlowBlocker, PresentationFlowBlocker,
                                 AudioFlowBlocker, ScriptFlowBlocker, StageActivityFlowBlocker>;

[[nodiscard]] const FlowFrameId& flow_blocker_owner(const FlowBlocker& blocker) noexcept;
[[nodiscard]] AnyFlowBlockerHandle flow_blocker_handle(const FlowBlocker& blocker);
[[nodiscard]] FlowBlockerKind flow_blocker_kind(const FlowBlocker& blocker) noexcept;

} // namespace noveltea::core
