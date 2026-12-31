#pragma once
#ifndef NOVELTEA_CORE_REACTIVE_DRIVER_HPP
#define NOVELTEA_CORE_REACTIVE_DRIVER_HPP

#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/motion_policy.hpp"
#include "noveltea/core/spatial_math.hpp"
#include "noveltea/core/speech_sync_mode.hpp"
#include "noveltea/core/stage_node_key.hpp"
#include "noveltea/core/transition_easing.hpp"
#include "noveltea/core/viseme_track.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <variant>

namespace noveltea::core {

enum class ReactiveProperty {
    Position,
    Rotation,
    Scale,
    Pivot,
    MaterialParameter,
    StageParameter
};
using ReactiveValue = std::variant<double, Vec2, Vec3>;

// Host-resolved sample for one speaker (or the global aggregate), never persisted.
struct SpeechSignalSample {
    bool voice_active = false;
    double voice_rms = 0;
    double text_activity = 0;
    bool hard_reset = false;
};

// The latest started eligible Voice of one speaker. Without `visemes` its recording has no Viseme
// Track or its position is unknown for now.
struct SpeechVoiceSample {
    std::optional<double> rms = std::nullopt;
    std::optional<VisemeWeights> visemes = std::nullopt;
};

// One disposable host-frame snapshot. The null speaker selects the global
// maximum; a named speaker never inherits unattributed or other-speaker data.
struct SpeechSignalFrame {
    SpeechSignalSample any = {};
    std::map<CharacterId, SpeechSignalSample> speakers = {};
    // Only for speakers that a Stage shows as a talking Model.
    std::map<CharacterId, SpeechVoiceSample> voices = {};
    bool reset_all = false;

    void include_voice(const std::optional<CharacterId>& speaker, double rms);
    void include_text(const std::optional<CharacterId>& speaker, double activity);
    void reset_speaker(const std::optional<CharacterId>& speaker);
    [[nodiscard]] SpeechSignalSample
    sample(const std::optional<CharacterId>& speaker = {}) const noexcept;
};

struct SpeechSpeakingState {
    double hangover_seconds = 0;
    bool speaking = false;
};

[[nodiscard]] double resolve_speech_activity(SpeechSyncMode mode, SpeechSignalSample signal);
[[nodiscard]] double smooth_speech_envelope(double envelope, double activity, double gain,
                                            double attack_ms, double release_ms, double dt);
[[nodiscard]] bool step_speech_speaking(SpeechSpeakingState& state, SpeechSyncMode mode,
                                        double voice_threshold, SpeechSignalSample signal,
                                        bool actor_speaking, double dt_seconds,
                                        bool gameplay_paused, bool static_scrub);

struct PointerParallax {
    ReactiveValue axis_scale;
    double max_offset;
    double smooth_time_ms = 0;
    bool operator==(const PointerParallax&) const = default;
};
struct SpatialImpulse {
    std::array<float, 4> position{};
    std::array<float, 4> direction{};
    bool operator==(const SpatialImpulse&) const = default;
};
[[nodiscard]] bool valid_spatial_impulse(const SpatialImpulse& impulse) noexcept;

struct ReactiveSpringKick {
    ReactiveProperty property;
    std::string parameter;
    ReactiveValue impulse;
    std::optional<std::size_t> driver_index = std::nullopt;
    bool operator==(const ReactiveSpringKick&) const = default;
};
using StageImpulse = std::variant<SpatialImpulse, ReactiveSpringKick>;

struct PointerBrush {
    std::optional<Rect> interaction_bounds = std::nullopt;
    float radius = 0.08f;
    float strength = 0.05f;
    bool operator==(const PointerBrush&) const = default;
};

[[nodiscard]] bool valid_pointer_brush(const PointerBrush& brush) noexcept;

struct LocalPointerSample {
    std::array<float, 4> position{};
    std::array<float, 4> state{};
    bool operator==(const LocalPointerSample&) const = default;
};

struct ReactiveSpring {
    double stiffness, damping_ratio, max_displacement;
    std::optional<PointerBrush> pointer_brush = std::nullopt;
    bool operator==(const ReactiveSpring&) const = default;
};
struct ReactiveSmoothDamp {
    double smooth_time_ms;
    std::optional<double> max_speed;
    bool operator==(const ReactiveSmoothDamp&) const = default;
};
struct NoiseDrift {
    double frequency_hz;
    ReactiveValue amplitude;
    bool operator==(const NoiseDrift&) const = default;
};
struct SpeechReactive {
    SpeechSyncMode source = SpeechSyncMode::Auto;
    std::optional<CharacterId> speaker;
    double threshold = .03;
    double gain = 1;
    double attack_ms = 35;
    double release_ms = 140;
    ReactiveValue amplitude = Vec3{};
    bool operator==(const SpeechReactive&) const = default;
};
struct ReactiveDriver {
    ReactiveProperty property;
    std::string parameter;
    LayoutClockDomain clock = LayoutClockDomain::Gameplay;
    std::variant<PointerParallax, ReactiveSpring, ReactiveSmoothDamp, NoiseDrift, SpeechReactive>
        filter;
    bool operator==(const ReactiveDriver&) const = default;
};

// Only realization owns instances of this state. It has no save or semantic codec.
struct ReactiveFilterState {
    bool initialized = false;
    std::array<double, 3> value{}, velocity{};
    double elapsed = 0;
};

[[nodiscard]] std::optional<ReactiveProperty> reactive_property(std::string_view property);
[[nodiscard]] bool valid_spring_kick(const ReactiveSpringKick& kick);
[[nodiscard]] bool matches_spring_kick(const ReactiveDriver& driver, std::size_t index,
                                       const ReactiveSpringKick& kick);
void kick_reactive_spring(const ReactiveDriver& driver, ReactiveFilterState& state,
                          const ReactiveValue& impulse);

[[nodiscard]] bool valid_reactive_driver(const ReactiveDriver& driver);
[[nodiscard]] std::uint64_t reactive_driver_seed(const StageNodeKey& key, std::size_t index);
// Returns a visual offset relative to the supplied pre-driver channel value.
// Scrubbing is exactly neutral and clears the filter for the next live sample.
[[nodiscard]] ReactiveValue
step_reactive_driver(const ReactiveDriver& driver, ReactiveFilterState& state,
                     const ReactiveValue& target, Vec2 normalized_pointer, double dt_seconds,
                     std::uint64_t seed, bool static_scrub = false, SpeechSignalSample speech = {});

// Strictly disposable Twink reactive primitives for expression and gaze/IK smoothing.
struct ReactiveScalarChannel {
    float value = 0;
    float velocity = 0;
    bool operator==(const ReactiveScalarChannel&) const = default;
};
struct ReactiveVec4Channel {
    std::array<double, 4> value{};
    std::array<double, 4> velocity{};
    bool operator==(const ReactiveVec4Channel&) const = default;
};
struct ReactiveQuatChannel {
    Quaternion value{};
    std::array<float, 4> velocity{};
    bool operator==(const ReactiveQuatChannel&) const = default;
};

[[nodiscard]] double ease_twink_transition(compiled::TransitionEasing easing, double t) noexcept;
// Each step returns true once settled within tolerance (snapping velocity to zero).
[[nodiscard]] bool step_smooth_damp_scalar(ReactiveScalarChannel& state, float target,
                                           double smooth_time_ms, double dt_seconds) noexcept;
[[nodiscard]] bool step_spring_scalar(ReactiveScalarChannel& state, float target, double stiffness,
                                      double damping_ratio, double dt_seconds) noexcept;
[[nodiscard]] bool step_smooth_damp_vec4(ReactiveVec4Channel& state,
                                         const std::array<double, 4>& target, double smooth_time_ms,
                                         double dt_seconds) noexcept;
[[nodiscard]] bool step_spring_vec4(ReactiveVec4Channel& state, const std::array<double, 4>& target,
                                    double stiffness, double damping_ratio,
                                    double dt_seconds) noexcept;
[[nodiscard]] bool step_smooth_damp_quaternion(ReactiveQuatChannel& state, Quaternion target,
                                               double smooth_time_ms, double dt_seconds) noexcept;

} // namespace noveltea::core

#endif // NOVELTEA_CORE_REACTIVE_DRIVER_HPP
