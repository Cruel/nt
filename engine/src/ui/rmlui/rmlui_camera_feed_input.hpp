#pragma once

#include "noveltea/core/camera_feed_mapping.hpp"

#include <optional>

namespace noveltea::ui::rmlui {

class NtCameraFeedElement;

// One displayed feed as an invertible map between RmlUi context pixels and producer pixels.
struct CameraFeedPixelMap {
    core::CameraFeedMapping mapping;
    Vec2 extent{};
    Vec2 content_origin{};
    // Context point to the element's own untransformed plane.
    Vec2 x_axis{1, 0};
    Vec2 y_axis{0, 1};
    Vec2 origin{};

    // Empty outside the picture, unless `allow_outside` extends the same map past its edges.
    [[nodiscard]] std::optional<Vec2> to_pixel(Vec2 context_point, bool allow_outside) const;
    // Empty when the crop hides the pixel.
    [[nodiscard]] std::optional<Vec2> to_context(Vec2 pixel) const;
};

// Empty when disconnected, or when a transform is singular or has perspective.
[[nodiscard]] std::optional<CameraFeedPixelMap> camera_feed_pixel_map(NtCameraFeedElement& feed);

// RmlUi hit testing ignores these two. Mask coverage is unknown here, so any mask refuses input.
[[nodiscard]] bool camera_feed_is_masked(NtCameraFeedElement& feed);
[[nodiscard]] bool camera_feed_inside_rounded_clips(NtCameraFeedElement& feed, Vec2 context_point);

} // namespace noveltea::ui::rmlui
