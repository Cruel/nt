#pragma once

#include "noveltea/renderer.hpp"
#include "render/bgfx/bgfx_material_binder.hpp"
#include "render/bgfx/bgfx_typed_asset_loader.hpp"
#include "render/bgfx/render_surface_pool.hpp"

#include <bgfx/bgfx.h>

namespace noveltea::bgfx_backend {

// The device submission context does not depend on world or UI semantics.
// Vertex/index buffer binding and submission are independent of the caller's
// material and state preparation.
class RenderPassContext {
public:
    explicit RenderPassContext(bgfx::ViewId view) : m_view(view) {}
    void touch() const { bgfx::touch(m_view); }
    void submit(bgfx::ProgramHandle program) const { bgfx::submit(m_view, program); }
    void set_target(bgfx::FrameBufferHandle target) const
    {
        bgfx::setViewFrameBuffer(m_view, target);
    }
    void submit_static(bgfx::ProgramHandle program, bgfx::VertexBufferHandle vertices,
                       bgfx::IndexBufferHandle indices) const
    {
        bgfx::setVertexBuffer(0, vertices);
        bgfx::setIndexBuffer(indices);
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

private:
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
    void shutdown();
    void reset(bool vsync, IntegerSize size, void* native_window = nullptr);
#if defined(NOVELTEA_PLATFORM_ANDROID)
    [[nodiscard]] bool matches_android_surface(void* window) const noexcept
    {
        return m_android_native_window == window;
    }
    bool rebind_android_surface(void* window, bool vsync, IntegerSize size);
#endif
    std::uint32_t frame();
    void begin_frame() noexcept { m_frame_producers.begin_frame(); }
    [[nodiscard]] core::DiagnosticResult<void> declare_producer(RenderSurface surface,
                                                                bgfx::ViewId final_view)
    {
        return m_frame_producers.declare(m_surfaces, surface, final_view);
    }
    [[nodiscard]] RenderPassContext pass(bgfx::ViewId view) const
    {
        return RenderPassContext(view);
    }
    [[nodiscard]] core::DiagnosticResult<RenderSurface>
    create_color_surface(RenderSurfaceExtent extent);
    [[nodiscard]] bool release_surface(RenderSurface surface);
    [[nodiscard]] bool live(RenderSurface surface) const noexcept
    {
        return m_surfaces.live(surface);
    }
    [[nodiscard]] std::uint16_t texture_index(RenderSurface surface) const;
    [[nodiscard]] std::uint16_t framebuffer_index(RenderSurface surface) const;
    [[nodiscard]] core::DiagnosticResult<std::vector<std::size_t>>
    schedule(std::span<const RenderPassDeclaration> passes) const
    {
        return schedule_render_passes(m_surfaces, passes);
    }
    [[nodiscard]] core::DiagnosticResult<bgfx::TextureHandle>
    sampler_texture(RenderSurface surface, bgfx::ViewId view,
                    std::optional<RenderSurface> output = std::nullopt) const;

    std::unique_ptr<BgfxShaderProgramCache> shader_program_cache;
    std::unique_ptr<BgfxTypedAssetLoader> typed_asset_loader;
    std::unique_ptr<BgfxMaterialBinder> material_binder;

private:
    bool m_initialized = false;
#if defined(NOVELTEA_PLATFORM_ANDROID)
    void* m_android_native_window = nullptr;
#endif
    RenderSurfacePool m_surfaces;
    FrameSurfaceProducers m_frame_producers;
};

} // namespace noveltea::bgfx_backend
