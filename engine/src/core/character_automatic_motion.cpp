#include "noveltea/core/character_automatic_motion.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace noveltea::core {
namespace {
std::optional<Vec3> normalize_gaze_dir(const std::optional<Vec3>& value)
{
    if (!value || !std::isfinite(value->x) || !std::isfinite(value->y) || !std::isfinite(value->z))
        return std::nullopt;
    const double len = std::hypot(static_cast<double>(value->x), static_cast<double>(value->y),
                                  static_cast<double>(value->z));
    if (!std::isfinite(len) || len < 1e-6)
        return std::nullopt;
    return Vec3{static_cast<float>(value->x / len), static_cast<float>(value->y / len),
                static_cast<float>(value->z / len)};
}

double gaze_angle_deg(Vec3 a, Vec3 b)
{
    const double dot = std::clamp(static_cast<double>(a.x) * b.x + static_cast<double>(a.y) * b.y +
                                      static_cast<double>(a.z) * b.z,
                                  -1.0, 1.0);
    return std::acos(dot) * (180.0 / std::numbers::pi);
}

double random_unit(CharacterBlinkSchedule& state)
{
    // SplitMix64: an occurrence-local stream, including when the seed is zero.
    auto value = (state.random_state += 0x9e3779b97f4a7c15ULL);
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
    return static_cast<double>((value ^ (value >> 31)) >> 11) * 0x1p-53;
}

void wait_for_primary(CharacterBlinkSchedule& state)
{
    state.phase = CharacterBlinkSchedule::Phase::Waiting;
    const auto& timing = state.timing;
    state.remaining_ms =
        timing.mode == CharacterBlinkMode::Interval
            ? static_cast<double>(timing.interval_ms)
            : std::lerp(static_cast<double>(timing.min_interval_ms),
                        static_cast<double>(timing.max_interval_ms), random_unit(state));
}

double nonnegative_delta(double dt) { return std::isfinite(dt) ? std::max(0.0, dt) : 0; }
} // namespace

bool valid_character_blink_timing(const CharacterBlinkTiming& timing)
{
    if (timing.mode == CharacterBlinkMode::Interval)
        return timing.interval_ms > 0 && timing.min_interval_ms == 0 &&
               timing.max_interval_ms == 0 && timing.double_blink_chance == 0;
    return timing.mode == CharacterBlinkMode::RandomRange && timing.interval_ms == 0 &&
           timing.min_interval_ms >= 100 && timing.min_interval_ms <= timing.max_interval_ms &&
           timing.max_interval_ms <= 60000 && std::isfinite(timing.double_blink_chance) &&
           timing.double_blink_chance >= 0 && timing.double_blink_chance <= 1;
}

bool valid_gaze_shift_blink_config(const GazeShiftBlinkConfig& config)
{
    return std::isfinite(config.threshold_deg) && config.threshold_deg > 0.0 &&
           config.threshold_deg <= 180.0;
}

bool trigger_character_blink(CharacterBlinkSchedule& state, const CharacterBlinkTiming& timing,
                             double duration_ms, std::uint64_t seed)
{
    if (!valid_character_blink_timing(timing) || !std::isfinite(duration_ms) || duration_ms <= 0)
        return false;
    if (!state.initialized || state.seed != seed || state.timing != timing ||
        state.duration_ms != duration_ms) {
        state = {};
        state.initialized = true;
        state.seed = state.random_state = seed;
        state.timing = timing;
        state.duration_ms = duration_ms;
        wait_for_primary(state);
    }
    using Phase = CharacterBlinkSchedule::Phase;
    if (state.phase == Phase::Primary || state.phase == Phase::Secondary)
        return true;
    state.phase = Phase::Primary;
    state.remaining_ms = duration_ms;
    state.double_blink = false;
    return true;
}

CharacterBlinkSample step_character_blink(CharacterBlinkSchedule& state,
                                          const CharacterBlinkTiming& timing, double duration_ms,
                                          std::uint64_t seed, double dt, bool reset,
                                          const GazeShiftBlinkConfig& gaze_config,
                                          const std::optional<Vec3>& authoritative_gaze_dir)
{
    if (reset || !valid_character_blink_timing(timing) ||
        !valid_gaze_shift_blink_config(gaze_config) || !std::isfinite(duration_ms) ||
        duration_ms <= 0) {
        state = {};
        return {};
    }
    const auto dir =
        gaze_config.enabled ? normalize_gaze_dir(authoritative_gaze_dir) : std::nullopt;
    if (!state.initialized || state.seed != seed || state.timing != timing ||
        state.duration_ms != duration_ms || state.gaze_config != gaze_config) {
        state = {};
        state.initialized = true;
        state.seed = state.random_state = seed;
        state.timing = timing;
        state.duration_ms = duration_ms;
        state.gaze_config = gaze_config;
        state.gaze_reference_dir = dir;
        wait_for_primary(state);
    }
    // Automatic motion is disposable: bound elapsed time after an extreme host hitch.
    const auto step_ms = std::min(nonnegative_delta(dt), 60.0) * 1000;
    auto remaining = step_ms;
    using Phase = CharacterBlinkSchedule::Phase;
    while (remaining >= state.remaining_ms) {
        remaining -= state.remaining_ms;
        switch (state.phase) {
        case Phase::Waiting:
            state.phase = Phase::Primary;
            state.remaining_ms = duration_ms;
            state.double_blink = timing.mode == CharacterBlinkMode::RandomRange &&
                                 random_unit(state) < timing.double_blink_chance;
            break;
        case Phase::Primary:
            if (state.double_blink) {
                state.phase = Phase::SecondaryGap;
                state.remaining_ms = 140;
            } else {
                wait_for_primary(state);
            }
            break;
        case Phase::SecondaryGap:
            state.phase = Phase::Secondary;
            state.remaining_ms = duration_ms;
            break;
        case Phase::Secondary:
            wait_for_primary(state);
            break;
        }
    }
    state.remaining_ms -= remaining;
    if (gaze_config.enabled) {
        state.gaze_cooldown_remaining_ms =
            std::max(0.0, state.gaze_cooldown_remaining_ms - step_ms);
        if (dir) {
            if (!state.gaze_reference_dir) {
                state.gaze_reference_dir = dir;
            } else if (state.gaze_cooldown_remaining_ms <= 0.0 &&
                       gaze_angle_deg(*dir, *state.gaze_reference_dir) >=
                           gaze_config.threshold_deg) {
                state.gaze_reference_dir = dir;
                state.gaze_cooldown_remaining_ms = static_cast<double>(gaze_config.cooldown_ms);
                if (state.phase == Phase::Waiting || state.phase == Phase::SecondaryGap) {
                    state.phase = Phase::Primary;
                    state.remaining_ms = duration_ms;
                    state.double_blink = false;
                }
            }
        }
    }
    if (state.phase == Phase::Primary || state.phase == Phase::Secondary)
        return {true, duration_ms - state.remaining_ms};
    return {};
}

double character_blink_weight(CharacterBlinkSample sample, double close_ms, double hold_ms,
                              double open_ms)
{
    if (!sample.active)
        return 0;
    const auto elapsed = sample.elapsed_ms;
    if (elapsed < close_ms)
        return std::clamp(elapsed / close_ms, 0.0, 1.0);
    if (elapsed < close_ms + hold_ms)
        return 1;
    return open_ms > 0 ? std::clamp(1 - (elapsed - close_ms - hold_ms) / open_ms, 0.0, 1.0) : 0;
}

double compose_character_blink_morph(double underlying, double blink_weight)
{
    return std::clamp(std::max(underlying, blink_weight), 0.0, 1.0);
}

double step_character_speech_morph(CharacterSpeechMorphState& state,
                                   const CharacterSpeechMorphSettings& settings,
                                   SpeechSignalSample signal, bool actor_speaking, double dt,
                                   bool gameplay_paused, bool reset)
{
    if (reset || signal.hard_reset) {
        state = {};
        return 0;
    }
    if (gameplay_paused)
        return state.envelope;
    const auto activity = settings.sync_mode == SpeechSyncMode::Always
                              ? (actor_speaking ? 1.0 : 0.0)
                              : resolve_speech_activity(settings.sync_mode, signal);
    state.envelope =
        smooth_speech_envelope(state.envelope, activity, settings.gain, settings.attack_ms,
                               settings.release_ms, nonnegative_delta(dt));
    return state.envelope;
}

double sample_character_vrm_speech(CharacterSpeechMorphState& state, SpeechSyncMode mode,
                                   SpeechSignalSample signal, bool actor_speaking,
                                   bool gameplay_paused, bool reset)
{
    if (reset || signal.hard_reset)
        state = {};
    else if (!gameplay_paused)
        state.envelope = mode == SpeechSyncMode::Always ? (actor_speaking ? 1.0 : 0.0)
                                                        : resolve_speech_activity(mode, signal);
    return state.envelope;
}

void apply_character_speech_morphs(std::map<std::string, double>& weights,
                                   const std::map<std::string, double>& amplitudes, double envelope)
{
    for (const auto& [key, amplitude] : amplitudes)
        weights[key] = std::clamp(amplitude * envelope, 0.0, 1.0);
}

bool step_character_speech_clip(CharacterSpeechClipState& state, SpeechSyncMode mode,
                                double voice_threshold, SpeechSignalSample signal,
                                bool actor_speaking, double dt, bool gameplay_paused, bool reset)
{
    if (reset || signal.hard_reset) {
        state = {};
        return false;
    }
    const auto was_speaking = state.gate.speaking;
    const auto active = step_speech_speaking(state.gate, mode, voice_threshold, signal,
                                             actor_speaking, dt, gameplay_paused, false);
    if (!active || !was_speaking)
        state.elapsed_seconds = 0;
    else if (!gameplay_paused)
        state.elapsed_seconds += nonnegative_delta(dt);
    return active;
}
} // namespace noveltea::core
