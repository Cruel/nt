#include "runtime_session_internal.hpp"

namespace noveltea::runtime {

std::optional<core::SeenContentId> RuntimeSession::advancing_text_identity(bool skipping) const
{
    const auto& state = m_kernel->state();
    if (state.flow_stack().empty() || !state.presented_text())
        return std::nullopt;
    if (const auto* dialogue = std::get_if<core::DialogueFrame>(&state.flow_stack().back())) {
        const auto& position = dialogue->position;
        if (position.reveal_progress != 1.0 ||
            (!skipping && state.presented_text()->markup == core::TextMarkup::ActiveText &&
             position.reveal_page <
                 core::parse_rich_text(state.presented_text()->text).page_breaks.size()))
            return std::nullopt;
    }
    return current_text_identity();
}

std::optional<core::SeenContentId> RuntimeSession::current_text_identity() const
{
    const auto& state = m_kernel->state();
    if (state.flow_stack().empty() || !state.presented_text())
        return std::nullopt;
    const auto& top = state.flow_stack().back();
    if (const auto* dialogue = std::get_if<core::DialogueFrame>(&top)) {
        const auto& position = dialogue->position;
        if (position.segment && !position.awaiting_completion && position.next_effect == 0 &&
            !position.effect_command &&
            position.stage == core::DialogueFramePosition::Stage::ApplySegmentEffects) {
            const auto* definition = m_project.find_dialogue(dialogue->dialogue);
            if (!definition)
                return std::nullopt;
            for (const auto& block : definition->program.blocks) {
                const auto* sequence = std::get_if<core::compiled::DialogueSequenceBlock>(&block);
                if (!sequence || sequence->id != position.block)
                    continue;
                for (const auto& segment : sequence->segments) {
                    const auto* line = std::get_if<core::compiled::DialogueLineSegment>(&segment);
                    if (line && line->id == *position.segment)
                        return core::resolve_seen_content_id(
                            core::SeenDialogueLine{dialogue->dialogue, line->id},
                            !line->seen_tracking, line->seen_key);
                }
            }
            return std::nullopt;
        }
    }
    if (const auto* scene = std::get_if<core::SceneFrame>(&top)) {
        const auto* instruction = active_scene_instruction(m_project, *scene);
        const auto* line =
            instruction ? std::get_if<core::compiled::ShowTextInstruction>(instruction) : nullptr;
        if (line && std::holds_alternative<core::SceneInstructionCompletionPosition>(
                        scene->position.substate))
            return core::resolve_seen_content_id(core::SeenSceneText{scene->scene, line->id},
                                                 !line->seen_tracking, line->seen_key);
    }
    return std::nullopt;
}

core::Diagnostics RuntimeSession::settle_profile_host_transaction(bool admitted)
{
    assert_owner_thread();
    if (!admitted) {
        m_profile.reject_candidate();
        m_checkpoint_service.settle_candidate_writes(false);
        return {};
    }
    if (m_pending_operation_publication || m_kernel->room_precommit_active() ||
        m_kernel->pending_presentation_operation())
        return {};
    auto diagnostics = m_profile.accept();
    core::append_diagnostics(diagnostics, m_profile.activate_candidate());
    m_checkpoint_service.settle_candidate_writes(true);
    return diagnostics;
}

bool RuntimeSession::layout_profile_event_ready() const noexcept
{
    return m_running && !m_pending_operation_publication && !m_kernel->room_precommit_active() &&
           !m_kernel->pending_presentation_operation() &&
           m_kernel->gateway().command_queue().empty() && m_script_inputs.empty() &&
           !m_profile.has_draft();
}

std::shared_ptr<LayoutProfileWriteScope> RuntimeSession::begin_layout_profile_event()
{
    assert_owner_thread();
    std::erase_if(m_layout_profile_work, [](const auto& work) { return work.token.expired(); });
    const auto& declarations = m_project.profile_declarations();
    if ((declarations.unlocks.empty() && declarations.properties.empty()) || m_dispatch_active ||
        m_layout_profile_scope || !layout_profile_event_ready())
        return {};
    m_layout_profile_scope =
        std::shared_ptr<LayoutProfileWriteScope>(new LayoutProfileWriteScope(m_kernel->gateway()));
    return m_layout_profile_scope;
}

std::optional<core::LayoutProfileEventInput>
RuntimeSession::finish_layout_profile_event(std::shared_ptr<LayoutProfileWriteScope> scope,
                                            bool succeeded,
                                            std::vector<core::RuntimeInputMessage>& inputs,
                                            bool has_shell_commands, core::Diagnostics& diagnostics)
{
    assert_owner_thread();
    if (!scope || scope != m_layout_profile_scope)
        return std::nullopt;
    auto mutations = scope->close();
    m_layout_profile_scope.reset();
    // The callback started without a draft. Do not let a later unrelated
    // dispatch accept these speculative writes.
    m_profile.discard();
    if (!succeeded || (!mutations.empty() && has_shell_commands)) {
        m_script_inputs.clear();
        m_kernel->gateway().command_queue().clear();
        inputs.clear();
        if (succeeded)
            diagnostics.push_back(
                diagnostic("runtime.layout_profile_shell_conflict",
                           "Profile writes cannot share an event with Shell commands"));
        return std::nullopt;
    }
    if (mutations.empty())
        return std::nullopt;
    const auto incompatible = [](const core::RuntimeInputMessage& input) {
        return std::holds_alternative<core::StopRuntimeInput>(input) ||
               std::holds_alternative<core::StartRuntimeInput>(input) ||
               std::holds_alternative<core::ResetRuntimeInput>(input) ||
               std::holds_alternative<core::LoadRuntimeInput>(input) ||
               std::holds_alternative<core::BeginPlaybackInput>(input) ||
               std::holds_alternative<core::EndPlaybackInput>(input) ||
               std::holds_alternative<core::ClearPlaybackInput>(input) ||
               std::holds_alternative<core::ReplayPlaybackInput>(input) ||
               std::holds_alternative<core::UndoPlaybackStepInput>(input) ||
               std::holds_alternative<core::LayoutProfileEventInput>(input);
    };
    if (std::ranges::any_of(inputs, incompatible) ||
        std::ranges::any_of(m_script_inputs, incompatible)) {
        m_script_inputs.clear();
        m_kernel->gateway().command_queue().clear();
        inputs.clear();
        diagnostics.push_back(diagnostic("runtime.layout_profile_replacement_conflict",
                                         "Profile writes cannot share a Layout event with session "
                                         "replacement or Playback controls"));
        return std::nullopt;
    }
    auto token = std::make_shared<const core::LayoutProfileEventToken>();
    LayoutProfileWork work{.token = token,
                           .base = m_profile.accepted_state(),
                           .mutations = std::move(mutations),
                           .inputs = std::exchange(m_script_inputs, {}),
                           .commands = {}};
    work.inputs.insert(work.inputs.end(), std::make_move_iterator(inputs.begin()),
                       std::make_move_iterator(inputs.end()));
    inputs.clear();
    auto& queue = m_kernel->gateway().command_queue();
    while (auto command = queue.pop_front())
        work.commands.push_back({std::move(command->source), std::move(command->payload)});
    m_layout_profile_work.push_back(std::move(work));
    return core::LayoutProfileEventInput{std::move(token)};
}

void RuntimeSession::apply_layout_profile_event(const core::LayoutProfileEventInput& input,
                                                WorkResult& result)
{
    const auto found = std::ranges::find_if(m_layout_profile_work, [&](const auto& work) {
        return input.token && work.token.lock() == input.token;
    });
    if (found == m_layout_profile_work.end() || !layout_profile_event_ready() ||
        found->base != m_profile.accepted_state()) {
        result.diagnostics.push_back(diagnostic("runtime.layout_profile_event_unavailable",
                                                "Layout profile event is stale, its profile "
                                                "changed, already used, or admission is busy"));
        if (found != m_layout_profile_work.end())
            m_layout_profile_work.erase(found);
        return;
    }
    auto work = std::move(*found);
    m_layout_profile_work.erase(found);
    for (auto& mutation : work.mutations) {
        auto applied = std::visit(
            [&](auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, core::UnlockProfileEntryCommand>)
                    return m_profile.unlock(value.unlock_id);
                else if constexpr (std::is_same_v<T, core::SetProfilePropertyCommand>)
                    return m_profile.set_property(value.property_id, std::move(value.value));
                else
                    return m_profile.clear_property(value.property_id);
            },
            mutation);
        if (!applied) {
            core::append_diagnostics(result.diagnostics, std::move(applied).error());
            return;
        }
    }
    // Captured script commands must not drain in an unrelated transaction.
    // Re-enqueue only when the routing/admission token actually reaches us.
    for (auto& command : work.commands) {
        auto queued = m_kernel->gateway().command_queue().enqueue(std::move(command));
        if (!queued) {
            core::append_diagnostics(result.diagnostics, std::move(queued).error());
            return;
        }
    }
    for (std::size_t index = 0; index < work.inputs.size(); ++index) {
        const auto& nested = work.inputs[index];
        if (index &&
            (m_kernel->pending_presentation_operation() || m_kernel->room_precommit_active())) {
            result.diagnostics.push_back(diagnostic(
                "runtime.layout_profile_input_pending",
                "A later Layout event action cannot bypass pending presentation admission"));
            return;
        }
        if (std::holds_alternative<core::LayoutProfileEventInput>(nested)) {
            result.diagnostics.push_back(diagnostic("runtime.layout_profile_nested_event",
                                                    "Nested Layout profile event is invalid"));
            return;
        }
        auto applied = apply_input(nested, true);
        result.events.insert(result.events.end(), std::make_move_iterator(applied.events.begin()),
                             std::make_move_iterator(applied.events.end()));
        result.observations.insert(result.observations.end(),
                                   std::make_move_iterator(applied.observations.begin()),
                                   std::make_move_iterator(applied.observations.end()));
        core::append_diagnostics(result.diagnostics, std::move(applied.diagnostics));
        if (applied.disposition != RuntimeInputDisposition::Handled) {
            result.diagnostics.push_back(
                diagnostic("runtime.layout_profile_input_rejected",
                           "A gameplay input from the Layout profile event was not admitted"));
            return;
        }
        if (m_session_replacement_request)
            result.diagnostics.push_back(
                diagnostic("runtime.layout_profile_replacement_conflict",
                           "A Layout profile transaction cannot replace its owning session"));
        if (has_blocking_diagnostic(result.diagnostics))
            return;
    }
}

} // namespace noveltea::runtime
