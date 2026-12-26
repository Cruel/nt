#pragma once
#ifndef NOVELTEA_CORE_AUDIO_FILTER_PARAMETERS_HPP
#define NOVELTEA_CORE_AUDIO_FILTER_PARAMETERS_HPP

#include <cstdint>
#include <variant>

namespace noveltea::core {

inline constexpr std::uint32_t max_audio_filter_fade_ms = 30'000;

enum class AudioFilterKind : std::uint8_t {
    HighPass,
    LowPass,
    Reverb,
};

struct AudioPassFilter {
    double cutoff_hz = 1000.0;
    std::uint32_t order = 2;
    double wet = 1.0;
    bool operator==(const AudioPassFilter&) const = default;
};

struct AudioReverbFilter {
    double room_size = 0.5;
    double damping = 0.5;
    double wet = 0.35;
    double width = 1.0;
    bool operator==(const AudioReverbFilter&) const = default;
};

using AudioFilterParameters = std::variant<AudioPassFilter, AudioReverbFilter>;

[[nodiscard]] inline bool
valid_audio_filter_parameters(AudioFilterKind kind, const AudioFilterParameters& params) noexcept
{
    const auto unit = [](double value) { return value >= 0.0 && value <= 1.0; };
    switch (kind) {
    case AudioFilterKind::Reverb: {
        const auto* value = std::get_if<AudioReverbFilter>(&params);
        return value && unit(value->room_size) && unit(value->damping) && unit(value->wet) &&
               unit(value->width);
    }
    case AudioFilterKind::HighPass:
    case AudioFilterKind::LowPass: {
        const auto* value = std::get_if<AudioPassFilter>(&params);
        return value && value->cutoff_hz >= 20.0 && value->cutoff_hz <= 20'000.0 &&
               (value->order == 2 || value->order == 4) && unit(value->wet);
    }
    }
    return false;
}

} // namespace noveltea::core

#endif // NOVELTEA_CORE_AUDIO_FILTER_PARAMETERS_HPP
