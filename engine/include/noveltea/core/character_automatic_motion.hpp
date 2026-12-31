#pragma once
#ifndef NOVELTEA_CORE_CHARACTER_AUTOMATIC_MOTION_HPP
#define NOVELTEA_CORE_CHARACTER_AUTOMATIC_MOTION_HPP

#include "noveltea/core/reactive_driver.hpp"
#include "noveltea/core/spatial_math.hpp"

#include <array>
#include <cstdint>
#include <optional>

namespace noveltea::core {

struct GazeShiftBlinkConfig {
    bool enabled = false;
    double threshold_deg = 20.0;
    std::uint64_t cooldown_ms = 400;
    bool operator==(const GazeShiftBlinkConfig&) const = default;
};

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
    GazeShiftBlinkConfig gaze_config = {};
    std::optional<Vec3> gaze_reference_dir = std::nullopt;
    double gaze_cooldown_remaining_ms = 0;
};

struct CharacterBlinkSample {
    bool active = false;
    double elapsed_ms = 0;
    bool operator==(const CharacterBlinkSample&) const = default;
};

[[nodiscard]] bool valid_character_blink_timing(const CharacterBlinkTiming& timing);
[[nodiscard]] bool valid_gaze_shift_blink_config(const GazeShiftBlinkConfig& config);
[[nodiscard]] bool trigger_character_blink(CharacterBlinkSchedule& state,
                                           const CharacterBlinkTiming& timing, double duration_ms,
                                           std::uint64_t seed);
[[nodiscard]] CharacterBlinkSample
step_character_blink(CharacterBlinkSchedule& state, const CharacterBlinkTiming& timing,
                     double duration_ms, std::uint64_t seed, double dt_seconds, bool reset = false,
                     const GazeShiftBlinkConfig& gaze_config = {},
                     const std::optional<Vec3>& authoritative_gaze_dir = std::nullopt);
[[nodiscard]] inline CharacterBlinkSample
step_character_blink(CharacterBlinkSchedule& state, const CharacterBlinkTiming& timing,
                     double duration_ms, const StageNodeKey& occurrence, double dt_seconds,
                     bool reset = false, const GazeShiftBlinkConfig& gaze_config = {},
                     const std::optional<Vec3>& authoritative_gaze_dir = std::nullopt)
{
    return step_character_blink(state, timing, duration_ms, reactive_driver_seed(occurrence, 0),
                                dt_seconds, reset, gaze_config, authoritative_gaze_dir);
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

struct CharacterMouthSettings {
    // Absent selects the asymmetric default; 0 follows the track exactly.
    std::optional<std::uint32_t> smooth_ms = std::nullopt;
    double loudness_emphasis = 0.35;
};
struct CharacterMouthInput {
    VisemeWeights visemes = {};
    bool speaking = false;
    std::optional<double> rms = std::nullopt; // loudness of the Voice that owns `visemes`
};
struct CharacterMouthSample {
    // Ready to project. `PP` is the forced closure, already applied to every other viseme.
    VisemeWeights visemes = {};
    float speaking_presence = 0;
    float closure = 0;
    bool operator==(const CharacterMouthSample&) const = default;
};
struct CharacterMouthState {
    std::array<ReactiveScalarChannel, viseme_count> visemes = {};
    ReactiveScalarChannel presence = {};
    CharacterMouthSample sample = {};
};
// Open visemes share a budget of 1. Closure comes after smoothing and loudness, so a full `PP`
// leaves no opening whatever came before it.
[[nodiscard]] CharacterMouthSample
step_character_mouth(CharacterMouthState& state, const CharacterMouthSettings& settings,
                     const CharacterMouthInput& input, double dt_seconds,
                     bool gameplay_paused = false, bool reset = false, bool immediate = false);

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
