#pragma once
#ifndef NOVELTEA_CORE_SPATIAL_REGION_COVERAGE_HPP
#define NOVELTEA_CORE_SPATIAL_REGION_COVERAGE_HPP

#include "noveltea/core/spatial_stage.hpp"

namespace noveltea::core {

// The exact realized source raster, sampled in its original UV space.
// A zero extent permits exact sampling but cannot admit tolerance-only hits.
struct InputRegionRasterCoverage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::function<std::optional<float>(Vec2)> sample;
    // Optional immutable exact block summary. Coordinates are source texels
    // aligned to a power-of-two side. true = full, false = empty, nullopt = mixed.
    std::function<std::optional<bool>(std::uint32_t, std::uint32_t, std::uint32_t)> classify = {};
};
using InputRegionRasterSampler =
    std::function<std::optional<InputRegionRasterCoverage>(StageOccurrenceId, const InputRegion&)>;

[[nodiscard]] std::optional<SpatialHitResult>
pick_canvas_output(const CanvasStageOutputFrame& output, Vec2 pointer,
                   const InputRegionRasterSampler& raster);

[[nodiscard]] std::optional<SpatialHitResult>
pick_world_output(const WorldStageOutputFrame& output, Vec2 pointer,
                  const InputRegionRasterSampler& raster);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_SPATIAL_REGION_COVERAGE_HPP
