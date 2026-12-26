#pragma once
#ifndef NOVELTEA_AUDIO_AUDIO_FILTER_HPP
#define NOVELTEA_AUDIO_AUDIO_FILTER_HPP

#include "noveltea/core/audio_filter_parameters.hpp"

#include <cstdint>
#include <optional>

namespace noveltea {

using core::AudioFilterKind;
using core::AudioFilterParameters;
using core::AudioPassFilter;
using core::AudioReverbFilter;

enum class AudioFilterTransition : std::uint8_t {
    Ramp,
    Snap,
    Reconstruct,
};

struct AudioFilterUpdate {
    AudioFilterKind kind = AudioFilterKind::HighPass;
    std::optional<AudioFilterParameters> parameters;
    std::uint32_t fade_ms = 0;
    AudioFilterTransition transition = AudioFilterTransition::Ramp;

    [[nodiscard]] bool valid() const noexcept
    {
        if (kind > AudioFilterKind::Reverb || fade_ms > core::max_audio_filter_fade_ms ||
            transition > AudioFilterTransition::Reconstruct)
            return false;
        return !parameters || core::valid_audio_filter_parameters(kind, *parameters);
    }
};

} // namespace noveltea

#endif // NOVELTEA_AUDIO_AUDIO_FILTER_HPP
