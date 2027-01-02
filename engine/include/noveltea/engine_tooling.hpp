#pragma once
#ifndef NOVELTEA_ENGINE_TOOLING_HPP
#define NOVELTEA_ENGINE_TOOLING_HPP

#include "noveltea/audio/audio_backend.hpp"
#include "noveltea/core/asset_telemetry.hpp"
#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/viseme_track.hpp"
#include "noveltea/devtools_debug_report.hpp"
#include "noveltea/devtools_snapshot.hpp"
#include "noveltea/devtools_console.hpp"
#include "noveltea/devtools_trace.hpp"
#include "noveltea/engine.hpp"
#include "noveltea/ui_render_configuration.hpp"
#include "noveltea/render/material.hpp"
#include "noveltea/render_diagnostics.hpp"
#include "noveltea/render/quad_batch.hpp"
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
#include "noveltea/render/stage_surface_pass.hpp"
#include "noveltea/render/editor_gizmo.hpp"
#endif

#include <chrono>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace noveltea {

namespace core {
struct SpeechSignalFrame;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
struct StageAcousticFrame;
#endif
} // namespace core

namespace core::editor {
struct FocusedSimulationRequest;
struct StageTransformDeltaRequest;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
enum class FocusedAudioAction : std::uint8_t;
struct StageTransientPatchRequest;
struct StageTransientClearRequest;
struct StageViewportInspectionRequest;
struct StageOutputInspectionReport;
#endif
struct FocusedPreviewSampleTimeRequest;
struct FocusedControllerRequest;
struct FocusedEditorManifestProjection;
struct TypedEditorStagePreviewDocument;
} // namespace core::editor

class RuntimePreviewController;
class Renderer;
struct RealizedStageFrame;
struct RealizedStageOutput;

// Borrowed owner-thread view. The frame must not be retained across ticks or
// focused document replacement.
struct FocusedStageToolingView {
    const RealizedStageFrame* frame;
    std::uint64_t generation;
    std::string project_instance_id;
    std::string record_id;
    std::string revision;
    // Only the standalone Composition presenter may grant this edit scope.
    std::optional<core::CompositionId> composition_owner;
};

struct FocusedStageToolingSample {
    std::uint64_t generation;
    std::string project_instance_id;
    std::string record_id;
    core::StageTransformSamples transforms;
    // Workspace lenses follow authored addresses, not generation-local occurrences.
    std::map<core::StageNodeKey, core::StageViewOverride> views;
    core::StageBoundsSamples bounds;
    bool composition_adapter = false;
    core::StageEvaluationSamples::ModelMotionSamples models = {};
    core::StageEvaluationSamples::StageParameterSamples parameters = {};
};
using FocusedStageOverlayDraw = std::function<QuadBatch(const RealizedStageFrame&)>;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
struct EditorWorldOverlayFrame {
    std::vector<EditorWorldOverlayOutput> outputs;
    std::vector<EditorGizmoDraw> gizmos;
    // Per-output 2D overlays (keyed by RealizedStageFrame::outputs index) for
    // outputs overlapped by a later non-surface output, drawn in output order.
    std::vector<std::pair<std::size_t, QuadBatch>> overlapped_2d_overlays;
};
using FocusedStageWorldOverlayDraw =
    std::function<EditorWorldOverlayFrame(const RealizedStageFrame&)>;
#endif

enum class RmlUiRasterSnapMode : std::uint8_t {
    None,
    Geometry,
    Text,
    All,
};

enum class ToolingScreenshotSizingMode : std::uint8_t {
    Native,
    Fit,
    Fill,
    Exact,
};

enum class ToolingScreenshotPngFilter : std::uint8_t {
    All,
    Sub,
    None,
};

enum class ToolingScreenshotFormat : std::uint8_t {
    Png,
    RawRgba8,
};

struct ToolingScreenshotOptions {
    ToolingScreenshotSizingMode sizing_mode = ToolingScreenshotSizingMode::Native;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    int png_compression_level = 6;
    ToolingScreenshotPngFilter png_filter = ToolingScreenshotPngFilter::All;
    ToolingScreenshotFormat format = ToolingScreenshotFormat::Png;
    bool allow_concurrent = false;
};

enum class ToolingCaptureState : std::uint8_t {
    Pending,
    Completed,
    Failed,
    Canceled,
};

struct ToolingCaptureResult {
    std::uint64_t request_id = 0;
    ToolingCaptureState state = ToolingCaptureState::Failed;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::string png_bytes;
    std::vector<std::uint8_t> raw_rgba_bytes;
    core::Diagnostics diagnostics;
};

struct ToolingRendererIdentity {
    std::string backend;
    RendererDeviceDiagnostics device;
};

namespace assets {
class AssetManager;
}

struct EngineToolingConfig {
    uint32_t frame_limit = 0;
    uint32_t fps_cap = 0;
    double fixed_delta_seconds = 0.0;
    std::string runtime_ui_document;
    bool keep_runtime_running = false;
    bool enable_debug_ui = false;
    bool preview_widget = false;
    bool render_perf_logging = false;
    bool rmlui_base_direct_compat = false;
    RmlUiRasterSnapMode rmlui_raster_snap = RmlUiRasterSnapMode::All;
    bool show_fps_counter = false;
    bool static_focused_preview = false;
    std::uint64_t static_sample_time_ms = 0;
};

// Owner-thread, non-additive Diagnostic stage durations for one completed Engine tick.
// The layout stage is Engine presentation/layout realization, not CSS layout alone.
// All values are seconds and exclude benchmark fixture mutation performed before tick().
struct EngineBenchmarkFrameTiming {
    double events_seconds = 0.0;
    double jobs_seconds = 0.0;
    double assets_seconds = 0.0;
    double update_seconds = 0.0; // Jobs through layout (inclusive); overlaps sub-stages.
    double runtime_seconds = 0.0;
    double layout_seconds = 0.0;
    double render_seconds = 0.0;
};

class EngineTooling final {
public:
    [[nodiscard]] static bool initialize(Engine& engine, const PlatformConfig& platform_config,
                                         const EngineConfig& engine_config,
                                         const EngineToolingConfig& tooling_config = {});
    [[nodiscard]] static bool request_screenshot(Engine& engine, std::string path,
                                                 ToolingScreenshotOptions options = {});
    // Owner-thread memory capture. By default only one capture is accepted at a time;
    // set allow_concurrent to pipeline readback and encoding across frames.
    [[nodiscard]] static std::optional<std::uint64_t>
    request_memory_capture(Engine& engine, ToolingScreenshotOptions options = {});
    [[nodiscard]] static ToolingCaptureResult poll_memory_capture(Engine& engine,
                                                                  std::uint64_t request_id);
    static void cancel_memory_capture(Engine& engine, std::uint64_t request_id);
    // Advances pending GPU readbacks and background PNG encoding without rendering
    // another 3D scene frame.
    [[nodiscard]] static bool pump_capture_readback(Engine& engine);
    [[nodiscard]] static bool has_pending_capture_readback(const Engine& engine);
    [[nodiscard]] static ToolingRendererIdentity renderer_identity(const Engine& engine);
    [[nodiscard]] static std::string_view static_initialization_failure(const Engine& engine);
    [[nodiscard]] static bool configure_static_stage_localization(
        Engine& engine, const core::editor::TypedEditorStagePreviewDocument& document,
        std::span<const core::editor::FocusedEditorManifestProjection> resources);
    // Continuous Capture of an applied static focused preview. The caller owns the
    // clock: begin at zero, then advance in small ticks. Engine ticks only draw the
    // current time, so loading and readback never move the simulation.
    [[nodiscard]] static bool begin_continuous_capture(Engine& engine,
                                                       std::chrono::microseconds clip_start,
                                                       bool lock_hips_horizontal = false,
                                                       bool retain_visual_model_poses = false);
    [[nodiscard]] static bool
    set_continuous_capture_orbit(Engine& engine, std::optional<Vec3> target, double yaw_radians);
    [[nodiscard]] static core::Diagnostics
    advance_continuous_capture(Engine& engine, std::chrono::microseconds time,
                               const core::SpeechSignalFrame* speech = nullptr,
                               const core::CharacterId* speech_target = nullptr,
                               bool render_this_tick = true);
    struct CapturedSpeechVisemeBinding {
        std::string tier;
        std::vector<std::string> morphs;
        std::vector<std::string> expressions;
    };
    struct CapturedSpeechTelemetry {
        std::string projection_tier;
        bool plays_visemes = false;
        std::array<CapturedSpeechVisemeBinding, core::viseme_count> viseme_targets = {};
        std::string fallback_target_kind;
        std::vector<std::string> fallback_targets;
        bool auto_mouth_mask = true;
        bool explicit_mouth_morphs = false;
        std::string mouth_policy;
        std::size_t mouth_channel_count = 0;
        core::VisemeWeights sampled_visemes = {};
        float closure = 0.0f;
        float speaking_presence = 0.0f;
        float mouth_override = 0.0f;
        double blink_weight = 0.0;
        std::optional<double> rms = std::nullopt;
    };
    [[nodiscard]] static core::DiagnosticResult<CapturedSpeechTelemetry>
    capture_focused_speech_telemetry(const Engine& engine, const core::CharacterId& character);
    struct CapturedModelNodePose {
        std::uint32_t index = 0;
        std::string name;
        std::optional<std::uint32_t> parent;
        core::Mat4 local_matrix = core::identity_matrix;
        std::optional<core::Transform> local;
        core::Mat4 model_matrix = core::identity_matrix;
        std::optional<core::Transform> model;
    };
    [[nodiscard]] static core::DiagnosticResult<std::vector<CapturedModelNodePose>>
    capture_focused_model_pose(const Engine& engine);
    static void set_preview_running(Engine& engine, bool running);
    static void set_show_fps_counter(Engine& engine, bool show);
    static void set_fps_cap(Engine& engine, uint32_t frames_per_second);
    static void set_rmlui_raster_snap(Engine& engine, RmlUiRasterSnapMode mode);
    [[nodiscard]] static assets::ResidencyEvictionResult
    set_asset_memory_policy(Engine& engine, assets::ResolvedAssetMemoryPolicy policy);
    [[nodiscard]] static bool set_runtime_ui_scale(Engine& engine, double scale);
    [[nodiscard]] static bool
    set_postprocess_material(Engine& engine, std::string material_id,
                             PostprocessScope scope = PostprocessScope::World);
    [[nodiscard]] static RuntimePreviewController& preview(Engine& engine) noexcept;
    [[nodiscard]] static const RuntimePreviewController& preview(const Engine& engine) noexcept;
    [[nodiscard]] static bool preview_running(const Engine& engine) noexcept;
    [[nodiscard]] static std::optional<FocusedStageToolingView>
    focused_stage_view(const Engine& engine);
    // Read-only Room publication query. Do not grant Stage transform, sample,
    // or overlay authority to the synthetic Room or its external mounts.
    [[nodiscard]] static std::optional<FocusedStageToolingView>
    focused_room_view(const Engine& engine);
    [[nodiscard]] static std::span<const RealizedStageOutput>
    focused_room_pick_outputs(const Engine& engine);
    // The viewport bridge validates overlay IDs and supplies the remaining
    // disposable transform layer when retiring a released gesture.
    [[nodiscard]] static bool apply_stage_transform_delta(
        Engine& engine, const core::editor::StageTransformDeltaRequest& request,
        std::optional<core::StageTransformSamples> remaining_samples = std::nullopt);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    [[nodiscard]] static bool
    apply_stage_transient_patch(Engine& engine,
                                const core::editor::StageTransientPatchRequest& request);
    [[nodiscard]] static bool
    clear_stage_transient_patch(Engine& engine,
                                const core::editor::StageTransientClearRequest& request);
#endif
    [[nodiscard]] static bool
    set_focused_controller_mode(Engine& engine,
                                const core::editor::FocusedControllerRequest& request);
    static bool control_focused_simulation(Engine&, const core::editor::FocusedSimulationRequest&);
    static std::string focused_simulation_state(Engine&);
    static void reset_focused_controller_preview(Engine& engine);
    // Ephemeral RGBA8 preview image for a declared Layout camera feed port.
    // Empty rgba disconnects the port and retires its retained surface.
    [[nodiscard]] static bool set_focused_layout_feed_image(Engine& engine, std::string_view port,
                                                            std::span<const std::uint8_t> rgba,
                                                            std::uint16_t width,
                                                            std::uint16_t height);
    static void clear_focused_layout_feed_images(Engine& engine);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    [[nodiscard]] static bool
    set_focused_audio_audition(Engine& engine, std::uint64_t generation,
                               core::editor::FocusedAudioAction action,
                               std::optional<core::StageOccurrenceId> node, bool workspace,
                               core::StageViewOverrides views);
    [[nodiscard]] static const core::StageAcousticFrame*
    focused_audio_acoustics(const Engine& engine) noexcept;
    [[nodiscard]] static std::string_view
    focused_audio_state(const Engine& engine, const core::MountedStageNode& node, bool video);
    static void stop_focused_audio_audition(Engine& engine) noexcept;
#endif
    [[nodiscard]] static bool
    set_focused_preview_sample_time(Engine& engine,
                                    const core::editor::FocusedPreviewSampleTimeRequest& request);
    [[nodiscard]] static std::optional<Vec2> focused_stage_reference_point(const Engine& engine,
                                                                           Vec2 normalized_host,
                                                                           bool captured = false);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    [[nodiscard]] static float focused_stage_reference_per_logical_pixel(const Engine& engine);
#endif
    [[nodiscard]] static bool set_focused_stage_samples(
        Engine& engine, std::uint64_t generation, core::StageTransformSamples samples,
        core::StageViewOverrides views = {}, core::StageBoundsSamples bounds = {},
        core::StageEvaluationSamples::ModelMotionSamples models = {},
        core::StageEvaluationSamples::StageParameterSamples parameters = {});
    [[nodiscard]] static core::StageViewOverrides
    focused_stage_workspace_views(const Engine& engine);
    [[nodiscard]] static bool set_focused_stage_overlay(Engine& engine, std::uint64_t generation,
                                                        std::string_view lease_id,
                                                        FocusedStageOverlayDraw draw
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
                                                        ,
                                                        FocusedStageWorldOverlayDraw world = {}
#endif
    );
    static void clear_focused_stage_overlay(Engine& engine) noexcept;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    static bool set_focused_camera_preview(Engine& engine, std::optional<Rect> inset,
                                           std::optional<Size> raster_extent = std::nullopt);
    static std::optional<Rect> focused_camera_preview(const Engine& engine);
    struct CameraPreviewMetrics {
        Size viewport;
        Size authored;
    };
    static std::optional<CameraPreviewMetrics> focused_camera_preview_metrics(const Engine& engine);
    [[nodiscard]] static bool set_focused_stage_inspection(
        Engine& engine, std::uint64_t generation,
        std::optional<core::editor::StageViewportInspectionRequest> request);
    static void clear_focused_stage_inspection(Engine& engine) noexcept;
    // The inspected output as last drawn. Empty when the request names no output.
    [[nodiscard]] static std::optional<core::editor::StageOutputInspectionReport>
    focused_stage_output_report(const Engine& engine,
                                const core::editor::StageViewportInspectionRequest& request);
#endif
    [[nodiscard]] static const RealizedStageFrame*
    focused_stage_sampled_frame(const Engine& engine);
    static void clear_focused_stage_samples(Engine& engine) noexcept;
    // True only when the host explicitly requested quit (Escape/close), not
    // for arbitrary Engine tick or renderer failures. Read-only lifecycle probe.
    [[nodiscard]] static bool host_quit_requested(const Engine& engine) noexcept;
#if !defined(NDEBUG)
    // Debug player certification only: queue a desired transform through the
    // same generation-qualified RuntimeCommandGateway as internal host probes.
    // No mutation of realized frames, renderer state, or public Lua API.
    [[nodiscard]] static bool queue_smoke_stage_position(Engine& engine, std::string_view stage,
                                                         std::string_view root_node, Vec3 position);
    [[nodiscard]] static bool set_smoke_gameplay_paused(Engine& engine, bool paused);
    // Read-only witness of actual retained frame leases and ambient epochs.
    // The caller remembers revision numbers, never renderer-owned pointers.
    static bool
    observe_smoke_stage_resources(const Engine& engine, std::uint32_t frame,
                                  std::vector<core::PresentationSnapshotRevision>& observed);
    // Read-only Model witness of the committed input sample and its actual
    // draw matrices and retained GPU leases. Debug player certification only.
    static bool observe_smoke_models(const Engine& engine, std::uint32_t frame);
    // Actual admitted lighting, including disposable samples and durable overrides.
    static bool observe_smoke_lights(const Engine& engine, std::uint32_t frame);
    static void arm_smoke_composition_signal_capture(Engine& engine);
    [[nodiscard]] static bool replay_smoke_composition_signal(Engine& engine);
    static void arm_smoke_dialogue_advance_capture(Engine& engine);
    [[nodiscard]] static bool replay_smoke_dialogue_advance(Engine& engine);
    // Copy committed semantic records before replacing the Session. Replay
    // through the ordinary runtime input gateway, never through raw events.
    [[nodiscard]] static bool capture_smoke_controller_recording(Engine& engine);
    [[nodiscard]] static bool replay_smoke_controller_batches(Engine& engine);
    [[nodiscard]] static bool replay_smoke_activity_outcomes(Engine& engine);
    [[nodiscard]] static bool set_smoke_fixed_rate(Engine& engine, unsigned hz);
#endif
#if NOVELTEA_ENABLE_DEVTOOLS
    [[nodiscard]] static std::span<const std::string_view> devtools_capabilities() noexcept;
    [[nodiscard]] static core::Result<devtools::DevtoolsSnapshot, core::Diagnostic>
    devtools_snapshot(const Engine& engine);
    [[nodiscard]] static core::Result<devtools::DevtoolsDebugReport, core::Diagnostic>
    devtools_debug_report(Engine& engine);
    [[nodiscard]] static core::Result<void, core::Diagnostic>
    set_rmlui_debugger(Engine& engine, const devtools::RmlUiDebuggerCommand& command);
    [[nodiscard]] static core::Result<devtools::ConsoleDelta, core::Diagnostic>
    devtools_console_delta(Engine& engine, std::uint64_t after_sequence);
    static std::uint64_t clear_devtools_console(Engine& engine) noexcept;
    [[nodiscard]] static core::Result<devtools::TraceDelta, core::Diagnostic>
    devtools_trace_delta(Engine& engine, std::uint64_t after_sequence);
    static std::uint64_t clear_devtools_trace(Engine& engine) noexcept;
    static void
    record_debugger_mutation(Engine& engine, std::string source_frontend, std::string operation,
                             devtools::ConsoleSeverity severity = devtools::ConsoleSeverity::Info);
    static void record_debugger_console(Engine& engine, std::string message,
                                        devtools::ConsoleSeverity severity);
#endif
    // Read-only runtime document probe for host certification and integrations.
    // Never initializes UI or alters its renderer ownership.
    [[nodiscard]] static bool runtime_ui_document_ready(const Engine& engine, std::string_view id);
    // Fixture-only layout contexts use the production RuntimeUI lifecycle and renderer.
    // Unloading the empty case retains its context for subsequent Engine ticks.
    // Optional UI-only stage clocks (Update/Render), never active in Clean frames.
    static void set_ui_benchmark_timing(Engine& engine, bool enabled);
    // Independent of devtools and periodic perf logging; no clocks in Clean runs.
    static void set_engine_benchmark_timing(Engine& engine, bool enabled);
    [[nodiscard]] static std::optional<EngineBenchmarkFrameTiming>
    engine_benchmark_frame_timing(const Engine& engine);
    [[nodiscard]] static std::pair<std::uint32_t, std::uint32_t>
    spatial_world_rebuild_counts(const Engine& engine) noexcept;
    [[nodiscard]] static std::pair<std::uint32_t, std::uint32_t>
    stage_controller_work_counts(const Engine& engine) noexcept;
    [[nodiscard]] static std::optional<std::pair<double, double>>
    ui_benchmark_frame_timing(const Engine& engine);
    [[nodiscard]] static bool load_ui_fixture_context(Engine& engine, std::string id,
                                                      std::string markup, uint32_t group,
                                                      bool visible, bool empty);
    [[nodiscard]] static std::optional<UiRenderConfiguration>
    runtime_ui_render_configuration(const Engine& engine);
    static void set_ui_effect_observation(Engine& engine, bool enabled);
    [[nodiscard]] static std::optional<UiEffectActivity> ui_effect_activity(const Engine& engine);
    [[nodiscard]] static Renderer& renderer(Engine& engine) noexcept;
    [[nodiscard]] static assets::AssetManager& assets(Engine& engine) noexcept;
    [[nodiscard]] static core::Result<core::AssetProfilerSnapshot, core::Diagnostic>
    asset_profiler_snapshot(const Engine& engine);
    [[nodiscard]] static core::Result<core::AssetProfilerDelta, core::Diagnostic>
    asset_profiler_delta(const Engine& engine, core::AssetProfilerSessionId expected_session,
                         core::AssetProfilerSequence after_sequence);
    [[nodiscard]] static AudioBackendInfo audio_backend_info(const Engine& engine) noexcept;
    [[nodiscard]] static AudioBackendStats audio_backend_stats(const Engine& engine) noexcept;
};

} // namespace noveltea

#endif // NOVELTEA_ENGINE_TOOLING_HPP
