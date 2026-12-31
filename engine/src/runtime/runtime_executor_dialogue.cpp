#include "noveltea/runtime/runtime_executor.hpp"

#include <algorithm>
#include <limits>
#include <type_traits>
#include <utility>

namespace noveltea::runtime {
namespace {

core::Diagnostics execution_error(std::string code, std::string message)
{
    return core::Diagnostics{
        core::Diagnostic{.code = std::move(code), .message = std::move(message)}};
}

core::Diagnostics script_diagnostics(const ScriptInvocationError& error)
{
    return execution_error("execution.dialogue_script_failed", error.message);
}

core::Diagnostics execution_diagnostics(const RuntimeExecutionError& error)
{
    if (const auto* diagnostics = std::get_if<core::Diagnostics>(&error))
        return *diagnostics;
    return script_diagnostics(std::get<ScriptInvocationError>(error));
}

const core::compiled::DialogueBlock* find_block(const core::compiled::DialogueDefinition& dialogue,
                                                const core::DialogueBlockId& block)
{
    const auto found = std::find_if(
        dialogue.program.blocks.begin(), dialogue.program.blocks.end(),
        [&block](const core::compiled::DialogueBlock& candidate) {
            return std::visit([&block](const auto& value) { return value.id == block; }, candidate);
        });
    return found == dialogue.program.blocks.end() ? nullptr : &*found;
}

const core::compiled::DialogueSegment*
find_segment(const core::compiled::DialogueSequenceBlock& block,
             const core::DialogueSegmentId& segment)
{
    const auto found = std::find_if(
        block.segments.begin(), block.segments.end(),
        [&segment](const core::compiled::DialogueSegment& candidate) {
            return std::visit([&segment](const auto& value) { return value.id == segment; },
                              candidate);
        });
    return found == block.segments.end() ? nullptr : &*found;
}

const core::compiled::DialogueEdge* find_edge(const core::compiled::DialogueDefinition& dialogue,
                                              const core::DialogueEdgeId& edge)
{
    const auto found = std::find_if(
        dialogue.program.edges.begin(), dialogue.program.edges.end(),
        [&edge](const core::compiled::DialogueEdge& candidate) {
            return std::visit([&edge](const auto& value) { return value.id == edge; }, candidate);
        });
    return found == dialogue.program.edges.end() ? nullptr : &*found;
}

const core::compiled::DialogueNextEdge*
find_next_edge(const core::compiled::DialogueDefinition& dialogue,
               const core::DialogueBlockId& block)
{
    const auto found =
        std::find_if(dialogue.program.edges.begin(), dialogue.program.edges.end(),
                     [&block](const core::compiled::DialogueEdge& candidate) {
                         const auto* next =
                             std::get_if<core::compiled::DialogueNextEdge>(&candidate);
                         return next != nullptr && next->from_block_id == block;
                     });
    return found == dialogue.program.edges.end()
               ? nullptr
               : std::get_if<core::compiled::DialogueNextEdge>(&*found);
}

const core::GameplayCommand* find_gameplay_command(std::span<const core::GameplayCommand> commands,
                                                   const core::InteractionInstructionId& id)
{
    for (const auto& command : commands) {
        if (command.id == id)
            return &command;
        if (const auto* branch = std::get_if<core::IfGameplayCommand>(&command.value)) {
            if (const auto* found = find_gameplay_command(branch->then_commands, id))
                return found;
            if (const auto* found = find_gameplay_command(branch->else_commands, id))
                return found;
        }
    }
    return nullptr;
}

std::optional<core::InteractionInstructionId>
next_gameplay_command(std::span<const core::GameplayCommand> commands,
                      const core::InteractionInstructionId& id,
                      std::optional<core::InteractionInstructionId> after_commands)
{
    for (std::size_t index = 0; index < commands.size(); ++index) {
        const auto successor =
            index + 1 < commands.size()
                ? std::optional<core::InteractionInstructionId>{commands[index + 1].id}
                : after_commands;
        if (commands[index].id == id)
            return successor;
        if (const auto* branch = std::get_if<core::IfGameplayCommand>(&commands[index].value)) {
            if (find_gameplay_command(branch->then_commands, id))
                return next_gameplay_command(branch->then_commands, id, successor);
            if (find_gameplay_command(branch->else_commands, id))
                return next_gameplay_command(branch->else_commands, id, successor);
        }
    }
    return std::nullopt;
}

const core::GameplayCommand*
current_dialogue_effect(const std::vector<core::GameplayCommand>& effects,
                        const core::DialogueFramePosition& position)
{
    if (position.next_effect >= effects.size())
        return nullptr;
    if (!position.effect_command)
        return &effects[position.next_effect];
    const auto* branch = std::get_if<core::IfGameplayCommand>(&effects[position.next_effect].value);
    if (!branch)
        return nullptr;
    if (const auto* found = find_gameplay_command(branch->then_commands, *position.effect_command))
        return found;
    return find_gameplay_command(branch->else_commands, *position.effect_command);
}

core::DialogueFramePosition
dialogue_position_after_effect(const std::vector<core::GameplayCommand>& effects,
                               core::DialogueFramePosition position)
{
    position.awaiting_completion = false;
    if (!position.effect_command) {
        ++position.next_effect;
        return position;
    }
    if (position.next_effect >= effects.size()) {
        position.effect_command.reset();
        return position;
    }
    const auto* branch = std::get_if<core::IfGameplayCommand>(&effects[position.next_effect].value);
    if (!branch) {
        position.effect_command.reset();
        ++position.next_effect;
        return position;
    }
    const auto id = *position.effect_command;
    std::optional<core::InteractionInstructionId> next;
    if (find_gameplay_command(branch->then_commands, id))
        next = next_gameplay_command(branch->then_commands, id, std::nullopt);
    else if (find_gameplay_command(branch->else_commands, id))
        next = next_gameplay_command(branch->else_commands, id, std::nullopt);
    if (next) {
        position.effect_command = *next;
        return position;
    }
    position.effect_command.reset();
    ++position.next_effect;
    return position;
}

core::DialogueFramePosition
dialogue_position_enter_branch(const std::vector<core::GameplayCommand>& effects,
                               core::DialogueFramePosition position,
                               const std::vector<core::GameplayCommand>& branch)
{
    if (!branch.empty()) {
        position.effect_command = branch.front().id;
        position.awaiting_completion = false;
        return position;
    }
    return dialogue_position_after_effect(effects, std::move(position));
}

core::DialogueFramePosition
sequence_position_after(const core::compiled::DialogueDefinition& dialogue,
                        const core::compiled::DialogueSequenceBlock& block,
                        const std::optional<core::DialogueSegmentId>& completed_segment)
{
    std::size_t next_index = 0;
    if (completed_segment) {
        const auto found = std::find_if(
            block.segments.begin(), block.segments.end(),
            [&completed_segment](const core::compiled::DialogueSegment& candidate) {
                return std::visit([&completed_segment](
                                      const auto& value) { return value.id == *completed_segment; },
                                  candidate);
            });
        next_index =
            found == block.segments.end()
                ? block.segments.size()
                : static_cast<std::size_t>(std::distance(block.segments.begin(), found)) + 1;
    }
    if (next_index < block.segments.size()) {
        const auto segment =
            std::visit([](const auto& value) { return value.id; }, block.segments[next_index]);
        return {block.id, segment, std::nullopt, core::DialogueFramePosition::Stage::PresentSegment,
                0,        false};
    }
    if (const auto* edge = find_next_edge(dialogue, block.id))
        return {block.id, std::nullopt, edge->id, core::DialogueFramePosition::Stage::FollowEdge,
                0,        false};
    return {block.id, std::nullopt, std::nullopt, core::DialogueFramePosition::Stage::Complete,
            0,        false};
}

bool logs_lines(core::compiled::DialogueLogMode mode) noexcept
{
    return mode == core::compiled::DialogueLogMode::Everything ||
           mode == core::compiled::DialogueLogMode::OnlyLines;
}

} // namespace

std::optional<core::FlowRunOutcome>
RuntimeExecutor::run_dialogue_unit(std::string_view runtime_locale)
{
    auto fault = [this](core::Diagnostics diagnostics) -> std::optional<core::FlowRunOutcome> {
        const auto copy = diagnostics;
        (void)m_flow.fault(std::move(diagnostics));
        return core::FlowFaultOutcome{copy};
    };

    if (m_state.flow_stack().empty())
        return fault(execution_error("execution.invalid_stack",
                                     "Dialogue execution requires an active frame"));
    const auto* active = std::get_if<core::DialogueFrame>(&m_state.flow_stack().back());
    if (active == nullptr)
        return fault(execution_error("execution.invalid_dialogue_frame",
                                     "Active flow frame is not a Dialogue"));
    const core::DialogueFrame frame = *active;
    const auto* dialogue = m_project.find_dialogue(frame.dialogue);
    const auto* block = dialogue == nullptr ? nullptr : find_block(*dialogue, frame.position.block);
    if (dialogue == nullptr || block == nullptr)
        return fault(execution_error("execution.invalid_dialogue_position",
                                     "Active Dialogue definition or block is missing"));

    auto commit = [this, &frame, &fault](
                      core::DialogueFramePosition position) -> std::optional<core::FlowRunOutcome> {
        auto advanced =
            m_flow.advance_dialogue(frame.dialogue, frame.position, std::move(position));
        return advanced ? std::nullopt : fault(advanced.error());
    };
    auto mark_wait =
        [this, &frame,
         &fault](core::DialogueFramePosition position) -> std::optional<core::FlowRunOutcome> {
        auto marked =
            m_flow.mark_dialogue_wait(frame.dialogue, frame.position, std::move(position));
        return marked ? std::nullopt : fault(marked.error());
    };
    // The payload stays bound to the frame, so it survives a suspended route effect.
    const auto effect_context = [](const core::DialogueFrame& active_frame) {
        return core::ConditionEvaluationContext{
            .interaction_bindings = {},
            .command_results = active_frame.command_results,
            .interrupt_payload =
                active_frame.active_interrupt
                    ? std::span<const core::InterruptPayloadBinding>{active_frame.active_interrupt
                                                                         ->payload}
                    : std::span<const core::InterruptPayloadBinding>{}};
    };
    auto apply_immediate_effects =
        [this, &frame, &effect_context](const std::vector<core::GameplayCommand>& effects,
                                        core::DialogueFramePosition position,
                                        std::vector<core::CommandResultBinding>& command_results)
        -> core::Result<core::DialogueFramePosition, core::Diagnostics> {
        std::vector<const core::GameplayCommand*> batch;
        auto cursor = position;
        while (const auto* command = current_dialogue_effect(effects, cursor)) {
            if (!gameplay_command_is_immediate(*command))
                break;
            batch.push_back(command);
            cursor = dialogue_position_after_effect(effects, std::move(cursor));
        }
        if (batch.empty())
            return core::Result<core::DialogueFramePosition, core::Diagnostics>::success(
                std::move(position));

        auto staged_state = m_state;
        core::FlowExecutor staged_flow(m_project, staged_state);
        core::SharedPrimitiveEvaluator staged_primitives(m_project, staged_state, staged_flow);
        staged_primitives.stage_profile_from(m_primitives);
        RuntimeWorld staged_world(m_project, staged_state);
        staged_world.bind_drop_move_source(m_world.drop_move_source());
        auto staged_results = command_results;
        for (const auto* command : batch) {
            auto applied = apply_immediate_gameplay_command(
                *command, staged_state, staged_world, staged_flow, staged_primitives, {},
                staged_results, effect_context(frame).interrupt_payload);
            if (!applied)
                return core::Result<core::DialogueFramePosition, core::Diagnostics>::failure(
                    applied.error());
        }
        for (const auto* command : batch) {
            auto applied = apply_immediate_gameplay_command(
                *command, m_state, m_world, m_flow, m_primitives, {}, command_results,
                effect_context(frame).interrupt_payload);
            if (!applied)
                return core::Result<core::DialogueFramePosition, core::Diagnostics>::failure(
                    applied.error());
        }
        return core::Result<core::DialogueFramePosition, core::Diagnostics>::success(
            std::move(cursor));
    };
    auto execute_boundary =
        [this, &frame, &fault, &mark_wait, &effect_context,
         runtime_locale](const core::GameplayCommand& command,
                         core::DialogueFramePosition next) -> std::optional<core::FlowRunOutcome> {
        return std::visit(
            [&](const auto& value) -> std::optional<core::FlowRunOutcome> {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, core::NotifyCommand>) {
                    auto message = resolve(value.message.source, runtime_locale);
                    if (!message)
                        return fault(execution_diagnostics(message.error()));
                    auto requested = m_gateway.request_notification(*message.value_if());
                    if (!requested)
                        return fault(requested.error());
                    auto advanced = m_flow.advance_dialogue(frame.dialogue, frame.position, next);
                    return advanced ? std::nullopt : fault(advanced.error());
                } else if constexpr (std::is_same_v<T, core::PresentInventoryCommand>) {
                    const auto context = effect_context(frame);
                    auto inventory = m_primitives.resolve_inventory(value.inventory, context);
                    if (!inventory)
                        return fault(inventory.error());
                    auto presented = present_inventory(
                        *inventory.value_if(), value.layout,
                        value.use_trigger_anchor ? m_trigger_context : std::nullopt,
                        value.parent_to_triggering_layout ? m_trigger_presentation_parent
                                                          : std::nullopt,
                        value.coexist, value.use_trigger_anchor);
                    if (!presented)
                        return fault(presented.error());
                    auto advanced = m_flow.advance_dialogue(frame.dialogue, frame.position, next);
                    return advanced ? std::nullopt : fault(advanced.error());
                } else if constexpr (std::is_same_v<T, core::NavigateExitCommand>) {
                    auto called = call_navigation_command(value, core::FlowFramePosition{next});
                    return called ? std::nullopt : fault(called.error());
                } else if constexpr (std::is_same_v<T, core::ChangeRoomCommand>) {
                    const auto context = effect_context(frame);
                    auto called =
                        call_change_room_command(value, context, core::FlowFramePosition{next});
                    return called ? std::nullopt : fault(called.error());
                } else if constexpr (std::is_same_v<T, core::CallSceneCommand>) {
                    auto called = m_flow.call_child(value.scene, core::FlowFramePosition{next});
                    return called ? std::nullopt : fault(called.error());
                } else if constexpr (std::is_same_v<T, core::CallDialogueCommand>) {
                    auto called = m_flow.call_child(value.dialogue, std::nullopt,
                                                    core::FlowFramePosition{next});
                    return called ? std::nullopt : fault(called.error());
                } else if constexpr (std::is_same_v<T, core::RunLuaCommand>) {
                    auto invoked = invoke_script(value.source, "gameplay-command");
                    if (!invoked)
                        return fault(script_diagnostics(invoked.error()));
                    const auto* outcome = invoked.value_if();
                    const auto* suspended = outcome == nullptr
                                                ? nullptr
                                                : std::get_if<ScriptInvocationSuspended>(outcome);
                    if (suspended == nullptr) {
                        auto advanced =
                            m_flow.advance_dialogue(frame.dialogue, frame.position, next);
                        return advanced ? std::nullopt : fault(advanced.error());
                    }
                    auto waiting = frame.position;
                    waiting.awaiting_completion = true;
                    if (auto failed = mark_wait(std::move(waiting)))
                        return failed;
                    return core::FlowBlockedOutcome{*m_state.blocker()};
                } else
                    return fault(execution_error(
                        "execution.invalid_dialogue_gameplay_command",
                        "Immediate Gameplay Command reached an observable command boundary"));
            },
            command.value);
    };

    const auto step_effects = [&](const std::vector<core::GameplayCommand>& effects)
        -> std::optional<core::FlowRunOutcome> {
        auto* live = std::get_if<core::DialogueFrame>(&m_state.m_flow_stack.back());
        if (live == nullptr)
            return fault(execution_error("execution.invalid_dialogue_frame",
                                         "Dialogue frame disappeared during effect execution"));
        const auto* command = current_dialogue_effect(effects, frame.position);
        if (command == nullptr)
            return fault(execution_error("execution.invalid_dialogue_gameplay_command",
                                         "Dialogue effect command cursor is invalid"));
        if (gameplay_command_is_immediate(*command)) {
            auto applied = apply_immediate_effects(effects, frame.position, live->command_results);
            if (!applied)
                return fault(applied.error());
            return commit(std::move(*applied.value_if()));
        }
        if (const auto* branch = std::get_if<core::IfGameplayCommand>(&command->value)) {
            auto condition = m_primitives.evaluate(branch->condition, effect_context(*live));
            if (!condition)
                return fault(condition.error());
            const auto& selected =
                *condition.value_if() ? branch->then_commands : branch->else_commands;
            return commit(dialogue_position_enter_branch(effects, frame.position, selected));
        }
        return execute_boundary(*command, dialogue_position_after_effect(effects, frame.position));
    };
    const auto finish_handoff =
        [&](core::DialogueFramePosition next,
            std::optional<core::RuntimeValue> payload) -> std::optional<core::FlowRunOutcome> {
        auto handed_off = m_flow.handoff_dialogue(std::move(next), std::move(payload));
        if (!handed_off)
            return fault(handed_off.error());
        if (!*handed_off.value_if()) {
            m_flow_diagnostics.push_back(core::Diagnostic{
                .code = "execution.dialogue_handoff_without_awaiting_scene",
                .message = "Dialogue Handoff has no direct awaiting Scene; Dialogue continues.",
                .severity = core::ErrorSeverity::Warning});
            return std::nullopt;
        }
        m_gateway.request_autosave_safe_point();
        return core::FlowPresentationBoundaryOutcome{};
    };
    // A transfer and its continuation discard commit together.
    const auto transfer = [&](const core::DialogueBlockId& target,
                              core::compiled::InterruptContinuationPolicy policy)
        -> std::optional<core::FlowRunOutcome> {
        if (auto failed = commit({target, std::nullopt, std::nullopt,
                                  core::DialogueFramePosition::Stage::EnterBlock, 0, false}))
            return failed;
        auto& continuations =
            std::get<core::DialogueFrame>(m_state.m_flow_stack.back()).interrupt_continuations;
        if (policy == core::compiled::InterruptContinuationPolicy::DiscardAll)
            continuations.clear();
        else if (policy == core::compiled::InterruptContinuationPolicy::DiscardCurrent &&
                 !continuations.empty())
            continuations.pop_back();
        return std::nullopt;
    };

    switch (frame.position.stage) {
    case core::DialogueFramePosition::Stage::EnterBlock: {
        if (const auto* sequence = std::get_if<core::compiled::DialogueSequenceBlock>(block))
            return commit(sequence_position_after(*dialogue, *sequence, std::nullopt));
        if (std::holds_alternative<core::compiled::DialogueChoiceBlock>(*block))
            return commit({frame.position.block, std::nullopt, std::nullopt,
                           core::DialogueFramePosition::Stage::PresentChoices, 0, false});
        const auto* redirect = std::get_if<core::compiled::DialogueRedirectBlock>(block);
        if (redirect == nullptr || find_block(*dialogue, redirect->target_block_id) == nullptr)
            return fault(execution_error("execution.invalid_dialogue_redirect",
                                         "Dialogue redirect target is missing"));
        return transfer(redirect->target_block_id, redirect->interrupt_continuations);
    }
    case core::DialogueFramePosition::Stage::PresentSegment: {
        const auto* sequence = std::get_if<core::compiled::DialogueSequenceBlock>(block);
        const auto* segment = sequence != nullptr && frame.position.segment
                                  ? find_segment(*sequence, *frame.position.segment)
                                  : nullptr;
        if (sequence == nullptr || segment == nullptr)
            return fault(execution_error("execution.invalid_dialogue_segment",
                                         "Active Dialogue segment is missing"));

        const auto next = sequence_position_after(*dialogue, *sequence, frame.position.segment);
        if (const auto* line = std::get_if<core::compiled::DialogueLineSegment>(segment)) {
            const core::DialogueLineHistoryKey history{frame.dialogue, line->id};
            if (line->show_once && m_state.dialogue_line_visits(history) != 0)
                return commit(next);
            if (line->condition) {
                auto condition = evaluate(*line->condition);
                if (!condition)
                    return fault(execution_diagnostics(condition.error()));
                const auto* value = condition.value_if();
                if (value == nullptr)
                    return fault(execution_error("execution.invalid_condition_result",
                                                 "Dialogue line condition produced no value"));
                if (!*value)
                    return commit(next);
            }

            auto resolved =
                resolve_causal_text(line->text.source, runtime_locale, line->text.markup);
            if (!resolved)
                return fault(execution_diagnostics(resolved.error()));
            auto* text = resolved.value_if();
            if (text == nullptr)
                return fault(execution_error("execution.invalid_text_result",
                                             "Dialogue line text produced no value"));
            const auto speaker = line->speaker
                                     ? line->speaker
                                     : (sequence->default_speaker ? sequence->default_speaker
                                                                  : dialogue->default_speaker);
            if (m_state.dialogue_line_visits(history) == std::numeric_limits<std::uint64_t>::max())
                return fault(execution_error("runtime.history_overflow",
                                             "Dialogue line history cannot be incremented"));
            if (frame.window.next_sequence == std::numeric_limits<std::uint64_t>::max())
                return fault(execution_error("runtime.dialogue_window_overflow",
                                             "Dialogue Window sequence cannot be incremented"));

            auto waiting = begin(core::WaitSpec{core::InputWait{}});
            if (!waiting)
                return fault(waiting.error());
            const auto* wait = waiting.value_if();
            const auto* blocked = wait == nullptr ? nullptr : std::get_if<core::WaitBlocked>(wait);
            if (blocked == nullptr)
                return fault(execution_error("execution.invalid_dialogue_wait",
                                             "Dialogue line did not create an input blocker"));

            auto presented = m_state.present_text(
                m_project, core::PresentedTextState{speaker, text->text, line->text.markup,
                                                    text->localized_message});
            if (!presented) {
                (void)m_flow.cancel_blocker(core::flow_blocker_owner(blocked->blocker),
                                            core::flow_blocker_handle(blocked->blocker));
                return fault(presented.error());
            }
            auto recorded = m_state.record_dialogue_line(m_project, history);
            if (!recorded) {
                (void)m_flow.cancel_blocker(core::flow_blocker_owner(blocked->blocker),
                                            core::flow_blocker_handle(blocked->blocker));
                return fault(recorded.error());
            }
            if (line->logged && logs_lines(dialogue->settings.log_mode)) {
                auto logged = m_state.append_text_log(
                    m_project,
                    core::TextLogEntry{core::TextLogEntryKind::Line,
                                       core::DialogueLineTextLogOrigin{frame.dialogue, line->id},
                                       speaker, text->text, line->text.markup,
                                       text->localized_message});
                if (!logged) {
                    (void)m_flow.cancel_blocker(core::flow_blocker_owner(blocked->blocker),
                                                core::flow_blocker_handle(blocked->blocker));
                    return fault(logged.error());
                }
            }

            const core::DialogueFramePosition effects{
                frame.position.block,
                line->id,
                std::nullopt,
                core::DialogueFramePosition::Stage::ApplySegmentEffects,
                0,
                false};
            if (auto* live = std::get_if<core::DialogueFrame>(&m_state.m_flow_stack.back())) {
                live->command_results.clear();
                auto presentation = core::resolve_dialogue_window_presentation(
                    dialogue->window, sequence->window, line->window);
                live->window.retain(
                    core::DialogueWindowEntry{.sequence = 0,
                                              .kind = core::DialogueWindowEntryKind::Line,
                                              .record_id = live->dialogue,
                                              .item_id = line->id.text(),
                                              .seen_tracking = line->seen_tracking,
                                              .seen_key = line->seen_key,
                                              .speaker = speaker,
                                              .markup = line->text.markup,
                                              .raw_text = text->text,
                                              .localized_message = text->localized_message,
                                              .presentation_mode = *presentation.presentation_mode,
                                              .meta = std::move(presentation.meta)},
                    *presentation.window_policy, dialogue->max_window_entries, line->clear_window);
            }
            if (auto failed = mark_wait(effects))
                return failed;
            if (line->block_rollback)
                m_gateway.request_rollback_barrier();
            return core::FlowBlockedOutcome{blocked->blocker};
        }

        if (const auto* call = std::get_if<core::compiled::DialogueCallSceneSegment>(segment)) {
            if (call->condition) {
                auto condition = evaluate(*call->condition);
                if (!condition)
                    return fault(execution_diagnostics(condition.error()));
                const auto* value = condition.value_if();
                if (value == nullptr)
                    return fault(
                        execution_error("execution.invalid_condition_result",
                                        "Dialogue child Scene condition produced no value"));
                if (!*value)
                    return commit(next);
            }
            auto called = m_flow.call_child(
                call->scene, call->inputs, next,
                call->ui_policy == core::compiled::DialogueChildSceneUiPolicy::Preserve);
            return called ? std::nullopt : fault(called.error());
        }

        if (const auto* handoff = std::get_if<core::compiled::DialogueHandoffSegment>(segment)) {
            if (handoff->condition) {
                auto condition = evaluate(*handoff->condition);
                if (!condition)
                    return fault(execution_diagnostics(condition.error()));
                const auto* value = condition.value_if();
                if (value == nullptr)
                    return fault(execution_error("execution.invalid_condition_result",
                                                 "Dialogue Handoff condition produced no value"));
                if (!*value)
                    return commit(next);
            }
            return finish_handoff(next, handoff->payload);
        }

        if (const auto* returning =
                std::get_if<core::compiled::DialogueReturnFromInterruptSegment>(segment)) {
            if (returning->condition) {
                auto condition = evaluate(*returning->condition);
                if (!condition)
                    return fault(execution_diagnostics(condition.error()));
                if (!*condition.value_if())
                    return commit(next);
            }
            if (frame.interrupt_continuations.empty())
                return fault(
                    execution_error("execution.interrupt_return_unavailable",
                                    "Return From Interrupt requires an Interrupt Continuation"));
            const auto& continuation = frame.interrupt_continuations.back();
            const auto* origin_block = find_block(*dialogue, continuation.block);
            const auto* origin =
                origin_block == nullptr
                    ? nullptr
                    : std::get_if<core::compiled::DialogueSequenceBlock>(origin_block);
            if (origin == nullptr || find_segment(*origin, continuation.segment) == nullptr)
                return fault(execution_error("execution.invalid_interrupt_continuation",
                                             "Interrupt Continuation position is missing"));
            // PresentSegment checks eligibility and moves on, so the destination can be skipped.
            auto position = returning->position == core::compiled::InterruptReturnPosition::NextLine
                                ? sequence_position_after(*dialogue, *origin, continuation.segment)
                                : core::DialogueFramePosition{
                                      origin->id, continuation.segment, std::nullopt,
                                      core::DialogueFramePosition::Stage::PresentSegment};
            if (auto failed = commit(std::move(position)))
                return failed;
            std::get<core::DialogueFrame>(m_state.m_flow_stack.back())
                .interrupt_continuations.pop_back();
            return std::nullopt;
        }

        if (const auto* clear = std::get_if<core::compiled::DialogueClearWindowSegment>(segment)) {
            if (clear->condition) {
                auto condition = evaluate(*clear->condition);
                if (!condition)
                    return fault(execution_diagnostics(condition.error()));
                if (!*condition.value_if())
                    return commit(next);
            }
            if (auto* live = std::get_if<core::DialogueFrame>(&m_state.m_flow_stack.back()))
                live->window.clear();
            return commit(next);
        }
        const auto* script = std::get_if<core::compiled::DialogueRunLuaSegment>(segment);
        if (script == nullptr)
            return fault(execution_error("execution.invalid_dialogue_segment",
                                         "Dialogue segment variant is invalid"));
        if (frame.position.awaiting_completion)
            return commit(next);
        if (script->condition) {
            auto condition = evaluate(*script->condition);
            if (!condition)
                return fault(execution_diagnostics(condition.error()));
            const auto* value = condition.value_if();
            if (value == nullptr)
                return fault(execution_error("execution.invalid_condition_result",
                                             "Dialogue script condition produced no value"));
            if (!*value)
                return commit(next);
        }
        auto invoked = invoke_script(script->source, "dialogue-run-lua");
        if (!invoked)
            return fault(script_diagnostics(invoked.error()));
        const auto* outcome = invoked.value_if();
        const auto* suspended =
            outcome == nullptr ? nullptr : std::get_if<ScriptInvocationSuspended>(outcome);
        if (suspended == nullptr)
            return commit(next);
        if (!script->may_yield) {
            (void)cancel_script(suspended->owner, suspended->invocation);
            return fault(execution_error("execution.dialogue_yield_forbidden",
                                         "Dialogue RunLua segment may not yield"));
        }
        auto waiting_position = frame.position;
        waiting_position.awaiting_completion = true;
        if (auto failed = mark_wait(waiting_position))
            return failed;
        return core::FlowBlockedOutcome{*m_state.blocker()};
    }
    case core::DialogueFramePosition::Stage::ApplySegmentEffects: {
        const auto* sequence = std::get_if<core::compiled::DialogueSequenceBlock>(block);
        const auto* segment = sequence != nullptr && frame.position.segment
                                  ? find_segment(*sequence, *frame.position.segment)
                                  : nullptr;
        const auto* line = segment == nullptr
                               ? nullptr
                               : std::get_if<core::compiled::DialogueLineSegment>(segment);
        if (sequence == nullptr || line == nullptr)
            return fault(execution_error("execution.invalid_dialogue_segment",
                                         "Dialogue line effect position is invalid"));
        if (frame.position.awaiting_completion) {
            return commit(dialogue_position_after_effect(line->effects, frame.position));
        }
        if (frame.position.next_effect >= line->effects.size()) {
            if (auto* live = std::get_if<core::DialogueFrame>(&m_state.m_flow_stack.back()))
                live->command_results.clear();
            if (line->autosave_safe_point)
                m_gateway.request_autosave_safe_point();
            return commit(sequence_position_after(*dialogue, *sequence, line->id));
        }
        return step_effects(line->effects);
    }
    case core::DialogueFramePosition::Stage::PresentChoices: {
        if (frame.position.awaiting_completion)
            return fault(execution_error("execution.dialogue_choice_without_blocker",
                                         "Dialogue choice selection lost its input blocker"));
        core::DialogueChoiceState choices{frame.dialogue, frame.position.block, {}};
        for (const auto& candidate : dialogue->program.edges) {
            const auto* edge = std::get_if<core::compiled::DialogueChoiceEdge>(&candidate);
            if (edge == nullptr || edge->from_block_id != frame.position.block)
                continue;
            bool enabled = true;
            if (edge->condition) {
                auto condition = evaluate(*edge->condition);
                if (!condition)
                    return fault(execution_diagnostics(condition.error()));
                const auto* value = condition.value_if();
                if (value == nullptr)
                    return fault(execution_error("execution.invalid_condition_result",
                                                 "Dialogue choice condition produced no value"));
                enabled = *value;
            }
            if (!enabled && !dialogue->settings.show_disabled_choices)
                continue;
            auto resolved =
                resolve_causal_text(edge->label.source, runtime_locale, edge->label.markup);
            if (!resolved)
                return fault(execution_diagnostics(resolved.error()));
            auto* label = resolved.value_if();
            if (label == nullptr)
                return fault(execution_error("execution.invalid_text_result",
                                             "Dialogue choice label produced no value"));
            choices.options.push_back({edge->id, std::move(label->text), enabled,
                                       edge->label.markup, std::move(label->localized_message)});
        }

        auto waiting = begin(core::WaitSpec{core::InputWait{}});
        if (!waiting)
            return fault(waiting.error());
        const auto* wait = waiting.value_if();
        const auto* blocked = wait == nullptr ? nullptr : std::get_if<core::WaitBlocked>(wait);
        if (blocked == nullptr)
            return fault(execution_error("execution.invalid_dialogue_wait",
                                         "Dialogue choice did not create an input blocker"));
        auto presented = m_state.present_choice(m_project, std::move(choices));
        if (!presented) {
            (void)m_flow.cancel_blocker(core::flow_blocker_owner(blocked->blocker),
                                        core::flow_blocker_handle(blocked->blocker));
            return fault(presented.error());
        }
        auto waiting_position = frame.position;
        waiting_position.awaiting_completion = true;
        if (auto failed = mark_wait(waiting_position))
            return failed;
        return core::FlowBlockedOutcome{blocked->blocker};
    }
    case core::DialogueFramePosition::Stage::ApplyChoiceEffects: {
        const auto* edge =
            frame.position.edge ? find_edge(*dialogue, *frame.position.edge) : nullptr;
        const auto* choice =
            edge == nullptr ? nullptr : std::get_if<core::compiled::DialogueChoiceEdge>(edge);
        if (choice == nullptr || choice->from_block_id != frame.position.block)
            return fault(execution_error("execution.invalid_dialogue_edge",
                                         "Dialogue choice effect position is invalid"));
        if (frame.position.awaiting_completion) {
            return commit(dialogue_position_after_effect(choice->effects, frame.position));
        }
        if (frame.position.next_effect >= choice->effects.size()) {
            if (auto* live = std::get_if<core::DialogueFrame>(&m_state.m_flow_stack.back()))
                live->command_results.clear();
            if (choice->autosave_safe_point)
                m_gateway.request_autosave_safe_point();
            return commit({frame.position.block, std::nullopt, choice->id,
                           core::DialogueFramePosition::Stage::FollowEdge, 0, false});
        }
        return step_effects(choice->effects);
    }
    case core::DialogueFramePosition::Stage::ApplyInterruptEffects: {
        const auto* route = frame.active_interrupt && frame.position.segment
                                ? core::compiled::find_interrupt_route(
                                      *dialogue, frame.position.block, *frame.position.segment,
                                      *frame.active_interrupt)
                                : nullptr;
        if (route == nullptr)
            return fault(execution_error("execution.invalid_interrupt_route",
                                         "Active Line Interrupt route is missing"));
        if (frame.position.awaiting_completion)
            return commit(dialogue_position_after_effect(route->effects, frame.position));
        if (frame.position.next_effect < route->effects.size())
            return step_effects(route->effects);

        const auto* handoff =
            std::get_if<core::compiled::DialogueInterruptHandoffTarget>(&route->target);
        std::optional<core::RuntimeValue> payload;
        if (handoff && handoff->payload) {
            auto resolved = m_primitives.resolve_value(*handoff->payload, effect_context(frame));
            if (!resolved)
                return fault(resolved.error());
            payload = *resolved.value_if();
        }
        auto& live = std::get<core::DialogueFrame>(m_state.m_flow_stack.back());
        if (route->returnable) {
            if (live.interrupt_continuations.size() >= core::max_interrupt_continuations)
                return fault(execution_error("execution.interrupt_continuation_overflow",
                                             "Interrupt Continuation stack is full"));
            live.interrupt_continuations.push_back({frame.position.block, *frame.position.segment});
        }
        live.active_interrupt.reset();
        live.command_results.clear();
        const auto& target =
            handoff ? handoff->resume_block
                    : std::get<core::compiled::DialogueInterruptBlockTarget>(route->target).block;
        core::DialogueFramePosition next{target};
        return handoff ? finish_handoff(std::move(next), std::move(payload))
                       : commit(std::move(next));
    }
    case core::DialogueFramePosition::Stage::FollowEdge: {
        const auto* edge =
            frame.position.edge ? find_edge(*dialogue, *frame.position.edge) : nullptr;
        if (edge == nullptr)
            return fault(execution_error("execution.invalid_dialogue_edge",
                                         "Active Dialogue edge is missing"));
        const auto from = std::visit([](const auto& value) { return value.from_block_id; }, *edge);
        const auto target = std::visit([](const auto& value) { return value.to_block_id; }, *edge);
        if (from != frame.position.block || find_block(*dialogue, target) == nullptr)
            return fault(execution_error("execution.invalid_dialogue_edge",
                                         "Dialogue edge target is missing or mismatched"));
        return transfer(
            target,
            std::visit([](const auto& value) { return value.interrupt_continuations; }, *edge));
    }
    case core::DialogueFramePosition::Stage::Complete: {
        auto completed = m_flow.apply_target(dialogue->completion);
        return completed ? std::nullopt : fault(completed.error());
    }
    }
    return fault(
        execution_error("execution.invalid_dialogue_position", "Dialogue frame stage is invalid"));
}

core::Result<void, core::Diagnostics>
RuntimeExecutor::choose_dialogue_option(const core::FlowFrameId& owner,
                                        const core::InputFlowBlockerHandle& handle,
                                        const core::DialogueEdgeId& edge)
{
    return m_flow.choose_dialogue_option(owner, handle, edge);
}

core::Result<std::optional<DialogueInterruptAdmission>, core::Diagnostics>
RuntimeExecutor::select_dialogue_interrupt(const core::DialogueInterruptId& interrupt,
                                           std::span<const core::InterruptPayloadInput> submitted)
{
    using Result = core::Result<std::optional<DialogueInterruptAdmission>, core::Diagnostics>;
    const auto* frame = m_state.flow_stack().empty()
                            ? nullptr
                            : std::get_if<core::DialogueFrame>(&m_state.flow_stack().back());
    const auto* dialogue = frame ? m_project.find_dialogue(frame->dialogue) : nullptr;
    const auto* definition =
        dialogue ? core::compiled::find_dialogue_interrupt(*dialogue, interrupt) : nullptr;
    const auto* block = dialogue ? find_block(*dialogue, frame->position.block) : nullptr;
    const auto* sequence =
        block ? std::get_if<core::compiled::DialogueSequenceBlock>(block) : nullptr;
    const auto* segment = sequence && frame->position.segment
                              ? find_segment(*sequence, *frame->position.segment)
                              : nullptr;
    const auto* line =
        segment ? std::get_if<core::compiled::DialogueLineSegment>(segment) : nullptr;
    if (definition == nullptr || line == nullptr)
        return Result::failure(execution_error("runtime.unknown_line_interrupt",
                                               "Line Interrupt is not declared by the Dialogue"));

    const auto malformed = [](std::string message) {
        return Result::failure(
            execution_error("runtime.invalid_interrupt_payload", std::move(message)));
    };
    if (submitted.size() != definition->payload.size())
        return malformed("Line Interrupt payload does not match its declared fields");
    std::vector<core::InterruptPayloadBinding> payload;
    payload.reserve(definition->payload.size());
    for (const auto& field : definition->payload) {
        const auto found =
            std::ranges::find(submitted, field.id, &core::InterruptPayloadInput::field);
        if (found == submitted.end())
            return malformed("Line Interrupt payload field '" + field.id.text() + "' is missing");
        core::InterruptPayloadValue value = found->value;
        if (field.type == core::DialogueInterruptValueType::InteractableInstance) {
            const auto* text = std::get_if<std::string>(&found->value);
            auto instance = core::InteractableInstanceId::create(text ? *text : std::string{});
            if (!instance ||
                !interaction_subject_exists(
                    core::compiled::InteractableInteractionSubject{*instance.value_if()}))
                return malformed("Line Interrupt payload field '" + field.id.text() +
                                 "' does not name a live Interactable Instance");
            value = *instance.value_if();
        }
        if (!core::interrupt_payload_matches(field.type, value))
            return malformed("Line Interrupt payload field '" + field.id.text() +
                             "' has the wrong type");
        payload.push_back({field.id, std::move(value)});
    }

    const core::ConditionEvaluationContext context{
        .interaction_bindings = {}, .command_results = {}, .interrupt_payload = payload};
    for (const auto* route :
         core::compiled::effective_interrupt_routes(*definition, *sequence, *line)) {
        if (route->condition) {
            auto condition = evaluate(*route->condition, context);
            if (!condition)
                return Result::failure(execution_diagnostics(condition.error()));
            if (!*condition.value_if())
                continue;
        }
        if (route->returnable &&
            frame->interrupt_continuations.size() >= core::max_interrupt_continuations)
            return Result::failure(
                execution_error("runtime.interrupt_continuation_overflow",
                                "Line Interrupt would exceed the Interrupt Continuation limit"));
        return Result::success(DialogueInterruptAdmission{
            {interrupt, route->id, std::move(payload)}, route->dismiss_source});
    }
    return Result::success(std::nullopt);
}

core::Result<std::optional<core::DialogueSegmentId>, core::Diagnostics>
RuntimeExecutor::select_statement(core::StatementNavigationDirection direction)
{
    using Result = core::Result<std::optional<core::DialogueSegmentId>, core::Diagnostics>;
    const auto* frame = m_state.flow_stack().empty()
                            ? nullptr
                            : std::get_if<core::DialogueFrame>(&m_state.flow_stack().back());
    const auto* dialogue = frame ? m_project.find_dialogue(frame->dialogue) : nullptr;
    const auto* block = dialogue ? find_block(*dialogue, frame->position.block) : nullptr;
    const auto* sequence =
        block ? std::get_if<core::compiled::DialogueSequenceBlock>(block) : nullptr;
    if (sequence == nullptr || !sequence->statement_navigation || !frame->position.segment)
        return Result::success(std::nullopt);
    const auto count = sequence->segments.size();
    std::size_t current = 0;
    while (current < count && std::visit([](const auto& value) { return value.id; },
                                         sequence->segments[current]) != *frame->position.segment)
        ++current;
    const auto step =
        direction == core::StatementNavigationDirection::Next ? std::size_t{1} : count - 1;
    for (std::size_t index = current, visited = 1; current < count && visited < count; ++visited) {
        const bool wraps =
            direction == core::StatementNavigationDirection::Next ? index + 1 == count : index == 0;
        if (wraps && !sequence->statement_navigation->wrap)
            break;
        index = (index + step) % count;
        const auto* line =
            std::get_if<core::compiled::DialogueLineSegment>(&sequence->segments[index]);
        if (line == nullptr ||
            (line->show_once && m_state.dialogue_line_visits({frame->dialogue, line->id}) != 0))
            continue;
        if (line->condition) {
            auto condition = evaluate(*line->condition);
            if (!condition)
                return Result::failure(execution_diagnostics(condition.error()));
            if (!*condition.value_if())
                continue;
        }
        return Result::success(line->id);
    }
    return Result::success(std::nullopt);
}

core::Result<core::DialogueView, core::Diagnostics>
RuntimeExecutor::dialogue_view(std::string_view runtime_locale) const
{
    if (m_state.flow_stack().empty())
        return core::Result<core::DialogueView, core::Diagnostics>::failure(
            execution_error("execution.dialogue_view_unavailable",
                            "Dialogue view requires an active Dialogue frame"));
    const auto* frame = std::get_if<core::DialogueFrame>(&m_state.flow_stack().back());
    if (frame == nullptr)
        return core::Result<core::DialogueView, core::Diagnostics>::failure(execution_error(
            "execution.dialogue_view_unavailable", "Active flow frame is not a Dialogue"));
    return dialogue_view(*frame, runtime_locale);
}

core::Result<core::DialogueView, core::Diagnostics>
RuntimeExecutor::dialogue_view(const core::DialogueFrame& frame,
                               std::string_view runtime_locale) const
{
    core::DialogueView view{.frame = frame.frame_id,
                            .dialogue = frame.dialogue,
                            .segment = frame.position.segment,
                            .reveal_progress = frame.position.reveal_progress,
                            .line = std::nullopt,
                            .choice = std::nullopt,
                            .stage_slots = {},
                            .media_slots = {},
                            .reveal_page = frame.position.reveal_page};
    const auto* definition = m_project.find_dialogue(frame.dialogue);
    if (definition == nullptr)
        return core::Result<core::DialogueView, core::Diagnostics>::failure(execution_error(
            "execution.dialogue_view_unavailable", "Active Dialogue definition is missing"));
    view.manual_advance =
        core::compiled::dialogue_manual_advance(*definition, frame.position.block);
    const bool foreground = !m_state.flow_stack().empty() &&
                            core::flow_frame_id(m_state.flow_stack().back()) == frame.frame_id;
    const auto* blocker =
        m_state.blocker() ? std::get_if<core::InputFlowBlocker>(&*m_state.blocker()) : nullptr;
    const bool revealing =
        foreground && blocker && blocker->owner == frame.frame_id &&
        frame.position.stage == core::DialogueFramePosition::Stage::ApplySegmentEffects &&
        !frame.position.awaiting_completion && frame.position.segment;
    if (revealing)
        view.line_wait = blocker->handle;
    const auto locale = runtime_locale.empty()
                            ? std::string_view(m_project.localization().default_locale)
                            : runtime_locale;
    const core::MessageRealizer realizer(m_project.localization());
    const auto project_entry = [&](const core::DialogueWindowEntry& entry,
                                   bool current) -> std::optional<core::DialogueView::WindowEntry> {
        auto text = entry.raw_text;
        if (entry.localized_message) {
            const auto realized =
                realizer.realize({entry.localized_message->message_id, locale,
                                  entry.localized_message->arguments, entry.markup});
            if (!realized)
                return std::nullopt;
            text = realized->text;
        }
        return core::DialogueView::WindowEntry{entry, std::move(text), current};
    };
    view.presentation_mode = definition->window.presentation_mode.value_or("adv");
    view.window_entries.reserve(frame.window.entries.size());
    for (const auto& entry : frame.window.entries) {
        const bool current = revealing && entry.kind == core::DialogueWindowEntryKind::Line &&
                             entry.sequence == frame.window.entries.back().sequence &&
                             entry.item_id == frame.position.segment->text();
        auto projected = project_entry(entry, current);
        if (!projected)
            return core::Result<core::DialogueView, core::Diagnostics>::failure(
                execution_error("execution.dialogue_window_localization",
                                "Dialogue Window message cannot be realized"));
        view.presentation_mode = entry.presentation_mode;
        if (current)
            view.line = core::PresentedTextState{entry.speaker, projected->text, entry.markup,
                                                 entry.localized_message};
        view.window_entries.push_back(std::move(*projected));
    }
    if (frame.window.previous_line) {
        view.previous_line = project_entry(*frame.window.previous_line, false);
        if (!view.previous_line)
            return core::Result<core::DialogueView, core::Diagnostics>::failure(
                execution_error("execution.dialogue_window_localization",
                                "Previous Dialogue Window message cannot be realized"));
    }
    view.stage_slots.reserve(frame.stage_slots.size());
    for (const auto& state : frame.stage_slots) {
        const auto slot =
            std::find_if(definition->stage_slots.begin(), definition->stage_slots.end(),
                         [&state](const auto& candidate) { return candidate.id == state.slot; });
        if (slot == definition->stage_slots.end())
            continue;
        const bool speaking = state.value && slot->speaker_sync && view.line &&
                              view.line->speaker && state.value->character == *view.line->speaker;
        view.stage_slots.push_back({state.slot, state.value, slot->speaker_sync, speaking});
    }
    view.media_slots.reserve(frame.media_slots.size());
    for (const auto& state : frame.media_slots)
        view.media_slots.push_back({state.slot, state.content, state.visible});
    if (foreground && m_state.active_choice()) {
        const auto* choice = std::get_if<core::DialogueChoiceState>(&*m_state.active_choice());
        if (choice != nullptr && choice->dialogue == frame.dialogue) {
            view.choice = *choice;
            view.choice_seen_identities.reserve(choice->options.size());
            for (const auto& option : choice->options) {
                std::optional<core::SeenContentId> identity;
                for (const auto& edge : definition->program.edges) {
                    const auto* choice_edge =
                        std::get_if<core::compiled::DialogueChoiceEdge>(&edge);
                    if (choice_edge && choice_edge->id == option.edge) {
                        identity = core::resolve_seen_content_id(
                            core::SeenDialogueChoice{choice->dialogue, option.edge},
                            !choice_edge->seen_tracking, choice_edge->seen_key);
                        break;
                    }
                }
                view.choice_seen_identities.push_back(std::move(identity));
            }
        }
    }
    return core::Result<core::DialogueView, core::Diagnostics>::success(std::move(view));
}

void RuntimeExecutor::populate_dialogue_controls(core::DialogueView& view,
                                                 std::string_view runtime_locale)
{
    view.interrupts.clear();
    view.can_navigate_previous = false;
    view.can_navigate_next = false;

    const auto* definition = m_project.find_dialogue(view.dialogue);
    if (definition == nullptr)
        return;

    const bool waiting = view.line_wait.has_value();
    const core::DialogueFrame* frame =
        !m_state.flow_stack().empty()
            ? std::get_if<core::DialogueFrame>(&m_state.flow_stack().back())
            : nullptr;
    const bool foreground = frame != nullptr && frame->frame_id == view.frame;
    const auto* block = foreground ? find_block(*definition, frame->position.block) : nullptr;
    const auto* sequence =
        block ? std::get_if<core::compiled::DialogueSequenceBlock>(block) : nullptr;
    const auto* segment = sequence && frame->position.segment
                              ? find_segment(*sequence, *frame->position.segment)
                              : nullptr;
    const auto* line =
        segment ? std::get_if<core::compiled::DialogueLineSegment>(segment) : nullptr;

    if (waiting && foreground && sequence && sequence->statement_navigation && line) {
        auto prev = select_statement(core::StatementNavigationDirection::Previous);
        auto next = select_statement(core::StatementNavigationDirection::Next);
        view.can_navigate_previous = prev && prev.value_if()->has_value();
        view.can_navigate_next = next && next.value_if()->has_value();
    }

    if (definition->interrupts.empty())
        return;
    view.interrupts.reserve(definition->interrupts.size());
    for (const auto& interrupt : definition->interrupts) {
        std::string label = interrupt.id.text();
        if (interrupt.label) {
            auto resolved = resolve(interrupt.label->source, runtime_locale);
            if (auto* text = resolved.value_if())
                label = std::move(*text);
        }
        std::vector<std::string> input_actions;
        for (const auto& source : interrupt.sources) {
            if (const auto* action =
                    std::get_if<core::compiled::DialogueInterruptInputActionSource>(&source))
                input_actions.push_back(action->action);
        }
        const bool payload_required = !interrupt.payload.empty();
        bool enabled = false;
        if (waiting && foreground && sequence && line) {
            const auto routes =
                core::compiled::effective_interrupt_routes(interrupt, *sequence, *line);
            const bool at_continuation_limit =
                frame->interrupt_continuations.size() >= core::max_interrupt_continuations;
            for (const auto* route : routes) {
                if (route->returnable && at_continuation_limit)
                    continue;
                if (payload_required) {
                    enabled = true;
                    break;
                }
                if (!route->condition) {
                    enabled = true;
                    break;
                }
                auto condition = evaluate(*route->condition);
                if (condition && *condition.value_if()) {
                    enabled = true;
                    break;
                }
            }
        }
        view.interrupts.push_back(core::DialogueInterruptView{
            .id = interrupt.id,
            .label = std::move(label),
            .icon = interrupt.icon,
            .enabled = enabled,
            .payload_required = payload_required,
            .hide_from_built_in = interrupt.hide_from_built_in,
            .input_actions = std::move(input_actions),
        });
    }
}

} // namespace noveltea::runtime
