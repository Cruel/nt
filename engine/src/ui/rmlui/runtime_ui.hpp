#pragma once

#include "host/runtime_ui_host.hpp"
#include "host/vn_playback_controller.hpp"
#include "ui/rmlui/active_text_presenter.hpp"
#include "ui/rmlui/rmlui_host.hpp"
#include "noveltea/devtools_rmlui_snapshot.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "noveltea/active_text_layout.hpp"
#include "noveltea/core/presentation_contracts.hpp"
#include "noveltea/core/runtime_clock.hpp"
#include "noveltea/core/runtime_messages.hpp"
#include "noveltea/core/runtime_shell_contracts.hpp"
#include "noveltea/core/stage_controller_input.hpp"
#include "noveltea/presentation/runtime_layout_manager.hpp"
#include "noveltea/surface.hpp"

union SDL_Event;
struct SDL_Window;

namespace noveltea {

namespace assets {
class AssetManager;
struct FontAssetConfig;
} // namespace assets
namespace bgfx_backend {
class RenderHost;
} // namespace bgfx_backend
namespace core {
class CompiledProject;
namespace editor {
struct FocusedEditorManifestProjection;
struct TypedEditorPreviewCursorSettings;
} // namespace editor
} // namespace core
namespace script {
class ScriptRuntime;
} // namespace script
namespace ui::rmlui {
class RuntimeUiFacadeAccess;
class RuntimeUiPlaybackDriver;
} // namespace ui::rmlui
namespace presentation {
enum class RuntimeLayoutBuiltinDocument : std::uint8_t;
struct RuntimeSystemLayoutDocumentBinding;
} // namespace presentation
struct ShaderMaterialProject;
struct WorldPointerEvent;

class RuntimeUI final : public host::RuntimeUiHost {
public:
    RuntimeUI();
    ~RuntimeUI() override;

    RuntimeUI(const RuntimeUI&) = delete;
    RuntimeUI& operator=(const RuntimeUI&) = delete;

    bool initialize(assets::AssetManager* assets, SDL_Window* window,
                    script::ScriptRuntime* scripts, const ShaderMaterialProject* shader_materials,
                    ui::rmlui::ActiveTextPresenterShaper active_text_shaper,
                    bool headless_render = false);
    [[nodiscard]] bool prepare_fonts(const assets::FontAssetConfig& config);
    [[nodiscard]] bool activate_font_fallbacks(const assets::FontAssetConfig& config);
    [[nodiscard]] bool configure_fonts(const assets::FontAssetConfig& config);
    void configure_project_cursors(const core::CompiledProject& project);
    void set_world_hotspot_cursor(const std::optional<core::compiled::CursorTarget>& cursor,
                                  std::string owner_label);
    void clear_world_hotspot_cursor() noexcept;
    void set_stage_controller_cursor(std::optional<core::StageControllerCursorSelection> selection);
    [[nodiscard]] bool
    controller_cursor_image_ready(const core::AssetId& asset) const noexcept override;
    void clear_project_cursors() noexcept;
    void configure_focused_preview_cursors(
        const core::editor::TypedEditorPreviewCursorSettings& cursors);
    void configure_focused_preview_cursor_resources(
        const std::vector<core::editor::FocusedEditorManifestProjection>& resources);
    void clear_focused_preview_cursors() noexcept;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor(std::string name) override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor_image(core::AssetId asset, std::optional<std::uint32_t> hotspot_x,
                              std::optional<std::uint32_t> hotspot_y) override;
    void clear_gameplay_cursor() noexcept override;
    [[nodiscard]] RuntimeUiEventResult process_event(const SDL_Event& event);
    [[nodiscard]] bool activate_continue_action();
    [[nodiscard]] bool activate_rollback_action(bool forward);
    [[nodiscard]] bool activate_quicksave_action();
    [[nodiscard]] bool activate_quickload_action();
    void set_gameplay_ui_hidden(bool hidden);
    [[nodiscard]] bool gameplay_ui_hidden() const noexcept;
    void toggle_auto_advance();
    void toggle_skip();
    void hold_skip(bool held);
    [[nodiscard]] bool last_event_active_text_pointer_target() const noexcept;
    [[nodiscard]] RuntimeUiEventResult
    process_layout_surface_pointer(const WorldPointerEvent& event,
                                   std::optional<std::string> document, std::optional<Vec2> uv);
    void cancel_layout_surface_pointer();
    void cancel_layout_surface_interaction(bool blur_focus = true, bool restore_prior = true);
    void blur_layout_surface_focus(bool restore_prior = true);
    void sync_layout_surface_eligibility(bool eligible, bool gameplay_paused,
                                         bool restore_prior = true);
    [[nodiscard]] bool has_layout_surface_capture() const noexcept;
    [[nodiscard]] std::optional<std::uint64_t> layout_surface_capture_pointer() const noexcept;
    [[nodiscard]] bool has_layout_surface_focus() const noexcept;
    [[nodiscard]] bool has_active_layout_surface_interaction() const noexcept;
    [[nodiscard]] std::optional<core::LayoutClockDomain>
    layout_surface_focus_clock() const noexcept;
    [[nodiscard]] std::optional<std::string> hovered_layout_surface() const;
    [[nodiscard]] std::optional<std::string> focused_layout_surface() const;
    [[nodiscard]] bool last_event_panel_consumed_key() const noexcept;
    [[nodiscard]] bool last_event_focus_changed() const noexcept;
    void cancel_mouse_input();
    void set_cursor_suspended(bool suspended);
    void resize(const PresentationMetrics& presentation);
    void begin_frame(const core::RuntimeClockUpdate& clocks, bool refresh_screen_pointer = true);
    void begin_frame(const core::RuntimeClockUpdate& clocks, bool refresh_screen_pointer,
                     const core::RuntimePlayerPreferences& preferences,
                     const host::VnPlaybackFrame& playback = {});
    void set_final_output_framebuffer(std::uint16_t framebuffer);
    void set_postprocess_framebuffers(std::uint16_t world, std::uint16_t full_game);
    void set_world_overlay_framebuffers(std::uint16_t source, std::uint16_t target,
                                        bool transition_active);
    void render_world_overlay_source();
    [[nodiscard]] core::Result<void, core::Diagnostics>
    render_layout_surface(const std::string& document, RenderSurfaceExtent extent,
                          std::uint16_t framebuffer, bool preflight = false);
    [[nodiscard]] std::optional<std::uint16_t>
    layout_surface_slot(const std::string& document) const noexcept;
    void render_world_overlay_target();
    using WorldOverlayExternalDraw = ui::rmlui::RmlUiHost::WorldOverlayExternalDraw;
    [[nodiscard]] bool render_world_overlay_source(std::span<const std::int32_t> external_orders,
                                                   const WorldOverlayExternalDraw& draw_external);
    [[nodiscard]] bool render_world_overlay_target(std::span<const std::int32_t> external_orders,
                                                   const WorldOverlayExternalDraw& draw_external);
    void end_frame(bool include_debug_plane = true);
    void shutdown();

    bool unload_document(const std::string& id);
    bool show_document(const std::string& id);
    bool hide_document(const std::string& id);
    bool set_document_opacity(const std::string& id, float opacity);
    void set_document_modal_suppression(const std::string& id,
                                        presentation::LayoutModalSuppression suppression);
    struct CameraFeedProducerIdentity {
        std::optional<core::LayoutMountOccurrenceId> layout_occurrence;
        core::StageMountKey stage_mount;
        core::StageOccurrenceId camera_occurrence;
        core::RenderSurfaceId surface;
        bool operator==(const CameraFeedProducerIdentity&) const = default;
    };
    // Decides everything about a display's input that RmlUi cannot see.
    using CameraFeedInputAdmission =
        std::function<CameraFeedInputReason(const CameraFeedProducerIdentity&)>;
    void set_camera_feed_input_admission(CameraFeedInputAdmission admission);
    // Follows whether the producer's Controller still holds the press it was sent.
    void hold_camera_feed_press(bool held);
    void cancel_camera_feed_input(bool blur_focus);
    // Drops hover, capture and focus that are no longer admitted, and adopts a newly focused feed.
    void reconcile_camera_feed_input();
    // True once after a display lost its hover or capture. The producer must drop its pointer.
    [[nodiscard]] bool take_camera_feed_exit() noexcept;
    [[nodiscard]] std::optional<core::StageSurfaceEndpoint> focused_camera_feed() const;
    [[nodiscard]] std::optional<std::uint64_t> camera_feed_capture_pointer() const noexcept;
    // Whether an admitted, unobstructed display shows this producer pixel right now.
    [[nodiscard]] bool camera_feed_exposes(const core::StageSurfaceEndpoint& producer,
                                           Vec2 pixel) const;
    void set_stage_image_host(const bgfx_backend::RenderHost* host);
    void
    set_layout_camera_feed_image(const std::string& document_id, const std::string& port,
                                 RenderSurfaceLease image,
                                 std::optional<CameraFeedProducerIdentity> producer = std::nullopt);
    void set_camera_feed_preview_image(const std::string& port, RenderSurfaceLease image);
    void clear_layout_camera_feeds(const std::string& document_id);
    void clear_camera_feed_preview_images();
    void set_layout_mount_context(const std::string& id,
                                  std::optional<RuntimeUiLayoutMountContext> context,
                                  bool staged = false);
    void publish_layout_huds(std::span<const RuntimeUiHudPublication> huds) override;
    [[nodiscard]] bool with_layout_invocation(const std::string& id,
                                              const std::function<bool()>& dispatch);
    void set_layout_cursor_image_dependencies(const std::string& id,
                                              std::vector<std::string> logical_paths);
    [[nodiscard]] std::optional<RuntimeUiLayoutMountContext>
    layout_mount_context(const std::string& id) const;
    [[nodiscard]] std::optional<core::RoomOverlayId> pick_room_overlay(const core::RoomId& room,
                                                                       Vec2 reference_point) const;
    bool load_document_for_layout(
        const std::string& id, const std::string& path, bool show,
        const core::MountedLayoutPolicy& policy, std::uint32_t composition_group = 0,
        core::MountedLayoutOwner owner = core::MountedLayoutOwner::Gameplay,
        core::LayoutScalePolicy scale_policy = {}, std::uint32_t compatibility_group = 0,
        core::LayoutSurfaceSize surface_size = {});
    bool load_document_from_memory_for_layout(
        const std::string& id, const std::string& rml, const std::string& source_url, bool show,
        const core::MountedLayoutPolicy& policy, std::uint32_t composition_group = 0,
        core::MountedLayoutOwner owner = core::MountedLayoutOwner::Gameplay,
        core::LayoutScalePolicy scale_policy = {}, std::uint32_t compatibility_group = 0,
        core::LayoutSurfaceSize surface_size = {});
    bool load_builtin_for_layout(
        presentation::RuntimeLayoutBuiltinDocument builtin_document, bool show,
        const core::MountedLayoutPolicy& policy, std::uint32_t composition_group = 0,
        core::MountedLayoutOwner owner = core::MountedLayoutOwner::Gameplay,
        core::LayoutScalePolicy scale_policy = {}, std::uint32_t compatibility_group = 0,
        const std::string& id = {}, core::LayoutSurfaceSize surface_size = {});
    [[nodiscard]] bool can_publish_layouts(const std::vector<std::string>& ordered,
                                           const std::vector<std::string>& retired) const;
    void set_system_layout_documents(
        const std::vector<presentation::RuntimeSystemLayoutDocumentBinding>& bindings);
    bool apply_layout_order(const std::vector<std::string>& ordered_document_ids);
    bool apply_layout_policy(const std::string& document_id,
                             const core::MountedLayoutPolicy& policy,
                             std::uint32_t composition_group = 0,
                             core::MountedLayoutOwner owner = core::MountedLayoutOwner::Gameplay,
                             core::LayoutScalePolicy scale_policy = {},
                             std::uint32_t compatibility_group = 0,
                             core::LayoutSurfaceSize surface_size = {});
    [[nodiscard]] bool has_document(const std::string& id) const;
    bool reload_documents_and_styles();
    bool reset_backend();
    ActiveTextLayout active_text_render_snapshot() const;
    bool active_text_direct_render_enabled() const;
    void bind_input_sink(RuntimeUiInputSink* sink) noexcept override;
    void set_startup_context(core::PersistableValue context) noexcept override;
    [[nodiscard]] bool apply_gameplay_ui_values(const RuntimeUiGameplayValues& values) override;
    [[nodiscard]] bool replace_gameplay_ui_values(const RuntimeUiGameplayValues& values) override;
    [[nodiscard]] core::Result<RuntimeUiGameplayValues, core::Diagnostics>
    prepare_gameplay_ui_values(RuntimeUiGameplayValues values);
    void commit_gameplay_ui_values(RuntimeUiGameplayValues values) noexcept;
    void clear_gameplay_ui_values() override;
    void apply_profile_values(std::optional<RuntimeUiProfileValues> values) override;
    [[nodiscard]] std::optional<std::uint64_t> layout_error_serial() const noexcept override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconfigure_environment(const PresentationMetrics& presentation,
                            const core::RuntimeUserSettings& settings);
    [[nodiscard]] core::Result<ui::rmlui::RmlUiHost::PreparedEnvironment, core::Diagnostics>
    prepare_environment(const PresentationMetrics& presentation,
                        const core::RuntimeUserSettings& settings);
    void commit_environment(ui::rmlui::RmlUiHost::PreparedEnvironment prepared) noexcept;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconfigure_user_settings(const core::RuntimeUserSettings& settings);
    void apply_runtime_shell_view(core::RuntimeShellViewState view);
    void clear_runtime_shell_view() override;
    void set_runtime_notification(std::string notification) override;
    void append_typed_runtime_diagnostics(core::Diagnostics diagnostics) override;
    void clear_typed_runtime_diagnostics() override;
    [[nodiscard]] core::ActiveTextPresentationPhase
    active_text_presentation_phase() const noexcept override;
    [[nodiscard]] std::optional<core::InputFlowBlockerHandle>
    active_text_line_wait() const noexcept override;
    void append_speech_signal(core::SpeechSignalFrame& frame, bool gameplay_paused) override;
    void bind_speech_blip_host(host::ActiveTextSpeechBlipHost blip_host) override;
    void bind_line_voice_source(std::function<core::LineVoiceFrame()> source) override;
    void bind_title_document(const std::string& project_title, const std::string& subtitle,
                             const std::string& start_label) override;
    void bind_layout_gameplay_admission(std::function<bool()> admission);
    // Reports whether a Stage Activity is running, which leaves non-Shell Layouts read-only.
    void bind_stage_activity_state(std::function<bool()> active);
    void bind_message_localization(const core::compiled::Localization& localization,
                                   std::string runtime_locale,
                                   const core::CompiledProject* project = nullptr);
    void clear_message_localization() noexcept;

    void enable_render_perf_logging(bool enabled = true);
    void bind_rmlui_error_sink(std::function<void(std::string)> sink);
    void enable_static_initialization(script::ScriptRuntime& scripts);

    const char* backend_name() const;
    const char* status_text() const;
    bool is_initialized() const { return m_initialized; }
    bool wants_input() const;
    bool wants_pointer_input() const;
    bool wants_keyboard_input() const;
    bool last_event_consumed() const { return m_last_event_consumed; }
#if NOVELTEA_ENABLE_DEVTOOLS
    [[nodiscard]] std::vector<devtools::DevtoolsRmlUiContextSnapshot>
    devtools_context_snapshot() const;
    void bind_devtools_console_sink(
        std::function<void(devtools::ConsoleSeverity severity, std::string message)> sink);
    [[nodiscard]] bool set_debugger(const devtools::RmlUiDebuggerCommand& command);
    [[nodiscard]] bool set_debugger_scale(float scale);
    [[nodiscard]] devtools::RmlUiDebuggerSnapshot debugger_snapshot() const;
#endif

private:
    friend class ui::rmlui::RuntimeUiFacadeAccess;
    friend class ui::rmlui::RuntimeUiPlaybackDriver;
    struct State;
    void cleanup_state();
    void clear_gameplay_ui_projection();
    State* m_state = nullptr;

    bool m_initialized = false;
    bool m_last_event_consumed = false;
};

} // namespace noveltea
