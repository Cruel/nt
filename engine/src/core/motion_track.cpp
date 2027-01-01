#include "noveltea/core/motion_track.hpp"
#include "noveltea/core/stage_parameter.hpp"

#include <twink/evaluation.hpp>
#include <twink/math.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <set>

namespace noveltea::core {
namespace {

twink::Easing to_twink_easing(const MotionEasing& easing)
{
    if (const auto* preset = std::get_if<MotionEasingPreset>(&easing)) {
        using M = MotionEasingPreset;
        using T = twink::EasingPreset;
        switch (*preset) {
        case M::Linear:
            return T::Linear;
        case M::QuadraticIn:
            return T::QuadIn;
        case M::QuadraticOut:
            return T::QuadOut;
        case M::QuadraticInOut:
            return T::QuadInOut;
        case M::CubicIn:
            return T::CubicIn;
        case M::CubicOut:
            return T::CubicOut;
        case M::CubicInOut:
            return T::CubicInOut;
        case M::QuarticIn:
            return T::QuartIn;
        case M::QuarticOut:
            return T::QuartOut;
        case M::QuarticInOut:
            return T::QuartInOut;
        case M::QuinticIn:
            return T::QuintIn;
        case M::QuinticOut:
            return T::QuintOut;
        case M::QuinticInOut:
            return T::QuintInOut;
        case M::SineIn:
            return T::SineIn;
        case M::SineOut:
            return T::SineOut;
        case M::SineInOut:
            return T::SineInOut;
        case M::ExponentialIn:
            return T::ExpoIn;
        case M::ExponentialOut:
            return T::ExpoOut;
        case M::ExponentialInOut:
            return T::ExpoInOut;
        case M::CircularIn:
            return T::CircIn;
        case M::CircularOut:
            return T::CircOut;
        case M::CircularInOut:
            return T::CircInOut;
        case M::BackIn:
            return T::BackIn;
        case M::BackOut:
            return T::BackOut;
        case M::BackInOut:
            return T::BackInOut;
        case M::BounceIn:
            return T::BounceIn;
        case M::BounceOut:
            return T::BounceOut;
        case M::BounceInOut:
            return T::BounceInOut;
        case M::ElasticIn:
            return T::ElasticIn;
        case M::ElasticOut:
            return T::ElasticOut;
        case M::ElasticInOut:
            return T::ElasticInOut;
        }
    }
    const auto& b = std::get<MotionBezier>(easing);
    return twink::CubicBezierEasing::create(b.x1, b.y1, b.x2, b.y2).value();
}

twink::Time authored_time(std::int64_t ms) { return twink::Time::from_nanoseconds(ms * 1'000'000); }

twink::Duration authored_duration(std::int64_t ms)
{
    return twink::Duration::from_nanoseconds(authored_time(ms).nanoseconds()).value();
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

// Light channels hold the same type but store linear components.
bool is_stage_rgb(MotionProperty property, const MotionValue& value)
{
    return property == MotionProperty::StageParameter && std::holds_alternative<StageRgb>(value);
}

bool valid_channel_value(const MotionChannel& channel, const MotionValue& value)
{
    if ((channel.property == MotionProperty::MaterialParameter ||
         channel.property == MotionProperty::StageParameter ||
         channel.property == MotionProperty::CharacterExpression ||
         channel.property == MotionProperty::CompositionInput) != !channel.parameter.empty())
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
    case MotionProperty::LightIntensity:
    case MotionProperty::LightRange:
    case MotionProperty::LightInnerConeAngle:
    case MotionProperty::LightOuterConeAngle:
    case MotionProperty::ModelMorphWeight:
        return std::holds_alternative<double>(value);
    case MotionProperty::LightColor:
    case MotionProperty::LightGroundColor:
        return std::holds_alternative<std::array<double, 3>>(value);
    case MotionProperty::GazeEyeOffset:
        return std::holds_alternative<std::array<double, 2>>(value);
    case MotionProperty::ModelClip:
        return false;
    case MotionProperty::CharacterExpression:
    case MotionProperty::TextReveal:
        if (const auto* reveal = std::get_if<double>(&value))
            return *reveal >= 0 && *reveal <= 1;
        return false;
    case MotionProperty::MaterialParameter:
        return value.index() >= 3;
    case MotionProperty::CompositionInput:
        return std::holds_alternative<double>(value) ||
               std::holds_alternative<std::array<double, 2>>(value) ||
               std::holds_alternative<std::array<double, 3>>(value) ||
               std::holds_alternative<compiled::MaterialColorValue>(value);
    case MotionProperty::StageParameter: {
        const auto* descriptor = stage_parameter_descriptor(
            channel.parameter, stage_node_registry::ParameterWriter::motionTrack);
        if (!descriptor)
            return false;
        switch (descriptor->type) {
        case stage_node_registry::ParameterType::number:
            return std::holds_alternative<double>(value);
        case stage_node_registry::ParameterType::vector2:
            return std::holds_alternative<std::array<double, 2>>(value);
        case stage_node_registry::ParameterType::rgb:
            return std::holds_alternative<StageRgb>(value);
        }
        return false;
    }
    }
    return false;
}

MotionProperty oscillation_property(MotionOscillationKind kind)
{
    if (kind == MotionOscillationKind::Parameter)
        return MotionProperty::StageParameter;
    if (kind == MotionOscillationKind::CompositionInput)
        return MotionProperty::CompositionInput;
    return kind == MotionOscillationKind::Scale ? MotionProperty::Scale : MotionProperty::Position;
}

bool is_parameter_oscillation(MotionOscillationKind kind)
{
    return kind == MotionOscillationKind::Parameter ||
           kind == MotionOscillationKind::CompositionInput;
}

struct ScheduledChannel {
    MotionChannel channel;
    std::int64_t start, end;
    const MotionKeyframes* frames;
    const MotionOscillate* oscillation;
};
struct ScheduledClip {
    MotionModelClip clip;
    std::int64_t start, end;
};

struct Schedule {
    std::vector<ScheduledChannel> channels;
    std::vector<ScheduledClip> clips = {};
    Diagnostics errors;
    std::size_t segments = 0, keyframes = 0, waits = 0;
    MotionBlend blend;
    bool has_markers = false;

    bool fail(std::string code, std::string message)
    {
        errors.push_back({std::move(code), std::move(message)});
        return false;
    }

    bool add(ScheduledChannel channel)
    {
        if (channel.channel.target.size() > 128)
            return fail("motion.invalid_target", "Motion Track target path exceeds its limit");
        if (channel.channel.property == MotionProperty::ModelMorphWeight &&
            !channel.channel.model_node)
            return fail("motion.model_target_invalid", "Model morph channels require a morph key");
        if (channel.channel.model_node &&
            (channel.channel.model_node->empty() ||
             (channel.channel.property != MotionProperty::Position &&
              channel.channel.property != MotionProperty::Rotation &&
              channel.channel.property != MotionProperty::Scale &&
              channel.channel.property != MotionProperty::ModelMorphWeight)))
            return fail("motion.model_target_invalid",
                        "Model channels require local TRS or morph weight");
        if (blend == MotionBlend::Additive &&
            (channel.channel.property == MotionProperty::Pivot ||
             channel.channel.property == MotionProperty::Visible ||
             channel.channel.property == MotionProperty::TextReveal))
            return fail("motion.invalid_blend",
                        "Pivot, visibility and textReveal require replace blend");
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
                        if (body.channel.property == MotionProperty::StageParameter &&
                            blend == MotionBlend::Replace &&
                            !valid_stage_parameter(
                                body.channel.parameter, *stage_parameter_value(frame.value),
                                stage_node_registry::ParameterWriter::motionTrack))
                            return fail("motion.parameter_domain",
                                        "Motion Track parameter value is outside its domain");
                        if (blend == MotionBlend::Additive &&
                            (std::holds_alternative<compiled::MaterialColorValue>(frame.value) ||
                             is_stage_rgb(body.channel.property, frame.value)))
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
                         body.kind != MotionOscillationKind::Scale &&
                         body.kind != MotionOscillationKind::Parameter &&
                         body.kind != MotionOscillationKind::CompositionInput))
                        return fail("motion.invalid_oscillation", "Invalid analytic oscillation");
                    const MotionChannel channel{target ? *target : body.target,
                                                oscillation_property(body.kind), body.parameter};
                    if (is_parameter_oscillation(body.kind)
                            ? body.space != MotionSpace::Local || !valid_channel_value(channel, 0.)
                            : !body.parameter.empty())
                        return fail("motion.invalid_oscillation",
                                    "Parameter oscillation requires one numeric local parameter");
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
                    return add({channel, start, end, nullptr, &body});
                } else if constexpr (std::is_same_v<T, MotionWait>) {
                    ++waits;
                    return true;
                } else if constexpr (std::is_same_v<T, MotionModelClip>) {
                    if (clips.size() >= 256 || segment.duration_ms == 0 || body.layer >= 8 ||
                        (body.clip && body.clip->empty()) ||
                        (body.layer_mask && body.layer_mask->empty()) ||
                        (body.loop != MotionTrackLoop::Once &&
                         body.loop != MotionTrackLoop::Loop) ||
                        body.playback_rate <= 0 || !std::isfinite(body.playback_rate) ||
                        !std::isfinite(static_cast<double>(segment.duration_ms) / 1000 *
                                       body.playback_rate) ||
                        !std::isfinite(body.weight) || body.weight < 0 || body.weight > 1 ||
                        body.fade_in_ms < 0 || body.fade_in_ms > segment.duration_ms ||
                        body.fade_out_ms < 0 || body.fade_out_ms > segment.duration_ms)
                        return fail("motion.invalid_clip", "Invalid Model Clip segment");
                    auto clip = body;
                    if (target)
                        clip.target = *target;
                    if (clip.target.size() > 128)
                        return fail("motion.invalid_target", "Invalid Model Clip target");
                    for (const auto& other : clips) {
                        if (other.clip.target != clip.target || other.clip.layer != clip.layer ||
                            other.end <= start || end <= other.start ||
                            (other.clip.additive && clip.additive))
                            continue;
                        const auto earlier = other.start < start;
                        const auto overlap =
                            std::min(end, other.end) - std::max(start, other.start);
                        if (other.start == start || earlier != (other.end < end) ||
                            overlap > (earlier ? other.clip.fade_out_ms : clip.fade_out_ms) ||
                            overlap > (earlier ? clip.fade_in_ms : other.clip.fade_in_ms))
                            return fail("motion.clip_overlap",
                                        "Overlapping Model Clips on one layer require matching "
                                        "fade windows");
                    }
                    clips.push_back({std::move(clip), start, end});
                    return true;
                } else {
                    if (body.children.empty()) {
                        if (!std::is_same_v<T, MotionStagger> && depth == 1 && has_markers)
                            return true;
                        return fail("motion.invalid_group",
                                    "Only the root sequence or parallel group of a Motion Track "
                                    "with markers may omit children");
                    }
                    std::int64_t offset = 0;
                    const auto waits_before = waits;
                    const auto clips_before = clips.size();
                    if constexpr (std::is_same_v<T, MotionStagger>) {
                        if (!valid_time(body.step_ms) || body.targets.size() > 64 ||
                            body.children.size() > 64)
                            return fail("motion.complexity_limit",
                                        "Invalid stagger step or target count");
                        if (!body.targets.empty()) {
                            if (body.children.size() != 1 ||
                                !(std::holds_alternative<MotionKeyframes>(
                                      body.children.front().body) ||
                                  std::holds_alternative<MotionOscillate>(
                                      body.children.front().body) ||
                                  std::holds_alternative<MotionModelClip>(
                                      body.children.front().body)))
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
                    if constexpr (std::is_same_v<T, MotionSequence>)
                        if ((waits != waits_before || clips.size() != clips_before) &&
                            offset != segment.duration_ms)
                            return fail(
                                "motion.invalid_duration",
                                "Clip and wait sequences must equal their children's duration");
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
    schedule.has_markers = !track.markers.empty();
    schedule.walk(track.root, 0, 1);
    return schedule;
}

// Canonicalize aliases before building the timeline so nonoverlapping
// segments share the same channel and terminal-hold semantics.
bool resolve_model_channels(Schedule& schedule, const ModelMotionTargetResolver& resolve)
{
    using Key = std::tuple<std::size_t, std::uint32_t, MotionProperty>;
    struct Writers {
        MotionChannel representative;
        std::vector<std::pair<std::int64_t, std::int64_t>> intervals;
    };
    std::map<Key, Writers> writers;
    for (auto& entry : schedule.channels) {
        if (!entry.channel.model_node)
            continue;
        const auto target = resolve ? resolve(entry.channel) : std::nullopt;
        if (!target)
            return schedule.fail("motion.model_target_invalid",
                                 "Model Node target is missing, ambiguous or locked");
        auto& group = writers
                          .try_emplace(Key{target->first, target->second, entry.channel.property},
                                       Writers{entry.channel, {}})
                          .first->second;
        for (const auto& [start, end] : group.intervals) {
            const bool overlap = entry.start < end && start < entry.end;
            const bool instant = entry.start == entry.end || start == end;
            if (overlap || (instant && entry.start <= end && start <= entry.end))
                return schedule.fail("motion.simultaneous_writers",
                                     "Overlapping resolved Model Node Motion Track channels");
        }
        group.intervals.emplace_back(entry.start, entry.end);
        entry.channel = group.representative;
    }
    return true;
}

struct MotionInterpolation {
    template<class T> T interpolate(const T& left, const T& right, double fraction) const noexcept
    {
        if constexpr (std::is_same_v<T, Vec3>)
            return Vec3{twink::lerp(left.x, right.x, fraction),
                        twink::lerp(left.y, right.y, fraction),
                        twink::lerp(left.z, right.z, fraction)};
        else if constexpr (std::is_same_v<T, Quaternion>)
            return slerp(left, right, static_cast<float>(fraction));
        else if constexpr (std::is_same_v<T, bool>)
            return left;
        else if constexpr (std::is_same_v<T, compiled::MaterialColorValue>)
            return compiled::MaterialColorValue{
                twink::lerp(left.r, right.r, fraction), twink::lerp(left.g, right.g, fraction),
                twink::lerp(left.b, right.b, fraction), twink::lerp(left.a, right.a, fraction)};
        else
            return twink::lerp(left, right, fraction);
    }
};

// Blends authored sRGB components in linear light. Endpoints stay exact, so a committed or held
// value equals its keyframe.
struct SrgbInterpolation {
    compiled::MaterialColorValue interpolate(const compiled::MaterialColorValue& left,
                                             const compiled::MaterialColorValue& right,
                                             double fraction) const noexcept
    {
        const auto rgb = interpolate(StageRgb{left.r, left.g, left.b},
                                     StageRgb{right.r, right.g, right.b}, fraction);
        return {rgb[0], rgb[1], rgb[2], twink::lerp(left.a, right.a, fraction)};
    }
    StageRgb interpolate(const StageRgb& left, const StageRgb& right,
                         double fraction) const noexcept
    {
        if (fraction == 0)
            return left;
        if (fraction == 1)
            return right;
        StageRgb result{};
        for (std::size_t i = 0; i < result.size(); ++i) {
            const auto decode = [](double c) {
                return c <= .04045 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4);
            };
            const double linear =
                std::clamp(twink::lerp(decode(left[i]), decode(right[i]), fraction), 0., 1.);
            result[i] =
                linear <= .0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1 / 2.4) - .055;
        }
        return result;
    }
};

using LeafDefinition = twink::TypedDefinition<MotionChannelSample>;
using LeafSample = twink::Sample<MotionChannelSample>;

LeafSample checked_sample(MotionChannelSample sample, MotionProperty property,
                          MotionBlend blend) noexcept
{
    auto& value = sample.value;
    if (property == MotionProperty::CharacterExpression)
        value = std::clamp(std::get<double>(value), 0., 1.);
    if (property == MotionProperty::GazeEyeOffset)
        for (auto& axis : std::get<std::array<double, 2>>(value))
            axis = std::clamp(axis, -60., 60.);
    if ((property == MotionProperty::Opacity || property == MotionProperty::TextReveal) &&
        blend == MotionBlend::Replace)
        value = std::clamp(std::get<double>(value), 0., 1.);
    if (auto* color = std::get_if<compiled::MaterialColorValue>(&value)) {
        color->r = std::clamp(color->r, 0., 1.);
        color->g = std::clamp(color->g, 0., 1.);
        color->b = std::clamp(color->b, 0., 1.);
        color->a = std::clamp(color->a, 0., 1.);
    }
    if (auto* rotation = std::get_if<Quaternion>(&value))
        *rotation = slerp(*rotation, *rotation, 0);
    if (!finite_value(value))
        return LeafSample::failure(twink::ErrorCode::NonFiniteValue);
    if (property == MotionProperty::Scale &&
        !local_matrix(Transform{.scale = std::get<Vec3>(value)}))
        return LeafSample::failure(twink::ErrorCode::InvalidArgument);
    return LeafSample::present(std::move(sample));
}

template<class T, class Interpolation = MotionInterpolation>
twink::Result<LeafDefinition> prepare_keyframes(const ScheduledChannel& channel, MotionBlend blend)
{
    const auto duration = authored_duration(channel.end - channel.start);
    twink::KeyframeTrackBuilder<T, Interpolation> builder;
    builder.set_duration(duration);
    builder.set_discrete_mode(twink::DiscreteMode::LeftContinuous);
    for (const auto& frame : channel.frames->frames)
        builder.keys().push_back({authored_time(frame.time_ms), std::get<T>(frame.value),
                                  std::is_same_v<T, bool> ? twink::KeyframeSegment::Step
                                                          : twink::KeyframeSegment::Linear,
                                  to_twink_easing(frame.easing)});
    auto prepared = builder.build();
    if (!prepared)
        return twink::Result<LeafDefinition>::err(prepared.error());
    return twink::make_procedural<MotionChannelSample>(
        duration, [keys = std::move(prepared).value(), property = channel.channel.property,
                   blend](twink::Time time) noexcept {
            if constexpr (std::is_same_v<T, bool>) {
                // Twink's last key is exact; NovelTea's final *segment* endpoint is exact.
                // A final key before that endpoint still has interior step semantics.
                const auto& frames = keys.keys();
                if (frames.size() > 1 && time == frames.back().time &&
                    time != keys.duration().as_time())
                    return LeafSample::present({MotionValue((frames.end() - 2)->value)});
            }
            auto sampled = keys.sample(time);
            if (sampled.is_error())
                return LeafSample::failure(sampled.error());
            if (sampled.is_absent())
                return LeafSample::absent();
            return checked_sample({MotionValue(std::move(sampled).value())}, property, blend);
        });
}

twink::Result<LeafDefinition> prepare_leaf(const ScheduledChannel& channel, MotionBlend blend)
{
    if (channel.frames &&
        is_stage_rgb(channel.channel.property, channel.frames->frames.front().value))
        return prepare_keyframes<StageRgb, SrgbInterpolation>(channel, blend);
    if (channel.frames && channel.channel.property == MotionProperty::CompositionInput &&
        std::holds_alternative<compiled::MaterialColorValue>(channel.frames->frames.front().value))
        return prepare_keyframes<compiled::MaterialColorValue, SrgbInterpolation>(channel, blend);
    if (channel.frames)
        return std::visit(
            [&](const auto& value) {
                return prepare_keyframes<std::decay_t<decltype(value)>>(channel, blend);
            },
            channel.frames->frames.front().value);
    const auto& oscillator = *channel.oscillation;
    const auto duration = authored_duration(channel.end - channel.start);
    auto sine = twink::make_sine(0., oscillator.amplitude, authored_duration(oscillator.period_ms),
                                 authored_time(oscillator.phase_offset_ms), duration);
    if (!sine)
        return twink::Result<LeafDefinition>::err(sine.error());
    return twink::make_procedural<MotionChannelSample>(
        duration, [sine = std::move(sine).value(), kind = oscillator.kind, space = oscillator.space,
                   property = channel.channel.property, blend](twink::Time time) noexcept {
            const auto sampled = sine.sample(time);
            if (sampled.is_error())
                return LeafSample::failure(sampled.error());
            if (sampled.is_absent())
                return LeafSample::absent();
            if (is_parameter_oscillation(kind))
                return checked_sample({sampled.value(), space}, property, blend);
            const auto amount = static_cast<float>(sampled.value());
            Vec3 value{};
            switch (kind) {
            case MotionOscillationKind::Horizontal:
                value.x = amount;
                break;
            case MotionOscillationKind::Vertical:
                value.y = amount;
                break;
            case MotionOscillationKind::Scale:
                value = {1 + amount, 1 + amount, 1};
                break;
            case MotionOscillationKind::Parameter:
            case MotionOscillationKind::CompositionInput:
                break;
            }
            return checked_sample({value, space}, property, blend);
        });
}

twink::Result<twink::Time> mapped_time(double time_ms, double rate, std::int64_t duration_ms,
                                       MotionTrackLoop loop)
{
    using namespace twink::evaluation;
    double elapsed = std::max(time_ms, 0.);
    if (loop == MotionTrackLoop::Once)
        elapsed = std::min(elapsed, static_cast<double>(max_motion_time_ms));
    double scaled = elapsed * rate;
    if (!std::isfinite(scaled))
        return twink::Result<twink::Time>::err(twink::ErrorCode::TimeOverflow);
    const auto duration = authored_duration(duration_ms);
    // Preserve the full authored double rate domain, including rates below Q31.32.
    // Long-running loops may have an unrepresentable transport but a bounded phase.
    // On Web, long double has double precision. Reduce large loop transports
    // before converting when integer nanoseconds are no longer exactly representable.
    constexpr double max_exact_ns_as_double_ms = 9'007'199'254.740992;
    if (loop != MotionTrackLoop::Once && scaled >= max_exact_ns_as_double_ms) {
        const double period =
            static_cast<double>(duration_ms) * (loop == MotionTrackLoop::PingPong ? 2. : 1.);
        scaled = std::fmod(scaled, period);
    }
    auto coordinate = twink::Time::from_chrono(std::chrono::duration<double, std::milli>(scaled));
    if (!coordinate)
        return twink::Result<twink::Time>::err(coordinate.error());
    const PlaybackPolicy policy{.end = duration.as_time(),
                                .iterations = loop == MotionTrackLoop::Once ? 1u : 0u,
                                .loop = loop == MotionTrackLoop::PingPong ? LoopMode::PingPong
                                                                          : LoopMode::Repeat};
    auto mapped =
        map_playback(policy, {coordinate.value()}, Direction::Forward, Direction::Forward);
    if (!mapped)
        return twink::Result<twink::Time>::err(mapped.error());
    return twink::Result<twink::Time>::ok(mapped.value().local_time);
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
    return to_twink_easing(easing).evaluate(std::clamp(fraction, 0., 1.));
}

std::optional<StageParameterValue> stage_parameter_value(const MotionValue& value) noexcept
{
    return std::visit(
        [](const auto& v) -> std::optional<StageParameterValue> {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, double> || std::is_same_v<T, std::array<double, 2>> ||
                          std::is_same_v<T, StageRgb>)
                return v;
            else
                return std::nullopt;
        },
        value);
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
    for (const auto& entry : schedule.clips)
        channels.insert(
            {entry.clip.target, MotionProperty::ModelClip, std::to_string(entry.clip.layer)});
    return Result<std::set<MotionChannel>, Diagnostics>::success(std::move(channels));
}

std::vector<MotionModelClip> motion_track_clips(const MotionTrack& track)
{
    const auto has_clips = [](const auto& self, const MotionSegment& segment) -> bool {
        return std::visit(
            [&](const auto& body) {
                if constexpr (requires { body.children; })
                    return std::ranges::any_of(
                        body.children, [&](const auto& child) { return self(self, child); });
                else
                    return std::is_same_v<std::decay_t<decltype(body)>, MotionModelClip>;
            },
            segment.body);
    };
    if (!has_clips(has_clips, track.root))
        return {};
    auto schedule = schedule_track(track);
    std::vector<MotionModelClip> clips;
    clips.reserve(schedule.clips.size());
    for (auto& entry : schedule.clips)
        clips.push_back(std::move(entry.clip));
    return clips;
}

Result<std::vector<MotionInputWriter>, Diagnostics>
motion_track_input_writers(const MotionTrack& track)
{
    using R = Result<std::vector<MotionInputWriter>, Diagnostics>;
    auto schedule = schedule_track(track);
    if (!schedule.errors.empty())
        return R::failure(std::move(schedule.errors));
    std::vector<MotionInputWriter> writers;
    for (const auto& entry : schedule.channels) {
        if (entry.channel.property != MotionProperty::CompositionInput)
            continue;
        MotionInputWriter writer{entry.channel, CompositionInputKind::Number};
        if (entry.frames)
            for (const auto& frame : entry.frames->frames) {
                if (std::holds_alternative<std::array<double, 2>>(frame.value))
                    writer.kind = CompositionInputKind::Vec2;
                else if (std::holds_alternative<std::array<double, 3>>(frame.value))
                    writer.kind = CompositionInputKind::Vec3;
                else if (const auto* color =
                             std::get_if<compiled::MaterialColorValue>(&frame.value)) {
                    writer.kind = CompositionInputKind::Color;
                    writer.translucent |= color->a < 1;
                }
            }
        writers.push_back(std::move(writer));
    }
    return R::success(std::move(writers));
}

Result<void, Diagnostics> validate_model_motion_targets(const MotionTrack& track,
                                                        const ModelMotionTargetResolver& resolve)
{
    using R = Result<void, Diagnostics>;
    auto schedule = schedule_track(track);
    if (!schedule.errors.empty() || !resolve_model_channels(schedule, resolve))
        return R::failure(std::move(schedule.errors));
    return R::success();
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
        property != MotionProperty::TextReveal && property != MotionProperty::MaterialParameter &&
        property != MotionProperty::ModelMorphWeight && !is_light_motion_property(property))
        return invalid();
    MotionValue value = sample;
    if (blend == MotionBlend::Additive) {
        if (property == MotionProperty::Visible || property == MotionProperty::TextReveal ||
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
    if (property == MotionProperty::Opacity || property == MotionProperty::TextReveal)
        value = std::clamp(std::get<double>(value), 0., 1.);
    if (property == MotionProperty::ModelMorphWeight)
        value = std::clamp(std::get<double>(value), -4., 4.);
    if (auto* c = std::get_if<compiled::MaterialColorValue>(&value)) {
        c->r = std::clamp(c->r, 0., 1.);
        c->g = std::clamp(c->g, 0., 1.);
        c->b = std::clamp(c->b, 0., 1.);
        c->a = std::clamp(c->a, 0., 1.);
    }
    return R::success(std::move(value));
}

struct PreparedMotionTrack::Definition {
    twink::Timeline timeline;
    std::map<MotionChannel, twink::ChannelHandle<MotionChannelSample>> channels;
    MotionBlend blend;
    MotionTrackLoop loop;
    double rate;
    std::int64_t duration_ms;
    std::vector<MotionMarker> markers;
    std::vector<ScheduledClip> clips;
    // Earlier invalid terminal holds still fail even when a later writer wins.
    std::optional<twink::Time> first_invalid_hold;
};

struct PreparedMotionTrack::Scratch {
    twink::EvaluationBuffer buffer;
    std::vector<MotionTrackContribution> channels;
    std::vector<MotionTrackSampleView::Clip> clips;
    twink::MarkerCrossings crossings{32};
};

PreparedMotionTrack::PreparedMotionTrack() = default;
PreparedMotionTrack::~PreparedMotionTrack() = default;
PreparedMotionTrack::PreparedMotionTrack(const PreparedMotionTrack& other)
    : m_definition(other.m_definition)
{
}
PreparedMotionTrack& PreparedMotionTrack::operator=(const PreparedMotionTrack& other)
{
    if (this != &other && m_definition != other.m_definition) {
        m_definition = other.m_definition;
        m_scratch.reset();
    }
    return *this;
}
PreparedMotionTrack::PreparedMotionTrack(PreparedMotionTrack&&) noexcept = default;
PreparedMotionTrack& PreparedMotionTrack::operator=(PreparedMotionTrack&&) noexcept = default;
PreparedMotionTrack::operator bool() const noexcept { return bool(m_definition); }

Result<PreparedMotionTrack, Diagnostics>
prepare_motion_track(const MotionTrack& track, const ModelMotionTargetResolver& resolve)
{
    using R = Result<PreparedMotionTrack, Diagnostics>;
    auto schedule = schedule_track(track);
    if (!schedule.errors.empty() || (resolve && !resolve_model_channels(schedule, resolve)))
        return R::failure(std::move(schedule.errors));
    auto definition = std::make_shared<PreparedMotionTrack::Definition>();
    definition->blend = track.blend;
    definition->loop = track.loop;
    definition->rate = track.playback_rate;
    definition->duration_ms = track.duration_ms;
    definition->markers = track.markers;
    std::ranges::stable_sort(schedule.clips, {}, &ScheduledClip::start);
    definition->clips = std::move(schedule.clips);
    const auto failed = [](const twink::Error& error) {
        return R::failure({{"motion.preparation_failed", error.message}});
    };
    twink::TimelineBuilder builder;
    builder.set_duration(authored_duration(track.duration_ms));
    std::map<MotionChannel, std::size_t> ids;
    for (const auto& channel : schedule.channels) {
        const auto [id, _] = ids.try_emplace(channel.channel, ids.size());
        auto leaf = prepare_leaf(channel, track.blend);
        if (!leaf)
            return failed(leaf.error());
        if (leaf.value().sample(authored_time(channel.end - channel.start)).is_error()) {
            const auto end = authored_time(channel.end);
            if (!definition->first_invalid_hold || end < *definition->first_invalid_hold)
                definition->first_invalid_hold = end;
        }
        auto added = builder.add(twink::ChannelId::compact(id->second),
                                 authored_time(channel.start), std::move(leaf).value());
        if (!added)
            return failed(added.error());
    }
    for (std::size_t i = 0; i < track.markers.size(); ++i) {
        const auto& marker = track.markers[i];
        if ((!marker.signal || marker.signal->empty()) && !marker.composition_signal)
            continue;
        auto added = builder.add_marker(twink::Marker::with_payload(
            authored_time(marker.time_ms), twink::MarkerId::compact(i), i));
        if (!added)
            return failed(added.error());
    }
    auto timeline = builder.build();
    if (!timeline)
        return failed(timeline.error());
    definition->timeline = std::move(timeline).value();
    for (const auto& [channel, id] : ids) {
        auto handle =
            definition->timeline.channel<MotionChannelSample>(twink::ChannelId::compact(id));
        if (!handle)
            return failed(handle.error());
        definition->channels.emplace(channel, handle.value());
    }
    PreparedMotionTrack result;
    result.m_definition = std::move(definition);
    return R::success(std::move(result));
}

Result<MotionTrackSampleView, Diagnostics> PreparedMotionTrack::sample_at(double time_ms) const
{
    using R = Result<MotionTrackSampleView, Diagnostics>;
    if (!m_definition)
        return R::failure({{"motion.invalid_track", "Motion Track is not prepared"}});
    if (!std::isfinite(time_ms))
        return R::failure({{"motion.invalid_time", "Motion Track evaluation time must be finite"}});
    const auto& definition = *m_definition;
    auto phase = mapped_time(time_ms, definition.rate, definition.duration_ms, definition.loop);
    if (!phase)
        return R::failure(
            {{"motion.invalid_time", "Motion Track evaluation time exceeds its range"}});
    if (definition.first_invalid_hold && phase.value() >= *definition.first_invalid_hold)
        return R::failure(
            {{"spatial.invalid_transform", "Motion Track produced an invalid channel value"}});
    if (!m_scratch)
        m_scratch = std::make_unique<Scratch>();
    if (!m_scratch->buffer.valid()) {
        auto buffer = twink::EvaluationBuffer::create(definition.timeline.output_layout());
        if (!buffer)
            return R::failure({{"motion.preparation_failed", buffer.error().message}});
        m_scratch->buffer = std::move(buffer).value();
        m_scratch->channels.reserve(definition.channels.size());
        m_scratch->clips.reserve(definition.clips.size());
    }
    auto& scratch = *m_scratch;
    auto evaluated = definition.timeline.evaluate(phase.value(), scratch.buffer);
    if (!evaluated)
        return R::failure(
            {{"spatial.invalid_transform", "Motion Track produced an invalid channel value"}});
    // The bulk buffer has already committed atomically; reuse storage even when
    // a seek changes which channels are present.
    scratch.channels.clear();
    for (const auto& [channel, handle] : definition.channels) {
        const auto value = scratch.buffer.read(handle);
        if (value.is_error()) {
            scratch.channels.clear();
            return R::failure({{"motion.evaluation_failed", value.error().message}});
        }
        if (value.is_present())
            scratch.channels.push_back({&channel, value.value()});
    }
    scratch.clips.clear();
    if (!definition.clips.empty()) {
        const auto ms = static_cast<double>(phase.value().nanoseconds()) / 1'000'000.;
        for (const auto& entry : definition.clips) {
            if (ms < entry.start || ms > entry.end ||
                (ms == entry.end && entry.end != definition.duration_ms))
                continue;
            const auto local = ms - static_cast<double>(entry.start);
            const auto remaining = static_cast<double>(entry.end) - ms;
            const auto in =
                entry.clip.fade_in_ms ? local / static_cast<double>(entry.clip.fade_in_ms) : 1.;
            const auto out = entry.clip.fade_out_ms
                                 ? remaining / static_cast<double>(entry.clip.fade_out_ms)
                                 : 1.;
            const auto weight = entry.clip.weight * std::min({in, out, 1.});
            if (weight > 0)
                scratch.clips.push_back(
                    {&entry.clip, local / 1000. * entry.clip.playback_rate, weight});
        }
    }
    return R::success({definition.blend, scratch.channels, scratch.clips});
}

Result<MotionTrackSample, Diagnostics> evaluate_motion_track_at(const MotionTrack& track,
                                                                double time_ms)
{
    using R = Result<MotionTrackSample, Diagnostics>;
    if (!std::isfinite(time_ms))
        return R::failure({{"motion.invalid_time", "Motion Track evaluation time must be finite"}});
    auto prepared = prepare_motion_track(track);
    if (!prepared)
        return R::failure(std::move(prepared).error());
    auto sample = prepared.value().sample_at(time_ms);
    if (!sample)
        return R::failure(std::move(sample).error());
    MotionTrackSample owned{sample.value().blend, {}};
    for (const auto& [channel, contribution] : sample.value().channels)
        owned.channels.emplace(*channel, contribution);
    for (const auto& clip : sample.value().clips)
        owned.clips.push_back({*clip.clip, clip.seconds, clip.weight});
    return R::success(std::move(owned));
}

MotionValue interpolate_input_value(const MotionValue& from, const MotionValue& to,
                                    double fraction) noexcept
{
    if (from.index() != to.index())
        return to;
    return std::visit(
        [&](const auto& left) -> MotionValue {
            using T = std::decay_t<decltype(left)>;
            const auto& right = std::get<T>(to);
            if constexpr (std::is_same_v<T, compiled::MaterialColorValue>)
                return SrgbInterpolation{}.interpolate(left, right, fraction);
            else if constexpr (std::is_same_v<T, double>)
                return std::lerp(left, right, fraction);
            else if constexpr (std::is_same_v<T, std::array<double, 2>> ||
                               std::is_same_v<T, std::array<double, 3>>) {
                T result;
                for (std::size_t i = 0; i < result.size(); ++i)
                    result[i] = std::lerp(left[i], right[i], fraction);
                return result;
            } else
                return right;
        },
        from);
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

Result<std::vector<MotionMarkerCrossing>, Diagnostics>
PreparedMotionTrack::marker_crossings(std::int64_t previous_ms, std::int64_t current_ms,
                                      bool include_start) const
{
    using R = Result<std::vector<MotionMarkerCrossing>, Diagnostics>;
    std::vector<MotionMarkerCrossing> crossings;
    if (!m_definition)
        return R::failure({{"motion.invalid_track", "Motion Track is not prepared"}});
    if (current_ms < 0 || (!include_start && previous_ms >= current_ms))
        return R::success({});
    const auto& definition = *m_definition;
    // The finite causal caller uses authored integer time, not loop transport time.
    // Clamp the query to the authored extent before canonical conversion.
    const auto from =
        include_start
            ? twink::Time::from_nanoseconds(-1)
            : authored_time(std::clamp(previous_ms, std::int64_t{-1}, definition.duration_ms));
    const auto to = authored_time(std::min(current_ms, definition.duration_ms));
    if (!m_scratch)
        m_scratch = std::make_unique<Scratch>();
    auto& buffer = m_scratch->crossings;
    const auto result = definition.timeline.marker_track().crossings(from, to, buffer);
    if (!result)
        return R::failure({{"motion.marker_crossing_failed", result.error().message}});
    crossings.reserve(buffer.size());
    for (std::size_t i = 0; i < buffer.size(); ++i) {
        const auto* marker = buffer.at(i);
        const auto* index = marker ? marker->payload<std::size_t>() : nullptr;
        if (!index || *index >= definition.markers.size())
            return R::failure({{"motion.marker_crossing_failed", "Invalid prepared marker"}});
        crossings.push_back({*index, definition.markers[*index]});
    }
    return R::success(std::move(crossings));
}

std::vector<MotionMarkerCrossing> collect_motion_marker_crossings(const MotionTrack& track,
                                                                  std::int64_t previous_ms,
                                                                  std::int64_t current_ms,
                                                                  bool include_start)
{
    auto prepared = prepare_motion_track(track);
    if (!prepared)
        return {};
    auto crossings = prepared.value().marker_crossings(previous_ms, current_ms, include_start);
    return crossings ? std::move(crossings).value() : std::vector<MotionMarkerCrossing>{};
}

} // namespace noveltea::core
