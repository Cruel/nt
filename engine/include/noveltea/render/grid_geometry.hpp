#pragma once
#ifndef NOVELTEA_RENDER_GRID_GEOMETRY_HPP
#define NOVELTEA_RENDER_GRID_GEOMETRY_HPP

#include "noveltea/core/stage_node_attachment_registry.generated.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace noveltea {

using GridSize = std::array<std::uint16_t, 2>; // columns, rows

struct GeometryDemand {
    std::uint32_t vertices = 0;
    std::uint32_t indices = 0;
};

// Every grid uses 16-bit indices. Invalid subdivisions have no demand.
[[nodiscard]] constexpr std::optional<GeometryDemand> grid_demand(GridSize grid) noexcept
{
    const std::uint32_t columns = grid[0], rows = grid[1];
    if (!stage_node_registry::valid_grid_mesh(columns, rows))
        return std::nullopt;
    return GeometryDemand{(columns + 1) * (rows + 1), columns * rows * 6};
}

// Calls vertex(index, u, v) from the artwork's top left, row by row. The
// coordinates address the whole drawable, never its source crop or atlas cell.
template<class Vertex> void write_grid_vertices(GridSize grid, Vertex&& vertex)
{
    std::size_t index = 0;
    for (std::uint32_t y = 0; y <= grid[1]; ++y)
        for (std::uint32_t x = 0; x <= grid[0]; ++x)
            vertex(index++, static_cast<float>(x) / grid[0], static_cast<float>(y) / grid[1]);
}

// `order` triangulates one cell's top-left, top-right, bottom-right and
// bottom-left corners. It must match the drawable's ordinary quad.
inline void write_grid_indices(GridSize grid, const std::array<std::uint8_t, 6>& order,
                               std::uint16_t* indices)
{
    const std::uint32_t stride = grid[0] + 1u;
    for (std::uint32_t y = 0; y < grid[1]; ++y)
        for (std::uint32_t x = 0; x < grid[0]; ++x) {
            const auto first = y * stride + x;
            const std::array<std::uint32_t, 4> corners{first, first + 1, first + stride + 1,
                                                       first + stride};
            for (const auto corner : order)
                *indices++ = static_cast<std::uint16_t>(corners[corner]);
        }
}

#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
[[nodiscard]] constexpr std::uint32_t grid_line_index_count(GridSize grid) noexcept
{
    const std::uint32_t columns = grid[0], rows = grid[1];
    return 2 * (columns * (rows + 1) + rows * (columns + 1));
}

inline void write_grid_lines(GridSize grid, std::uint16_t* indices)
{
    const std::uint32_t stride = grid[0] + 1u;
    for (std::uint32_t y = 0; y <= grid[1]; ++y)
        for (std::uint32_t x = 0; x <= grid[0]; ++x) {
            const auto i = y * stride + x;
            if (x < grid[0]) {
                *indices++ = static_cast<std::uint16_t>(i);
                *indices++ = static_cast<std::uint16_t>(i + 1);
            }
            if (y < grid[1]) {
                *indices++ = static_cast<std::uint16_t>(i);
                *indices++ = static_cast<std::uint16_t>(i + stride);
            }
        }
}
#endif

// Raises a reservation to cover another multiset of grids drawn instead of it.
inline void cover_grids(std::vector<GridSize>& budget, std::span<const GridSize> demand)
{
    std::vector<GridSize> available(budget.begin(), budget.end());
    for (const auto& grid : demand)
        if (const auto found = std::ranges::find(available, grid); found != available.end())
            available.erase(found);
        else
            budget.push_back(grid);
}

} // namespace noveltea

#endif // NOVELTEA_RENDER_GRID_GEOMETRY_HPP
