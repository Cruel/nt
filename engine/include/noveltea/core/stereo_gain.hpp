#pragma once
#ifndef NOVELTEA_CORE_STEREO_GAIN_HPP
#define NOVELTEA_CORE_STEREO_GAIN_HPP

namespace noveltea::core {

struct StereoGains {
    float left = 1;
    float right = 1;
    bool operator==(const StereoGains&) const = default;
};

// Balance keeps the near channel at unity instead of using a constant-power pan law.
[[nodiscard]] constexpr StereoGains balance_gains(float pan) noexcept
{
    // NaN fails both comparisons and stays centered.
    return {pan > 0 ? (pan < 1 ? 1 - pan : 0.0F) : 1.0F,
            pan < 0 ? (pan > -1 ? 1 + pan : 0.0F) : 1.0F};
}

} // namespace noveltea::core

#endif // NOVELTEA_CORE_STEREO_GAIN_HPP
