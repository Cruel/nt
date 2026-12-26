#pragma once
#ifndef NOVELTEA_ASSETS_REGION_MASK_COVERAGE_HPP
#define NOVELTEA_ASSETS_REGION_MASK_COVERAGE_HPP

#include "noveltea/core/input_region_mask.hpp"
#include "noveltea/assets/raster_coverage_index.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace noveltea::assets {

// A decoded explicit Input Region mask, independent of ordinary Visual alpha
// coverage. Both CPU picking and the eventual highlight upload consume these
// same unfiltered source texels.
struct RegionMaskCoverage {
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    // Use alpha when any source pixel is non-opaque; otherwise use luminance.
    std::vector<std::uint8_t> coverage;
    // The red channel is the discrete index. Transparent pixels are index 0.
    std::vector<std::uint8_t> indices;
    std::array<bool, 256> present_indices{};
    std::shared_ptr<const RasterCoverageIndex> spatial_index = nullptr;
    // Depth maps use authored luminance even if their source has an alpha channel.
    std::vector<std::uint8_t> luminance = {};

    [[nodiscard]] std::size_t retained_bytes() const noexcept
    {
        return coverage.capacity() + indices.capacity() + luminance.capacity() +
               sizeof(present_indices) + (spatial_index ? spatial_index->retained_bytes() : 0);
    }

    [[nodiscard]] bool valid() const noexcept
    {
        const auto pixels = static_cast<std::size_t>(width) * height;
        return pixels != 0 && coverage.size() == pixels && indices.size() == pixels;
    }

    [[nodiscard]] bool has_index(std::uint8_t key) const noexcept
    {
        return key != 0 && valid() && present_indices[key];
    }
};

[[nodiscard]] inline std::optional<RegionMaskCoverage>
decode_region_mask_coverage(std::span<const std::uint8_t> rgba8, std::uint16_t width,
                            std::uint16_t height, bool build_index = true)
{
    const auto count = static_cast<std::size_t>(width) * height;
    if (count == 0 || count > std::numeric_limits<std::size_t>::max() / 4 ||
        rgba8.size() != count * 4)
        return std::nullopt;
    bool opaque = true;
    for (std::size_t i = 0; i < count; ++i)
        if (rgba8[i * 4 + 3] != 255) {
            opaque = false;
            break;
        }
    RegionMaskCoverage result;
    result.width = width;
    result.height = height;
    result.coverage.resize(count);
    result.indices.resize(count);
    result.luminance.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto r = rgba8[i * 4], g = rgba8[i * 4 + 1], b = rgba8[i * 4 + 2],
                   a = rgba8[i * 4 + 3];
        // Integer Rec.709 luma approximation in authored (not linearized)
        // channel space; white maps exactly to 255 and black to zero.
        result.luminance[i] = core::mask_luminance(r, g, b);
        result.coverage[i] = opaque ? result.luminance[i] : a;
        const auto key = a == 0 ? std::uint8_t{0} : r;
        result.indices[i] = key;
        result.present_indices[key] = true;
    }
    if (build_index)
        result.spatial_index = RasterCoverageIndex::build(
            width, height,
            [&](auto x, auto y) { return result.coverage[std::size_t{y} * width + x]; },
            [&](auto x, auto y) { return result.indices[std::size_t{y} * width + x]; }, true);
    return result;
}

[[nodiscard]] inline bool region_mask_texel_covered(const RegionMaskCoverage& mask,
                                                    std::size_t texel, float threshold,
                                                    std::optional<std::uint8_t> key = {})
{
    if (!mask.valid() || texel >= mask.coverage.size() || !(threshold >= 0 && threshold <= 1))
        return false;
    if (key)
        return *key != 0 && mask.indices[texel] == *key;
    return mask.coverage[texel] != 0 && mask.coverage[texel] / 255.f >= threshold;
}

[[nodiscard]] inline bool sample_region_mask_coverage(const RegionMaskCoverage& mask, float u,
                                                      float v, float threshold,
                                                      std::optional<std::uint8_t> key = {})
{
    if (!mask.valid() || !(u >= 0 && u <= 1 && v >= 0 && v <= 1))
        return false;
    const auto x = std::min<std::uint32_t>(mask.width - 1u,
                                           static_cast<std::uint32_t>(std::floor(u * mask.width)));
    const auto y = std::min<std::uint32_t>(mask.height - 1u,
                                           static_cast<std::uint32_t>(std::floor(v * mask.height)));
    return region_mask_texel_covered(mask, static_cast<std::size_t>(y) * mask.width + x, threshold,
                                     key);
}

// Binary, exact coverage for the highlight texture. Never apply hit tolerance
// to this data: dilation belongs exclusively to CPU pointer admission.
[[nodiscard]] inline std::vector<std::uint8_t>
region_mask_highlight_bytes(const RegionMaskCoverage& mask, float threshold,
                            std::optional<std::uint8_t> key = {})
{
    if (!mask.valid() || !(threshold >= 0 && threshold <= 1) || (key && !mask.has_index(*key)))
        return {};
    std::vector<std::uint8_t> result(mask.coverage.size());
    for (std::size_t i = 0; i < result.size(); ++i)
        result[i] = region_mask_texel_covered(mask, i, threshold, key) ? 255 : 0;
    return result;
}

// Decode exactly the same threshold/key predicate used by CPU picking.
// Alpha-only mode preserves the original V1 alpha threshold semantics.
[[nodiscard]] inline std::vector<std::uint8_t>
decode_region_highlight_bytes(std::span<const std::uint8_t> rgba8, std::uint16_t width,
                              std::uint16_t height, const core::InputRegionMaskSelection& selection)
{
    const auto pixels = static_cast<std::size_t>(width) * height;
    if (!pixels || pixels > std::numeric_limits<std::size_t>::max() / 4 ||
        rgba8.size() != pixels * 4 || !(selection.threshold >= 0 && selection.threshold <= 1) ||
        (selection.mode == core::InputMaskMode::Indexed
             ? (!selection.index || *selection.index == 0)
             : selection.index.has_value()))
        return {};
    if (selection.mode == core::InputMaskMode::Alpha) {
        std::vector<std::uint8_t> result(pixels);
        for (std::size_t i = 0; i < pixels; ++i)
            result[i] = rgba8[i * 4 + 3] / 255.f >= selection.threshold ? 255 : 0;
        return result;
    }
    if (selection.mode != core::InputMaskMode::AlphaOrLuminance &&
        selection.mode != core::InputMaskMode::Indexed)
        return {};
    const auto coverage = decode_region_mask_coverage(rgba8, width, height, false);
    return coverage ? region_mask_highlight_bytes(*coverage, selection.threshold, selection.index)
                    : std::vector<std::uint8_t>{};
}

} // namespace noveltea::assets

#endif // NOVELTEA_ASSETS_REGION_MASK_COVERAGE_HPP
