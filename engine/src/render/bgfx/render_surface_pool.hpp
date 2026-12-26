#pragma once

#include "noveltea/core/result.hpp"
#include "noveltea/render/render_surface.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <optional>
#include <span>
#include <vector>

namespace noveltea::bgfx_backend {

struct RenderSurfaceResource {
    std::uint16_t texture = UINT16_MAX;
    std::uint16_t framebuffer = UINT16_MAX;
    std::uint16_t depth_texture = UINT16_MAX;
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    std::uint16_t editor_bounds_texture = UINT16_MAX;
#endif
    bool depth16 = false;
    RenderSurfaceFormat format = RenderSurfaceFormat::Rgba8;

    [[nodiscard]] bool has_depth() const noexcept { return depth_texture != UINT16_MAX; }
    [[nodiscard]] std::uint16_t sampler_texture() const noexcept
    {
        return texture != UINT16_MAX ? texture : depth_texture;
    }
};

class RenderSurfacePool {
public:
    static constexpr std::size_t capacity = 32;
    RenderSurfacePool() = default;
    RenderSurfacePool(const RenderSurfacePool&) = delete;
    RenderSurfacePool& operator=(const RenderSurfacePool&) = delete;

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
            slot.generation = s_generation.fetch_add(1, std::memory_order_relaxed);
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
    // Leases cannot alias after destruction of a host or across pools.
    static inline std::atomic<std::uint64_t> s_generation{1};
};

struct RenderPassDeclaration {
    std::optional<RenderSurface> output;
    std::vector<RenderSurface> inputs;
    std::uint16_t first_view = 0;
    std::uint16_t final_view = 0;
};

[[nodiscard]] inline core::DiagnosticResult<std::vector<std::size_t>>
schedule_render_passes(const RenderSurfacePool& pool,
                       std::span<const RenderPassDeclaration> passes);

// The fixed bgfx view order is also a valid topological order. Each surface
// has one logical producer, identified by the last view that writes it.
class FrameSurfaceProducers {
public:
    void begin_frame() noexcept { m_producers = {}; }
    [[nodiscard]] bool declared(const RenderSurfacePool& pool, RenderSurface surface) const
    {
        return pool.live(surface) && m_producers[surface.slot] &&
               m_producers[surface.slot]->surface == surface;
    }

    [[nodiscard]] core::DiagnosticResult<void>
    declare(const RenderSurfacePool& pool, RenderSurface surface, std::uint16_t final_view)
    {
        return declare(pool, surface, final_view, final_view);
    }

    [[nodiscard]] core::DiagnosticResult<void> declare(const RenderSurfacePool& pool,
                                                       RenderSurface surface,
                                                       std::uint16_t first_view,
                                                       std::uint16_t final_view)
    {
        using Result = core::DiagnosticResult<void>;
        if (first_view > final_view)
            return Result::failure({"render_pass.order", "Invalid pass view interval"});
        if (!pool.live(surface))
            return Result::failure({"render_surface.stale", "Expired pass output"});
        auto& producer = m_producers[surface.slot];
        if (producer && pool.live(producer->surface))
            return Result::failure({"render_pass.multiple_producers", "Surface already produced"});
        producer = Producer{surface, first_view, final_view};
        return Result::success();
    }

    // Validate a complete group before publishing any of its producers.
    // Existing producers remain available as roots for later groups.
    [[nodiscard]] core::DiagnosticResult<void>
    declare_passes(const RenderSurfacePool& pool, std::span<const RenderPassDeclaration> passes)
    {
        using Result = core::DiagnosticResult<void>;
        std::vector<RenderPassDeclaration> graph;
        for (const auto& producer : m_producers)
            if (producer && pool.live(producer->surface))
                graph.push_back(
                    {producer->surface, {}, producer->first_view, producer->final_view});
        const auto existing = graph.size();
        graph.insert(graph.end(), passes.begin(), passes.end());
        const auto ordered = schedule_render_passes(pool, graph);
        if (!ordered)
            return Result::failure(ordered.error());
        auto candidate = *this;
        for (const auto index : ordered.value()) {
            if (index < existing)
                continue;
            const auto& pass = graph[index];
            if (pass.first_view > pass.final_view)
                return Result::failure({"render_pass.order", "Invalid pass view interval"});
            for (const auto input : pass.inputs) {
                const auto sampled = candidate.sample(pool, input, pass.first_view, pass.output);
                if (!sampled)
                    return Result::failure(sampled.error());
            }
            if (pass.output) {
                const auto declared =
                    candidate.declare(pool, *pass.output, pass.first_view, pass.final_view);
                if (!declared)
                    return declared;
            }
        }
        *this = candidate;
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

    [[nodiscard]] core::DiagnosticResult<RenderSurfaceResource>
    target(const RenderSurfacePool& pool, RenderSurface surface, std::uint16_t view) const
    {
        using Result = core::DiagnosticResult<RenderSurfaceResource>;
        const auto resource = pool.resolve(surface);
        if (!resource)
            return Result::failure(resource.error());
        const auto& producer = m_producers[surface.slot];
        if (!producer || producer->surface != surface)
            return Result::failure({"render_pass.missing_producer", "No surface producer"});
        if (view < producer->first_view || view > producer->final_view)
            return Result::failure(
                {"render_pass.output_view", "View is outside the producer pass"});
        return resource;
    }

private:
    struct Producer {
        RenderSurface surface;
        std::uint16_t first_view;
        std::uint16_t final_view;
    };
    std::array<std::optional<Producer>, RenderSurfacePool::capacity> m_producers{};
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
