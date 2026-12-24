#pragma once

#include "noveltea/core/result.hpp"
#include "noveltea/render/render_surface.hpp"
#include "render/bgfx/bgfx_renderer_internal.hpp"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace noveltea::bgfx_backend {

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
// another shape is a second allocation while both exist.
struct EffectSurfaceAllocation {
    enum class Kind : std::uint8_t {
        Output,
        Scratch,
        Intermediate
    };
    Kind kind;
    RenderSurface surface{}; // Output only
    std::uint16_t scratch_slot = 0;
    std::uint16_t index = 0; // Intermediate only
    RenderSurfaceExtent extent{};
    std::uint16_t samples = 1;
    bool depth = false;
    bool operator==(const EffectSurfaceAllocation&) const = default;

    [[nodiscard]] std::uint64_t bytes() const noexcept
    {
        // RGBA8 color and at most 32-bit depth. Multisampled color also owns a resolve texture.
        const std::uint64_t sampled = std::max<std::uint16_t>(samples, 1);
        const std::uint64_t planes =
            1 + (sampled > 1 ? sampled : 0) + (depth ? sampled : std::uint64_t{0});
        return std::uint64_t{extent.width} * extent.height * 4 * planes;
    }
};

// Peak bytes of opt-in effect and feed surfaces. Asset memory, ordinary Stage surfaces and
// the idle surface cache have their own budgets and never appear here.
class EffectWorkingSet {
public:
    static constexpr std::uint64_t capacity = 256ull * 1024 * 1024;

    // A failure charges nothing.
    [[nodiscard]] core::DiagnosticResult<void> charge(const EffectSurfaceAllocation& allocation)
    {
        using Result = core::DiagnosticResult<void>;
        if (std::ranges::find(m_allocations, allocation) != m_allocations.end())
            return Result::success();
        const auto bytes = allocation.bytes();
        if (bytes > capacity - m_bytes)
            return Result::failure(
                {"stage.effect_memory_capacity", "Stage effect and feed surfaces exceed 256 MiB"});
        m_allocations.push_back(allocation);
        m_bytes += bytes;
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
    [[nodiscard]] const std::vector<EffectSurfaceAllocation>& allocations() const noexcept
    {
        return m_allocations;
    }

private:
    std::vector<EffectSurfaceAllocation> m_allocations;
    std::uint64_t m_bytes = 0;
};

} // namespace noveltea::bgfx_backend
