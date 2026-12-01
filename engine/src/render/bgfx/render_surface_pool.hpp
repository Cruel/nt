#pragma once

#include "noveltea/core/result.hpp"
#include "noveltea/render/render_surface.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <vector>

namespace noveltea::bgfx_backend {

struct RenderSurfaceResource {
    std::uint16_t texture = UINT16_MAX;
    std::uint16_t framebuffer = UINT16_MAX;
};

class RenderSurfacePool {
public:
    static constexpr std::size_t capacity = 24;

    // The allocator runs only after reserving a free slot. Failure must not
    // publish a lease. Released slots may be reused with a fresh generation.
    template<class Allocate>
    [[nodiscard]] core::DiagnosticResult<RenderSurface> acquire(RenderSurfaceExtent extent,
                                                                Allocate allocate)
    {
        using Result = core::DiagnosticResult<RenderSurface>;
        if (!extent.width || !extent.height)
            return Result::failure({"render_surface.invalid_extent", "Empty render surface"});
        for (std::size_t index = 0; index < m_slots.size(); ++index) {
            auto& slot = m_slots[index];
            if (slot.resource)
                continue;
            auto resource = allocate(extent);
            if (!resource)
                return Result::failure(
                    {"render_surface.allocation_failed", "Unable to allocate render surface"});
            slot.resource = *resource;
            slot.extent = extent;
            slot.generation = ++m_generation;
            return Result::success({static_cast<std::uint16_t>(index), slot.generation});
        }
        return Result::failure({"render_surface.pool_exhausted", "Render surface pool is full"});
    }

    [[nodiscard]] core::DiagnosticResult<RenderSurfaceResource> resolve(RenderSurface surface) const
    {
        using Result = core::DiagnosticResult<RenderSurfaceResource>;
        if (!live(surface))
            return Result::failure({"render_surface.stale", "Expired or unknown render surface"});
        return Result::success(*m_slots[surface.slot].resource);
    }

    [[nodiscard]] bool live(RenderSurface surface) const noexcept
    {
        return surface.slot < m_slots.size() && m_slots[surface.slot].resource &&
               m_slots[surface.slot].generation == surface.generation;
    }

    [[nodiscard]] core::DiagnosticResult<RenderSurfaceResource> release(RenderSurface surface)
    {
        auto resource = resolve(surface);
        if (resource)
            m_slots[surface.slot].resource.reset();
        return resource;
    }

    template<class Destroy> void invalidate(Destroy destroy)
    {
        for (auto& slot : m_slots) {
            if (slot.resource)
                destroy(*slot.resource);
            slot.resource.reset();
        }
    }

private:
    struct Slot {
        std::optional<RenderSurfaceResource> resource;
        RenderSurfaceExtent extent;
        std::uint64_t generation = 0;
    };
    std::array<Slot, capacity> m_slots{};
    std::uint64_t m_generation = 0;
};

// The fixed bgfx view order is also a valid topological order. Each surface
// has one logical producer, identified by the last view that writes it.
class FrameSurfaceProducers {
public:
    void begin_frame() noexcept { m_producers = {}; }

    [[nodiscard]] core::DiagnosticResult<void>
    declare(const RenderSurfacePool& pool, RenderSurface surface, std::uint16_t final_view)
    {
        using Result = core::DiagnosticResult<void>;
        if (!pool.live(surface))
            return Result::failure({"render_surface.stale", "Expired pass output"});
        auto& producer = m_producers[surface.slot];
        if (producer)
            return Result::failure({"render_pass.multiple_producers", "Surface already produced"});
        producer = Producer{surface, final_view};
        return Result::success();
    }

    [[nodiscard]] core::DiagnosticResult<RenderSurfaceResource>
    sample(const RenderSurfacePool& pool, RenderSurface surface, std::uint16_t consumer_view,
           std::optional<RenderSurface> output = std::nullopt) const
    {
        using Result = core::DiagnosticResult<RenderSurfaceResource>;
        const auto resource = pool.resolve(surface);
        if (!resource)
            return Result::failure(resource.error());
        if (output == surface)
            return Result::failure({"render_pass.feedback", "Pass samples its own output"});
        const auto& producer = m_producers[surface.slot];
        if (!producer || producer->surface != surface)
            return Result::failure({"render_pass.missing_producer", "No surface producer"});
        if (producer->final_view >= consumer_view)
            return Result::failure({"render_pass.order", "Consumer precedes its producer"});
        return resource;
    }

private:
    struct Producer {
        RenderSurface surface;
        std::uint16_t final_view;
    };
    std::array<std::optional<Producer>, RenderSurfacePool::capacity> m_producers{};
};

// A logical pass can comprise several consecutive device views (for example,
// background and content painting into a single world color target).
struct RenderPassDeclaration {
    std::optional<RenderSurface> output;
    std::vector<RenderSurface> inputs;
};

// Stable topological order, preferring declaration order for independent
// passes. Validate the entire frame before any submission or sampler binding.
[[nodiscard]] inline core::DiagnosticResult<std::vector<std::size_t>>
schedule_render_passes(const RenderSurfacePool& pool, std::span<const RenderPassDeclaration> passes)
{
    using Result = core::DiagnosticResult<std::vector<std::size_t>>;
    std::array<std::optional<std::size_t>, RenderSurfacePool::capacity> producers{};
    for (std::size_t index = 0; index < passes.size(); ++index) {
        const auto& pass = passes[index];
        if (!pass.output)
            continue;
        if (!pool.live(*pass.output))
            return Result::failure({"render_surface.stale", "Expired pass output"});
        auto& producer = producers[pass.output->slot];
        if (producer)
            return Result::failure({"render_pass.multiple_producers", "Surface has two producers"});
        producer = index;
    }

    std::vector<std::vector<std::size_t>> dependencies(passes.size());
    for (std::size_t index = 0; index < passes.size(); ++index) {
        for (const auto surface : passes[index].inputs) {
            if (!pool.live(surface))
                return Result::failure({"render_surface.stale", "Expired sampler input"});
            const auto producer = producers[surface.slot];
            if (!producer)
                return Result::failure({"render_pass.missing_producer", "No surface producer"});
            if (*producer == index)
                return Result::failure({"render_pass.feedback", "Pass samples its own output"});
            dependencies[index].push_back(*producer);
        }
    }

    std::vector<std::size_t> order;
    std::vector<bool> complete(passes.size(), false);
    while (order.size() < passes.size()) {
        bool advanced = false;
        for (std::size_t index = 0; index < passes.size(); ++index) {
            if (complete[index] ||
                !std::all_of(dependencies[index].begin(), dependencies[index].end(),
                             [&](std::size_t dependency) { return complete[dependency]; }))
                continue;
            complete[index] = true;
            order.push_back(index);
            advanced = true;
            break;
        }
        if (!advanced)
            return Result::failure({"render_pass.cycle", "Render surface dependency cycle"});
    }
    return Result::success(std::move(order));
}

} // namespace noveltea::bgfx_backend
