#pragma once

#include "noveltea/renderer.hpp"

namespace noveltea::bgfx_backend {

class RenderHost;
class GeometrySubmission;
struct QuadLayerViews;

// The screen-space composition owner. Manages ordinary, transition and postprocess
// target generations over RenderHost's single pool and configures the fixed view schedule.
class WorldComposition {
public:
    WorldComposition(RenderHost& host, GeometrySubmission& geometry, const bool& initialized,
                     const PresentationMetrics& presentation,
                     const ShaderMaterialProject* const& materials,
                     const ShaderStandardInputs& inputs)
        : m_render_host(&host), m_geometry(geometry), m_initialized(initialized),
          m_presentation(presentation), m_shader_materials(materials),
          m_shader_standard_inputs(inputs)
    {
    }

    bool configure_frame(std::uint32_t bar_color);
    bool prepare_ordinary_world_surface();
    void composite_ordinary_world_surface();
    void shutdown();
    struct CanvasPlacement {
        std::uint16_t view;
        RasterScissor clip;
        QuadClipMap map;
    };
    [[nodiscard]] CanvasPlacement canvas_placement(Rect viewport, WorldCompositionPass pass) const;
    void configure_world_overlay(std::uint16_t view) const;
    [[nodiscard]] static QuadLayerViews game_layer_views();
    [[nodiscard]] static QuadLayerViews world_layer_views(WorldCompositionPass pass);

    void set_postprocess_material(std::optional<MaterialId> material, PostprocessScope scope);
    void set_runtime_postprocess_stack(std::vector<RuntimePostprocessPass> passes);
    void set_runtime_material_times(float gameplay_seconds, float unscaled_seconds,
                                    float camera_zoom) noexcept;
    bool prepare_postprocess_surface(bool full_world_transition);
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

    bool prepare_world_transition_surfaces(WorldTransitionSceneMode mode);
    bool reserve_world_transition_surfaces(WorldTransitionSceneMode mode,
                                           const std::function<bool()>& admit);
    void retire_world_transition_surfaces();
    void composite_world_surface_to_transition_scene(WorldCompositionPass pass);
    void composite_world_transition_scene(WorldCompositionPass pass, float opacity);
    bool composite_world_transition_material(const MaterialId& material, float progress);
    [[nodiscard]] std::uint16_t world_transition_framebuffer(WorldCompositionPass pass) const;
    [[nodiscard]] const WorldTransitionSurfaceDiagnostics&
    world_transition_surface_diagnostics() const noexcept
    {
        return m_world_transition_surface_diagnostics;
    }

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
    void touch_spatial_view(std::uint16_t view);
    bool configure_ordinary_world_surface();
    void destroy_ordinary_world_surface();
    void destroy_postprocess_surface();
    void destroy_world_transition_surfaces();
    bool admit_world_transition_surfaces(WorldTransitionSceneMode mode, bool bind_passes,
                                         const std::function<bool()>& admit = {},
                                         bool reuse_extent = false);

    [[nodiscard]] int reference_width() const { return m_presentation.reference.size.width; }
    [[nodiscard]] int reference_height() const { return m_presentation.reference.size.height; }
    [[nodiscard]] int ui_raster_width() const { return m_presentation.ui_raster.size.width; }
    [[nodiscard]] int ui_raster_height() const { return m_presentation.ui_raster.size.height; }
    [[nodiscard]] const WorldRasterMetrics& world_raster() const
    {
        return m_presentation.world_raster;
    }

    RenderHost* m_render_host;
    GeometrySubmission& m_geometry;
    const bool& m_initialized;
    const PresentationMetrics& m_presentation;
    const ShaderMaterialProject* const& m_shader_materials;
    const ShaderStandardInputs& m_shader_standard_inputs;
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
};

} // namespace noveltea::bgfx_backend
