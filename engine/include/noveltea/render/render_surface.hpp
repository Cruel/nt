#pragma once

#include <cstdint>

namespace noveltea {

// An opaque, generation-checked lease on a RenderHost color target. No bgfx
// handle is exposed and an expired lease cannot refer to a recycled target.
struct RenderSurface {
    std::uint16_t slot = UINT16_MAX;
    std::uint64_t generation = 0;
    bool operator==(const RenderSurface&) const = default;
};

// Spatial color targets store premultiplied RGBA8 in the renderer's existing
// compositing color space. No implicit sRGB conversion or depth attachment.
struct RenderSurfaceExtent {
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    bool operator==(const RenderSurfaceExtent&) const = default;
};

} // namespace noveltea
