#pragma once

#include "host/audio_preview_adapter.hpp"
#include "host/focused_preview_presenter.hpp"
#include "host/game_host.hpp"

#include "noveltea/core/editor_preview_contracts.hpp"
#include "noveltea/core/editor_runtime_protocol.hpp"
#include "noveltea/preview_bridge.hpp"
#include "noveltea/render/material.hpp"
#include "noveltea/renderer.hpp"
#include "noveltea/script/script_runtime.hpp"
#include "noveltea/surface.hpp"
#include "ui/rmlui/runtime_ui.hpp"

#include <cstddef>
#include <cstdint>
#include <compare>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace noveltea::host {

class LayoutRealizer;
class ScreenshotService;

struct PreviewRuntimeHandle {
    GameSessionGeneration session_generation;
    BackendGeneration backend_generation;
    auto operator<=>(const PreviewRuntimeHandle&) const = default;
};

struct PreviewDocumentRequest {
    std::string rml;
    std::string source_url = "preview://layout/current.rml";
};

struct PreviewLuaRequest {
    std::string source;
    std::string chunk_name = "editor_preview.lua";
};

struct PreviewMutationResult {
    bool accepted = false;
    std::string kind;
    std::string id;
    std::string message;
    std::optional<core::RuntimeValue> old_value;
    std::optional<core::RuntimeValue> new_value;
};

struct PreviewPresentationFastForwardResult {
    core::PresentationFastForwardDisposition disposition =
        core::PresentationFastForwardDisposition::Idle;
    std::vector<core::RuntimeInputMessage> inputs;
    core::Diagnostics diagnostics;
};

struct PreviewRollbackStatus {
    bool enabled = false;
    std::size_t rollback_depth = 0;
    std::size_t rollforward_depth = 0;
    std::size_t retained_bytes = 0;
    std::size_t memory_budget_bytes = 0;
};

struct PreviewPlayerReply {
    std::optional<PreviewRollbackStatus> rollback;
};

class PreviewHost final {
public:
    struct Dependencies {
        GameHost& game_host;
        RuntimeUI& runtime_ui;
        script::ScriptRuntime& scripts;
        Renderer& renderer;
        ScreenshotService* screenshots = nullptr;
        ShaderMaterialProject& shader_materials;
        assets::AssetManager& assets;
        AssetWorldPresentationResourceResolver* world_resources = nullptr;
        StagePresentationBackend* stage = nullptr;
        decltype(FocusedPreviewPresenter::Dependencies::admit_stage) admit_stage;
        AudioSystem& audio_backend;
        LayoutRealizer& layout_realizer;
        std::function<bool(GameHostLoadRequest)> load_game;
        std::function<core::Result<void, core::Diagnostics>(
            const core::editor::TypedEditorAuthoredPreviewEnvironment&)>
            apply_authored_environment;
        std::function<core::Result<void, core::Diagnostics>()> clear_authored_environment;
        std::function<core::Result<std::function<void()>, core::Diagnostics>(
            const core::editor::TypedEditorAuthoredPreviewEnvironment&)>
            prepare_authored_environment;
        std::function<core::Result<std::function<void()>, core::Diagnostics>()>
            prepare_clear_authored_environment;
        std::function<core::Result<void, core::Diagnostics>(
            const core::editor::TypedFocusedRoomPreviewEnvironment&)>
            apply_focused_environment;
        std::function<core::Result<std::function<void()>, core::Diagnostics>(
            const core::editor::TypedFocusedRoomPreviewEnvironment&, bool workspace_viewport)>
            prepare_focused_environment;
        std::function<void(const core::editor::TypedFocusedRoomPreviewEnvironment*)>
            bind_candidate_environment;
        decltype(FocusedPreviewPresenter::Dependencies::workspace_viewport)
            focused_workspace_viewport = {};
        std::function<void()> world_presentation_changed;
        bool& preview_running;
        StagePresentationBackend::Admission admit_live_stage;
        std::function<void(const script::ScriptDebugMessage&)> controller_debug_sink;
        std::function<core::DiagnosticResult<void>()> enable_controller_audio;
        std::function<void(std::string)> controller_trace_sink;
        std::function<core::Result<void, core::Diagnostics>(std::optional<std::string>)>
            set_voice_locale;
    };

    explicit PreviewHost(Dependencies dependencies) noexcept;
    ~PreviewHost();

    [[nodiscard]] bool load_project(const std::string& logical_path);
    [[nodiscard]] bool reset();
    [[nodiscard]] bool reload();
    [[nodiscard]] bool start();
    [[nodiscard]] bool stop();
    [[nodiscard]] bool step(double delta_seconds);
    [[nodiscard]] std::vector<core::AssetId> deferred_videos() const;
    [[nodiscard]] std::vector<core::AssetId> simulated_videos() const;
    [[nodiscard]] std::uint64_t deferred_video_wait_generation() const noexcept;
    [[nodiscard]] bool install_prepared_video(core::PreparedVideo video,
                                              std::uint64_t expected_session_generation,
                                              std::uint64_t expected_wait_generation);
    [[nodiscard]] bool install_placeholder_video(core::PlaceholderVideo placeholder,
                                                 std::uint64_t expected_session_generation,
                                                 std::uint64_t expected_wait_generation);

    [[nodiscard]] PreviewRuntimeHandle runtime_handle() const noexcept;
    [[nodiscard]] bool accepts(PreviewRuntimeHandle handle) const noexcept;
    [[nodiscard]] bool dispatch(PreviewRuntimeHandle handle, core::RuntimeInputMessage input);
    [[nodiscard]] core::Result<PreviewPlayerReply, core::Diagnostics>
    player_request(const core::editor::PreviewPlayerRequest& request);
    [[nodiscard]] bool dispatch(core::RuntimeInputMessage input);

    [[nodiscard]] bool continue_dialogue();
    [[nodiscard]] bool select_dialogue_choice(const core::DialogueEdgeId& edge);
    [[nodiscard]] bool select_scene_choice(const core::SceneChoiceOptionId& option);
    [[nodiscard]] bool navigate(const core::RoomExitId& exit);
    [[nodiscard]] bool select_subjects(std::vector<core::compiled::InteractionSubject> subjects);
    [[nodiscard]] bool primary_activate(core::compiled::InteractionSubject subject);
    [[nodiscard]] bool open_verb_menu(core::compiled::InteractionSubject subject);
    [[nodiscard]] bool clear_subject_selection();
    [[nodiscard]] bool run_interaction(const std::string& verb_id,
                                       std::vector<core::InteractionSubjectBinding> bindings);

    [[nodiscard]] PreviewMutationResult set_variable(const std::string& variable_id,
                                                     core::RuntimeValue value);
    [[nodiscard]] PreviewMutationResult reset_variable(const std::string& variable_id);
    [[nodiscard]] PreviewMutationResult teleport_room(const std::string& room_id);
    [[nodiscard]] PreviewMutationResult create_runtime_instance(const std::string& kind,
                                                                const std::string& source_kind,
                                                                const std::string& source_id);
    [[nodiscard]] PreviewMutationResult
    replace_runtime_instance_configuration(const std::string& kind, const std::string& instance_id,
                                           const std::string& source_kind,
                                           const std::string& source_id);
    [[nodiscard]] PreviewMutationResult
    clear_runtime_instance_configuration(const std::string& kind, const std::string& instance_id);
    [[nodiscard]] PreviewMutationResult destroy_runtime_instance(const std::string& kind,
                                                                 const std::string& instance_id);
    [[nodiscard]] PreviewMutationResult
    retarget_runtime_room_exit(const std::string& room_id, const std::string& exit_id,
                               const std::string& target_room_id);

    [[nodiscard]] bool begin_recording();
    [[nodiscard]] bool end_recording();
    [[nodiscard]] bool clear_recording();
    [[nodiscard]] bool undo_recording_step();
    [[nodiscard]] bool replay_recording();

    [[nodiscard]] PreviewPresentationFastForwardResult fast_forward_presentation_once();

    [[nodiscard]] bool load_document(PreviewDocumentRequest request);
    [[nodiscard]] bool execute_lua(PreviewLuaRequest request);
    [[nodiscard]] bool apply_editor_document(core::editor::TypedEditorPreviewDocument document);
    [[nodiscard]] bool
    apply_focused_editor_document(core::editor::FocusedEditorDocumentRequest request);
    [[nodiscard]] bool
    begin_tracked_focused_apply(core::editor::FocusedEditorDocumentRequest request);
    [[nodiscard]] std::optional<core::editor::FocusedApplyResult>
    poll_focused_apply(std::string_view request_id, std::uint64_t apply_sequence);
    [[nodiscard]] bool
    apply_stage_transform_delta(const core::editor::StageTransformDeltaRequest& request);
#if defined(NOVELTEA_ENABLE_EDITOR_VIEWPORT) && NOVELTEA_ENABLE_EDITOR_VIEWPORT
    [[nodiscard]] bool
    apply_stage_transient_patch(const core::editor::StageTransientPatchRequest& request);
    [[nodiscard]] bool
    clear_stage_transient_patch(const core::editor::StageTransientClearRequest& request);
#endif
    [[nodiscard]] bool
    set_focused_preview_sample_time(const core::editor::FocusedPreviewSampleTimeRequest& request);
    [[nodiscard]] bool
    set_focused_controller_mode(const core::editor::FocusedControllerRequest& request)
    {
        return m_focused_presenter->set_controller_mode(request);
    }
    auto& simulation_transport() { return m_focused_presenter->simulation_transport(); }
    bool control_simulation(const core::editor::FocusedSimulationRequest& request)
    {
        return m_focused_presenter->control_simulation(request);
    }
    bool material_swatch() const noexcept { return m_focused_presenter->material_swatch(); }
    [[nodiscard]] bool realize_focused_controller_preview(const core::RuntimeClockUpdate& clock)
    {
        return m_focused_presenter->realize_controller_preview(clock);
    }
    [[nodiscard]] auto focused_controller_mode() const noexcept
    {
        return m_focused_presenter->controller_mode();
    }
    [[nodiscard]] bool focused_controller_playing() const noexcept
    {
        return m_focused_presenter->controller_playing();
    }
    [[nodiscard]] bool focused_controller_capture_active() const noexcept
    {
        return m_focused_presenter->focused_controller_capture_active();
    }
    [[nodiscard]] auto inspect_focused_controller(core::StageOccurrenceId occurrence) const noexcept
    {
        return m_focused_presenter->inspect_controller(occurrence);
    }
    [[nodiscard]] StageControllerHost* focused_pointer_lock_controllers() noexcept
    {
        return m_focused_presenter->pointer_lock_controllers();
    }
    [[nodiscard]] bool route_focused_controller_key(core::StageControllerKey key, bool down)
    {
        return m_focused_presenter->route_controller_key(key, down);
    }
    [[nodiscard]] bool
    route_focused_controller_pointer(const WorldPointerEvent& event,
                                     const std::optional<core::SpatialHitResult>& hit)
    {
        return m_focused_presenter->route_controller_pointer(event, hit);
    }
    void update_focused_controller_pointer(std::optional<Vec2> pointer)
    {
        m_focused_presenter->update_controller_pointer(pointer);
    }
    void update_focused_controller_analog(const core::StageControllerAnalogState& state) noexcept
    {
        m_focused_presenter->update_controller_analog(state);
    }
    void clear_focused_controller_input() noexcept
    {
        m_focused_presenter->clear_controller_input();
    }
    void clear_focused_controller_analog() noexcept
    {
        m_focused_presenter->clear_controller_analog();
    }
    void present_focused_preview_acoustics(core::StageAcousticFrame frame,
                                           const core::RuntimeClockUpdate& clock)
    {
        m_focused_presenter->present_preview_acoustics(std::move(frame), clock);
    }
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    bool set_focused_audio_audition(std::uint64_t generation,
                                    core::editor::FocusedAudioAction action,
                                    std::optional<core::StageOccurrenceId> node, bool workspace,
                                    core::StageViewOverrides views)
    {
        return m_focused_presenter->set_audio_audition(generation, action, node, workspace,
                                                       std::move(views));
    }
    [[nodiscard]] const core::StageAcousticFrame* focused_audio_acoustics() const noexcept
    {
        return m_focused_presenter->audition_acoustics();
    }
    [[nodiscard]] std::string_view focused_audio_state(const core::MountedStageNode& node,
                                                       bool video) const
    {
        return m_focused_presenter->audition_state(node, video);
    }
    void stop_focused_audio_audition() noexcept { m_focused_presenter->stop_audio_audition(); }
#endif
    void reset_focused_controller_preview() { m_focused_presenter->reset_controller_preview(); }
    void update_focused_preview();
    void clear_focused_preview() noexcept;
    void route_focused_runtime_input(core::RuntimeInputMessage input);
    [[nodiscard]] const FocusedContentOwnerState& focused_content_owner() const noexcept
    {
        return m_focused_presenter->committed_owner();
    }
    [[nodiscard]] const auto& focused_hotspot_focus() const noexcept
    {
        return m_focused_presenter->committed_hotspot_focus();
    }
    [[nodiscard]] const core::editor::TypedFocusedRoomWorldDefinition*
    focused_room_world() const noexcept
    {
        return m_focused_presenter->committed_room_world();
    }
    [[nodiscard]] bool request_screenshot(std::string path);
    [[nodiscard]] AudioVoiceHandle play_audio_sfx(const std::string& path, float volume = 1.0f,
                                                  float pitch = 1.0f);
    [[nodiscard]] AudioTrackHandle play_audio_track(const AudioTrackId& track_id,
                                                    const std::string& path, float volume = 1.0f,
                                                    bool loop = true);
    void stop_audio_track(const AudioTrackId& track_id, float fade_seconds = 0.0f);
    void stop_all_preview_audio(float fade_seconds = 0.0f);
    void update_audio_requests();

    [[nodiscard]] const std::optional<runtime::RuntimePublication>& publication() const noexcept;
    [[nodiscard]] const runtime::RuntimeObservationSnapshot& observations() const noexcept;
    [[nodiscard]] const std::vector<runtime::RuntimeEvent>& events() const noexcept;
    [[nodiscard]] const core::Diagnostics& runtime_diagnostics() const noexcept;
    [[nodiscard]] bool preview_running() const noexcept { return m_dependencies.preview_running; }
    [[nodiscard]] std::uint64_t host_generation() const noexcept { return m_host_generation; }
    [[nodiscard]] const char* active_shader_variant() const noexcept
    {
        return m_dependencies.renderer.active_shader_variant();
    }
    [[nodiscard]] const core::Diagnostics& preview_diagnostics() const noexcept
    {
        return m_preview_diagnostics;
    }
    [[nodiscard]] core::Diagnostics take_preview_diagnostics();
    void report_diagnostics(core::Diagnostics diagnostics);

private:
    void complete_focused_request(const core::editor::FocusedEditorDocumentRequest& request,
                                  std::string_view status,
                                  const core::Diagnostics& diagnostics = {});
    [[nodiscard]] bool running_game_available() const noexcept;
    void report_diagnostic(core::Diagnostic diagnostic);
    void emit_diagnostic(const core::Diagnostic& diagnostic) const;

    Dependencies m_dependencies;
    AudioPreviewAdapter m_audio_preview;
    AssetWorldPresentationResourceResolver m_fallback_world_resources;
    StagePresentationBackend m_fallback_stage;
    core::Diagnostics m_preview_diagnostics;
    std::uint64_t m_host_generation = 1;
    std::optional<core::editor::FocusedApplyResult> m_tracked_apply;
    std::unique_ptr<FocusedPreviewPresenter> m_focused_presenter;
};

} // namespace noveltea::host
