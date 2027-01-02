#include "host/game_host.hpp"
#include "host/stage_controller_host.hpp"

#include "noveltea/boundary/running_game_loader.hpp"
#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/dialogue_cues.hpp"
#include "noveltea/core/player_bootstrap.hpp"
#include "noveltea/core/prepared_speech.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "noveltea/script/script_runtime.hpp"
#include "noveltea/world_transition.hpp"

#include <algorithm>
#include <iterator>
#include <set>
#include <utility>
#include <variant>

namespace noveltea::host {
namespace {

core::Diagnostics one(core::Diagnostic diagnostic) { return {std::move(diagnostic)}; }

HostGeneration host_generation(GameSessionGeneration generation)
{
    return *HostGeneration::from_number(generation.number());
}

bool is_start_input(const core::RuntimeInputMessage& input) noexcept
{
    return input.holds<core::StartRuntimeInput>();
}

bool is_stop_input(const core::RuntimeInputMessage& input) noexcept
{
    return input.holds<core::StopRuntimeInput>();
}

bool is_rollback_request(const core::RuntimeInputMessage& input) noexcept
{
    return input.holds<core::RollbackInput>() || input.holds<core::RollforwardInput>() ||
           input.holds<core::TextLogJumpInput>();
}

bool replaces_runtime_generation(const core::RuntimeInputMessage& input) noexcept
{
    return input.holds<core::ResetRuntimeInput>() || input.holds<core::LoadRuntimeInput>() ||
           is_rollback_request(input);
}

runtime::RuntimeDispatchResult failed_runtime_replacement(core::Diagnostics diagnostics)
{
    runtime::RuntimeDispatchResult result;
    result.disposition = runtime::RuntimeInputDisposition::Failed;
    result.diagnostics = std::move(diagnostics);
    return result;
}

class CandidateScriptDebugBuffer final {
public:
    CandidateScriptDebugBuffer(
        const std::function<void(const script::ScriptDebugMessage&)>& committed_sink,
        const std::function<void(const script::ScriptDebugMessage&)>& candidate_sink)
        : m_committed_sink(committed_sink), m_candidate_sink(candidate_sink)
    {
    }

    ~CandidateScriptDebugBuffer()
    {
        if (!m_released)
            flush(m_candidate_sink);
    }

    [[nodiscard]] std::function<void(const script::ScriptDebugMessage&)> sink()
    {
        return [this](const script::ScriptDebugMessage& message) { m_messages.push_back(message); };
    }

    void commit()
    {
        flush(m_committed_sink);
        m_released = true;
    }

    void release_to(std::vector<script::ScriptDebugMessage>& destination)
    {
        destination.insert(destination.end(), std::make_move_iterator(m_messages.begin()),
                           std::make_move_iterator(m_messages.end()));
        m_messages.clear();
        m_released = true;
    }

private:
    void flush(const std::function<void(const script::ScriptDebugMessage&)>& sink)
    {
        if (sink) {
            for (const auto& message : m_messages)
                sink(message);
        }
        m_messages.clear();
    }

    const std::function<void(const script::ScriptDebugMessage&)>& m_committed_sink;
    const std::function<void(const script::ScriptDebugMessage&)>& m_candidate_sink;
    std::vector<script::ScriptDebugMessage> m_messages;
    bool m_released = false;
};

class CandidateProjectAssetContext final : public runtime::ScriptSourcePort {
public:
    CandidateProjectAssetContext(const assets::AssetManager& live_assets,
                                 const assets::AssetManager::NamespaceMounts& project_mounts)
        : m_live_assets(live_assets)
    {
        for (const auto& source : project_mounts)
            m_candidate_assets.mount("project", source);
    }

    [[nodiscard]] core::Result<std::string, runtime::ScriptSourceError>
    read_script_source(std::string_view logical_path) const override
    {
        const bool project_path = logical_path.find(":/") == std::string_view::npos ||
                                  logical_path.starts_with("project:/");
        return project_path ? m_candidate_assets.read_script_source(logical_path)
                            : m_live_assets.read_script_source(logical_path);
    }

    [[nodiscard]] core::Result<core::PersistableValue, std::string>
    read_data_asset(std::string_view logical_path) const override
    {
        const bool project_path = logical_path.find(":/") == std::string_view::npos ||
                                  logical_path.starts_with("project:/");
        return project_path ? m_candidate_assets.read_data_asset(logical_path)
                            : m_live_assets.read_data_asset(logical_path);
    }

    [[nodiscard]] const assets::AssetManager& project_assets() const noexcept
    {
        return m_candidate_assets;
    }

private:
    const assets::AssetManager& m_live_assets;
    assets::AssetManager m_candidate_assets;
};

} // namespace

class GameHost::RunningGamePresentationPort final : public runtime::PresentationRuntimePort {
public:
    explicit RunningGamePresentationPort(GameHost& host) noexcept : m_host(host) {}
    [[nodiscard]] core::DropMaskLookup
    drop_masks(const core::StageSnapshot& snapshot) const override
    {
        return m_delegate ? m_delegate->drop_masks(snapshot) : core::DropMaskLookup{};
    }
    [[nodiscard]] core::ModelPoseInputMap
    model_pose_inputs(const core::StageSnapshot& snapshot) const override
    {
        return m_delegate ? m_delegate->model_pose_inputs(snapshot) : core::ModelPoseInputMap{};
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconcile_snapshot(const core::RuntimePresentationSnapshot& snapshot) override
    {
        m_snapshot = snapshot;
        m_staged_snapshot_operation.reset();
        if (!m_delegate)
            return core::Result<void, core::Diagnostics>::success();
        return m_delegate->reconcile_snapshot(snapshot);
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconcile_operation_snapshot(const core::RuntimePresentationSnapshot& snapshot,
                                 core::PresentationOperationId operation) override
    {
        // The first untimed Room entry in a completely detached startup/reset
        // candidate is already inside the host's load transaction. Finish its
        // lifecycle in that isolated session so stopped/title loads don't
        // cancel the initial entry. The complete candidate snapshot still
        // undergoes the host's mandatory asset admission before live use.
        const bool isolated_initial_room =
            !m_delegate && !m_snapshot && snapshot.current_room && snapshot.revision.number() == 1;
        m_snapshot = snapshot;
        if (!m_delegate) {
            m_staged_snapshot_operation =
                isolated_initial_room ? std::nullopt : std::optional{operation};
            return core::Result<void, core::Diagnostics>::success();
        }
        return m_delegate->reconcile_operation_snapshot(snapshot, operation);
    }

    [[nodiscard]] core::Result<runtime::PresentationAcceptance, core::Diagnostics>
    accept(const core::PresentationOperation& operation) override
    {
        if (m_delegate)
            return m_delegate->accept(operation);
        m_operations.emplace_back(operation);
        return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::success({true});
    }

    [[nodiscard]] core::Result<runtime::PresentationAcceptance, core::Diagnostics>
    accept_group(std::span<const core::PresentationOperation> operations) override
    {
        if (m_delegate)
            return m_delegate->accept_group(operations);
        for (const auto& operation : operations)
            m_operations.emplace_back(operation);
        return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::success({true});
    }

    [[nodiscard]] core::Result<runtime::PresentationAcceptance, core::Diagnostics>
    accept(const core::AudioOperation& operation) override
    {
        if (m_delegate)
            return m_delegate->accept(operation);
        m_operations.emplace_back(operation);
        return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::success({true});
    }

    [[nodiscard]] core::Result<std::size_t, core::Diagnostics>
    seek_audio(const core::AudioSeekOperation& operation) override
    {
        if (m_delegate)
            return m_delegate->seek_audio(operation);
        using Result = core::Result<std::size_t, core::Diagnostics>;
        std::size_t matched = 0;
        if (const auto* target =
                std::get_if<core::AudioPurposeOperationTarget>(&operation.target)) {
            for (auto& staged : m_operations) {
                auto* audio = std::get_if<core::AudioOperation>(&staged);
                if (!audio || audio->purpose != target->purpose ||
                    audio->audio_owner != target->owner)
                    continue;
                if (audio->action == core::compiled::AudioAction::Play ||
                    audio->action == core::compiled::AudioAction::FadeIn) {
                    audio->start_ms = operation.time_ms;
                    ++matched;
                }
            }
            return Result::success(matched);
        }
        return Result::failure(
            {{.code = "audio.seek_unavailable",
              .message = "Desired audio has not been admitted to live presentation"}});
    }

    void set_audio_replay(bool active) override
    {
        m_audio_replay = active;
        if (m_delegate)
            m_delegate->set_audio_replay(active);
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    settle_audio_replay(core::AudioOperationId operation,
                        core::AudioBoundaryOutcome outcome) override
    {
        return m_delegate ? m_delegate->settle_audio_replay(operation, outcome)
                          : core::Result<void, core::Diagnostics>::failure(
                                {{.code = "runtime.audio_replay_order",
                                  .message = "Replay audio presentation has not been admitted"}});
    }

    void inject_stage_impulse(const core::StageNodeKey& key,
                              const core::StageImpulse& impulse) override
    {
        // A Scene can cue a Stage that it mounts in the same dispatch, so wait for its publication.
        if (m_stage_impulses.size() < 4096)
            m_stage_impulses.emplace_back(key, impulse);
    }

    void trigger_particle_burst(const core::StageNodeKey& key, std::uint32_t count) override
    {
        if (m_particle_bursts.size() < 4096)
            m_particle_bursts.emplace_back(key, count);
    }

    [[nodiscard]] const core::PresentationCheckpointStatus&
    checkpoint_status() const noexcept override
    {
        return m_delegate ? m_delegate->checkpoint_status() : m_staged_checkpoint_status;
    }

    [[nodiscard]] std::optional<core::PresentationOperationId>
    superseded_active_text_operation(core::InputFlowBlockerHandle line_wait) const noexcept override
    {
        return m_delegate ? m_delegate->superseded_active_text_operation(line_wait) : std::nullopt;
    }

    [[nodiscard]] bool
    presentation_operation_active(core::PresentationOperationId operation) const noexcept override
    {
        return m_delegate ? m_delegate->presentation_operation_active(operation)
                          : operation_staged(operation);
    }
    [[nodiscard]] core::Result<StageMotionPosition, core::Diagnostics>
    stage_playback(const core::StageNodeKey& key, core::StageOccurrenceId occurrence,
                   const PlaybackIdentity* expected, const StageMotionControl* control) override
    {
        return m_delegate
                   ? m_delegate->stage_playback(key, occurrence, expected, control)
                   : PresentationRuntimePort::stage_playback(key, occurrence, expected, control);
    }
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_playback(const core::CinematicPlaybackFilter& filter,
                       const PlaybackIdentity* expected, const StageMotionControl* control) override
    {
        if (m_delegate)
            return m_delegate->cinematic_playback(filter, expected, control);
        if (filter.operation && operation_staged(*filter.operation))
            return core::Result<core::CinematicPlaybackStatus, core::Diagnostics>::failure(
                one({.code = "playback.unpublished",
                     .message = "Cinematic playback operation is pending presentation delivery."}));
        return PresentationRuntimePort::cinematic_playback(filter, expected, control);
    }
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_audio_control(core::PresentationOperationId operation,
                            const PlaybackIdentity* expected, std::optional<float> volume,
                            std::optional<bool> muted) override
    {
        return m_delegate ? m_delegate->cinematic_audio_control(operation, expected, volume, muted)
                          : PresentationRuntimePort::cinematic_audio_control(operation, expected,
                                                                             volume, muted);
    }
    [[nodiscard]] std::vector<core::CinematicPlaybackTerminal> take_cinematic_terminals() override
    {
        return m_delegate ? m_delegate->take_cinematic_terminals()
                          : std::vector<core::CinematicPlaybackTerminal>{};
    }
    void detach_operation_completion(core::PresentationOperationId operation) noexcept override
    {
        if (m_delegate)
            m_delegate->detach_operation_completion(operation);
    }
    void skip_presentation_operation(core::PresentationOperationId operation) noexcept override
    {
        if (m_delegate)
            m_delegate->skip_presentation_operation(operation);
    }
    [[nodiscard]] bool composition_signal_deliveries_pending() const noexcept override
    {
        return m_delegate && m_delegate->composition_signal_deliveries_pending();
    }
    [[nodiscard]] bool
    consume_composition_marker(const core::CompositionSignalInput& input) override
    {
        return m_delegate && m_delegate->consume_composition_marker(input);
    }

    [[nodiscard]] bool
    operation_publication_pending(core::PresentationOperationId operation) const noexcept override
    {
        return m_delegate ? m_delegate->operation_publication_pending(operation)
                          : (m_staged_snapshot_operation == operation);
    }

    [[nodiscard]] std::optional<core::PresentationOperationId>
    staged_snapshot_operation() const noexcept
    {
        return m_staged_snapshot_operation;
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor(std::string name) override
    {
        if (m_active) {
            auto applied = m_host.m_dependencies.runtime_ui.set_gameplay_cursor(name);
            if (!applied)
                return applied;
        }
        m_staged_cursor = CursorName{std::move(name)};
        return core::Result<void, core::Diagnostics>::success();
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor_image(core::AssetId asset, std::optional<std::uint32_t> hotspot_x,
                              std::optional<std::uint32_t> hotspot_y) override
    {
        if (m_active) {
            auto applied = m_host.m_dependencies.runtime_ui.set_gameplay_cursor_image(
                asset, hotspot_x, hotspot_y);
            if (!applied)
                return applied;
        }
        m_staged_cursor = CursorImage{std::move(asset), hotspot_x, hotspot_y};
        return core::Result<void, core::Diagnostics>::success();
    }

    [[nodiscard]] core::Result<void, core::Diagnostics> clear_gameplay_cursor() override
    {
        m_staged_cursor.reset();
        if (m_active)
            m_host.m_dependencies.runtime_ui.clear_gameplay_cursor();
        return core::Result<void, core::Diagnostics>::success();
    }

    void terminate(core::PresentationCancellationReason reason) override
    {
        m_operations.clear();
        m_stage_impulses.clear();
        m_particle_bursts.clear();
        m_staged_cursor.reset();
        if (m_active)
            m_host.m_dependencies.runtime_ui.clear_gameplay_cursor();
        m_active = false;
        if (m_delegate)
            m_delegate->terminate(reason);
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    activate(runtime::PresentationRuntimePort& delegate)
    {
        m_delegate = &delegate;
        m_delegate->set_audio_replay(m_audio_replay);
        if (m_snapshot) {
            auto reconciled = m_staged_snapshot_operation
                                  ? m_delegate->reconcile_operation_snapshot(
                                        *m_snapshot, *m_staged_snapshot_operation)
                                  : m_delegate->reconcile_snapshot(*m_snapshot);
            if (!reconciled) {
                m_delegate = nullptr;
                return reconciled;
            }
        }
        for (const auto& operation : m_operations) {
            auto accepted =
                std::visit([&](const auto& value) { return m_delegate->accept(value); }, operation);
            if (!accepted || !accepted.value_if()->accepted) {
                auto diagnostics = accepted ? one({.code = "host.game_load_presentation_rejected",
                                                   .message = "Prepared presentation operation was "
                                                              "rejected during activation"})
                                            : std::move(accepted).error();
                m_delegate = nullptr;
                return core::Result<void, core::Diagnostics>::failure(std::move(diagnostics));
            }
        }
        m_operations.clear();
        m_staged_snapshot_operation.reset();
        m_host.m_dependencies.runtime_ui.clear_gameplay_cursor();
        m_active = true;
        if (m_staged_cursor) {
            auto applied = std::visit(
                [this](auto& cursor) -> core::Result<void, core::Diagnostics> {
                    using T = std::decay_t<decltype(cursor)>;
                    if constexpr (std::is_same_v<T, CursorName>)
                        return m_host.m_dependencies.runtime_ui.set_gameplay_cursor(cursor.name);
                    else
                        return m_host.m_dependencies.runtime_ui.set_gameplay_cursor_image(
                            cursor.asset, cursor.hotspot_x, cursor.hotspot_y);
                },
                *m_staged_cursor);
            if (!applied) {
                m_active = false;
                m_delegate = nullptr;
                return applied;
            }
        }
        return core::Result<void, core::Diagnostics>::success();
    }

    void flush_stage_impulses()
    {
        auto impulses = std::exchange(m_stage_impulses, {});
        auto bursts = std::exchange(m_particle_bursts, {});
        if (m_delegate && m_host.m_running_game &&
            !m_host.m_running_game->session().controller_replay_active()) {
            for (const auto& [key, impulse] : impulses)
                m_delegate->inject_stage_impulse(key, impulse);
            for (const auto& [key, count] : bursts)
                m_delegate->trigger_particle_burst(key, count);
        }
    }

    void detach() noexcept
    {
        m_delegate = nullptr;
        m_active = false;
    }

    // A fresh stopped Title session has not submitted any presentation work.
    void attach_empty(runtime::PresentationRuntimePort& delegate) noexcept
    {
        m_delegate = &delegate;
        m_delegate->set_audio_replay(m_audio_replay);
        m_active = true;
    }

    void restore_snapshot(const core::RuntimePresentationSnapshot& snapshot)
    {
        m_snapshot = snapshot;
        m_staged_snapshot_operation.reset();
    }

private:
    struct CursorName {
        std::string name;
    };
    struct CursorImage {
        core::AssetId asset;
        std::optional<std::uint32_t> hotspot_x;
        std::optional<std::uint32_t> hotspot_y;
    };
    std::vector<std::pair<core::StageNodeKey, core::StageImpulse>> m_stage_impulses;
    std::vector<std::pair<core::StageNodeKey, std::uint32_t>> m_particle_bursts;
    using StagedCursor = std::variant<CursorName, CursorImage>;
    using StagedOperation = std::variant<core::PresentationOperation, core::AudioOperation>;

    [[nodiscard]] bool operation_staged(core::PresentationOperationId operation) const noexcept
    {
        return std::ranges::any_of(m_operations, [&](const StagedOperation& staged) {
            const auto* presentation = std::get_if<core::PresentationOperation>(&staged);
            return presentation && presentation->visit([&](const auto& value) {
                return value.common.id == operation;
            });
        });
    }

    GameHost& m_host;
    runtime::PresentationRuntimePort* m_delegate = nullptr;
    std::optional<core::RuntimePresentationSnapshot> m_snapshot;
    std::vector<StagedOperation> m_operations;
    std::optional<core::PresentationOperationId> m_staged_snapshot_operation;
    std::optional<StagedCursor> m_staged_cursor;
    bool m_active = false;
    bool m_audio_replay = false;
    core::PresentationCheckpointStatus m_staged_checkpoint_status{
        core::CheckpointStatusRevision::from_number(1), {}, std::nullopt};
};

struct GameHost::PendingRuntimeReplacement {
    std::unique_ptr<script::ScriptRuntime> previous_scripts;
    std::unique_ptr<RunningGamePresentationPort> previous_presentation;
    std::unique_ptr<runtime::RuntimeSessionCandidate> previous_session;
    std::unique_ptr<StageControllerHost> previous_controllers;
    runtime::RuntimeDispatchResult result;
    std::vector<script::ScriptDebugMessage> debug;
    std::vector<PendingGameHostInput> previous_inputs;
    std::vector<core::RuntimeInputMessage> candidate_inputs;
    bool previous_show_title = false;
    std::optional<LoadedGameLifecycleState> admitted_lifecycle;
    std::optional<core::PresentationOperationId> staged_operation;
};

class GameHost::RuntimeUiInputAdapter final : public RuntimeUiInputSink {
public:
    RuntimeUiInputAdapter(GameHost& host, GameSessionGeneration generation) noexcept
        : m_host(host), m_generation(generation)
    {
    }

    [[nodiscard]] bool submit_gameplay_input(core::RuntimeInputMessage input) override
    {
        // Pointer refresh and playback callbacks without an outer SDL capture
        // cannot replace documents inside the RmlUi context traversal.
        if (input.holds<core::LayoutProfileEventInput>() || is_rollback_request(input)) {
            if (!m_host.accepts(m_generation))
                return false;
            m_host.enqueue_runtime_input(m_generation, m_host.backend_generation(),
                                         std::move(input));
            return true;
        }
        return m_host.submit_runtime_input(m_generation, std::move(input)).accepted();
    }

    [[nodiscard]] bool submit_shell_command(core::RuntimeShellCommand command) override
    {
        return m_host.submit_runtime_ui_shell_command(m_generation, std::move(command));
    }

    [[nodiscard]] bool dispatch_layout_event(core::MountedLayoutOwner owner,
                                             const std::function<bool()>& dispatch) override
    {
        return m_host.dispatch_runtime_ui_layout_event(m_generation, owner, dispatch);
    }
    [[nodiscard]] bool dispatch_captured_layout_event(core::MountedLayoutOwner owner,
                                                      const std::function<bool()>& dispatch,
                                                      RuntimeUiLayoutEventCapture& capture) override
    {
        return m_host.dispatch_runtime_ui_layout_event(m_generation, owner, dispatch, &capture);
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    submit_stage_event(core::LayoutMountOccurrenceId sender, std::string name,
                       core::PersistableValue payload) override
    {
        return m_host.submit_stage_event(m_generation, sender, std::move(name), std::move(payload));
    }

private:
    GameHost& m_host;
    GameSessionGeneration m_generation;
};

GameHost::GameHost(Dependencies dependencies) noexcept
    : m_dependencies(dependencies), m_save_slots(&dependencies.save_slots),
      m_fallback_save_slots(&dependencies.save_slots),
      m_runtime_audio_adapter(dependencies.audio, m_project_audio_assets,
                              dependencies.content_assets),
      m_cinematic_host(dependencies.content_assets, dependencies.audio, m_runtime_audio_adapter,
                       [this]() -> CinematicVideoPlaybackHost::PackageContext {
                           if (!m_running_game)
                               return {};
                           const auto& voice = m_runtime_user_settings.preferences().voice_locale;
                           return {&m_running_game->package(), m_running_game->runtime_locale(),
                                   voice ? std::optional<std::string_view>{*voice} : std::nullopt};
                       }),
      m_runtime_presentation(m_runtime_audio_adapter),
      m_system_layouts(dependencies.system_layout_host)
{
    m_runtime_presentation.bind_world_transition_backend(dependencies.world_transitions);
    m_runtime_presentation.bind_cinematic_video_host(&m_cinematic_host);
    m_dependencies.runtime_ui.bind_speech_blip_host(ActiveTextSpeechBlipHost{
        .line_voice_active =
            [this](const std::optional<core::CharacterId>& speaker,
                   const std::optional<core::PresentationOwner>& owner) {
                return m_runtime_audio_adapter.has_active_line_voice(speaker, owner);
            },
        .play_blip =
            [this](const core::AssetId& asset, float gain, float pitch) {
                return m_runtime_audio_adapter.play_speech_blip(asset, gain, pitch);
            }});
    m_dependencies.runtime_ui.bind_line_voice_source([this] {
        // The player's setting only unpaces the text. Expressions keep following the Voice.
        const bool sync_text = m_runtime_user_settings.preferences().sync_text_to_voice;
        return core::LineVoiceFrame{.replay = m_running_game &&
                                              m_running_game->session().audio_replay_active(),
                                    .position = sync_text ? line_voice_position() : std::nullopt};
    });
}

GameHost::~GameHost() { shutdown(); }

void GameHost::set_runtime_user_settings(core::RuntimeUserSettings settings) noexcept
{
    const bool audio_locale_changed =
        m_runtime_user_settings.preferences().voice_locale != settings.preferences().voice_locale ||
        m_runtime_user_settings.preferences().text_locale != settings.preferences().text_locale;
    m_runtime_user_settings = std::move(settings);
    const auto& preferences = m_runtime_user_settings.preferences();
    const auto& volumes = preferences.volumes;
    auto& audio = m_dependencies.audio;
    audio.set_bus_volume(AudioBus::Master, static_cast<float>(volumes.master));
    audio.set_bus_volume(AudioBus::Music, static_cast<float>(volumes.music));
    audio.set_bus_volume(AudioBus::Ambience, static_cast<float>(volumes.ambience));
    audio.set_bus_volume(AudioBus::Voice, static_cast<float>(volumes.voice));
    audio.set_bus_volume(AudioBus::Sfx, static_cast<float>(volumes.sfx));
    audio.set_bus_volume(AudioBus::UiSound, static_cast<float>(volumes.sfx));
    if (audio_locale_changed && m_running_game) {
        m_project_audio_assets.install(m_running_game->package().project(),
                                       m_running_game->runtime_locale(), preferences.voice_locale);
        m_project_audio_assets.install_videos(m_running_game->package().project(),
                                              m_running_game->package().prepared_media(),
                                              m_running_game->runtime_locale());
    }
}

core::Result<void, core::Diagnostics>
GameHost::persist_runtime_user_settings(const core::RuntimeUserSettings& settings)
{
    if (m_profile_repository) {
        auto saved = m_profile_repository->save_settings(settings);
        if (!saved)
            return saved;
    }
    set_runtime_user_settings(settings);
    return core::Result<void, core::Diagnostics>::success();
}

std::optional<core::CheckpointThumbnailCaptureRequest>
GameHost::pending_checkpoint_thumbnail_capture() const noexcept
{
    if (!m_running_game)
        return std::nullopt;
    return m_running_game->session().pending_checkpoint_thumbnail_capture();
}

core::Result<void, core::Diagnostics>
GameHost::attach_checkpoint_thumbnail(const core::CheckpointThumbnailCaptureRequest& request,
                                      core::SaveCheckpointThumbnail thumbnail)
{
    if (!m_running_game) {
        return core::Result<void, core::Diagnostics>::failure(
            one({.code = "host.checkpoint_thumbnail_runtime_unavailable",
                 .message = "Checkpoint thumbnail completion has no active running game."}));
    }
    return m_running_game->session().attach_checkpoint_thumbnail(request, std::move(thumbnail));
}

bool GameHost::discard_checkpoint_thumbnail_capture(
    const core::CheckpointThumbnailCaptureRequest& request) noexcept
{
    return m_running_game &&
           m_running_game->session().discard_checkpoint_thumbnail_capture(request);
}

void GameHost::replace_running_game(std::unique_ptr<runtime::RunningGame> running_game) noexcept
{
    m_runtime_presentation.finish_replacement(false);
    m_pending_runtime_replacement.reset();
    detach_runtime_bindings();
    m_runtime_presentation.terminate(core::PresentationCancellationReason::OwnerEnded);
    m_running_game.reset();
    m_project_scripts.reset();
    m_running_game_presentation_port.reset();
    clear_loaded_game_state();
    m_running_game = std::move(running_game);
    if (m_running_game) {
        m_running_game->session().bind_profile_host_admission();
        m_runtime_audio_adapter.set_mix_settings(
            m_running_game->package().project().settings().audio);
    }
    advance_session_generation();
    advance_backend_generation();
    bind_runtime_ui_input_sink();
    m_shutdown = false;
    m_lifecycle_state =
        m_running_game ? LoadedGameLifecycleState::Loaded : LoadedGameLifecycleState::Empty;
}

void GameHost::release_running_game() noexcept
{
    if (!m_running_game && m_lifecycle_state == LoadedGameLifecycleState::Empty)
        return;
    advance_session_generation();
    advance_backend_generation();
    detach_runtime_bindings();
    m_runtime_presentation.finish_replacement(false);
    m_runtime_presentation.terminate(core::PresentationCancellationReason::OwnerEnded);
    m_pending_runtime_replacement.reset();
    m_running_game.reset();
    m_project_scripts.reset();
    m_running_game_presentation_port.reset();
    clear_loaded_game_state();
    if (m_profile_repository) {
        auto flushed = m_profile_repository->shutdown();
        if (!flushed)
            retain_runtime_diagnostics(HostFrameStage::AdvanceRuntime, flushed.error());
        m_profile_repository.reset();
        m_save_slots = m_fallback_save_slots;
    }
    m_preview_save_slots.reset();
    m_save_slots = m_fallback_save_slots;
    m_lifecycle_state = LoadedGameLifecycleState::Empty;
}

core::Result<void, core::Diagnostics>
GameHost::load_compiled_project(GameHostLoadRequest request, const GameHostLoadHooks& hooks)
{
    return load_compiled_project(std::move(request), {}, hooks);
}

core::Result<void, core::Diagnostics>
GameHost::load_compiled_project(GameHostLoadRequest request,
                                std::shared_ptr<assets::ZipAssetSource> runtime_package_source,
                                const GameHostLoadHooks& hooks)
{
    if (m_dispatch_active || m_pending_runtime_replacement) {
        return core::Result<void, core::Diagnostics>::failure(
            one({.code = "host.game_load_during_dispatch",
                 .message = "Project load cannot replace a running game during runtime dispatch"}));
    }
    if (m_backend_reset_active) {
        return core::Result<void, core::Diagnostics>::failure(
            one({.code = "host.game_load_during_backend_reset",
                 .message = "Project load cannot replace a running game during backend reset"}));
    }

    const auto supported = core::player_compiled_features();
    const std::set<std::string> compiled_features(supported.begin(), supported.end());
    const bool explicit_locale = !request.runtime_locale.empty();
    auto resolved = runtime_package_source
                        ? runtime::resolve_running_game_package_source(
                              runtime_package_source, request.logical_path,
                              std::move(request.runtime_locale), compiled_features)
                        : runtime::resolve_running_game_source(
                              m_dependencies.content_assets, request.logical_path,
                              std::move(request.runtime_locale), compiled_features,
                              request.allow_deferred_videos);
    if (!resolved)
        return core::Result<void, core::Diagnostics>::failure(std::move(resolved).error());

    auto source = std::move(*resolved.value_if());
    source.input.startup_context = request.startup_context;
    std::unique_ptr<core::PlayerProfileRepository> candidate_profile;
    core::Diagnostics profile_recovery;
    auto candidate_preview_saves =
        m_ephemeral_preview ? std::make_unique<core::TypedMemorySaveSlotStore>() : nullptr;
    auto* candidate_saves =
        candidate_preview_saves
            ? static_cast<core::TypedSaveSlotStore*>(candidate_preview_saves.get())
            : m_fallback_save_slots;
    if (m_profile_repository) {
        // Never read a predecessor's stale durable snapshot or abandon a pending write.
        auto flushed = m_profile_repository->retry_durable_flush();
        if (!flushed)
            return flushed;
    }
    if (m_profile_storage) {
        const auto& project = source.input.package.project();
        auto opened = core::PlayerProfileRepository::open(
            *m_profile_storage, project.profile_declarations(), project.settings().accessibility,
            profile_recovery, project.localization().default_locale, project.input_actions());
        if (!opened)
            return core::Result<void, core::Diagnostics>::failure(std::move(opened).error());
        candidate_profile =
            std::make_unique<core::PlayerProfileRepository>(std::move(*opened.value_if()));
        candidate_saves = &candidate_profile->save_slots();
        const auto& preferred_locale = candidate_profile->settings().preferences().text_locale;
        if (!explicit_locale && preferred_locale != source.input.runtime_locale &&
            std::ranges::any_of(project.localization().locales, [&](const auto& locale) {
                return locale.supported && locale.locale == preferred_locale;
            })) {
            // Indexed packages initially load only the negotiated catalog chain.
            // Resolve again before candidate creation so the saved locale and its
            // catalogs are present before scripts, fonts and assets are admitted.
            auto localized =
                runtime_package_source
                    ? runtime::resolve_running_game_package_source(
                          runtime_package_source, request.logical_path, preferred_locale,
                          compiled_features)
                    : runtime::resolve_running_game_source(
                          m_dependencies.content_assets, request.logical_path, preferred_locale,
                          compiled_features, request.allow_deferred_videos);
            if (!localized)
                return core::Result<void, core::Diagnostics>::failure(std::move(localized).error());
            source = std::move(localized).value();
            source.input.startup_context = request.startup_context;
        }
    }
    std::optional<CandidateProjectAssetContext> candidate_asset_context;
    const assets::AssetManager* candidate_project_assets = &m_dependencies.content_assets;
    if (source.replaces_project_namespace) {
        candidate_asset_context.emplace(m_dependencies.content_assets, source.project_mounts);
        candidate_project_assets = &candidate_asset_context->project_assets();
    }

    CandidateScriptDebugBuffer candidate_debug(m_dependencies.script_debug_sink,
                                               m_dependencies.candidate_script_debug_sink);
    auto candidate_scripts = std::make_unique<script::ScriptRuntime>();
    candidate_scripts->set_debug_sink(candidate_debug.sink());
    auto initialized_candidate_scripts =
        candidate_scripts->initialize({&m_dependencies.content_assets});
    if (!initialized_candidate_scripts) {
        return core::Result<void, core::Diagnostics>::failure(
            one({.code = "host.game_load_candidate_script_runtime_failed",
                 .message = initialized_candidate_scripts.error().message,
                 .source_path = initialized_candidate_scripts.error().chunk}));
    }
    candidate_scripts->set_startup_context(request.startup_context);
    std::optional<script::ScriptRuntime::ScopedSourceOverride> candidate_source_override;
    if (candidate_asset_context)
        candidate_source_override.emplace(
            candidate_scripts->override_sources(*candidate_asset_context));

    assets::AssetManager::NamespaceMounts previous_project_mounts;
    bool project_namespace_replaced = false;
    const auto restore_project_mounts = [&]() {
        if (project_namespace_replaced) {
            (void)m_dependencies.content_assets.replace_namespace(
                "project", std::move(previous_project_mounts));
            project_namespace_replaced = false;
        }
    };

    auto candidate_presentation = std::make_unique<RunningGamePresentationPort>(*this);
    auto loaded = runtime::load_running_game(
        std::move(source.input), *candidate_scripts, *candidate_scripts, *candidate_presentation,
        *candidate_saves,
        {.repository = candidate_profile.get(), .defer_publication = candidate_profile != nullptr});
    if (!loaded) {
        restore_project_mounts();
        return core::Result<void, core::Diagnostics>::failure(std::move(loaded).error());
    }

    auto candidate = std::move(*loaded.value_if());
    std::optional<core::RuntimePresentationSnapshot> candidate_presentation_predecessor;
    // Candidate and rollback publications coexist during an atomic load. Keep the large candidate
    // publication off-stack so the transaction does not reserve both objects in one Web frame.
    auto candidate_publication = std::make_unique<std::optional<runtime::RuntimePublication>>();
    std::vector<runtime::RuntimeEvent> candidate_events;
    const auto dispatch_candidate =
        [&](core::RuntimeInputMessage input) -> core::Result<void, core::Diagnostics> {
        auto result = candidate->session().dispatch(input);
        candidate_presentation_predecessor = std::move(result.presentation_predecessor);
        if (result.publication)
            *candidate_publication = std::move(result.publication);
        candidate_events.insert(candidate_events.end(),
                                std::make_move_iterator(result.events.begin()),
                                std::make_move_iterator(result.events.end()));
        if (!result.diagnostics.empty())
            return core::Result<void, core::Diagnostics>::failure(std::move(result.diagnostics));
        if (result.disposition == runtime::RuntimeInputDisposition::Failed) {
            return core::Result<void, core::Diagnostics>::failure(
                one({.code = "host.game_load_runtime_start_failed",
                     .message = "Prepared running game rejected its initial runtime input"}));
        }
        return core::Result<void, core::Diagnostics>::success();
    };

    // Title is not a speculative playthrough. Advancing the entrypoint here
    // would consume gameplay effects and mandatory presentation work even
    // though the prepared Profile transaction is subsequently discarded.
    const bool title_only = request.load_title_screen && request.stop_runtime_after_load;
    auto started = [&]() -> core::Result<void, core::Diagnostics> {
        if (!title_only)
            return dispatch_candidate(core::RuntimeInputMessage{core::StartRuntimeInput{}});
        auto initial = candidate->session().publish_initial_state();
        if (!initial.diagnostics.empty() ||
            initial.disposition == runtime::RuntimeInputDisposition::Failed)
            return core::Result<void, core::Diagnostics>::failure(std::move(initial.diagnostics));
        candidate_presentation_predecessor = std::move(initial.presentation_predecessor);
        *candidate_publication = std::move(initial.publication);
        candidate_events = std::move(initial.events);
        return core::Result<void, core::Diagnostics>::success();
    }();
    if (!started) {
        candidate.reset();
        candidate_presentation.reset();
        restore_project_mounts();
        return started;
    }
    if (request.stop_runtime_after_load && !title_only) {
        auto stopped = dispatch_candidate(core::RuntimeInputMessage{core::StopRuntimeInput{}});
        if (!stopped) {
            candidate.reset();
            candidate_presentation.reset();
            restore_project_mounts();
            return stopped;
        }
        // The title's prepared, stopped runtime is not an accepted playthrough.
        if (candidate_profile)
            (void)candidate->session().settle_profile_host_transaction(false);
    }
    if (!*candidate_publication) {
        candidate.reset();
        candidate_presentation.reset();
        restore_project_mounts();
        return core::Result<void, core::Diagnostics>::failure(
            one({.code = "host.game_load_initial_publication_missing",
                 .message = "Prepared running game did not produce an initial publication"}));
    }

    if (hooks.prepare_candidate) {
        auto prepared =
            hooks.prepare_candidate(*candidate, **candidate_publication, *candidate_project_assets);
        if (!prepared) {
            candidate.reset();
            candidate_presentation.reset();
            restore_project_mounts();
            return prepared;
        }
    }

    // Candidate decode, Lua certification, startup dispatch, and host-side validation above run
    // against an isolated project source. Only now, once the candidate is known to be viable, does
    // the live namespace generation advance. The ScriptRuntime continues to reference the normal
    // live AssetManager after the candidate mounts are installed.
    if (source.replaces_project_namespace) {
        previous_project_mounts = m_dependencies.content_assets.replace_namespace(
            "project", std::move(source.project_mounts));
        project_namespace_replaced = true;
        candidate_source_override.reset();
    }

    const bool previous_show_title = !m_system_layouts.game_active();
    const auto previous_lifecycle_state = m_lifecycle_state;
    auto previous_compiled_project_path = std::move(m_compiled_project_path);
    auto previous_pending_runtime_inputs = std::move(m_pending_runtime_inputs);
    // Keep the rollback publication off the WebAssembly stack. RuntimePublication is large enough
    // that retaining both the candidate and previous publication inline materially inflates this
    // transaction's frame.
    auto previous_runtime_publication =
        std::make_unique<std::optional<runtime::RuntimePublication>>(
            std::move(m_runtime_publication));
    auto previous_runtime_events = std::move(m_runtime_events);
    auto previous_runtime_observations = std::move(m_runtime_observations);
    auto previous_runtime_diagnostics = std::move(m_runtime_diagnostics);
    auto previous_runtime_diagnostic_records = std::move(m_runtime_diagnostic_records);

    detach_runtime_bindings();
    if (hooks.detach_current_resources)
        hooks.detach_current_resources();
    if (m_running_game_presentation_port)
        m_running_game_presentation_port->detach();
    m_runtime_presentation.terminate(core::PresentationCancellationReason::ProjectReload);

    auto previous_game = std::move(m_running_game);
    auto previous_profile = std::move(m_profile_repository);
    auto previous_preview_saves = std::move(m_preview_save_slots);
    auto* previous_saves = m_save_slots;
    const auto previous_settings = m_runtime_user_settings;
    auto previous_scripts = std::move(m_project_scripts);
    auto previous_presentation = std::move(m_running_game_presentation_port);
    clear_loaded_game_state();

    m_running_game = std::move(candidate);
    m_profile_repository = std::move(candidate_profile);
    m_preview_save_slots = std::move(candidate_preview_saves);
    m_save_slots = candidate_saves;
    if (m_ephemeral_preview)
        m_runtime_user_settings = core::RuntimeUserSettings::defaults();
    if (m_profile_repository)
        m_runtime_user_settings = m_profile_repository->settings();
    m_project_scripts = std::move(candidate_scripts);
    m_running_game_presentation_port = std::move(candidate_presentation);
    // The negotiated startup locale, not the settings object's construction
    // default, is the active text locale. Preserve preferences on rollback.
    auto preferences = m_runtime_user_settings.preferences();
    preferences.text_locale = m_running_game->runtime_locale();
    const auto& localization = m_running_game->package().project().localization();
    if (preferences.voice_locale && !localization.supports_voice_locale(*preferences.voice_locale))
        preferences.voice_locale.reset();
    if (auto settings = m_runtime_user_settings.with_preferences(std::move(preferences)))
        set_runtime_user_settings(std::move(settings).value());
    m_runtime_audio_adapter.set_mix_settings(m_running_game->package().project().settings().audio);

    const auto rollback_to_previous = [&](core::Diagnostics diagnostics) {
        detach_runtime_bindings();
        if (m_running_game_presentation_port)
            m_running_game_presentation_port->detach();
        m_runtime_presentation.terminate(core::PresentationCancellationReason::OwnerEnded);

        auto failed_game = std::move(m_running_game);
        auto failed_scripts = std::move(m_project_scripts);
        auto failed_presentation = std::move(m_running_game_presentation_port);
        clear_loaded_game_state();
        failed_game.reset();
        failed_presentation.reset();
        failed_scripts.reset();
        m_profile_repository = std::move(previous_profile);
        m_preview_save_slots = std::move(previous_preview_saves);
        m_save_slots = previous_saves;
        m_runtime_user_settings = previous_settings;
        restore_project_mounts();

        m_running_game = std::move(previous_game);
        m_project_scripts = std::move(previous_scripts);
        m_running_game_presentation_port = std::move(previous_presentation);
        m_lifecycle_state = previous_lifecycle_state;
        m_compiled_project_path = std::move(previous_compiled_project_path);
        m_pending_runtime_inputs = std::move(previous_pending_runtime_inputs);
        m_runtime_publication = std::move(*previous_runtime_publication);
        m_runtime_events = std::move(previous_runtime_events);
        m_runtime_observations = std::move(previous_runtime_observations);
        m_runtime_diagnostics = std::move(previous_runtime_diagnostics);
        m_runtime_diagnostic_records = std::move(previous_runtime_diagnostic_records);
        set_runtime_user_settings(previous_settings);

        if (!m_running_game)
            return core::Result<void, core::Diagnostics>::failure(std::move(diagnostics));

        m_runtime_audio_adapter.set_mix_settings(
            m_running_game->package().project().settings().audio);
        m_project_audio_assets.install(m_running_game->package().project(),
                                       m_running_game->runtime_locale(),
                                       m_runtime_user_settings.preferences().voice_locale);
        m_project_audio_assets.install_videos(m_running_game->package().project(),
                                              m_running_game->package().prepared_media(),
                                              m_running_game->runtime_locale());
        m_dependencies.script_certifier.synchronize_project_data_assets(
            m_running_game->package().project());
        if (hooks.restore_previous_resources) {
            auto restored_resources = hooks.restore_previous_resources(*m_running_game);
            if (!restored_resources)
                core::append_diagnostics(diagnostics, std::move(restored_resources).error());
        }
        m_runtime_presentation.bind_presentation_id_allocator(
            [this]() { return m_running_game->session().allocate_presentation_operation_id(); });
        m_runtime_presentation.bind_audio_id_allocator(
            [this]() { return m_running_game->session().allocate_audio_operation_id(); });
        if (m_running_game_presentation_port) {
            auto restored = m_running_game_presentation_port->activate(m_runtime_presentation);
            if (!restored)
                core::append_diagnostics(diagnostics, std::move(restored).error());
        }
        auto rebound = attach_runtime_bindings(previous_show_title);
        if (!rebound)
            core::append_diagnostics(diagnostics, std::move(rebound).error());
        refresh_profile_projection();
        return core::Result<void, core::Diagnostics>::failure(std::move(diagnostics));
    };

    m_lifecycle_state = request.stop_runtime_after_load ? LoadedGameLifecycleState::Stopped
                                                        : LoadedGameLifecycleState::Running;
    m_compiled_project_path = request.logical_path;
    m_pending_runtime_publication.reset();
    m_pending_runtime_publication_events.clear();
    m_runtime_publication = **candidate_publication;
    m_runtime_events = std::move(candidate_events);
    m_runtime_observations = (*candidate_publication)->observations;
    m_project_audio_assets.install(m_running_game->package().project(),
                                   m_running_game->runtime_locale(),
                                   m_runtime_user_settings.preferences().voice_locale);
    m_project_audio_assets.install_videos(m_running_game->package().project(),
                                          m_running_game->package().prepared_media(),
                                          m_running_game->runtime_locale());
    m_dependencies.script_certifier.synchronize_project_data_assets(
        m_running_game->package().project());

    if (candidate_presentation_predecessor) {
        auto primed =
            m_runtime_presentation.prime_snapshot_backend(*candidate_presentation_predecessor);
        if (!primed)
            return rollback_to_previous(std::move(primed).error());
    }
    if (hooks.commit_candidate_resources) {
        auto committed = hooks.commit_candidate_resources(*m_running_game, **candidate_publication);
        if (!committed)
            return rollback_to_previous(std::move(committed).error());
    }
    m_runtime_presentation.bind_presentation_id_allocator(
        [this]() { return m_running_game->session().allocate_presentation_operation_id(); });
    m_runtime_presentation.bind_audio_id_allocator(
        [this]() { return m_running_game->session().allocate_audio_operation_id(); });

    const auto staged_operation = m_running_game_presentation_port->staged_snapshot_operation();
    auto activated = m_running_game_presentation_port->activate(m_runtime_presentation);
    if (!activated)
        return rollback_to_previous(std::move(activated).error());

    auto attached = attach_runtime_bindings(request.load_title_screen);
    if (!attached)
        return rollback_to_previous(std::move(attached).error());

    if (staged_operation &&
        !m_runtime_presentation.operation_publication_pending(*staged_operation)) {
        (void)m_running_game->session().settle_presentation_publication(*staged_operation, true);
    }

    m_running_game->session().bind_profile_host_admission();
    auto profile_diagnostics = m_running_game->session().settle_profile_host_transaction(true);
    for (auto& diagnostic : profile_recovery)
        diagnostic.severity = core::ErrorSeverity::Warning;
    core::append_diagnostics(profile_diagnostics, std::move(profile_recovery));
    if (!profile_diagnostics.empty())
        retain_runtime_diagnostics(HostFrameStage::AdvanceRuntime, profile_diagnostics);
    refresh_profile_projection();
    advance_session_generation();
    advance_backend_generation();
    m_project_scripts->set_debug_sink(m_dependencies.script_debug_sink);
    candidate_debug.commit();
    bind_runtime_ui_input_sink();
    m_shutdown = false;
    previous_game.reset();
    previous_profile.reset();
    previous_preview_saves.reset();
    previous_scripts.reset();
    previous_presentation.reset();
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<std::unique_ptr<runtime::RuntimeSessionCandidate>, core::Diagnostics>
GameHost::prepare_runtime_replacement_candidate(const core::RuntimeInputMessage& input,
                                                script::ScriptRuntime& candidate_scripts,
                                                RunningGamePresentationPort& candidate_presentation,
                                                const core::ProfileActivationTarget* profile)
{
    auto initialized = candidate_scripts.initialize({&m_dependencies.content_assets});
    if (!initialized) {
        return core::Result<std::unique_ptr<runtime::RuntimeSessionCandidate>, core::Diagnostics>::
            failure(one({.code = "host.runtime_candidate_script_runtime_failed",
                         .message = initialized.error().message,
                         .source_path = initialized.error().chunk}));
    }

    const auto* reset = input.get_if<core::ResetRuntimeInput>();
    candidate_scripts.set_startup_context(
        profile ? core::PersistableValue{core::PersistableValue::Object{}}
        : reset ? reset->startup_context
                : m_running_game->startup_context());
    auto prepared = candidate_scripts.prepare_project_modules(m_running_game->package().project());
    if (!prepared) {
        return core::Result<std::unique_ptr<runtime::RuntimeSessionCandidate>, core::Diagnostics>::
            failure(one({.code = "host.runtime_candidate_script_modules_failed",
                         .message = prepared.error().message,
                         .source_path = prepared.error().chunk}));
    }
    if (profile)
        candidate_scripts.set_runtime_locale(profile->settings.preferences().text_locale);
    auto bootstrapped = candidate_scripts.run_project_bootstrap();
    if (!bootstrapped) {
        return core::Result<std::unique_ptr<runtime::RuntimeSessionCandidate>, core::Diagnostics>::
            failure(one({.code = "host.runtime_candidate_bootstrap_failed",
                         .message = bootstrapped.error().message,
                         .source_path = bootstrapped.error().chunk}));
    }
    auto frozen = candidate_scripts.freeze_project_hooks();
    if (!frozen) {
        return core::Result<std::unique_ptr<runtime::RuntimeSessionCandidate>, core::Diagnostics>::
            failure(one({.code = "host.runtime_candidate_hook_registry_failed",
                         .message = frozen.error().message,
                         .source_path = frozen.error().chunk}));
    }

    if (profile)
        return m_running_game->prepare_profile_title_candidate(
            candidate_scripts, candidate_presentation, profile->saves,
            {.repository = m_profile_repository.get(),
             .initial_state = profile->state,
             .defer_publication = true,
             .generation = profile->generation},
            profile->settings.preferences().text_locale);
    if (reset)
        return m_running_game->prepare_reset_candidate(*reset, candidate_scripts,
                                                       candidate_presentation);
    if (is_rollback_request(input))
        return m_running_game->prepare_rollback_candidate(input, candidate_scripts,
                                                          candidate_presentation);
    return m_running_game->prepare_load_candidate(
        std::get<core::LoadRuntimeInput>(input.value).slot, candidate_scripts,
        candidate_presentation);
}

runtime::RuntimeDispatchResult
GameHost::replace_runtime_session(const core::RuntimeInputMessage& input)
{
    if (!m_running_game) {
        return failed_runtime_replacement(
            one({.code = "host.runtime_replacement_without_game",
                 .message = "Runtime replacement requires an active running game"}));
    }
    if (is_rollback_request(input) && !m_running_game->session().rollback_target(input))
        return failed_runtime_replacement(one(
            {.code = "rollback.target_unavailable", .message = "Rollback target is unavailable."}));

    CandidateScriptDebugBuffer candidate_debug(m_dependencies.script_debug_sink,
                                               m_dependencies.candidate_script_debug_sink);
    auto candidate_scripts = std::make_unique<script::ScriptRuntime>();
    candidate_scripts->set_debug_sink(candidate_debug.sink());
    auto candidate_presentation = std::make_unique<RunningGamePresentationPort>(*this);
    auto candidate =
        prepare_runtime_replacement_candidate(input, *candidate_scripts, *candidate_presentation);
    if (!candidate)
        return failed_runtime_replacement(std::move(candidate).error());

    const auto* reset = input.get_if<core::ResetRuntimeInput>();

    auto prepared_candidate = std::move(*candidate.value_if());
    auto runtime_result = prepared_candidate->take_initial_result();
    const bool previous_show_title = !m_system_layouts.game_active();
    const auto previous_startup_context = m_running_game->startup_context();
    auto previous_presentation = std::move(m_running_game_presentation_port);
    if (previous_presentation)
        previous_presentation->detach();
    const auto cancellation_reason = input.holds<core::ResetRuntimeInput>()
                                         ? core::PresentationCancellationReason::RuntimeReset
                                         : core::PresentationCancellationReason::CheckpointLoad;
    m_runtime_presentation.begin_replacement(cancellation_reason);

    auto previous_scripts = std::move(m_project_scripts);
    // Controller samples are disposable, but a rejected restore must not
    // leave a controller bound to the candidate's transient session.
    auto previous_controllers = std::move(m_stage_controllers);
    m_project_scripts = std::move(candidate_scripts);
    auto previous_session = m_running_game->commit_candidate(std::move(prepared_candidate));
    m_dependencies.runtime_ui.set_startup_context(m_running_game->startup_context());
    m_running_game_presentation_port = std::move(candidate_presentation);
    m_runtime_presentation.bind_presentation_id_allocator(
        [this]() { return m_running_game->session().allocate_presentation_operation_id(); });
    m_runtime_presentation.bind_audio_id_allocator(
        [this]() { return m_running_game->session().allocate_audio_operation_id(); });

    const auto staged_operation = m_running_game_presentation_port->staged_snapshot_operation();
    auto primed = runtime_result.presentation_predecessor
                      ? m_runtime_presentation.prime_snapshot_backend(
                            *runtime_result.presentation_predecessor)
                      : core::Result<void, core::Diagnostics>::success();
    auto activated =
        primed ? m_running_game_presentation_port->activate(m_runtime_presentation)
               : core::Result<void, core::Diagnostics>::failure(std::move(primed).error());
    core::Result<void, core::Diagnostics> remounted =
        activated ? m_system_layouts.initialize(reset && reset->show_title)
                  : core::Result<void, core::Diagnostics>::failure({});
    if (!activated || !remounted) {
        auto diagnostics = activated ? std::move(remounted).error() : std::move(activated).error();
        auto failed_presentation = std::move(m_running_game_presentation_port);
        if (failed_presentation)
            failed_presentation->detach();
        m_runtime_presentation.terminate(core::PresentationCancellationReason::OwnerEnded);
        m_runtime_presentation.finish_replacement(false);

        auto failed_scripts = std::move(m_project_scripts);
        auto failed_session = m_running_game->commit_candidate(std::move(previous_session));
        m_dependencies.runtime_ui.set_startup_context(previous_startup_context);
        m_project_scripts = std::move(previous_scripts);
        m_running_game_presentation_port = std::move(previous_presentation);
        m_stage_controllers = std::move(previous_controllers);
        m_runtime_presentation.bind_presentation_id_allocator(
            [this]() { return m_running_game->session().allocate_presentation_operation_id(); });
        m_runtime_presentation.bind_audio_id_allocator(
            [this]() { return m_running_game->session().allocate_audio_operation_id(); });
        if (m_running_game_presentation_port) {
            auto restored = m_running_game_presentation_port->activate(m_runtime_presentation);
            if (!restored)
                core::append_diagnostics(diagnostics, std::move(restored).error());
        }
        if (activated) {
            auto restored_layouts = m_system_layouts.initialize(previous_show_title);
            if (!restored_layouts)
                core::append_diagnostics(diagnostics, std::move(restored_layouts).error());
        }
        failed_session.reset();
        failed_scripts.reset();
        failed_presentation.reset();
        return failed_runtime_replacement(std::move(diagnostics));
    }

    // Detached hydration can succeed before mandatory Stage/Layout/audio
    // admission. Retain the predecessor until publication, even across polls.
    auto pending = std::make_unique<PendingRuntimeReplacement>();
    pending->previous_scripts = std::move(previous_scripts);
    pending->previous_presentation = std::move(previous_presentation);
    pending->previous_session = std::move(previous_session);
    pending->previous_controllers = std::move(previous_controllers);
    pending->previous_inputs = std::move(m_pending_runtime_inputs);
    pending->previous_show_title = previous_show_title;
    if (reset)
        pending->admitted_lifecycle = reset->show_title ? LoadedGameLifecycleState::Stopped
                                                        : LoadedGameLifecycleState::Running;
    else if (input.holds<core::LoadRuntimeInput>())
        pending->admitted_lifecycle = LoadedGameLifecycleState::Running;
    pending->staged_operation = staged_operation;
    pending->result = std::move(runtime_result);
    candidate_debug.release_to(pending->debug);
    m_project_scripts->set_debug_sink(m_dependencies.candidate_script_debug_sink);
    m_pending_runtime_replacement = std::move(pending);
    if (auto settled = settle_runtime_replacement())
        return std::move(*settled);
    return lifecycle_noop_result();
}

std::optional<runtime::RuntimeDispatchResult> GameHost::settle_runtime_replacement()
{
    if (!m_pending_runtime_replacement)
        return std::nullopt;
    struct DispatchGuard {
        bool& active;
        bool previous;
        ~DispatchGuard() { active = previous; }
    } guard{m_dispatch_active, std::exchange(m_dispatch_active, true)};
    auto& pending = *m_pending_runtime_replacement;
    auto flushed = m_runtime_presentation.flush();
    retain_runtime_diagnostics(HostFrameStage::UpdatePresentation, flushed.advisories);
    auto diagnostics = std::move(flushed.diagnostics);
    if (flushed.operation_publication) {
        const auto& publication = *flushed.operation_publication;
        (void)m_running_game->session().settle_presentation_publication(publication.operation,
                                                                        publication.admitted);
        if (!publication.admitted && diagnostics.empty())
            diagnostics = one({.code = "host.replacement_presentation_rejected",
                               .message = "Runtime replacement presentation admission failed."});
    }
    if (m_runtime_presentation.mandatory_assets_failed() && diagnostics.empty())
        diagnostics = one({.code = "host.replacement_mandatory_assets_failed",
                           .message = "Runtime replacement mandatory resources failed to load."});
    for (auto& input : flushed.inputs)
        pending.candidate_inputs.push_back(std::move(input));
    if (diagnostics.empty() && (m_runtime_presentation.mandatory_assets_pending() ||
                                m_runtime_audio_adapter.causal_preparation_pending()))
        return std::nullopt;

    if (pending.staged_operation && diagnostics.empty())
        (void)m_running_game->session().settle_presentation_publication(*pending.staged_operation,
                                                                        true);
    // Preserve the old immutable host projection until UI admission succeeds.
    auto previous_publication = std::move(m_runtime_publication);
    auto previous_events = std::move(m_runtime_events);
    auto previous_observations = std::move(m_runtime_observations);
    if (diagnostics.empty()) {
        if (!pending.result.publication ||
            !publish_runtime_publication(*pending.result.publication, pending.result.events,
                                         diagnostics, true)) {
            if (diagnostics.empty())
                diagnostics = one({.code = "host.replacement_publication_rejected",
                                   .message = "Runtime replacement UI publication was rejected."});
        }
    }
    auto completed = std::move(m_pending_runtime_replacement);
    if (!diagnostics.empty()) {
        m_running_game_presentation_port->detach();
        m_runtime_presentation.terminate(core::PresentationCancellationReason::OwnerEnded);
        m_runtime_presentation.finish_replacement(false);
        auto failed_scripts = std::move(m_project_scripts);
        auto failed_presentation = std::move(m_running_game_presentation_port);
        auto failed_session =
            m_running_game->commit_candidate(std::move(completed->previous_session));
        m_project_scripts = std::move(completed->previous_scripts);
        m_running_game_presentation_port = std::move(completed->previous_presentation);
        m_stage_controllers = std::move(completed->previous_controllers);
        m_pending_runtime_inputs = std::move(completed->previous_inputs);
        m_runtime_publication = std::move(previous_publication);
        m_runtime_events = std::move(previous_events);
        m_runtime_observations = std::move(previous_observations);
        m_dependencies.runtime_ui.set_startup_context(m_running_game->startup_context());
        if (m_running_game_presentation_port) {
            auto restored = m_running_game_presentation_port->activate(m_runtime_presentation);
            if (!restored)
                core::append_diagnostics(diagnostics, std::move(restored).error());
        }
        auto restored_layouts = m_system_layouts.initialize(completed->previous_show_title);
        if (!restored_layouts)
            core::append_diagnostics(diagnostics, std::move(restored_layouts).error());
        if (m_dependencies.candidate_script_debug_sink)
            for (const auto& message : completed->debug)
                m_dependencies.candidate_script_debug_sink(message);
        retain_runtime_diagnostics(HostFrameStage::AdvanceRuntime, diagnostics);
        refresh_profile_projection();
        return failed_runtime_replacement(std::move(diagnostics));
    }

    m_pending_runtime_publication.reset();
    m_pending_runtime_publication_events.clear();
    m_pending_runtime_inputs.clear();
    m_runtime_presentation.finish_replacement(true);
    if (completed->admitted_lifecycle)
        m_lifecycle_state = *completed->admitted_lifecycle;
    advance_session_generation();
    advance_backend_generation();
    m_running_game->session().bind_profile_host_admission();
    auto profile_diagnostics = m_running_game->session().settle_profile_host_transaction(true);
    core::append_diagnostics(completed->result.diagnostics, std::move(profile_diagnostics));
    m_project_scripts->set_debug_sink(m_dependencies.script_debug_sink);
    if (m_dependencies.runtime_session_replaced)
        m_dependencies.runtime_session_replaced();
    bind_runtime_ui_input_sink();
    for (auto& input : completed->candidate_inputs)
        enqueue_runtime_input(std::move(input));
    if (m_dependencies.script_debug_sink)
        for (const auto& message : completed->debug)
            m_dependencies.script_debug_sink(message);
    deliver_runtime_ui_events(completed->result.events);
    m_system_layouts.refresh();
    refresh_profile_projection();
    const bool game_completed =
        completed->result.publication &&
        std::ranges::any_of(
            completed->result.publication->observations.values, [](const auto& observation) {
                const auto* state = std::get_if<core::RuntimeStateObservation>(&observation);
                return state != nullptr && state->game_completed;
            });
    if (completed->admitted_lifecycle && completed->result.accepted() && game_completed &&
        m_system_layouts.game_active()) {
        // Return-to-title dispatch is itself a replacement. The current
        // candidate has already been admitted and its generation advanced.
        m_dispatch_active = false;
        auto returned = m_system_layouts.complete_game();
        if (!returned) {
            core::append_diagnostics(completed->result.diagnostics, std::move(returned).error());
            completed->result.disposition = runtime::RuntimeInputDisposition::Failed;
        }
    }
    return std::move(completed->result);
}

runtime::RuntimeDispatchResult GameHost::submit_runtime_input(core::RuntimeInputMessage input)
{
    return submit_runtime_input(m_session_generation, std::move(input));
}

void GameHost::rollback_runtime_locale(const std::string& previous_locale,
                                       core::Diagnostics& application_diagnostics)
{
    auto rollback = m_running_game->commit_locale(previous_locale);
    core::append_diagnostics(application_diagnostics, std::move(rollback.diagnostics));
    if (!rollback.publication)
        return;

    core::Diagnostics rollback_diagnostics;
    (void)apply_runtime_publication(*rollback.publication, rollback.events, rollback_diagnostics);
    (void)flush_runtime_presentation(&rollback_diagnostics);
    core::append_diagnostics(application_diagnostics, std::move(rollback_diagnostics));
}

core::Result<void, core::Diagnostics> GameHost::prepare_locale_catalog(std::string_view locale)
{
    using Outcome = core::Result<void, core::Diagnostics>;
    if (!m_running_game)
        return Outcome::failure(one({.code = "host.locale_change_without_game",
                                     .message = "Locale change requires an active running game"}));
    const auto& project = m_running_game->package().project();
    if (project.find_localization_catalog(locale))
        return Outcome::success();

    // Indexed packages keep the source and active catalogs resident. Load the target
    // before candidate Lua initialization or a change to any visible locale state.
    const auto& locales = project.localization().locales;
    const auto definition =
        std::ranges::find(locales, locale, &core::compiled::LocaleDefinition::locale);
    if (definition == locales.end() || !definition->catalog_path)
        return Outcome::failure(one({.code = "runtime.locale_catalog_unavailable",
                                     .message = "Target locale Message catalog is unavailable."}));
    const auto path = "project:/" + *definition->catalog_path;
    auto text = m_dependencies.content_assets.read_text(path);
    if (!text)
        return Outcome::failure(one({.code = "runtime.locale_catalog_read_failed",
                                     .message = "Failed to read target locale Message catalog.",
                                     .source_path = path}));
    auto decoded = core::decode_localization_catalog_json(*text.value, path);
    if (!decoded)
        return Outcome::failure(std::move(decoded).error());
    if (decoded.value().locale != locale)
        return Outcome::failure(one({.code = "runtime.locale_catalog_invalid",
                                     .message = "Target locale Message catalog is invalid.",
                                     .source_path = path}));
    return m_running_game->install_locale_catalog(std::move(decoded).value());
}

runtime::RuntimeDispatchResult GameHost::commit_runtime_locale(std::string locale)
{
    if (!m_running_game) {
        runtime::RuntimeDispatchResult result;
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        result.diagnostics = one({.code = "host.locale_change_without_game",
                                  .message = "Locale change requires an active running game"});
        return result;
    }
    if (m_dispatch_active || m_backend_reset_active ||
        (mandatory_assets_pending() && !m_runtime_presentation.mandatory_asset_commit_held())) {
        runtime::RuntimeDispatchResult result;
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        result.diagnostics =
            one({.code = "host.locale_change_not_ready",
                 .message = "Locale change cannot commit while runtime presentation is busy"});
        return result;
    }

    const std::string previous_locale(m_running_game->runtime_locale());
    m_dispatch_active = true;
    auto result = m_running_game->commit_locale(std::move(locale));
    if (!result.diagnostics.empty()) {
        retain_runtime_diagnostics(HostFrameStage::AdvanceRuntime, result.diagnostics);
        m_dispatch_active = false;
        return result;
    }

    core::Diagnostics application_diagnostics;
    bool application_accepted = true;
    if (result.presentation_predecessor) {
        auto predecessor =
            m_runtime_presentation.prime_snapshot_backend(*result.presentation_predecessor);
        if (!predecessor) {
            core::append_diagnostics(application_diagnostics, std::move(predecessor).error());
            application_accepted = false;
        }
    }
    if (result.publication) {
        application_accepted = apply_runtime_publication(*result.publication, result.events,
                                                         application_diagnostics) &&
                               application_accepted;
    }
    if (!m_defer_presentation_flush)
        application_accepted =
            flush_runtime_presentation(&application_diagnostics) && application_accepted;

    if (!application_accepted || !application_diagnostics.empty()) {
        rollback_runtime_locale(previous_locale, application_diagnostics);
        core::append_diagnostics(result.diagnostics, std::move(application_diagnostics));
        result.disposition = runtime::RuntimeInputDisposition::Failed;
    } else {
        auto preferences = m_runtime_user_settings.preferences();
        preferences.text_locale = m_running_game->runtime_locale();
        if (auto settings = m_runtime_user_settings.with_preferences(std::move(preferences)))
            set_runtime_user_settings(std::move(settings).value());
        deliver_runtime_ui_events(result.events);
        refresh_profile_projection();
    }
    m_system_layouts.refresh();
    m_dispatch_active = false;
    return result;
}

runtime::RuntimeDispatchResult GameHost::reconcile_committed_locale_cues()
{
    if (!m_running_game) {
        runtime::RuntimeDispatchResult result;
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        result.diagnostics =
            one({.code = "host.locale_cue_reconciliation_without_game",
                 .message = "Locale cue reconciliation requires an active running game"});
        return result;
    }
    if (m_dispatch_active || m_backend_reset_active || mandatory_assets_pending()) {
        runtime::RuntimeDispatchResult result;
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        result.diagnostics = one(
            {.code = "host.locale_cue_reconciliation_not_ready",
             .message = "Locale cue reconciliation cannot run while runtime presentation is busy"});
        return result;
    }

    m_dispatch_active = true;
    auto result = m_running_game->reconcile_committed_locale_cues();
    if (!result.diagnostics.empty())
        retain_runtime_diagnostics(HostFrameStage::AdvanceRuntime, result.diagnostics);

    core::Diagnostics application_diagnostics;
    bool application_accepted = true;
    if (result.presentation_predecessor) {
        auto predecessor =
            m_runtime_presentation.prime_snapshot_backend(*result.presentation_predecessor);
        if (!predecessor) {
            core::append_diagnostics(application_diagnostics, std::move(predecessor).error());
            application_accepted = false;
        }
    }
    if (result.publication) {
        application_accepted = apply_runtime_publication(*result.publication, result.events,
                                                         application_diagnostics) &&
                               application_accepted;
    }
    if (!m_defer_presentation_flush)
        application_accepted =
            flush_runtime_presentation(&application_diagnostics) && application_accepted;

    if (application_accepted && application_diagnostics.empty()) {
        deliver_runtime_ui_events(result.events);
    } else {
        retain_runtime_diagnostics(HostFrameStage::AdvanceRuntime, application_diagnostics);
        core::append_diagnostics(result.diagnostics, std::move(application_diagnostics));
        result.disposition = runtime::RuntimeInputDisposition::Failed;
    }
    m_system_layouts.refresh();
    m_dispatch_active = false;
    return result;
}

bool GameHost::submit_runtime_ui_shell_command(GameSessionGeneration generation,
                                               core::RuntimeShellCommand command)
{
    if (m_dispatch_active || m_pending_runtime_replacement)
        return false;
    if (!accepts(generation)) {
        retain_runtime_diagnostics(
            HostFrameStage::UpdateRuntimeUi,
            one({.code = "host.stale_runtime_ui_input_generation",
                 .message = "RuntimeUI input generation " + std::to_string(generation.number()) +
                            " was replaced by generation " +
                            std::to_string(m_session_generation.number())}));
        return false;
    }
    auto handled = m_system_layouts.dispatch(command);
    if (handled)
        return true;
    auto diagnostics = std::move(handled).error();
    retain_runtime_diagnostics(HostFrameStage::UpdateRuntimeUi, diagnostics);
    return false;
}

bool GameHost::submit_runtime_ui_shell_command(core::RuntimeShellCommand command)
{
    return submit_runtime_ui_shell_command(m_session_generation, std::move(command));
}

core::Result<void, core::Diagnostics>
GameHost::apply_confirmed_profile_command(const core::RuntimeShellCommand& command,
                                          const PrepareProfileSettings& prepare_settings)
{
    using Outcome = core::Result<void, core::Diagnostics>;
    if (!m_profile_repository || !m_running_game || m_dispatch_active || m_backend_reset_active ||
        m_pending_runtime_replacement)
        return Outcome::failure(
            one({.code = "host.profile_operation_unavailable",
                 .message = "Profile operation requires an idle loaded player"}));
    auto& profiles = *m_profile_repository;
    if (const auto* create = command.get_if<core::CreateProfileShellCommand>())
        return profiles.create_profile(create->id, create->label, create->copy_settings_from);
    if (const auto* rename = command.get_if<core::RenameProfileShellCommand>())
        return profiles.rename_profile(rename->id, rename->label);
    const auto* change = command.get_if<core::SwitchProfileShellCommand>();
    const auto* remove = command.get_if<core::DeleteProfileShellCommand>();
    if (!change && !remove)
        return Outcome::failure(one({.code = "host.profile_command_invalid",
                                     .message = "Expected a profile management command"}));
    core::Diagnostics recovery;
    if (remove && remove->id != profiles.registry().active)
        return profiles.delete_profile(remove->id, recovery);
    if (remove && m_system_layouts.game_active())
        return Outcome::failure(one({.code = "host.profile_delete_during_game",
                                     .message = "Delete the active profile from Title"}));

    // A switch is synchronous on the owner thread. A fully prepared fresh
    // Title session, independent Lua VM and admitted system documents are
    // retained locally until the registry's atomic replacement succeeds.
    m_dispatch_active = true;
    CandidateScriptDebugBuffer debug(m_dependencies.script_debug_sink,
                                     m_dependencies.candidate_script_debug_sink);
    auto scripts = std::make_unique<script::ScriptRuntime>();
    scripts->set_debug_sink(debug.sink());
    auto candidate_port = std::make_unique<RunningGamePresentationPort>(*this);
    std::unique_ptr<runtime::RuntimeSessionCandidate> candidate;
    const auto abort = [&] {
        candidate.reset();
        m_running_game->retain_locale_catalogs(m_running_game->runtime_locale());
    };
    const auto prepare = [&](const core::ProfileActivationTarget& target,
                             const core::PublishProfileActivation& publish) -> Outcome {
        const auto& localization = m_running_game->package().project().localization();
        auto preferences = target.settings.preferences();
        if (std::ranges::none_of(localization.locales, [&](const auto& option) {
                return option.supported && option.locale == preferences.text_locale;
            }))
            preferences.text_locale = localization.default_locale;
        if (preferences.voice_locale &&
            !localization.supports_voice_locale(*preferences.voice_locale))
            preferences.voice_locale.reset();
        auto effective = target.settings.with_preferences(std::move(preferences));
        if (!effective)
            return Outcome::failure(std::move(effective).error());
        auto catalog = prepare_locale_catalog(effective.value().preferences().text_locale);
        if (!catalog)
            return catalog;
        const core::ProfileActivationTarget admitted_target{
            target.id, target.generation, target.state, effective.value(), target.saves};
        auto prepared =
            prepare_runtime_replacement_candidate(core::ResetRuntimeInput{.show_title = true},
                                                  *scripts, *candidate_port, &admitted_target);
        if (!prepared)
            return Outcome::failure(std::move(prepared).error());
        candidate = std::move(*prepared.value_if());
        return m_system_layouts.replace_profile_title([&]() -> Outcome {
            std::function<void()> commit_settings;
            if (prepare_settings) {
                auto settings = prepare_settings(effective.value());
                if (!settings)
                    return Outcome::failure(std::move(settings).error());
                commit_settings = std::move(*settings.value_if());
            }
            // LayoutRealizer's admission callback is its final fallible step.
            auto admitted = publish();
            if (!admitted)
                return admitted;
            m_save_slots = &profiles.save_slots();
            set_runtime_user_settings(std::move(effective).value());
            m_running_game->retain_locale_catalogs(m_running_game->runtime_locale());
            if (commit_settings)
                commit_settings();
            return Outcome::success();
        });
    };
    bool committed = false;
    const auto before_activate = [&] {
        // No fallible work beyond this point. Retire the old checkpoint service
        // while its save store still exists (especially during active deletion).
        if (m_running_game_presentation_port)
            m_running_game_presentation_port->detach();
        auto old_session = m_running_game->commit_candidate(std::move(candidate));
        old_session.reset();
        m_project_scripts = std::move(scripts);
        m_running_game_presentation_port = std::move(candidate_port);
        committed = true;
    };
    auto result =
        change ? profiles.activate_profile(change->id, recovery, before_activate, prepare, abort)
               : profiles.delete_profile(remove->id, recovery, before_activate, prepare, abort);
    if (committed) {
        // Retire presentation backends only after the atomic Layout publication
        // returns, so their cleanup cannot reenter the in-flight layout draft.
        m_runtime_presentation.terminate(core::PresentationCancellationReason::RuntimeReset);
        m_running_game_presentation_port->attach_empty(m_runtime_presentation);
        m_pending_runtime_inputs.clear();
        m_runtime_publication.reset();
        m_pending_runtime_publication.reset();
        m_pending_runtime_publication_events.clear();
        m_runtime_events.clear();
        m_runtime_observations = {};
        m_stage_controllers.reset();
        m_dependencies.runtime_ui.clear_gameplay_ui_values();
        m_dependencies.runtime_ui.set_startup_context(m_running_game->startup_context());
        m_dependencies.runtime_ui.set_runtime_notification({});
        m_dependencies.runtime_ui.clear_gameplay_cursor();
        advance_session_generation();
        advance_backend_generation();
        m_running_game->session().bind_profile_host_admission();
        core::append_diagnostics(recovery,
                                 m_running_game->session().settle_profile_host_transaction(true));
        refresh_profile_projection();
        m_runtime_presentation.bind_presentation_id_allocator(
            [this]() { return m_running_game->session().allocate_presentation_operation_id(); });
        m_runtime_presentation.bind_audio_id_allocator(
            [this]() { return m_running_game->session().allocate_audio_operation_id(); });
        m_lifecycle_state = LoadedGameLifecycleState::Stopped;
        if (m_dependencies.runtime_session_replaced)
            m_dependencies.runtime_session_replaced();
        bind_runtime_ui_input_sink();
        const auto& project = m_running_game->package().project();
        const auto& title = project.settings().title_screen;
        m_dependencies.runtime_ui.bind_title_document(
            title.show_project_title ? project.identity().name : std::string{}, title.subtitle,
            title.start_label);
        m_project_scripts->set_debug_sink(m_dependencies.script_debug_sink);
        debug.commit();
        // A directory cleanup error after the registry commit is not a failed
        // switch: the new active profile is authoritative.
        if (!result) {
            core::append_diagnostics(recovery, std::move(result).error());
            result = Outcome::success();
        }
    }
    m_dispatch_active = false;
    for (auto& diagnostic : recovery)
        diagnostic.severity = core::ErrorSeverity::Warning;
    retain_runtime_diagnostics(HostFrameStage::UpdateRuntimeUi, recovery);
    return result;
}

bool GameHost::dispatch_runtime_ui_layout_event(GameSessionGeneration generation,
                                                core::MountedLayoutOwner owner,
                                                const std::function<bool()>& dispatch,
                                                RuntimeUiLayoutEventCapture* capture)
{
    if (!dispatch)
        return false;
    if (!accepts(generation)) {
        retain_runtime_diagnostics(
            HostFrameStage::UpdateRuntimeUi,
            one({.code = "host.stale_runtime_ui_input_generation",
                 .message = "RuntimeUI layout event generation " +
                            std::to_string(generation.number()) + " was replaced by generation " +
                            std::to_string(m_session_generation.number())}));
        return false;
    }
    if (!m_running_game || m_backend_reset_active || m_pending_runtime_replacement) {
        retain_runtime_diagnostics(
            HostFrameStage::UpdateRuntimeUi,
            one({.code = "host.layout_event_runtime_unavailable",
                 .message = "Layout event requires an active runtime outside backend reset"}));
        return false;
    }

    auto& session = m_running_game->session();
    auto& gateway = session.gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    const auto profile = owner == core::MountedLayoutOwner::Shell
                             ? runtime::RuntimeCapabilityProfile::ShellLayoutEvent
                         : m_runtime_layouts.modal_activity().handle
                             ? runtime::RuntimeCapabilityProfile::ActivityLayoutEvent
                             : runtime::RuntimeCapabilityProfile::GameplayLayoutEvent;
    const auto errors = m_dependencies.runtime_ui.layout_error_serial();
    auto scope = capture && errors && !m_dispatch_active &&
                         profile == runtime::RuntimeCapabilityProfile::GameplayLayoutEvent &&
                         !m_runtime_presentation.mandatory_assets_pending() &&
                         !m_pending_runtime_publication
                     ? session.begin_layout_profile_event()
                     : nullptr;
    auto capabilities =
        scope ? std::optional{issuer.issue_layout_profile_event(scope)} : issuer.issue(profile);
    if (!capabilities) {
        retain_runtime_diagnostics(
            HostFrameStage::UpdateRuntimeUi,
            one({.code = "host.layout_event_capabilities_unavailable",
                 .message = "Layout event capability profile could not be issued"}));
        return false;
    }

    // The callback is an owner-thread transaction; prevent a direct nested
    // host dispatch from replacing the session while its lease is open.
    if (scope)
        m_dispatch_active = true;
    m_dependencies.script_certifier.replace_runtime_capabilities(std::move(*capabilities));
    const bool consumed = dispatch();
    m_dependencies.script_certifier.clear_runtime_capabilities();
    if (scope) {
        m_dispatch_active = false;
        const bool succeeded =
            !capture->failed && errors == m_dependencies.runtime_ui.layout_error_serial();
        core::Diagnostics diagnostics;
        auto transaction =
            session.finish_layout_profile_event(std::move(scope), succeeded, capture->inputs,
                                                !capture->shell_commands.empty(), diagnostics);
        if (transaction)
            capture->inputs.emplace_back(std::move(*transaction));
        if (!succeeded || !diagnostics.empty())
            capture->shell_commands.clear();
        retain_runtime_diagnostics(HostFrameStage::UpdateRuntimeUi, diagnostics);
    }
    return consumed;
}

void GameHost::refresh_hud_mounts()
{
    if (!m_runtime_publication || !m_runtime_publication->stages) {
        m_hud_mounts.clear();
        m_hud_mounts_source.reset();
        return;
    }
    const std::pair source{m_session_generation, m_runtime_publication->revision};
    if (m_hud_mounts_source == source)
        return;
    m_hud_mounts_source = source;
    m_hud_mounts.clear();
    for (const auto& layout : m_runtime_publication->presentation.layouts) {
        if (!layout.hud_controller || !layout.occurrence)
            continue;
        const auto* node =
            core::mounted_stage_node(*m_runtime_publication->stages, *layout.hud_controller);
        if (node && std::ranges::any_of(node->attachments, [&](const auto& attachment) {
                const auto* controller = std::get_if<core::StageControllerAttachment>(&attachment);
                return controller && controller->hud_layout == layout.layout;
            }))
            m_hud_mounts.push_back({*layout.occurrence, node->occurrence});
    }
}

void GameHost::publish_layout_huds()
{
    refresh_hud_mounts();
    if (m_hud_mounts.empty() && !m_huds_published)
        return;
    std::vector<RuntimeUiHudPublication> huds;
    if (m_stage_controllers)
        for (const auto& mount : m_hud_mounts)
            if (const auto* values = m_stage_controllers->hud_values(mount.receiver))
                huds.push_back({mount.sender, values});
    m_dependencies.runtime_ui.publish_layout_huds(huds);
    m_huds_published = !huds.empty();
}

bool GameHost::admits_stage_event(core::LayoutMountOccurrenceId sender,
                                  core::StageOccurrenceId receiver)
{
    refresh_hud_mounts();
    return std::ranges::any_of(m_hud_mounts,
                               [&](const auto& mount) {
                                   return mount.sender == sender && mount.receiver == receiver;
                               }) &&
           m_runtime_layouts.has_input_authority(sender);
}

core::Result<void, core::Diagnostics>
GameHost::submit_stage_event(GameSessionGeneration generation, core::LayoutMountOccurrenceId sender,
                             std::string name, core::PersistableValue payload)
{
    const auto fail = [&](std::string code, std::string message) {
        return core::Result<void, core::Diagnostics>::failure(
            one({.code = std::move(code), .message = "HUD event '" + name + "' " + message}));
    };
    refresh_hud_mounts();
    const auto mount = std::ranges::find(m_hud_mounts, sender, &HudMount::sender);
    if (!accepts(generation) || !m_running_game || !m_stage_controllers || m_backend_reset_active ||
        m_pending_runtime_replacement || mount == m_hud_mounts.end())
        return fail("layout.hud_disconnected", "has no connected Controller");
    if (m_running_game->session().controller_replay_active() ||
        !m_runtime_layouts.has_input_authority(sender))
        return fail("layout.hud_event_input_denied", "came from a Mount without input authority");
    return m_stage_controllers->queue_ui_event(mount->receiver, sender, std::move(name),
                                               std::move(payload));
}

runtime::RuntimeDispatchResult GameHost::submit_runtime_input(GameSessionGeneration generation,
                                                              core::RuntimeInputMessage input)
{
    if (!accepts(generation))
        return stale_runtime_input_result(generation);
    if (m_pending_runtime_replacement)
        return failed_runtime_replacement(
            one({.code = "rollback.admission_pending",
                 .message = "Rollback restoration is still being admitted."}));
    if (m_backend_reset_active) {
        runtime::RuntimeDispatchResult result;
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        result.diagnostics = one(
            {.code = "host.runtime_input_during_backend_reset",
             .message = "Runtime input cannot be dispatched while presentation backends reset"});
        retain_runtime_diagnostics(HostFrameStage::AdvanceRuntime, result.diagnostics);
        return result;
    }
    if (m_runtime_presentation.mandatory_assets_pending() && !is_stop_input(input) &&
        !replaces_runtime_generation(input)) {
        runtime::RuntimeDispatchResult result;
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        result.diagnostics = one(
            {.code = "host.runtime_input_blocked_by_mandatory_assets",
             .message = "Runtime input is blocked until mandatory publication assets are ready"});
        retain_runtime_diagnostics(HostFrameStage::AdvanceRuntime, result.diagnostics);
        return result;
    }
    if (!m_running_game) {
        runtime::RuntimeDispatchResult result;
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        result.diagnostics = one({.code = "host.runtime_input_without_game",
                                  .message = "Runtime input requires an active running game"});
        retain_runtime_diagnostics(HostFrameStage::AdvanceRuntime, result.diagnostics);
        return result;
    }
    if (is_start_input(input) && m_lifecycle_state == LoadedGameLifecycleState::Running)
        return lifecycle_noop_result();
    if (is_stop_input(input) && m_lifecycle_state == LoadedGameLifecycleState::Stopped)
        return lifecycle_noop_result();
    if (m_dispatch_active) {
        runtime::RuntimeDispatchResult result;
        result.disposition = runtime::RuntimeInputDisposition::Failed;
        result.diagnostics =
            one({.code = "host.reentrant_runtime_dispatch",
                 .message = "GameHost runtime dispatch cannot be called recursively"});
        retain_runtime_diagnostics(HostFrameStage::AdvanceRuntime, result.diagnostics);
        return result;
    }

    const bool replacing_generation = replaces_runtime_generation(input);
    const bool stopping = is_stop_input(input);
    if (stopping)
        m_pending_runtime_inputs.clear();

    m_dispatch_active = true;
    return replacing_generation ? submit_generation_replacement(std::move(input))
                                : submit_regular_runtime_input(std::move(input), stopping);
}

runtime::RuntimeDispatchResult
GameHost::submit_generation_replacement(core::RuntimeInputMessage input)
{
    auto result = replace_runtime_session(input);
    if (!result.diagnostics.empty())
        retain_runtime_diagnostics(HostFrameStage::AdvanceRuntime, result.diagnostics);
    m_dispatch_active = false;
    return result;
}

runtime::RuntimeDispatchResult
GameHost::submit_regular_runtime_input(core::RuntimeInputMessage input, bool stopping)
{
#if !defined(NDEBUG)
    std::optional<SmokeDialogueAdvance> captured;
    if (m_smoke_capture_dialogue_advance && m_runtime_publication) {
        const auto* advance = input.get_if<core::AdvanceDialogueRevealInput>();
        const auto& before = m_runtime_publication->gameplay_ui.dialogue;
        const auto& execution = m_runtime_publication->active_dialogue;
        if (advance && advance->page && before && before->line && execution &&
            execution->dialogue == advance->dialogue && before->frame == advance->frame &&
            before->dialogue == advance->dialogue && before->segment == advance->segment &&
            *advance->page > before->reveal_page) {
            captured.emplace(SmokeDialogueAdvance{*advance, execution->position, before->line->text,
                                                  m_session_generation});
        }
    }
#endif
    auto& session = m_running_game->session();
    const auto before_rollback = session.presentation_rollback_serial();
    auto runtime_result = session.dispatch(input);
    if (is_start_input(input) &&
        runtime_result.disposition == runtime::RuntimeInputDisposition::Unhandled) {
        runtime_result.disposition = runtime::RuntimeInputDisposition::Failed;
        runtime_result.diagnostics.push_back(
            {.code = "host.runtime_start_unhandled",
             .message = "The stopped runtime cannot start while gameplay admission is blocked."});
    }
    const bool discard_controllers =
        session.presentation_rollback_serial() != before_rollback && bool(m_stage_controllers);
    if (discard_controllers)
        m_stage_controllers.reset();
    if (runtime_result.session_replacement_request && runtime_result.diagnostics.empty()) {
        auto replacement_input = std::move(*runtime_result.session_replacement_request);
        return submit_generation_replacement(std::move(replacement_input));
    }

    finalize_runtime_dispatch(runtime_result, input, stopping);
    if (discard_controllers && m_runtime_publication && m_runtime_publication->stages &&
        !m_runtime_presentation.mandatory_assets_pending() &&
        m_dependencies.controller_transient_admission) {
        auto restored =
            m_dependencies.controller_transient_admission(*m_runtime_publication->stages);
        if (!restored) {
            retain_runtime_diagnostics(HostFrameStage::UpdatePresentation, restored.error());
            core::append_diagnostics(runtime_result.diagnostics, std::move(restored).error());
            runtime_result.disposition = runtime::RuntimeInputDisposition::Failed;
        }
    }
#if !defined(NDEBUG)
    if (captured && runtime_result.disposition == runtime::RuntimeInputDisposition::Handled &&
        m_runtime_publication) {
        const auto& after = m_runtime_publication->gameplay_ui.dialogue;
        const auto& advance = captured->input;
        if (after && after->frame == advance.frame && after->dialogue == advance.dialogue &&
            after->segment == advance.segment && after->reveal_progress == advance.progress &&
            advance.page && after->reveal_page == *advance.page) {
            m_smoke_dialogue_advance = std::move(captured);
            m_smoke_capture_dialogue_advance = false;
        }
    }
#endif
    if (runtime_result.disposition == runtime::RuntimeInputDisposition::Handled &&
        (input.holds<core::SelectSceneChoiceInput>() ||
         input.holds<core::SelectDialogueChoiceInput>()))
        ++m_accepted_vn_choices;
    return runtime_result;
}

#if !defined(NDEBUG)
void GameHost::arm_smoke_dialogue_advance_capture()
{
    m_smoke_dialogue_advance.reset();
    m_smoke_capture_dialogue_advance = true;
}

bool GameHost::replay_smoke_dialogue_advance()
{
    if (!m_smoke_dialogue_advance || !m_runtime_publication)
        return false;
    const auto& recorded = *m_smoke_dialogue_advance;
    const auto& before = m_runtime_publication->gameplay_ui.dialogue;
    const auto& execution = m_runtime_publication->active_dialogue;
    if (recorded.generation.next() != m_session_generation || !before || !before->line ||
        !execution || before->frame == recorded.input.frame ||
        before->dialogue != recorded.input.dialogue ||
        execution->dialogue != recorded.input.dialogue ||
        before->segment != recorded.input.segment || before->line->text != recorded.realized_text ||
        execution->position != recorded.predecessor)
        return false;
    // Checkpoint restore assigns fresh FlowFrame IDs. The witness observes a
    // successful load separately; match the complete semantic predecessor
    // (block, segment, effect/cue indices and page/reveal cursor) before
    // rebinding to the reconstructed invocation.
    auto advance = recorded.input;
    advance.frame = before->frame;
    const auto result = submit_runtime_input(advance);
    if (result.disposition != runtime::RuntimeInputDisposition::Handled || !m_runtime_publication)
        return false;
    const auto& after = m_runtime_publication->gameplay_ui.dialogue;
    return after && after->frame == advance.frame && after->dialogue == advance.dialogue &&
           after->segment == advance.segment && after->reveal_progress == advance.progress &&
           advance.page && after->reveal_page == *advance.page;
}
#endif

#if defined(__EMSCRIPTEN__)
// Keep this as an optimizer boundary on Web. LLVM otherwise folds dispatch finalization back into
// the caller and recreates the large stack frame this split is intended to avoid.
__attribute__((noinline))
#endif
void GameHost::finalize_runtime_dispatch(
    runtime::RuntimeDispatchResult& result, const core::RuntimeInputMessage& input, bool stopping)
{
    if (!result.diagnostics.empty())
        retain_runtime_diagnostics(HostFrameStage::AdvanceRuntime, result.diagnostics);

    core::Diagnostics application_diagnostics;
    bool application_accepted = true;
    bool publication_deferred = false;
    if (result.presentation_predecessor) {
        auto predecessor =
            m_runtime_presentation.prime_snapshot_backend(*result.presentation_predecessor);
        if (!predecessor) {
            auto diagnostics = std::move(predecessor).error();
            retain_runtime_diagnostics(HostFrameStage::UpdatePresentation, diagnostics);
            core::append_diagnostics(application_diagnostics, std::move(diagnostics));
            application_accepted = false;
        }
    }
    if (result.publication) {
        application_accepted = apply_runtime_publication(*result.publication, result.events,
                                                         application_diagnostics) &&
                               application_accepted;
        publication_deferred = m_runtime_presentation.mandatory_assets_pending();
    } else {
        m_runtime_events = result.events;
    }

    if (!publication_deferred)
        deliver_runtime_ui_events(result.events);
    if (!m_defer_presentation_flush) {
        application_accepted =
            flush_runtime_presentation(&application_diagnostics) && application_accepted;
    }
    m_system_layouts.refresh();

    const bool host_publication_failed = !application_accepted || !application_diagnostics.empty();
    if (!application_diagnostics.empty()) {
        core::append_diagnostics(result.diagnostics, std::move(application_diagnostics));
        result.disposition = runtime::RuntimeInputDisposition::Failed;
    }
    if (!application_accepted)
        result.disposition = runtime::RuntimeInputDisposition::Failed;

    if (m_running_game) {
        if (host_publication_failed) {
            (void)m_running_game->session().settle_profile_host_transaction(false);
        } else if (result.accepted() && !m_runtime_presentation.mandatory_assets_pending() &&
                   !m_pending_runtime_publication) {
            auto diagnostics = m_running_game->session().settle_profile_host_transaction(true);
            if (!diagnostics.empty()) {
                retain_runtime_diagnostics(HostFrameStage::AdvanceRuntime, diagnostics);
                core::append_diagnostics(result.diagnostics, std::move(diagnostics));
            }
        }
    }

    if (result.accepted()) {
        if (input.holds<core::ReplayPlaybackInput>()) {
            const bool replay_audio = m_running_game->session().audio_replay_active();
            std::erase_if(
                m_pending_runtime_inputs, [replay_audio](const PendingGameHostInput& pending) {
                    const auto* batch = pending.input.get_if<core::ControllerCommandBatchInput>();
                    return (batch && !batch->replay_ordinal) ||
                           pending.input.holds<core::CompleteStageActivityInput>() ||
                           (replay_audio &&
                            (pending.input.holds<core::CompleteAudioInput>() ||
                             pending.input.holds<core::CancelAudioInput>() ||
                             pending.input.holds<core::AcknowledgeAudioTerminationInput>()));
                });
            clear_stage_controller_input();
        }
        if (is_start_input(input))
            m_lifecycle_state = LoadedGameLifecycleState::Running;
        else if (stopping) {
            m_lifecycle_state = LoadedGameLifecycleState::Stopped;
            m_stage_controllers.reset();
        }
    }
    refresh_profile_projection();
    const bool game_completed =
        result.publication &&
        std::ranges::any_of(result.publication->observations.values, [](const auto& observation) {
            const auto* state = std::get_if<core::RuntimeStateObservation>(&observation);
            return state != nullptr && state->game_completed;
        });
    m_dispatch_active = false;
    if (result.accepted() && game_completed && m_system_layouts.game_active()) {
        auto returned = m_system_layouts.complete_game();
        if (!returned) {
            core::append_diagnostics(result.diagnostics, std::move(returned).error());
            result.disposition = runtime::RuntimeInputDisposition::Failed;
        }
    }
}

std::optional<core::LineVoicePosition> GameHost::line_voice_position() const
{
    if (!m_running_game)
        return std::nullopt;
    const auto& session = m_running_game->session();
    const auto voice = session.active_synchronized_line_voice();
    if (session.audio_replay_active() || !voice)
        return std::nullopt;
    const auto playhead = m_runtime_audio_adapter.voice_playhead(voice->operation);
    const auto speech = m_runtime_audio_adapter.prepared_speech(voice->operation);
    if (!playhead.available() || !speech)
        return std::nullopt;
    return core::sample_line_voice(
        m_running_game->package().project(), session.presentation_state(), session.runtime_locale(),
        voice->cue_id, voice->next_cue_id, voice->operation, *speech, *playhead.position_ms);
}

void GameHost::update_expression_voice()
{
    auto& session = m_running_game->session();
    auto position = line_voice_position();
    // A seek hides the playhead for a few frames. Keep the face until the same Voice reports again.
    if (!position && m_expression_voice && !session.audio_replay_active() &&
        m_runtime_audio_adapter.voice_operation_pending(m_expression_voice->operation))
        return;
    m_expression_voice = position;
    session.set_line_voice_position(std::move(position));
}

namespace {
bool has_controllers(const core::StageSnapshot& snapshot)
{
    return std::ranges::any_of(snapshot.stages, [](const auto& stage) {
        return std::ranges::any_of(stage.nodes, [](const auto& node) {
            return std::ranges::any_of(node.attachments, [](const auto& attachment) {
                return std::holds_alternative<core::StageControllerAttachment>(attachment);
            });
        });
    });
}
} // namespace

bool GameHost::advance(GameHostAdvanceInput input)
{
    if (!m_running_game)
        return true;

    m_runtime_audio_adapter.set_gameplay_paused(input.effective_gameplay_pause.paused);
    m_running_game->session().set_effective_gameplay_pause(
        std::move(input.effective_gameplay_pause));
    if (m_lifecycle_state != LoadedGameLifecycleState::Running || !input.runtime_input_admitted ||
        m_dependencies.host_values.host_suspended || m_backend_reset_active) {
        clear_stage_controller_input();
        return true;
    }

    if (m_running_game_presentation_port && !m_pending_runtime_replacement &&
        !mandatory_assets_pending())
        m_running_game_presentation_port->flush_stage_impulses();

    m_runtime_audio_adapter.advance_audio_sources(input.frame_clock.gameplay_delta,
                                                  input.frame_clock.unscaled_presentation_delta);

    // Dispatch may retire the currently realized frame, so retain its logical
    // motion sample before advancing the runtime.
    const bool retain_samples =
        m_stage_controllers || (m_runtime_publication && m_runtime_publication->stages &&
                                has_controllers(*m_runtime_publication->stages));
    const auto stage_samples = input.stage_samples && retain_samples
                                   ? *input.stage_samples
                                   : core::StageEvaluationSamples{};
    const auto motion_samples = input.stage_motion_samples && retain_samples
                                    ? std::optional{*input.stage_motion_samples}
                                    : std::nullopt;

    // Existing presentation/audio backends advance after this runtime stage. Keep operations
    // accepted by frame inputs staged until that backend update finishes so newly created work does
    // not consume a presentation tick in the same frame.
    const bool previous_defer_presentation_flush = m_defer_presentation_flush;
    m_defer_presentation_flush = true;
    const bool pending_accepted = dispatch_pending_runtime_inputs();
    // A queued controller command or other frame input can begin mandatory
    // admission after the frame was admitted. Leave that transaction for the
    // presentation flush; never submit a clock tick into its closed gate.
    if (m_lifecycle_state != LoadedGameLifecycleState::Running || mandatory_assets_pending()) {
        clear_stage_controller_input();
        m_defer_presentation_flush = previous_defer_presentation_flush;
        return pending_accepted;
    }
    update_expression_voice();
    auto clock_advance = submit_runtime_input(core::RuntimeInputMessage{core::AdvanceTimeInput{
        input.frame_clock.gameplay_delta, input.frame_clock.unscaled_presentation_delta}});
    advance_stage_controllers(input.frame_clock, stage_samples, motion_samples);
    m_defer_presentation_flush = previous_defer_presentation_flush;
    return clock_advance.accepted() && pending_accepted;
}

void GameHost::advance_stage_controllers(
    const core::RuntimeClockUpdate& clock, const core::StageEvaluationSamples& stage_samples,
    const std::optional<core::StageMotionNodeSamples>& motion_samples)
{
    if (m_lifecycle_state == LoadedGameLifecycleState::Running && m_runtime_publication &&
        m_runtime_publication->stages && !mandatory_assets_pending() &&
        m_running_game->session().controller_snapshot_settled()) {
        const auto snapshot = m_runtime_publication->stages;
        if (has_controllers(*snapshot) && !m_stage_controllers) {
            m_stage_controllers =
                std::make_unique<StageControllerHost>(&m_stage_controller_work_counts);
            auto initialized = m_stage_controllers->initialize(
                m_running_game->package().project(), m_dependencies.content_assets,
                m_dependencies.script_debug_sink,
                [this](const core::AssetId& asset) {
                    return m_dependencies.runtime_ui.controller_cursor_image_ready(asset);
                },
                m_dependencies.controller_transient_admission,
                [this](core::StageOccurrenceId owner, const core::AssetId& asset,
                       core::LayoutClockDomain clock, double gain, double pan,
                       const std::optional<core::ControllerSfxSpatial>& spatial) {
                    return m_runtime_audio_adapter.play_controller_sfx(owner, asset, clock, gain,
                                                                       pan, spatial);
                },
                [this](core::StageOccurrenceId owner) {
                    m_runtime_audio_adapter.retire_controller(owner);
                });
            if (initialized)
                m_stage_controllers->set_model_pose_lookup(
                    m_dependencies.controller_model_pose_lookup);
            m_stage_controllers->set_outputs(m_dependencies.controller_outputs);
            m_stage_controllers->set_stage_impulse_sink(
                [this](core::StageOccurrenceId node, const core::StageImpulse& impulse) {
                    if (m_dependencies.controller_stage_impulse && m_running_game &&
                        !m_running_game->session().controller_replay_active())
                        m_dependencies.controller_stage_impulse(node, impulse);
                });
            m_stage_controllers->set_particle_burst_sink(
                [this](core::StageOccurrenceId node, std::uint32_t count) {
                    if (m_dependencies.controller_particle_burst && m_running_game &&
                        !m_running_game->session().controller_replay_active())
                        m_dependencies.controller_particle_burst(node, count);
                });
            m_stage_controllers->set_ui_event_admission(
                [this](core::LayoutMountOccurrenceId sender, core::StageOccurrenceId receiver) {
                    return admits_stage_event(sender, receiver);
                });
            m_stage_controllers->set_audio_trigger([this](core::StageOccurrenceId source) {
                m_runtime_audio_adapter.trigger_audio_source(source);
            });
            m_stage_controllers->set_character_blink_trigger([this](core::StageOccurrenceId node) {
                if (!m_dependencies.controller_character_blink_trigger)
                    return true;
                if (m_running_game && m_running_game->session().controller_replay_active())
                    return true;
                return m_dependencies.controller_character_blink_trigger(node);
            });
            if (!initialized) {
                report_runtime_diagnostics(HostFrameStage::AdvanceRuntime,
                                           one({.code = "stage.controller_vm_initialization",
                                                .message = initialized.error().message}));
                m_stage_controllers.reset();
                if (snapshot->activity && !m_running_game->session().controller_replay_active()) {
                    const auto& activity = *snapshot->activity;
                    enqueue_runtime_input(
                        core::CompleteStageActivityInput{activity.session,
                                                         activity.owner,
                                                         activity.handle,
                                                         core::StageActivitySettlement::Faulted,
                                                         {},
                                                         {},
                                                         {}});
                    (void)dispatch_pending_runtime_inputs();
                }
            }
        }
        if (m_stage_controllers) {
            if (m_runtime_layouts.evaluate_input_policy().gameplay ==
                presentation::GameplayInputDisposition::BlockedByLayout)
                m_stage_controllers->clear_input();
            m_stage_controllers->set_locale(m_running_game->runtime_locale());
            auto& gateway = m_running_game->session().gateway();
            runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
            m_stage_controllers->set_motion_sample(motion_samples ? &*motion_samples : nullptr);
            auto frame = m_stage_controllers->advance(*snapshot, clock, issuer, stage_samples);
            m_stage_controllers->set_motion_sample(nullptr);
            report_runtime_diagnostics(HostFrameStage::AdvanceRuntime,
                                       std::move(frame.diagnostics));
            if (!m_running_game->session().controller_replay_active())
                for (auto& batch : frame.batches)
                    enqueue_runtime_input(std::move(batch));
            if (frame.activity_completion && !m_running_game->session().controller_replay_active())
                enqueue_runtime_input(std::move(*frame.activity_completion));
            (void)dispatch_pending_runtime_inputs();
        }
    } else if (m_stage_controllers)
        m_stage_controllers->clear_input();
    reveal_stage_activity();
}

void GameHost::reveal_stage_activity()
{
    const auto& modal = m_runtime_layouts.modal_activity();
    if (!modal.handle || modal.revealed || m_pending_runtime_publication || !m_stage_controllers ||
        !m_runtime_publication || !m_runtime_publication->stages)
        return;
    const auto& stages = *m_runtime_publication->stages;
    if (!stages.activity || stages.activity->handle != *modal.handle ||
        !m_stage_controllers->activity_continues(stages))
        return;
    // onshow and the first visible frame must already see the values on_mount wrote.
    publish_layout_huds();
    const auto activity = *stages.activity;
    auto revealed = m_runtime_layouts.reveal_modal_activity();
    if (revealed)
        return;
    retain_runtime_diagnostics(HostFrameStage::UpdatePresentation, revealed.error());
    if (!m_running_game->session().controller_replay_active())
        enqueue_runtime_input(
            core::CompleteStageActivityInput{activity.session,
                                             activity.owner,
                                             activity.handle,
                                             core::StageActivitySettlement::Faulted,
                                             {},
                                             {},
                                             {}});
}

void GameHost::enter_stage_activity()
{
    const auto& modal = m_runtime_layouts.modal_activity();
    if (!modal.handle || modal.revealed || m_dispatch_active || m_defer_presentation_flush ||
        m_backend_reset_active || m_lifecycle_state != LoadedGameLifecycleState::Running ||
        m_dependencies.host_values.host_suspended)
        return;
    // Assets finished after this frame's Controller update. Run on_mount now, with no elapsed time,
    // so the Activity can end before it is drawn.
    auto clock = m_dependencies.host_values.frame_clock;
    clock.sanitized_host_delta = clock.unscaled_presentation_delta = clock.gameplay_delta = {};
    m_defer_presentation_flush = true;
    advance_stage_controllers(clock, {}, std::nullopt);
    m_defer_presentation_flush = false;
}

std::optional<core::StageMountKey> GameHost::unrevealed_activity_stage() const
{
    const auto& modal = m_runtime_layouts.modal_activity();
    if (!modal.handle || modal.revealed || !m_runtime_publication ||
        !m_runtime_publication->stages || !m_runtime_publication->stages->activity)
        return std::nullopt;
    return m_runtime_publication->stages->activity->mount;
}

const std::map<core::StageOccurrenceId, core::StageControllerSample>&
GameHost::stage_controller_samples() const noexcept
{
    static const std::map<core::StageOccurrenceId, core::StageControllerSample> empty;
    return m_stage_controllers ? m_stage_controllers->samples() : empty;
}

void GameHost::refresh_live_video_soundtracks()
{
    if (m_running_game)
        m_project_audio_assets.install_live_video(m_running_game->package().project(),
                                                  m_running_game->package().prepared_media(),
                                                  m_running_game->runtime_locale());
}

void GameHost::present_stage_acoustics(core::StageAcousticFrame frame)
{
    m_runtime_audio_adapter.present_acoustics(
        std::move(frame),
        m_runtime_publication ? m_runtime_publication->presentation.current_room : std::nullopt);
}

std::shared_ptr<const core::StageSnapshot>
GameHost::compose_controller_transients(std::shared_ptr<const core::StageSnapshot> base) const
{
    return m_stage_controllers ? m_stage_controllers->compose_transients(std::move(base)) : base;
}

bool GameHost::stage_controller_capture_active() const noexcept
{
    return m_stage_controllers && m_stage_controllers->capture_active();
}

bool GameHost::has_stage_controller_cursor_requests() const noexcept
{
    return m_stage_controllers && m_stage_controllers->has_cursor_requests() &&
           m_lifecycle_state == LoadedGameLifecycleState::Running && m_running_game &&
           !mandatory_assets_pending() && m_running_game->session().controller_snapshot_settled();
}

std::optional<core::StageControllerCursorSelection>
GameHost::stage_controller_cursor(Vec2 normalized_pointer,
                                  const std::optional<core::SpatialHitResult>& hit) const
{
    if (!has_stage_controller_cursor_requests() || !m_runtime_publication ||
        !m_runtime_publication->stages)
        return std::nullopt;
    return m_stage_controllers->cursor(*m_runtime_publication->stages, normalized_pointer, hit);
}

void GameHost::clear_stage_controller_input() noexcept
{
    if (m_stage_controllers)
        m_stage_controllers->clear_input();
}

void GameHost::focus_stage_display(std::optional<core::StageSurfaceEndpoint> display)
{
    if (m_stage_controllers)
        m_stage_controllers->focus_display(std::move(display));
}

bool GameHost::stage_display_capture_active() const noexcept
{
    return m_stage_controllers && m_stage_controllers->display_capture_active();
}

void GameHost::leave_stage_display() noexcept
{
    if (m_stage_controllers)
        m_stage_controllers->leave_display();
}

void GameHost::clear_stage_controller_analog() noexcept
{
    if (m_stage_controllers)
        m_stage_controllers->clear_analog();
}

bool GameHost::route_stage_controller_key(core::StageControllerKey key, bool down,
                                          bool gameplay_paused,
                                          const core::StageEvaluationSamples* samples,
                                          const core::StageMotionNodeSamples* motion,
                                          bool semantic_arbitrated, bool semantic_cancel)
{
    if (!m_stage_controllers || !m_running_game || !m_runtime_publication ||
        !m_runtime_publication->stages || m_lifecycle_state != LoadedGameLifecycleState::Running ||
        mandatory_assets_pending() || !m_running_game->session().controller_snapshot_settled() ||
        m_dependencies.host_values.host_suspended || m_backend_reset_active) {
        clear_stage_controller_input();
        return false;
    }
    auto& gateway = m_running_game->session().gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    const core::StageEvaluationSamples empty;
    m_stage_controllers->set_motion_sample(motion);
    auto result = m_stage_controllers->route_key(
        *m_runtime_publication->stages, key, down, gameplay_paused, issuer,
        samples ? *samples : empty, false, semantic_arbitrated, semantic_cancel);
    m_stage_controllers->set_motion_sample(nullptr);
    report_runtime_diagnostics(HostFrameStage::AdvanceRuntime, std::move(result.diagnostics));
    if (!m_running_game->session().controller_replay_active())
        for (auto& batch : result.batches)
            enqueue_runtime_input(std::move(batch));
    if (result.activity_completion && !m_running_game->session().controller_replay_active())
        enqueue_runtime_input(std::move(*result.activity_completion));
    return result.consumed;
}

bool GameHost::route_stage_controller_action(std::string_view action, bool pressed,
                                             bool gameplay_paused,
                                             const core::StageEvaluationSamples* samples,
                                             const core::StageMotionNodeSamples* motion)
{
    if (!m_stage_controllers || !m_running_game || !m_runtime_publication ||
        !m_runtime_publication->stages || m_lifecycle_state != LoadedGameLifecycleState::Running ||
        mandatory_assets_pending() || !m_running_game->session().controller_snapshot_settled() ||
        m_dependencies.host_values.host_suspended || m_backend_reset_active) {
        clear_stage_controller_input();
        return false;
    }
    auto& gateway = m_running_game->session().gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    const core::StageEvaluationSamples empty;
    m_stage_controllers->set_motion_sample(motion);
    auto result =
        m_stage_controllers->route_action(*m_runtime_publication->stages, action, pressed,
                                          gameplay_paused, issuer, samples ? *samples : empty);
    m_stage_controllers->set_motion_sample(nullptr);
    report_runtime_diagnostics(HostFrameStage::AdvanceRuntime, std::move(result.diagnostics));
    if (!m_running_game->session().controller_replay_active()) {
        for (auto& batch : result.batches)
            enqueue_runtime_input(std::move(batch));
        if (result.activity_completion)
            enqueue_runtime_input(std::move(*result.activity_completion));
    }
    return result.consumed;
}

void GameHost::update_stage_controller_pointer(std::optional<Vec2> pointer, bool gameplay_paused)
{
    if (m_stage_controllers && m_runtime_publication && m_runtime_publication->stages)
        m_stage_controllers->update_pointer(*m_runtime_publication->stages, pointer,
                                            gameplay_paused);
}

void GameHost::update_stage_controller_analog(const core::StageControllerAnalogState& state,
                                              bool gameplay_paused) noexcept
{
    if (!m_stage_controllers || !m_running_game || !m_runtime_publication ||
        !m_runtime_publication->stages || m_lifecycle_state != LoadedGameLifecycleState::Running ||
        mandatory_assets_pending() || !m_running_game->session().controller_snapshot_settled() ||
        m_dependencies.host_values.host_suspended || m_backend_reset_active) {
        clear_stage_controller_analog();
        return;
    }
    m_stage_controllers->update_analog(*m_runtime_publication->stages, state, gameplay_paused);
}

bool GameHost::route_stage_controller_pointer(const WorldPointerEvent& event,
                                              const std::optional<core::SpatialHitResult>& hit,
                                              bool gameplay_paused,
                                              const core::StageEvaluationSamples* samples,
                                              const core::StageMotionNodeSamples* motion)
{
    if (!m_stage_controllers || !m_running_game || !m_runtime_publication ||
        !m_runtime_publication->stages || m_lifecycle_state != LoadedGameLifecycleState::Running ||
        mandatory_assets_pending() || !m_running_game->session().controller_snapshot_settled() ||
        m_dependencies.host_values.host_suspended || m_backend_reset_active) {
        clear_stage_controller_input();
        return false;
    }
    auto& gateway = m_running_game->session().gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    const core::StageEvaluationSamples empty;
    m_stage_controllers->set_motion_sample(motion);
    auto result =
        m_stage_controllers->route_pointer(*m_runtime_publication->stages, event, hit,
                                           gameplay_paused, issuer, samples ? *samples : empty);
    m_stage_controllers->set_motion_sample(nullptr);
    report_runtime_diagnostics(HostFrameStage::AdvanceRuntime, std::move(result.diagnostics));
    if (!m_running_game->session().controller_replay_active())
        for (auto& batch : result.batches)
            enqueue_runtime_input(std::move(batch));
    if (result.activity_completion && !m_running_game->session().controller_replay_active())
        enqueue_runtime_input(std::move(*result.activity_completion));
    return result.consumed;
}

bool GameHost::dispatch_pending_runtime_inputs()
{
    if (!m_running_game)
        return false;
    if (m_pending_runtime_replacement)
        return true;

    bool accepted = true;
    auto pending = std::move(m_pending_runtime_inputs);
    m_pending_runtime_inputs.clear();
    std::vector<PendingGameHostInput> deferred;
    bool defer_remaining = false;
    for (std::size_t index = 0; index < pending.size(); ++index) {
        auto& pending_input = pending[index];
        if (!accepts(pending_input.session_generation, pending_input.backend_generation)) {
            retain_runtime_diagnostics(
                HostFrameStage::AdvanceRuntime,
                one({.code = "host.stale_deferred_runtime_input",
                     .message = "Deferred runtime input belongs to a replaced session or backend "
                                "generation"}));
            continue;
        }
        if (const auto* batch = pending_input.input.get_if<core::ControllerCommandBatchInput>();
            batch && !batch->replay_ordinal && m_running_game->session().controller_replay_active())
            continue;
        if (pending_input.input.holds<core::CompleteStageActivityInput>() &&
            m_running_game->session().controller_replay_active())
            continue;
        if (m_running_game->session().audio_replay_active() &&
            (pending_input.input.holds<core::CompleteAudioInput>() ||
             pending_input.input.holds<core::CancelAudioInput>() ||
             pending_input.input.holds<core::AcknowledgeAudioTerminationInput>()))
            continue;
        // A queued input can begin mandatory admission mid-drain. Preserve
        // subsequent inputs (including backend completion acknowledgements)
        // instead of submitting them to the closed gate and losing them.
        // Controller/Composition messages also require a settled logical
        // snapshot even when the asset gate is open.
        if (defer_remaining ||
            (m_runtime_presentation.mandatory_assets_pending() &&
             !is_stop_input(pending_input.input) &&
             !replaces_runtime_generation(pending_input.input)) ||
            (!m_running_game->session().controller_snapshot_settled() &&
             (pending_input.input.holds<core::CompositionSignalInput>() ||
              pending_input.input.holds<core::ControllerCommandBatchInput>() ||
              pending_input.input.holds<core::CompleteStageActivityInput>()))) {
            defer_remaining = true;
            deferred.push_back(std::move(pending_input));
            continue;
        }
        // Consecutive direction changes are still one traversal of the same
        // logical timeline. Simulate clamped moves before hydrating, rather
        // than losing the opposite-direction request to the new generation.
        const auto is_step = [](const core::RuntimeInputMessage& value) {
            return value.holds<core::RollbackInput>() || value.holds<core::RollforwardInput>();
        };
        if (is_step(pending_input.input) && index + 1 < pending.size() &&
            is_step(pending[index + 1].input) &&
            pending[index + 1].session_generation == pending_input.session_generation &&
            pending[index + 1].backend_generation == pending_input.backend_generation) {
            const auto& session = m_running_game->session();
            const auto& original = session.checkpoint_service().rollback_history();
            std::optional<runtime::RuntimeRollbackHistory> virtual_history;
            for (;;) {
                const auto& step = pending[index].input;
                const auto* target =
                    virtual_history
                        ? (step.holds<core::RollbackInput>()
                               ? virtual_history->backward_target(
                                     std::get<core::RollbackInput>(step.value).steps)
                               : virtual_history->forward_target(
                                     std::get<core::RollforwardInput>(step.value).steps))
                        : session.rollback_target(step);
                if (target)
                    virtual_history = original.fork_at(target->id);
                if (index + 1 == pending.size() || !is_step(pending[index + 1].input) ||
                    pending[index + 1].session_generation != pending_input.session_generation ||
                    pending[index + 1].backend_generation != pending_input.backend_generation)
                    break;
                ++index;
            }
            if (virtual_history) {
                const auto from = original.backward_depth();
                const auto to = virtual_history->backward_depth();
                if (from == to)
                    continue;
                pending_input.input =
                    from > to ? core::RuntimeInputMessage{core::RollbackInput{from - to}}
                              : core::RuntimeInputMessage{core::RollforwardInput{to - from}};
            }
        }
        auto result =
            submit_runtime_input(pending_input.session_generation, std::move(pending_input.input));
        accepted = result.accepted() && accepted;
        if (m_pending_runtime_replacement) {
            auto& retained = m_pending_runtime_replacement->previous_inputs;
            retained.insert(retained.end(), std::make_move_iterator(pending.begin() + index + 1),
                            std::make_move_iterator(pending.end()));
            break;
        }
    }
    m_pending_runtime_inputs.insert(m_pending_runtime_inputs.begin(),
                                    std::make_move_iterator(deferred.begin()),
                                    std::make_move_iterator(deferred.end()));
    return accepted;
}

bool GameHost::flush_runtime_presentation(core::Diagnostics* diagnostics)
{
    if (!m_running_game)
        return true;
    if (m_pending_runtime_replacement) {
        auto settled = settle_runtime_replacement();
        if (settled && diagnostics)
            core::append_diagnostics(*diagnostics, settled->diagnostics);
        return !settled || settled->accepted();
    }

    bool accepted = true;
    auto active_text = m_runtime_presentation.set_active_text_phase(
        m_dependencies.runtime_ui.active_text_presentation_phase(),
        m_dependencies.runtime_ui.active_text_line_wait());
    if (!active_text.empty()) {
        retain_runtime_diagnostics(HostFrameStage::UpdatePresentation, active_text);
        if (diagnostics)
            core::append_diagnostics(*diagnostics, active_text);
        accepted = false;
    }

    auto flushed = m_runtime_presentation.flush();
    retain_runtime_diagnostics(HostFrameStage::UpdatePresentation, flushed.advisories);
    const bool profile_admission_boundary =
        flushed.operation_publication.has_value() || m_pending_runtime_publication.has_value();
    if (flushed.operation_publication) {
        auto& publication = *flushed.operation_publication;
        const bool settled = m_running_game->session().settle_presentation_publication(
            publication.operation, publication.admitted);
        auto profile_diagnostics = m_running_game->session().take_profile_diagnostics();
        if (!profile_diagnostics.empty()) {
            retain_runtime_diagnostics(HostFrameStage::AdvanceRuntime, profile_diagnostics);
        }
        if (!publication.admitted) {
            // Rollback invalidates disposable state even when the restored
            // canonical Stage retains the very same occurrence identities.
            const bool discard_controllers = settled && bool(m_stage_controllers);
            if (discard_controllers)
                m_stage_controllers.reset();
            if (!settled) {
                for (auto& fallback : publication.fallback_cancel_inputs)
                    enqueue_runtime_input(std::move(fallback));
            }
            if (m_running_game_presentation_port && m_runtime_publication)
                m_running_game_presentation_port->restore_snapshot(
                    m_runtime_publication->presentation);
            if (discard_controllers && m_runtime_publication && m_runtime_publication->stages &&
                m_dependencies.controller_transient_admission) {
                auto restored =
                    m_dependencies.controller_transient_admission(*m_runtime_publication->stages);
                if (!restored)
                    core::append_diagnostics(flushed.diagnostics, std::move(restored).error());
            }
        }
    }
    if (!flushed.diagnostics.empty()) {
        retain_runtime_diagnostics(HostFrameStage::UpdatePresentation, flushed.diagnostics);
        if (diagnostics)
            core::append_diagnostics(*diagnostics, flushed.diagnostics);
        if (!m_runtime_presentation.mandatory_assets_pending() &&
            (!flushed.operation_publication || !flushed.operation_publication->admitted)) {
            m_pending_runtime_publication.reset();
            m_pending_runtime_publication_events.clear();
        }
        accepted = false;
    }
    for (auto& input : flushed.inputs)
        enqueue_runtime_input(std::move(input));
    if ((flushed.diagnostics.empty() ||
         (flushed.operation_publication && flushed.operation_publication->admitted)) &&
        !m_runtime_presentation.mandatory_assets_pending() && m_pending_runtime_publication) {
        core::Diagnostics publication_diagnostics;
        accepted = commit_pending_runtime_publication(publication_diagnostics) && accepted;
        if (!publication_diagnostics.empty()) {
            retain_runtime_diagnostics(HostFrameStage::UpdatePresentation, publication_diagnostics);
            if (diagnostics)
                core::append_diagnostics(*diagnostics, publication_diagnostics);
            accepted = false;
        }
    }
    if (!m_dispatch_active && profile_admission_boundary &&
        !m_runtime_presentation.mandatory_assets_pending()) {
        const bool admitted =
            accepted && (!flushed.operation_publication || flushed.operation_publication->admitted);
        auto profile_diagnostics =
            m_running_game->session().settle_profile_host_transaction(admitted);
        if (!profile_diagnostics.empty())
            retain_runtime_diagnostics(HostFrameStage::AdvanceRuntime, profile_diagnostics);
        refresh_profile_projection();
    }
    enter_stage_activity();
    return accepted;
}

void GameHost::poll_runtime_presentation()
{
    if (!m_running_game || m_pending_runtime_replacement)
        return;

    auto presentation = m_runtime_presentation.poll_audio();
    if (!presentation.diagnostics.empty())
        retain_runtime_diagnostics(HostFrameStage::UpdatePresentation, presentation.diagnostics);
    for (auto& input : presentation.inputs)
        enqueue_runtime_input(std::move(input));
}

void GameHost::enqueue_runtime_input(core::RuntimeInputMessage input)
{
    enqueue_runtime_input(m_session_generation, m_backend_generation, std::move(input));
}

void GameHost::enqueue_runtime_input(GameSessionGeneration session_generation,
                                     BackendGeneration backend_generation,
                                     core::RuntimeInputMessage input)
{
    if (!m_pending_runtime_inputs.empty()) {
        auto& previous = m_pending_runtime_inputs.back();
        if (previous.session_generation == session_generation &&
            previous.backend_generation == backend_generation) {
            const auto combine = [&]<class T>() {
                auto* queued = previous.input.get_if<T>();
                const auto* next = input.get_if<T>();
                if (!queued || !next)
                    return false;
                // No request can traverse more than the engine history cap.
                constexpr auto cap = core::compiled::RollbackSettings::max_steps_cap;
                queued->steps =
                    std::min<std::size_t>(cap, std::min<std::size_t>(cap, queued->steps) +
                                                   std::min<std::size_t>(cap, next->steps));
                return true;
            };
            if (combine.template operator()<core::RollbackInput>() ||
                combine.template operator()<core::RollforwardInput>())
                return;
        }
    }
    m_pending_runtime_inputs.push_back({session_generation, backend_generation, std::move(input)});
}

bool GameHost::suspend_host() noexcept
{
    if (m_dependencies.host_values.host_suspended)
        return false;
    m_dependencies.host_values.host_suspended = true;
    return true;
}

bool GameHost::resume_host() noexcept
{
    if (!m_dependencies.host_values.host_suspended)
        return false;
    m_dependencies.host_values.host_suspended = false;
    return true;
}

bool GameHost::begin_backend_reset() noexcept
{
    if (m_backend_reset_active || m_pending_runtime_replacement)
        return false;
    m_backend_reset_active = true;
    advance_backend_generation();
    m_pending_runtime_inputs.clear();
    if (m_running_game) {
        if (m_running_game->session().cancel_pending_presentation_publication())
            m_stage_controllers.reset();
        if (m_running_game_presentation_port && m_runtime_publication)
            m_running_game_presentation_port->restore_snapshot(m_runtime_publication->presentation);
    }
    m_pending_runtime_publication.reset();
    m_pending_runtime_publication_events.clear();
    m_runtime_presentation.terminate(core::PresentationCancellationReason::ExplicitRequest);
    return true;
}

core::Result<void, core::Diagnostics> GameHost::finish_backend_reset()
{
    if (!m_backend_reset_active)
        return core::Result<void, core::Diagnostics>::success();
    if (!m_running_game || !m_runtime_publication) {
        m_backend_reset_active = false;
        return core::Result<void, core::Diagnostics>::success();
    }

    core::Diagnostics diagnostics;
    if (m_dependencies.layout_realizer) {
        auto recreated = m_dependencies.layout_realizer->apply_layout_realization(
            RecreateLayoutRealizationsRequest{
                .host_generation = host_generation(m_session_generation),
                .backend_generation = m_backend_generation,
            });
        if (recreated.disposition == LayoutRealizationDisposition::Failed ||
            recreated.disposition == LayoutRealizationDisposition::RejectedStale) {
            core::append_diagnostics(diagnostics, std::move(recreated.diagnostics));
        }
    }
    auto reconciled =
        m_runtime_presentation.reconcile_publication(m_runtime_publication->presentation);
    if (!reconciled.empty()) {
        retain_runtime_diagnostics(HostFrameStage::UpdatePresentation, reconciled);
        core::append_diagnostics(diagnostics, std::move(reconciled));
    }
    if (!diagnostics.empty())
        return core::Result<void, core::Diagnostics>::failure(std::move(diagnostics));
    if (!flush_runtime_presentation(&diagnostics) || !diagnostics.empty())
        return core::Result<void, core::Diagnostics>::failure(std::move(diagnostics));
    m_backend_reset_active = false;
    return core::Result<void, core::Diagnostics>::success();
}

void GameHost::shutdown() noexcept
{
    if (m_shutdown)
        return;
    m_shutdown = true;
    advance_session_generation();
    advance_backend_generation();
    detach_runtime_bindings();
    m_runtime_presentation.finish_replacement(false);
    m_runtime_presentation.terminate(core::PresentationCancellationReason::OwnerEnded);
    if (m_running_game_presentation_port)
        m_running_game_presentation_port->detach();
    m_pending_runtime_replacement.reset();
    m_running_game.reset();
    m_project_scripts.reset();
    m_running_game_presentation_port.reset();
    clear_loaded_game_state();
    if (m_profile_repository) {
        auto flushed = m_profile_repository->shutdown();
        if (!flushed)
            retain_runtime_diagnostics(HostFrameStage::AdvanceRuntime, flushed.error());
        m_profile_repository.reset();
        m_save_slots = m_fallback_save_slots;
    }
    m_preview_save_slots.reset();
    m_save_slots = m_fallback_save_slots;
    m_backend_reset_active = false;
    m_dependencies.host_values.host_suspended = false;
    m_lifecycle_state = LoadedGameLifecycleState::Empty;
}

void GameHost::advance_session_generation() noexcept
{
    m_stage_controllers.reset();
    if (const auto next = m_session_generation.next())
        m_session_generation = *next;
}

VnPlaybackFrame GameHost::vn_playback_frame() const
{
    VnPlaybackFrame frame;
    frame.generation = m_session_generation.number();
    frame.accepted_choices = m_accepted_vn_choices;
    if (!m_running_game || !m_runtime_publication ||
        m_lifecycle_state != LoadedGameLifecycleState::Running ||
        m_system_layouts.current_screen() != core::RuntimeShellScreen::None)
        return frame;
    const auto& publication = *m_runtime_publication;
    if (publication.stages && publication.stages->activity)
        return frame;
    if (!publication.active_scene && !publication.active_dialogue)
        return frame;
    frame.context = VnPlaybackContext::Transition;
    const auto& view = publication.gameplay_ui;
    frame.paused = view.effective_gameplay_pause.paused || mandatory_assets_pending();
    if ((view.scene && view.scene->choice) || (view.dialogue && view.dialogue->choice)) {
        frame.context = VnPlaybackContext::Choice;
        return frame;
    }
    const auto& session = m_running_game->session();
    const auto& blocker = session.presentation_state().blocker();
    const auto* wait = blocker ? std::get_if<core::InputFlowBlocker>(&*blocker) : nullptr;
    const bool text = view.scene ? (view.scene->text && view.scene->text_step)
                                 : (view.dialogue && view.dialogue->line && view.dialogue->segment);
    // A candidate's live kernel may already have moved past the retained
    // publication. Never associate its wait/cues with the predecessor UI.
    if (!wait || !text || mandatory_assets_pending() || m_pending_runtime_publication)
        return frame;
    frame.context = VnPlaybackContext::Text;
    frame.line = VnLineOccurrence{frame.generation, wait->handle.number(),
                                  std::string(session.runtime_locale())};
    frame.manual_advance = view.dialogue && view.dialogue->manual_advance;
    if (const auto identity = session.current_text_identity())
        frame.seen = session.profile_state().seen().contains(*identity);
    frame.voice_pending =
        session.has_queued_line_voice_operations() ||
        std::ranges::any_of(session.current_line_voice_operations(), [this](auto operation) {
            return m_runtime_audio_adapter.voice_operation_pending(operation);
        });
    return frame;
}

void GameHost::advance_backend_generation() noexcept
{
    if (const auto next = m_backend_generation.next())
        m_backend_generation = *next;
}

void GameHost::detach_runtime_bindings() noexcept
{
    m_dependencies.runtime_ui.bind_input_sink(nullptr);
    m_runtime_ui_input_sink.reset();
    m_retired_runtime_ui_input_sinks.clear();
    m_dependencies.runtime_ui.set_startup_context(
        core::PersistableValue{core::PersistableValue::Object{}});
    m_dependencies.runtime_ui.clear_gameplay_ui_values();
    m_dependencies.runtime_ui.apply_profile_values(std::nullopt);
    m_dependencies.runtime_ui.clear_runtime_shell_view();
    m_dependencies.runtime_ui.set_runtime_notification({});
    m_dependencies.runtime_ui.clear_typed_runtime_diagnostics();
    m_dependencies.runtime_ui.clear_gameplay_cursor();
    m_system_layouts.reset();
    m_runtime_layouts.reset();
    m_project_audio_assets.clear();
    m_dependencies.script_certifier.clear_project_data_assets();
}

void GameHost::clear_loaded_game_state() noexcept
{
    m_pending_runtime_replacement.reset();
    m_stage_controllers.reset();
#if !defined(NDEBUG)
    m_smoke_capture_dialogue_advance = false;
    m_smoke_dialogue_advance.reset();
#endif
    m_pending_runtime_inputs.clear();
    m_runtime_publication.reset();
    m_pending_runtime_publication.reset();
    m_pending_runtime_publication_events.clear();
    m_runtime_events.clear();
    m_runtime_observations = {};
    m_runtime_diagnostics.clear();
    m_runtime_diagnostic_records.clear();
    m_compiled_project_path.clear();
}

void GameHost::bind_runtime_ui_input_sink()
{
    m_retired_runtime_ui_input_sinks.clear();
    if (m_runtime_ui_input_sink)
        m_retired_runtime_ui_input_sinks.push_back(std::move(m_runtime_ui_input_sink));
    m_runtime_ui_input_sink = std::make_unique<RuntimeUiInputAdapter>(*this, m_session_generation);
    m_dependencies.runtime_ui.bind_input_sink(m_runtime_ui_input_sink.get());
}

void GameHost::deliver_runtime_ui_events(std::span<const runtime::RuntimeEvent> events)
{
    for (const auto& event : events) {
        if (const auto* notification = std::get_if<runtime::NotificationEvent>(&event))
            m_dependencies.runtime_ui.set_runtime_notification(notification->message);
    }
}

core::Diagnostics GameHost::seed_preview_profile(const core::ProfileStateSeed& seed)
{
    if (!m_ephemeral_preview || !m_running_game || m_dispatch_active || m_backend_reset_active ||
        mandatory_assets_pending())
        return one({.code = "preview.profile_unavailable",
                    .message = "Profile seeding requires a settled isolated preview."});
    auto diagnostics = m_running_game->session().seed_profile_state(seed);
    if (diagnostics.empty())
        refresh_profile_projection();
    return diagnostics;
}

core::Diagnostics GameHost::set_preview_rollback_enabled(bool enabled)
{
    if (!m_ephemeral_preview || !m_running_game || m_dispatch_active || m_backend_reset_active ||
        mandatory_assets_pending())
        return one({.code = "preview.rollback_unavailable",
                    .message = "Rollback capture requires a settled isolated preview."});
    if (enabled && !m_running_game->package().project().settings().rollback.enabled)
        return one({.code = "preview.rollback_policy_disabled",
                    .message = "The Project disables Rollback."});
    m_running_game->set_rollback_capture_enabled(enabled);
    if (m_runtime_publication) {
        m_running_game->session().project_rollback_availability(m_runtime_publication->gameplay_ui);
        (void)m_dependencies.runtime_ui.apply_gameplay_ui_values(RuntimeUiGameplayValues{
            m_runtime_publication->revision.number(), m_runtime_publication->gameplay_ui,
            m_running_game->startup_context()});
    }
    return {};
}

void GameHost::refresh_profile_projection()
{
    if (!m_running_game) {
        m_dependencies.runtime_ui.apply_profile_values(std::nullopt);
        return;
    }
    const auto& project = m_running_game->package().project();
    const auto& state = m_running_game->session().profile_state();
    const core::MessageRealizer realizer(project.localization());
    const auto text = [&](const std::optional<core::MessageRef>& ref) {
        if (ref) {
            auto realized = realizer.realize({ref->id, m_running_game->runtime_locale()});
            if (realized)
                return std::move(realized->text);
        }
        return std::string{};
    };
    RuntimeUiProfileValues view{
        .unlocks = {},
        .properties = state.properties(),
        .seen_count = state.seen().size(),
        .pending_durable_flush =
            m_profile_repository && m_profile_repository->pending_durable_flush(),
        .seen_content = state.seen(),
    };
    for (const auto& [id, definition] : project.profile_declarations().unlocks) {
        std::string url;
        if (definition.asset) {
            if (const auto* asset =
                    project.resolve_asset(*definition.asset, m_running_game->runtime_locale())) {
                url = asset->path;
                if (!url.starts_with("project:/") && !url.starts_with("system:/"))
                    url.insert(0, "project:/");
            }
        }
        view.unlocks.push_back({id, definition.kind, text(definition.title),
                                text(definition.description), definition.asset,
                                state.unlocked().contains(id), std::move(url)});
    }
    m_dependencies.runtime_ui.apply_profile_values(std::move(view));
}

runtime::RuntimeDispatchResult
GameHost::stale_runtime_input_result(GameSessionGeneration generation)
{
    runtime::RuntimeDispatchResult result;
    result.disposition = runtime::RuntimeInputDisposition::Failed;
    result.diagnostics =
        one({.code = "host.stale_runtime_input_generation",
             .message = "Runtime input generation " + std::to_string(generation.number()) +
                        " was replaced by generation " +
                        std::to_string(m_session_generation.number())});
    retain_runtime_diagnostics(HostFrameStage::AdvanceRuntime, result.diagnostics);
    return result;
}

runtime::RuntimeDispatchResult GameHost::lifecycle_noop_result() const noexcept
{
    runtime::RuntimeDispatchResult result;
    result.disposition = runtime::RuntimeInputDisposition::Handled;
    return result;
}

void GameHost::retain_runtime_diagnostics(HostFrameStage stage,
                                          const core::Diagnostics& diagnostics)
{
    if (diagnostics.empty())
        return;

    m_runtime_diagnostics.insert(m_runtime_diagnostics.end(), diagnostics.begin(),
                                 diagnostics.end());
    for (const auto& diagnostic : diagnostics) {
        m_runtime_diagnostic_records.push_back({stage, diagnostic});
        if (m_dependencies.diagnostic_sink)
            m_dependencies.diagnostic_sink(stage, diagnostic);
    }
    m_dependencies.runtime_ui.append_typed_runtime_diagnostics(diagnostics);
}

void GameHost::report_runtime_diagnostics(HostFrameStage stage, core::Diagnostics diagnostics)
{
    retain_runtime_diagnostics(stage, diagnostics);
}

bool GameHost::apply_runtime_publication(const runtime::RuntimePublication& publication,
                                         std::span<const runtime::RuntimeEvent> events,
                                         core::Diagnostics& application_diagnostics)
{
    auto presentation = m_runtime_presentation.reconcile_publication(publication.presentation);
    if (!presentation.empty()) {
        retain_runtime_diagnostics(HostFrameStage::UpdatePresentation, presentation);
        core::append_diagnostics(application_diagnostics, std::move(presentation));
        return false;
    }
    if (m_runtime_presentation.mandatory_assets_pending()) {
        m_pending_runtime_publication = publication;
        m_pending_runtime_publication_events.assign(events.begin(), events.end());
        return true;
    }
    return publish_runtime_publication(publication, events, application_diagnostics);
}

bool GameHost::publish_runtime_publication(const runtime::RuntimePublication& publication,
                                           std::span<const runtime::RuntimeEvent> events,
                                           core::Diagnostics& application_diagnostics,
                                           bool replace_ui)
{
    bool accepted = true;

    m_runtime_publication = publication;
    if (m_running_game)
        m_running_game->session().project_rollback_availability(m_runtime_publication->gameplay_ui);
    if (m_stage_controllers) {
        if (publication.stages)
            m_stage_controllers->retire_unmounted(*publication.stages);
        else
            m_stage_controllers.reset();
    }
    m_runtime_events.assign(events.begin(), events.end());
    m_runtime_observations = publication.observations;
    auto prediction_diagnostics =
        publication.active_scene ? m_runtime_presentation.update_active_scene_prediction(
                                       publication.active_scene, publication.prediction_context)
        : publication.active_dialogue
            ? m_runtime_presentation.update_active_dialogue_prediction(
                  publication.active_dialogue, publication.prediction_context)
        : publication.resident_room_prediction
            ? m_runtime_presentation.update_resident_room_prediction(
                  publication.resident_room_prediction, publication.prediction_context)
            : m_runtime_presentation.update_active_scene_prediction(std::nullopt,
                                                                    publication.prediction_context);
    if (!prediction_diagnostics.empty()) {
        retain_runtime_diagnostics(HostFrameStage::UpdatePresentation, prediction_diagnostics);
        // Prediction is speculative: its warnings must not fail the input that published them.
        std::erase_if(prediction_diagnostics, [](const core::Diagnostic& diagnostic) {
            return diagnostic.severity != core::ErrorSeverity::Error &&
                   diagnostic.severity != core::ErrorSeverity::Fatal;
        });
        core::append_diagnostics(application_diagnostics, std::move(prediction_diagnostics));
    }
    if (replace_ui && !application_diagnostics.empty())
        return false;
    const RuntimeUiGameplayValues values{
        publication.revision.number(), m_runtime_publication->gameplay_ui,
        m_running_game ? m_running_game->startup_context()
                       : core::PersistableValue{core::PersistableValue::Object{}}};
    if (!(replace_ui ? m_dependencies.runtime_ui.replace_gameplay_ui_values(values)
                     : m_dependencies.runtime_ui.apply_gameplay_ui_values(values))) {
        auto diagnostics = one({.code = "host.runtime_ui_publication_rejected",
                                .message = "RuntimeUI rejected immutable gameplay UI values for "
                                           "publication revision " +
                                           std::to_string(publication.revision.number())});
        retain_runtime_diagnostics(HostFrameStage::UpdateRuntimeUi, diagnostics);
        core::append_diagnostics(application_diagnostics, std::move(diagnostics));
        accepted = false;
    }

    return accepted;
}

bool GameHost::commit_pending_runtime_publication(core::Diagnostics& application_diagnostics)
{
    if (!m_pending_runtime_publication)
        return true;
    auto publication = std::move(*m_pending_runtime_publication);
    auto events = std::move(m_pending_runtime_publication_events);
    m_pending_runtime_publication.reset();
    m_pending_runtime_publication_events.clear();
    const bool accepted = publish_runtime_publication(publication, events, application_diagnostics);
    deliver_runtime_ui_events(events);
    return accepted;
}

core::Result<void, core::Diagnostics> GameHost::attach_runtime_bindings(bool show_title)
{
    if (!m_running_game)
        return core::Result<void, core::Diagnostics>::failure(
            one({.code = "host.game_binding_runtime_missing",
                 .message = "Runtime bindings require an active running game"}));

    bind_runtime_ui_input_sink();
    if (m_runtime_publication &&
        !m_dependencies.runtime_ui.apply_gameplay_ui_values(RuntimeUiGameplayValues{
            m_runtime_publication->revision.number(), m_runtime_publication->gameplay_ui,
            m_running_game->startup_context()})) {
        return core::Result<void, core::Diagnostics>::failure(
            one({.code = "host.game_binding_runtime_ui_rejected",
                 .message = "RuntimeUI rejected the current immutable gameplay UI values"}));
    }
    deliver_runtime_ui_events(m_runtime_events);

    auto initialized_shell = m_system_layouts.initialize(show_title);
    if (!initialized_shell)
        return initialized_shell;

    if (show_title) {
        const auto& project = m_running_game->package().project();
        const auto& identity = project.identity();
        const auto& title_screen = project.settings().title_screen;
        m_dependencies.runtime_ui.bind_title_document(
            title_screen.show_project_title ? identity.name : std::string{}, title_screen.subtitle,
            title_screen.start_label);
    }
    return core::Result<void, core::Diagnostics>::success();
}

} // namespace noveltea::host
