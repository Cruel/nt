#include "noveltea/core/reactive_driver.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace noveltea::core {
namespace {
using Components = std::array<double, 3>;

Components components(const ReactiveValue& value)
{
    if (const auto* scalar = std::get_if<double>(&value))
        return {*scalar, 0, 0};
    const auto vector = std::get<Vec3>(value);
    return {vector.x, vector.y, vector.z};
}

bool positive(double value) { return std::isfinite(value) && value > 0; }

bool finite_value(const ReactiveValue& value, bool scalar, bool nonnegative = false)
{
    return scalar == std::holds_alternative<double>(value) &&
           std::ranges::all_of(components(value), [&](double v) {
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

void spring_step(double& displacement, double& velocity, double stiffness, double damping,
                 double dt)
{
    const auto omega = std::sqrt(stiffness);
    const auto a = damping * omega;
    if (!std::isfinite(a)) {
        displacement = velocity = 0;
        return;
    }
    const auto x = displacement;
    const auto v = velocity;
    if (std::abs(damping - 1) < 1e-6) {
        const auto decay = std::exp(-omega * dt);
        const auto b = v + omega * x;
        displacement = (x + b * dt) * decay;
        velocity = (v - omega * b * dt) * decay;
    } else if (damping < 1) {
        const auto frequency = omega * std::sqrt(1 - damping * damping);
        const auto c = std::cos(frequency * dt);
        const auto s = std::sin(frequency * dt) / frequency;
        const auto decay = std::exp(-a * dt);
        displacement = decay * (x * c + (v + a * x) * s);
        velocity = decay * (v * c - (a * v + stiffness * x) * s);
    } else {
        const auto b = omega * std::sqrt(damping - 1) * std::sqrt(damping + 1);
        const auto slow = -stiffness / (a + b);
        const auto fast = -(a + b);
        const auto c = (v - fast * x) / (slow - fast);
        const auto d = x - c;
        displacement = c * std::exp(slow * dt) + d * std::exp(fast * dt);
        velocity = c * slow * std::exp(slow * dt) + d * fast * std::exp(fast * dt);
    }
}
} // namespace

bool valid_reactive_driver(const ReactiveDriver& driver)
{
    const bool scalar = driver.property == ReactiveProperty::MaterialParameter;
    if (driver.property > ReactiveProperty::MaterialParameter ||
        (scalar ? driver.parameter.empty() : !driver.parameter.empty()) ||
        (driver.clock != LayoutClockDomain::Gameplay &&
         driver.clock != LayoutClockDomain::UnscaledPresentation))
        return false;
    return std::visit(
        [&](const auto& filter) {
            using T = std::decay_t<decltype(filter)>;
            if constexpr (std::is_same_v<T, PointerParallax>)
                return finite_value(filter.axis_scale, scalar) && positive(filter.max_offset) &&
                       std::isfinite(filter.smooth_time_ms) && filter.smooth_time_ms >= 0;
            else if constexpr (std::is_same_v<T, ReactiveSpring>)
                return positive(filter.stiffness) && positive(filter.damping_ratio) &&
                       positive(filter.max_displacement);
            else if constexpr (std::is_same_v<T, ReactiveSmoothDamp>)
                return positive(filter.smooth_time_ms) &&
                       (!filter.max_speed || positive(*filter.max_speed));
            else
                return positive(filter.frequency_hz) &&
                       finite_value(filter.amplitude, scalar, true);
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
                                   std::uint64_t seed, bool static_scrub)
{
    const bool scalar = driver.property == ReactiveProperty::MaterialParameter;
    const ReactiveValue neutral = scalar ? ReactiveValue{0.0} : ReactiveValue{Vec3{}};
    if (static_scrub || !valid_reactive_driver(driver) || !finite_value(target, scalar)) {
        state = {};
        return neutral;
    }
    const auto base = components(target);
    const auto* parallax = std::get_if<PointerParallax>(&driver.filter);
    const bool follows = !parallax && !std::holds_alternative<NoiseDrift>(driver.filter);
    if (!state.initialized) {
        state = {};
        state.initialized = true;
        if (follows)
            state.value = base;
        return neutral;
    }
    dt = std::isfinite(dt) ? std::clamp(dt, 0.0, 0.1) : 0;
    Components offset{};
    if (parallax) {
        const auto normalized = [](float v) {
            return std::isfinite(v) ? std::clamp(static_cast<double>(v), -1.0, 1.0) : 0.0;
        };
        const auto axes = components(parallax->axis_scale);
        Components desired{axes[0] * normalized(pointer.x), axes[1] * normalized(pointer.y), 0};
        clamp_magnitude(desired, parallax->max_offset);
        const auto alpha = dt == 0 ? 0
                           : parallax->smooth_time_ms == 0
                               ? 1
                               : -std::expm1(-dt / (parallax->smooth_time_ms / 1000));
        for (std::size_t i = 0; i < 3; ++i)
            state.value[i] = std::lerp(state.value[i], desired[i], alpha);
        offset = state.value;
    } else if (const auto* drift = std::get_if<NoiseDrift>(&driver.filter)) {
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
            if (dt > 0)
                for (std::size_t i = 0; i < 3; ++i)
                    spring_step(offset[i], state.velocity[i], spring->stiffness,
                                spring->damping_ratio, dt);
            const auto before = offset;
            clamp_magnitude(offset, spring->max_displacement);
            if (offset != before)
                state.velocity = {};
        } else if (const auto* damp = std::get_if<ReactiveSmoothDamp>(&driver.filter)) {
            Components movement{};
            const auto alpha = dt == 0 ? 0 : -std::expm1(-dt / (damp->smooth_time_ms / 1000));
            for (std::size_t i = 0; i < 3; ++i)
                movement[i] = -offset[i] * alpha;
            if (damp->max_speed)
                clamp_magnitude(movement, *damp->max_speed * dt);
            for (std::size_t i = 0; i < 3; ++i)
                offset[i] += movement[i];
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
    if (scalar)
        return offset[0];
    return Vec3{static_cast<float>(offset[0]), static_cast<float>(offset[1]),
                static_cast<float>(offset[2])};
}
} // namespace noveltea::core
