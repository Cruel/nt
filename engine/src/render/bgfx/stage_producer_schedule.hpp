#pragma once

#include "noveltea/core/result.hpp"
#include "noveltea/render/render_surface.hpp"
#include "render/bgfx/bgfx_renderer_internal.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace noveltea::bgfx_backend {

[[nodiscard]] constexpr std::optional<std::uint64_t> checked_mul_u64(std::uint64_t a,
                                                                     std::uint64_t b) noexcept
{
    if (a == 0 || b == 0)
        return std::uint64_t{0};
    if (a > std::numeric_limits<std::uint64_t>::max() / b)
        return std::nullopt;
    return a * b;
}

[[nodiscard]] constexpr std::optional<std::uint64_t> checked_add_u64(std::uint64_t a,
                                                                     std::uint64_t b) noexcept
{
    if (a > std::numeric_limits<std::uint64_t>::max() - b)
        return std::nullopt;
    return a + b;
}

// Per-frame native video conversion view ledger, bounded by both the fixed
// video slice and the active device's view limit.
class NativeVideoViewLedger {
public:
    [[nodiscard]] core::DiagnosticResult<std::uint16_t> peek(std::uint32_t device_views) const
    {
        using Result = core::DiagnosticResult<std::uint16_t>;
        if (m_views >= native_video_view_capacity)
            return Result::failure(
                {"upload_capacity", "Per-frame media conversion view resources are exhausted."});
        if (m_views >= device_views)
            return Result::failure(
                {"upload_capacity",
                 "Per-frame media conversion view is not available on this device."});
        return Result::success(m_views);
    }

    [[nodiscard]] core::DiagnosticResult<std::uint16_t> reserve(std::uint32_t device_views)
    {
        auto next = peek(device_views);
        if (next)
            ++m_views;
        return next;
    }

    void reset() noexcept { m_views = 0; }
    [[nodiscard]] std::uint16_t views() const noexcept { return m_views; }

private:
    std::uint16_t m_views = 0;
};

// Views of the pre-Stage Simulation band used in one GPU frame.
class SimulationViewLedger {
public:
    // Reserves a whole step batch and returns its first view. A failure reserves nothing.
    [[nodiscard]] core::DiagnosticResult<std::uint16_t> reserve(std::uint32_t views,
                                                                std::uint32_t device_views)
    {
        using Result = core::DiagnosticResult<std::uint16_t>;
        if (views > static_cast<std::uint32_t>(simulation_view_capacity - m_views))
            return Result::failure(capacity_error(m_views + std::uint64_t{views}));
        const auto first = static_cast<std::uint16_t>(simulation_view_begin + m_views);
        if (first + views > device_views)
            return Result::failure({"stage.simulation_view_unavailable",
                                    "Simulation view is not available on this device"});
        m_views = static_cast<std::uint16_t>(m_views + views);
        return Result::success(first);
    }
    [[nodiscard]] static core::Diagnostic capacity_error(std::uint64_t demand)
    {
        return {.code = "stage.simulation_view_capacity",
                .message = "Simulations demand " + std::to_string(demand) +
                           " substep views in one frame, exceeding limit " +
                           std::to_string(simulation_view_capacity)};
    }
    void reset() noexcept { m_views = 0; }
    [[nodiscard]] std::uint16_t views() const noexcept { return m_views; }

private:
    std::uint16_t m_views = 0;
};

// Final view is inclusive. The scratch slot identifies the producer, not its views.
struct StageProducerInterval {
    std::uint16_t scratch_slot;
    std::uint16_t first_view;
    std::uint16_t final_view;
    bool operator==(const StageProducerInterval&) const = default;
};

// Ordered intervals reserved in one GPU frame. Copy it to plan a graph, then assign the
// copy back once the whole graph is admitted.
class StageProducerLedger {
public:
    // A failure reserves nothing and names the exhausted budget. `device_views` is the
    // number of views the device offers, so every reserved view ID must be below it.
    [[nodiscard]] core::DiagnosticResult<StageProducerInterval> reserve(std::uint32_t views,
                                                                        std::uint32_t device_views)
    {
        using Result = core::DiagnosticResult<StageProducerInterval>;
        if (views == 0)
            return Result::failure(
                {"stage.surface_interval_invalid", "Stage producer reserves no views"});
        if (m_producers >= stage_producer_capacity)
            return Result::failure(
                {"stage.surface_pass_capacity", "Stage geometry producer budget exhausted"});
        if (views > static_cast<std::uint32_t>(stage_view_capacity - m_views))
            return Result::failure(
                {"stage.surface_view_capacity", "Stage producer view budget exhausted"});
        const auto first = static_cast<std::uint16_t>(stage_producer_begin + m_views);
        const auto final = static_cast<std::uint16_t>(first + views - 1);
        if (final >= device_views)
            return Result::failure({"stage.surface_view_unavailable",
                                    "Stage producer view is not available on this device"});
        m_views = static_cast<std::uint16_t>(m_views + views);
        return Result::success({m_producers++, first, final});
    }

    [[nodiscard]] std::uint16_t producers() const noexcept { return m_producers; }
    [[nodiscard]] std::uint16_t views() const noexcept { return m_views; }

private:
    std::uint16_t m_producers = 0;
    std::uint16_t m_views = 0;
};

// One physical render target. Equal values are the same allocation, so a replacement with
// another shape or format is a second allocation while both exist.
struct EffectSurfaceAllocation {
    enum class Kind : std::uint8_t {
        Output,
        Scratch,
        LayoutScratch,
        Intermediate,
        // Published and unpublished buffers of one persistent simulation slot.
        Simulation,
        SimulationScratch
    };
    Kind kind;
    RenderSurface surface{}; // Output, or the slot and generation of a Simulation
    std::uint16_t scratch_slot = 0;
    std::uint16_t index = 0; // Intermediate and SimulationScratch only
    RenderSurfaceExtent extent{};
    RenderSurfaceFormat format = RenderSurfaceFormat::Rgba8;
    std::uint16_t samples = 1;
    bool depth = false;
    std::uint16_t color_targets = 1;
    bool operator==(const EffectSurfaceAllocation&) const = default;

    [[nodiscard]] bool is_simulation() const noexcept
    {
        return kind == Kind::Simulation || kind == Kind::SimulationScratch;
    }

    [[nodiscard]] std::optional<std::uint64_t> checked_bytes() const noexcept
    {
        const auto pixels = checked_mul_u64(extent.width, extent.height);
        if (!pixels)
            return std::nullopt;
        const std::uint64_t sampled = std::max<std::uint16_t>(samples, 1);
        // Multisampled color owns both the sample buffer and its single-sample resolve target.
        const std::uint64_t color_planes = (sampled > 1 ? sampled + 1 : 1) * color_targets;
        const auto color_stride =
            checked_mul_u64(color_planes, render_surface_bytes_per_pixel(format));
        if (!color_stride)
            return std::nullopt;
        const auto color_bytes = checked_mul_u64(*pixels, *color_stride);
        if (!color_bytes)
            return std::nullopt;
        std::uint64_t depth_bytes = 0;
        if (depth) {
            // Depth is counted separately at up to 32 bits per sample.
            const auto depth_stride = checked_mul_u64(sampled, 4);
            if (!depth_stride)
                return std::nullopt;
            const auto total_depth = checked_mul_u64(*pixels, *depth_stride);
            if (!total_depth)
                return std::nullopt;
            depth_bytes = *total_depth;
        }
        return checked_add_u64(*color_bytes, depth_bytes);
    }

    [[nodiscard]] std::uint64_t bytes() const noexcept
    {
        return checked_bytes().value_or(std::numeric_limits<std::uint64_t>::max());
    }
};

// Peak bytes of opt-in effect and feed surfaces. Asset memory, ordinary Stage surfaces and
// the idle surface cache have their own budgets and never appear here.
class EffectWorkingSet {
public:
    static constexpr std::uint64_t capacity = 768ull * 1024 * 1024;

    EffectWorkingSet() = default;
    explicit EffectWorkingSet(std::uint64_t device_limit) noexcept
        : m_limit(std::min(device_limit, capacity))
    {
    }

    // Existing allocations stay charged when a lower limit arrives.
    void set_device_limit(std::uint64_t device_limit) noexcept
    {
        m_limit = std::min(device_limit, capacity);
    }

    // A failure charges nothing and reports demand, limit and contributors.
    [[nodiscard]] core::DiagnosticResult<void> charge(const EffectSurfaceAllocation& allocation)
    {
        using Result = core::DiagnosticResult<void>;
        if (std::ranges::find(m_allocations, allocation) != m_allocations.end())
            return Result::success();
        const auto bytes = allocation.checked_bytes();
        const auto demand = bytes ? checked_add_u64(m_bytes, *bytes) : std::nullopt;
        if (!demand || *demand > m_limit)
            return Result::failure(
                {"stage.effect_memory_capacity",
                 format_capacity_error(demand, m_limit, m_allocations, allocation, bytes)});
        m_allocations.push_back(allocation);
        m_bytes = *demand;
        return Result::success();
    }

    template<class Predicate> void release_if(Predicate predicate)
    {
        std::erase_if(m_allocations, [&](const auto& allocation) {
            if (!predicate(allocation))
                return false;
            m_bytes -= allocation.bytes();
            return true;
        });
    }

    [[nodiscard]] std::uint64_t bytes() const noexcept { return m_bytes; }
    [[nodiscard]] std::uint64_t limit() const noexcept { return m_limit; }
    [[nodiscard]] const std::vector<EffectSurfaceAllocation>& allocations() const noexcept
    {
        return m_allocations;
    }

    [[nodiscard]] static std::string
    format_capacity_error(std::optional<std::uint64_t> demand, std::uint64_t limit,
                          const std::vector<EffectSurfaceAllocation>& existing,
                          const EffectSurfaceAllocation& requested,
                          std::optional<std::uint64_t> requested_bytes,
                          std::uint64_t extra_output_bytes = 0)
    {
        std::size_t output_count = 0, scratch_count = 0, intermediate_count = 0,
                    simulation_count = 0;
        std::uint64_t output_bytes = extra_output_bytes, scratch_bytes = 0, intermediate_bytes = 0;
        std::uint64_t simulation_bytes = 0;
        for (const auto& item : existing) {
            const auto item_bytes = item.bytes();
            if (item.kind == EffectSurfaceAllocation::Kind::Output) {
                ++output_count;
                output_bytes += item_bytes;
            } else if (item.kind == EffectSurfaceAllocation::Kind::Scratch ||
                       item.kind == EffectSurfaceAllocation::Kind::LayoutScratch) {
                ++scratch_count;
                scratch_bytes += item_bytes;
            } else if (item.kind == EffectSurfaceAllocation::Kind::Intermediate) {
                ++intermediate_count;
                intermediate_bytes += item_bytes;
            } else {
                ++simulation_count;
                simulation_bytes += item_bytes;
            }
        }
        const auto format_mib = [](std::uint64_t value) {
            char buffer[48];
            std::snprintf(buffer, sizeof(buffer), "%.2f",
                          static_cast<double>(value) / (1024.0 * 1024.0));
            return std::string(buffer);
        };
        static constexpr const char* kind_names[]{"output",         "scratch",
                                                  "layout scratch", "intermediate",
                                                  "simulation",     "simulation scratch"};
        const char* kind_name = kind_names[static_cast<std::size_t>(requested.kind)];
        static constexpr const char* format_names[]{"RGBA8", "RGBA16F", "RGBA32F"};
        const char* fmt_name = format_names[static_cast<std::size_t>(requested.format)];
        std::string message;
        message.reserve(256);
        message += "Stage effect and feed surfaces demand ";
        if (demand) {
            message += std::to_string(*demand);
            message += " B (";
            message += format_mib(*demand);
            message += " MiB)";
        } else {
            message += "overflow";
        }
        message += ", exceeding limit ";
        message += std::to_string(limit);
        message += " B (";
        message += format_mib(limit);
        message += " MiB); contributors: outputs=";
        message += std::to_string(output_count);
        message += " (";
        message += std::to_string(output_bytes);
        message += " B), scratch=";
        message += std::to_string(scratch_count);
        message += " (";
        message += std::to_string(scratch_bytes);
        message += " B), intermediates=";
        message += std::to_string(intermediate_count);
        message += " (";
        message += std::to_string(intermediate_bytes);
        message += " B), simulations=";
        message += std::to_string(simulation_count);
        message += " (";
        message += std::to_string(simulation_bytes);
        message += " B), requested=";
        message += kind_name;
        message += ' ';
        message += std::to_string(requested.extent.width);
        message += 'x';
        message += std::to_string(requested.extent.height);
        message += ' ';
        message += fmt_name;
        if (requested.color_targets > 1) {
            message += " x";
            message += std::to_string(requested.color_targets);
        }
        if (requested.depth)
            message += " depth";
        if (requested.samples > 1) {
            message += ' ';
            message += std::to_string(requested.samples);
            message += 'x';
        }
        message += " (";
        if (requested_bytes) {
            message += std::to_string(*requested_bytes);
            message += " B)";
        } else {
            message += "overflow)";
        }
        return message;
    }

private:
    std::vector<EffectSurfaceAllocation> m_allocations;
    std::uint64_t m_bytes = 0;
    std::uint64_t m_limit = capacity;
};

} // namespace noveltea::bgfx_backend
