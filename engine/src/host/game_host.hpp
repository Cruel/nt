#pragma once

#include "host/layout_realization_contracts.hpp"
#include "host/project_audio_asset_resolver.hpp"
#include "host/runtime_host_contracts.hpp"
#include "host/runtime_ui_host.hpp"
#include "host/vn_playback_controller.hpp"

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/audio/audio_system.hpp"
#include "noveltea/core/gameplay_pause.hpp"
#include "noveltea/core/runtime_clock.hpp"
#include "noveltea/core/stage_controller_input.hpp"
#include "noveltea/core/runtime_user_settings.hpp"
#include "noveltea/core/typed_save_slot_store.hpp"
#include "noveltea/runtime/running_game.hpp"
#include "noveltea/runtime/runtime_identity.hpp"
#include "noveltea/runtime/runtime_ports.hpp"
#include "noveltea/runtime_audio_adapter.hpp"
#include "noveltea/cinematic_video_host.hpp"
#include "noveltea/presentation/runtime_layout_manager.hpp"
#include "noveltea/runtime_presentation_bridge.hpp"
#include "noveltea/presentation/runtime_system_layouts.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace noveltea {
struct WorldPointerEvent;
namespace core {
struct StageMotionNodeSamples;
}

class PresentationTransitionBackend;

namespace script {
class ScriptRuntime;
class StageControllerOutputs;
struct ScriptDebugMessage;
} // namespace script

namespace host {

class StageControllerHost;

struct GameSessionGenerationTag;
using GameSessionGeneration = runtime::RuntimeMonotonicId<GameSessionGenerationTag>;

enum class LoadedGameLifecycleState : std::uint8_t {
    Empty,
    Loaded,
    Running,
    Stopped,
};

struct GameHostHostValues {
    core::RuntimeClockUpdate frame_clock{};
    bool host_suspended = false;
    bool runtime_input_admitted = true;
};

struct PendingGameHostInput {
    GameSessionGeneration session_generation;
    BackendGeneration backend_generation;
    core::RuntimeInputMessage input;
};

struct GameHostAdvanceInput {
    core::RuntimeClockUpdate frame_clock{};
    core::EffectiveGameplayPause effective_gameplay_pause;
    bool runtime_input_admitted = true;
    const core::StageEvaluationSamples* stage_samples = nullptr;
    const core::StageMotionNodeSamples* stage_motion_samples = nullptr;
};

struct GameHostLoadRequest {
    std::string logical_path;
    std::string runtime_locale{};
    core::PersistableValue startup_context{core::PersistableValue::Object{}};
    bool load_title_screen = true;
    bool stop_runtime_after_load = true;
    bool allow_deferred_videos = false;
};

struct GameHostLoadHooks {
    std::function<core::Result<void, core::Diagnostics>(const runtime::RunningGame&,
                                                        const runtime::RuntimePublication&,
                                                        const assets::AssetManager&)>
        prepare_candidate;
    std::function<void()> detach_current_resources;
    std::function<core::Result<void, core::Diagnostics>(const runtime::RunningGame&,
                                                        const runtime::RuntimePublication&)>
        commit_candidate_resources;
    std::function<core::Result<void, core::Diagnostics>(const runtime::RunningGame&)>
        restore_previous_resources;
};

class GameHost final {
public:
    struct Dependencies {
        assets::AssetManager& content_assets;
        runtime::ScriptInvocationPort& script_invocations;
        core::TypedSaveSlotStore& save_slots;
        RuntimeUiHost& runtime_ui;
        LayoutRealizationSink* layout_realizer = nullptr;
        AudioSystem& audio;
        core::RuntimeClock& runtime_clock;
        GameHostHostValues& host_values;
        presentation::RuntimeSystemLayoutHost& system_layout_host;
        PresentationTransitionBackend* world_transitions = nullptr;
        script::ScriptRuntime& script_certifier;
        std::function<void(const script::ScriptDebugMessage&)> script_debug_sink;
        std::function<void(const script::ScriptDebugMessage&)> candidate_script_debug_sink;
        std::function<void()> runtime_session_replaced;
        std::function<void(HostFrameStage, const core::Diagnostic&)> diagnostic_sink;
        std::function<core::Result<void, core::Diagnostics>(const core::StageSnapshot&)>
            controller_transient_admission;
        std::function<std::shared_ptr<const core::ModelPoseInputs>(core::StageOccurrenceId)>
            controller_model_pose_lookup = {};
        std::function<void(core::StageOccurrenceId, const core::StageImpulse&)>
            controller_stage_impulse = {};
        const script::StageControllerOutputs* controller_outputs = nullptr;
        std::function<void(core::StageOccurrenceId, std::uint32_t)> controller_particle_burst = {};
        std::function<bool(core::StageOccurrenceId)> controller_character_blink_trigger = {};
    };

    explicit GameHost(Dependencies dependencies) noexcept;
    ~GameHost();

    GameHost(const GameHost&) = delete;
    GameHost& operator=(const GameHost&) = delete;
    GameHost(GameHost&&) = delete;
    GameHost& operator=(GameHost&&) = delete;

    [[nodiscard]] runtime::RunningGame* running_game() noexcept { return m_running_game.get(); }
    [[nodiscard]] const runtime::RunningGame* running_game() const noexcept
    {
        return m_running_game.get();
    }
    [[nodiscard]] std::optional<core::CheckpointThumbnailCaptureRequest>
    pending_checkpoint_thumbnail_capture() const noexcept;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    attach_checkpoint_thumbnail(const core::CheckpointThumbnailCaptureRequest& request,
                                core::SaveCheckpointThumbnail thumbnail);
    [[nodiscard]] bool discard_checkpoint_thumbnail_capture(
        const core::CheckpointThumbnailCaptureRequest& request) noexcept;
    void replace_running_game(std::unique_ptr<runtime::RunningGame> running_game) noexcept;
    void release_running_game() noexcept;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    load_compiled_project(GameHostLoadRequest request, const GameHostLoadHooks& hooks);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    load_compiled_project(GameHostLoadRequest request,
                          std::shared_ptr<assets::ZipAssetSource> runtime_package_source,
                          const GameHostLoadHooks& hooks);
    [[nodiscard]] runtime::RuntimeDispatchResult
    submit_runtime_input(core::RuntimeInputMessage input);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    prepare_locale_catalog(std::string_view locale);
    [[nodiscard]] runtime::RuntimeDispatchResult commit_runtime_locale(std::string locale);
    [[nodiscard]] runtime::RuntimeDispatchResult reconcile_committed_locale_cues();
    [[nodiscard]] runtime::RuntimeDispatchResult
    submit_runtime_input(GameSessionGeneration generation, core::RuntimeInputMessage input);
    [[nodiscard]] bool submit_runtime_ui_shell_command(core::RuntimeShellCommand command);
    [[nodiscard]] bool advance(GameHostAdvanceInput input);
    [[nodiscard]] const std::map<core::StageOccurrenceId, core::StageControllerSample>&
    stage_controller_samples() const noexcept;
    // Call once per drawn frame, after Reactive Drivers.
    void present_stage_acoustics(core::StageAcousticFrame frame);
    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t>
    stage_controller_work_counts() const noexcept
    {
        return m_stage_controller_work_counts;
    }
    [[nodiscard]] std::shared_ptr<const core::StageSnapshot>
    compose_controller_transients(std::shared_ptr<const core::StageSnapshot> base) const;
    [[nodiscard]] bool has_stage_controllers() const noexcept
    {
        return m_stage_controllers != nullptr;
    }
    [[nodiscard]] bool has_stage_controller_cursor_requests() const noexcept;
    [[nodiscard]] bool stage_controller_capture_active() const noexcept;
    // For pointer-lock arbitration with the platform. Null without a Controller VM.
    [[nodiscard]] StageControllerHost* pointer_lock_controllers() noexcept
    {
        return m_stage_controllers.get();
    }
    [[nodiscard]] std::optional<core::StageControllerCursorSelection>
    stage_controller_cursor(Vec2 normalized_pointer,
                            const std::optional<core::SpatialHitResult>& hit) const;
    void clear_stage_controller_input() noexcept;
    void clear_stage_controller_analog() noexcept;
    [[nodiscard]] bool
    route_stage_controller_key(core::StageControllerKey key, bool down, bool gameplay_paused,
                               const core::StageEvaluationSamples* samples,
                               const core::StageMotionNodeSamples* motion = nullptr,
                               bool semantic_arbitrated = false, bool semantic_cancel = false);
    [[nodiscard]] bool
    route_stage_controller_action(std::string_view action, bool pressed, bool gameplay_paused,
                                  const core::StageEvaluationSamples* samples,
                                  const core::StageMotionNodeSamples* motion = nullptr);
    void update_stage_controller_pointer(std::optional<Vec2> pointer, bool gameplay_paused);
    void update_stage_controller_analog(const core::StageControllerAnalogState& state,
                                        bool gameplay_paused) noexcept;
    void focus_stage_display(std::optional<core::StageSurfaceEndpoint> display);
    [[nodiscard]] bool stage_display_capture_active() const noexcept;
    void leave_stage_display() noexcept;
    [[nodiscard]] bool route_stage_controller_pointer(
        const WorldPointerEvent& event, const std::optional<core::SpatialHitResult>& hit,
        bool gameplay_paused, const core::StageEvaluationSamples* samples,
        const core::StageMotionNodeSamples* motion = nullptr);
    [[nodiscard]] bool dispatch_pending_runtime_inputs();
    [[nodiscard]] bool flush_runtime_presentation(core::Diagnostics* diagnostics = nullptr);
    [[nodiscard]] bool mandatory_assets_pending() const noexcept
    {
        return m_pending_runtime_replacement || m_runtime_presentation.mandatory_assets_pending();
    }
    [[nodiscard]] bool mandatory_assets_failed() const noexcept
    {
        return m_runtime_presentation.mandatory_assets_failed();
    }
    void poll_runtime_presentation();
    // Play may finish preparing a video after the game started.
    void refresh_live_video_soundtracks();
    void enqueue_runtime_input(core::RuntimeInputMessage input);
    void enqueue_runtime_input(GameSessionGeneration session_generation,
                               BackendGeneration backend_generation,
                               core::RuntimeInputMessage input);
    [[nodiscard]] bool suspend_host() noexcept;
    [[nodiscard]] bool resume_host() noexcept;
    [[nodiscard]] bool begin_backend_reset() noexcept;
    [[nodiscard]] core::Result<void, core::Diagnostics> finish_backend_reset();
    void shutdown() noexcept;

    [[nodiscard]] LoadedGameLifecycleState lifecycle_state() const noexcept
    {
        return m_lifecycle_state;
    }
    [[nodiscard]] GameSessionGeneration session_generation() const noexcept
    {
        return m_session_generation;
    }
    [[nodiscard]] VnPlaybackFrame vn_playback_frame() const;
    [[nodiscard]] core::SpeechSignalFrame
    take_speech_frame(bool gameplay_paused, const std::set<core::CharacterId>& talking_models = {})
    {
        auto frame = m_runtime_audio_adapter.take_speech_frame(talking_models);
        m_dependencies.runtime_ui.append_speech_signal(frame, gameplay_paused);
        return frame;
    }
    // Where the live Voice of the foreground Line stands in its text. Empty without matching
    // timing or a usable playhead. Independent of the player's text synchronization setting.
    [[nodiscard]] std::optional<core::LineVoicePosition> line_voice_position() const;
    [[nodiscard]] core::VoicePlayheadSample
    voice_playhead(core::AudioOperationId operation,
                   std::optional<std::uint64_t> expected_generation = std::nullopt) const noexcept
    {
        return m_runtime_audio_adapter.voice_playhead(operation, expected_generation);
    }
    [[nodiscard]] bool accepts(GameSessionGeneration generation) const noexcept
    {
        return generation == m_session_generation;
    }
    [[nodiscard]] BackendGeneration backend_generation() const noexcept
    {
        return m_backend_generation;
    }
    [[nodiscard]] bool accepts(GameSessionGeneration session_generation,
                               BackendGeneration backend_generation) const noexcept
    {
        return accepts(session_generation) && backend_generation == m_backend_generation;
    }
    void invalidate_session_generation() noexcept { advance_session_generation(); }

    [[nodiscard]] runtime::PresentationRuntimePort& presentation_port() noexcept
    {
        return m_runtime_presentation;
    }
    [[nodiscard]] const core::PresentationCheckpointStatus& checkpoint_status() const noexcept
    {
        return m_runtime_presentation.checkpoint_status();
    }

    [[nodiscard]] assets::AssetManager& content_assets() noexcept
    {
        return m_dependencies.content_assets;
    }
    [[nodiscard]] runtime::ScriptInvocationPort& script_invocations() noexcept
    {
        return m_dependencies.script_invocations;
    }
    [[nodiscard]] RuntimeUiHost& runtime_ui() noexcept { return m_dependencies.runtime_ui; }
    [[nodiscard]] LayoutRealizationSink* layout_realizer() const noexcept
    {
        return m_dependencies.layout_realizer;
    }
    [[nodiscard]] AudioSystem& audio() noexcept { return m_dependencies.audio; }
    [[nodiscard]] core::RuntimeClock& runtime_clock() noexcept
    {
        return m_dependencies.runtime_clock;
    }
    [[nodiscard]] const GameHostHostValues& host_values() const noexcept
    {
        return m_dependencies.host_values;
    }

    // Call once per frame before RuntimeUI updates, so a frame's writes reach it as one snapshot.
    void publish_layout_huds();
    // The published Activity Stage while it must stay off screen: its Controller has not run
    // on_mount yet, or ended the Activity there.
    [[nodiscard]] std::optional<core::StageMountKey> unrevealed_activity_stage() const;

    void bind_layout_realizer(LayoutRealizationSink* layout_realizer) noexcept
    {
        m_dependencies.layout_realizer = layout_realizer;
    }

    [[nodiscard]] core::TypedSaveSlotStore& save_slots() noexcept { return *m_save_slots; }
    void bind_save_slots(core::TypedSaveSlotStore& save_slots) noexcept
    {
        m_fallback_save_slots = &save_slots;
        if (!m_profile_repository)
            m_save_slots = &save_slots;
    }
    // Preview hosts never borrow player-owned storage. Each successful compiled
    // load owns fresh in-memory slots and defaults; session replacement preserves them.
    void enable_ephemeral_preview() noexcept
    {
        m_ephemeral_preview = true;
        m_profile_storage = nullptr;
    }
    [[nodiscard]] bool ephemeral_preview() const noexcept { return m_ephemeral_preview; }
    [[nodiscard]] core::Diagnostics seed_preview_profile(const core::ProfileStateSeed&);
    [[nodiscard]] core::Diagnostics set_preview_rollback_enabled(bool enabled);
    void bind_profile_storage(core::PlayerProfileStorage* storage) noexcept
    {
        m_profile_storage = m_ephemeral_preview ? nullptr : storage;
    }
    [[nodiscard]] const core::PlayerProfileRepository* profile_repository() const noexcept
    {
        return m_profile_repository.get();
    }
    [[nodiscard]] core::Result<void, core::Diagnostics>
    persist_runtime_user_settings(const core::RuntimeUserSettings& settings);
    using PrepareProfileSettings =
        std::function<core::Result<std::function<void()>, core::Diagnostics>(
            const core::RuntimeUserSettings&)>;
    // Called by the authorized Shell dispatcher, not the gameplay command gateway.
    [[nodiscard]] core::Result<void, core::Diagnostics>
    apply_confirmed_profile_command(const core::RuntimeShellCommand& command,
                                    const PrepareProfileSettings& prepare_settings);

    [[nodiscard]] const std::optional<runtime::RuntimePublication>&
    runtime_publication() const noexcept
    {
        return m_runtime_publication;
    }
#if !defined(NDEBUG)
    // Certification-only capture of an actual committed page transition.
    void arm_smoke_dialogue_advance_capture();
    [[nodiscard]] bool replay_smoke_dialogue_advance();
#endif
    [[nodiscard]] const std::vector<runtime::RuntimeEvent>& runtime_events() const noexcept
    {
        return m_runtime_events;
    }
    [[nodiscard]] const runtime::RuntimeObservationSnapshot& runtime_observations() const noexcept
    {
        return m_runtime_observations;
    }
    [[nodiscard]] const core::Diagnostics& runtime_diagnostics() const noexcept
    {
        return m_runtime_diagnostics;
    }
    [[nodiscard]] const std::vector<HostRuntimeDiagnosticRecord>&
    runtime_diagnostic_records() const noexcept
    {
        return m_runtime_diagnostic_records;
    }
    [[nodiscard]] const std::vector<PendingGameHostInput>& pending_runtime_inputs() const noexcept
    {
        return m_pending_runtime_inputs;
    }
    [[nodiscard]] RuntimePresentationBridge& runtime_presentation() noexcept
    {
        return m_runtime_presentation;
    }
    [[nodiscard]] const RuntimePresentationBridge& runtime_presentation() const noexcept
    {
        return m_runtime_presentation;
    }
    void advance_cinematic(double gameplay_dt_ms, bool gameplay_paused)
    {
        if (m_running_game) {
            for (const auto& control : m_running_game->session().take_cinematic_controls()) {
                if (control.kind == runtime::CinematicControlKind::SetVolume)
                    m_cinematic_host.set_active_volume(control.volume, control.video);
                else if (control.kind == runtime::CinematicControlKind::SetMuted)
                    m_cinematic_host.set_active_muted(control.muted, control.video);
            }
        }
        m_cinematic_host.advance(gameplay_dt_ms, gameplay_paused);
    }
    // Back to front.
    [[nodiscard]] std::vector<CinematicRenderFrame> cinematic_frames() const
    {
        return m_cinematic_host.render_frames();
    }
    [[nodiscard]] presentation::RuntimeLayoutManager& runtime_layouts() noexcept
    {
        return m_runtime_layouts;
    }
    [[nodiscard]] const presentation::RuntimeLayoutManager& runtime_layouts() const noexcept
    {
        return m_runtime_layouts;
    }
    [[nodiscard]] presentation::RuntimeSystemLayouts& system_layouts() noexcept
    {
        return m_system_layouts;
    }
    [[nodiscard]] const core::RuntimeUserSettings& runtime_user_settings() const noexcept
    {
        return m_runtime_user_settings;
    }
    void set_runtime_user_settings(core::RuntimeUserSettings settings) noexcept;
    [[nodiscard]] const std::string& compiled_project_path() const noexcept
    {
        return m_compiled_project_path;
    }
    [[nodiscard]] script::ScriptRuntime* project_script_runtime() noexcept
    {
        return m_project_scripts.get();
    }
    [[nodiscard]] const script::ScriptRuntime* project_script_runtime() const noexcept
    {
        return m_project_scripts.get();
    }
    void report_runtime_diagnostics(HostFrameStage stage, core::Diagnostics diagnostics);

private:
    class RunningGamePresentationPort;
    class RuntimeUiInputAdapter;
    struct PendingRuntimeReplacement;
    [[nodiscard]] std::optional<runtime::RuntimeDispatchResult> settle_runtime_replacement();

    void advance_session_generation() noexcept;
    void advance_backend_generation() noexcept;
    void update_expression_voice();
    void detach_runtime_bindings() noexcept;
    void clear_loaded_game_state() noexcept;
    void bind_runtime_ui_input_sink();
    [[nodiscard]] bool submit_runtime_ui_shell_command(GameSessionGeneration generation,
                                                       core::RuntimeShellCommand command);
    [[nodiscard]] bool dispatch_runtime_ui_layout_event(
        GameSessionGeneration generation, core::MountedLayoutOwner owner,
        const std::function<bool()>& dispatch, RuntimeUiLayoutEventCapture* capture = nullptr);
    void refresh_hud_mounts();
    void
    advance_stage_controllers(const core::RuntimeClockUpdate& clock,
                              const core::StageEvaluationSamples& stage_samples,
                              const std::optional<core::StageMotionNodeSamples>& motion_samples);
    void enter_stage_activity();
    void reveal_stage_activity();
    [[nodiscard]] bool admits_stage_event(core::LayoutMountOccurrenceId sender,
                                          core::StageOccurrenceId receiver);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    submit_stage_event(GameSessionGeneration generation, core::LayoutMountOccurrenceId sender,
                       std::string name, core::PersistableValue payload);
    void deliver_runtime_ui_events(std::span<const runtime::RuntimeEvent> events);
    void refresh_profile_projection();
    [[nodiscard]] core::Result<std::unique_ptr<runtime::RuntimeSessionCandidate>, core::Diagnostics>
    prepare_runtime_replacement_candidate(const core::RuntimeInputMessage& input,
                                          script::ScriptRuntime& candidate_scripts,
                                          RunningGamePresentationPort& candidate_presentation,
                                          const core::ProfileActivationTarget* profile = nullptr);
    [[nodiscard]] runtime::RuntimeDispatchResult
    replace_runtime_session(const core::RuntimeInputMessage& input);
    [[nodiscard]] runtime::RuntimeDispatchResult
    submit_generation_replacement(core::RuntimeInputMessage input);
    [[nodiscard]] runtime::RuntimeDispatchResult
    submit_regular_runtime_input(core::RuntimeInputMessage input, bool stopping);
    void rollback_runtime_locale(const std::string& previous_locale,
                                 core::Diagnostics& application_diagnostics);
    void finalize_runtime_dispatch(runtime::RuntimeDispatchResult& result,
                                   const core::RuntimeInputMessage& input, bool stopping);
    [[nodiscard]] runtime::RuntimeDispatchResult
    stale_runtime_input_result(GameSessionGeneration generation);
    [[nodiscard]] runtime::RuntimeDispatchResult lifecycle_noop_result() const noexcept;
    void retain_runtime_diagnostics(HostFrameStage stage, const core::Diagnostics& diagnostics);
    [[nodiscard]] bool apply_runtime_publication(const runtime::RuntimePublication& publication,
                                                 std::span<const runtime::RuntimeEvent> events,
                                                 core::Diagnostics& application_diagnostics);
    [[nodiscard]] bool publish_runtime_publication(const runtime::RuntimePublication& publication,
                                                   std::span<const runtime::RuntimeEvent> events,
                                                   core::Diagnostics& application_diagnostics,
                                                   bool replace_ui = false);
    [[nodiscard]] bool
    commit_pending_runtime_publication(core::Diagnostics& application_diagnostics);
    [[nodiscard]] core::Result<void, core::Diagnostics> attach_runtime_bindings(bool show_title);

    Dependencies m_dependencies;
    core::TypedSaveSlotStore* m_save_slots = nullptr;
    core::TypedSaveSlotStore* m_fallback_save_slots = nullptr;
    core::PlayerProfileStorage* m_profile_storage = nullptr;
    bool m_ephemeral_preview = false;
    std::unique_ptr<core::TypedMemorySaveSlotStore> m_preview_save_slots;
    // Repository lifetime encloses all sessions borrowing it.
    std::unique_ptr<core::PlayerProfileRepository> m_profile_repository;

    // Declaration order is intentional: the copied asset lookup outlives the audio adapter, and
    // the audio adapter outlives the presentation bridge that borrows it.
    ProjectAudioAssetResolver m_project_audio_assets;
    RuntimeAudioAdapter m_runtime_audio_adapter;
    CinematicVideoPlaybackHost m_cinematic_host;
    RuntimePresentationBridge m_runtime_presentation;
    presentation::RuntimeLayoutManager m_runtime_layouts;
    presentation::RuntimeSystemLayouts m_system_layouts;

    std::optional<runtime::RuntimePublication> m_runtime_publication;
    std::uint64_t m_accepted_vn_choices = 0;
    std::optional<core::LineVoicePosition> m_expression_voice;
#if !defined(NDEBUG)
    struct SmokeDialogueAdvance {
        core::AdvanceDialogueRevealInput input;
        core::DialogueFramePosition predecessor;
        std::string realized_text;
        GameSessionGeneration generation;
    };
    bool m_smoke_capture_dialogue_advance = false;
    std::optional<SmokeDialogueAdvance> m_smoke_dialogue_advance;
#endif
    std::optional<runtime::RuntimePublication> m_pending_runtime_publication;
    std::vector<runtime::RuntimeEvent> m_pending_runtime_publication_events;
    std::vector<runtime::RuntimeEvent> m_runtime_events;
    runtime::RuntimeObservationSnapshot m_runtime_observations;
    core::Diagnostics m_runtime_diagnostics;
    std::vector<HostRuntimeDiagnosticRecord> m_runtime_diagnostic_records;
    std::vector<PendingGameHostInput> m_pending_runtime_inputs;
    core::RuntimeUserSettings m_runtime_user_settings = core::RuntimeUserSettings::defaults();

    std::unique_ptr<RuntimeUiInputAdapter> m_runtime_ui_input_sink;
    std::vector<std::unique_ptr<RuntimeUiInputAdapter>> m_retired_runtime_ui_input_sinks;

    std::string m_compiled_project_path;
    GameSessionGeneration m_session_generation = *GameSessionGeneration::from_number(1);
    BackendGeneration m_backend_generation = *BackendGeneration::from_number(1);
    LoadedGameLifecycleState m_lifecycle_state = LoadedGameLifecycleState::Empty;
    bool m_dispatch_active = false;
    bool m_defer_presentation_flush = false;
    bool m_backend_reset_active = false;
    bool m_shutdown = false;
    std::pair<std::uint32_t, std::uint32_t> m_stage_controller_work_counts{};
    std::unique_ptr<StageControllerHost> m_stage_controllers;
    struct HudMount {
        core::LayoutMountOccurrenceId sender;
        core::StageOccurrenceId receiver;
    };
    std::vector<HudMount> m_hud_mounts;
    std::optional<std::pair<GameSessionGeneration, runtime::RuntimePublicationRevision>>
        m_hud_mounts_source;
    bool m_huds_published = false;
    std::unique_ptr<script::ScriptRuntime> m_project_scripts;
    std::unique_ptr<RunningGamePresentationPort> m_running_game_presentation_port;
    std::unique_ptr<runtime::RunningGame> m_running_game;
    std::unique_ptr<PendingRuntimeReplacement> m_pending_runtime_replacement;
};

} // namespace host
} // namespace noveltea
