#pragma once

#include "speech_timing_generator.hpp"

#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace noveltea::authoring {

struct VisemeRequest {
    const SpeechAudio& audio;
    // The keyframes being replaced. Locked ones are returned unchanged, and so is the curve between
    // two neighbouring locked ones.
    std::span<const SpeechVisemeKeyframe> existing = {};
};

// Drafts mouth shapes from sound alone. Implementations run on the author's computer only and know
// nothing about Projects, text or sidecars, so another aligner can take this one's place.
class VisemeGenerator {
public:
    virtual ~VisemeGenerator() = default;
    // Stored in the track as its `generator`.
    [[nodiscard]] virtual std::string_view name() const = 0;
    // The same request always gives the same keyframes. Empty when no draft is possible.
    [[nodiscard]] virtual std::vector<SpeechVisemeKeyframe>
    generate(const VisemeRequest& request) const = 0;
};

// Compares short stretches of sound with calibrated vowel and consonant spectra. Uses no trained
// model.
[[nodiscard]] std::unique_ptr<VisemeGenerator> make_acoustic_viseme_generator();

} // namespace noveltea::authoring
