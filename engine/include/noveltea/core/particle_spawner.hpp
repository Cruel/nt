#pragma once
#ifndef NOVELTEA_CORE_PARTICLE_SPAWNER_HPP
#define NOVELTEA_CORE_PARTICLE_SPAWNER_HPP

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace noveltea::core {

inline constexpr std::uint32_t max_particle_count = 65'536;

struct ParticleSpawnSettings {
    std::uint32_t capacity = 1;
    std::uint32_t burst_count = 1;
    float rate = 0; // Particles per second.
    std::uint16_t fixed_fps = 60;
    bool emitting = true;
    bool one_shot = false;
};

// Slots written by one step. The window wraps at the capacity.
struct ParticleSpawnWindow {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    std::uint32_t salt = 0;
    bool operator==(const ParticleSpawnWindow&) const = default;
};

// Everything the next step's spawn window depends on. It must commit together with the particle
// buffers, or a retried frame would lose or repeat particles.
struct ParticleSpawnState {
    std::uint32_t cursor = 0;
    double fraction = 0;
    std::uint64_t tick = 0;
    std::uint64_t pending_bursts = 0;
    bool one_shot_fired = false;
    bool operator==(const ParticleSpawnState&) const = default;

    [[nodiscard]] ParticleSpawnWindow advance(const ParticleSpawnSettings& settings) noexcept
    {
        std::uint64_t count = pending_bursts;
        pending_bursts = 0;
        if (settings.emitting && settings.one_shot && !one_shot_fired) {
            count += settings.burst_count;
            one_shot_fired = true;
        } else if (settings.emitting && !settings.one_shot) {
            fraction += static_cast<double>(settings.rate) / settings.fixed_fps;
            const double whole = std::floor(fraction);
            fraction -= whole;
            count += static_cast<std::uint64_t>(whole);
        }
        const std::uint64_t capacity = std::max<std::uint32_t>(settings.capacity, 1);
        // A step that wraps past itself keeps only its newest particles.
        const auto kept = std::min(count, capacity);
        ParticleSpawnWindow window{
            .first = static_cast<std::uint32_t>((cursor + (count - kept) % capacity) % capacity),
            .count = static_cast<std::uint32_t>(kept),
            // Exact in a float, and different for every step of a session.
            .salt = static_cast<std::uint32_t>(tick % (1u << 24))};
        cursor = static_cast<std::uint32_t>((cursor + count % capacity) % capacity);
        ++tick;
        return window;
    }
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_PARTICLE_SPAWNER_HPP
