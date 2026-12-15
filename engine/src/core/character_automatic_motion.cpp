#include "noveltea/core/character_automatic_motion.hpp"

#include <algorithm>
#include <cmath>

namespace noveltea::core {
namespace {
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

CharacterBlinkSample step_character_blink(CharacterBlinkSchedule& state,
                                          const CharacterBlinkTiming& timing, double duration_ms,
                                          std::uint64_t seed, double dt, bool reset)
{
    if (reset || !valid_character_blink_timing(timing) || !std::isfinite(duration_ms) ||
        duration_ms <= 0) {
        state = {};
        return {};
    }
    if (!state.initialized || state.seed != seed || state.timing != timing ||
        state.duration_ms != duration_ms) {
        state = {};
        state.initialized = true;
        state.seed = state.random_state = seed;
        state.timing = timing;
        state.duration_ms = duration_ms;
        wait_for_primary(state);
    }
    // Automatic motion is disposable: bound elapsed time after an extreme host hitch.
    auto remaining = std::min(nonnegative_delta(dt), 60.0) * 1000;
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
