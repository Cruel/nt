#pragma once

#include "speech_semantics.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace noveltea::authoring {

struct SpeechAudio {
    std::uint32_t sample_rate = 0;
    std::vector<float> samples; // mono

    [[nodiscard]] std::uint32_t duration_ms() const;
};

struct SpeechTimingRequest {
    const SpeechAudio& audio;
    const SpeechRealization& text;
    std::uint32_t start_ms = 0; // where the Voice Cue starts playing
    // Markers the author corrected, in order. They are returned unchanged.
    std::vector<SpeechTimingMarker> locked;
};

// Drafts reveal markers for one recording. Implementations run on the author's computer only and
// know nothing about Projects or sidecars, so another aligner can take this one's place.
class SpeechTimingGenerator {
public:
    virtual ~SpeechTimingGenerator() = default;
    // The same request always gives the same markers. Empty when no draft is possible.
    [[nodiscard]] virtual std::vector<SpeechTimingMarker>
    generate(const SpeechTimingRequest& request) const = 0;
};

// Finds speech by loudness and spreads the spoken text over it. Uses no trained model.
[[nodiscard]] std::unique_ptr<SpeechTimingGenerator> make_energy_speech_timing_generator();

} // namespace noveltea::authoring
