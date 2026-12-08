#pragma once

#include "noveltea/core/spatial_stage.hpp"

namespace noveltea::core::region_coverage_detail {

// Shared by Stage validation and the region coverage implementation.
[[nodiscard]] bool valid_rectangle(Rect rect);
[[nodiscard]] bool valid_source_uv(Rect uv);
[[nodiscard]] bool valid_region(const InputRegion& region);
[[nodiscard]] bool aligned_region_bounds(const InputRegion& region, Rect owner, Rect uv,
                                         bool world_plane);

} // namespace noveltea::core::region_coverage_detail
