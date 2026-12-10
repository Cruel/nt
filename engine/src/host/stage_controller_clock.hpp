#pragma once

#include "noveltea/core/motion_policy.hpp"
#include "noveltea/core/runtime_clock.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>

namespace noveltea::host {

struct StageControllerTickSchedule {
    std::chrono::microseconds frame_delta{0};
    std::chrono::microseconds fixed_delta{0};
    std::uint32_t fixed_steps = 0;
    bool overloaded = false;
};

// A single mounted occurrence owns this accumulator. Fixed ticks account for
// the sanitized clock's elapsed time; variable updates have a separate 50 ms
// clamp. This makes overload observable without allowing unbounded recovery work.
class StageControllerClock final {
public:
    static constexpr std::uint32_t max_fixed_substeps = 8;

    [[nodiscard]] StageControllerTickSchedule
    advance(const core::RuntimeClockUpdate& clock, core::LayoutClockDomain domain,
            std::optional<std::uint32_t> fixed_step_ms) noexcept
    {
        using namespace std::chrono;
        StageControllerTickSchedule result;
        const auto elapsed = domain == core::LayoutClockDomain::Gameplay
                                 ? (clock.gameplay_paused ? microseconds{0} : clock.gameplay_delta)
                                 : clock.unscaled_presentation_delta;
        const auto delta = std::clamp(elapsed, microseconds{0}, microseconds{250'000});
        result.frame_delta = std::min(delta, microseconds{50'000});
        if (!fixed_step_ms || *fixed_step_ms < 8 || *fixed_step_ms > 250) {
            m_accumulator = {};
            return result;
        }
        result.fixed_delta = milliseconds{*fixed_step_ms};
        m_accumulator += delta;
        const auto maximum = result.fixed_delta * max_fixed_substeps;
        result.overloaded = m_accumulator > maximum;
        result.fixed_steps =
            static_cast<std::uint32_t>(std::min(m_accumulator, maximum) / result.fixed_delta);
        if (result.overloaded)
            m_accumulator = {};
        else
            m_accumulator -= result.fixed_delta * result.fixed_steps;
        return result;
    }

    void reset() noexcept { m_accumulator = {}; }

private:
    std::chrono::microseconds m_accumulator{0};
};

} // namespace noveltea::host
