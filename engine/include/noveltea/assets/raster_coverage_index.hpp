#pragma once
#ifndef NOVELTEA_ASSETS_RASTER_COVERAGE_INDEX_HPP
#define NOVELTEA_ASSETS_RASTER_COVERAGE_INDEX_HPP

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace noveltea::assets {

// Immutable conservative summaries of aligned square source-texel blocks.
// The lowest level contains 16x16 blocks, not individual texels. Mixed blocks
// still require the original exact samples; this is not a resampled mask.
class RasterCoverageIndex {
public:
    static constexpr std::uint32_t leaf_side = 16;

    template<class Sample, class Key>
    [[nodiscard]] static std::shared_ptr<const RasterCoverageIndex>
    build(std::uint16_t width, std::uint16_t height, const Sample& sample, const Key& key,
          bool indexed)
    {
        if (!width || !height || (width <= leaf_side && height <= leaf_side))
            return {};
        auto result = std::make_shared<RasterCoverageIndex>();
        result->m_indexed = indexed;
        for (std::uint32_t side = leaf_side;; side *= 2) {
            const auto columns = (std::uint32_t{width} + side - 1) / side;
            const auto rows = (std::uint32_t{height} + side - 1) / side;
            Level level{columns, rows, std::vector<Range>(std::size_t{columns} * rows), {}};
            if (indexed)
                level.keys.resize(level.ranges.size());
            for (std::uint32_t y = 0; y < rows; ++y)
                for (std::uint32_t x = 0; x < columns; ++x) {
                    const auto i = std::size_t{y} * columns + x;
                    auto& range = level.ranges[i];
                    if (result->m_levels.empty()) {
                        for (auto sy = y * side;
                             sy < std::min(std::uint32_t{height}, (y + 1) * side); ++sy)
                            for (auto sx = x * side;
                                 sx < std::min(std::uint32_t{width}, (x + 1) * side); ++sx) {
                                const auto value = sample(sx, sy);
                                range.minimum = std::min(range.minimum, value);
                                range.maximum = std::max(range.maximum, value);
                                if (indexed) {
                                    const auto k = key(sx, sy);
                                    level.keys[i][k / 64] |= std::uint64_t{1} << (k % 64);
                                }
                            }
                    } else {
                        const auto& child = result->m_levels.back();
                        for (auto cy = y * 2; cy < std::min(child.rows, y * 2 + 2); ++cy)
                            for (auto cx = x * 2; cx < std::min(child.columns, x * 2 + 2); ++cx) {
                                const auto j = std::size_t{cy} * child.columns + cx;
                                range.minimum = std::min(range.minimum, child.ranges[j].minimum);
                                range.maximum = std::max(range.maximum, child.ranges[j].maximum);
                                if (indexed)
                                    for (std::size_t k = 0; k < 4; ++k)
                                        level.keys[i][k] |= child.keys[j][k];
                            }
                    }
                }
            result->m_levels.push_back(std::move(level));
            if (columns == 1 && rows == 1)
                return result;
        }
    }

    // false = no covered texels; true = all covered; nullopt = mixed or
    // unavailable. Threshold comparisons deliberately match the exact
    // sampler, including legacy alpha threshold zero and explicit zero exclusion.
    [[nodiscard]] std::optional<bool> classify(std::uint32_t x, std::uint32_t y, std::uint32_t side,
                                               float threshold,
                                               std::optional<std::uint8_t> key = {},
                                               bool exclude_zero = false) const noexcept
    {
        if (side < leaf_side || !std::has_single_bit(side) || x % side || y % side)
            return std::nullopt;
        const auto level_index = std::countr_zero(side / leaf_side);
        if (static_cast<std::size_t>(level_index) >= m_levels.size())
            return std::nullopt;
        const auto& level = m_levels[level_index];
        if (x / side >= level.columns || y / side >= level.rows)
            return std::nullopt;
        const auto i = std::size_t{y / side} * level.columns + x / side;
        if (key) {
            if (!m_indexed)
                return std::nullopt;
            if (!*key)
                return false;
            const auto& keys = level.keys[i];
            const auto bit = std::uint64_t{1} << (*key % 64);
            if (!(keys[*key / 64] & bit))
                return false;
            for (std::size_t k = 0; k < keys.size(); ++k)
                if (keys[k] != (k == static_cast<std::size_t>(*key / 64) ? bit : 0))
                    return std::nullopt;
            return true;
        }
        const auto covered = [&](std::uint8_t value) {
            return (!exclude_zero || value != 0) && value / 255.f >= threshold;
        };
        const auto range = level.ranges[i];
        if (!covered(range.maximum))
            return false;
        if (covered(range.minimum))
            return true;
        return std::nullopt;
    }

    [[nodiscard]] std::size_t retained_bytes() const noexcept
    {
        auto bytes = sizeof(*this) + m_levels.capacity() * sizeof(Level);
        for (const auto& level : m_levels)
            bytes += level.ranges.capacity() * sizeof(Range) + level.keys.capacity() * sizeof(Keys);
        return bytes;
    }

    // Conservative allocation estimate (including vector growth and metadata).
    [[nodiscard]] static std::uint64_t estimate_bytes(std::uint32_t width, std::uint32_t height,
                                                      bool indexed) noexcept
    {
        if (!width || !height || (width <= leaf_side && height <= leaf_side))
            return 0;
        std::uint64_t bytes = sizeof(RasterCoverageIndex);
        for (std::uint64_t side = leaf_side;; side *= 2) {
            const auto columns = (width + side - 1) / side;
            const auto rows = (height + side - 1) / side;
            bytes +=
                2 * sizeof(Level) + columns * rows * (sizeof(Range) + (indexed ? sizeof(Keys) : 0));
            if (columns == 1 && rows == 1)
                return bytes;
        }
    }

private:
    struct Range {
        std::uint8_t minimum = 255;
        std::uint8_t maximum = 0;
    };
    using Keys = std::array<std::uint64_t, 4>;
    struct Level {
        std::uint32_t columns, rows;
        std::vector<Range> ranges;
        std::vector<Keys> keys;
    };
    bool m_indexed = false;
    std::vector<Level> m_levels;
};
} // namespace noveltea::assets

#endif // NOVELTEA_ASSETS_RASTER_COVERAGE_INDEX_HPP
