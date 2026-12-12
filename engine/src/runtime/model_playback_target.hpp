#pragma once

#include "noveltea/core/session_state.hpp"
#include "noveltea/core/spatial_stage.hpp"

#include <algorithm>

namespace noveltea::runtime {

struct ModelPlaybackMount {
    core::StageMountKey key;
    core::StageId stage;
};

// Playback belongs to the physical occurrence, not to each invocation alias.
// Inherited Scene and Dialogue commands must arbitrate against the exact same
// durable writer set as gameplay Lua and the underlying authored mount.
inline std::optional<ModelPlaybackMount>
resolve_model_playback_mount(const core::CompiledProject& project, const core::SessionState& state,
                             core::PresentationOwner owner, const core::StageMountSlotId& slot)
{
    const auto* spatial = project.spatial();
    if (!spatial)
        return std::nullopt;
    const auto explicit_mount =
        [&](const core::PresentationOwner& candidate) -> std::optional<ModelPlaybackMount> {
        if (const auto* mount = state.mounted_stage({candidate, slot}))
            return ModelPlaybackMount{mount->key, mount->stage};
        return std::nullopt;
    };
    if (auto mount = explicit_mount(owner))
        return mount;

    std::optional<core::RoomId> room;
    if (const auto* current = std::get_if<core::CurrentRoomPresentationOwner>(&owner)) {
        room = current->room;
    } else if (const auto* persistent = std::get_if<core::RoomPresentationOwner>(&owner)) {
        const auto current = state.current_room_presentation_owner();
        if (!current || current->room != persistent->room)
            return std::nullopt;
        room = current->room;
        owner = *current;
        if (auto mount = explicit_mount(owner))
            return mount;
    } else if (const auto* continuous =
                   std::get_if<core::ContinuousStagePresentationOwner>(&owner)) {
        return state.presentation_owner_is_active(owner)
                   ? std::optional{ModelPlaybackMount{
                         core::continuous_stage_mount_key(continuous->stage), continuous->stage}}
                   : std::nullopt;
    } else {
        const auto* scene_owner = std::get_if<core::ScenePresentationOwner>(&owner);
        const auto* dialogue_owner = std::get_if<core::DialoguePresentationOwner>(&owner);
        if (!scene_owner && !dialogue_owner)
            return std::nullopt;
        const auto invocation = scene_owner ? scene_owner->invocation : dialogue_owner->invocation;
        bool found = false;
        for (auto it = state.flow_stack().rbegin(); it != state.flow_stack().rend(); ++it) {
            const auto* scene = std::get_if<core::SceneFrame>(&*it);
            const auto* dialogue = std::get_if<core::DialogueFrame>(&*it);
            if ((scene && scene->frame_id == invocation) ||
                (dialogue && dialogue->frame_id == invocation))
                found = true;
            if (!found || !scene)
                continue;
            const core::PresentationOwner candidate =
                core::ScenePresentationOwner{scene->frame_id, scene->scene};
            if (auto mount = explicit_mount(candidate))
                return mount;
            const auto* definition = project.find_scene(scene->scene);
            if (!definition)
                return std::nullopt;
            if (const auto* staged =
                    std::get_if<core::compiled::StagedRoomSceneStage>(&definition->stage)) {
                owner = candidate;
                room = staged->room;
                break;
            }
            if (std::holds_alternative<core::compiled::BlankSceneStage>(definition->stage))
                return std::nullopt;
        }
        if (!found)
            return std::nullopt;
        if (!room) {
            const auto current = state.current_room_presentation_owner();
            if (!current)
                return std::nullopt;
            owner = *current;
            room = current->room;
            if (auto mount = explicit_mount(owner))
                return mount;
        }
    }
    if (!room)
        return std::nullopt;
    const auto record =
        std::ranges::find(state.runtime_rooms(), *room, &core::RuntimeRoomConfiguration::id);
    const auto* configuration =
        record == state.runtime_rooms().end() ? nullptr : &record->effective_configuration();
    const auto* mounts = core::room_configuration_mounts(*spatial, *room, configuration);
    if (!mounts)
        return std::nullopt;
    const auto mount = std::ranges::find(*mounts, slot, &core::RoomStageMount::slot);
    if (mount == mounts->end())
        return std::nullopt;
    return ModelPlaybackMount{core::normalize_configured_room_mount(*spatial, owner, *mount),
                              mount->stage};
}

} // namespace noveltea::runtime
