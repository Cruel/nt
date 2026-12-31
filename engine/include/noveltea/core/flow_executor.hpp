#pragma once
#ifndef NOVELTEA_CORE_FLOW_EXECUTOR_HPP
#define NOVELTEA_CORE_FLOW_EXECUTOR_HPP

#include "noveltea/core/session_state.hpp"
#include "noveltea/runtime/runtime_world.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <variant>

namespace noveltea::core {

struct SaveState;

struct FlowBlockedOutcome {
    FlowBlocker blocker;
};
struct FlowModeChangedOutcome {
    RuntimeMode mode;
};
struct FlowBudgetYieldOutcome {
    std::size_t executed_units;
};
struct FlowPresentationBoundaryOutcome {};
struct FlowActivityPreEntryOutcome {};
struct FlowFaultOutcome {
    Diagnostics diagnostics;
};
using FlowRunOutcome =
    std::variant<FlowBlockedOutcome, FlowModeChangedOutcome, FlowBudgetYieldOutcome,
                 FlowPresentationBoundaryOutcome, FlowFaultOutcome, FlowActivityPreEntryOutcome>;

struct DetachedFlowStepResult {
    Diagnostics diagnostics;
    bool failed = false;
};

struct DetachedFlowRunSummary {
    Diagnostics diagnostics;
    bool state_changed = false;
};

class FlowExecutor {
public:
    FlowExecutor(const CompiledProject& project, SessionState& state) noexcept
        : m_project(project), m_state(state), m_standalone_world(std::in_place, project, state),
          m_world(&*m_standalone_world)
    {
    }
    FlowExecutor(const CompiledProject& project, SessionState& state,
                 runtime::RuntimeWorld& world) noexcept
        : m_project(project), m_state(state), m_world(&world)
    {
    }
    FlowExecutor(const FlowExecutor&) = delete;
    FlowExecutor& operator=(const FlowExecutor&) = delete;
    FlowExecutor(FlowExecutor&&) = delete;
    FlowExecutor& operator=(FlowExecutor&&) = delete;

    [[nodiscard]] static Result<SessionState, Diagnostics>
    restore_session(const CompiledProject& project, const SaveState& save);

    [[nodiscard]] Result<void, Diagnostics> start_transient(const SceneId& scene);
    [[nodiscard]] Result<void, Diagnostics> start_transient(const DialogueId& dialogue);
    [[nodiscard]] Result<void, Diagnostics>
    start_detached(const SceneId& scene, compiled::DetachedSceneOwner owner,
                   std::vector<compiled::SceneInputBinding> inputs,
                   std::optional<FlowFrameId> source = std::nullopt);
    [[nodiscard]] DetachedFlowRunSummary
    run_detached_flows(const std::function<DetachedFlowStepResult()>& step);
    void discard_all_detached() noexcept;
    [[nodiscard]] Result<void, Diagnostics>
    start_interaction(InteractionInvocationContext invocation, InteractionProgramRef program);
    [[nodiscard]] Result<void, Diagnostics>
    call_interaction(InteractionInvocationContext invocation, InteractionProgramRef program,
                     FlowFramePosition caller_next_position);

    [[nodiscard]] Result<void, Diagnostics> call_child(const SceneId& scene,
                                                       FlowFramePosition caller_next_position);
    [[nodiscard]] Result<void, Diagnostics>
    call_child(const SceneId& scene, std::vector<compiled::SceneInputBinding> inputs,
               FlowFramePosition caller_next_position, bool preserve_dialogue_caller_ui = false);
    [[nodiscard]] Result<void, Diagnostics> call_child(const DialogueId& dialogue,
                                                       std::optional<DialogueBlockId> start_block,
                                                       FlowFramePosition caller_next_position);
    [[nodiscard]] Result<bool, Diagnostics> handoff_dialogue(DialogueFramePosition next_position,
                                                             std::optional<RuntimeValue> payload);
    [[nodiscard]] Result<void, Diagnostics>
    resume_handed_off_dialogue(SceneFramePosition scene_next_position);
    [[nodiscard]] Result<void, Diagnostics> return_from_flow();
    [[nodiscard]] Result<void, Diagnostics>
    return_from_scene(std::optional<SceneOutcomeId> outcome);
    [[nodiscard]] Result<void, Diagnostics>
    apply_scene_terminal(const compiled::SceneTerminal& terminal);
    [[nodiscard]] Result<void, Diagnostics> apply_target(const FlowTarget& target);

    [[nodiscard]] Result<void, Diagnostics>
    start_navigation(const RoomId& target, const compiled::RoomExitRef& selected_exit);
    [[nodiscard]] Result<void, Diagnostics>
    call_navigation(const RoomId& target, const compiled::RoomExitRef& selected_exit,
                    FlowFramePosition caller_next_position);
    [[nodiscard]] Result<void, Diagnostics>
    call_directed_room_change(const RoomId& target, FlowFramePosition caller_next_position);
    [[nodiscard]] Result<void, Diagnostics> advance_room_transition(RoomTransitionStage stage,
                                                                    std::size_t next_effect = 0);
    [[nodiscard]] Result<void, Diagnostics>
    advance_room_transition(const RoomTransitionPosition& expected_position,
                            RoomTransitionPosition next_position);
    [[nodiscard]] Result<void, Diagnostics>
    mark_room_transition_wait(const RoomTransitionPosition& expected_position,
                              RoomTransitionPosition next_position);
    [[nodiscard]] Result<void, Diagnostics>
    advance_room_program(const RoomTransitionPosition& expected_position,
                         RoomTransitionPosition next_position);
    [[nodiscard]] Result<void, Diagnostics>
    finalize_room_rejection(const RoomTransitionPosition& expected_position,
                            RoomRejectionStage rejection_stage);
    [[nodiscard]] Result<void, Diagnostics> complete_room_rejection();
    [[nodiscard]] Result<void, Diagnostics> complete_room_transition();
    void abort_unpublished_navigation() noexcept;

    [[nodiscard]] Result<FlowBlocker, Diagnostics> block_top(FlowBlockerKind kind);
    [[nodiscard]] Result<FlowBlocker, Diagnostics> block_duration(DurationWait duration);
    [[nodiscard]] Result<FlowBlocker, Diagnostics> block_stage_activity(CompositionInputs inputs);
    [[nodiscard]] Result<bool, Diagnostics>
    advance_duration_blocker(const FlowFrameId& owner, const DurationFlowBlockerHandle& handle,
                             std::chrono::milliseconds elapsed);
    [[nodiscard]] Result<void, Diagnostics>
    validate_blocker(const FlowFrameId& owner, const AnyFlowBlockerHandle& handle) const;
    [[nodiscard]] Result<void, Diagnostics> resume_blocker(const FlowFrameId& owner,
                                                           const AnyFlowBlockerHandle& handle);
    [[nodiscard]] Result<void, Diagnostics> cancel_blocker(const FlowFrameId& owner,
                                                           const AnyFlowBlockerHandle& handle);

    [[nodiscard]] Result<void, Diagnostics> advance_scene(const SceneId& scene,
                                                          const SceneStepId& expected_step,
                                                          SceneFramePosition next_position);
    [[nodiscard]] Result<void, Diagnostics> mark_scene_wait(const SceneId& scene,
                                                            const SceneStepId& expected_step,
                                                            SceneStepSubstate substate);
    [[nodiscard]] Result<void, Diagnostics> mark_scene_stage_initialized(const SceneId& scene);
    [[nodiscard]] Result<void, Diagnostics>
    choose_scene_option(const FlowFrameId& owner, const InputFlowBlockerHandle& handle,
                        const SceneChoiceOptionId& option);
    [[nodiscard]] Result<void, Diagnostics>
    advance_dialogue(const DialogueId& dialogue, const DialogueFramePosition& expected_position,
                     DialogueFramePosition next_position);
    [[nodiscard]] Result<void, Diagnostics>
    mark_dialogue_wait(const DialogueId& dialogue, const DialogueFramePosition& expected_position,
                       DialogueFramePosition next_position);
    [[nodiscard]] Result<void, Diagnostics>
    apply_dialogue_cues(const DialogueId& dialogue, const DialogueFramePosition& expected_position,
                        const std::optional<CharacterId>& speaker,
                        const std::vector<compiled::DialogueSemanticCue>& cues);
    [[nodiscard]] Result<void, Diagnostics>
    advance_dialogue_reveal(const DialogueId& dialogue,
                            const DialogueFramePosition& expected_position, std::size_t next_cue,
                            double reveal_progress, std::optional<std::size_t> page = std::nullopt);
    [[nodiscard]] Result<AudioFlowBlockerHandle, Diagnostics> allocate_audio_completion_handle();
    [[nodiscard]] Result<PresentationFlowBlockerHandle, Diagnostics>
    allocate_presentation_completion_handle();
    [[nodiscard]] Result<void, Diagnostics>
    choose_dialogue_option(const FlowFrameId& owner, const InputFlowBlockerHandle& handle,
                           const DialogueEdgeId& edge);
    // Leave a waiting Line without completing it. The caller has already selected the route or
    // destination, so a rejected request reaches neither of these.
    [[nodiscard]] Result<void, Diagnostics>
    interrupt_dialogue_line(const FlowFrameId& owner, const InputFlowBlockerHandle& handle,
                            ActiveDialogueInterrupt interrupt);
    [[nodiscard]] Result<void, Diagnostics>
    navigate_dialogue_line(const FlowFrameId& owner, const InputFlowBlockerHandle& handle,
                           const DialogueSegmentId& destination);
    [[nodiscard]] Result<void, Diagnostics>
    advance_interaction(const InteractionFramePosition& expected_position,
                        InteractionProgramRef next_program, InteractionFramePosition next_position);
    [[nodiscard]] Result<void, Diagnostics>
    mark_interaction_wait(const InteractionFramePosition& expected_position,
                          InteractionFramePosition next_position);
    [[nodiscard]] Result<void, Diagnostics> fault(Diagnostics diagnostics);
    [[nodiscard]] Result<void, Diagnostics> begin_run();
    void end_run() noexcept;

    [[nodiscard]] FlowRunOutcome run_until_blocked(std::size_t instruction_budget);
    [[nodiscard]] Result<void, Diagnostics> discard_fault();

    [[nodiscard]] static bool dialogue_line_waiting(const SessionState& state,
                                                    const FlowFrameId& owner,
                                                    const InputFlowBlockerHandle& handle) noexcept;

private:
    [[nodiscard]] Result<void, Diagnostics>
    abandon_dialogue_line(const FlowFrameId& owner, const InputFlowBlockerHandle& handle,
                          DialogueFramePosition position,
                          std::optional<ActiveDialogueInterrupt> interrupt);
    friend struct FlowExecutorTestAccess;

    using ExecutionContext = FlowExecutionContext;
    class ScopedExecutionContext;

    [[nodiscard]] Result<void, Diagnostics> fail(Diagnostics diagnostics);
    [[nodiscard]] Result<void, Diagnostics> ensure_flow_ready() const;
    [[nodiscard]] Result<void, Diagnostics>
    validate_position(const FlowFrame& frame, const FlowFramePosition& position) const;
    [[nodiscard]] Result<void, Diagnostics>
    replace_with_scene(const SceneId& scene, std::vector<compiled::SceneInputBinding> inputs = {});
    [[nodiscard]] Result<void, Diagnostics> replace_with_dialogue(const DialogueId& dialogue);
    [[nodiscard]] Result<void, Diagnostics> replace_with_room(const RoomId& room);
    [[nodiscard]] const compiled::RoomDefinition*
    room_definition(const RoomId& room) const noexcept;
    [[nodiscard]] const compiled::CharacterDefinition*
    character_definition(const CharacterId& character) const noexcept;
    [[nodiscard]] const compiled::InteractableDefinition*
    interactable_definition(const InteractableInstanceId& interactable) const noexcept;
    [[nodiscard]] const compiled::FeatureDefinition*
    feature_definition(const FeatureRef& feature) const noexcept;
    [[nodiscard]] const ExecutionProvenance*
    execution_provenance(const FlowFrameId& frame) const noexcept;
    void record_execution_provenance(const FlowFrameId& frame, ExecutionRelationship relationship,
                                     std::optional<FlowFrameId> source = std::nullopt,
                                     std::optional<FlowFrameId> parent = std::nullopt) noexcept;
    void set_execution_state(const FlowFrameId& frame, ExecutionState state) noexcept;
    void set_stack_execution_state(const FlowStack& stack, ExecutionState state) noexcept;
    void discard_handed_off_dialogue_for_active_scene() noexcept;
    void clear_blocker_for(const FlowFrameId& owner) noexcept;
    [[nodiscard]] bool flow_frame_alive(const FlowFrameId& frame) const noexcept;
    [[nodiscard]] bool detached_owner_alive(const DetachedFlowExecution& execution) const noexcept;
    void discard_active_detached() noexcept;
    [[nodiscard]] ExecutionContext take_execution_context() noexcept;
    void install_execution_context(ExecutionContext context) noexcept;
    [[nodiscard]] bool& running_flag() noexcept;

    const CompiledProject& m_project;
    SessionState& m_state;
    std::optional<runtime::RuntimeWorld> m_standalone_world;
    runtime::RuntimeWorld* m_world;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_FLOW_EXECUTOR_HPP
