#include "render/bgfx/render_host.hpp"

#include <SDL3/SDL_log.h>
#if defined(NOVELTEA_PLATFORM_ANDROID)
#include <android/native_window.h>
#endif

namespace noveltea::bgfx_backend {

namespace {
void destroy_surface_resource(RenderSurfaceResource resource)
{
    bgfx::destroy(bgfx::FrameBufferHandle{resource.framebuffer});
    bgfx::destroy(bgfx::TextureHandle{resource.texture});
}
} // namespace

RenderHost::~RenderHost() { shutdown(); }

core::DiagnosticResult<RenderSurface> RenderHost::create_color_surface(RenderSurfaceExtent extent)
{
    using Result = core::DiagnosticResult<RenderSurface>;
    if (!m_initialized)
        return Result::failure({"render_host.uninitialized", "Render host is not initialized"});
    return m_surfaces.acquire(
        extent, [](RenderSurfaceExtent size) -> std::optional<RenderSurfaceResource> {
            const auto* caps = bgfx::getCaps();
            if (size.width > caps->limits.maxTextureSize ||
                size.height > caps->limits.maxTextureSize)
                return std::nullopt;
            constexpr auto flags = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
            const auto texture = bgfx::createTexture2D(size.width, size.height, false, 1,
                                                       bgfx::TextureFormat::RGBA8, flags);
            if (!bgfx::isValid(texture))
                return std::nullopt;
            const auto framebuffer = bgfx::createFrameBuffer(1, &texture, false);
            if (!bgfx::isValid(framebuffer)) {
                bgfx::destroy(texture);
                return std::nullopt;
            }
            return RenderSurfaceResource{texture.idx, framebuffer.idx};
        });
}

bool RenderHost::release_surface(RenderSurface surface)
{
    const auto result = m_surfaces.release(surface);
    if (!result)
        return false;
    destroy_surface_resource(result.value());
    return true;
}

std::uint16_t RenderHost::texture_index(RenderSurface surface) const
{
    const auto resource = m_surfaces.resolve(surface);
    return resource ? resource.value().texture : UINT16_MAX;
}

std::uint16_t RenderHost::framebuffer_index(RenderSurface surface) const
{
    const auto resource = m_surfaces.resolve(surface);
    return resource ? resource.value().framebuffer : UINT16_MAX;
}

core::DiagnosticResult<bgfx::TextureHandle>
RenderHost::sampler_texture(RenderSurface surface, bgfx::ViewId view,
                            std::optional<RenderSurface> output) const
{
    using Result = core::DiagnosticResult<bgfx::TextureHandle>;
    const auto resource = m_frame_producers.sample(m_surfaces, surface, view, output);
    if (!resource)
        return Result::failure(resource.error());
    return Result::success(bgfx::TextureHandle{resource.value().texture});
}

void RenderHost::reset(bool vsync, IntegerSize size, void* native_window)
{
    bgfx::SwapChain swap_chain;
    swap_chain.nwh = native_window;
    swap_chain.width = static_cast<std::uint32_t>(size.width);
    swap_chain.height = static_cast<std::uint32_t>(size.height);
    bgfx::reset(vsync ? BGFX_RESET_VSYNC : 0, &swap_chain);
}

std::uint32_t RenderHost::frame() { return bgfx::frame(); }

void RenderHost::shutdown()
{
    if (!m_initialized)
        return;
    material_binder.reset();
    typed_asset_loader.reset();
    shader_program_cache.reset();
    m_surfaces.invalidate(destroy_surface_resource);
    bgfx::shutdown();
    m_initialized = false;
#if defined(NOVELTEA_PLATFORM_ANDROID)
    if (m_android_native_window) {
        ANativeWindow_release(static_cast<ANativeWindow*>(m_android_native_window));
        m_android_native_window = nullptr;
    }
#endif
}

} // namespace noveltea::bgfx_backend
