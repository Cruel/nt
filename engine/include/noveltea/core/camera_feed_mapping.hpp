#pragma once
#ifndef NOVELTEA_CORE_CAMERA_FEED_MAPPING_HPP
#define NOVELTEA_CORE_CAMERA_FEED_MAPPING_HPP

#include "noveltea/math/geometry.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>

namespace noveltea::core {

enum class CameraFeedFit : std::uint8_t {
    Contain,
    Cover,
    Stretch,
};

struct CameraFeedView {
    // Logical top-left normalized crop rectangle within [0, 1]^2.
    Rect crop{0.0f, 0.0f, 1.0f, 1.0f};
    CameraFeedFit fit = CameraFeedFit::Contain;
    bool flip_x = false;
    bool flip_y = false;
    bool operator==(const CameraFeedView&) const = default;
};

[[nodiscard]] inline bool is_valid_camera_feed_crop(const Rect& crop) noexcept
{
    constexpr float kEpsilon = 1e-6f;
    return std::isfinite(crop.x) && std::isfinite(crop.y) && std::isfinite(crop.width) &&
           std::isfinite(crop.height) && crop.x >= 0.0f && crop.y >= 0.0f && crop.width > 0.0f &&
           crop.height > 0.0f && crop.x + crop.width <= 1.0f + kEpsilon &&
           crop.y + crop.height <= 1.0f + kEpsilon;
}

[[nodiscard]] inline std::optional<CameraFeedFit>
parse_camera_feed_fit(std::string_view text) noexcept
{
    if (text == "contain")
        return CameraFeedFit::Contain;
    if (text == "cover")
        return CameraFeedFit::Cover;
    if (text == "stretch")
        return CameraFeedFit::Stretch;
    return std::nullopt;
}

[[nodiscard]] inline std::optional<bool>
parse_camera_feed_bool(std::string_view text, std::string_view attr_name = {}) noexcept
{
    const auto iequals = [](std::string_view a, std::string_view b) noexcept {
        if (a.size() != b.size())
            return false;
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(a[i])) !=
                std::tolower(static_cast<unsigned char>(b[i])))
                return false;
        }
        return true;
    };
    if (text.empty() || iequals(text, "true") || text == "1" ||
        (!attr_name.empty() && iequals(text, attr_name)))
        return true;
    if (iequals(text, "false") || text == "0")
        return false;
    return std::nullopt;
}

// Single invertible affine mapping between element-local pixels and normalized top-left source UVs.
struct CameraFeedMapping {
    // Visible draw rectangle inside the element box [0, box_w] x [0, box_h].
    Rect content_rect{};
    // Positive unflipped source UV rectangle (top-left origin) shown across content_rect.
    Rect visible_uv{};
    bool flip_x = false;
    bool flip_y = false;
    bool valid = false;

    [[nodiscard]] std::optional<Vec2>
    element_to_source_uv(Vec2 point, bool allow_outside = false) const noexcept
    {
        if (!valid || !std::isfinite(point.x) || !std::isfinite(point.y))
            return std::nullopt;
        if (!allow_outside) {
            if (point.x < content_rect.x || point.x > content_rect.x + content_rect.width ||
                point.y < content_rect.y || point.y > content_rect.y + content_rect.height)
                return std::nullopt;
        }
        float tx = (point.x - content_rect.x) / content_rect.width;
        float ty = (point.y - content_rect.y) / content_rect.height;
        if (flip_x)
            tx = 1.0f - tx;
        if (flip_y)
            ty = 1.0f - ty;
        return Vec2{visible_uv.x + tx * visible_uv.width, visible_uv.y + ty * visible_uv.height};
    }

    [[nodiscard]] std::optional<Vec2>
    source_uv_to_element(Vec2 uv, bool allow_outside = false) const noexcept
    {
        if (!valid || !std::isfinite(uv.x) || !std::isfinite(uv.y))
            return std::nullopt;
        if (!allow_outside) {
            if (uv.x < visible_uv.x || uv.x > visible_uv.x + visible_uv.width ||
                uv.y < visible_uv.y || uv.y > visible_uv.y + visible_uv.height)
                return std::nullopt;
        }
        float tx = (uv.x - visible_uv.x) / visible_uv.width;
        float ty = (uv.y - visible_uv.y) / visible_uv.height;
        if (flip_x)
            tx = 1.0f - tx;
        if (flip_y)
            ty = 1.0f - ty;
        return Vec2{content_rect.x + tx * content_rect.width,
                    content_rect.y + ty * content_rect.height};
    }

    // Signed UV rectangle matching quad traversal (0,0)->(1,0)->(1,1)->(0,1).
    [[nodiscard]] Rect signed_uv_rect() const noexcept
    {
        Rect uv = visible_uv;
        if (flip_x) {
            uv.x += uv.width;
            uv.width = -uv.width;
        }
        if (flip_y) {
            uv.y += uv.height;
            uv.height = -uv.height;
        }
        return uv;
    }
};

[[nodiscard]] inline CameraFeedMapping
compute_camera_feed_mapping(Vec2 box_size, Vec2 image_size, const CameraFeedView& view) noexcept
{
    CameraFeedMapping mapping{};
    if (!is_valid_camera_feed_crop(view.crop))
        return mapping;
    if (!std::isfinite(box_size.x) || !std::isfinite(box_size.y) || !std::isfinite(image_size.x) ||
        !std::isfinite(image_size.y))
        return mapping;
    const float source_width = image_size.x * view.crop.width;
    const float source_height = image_size.y * view.crop.height;
    if (!(box_size.x > 0.0f && box_size.y > 0.0f && source_width > 0.0f && source_height > 0.0f))
        return mapping;

    Rect quad{0.0f, 0.0f, box_size.x, box_size.y};
    Rect uv = view.crop;
    const float scale_x = box_size.x / source_width;
    const float scale_y = box_size.y / source_height;
    if (view.fit == CameraFeedFit::Contain) {
        const float scale = std::min(scale_x, scale_y);
        quad.width = source_width * scale;
        quad.height = source_height * scale;
        quad.x = (box_size.x - quad.width) * 0.5f;
        quad.y = (box_size.y - quad.height) * 0.5f;
    } else if (view.fit == CameraFeedFit::Cover) {
        const float scale = std::max(scale_x, scale_y);
        const float width = uv.width * scale_x / scale;
        const float height = uv.height * scale_y / scale;
        uv = {uv.x + (uv.width - width) * 0.5f, uv.y + (uv.height - height) * 0.5f, width, height};
    }

    if (!(quad.width > 0.0f && quad.height > 0.0f && uv.width > 0.0f && uv.height > 0.0f))
        return mapping;

    mapping.content_rect = quad;
    mapping.visible_uv = uv;
    mapping.flip_x = view.flip_x;
    mapping.flip_y = view.flip_y;
    mapping.valid = true;
    return mapping;
}

} // namespace noveltea::core

#endif // NOVELTEA_CORE_CAMERA_FEED_MAPPING_HPP
