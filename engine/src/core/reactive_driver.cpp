#include "noveltea/core/reactive_driver.hpp"

#include "noveltea/core/stage_parameter.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <twink/math/easing.hpp>
#include <twink/math/reactive.hpp>

namespace noveltea::core {
namespace {
using Components = std::array<double, 3>;

Components components(const ReactiveValue& value)
{
    if (const auto* scalar = std::get_if<double>(&value))
        return {*scalar, 0, 0};
    if (const auto* pair = std::get_if<Vec2>(&value))
        return {pair->x, pair->y, 0};
    const auto vector = std::get<Vec3>(value);
    return {vector.x, vector.y, vector.z};
}

std::size_t reactive_arity(const ReactiveDriver& driver) noexcept
{
    if (driver.property == ReactiveProperty::MaterialParameter)
        return driver.parameter.empty() ? 0 : 1;
    if (driver.property == ReactiveProperty::StageParameter) {
        const auto* descriptor = stage_parameter_descriptor(
            driver.parameter, stage_node_registry::ParameterWriter::reactiveDriver);
        if (!descriptor)
            return 0;
        return descriptor->type == stage_node_registry::ParameterType::number ? 1 : 2;
    }
    if (driver.property <= ReactiveProperty::Pivot && driver.parameter.empty())
        return 3;
    return 0;
}

bool positive(double value) { return std::isfinite(value) && value > 0; }

double unit_activity(double value)
{
    return std::isfinite(value) ? std::clamp(value, 0.0, 1.0) : 0;
}

bool finite_value(const ReactiveValue& value, std::size_t arity, bool nonnegative = false)
{
    const bool matches = (arity == 1 && std::holds_alternative<double>(value)) ||
                         (arity == 2 && std::holds_alternative<Vec2>(value)) ||
                         (arity == 3 && std::holds_alternative<Vec3>(value));
    return matches && std::ranges::all_of(components(value), [&](double v) {
               return std::isfinite(v) && (!nonnegative || v >= 0);
           });
}

void clamp_magnitude(Components& value, double maximum)
{
    const auto length = std::hypot(value[0], value[1], value[2]);
    if (length > maximum)
        for (auto& v : value)
            v *= maximum / length;
}

std::uint64_t mix(std::uint64_t value)
{
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
    return value ^ (value >> 31);
}

double noise(std::uint64_t seed, double phase)
{
    // Wrap the lattice rather than casting an unbounded elapsed time to integer.
    phase = std::fmod(phase, 4294967296.0);
    const auto cell = static_cast<std::uint64_t>(phase);
    const auto fraction = phase - static_cast<double>(cell);
    const auto sample = [&](std::uint64_t n) {
        return static_cast<double>(mix(seed ^ n) >> 11) * 0x1p-52 - 1;
    };
    return std::lerp(sample(cell), sample((cell + 1) & 0xffffffffULL),
                     fraction * fraction * (3 - 2 * fraction));
}

bool damp_towards(Components& value, const Components& target, double time_ms, twink::Time delta,
                  std::optional<double> max_speed = {})
{
    if (delta == twink::Time::zero())
        return true;
    const auto seconds = time_ms / 1000;
    // Zero parallax smoothing (or an underflowed time constant) is immediate,
    // but still subject to any application displacement budget.
    auto solver =
        twink::DampedValue<Components>::from_time_constant(value, seconds == 0 ? 1.0 : seconds);
    if (!solver || !(seconds == 0 ? solver.value().replace_value(target)
                                  : solver.value().update(target, delta)))
        return false;
    if (max_speed) {
        Components movement{};
        for (std::size_t i = 0; i < movement.size(); ++i)
            movement[i] = solver.value().value()[i] - value[i];
        const auto before = movement;
        clamp_magnitude(movement, *max_speed * delta.to_seconds());
        if (movement != before) {
            for (std::size_t i = 0; i < movement.size(); ++i)
                movement[i] += value[i];
            if (!solver.value().replace_value(movement))
                return false;
        }
    }
    value = solver.value().value();
    return true;
}

bool spring_towards_neutral(Components& offset, Components& velocity, const ReactiveSpring& filter,
                            twink::Time delta)
{
    if (delta == twink::Time::zero())
        return true;
    // Match the legacy near-critical band rather than changing authored spring response.
    const auto ratio = std::abs(filter.damping_ratio - 1) < 1e-6 ? 1.0 : filter.damping_ratio;
    // Preserve the old neutral fallback for an unrepresentable decay coefficient.
    if (!std::isfinite(filter.damping_ratio * std::sqrt(filter.stiffness))) {
        offset = velocity = {};
        return true;
    }
    auto solver = twink::Spring<Components>::from_stiffness(offset, filter.stiffness, ratio);
    if (!solver || !solver.value().replace_state({offset, velocity}) ||
        !solver.value().update({}, delta))
        return false;
    offset = solver.value().value();
    velocity = solver.value().velocity();
    return true;
}
} // namespace

double resolve_speech_activity(SpeechSyncMode mode, SpeechSignalSample signal)
{
    if (signal.hard_reset)
        return 0;
    if (mode == SpeechSyncMode::Voice || (mode == SpeechSyncMode::Auto && signal.voice_active))
        return signal.voice_active ? unit_activity(signal.voice_rms) : 0;
    if (mode == SpeechSyncMode::Text || mode == SpeechSyncMode::Auto)
        return unit_activity(signal.text_activity);
    return 0;
}

double smooth_speech_envelope(double envelope, double activity, double gain, double attack_ms,
                              double release_ms, double dt)
{
    if (!std::isfinite(dt) || dt <= 0)
        return envelope;
    const auto desired = std::clamp(activity * gain, 0.0, 1.0);
    const auto time_ms = desired > envelope ? attack_ms : release_ms;
    return time_ms == 0 ? desired : std::lerp(envelope, desired, -std::expm1(-dt * 1000 / time_ms));
}

void SpeechSignalFrame::include_voice(const std::optional<CharacterId>& speaker, double rms)
{
    const auto include = [rms](SpeechSignalSample& signal) {
        signal.voice_active = true;
        signal.voice_rms = std::max(signal.voice_rms, unit_activity(rms));
    };
    include(any);
    if (speaker)
        include(speakers[*speaker]);
}

void SpeechSignalFrame::include_text(const std::optional<CharacterId>& speaker, double activity)
{
    const auto include = [activity](SpeechSignalSample& signal) {
        signal.text_activity = std::max(signal.text_activity, unit_activity(activity));
    };
    include(any);
    if (speaker)
        include(speakers[*speaker]);
}

void SpeechSignalFrame::reset_speaker(const std::optional<CharacterId>& speaker)
{
    any.hard_reset = true;
    if (speaker)
        speakers[*speaker].hard_reset = true;
}

SpeechSignalSample
SpeechSignalFrame::sample(const std::optional<CharacterId>& speaker) const noexcept
{
    auto signal = any;
    if (speaker) {
        const auto found = speakers.find(*speaker);
        signal = found == speakers.end() ? SpeechSignalSample{} : found->second;
    }
    signal.hard_reset |= reset_all;
    return signal;
}

bool step_speech_speaking(SpeechSpeakingState& state, SpeechSyncMode mode, double voice_threshold,
                          SpeechSignalSample signal, bool actor_speaking, double dt,
                          bool gameplay_paused, bool static_scrub)
{
    if (static_scrub) {
        state = {};
        return false;
    }
    if (mode == SpeechSyncMode::Always) {
        state = {0, actor_speaking};
        return state.speaking;
    }
    if (signal.hard_reset) {
        state = {};
        return false;
    }
    if (gameplay_paused)
        return state.speaking;
    const auto activity = resolve_speech_activity(mode, signal);
    const bool voice =
        signal.voice_active && (mode == SpeechSyncMode::Auto || mode == SpeechSyncMode::Voice);
    if (!voice) {
        state = {0, activity > 0};
    } else if (activity >= voice_threshold) {
        state = {.12, true};
    } else {
        state.hangover_seconds =
            std::max(0.0, state.hangover_seconds - (std::isfinite(dt) ? std::max(0.0, dt) : 0));
        state.speaking = state.hangover_seconds > 0;
    }
    return state.speaking;
}

bool valid_spatial_impulse(const SpatialImpulse& impulse) noexcept
{
    const auto [u, v, radius, strength] = impulse.position;
    return u >= 0.f && u <= 1.f && v >= 0.f && v <= 1.f && radius > 0.f && radius <= 1.f &&
           std::isfinite(strength) && std::abs(strength) <= 1.f &&
           std::ranges::all_of(impulse.direction, [](float value) { return std::isfinite(value); });
}

std::optional<ReactiveProperty> reactive_property(std::string_view property)
{
    using P = ReactiveProperty;
    constexpr std::pair<std::string_view, P> names[] = {{"position", P::Position},
                                                        {"rotationDeg", P::Rotation},
                                                        {"scale", P::Scale},
                                                        {"pivot", P::Pivot},
                                                        {"materialParameter", P::MaterialParameter},
                                                        {"stageParameter", P::StageParameter}};
    for (const auto& [name, value] : names)
        if (property == name)
            return value;
    return std::nullopt;
}

bool valid_spring_kick(const ReactiveSpringKick& kick)
{
    const bool parameterized = kick.property == ReactiveProperty::MaterialParameter ||
                               kick.property == ReactiveProperty::StageParameter;
    const auto arity = reactive_arity(
        {kick.property, kick.parameter, LayoutClockDomain::Gameplay, ReactiveSpring{1, 1, 1}});
    return arity > 0 && parameterized == !kick.parameter.empty() &&
           finite_value(kick.impulse, arity) && (!kick.driver_index || *kick.driver_index < 64);
}

bool matches_spring_kick(const ReactiveDriver& driver, std::size_t index,
                         const ReactiveSpringKick& kick)
{
    return std::holds_alternative<ReactiveSpring>(driver.filter) &&
           driver.property == kick.property && driver.parameter == kick.parameter &&
           (!kick.driver_index || index == *kick.driver_index);
}

void kick_reactive_spring(const ReactiveDriver& driver, ReactiveFilterState& state,
                          const ReactiveValue& impulse)
{
    const auto* spring = std::get_if<ReactiveSpring>(&driver.filter);
    const auto arity = reactive_arity(driver);
    if (!spring || arity == 0 || !finite_value(impulse, arity))
        return;
    const double limit =
        std::min(1e6, spring->max_displacement * std::max(1.0, std::sqrt(spring->stiffness)));
    const auto delta = components(impulse);
    for (std::size_t i = 0; i < arity; ++i)
        state.velocity[i] = std::clamp(state.velocity[i] + delta[i], -limit, limit);
}

bool valid_pointer_brush(const PointerBrush& brush) noexcept
{
    const auto& bounds = brush.interaction_bounds;
    return std::isfinite(brush.strength) && std::abs(brush.strength) <= 1.0f &&
           brush.radius > 0.f && brush.radius <= 1.f &&
           (!bounds ||
            (std::isfinite(bounds->x) && std::isfinite(bounds->y) && std::isfinite(bounds->width) &&
             std::isfinite(bounds->height) && bounds->width > 0.f && bounds->height > 0.f));
}

bool valid_reactive_driver(const ReactiveDriver& driver)
{
    const auto arity = reactive_arity(driver);
    if (arity == 0 || (driver.clock != LayoutClockDomain::Gameplay &&
                       driver.clock != LayoutClockDomain::UnscaledPresentation))
        return false;
    return std::visit(
        [&](const auto& filter) {
            using T = std::decay_t<decltype(filter)>;
            if constexpr (std::is_same_v<T, PointerParallax>)
                return finite_value(filter.axis_scale, arity) && positive(filter.max_offset) &&
                       std::isfinite(filter.smooth_time_ms) && filter.smooth_time_ms >= 0;
            else if constexpr (std::is_same_v<T, ReactiveSpring>)
                return positive(filter.stiffness) && positive(filter.damping_ratio) &&
                       positive(filter.max_displacement) &&
                       (!filter.pointer_brush || valid_pointer_brush(*filter.pointer_brush));
            else if constexpr (std::is_same_v<T, ReactiveSmoothDamp>)
                return positive(filter.smooth_time_ms) &&
                       (!filter.max_speed || positive(*filter.max_speed));
            else if constexpr (std::is_same_v<T, NoiseDrift>)
                return positive(filter.frequency_hz) && finite_value(filter.amplitude, arity, true);
            else
                return (filter.source == SpeechSyncMode::Auto ||
                        filter.source == SpeechSyncMode::Voice ||
                        filter.source == SpeechSyncMode::Text) &&
                       std::isfinite(filter.threshold) && filter.threshold >= 0 &&
                       filter.threshold <= .95 && positive(filter.gain) && filter.gain <= 16 &&
                       std::isfinite(filter.attack_ms) && filter.attack_ms >= 0 &&
                       filter.attack_ms <= 1000 && std::isfinite(filter.release_ms) &&
                       filter.release_ms >= 0 && filter.release_ms <= 2000 &&
                       finite_value(filter.amplitude, arity);
        },
        driver.filter);
}

std::uint64_t reactive_driver_seed(const StageNodeKey& key, std::size_t index)
{
    std::uint64_t hash = 0xcbf29ce484222325ULL;
    const auto byte = [&](unsigned char value) { hash = (hash ^ value) * 0x100000001b3ULL; };
    const auto number = [&](std::uint64_t value) {
        for (unsigned i = 0; i < 8; ++i)
            byte(static_cast<unsigned char>(value >> (i * 8)));
    };
    const auto string = [&](std::string_view value) {
        number(value.size());
        for (unsigned char c : value)
            byte(c);
    };
    const auto path = [&](const StageNodePath& nodes) {
        number(nodes.size());
        for (const auto& node : nodes)
            string(node.text());
    };
    number(key.mount.owner.index());
    std::visit(
        [&](const auto& owner) {
            if constexpr (requires { owner.scene; }) {
                number(owner.invocation.number());
                string(owner.scene.text());
            } else if constexpr (requires { owner.dialogue; }) {
                number(owner.invocation.number());
                string(owner.dialogue.text());
            } else if constexpr (requires { owner.room; }) {
                if constexpr (requires { owner.visit; })
                    number(owner.visit.number());
                string(owner.room.text());
            } else if constexpr (requires { owner.session; })
                number(owner.session.number());
            else if constexpr (requires { owner.stage; })
                string(owner.stage.text());
            else
                number(owner.scope.number());
        },
        key.mount.owner);
    string(key.mount.slot.text());
    number(key.address.composition_instances.size());
    for (const auto& instance : key.address.composition_instances)
        path(instance);
    path(key.address.terminal);
    number(index);
    return mix(hash);
}

ReactiveValue step_reactive_driver(const ReactiveDriver& driver, ReactiveFilterState& state,
                                   const ReactiveValue& target, Vec2 pointer, double dt,
                                   std::uint64_t seed, bool static_scrub, SpeechSignalSample speech)
{
    const auto arity = reactive_arity(driver);
    const ReactiveValue neutral = arity == 1   ? ReactiveValue{0.0}
                                  : arity == 2 ? ReactiveValue{Vec2{}}
                                               : ReactiveValue{Vec3{}};
    if (static_scrub || arity == 0 || !valid_reactive_driver(driver) ||
        !finite_value(target, arity)) {
        state = {};
        return neutral;
    }
    const auto base = components(target);
    const auto* parallax = std::get_if<PointerParallax>(&driver.filter);
    const auto* reactive = std::get_if<SpeechReactive>(&driver.filter);
    if (reactive && speech.hard_reset) {
        state = {};
        return neutral;
    }
    const bool follows =
        !parallax && !reactive && !std::holds_alternative<NoiseDrift>(driver.filter);
    if (!state.initialized) {
        const auto velocity = state.velocity;
        state = {};
        state.velocity = velocity;
        state.initialized = true;
        if (follows)
            state.value = base;
        if (!reactive && state.velocity == Components{})
            return neutral;
    }
    dt = std::isfinite(dt) ? std::clamp(dt, 0.0, 0.1) : 0;
    const auto delta = twink::Time::from_seconds(dt);
    if (!delta) {
        state = {};
        return neutral;
    }
    Components offset{};
    if (reactive) {
        const auto activity = resolve_speech_activity(reactive->source, speech);
        auto& envelope = state.value[0];
        envelope = smooth_speech_envelope(
            envelope, (activity - reactive->threshold) / (1 - reactive->threshold), reactive->gain,
            reactive->attack_ms, reactive->release_ms, dt);
        const auto amplitude = components(reactive->amplitude);
        for (std::size_t i = 0; i < offset.size(); ++i)
            offset[i] = envelope * amplitude[i];
    } else if (parallax) {
        const auto normalized = [](float v) {
            return std::isfinite(v) ? std::clamp(static_cast<double>(v), -1.0, 1.0) : 0.0;
        };
        const auto axes = components(parallax->axis_scale);
        Components desired{axes[0] * normalized(pointer.x), axes[1] * normalized(pointer.y), 0};
        clamp_magnitude(desired, parallax->max_offset);
        if (!damp_towards(state.value, desired, parallax->smooth_time_ms, delta.value())) {
            state = {};
            return neutral;
        }
        offset = state.value;
    } else if (const auto* drift = std::get_if<NoiseDrift>(&driver.filter)) {
        // Noise keeps the original double-second phase, independent of solver time.
        if (dt > 0) {
            state.elapsed += dt;
            const auto amplitude = components(drift->amplitude);
            const auto phase = state.elapsed * drift->frequency_hz;
            if (std::isfinite(phase))
                for (std::size_t i = 0; i < 3; ++i)
                    state.value[i] = amplitude[i] * noise(mix(seed + i), phase) *
                                     std::min(1.0, state.elapsed / 0.1);
        }
        offset = state.value;
    } else {
        for (std::size_t i = 0; i < 3; ++i)
            offset[i] = state.value[i] - base[i];
        if (const auto* spring = std::get_if<ReactiveSpring>(&driver.filter)) {
            if (!spring_towards_neutral(offset, state.velocity, *spring, delta.value())) {
                state = {};
                return neutral;
            }
            const auto before = offset;
            clamp_magnitude(offset, spring->max_displacement);
            if (offset != before)
                state.velocity = {};
        } else if (const auto* damp = std::get_if<ReactiveSmoothDamp>(&driver.filter)) {
            if (!damp_towards(offset, {}, damp->smooth_time_ms, delta.value(), damp->max_speed)) {
                state = {};
                return neutral;
            }
        }
        for (std::size_t i = 0; i < 3; ++i)
            state.value[i] = base[i] + offset[i];
    }
    if (!std::ranges::all_of(state.velocity, [](double v) { return std::isfinite(v); }) ||
        !std::ranges::all_of(offset, [](double v) {
            return std::isfinite(v) && std::abs(v) <= std::numeric_limits<float>::max();
        })) {
        state = {};
        return neutral;
    }
    if (arity == 1)
        return offset[0];
    if (arity == 2)
        return Vec2{static_cast<float>(offset[0]), static_cast<float>(offset[1])};
    return Vec3{static_cast<float>(offset[0]), static_cast<float>(offset[1]),
                static_cast<float>(offset[2])};
}

double ease_twink_transition(compiled::TransitionEasing easing, double t) noexcept
{
    const auto clamped = std::isfinite(t) ? std::clamp(t, 0.0, 1.0) : 1.0;
    auto preset = twink::EasingPreset::Linear;
    switch (easing) {
    case compiled::TransitionEasing::Linear:
        preset = twink::EasingPreset::Linear;
        break;
    case compiled::TransitionEasing::EaseIn:
        preset = twink::EasingPreset::QuadIn;
        break;
    case compiled::TransitionEasing::EaseOut:
        preset = twink::EasingPreset::QuadOut;
        break;
    case compiled::TransitionEasing::EaseInOut:
        preset = twink::EasingPreset::QuadInOut;
        break;
    }
    return twink::ease(preset, clamped);
}

namespace {
constexpr twink::SettlingTolerance k_reactive_settling{1e-4, 1e-3};

double smooth_damp_tau_seconds(double smooth_time_ms) noexcept
{
    // Critical damping omega = 2 / smoothTime => tau = smoothTime / 2 (~59% at smoothTime).
    return std::max(1e-6, (smooth_time_ms / 1000.0) * 0.5);
}

std::array<float, 4> normalize_quat_array(Quaternion q) noexcept
{
    const float norm = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!std::isfinite(norm) || norm <= 1e-6f)
        return {0.f, 0.f, 0.f, 1.f};
    return {q.x / norm, q.y / norm, q.z / norm, q.w / norm};
}
} // namespace

bool step_smooth_damp_scalar(ReactiveScalarChannel& state, float target, double smooth_time_ms,
                             double dt_seconds) noexcept
{
    if (!std::isfinite(target))
        target = 0.f;
    if (!std::isfinite(state.value) || !std::isfinite(state.velocity) ||
        !std::isfinite(smooth_time_ms) || smooth_time_ms <= 0) {
        state = {target, 0.f};
        return true;
    }
    if (!std::isfinite(dt_seconds) || dt_seconds <= 0) {
        if (std::abs(state.value - target) <= k_reactive_settling.position &&
            std::abs(state.velocity) <= k_reactive_settling.velocity) {
            state = {target, 0.f};
            return true;
        }
        return false;
    }
    const auto delta = twink::Time::from_seconds(dt_seconds);
    auto solver = twink::SmoothDamp<float>::create(
        state.value, smooth_damp_tau_seconds(smooth_time_ms), std::nullopt, k_reactive_settling);
    if (!delta || !solver || !solver.value().replace_state({state.value, state.velocity}) ||
        !solver.value().update(target, delta.value())) {
        state = {target, 0.f};
        return true;
    }
    state = {solver.value().value(), solver.value().velocity()};
    return std::abs(state.value - target) <= k_reactive_settling.position &&
           std::abs(state.velocity) <= k_reactive_settling.velocity;
}

bool step_spring_scalar(ReactiveScalarChannel& state, float target, double stiffness,
                        double damping_ratio, double dt_seconds) noexcept
{
    if (!std::isfinite(target))
        target = 0.f;
    if (!std::isfinite(state.value) || !std::isfinite(state.velocity) ||
        !std::isfinite(stiffness) || stiffness <= 0 || !std::isfinite(damping_ratio) ||
        damping_ratio <= 0) {
        state = {target, 0.f};
        return true;
    }
    if (!std::isfinite(dt_seconds) || dt_seconds <= 0) {
        if (std::abs(state.value - target) <= k_reactive_settling.position &&
            std::abs(state.velocity) <= k_reactive_settling.velocity) {
            state = {target, 0.f};
            return true;
        }
        return false;
    }
    const auto delta = twink::Time::from_seconds(dt_seconds);
    auto solver = twink::Spring<float>::from_stiffness(state.value, stiffness, damping_ratio,
                                                       k_reactive_settling);
    if (!delta || !solver || !solver.value().replace_state({state.value, state.velocity}) ||
        !solver.value().update(target, delta.value())) {
        state = {target, 0.f};
        return true;
    }
    state = {solver.value().value(), solver.value().velocity()};
    return std::abs(state.value - target) <= k_reactive_settling.position &&
           std::abs(state.velocity) <= k_reactive_settling.velocity;
}

bool step_smooth_damp_vec4(ReactiveVec4Channel& state, const std::array<double, 4>& target,
                           double smooth_time_ms, double dt_seconds) noexcept
{
    const auto finite4 = [](const std::array<double, 4>& v) {
        return std::ranges::all_of(v, [](double x) { return std::isfinite(x); });
    };
    if (!finite4(target)) {
        state = {};
        return true;
    }
    if (!finite4(state.value) || !finite4(state.velocity) || !std::isfinite(smooth_time_ms) ||
        smooth_time_ms <= 0) {
        state = {target, {}};
        return true;
    }
    const auto settled = [&] {
        double dist_sq = 0, vel_sq = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            const double d = state.value[i] - target[i];
            dist_sq += d * d;
            vel_sq += state.velocity[i] * state.velocity[i];
        }
        return std::sqrt(dist_sq) <= k_reactive_settling.position &&
               std::sqrt(vel_sq) <= k_reactive_settling.velocity;
    };
    if (!std::isfinite(dt_seconds) || dt_seconds <= 0) {
        if (settled()) {
            state = {target, {}};
            return true;
        }
        return false;
    }
    const auto delta = twink::Time::from_seconds(dt_seconds);
    auto solver = twink::SmoothDamp<std::array<double, 4>>::create(
        state.value, smooth_damp_tau_seconds(smooth_time_ms), std::nullopt, k_reactive_settling);
    if (!delta || !solver || !solver.value().replace_state({state.value, state.velocity}) ||
        !solver.value().update(target, delta.value())) {
        state = {target, {}};
        return true;
    }
    state = {solver.value().value(), solver.value().velocity()};
    return settled();
}

bool step_spring_vec4(ReactiveVec4Channel& state, const std::array<double, 4>& target,
                      double stiffness, double damping_ratio, double dt_seconds) noexcept
{
    const auto finite4 = [](const std::array<double, 4>& v) {
        return std::ranges::all_of(v, [](double x) { return std::isfinite(x); });
    };
    if (!finite4(target)) {
        state = {};
        return true;
    }
    if (!finite4(state.value) || !finite4(state.velocity) || !std::isfinite(stiffness) ||
        stiffness <= 0 || !std::isfinite(damping_ratio) || damping_ratio <= 0) {
        state = {target, {}};
        return true;
    }
    const auto settled = [&] {
        double dist_sq = 0, vel_sq = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            const double d = state.value[i] - target[i];
            dist_sq += d * d;
            vel_sq += state.velocity[i] * state.velocity[i];
        }
        return std::sqrt(dist_sq) <= k_reactive_settling.position &&
               std::sqrt(vel_sq) <= k_reactive_settling.velocity;
    };
    if (!std::isfinite(dt_seconds) || dt_seconds <= 0) {
        if (settled()) {
            state = {target, {}};
            return true;
        }
        return false;
    }
    const auto delta = twink::Time::from_seconds(dt_seconds);
    auto solver = twink::Spring<std::array<double, 4>>::from_stiffness(
        state.value, stiffness, damping_ratio, k_reactive_settling);
    if (!delta || !solver || !solver.value().replace_state({state.value, state.velocity}) ||
        !solver.value().update(target, delta.value())) {
        state = {target, {}};
        return true;
    }
    state = {solver.value().value(), solver.value().velocity()};
    return settled();
}

bool step_smooth_damp_quaternion(ReactiveQuatChannel& state, Quaternion target,
                                 double smooth_time_ms, double dt_seconds) noexcept
{
    auto q_target = normalize_quat_array(target);
    auto q_base = normalize_quat_array(state.value);
    const auto finite_vel =
        std::ranges::all_of(state.velocity, [](float x) { return std::isfinite(x); });
    if (!finite_vel || !std::isfinite(smooth_time_ms) || smooth_time_ms <= 0) {
        state = {{q_target[0], q_target[1], q_target[2], q_target[3]}, {}};
        return true;
    }
    // Align target into the same hemisphere as current state for shortest-path continuity.
    const float dot_bt = q_base[0] * q_target[0] + q_base[1] * q_target[1] +
                         q_base[2] * q_target[2] + q_base[3] * q_target[3];
    if (dot_bt < 0.f)
        for (float& c : q_target)
            c = -c;
    const auto is_settled = [&](const std::array<float, 4>& q, const std::array<float, 4>& v) {
        const float d =
            q[0] * q_target[0] + q[1] * q_target[1] + q[2] * q_target[2] + q[3] * q_target[3];
        const float v_norm = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2] + v[3] * v[3]);
        return std::abs(d) >= 1.f - 1e-7f && v_norm <= 1e-3f;
    };
    if (!std::isfinite(dt_seconds) || dt_seconds <= 0) {
        if (is_settled(q_base, state.velocity)) {
            state = {{q_target[0], q_target[1], q_target[2], q_target[3]}, {}};
            return true;
        }
        state.value = {q_base[0], q_base[1], q_base[2], q_base[3]};
        return false;
    }
    const auto delta = twink::Time::from_seconds(dt_seconds);
    auto solver = twink::SmoothDamp<std::array<float, 4>>::create(
        q_base, smooth_damp_tau_seconds(smooth_time_ms), std::nullopt, k_reactive_settling);
    if (!delta || !solver || !solver.value().replace_state({q_base, state.velocity}) ||
        !solver.value().update(q_target, delta.value())) {
        state = {{q_target[0], q_target[1], q_target[2], q_target[3]}, {}};
        return true;
    }
    const auto raw = solver.value().value();
    const auto raw_vel = solver.value().velocity();
    const float norm =
        std::sqrt(raw[0] * raw[0] + raw[1] * raw[1] + raw[2] * raw[2] + raw[3] * raw[3]);
    if (!std::isfinite(norm) || norm <= 1e-6f) {
        state = {{q_target[0], q_target[1], q_target[2], q_target[3]}, {}};
        return true;
    }
    const std::array<float, 4> q{raw[0] / norm, raw[1] / norm, raw[2] / norm, raw[3] / norm};
    // Project velocity onto the tangent space of S^3: dq/dt = (dr/dt - (q . dr/dt) * q) / ||r||.
    const float radial =
        q[0] * raw_vel[0] + q[1] * raw_vel[1] + q[2] * raw_vel[2] + q[3] * raw_vel[3];
    const std::array<float, 4> vel{
        (raw_vel[0] - radial * q[0]) / norm, (raw_vel[1] - radial * q[1]) / norm,
        (raw_vel[2] - radial * q[2]) / norm, (raw_vel[3] - radial * q[3]) / norm};
    if (is_settled(q, vel)) {
        state = {{q_target[0], q_target[1], q_target[2], q_target[3]}, {}};
        return true;
    }
    state = {{q[0], q[1], q[2], q[3]}, vel};
    return false;
}
} // namespace noveltea::core
