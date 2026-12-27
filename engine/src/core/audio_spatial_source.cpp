#include "noveltea/core/audio_spatial_source.hpp"

#include "noveltea/core/spatial_stage.hpp"

#include <algorithm>
#include <type_traits>

namespace noveltea::core {

std::optional<std::string_view> unresolved_audio_spatial_member(
    const compiled::AudioSpatialTarget& target, const SpatialDefinitions* spatial,
    const std::function<const compiled::RoomDefinition*(const RoomId&)>& find_room)
{
    return std::visit(
        [&](const auto& value) -> std::optional<std::string_view> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, compiled::RoomAnchorAudioSpatialBinding>) {
                const auto* room = find_room(value.room);
                if (!room)
                    return "/room";
                return std::ranges::find(room->anchors, value.anchor, &compiled::RoomAnchor::id) !=
                               room->anchors.end()
                           ? std::nullopt
                           : std::optional<std::string_view>{"/anchorId"};
            } else if constexpr (std::is_same_v<T, compiled::StageNodeAudioSpatialBinding>) {
                // Runtime targets are public Stage Nodes, never private Composition descendants.
                if (!spatial || !value.address.composition_instances.empty() ||
                    !valid_stage_node_address(value.address))
                    return "/address";
                if (!value.room)
                    return std::nullopt;
                if (!find_room(*value.room))
                    return "/room";
                const auto mounts = spatial->room_mounts.find(*value.room);
                if (mounts == spatial->room_mounts.end())
                    return std::nullopt;
                const auto mount =
                    std::ranges::find(mounts->second, value.slot, &RoomStageMount::slot);
                return mount == mounts->second.end() ||
                               find_mounted_stage_node(*spatial, *mount, value.address)
                           ? std::nullopt
                           : std::optional<std::string_view>{"/address"};
            } else if constexpr (std::is_same_v<
                                     T, compiled::CharacterPresentationAudioSpatialBinding>) {
                const auto* cast = std::get_if<compiled::RoomCastActor>(&value.actor);
                if (!cast)
                    return std::nullopt;
                if (!find_room(cast->room))
                    return "/actor/room";
                if (!spatial)
                    return "/actor/slotId";
                const auto mounts = spatial->room_mounts.find(cast->room);
                if (mounts == spatial->room_mounts.end())
                    return "/actor/slotId";
                const auto mount =
                    std::ranges::find(mounts->second, cast->slot, &RoomStageMount::slot);
                if (mount == mounts->second.end())
                    return "/actor/slotId";
                const auto stage = spatial->stages.find(mount->stage);
                return stage != spatial->stages.end() &&
                               std::ranges::find(stage->second.cast, cast->entry,
                                                 &StageCastEntry::id) != stage->second.cast.end()
                           ? std::nullopt
                           : std::optional<std::string_view>{"/actor/entryId"};
            } else {
                return std::nullopt;
            }
        },
        target);
}

} // namespace noveltea::core

namespace noveltea::core::compiled {

bool valid_audio_spatial_binding(const AudioSpatialBinding& binding, AudioPurpose purpose,
                                 double pan)
{
    if (purpose == AudioPurpose::UiSound ||
        (binding.attenuation && !valid_attenuation(*binding.attenuation)) ||
        (binding.cone && !valid_cone(*binding.cone)))
        return false;
    if (spatial_binding_mode(binding, purpose) == AcousticMode::Pan)
        return !binding.attenuation && !binding.cone;
    return pan == 0 || !binding.mode;
}

} // namespace noveltea::core::compiled
