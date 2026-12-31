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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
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
// One owner's Camera Selection on one output of a physical mount.
struct StageCameraSelectionKey {
    StageMountKey mount;
    StageOutputKey output;
    PresentationOwner selection_owner;
    auto operator<=>(const StageCameraSelectionKey&) const = default;
};
// Sparse. An entry pins its Camera even when a lower layer selects the same one.
using StageCameraSelections = std::map<StageCameraSelectionKey, StageNodeAddress>;
// Whether an owner of this kind may select on the mount. The caller checks that a Scene or Dialogue
// can reach the mount and that a visit is live.
[[nodiscard]] inline bool valid_stage_camera_selection_owner(const PresentationOwner& selection,
                                                             const PresentationOwner& mount)
{
    if (std::holds_alternative<ScenePresentationOwner>(selection) ||
        std::holds_alternative<DialoguePresentationOwner>(selection))
        return true;
    if (std::holds_alternative<CurrentRoomPresentationOwner>(selection))
        return std::holds_alternative<CurrentRoomPresentationOwner>(mount) ||
               std::holds_alternative<RoomPresentationOwner>(mount) ||
               std::holds_alternative<ContinuousStagePresentationOwner>(mount);
    return (std::holds_alternative<ContinuousStagePresentationOwner>(selection) ||
            std::holds_alternative<SessionPresentationOwner>(selection)) &&
           selection == mount;
}
using StageLightState = std::map<StageNodeKey, LightOverride>;
using StageParameterState = std::map<StageNodeKey, StageParameterOverride>;
using StageAudioState = std::map<StageNodeKey, StageAudioOverride>;
// Sparse. An entry pins the lens even when it equals the value underneath.
using StageCameraLensState = std::map<StageNodeKey, CameraLens>;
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

// The parts of a Node that a direct change and a finite `stage-motion` take over one by one.
enum class StageNodeChannel : std::uint8_t {
    Position,
    Rotation,
    Scale,
    Lens
};
inline constexpr std::size_t stage_node_channel_count = 4;
inline constexpr std::array<StageNodeChannel, stage_node_channel_count> stage_node_channels{
    StageNodeChannel::Position, StageNodeChannel::Rotation, StageNodeChannel::Scale,
    StageNodeChannel::Lens};
enum class StageChannelWriter : std::uint8_t {
    Direct,
    Motion
};
// Serials of the latest writes per channel, or 0. Disposable, so a Save File has none. A direct
// ease yields to any later writer. A finite `stage-motion` yields only to a later direct write,
// because two tracks replace each other as whole operations.
struct StageChannelWrites {
    std::array<std::uint64_t, stage_node_channel_count> direct = {};
    std::array<std::uint64_t, stage_node_channel_count> latest = {};
    [[nodiscard]] bool superseded(StageNodeChannel channel, std::uint64_t serial,
                                  StageChannelWriter owner) const noexcept
    {
        const auto& writes = owner == StageChannelWriter::Direct ? latest : direct;
        return writes[static_cast<std::size_t>(channel)] > serial;
    }
    void merge(const StageChannelWrites& other) noexcept
    {
        for (std::size_t i = 0; i < stage_node_channel_count; ++i) {
            direct[i] = std::max(direct[i], other.direct[i]);
            latest[i] = std::max(latest[i], other.latest[i]);
        }
    }
    bool operator==(const StageChannelWrites&) const = default;
};
using StageNodeChannelWrites = std::map<StageNodeKey, StageChannelWrites>;

// One-time World aim. Exactly one of `world_point` and `node` is set. The Node is a public Node on
// the mount of the change, and only it accepts `offset`, in its local space from its pivot.
struct StageLookAt {
    std::optional<Vec3> world_point = std::nullopt;
    std::optional<StageNodeAddress> node = std::nullopt;
    std::optional<Vec3> offset = std::nullopt;
    Vec3 up{0, 1, 0};
    bool operator==(const StageLookAt&) const = default;
};
// One authored direct change of a public Stage Node. It applies `reset_all`, then `clear`, then the
// set values. Rotation stays in degrees until admission, which knows the Stage space. `reset_all`
// covers position, rotation and scale, never the lens.
struct StageTransformChange {
    std::optional<Vec3> position = std::nullopt;
    std::optional<Vec3> rotation_deg = std::nullopt;
    std::optional<Vec3> scale = std::nullopt;
    std::optional<CameraLens> lens = std::nullopt;
    std::set<StageNodeChannel> clear = {};
    bool reset_all = false;
    std::optional<StageLookAt> look_at = std::nullopt;
    // Admission solves `look_at` once and stores the parent-local result here instead.
    std::optional<Quaternion> aimed_rotation = std::nullopt;
    [[nodiscard]] bool sets(StageNodeChannel channel) const noexcept
    {
        return channel == StageNodeChannel::Position   ? position.has_value()
               : channel == StageNodeChannel::Rotation ? rotation_deg || look_at || aimed_rotation
               : channel == StageNodeChannel::Scale    ? scale.has_value()
                                                       : lens.has_value();
    }
    [[nodiscard]] bool clears(StageNodeChannel channel) const
    {
        return clear.contains(channel) || (reset_all && channel != StageNodeChannel::Lens);
    }
    [[nodiscard]] bool names(StageNodeChannel channel) const
    {
        return sets(channel) || clears(channel);
    }
    bool operator==(const StageTransformChange&) const = default;
};
// The channels that one direct change names, and the serial that it wrote them with.
struct StageDirectWrite {
    std::uint64_t serial = 0;
    std::set<StageNodeChannel> set = {};
    std::set<StageNodeChannel> clear = {};
    [[nodiscard]] bool names(StageNodeChannel channel) const
    {
        return set.contains(channel) || clear.contains(channel);
    }
    bool operator==(const StageDirectWrite&) const = default;
};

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
