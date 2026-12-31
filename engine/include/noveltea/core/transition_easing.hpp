#pragma once
#ifndef NOVELTEA_CORE_TRANSITION_EASING_HPP
#define NOVELTEA_CORE_TRANSITION_EASING_HPP

#include <cstdint>

namespace noveltea::core::compiled {

enum class TransitionEasing : std::uint8_t {
    Linear,
    EaseIn,
    EaseOut,
    EaseInOut
};
[[nodiscard]] constexpr double ease_transition(TransitionEasing easing, double t) noexcept
{
    switch (easing) {
    case TransitionEasing::EaseIn:
        return t * t;
    case TransitionEasing::EaseOut:
        return 1 - (1 - t) * (1 - t);
    case TransitionEasing::EaseInOut:
        return t < 0.5 ? 2 * t * t : 1 - 2 * (1 - t) * (1 - t);
    case TransitionEasing::Linear:
        break;
    }
    return t;
}
// Where the curve reaches one half.
[[nodiscard]] constexpr double transition_midpoint(TransitionEasing easing) noexcept
{
    constexpr double root_half = 0.70710678118654752;
    return easing == TransitionEasing::EaseIn    ? root_half
           : easing == TransitionEasing::EaseOut ? 1 - root_half
                                                 : 0.5;
}

} // namespace noveltea::core::compiled

#endif // NOVELTEA_CORE_TRANSITION_EASING_HPP
