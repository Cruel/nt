#pragma once
#include "model_humanoid_options.hpp"
#include "noveltea/core/compiled_project.hpp"

#include <string>
#include <utility>

namespace noveltea::script::detail::audio_spatial_options {

using namespace humanoid_options;

template<class Id> std::optional<Id> id_field(lua_State* lua, int index, const char* name)
{
    StackGuard guard(lua);
    field(lua, index, name);
    const auto value = text(lua, -1);
    if (!value)
        return std::nullopt;
    auto id = Id::create(std::string(*value));
    return id ? std::optional{std::move(id).value()} : std::nullopt;
}
// Absent fields keep their default. Any other type fails.
inline bool number_field(lua_State* lua, int index, const char* name, float& result)
{
    StackGuard guard(lua);
    field(lua, index, name);
    if (lua_isnil(lua, -1))
        return true;
    const auto value = number(lua, -1);
    if (value)
        result = *value;
    return value.has_value();
}
template<class T>
bool enum_field(lua_State* lua, int index, const char* name,
                std::initializer_list<std::pair<std::string_view, T>> names,
                std::optional<T>& result)
{
    StackGuard guard(lua);
    field(lua, index, name);
    if (lua_isnil(lua, -1))
        return true;
    const auto value = text(lua, -1);
    const auto found =
        value ? std::ranges::find(names, *value, &std::pair<std::string_view, T>::first)
              : names.end();
    if (found == names.end())
        return false;
    result = found->second;
    return true;
}

// `sampling`, `mode`, `attenuation` and `cone`. Ranges and combinations are checked by
// core::compiled::valid_audio_spatial_settings.
template<class Binding> bool settings(lua_State* lua, int index, Binding& result)
{
    StackGuard guard(lua);
    index = lua_absindex(lua, index);
    using Sampling = core::compiled::AudioSpatialSampling;
    using Falloff = core::AcousticFalloff;
    if (!enum_field<Sampling>(lua, index, "sampling",
                              {{"snapshot", Sampling::Snapshot}, {"track", Sampling::Track}},
                              result.sampling) ||
        !enum_field<core::AcousticMode>(
            lua, index, "mode",
            {{"pan", core::AcousticMode::Pan}, {"spatial", core::AcousticMode::Spatial}},
            result.mode))
        return false;
    field(lua, index, "attenuation");
    if (!lua_isnil(lua, -1)) {
        core::AcousticAttenuation value;
        std::optional<Falloff> model = value.model;
        if (!fields(lua, -1,
                    {"model", "min_distance", "max_distance", "silence_distance", "rolloff"}) ||
            !enum_field<Falloff>(lua, -1, "model",
                                 {{"inverse", Falloff::Inverse},
                                  {"linear", Falloff::Linear},
                                  {"exponential", Falloff::Exponential}},
                                 model) ||
            !number_field(lua, -1, "min_distance", value.min_distance) ||
            !number_field(lua, -1, "max_distance", value.max_distance) ||
            !number_field(lua, -1, "rolloff", value.rolloff))
            return false;
        value.model = *model;
        field(lua, -1, "silence_distance");
        if (!lua_isnil(lua, -1) && !(value.silence_distance = number(lua, -1)))
            return false;
        lua_pop(lua, 1);
        result.attenuation = value;
    }
    field(lua, index, "cone");
    if (!lua_isnil(lua, -1)) {
        core::AcousticCone value;
        if (!fields(lua, -1, {"inner_degrees", "outer_degrees", "outer_gain"}) ||
            !number_field(lua, -1, "inner_degrees", value.inner_degrees) ||
            !number_field(lua, -1, "outer_degrees", value.outer_degrees) ||
            !number_field(lua, -1, "outer_gain", value.outer_gain))
            return false;
        result.cone = value;
    }
    return true;
}

inline std::optional<core::compiled::AudioSpatialTarget> actor_target(lua_State* lua, int index)
{
    using namespace core;
    using Target = std::optional<compiled::AudioSpatialTarget>;
    StackGuard guard(lua);
    index = lua_absindex(lua, index);
    if (!lua_istable(lua, index))
        return std::nullopt;
    field(lua, index, "kind");
    const auto kind = text(lua, -1);
    const auto bound = [](auto key) -> Target {
        return compiled::CharacterPresentationAudioSpatialBinding{std::move(key)};
    };
    if (kind == "character" && fields(lua, index, {"kind", "character"})) {
        if (auto id = id_field<CharacterId>(lua, index, "character"))
            return bound(CharacterActorKey{std::move(*id)});
    } else if (kind == "room-cast" && fields(lua, index, {"kind", "room", "slot_id", "entry_id"})) {
        auto room = id_field<RoomId>(lua, index, "room");
        auto slot = id_field<StageMountSlotId>(lua, index, "slot_id");
        auto entry = id_field<StageCastEntryId>(lua, index, "entry_id");
        if (room && slot && entry)
            return bound(
                compiled::RoomCastActor{std::move(*room), std::move(*slot), std::move(*entry)});
    } else if (kind == "scoped" && fields(lua, index, {"kind", "instance_id"})) {
        if (auto id = id_field<decltype(ScopedActorKey::instance)>(lua, index, "instance_id"))
            return bound(ScopedActorKey{std::move(*id)});
    } else if (kind == "dialogue-slot" && fields(lua, index, {"kind", "slot_id"})) {
        if (auto id = id_field<DialogueStageSlotId>(lua, index, "slot_id"))
            return bound(compiled::DialogueSlotActor{std::move(*id)});
    }
    return std::nullopt;
}

// A snake_case `spatial_binding` table. Unknown fields are rejected.
inline std::optional<core::compiled::AudioSpatialBinding> binding(lua_State* lua, int index)
{
    using namespace core;
    if (!lua_istable(lua, index))
        return std::nullopt;
    StackGuard guard(lua);
    index = lua_absindex(lua, index);
    field(lua, index, "kind");
    const auto kind = text(lua, -1);
    std::optional<compiled::AudioSpatialTarget> target;
    if (kind == "scene-actor" &&
        fields(lua, index, {"kind", "slot_id", "sampling", "mode", "attenuation", "cone"})) {
        if (auto slot = id_field<ActorSlotId>(lua, index, "slot_id"))
            target = compiled::SceneActorAudioSpatialBinding{std::move(*slot)};
    } else if (kind == "room-anchor" &&
               fields(lua, index,
                      {"kind", "room", "anchor_id", "sampling", "mode", "attenuation", "cone"})) {
        auto room = id_field<RoomId>(lua, index, "room");
        auto anchor = id_field<RoomAnchorId>(lua, index, "anchor_id");
        if (room && anchor)
            target = compiled::RoomAnchorAudioSpatialBinding{std::move(*room), std::move(*anchor)};
    } else if (kind == "stage-node" && fields(lua, index,
                                              {"kind", "owner", "room", "slot_id", "address",
                                               "sampling", "mode", "attenuation", "cone"})) {
        using Owner = compiled::AudioSpatialNodeOwner;
        std::optional<Owner> owner;
        const bool known = enum_field<Owner>(lua, index, "owner",
                                             {{"invocation", Owner::Invocation},
                                              {"runtime-session", Owner::RuntimeSession},
                                              {"active-room", Owner::ActiveRoom},
                                              {"room", Owner::Room}},
                                             owner);
        auto room = id_field<RoomId>(lua, index, "room");
        field(lua, index, "room");
        const bool names_room = !lua_isnil(lua, -1);
        auto slot = id_field<StageMountSlotId>(lua, index, "slot_id");
        field(lua, index, "address");
        auto node = address(lua, -1);
        const bool by_room = owner == Owner::Room;
        if (known && slot && node && names_room == by_room && room.has_value() == by_room)
            target = compiled::StageNodeAudioSpatialBinding{owner, std::move(room),
                                                            std::move(*slot), std::move(*node)};
    } else if (kind == "character-presentation" &&
               fields(lua, index, {"kind", "actor", "sampling", "mode", "attenuation", "cone"})) {
        field(lua, index, "actor");
        target = actor_target(lua, -1);
    }
    if (!target)
        return std::nullopt;
    compiled::AudioSpatialBinding result{std::move(*target)};
    return settings(lua, index, result) ? std::optional{std::move(result)} : std::nullopt;
}

} // namespace noveltea::script::detail::audio_spatial_options
