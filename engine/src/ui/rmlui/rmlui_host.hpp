#pragma once

#include "host/layout_composition.hpp"
#include "noveltea/core/presentation_contracts.hpp"
#include "noveltea/core/runtime_clock.hpp"
#include "noveltea/core/runtime_presentation_contracts.hpp"
#include "noveltea/core/runtime_user_settings.hpp"
#include "noveltea/surface.hpp"
#include "noveltea/render/render_surface.hpp"
#include "noveltea/ui_render_configuration.hpp"
#include "noveltea/devtools_rmlui_snapshot.hpp"
#if NOVELTEA_ENABLE_DEVTOOLS
#include "noveltea/devtools_console.hpp"
#endif
#include "ui/rmlui/rmlui_lifecycle.hpp"

#include <cstdint>
#include <utility>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

union SDL_Event;
struct SDL_Window;
struct lua_State;

namespace Rml {
class Element;
class Context;
class RenderInterface;
} // namespace Rml

namespace noveltea {
struct ShaderMaterialProject;

namespace bgfx_backend {
class RenderHost;
} // namespace bgfx_backend

namespace host {
class CursorAuthority;
struct CursorPresentation;
} // namespace host

namespace assets {
class AssetManager;
struct FontAssetConfig;
} // namespace assets

namespace ui::rmlui {

class AssetRmlFileInterface;
class BgfxRenderInterface;
class SdlSystemInterface;
struct StageImageToken;

class RmlUiHost final {
public:
    using ContextKey = LifecycleContextKey;

    struct ContextRecord {
        ContextKey key;
        std::string name;
        Rml::Context* context = nullptr;
        ResolvedContextMetrics metrics{};
        std::optional<core::LayoutMountOccurrenceId> material_occurrence;
        std::vector<core::PresentationMaterialParameter> material_parameters;
        std::vector<core::PresentationMaterialTextureBinding> material_textures;
        double material_camera_zoom = 1.0;
        std::optional<std::int32_t> presentation_order;
        std::uint64_t cursor_source_id = 0;
        // A Stage Activity holds this context: no events, focus claims or cursor requests.
        bool input_suspended = false;
#if NOVELTEA_ENABLE_DEVTOOLS
        bool recent_event_processed = false;
        bool recent_event_consumed = false;
#endif
    };

    struct Config {
        const assets::AssetManager* assets = nullptr;
        SDL_Window* window = nullptr;
        lua_State* lua_state = nullptr;
        const ShaderMaterialProject* shader_materials = nullptr;
        host::CursorAuthority* cursor_authority = nullptr;
        PresentationMetrics presentation{};
        bool headless_render = false;
    };

    struct PreparedEnvironment {
        PresentationMetrics presentation{};
        core::RuntimeUserSettings user_settings = core::RuntimeUserSettings::defaults();
        ResolvedContextMetrics default_context_metrics{};
        std::vector<ResolvedContextMetrics> context_metrics;
        bool release_font_raster_resources = false;
        bool force_media_query_refresh = true;
    };

    using VisibleDocumentPredicate = std::function<bool(Rml::Context*)>;
    using LayoutEventDispatch = std::function<bool(const ContextKey&, core::MountedLayoutOwner,
                                                   const std::function<bool()>&)>;
    using ContextRenderObserver =
        std::function<void(const ContextKey&, const ResolvedContextMetrics&)>;
    using WorldOverlayExternalDraw =
        std::function<void(std::size_t external_index, std::uint16_t view)>;
    using ContextInitializer = std::function<bool(Rml::Context&)>;
    using CursorOwnerResolver = std::function<std::string(Rml::Context*)>;
    using CursorPresentationResolver =
        std::function<std::optional<host::CursorPresentation>(Rml::Context*, std::string_view)>;
#if NOVELTEA_ENABLE_DEVTOOLS
    using DevtoolsLogSink =
        std::function<void(devtools::ConsoleSeverity severity, std::string message)>;
#endif

    RmlUiHost();
    ~RmlUiHost();

    RmlUiHost(const RmlUiHost&) = delete;
    RmlUiHost& operator=(const RmlUiHost&) = delete;

    [[nodiscard]] bool initialize(const Config& config);
    [[nodiscard]] bool prepare_fonts(const assets::FontAssetConfig& config);
    [[nodiscard]] bool activate_font_fallbacks(const assets::FontAssetConfig& config);
    [[nodiscard]] bool configure_fonts(const assets::FontAssetConfig& config);
    void shutdown();
#if NOVELTEA_ENABLE_DEVTOOLS
    [[nodiscard]] bool set_debugger(bool visible, const std::string& context);
    [[nodiscard]] bool set_debugger_scale(float scale);
    [[nodiscard]] float debugger_scale() const noexcept { return m_debugger_scale; }
    [[nodiscard]] devtools::RmlUiDebuggerSnapshot debugger_snapshot() const;
    [[nodiscard]] Rml::Context* debugger_host_context() const noexcept;
#endif

    [[nodiscard]] Rml::Context* primary_context() const noexcept;
    [[nodiscard]] std::optional<UiRenderConfiguration> game_ui_render_configuration() const;
    void set_game_ui_effect_observation(bool enabled);
    [[nodiscard]] std::optional<UiEffectActivity> game_ui_effect_activity() const;
    [[nodiscard]] Rml::Context* context_for(ContextKey key);
    [[nodiscard]] Rml::Context* find_context(ContextKey key) const noexcept;
    [[nodiscard]] const std::vector<ContextRecord>& contexts() const noexcept;
    [[nodiscard]] std::vector<ContextRecord>& contexts() noexcept;
    [[nodiscard]] const ResolvedContextMetrics*
    context_metrics(Rml::Context* context) const noexcept;
    void sort_contexts();

    [[nodiscard]] AssetRmlFileInterface* file_interface() const noexcept;

    void cancel_mouse_input();
    [[nodiscard]] bool process_event(const SDL_Event& event,
                                     const VisibleDocumentPredicate& has_visible_document,
                                     const LayoutEventDispatch& dispatch_layout_event);
    struct ScreenHit {
        Rml::Context* context = nullptr;
        Rml::Element* element = nullptr;
        Vec2 point{}; // In the context's own pixels.
    };
    // The element that would take a pointer there. Dispatches nothing.
    [[nodiscard]] ScreenHit topmost_element(Vec2 reference_point,
                                            const VisibleDocumentPredicate& has_visible_document);
    [[nodiscard]] std::optional<Vec2> event_reference_point(const SDL_Event& event) const;
    [[nodiscard]] std::optional<Vec2> context_to_reference(const Rml::Context* context,
                                                           Vec2 point) const;
    [[nodiscard]] std::optional<Vec2> reference_to_context(const Rml::Context* context,
                                                           Vec2 point) const;
    [[nodiscard]] bool mouse_buttons_active() const noexcept
    {
        return !m_active_mouse_buttons.empty();
    }
    [[nodiscard]] bool process_event_in_context(Rml::Context* context, const SDL_Event& event);
    [[nodiscard]] bool last_event_scrollable_pointer_target() const noexcept
    {
        return m_last_event_scrollable_pointer_target;
    }
    [[nodiscard]] bool last_event_active_text_pointer_target() const noexcept
    {
        return m_last_event_active_text_pointer_target;
    }
    void resize(const PresentationMetrics& presentation);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconfigure_environment(const PresentationMetrics& presentation,
                            const core::RuntimeUserSettings& settings);
    [[nodiscard]] core::Result<PreparedEnvironment, core::Diagnostics>
    prepare_environment(const PresentationMetrics& presentation,
                        const core::RuntimeUserSettings& settings,
                        bool force_media_query_refresh = true) const;
    void commit_environment(PreparedEnvironment prepared) noexcept;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconfigure_user_settings(const core::RuntimeUserSettings& settings);
    [[nodiscard]] const core::RuntimeUserSettings& user_settings() const noexcept
    {
        return m_user_settings;
    }

    void begin_frame(const core::RuntimeClockUpdate& clocks);
    void update_contexts();
    void set_final_output_framebuffer(std::uint16_t framebuffer);
    void set_postprocess_framebuffers(std::uint16_t world, std::uint16_t full_game);
    void set_world_overlay_framebuffers(std::uint16_t source, std::uint16_t target,
                                        bool transition_active);
    void render_world_overlay_source();
    [[nodiscard]] bool render_layout_surface(Rml::Context* context, RenderSurfaceExtent extent,
                                             std::uint16_t framebuffer);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    submit_layout_surface(Rml::Context* context, RenderSurfaceExtent extent,
                          std::uint16_t framebuffer);
    [[nodiscard]] std::optional<std::uint16_t>
    layout_surface_slot(Rml::Context* context) const noexcept;
    void render_world_overlay_target();
    [[nodiscard]] bool render_world_overlay_source(std::span<const std::int32_t> external_orders,
                                                   const WorldOverlayExternalDraw& draw_external);
    [[nodiscard]] bool render_world_overlay_target(std::span<const std::int32_t> external_orders,
                                                   const WorldOverlayExternalDraw& draw_external);
    void end_frame(bool include_debug_plane = true);
    void reset_backend_state();

    void set_perf_logging_enabled(bool enabled);
    // Optional benchmark-only stage clocks. Disabled in Clean and production runs.
    void set_benchmark_timing(bool enabled) noexcept { m_benchmark_timing = enabled; }
    [[nodiscard]] std::optional<std::pair<double, double>> benchmark_frame_timing() const noexcept
    {
        return m_benchmark_timing ? std::optional{std::pair{m_benchmark_update_seconds,
                                                            m_benchmark_render_seconds}}
                                  : std::nullopt;
    }
    void set_base_direct_compatibility(bool enabled);
    void set_raster_snapping(bool geometry_enabled, bool text_enabled);
    void set_context_render_observer(ContextRenderObserver observer);
    void set_context_initializer(ContextInitializer initializer);
    void set_error_sink(std::function<void(std::string)> sink, bool include_warnings = false);
    [[nodiscard]] std::optional<std::uint64_t> layout_error_serial() const noexcept;
    void set_cursor_owner_resolver(CursorOwnerResolver resolver);
    void set_cursor_presentation_resolver(CursorPresentationResolver resolver);
#if NOVELTEA_ENABLE_DEVTOOLS
    void set_devtools_log_sink(DevtoolsLogSink sink);
#endif
    void set_context_clock(ContextKey key);
    void set_context_material_parameters(
        Rml::Context* context, std::optional<core::LayoutMountOccurrenceId> occurrence,
        std::vector<core::PresentationMaterialParameter> parameters,
        std::vector<core::PresentationMaterialTextureBinding> textures, double camera_zoom);
    // Keeps focus and document state for when input returns.
    void set_context_input_suspended(Rml::Context* context, bool suspended);
    [[nodiscard]] bool is_context_input_suspended(Rml::Context* context) const noexcept;
    void set_context_presentation_order(Rml::Context* context,
                                        std::optional<std::int32_t> order) noexcept;
    void set_stage_image_host(const bgfx_backend::RenderHost* host);
    [[nodiscard]] StageImageToken issue_stage_image(Rml::Context* context,
                                                    RenderSurfaceLease image);
    [[nodiscard]] bool replace_stage_image(Rml::Context* context, StageImageToken token,
                                           RenderSurfaceLease image);
    void retire_stage_image(Rml::Context* context, StageImageToken token);

    void refresh_pointer_cursor(const VisibleDocumentPredicate& has_visible_document,
                                const LayoutEventDispatch& dispatch_layout_event);
    [[nodiscard]] bool wants_pointer_input() const;
    [[nodiscard]] bool wants_keyboard_input() const;
    [[nodiscard]] const PresentationMetrics& presentation() const noexcept;

private:
    struct PlaneRenderer {
        core::PresentationPlane plane = core::PresentationPlane::GameUi;
        bool world_transition_source = false;
        bool host_surface = false;
        bool layout_surface = false;
        std::uint32_t layout_surface_slot = 0;
        std::unique_ptr<Rml::RenderInterface> owned;
        BgfxRenderInterface* bgfx = nullptr;
        bool view_range_started = false;
    };

    [[nodiscard]] Rml::Context* context_for(ContextKey key, bool run_initializer);
    [[nodiscard]] Rml::RenderInterface* renderer_for(ContextKey key,
                                                     const ResolvedContextMetrics& metrics);
    [[nodiscard]] core::Result<ResolvedContextMetrics, std::string>
    resolve_context_environment(ContextKey key, const PresentationMetrics& presentation,
                                const core::RuntimeUserSettings& settings) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconfigure_context_environment(const PresentationMetrics& presentation,
                                    const core::RuntimeUserSettings& settings,
                                    bool force_media_query_refresh);
    void apply_context_environment(Rml::Context& context, const ResolvedContextMetrics& metrics,
                                   bool force_media_query_refresh = false) const;
    [[nodiscard]] bool
    dispatch_transformed_event(const SDL_Event& event, const PresentationTransform& transform,
                               std::optional<Vec2> host_pointer,
                               std::optional<Vec2> reference_pointer,
                               const VisibleDocumentPredicate& has_visible_document,
                               const LayoutEventDispatch& dispatch_layout_event,
                               bool dispatch_runtime = true, bool dispatch_debugger = true);
    void reset_pointer_state();
    void publish_cursor_request(std::string_view cursor_name);
    void resolve_cursor_requests(const std::vector<std::uint64_t>& front_to_back);
    void configure_plane_output_framebuffers();
    void render_contexts(bool world_source_only, bool world_target_only, bool include_debug_plane);
    void render_context(ContextRecord& record);
    [[nodiscard]] bool render_world_overlay_sequence(bool source,
                                                     std::span<const std::int32_t> external_orders,
                                                     const WorldOverlayExternalDraw& draw_external);

    [[nodiscard]] BgfxRenderInterface* eligible_stage_image_renderer(Rml::Context* context) const;
    const assets::AssetManager* m_assets = nullptr;
    const bgfx_backend::RenderHost* m_stage_image_host = nullptr;
    SDL_Window* m_window = nullptr;
    const ShaderMaterialProject* m_shader_materials = nullptr;
    host::CursorAuthority* m_cursor_authority = nullptr;
    PresentationMetrics m_presentation{};
    ResolvedContextMetrics m_default_context_metrics{};
    core::RuntimeUserSettings m_user_settings = core::RuntimeUserSettings::defaults();
    core::RuntimeClockUpdate m_clocks{};
    std::unique_ptr<AssetRmlFileInterface> m_file_interface;
    std::unique_ptr<SdlSystemInterface> m_system_interface;
    std::vector<ContextRecord> m_contexts;
    std::uint32_t m_contexts_submitted_this_frame = 0;
    std::uint64_t m_last_context_perf_log_ms = 0;
    std::vector<PlaneRenderer> m_plane_renderers;
    std::unordered_set<Rml::Context*> m_rendered_contexts;
    ContextRenderObserver m_context_render_observer;
    ContextInitializer m_context_initializer;
    CursorOwnerResolver m_cursor_owner_resolver;
    CursorPresentationResolver m_cursor_presentation_resolver;
    std::unordered_map<std::uint64_t, Vec2> m_active_touches;
    std::unordered_set<std::uint64_t> m_debugger_observed_touches;
    std::unordered_set<std::uint64_t> m_debugger_active_touches;
    std::unordered_set<std::uint8_t> m_active_mouse_buttons;
    std::optional<Vec2> m_mouse_capture_reference;
#if NOVELTEA_ENABLE_DEVTOOLS
    bool m_debugger_initialized = false;
    std::string m_debugger_context;
    Rml::Context* m_debugger_host_context = nullptr;
    float m_debugger_scale = 1.0f;
#endif
    Rml::Context* m_primary_context = nullptr;
    Rml::Context* m_active_cursor_context = nullptr;
    std::optional<Vec2> m_reference_pointer;
    std::uint64_t m_next_cursor_source_id = 1;
    bool m_pointer_inside = false;
    bool m_last_event_scrollable_pointer_target = false;
    bool m_last_event_active_text_pointer_target = false;
    bool m_headless_render = false;
    bool m_perf_logging = false;
    bool m_benchmark_timing = false;
    bool m_ui_effect_observation = false;
    double m_benchmark_update_seconds = 0.0;
    double m_benchmark_render_seconds = 0.0;
    bool m_base_direct_compatibility = false;
    bool m_geometry_raster_snapping = true;
    bool m_text_raster_snapping = true;
    bool m_world_transition_active = false;
    bool m_world_transition_source_enabled = false;
    bool m_world_transition_target_enabled = false;
    std::uint16_t m_world_transition_source_framebuffer = UINT16_MAX;
    std::uint16_t m_world_transition_target_framebuffer = UINT16_MAX;
    std::uint16_t m_world_postprocess_framebuffer = UINT16_MAX;
    std::uint16_t m_full_game_postprocess_framebuffer = UINT16_MAX;
    std::uint16_t m_final_output_framebuffer = UINT16_MAX;
    bool m_rml_initialized = false;
};

} // namespace ui::rmlui
} // namespace noveltea
