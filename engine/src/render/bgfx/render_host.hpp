#pragma once

#include "noveltea/core/spatial_math.hpp"
#include "noveltea/render/render_host_types.hpp"
#include "noveltea/render_diagnostics.hpp"
#include "render/bgfx/bgfx_renderer_internal.hpp"
#include "render/bgfx/bgfx_material_binder.hpp"
#include "render/bgfx/bgfx_typed_asset_loader.hpp"
#include "render/bgfx/render_surface_pool.hpp"
#include "render/bgfx/simulation_surface_pool.hpp"

#include <bgfx/bgfx.h>
#include <bitset>
#include <functional>
#include <tuple>

namespace noveltea::bgfx_backend {

// Render-surface samples use premultiplied alpha and logical top-left UVs.
[[nodiscard]] inline Rect orient_surface_uv(Rect uv, bool origin_bottom_left) noexcept
{
    if (origin_bottom_left) {
        uv.y = 1.0f - uv.y;
        uv.height = -uv.height;
    }
    return uv;
}

class RenderHost;

// Reserved once in the real bgfx transient arena, then suballocated without
// consulting the shared allocator again. Only direct Canvas consumes this
// storage. Unused reservations can be reused by later admissions in the frame.
class DirectCanvasArena {
public:
    struct Slice {
        bgfx::TransientVertexBuffer vertices;
        bgfx::TransientIndexBuffer indices;
        std::uint32_t first_quad;
        std::uint32_t quads;
    };

    [[nodiscard]] bool reserve(std::size_t quads, const bgfx::VertexLayout& layout);
    [[nodiscard]] std::optional<Slice> take(std::uint32_t quads);
    [[nodiscard]] std::size_t remaining() const noexcept { return m_reserved - m_used; }
    [[nodiscard]] std::size_t cursor() const noexcept { return m_used; }
    // Only unsubmitted preparation may rewind a cursor.
    void rewind(std::size_t cursor) noexcept { m_used = cursor; }
    void reset() noexcept
    {
        m_chunks.clear();
        m_reserved = m_used = 0;
    }

private:
    std::vector<Slice> m_chunks;
    std::size_t m_reserved = 0;
    std::size_t m_used = 0;
};

// One allocation per reserved grid. Grids are matched by exact subdivision, so
// a reservation cannot be fragmented by the order in which grids are drawn.
class DirectGridArena {
public:
    struct Slice {
        GridSize size;
        bgfx::TransientVertexBuffer vertices;
        bgfx::TransientIndexBuffer indices;
        bool used = false;
    };

    // Checks the whole byte demand before allocating any of it.
    [[nodiscard]] bool reserve(std::span<const GridSize> grids, const bgfx::VertexLayout& layout);
    [[nodiscard]] const Slice* take(GridSize size);
    [[nodiscard]] std::size_t cursor() const noexcept { return m_taken.size(); }
    // Only unsubmitted preparation may rewind a cursor.
    void rewind(std::size_t cursor) noexcept
    {
        for (; m_taken.size() > cursor; m_taken.pop_back())
            m_slices[m_taken.back()].used = false;
    }
    void reset() noexcept
    {
        m_slices.clear();
        m_taken.clear();
    }

private:
    std::vector<Slice> m_slices;
    std::vector<std::size_t> m_taken;
};

struct RenderSurfaceSamplerBinding {
    std::string_view name;
    RenderSurface surface;
};

// The device submission context does not depend on world or UI semantics.
// Vertex/index buffer binding and submission are independent of the caller's
// material and state preparation.
class RenderPassContext {
public:
    RenderPassContext(RenderHost& host, bgfx::ViewId view) : m_host(host), m_view(view) {}
    void touch() const { bgfx::touch(m_view); }
    void submit(bgfx::ProgramHandle program) const { bgfx::submit(m_view, program); }
    void set_camera(const core::CameraMatrices& camera) const;
    [[nodiscard]] core::DiagnosticResult<void>
    set_target(std::optional<RenderSurface> target) const;
    void submit_static(bgfx::ProgramHandle program, bgfx::VertexBufferHandle vertices,
                       bgfx::IndexBufferHandle indices) const
    {
        bgfx::setVertexBuffer(0, vertices);
        bgfx::setIndexBuffer(indices);
        submit(program);
    }
    void submit_model(bgfx::ProgramHandle program, const ModelDrawBuffers& buffers) const
    {
        if (buffers.vertex_kind == ModelDrawBuffers::VertexKind::Dynamic)
            bgfx::setVertexBuffer(0, bgfx::DynamicVertexBufferHandle{buffers.vertices});
        else
            bgfx::setVertexBuffer(0, bgfx::VertexBufferHandle{buffers.vertices});
        bgfx::setIndexBuffer(bgfx::IndexBufferHandle{buffers.indices});
        submit(program);
    }
    static bool allocate_transient(const bgfx::VertexLayout& layout, std::uint32_t vertices,
                                   std::uint32_t indices,
                                   bgfx::TransientVertexBuffer& vertex_buffer,
                                   bgfx::TransientIndexBuffer& index_buffer)
    {
        return bgfx::allocTransientBuffers(&vertex_buffer, layout, vertices, &index_buffer,
                                           indices);
    }
    static void bind_transient(const bgfx::TransientVertexBuffer& vertices,
                               const bgfx::TransientIndexBuffer& indices)
    {
        bgfx::setVertexBuffer(0, &vertices);
        bgfx::setIndexBuffer(&indices);
    }
    void submit_transient(bgfx::ProgramHandle program, const bgfx::TransientVertexBuffer& vertices,
                          const bgfx::TransientIndexBuffer& indices) const
    {
        bind_transient(vertices, indices);
        submit(program);
    }
    [[nodiscard]] core::DiagnosticResult<BgfxMaterialBindResult>
    bind_material(const ShaderMaterialProject& project, const MaterialId& material,
                  BgfxMaterialBindInputs inputs,
                  std::span<const RenderSurfaceSamplerBinding> surfaces,
                  std::optional<RenderSurface> output = std::nullopt,
                  std::vector<ShaderProgramDiagnostic>* diagnostics = nullptr) const;

private:
    RenderHost& m_host;
    bgfx::ViewId m_view;
};

// Owner-thread device and GPU resource lifetime. The presentation facade
// retains its legacy composition policy, not ownership of device resources.
class RenderHost {
public:
    RenderHost() = default;
    ~RenderHost();
    RenderHost(const RenderHost&) = delete;
    RenderHost& operator=(const RenderHost&) = delete;

    bool initialize(const RendererConfig& config, IntegerSize backbuffer_size);
    [[nodiscard]] bool windowless() const noexcept { return m_windowless; }
    void shutdown();
    void reset(bool vsync, IntegerSize size, void* native_window = nullptr);
#if defined(NOVELTEA_PLATFORM_ANDROID)
    [[nodiscard]] bool matches_android_surface(void* window) const noexcept
    {
        return m_android_native_window == window;
    }
    bool rebind_android_surface(void* window, bool vsync, IntegerSize size);
#endif
    std::uint32_t frame() { return submit_frame(BGFX_FRAME_NONE); }
    // Executes queued work without presenting. Only valid while no frame is open.
    std::uint32_t silent_frame() { return submit_frame(BGFX_FRAME_FLUSH); }
    [[nodiscard]] bool frame_open() const noexcept { return m_frame_open; }
    [[nodiscard]] core::Result<void, core::Diagnostics>
    prepare_model_deformation(std::span<StageSurfacePass> passes);
    [[nodiscard]] bool bind_model_skin(const ModelDrawBuffers* model, bgfx::TextureHandle fallback);
    [[nodiscard]] std::uint32_t last_submitted_bgfx_frame() const noexcept { return m_bgfx_frame; }
    using ScreenshotCopy = std::function<void(const QuadCommand&, bgfx::ViewId)>;
    bool request_screenshot_capture(RendererScreenshotRequest request);
    [[nodiscard]] bool can_accept_screenshot_capture() const noexcept;
    [[nodiscard]] bool game_viewport_capture_pending() const noexcept;
    [[nodiscard]] bool has_pending_screenshot_readback() const noexcept;
    [[nodiscard]] bool screenshot_capture_in_flight(std::uint64_t request_id) const noexcept;
    [[nodiscard]] bool screenshot_capture_frame_active() const noexcept
    {
        return m_active_screenshot_capture.has_value() || m_windowless;
    }
    [[nodiscard]] std::uint16_t screenshot_output_framebuffer() const noexcept;
    [[nodiscard]] RenderSurface screenshot_scene_surface() const noexcept
    {
        return m_active_screenshot_capture ? m_screenshot_scene_target : m_windowless_target;
    }
    [[nodiscard]] RenderSurfaceExtent screenshot_scene_extent() const noexcept
    {
        return m_active_screenshot_capture
                   ? RenderSurfaceExtent{m_screenshot_scene_width, m_screenshot_scene_height}
                   : m_windowless_extent;
    }
    std::optional<RendererScreenshotCapture> take_screenshot_capture();
    void begin_screenshot(IntegerSize raster);
    void finalize_screenshot_capture(const PresentationMetrics&, std::uint32_t bar_color,
                                     const ScreenshotCopy&);
    void begin_frame() noexcept
    {
        m_frame_open = true;
        reset_frame_producers();
        m_spatial_views.reset();
        m_spatial_counters.passes = 0;
        m_spatial_counters.merged_quads = 0;
    }
    void reset_frame_producers() noexcept
    {
        m_frame_producers.begin_frame();
        m_view_targets = {};
    }
    [[nodiscard]] SpatialRenderCounters spatial_render_counters() const noexcept
    {
        return m_spatial_counters;
    }
    void record_view(bgfx::ViewId view) noexcept;
    void record_merge(std::uint32_t merged) noexcept { m_spatial_counters.merged_quads += merged; }
    void record_mtoon_outline() noexcept { ++m_spatial_counters.mtoon_outline_submissions; }
    [[nodiscard]] core::DiagnosticResult<void>
    declare_producer(RenderSurface surface, bgfx::ViewId first_view, bgfx::ViewId final_view)
    {
        return m_frame_producers.declare(m_surfaces, surface, first_view, final_view);
    }
    [[nodiscard]] RenderPassContext pass(bgfx::ViewId view)
    {
        return RenderPassContext(*this, view);
    }
    [[nodiscard]] core::DiagnosticResult<RenderSurface>
    create_color_surface(RenderSurfaceExtent extent);
    [[nodiscard]] core::DiagnosticResult<RenderSurface>
    create_color_depth_surface(RenderSurfaceExtent extent);
    [[nodiscard]] core::DiagnosticResult<RenderSurface>
    create_stage_surface(RenderSurfaceExtent extent, bool with_depth,
                         RenderSurfaceFormat format = RenderSurfaceFormat::Rgba8);
    [[nodiscard]] bool release_stage_surface(RenderSurface surface, RenderSurfaceExtent extent);

    [[nodiscard]] core::DiagnosticResult<RenderSurface>
    create_shadow_surface(RenderSurfaceExtent extent);
    [[nodiscard]] bool shadow_depth16(RenderSurface surface) const
    {
        const auto resource = m_surfaces.resolve(surface);
        return resource && resource.value().depth16;
    }
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    [[nodiscard]] core::DiagnosticResult<RenderSurface>
    create_editor_mask_surface(RenderSurfaceExtent extent);
    [[nodiscard]] std::uint16_t editor_bounds_texture(RenderSurface surface) const;
#endif
    // Private scratch storage for the panel producer slots, outside the
    // public generation-checked surface pool and its admission capacity.
    [[nodiscard]] core::DiagnosticResult<RenderSurfaceResource>
    layout_surface_scratch(std::uint16_t slot, RenderSurfaceExtent extent);
    [[nodiscard]] bool layout_surface_scratch_matches(std::uint16_t slot,
                                                      RenderSurfaceExtent extent) const noexcept;
    [[nodiscard]] core::DiagnosticResult<RenderSurfaceResource>
    stage_surface_scratch(std::uint16_t slot, RenderSurfaceExtent extent, bool depth,
                          RenderSurfaceFormat format = RenderSurfaceFormat::Rgba8,
                          std::uint16_t samples = 0);
    // Reserved on-demand private intermediate targets of one Stage producer (0..5).
    [[nodiscard]] core::DiagnosticResult<RenderSurfaceResource>
    stage_surface_intermediate(std::uint16_t slot, std::uint16_t index, RenderSurfaceExtent extent,
                               RenderSurfaceFormat format = RenderSurfaceFormat::Rgba8,
                               bool depth = false, std::uint16_t samples = 1);
    // Samples requested for World scratch targets. Other scratch is single-sampled.
    [[nodiscard]] static std::uint16_t world_scratch_samples();
    [[nodiscard]] HdrCapabilityDiagnostics probe_hdr_capability() const;
    [[nodiscard]] SimulationFloatCapability probe_simulation_capability() const;
    // Replaces the probed capability, for exercising every storage tier on one device.
    void set_simulation_capability_for_test(std::optional<SimulationFloatCapability> capability)
    {
        m_simulation_capability_for_test = capability;
    }
    // Memory the driver offers this application, or no limit when it does not report one.
    [[nodiscard]] std::uint64_t effect_memory_limit() const noexcept;
    void set_effect_memory_limit_for_test(std::optional<std::uint64_t> limit) noexcept
    {
        m_effect_memory_limit_for_test = limit;
    }
    void set_force_hdr_unsupported_for_test(std::optional<std::string> reason)
    {
        m_force_hdr_unsupported_reason = std::move(reason);
    }
    void retire_idle_layout_surface_scratch();
    [[nodiscard]] static Rect surface_uv(Rect logical_uv = {0, 0, 1, 1}) noexcept;
    // Opaque white surface composites can always use resident quad geometry,
    // even when a rejected candidate has exhausted the transient arena.
    [[nodiscard]] bool bind_surface_quad(const QuadCommand& command) const;
    [[nodiscard]] bool release_surface(RenderSurface surface);
    [[nodiscard]] bool live(RenderSurface surface) const noexcept
    {
        return m_surfaces.live(surface);
    }
    [[nodiscard]] bool has_depth(RenderSurface surface) const
    {
        const auto resource = m_surfaces.resolve(surface);
        return resource && resource.value().has_depth();
    }
    [[nodiscard]] RenderSurfaceFormat surface_format(RenderSurface surface) const
    {
        const auto resource = m_surfaces.resolve(surface);
        return resource ? resource.value().format : RenderSurfaceFormat::Rgba8;
    }
    [[nodiscard]] std::uint16_t texture_index(RenderSurface surface) const;
    [[nodiscard]] std::uint16_t framebuffer_index(RenderSurface surface) const;
    [[nodiscard]] core::DiagnosticResult<void>
    declare_passes(std::span<const RenderPassDeclaration> passes)
    {
        return m_frame_producers.declare_passes(m_surfaces, passes);
    }
    [[nodiscard]] core::DiagnosticResult<void>
    validate_passes(std::span<const RenderPassDeclaration> passes) const
    {
        FrameSurfaceProducers producers;
        return producers.declare_passes(m_surfaces, passes);
    }
    [[nodiscard]] bool pass_declared(const RenderPassDeclaration& pass) const
    {
        return pass.output && m_frame_producers.declared(m_surfaces, *pass.output);
    }
    [[nodiscard]] core::DiagnosticResult<bgfx::TextureHandle>
    sampler_texture(RenderSurface surface, bgfx::ViewId view,
                    std::optional<RenderSurface> output = std::nullopt) const;

    std::unique_ptr<BgfxShaderProgramCache> shader_program_cache;
    std::unique_ptr<BgfxTypedAssetLoader> typed_asset_loader;
    std::unique_ptr<BgfxMaterialBinder> material_binder;
    SimulationSurfacePool simulations;
    DirectCanvasArena direct_canvas;
    DirectCanvasArena direct_stage_text;
    DirectGridArena direct_grids;

private:
    friend class RenderPassContext;
    [[nodiscard]] core::DiagnosticResult<RenderSurface>
    create_surface(RenderSurfaceExtent extent, bool with_depth,
                   RenderSurfaceFormat format = RenderSurfaceFormat::Rgba8);
    [[nodiscard]] core::DiagnosticResult<void> set_view_target(bgfx::ViewId view,
                                                               std::optional<RenderSurface> target);
    std::array<std::optional<RenderSurface>, 1024> m_view_targets{};
    std::uint32_t submit_frame(std::uint8_t flags);
    bool m_initialized = false;
    bool m_frame_open = false;
    std::optional<SimulationFloatCapability> m_simulation_capability_for_test = std::nullopt;
    std::optional<std::string> m_force_hdr_unsupported_reason = std::nullopt;
    std::optional<std::uint64_t> m_effect_memory_limit_for_test = std::nullopt;
    bool m_windowless = false;
    RenderSurface m_windowless_target{};
    RenderSurfaceExtent m_windowless_extent{};
    bool prepare_screenshot_capture_surfaces(const RendererScreenshotRequest&, IntegerSize raster);
    void destroy_screenshot_capture_surfaces();
    bool allocate_screenshot_surface(RenderSurface&, std::uint16_t, std::uint16_t);
    std::uint16_t sample_screenshot_surface(RenderSurface, bgfx::ViewId,
                                            std::optional<RenderSurface> = std::nullopt) const;
    void touch(bgfx::ViewId view)
    {
        record_view(view);
        pass(view).touch();
    }
    SpatialRenderCounters m_spatial_counters{};
    std::bitset<1024> m_spatial_views;
    static constexpr std::size_t kScreenshotReadbackSlots = 4;
    struct ScreenshotReadbackSlot {
        std::uint16_t texture = UINT16_MAX;
        std::uint16_t width = 0;
        std::uint16_t height = 0;
        std::optional<std::uint64_t> request_id;
        std::uint32_t ready_frame = 0;
        std::vector<std::uint8_t> pixels;
    };
    [[nodiscard]] std::optional<std::size_t>
    find_free_screenshot_readback_slot(std::uint16_t preferred_width = 0,
                                       std::uint16_t preferred_height = 0) const noexcept;
    RenderSurface m_screenshot_scene_target{};
    RenderSurface m_screenshot_output_target{};
    uint16_t m_screenshot_scene_width = 0;
    uint16_t m_screenshot_scene_height = 0;
    uint16_t m_screenshot_output_width = 0;
    uint16_t m_screenshot_output_height = 0;
    std::optional<RendererScreenshotRequest> m_pending_screenshot_capture;
    std::optional<RendererScreenshotRequest> m_active_screenshot_capture;
    std::size_t m_active_screenshot_slot = 0;
    std::array<ScreenshotReadbackSlot, kScreenshotReadbackSlots> m_screenshot_readback_slots{};
    std::uint32_t m_bgfx_frame = 0;
    struct SkinRow {
        std::tuple<std::uint64_t, std::uint64_t, std::uint32_t> key;
        std::shared_ptr<const std::vector<core::Mat4>> matrices;
    };
    std::vector<bgfx::TextureHandle> m_skin_atlases;
    std::vector<SkinRow> m_skin_rows;
    std::uint32_t m_skin_frame = UINT32_MAX;
    bgfx::UniformHandle m_skin_params = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle m_skin_sampler = BGFX_INVALID_HANDLE;
    struct MorphBuffer {
        std::tuple<std::uint64_t, std::uint32_t, std::uint16_t, std::uint16_t> key;
        // Keep the immutable source alive through the bounded idle lifetime.
        // Numeric bgfx handles alone are recyclable across asset generations.
        std::shared_ptr<const core::PreparedModelPrimitive> source;
        bgfx::DynamicVertexBufferHandle handle;
        std::map<std::uint32_t, float> weights;
        std::map<std::uint32_t, float> masked_weights;
        float mouth_override;
        std::uint32_t last_frame;
    };
    std::vector<MorphBuffer> m_morph_buffers;
#if defined(NOVELTEA_PLATFORM_ANDROID)
    void* m_android_native_window = nullptr;
#endif
    RenderSurfacePool m_surfaces;
    struct IdleStageSurface {
        RenderSurfaceResource resource;
        RenderSurfaceExtent extent;
        std::uint32_t retired_frame;
    };
    std::vector<IdleStageSurface> m_idle_stage_surfaces;

    std::array<bgfx::VertexBufferHandle, 2> m_surface_quad_vertices{
        bgfx::VertexBufferHandle{UINT16_MAX}, bgfx::VertexBufferHandle{UINT16_MAX}};
    bgfx::IndexBufferHandle m_surface_quad_indices = BGFX_INVALID_HANDLE;
    struct LayoutSurfaceScratch {
        std::optional<RenderSurfaceResource> resource;
        RenderSurfaceExtent extent{};
        bool used = false;
    };
    struct StageSurfaceStorageKey {
        RenderSurfaceExtent extent{};
        RenderSurfaceFormat format = RenderSurfaceFormat::Rgba8;
        bool depth = false;
        std::uint16_t samples = 1;
        bool operator==(const StageSurfaceStorageKey&) const = default;
    };
    struct StageSurfaceCacheEntry {
        std::optional<RenderSurfaceResource> resource;
        StageSurfaceStorageKey key{};
        bool used = false;
    };
    std::array<LayoutSurfaceScratch, layout_surface_producer_capacity> m_layout_surface_scratch{};
    std::array<StageSurfaceCacheEntry, stage_producer_capacity> m_stage_surface_scratch{};
    // Up to six on-demand private intermediates for each producer slot.
    std::array<StageSurfaceCacheEntry,
               std::size_t{stage_producer_intermediate_capacity} * stage_producer_capacity>
        m_stage_intermediates{};
    FrameSurfaceProducers m_frame_producers;
};

} // namespace noveltea::bgfx_backend
