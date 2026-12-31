#pragma once
#ifndef NOVELTEA_CORE_STAGE_NODE_KEY_HPP
#define NOVELTEA_CORE_STAGE_NODE_KEY_HPP

#include "noveltea/core/compiled_types.hpp"
#include "noveltea/core/composition_value.hpp"
#include "noveltea/core/presentation_keys.hpp"
#include "noveltea/core/spatial_math.hpp"
#include "noveltea/core/stage_audio.hpp"
#include "noveltea/core/stage_light.hpp"
#include "noveltea/core/stage_parameter.hpp"
#include "noveltea/core/stage_playback.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <variant>

namespace noveltea::core {

inline constexpr std::size_t max_composition_depth = 16;
inline constexpr std::size_t max_stage_node_depth = 128;

struct DisabledStageNodeMotion {
    auto operator<=>(const DisabledStageNodeMotion&) const = default;
};
struct BoundStageNodeMotion {
    MotionTrackRef track;
    bool enabled = true;
    double playback_rate = 1.0;
    bool operator==(const BoundStageNodeMotion&) const = default;
};
using DesiredStageNodeMotion = std::variant<DisabledStageNodeMotion, BoundStageNodeMotion>;

[[nodiscard]] inline StageMountKey continuous_stage_mount_key(const StageId& stage)
{
    return {ContinuousStagePresentationOwner{stage},
            StageMountSlotId::create("continuous").value()};
}

// The generated Character idle. Authors name their own entries, so it only ever plays alone.
[[nodiscard]] inline const AmbientMotionEntryId& idle_ambient_motion_entry()
{
    static const auto id = AmbientMotionEntryId::create("idle").value();
    return id;
}

struct StageNodeKey {
    StageMountKey mount;
    StageNodeAddress address;
    auto operator<=>(const StageNodeKey&) const = default;
};

using StageOccurrenceId = SessionSequence<struct StageOccurrenceIdTag>;

// Ephemeral occurrence protects the durable instance address against remounts.
// Payload values are the effective values at emission, never authoring references.
struct MountedCompositionSignal {
    StageNodeKey instance;
    StageOccurrenceId occurrence;
    CompositionId composition;
    std::string signal;
    CompositionInputs payload;
    bool operator==(const MountedCompositionSignal&) const = default;
};

using StageDesiredState = std::map<StageNodeKey, TransformOverride>;

// The primary Camera a continuous mount carries into a `camera: inherit` Room. Camera Selections
// never change it. The offset is in the Camera parent's local space and is absent when zero.
struct InheritedStageCamera {
    StageNodeAddress camera;
    std::optional<Vec3> position_offset = std::nullopt;
    bool operator==(const InheritedStageCamera&) const = default;
};
using StageLightState = std::map<StageNodeKey, LightOverride>;
using StageParameterState = std::map<StageNodeKey, StageParameterOverride>;
using StageAudioState = std::map<StageNodeKey, StageAudioOverride>;
// Sparse durable emitting overrides for Particle Emitters.
using StageParticleEmittingState = std::map<StageNodeKey, bool>;
// Serial of the latest trigger per one-shot. Disposable, so a Save File has none.
using StageAudioTriggers = std::map<StageNodeKey, std::uint64_t>;
using ControlledStagePlaybackState = std::map<StageNodeKey, ControlledStagePlayback>;
// Holds only overridden entries. An entry that the Node does not author is an added one.
using DesiredAmbientMotion = std::map<AmbientMotionEntryId, DesiredStageNodeMotion>;
using StageMotionState = std::map<StageNodeKey, DesiredAmbientMotion>;
// Only gameplay-clock Model-targeted bound tracks carry durable elapsed phase.
// Store the binding identity as well as phase so a replacement cannot inherit
// the predecessor's elapsed time.
struct ModelMotionPhase {
    MotionTrackRef track;
    double playback_rate = 1.0;
    std::int64_t elapsed_us = 0;
    bool operator==(const ModelMotionPhase&) const = default;
};
using ModelMotionPhases = std::map<AmbientMotionEntryId, ModelMotionPhase>;
using ModelMotionPhaseState = std::map<StageNodeKey, ModelMotionPhases>;
using CompositionDesiredInputs = std::map<StageNodeKey, CompositionInputs>;
// Serial of the latest change per input. An easing owns an input only while its serial is the
// latest. Disposable, so a Save File has none.
using CompositionInputWrites = std::map<std::string, std::uint64_t>;
using StageCompositionInputWrites = std::map<StageNodeKey, CompositionInputWrites>;

[[nodiscard]] inline bool valid_stage_node_address(const StageNodeAddress& address) noexcept
{
    const auto valid_path = [](const StageNodePath& path) {
        return !path.empty() && path.size() <= max_stage_node_depth;
    };
    if (!valid_path(address.terminal) ||
        address.composition_instances.size() > max_composition_depth)
        return false;
    for (const auto& path : address.composition_instances)
        if (!valid_path(path))
            return false;
    return true;
}

[[nodiscard]] inline bool valid_stage_transform_override(const TransformOverride& value)
{
    return (!value.billboard || *value.billboard <= Billboard::Full) &&
           evaluate_transform({}, value, {}, {}).has_value();
}

[[nodiscard]] inline bool valid_ambient_playback_rate(double rate) noexcept
{
    return std::isfinite(rate) && rate > 0 && rate <= 64;
}

[[nodiscard]] inline bool valid_stage_node_motion(const DesiredStageNodeMotion& value) noexcept
{
    if (const auto* bound = std::get_if<BoundStageNodeMotion>(&value))
        return bound->track.kind <= MotionTrackRefKind::Inline &&
               valid_ambient_playback_rate(bound->playback_rate);
    return true;
}

} // namespace noveltea::core

#endif // NOVELTEA_CORE_STAGE_NODE_KEY_HPP
