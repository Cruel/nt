#pragma once
#ifndef NOVELTEA_RENDER_RENDER_HOST_TYPES_HPP
#define NOVELTEA_RENDER_RENDER_HOST_TYPES_HPP

#include "noveltea/platform.hpp"
#include "noveltea/surface.hpp"
#include "noveltea/math/geometry.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace noveltea {
namespace assets {
class AssetManager;
}

// Counts only the spatial renderer's submitted/touched views, not RmlUi, text, or media views.
struct SpatialRenderCounters {
    std::uint32_t passes = 0;
    std::uint32_t color_target_allocations = 0;
    std::uint32_t depth_target_allocations = 0;
    std::uint32_t merged_quads = 0;
    std::uint32_t dynamic_morph_vertex_buffer_allocations = 0;
    std::uint32_t mtoon_outline_submissions = 0;
};

struct RendererConfig {
    void* native_display = nullptr;
    void* native_window = nullptr;
    NativeWindowHandleType native_window_type = NativeWindowHandleType::Default;
    PresentationMetrics presentation{};
    std::uint32_t bar_color_rgba = 0x000000ff;
    bool vsync = true;
    const char* title = "NovelTea";
    const assets::AssetManager* assets = nullptr;
    bool windowless = false;
};

enum class RendererScreenshotPixelFormat : std::uint8_t {
    Rgba8,
    Bgra8,
};

inline constexpr std::uint32_t kScreenshotCaptureMaxDimension = 8192;
inline constexpr std::uint64_t kScreenshotCaptureMaxPixels = 16u * 1024u * 1024u;

[[nodiscard]] inline std::optional<std::size_t>
screenshot_rgba8_byte_size(std::uint32_t width, std::uint32_t height) noexcept
{
    if (width == 0 || height == 0 || width > kScreenshotCaptureMaxDimension ||
        height > kScreenshotCaptureMaxDimension)
        return std::nullopt;
    const auto pixels = static_cast<std::uint64_t>(width) * height;
    if (pixels > kScreenshotCaptureMaxPixels ||
        pixels > std::numeric_limits<std::size_t>::max() / 4u)
        return std::nullopt;
    return static_cast<std::size_t>(pixels * 4u);
}

struct RendererScreenshotRequest {
    std::uint64_t request_id = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    Rect source_uv{0.0f, 0.0f, 1.0f, 1.0f};
};

struct RendererScreenshotCapture {
    std::uint64_t request_id = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t pitch = 0;
    RendererScreenshotPixelFormat format = RendererScreenshotPixelFormat::Bgra8;
    bool yflip = false;
    std::vector<std::uint8_t> pixels;
};

} // namespace noveltea

#endif // NOVELTEA_RENDER_RENDER_HOST_TYPES_HPP
