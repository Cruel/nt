#pragma once
#ifndef NOVELTEA_RENDER_STAGE_BLUR_HPP
#define NOVELTEA_RENDER_STAGE_BLUR_HPP

#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/render/stage_surface_pass.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

namespace noveltea {

inline constexpr std::size_t maximum_flatten_depth = 4;
inline constexpr std::size_t maximum_blurred_groups = 4;

// Radii a group can reach while its surfaces stay reserved, in logical pixels of its frame.
struct StageBlurRange {
    float minimum = 0;
    float maximum = 0;
};
// For inputs without a proven tighter bound.
inline constexpr StageBlurRange unbounded_stage_blur{0, stage_node_registry::maximum_blur_radius};

// Raster pixels per filtered texel, from the radius in projected raster pixels.
[[nodiscard]] constexpr std::uint16_t stage_blur_scale(float projected_radius) noexcept
{
    return projected_radius <= 8 ? 1 : projected_radius <= 16 ? 2 : 4;
}

[[nodiscard]] constexpr RenderSurfaceExtent reduced_blur_extent(RenderSurfaceExtent extent,
                                                                std::uint16_t scale) noexcept
{
    const auto reduce = [&](std::uint16_t size) {
        return static_cast<std::uint16_t>((std::uint32_t{size} + scale - 1) / scale);
    };
    return {reduce(extent.width), reduce(extent.height)};
}

// What one blurred group holds at once, at its worst radius.
struct StageBlurDemand {
    StageSurfaceEffect effect;
    std::uint16_t views = 2; // Scratch render, filter steps and promotion.
    std::uint16_t leases = 1;
    std::uint64_t bytes = 0;
};

// `minimum_projection` is the least raster pixels one logical pixel can cover while reserved; 0
// when unknown. Small projected radii filter at full resolution, so they need the most memory.
// `shaded` adds one full-size step for the group's Material or Color Matrix.
[[nodiscard]] inline StageBlurDemand
stage_blur_demand(RenderSurfaceExtent surface, StageBlurRange radius, float minimum_projection,
                  bool shaded, RenderSurfaceFormat format = RenderSurfaceFormat::Rgba8)
{
    const auto bpp = render_surface_bytes_per_pixel(format);
    const auto bytes = [&](RenderSurfaceExtent extent) {
        return std::uint64_t{extent.width} * extent.height * bpp;
    };
    StageBlurDemand result{.effect = {.scratch_format = format}, .bytes = 2 * bytes(surface)};
    if (!(radius.maximum > 0))
        return result;
    const auto reduced = reduced_blur_extent(
        surface, stage_blur_scale(std::max(0.0f, radius.minimum) * minimum_projection));
    result.effect.filter_views = shaded ? 3 : 2;
    result.effect.intermediates = {shaded ? surface : reduced, reduced};
    result.effect.intermediate_formats = {format, format};
    result.views += result.effect.filter_views;
    for (const auto extent : result.effect.intermediates)
        result.bytes += bytes(extent);
    return result;
}

} // namespace noveltea

#endif // NOVELTEA_RENDER_STAGE_BLUR_HPP
