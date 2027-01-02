#include "ui/rmlui/rmlui_camera_feed_input.hpp"

#include "ui/rmlui/rmlui_custom_components.hpp"

#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/Element.h>

#include <algorithm>
#include <cmath>

namespace noveltea::ui::rmlui {

std::optional<Vec2> CameraFeedPixelMap::to_pixel(Vec2 point, bool allow_outside) const
{
    const Vec2 plane{x_axis.x * point.x + y_axis.x * point.y + origin.x,
                     x_axis.y * point.x + y_axis.y * point.y + origin.y};
    const auto uv = mapping.element_to_source_uv(
        {plane.x - content_origin.x, plane.y - content_origin.y}, allow_outside);
    if (!uv)
        return std::nullopt;
    const Vec2 pixel{uv->x * extent.x, uv->y * extent.y};
    if (!std::isfinite(pixel.x) || !std::isfinite(pixel.y))
        return std::nullopt;
    // The far edges map to the first pixel past the image.
    if (!allow_outside &&
        (pixel.x < 0 || pixel.y < 0 || pixel.x >= extent.x || pixel.y >= extent.y))
        return std::nullopt;
    return pixel;
}

std::optional<Vec2> CameraFeedPixelMap::to_context(Vec2 pixel) const
{
    const auto local = mapping.source_uv_to_element({pixel.x / extent.x, pixel.y / extent.y});
    if (!local)
        return std::nullopt;
    const float determinant = x_axis.x * y_axis.y - y_axis.x * x_axis.y;
    const float x = local->x + content_origin.x - origin.x;
    const float y = local->y + content_origin.y - origin.y;
    const Vec2 point{(y_axis.y * x - y_axis.x * y) / determinant,
                     (x_axis.x * y - x_axis.y * x) / determinant};
    return std::isfinite(point.x) && std::isfinite(point.y) ? std::optional{point} : std::nullopt;
}

std::optional<CameraFeedPixelMap> camera_feed_pixel_map(NtCameraFeedElement& feed)
{
    const auto extent = feed.active_extent();
    if (!extent)
        return std::nullopt;
    CameraFeedPixelMap map;
    map.mapping = feed.current_mapping();
    map.extent = {static_cast<float>(extent->width), static_cast<float>(extent->height)};
    if (!map.mapping.valid)
        return std::nullopt;
    const auto offset = feed.GetAbsoluteOffset(Rml::BoxArea::Content);
    map.content_origin = {offset.x, offset.y};

    // RmlUi only exposes the projection, so sample it. A fourth corner that is not the sum of the
    // others means perspective.
    constexpr float step = 512;
    Rml::Vector2f origin{0, 0}, right{step, 0}, down{0, step}, corner{step, step};
    if (!feed.Project(origin) || !feed.Project(right) || !feed.Project(down) ||
        !feed.Project(corner))
        return std::nullopt;
    const auto expected = right + down - origin;
    const float tolerance = 0.01f * std::max({1.0f, std::abs(expected.x), std::abs(expected.y)});
    map.x_axis = {(right.x - origin.x) / step, (right.y - origin.y) / step};
    map.y_axis = {(down.x - origin.x) / step, (down.y - origin.y) / step};
    map.origin = {origin.x, origin.y};
    const float determinant = map.x_axis.x * map.y_axis.y - map.y_axis.x * map.x_axis.y;
    if (!(std::abs(corner.x - expected.x) <= tolerance) ||
        !(std::abs(corner.y - expected.y) <= tolerance) || !std::isfinite(determinant) ||
        std::abs(determinant) < 1e-8f)
        return std::nullopt;
    return map;
}

bool camera_feed_is_masked(NtCameraFeedElement& feed)
{
    for (const Rml::Element* element = &feed; element; element = element->GetParentNode())
        if (element->GetComputedValues().has_mask_image())
            return true;
    return false;
}

bool camera_feed_inside_rounded_clips(NtCameraFeedElement& feed, Vec2 point)
{
    for (auto* element = feed.GetParentNode(); element; element = element->GetParentNode()) {
        const auto& computed = element->GetComputedValues();
        if (computed.overflow_x() == Rml::Style::Overflow::Visible &&
            computed.overflow_y() == Rml::Style::Overflow::Visible)
            continue;
        const auto radii = computed.border_radius();
        if (std::ranges::all_of(radii, [](float radius) { return radius <= 0; }))
            continue;
        Rml::Vector2f local{point.x, point.y};
        if (!element->Project(local))
            return false;
        local -= element->GetAbsoluteOffset(Rml::BoxArea::Border);
        const auto size = element->GetBox().GetSize(Rml::BoxArea::Border);
        // Top-left, top-right, bottom-right, bottom-left. The outer edge shares its arc centers
        // with the padding edge that RmlUi clips to; GetClippingRegion covers the straight sides.
        for (std::size_t i = 0; i < radii.size(); ++i) {
            const float radius = std::min({radii[i], size.x * 0.5f, size.y * 0.5f});
            const bool on_right = i == 1 || i == 2;
            const bool on_bottom = i >= 2;
            const float dx = on_right ? local.x - (size.x - radius) : radius - local.x;
            const float dy = on_bottom ? local.y - (size.y - radius) : radius - local.y;
            const auto& box = element->GetBox();
            const float inner_x =
                radius - box.GetEdge(Rml::BoxArea::Border,
                                     on_right ? Rml::BoxEdge::Right : Rml::BoxEdge::Left);
            const float inner_y =
                radius - box.GetEdge(Rml::BoxArea::Border,
                                     on_bottom ? Rml::BoxEdge::Bottom : Rml::BoxEdge::Top);
            if (dx <= 0 || dy <= 0 || inner_x <= 0 || inner_y <= 0)
                continue;
            const float x = dx / inner_x, y = dy / inner_y;
            if (x * x + y * y > 1)
                return false;
        }
    }
    return true;
}

} // namespace noveltea::ui::rmlui
