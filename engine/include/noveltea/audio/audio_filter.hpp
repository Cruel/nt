#pragma once

#include <cstdint>
#include <optional>
#include <variant>

namespace noveltea {

enum class AudioFilterKind : std::uint8_t {
    HighPass,
    LowPass,
    Reverb,
};

struct AudioPassFilter {
    float cutoff_hz = 1000.0F;
    std::uint32_t order = 2;
    float wet = 1.0F;
};

struct AudioReverbFilter {
    float room_size = 0.5F;
    float damping = 0.5F;
    float wet = 0.35F;
    float width = 1.0F;
};

using AudioFilterParameters = std::variant<AudioPassFilter, AudioReverbFilter>;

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
        if (kind > AudioFilterKind::Reverb || fade_ms > 30'000 ||
            transition > AudioFilterTransition::Reconstruct)
            return false;
        if (!parameters)
            return true;
        const auto unit = [](float value) { return value >= 0.0F && value <= 1.0F; };
        if (kind == AudioFilterKind::Reverb) {
            const auto* value = std::get_if<AudioReverbFilter>(&*parameters);
            return value && unit(value->room_size) && unit(value->damping) && unit(value->wet) &&
                   unit(value->width);
        }
        const auto* value = std::get_if<AudioPassFilter>(&*parameters);
        return value && value->cutoff_hz >= 20.0F && value->cutoff_hz <= 20'000.0F &&
               (value->order == 2 || value->order == 4) && unit(value->wet);
    }
};

} // namespace noveltea
