#pragma once
#ifndef NOVELTEA_CORE_AUDIO_SPATIAL_SOURCE_HPP
#define NOVELTEA_CORE_AUDIO_SPATIAL_SOURCE_HPP

#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/stage_node_key.hpp"

#include <functional>
#include <optional>
#include <string_view>
#include <variant>

namespace noveltea::core {

struct SpatialDefinitions;

// The one mounted thing a selector meant when its cue was admitted. Playback never looks for it by
// Character, by Dialogue or in another owner's Stages.
struct ActorAudioOrigin {
    ActorPresentationKey actor;
    // Set for a Stage cast, whose key repeats when one Stage is mounted twice.
    std::optional<StageMountKey> mount = std::nullopt;
    bool operator==(const ActorAudioOrigin&) const = default;
};
using AudioSpatialOrigin =
    std::variant<StageNodeKey, ActorAudioOrigin, compiled::RoomAnchorAudioSpatialBinding>;

struct AudioSpatialSource {
    // Absent only for a desired loop whose target is not presented now. It stays silent.
    std::optional<AudioSpatialOrigin> origin;
    compiled::AudioSpatialBinding binding;
    bool operator==(const AudioSpatialSource&) const = default;
};

// The member of `target` that no Project state could satisfy, or null. A Stage slot that the Room
// does not author is allowed, because a command may mount one there.
[[nodiscard]] std::optional<std::string_view> unresolved_audio_spatial_member(
    const compiled::AudioSpatialTarget& target, const SpatialDefinitions* spatial,
    const std::function<const compiled::RoomDefinition*(const RoomId&)>& find_room);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_AUDIO_SPATIAL_SOURCE_HPP
