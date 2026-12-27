#pragma once
#ifndef NOVELTEA_CORE_STAGE_AUDIO_HPP
#define NOVELTEA_CORE_STAGE_AUDIO_HPP

#include "noveltea/core/audio_loop_range.hpp"

#include <optional>
#include <variant>

namespace noveltea::core {

struct AudioSource;

// Discrete playback overrides of one Audio Source. A missing field follows the resolved
// declaration, while a present `inherit` loop range selects the physical Asset's markers.
struct StageAudioOverride {
    std::optional<bool> playing = std::nullopt;
    std::optional<compiled::AudioLoopOverride> loop_range = std::nullopt;
    [[nodiscard]] bool empty() const noexcept { return !playing && !loop_range; }
    bool operator==(const StageAudioOverride&) const = default;
};

// One write names one field. An empty value clears that override.
struct StageAudioPlayingWrite {
    std::optional<bool> value;
    bool operator==(const StageAudioPlayingWrite&) const = default;
};
struct StageAudioLoopRangeWrite {
    std::optional<compiled::AudioLoopOverride> value;
    bool operator==(const StageAudioLoopRangeWrite&) const = default;
};
// Fires a one-shot. It leaves no override and is never saved.
struct StageAudioTrigger {
    bool operator==(const StageAudioTrigger&) const = default;
};
using StageAudioWrite =
    std::variant<StageAudioPlayingWrite, StageAudioLoopRangeWrite, StageAudioTrigger>;

// Whether the source's playback mode takes this field. Clearing needs it too.
[[nodiscard]] bool accepts_stage_audio_write(const AudioSource& source,
                                             const StageAudioWrite& write) noexcept;
// A trigger has no override to merge.
void merge_stage_audio(StageAudioOverride& target, const StageAudioWrite& write);
// False, without changes, for a field that the source cannot take.
[[nodiscard]] bool apply_stage_audio(AudioSource& source, const StageAudioOverride& value);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_STAGE_AUDIO_HPP
