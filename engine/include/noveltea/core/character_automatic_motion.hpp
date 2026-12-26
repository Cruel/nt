#pragma once
#ifndef NOVELTEA_CORE_CHARACTER_AUTOMATIC_MOTION_HPP
#define NOVELTEA_CORE_CHARACTER_AUTOMATIC_MOTION_HPP

#include "noveltea/core/reactive_driver.hpp"

namespace noveltea::core {

// Owned by the occurrence realizer, never by semantic or saved state.
struct CharacterBlinkSchedule {
    enum class Phase {
        Waiting,
        Primary,
        SecondaryGap,
        Secondary
    };
    bool initialized = false;
    std::uint64_t seed = 0;
    std::uint64_t random_state = 0;
    Phase phase = Phase::Waiting;
    double remaining_ms = 0;
    bool double_blink = false;
    CharacterBlinkTiming timing;
    double duration_ms = 0;
};

struct CharacterBlinkSample {
    bool active = false;
    double elapsed_ms = 0;
    bool operator==(const CharacterBlinkSample&) const = default;
};

[[nodiscard]] bool valid_character_blink_timing(const CharacterBlinkTiming& timing);
[[nodiscard]] CharacterBlinkSample step_character_blink(CharacterBlinkSchedule& state,
                                                        const CharacterBlinkTiming& timing,
                                                        double duration_ms, std::uint64_t seed,
                                                        double dt_seconds, bool reset = false);
[[nodiscard]] inline CharacterBlinkSample
step_character_blink(CharacterBlinkSchedule& state, const CharacterBlinkTiming& timing,
                     double duration_ms, const StageNodeKey& occurrence, double dt_seconds,
                     bool reset = false)
{
    return step_character_blink(state, timing, duration_ms, reactive_driver_seed(occurrence, 0),
                                dt_seconds, reset);
}
[[nodiscard]] double character_blink_weight(CharacterBlinkSample sample, double close_ms,
                                            double hold_ms, double open_ms);
[[nodiscard]] double compose_character_blink_morph(double underlying, double blink_weight);

struct CharacterSpeechMorphSettings {
    SpeechSyncMode sync_mode = SpeechSyncMode::Auto;
    double attack_ms = 35;
    double release_ms = 120;
    double gain = 1;
};
struct CharacterSpeechMorphState {
    double envelope = 0;
};
[[nodiscard]] double sample_character_vrm_speech(CharacterSpeechMorphState& state,
                                                 SpeechSyncMode mode, SpeechSignalSample signal,
                                                 bool actor_speaking, bool gameplay_paused,
                                                 bool reset);
[[nodiscard]] double step_character_speech_morph(CharacterSpeechMorphState& state,
                                                 const CharacterSpeechMorphSettings& settings,
                                                 SpeechSignalSample signal, bool actor_speaking,
                                                 double dt_seconds, bool gameplay_paused = false,
                                                 bool reset = false);
void apply_character_speech_morphs(std::map<std::string, double>& weights,
                                   const std::map<std::string, double>& amplitudes,
                                   double envelope);

struct CharacterSpeechClipState {
    SpeechSpeakingState gate;
    double elapsed_seconds = 0;
};
[[nodiscard]] bool step_character_speech_clip(CharacterSpeechClipState& state, SpeechSyncMode mode,
                                              double voice_threshold, SpeechSignalSample signal,
                                              bool actor_speaking, double dt_seconds,
                                              bool gameplay_paused = false, bool reset = false);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_CHARACTER_AUTOMATIC_MOTION_HPP
