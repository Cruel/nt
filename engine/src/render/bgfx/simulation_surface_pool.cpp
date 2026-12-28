#include "render/bgfx/simulation_surface_pool.hpp"

#include <bgfx/bgfx.h>

namespace noveltea::bgfx_backend {
namespace {

void destroy_targets(SimulationTargets& targets)
{
    if (targets.framebuffer != UINT16_MAX)
        bgfx::destroy(bgfx::FrameBufferHandle{targets.framebuffer});
    for (const auto texture : targets.textures)
        if (texture != UINT16_MAX)
            bgfx::destroy(bgfx::TextureHandle{texture});
    targets = {};
}

std::optional<SimulationTargets>
allocate_targets(RenderSurfaceExtent extent, std::uint8_t attachments, RenderSurfaceFormat format)
{
    // State reads inherit these flags, so they are never filtered.
    constexpr auto flags =
        BGFX_TEXTURE_RT | BGFX_SAMPLER_POINT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    const auto texture_format = format == RenderSurfaceFormat::Rgba32f
                                    ? bgfx::TextureFormat::RGBA32F
                                    : bgfx::TextureFormat::RGBA16F;
    SimulationTargets targets;
    std::array<bgfx::TextureHandle, simulation_max_attachments> handles;
    for (std::uint8_t i = 0; i < attachments; ++i) {
        handles[i] =
            bgfx::createTexture2D(extent.width, extent.height, false, 1, texture_format, flags);
        targets.textures[i] = handles[i].idx;
        if (!bgfx::isValid(handles[i])) {
            destroy_targets(targets);
            return std::nullopt;
        }
    }
    targets.framebuffer = bgfx::createFrameBuffer(attachments, handles.data(), false).idx;
    if (targets.framebuffer == UINT16_MAX) {
        destroy_targets(targets);
        return std::nullopt;
    }
    return targets;
}

} // namespace

EffectSurfaceAllocation SimulationSurfacePool::slot_allocation(SimulationSurface surface,
                                                               const SimulationSurfaceDesc& desc,
                                                               RenderSurfaceFormat format) noexcept
{
    return {.kind = EffectSurfaceAllocation::Kind::Simulation,
            .surface = {surface.slot, surface.generation},
            .extent = desc.extent,
            .format = format,
            .color_targets = static_cast<std::uint16_t>(2 * desc.attachments)};
}

std::vector<EffectSurfaceAllocation>
SimulationSurfacePool::scratch_allocations(const SimulationSurfaceDesc& desc,
                                           RenderSurfaceFormat format)
{
    std::vector<EffectSurfaceAllocation> result;
    const auto steps = std::max(desc.max_substeps, desc.prewarm_steps);
    for (std::uint16_t index = 0; index < 2 && index + 1 < steps; ++index)
        result.push_back({.kind = EffectSurfaceAllocation::Kind::SimulationScratch,
                          .index = index,
                          .extent = desc.extent,
                          .format = format,
                          .color_targets = desc.attachments});
    return result;
}

core::DiagnosticResult<SimulationSurface>
SimulationSurfacePool::acquire(const SimulationSurfaceDesc& desc, const SimulationStorage& storage)
{
    using Result = core::DiagnosticResult<SimulationSurface>;
    const auto slot = std::ranges::find(m_slots, false, &Slot::used);
    if (slot == m_slots.end())
        return Result::failure(
            {"stage.simulation_pool_capacity", "Persistent simulation pool is full"});
    Slot next{.desc = desc, .storage = storage, .generation = ++m_generation, .used = true};
    if (storage.format) {
        const auto fail = [&] {
            for (auto& buffer : next.buffers)
                destroy_targets(buffer);
            retire_scratch();
            return Result::failure(
                {"stage.simulation_allocation_failed", "Simulation float framebuffer unavailable"});
        };
        for (auto& buffer : next.buffers) {
            const auto targets = allocate_targets(desc.extent, desc.attachments, *storage.format);
            if (!targets)
                return fail();
            buffer = *targets;
        }
        for (const auto& key : scratch_allocations(desc, *storage.format)) {
            if (std::ranges::find(m_scratch, key, &Scratch::key) != m_scratch.end())
                continue;
            const auto targets = allocate_targets(desc.extent, desc.attachments, *storage.format);
            if (!targets)
                return fail();
            m_scratch.push_back({key, *targets});
        }
    }
    *slot = next;
    return Result::success({static_cast<std::uint16_t>(slot - m_slots.begin()), slot->generation});
}

void SimulationSurfacePool::release(SimulationSurface surface)
{
    if (!live(surface))
        return;
    auto& slot = m_slots[surface.slot];
    for (auto& buffer : slot.buffers)
        destroy_targets(buffer);
    slot = {};
    retire_scratch();
}

void SimulationSurfacePool::retire_scratch()
{
    std::erase_if(m_scratch, [&](Scratch& item) {
        for (const auto& slot : m_slots) {
            if (!slot.used || !slot.storage.format)
                continue;
            const auto needed = scratch_allocations(slot.desc, *slot.storage.format);
            if (std::ranges::find(needed, item.key) != needed.end())
                return false;
        }
        destroy_targets(item.targets);
        return true;
    });
}

void SimulationSurfacePool::shutdown()
{
    for (auto& slot : m_slots) {
        for (auto& buffer : slot.buffers)
            destroy_targets(buffer);
        slot = {};
    }
    retire_scratch();
    if (m_zero_texture != UINT16_MAX)
        bgfx::destroy(bgfx::TextureHandle{m_zero_texture});
    m_zero_texture = UINT16_MAX;
    m_failed = false;
    views.reset();
}

std::size_t SimulationSurfacePool::free_slots() const noexcept
{
    return static_cast<std::size_t>(std::ranges::count(m_slots, false, &Slot::used));
}

void SimulationSurfacePool::set_active(std::span<const SimulationSurfaceLease> active)
{
    for (auto& slot : m_slots)
        slot.frozen = slot.used;
    for (const auto& lease : active)
        if (lease && live(lease->surface))
            m_slots[lease->surface.slot].frozen = false;
}

const SimulationTargets& SimulationSurfacePool::scratch(const Slot& slot, std::uint32_t index) const
{
    const auto keys = scratch_allocations(slot.desc, *slot.storage.format);
    return std::ranges::find(m_scratch, keys[index % 2], &Scratch::key)->targets;
}

SimulationTargets SimulationSurfacePool::substep_input(SimulationSurface surface,
                                                       std::uint32_t index)
{
    const auto& slot = m_slots[surface.slot];
    if (index)
        return scratch(slot, index - 1);
    if (slot.initialized)
        return slot.buffers[slot.published];
    SimulationTargets zero;
    for (std::uint8_t i = 0; i < slot.desc.attachments; ++i)
        zero.textures[i] = zero_texture();
    return zero;
}

SimulationTargets SimulationSurfacePool::substep_output(SimulationSurface surface,
                                                        std::uint32_t index,
                                                        std::uint32_t count) const
{
    const auto& slot = m_slots[surface.slot];
    return index + 1 == count ? slot.buffers[slot.published ^ 1u] : scratch(slot, index);
}

std::uint16_t SimulationSurfacePool::texture(SimulationSurface surface, std::uint8_t attachment)
{
    if (!live(surface))
        return UINT16_MAX;
    const auto& slot = m_slots[surface.slot];
    if (attachment >= slot.desc.attachments)
        return UINT16_MAX;
    if (slot.stepped && !m_failed)
        return slot.buffers[slot.published ^ 1u].textures[attachment];
    return slot.initialized ? slot.buffers[slot.published].textures[attachment] : zero_texture();
}

void SimulationSurfacePool::resolve(SimulationFrameDecision decision) noexcept
{
    for (auto& slot : m_slots) {
        if (slot.stepped && decision == SimulationFrameDecision::Commit) {
            slot.published ^= 1u;
            slot.initialized = true;
        }
        slot.stepped = false;
    }
    m_failed = false;
}

void SimulationSurfacePool::clear(SimulationSurface surface) noexcept
{
    if (!live(surface))
        return;
    auto& slot = m_slots[surface.slot];
    slot.initialized = false;
    slot.stepped = false;
}

std::uint16_t SimulationSurfacePool::zero_texture()
{
    if (m_zero_texture == UINT16_MAX) {
        constexpr std::array<std::uint8_t, 4> zero{};
        m_zero_texture =
            bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8,
                                  BGFX_SAMPLER_POINT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
                                  bgfx::copy(zero.data(), zero.size()))
                .idx;
    }
    return m_zero_texture;
}

std::vector<EffectSurfaceAllocation> SimulationSurfacePool::allocations() const
{
    std::vector<EffectSurfaceAllocation> result;
    for (std::size_t i = 0; i < m_slots.size(); ++i)
        if (const auto& slot = m_slots[i]; slot.used && slot.storage.format)
            result.push_back(slot_allocation({static_cast<std::uint16_t>(i), slot.generation},
                                             slot.desc, *slot.storage.format));
    for (const auto& item : m_scratch)
        result.push_back(item.key);
    return result;
}

SimulationDiagnostics SimulationSurfacePool::diagnostics() const
{
    SimulationDiagnostics result{.slots = static_cast<std::uint16_t>(capacity - free_slots()),
                                 .frame_views = views.views()};
    for (const auto& allocation : allocations()) {
        result.float_textures =
            static_cast<std::uint16_t>(result.float_textures + allocation.color_targets);
        result.bytes += allocation.bytes();
    }
    return result;
}

} // namespace noveltea::bgfx_backend
