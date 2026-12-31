#include "noveltea/core/flow_executor.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace noveltea::core {
namespace {

Diagnostics execution_error(std::string code, std::string message)
{
    return Diagnostics{Diagnostic{.code = std::move(code), .message = std::move(message)}};
}

const compiled::DialogueChoiceEdge* find_choice_edge(const compiled::DialogueDefinition& dialogue,
                                                     const DialogueEdgeId& edge)
{
    const auto found = std::find_if(dialogue.program.edges.begin(), dialogue.program.edges.end(),
                                    [&edge](const compiled::DialogueEdge& candidate) {
                                        const auto* choice =
                                            std::get_if<compiled::DialogueChoiceEdge>(&candidate);
                                        return choice != nullptr && choice->id == edge;
                                    });
    return found == dialogue.program.edges.end()
               ? nullptr
               : std::get_if<compiled::DialogueChoiceEdge>(&*found);
}

bool logs_choices(compiled::DialogueLogMode mode) noexcept
{
    return mode == compiled::DialogueLogMode::Everything ||
           mode == compiled::DialogueLogMode::OnlyChoices;
}

const compiled::CharacterPresentationProfile*
find_profile(const compiled::CharacterDefinition& character,
             const CharacterPresentationProfileId& profile)
{
    const auto found = std::find_if(character.profiles.begin(), character.profiles.end(),
                                    [&profile](const auto& value) { return value.id == profile; });
    return found == character.profiles.end() ? nullptr : &*found;
}

bool has_expression(const compiled::CharacterDefinition& character,
                    const CharacterExpressionId& expression)
{
    return std::any_of(character.expressions.begin(), character.expressions.end(),
                       [&expression](const auto& value) { return value.id == expression; });
}

bool has_appearance(const compiled::CharacterDefinition& character,
                    const std::optional<CharacterAppearanceId>& appearance)
{
    return !appearance ||
           std::any_of(character.appearances.begin(), character.appearances.end(),
                       [&appearance](const auto& value) { return value.id == *appearance; });
}

std::optional<compiled::DialogueStageSlotState>
default_stage_state(const compiled::CharacterDefinition& character)
{
    const auto* profile = find_profile(character, character.defaults.profile_id);
    if (profile == nullptr)
        return std::nullopt;
    return compiled::DialogueStageSlotState{character.identity.id,
                                            character.defaults.profile_id,
                                            profile->default_pose_id,
                                            character.defaults.expression_id,
                                            character.defaults.appearance_id,
                                            compiled::ActorPosition::Center,
                                            {0.0, 0.0},
                                            1.0,
                                            true};
}

bool valid_stage_state(const CompiledProject& project,
                       const compiled::DialogueStageSlotState& state)
{
    const auto* character = project.find_character(state.character);
    if (character == nullptr)
        return false;
    const auto* profile = find_profile(*character, state.profile_id);
    return profile != nullptr &&
           std::any_of(profile->poses.begin(), profile->poses.end(),
                       [&state](const auto& pose) { return pose.id == state.pose_id; }) &&
           has_expression(*character, state.expression_id) &&
           has_appearance(*character, state.appearance_id) && state.scale > 0.0 &&
           compiled::valid_expression_weight(state.expression_weight);
}

const compiled::DialogueStageSlotDefinition*
find_stage_definition(const compiled::DialogueDefinition& dialogue, const DialogueStageSlotId& id)
{
    const auto found = std::find_if(dialogue.stage_slots.begin(), dialogue.stage_slots.end(),
                                    [&id](const auto& slot) { return slot.id == id; });
    return found == dialogue.stage_slots.end() ? nullptr : &*found;
}

bool valid_media(const CompiledProject& project, const compiled::DialogueMediaContent& content)
{
    return std::visit(
        [&project](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, compiled::DialogueImageMedia>) {
                const auto* asset = project.find_asset(value.asset);
                return asset != nullptr && asset->kind == compiled::AssetKind::Image;
            } else {
                return valid_stage_state(
                    project, compiled::DialogueStageSlotState{value.character,
                                                              value.profile_id,
                                                              value.pose_id,
                                                              value.expression_id,
                                                              value.appearance_id,
                                                              compiled::ActorPosition::Center,
                                                              {0.0, 0.0},
                                                              1.0,
                                                              true,
                                                              value.expression_weight});
            }
        },
        content);
}

} // namespace

Result<void, Diagnostics>
FlowExecutor::advance_dialogue(const DialogueId& dialogue,
                               const DialogueFramePosition& expected_position,
                               DialogueFramePosition next_position)
{
    auto ready = ensure_flow_ready();
    if (!ready)
        return fail(ready.error());
    auto* frame = std::get_if<DialogueFrame>(&m_state.m_flow_stack.back());
    if (frame == nullptr || frame->dialogue != dialogue || frame->position != expected_position)
        return fail(execution_error("execution.stale_dialogue_position",
                                    "Dialogue advancement does not match the active position"));
    auto valid = validate_position(*frame, FlowFramePosition{next_position});
    if (!valid)
        return fail(valid.error());
    frame->position = std::move(next_position);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
FlowExecutor::mark_dialogue_wait(const DialogueId& dialogue,
                                 const DialogueFramePosition& expected_position,
                                 DialogueFramePosition next_position)
{
    if (m_state.m_execution_fault)
        return Result<void, Diagnostics>::failure(*m_state.m_execution_fault);
    auto* frame = !m_state.m_flow_stack.empty()
                      ? std::get_if<DialogueFrame>(&m_state.m_flow_stack.back())
                      : nullptr;
    if (frame == nullptr || frame->dialogue != dialogue || frame->position != expected_position ||
        !m_state.m_blocker || flow_blocker_owner(*m_state.m_blocker) != frame->frame_id)
        return fail(
            execution_error("execution.invalid_dialogue_wait",
                            "Dialogue wait does not match the active position and blocker"));
    auto valid = validate_position(*frame, FlowFramePosition{next_position});
    if (!valid)
        return fail(valid.error());
    frame->position = std::move(next_position);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
FlowExecutor::apply_dialogue_cues(const DialogueId& dialogue,
                                  const DialogueFramePosition& expected_position,
                                  const std::optional<CharacterId>& speaker,
                                  const std::vector<compiled::DialogueSemanticCue>& cues)
{
    if (m_state.m_execution_fault)
        return Result<void, Diagnostics>::failure(*m_state.m_execution_fault);
    auto* frame = !m_state.m_flow_stack.empty()
                      ? std::get_if<DialogueFrame>(&m_state.m_flow_stack.back())
                      : nullptr;
    const auto* definition = m_project.find_dialogue(dialogue);
    if (frame == nullptr || definition == nullptr || frame->dialogue != dialogue ||
        frame->position != expected_position)
        return fail(execution_error("execution.stale_dialogue_position",
                                    "Dialogue presentation does not match the active position"));

    auto stage_slots = frame->stage_slots;
    auto media_slots = frame->media_slots;
    auto apply_stage =
        [&](const compiled::DialogueStageMutation& mutation) -> Result<void, Diagnostics> {
        auto slot = std::find_if(stage_slots.begin(), stage_slots.end(),
                                 [&](const auto& value) { return value.slot == mutation.slot_id; });
        if (slot == stage_slots.end() ||
            find_stage_definition(*definition, mutation.slot_id) == nullptr)
            return fail(execution_error("execution.invalid_dialogue_stage_slot",
                                        "Dialogue Stage mutation references an unknown slot"));
        if (mutation.action == compiled::DialogueSlotMutationAction::Clear) {
            slot->value.reset();
            return Result<void, Diagnostics>::success();
        }

        std::optional<compiled::DialogueStageSlotState> value = slot->value;
        if (mutation.character) {
            const auto* character = m_project.find_character(*mutation.character);
            if (character == nullptr)
                return fail(
                    execution_error("execution.invalid_dialogue_character",
                                    "Dialogue Stage mutation references an unknown Character"));
            auto replacement = default_stage_state(*character);
            if (!replacement)
                return fail(
                    execution_error("execution.invalid_dialogue_character_presentation",
                                    "Dialogue Character has no valid default presentation"));
            if (value) {
                replacement->position = value->position;
                replacement->offset = value->offset;
                replacement->scale = value->scale;
                replacement->visible = value->visible;
            }
            value = std::move(replacement);
        }
        if (!value)
            return fail(
                execution_error("execution.empty_dialogue_stage_slot",
                                "Dialogue Stage mutation requires a populated slot or Character"));

        const auto* character = m_project.find_character(value->character);
        if (character == nullptr)
            return fail(execution_error("execution.invalid_dialogue_character",
                                        "Dialogue Stage Slot Character is unavailable"));
        if (mutation.profile_id) {
            const auto* profile = find_profile(*character, *mutation.profile_id);
            if (profile == nullptr)
                return fail(
                    execution_error("execution.invalid_dialogue_profile",
                                    "Dialogue Stage mutation references an invalid Profile"));
            value->profile_id = *mutation.profile_id;
            value->pose_id = profile->default_pose_id;
        }
        if (mutation.pose_id)
            value->pose_id = *mutation.pose_id;
        if (mutation.expression_id)
            value->expression_id = *mutation.expression_id;
        value->expression_weight = compiled::updated_expression_weight(
            mutation.expression_id.has_value(), mutation.expression_weight,
            value->expression_weight);
        if (mutation.appearance_id)
            value->appearance_id = *mutation.appearance_id;
        if (mutation.position)
            value->position = *mutation.position;
        if (mutation.offset)
            value->offset = *mutation.offset;
        if (mutation.scale)
            value->scale = *mutation.scale;
        if (mutation.action == compiled::DialogueSlotMutationAction::Show)
            value->visible = true;
        else if (mutation.action == compiled::DialogueSlotMutationAction::Hide)
            value->visible = false;
        if (!valid_stage_state(m_project, *value))
            return fail(
                execution_error("execution.invalid_dialogue_stage_state",
                                "Dialogue Stage mutation produces invalid Character presentation"));
        slot->value = std::move(value);
        return Result<void, Diagnostics>::success();
    };
    auto apply_speaker_expression = [&](const CharacterExpressionId& expression,
                                        double weight) -> Result<void, Diagnostics> {
        if (!speaker)
            return Result<void, Diagnostics>::success();
        for (auto& slot : stage_slots) {
            const auto* slot_definition = find_stage_definition(*definition, slot.slot);
            if (!slot.value || slot_definition == nullptr || !slot_definition->speaker_sync ||
                slot.value->character != *speaker)
                continue;
            const auto* character = m_project.find_character(slot.value->character);
            if (character == nullptr || !has_expression(*character, expression))
                return fail(
                    execution_error("execution.invalid_dialogue_speaker_expression",
                                    "Speaker Expression is unavailable on the speaking Character"));
            slot.value->expression_id = expression;
            slot.value->expression_weight = weight;
        }
        return Result<void, Diagnostics>::success();
    };
    auto apply_media =
        [&](const compiled::DialogueMediaMutation& mutation) -> Result<void, Diagnostics> {
        auto slot = std::find_if(media_slots.begin(), media_slots.end(),
                                 [&](const auto& value) { return value.slot == mutation.slot_id; });
        if (slot == media_slots.end())
            return fail(execution_error("execution.invalid_dialogue_media_slot",
                                        "Dialogue Media mutation references an unknown slot"));
        if (mutation.action == compiled::DialogueSlotMutationAction::Clear) {
            slot->content.reset();
            return Result<void, Diagnostics>::success();
        }
        if (mutation.content) {
            if (!valid_media(m_project, *mutation.content))
                return fail(execution_error("execution.invalid_dialogue_media",
                                            "Dialogue Media mutation contains invalid content"));
            slot->content = mutation.content;
        }
        if (!slot->content)
            return fail(execution_error("execution.empty_dialogue_media_slot",
                                        "Dialogue Media mutation requires populated content"));
        if (mutation.action == compiled::DialogueSlotMutationAction::Show)
            slot->visible = true;
        else if (mutation.action == compiled::DialogueSlotMutationAction::Hide)
            slot->visible = false;
        return Result<void, Diagnostics>::success();
    };

    for (const auto& cue : cues) {
        Result<void, Diagnostics> applied = Result<void, Diagnostics>::success();
        if (const auto* value = std::get_if<compiled::DialogueStageCue>(&cue))
            applied = apply_stage(value->mutation);
        else if (const auto* value = std::get_if<compiled::DialogueMediaCue>(&cue))
            applied = apply_media(value->mutation);
        else if (const auto* value = std::get_if<compiled::DialogueSpeakerExpressionCue>(&cue))
            applied = apply_speaker_expression(value->expression_id, value->expression_weight);
        else if (const auto* value = std::get_if<compiled::DialogueGestureCue>(&cue)) {
            const auto slot =
                std::find_if(stage_slots.begin(), stage_slots.end(),
                             [&](const auto& state) { return state.slot == value->slot_id; });
            if (slot == stage_slots.end())
                applied =
                    fail(execution_error("execution.invalid_dialogue_gesture_slot",
                                         "Dialogue Gesture cue references an unknown Stage Slot"));
        }
        if (!applied)
            return applied;
    }

    frame->stage_slots = std::move(stage_slots);
    frame->media_slots = std::move(media_slots);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> FlowExecutor::advance_dialogue_reveal(
    const DialogueId& dialogue, const DialogueFramePosition& expected_position,
    std::size_t next_cue, double reveal_progress, std::optional<std::size_t> page)
{
    if (m_state.m_execution_fault)
        return Result<void, Diagnostics>::failure(*m_state.m_execution_fault);
    auto* frame = !m_state.m_flow_stack.empty()
                      ? std::get_if<DialogueFrame>(&m_state.m_flow_stack.back())
                      : nullptr;
    if (frame == nullptr || frame->dialogue != dialogue || frame->position != expected_position)
        return fail(execution_error("execution.stale_dialogue_position",
                                    "Dialogue reveal progress does not match the active position"));
    if (!std::isfinite(reveal_progress) || reveal_progress < frame->position.reveal_progress ||
        reveal_progress < 0.0 || reveal_progress > 1.0 || next_cue < frame->position.next_cue)
        return fail(
            execution_error("execution.invalid_dialogue_reveal_progress",
                            "Dialogue reveal progress must be finite, normalized, and monotonic"));
    frame->position.next_cue = next_cue;
    frame->position.reveal_progress = reveal_progress;
    if (page)
        frame->position.reveal_page = *page;
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> FlowExecutor::choose_dialogue_option(const FlowFrameId& owner,
                                                               const InputFlowBlockerHandle& handle,
                                                               const DialogueEdgeId& edge)
{
    if (m_state.m_execution_fault)
        return Result<void, Diagnostics>::failure(*m_state.m_execution_fault);
    auto* blocker =
        m_state.m_blocker ? std::get_if<InputFlowBlocker>(&*m_state.m_blocker) : nullptr;
    auto* frame = !m_state.m_flow_stack.empty()
                      ? std::get_if<DialogueFrame>(&m_state.m_flow_stack.back())
                      : nullptr;
    const auto* choice_state = m_state.m_active_choice
                                   ? std::get_if<DialogueChoiceState>(&*m_state.m_active_choice)
                                   : nullptr;
    if (blocker == nullptr || blocker->owner != owner || blocker->handle != handle ||
        frame == nullptr || frame->frame_id != owner ||
        frame->position.stage != DialogueFramePosition::Stage::PresentChoices ||
        frame->position.segment || frame->position.edge || frame->position.next_effect != 0 ||
        !frame->position.awaiting_completion || choice_state == nullptr ||
        choice_state->dialogue != frame->dialogue || choice_state->block != frame->position.block)
        return Result<void, Diagnostics>::failure(
            execution_error("execution.stale_dialogue_choice",
                            "Dialogue choice does not match the active selection"));

    const auto selected = std::find_if(choice_state->options.begin(), choice_state->options.end(),
                                       [&edge](const DialogueChoiceOptionState& candidate) {
                                           return candidate.edge == edge && candidate.enabled;
                                       });
    const auto* dialogue = m_project.find_dialogue(frame->dialogue);
    const auto* compiled_edge = dialogue == nullptr ? nullptr : find_choice_edge(*dialogue, edge);
    if (selected == choice_state->options.end() || compiled_edge == nullptr ||
        compiled_edge->from_block_id != frame->position.block)
        return Result<void, Diagnostics>::failure(execution_error(
            "execution.invalid_dialogue_choice", "Dialogue choice edge is missing or disabled"));

    DialogueFramePosition position{frame->position.block,
                                   std::nullopt,
                                   edge,
                                   DialogueFramePosition::Stage::ApplyChoiceEffects,
                                   0,
                                   false};
    auto valid = validate_position(*frame, FlowFramePosition{position});
    if (!valid)
        return fail(valid.error());

    const DialogueChoiceHistoryKey history{frame->dialogue, edge};
    if (m_state.dialogue_choice_visits(history) == std::numeric_limits<std::uint64_t>::max())
        return fail(execution_error("runtime.history_overflow",
                                    "Dialogue choice history cannot be incremented"));
    if (dialogue->include_choices_in_window &&
        frame->window.next_sequence == std::numeric_limits<std::uint64_t>::max())
        return fail(execution_error("runtime.dialogue_window_overflow",
                                    "Dialogue Window sequence cannot be incremented"));

    auto recorded = m_state.record_dialogue_choice(m_project, history);
    if (!recorded)
        return fail(recorded.error());
    if (compiled_edge->logged && logs_choices(dialogue->settings.log_mode)) {
        auto logged = m_state.append_text_log(
            m_project,
            TextLogEntry{TextLogEntryKind::Choice,
                         DialogueChoiceTextLogOrigin{frame->dialogue, edge}, std::nullopt,
                         selected->label, selected->markup, selected->localized_message});
        if (!logged)
            return fail(logged.error());
    }

    if (dialogue->include_choices_in_window) {
        const auto block = std::ranges::find_if(dialogue->program.blocks, [&](const auto& value) {
            const auto* choice = std::get_if<compiled::DialogueChoiceBlock>(&value);
            return choice && choice->id == frame->position.block;
        });
        const auto presentation = resolve_dialogue_window_presentation(
            dialogue->window, block == dialogue->program.blocks.end()
                                  ? compiled::DialogueWindowPresentation{}
                                  : std::get<compiled::DialogueChoiceBlock>(*block).window);
        frame->window.retain(
            DialogueWindowEntry{.sequence = 0,
                                .kind = DialogueWindowEntryKind::Choice,
                                .record_id = frame->dialogue,
                                .item_id = edge.text(),
                                .seen_tracking = compiled_edge->seen_tracking,
                                .seen_key = compiled_edge->seen_key,
                                .speaker = std::nullopt,
                                .markup = selected->markup,
                                .raw_text = selected->label,
                                .localized_message = selected->localized_message,
                                .presentation_mode = *presentation.presentation_mode,
                                .meta = presentation.meta},
            compiled::DialogueWindowPolicy::Append, dialogue->max_window_entries);
    }
    m_state.m_blocker.reset();
    m_state.m_active_choice.reset();
    frame->command_results.clear();
    frame->position = std::move(position);
    return Result<void, Diagnostics>::success();
}

bool FlowExecutor::dialogue_line_waiting(const SessionState& state, const FlowFrameId& owner,
                                         const InputFlowBlockerHandle& handle) noexcept
{
    const auto* blocker =
        state.m_blocker ? std::get_if<InputFlowBlocker>(&*state.m_blocker) : nullptr;
    const auto* frame = !state.m_flow_stack.empty()
                            ? std::get_if<DialogueFrame>(&state.m_flow_stack.back())
                            : nullptr;
    return blocker && frame && blocker->owner == owner && blocker->handle == handle &&
           frame->frame_id == owner &&
           frame->position.stage == DialogueFramePosition::Stage::ApplySegmentEffects &&
           frame->position.segment && frame->position.next_effect == 0 &&
           !frame->position.awaiting_completion && !frame->position.effect_command;
}

Result<void, Diagnostics>
FlowExecutor::abandon_dialogue_line(const FlowFrameId& owner, const InputFlowBlockerHandle& handle,
                                    DialogueFramePosition position,
                                    std::optional<ActiveDialogueInterrupt> interrupt)
{
    if (m_state.m_execution_fault)
        return Result<void, Diagnostics>::failure(*m_state.m_execution_fault);
    if (!dialogue_line_waiting(m_state, owner, handle))
        return Result<void, Diagnostics>::failure(
            execution_error("execution.stale_dialogue_line",
                            "Dialogue Line input does not match the waiting Line"));
    auto& frame = std::get<DialogueFrame>(m_state.m_flow_stack.back());
    auto previous = std::exchange(frame.active_interrupt, std::move(interrupt));
    auto valid = validate_position(frame, FlowFramePosition{position});
    if (!valid) {
        frame.active_interrupt = std::move(previous);
        return Result<void, Diagnostics>::failure(valid.error());
    }
    set_execution_state(owner, ExecutionState::Running);
    m_state.m_blocker.reset();
    frame.command_results.clear();
    frame.position = std::move(position);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
FlowExecutor::interrupt_dialogue_line(const FlowFrameId& owner,
                                      const InputFlowBlockerHandle& handle,
                                      ActiveDialogueInterrupt interrupt)
{
    const auto* frame = m_state.m_flow_stack.empty()
                            ? nullptr
                            : std::get_if<DialogueFrame>(&m_state.m_flow_stack.back());
    if (frame == nullptr)
        return Result<void, Diagnostics>::failure(execution_error(
            "execution.stale_dialogue_line", "Line Interrupt requires an active Dialogue"));
    DialogueFramePosition position{frame->position.block, frame->position.segment, std::nullopt,
                                   DialogueFramePosition::Stage::ApplyInterruptEffects};
    return abandon_dialogue_line(owner, handle, std::move(position), std::move(interrupt));
}

Result<void, Diagnostics> FlowExecutor::navigate_dialogue_line(const FlowFrameId& owner,
                                                               const InputFlowBlockerHandle& handle,
                                                               const DialogueSegmentId& destination)
{
    const auto* frame = m_state.m_flow_stack.empty()
                            ? nullptr
                            : std::get_if<DialogueFrame>(&m_state.m_flow_stack.back());
    if (frame == nullptr)
        return Result<void, Diagnostics>::failure(execution_error(
            "execution.stale_dialogue_line", "Statement Navigation requires an active Dialogue"));
    DialogueFramePosition position{frame->position.block, destination, std::nullopt,
                                   DialogueFramePosition::Stage::PresentSegment};
    return abandon_dialogue_line(owner, handle, std::move(position), std::nullopt);
}

} // namespace noveltea::core
