#pragma once

#include "noveltea/render/simulation_surface.hpp"
#include "render/bgfx/stage_producer_schedule.hpp"

#include <array>
#include <span>
#include <vector>

namespace noveltea::bgfx_backend {

struct SimulationTargets {
    std::array<std::uint16_t, simulation_max_attachments> textures{UINT16_MAX, UINT16_MAX,
                                                                   UINT16_MAX, UINT16_MAX};
    std::uint16_t framebuffer = UINT16_MAX;
};

// Persistent MRT float state, owned by RenderHost and separate from RenderSurfacePool. A slot
// keeps its published buffers untouched while a frame writes the unpublished ones, so a frame
// that fails after stepping can still sample exactly what was published before it.
class SimulationSurfacePool {
public:
    static constexpr std::size_t capacity = 16;

    SimulationSurfacePool() = default;
    SimulationSurfacePool(const SimulationSurfacePool&) = delete;
    SimulationSurfacePool& operator=(const SimulationSurfacePool&) = delete;

    // Allocates both buffers of a new slot and any scratch it needs. Failure keeps nothing.
    [[nodiscard]] core::DiagnosticResult<SimulationSurface>
    acquire(const SimulationSurfaceDesc& desc, const SimulationStorage& storage);
    void release(SimulationSurface surface);
    void shutdown();
    [[nodiscard]] bool live(SimulationSurface surface) const noexcept
    {
        return surface.slot < m_slots.size() && m_slots[surface.slot].used &&
               m_slots[surface.slot].generation == surface.generation;
    }
    [[nodiscard]] std::size_t free_slots() const noexcept;

    // Slots outside `active` keep their last published image and cannot be stepped.
    void set_active(std::span<const SimulationSurfaceLease> active);
    [[nodiscard]] bool frozen(SimulationSurface surface) const noexcept
    {
        return live(surface) && m_slots[surface.slot].frozen;
    }
    [[nodiscard]] bool stepped(SimulationSurface surface) const noexcept
    {
        return live(surface) && m_slots[surface.slot].stepped;
    }

    // Substep `index` of `count` reads the previous substep and writes shared scratch, except
    // that the last one writes the unpublished buffer.
    [[nodiscard]] SimulationTargets substep_input(SimulationSurface surface, std::uint32_t index);
    [[nodiscard]] SimulationTargets substep_output(SimulationSurface surface, std::uint32_t index,
                                                   std::uint32_t count) const;
    void mark_stepped(SimulationSurface surface) noexcept { m_slots[surface.slot].stepped = true; }
    // This frame's finished state, or the published one if it was not stepped or was discarded.
    [[nodiscard]] std::uint16_t texture(SimulationSurface surface, std::uint8_t attachment);
    // Swaps every stepped slot on Commit. Discard leaves published buffers as they were.
    void resolve(SimulationFrameDecision decision) noexcept;
    // Discards published state so the next read and substep 0 see zero until a new commit.
    void clear(SimulationSurface surface) noexcept;
    // Consumers sample published state again as soon as the frame has failed.
    void fail_frame() noexcept { m_failed = true; }
    [[nodiscard]] bool failed() const noexcept { return m_failed; }

    // Physical storage that exists now, or that `desc` would add.
    [[nodiscard]] std::vector<EffectSurfaceAllocation> allocations() const;
    [[nodiscard]] static std::vector<EffectSurfaceAllocation>
    scratch_allocations(const SimulationSurfaceDesc& desc, RenderSurfaceFormat format);
    [[nodiscard]] static EffectSurfaceAllocation
    slot_allocation(SimulationSurface surface, const SimulationSurfaceDesc& desc,
                    RenderSurfaceFormat format) noexcept;
    [[nodiscard]] SimulationDiagnostics diagnostics() const;

    SimulationViewLedger views;

private:
    struct Slot {
        SimulationSurfaceDesc desc;
        SimulationStorage storage;
        std::array<SimulationTargets, 2> buffers{};
        std::uint64_t generation = 0;
        std::uint8_t published = 0;
        bool used = false;
        // Whether `published` has ever been written.
        bool initialized = false;
        bool frozen = false;
        bool stepped = false;
    };
    struct Scratch {
        EffectSurfaceAllocation key;
        SimulationTargets targets;
    };
    [[nodiscard]] const SimulationTargets& scratch(const Slot& slot, std::uint32_t index) const;
    [[nodiscard]] std::uint16_t zero_texture();
    void retire_scratch();

    std::array<Slot, capacity> m_slots{};
    std::vector<Scratch> m_scratch;
    std::uint64_t m_generation = 0;
    std::uint16_t m_zero_texture = UINT16_MAX;
    bool m_failed = false;
};

} // namespace noveltea::bgfx_backend
