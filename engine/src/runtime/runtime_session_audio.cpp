#include "runtime_session_internal.hpp"

namespace noveltea::runtime {

bool RuntimeSession::Impl::scene_event_audio_operation_active(
    const core::FlowFrameId& owner, const core::SceneId& scene,
    const core::SceneStepId& event) const noexcept
{
    return std::ranges::any_of(
        m_scene_event_audio_operations, [&](const SceneEventAudioOperation& operation) {
            return operation.owner == owner && operation.scene == scene && operation.event == event;
        });
}
core::Result<void, core::Diagnostics> RuntimeSession::Impl::request_audio(
    core::compiled::AudioAction action, core::compiled::AudioPurpose purpose,
    std::optional<core::AssetId> asset, std::chrono::milliseconds fade, double gain, double pan,
    bool await_completion, core::compiled::AudioCausality causality,
    core::compiled::AudioPausePolicy pause_policy, core::compiled::AudioSkipBehavior skip_behavior,
    std::optional<std::uint64_t> start_ms, std::optional<core::CharacterId> speaker,
    bool speech_sync, bool duck, std::optional<core::compiled::AudioSpatialBinding> spatial_binding)
{
    if (action > core::compiled::AudioAction::FadeOut ||
        purpose > core::compiled::AudioPurpose::UiSound ||
        pause_policy > core::compiled::AudioPausePolicy::Unscaled ||
        causality > core::compiled::AudioCausality::Disposable ||
        skip_behavior > core::compiled::AudioSkipBehavior::Play || fade.count() < 0 ||
        !std::isfinite(gain) || gain < 0.0 || gain > 1.0 || !std::isfinite(pan) || pan < -1.0 ||
        pan > 1.0) {
        return core::Result<void, core::Diagnostics>::failure(core::Diagnostics{diagnostic(
            "runtime.invalid_audio_request", "Typed audio request contains an invalid value")});
    }
    const bool playing = action == core::compiled::AudioAction::Play ||
                         action == core::compiled::AudioAction::FadeIn;
    if (start_ms && (!playing || *start_ms > core::compiled::max_audio_time_ms))
        return core::Result<void, core::Diagnostics>::failure(core::Diagnostics{diagnostic(
            "runtime.invalid_audio_start", "Audio start_ms requires playback and a safe integer")});
    if ((speaker || !speech_sync) && (!playing || purpose != core::compiled::AudioPurpose::Voice))
        return core::Result<void, core::Diagnostics>::failure(core::Diagnostics{
            diagnostic("runtime.invalid_audio_request", "Speech options require Voice playback")});
    if (speaker && !m_project.find_character(*speaker))
        return core::Result<void, core::Diagnostics>::failure(core::Diagnostics{diagnostic(
            "runtime.invalid_audio_speaker", "Voice speaker must name an existing Character")});
    if (spatial_binding &&
        (!playing || !core::compiled::valid_audio_spatial_binding(*spatial_binding, purpose, pan)))
        return core::Result<void, core::Diagnostics>::failure(core::Diagnostics{
            diagnostic("runtime.invalid_audio_spatial_binding",
                       "Audio Spatial Binding does not apply to this action, purpose, mode or pan, "
                       "or has settings out of range")});
    if ((playing && !asset) || (!playing && asset)) {
        return core::Result<void, core::Diagnostics>::failure(core::Diagnostics{
            diagnostic("runtime.invalid_audio_request",
                       playing ? "Typed audio playback requires an Asset"
                               : "Typed audio stop requests must not include an Asset")});
    }
    if (playing) {
        const auto* definition = m_project.find_asset(*asset);
        if (definition == nullptr || definition->kind != core::compiled::AssetKind::Audio) {
            return core::Result<void, core::Diagnostics>::failure(core::Diagnostics{
                diagnostic("runtime.invalid_audio_asset",
                           "Typed audio playback requires an existing Audio Asset ID")});
        }
        if (m_pending_audio) {
            return core::Result<void, core::Diagnostics>::failure(core::Diagnostics{diagnostic(
                "runtime.audio_operation_pending",
                "A blocking audio operation must finish before starting replacement playback")});
        }
    }
    if ((await_completion || skip_behavior == core::compiled::AudioSkipBehavior::Play) &&
        causality != core::compiled::AudioCausality::Causal) {
        return core::Result<void, core::Diagnostics>::failure(core::Diagnostics{diagnostic(
            "runtime.invalid_audio_causality", "Awaited and play-on-skip audio must be causal")});
    }
    if (purpose == core::compiled::AudioPurpose::UiSound &&
        (!playing || await_completion || causality != core::compiled::AudioCausality::Disposable ||
         pause_policy != core::compiled::AudioPausePolicy::Unscaled)) {
        return core::Result<void, core::Diagnostics>::failure(core::Diagnostics{
            diagnostic("runtime.invalid_ui_sound",
                       "UI Sound is disposable, unscaled playback and cannot control gameplay")});
    }

    const core::ScriptFlowBlocker* script_blocker = nullptr;
    if (await_completion) {
        script_blocker = active_blocker<core::ScriptFlowBlocker>(*m_kernel);
        if (script_blocker == nullptr || m_pending_audio) {
            return core::Result<void, core::Diagnostics>::failure(core::Diagnostics{diagnostic(
                "runtime.audio_wait_unavailable",
                "Awaited typed audio requires one active Lua invocation and no pending audio")});
        }
    }

    core::PresentationOwner owner{m_kernel->state().session_presentation_owner()};
    if (!m_kernel->state().flow_stack().empty()) {
        const auto& top = m_kernel->state().flow_stack().back();
        if (const auto* scene = std::get_if<core::SceneFrame>(&top))
            owner = core::ScenePresentationOwner{scene->frame_id, scene->scene};
        else if (const auto* dialogue = std::get_if<core::DialogueFrame>(&top))
            owner = core::DialoguePresentationOwner{dialogue->frame_id, dialogue->dialogue};
    }
    std::optional<core::AudioSpatialSource> spatial;
    if (spatial_binding) {
        spatial.emplace(m_kernel->resolve_audio_spatial_source(owner, *spatial_binding));
        if (!spatial->origin) {
            auto missing = diagnostic("runtime.audio_spatial_binding_unavailable",
                                      "Audio Spatial Binding target is missing or ambiguous");
            if (causality != core::compiled::AudioCausality::Disposable)
                return core::Result<void, core::Diagnostics>::failure(
                    core::Diagnostics{std::move(missing)});
            missing.severity = core::ErrorSeverity::Warning;
            m_kernel->report_flow_diagnostic(std::move(missing));
            return core::Result<void, core::Diagnostics>::success();
        }
    }
    core::AudioOperation operation{
        .id = core::AudioOperationId::from_number(m_next_audio_id++),
        .action = action,
        .purpose = purpose,
        .pause_policy = pause_policy,
        .audio_owner = owner,
        .asset = std::move(asset),
        .fade = fade,
        .gain = gain,
        .pan = pan,
        .spatial = std::move(spatial),
        .completion_owner =
            script_blocker ? std::optional<core::FlowFrameId>{script_blocker->owner} : std::nullopt,
        .completion = script_blocker
                          ? std::optional<core::AudioCompletionHandle>{core::AudioCompletionHandle{
                                script_blocker->handle}}
                          : std::nullopt,
        .target =
            playing ? core::AudioOperationTarget{core::NewAudioPlaybackTarget{}}
                    : core::AudioOperationTarget{core::AudioPurposeOperationTarget{purpose, owner}},
        .causality = causality,
        .synchronized = false,
        .skip_behavior = skip_behavior,
        .start_ms = start_ms,
        .speaker = std::move(speaker),
        .speech_sync = speech_sync,
        .duck = duck};

    auto accepted = accept_audio(operation);
    if (!accepted)
        return core::Result<void, core::Diagnostics>::failure(std::move(accepted).error());

    if (script_blocker)
        m_pending_audio = operation;
    return core::Result<void, core::Diagnostics>::success();
}
core::Result<std::size_t, core::Diagnostics>
RuntimeSession::Impl::seek_audio(core::AudioSeekTarget target, std::uint64_t time_ms)
{
    // A distinct sequence avoids changing causal playback operation identities.
    using Result = core::Result<std::size_t, core::Diagnostics>;
    if (m_controller_replay) {
        if (m_audio_seek_replay_position >= m_recorded_audio_seek_receipts.size())
            return Result::failure({diagnostic("runtime.audio_seek_replay_receipt_missing",
                                               "Replay has no recorded receipt for audio seek")});
        const auto& receipt = m_recorded_audio_seek_receipts[m_audio_seek_replay_position++];
        return receipt.matched ? Result::success(*receipt.matched)
                               : Result::failure(receipt.diagnostics);
    }
    auto result =
        m_presentation.seek_audio({m_next_audio_seek_generation++, std::move(target), time_ms});
    if (m_playback)
        m_recorded_audio_seek_receipts.push_back(
            result ? core::RecordedAudioSeekReceipt{result.value(), {}}
                   : core::RecordedAudioSeekReceipt{std::nullopt, result.error()});
    return result;
}

core::Result<runtime::PresentationAcceptance, core::Diagnostics>
RuntimeSession::Impl::accept_audio(const core::AudioOperation& operation)
{
    auto accepted = m_presentation.accept(operation);
    if (!accepted)
        return accepted;
    if (!accepted.value_if()->accepted) {
        return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::failure(
            {diagnostic("runtime.audio_rejected",
                        "Presentation service rejected the audio operation")});
    }
    // Keep enough semantic identity for recordings begun while a causal
    // voice is already playing. The live lineage is never saved.
    track_audio_replay_operation(operation);
    if (operation.purpose == core::compiled::AudioPurpose::Voice &&
        (operation.action == core::compiled::AudioAction::Play ||
         operation.action == core::compiled::AudioAction::FadeIn)) {
        const auto& blocker = m_kernel->state().blocker();
        if (const auto* wait = blocker ? std::get_if<core::InputFlowBlocker>(&*blocker) : nullptr) {
            const bool owned =
                operation.audio_owner &&
                std::visit(
                    [&](const auto& owner) {
                        using T = std::decay_t<decltype(owner)>;
                        if constexpr (std::is_same_v<T, core::DialoguePresentationOwner> ||
                                      std::is_same_v<T, core::ScenePresentationOwner>)
                            return owner.invocation == wait->owner;
                        return false;
                    },
                    *operation.audio_owner);
            if (owned) {
                if (m_line_voice_wait != wait->handle) {
                    m_line_voice_wait = wait->handle;
                    m_line_voice_operations.clear();
                }
                m_line_voice_operations.push_back(operation.id);
            }
        }
    }
    return accepted;
}

void RuntimeSession::Impl::reset_audio_replay_lineage()
{
    const auto& barriers = m_presentation.checkpoint_status().active_barriers;
    std::erase_if(m_audio_replay_lineage, [&](const auto& entry) {
        if (m_pending_audio && m_pending_audio->id == entry.operation)
            return false;
        return !std::ranges::any_of(barriers, [&](const auto& barrier) {
            const auto* source =
                std::get_if<core::PresentationCheckpointBarrierSource>(&barrier.source);
            return source && source->operation == core::PresentationOperationRef{entry.operation};
        });
    });
    m_next_audio_replay_ordinal = 0;
    m_audio_boundary_replay_position = 0;
    for (auto& entry : m_audio_replay_lineage)
        entry.key.ordinal = m_next_audio_replay_ordinal++;
    if (m_pending_audio && !std::ranges::any_of(m_audio_replay_lineage, [&](const auto& entry) {
            return entry.operation == m_pending_audio->id;
        }))
        track_audio_replay_operation(*m_pending_audio);
}

void RuntimeSession::Impl::track_audio_replay_operation(const core::AudioOperation& operation)
{
    if (operation.causality != core::compiled::AudioCausality::Causal || !operation.audio_owner)
        return;
    if (!m_playback && !m_controller_replay) {
        const auto& barriers = m_presentation.checkpoint_status().active_barriers;
        std::erase_if(m_audio_replay_lineage, [&](const auto& entry) {
            if (m_pending_audio && m_pending_audio->id == entry.operation)
                return false;
            return !std::ranges::any_of(barriers, [&](const auto& barrier) {
                const auto* source =
                    std::get_if<core::PresentationCheckpointBarrierSource>(&barrier.source);
                return source &&
                       source->operation == core::PresentationOperationRef{entry.operation};
            });
        });
    }
    const auto& owner = *operation.audio_owner;
    auto owner_key = std::visit(
        [](const auto& value) -> std::string {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::ScenePresentationOwner>)
                return std::string(value.scene.text());
            else if constexpr (std::is_same_v<T, core::DialoguePresentationOwner>)
                return std::string(value.dialogue.text());
            else if constexpr (std::is_same_v<T, core::CurrentRoomPresentationOwner> ||
                               std::is_same_v<T, core::RoomPresentationOwner>)
                return std::string(value.room.text());
            else if constexpr (std::is_same_v<T, core::ContinuousStagePresentationOwner>)
                return std::string(value.stage.text());
            else
                return {};
        },
        owner);
    m_audio_replay_lineage.push_back(
        {{m_next_audio_replay_ordinal++, operation.action, operation.purpose, operation.asset,
          owner.index(), std::move(owner_key),
          operation.completion ? std::optional{operation.completion->index()} : std::nullopt},
         operation.id});
}

void RuntimeSession::Impl::record_audio_boundary(core::AudioOperationId operation,
                                                 core::AudioBoundaryOutcome outcome)
{
    const auto found = std::ranges::find_if(
        m_audio_replay_lineage, [&](const auto& entry) { return entry.operation == operation; });
    if (found == m_audio_replay_lineage.end())
        return;
    if (m_playback)
        m_recorded_audio_boundaries.push_back(
            {m_playback_step, {m_recorded_audio_boundaries.size(), found->key, outcome}});
    m_audio_replay_lineage.erase(found);
}

core::Diagnostics
RuntimeSession::Impl::replay_audio_boundary(const core::ReplayAudioBoundaryInput& input)
{
    const auto mismatch = [this] {
        return core::Diagnostics{
            diagnostic("runtime.audio_replay_order",
                       "Recorded audio boundary does not match the active replay operation")};
    };
    if (!m_audio_replay_active || input.ordinal != m_audio_boundary_replay_position ||
        input.outcome > core::AudioBoundaryOutcome::Terminated)
        return mismatch();
    const auto found = std::ranges::find_if(
        m_audio_replay_lineage, [&](const auto& entry) { return entry.key == input.operation; });
    if (found == m_audio_replay_lineage.end())
        return mismatch();
    const auto id = found->operation;
    const bool terminated = input.outcome == core::AudioBoundaryOutcome::Terminated;
    if (terminated != !input.operation.completion_kind)
        return mismatch();
    if (!terminated && (!m_pending_audio || m_pending_audio->id != id ||
                        !m_pending_audio->completion_owner || !m_pending_audio->completion))
        return mismatch();
    auto settled = m_presentation.settle_audio_replay(id, input.outcome);
    if (!settled)
        return std::move(settled).error();
    m_audio_replay_lineage.erase(found);
    ++m_audio_boundary_replay_position;
    if (terminated) {
        std::erase_if(m_scene_event_audio_operations,
                      [&](const auto& operation) { return operation.operation == id; });
        return {};
    }
    const auto owner = *m_pending_audio->completion_owner;
    const auto completion = *m_pending_audio->completion;
    return complete_audio(id, owner, completion,
                          input.outcome == core::AudioBoundaryOutcome::Cancelled);
}

std::span<const core::AudioOperationId> RuntimeSession::Impl::current_line_voice_operations() const
{
    const auto& blocker = m_kernel->state().blocker();
    const auto* wait = blocker ? std::get_if<core::InputFlowBlocker>(&*blocker) : nullptr;
    if (!wait || m_line_voice_wait != wait->handle)
        return {};
    return m_line_voice_operations;
}
core::Diagnostics
RuntimeSession::Impl::complete_audio(core::AudioOperationId operation,
                                     const core::FlowFrameId& owner,
                                     const core::AudioCompletionHandle& completion, bool cancel)
{
    if (!m_pending_audio || m_pending_audio->id != operation || !m_pending_audio->completion ||
        !m_pending_audio->completion_owner || *m_pending_audio->completion_owner != owner ||
        *m_pending_audio->completion != completion)
        return {diagnostic("runtime.stale_audio_completion",
                           "Audio completion does not match the pending operation")};
    std::erase_if(m_scene_event_audio_operations, [&](const SceneEventAudioOperation& candidate) {
        return candidate.operation == operation;
    });
    if (m_dialogue_audio_wait) {
        const auto* flow = std::get_if<core::AudioFlowBlockerHandle>(&completion);
        if (flow && m_dialogue_audio_wait->frame == owner &&
            m_dialogue_audio_wait->completion == *flow) {
            const auto wait = *m_dialogue_audio_wait;
            m_pending_audio.reset();
            m_dialogue_audio_wait.reset();
            record_structural_mutation();
            if (cancel)
                return {};
            return advance_dialogue_reveal(
                core::AdvanceDialogueRevealInput{wait.frame, wait.dialogue, wait.segment,
                                                 wait.target_progress, wait.skipping, wait.page});
        }
    }
    m_pending_audio.reset();
    core::Diagnostics diagnostics;
    std::visit(
        [&](const auto& handle) {
            using T = std::decay_t<decltype(handle)>;
            if constexpr (std::is_same_v<T, core::AudioFlowBlockerHandle>) {
                auto result = cancel
                                  ? m_kernel->cancel(owner, core::AnyFlowBlockerHandle{handle})
                                  : m_kernel->complete(owner, core::AnyFlowBlockerHandle{handle});
                if (!result)
                    diagnostics = std::move(result).error();
            } else if (cancel) {
                auto result = m_kernel->cancel_script(owner, handle);
                if (!result)
                    diagnostics = as_diagnostics(RuntimeExecutionError{result.error()});
            } else {
                auto result = m_kernel->resume_script(owner, handle);
                if (!result)
                    diagnostics = as_diagnostics(RuntimeExecutionError{result.error()});
            }
        },
        completion);
    if (!diagnostics.empty())
        return diagnostics;
    record_structural_mutation();
    return {};
}

} // namespace noveltea::runtime
