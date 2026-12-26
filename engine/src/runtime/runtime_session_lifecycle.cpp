#include "runtime_session_internal.hpp"

#include "noveltea/core/save_state.hpp"
#include "noveltea/core/save_state_text_codec.hpp"

#include <algorithm>

namespace noveltea::runtime {
namespace {

core::Diagnostics run_on_game_ready(ScriptInvocationPort& scripts, RuntimeExecutor& kernel)
{
    RuntimeCapabilityIssuer issuer(kernel.gateway(), kernel.gateway().generation());
    const auto capabilities = issuer.issue(RuntimeCapabilityProfile::OnGameReady);
    if (!capabilities)
        return {core::Diagnostic{.code = "runtime.on_game_ready_capability_failed",
                                 .message = "On Game Ready capability profile is unavailable"}};
    auto ready = scripts.run_project_on_game_ready(*capabilities);
    if (ready)
        return {};
    return {core::Diagnostic{.code = "runtime.on_game_ready_failed",
                             .message = ready.error().message,
                             .source_path = ready.error().chunk}};
}

} // namespace

core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>
RuntimeSession::create(const core::CompiledProject& project, runtime::ScriptInvocationPort& scripts,
                       runtime::PresentationModelPort& presentation_model,
                       runtime::PresentationRuntimePort& presentation,
                       core::TypedSaveSlotStore& saves, std::string runtime_locale,
                       runtime::RuntimeBudgetConfiguration runtime_budget,
                       MotionDurationLookup motion_duration_lookup, RuntimeProfileContext profile,
                       VideoDurationLookup video_duration_lookup)
{
    if (runtime_budget.instruction_limit == 0 || runtime_budget.command_limit == 0) {
        return core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>::failure(
            {core::Diagnostic{.code = "runtime.invalid_budget",
                              .message =
                                  "Runtime instruction and command budgets must be positive"}});
    }
    if (runtime_locale.empty())
        runtime_locale = project.localization().default_locale;
    scripts.set_runtime_locale(runtime_locale);
    auto kernel = RuntimeExecutor::create(project, scripts, presentation_model);
    if (!kernel)
        return core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>::failure(
            std::move(kernel).error());
    // Ready hooks are read-only, including during hydration. Bind the candidate's
    // profile before invoking them, then bind the session-owned progression.
    RuntimeProfileProgression ready_profile(project.profile_declarations(), profile);
    (*kernel.value_if())->bind_profile(ready_profile);
    auto ready_diagnostics = run_on_game_ready(scripts, **kernel.value_if());
    if (!ready_diagnostics.empty())
        return core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>::failure(
            std::move(ready_diagnostics));
    auto session = std::unique_ptr<RuntimeSession>(new RuntimeSession(std::make_unique<Impl>(
        project, scripts, presentation_model, presentation, saves, std::move(*kernel.value_if()),
        std::move(runtime_locale), runtime_budget, std::move(motion_duration_lookup),
        std::move(profile), std::move(video_duration_lookup))));
    auto checkpoint =
        session->m_impl->m_checkpoint_service.publish_candidate(session->m_impl->m_kernel->state());
    if (!checkpoint)
        return core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>::failure(
            std::move(checkpoint).error());
    return core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>::success(
        std::move(session));
}

core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics> RuntimeSession::restore(
    const core::CompiledProject& project, runtime::ScriptInvocationPort& scripts,
    runtime::PresentationModelPort& presentation_model,
    runtime::PresentationRuntimePort& presentation, core::TypedSaveSlotStore& saves,
    core::TypedSaveSlotId slot, std::string runtime_locale,
    runtime::RuntimeBudgetConfiguration runtime_budget, MotionDurationLookup motion_duration_lookup,
    RuntimeProfileContext profile, VideoDurationLookup video_duration_lookup)
{
    if (runtime_budget.instruction_limit == 0 || runtime_budget.command_limit == 0) {
        return core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>::failure(
            {core::Diagnostic{.code = "runtime.invalid_budget",
                              .message =
                                  "Runtime instruction and command budgets must be positive"}});
    }

    auto stored = saves.read_checkpoint(slot);
    if (!stored)
        return core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>::failure(
            std::move(stored).error());
    auto decoded =
        core::decode_save_state_text(project, stored.value_if()->encoded_save, "save-slot");
    if (!decoded)
        return core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>::failure(
            std::move(decoded).error());

    return Impl::restore_candidate(
        project, scripts, presentation_model, presentation, saves, std::move(decoded).value(),
        std::move(stored.value_if()->encoded_save), std::move(stored.value_if()->metadata),
        std::move(stored.value_if()->thumbnail), std::move(runtime_locale), runtime_budget,
        std::move(motion_duration_lookup), std::move(profile), std::move(video_duration_lookup));
}

core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics> RuntimeSession::restore_structured(
    const core::CompiledProject& project, ScriptInvocationPort& scripts,
    PresentationModelPort& presentation_model, PresentationRuntimePort& presentation,
    core::TypedSaveSlotStore& saves, core::SaveState save, std::string runtime_locale,
    RuntimeBudgetConfiguration runtime_budget, MotionDurationLookup motion_duration_lookup,
    RuntimeProfileContext profile, VideoDurationLookup video_duration_lookup)
{
    if (runtime_budget.instruction_limit == 0 || runtime_budget.command_limit == 0) {
        return core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>::failure(
            {core::Diagnostic{.code = "runtime.invalid_budget",
                              .message =
                                  "Runtime instruction and command budgets must be positive"}});
    }
    // Only the existing retained disk-save baseline needs encoded bytes. The
    // candidate itself is restored directly from its structured payload.
    auto encoded = core::encode_save_state_text(project, save);
    if (!encoded)
        return core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>::failure(
            std::move(encoded).error());
    return Impl::restore_candidate(project, scripts, presentation_model, presentation, saves,
                                   std::move(save), std::move(encoded).value(), std::nullopt,
                                   std::nullopt, std::move(runtime_locale), runtime_budget,
                                   std::move(motion_duration_lookup), std::move(profile),
                                   std::move(video_duration_lookup));
}

core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>
RuntimeSession::Impl::restore_candidate(
    const core::CompiledProject& project, ScriptInvocationPort& scripts,
    PresentationModelPort& presentation_model, PresentationRuntimePort& presentation,
    core::TypedSaveSlotStore& saves, core::SaveState save, std::string encoded_save,
    std::optional<core::SaveCheckpointMetadata> metadata,
    std::optional<core::SaveCheckpointThumbnail> thumbnail, std::string runtime_locale,
    RuntimeBudgetConfiguration runtime_budget, MotionDurationLookup motion_duration_lookup,
    RuntimeProfileContext profile, VideoDurationLookup video_duration_lookup)
{
    if (runtime_locale.empty())
        runtime_locale = project.localization().default_locale;
    const core::MessageRealizer restore_realizer(project.localization());
    const auto realize_restored = [&](const core::CapturedMessageOccurrence& occurrence,
                                      core::TextMarkup markup =
                                          core::TextMarkup::Plain) -> std::optional<std::string> {
        const auto realized = restore_realizer.realize(
            {occurrence.message_id, runtime_locale, occurrence.arguments, markup});
        return realized ? std::optional<std::string>{realized->text} : std::nullopt;
    };
    const auto unavailable = []() {
        return core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>::failure(
            {core::Diagnostic{
                .code = "runtime.restored_localized_message_unavailable",
                .message =
                    "Restored localized presentation cannot be realized in the current locale"}});
    };
    if (auto& presented = save.presented_text; presented && presented->localized_message) {
        auto text = realize_restored(*presented->localized_message, presented->markup);
        if (!text)
            return unavailable();
        presented->text = std::move(*text);
    }
    if (auto& choice = save.active_choice; choice) {
        bool valid = true;
        std::visit(
            [&](auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, core::SceneChoiceState>) {
                    if (value.localized_prompt) {
                        auto text = realize_restored(*value.localized_prompt);
                        if (text)
                            value.prompt = std::move(*text);
                        else
                            valid = false;
                    }
                }
                for (auto& option : value.options) {
                    if (!option.localized_message)
                        continue;
                    auto text = [&] {
                        if constexpr (std::is_same_v<T, core::SceneChoiceState>)
                            return realize_restored(*option.localized_message);
                        else
                            return realize_restored(*option.localized_message, option.markup);
                    }();
                    if (text)
                        option.label = std::move(*text);
                    else
                        valid = false;
                }
            },
            *choice);
        if (!valid)
            return unavailable();
    }
    for (auto& entry : save.text_log) {
        if (!entry.localized_message)
            continue;
        auto text = realize_restored(*entry.localized_message, entry.markup);
        if (!text)
            return unavailable();
        entry.text = std::move(*text);
    }

    scripts.set_runtime_locale(runtime_locale);
    auto kernel = RuntimeExecutor::restore(project, scripts, presentation_model, save);
    if (!kernel)
        return core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>::failure(
            std::move(kernel).error());
    RuntimeProfileProgression ready_profile(project.profile_declarations(), profile);
    (*kernel.value_if())->bind_profile(ready_profile);
    auto ready_diagnostics = run_on_game_ready(scripts, **kernel.value_if());
    if (!ready_diagnostics.empty())
        return core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>::failure(
            std::move(ready_diagnostics));

    auto session = std::unique_ptr<RuntimeSession>(new RuntimeSession(std::make_unique<Impl>(
        project, scripts, presentation_model, presentation, saves, std::move(*kernel.value_if()),
        std::move(runtime_locale), runtime_budget, std::move(motion_duration_lookup),
        std::move(profile), std::move(video_duration_lookup))));

    auto checkpoint = session->m_impl->m_checkpoint_service.prepare_loaded_checkpoint(
        std::move(encoded_save), save, std::move(metadata), std::move(thumbnail));
    if (!checkpoint)
        return core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>::failure(
            std::move(checkpoint).error());
    session->m_impl->m_checkpoint_service.commit_loaded_checkpoint(
        std::move(*checkpoint.value_if()));
    // A restored checkpoint represents an already-started Session. Loading
    // publishes that state directly rather than dispatching StartRuntimeInput
    // (which would execute the entry flow again).
    session->m_impl->m_running = true;
    return core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>::success(
        std::move(session));
}

core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>
RuntimeSession::Impl::prepare_rollback_candidate(std::uint64_t entry_id,
                                                 ScriptInvocationPort& scripts,
                                                 PresentationRuntimePort& presentation,
                                                 core::TypedSaveSlotStore& saves) const
{
    assert_owner_thread();
    const auto& history = m_checkpoint_service.rollback_history();
    const auto* entry = history.find(entry_id);
    auto timeline = history.fork_at(entry_id);
    if (!entry || !timeline || !m_running || !m_checkpoint_service.readiness().can_capture())
        return core::Result<std::unique_ptr<RuntimeSession>, core::Diagnostics>::failure(
            {{.code = "rollback.target_unavailable",
              .message = "Rollback target is unavailable at the current runtime boundary."}});
    auto restored = RuntimeSession::restore_structured(
        m_project, scripts, m_presentation_model, presentation, saves, *entry->state,
        m_runtime_locale, m_runtime_budget, m_motion_duration_lookup, replacement_profile_context(),
        m_video_duration_lookup);
    if (!restored)
        return restored;
    auto& candidate = *restored.value();
    // IDs from discarded future branches must never be reused.
    candidate.m_impl->m_kernel->state().reserve_text_log_occurrence_ids(
        m_kernel->state().next_text_log_occurrence_id());
    const auto& state = candidate.presentation_state();
    if (!state.flow_stack().empty()) {
        const auto* frame = std::get_if<core::SceneFrame>(&state.flow_stack().back());
        candidate.m_impl->m_rollback_activity_hold =
            frame &&
            std::holds_alternative<core::SceneActivityPreEntryPosition>(frame->position.substate);
    }
    candidate.m_impl->m_checkpoint_service.adopt_rollback_history(std::move(*timeline), state);
    return restored;
}

const RuntimeRollbackHistory::Entry*
RuntimeSession::Impl::rollback_target(const core::RuntimeInputMessage& input) const noexcept
{
    if (!rollback_capture_enabled() || !m_running ||
        !m_checkpoint_service.readiness().can_capture() || m_pending_operation_publication ||
        m_kernel->room_precommit_active() || m_kernel->pending_presentation_operation() ||
        !m_presentation.checkpoint_status().active_barriers.empty() ||
        m_presentation.composition_signal_deliveries_pending())
        return nullptr;
    const auto& history = m_checkpoint_service.rollback_history();
    if (const auto* back = input.get_if<core::RollbackInput>())
        return history.backward_target(back->steps);
    if (const auto* forward = input.get_if<core::RollforwardInput>())
        return history.forward_target(forward->steps);
    if (const auto* jump = input.get_if<core::TextLogJumpInput>()) {
        if (!std::ranges::any_of(m_kernel->state().text_log(), [&](const auto& entry) {
                return entry.occurrence_id == jump->occurrence_id;
            }))
            return nullptr;
        return history.text_log_target(jump->occurrence_id);
    }
    return nullptr;
}

void RuntimeSession::Impl::project_rollback_availability(core::TypedRuntimeUIViewState& view) const
{
    view.text_log.can_rollback = rollback_target(core::RollbackInput{}) != nullptr;
    view.text_log.can_rollforward = rollback_target(core::RollforwardInput{}) != nullptr;
    view.text_log.jumpable_occurrences.clear();
    if (!view.text_log.can_rollback)
        return;
    const auto& history = m_checkpoint_service.rollback_history();
    for (const auto& row : view.text_log.entries)
        if (history.text_log_target(row.occurrence_id))
            view.text_log.jumpable_occurrences.push_back(row.occurrence_id);
}

std::size_t RuntimeSession::Impl::rollback_depth(bool forward) const noexcept
{
    const auto& history = m_checkpoint_service.rollback_history();
    if (forward)
        return rollback_target(core::RollforwardInput{}) ? history.forward_depth() : 0;
    return rollback_target(core::RollbackInput{}) ? history.backward_depth() : 0;
}

core::Diagnostics RuntimeSession::Impl::seed_profile_state(const core::ProfileStateSeed& seed)
{
    if (m_profile.has_draft() || m_pending_operation_publication ||
        m_kernel->room_precommit_active() || m_kernel->pending_presentation_operation())
        return {{.code = "profile.seed_unsettled",
                 .message = "Profile seeding requires a settled runtime transaction."}};
    auto prepared = prepare_profile_seed(m_project, m_profile.accepted_state(), seed);
    if (!prepared)
        return std::move(prepared).error();
    m_profile.restore_draft(std::move(prepared).value());
    return m_profile.accept();
}

} // namespace noveltea::runtime
