#include "noveltea/core/motion_track.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <set>

namespace noveltea::core {
namespace {

constexpr double pi = std::numbers::pi;

float bounce_out(float t)
{
    if (t < 1.f / 2.75f)
        return 7.5625f * t * t;
    if (t < 2.f / 2.75f) {
        t -= 1.5f / 2.75f;
        return 7.5625f * t * t + .75f;
    }
    if (t < 2.5f / 2.75f) {
        t -= 2.25f / 2.75f;
        return 7.5625f * t * t + .9375f;
    }
    t -= 2.625f / 2.75f;
    return 7.5625f * t * t + .984375f;
}

float preset_easing(MotionEasingPreset preset, float t)
{
    using E = MotionEasingPreset;
    constexpr float p = std::numbers::pi_v<float>;
    constexpr float s = 1.70158f;
    switch (preset) {
    case E::Linear:
        return t;
    case E::QuadraticIn:
        return t * t;
    case E::QuadraticOut:
        return -t * (t - 2);
    case E::QuadraticInOut:
        t *= 2;
        return t < 1 ? .5f * t * t : -.5f * ((t - 1) * (t - 3) - 1);
    case E::CubicIn:
        return t * t * t;
    case E::CubicOut:
        t -= 1;
        return t * t * t + 1;
    case E::CubicInOut:
        t *= 2;
        if (t < 1)
            return .5f * t * t * t;
        t -= 2;
        return .5f * (t * t * t + 2);
    case E::QuarticIn:
        return t * t * t * t;
    case E::QuarticOut:
        t -= 1;
        return 1 - t * t * t * t;
    case E::QuarticInOut:
        t *= 2;
        if (t < 1)
            return .5f * t * t * t * t;
        t -= 2;
        return -.5f * (t * t * t * t - 2);
    case E::QuinticIn:
        return t * t * t * t * t;
    case E::QuinticOut:
        t -= 1;
        return t * t * t * t * t + 1;
    case E::QuinticInOut:
        t *= 2;
        if (t < 1)
            return .5f * t * t * t * t * t;
        t -= 2;
        return .5f * (t * t * t * t * t + 2);
    case E::SineIn:
        return 1 - std::cos(t * (p / 2));
    case E::SineOut:
        return std::sin(t * (p / 2));
    case E::SineInOut:
        return -.5f * (std::cos(p * t) - 1);
    case E::ExponentialIn:
        return t == 0 ? 0 : std::pow(2.f, 10 * (t - 1));
    case E::ExponentialOut:
        return t == 1 ? 1 : 1 - std::pow(2.f, -10 * t);
    case E::ExponentialInOut:
        if (t == 0 || t == 1)
            return t;
        t *= 2;
        return t < 1 ? .5f * std::pow(2.f, 10 * (t - 1)) : .5f * (2 - std::pow(2.f, -10 * (t - 1)));
    case E::CircularIn:
        return 1 - std::sqrt(1 - t * t);
    case E::CircularOut:
        return std::sqrt(1 - (t - 1) * (t - 1));
    case E::CircularInOut:
        t *= 2;
        if (t < 1)
            return -.5f * (std::sqrt(1 - t * t) - 1);
        t -= 2;
        return .5f * (std::sqrt(1 - t * t) + 1);
    case E::BackIn:
        return t * t * ((s + 1) * t - s);
    case E::BackOut:
        t -= 1;
        return t * t * ((s + 1) * t + s) + 1;
    case E::BackInOut: {
        constexpr float adjusted = s * 1.525f;
        t *= 2;
        if (t < 1)
            return .5f * (t * t * ((adjusted + 1) * t - adjusted));
        t -= 2;
        return .5f * (t * t * ((adjusted + 1) * t + adjusted) + 2);
    }
    case E::BounceIn:
        return 1 - bounce_out(1 - t);
    case E::BounceOut:
        return bounce_out(t);
    case E::BounceInOut:
        return t < .5f ? (1 - bounce_out(1 - t * 2)) * .5f : bounce_out(t * 2 - 1) * .5f + .5f;
    case E::ElasticIn:
        if (t == 0 || t == 1)
            return t;
        t -= 1;
        return -std::pow(2.f, 10 * t) * std::sin((t - .3f / 4) * (2 * p) / .3f);
    case E::ElasticOut:
        if (t == 0 || t == 1)
            return t;
        return std::pow(2.f, -10 * t) * std::sin((t - .3f / 4) * (2 * p) / .3f) + 1;
    case E::ElasticInOut: {
        if (t == 0 || t == 1)
            return t;
        constexpr float period = .3f * 1.5f;
        t = t * 2 - 1;
        const auto wave = std::sin((t - period / 4) * (2 * p) / period);
        return t < 0 ? -.5f * std::pow(2.f, 10 * t) * wave
                     : .5f * std::pow(2.f, -10 * t) * wave + 1;
    }
    }
    return t;
}

double bezier_component(double t, double a, double b)
{
    const double u = 1 - t;
    return 3 * u * u * t * a + 3 * u * t * t * b + t * t * t;
}

bool valid_time(std::int64_t t) { return t >= 0 && t <= max_motion_time_ms; }

bool valid_clock(LayoutClockDomain clock)
{
    return clock == LayoutClockDomain::Gameplay || clock == LayoutClockDomain::UnscaledPresentation;
}

bool finite_value(const MotionValue& value)
{
    return std::visit(
        [](const auto& v) {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, Vec3>)
                return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
            else if constexpr (std::is_same_v<T, Quaternion>)
                return local_matrix(Transform{.rotation = v}).has_value();
            else if constexpr (std::is_same_v<T, bool>)
                return true;
            else if constexpr (std::is_same_v<T, double>)
                return std::isfinite(v);
            else if constexpr (std::is_same_v<T, compiled::MaterialColorValue>)
                return std::isfinite(v.r) && std::isfinite(v.g) && std::isfinite(v.b) &&
                       std::isfinite(v.a);
            else
                return std::all_of(v.begin(), v.end(), [](double x) { return std::isfinite(x); });
        },
        value);
}

bool valid_channel_value(const MotionChannel& channel, const MotionValue& value)
{
    if ((channel.property == MotionProperty::MaterialParameter) != !channel.parameter.empty())
        return false;
    switch (channel.property) {
    case MotionProperty::Position:
    case MotionProperty::Pivot:
        return std::holds_alternative<Vec3>(value);
    case MotionProperty::Scale: {
        const auto* v = std::get_if<Vec3>(&value);
        return v && local_matrix(Transform{.scale = *v}).has_value();
    }
    case MotionProperty::Rotation:
        return std::holds_alternative<Quaternion>(value);
    case MotionProperty::Visible:
        return std::holds_alternative<bool>(value);
    case MotionProperty::Opacity:
        return std::holds_alternative<double>(value);
    case MotionProperty::MaterialParameter:
        return value.index() >= 3;
    }
    return false;
}

MotionProperty oscillation_property(MotionOscillationKind kind)
{
    return kind == MotionOscillationKind::Scale ? MotionProperty::Scale : MotionProperty::Position;
}

struct ScheduledChannel {
    MotionChannel channel;
    std::int64_t start, end;
    const MotionKeyframes* frames;
    const MotionOscillate* oscillation;
};

struct Schedule {
    std::vector<ScheduledChannel> channels;
    Diagnostics errors;
    std::size_t segments = 0, keyframes = 0;
    MotionBlend blend;

    bool fail(std::string code, std::string message)
    {
        errors.push_back({std::move(code), std::move(message)});
        return false;
    }

    bool add(ScheduledChannel channel)
    {
        if (channel.channel.target.size() > 128)
            return fail("motion.invalid_target", "Motion Track target path exceeds its limit");
        if (blend == MotionBlend::Additive && (channel.channel.property == MotionProperty::Pivot ||
                                               channel.channel.property == MotionProperty::Visible))
            return fail("motion.invalid_blend", "Pivot and visibility require replace blend");
        for (const auto& other : channels) {
            if (other.channel != channel.channel)
                continue;
            const bool overlap = channel.start < other.end && other.start < channel.end;
            const bool instant = channel.start == channel.end || other.start == other.end;
            if (overlap || (instant && channel.start <= other.end && other.start <= channel.end))
                return fail("motion.simultaneous_writers", "Overlapping Motion Track channels");
        }
        channels.push_back(std::move(channel));
        return true;
    }

    bool walk(const MotionSegment& segment, std::int64_t start, unsigned depth,
              const StageNodePath* target = nullptr, bool count = true)
    {
        if (depth > 16 || (count && ++segments > 64))
            return fail("motion.complexity_limit", "Motion segment count or nesting exceeds limit");
        if (!valid_time(segment.duration_ms) || start > max_motion_time_ms - segment.duration_ms)
            return fail("motion.invalid_duration", "Motion segment duration exceeds limit");
        const auto end = start + segment.duration_ms;
        return std::visit(
            [&](const auto& body) -> bool {
                using T = std::decay_t<decltype(body)>;
                if constexpr (std::is_same_v<T, MotionKeyframes>) {
                    if (count)
                        keyframes += body.frames.size();
                    if (keyframes > 256)
                        return fail("motion.complexity_limit",
                                    "Motion keyframe count exceeds limit");
                    if (body.frames.empty())
                        return fail("motion.invalid_keyframes",
                                    "A keyframe segment requires frames");
                    std::int64_t previous = -1;
                    for (const auto& frame : body.frames) {
                        if (frame.time_ms <= previous || frame.time_ms > segment.duration_ms ||
                            !valid_motion_easing(frame.easing) ||
                            frame.value.index() != body.frames.front().value.index())
                            return fail("motion.invalid_keyframes",
                                        "Invalid keyframe time, type or easing");
                        if (!finite_value(frame.value) ||
                            !valid_channel_value(body.channel, frame.value))
                            return fail("spatial.invalid_transform",
                                        "Invalid Motion Track channel value");
                        if (blend == MotionBlend::Additive &&
                            std::holds_alternative<compiled::MaterialColorValue>(frame.value))
                            return fail("motion.invalid_blend",
                                        "Color parameters require replace blend");
                        previous = frame.time_ms;
                    }
                    auto channel = body.channel;
                    if (target)
                        channel.target = *target;
                    return add({std::move(channel), start, end, &body, nullptr});
                } else if constexpr (std::is_same_v<T, MotionOscillate>) {
                    if (!valid_time(body.period_ms) || body.period_ms == 0 ||
                        !valid_time(body.phase_offset_ms) || !std::isfinite(body.amplitude) ||
                        !valid_clock(body.clock) ||
                        (body.space != MotionSpace::Local && body.space != MotionSpace::Viewport) ||
                        (body.kind != MotionOscillationKind::Horizontal &&
                         body.kind != MotionOscillationKind::Vertical &&
                         body.kind != MotionOscillationKind::Scale))
                        return fail("motion.invalid_oscillation", "Invalid analytic oscillation");
                    if (body.kind == MotionOscillationKind::Scale) {
                        // Validate the worst-case scale using the same float arithmetic as
                        // sampling.
                        if (std::abs(body.amplitude) >= 1)
                            return fail("motion.invalid_oscillation",
                                        "Scale oscillation must remain positive");
                        const float minimum = 1 - static_cast<float>(std::abs(body.amplitude));
                        if (!local_matrix(Transform{.scale = {minimum, minimum, 1}}))
                            return fail("motion.invalid_oscillation",
                                        "Scale oscillation must remain nondegenerate");
                    }
                    return add(
                        {{target ? *target : body.target, oscillation_property(body.kind), {}},
                         start,
                         end,
                         nullptr,
                         &body});
                } else {
                    if (body.children.empty())
                        return fail("motion.invalid_group",
                                    "A Motion Track group requires children");
                    std::int64_t offset = 0;
                    if constexpr (std::is_same_v<T, MotionStagger>) {
                        if (!valid_time(body.step_ms) || body.targets.size() > 64 ||
                            body.children.size() > 64)
                            return fail("motion.complexity_limit",
                                        "Invalid stagger step or target count");
                        if (!body.targets.empty()) {
                            if (body.children.size() != 1 || body.children.front().body.index() > 1)
                                return fail("motion.invalid_group",
                                            "Target-list stagger requires one leaf");
                            const auto& leaf = body.children.front();
                            for (std::size_t i = 0; i < body.targets.size(); ++i) {
                                if (offset > segment.duration_ms ||
                                    leaf.duration_ms > segment.duration_ms - offset)
                                    return fail("motion.invalid_duration",
                                                "Stagger exceeds group duration");
                                if (!walk(leaf, start + offset, depth + 1, &body.targets[i],
                                          i == 0))
                                    return false;
                                offset += body.step_ms;
                            }
                            return true;
                        }
                    }
                    for (const auto& child : body.children) {
                        if (offset > segment.duration_ms ||
                            child.duration_ms > segment.duration_ms - offset)
                            return fail("motion.invalid_duration", "Child exceeds group duration");
                        if (!walk(child, start + offset, depth + 1))
                            return false;
                        if constexpr (std::is_same_v<T, MotionSequence>)
                            offset += child.duration_ms;
                        else if constexpr (std::is_same_v<T, MotionStagger>)
                            offset += body.step_ms;
                    }
                    return true;
                }
            },
            segment.body);
    }
};

Schedule schedule_track(const MotionTrack& track)
{
    Schedule schedule{.channels = {}, .errors = {}, .blend = track.blend};
    if (!valid_time(track.duration_ms) ||
        (track.loop != MotionTrackLoop::Once && track.loop != MotionTrackLoop::Loop &&
         track.loop != MotionTrackLoop::PingPong) ||
        (track.loop != MotionTrackLoop::Once && track.duration_ms == 0) ||
        (track.blend != MotionBlend::Replace && track.blend != MotionBlend::Additive) ||
        !std::isfinite(track.playback_rate) || track.playback_rate <= 0 ||
        track.playback_rate > 64 || !valid_clock(track.clock) ||
        track.root.duration_ms != track.duration_ms) {
        schedule.fail("motion.invalid_track", "Invalid Motion Track timing, blend or clock");
        return schedule;
    }
    if (track.markers.size() > 32) {
        schedule.fail("motion.complexity_limit", "Motion marker count exceeds limit");
        return schedule;
    }
    std::set<std::string> names;
    for (const auto& marker : track.markers) {
        if (!valid_time(marker.time_ms) || marker.time_ms > track.duration_ms ||
            marker.name.empty() || !names.insert(marker.name).second ||
            (marker.signal && marker.signal->empty()) ||
            (marker.composition_signal &&
             (track.loop != MotionTrackLoop::Once || marker.payload || marker.signal)) ||
            (marker.payload && std::holds_alternative<double>(*marker.payload) &&
             !std::isfinite(std::get<double>(*marker.payload)))) {
            schedule.fail("motion.invalid_marker", "Invalid Motion Track marker");
            return schedule;
        }
    }
    schedule.walk(track.root, 0, 1);
    return schedule;
}

MotionValue interpolate(const MotionValue& a, const MotionValue& b, double fraction)
{
    return std::visit(
        [&](const auto& left) -> MotionValue {
            using T = std::decay_t<decltype(left)>;
            const auto& right = std::get<T>(b);
            const auto lerp = [fraction](double x, double y) { return std::lerp(x, y, fraction); };
            if constexpr (std::is_same_v<T, Vec3>)
                return Vec3{static_cast<float>(lerp(left.x, right.x)),
                            static_cast<float>(lerp(left.y, right.y)),
                            static_cast<float>(lerp(left.z, right.z))};
            else if constexpr (std::is_same_v<T, Quaternion>)
                return slerp(left, right, static_cast<float>(fraction));
            else if constexpr (std::is_same_v<T, bool>)
                return left;
            else if constexpr (std::is_same_v<T, double>)
                return lerp(left, right);
            else if constexpr (std::is_same_v<T, compiled::MaterialColorValue>)
                return compiled::MaterialColorValue{lerp(left.r, right.r), lerp(left.g, right.g),
                                                    lerp(left.b, right.b), lerp(left.a, right.a)};
            else {
                T result{};
                for (std::size_t i = 0; i < result.size(); ++i)
                    result[i] = lerp(left[i], right[i]);
                return result;
            }
        },
        a);
}

MotionValue sample_frames(const MotionKeyframes& channel, double time)
{
    const auto& frames = channel.frames;
    const auto right =
        std::lower_bound(frames.begin(), frames.end(), time,
                         [](const MotionKeyframe& frame, double t) { return frame.time_ms < t; });
    if (right == frames.begin())
        return right->value;
    if (right == frames.end())
        return frames.back().value;
    if (std::holds_alternative<bool>(right->value))
        return (right - 1)->value; // Left-continuous at internal keyframe boundaries.
    if (time == right->time_ms)
        return right->value;
    const auto& left = *(right - 1);
    const auto fraction = (time - left.time_ms) / (right->time_ms - left.time_ms);
    return interpolate(left.value, right->value, evaluate_motion_easing(left.easing, fraction));
}

MotionChannelSample sample_channel(const ScheduledChannel& channel, double phase, MotionBlend blend)
{
    const double time = std::clamp(phase - channel.start, 0., double(channel.end - channel.start));
    if (channel.frames) {
        auto value = sample_frames(*channel.frames, time);
        // The terminal value is exact even for a left-continuous visibility channel.
        if (time == channel.end - channel.start)
            value = channel.frames->frames.back().value;
        if (channel.channel.property == MotionProperty::Opacity && blend == MotionBlend::Replace)
            value = std::clamp(std::get<double>(value), 0., 1.);
        if (auto* color = std::get_if<compiled::MaterialColorValue>(&value)) {
            color->r = std::clamp(color->r, 0., 1.);
            color->g = std::clamp(color->g, 0., 1.);
            color->b = std::clamp(color->b, 0., 1.);
            color->a = std::clamp(color->a, 0., 1.);
        }
        if (auto* rotation = std::get_if<Quaternion>(&value))
            *rotation = slerp(*rotation, *rotation, 0);
        return {value};
    }
    const auto& oscillation = *channel.oscillation;
    const auto angle = std::fmod(time + oscillation.phase_offset_ms, oscillation.period_ms) /
                       oscillation.period_ms * 2 * pi;
    const auto amount = static_cast<float>(oscillation.amplitude * std::sin(angle));
    Vec3 value{};
    switch (oscillation.kind) {
    case MotionOscillationKind::Horizontal:
        value.x = amount;
        break;
    case MotionOscillationKind::Vertical:
        value.y = amount;
        break;
    case MotionOscillationKind::Scale:
        value = {1 + amount, 1 + amount, 1};
        break;
    }
    return {value, oscillation.space};
}

} // namespace

bool valid_motion_easing(const MotionEasing& easing)
{
    if (const auto* preset = std::get_if<MotionEasingPreset>(&easing))
        return *preset >= MotionEasingPreset::Linear && *preset <= MotionEasingPreset::ElasticInOut;
    const auto& b = std::get<MotionBezier>(easing);
    return b.x1 >= 0 && b.x1 <= 1 && b.x2 >= 0 && b.x2 <= 1 && std::isfinite(b.y1) &&
           std::isfinite(b.y2);
}

double evaluate_motion_easing(const MotionEasing& easing, double fraction)
{
    if (!valid_motion_easing(easing) || !std::isfinite(fraction))
        return std::numeric_limits<double>::quiet_NaN();
    fraction = std::clamp(fraction, 0., 1.);
    if (const auto* preset = std::get_if<MotionEasingPreset>(&easing))
        return preset_easing(*preset, static_cast<float>(fraction));
    if (fraction == 0 || fraction == 1)
        return fraction;
    const auto& b = std::get<MotionBezier>(easing);
    double lo = 0, hi = 1;
    // x is monotone on the permitted control-point domain. Bisection also
    // handles flat tangents without division by a near-zero derivative.
    for (int i = 0; i < 52; ++i) {
        const auto mid = (lo + hi) / 2;
        if (bezier_component(mid, b.x1, b.x2) < fraction)
            lo = mid;
        else
            hi = mid;
    }
    return bezier_component((lo + hi) / 2, b.y1, b.y2);
}

Result<void, Diagnostics> validate_motion_track(const MotionTrack& track)
{
    auto schedule = schedule_track(track);
    if (!schedule.errors.empty())
        return Result<void, Diagnostics>::failure(std::move(schedule.errors));
    return Result<void, Diagnostics>::success();
}

Result<std::set<MotionChannel>, Diagnostics> motion_track_channels(const MotionTrack& track)
{
    auto schedule = schedule_track(track);
    if (!schedule.errors.empty())
        return Result<std::set<MotionChannel>, Diagnostics>::failure(std::move(schedule.errors));
    std::set<MotionChannel> channels;
    for (const auto& entry : schedule.channels)
        channels.insert(entry.channel);
    return Result<std::set<MotionChannel>, Diagnostics>::success(std::move(channels));
}

Result<MotionValue, Diagnostics> blend_motion_value(MotionProperty property,
                                                    const MotionValue& base,
                                                    const MotionValue& sample, MotionBlend blend)
{
    using R = Result<MotionValue, Diagnostics>;
    const auto invalid = [] {
        return R::failure({{"motion.invalid_blend", "Incompatible Motion Track channel blend"}});
    };
    const MotionChannel channel{
        {}, property, property == MotionProperty::MaterialParameter ? "parameter" : ""};
    if (base.index() != sample.index() || !valid_channel_value(channel, base) ||
        !valid_channel_value(channel, sample) || !finite_value(base) || !finite_value(sample))
        return invalid();
    if (property != MotionProperty::Opacity && property != MotionProperty::Visible &&
        property != MotionProperty::MaterialParameter)
        return invalid();
    MotionValue value = sample;
    if (blend == MotionBlend::Additive) {
        if (property == MotionProperty::Visible ||
            std::holds_alternative<compiled::MaterialColorValue>(sample))
            return invalid();
        value = std::visit(
            [&](const auto& v) -> MotionValue {
                using T = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<T, double>)
                    return v + std::get<T>(base);
                else if constexpr (std::is_same_v<T, std::array<double, 2>> ||
                                   std::is_same_v<T, std::array<double, 3>> ||
                                   std::is_same_v<T, std::array<double, 4>>) {
                    auto sum = v;
                    for (std::size_t i = 0; i < sum.size(); ++i)
                        sum[i] += std::get<T>(base)[i];
                    return sum;
                } else
                    return v;
            },
            sample);
    } else if (blend != MotionBlend::Replace)
        return invalid();
    if (!finite_value(value))
        return invalid();
    if (property == MotionProperty::Opacity)
        value = std::clamp(std::get<double>(value), 0., 1.);
    if (auto* c = std::get_if<compiled::MaterialColorValue>(&value)) {
        c->r = std::clamp(c->r, 0., 1.);
        c->g = std::clamp(c->g, 0., 1.);
        c->b = std::clamp(c->b, 0., 1.);
        c->a = std::clamp(c->a, 0., 1.);
    }
    return R::success(std::move(value));
}

Result<MotionTrackSample, Diagnostics> evaluate_motion_track_at(const MotionTrack& track,
                                                                double time_ms)
{
    if (!std::isfinite(time_ms))
        return Result<MotionTrackSample, Diagnostics>::failure(
            {{"motion.invalid_time", "Motion Track evaluation time must be finite"}});
    auto schedule = schedule_track(track);
    if (!schedule.errors.empty())
        return Result<MotionTrackSample, Diagnostics>::failure(std::move(schedule.errors));
    const double clamped = time_ms < 0.0 ? 0.0 : time_ms;
    const double duration = static_cast<double>(track.duration_ms);
    double phase = 0.0;
    switch (track.loop) {
    case MotionTrackLoop::Once:
        phase = std::min(std::min(clamped, static_cast<double>(max_motion_time_ms)) *
                             track.playback_rate,
                         duration);
        break;
    case MotionTrackLoop::Loop:
        phase = std::fmod(clamped * track.playback_rate, duration);
        break;
    case MotionTrackLoop::PingPong:
        phase = std::fmod(clamped * track.playback_rate, 2 * duration);
        if (phase > duration)
            phase = 2 * duration - phase;
        break;
    }
    std::stable_sort(schedule.channels.begin(), schedule.channels.end(),
                     [](const auto& a, const auto& b) { return a.start < b.start; });
    MotionTrackSample sample{track.blend, {}};
    for (const auto& channel : schedule.channels) {
        if (phase < channel.start)
            continue;
        auto value = sample_channel(channel, phase, track.blend);
        if (!finite_value(value.value) || !valid_channel_value(channel.channel, value.value))
            return Result<MotionTrackSample, Diagnostics>::failure(
                {{"spatial.invalid_transform", "Motion Track produced an invalid channel value"}});
        sample.channels.insert_or_assign(channel.channel, std::move(value));
    }
    return Result<MotionTrackSample, Diagnostics>::success(std::move(sample));
}

Result<MotionTrackSample, Diagnostics> evaluate_motion_track(const MotionTrack& track,
                                                             std::int64_t time_ms)
{
    return evaluate_motion_track_at(
        track, static_cast<double>(std::clamp(time_ms, std::int64_t{0}, max_motion_time_ms)));
}

bool motion_track_has_routable_markers(const MotionTrack& track) noexcept
{
    return std::ranges::any_of(track.markers, [](const MotionMarker& marker) {
        return (marker.signal.has_value() && !marker.signal->empty()) ||
               marker.composition_signal.has_value();
    });
}

std::vector<MotionMarkerCrossing> collect_motion_marker_crossings(const MotionTrack& track,
                                                                  std::int64_t previous_ms,
                                                                  std::int64_t current_ms,
                                                                  bool include_start)
{
    std::vector<MotionMarkerCrossing> crossings;
    for (std::size_t index = 0; index < track.markers.size(); ++index) {
        const auto& marker = track.markers[index];
        if ((!marker.signal || marker.signal->empty()) && !marker.composition_signal)
            continue;
        const bool in_window = include_start
                                   ? (marker.time_ms >= 0 && marker.time_ms <= current_ms)
                                   : (marker.time_ms > previous_ms && marker.time_ms <= current_ms);
        if (in_window)
            crossings.push_back({index, marker});
    }
    std::stable_sort(crossings.begin(), crossings.end(),
                     [](const MotionMarkerCrossing& left, const MotionMarkerCrossing& right) {
                         return std::pair{left.marker.time_ms, left.authored_index} <
                                std::pair{right.marker.time_ms, right.authored_index};
                     });
    return crossings;
}

} // namespace noveltea::core
