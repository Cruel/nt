#pragma once

#include "noveltea/engine.hpp"
#include "noveltea/engine_tooling.hpp"

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/assets/mandatory_asset_gate.hpp"
#include "noveltea/audio/audio_system.hpp"
#include "noveltea/core/runtime_clock.hpp"
#include "noveltea/core/asset_telemetry.hpp"
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
#include "core/editor_asset_profiler_service.hpp"
#endif
#include "noveltea/core/typed_save_slot_store.hpp"
#include "devtools/debug_ui.hpp"
#include "host/debug_ui_command_executor.hpp"
#include "host/stage_controller_outputs.hpp"
#include "host/game_host.hpp"
#include "host/host_input_router.hpp"
#include "host/job_executor_bootstrap.hpp"
#include "host/layout_realizer.hpp"
#include "host/presentation_layout_reconciler.hpp"
#include "host/preview_host.hpp"
#include "host/screenshot_capture.hpp"
#include "noveltea/render/material.hpp"
#include "noveltea/devtools_console.hpp"
#include "noveltea/renderer.hpp"
#include "noveltea/runtime_preview_controller.hpp"
#include "noveltea/presentation/runtime_system_layouts.hpp"
#include "noveltea/script/script_runtime.hpp"
#include "ui/rmlui/runtime_ui.hpp"
#include "noveltea/world_presentation.hpp"
#include "noveltea/world_transition.hpp"
#include "noveltea/stage_presentation.hpp"
#include "noveltea/stage_transition.hpp"
#include "noveltea/stage_input.hpp"
#include "noveltea/platform.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace noveltea {
struct StageDrawPlan;

struct Engine::Impl final : private presentation::RuntimeSystemLayoutHost {
    Impl();

    void handle_events();
    [[nodiscard]] host::HostActionRoutingContext input_action_context();
    // Ambient samples plus running eases and Motion Tracks. Empty when none runs, or without a
    // Controller to read them.
    [[nodiscard]] std::optional<core::StageEvaluationSamples> controller_logical_samples() const;
    void dispatch_input_actions(std::span<const host::HostInputActionEvent> actions);
    void cancel_routed_touch(const host::NormalizedHostEvent& touch);
    bool throttle_frame_start();
    void finish_frame_timing_sample();
    void record_frame_perf_sample(const std::array<uint64_t, 7>& checkpoints);
    void service_normal_frame_jobs();
    void service_loading_frame_jobs();
    void service_pending_runtime_locale_change();
    [[nodiscard]] bool prepare_pending_runtime_locale_change(runtime::RunningGame& running_game);
    void commit_pending_runtime_locale_change(runtime::RunningGame& running_game);
    [[nodiscard]] bool commit_pending_runtime_locale_semantics(
        runtime::RunningGame& running_game, const std::string& target,
        const std::string& previous_locale, const assets::FontAssetConfig& previous_fonts);
    [[nodiscard]] bool publish_pending_runtime_locale_resources(
        runtime::RunningGame& running_game, const std::string& target,
        const std::string& previous_locale, const assets::FontAssetConfig& previous_fonts);
    void finish_pending_runtime_locale_change(runtime::RunningGame& running_game,
                                              const std::string& target);
    void fail_pending_runtime_locale_change(runtime::RunningGame& running_game,
                                            const std::string& target,
                                            const std::string& previous_locale,
                                            const core::Diagnostic& diagnostic);
    void poll_tooling_postprocess_assets();
    void begin_job_shutdown();
    bool service_job_shutdown();
    bool shutdown_jobs();
    uint32_t effective_frame_pace_cap() const;
    [[nodiscard]] core::EffectiveGameplayPause current_effective_gameplay_pause() const;
    [[nodiscard]] std::optional<core::EffectiveGameplayPause>
    update_host_clocks(double host_delta_seconds);
    void update_presentation_audio_backends(bool runtime_input_admitted);
    void realize_layouts_and_bind_ui();
    [[nodiscard]] bool using_live_stage() const noexcept;
    [[nodiscard]] bool using_stage() const noexcept;
    [[nodiscard]] bool focused_stage_edit_active() const noexcept;
    [[nodiscard]] StagePresentationBackend& active_stage() noexcept;
    [[nodiscard]] const StagePresentationBackend& active_stage() const noexcept;
    [[nodiscard]] StageInputController& active_stage_input() noexcept;
    [[nodiscard]] const StageInputController& active_stage_input() const noexcept;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    admit_focused_stage(const RealizedStageFrame& frame, bool candidate,
                        StagePresentationBackend& sampling_backend,
                        const core::editor::FocusedEditorDocumentRequest* request = nullptr);
    void apply_pending_debug_ui_commands();
    [[nodiscard]] devtools::DevtoolsSnapshot devtools_snapshot() const;
#if NOVELTEA_ENABLE_DEVTOOLS
    void sync_devtools_generations();
    void append_script_debug_message(const script::ScriptDebugMessage& message);
    void append_candidate_script_debug_message(const script::ScriptDebugMessage& message);
    void append_input_trace(const host::NormalizedHostEvent& event,
                            const host::HostInputRouteResult& routed,
                            const std::optional<WorldPointerEventResult>& world_result,
                            const devtools::TraceSpatialRouting& spatial);
#endif
    [[nodiscard]] host::CheckpointThumbnailCaptureContext
    checkpoint_thumbnail_capture_context() const;
    void render();
    [[nodiscard]] bool dispatch_runtime_input(const core::RuntimeInputMessage& input);
    void append_runtime_diagnostics(core::Diagnostics diagnostics);
    void sync_world_hotspot_cursor();
    // Answers Controller lock requests and keeps the platform mouse mode equal to their state.
    void sync_pointer_lock();
    [[nodiscard]] std::optional<core::StagePointerLockReason> pointer_lock_blocker(bool preview);
    void end_pointer_lock(core::StagePointerLockReason reason);
    void route_locked_pointer(const host::NormalizedHostEvent& event, bool gameplay_paused);
    [[nodiscard]] CameraFeedInputReason
    camera_feed_input_reason(const RuntimeUI::CameraFeedProducerIdentity& producer);
    void sync_camera_feed_input();
    void route_camera_feed_pointer(const host::NormalizedHostEvent& event,
                                   const RuntimeUiCameraFeedEvent& feed, bool gameplay_paused);
    void settle_layout_surface_pointer();
    void sync_layout_surface_eligibility();
    [[nodiscard]] core::Result<void, core::Diagnostics>
    render_stage_layout_surface(const StageSurfacePass& pass, const std::string& document,
                                bool preflight);
    void resize_stage_presentation();
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    [[nodiscard]] bool sync_focused_workspace_presentation(bool edit);
    [[nodiscard]] std::optional<Size> focused_replacement_workspace_viewport(
        const core::editor::FocusedEditorDocumentRequest& request,
        const core::editor::TypedFocusedRoomPreviewEnvironment& environment) const;
    void draw_focused_camera_preview();
    void draw_focused_output_inspection(StageDrawPlan& plan, const RealizedStageFrame* frame);
    bool m_focused_stage_resize_pending = false;
    bool m_focused_stage_resize_edit = false;
    std::optional<Rect> m_camera_preview;
    std::optional<Size> m_camera_preview_raster_extent;
    struct CameraPreviewSurface {
        Size size;
        bool depth;
        RenderSurfaceFormat requested_format;
        RenderSurfaceLease lease;
    };
    std::vector<CameraPreviewSurface> m_camera_preview_surfaces;
#endif
    void configure_assets(const EngineConfig& engine_config);
    bool load_project_shader_materials();
    bool load_compiled_project(const std::string& logical_path, bool load_title_screen = true,
                               bool stop_runtime_after_load = true,
                               bool allow_deferred_videos = false);
    [[nodiscard]] core::Result<void, core::Diagnostics> apply_authored_preview_environment(
        const core::editor::TypedEditorAuthoredPreviewEnvironment& environment);
    [[nodiscard]] PresentationSettings authored_preview_settings(
        const core::editor::TypedEditorAuthoredPreviewEnvironment& environment) const;
    [[nodiscard]] core::Result<std::function<void()>, core::Diagnostics>
    prepare_authored_preview_environment_commit(
        const core::editor::TypedEditorAuthoredPreviewEnvironment& environment,
        bool workspace_viewport = false);
    [[nodiscard]] core::Result<std::function<void()>, core::Diagnostics>
    prepare_clear_authored_preview_environment_commit();
    [[nodiscard]] core::Result<void, core::Diagnostics> clear_authored_preview_environment();
    [[nodiscard]] core::Result<core::MountedLayoutInstanceId, core::Diagnostics>
    mount_system_layout(core::compiled::SystemLayoutRole role,
                        core::MountedLayoutPolicy policy) override;
    [[nodiscard]] core::Result<presentation::RuntimeLayoutMountRequest, core::Diagnostics>
    system_layout_request(core::compiled::SystemLayoutRole role,
                          core::MountedLayoutPolicy policy) const;
    [[nodiscard]] core::Result<presentation::ProfileTitleLayoutInstances, core::Diagnostics>
    replace_profile_title_layouts(const presentation::LayoutPublicationAdmission& admit) override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_system_layout_visible(core::MountedLayoutInstanceId instance, bool visible) override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    unmount_system_layout(core::MountedLayoutInstanceId instance) override;
    [[nodiscard]] bool dispatch_shell_runtime_input(core::RuntimeInputMessage input) override;
    [[nodiscard]] core::Result<void, core::Diagnostics> set_runtime_ui_scale(double scale) override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_runtime_text_scale(double scale) override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_runtime_locale_change(std::string locale) override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_runtime_player_preference(const core::RuntimePlayerPreferenceChange& change) override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    apply_profile_shell_command(const core::RuntimeShellCommand& command) override;
    [[nodiscard]] core::RuntimeShellViewState
    build_runtime_shell_view(core::RuntimeShellScreen screen,
                             const std::optional<core::RuntimeShellConfirmation>& confirmation,
                             bool game_active) override;
    void publish_runtime_shell_view(core::RuntimeShellViewState view) override;
    [[nodiscard]] std::optional<std::string>
    realize_system_message(std::string_view key) const override;
    void request_shell_quit() override;

    bool initialize(const PlatformConfig& config, const EngineConfig& engine_config,
                    const EngineToolingConfig& tooling_config);
    int run();
    bool tick();
    void resize(const HostSurfaceMetrics& surface);
    void resize_host(const HostSurfaceMetrics& surface);
    bool shutdown();
#if defined(__EMSCRIPTEN__)
    static void deferred_shutdown_callback(void* opaque);
#endif
    void request_stop();
    [[nodiscard]] bool request_screenshot(std::string path,
                                          host::ScreenshotRequestOptions options = {});
    void set_preview_running(bool running);
    void set_show_fps_counter(bool show);
    void set_fps_cap(uint32_t frames_per_second);
    void set_rmlui_raster_snap(RmlUiRasterSnapMode mode);

    // Bootstrap owns the only thread-mode selection. It is declared before future borrowers so the
    // executor outlives asset/runtime services.
    host::JobExecutorBootstrap m_job_execution = host::make_job_executor_bootstrap();
#if NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER
    std::unique_ptr<core::EditorAssetProfilerService> m_editor_asset_profiler;
#endif
    std::shared_ptr<assets::AssetResidencyManager> m_asset_residency;
    assets::AssetManager m_assets;
    assets::MandatoryAssetGate m_mandatory_assets{m_assets};
    std::unique_ptr<assets::MandatoryAssetRequestGroup> m_tooling_postprocess_assets;
    std::string m_tooling_postprocess_material_id;
    PostprocessScope m_tooling_postprocess_scope = PostprocessScope::World;
    std::shared_ptr<assets::ZipAssetSource> m_runtime_package_source;
    std::string m_runtime_package_logical_path;
    AssetWorldPresentationResourceResolver m_world_presentation_resources;
    AssetWorldPresentationResourceResolver m_focused_stage_resources;
    Platform m_platform;
    Renderer m_renderer;
    StagePresentationBackend m_stage_presentation;
    const core::StageSnapshot* m_controller_transient_candidate = nullptr;
    StageInputController m_stage_hotspots;
#if !defined(NDEBUG)
    bool m_smoke_capture_composition_signal = false;
    std::optional<core::MountedCompositionSignal> m_smoke_composition_signal;
    std::vector<core::RecordedControllerBatch> m_smoke_controller_batches;
    std::vector<core::RecordedStageActivityOutcome> m_smoke_activity_outcomes;
#endif
    StagePresentationBackend m_focused_stage;
    StageInputController m_focused_stage_input;
    std::optional<FocusedStageToolingSample> m_focused_stage_samples;
    std::optional<RealizedStageFrame> m_focused_stage_sampled_frame;
    struct FocusedStageOverlayRegistration {
        std::uint64_t generation;
        std::string project_instance_id;
        std::string record_id;
        std::string lease_id;
        FocusedStageOverlayDraw draw;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
        FocusedStageWorldOverlayDraw world = {};
#endif
    };
    std::optional<FocusedStageOverlayRegistration> m_focused_stage_overlay;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    std::optional<core::editor::StageViewportInspectionRequest> m_focused_stage_inspection;
    std::uint64_t m_focused_stage_inspection_generation = 0;
    RenderSurfaceLease m_output_inspection_surface;
    std::string m_output_inspection_failure;
#endif
    StageTransitionBackend m_stage_transitions;
    host::StageControllerOutputSource m_controller_outputs;
    AudioSystem m_audio;
    PresentationSettings m_presentation_settings{};
    PresentationMetrics m_presentation{};
    struct AuthoredPreviewBaseline {
        PresentationSettings presentation_settings{};
        core::RuntimeUserSettings user_settings = core::RuntimeUserSettings::defaults();
    };
    std::optional<AuthoredPreviewBaseline> m_authored_preview_baseline;
    std::optional<core::editor::TypedEditorAuthoredPreviewEnvironment>
        m_authored_preview_environment;
    std::optional<PresentationMetrics> m_candidate_presentation;
    host::ScreenshotService m_screenshot_service;
    struct ToolingMemoryCaptureRecord {
        std::uint64_t request_id = 0;
        bool canceled = false;
    };
    std::vector<ToolingMemoryCaptureRecord> m_tooling_memory_captures;
    host::CheckpointThumbnailCaptureCoordinator m_checkpoint_thumbnail_captures;
    script::ScriptRuntime m_scripts;
#if NOVELTEA_ENABLE_DEVTOOLS
    devtools::SequenceAllocator m_devtools_sequence;
    devtools::ConsoleBuffer m_devtools_console{1000, &m_devtools_sequence};
    devtools::TraceBuffer m_devtools_trace{2000, &m_devtools_sequence};
    devtools::DevtoolsInputSnapshot m_devtools_input_snapshot;
#endif
    core::TypedMemorySaveSlotStore m_typed_saves;
    core::RuntimeClock m_runtime_clock;
    ShaderMaterialProject m_shader_materials;

    // Declaration order is the application lifetime contract: concrete resources above outlive
    // every borrower below, and PresentationLayoutReconciler is destroyed before GameHost,
    // LayoutRealizer, RuntimeUI, AudioSystem, and AssetManager.
    RuntimeUI m_runtime_ui;
    host::LayoutRealizer m_layout_realizer;
    host::HostInputRouter m_input_router;
    std::optional<core::RuntimeInputBindingEdit> m_input_binding_capture;
    std::uint64_t m_input_binding_capture_generation = 0;
    host::GameHostHostValues m_game_host_values;
    host::GameHost m_game_host;
    host::PresentationLayoutReconciler m_presentation_layouts;

    bool m_preview_running = true;
    host::PreviewHost m_preview_host;
    struct PreviewLayoutFeedImage {
        RenderSurfaceLease surface;
        std::uint16_t texture_handle = UINT16_MAX;
        RenderSurfaceExtent extent;
    };
    std::map<std::string, PreviewLayoutFeedImage, std::less<>> m_preview_layout_feeds;
    // Only populated while at least one live screen Layout binds a camera feed port.
    std::set<std::pair<std::string, std::string>> m_live_layout_feed_keys;
    void clear_preview_layout_feeds();
    RuntimePreviewController m_runtime_preview;
    DebugUI m_debug_ui;
    host::DebugUiCommandExecutor m_debug_ui_command_executor;
    std::vector<host::DebugUiCommand> m_pending_debug_ui_commands;
    std::optional<std::string> m_pending_runtime_locale_change;
    bool m_runtime_locale_resources_preparing = false;
    std::optional<core::RuntimeLocaleChangeResultView> m_runtime_locale_change_result;
    bool m_initialized = false;
    bool m_running = false;
#if defined(NOVELTEA_PLATFORM_ANDROID)
    bool m_android_surface_suspended = false;
#endif
    bool m_job_shutdown_started = false;
    bool m_shutdown_release_started = false;
    bool m_shutdown_finalized = false;
    uint32_t m_frame_count = 0;
    uint32_t m_frame_limit = 0;
    uint32_t m_fps_cap = 0;
    double m_fixed_delta_seconds = 0.0;
    uint64_t m_next_frame_counter = 0;
    Vec2 m_pointer_position{};
    bool m_pointer_valid = false;
    bool m_pointer_locked = false;
    std::optional<core::StageSurfaceEndpoint> m_focused_display;
    // The Controller request the platform is working for. Zero for none.
    std::uint64_t m_platform_lock_request = 0;
    bool m_screen_ui_owns_pointer = false;
    bool m_stage_impulse_replay = false;
    // Retain host-logical mouse coordinates across reference/viewport changes.
    // Touch positions never synthesize stationary mouse hover.
    std::optional<Vec2> m_panel_host_pointer;
    bool m_stage_resize_pending = false;
    bool m_debug_ui_enabled = true;
    bool m_render_perf_logging = false;
    bool m_benchmark_frame_timing_enabled = false;
    std::optional<EngineBenchmarkFrameTiming> m_benchmark_frame_timing;
    struct FramePerfSample {
        uint64_t sample_start = 0;
        uint64_t max_tick = 0;
        std::array<uint64_t, 6> phase_ticks{};
        uint64_t total_tick = 0;
        uint64_t bgfx_frame_ticks = 0;
        uint32_t frames = 0;
    } m_frame_perf_sample;
    bool m_audio_enabled = true;
    bool m_preview_widget = false;
    bool m_static_focused_preview = false;
    bool m_continuous_capture = false;
    std::chrono::microseconds m_static_sample_time{0};
    std::optional<core::compiled::Localization> m_static_localization;
    bool m_show_fps_counter = false;
    uint32_t m_fps_sample_frames = 0;
    uint64_t m_fps_sample_start_counter = 0;
};

} // namespace noveltea
