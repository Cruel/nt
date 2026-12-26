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

// Spatial color targets store premultiplied RGBA8 in the renderer's existing
// compositing color space. No implicit sRGB conversion; depth is opt-in.
struct RenderSurfaceExtent {
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    bool operator==(const RenderSurfaceExtent&) const = default;
};

struct RetainedRenderSurface {
    RenderSurface surface;
    RenderSurfaceExtent extent;
};

// The RenderHost supplies the deleter, which retires the exact generation.
using RenderSurfaceLease = std::shared_ptr<const RetainedRenderSurface>;

} // namespace noveltea

#endif // NOVELTEA_RENDER_RENDER_SURFACE_HPP
