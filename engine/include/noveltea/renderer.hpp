#pragma once

#include "noveltea/platform.hpp"
#include "noveltea/render_diagnostics.hpp"
#include "noveltea/render/quad_batch.hpp"
#include "noveltea/render/stage_surface_pass.hpp"
#include "noveltea/render/material.hpp"
#include "noveltea/render/rasterization_policy.hpp"
#include "noveltea/render/render_surface.hpp"
#include "noveltea/render/render_host_types.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/diagnostic.hpp"
#include "noveltea/render/shader.hpp"
#include "noveltea/active_text_layout.hpp"
#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/text/font.hpp"
#include "noveltea/text/text.hpp"
#include "noveltea/text/text_lab.hpp"
#include "noveltea/text/text_layout.hpp"
#include "noveltea/surface.hpp"

#include <cstddef>
#include <cstdint>
#include <array>
#include <bitset>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace noveltea {

enum class WorldCompositionPass : std::uint8_t {
    Ordinary,
    Source,
    Target,
    GameUiUnderlay,
};

enum class WorldTransitionSceneMode : std::uint8_t {
    SourceOnly,
    TargetOnly,
    Dual,
};

struct WorldTransitionSurfaceDiagnostics {
    std::uint64_t world_target_allocations = 0;
    std::uint64_t world_target_reuses = 0;
    std::uint64_t world_target_retirements = 0;
    std::uint64_t native_scene_target_allocations = 0;
    std::uint64_t native_scene_target_reuses = 0;
    std::uint64_t native_scene_target_retirements = 0;
    std::uint32_t active_world_targets = 0;
    std::uint32_t active_native_scene_targets = 0;
    std::uint32_t peak_native_scene_targets = 0;
};

struct PostprocessSurfaceDiagnostics {
    std::uint64_t allocations = 0;
    std::uint64_t reuses = 0;
    std::uint64_t retirements = 0;
    bool active = false;
};

enum class RuntimeMaterialFacet : std::uint8_t {
    OccurrenceTime,
    PaintWidth,
    PaintHeight,
    ViewportWidth,
    ViewportHeight,
    CameraZoom,
};

enum class RuntimeMaterialClock : std::uint8_t {
    Gameplay,
    UnscaledPresentation,
};

struct RuntimeMaterialUniform {
    std::string name;
    std::optional<ShaderUniformValue> value;
    std::optional<RuntimeMaterialFacet> facet;
    RuntimeMaterialClock clock = RuntimeMaterialClock::Gameplay;
    bool operator==(const RuntimeMaterialUniform&) const = default;
};

struct RuntimePostprocessPass {
    std::string stable_identity;
    MaterialId material;
    PostprocessScope scope = PostprocessScope::World;
    std::vector<RuntimeMaterialUniform> uniforms;
    std::vector<MaterialTextureOverride> textures;
    bool operator==(const RuntimePostprocessPass&) const = default;
};

namespace bgfx_backend {
class RenderHost;
struct PreparedMaterialBindings;
} // namespace bgfx_backend
class PreparedDirectCanvasBatch;
using DirectCanvasBatchLease = std::shared_ptr<const PreparedDirectCanvasBatch>;
class RetainedDirectCanvasBatch;
using RetainedDirectCanvasBatchLease = std::shared_ptr<const RetainedDirectCanvasBatch>;

class Renderer {
public:
    Renderer();
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool initialize(const RendererConfig& config);
    void begin_frame();
    void end_frame();
    [[nodiscard]] SpatialRenderCounters spatial_render_counters() const noexcept;
    // bgfx submission identity for diagnostic frame attribution, not a GPU completion fence.
    [[nodiscard]] std::uint32_t last_submitted_bgfx_frame() const noexcept;
    void resize(const PresentationMetrics& presentation);
#if defined(NOVELTEA_PLATFORM_ANDROID)
    // Rebind a newly created Android ANativeWindow without dropping game state or GPU resources.
    [[nodiscard]] bool rebind_android_surface(void* native_window);
    [[nodiscard]] bool matches_android_surface(void* native_window) const noexcept;
#endif
    void shutdown();
    [[nodiscard]] bool request_screenshot_capture(RendererScreenshotRequest request);
    [[nodiscard]] std::optional<RendererScreenshotCapture> take_screenshot_capture();
    [[nodiscard]] bool game_viewport_capture_pending() const noexcept;
    [[nodiscard]] bool screenshot_capture_frame_active() const noexcept;
    [[nodiscard]] std::uint16_t screenshot_output_framebuffer() const noexcept;
    void finalize_screenshot_capture();

    void draw_2d(const QuadBatch& batch);
    void draw_world_2d(const QuadBatch& batch, WorldCompositionPass pass, float opacity = 1.0f);
    // All commands for an ordered Stage output share the same view. Scissor
    // is evaluated in the world raster rather than the native UI raster.
    void draw_stage_canvas(const QuadBatch& batch, Rect logical_viewport, WorldCompositionPass pass,
                           float opacity = 1.0f);
    // Admission checks every binding, then reserves actual shared-arena storage.
    // All batches of a direct render plan must be prepared together before any
    // are submitted. The prepared packets expire at end_frame().
    [[nodiscard]] core::Result<void, core::Diagnostics>
    admit_direct_canvas(std::span<const QuadBatch* const> batches, std::size_t quad_budget,
                        const QuadBatch* binding_samples = nullptr);
    [[nodiscard]] core::Result<std::vector<DirectCanvasBatchLease>, core::Diagnostics>
    prepare_direct_canvas(std::span<const QuadBatch* const> batches);
    // CPU-only, replayable sample. Resolves bindings once and pins their assets.
    [[nodiscard]] core::Result<std::vector<RetainedDirectCanvasBatchLease>, core::Diagnostics>
    retain_direct_canvas(std::span<const QuadBatch* const> batches);
    // Replays without consulting the current Material catalog. No transient
    // storage belongs to a retained packet; it is materialized per frame.
    [[nodiscard]] core::Result<std::vector<DirectCanvasBatchLease>, core::Diagnostics>
    prepare_direct_canvas(std::span<const RetainedDirectCanvasBatchLease> batches);
    void draw_direct_canvas(const PreparedDirectCanvasBatch& batch, Rect logical_viewport,
                            WorldCompositionPass pass);
    void draw_direct_world_overlay(const PreparedDirectCanvasBatch& batch, std::uint16_t view);
    // Only committed demand is renewed immediately after bgfx::frame(), ahead
    // of other consumers in the next frame.
    void set_direct_canvas_next_budget(std::size_t quads) noexcept
    {
        m_direct_canvas_next_budget = quads;
    }
    [[nodiscard]] core::Result<RenderSurfaceLease, core::Diagnostics>
    allocate_stage_surface(Rect logical_viewport, bool with_depth = false);
    [[nodiscard]] core::Result<void, core::Diagnostics> draw_stage_surface_passes(
        std::span<const StageSurfacePass> passes,
        const std::function<core::Result<void, core::Diagnostics>(
            const LayoutSurfaceBatch&, RenderSurfaceExtent, std::uint16_t)>& render_layout = {},
        bool preflight = false);
    [[nodiscard]] bool retained_stage_sample() const noexcept { return m_retained_stage_sample; }
    [[nodiscard]] core::Result<void, core::Diagnostics>
    validate_stage_surface_passes(std::span<const StageSurfacePass> passes) const;
    // Reserve one producer slot until the actual bgfx frame is submitted.
    // Failed scratch rendering cannot overwrite a previously admitted panel.
    [[nodiscard]] bool layout_surface_slot_queued(std::uint16_t slot) const noexcept;
    [[nodiscard]] core::Result<void, core::Diagnostics> render_layout_surface_transaction(
        const StageSurfacePass& pass, std::uint16_t slot, bool preflight,
        const std::function<core::Result<void, core::Diagnostics>(RenderSurfaceExtent,
                                                                  std::uint16_t)>& render);

    void draw_world_overlay_2d(const QuadBatch& batch, std::uint16_t view, float opacity = 1.0f);
    void composite_ordinary_world_surface();
    void set_postprocess_material(std::optional<MaterialId> material,
                                  PostprocessScope scope = PostprocessScope::World);
    void set_runtime_postprocess_stack(std::vector<RuntimePostprocessPass> passes);
    void set_runtime_material_times(float gameplay_seconds, float unscaled_seconds,
                                    float camera_zoom) noexcept;
    [[nodiscard]] bool prepare_postprocess_surface(bool full_world_transition);
    void composite_postprocess_surface(PostprocessScope scope);
    void composite_postprocess_surface();
    void retire_postprocess_surface();
    [[nodiscard]] std::optional<PostprocessScope> active_postprocess_scope() const noexcept;
    [[nodiscard]] std::uint16_t postprocess_framebuffer() const noexcept;
    [[nodiscard]] std::uint16_t postprocess_framebuffer(PostprocessScope scope) const noexcept;
    [[nodiscard]] const PostprocessSurfaceDiagnostics&
    postprocess_surface_diagnostics() const noexcept
    {
        return m_postprocess_surface_diagnostics;
    }
    [[nodiscard]] bool prepare_world_transition_surfaces(WorldTransitionSceneMode mode);
    // Allocate and admit writable generations before a finite operation starts.
    // No render-pass declarations or GPU submissions are made by reservation.
    [[nodiscard]] bool reserve_world_transition_surfaces(WorldTransitionSceneMode mode,
                                                         const std::function<bool()>& admit);
    void retire_world_transition_surfaces();
    void composite_world_surface_to_transition_scene(WorldCompositionPass pass);
    void composite_world_transition_scene(WorldCompositionPass pass, float opacity = 1.0f);
    [[nodiscard]] std::uint16_t world_transition_framebuffer(WorldCompositionPass pass) const;
    [[nodiscard]] const WorldTransitionSurfaceDiagnostics&
    world_transition_surface_diagnostics() const noexcept
    {
        return m_world_transition_surface_diagnostics;
    }
    void draw_fullscreen_color(Color color);
    void set_shader_material_project(const ShaderMaterialProject* project);
    void set_asset_lease_lookup_scope(assets::AssetLeaseLookupScope scope) noexcept;
    void set_shader_standard_inputs(const ShaderStandardInputs& inputs);
    void set_bar_color(std::uint32_t bar_color_rgba) { m_bar_color_rgba = bar_color_rgba; }
    FontHandle load_font(const FontDesc& desc);
    TextLayout layout_text(const Text& text) const;
    TextLayout layout_text(const StyledText& text) const;
    TextLayout layout_text(const StyledText& text, float raster_scale) const;
    TextMetrics measure_text(const Text& text) const;
    void draw_text(const Text& text);
    void draw_text(const TextLayout& layout);
    void draw_text(const TextRun& run);
    void draw_active_text(const ActiveTextLayout& layout);
    TextMetrics measure_text(FontHandle font, std::string_view text, float size) const;

    const char* renderer_name() const;
    [[nodiscard]] const RendererDeviceDiagnostics& device_diagnostics() const noexcept
    {
        return m_device_diagnostics;
    }
    const char* active_shader_variant() const;
    [[nodiscard]] const ShaderMaterialProject& builtin_hotspot_material_project() const noexcept
    {
        return m_builtin_hotspot_materials;
    }
    const char* texture_status() const { return m_texture_status.c_str(); }
    bool is_initialized() const { return m_initialized; }
    IntegerSize backbuffer_size() const { return m_backbuffer_size; }
    const PresentationMetrics& presentation() const { return m_presentation; }
    const ReferenceFrameMetrics& reference_frame() const { return m_presentation.reference; }
    const WorldRasterMetrics& world_raster() const { return m_presentation.world_raster; }
    const UiRasterMetrics& ui_raster() const { return m_presentation.ui_raster; }
    int reference_width() const { return reference_frame().size.width; }
    int reference_height() const { return reference_frame().size.height; }
    int ui_raster_width() const { return ui_raster().size.width; }
    int ui_raster_height() const { return ui_raster().size.height; }
    float reference_to_ui_raster_scale_x() const
    {
        return static_cast<float>(ui_raster_width()) / reference_width();
    }
    float reference_to_ui_raster_scale_y() const
    {
        return static_cast<float>(ui_raster_height()) / reference_height();
    }

    // Scissor/clip stack (logical coordinates; converted to framebuffer pixels internally).
    void push_scissor(int16_t x, int16_t y, uint16_t w, uint16_t h);
    void pop_scissor();

    // Reconfigure the swapchain between frames. No offscreen surfaces need resizing.
    void set_vsync(bool enabled);
    [[nodiscard]] bool vsync_enabled() const noexcept { return m_vsync; }

    // Draw developer overlay text (rendered in-viewport, not stdout).
    void debug_printf(uint16_t x, uint16_t y, uint8_t color, const char* fmt, ...);

private:
    [[nodiscard]] bool allocate_surface(RenderSurface& surface, std::uint16_t width,
                                        std::uint16_t height);
    bool release_surface(RenderSurface& surface);
    [[nodiscard]] std::uint16_t surface_texture(RenderSurface surface) const;
    [[nodiscard]] std::uint16_t surface_framebuffer(RenderSurface surface) const;
    [[nodiscard]] bool valid_surface(RenderSurface surface) const;
    [[nodiscard]] bool declare_surface_producer(RenderSurface surface, std::uint16_t first_view,
                                                std::uint16_t final_view);
    [[nodiscard]] bool bind_surface_target(std::uint16_t view, std::optional<RenderSurface> target);
    [[nodiscard]] std::uint16_t
    sample_surface(RenderSurface surface, std::uint16_t view,
                   std::optional<RenderSurface> output = std::nullopt) const;
    void record_spatial_view(std::uint16_t view) noexcept;
    void touch_spatial_view(std::uint16_t view);
    void create_2d();
    void destroy_2d();
    [[nodiscard]] bool prepare_ordinary_world_surface();
    [[nodiscard]] bool configure_ordinary_world_surface();
    void destroy_ordinary_world_surface();
    void destroy_postprocess_surface();
    void destroy_world_transition_surfaces();
    [[nodiscard]] bool admit_world_transition_surfaces(WorldTransitionSceneMode mode,
                                                       bool bind_passes,
                                                       const std::function<bool()>& admit = {},
                                                       bool reuse_extent = false);
    void create_text();
    void destroy_text();
    void resize_text();
    void submit_quad(const QuadCommand& command);
    bool submit_quad(const QuadCommand& command, std::uint16_t view, float opacity,
                     std::optional<RasterScissor> raster_clip = std::nullopt,
                     bool require_complete = false);
    void submit_default_quad(const QuadCommand& command);
    bool submit_default_quad(const QuadCommand& command, std::uint16_t view,
                             std::optional<RasterScissor> raster_clip = std::nullopt);
    bool submit_premultiplied_quad(const QuadCommand& command, std::uint16_t view, bool blend,
                                   std::optional<RasterScissor> raster_clip = std::nullopt);
    void submit_copy_quad(const QuadCommand& command, std::uint16_t view);
    [[nodiscard]] bool submit_material_quad(const QuadCommand& command);
    [[nodiscard]] bool
    submit_material_quad(const QuadCommand& command, std::uint16_t view,
                         std::optional<RasterScissor> raster_clip = std::nullopt);
    [[nodiscard]] bool bind_material_quad(const QuadCommand& command, std::uint16_t view,
                                          std::uint16_t& program,
                                          bgfx_backend::PreparedMaterialBindings* prepared);
    void submit_direct_canvas(const PreparedDirectCanvasBatch& batch, std::uint16_t view,
                              std::optional<RasterScissor> clip);
    void renew_direct_canvas_reservation();
    [[nodiscard]] bool submit_postprocess_quad(const QuadCommand& command, std::uint16_t view,
                                               RenderSurface input,
                                               std::optional<RenderSurface> output);

    struct ScissorRect {
        int16_t x = 0, y = 0;
        uint16_t w = 0, h = 0;
        bool active = false;
    };
    ScissorRect current_scissor() const;
    RasterScissor current_ui_raster_scissor() const;

    const assets::AssetManager* m_assets = nullptr;
    const ShaderMaterialProject* m_shader_materials = nullptr;
    assets::AssetLeaseLookupScope m_asset_lease_lookup_scope =
        assets::AssetLeaseLookupScope::Runtime;
    ShaderStandardInputs m_shader_standard_inputs{};
    RendererDeviceDiagnostics m_device_diagnostics;
    bool m_initialized = false;
    bool m_vsync = true;
    PresentationMetrics m_presentation{};
    IntegerSize m_backbuffer_size{};
    std::uint32_t m_bar_color_rgba = 0x000000ff;

    // Scissor stack (logical coords, pushed at logical coords, converted on pop).
    std::vector<ScissorRect> m_scissor_stack;

    // Backend resource handles (stored as uint16_t indices; UINT16_MAX = invalid).
    uint16_t m_quad_program = UINT16_MAX;
    uint16_t m_world_mesh_program = UINT16_MAX;
    uint16_t m_world_surface_program = UINT16_MAX;
    uint16_t m_video_alpha_program = UINT16_MAX;
    uint16_t m_video_alpha_sampler = UINT16_MAX;
    uint16_t m_premultiplied_quad_program = UINT16_MAX;
    uint16_t m_hotspot_alpha_program = UINT16_MAX;
    uint16_t m_hotspot_custom_program = UINT16_MAX;
    uint16_t m_checker_texture = UINT16_MAX;
    uint16_t m_white_texture = UINT16_MAX;
    uint16_t m_sampler = UINT16_MAX;
    RenderSurface m_world_color_target{};
    uint16_t m_world_color_width = 0;
    uint16_t m_world_color_height = 0;
    WorldRasterPolicy m_world_color_policy = WorldRasterPolicy::Capped;
    std::array<RenderSurface, 2> m_world_transition_world_targets{};
    std::array<RenderSurface, 2> m_world_transition_scene_targets{};
    uint16_t m_world_transition_world_width = 0;
    uint16_t m_world_transition_world_height = 0;
    uint16_t m_world_transition_scene_width = 0;
    uint16_t m_world_transition_scene_height = 0;
    WorldRasterPolicy m_world_transition_world_policy = WorldRasterPolicy::Capped;
    WorldTransitionSceneMode m_world_transition_scene_mode = WorldTransitionSceneMode::SourceOnly;
    std::uint8_t m_world_transition_scene_count = 0;
    WorldTransitionSurfaceDiagnostics m_world_transition_surface_diagnostics{};
    std::array<RenderSurface, 2> m_postprocess_scene_targets{};
    std::array<RenderSurface, 6> m_postprocess_intermediate_targets{};
    uint16_t m_postprocess_scene_width = 0;
    uint16_t m_postprocess_scene_height = 0;
    std::optional<MaterialId> m_postprocess_material;
    PostprocessScope m_postprocess_material_scope = PostprocessScope::World;
    std::optional<PostprocessScope> m_active_postprocess_scope;
    std::vector<RuntimePostprocessPass> m_runtime_postprocess_stack;
    float m_runtime_gameplay_seconds = 0.0f;
    float m_runtime_unscaled_seconds = 0.0f;
    float m_runtime_camera_zoom = 1.0f;
    std::unordered_map<std::string, float> m_postprocess_epochs;
    PostprocessSurfaceDiagnostics m_postprocess_surface_diagnostics{};
    uint32_t m_default_text_font = 0;
    void* m_text_renderer = nullptr;
    std::unique_ptr<bgfx_backend::RenderHost> m_render_host;
    std::uint16_t m_stage_producer_count = 0;
    std::size_t m_direct_canvas_next_budget = 0;
    struct StageSurfaceSubmission {
        RenderSurfaceLease target;
        std::uint16_t view;
        bool success = false;
    };
    std::vector<StageSurfaceSubmission> m_stage_surface_submissions;
    std::vector<RenderSurface> m_initialized_stage_surfaces;
    bool m_retained_stage_sample = false;
    struct LayoutSurfaceSubmission {
        std::uint16_t slot;
        RenderSurfaceLease target;
        core::Diagnostics errors;
    };
    std::vector<LayoutSurfaceSubmission> m_layout_surface_submissions;
    std::vector<RenderSurface> m_initialized_layout_surfaces;
    std::shared_ptr<int> m_surface_lifetime;
    ShaderMaterialProject m_builtin_hotspot_materials = make_builtin_hotspot_material_project();
    std::string m_texture_status = "procedural checker";
};

} // namespace noveltea
