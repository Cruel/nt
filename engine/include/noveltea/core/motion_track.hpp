#pragma once
#ifndef NOVELTEA_CORE_MOTION_TRACK_HPP
#define NOVELTEA_CORE_MOTION_TRACK_HPP

#include "noveltea/core/compiled_types.hpp"
#include "noveltea/core/composition_contract.hpp"
#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/motion_loop.hpp"
#include "noveltea/core/motion_policy.hpp"
#include "noveltea/core/presentation_keys.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/spatial_math.hpp"
#include "noveltea/core/stage_light.hpp"
#include "noveltea/core/stage_parameter.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace noveltea::core {

inline constexpr std::int64_t max_motion_time_ms = 86'400'000;

enum class MotionBlend {
    Replace,
    Additive
};
enum class MotionEasingPreset {
    Linear,
    QuadraticIn,
    QuadraticOut,
    QuadraticInOut,
    CubicIn,
    CubicOut,
    CubicInOut,
    QuarticIn,
    QuarticOut,
    QuarticInOut,
    QuinticIn,
    QuinticOut,
    QuinticInOut,
    SineIn,
    SineOut,
    SineInOut,
    ExponentialIn,
    ExponentialOut,
    ExponentialInOut,
    CircularIn,
    CircularOut,
    CircularInOut,
    BackIn,
    BackOut,
    BackInOut,
    BounceIn,
    BounceOut,
    BounceInOut,
    ElasticIn,
    ElasticOut,
    ElasticInOut
};
struct MotionBezier {
    double x1, y1, x2, y2;
    bool operator==(const MotionBezier&) const = default;
};
using MotionEasing = std::variant<MotionEasingPreset, MotionBezier>;
[[nodiscard]] bool valid_motion_easing(const MotionEasing& easing);
[[nodiscard]] double evaluate_motion_easing(const MotionEasing& easing, double fraction);

enum class MotionProperty {
    Position,
    Rotation,
    Scale,
    Pivot,
    Visible,
    Opacity,
    MaterialParameter,
    TextReveal,
    LightColor,
    LightGroundColor,
    LightIntensity,
    LightRange,
    LightInnerConeAngle,
    LightOuterConeAngle,
    ModelMorphWeight,
    // Compositing or Deformation. `parameter` holds the canonical path.
    StageParameter,
    // A public input of a mounted Composition. `parameter` holds the input name.
    CompositionInput,
    CharacterExpression,
    GazeEyeOffset,
    ModelClip
};
[[nodiscard]] constexpr bool is_avatar_motion_property(MotionProperty property)
{
    return property == MotionProperty::CharacterExpression ||
           property == MotionProperty::GazeEyeOffset || property == MotionProperty::ModelClip;
}
[[nodiscard]] constexpr bool is_light_motion_property(MotionProperty property)
{
    return property >= MotionProperty::LightColor &&
           property <= MotionProperty::LightOuterConeAngle;
}
[[nodiscard]] constexpr bool supports_light_motion_property(LightKind kind, MotionProperty property)
{
    switch (property) {
    case MotionProperty::LightColor:
    case MotionProperty::LightIntensity:
        return true;
    case MotionProperty::LightGroundColor:
        return kind == LightKind::Hemisphere;
    case MotionProperty::LightRange:
        return kind == LightKind::Point || kind == LightKind::Spot;
    case MotionProperty::LightInnerConeAngle:
    case MotionProperty::LightOuterConeAngle:
        return kind == LightKind::Spot;
    default:
        return false;
    }
}
// Properties that only fit a Node with the matching attachment.
[[nodiscard]] constexpr bool is_attachment_motion_property(MotionProperty property)
{
    return is_light_motion_property(property) || property == MotionProperty::StageParameter;
}
enum class MotionSpace {
    Local,
    Viewport
};
enum class MotionOscillationKind {
    Horizontal,
    Vertical,
    Scale,
    // One numeric Compositing or Deformation parameter.
    Parameter,
    // One number input of a mounted Composition.
    CompositionInput
};

// An empty path means self; otherwise the path is relative to the binding root.
struct MotionChannel {
    StageNodePath target;
    MotionProperty property;
    // Also holds the Expression ID for CharacterExpression.
    std::string parameter;
    // A binding or unambiguous imported name on the target Model: a node
    // for TRS properties, or a logical morph key for ModelMorphWeight.
    std::optional<std::string> model_node = std::nullopt;
    auto operator<=>(const MotionChannel&) const = default;
};
using MotionValue =
    std::variant<Vec3, Quaternion, bool, double, std::array<double, 2>, std::array<double, 3>,
                 std::array<double, 4>, compiled::MaterialColorValue>;
// The Stage parameter value of a StageParameter sample, or null for any other type.
[[nodiscard]] std::optional<StageParameterValue>
stage_parameter_value(const MotionValue& value) noexcept;
struct MotionKeyframe {
    std::int64_t time_ms;
    MotionValue value;
    MotionEasing easing = MotionEasingPreset::Linear;
    bool operator==(const MotionKeyframe&) const = default;
};
struct MotionKeyframes {
    MotionChannel channel;
    std::vector<MotionKeyframe> frames;
    bool operator==(const MotionKeyframes&) const = default;
};
struct MotionOscillate {
    StageNodePath target;
    MotionOscillationKind kind;
    double amplitude;
    std::int64_t period_ms;
    std::int64_t phase_offset_ms = 0;
    MotionSpace space = MotionSpace::Local;
    LayoutClockDomain clock = LayoutClockDomain::Gameplay;
    // Canonical path for Parameter, or input name for CompositionInput.
    std::string parameter = {};
    bool operator==(const MotionOscillate&) const = default;
};
struct MotionSegment;
struct MotionSequence {
    std::vector<MotionSegment> children;
    bool operator==(const MotionSequence&) const = default;
};
struct MotionParallel {
    std::vector<MotionSegment> children;
    bool operator==(const MotionParallel&) const = default;
};
struct MotionStagger {
    std::int64_t step_ms;
    std::vector<MotionSegment> children;
    // With targets, one leaf is repeated in the given order. Otherwise children
    // are offset in their authored order.
    std::vector<StageNodePath> targets;
    bool operator==(const MotionStagger&) const = default;
};
struct MotionWait {
    bool operator==(const MotionWait&) const = default;
};
struct MotionModelClip {
    StageNodePath target;
    AssetId asset;
    std::optional<std::string> clip = std::nullopt;
    std::uint8_t layer = 0;
    bool additive = false;
    std::optional<std::string> layer_mask = std::nullopt;
    MotionTrackLoop loop = MotionTrackLoop::Once;
    double playback_rate = 1;
    double weight = 1;
    std::int64_t fade_in_ms = 0;
    std::int64_t fade_out_ms = 0;
    bool operator==(const MotionModelClip&) const = default;
};
struct MotionSegment {
    std::int64_t duration_ms;
    std::variant<MotionKeyframes, MotionOscillate, MotionSequence, MotionParallel, MotionStagger,
                 MotionWait, MotionModelClip>
        body;
    bool operator==(const MotionSegment&) const = default;
};
struct MotionMarker {
    std::int64_t time_ms;
    std::string name;
    std::optional<std::variant<bool, std::int64_t, double, std::string>> payload;
    // Legacy Stage Motion cue route from #679. Typed Composition emissions
    // retain their payload construction separately until signal routing.
    std::optional<std::string> signal = std::nullopt;
    std::optional<CompositionSignalEmission> composition_signal = std::nullopt;
    bool operator==(const MotionMarker&) const = default;
};
struct MotionMarkerCrossing {
    std::size_t authored_index = 0;
    MotionMarker marker;
    bool operator==(const MotionMarkerCrossing&) const = default;
};
struct MotionTrack {
    MotionTrackId id;
    std::int64_t duration_ms;
    MotionSegment root;
    MotionTrackLoop loop = MotionTrackLoop::Once;
    MotionBlend blend = MotionBlend::Replace;
    double playback_rate = 1;
    LayoutClockDomain clock = LayoutClockDomain::Gameplay;
    std::vector<MotionMarker> markers;
    bool operator==(const MotionTrack&) const = default;
};
struct MotionChannelSample {
    MotionValue value;
    MotionSpace space = MotionSpace::Local;
    bool operator==(const MotionChannelSample&) const = default;
};
struct MotionTrackSample {
    MotionBlend blend;
    std::map<MotionChannel, MotionChannelSample> channels;
    struct Clip {
        MotionModelClip clip;
        double seconds;
        double weight;
        bool operator==(const Clip&) const = default;
    };
    std::vector<Clip> clips = {};
    bool operator==(const MotionTrackSample&) const = default;
};
struct MotionTrackContribution {
    const MotionChannel* channel;
    MotionChannelSample sample;
};
struct MotionTrackSampleView {
    MotionBlend blend;
    std::span<const MotionTrackContribution> channels;
    struct Clip {
        const MotionModelClip* clip;
        double seconds;
        double weight;
    };
    std::span<const Clip> clips = {};
};
using ModelMotionTargetResolver =
    std::function<std::optional<std::pair<std::size_t, std::uint32_t>>(const MotionChannel&)>;

// Copies share an immutable definition, but own independent lazy evaluation storage.
// A view remains valid until the next sample, assignment, move or destruction of its evaluator.
class PreparedMotionTrack {
public:
    PreparedMotionTrack();
    ~PreparedMotionTrack();
    PreparedMotionTrack(const PreparedMotionTrack&);
    PreparedMotionTrack& operator=(const PreparedMotionTrack&);
    PreparedMotionTrack(PreparedMotionTrack&&) noexcept;
    PreparedMotionTrack& operator=(PreparedMotionTrack&&) noexcept;

    [[nodiscard]] explicit operator bool() const noexcept;
    [[nodiscard]] Result<MotionTrackSampleView, Diagnostics> sample_at(double time_ms) const;
    [[nodiscard]] Result<std::vector<MotionMarkerCrossing>, Diagnostics>
    marker_crossings(std::int64_t previous_ms, std::int64_t current_ms, bool include_start) const;

private:
    struct Definition;
    struct Scratch;
    std::shared_ptr<const Definition> m_definition;
    mutable std::unique_ptr<Scratch> m_scratch;
    friend Result<PreparedMotionTrack, Diagnostics>
    prepare_motion_track(const MotionTrack&, const ModelMotionTargetResolver&);
};

[[nodiscard]] Result<PreparedMotionTrack, Diagnostics>
prepare_motion_track(const MotionTrack& track, const ModelMotionTargetResolver& resolve = {});

[[nodiscard]] Result<void, Diagnostics> validate_motion_track(const MotionTrack& track);
[[nodiscard]] Result<std::set<MotionChannel>, Diagnostics>
motion_track_channels(const MotionTrack& track);
[[nodiscard]] std::vector<MotionModelClip> motion_track_clips(const MotionTrack& track);
// One writer of a Composition Input, with the value type of its keys.
struct MotionInputWriter {
    MotionChannel channel;
    CompositionInputKind kind;
    // A key color has alpha below 1.
    bool translucent = false;
};
[[nodiscard]] Result<std::vector<MotionInputWriter>, Diagnostics>
motion_track_input_writers(const MotionTrack& track);
// Repeat overlap validation after selectors resolve, including aliases of the
// same Model Node and stagger-expanded Stage targets.
[[nodiscard]] Result<void, Diagnostics>
validate_model_motion_targets(const MotionTrack& track, const ModelMotionTargetResolver& resolve);
// Compose a sampled non-transform channel with its preceding layer.
[[nodiscard]] Result<MotionValue, Diagnostics> blend_motion_value(MotionProperty property,
                                                                  const MotionValue& base,
                                                                  const MotionValue& sample,
                                                                  MotionBlend blend);
// Blend two values of one Composition Input. Colors blend in linear light.
[[nodiscard]] MotionValue interpolate_input_value(const MotionValue& from, const MotionValue& to,
                                                  double fraction) noexcept;
[[nodiscard]] Result<MotionTrackSample, Diagnostics> evaluate_motion_track(const MotionTrack& track,
                                                                           std::int64_t time_ms);
// Continuous-time evaluation for live playback clocks (fractional milliseconds).
[[nodiscard]] Result<MotionTrackSample, Diagnostics>
evaluate_motion_track_at(const MotionTrack& track, double time_ms);
[[nodiscard]] bool motion_track_has_routable_markers(const MotionTrack& track) noexcept;
// Collect gameplay-routable marker crossings over (previous_ms, current_ms], admitting
// t = 0 on operation start when include_start is true, in deterministic (time_ms, authored_index)
// order.
[[nodiscard]] std::vector<MotionMarkerCrossing>
collect_motion_marker_crossings(const MotionTrack& track, std::int64_t previous_ms,
                                std::int64_t current_ms, bool include_start);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_MOTION_TRACK_HPP
