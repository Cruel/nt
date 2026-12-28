#pragma once
#ifndef NOVELTEA_RENDER_RENDER_SURFACE_HPP
#define NOVELTEA_RENDER_RENDER_SURFACE_HPP

#include <cstdint>
#include <memory>

namespace noveltea {

// An opaque, generation-checked lease on a RenderHost target. No bgfx
// handle is exposed and an expired lease cannot refer to a recycled target.
struct RenderSurface {
    std::uint16_t slot = UINT16_MAX;
    std::uint64_t generation = 0;
    bool operator==(const RenderSurface&) const = default;
};

// Physical color attachment format for Stage targets and private intermediates.
enum class RenderSurfaceFormat : std::uint8_t {
    Rgba8,
    Rgba16f,
    // Simulation state only. Stage targets never use it.
    Rgba32f
};

[[nodiscard]] constexpr std::uint64_t
render_surface_bytes_per_pixel(RenderSurfaceFormat format) noexcept
{
    switch (format) {
    case RenderSurfaceFormat::Rgba32f:
        return 16;
    case RenderSurfaceFormat::Rgba16f:
        return 8;
    case RenderSurfaceFormat::Rgba8:
        break;
    }
    return 4;
}

// Spatial color targets store premultiplied RGBA8 in the renderer's existing
// compositing color space, or linear RGBA16F for internal HDR scratch/intermediates.
// No implicit sRGB conversion; depth is opt-in.
struct RenderSurfaceExtent {
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    bool operator==(const RenderSurfaceExtent&) const = default;
};

struct RetainedRenderSurface {
    RenderSurface surface;
    RenderSurfaceExtent extent;
    RenderSurfaceFormat format = RenderSurfaceFormat::Rgba8;
};

// The RenderHost supplies the deleter, which retires the exact generation.
using RenderSurfaceLease = std::shared_ptr<const RetainedRenderSurface>;

} // namespace noveltea

#endif // NOVELTEA_RENDER_RENDER_SURFACE_HPP
