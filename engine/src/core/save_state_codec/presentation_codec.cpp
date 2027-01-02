#include "internal.hpp"
#include "../material_parameter_lut_json.hpp"
#include "../motion_policy_codec.hpp"
#include "../audio_filter_codec.hpp"
#include "../audio_loop_codec.hpp"

#include <limits>
#include <set>

namespace noveltea::core::save_state_codec {
namespace {

template<class Enum> jsoncons::json encode_enum(Enum value)
{
    return jsoncons::json(static_cast<std::uint8_t>(value));
}

template<class Enum>
std::optional<Enum> decode_enum(Decoder& d, const jsoncons::json& value, std::string_view pointer,
                                Enum maximum)
{
    auto number = d.unsigned_integer<std::uint8_t>(value, pointer);
    if (!number)
        return std::nullopt;
    const auto decoded = static_cast<Enum>(*number);
    if (decoded > maximum) {
        d.error(k_value, "Enumeration value is outside the supported range.", std::string(pointer));
        return std::nullopt;
    }
    return decoded;
}

std::optional<double> decode_number(Decoder& d, const jsoncons::json& value,
                                    std::string_view pointer)
{
    auto result = json_access::get<double>(value);
    if (!result || !std::isfinite(*result)) {
        d.error(k_type, "Expected a finite number.", std::string(pointer));
        return std::nullopt;
    }
    return result;
}

std::optional<std::int32_t> decode_order(Decoder& d, const jsoncons::json& value,
                                         std::string_view pointer)
{
    auto result = json_access::get<std::int32_t>(value);
    if (!result)
        d.error(k_type, "Expected a signed 32-bit integer.", std::string(pointer));
    return result;
}

std::optional<std::optional<std::string>>
decode_optional_string(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (value.is_null())
        return std::optional<std::string>{};
    auto decoded = d.string(value, pointer);
    return decoded ? std::optional<std::optional<std::string>>{std::move(*decoded)} : std::nullopt;
}

template<class Id>
std::optional<std::optional<Id>> decode_optional_id_value(Decoder& d, const jsoncons::json& value,
                                                          std::string_view pointer)
{
    auto decoded = d.optional_id<Id>(value, pointer);
    return decoded ? std::optional<std::optional<Id>>{std::move(decoded.value)} : std::nullopt;
}

jsoncons::json encode_layout_input_source(const LayoutInputSource& source)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, LayoutLiteralInput>)
                return jsoncons::json::object(
                    {{"kind", "literal"}, {"value", encode_value(value.value)}});
            else if constexpr (std::is_same_v<T, LayoutVariableBinding>)
                return jsoncons::json::object(
                    {{"kind", "variable"}, {"variable", value.variable.text()}});
            else if constexpr (std::is_same_v<T, LayoutPropertyBinding>)
                return jsoncons::json::object({{"kind", "property"},
                                               {"target", encode_property_target(value.target)},
                                               {"property", value.property.text()}});
            else
                return jsoncons::json::object(
                    {{"kind", "standard-facet"}, {"facet", encode_enum(value.facet)}});
        },
        source);
}

std::optional<LayoutInputSource> decode_layout_input_source(Decoder& d, const jsoncons::json& value,
                                                            std::string_view pointer)
{
    if (!value.is_object()) {
        d.error(k_type, "Expected a Layout input source object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = d.member(value, "kind", pointer);
    auto kind = kind_value ? d.string(*kind_value, child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "literal") {
        d.object(value, pointer, {"kind", "value"});
        const auto* literal = d.member(value, "value", pointer);
        auto decoded = literal ? decode_value(d, *literal, child(pointer, "value")) : std::nullopt;
        return decoded ? std::optional<LayoutInputSource>{LayoutLiteralInput{std::move(*decoded)}}
                       : std::nullopt;
    }
    if (*kind == "variable") {
        d.object(value, pointer, {"kind", "variable"});
        const auto* variable = d.member(value, "variable", pointer);
        auto decoded =
            variable ? d.id<PropertyId>(*variable, child(pointer, "variable")) : std::nullopt;
        return decoded
                   ? std::optional<LayoutInputSource>{LayoutVariableBinding{std::move(*decoded)}}
                   : std::nullopt;
    }
    if (*kind == "property") {
        d.object(value, pointer, {"kind", "target", "property"});
        const auto* target = d.member(value, "target", pointer);
        const auto* property = d.member(value, "property", pointer);
        auto decoded_target =
            target ? decode_property_target(d, *target, child(pointer, "target")) : std::nullopt;
        auto decoded_property =
            property ? d.id<PropertyId>(*property, child(pointer, "property")) : std::nullopt;
        return decoded_target && decoded_property
                   ? std::optional<LayoutInputSource>{LayoutPropertyBinding{
                         std::move(*decoded_target), std::move(*decoded_property)}}
                   : std::nullopt;
    }
    if (*kind == "standard-facet") {
        d.object(value, pointer, {"kind", "facet"});
        const auto* facet = d.member(value, "facet", pointer);
        auto decoded = facet ? decode_enum(d, *facet, child(pointer, "facet"),
                                           LayoutStandardFacet::GameplayPaused)
                             : std::nullopt;
        return decoded ? std::optional<LayoutInputSource>{LayoutStandardFacetBinding{*decoded}}
                       : std::nullopt;
    }
    d.error(k_value, "Unknown Layout input source kind.", std::string(child(pointer, "kind")));
    return std::nullopt;
}

jsoncons::json encode_presentation_owner(const SavedPresentationOwner& owner)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, SavedScenePresentationOwner>)
                return jsoncons::json::object({{"kind", "scene"},
                                               {"invocation", value.invocation.value},
                                               {"scene", value.scene.text()}});
            else if constexpr (std::is_same_v<T, SavedDialoguePresentationOwner>)
                return jsoncons::json::object({{"kind", "dialogue"},
                                               {"invocation", value.invocation.value},
                                               {"dialogue", value.dialogue.text()}});
            else if constexpr (std::is_same_v<T, SavedCurrentRoomPresentationOwner>)
                return jsoncons::json::object(
                    {{"kind", "current-room"}, {"room", value.room.text()}});
            else if constexpr (std::is_same_v<T, SavedRoomPresentationOwner>)
                return jsoncons::json::object({{"kind", "room"}, {"room", value.room.text()}});
            else if constexpr (std::is_same_v<T, SavedContinuousStagePresentationOwner>)
                return jsoncons::json::object(
                    {{"kind", "continuous-stage"}, {"stage", value.stage.text()}});
            else
                return jsoncons::json::object({{"kind", "session"}});
        },
        owner);
}

std::optional<SavedPresentationOwner>
decode_presentation_owner(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object()) {
        d.error(k_type, "Expected a presentation owner object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = d.member(value, "kind", pointer);
    auto kind = kind_value ? d.string(*kind_value, child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "scene") {
        d.object(value, pointer, {"kind", "invocation", "scene"});
        const auto* invocation_value = d.member(value, "invocation", pointer);
        const auto* scene_value = d.member(value, "scene", pointer);
        auto invocation =
            invocation_value ? d.unsigned_integer<std::uint64_t>(*invocation_value,
                                                                 child(pointer, "invocation"), true)
                             : std::nullopt;
        auto scene =
            scene_value ? d.id<SceneId>(*scene_value, child(pointer, "scene")) : std::nullopt;
        return invocation && scene
                   ? std::optional<SavedPresentationOwner>{SavedScenePresentationOwner{
                         SavedFlowFrameId{*invocation}, std::move(*scene)}}
                   : std::nullopt;
    }
    if (*kind == "dialogue") {
        d.object(value, pointer, {"kind", "invocation", "dialogue"});
        const auto* invocation_value = d.member(value, "invocation", pointer);
        const auto* dialogue_value = d.member(value, "dialogue", pointer);
        auto invocation =
            invocation_value ? d.unsigned_integer<std::uint64_t>(*invocation_value,
                                                                 child(pointer, "invocation"), true)
                             : std::nullopt;
        auto dialogue = dialogue_value
                            ? d.id<DialogueId>(*dialogue_value, child(pointer, "dialogue"))
                            : std::nullopt;
        return invocation && dialogue
                   ? std::optional<SavedPresentationOwner>{SavedDialoguePresentationOwner{
                         SavedFlowFrameId{*invocation}, std::move(*dialogue)}}
                   : std::nullopt;
    }
    if (*kind == "current-room" || *kind == "room") {
        d.object(value, pointer, {"kind", "room"});
        const auto* room_value = d.member(value, "room", pointer);
        auto room = room_value ? d.id<RoomId>(*room_value, child(pointer, "room")) : std::nullopt;
        if (!room)
            return std::nullopt;
        if (*kind == "current-room")
            return SavedCurrentRoomPresentationOwner{std::move(*room)};
        return SavedRoomPresentationOwner{std::move(*room)};
    }
    if (*kind == "continuous-stage") {
        d.object(value, pointer, {"kind", "stage"});
        const auto* stage_value = d.member(value, "stage", pointer);
        auto stage =
            stage_value ? d.id<StageId>(*stage_value, child(pointer, "stage")) : std::nullopt;
        if (stage)
            return SavedContinuousStagePresentationOwner{std::move(*stage)};
        return std::nullopt;
    }
    if (*kind == "session") {
        d.object(value, pointer, {"kind"});
        return SavedSessionPresentationOwner{};
    }
    d.error(k_variant, "Unknown presentation owner kind '" + *kind + "'.", child(pointer, "kind"));
    return std::nullopt;
}

jsoncons::json encode_stage_path(const StageNodePath& path)
{
    jsoncons::json result = jsoncons::json::array();
    for (const auto& id : path)
        result.push_back(id.text());
    return result;
}

std::optional<StageNodePath> decode_stage_path(Decoder& d, const jsoncons::json& value,
                                               std::string_view pointer)
{
    if (!value.is_array() || value.empty() || value.size() > max_stage_node_depth) {
        d.error(k_value, "Expected a nonempty bounded Stage Node path.", std::string(pointer));
        return std::nullopt;
    }
    StageNodePath path;
    for (std::size_t i = 0; i < value.size(); ++i) {
        const auto* elem = json_access::element(value, i);
        auto id = elem ? d.id<StageNodeId>(*elem, child(pointer, std::to_string(i))) : std::nullopt;
        if (!id)
            return std::nullopt;
        path.push_back(std::move(*id));
    }
    return path;
}

jsoncons::json encode_stage_address(const StageNodeAddress& address)
{
    jsoncons::json instances = jsoncons::json::array();
    for (const auto& path : address.composition_instances)
        instances.push_back(encode_stage_path(path));
    return jsoncons::json::object({{"compositionInstances", std::move(instances)},
                                   {"terminal", encode_stage_path(address.terminal)}});
}

std::optional<StageNodeAddress> decode_stage_address(Decoder& d, const jsoncons::json& value,
                                                     std::string_view pointer)
{
    if (!d.object(value, pointer, {"compositionInstances", "terminal"}))
        return std::nullopt;
    const auto* instances = d.member(value, "compositionInstances", pointer);
    const auto* terminal = d.member(value, "terminal", pointer);
    if (!instances || !terminal)
        return std::nullopt;
    const auto instances_pointer = child(pointer, "compositionInstances");
    if (!instances->is_array() || instances->size() > max_composition_depth) {
        d.error(k_value, "Expected a bounded Composition instance path list.", instances_pointer);
        return std::nullopt;
    }
    StageNodeAddress result;
    for (std::size_t i = 0; i < instances->size(); ++i) {
        const auto* elem = json_access::element(*instances, i);
        auto path = elem ? decode_stage_path(d, *elem, child(instances_pointer, std::to_string(i)))
                         : std::nullopt;
        if (!path)
            return std::nullopt;
        result.composition_instances.push_back(std::move(*path));
    }
    auto path = decode_stage_path(d, *terminal, child(pointer, "terminal"));
    if (!path)
        return std::nullopt;
    result.terminal = std::move(*path);
    return result;
}

template<std::size_t N>
std::optional<std::array<float, N>> decode_stage_vector(Decoder& d, const jsoncons::json& value,
                                                        std::string_view pointer)
{
    if (!value.is_array() || value.size() != N) {
        d.error(k_value, "Invalid Stage transform vector length.", std::string(pointer));
        return std::nullopt;
    }
    std::array<float, N> result{};
    for (std::size_t i = 0; i < N; ++i) {
        const auto entry_pointer = child(pointer, std::to_string(i));
        const auto* elem = json_access::element(value, i);
        auto number = elem ? decode_number(d, *elem, entry_pointer) : std::nullopt;
        if (!number)
            return std::nullopt;
        if (std::abs(*number) > std::numeric_limits<float>::max()) {
            d.error(k_value, "Stage transform exceeds the finite float range.", entry_pointer);
            return std::nullopt;
        }
        result[i] = static_cast<float>(*number);
    }
    return result;
}

jsoncons::json encode_stage_transform(const TransformOverride& value)
{
    const auto vector = [](const std::optional<Vec3>& v) -> jsoncons::json {
        return v ? jsoncons::json::array({v->x, v->y, v->z}) : jsoncons::json::null();
    };
    return jsoncons::json::object(
        {{"position", vector(value.position)},
         {"rotation", value.rotation ? jsoncons::json::array({value.rotation->x, value.rotation->y,
                                                              value.rotation->z, value.rotation->w})
                                     : jsoncons::json::null()},
         {"scale", vector(value.scale)},
         {"pivot", vector(value.pivot)},
         {"billboard", value.billboard ? encode_enum(*value.billboard) : jsoncons::json::null()}});
}

std::optional<TransformOverride> decode_stage_transform(Decoder& d, const jsoncons::json& value,
                                                        std::string_view pointer)
{
    if (!d.object(value, pointer, {"position", "rotation", "scale", "pivot", "billboard"}))
        return std::nullopt;
    TransformOverride result;
    const auto vector = [&](std::string_view field, std::optional<Vec3>& out) {
        const auto* entry = d.member(value, field, pointer);
        if (!entry)
            return false;
        if (entry->is_null())
            return true;
        auto decoded = decode_stage_vector<3>(d, *entry, child(pointer, field));
        if (!decoded)
            return false;
        out = Vec3{(*decoded)[0], (*decoded)[1], (*decoded)[2]};
        return true;
    };
    if (!vector("position", result.position) || !vector("scale", result.scale) ||
        !vector("pivot", result.pivot))
        return std::nullopt;
    const auto* rotation = d.member(value, "rotation", pointer);
    const auto* billboard = d.member(value, "billboard", pointer);
    if (!rotation || !billboard)
        return std::nullopt;
    if (!rotation->is_null()) {
        auto q = decode_stage_vector<4>(d, *rotation, child(pointer, "rotation"));
        if (!q)
            return std::nullopt;
        result.rotation = Quaternion{(*q)[0], (*q)[1], (*q)[2], (*q)[3]};
    }
    if (!billboard->is_null()) {
        result.billboard = decode_enum(d, *billboard, child(pointer, "billboard"), Billboard::Full);
        if (!result.billboard)
            return std::nullopt;
    }
    if (!valid_stage_transform_override(result) || result == TransformOverride{}) {
        d.error(k_value, "Invalid or empty desired Stage transform.", std::string(pointer));
        return std::nullopt;
    }
    return result;
}

jsoncons::json encode_actor_key(const SavedActorPresentationKey& key)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, CharacterActorKey>)
                return jsoncons::json::object(
                    {{"kind", "character"}, {"character", value.character.text()}});
            else if constexpr (std::is_same_v<T, RoomCastActorKey>)
                return jsoncons::json::object({{"kind", "room-cast"},
                                               {"room", value.room.text()},
                                               {"entry", value.entry.text()}});
            else if constexpr (std::is_same_v<T, SavedSceneActorKey>)
                return jsoncons::json::object({{"kind", "scene"},
                                               {"owner", encode_presentation_owner(value.owner)},
                                               {"slot", value.slot.text()}});
            else
                return jsoncons::json::object(
                    {{"kind", "scoped"}, {"instance", value.instance.text()}});
        },
        key);
}

std::optional<SavedActorPresentationKey> decode_actor_key(Decoder& d, const jsoncons::json& value,
                                                          std::string_view pointer)
{
    if (!value.is_object()) {
        d.error(k_type, "Expected an actor key object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = d.member(value, "kind", pointer);
    auto kind = kind_value ? d.string(*kind_value, child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "character") {
        d.object(value, pointer, {"kind", "character"});
        const auto* character_value = d.member(value, "character", pointer);
        auto character = character_value
                             ? d.id<CharacterId>(*character_value, child(pointer, "character"))
                             : std::nullopt;
        return character ? std::optional<SavedActorPresentationKey>{CharacterActorKey{
                               std::move(*character)}}
                         : std::nullopt;
    }
    if (*kind == "room-cast") {
        d.object(value, pointer, {"kind", "room", "entry"});
        const auto* room_value = d.member(value, "room", pointer);
        const auto* entry_value = d.member(value, "entry", pointer);
        auto room = room_value ? d.id<RoomId>(*room_value, child(pointer, "room")) : std::nullopt;
        auto entry = entry_value ? d.id<RoomCastEntryId>(*entry_value, child(pointer, "entry"))
                                 : std::nullopt;
        return room && entry ? std::optional<SavedActorPresentationKey>{RoomCastActorKey{
                                   std::move(*room), std::move(*entry)}}
                             : std::nullopt;
    }
    if (*kind == "scene") {
        d.object(value, pointer, {"kind", "owner", "slot"});
        const auto* owner_value = d.member(value, "owner", pointer);
        const auto* slot_value = d.member(value, "slot", pointer);
        auto owner = owner_value
                         ? decode_presentation_owner(d, *owner_value, child(pointer, "owner"))
                         : std::nullopt;
        auto slot =
            slot_value ? d.id<ActorSlotId>(*slot_value, child(pointer, "slot")) : std::nullopt;
        const auto* scene_owner =
            owner ? std::get_if<SavedScenePresentationOwner>(&*owner) : nullptr;
        return scene_owner && slot ? std::optional<SavedActorPresentationKey>{SavedSceneActorKey{
                                         *scene_owner, std::move(*slot)}}
                                   : std::nullopt;
    }
    if (*kind == "scoped") {
        d.object(value, pointer, {"kind", "instance"});
        const auto* instance_value = d.member(value, "instance", pointer);
        auto instance = instance_value ? d.id<StrongId<ScopedActorInstanceTag>>(
                                             *instance_value, child(pointer, "instance"))
                                       : std::nullopt;
        return instance
                   ? std::optional<SavedActorPresentationKey>{ScopedActorKey{std::move(*instance)}}
                   : std::nullopt;
    }
    d.error(k_variant, "Unknown actor key kind '" + *kind + "'.", child(pointer, "kind"));
    return std::nullopt;
}

jsoncons::json
encode_audio_spatial_binding(const std::optional<compiled::AudioSpatialBinding>& source)
{
    if (!source)
        return jsoncons::json::null();
    jsoncons::json result = std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, compiled::SceneActorAudioSpatialBinding>) {
                return jsoncons::json::object(
                    {{"kind", "scene-actor"}, {"slotId", value.slot.text()}});
            } else if constexpr (std::is_same_v<T, compiled::RoomAnchorAudioSpatialBinding>) {
                return jsoncons::json::object({{"kind", "room-anchor"},
                                               {"room", value.room.text()},
                                               {"anchorId", value.anchor.text()}});
            } else if constexpr (std::is_same_v<T, compiled::StageNodeAudioSpatialBinding>) {
                jsoncons::json node =
                    jsoncons::json::object({{"kind", "stage-node"},
                                            {"slotId", value.slot.text()},
                                            {"address", encode_stage_address(value.address)}});
                if (value.owner)
                    node["owner"] = [&] {
                        switch (*value.owner) {
                        case compiled::AudioSpatialNodeOwner::Invocation:
                            return "invocation";
                        case compiled::AudioSpatialNodeOwner::RuntimeSession:
                            return "runtime-session";
                        case compiled::AudioSpatialNodeOwner::ActiveRoom:
                            return "active-room";
                        case compiled::AudioSpatialNodeOwner::Room:
                            break;
                        }
                        return "room";
                    }();
                if (value.room)
                    node["room"] = value.room->text();
                return node;
            } else {
                return jsoncons::json::object(
                    {{"kind", "character-presentation"},
                     {"actor",
                      std::visit(
                          [](const auto& key) -> jsoncons::json {
                              using K = std::decay_t<decltype(key)>;
                              if constexpr (std::is_same_v<K, compiled::DialogueSlotActor>)
                                  return jsoncons::json::object(
                                      {{"kind", "dialogue-slot"}, {"slotId", key.slot.text()}});
                              else if constexpr (std::is_same_v<K, compiled::RoomCastActor>)
                                  return jsoncons::json::object({{"kind", "room-cast"},
                                                                 {"room", key.room.text()},
                                                                 {"slotId", key.slot.text()},
                                                                 {"entryId", key.entry.text()}});
                              else
                                  return encode_actor_key(key);
                          },
                          value.actor)}});
            }
        },
        source->target);
    if (source->mode)
        result["mode"] = *source->mode == AcousticMode::Pan ? "pan" : "spatial";
    if (const auto& a = source->attenuation) {
        jsoncons::json value = jsoncons::json::object(
            {{"model", a->model == AcousticFalloff::Inverse  ? "inverse"
                       : a->model == AcousticFalloff::Linear ? "linear"
                                                             : "exponential"},
             {"minDistance", a->min_distance},
             {"maxDistance", a->max_distance},
             {"rolloff", a->rolloff}});
        if (a->silence_distance)
            value["silenceDistance"] = *a->silence_distance;
        result["attenuation"] = std::move(value);
    }
    if (const auto& cone = source->cone)
        result["cone"] = jsoncons::json::object({{"innerDegrees", cone->inner_degrees},
                                                 {"outerDegrees", cone->outer_degrees},
                                                 {"outerGain", cone->outer_gain}});
    return result;
}

std::optional<compiled::AudioSpatialTarget> decode_audio_spatial_target(Decoder& d,
                                                                        const jsoncons::json& value,
                                                                        const std::string& kind,
                                                                        std::string_view pointer)
{
    using Target = std::optional<compiled::AudioSpatialTarget>;
    if (kind == "scene-actor") {
        if (!d.object(value, pointer, {"attenuation", "cone", "kind", "mode", "slotId"}))
            return std::nullopt;
        const auto* slot_value = d.member(value, "slotId", pointer);
        auto slot =
            slot_value ? d.id<ActorSlotId>(*slot_value, child(pointer, "slotId")) : std::nullopt;
        return slot ? Target{compiled::SceneActorAudioSpatialBinding{std::move(*slot)}}
                    : std::nullopt;
    }
    if (kind == "room-anchor") {
        if (!d.object(value, pointer, {"anchorId", "attenuation", "cone", "kind", "mode", "room"}))
            return std::nullopt;
        const auto* room_value = d.member(value, "room", pointer);
        const auto* anchor_value = d.member(value, "anchorId", pointer);
        auto room = room_value ? d.id<RoomId>(*room_value, child(pointer, "room")) : std::nullopt;
        auto anchor = anchor_value ? d.id<RoomAnchorId>(*anchor_value, child(pointer, "anchorId"))
                                   : std::nullopt;
        return room && anchor ? Target{compiled::RoomAnchorAudioSpatialBinding{std::move(*room),
                                                                               std::move(*anchor)}}
                              : std::nullopt;
    }
    if (kind == "stage-node") {
        if (!d.object(
                value, pointer,
                {"address", "attenuation", "cone", "kind", "mode", "owner", "room", "slotId"}))
            return std::nullopt;
        compiled::AudioSpatialNodeOwner owner{};
        const auto* owner_value = json_access::member(value, "owner");
        if (owner_value) {
            const auto name = d.string(*owner_value, child(pointer, "owner"));
            if (!name)
                return std::nullopt;
            if (*name == "invocation")
                owner = compiled::AudioSpatialNodeOwner::Invocation;
            else if (*name == "runtime-session")
                owner = compiled::AudioSpatialNodeOwner::RuntimeSession;
            else if (*name == "room")
                owner = compiled::AudioSpatialNodeOwner::Room;
            else {
                // A saved loop names its Room, never whichever one is active.
                d.error(k_variant, "Unknown Stage Node owner '" + *name + "'.",
                        child(pointer, "owner"));
                return std::nullopt;
            }
        }
        const auto* room_value = json_access::member(value, "room");
        const auto* slot_value = d.member(value, "slotId", pointer);
        const auto* address_value = d.member(value, "address", pointer);
        if ((room_value != nullptr) !=
            (owner_value && owner == compiled::AudioSpatialNodeOwner::Room)) {
            d.error(k_value, "A Stage Node binding names a Room exactly when owner is room.",
                    child(pointer, "room"));
            return std::nullopt;
        }
        auto room = room_value ? d.id<RoomId>(*room_value, child(pointer, "room")) : std::nullopt;
        auto slot = slot_value ? d.id<StageMountSlotId>(*slot_value, child(pointer, "slotId"))
                               : std::nullopt;
        auto address = address_value
                           ? decode_stage_address(d, *address_value, child(pointer, "address"))
                           : std::nullopt;
        if (!slot || !address || (room_value && !room))
            return std::nullopt;
        return Target{compiled::StageNodeAudioSpatialBinding{
            owner_value ? std::optional{owner} : std::nullopt, std::move(room), std::move(*slot),
            std::move(*address)}};
    }
    if (kind == "character-presentation") {
        if (!d.object(value, pointer, {"actor", "attenuation", "cone", "kind", "mode"}))
            return std::nullopt;
        const auto* actor_value = d.member(value, "actor", pointer);
        const auto* actor_kind = actor_value && actor_value->is_object()
                                     ? json_access::member(*actor_value, "kind")
                                     : nullptr;
        if (actor_kind && *actor_kind == "room-cast") {
            const auto path = child(pointer, "actor");
            if (!d.object(*actor_value, path, {"entryId", "kind", "room", "slotId"}))
                return std::nullopt;
            const auto* room_value = d.member(*actor_value, "room", path);
            const auto* slot_value = d.member(*actor_value, "slotId", path);
            const auto* entry_value = d.member(*actor_value, "entryId", path);
            auto room = room_value ? d.id<RoomId>(*room_value, child(path, "room")) : std::nullopt;
            auto slot = slot_value ? d.id<StageMountSlotId>(*slot_value, child(path, "slotId"))
                                   : std::nullopt;
            auto entry = entry_value ? d.id<StageCastEntryId>(*entry_value, child(path, "entryId"))
                                     : std::nullopt;
            return room && slot && entry
                       ? Target{compiled::CharacterPresentationAudioSpatialBinding{
                             compiled::RoomCastActor{std::move(*room), std::move(*slot),
                                                     std::move(*entry)}}}
                       : std::nullopt;
        }
        auto actor =
            actor_value ? decode_actor_key(d, *actor_value, child(pointer, "actor")) : std::nullopt;
        if (!actor)
            return std::nullopt;
        return std::visit(
            [&](auto& key) -> Target {
                if constexpr (std::is_same_v<std::decay_t<decltype(key)>, SavedSceneActorKey> ||
                              std::is_same_v<std::decay_t<decltype(key)>, RoomCastActorKey>) {
                    d.error(k_variant, "Unknown bound actor key.", child(pointer, "actor"));
                    return std::nullopt;
                } else {
                    return compiled::CharacterPresentationAudioSpatialBinding{std::move(key)};
                }
            },
            *actor);
    }
    d.error(k_variant, "Unknown Audio Spatial Binding kind '" + kind + "'.",
            child(pointer, "kind"));
    return std::nullopt;
}

std::optional<std::optional<compiled::AudioSpatialBinding>>
decode_audio_spatial_binding(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (value.is_null())
        return std::optional<compiled::AudioSpatialBinding>{};
    if (!value.is_object()) {
        d.error(k_type, "Expected an Audio Spatial Binding object or null.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = d.member(value, "kind", pointer);
    auto kind = kind_value ? d.string(*kind_value, child(pointer, "kind")) : std::nullopt;
    auto target = kind ? decode_audio_spatial_target(d, value, *kind, pointer) : std::nullopt;
    if (!target)
        return std::nullopt;
    compiled::AudioSpatialBinding result{std::move(*target)};
    const auto number = [&](const jsoncons::json& record, const std::string& path,
                            std::string_view name, float& destination) {
        const auto* item = d.member(record, name, path);
        const auto parsed = item ? decode_number(d, *item, child(path, name)) : std::nullopt;
        if (parsed)
            destination = static_cast<float>(*parsed);
        return parsed.has_value();
    };
    if (const auto* item = json_access::member(value, "mode")) {
        const auto name = d.string(*item, child(pointer, "mode"));
        if (!name || (*name != "pan" && *name != "spatial")) {
            d.error(k_variant, "Unknown acoustic mode.", child(pointer, "mode"));
            return std::nullopt;
        }
        result.mode = *name == "pan" ? AcousticMode::Pan : AcousticMode::Spatial;
    }
    if (const auto* item = json_access::member(value, "attenuation")) {
        const auto path = child(pointer, "attenuation");
        AcousticAttenuation a;
        if (!d.object(*item, path,
                      {"maxDistance", "minDistance", "model", "rolloff", "silenceDistance"}))
            return std::nullopt;
        const auto* model_value = d.member(*item, "model", path);
        const auto model =
            model_value ? d.string(*model_value, child(path, "model")) : std::nullopt;
        if (!model || !number(*item, path, "minDistance", a.min_distance) ||
            !number(*item, path, "maxDistance", a.max_distance) ||
            !number(*item, path, "rolloff", a.rolloff))
            return std::nullopt;
        if (*model == "linear")
            a.model = AcousticFalloff::Linear;
        else if (*model == "exponential")
            a.model = AcousticFalloff::Exponential;
        else if (*model != "inverse") {
            d.error(k_variant, "Unknown attenuation model.", child(path, "model"));
            return std::nullopt;
        }
        if (json_access::member(*item, "silenceDistance") &&
            !number(*item, path, "silenceDistance", a.silence_distance.emplace()))
            return std::nullopt;
        result.attenuation = a;
    }
    if (const auto* item = json_access::member(value, "cone")) {
        const auto path = child(pointer, "cone");
        AcousticCone cone;
        if (!d.object(*item, path, {"innerDegrees", "outerDegrees", "outerGain"}) ||
            !number(*item, path, "innerDegrees", cone.inner_degrees) ||
            !number(*item, path, "outerDegrees", cone.outer_degrees) ||
            !number(*item, path, "outerGain", cone.outer_gain))
            return std::nullopt;
        result.cone = cone;
    }
    return std::optional{std::move(result)};
}

jsoncons::json encode_material_parameter_value(const compiled::MaterialParameterValue& value);
std::optional<compiled::MaterialParameterValue>
decode_material_parameter_value(Decoder& d, const jsoncons::json& value, std::string_view pointer);

std::string_view encode_material_application_parameter_type(compiled::MaterialParameterType type)
{
    switch (type) {
    case compiled::MaterialParameterType::Float:
        return "float";
    case compiled::MaterialParameterType::Vec2:
        return "vec2";
    case compiled::MaterialParameterType::Vec3:
        return "vec3";
    case compiled::MaterialParameterType::Vec4:
        return "vec4";
    case compiled::MaterialParameterType::Color:
        return "color";
    case compiled::MaterialParameterType::Int:
        return "int";
    case compiled::MaterialParameterType::Bool:
        return "bool";
    case compiled::MaterialParameterType::Curve:
        return "curve";
    case compiled::MaterialParameterType::Gradient:
        return "gradient";
    }
    return "float";
}

std::optional<compiled::MaterialParameterType>
decode_material_application_parameter_type(Decoder& d, const jsoncons::json& value,
                                           std::string_view pointer)
{
    auto text = d.string(value, pointer);
    if (!text)
        return std::nullopt;
    if (*text == "float")
        return compiled::MaterialParameterType::Float;
    if (*text == "vec2")
        return compiled::MaterialParameterType::Vec2;
    if (*text == "vec3")
        return compiled::MaterialParameterType::Vec3;
    if (*text == "vec4")
        return compiled::MaterialParameterType::Vec4;
    if (*text == "color")
        return compiled::MaterialParameterType::Color;
    if (*text == "int")
        return compiled::MaterialParameterType::Int;
    if (*text == "bool")
        return compiled::MaterialParameterType::Bool;
    if (*text == "curve")
        return compiled::MaterialParameterType::Curve;
    if (*text == "gradient")
        return compiled::MaterialParameterType::Gradient;
    d.error(k_variant, "Unknown Material Application parameter type '" + *text + "'.",
            std::string(pointer));
    return std::nullopt;
}

std::string_view encode_material_application_facet(compiled::MaterialApplicationStandardFacet facet)
{
    switch (facet) {
    case compiled::MaterialApplicationStandardFacet::OccurrenceTime:
        return "occurrence-time";
    case compiled::MaterialApplicationStandardFacet::PaintWidth:
        return "paint-width";
    case compiled::MaterialApplicationStandardFacet::PaintHeight:
        return "paint-height";
    case compiled::MaterialApplicationStandardFacet::ViewportWidth:
        return "viewport-width";
    case compiled::MaterialApplicationStandardFacet::ViewportHeight:
        return "viewport-height";
    case compiled::MaterialApplicationStandardFacet::CameraZoom:
        return "camera-zoom";
    }
    return "occurrence-time";
}

std::optional<compiled::MaterialApplicationStandardFacet>
decode_material_application_facet(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    auto text = d.string(value, pointer);
    if (!text)
        return std::nullopt;
    if (*text == "occurrence-time")
        return compiled::MaterialApplicationStandardFacet::OccurrenceTime;
    if (*text == "paint-width")
        return compiled::MaterialApplicationStandardFacet::PaintWidth;
    if (*text == "paint-height")
        return compiled::MaterialApplicationStandardFacet::PaintHeight;
    if (*text == "viewport-width")
        return compiled::MaterialApplicationStandardFacet::ViewportWidth;
    if (*text == "viewport-height")
        return compiled::MaterialApplicationStandardFacet::ViewportHeight;
    if (*text == "camera-zoom")
        return compiled::MaterialApplicationStandardFacet::CameraZoom;
    d.error(k_variant, "Unknown Material Application standard facet '" + *text + "'.",
            std::string(pointer));
    return std::nullopt;
}

jsoncons::json encode_material_application_parameter(
    const compiled::MaterialApplicationParameterOverride& parameter)
{
    auto source = std::visit(
        [&](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, compiled::MaterialApplicationLiteralSource>)
                return jsoncons::json::object(
                    {{"kind", "literal"}, {"value", encode_material_parameter_value(value.value)}});
            else if constexpr (std::is_same_v<T, compiled::MaterialApplicationPropertySource>)
                return jsoncons::json::object(
                    {{"kind", "property"}, {"property", value.property.text()}});
            else
                return jsoncons::json::object(
                    {{"kind", "standard-facet"},
                     {"facet", encode_material_application_facet(value.facet)}});
        },
        parameter.source);
    return jsoncons::json::object(
        {{"name", parameter.name},
         {"type", encode_material_application_parameter_type(parameter.type)},
         {"source", std::move(source)}});
}

std::optional<compiled::MaterialApplicationParameterOverride>
decode_material_application_parameter(Decoder& d, const jsoncons::json& value,
                                      std::string_view pointer)
{
    if (!d.object(value, pointer, {"name", "source", "type"}))
        return std::nullopt;
    const auto* name_value = d.member(value, "name", pointer);
    const auto* source_value = d.member(value, "source", pointer);
    const auto* type_value = d.member(value, "type", pointer);
    auto name = name_value ? d.string(*name_value, child(pointer, "name")) : std::nullopt;
    auto type = type_value ? decode_material_application_parameter_type(d, *type_value,
                                                                        child(pointer, "type"))
                           : std::nullopt;
    if (!name || !type || !source_value || !source_value->is_object())
        return std::nullopt;
    const auto source_pointer = child(pointer, "source");
    const auto* kind_value = d.member(*source_value, "kind", source_pointer);
    auto kind = kind_value ? d.string(*kind_value, child(source_pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    compiled::MaterialApplicationParameterSource source;
    if (*kind == "literal") {
        if (!d.object(*source_value, source_pointer, {"kind", "value"}))
            return std::nullopt;
        const auto* payload = d.member(*source_value, "value", source_pointer);
        auto decoded =
            payload ? decode_material_parameter_value(d, *payload, child(source_pointer, "value"))
                    : std::nullopt;
        if (!decoded)
            return std::nullopt;
        source = compiled::MaterialApplicationLiteralSource{std::move(*decoded)};
    } else if (*kind == "property") {
        if (!d.object(*source_value, source_pointer, {"kind", "property"}))
            return std::nullopt;
        const auto* property_value = d.member(*source_value, "property", source_pointer);
        auto property = property_value
                            ? d.id<PropertyId>(*property_value, child(source_pointer, "property"))
                            : std::nullopt;
        if (!property)
            return std::nullopt;
        source = compiled::MaterialApplicationPropertySource{std::move(*property)};
    } else if (*kind == "standard-facet") {
        if (!d.object(*source_value, source_pointer, {"facet", "kind"}))
            return std::nullopt;
        const auto* facet_value = d.member(*source_value, "facet", source_pointer);
        auto facet = facet_value ? decode_material_application_facet(d, *facet_value,
                                                                     child(source_pointer, "facet"))
                                 : std::nullopt;
        if (!facet)
            return std::nullopt;
        source = compiled::MaterialApplicationStandardFacetSource{*facet};
    } else {
        d.error(k_variant, "Unknown Material Application source kind '" + *kind + "'.",
                child(source_pointer, "kind"));
        return std::nullopt;
    }
    return compiled::MaterialApplicationParameterOverride{std::move(*name), *type,
                                                          std::move(source)};
}

jsoncons::json encode_background(const compiled::BackgroundPresentation& value)
{
    jsoncons::json parameters = jsoncons::json::array();
    for (const auto& parameter : value.material_parameters)
        parameters.push_back(encode_material_application_parameter(parameter));
    jsoncons::json textures = jsoncons::json::array();
    for (const auto& texture : value.material_textures)
        textures.push_back(
            jsoncons::json::object({{"name", texture.name}, {"source", texture.source.text()}}));
    return jsoncons::json::object(
        {{"asset", encode_optional_id(value.asset)},
         {"color", value.color ? jsoncons::json(*value.color) : jsoncons::json::null()},
         {"fit", encode_enum(value.fit)},
         {"material", encode_optional_id(value.material)},
         {"materialParameters", std::move(parameters)},
         {"materialTextures", std::move(textures)}});
}

std::optional<compiled::BackgroundPresentation>
decode_background(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!d.object(value, pointer,
                  {"asset", "color", "fit", "material", "materialParameters", "materialTextures"}))
        return std::nullopt;
    const auto* asset_value = d.member(value, "asset", pointer);
    const auto* color_value = d.member(value, "color", pointer);
    const auto* fit_value = d.member(value, "fit", pointer);
    const auto* material_value = d.member(value, "material", pointer);
    const auto* material_parameters_value = d.member(value, "materialParameters", pointer);
    const auto* material_textures_value = d.member(value, "materialTextures", pointer);
    auto asset = asset_value
                     ? decode_optional_id_value<AssetId>(d, *asset_value, child(pointer, "asset"))
                     : std::nullopt;
    auto color = color_value ? decode_optional_string(d, *color_value, child(pointer, "color"))
                             : std::nullopt;
    auto fit = fit_value ? decode_enum(d, *fit_value, child(pointer, "fit"),
                                       compiled::BackgroundFit::Center)
                         : std::nullopt;
    auto material =
        material_value
            ? decode_optional_id_value<MaterialId>(d, *material_value, child(pointer, "material"))
            : std::nullopt;
    auto material_parameters =
        material_parameters_value
            ? d.array<compiled::MaterialApplicationParameterOverride>(
                  *material_parameters_value, child(pointer, "materialParameters"),
                  [&](const jsoncons::json& item, const std::string& item_pointer) {
                      return decode_material_application_parameter(d, item, item_pointer);
                  })
            : std::nullopt;
    auto material_textures =
        material_textures_value
            ? d.array<compiled::MaterialApplicationTextureOverride>(
                  *material_textures_value, child(pointer, "materialTextures"),
                  [&](const jsoncons::json& item, const std::string& item_pointer)
                      -> std::optional<compiled::MaterialApplicationTextureOverride> {
                      if (!d.object(item, item_pointer, {"name", "source"}))
                          return std::nullopt;
                      const auto* name_value = d.member(item, "name", item_pointer);
                      const auto* source_value = d.member(item, "source", item_pointer);
                      auto name = name_value ? d.string(*name_value, child(item_pointer, "name"))
                                             : std::nullopt;
                      auto source =
                          source_value ? d.id<AssetId>(*source_value, child(item_pointer, "source"))
                                       : std::nullopt;
                      return name && source
                                 ? std::optional<
                                       compiled::MaterialApplicationTextureOverride>{{std::move(
                                                                                          *name),
                                                                                      std::move(
                                                                                          *source)}}
                                 : std::nullopt;
                  })
            : std::nullopt;
    if (!asset || !color || !fit || !material || !material_parameters || !material_textures)
        return std::nullopt;
    if (!*material && (!material_parameters->empty() || !material_textures->empty())) {
        d.error(k_variant, "Background Material overrides require a selected Material.",
                std::string(pointer));
        return std::nullopt;
    }
    return compiled::BackgroundPresentation{std::move(*asset),
                                            std::move(*color),
                                            *fit,
                                            std::move(*material),
                                            std::move(*material_parameters),
                                            std::move(*material_textures)};
}

jsoncons::json encode_actor_placement(const ActorLogicalPlacement& value)
{
    return jsoncons::json::object(
        {{"position", encode_enum(value.position)},
         {"offset", jsoncons::json::object({{"x", value.offset.x}, {"y", value.offset.y}})},
         {"scale", value.scale}});
}

std::optional<ActorLogicalPlacement> decode_actor_placement(Decoder& d, const jsoncons::json& value,
                                                            std::string_view pointer)
{
    if (!d.object(value, pointer, {"position", "offset", "scale"}))
        return std::nullopt;
    const auto* position_value = d.member(value, "position", pointer);
    const auto* offset_value = d.member(value, "offset", pointer);
    const auto* scale_value = d.member(value, "scale", pointer);
    auto position = position_value ? decode_enum(d, *position_value, child(pointer, "position"),
                                                 compiled::ActorPosition::Custom)
                                   : std::nullopt;
    std::optional<compiled::Vector2> offset;
    if (offset_value && d.object(*offset_value, child(pointer, "offset"), {"x", "y"})) {
        const auto offset_pointer = child(pointer, "offset");
        const auto* x_value = d.member(*offset_value, "x", offset_pointer);
        const auto* y_value = d.member(*offset_value, "y", offset_pointer);
        auto x = x_value ? decode_number(d, *x_value, child(offset_pointer, "x")) : std::nullopt;
        auto y = y_value ? decode_number(d, *y_value, child(offset_pointer, "y")) : std::nullopt;
        if (x && y)
            offset = compiled::Vector2{*x, *y};
    }
    auto scale =
        scale_value ? decode_number(d, *scale_value, child(pointer, "scale")) : std::nullopt;
    return position && offset && scale
               ? std::optional<ActorLogicalPlacement>{{*position, *offset, *scale}}
               : std::nullopt;
}

jsoncons::json encode_optional_placement(const std::optional<compiled::RoomPlacementRef>& value)
{
    return value ? jsoncons::json::object(
                       {{"room", value->room.text()}, {"placement", value->placement_id.text()}})
                 : jsoncons::json::null();
}

std::optional<std::optional<compiled::RoomPlacementRef>>
decode_optional_placement(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (value.is_null())
        return std::optional<compiled::RoomPlacementRef>{};
    if (!d.object(value, pointer, {"room", "placement"}))
        return std::nullopt;
    const auto* room_value = d.member(value, "room", pointer);
    const auto* placement_value = d.member(value, "placement", pointer);
    auto room = room_value ? d.id<RoomId>(*room_value, child(pointer, "room")) : std::nullopt;
    auto placement = placement_value
                         ? d.id<RoomPlacementId>(*placement_value, child(pointer, "placement"))
                         : std::nullopt;
    return room && placement
               ? std::optional<
                     std::optional<compiled::RoomPlacementRef>>{compiled::RoomPlacementRef{
                     std::move(*room), std::move(*placement)}}
               : std::nullopt;
}

jsoncons::json encode_rect(const compiled::NormalizedRect& value)
{
    return jsoncons::json::object(
        {{"x", value.x}, {"y", value.y}, {"width", value.width}, {"height", value.height}});
}

std::optional<compiled::NormalizedRect> decode_rect(Decoder& d, const jsoncons::json& value,
                                                    std::string_view pointer)
{
    if (!d.object(value, pointer, {"x", "y", "width", "height"}))
        return std::nullopt;
    const auto* x_value = d.member(value, "x", pointer);
    const auto* y_value = d.member(value, "y", pointer);
    const auto* width_value = d.member(value, "width", pointer);
    const auto* height_value = d.member(value, "height", pointer);
    auto x = x_value ? decode_number(d, *x_value, child(pointer, "x")) : std::nullopt;
    auto y = y_value ? decode_number(d, *y_value, child(pointer, "y")) : std::nullopt;
    auto width =
        width_value ? decode_number(d, *width_value, child(pointer, "width")) : std::nullopt;
    auto height =
        height_value ? decode_number(d, *height_value, child(pointer, "height")) : std::nullopt;
    return x && y && width && height
               ? std::optional<compiled::NormalizedRect>{{*x, *y, *width, *height}}
               : std::nullopt;
}

jsoncons::json encode_mount_key(const MountedLayoutPresentationKey& key)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, ReservedLayoutMountKey>)
                return jsoncons::json::object(
                    {{"kind", "reserved"}, {"slot", encode_enum(value.slot)}});
            else if constexpr (std::is_same_v<T, RoomOverlayLayoutMountKey>)
                return jsoncons::json::object({{"kind", "room-overlay"},
                                               {"room", value.room.text()},
                                               {"overlay", value.overlay.text()}});
            else if constexpr (std::is_same_v<T, RoomPlacementLayoutMountKey>)
                return jsoncons::json::object({{"kind", "room-placement"},
                                               {"room", value.room.text()},
                                               {"placement", value.placement.text()}});
            else
                return jsoncons::json::object(
                    {{"kind", "scoped"}, {"instance", value.instance.text()}});
        },
        key);
}

std::optional<MountedLayoutPresentationKey>
decode_mount_key(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object()) {
        d.error(k_type, "Expected a mounted Layout key object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = d.member(value, "kind", pointer);
    auto kind = kind_value ? d.string(*kind_value, child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "reserved") {
        d.object(value, pointer, {"kind", "slot"});
        const auto* slot_value = d.member(value, "slot", pointer);
        auto slot = slot_value ? decode_enum(d, *slot_value, child(pointer, "slot"),
                                             compiled::LayoutSlot::Custom)
                               : std::nullopt;
        return slot ? std::optional<MountedLayoutPresentationKey>{ReservedLayoutMountKey{*slot}}
                    : std::nullopt;
    }
    if (*kind == "room-overlay") {
        d.object(value, pointer, {"kind", "room", "overlay"});
        const auto* room_value = d.member(value, "room", pointer);
        const auto* overlay_value = d.member(value, "overlay", pointer);
        auto room = room_value ? d.id<RoomId>(*room_value, child(pointer, "room")) : std::nullopt;
        auto overlay = overlay_value
                           ? d.id<RoomOverlayId>(*overlay_value, child(pointer, "overlay"))
                           : std::nullopt;
        return room && overlay
                   ? std::optional<MountedLayoutPresentationKey>{RoomOverlayLayoutMountKey{
                         std::move(*room), std::move(*overlay)}}
                   : std::nullopt;
    }
    if (*kind == "room-placement") {
        d.object(value, pointer, {"kind", "room", "placement"});
        const auto* room_value = d.member(value, "room", pointer);
        const auto* placement_value = d.member(value, "placement", pointer);
        auto room = room_value ? d.id<RoomId>(*room_value, child(pointer, "room")) : std::nullopt;
        auto placement = placement_value
                             ? d.id<RoomPlacementId>(*placement_value, child(pointer, "placement"))
                             : std::nullopt;
        return room && placement
                   ? std::optional<MountedLayoutPresentationKey>{RoomPlacementLayoutMountKey{
                         std::move(*room), std::move(*placement)}}
                   : std::nullopt;
    }
    if (*kind == "scoped") {
        d.object(value, pointer, {"kind", "instance"});
        const auto* instance_value = d.member(value, "instance", pointer);
        auto instance = instance_value ? d.id<ScopedLayoutInstanceId>(*instance_value,
                                                                      child(pointer, "instance"))
                                       : std::nullopt;
        return instance ? std::optional<MountedLayoutPresentationKey>{ScopedLayoutMountKey{
                              std::move(*instance)}}
                        : std::nullopt;
    }
    d.error(k_variant, "Unknown mounted Layout key kind '" + *kind + "'.", child(pointer, "kind"));
    return std::nullopt;
}

jsoncons::json encode_material_parameter_value(const compiled::MaterialParameterValue& value)
{
    return std::visit(
        [](const auto& item) -> jsoncons::json {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, double>)
                return jsoncons::json::object({{"type", "float"}, {"value", item}});
            else if constexpr (std::is_same_v<T, std::array<double, 2>>)
                return jsoncons::json::object(
                    {{"type", "vec2"}, {"value", jsoncons::json::array({item[0], item[1]})}});
            else if constexpr (std::is_same_v<T, std::array<double, 3>>)
                return jsoncons::json::object(
                    {{"type", "vec3"},
                     {"value", jsoncons::json::array({item[0], item[1], item[2]})}});
            else if constexpr (std::is_same_v<T, std::array<double, 4>>)
                return jsoncons::json::object(
                    {{"type", "vec4"},
                     {"value", jsoncons::json::array({item[0], item[1], item[2], item[3]})}});
            else if constexpr (std::is_same_v<T, compiled::MaterialColorValue>)
                return jsoncons::json::object(
                    {{"type", "color"},
                     {"value", jsoncons::json::object(
                                   {{"r", item.r}, {"g", item.g}, {"b", item.b}, {"a", item.a}})}});
            else if constexpr (std::is_same_v<T, std::int64_t>)
                return jsoncons::json::object({{"type", "int"}, {"value", item}});
            else if constexpr (std::is_same_v<T, MaterialCurveValue>)
                return jsoncons::json::object(
                    {{"type", "curve"}, {"value", material_curve_to_json(item)}});
            else if constexpr (std::is_same_v<T, MaterialGradientValue>)
                return jsoncons::json::object(
                    {{"type", "gradient"}, {"value", material_gradient_to_json(item)}});
            else
                return jsoncons::json::object({{"type", "bool"}, {"value", item}});
        },
        value);
}

std::optional<compiled::MaterialParameterValue>
decode_material_parameter_value(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!d.object(value, pointer, {"type", "value"}))
        return std::nullopt;
    const auto* type_value = d.member(value, "type", pointer);
    const auto* payload = d.member(value, "value", pointer);
    auto type = type_value ? d.string(*type_value, child(pointer, "type")) : std::nullopt;
    if (!type || payload == nullptr)
        return std::nullopt;
    if (*type == "float") {
        auto number = decode_number(d, *payload, child(pointer, "value"));
        return number ? std::optional<compiled::MaterialParameterValue>{*number} : std::nullopt;
    }
    const auto decode_vector = [&](std::size_t size) -> std::optional<std::vector<double>> {
        if (!payload->is_array() || payload->size() != size) {
            d.error(k_type, "Material vector has the wrong number of components.",
                    child(pointer, "value"));
            return std::nullopt;
        }
        std::vector<double> result;
        result.reserve(size);
        for (std::size_t index = 0; index < size; ++index) {
            const auto* elem = json_access::element(*payload, index);
            auto component =
                elem
                    ? decode_number(d, *elem, child(child(pointer, "value"), std::to_string(index)))
                    : std::nullopt;
            if (!component)
                return std::nullopt;
            result.push_back(*component);
        }
        return result;
    };
    if (*type == "vec2") {
        auto decoded = decode_vector(2);
        return decoded ? std::optional<compiled::MaterialParameterValue>{std::array<double, 2>{
                             (*decoded)[0], (*decoded)[1]}}
                       : std::nullopt;
    }
    if (*type == "vec3") {
        auto decoded = decode_vector(3);
        return decoded ? std::optional<compiled::MaterialParameterValue>{std::array<double, 3>{
                             (*decoded)[0], (*decoded)[1], (*decoded)[2]}}
                       : std::nullopt;
    }
    if (*type == "vec4") {
        auto decoded = decode_vector(4);
        return decoded ? std::optional<compiled::MaterialParameterValue>{std::array<double, 4>{
                             (*decoded)[0], (*decoded)[1], (*decoded)[2], (*decoded)[3]}}
                       : std::nullopt;
    }
    if (*type == "color") {
        const auto payload_pointer = child(pointer, "value");
        if (!d.object(*payload, payload_pointer, {"a", "b", "g", "r"}))
            return std::nullopt;
        const auto component = [&](std::string_view name) -> std::optional<double> {
            const auto* member = d.member(*payload, name, payload_pointer);
            return member ? decode_number(d, *member, child(payload_pointer, name)) : std::nullopt;
        };
        auto r = component("r");
        auto g = component("g");
        auto b = component("b");
        auto a = component("a");
        return r && g && b && a
                   ? std::optional<compiled::MaterialParameterValue>{compiled::MaterialColorValue{
                         *r, *g, *b, *a}}
                   : std::nullopt;
    }
    if (*type == "int") {
        auto integer = json_access::get<std::int64_t>(*payload);
        if (!integer) {
            d.error(k_type, "Expected a signed 64-bit Material integer.", child(pointer, "value"));
            return std::nullopt;
        }
        if (!compiled::material_int_is_exact(*integer)) {
            d.error(k_value, "Material integer is outside the exact Shader range.",
                    child(pointer, "value"));
            return std::nullopt;
        }
        return compiled::MaterialParameterValue{*integer};
    }
    if (*type == "bool") {
        auto flag = d.boolean(*payload, child(pointer, "value"));
        return flag ? std::optional<compiled::MaterialParameterValue>{*flag} : std::nullopt;
    }
    if (*type == "curve") {
        if (auto curve = material_curve_from_json(*payload))
            return compiled::MaterialParameterValue{std::move(*curve)};
        d.error(k_value, "Material curve stops are invalid.", child(pointer, "value"));
        return std::nullopt;
    }
    if (*type == "gradient") {
        if (auto gradient = material_gradient_from_json(*payload))
            return compiled::MaterialParameterValue{std::move(*gradient)};
        d.error(k_value, "Material gradient stops are invalid.", child(pointer, "value"));
        return std::nullopt;
    }
    d.error(k_variant, "Unknown Material Parameter value type '" + *type + "'.",
            child(pointer, "type"));
    return std::nullopt;
}

jsoncons::json encode_material_binding(const std::optional<MaterialParameterBinding>& binding)
{
    if (!binding)
        return jsoncons::json::null();
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, MaterialPropertyBinding>)
                return jsoncons::json::object({{"kind", "property"},
                                               {"target", encode_property_target(value.target)},
                                               {"property", value.property.text()}});
            else
                return jsoncons::json::object(
                    {{"kind", "standard-facet"}, {"facet", encode_enum(value.facet)}});
        },
        *binding);
}

std::optional<std::optional<MaterialParameterBinding>>
decode_material_binding(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (value.is_null())
        return std::optional<MaterialParameterBinding>{};
    if (!value.is_object()) {
        d.error(k_type, "Expected a Material Parameter binding object or null.",
                std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = d.member(value, "kind", pointer);
    auto kind = kind_value ? d.string(*kind_value, child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "property") {
        if (!d.object(value, pointer, {"kind", "property", "target"}))
            return std::nullopt;
        const auto* target_value = d.member(value, "target", pointer);
        const auto* property_value = d.member(value, "property", pointer);
        auto target = target_value
                          ? decode_property_target(d, *target_value, child(pointer, "target"))
                          : std::nullopt;
        auto property = property_value
                            ? d.id<PropertyId>(*property_value, child(pointer, "property"))
                            : std::nullopt;
        return target && property
                   ? std::optional<
                         std::optional<MaterialParameterBinding>>{MaterialParameterBinding{
                         MaterialPropertyBinding{std::move(*target), std::move(*property)}}}
                   : std::nullopt;
    }
    if (*kind == "standard-facet") {
        if (!d.object(value, pointer, {"facet", "kind"}))
            return std::nullopt;
        const auto* facet_value = d.member(value, "facet", pointer);
        auto facet = facet_value ? decode_enum(d, *facet_value, child(pointer, "facet"),
                                               MaterialStandardFacet::CameraZoom)
                                 : std::nullopt;
        return facet ? std::optional<
                           std::optional<MaterialParameterBinding>>{MaterialParameterBinding{
                           MaterialStandardFacetBinding{*facet}}}
                     : std::nullopt;
    }
    d.error(k_variant, "Unknown Material Parameter binding kind '" + *kind + "'.",
            child(pointer, "kind"));
    return std::nullopt;
}

template<class Target> jsoncons::json encode_selection_target(const Target& target)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            if constexpr (requires { value.definition; })
                return jsoncons::json::object(
                    {{"kind", "interactable-definition"}, {"id", value.definition.text()}});
            else
                return jsoncons::json::object(
                    {{"kind", "interactable"}, {"id", value.interactable.text()}});
        },
        target);
}

template<class SelectionTarget, class DefinitionTarget, class InstanceTarget>
std::optional<SelectionTarget> decode_selection_target(Decoder& d, const jsoncons::json& value,
                                                       std::string_view pointer)
{
    if (!value.is_object()) {
        d.error(k_type, "Expected a presentation selection target object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = d.member(value, "kind", pointer);
    auto kind = kind_value ? d.string(*kind_value, child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "interactable-definition") {
        if (!d.object(value, pointer, {"id", "kind"}))
            return std::nullopt;
        const auto* id_value = d.member(value, "id", pointer);
        auto id = id_value ? d.id<InteractableDefinitionId>(*id_value, child(pointer, "id"))
                           : std::nullopt;
        return id ? std::optional<SelectionTarget>{DefinitionTarget{std::move(*id)}} : std::nullopt;
    }
    if (*kind == "interactable") {
        if (!d.object(value, pointer, {"id", "kind"}))
            return std::nullopt;
        const auto* id_value = d.member(value, "id", pointer);
        auto id =
            id_value ? d.id<InteractableInstanceId>(*id_value, child(pointer, "id")) : std::nullopt;
        return id ? std::optional<SelectionTarget>{InstanceTarget{std::move(*id)}} : std::nullopt;
    }
    d.error(k_variant, "Unknown presentation selection target kind '" + *kind + "'.",
            child(pointer, "kind"));
    return std::nullopt;
}

jsoncons::json encode_material_occurrence(const SavedMaterialOccurrence& occurrence)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, SavedMaterialWideMaterialOccurrence>)
                return jsoncons::json::object({{"kind", "material"}});
            else if constexpr (std::is_same_v<T, SavedInteractableDefinitionMaterialOccurrence>)
                return jsoncons::json::object(
                    {{"kind", "interactable-definition"}, {"id", value.definition.text()}});
            else if constexpr (std::is_same_v<T, StageNodeMaterialOccurrence>)
                return jsoncons::json::object({{"kind", "stage-node"},
                                               {"slot", value.slot.text()},
                                               {"address", encode_stage_address(value.address)}});
            else if constexpr (std::is_same_v<T, SavedInteractableMaterialOccurrence>)
                return jsoncons::json::object(
                    {{"kind", "interactable"}, {"interactable", value.interactable.text()}});
            else if constexpr (std::is_same_v<T, SavedLayoutMaterialOccurrence>)
                return jsoncons::json::object({{"kind", "layout"},
                                               {"key", encode_mount_key(value.key)},
                                               {"material", value.material.text()}});
            else
                return jsoncons::json::object(
                    {{"kind", "postprocess"}, {"instance", value.instance.text()}});
        },
        occurrence);
}

std::optional<SavedMaterialOccurrence>
decode_material_occurrence(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object()) {
        d.error(k_type, "Expected a Material occurrence object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = d.member(value, "kind", pointer);
    auto kind = kind_value ? d.string(*kind_value, child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "material") {
        d.object(value, pointer, {"kind"});
        return SavedMaterialWideMaterialOccurrence{};
    }
    if (*kind == "interactable-definition") {
        d.object(value, pointer, {"id", "kind"});
        const auto* id_value = d.member(value, "id", pointer);
        auto definition = id_value ? d.id<InteractableDefinitionId>(*id_value, child(pointer, "id"))
                                   : std::nullopt;
        return definition
                   ? std::optional<
                         SavedMaterialOccurrence>{SavedInteractableDefinitionMaterialOccurrence{
                         std::move(*definition)}}
                   : std::nullopt;
    }
    if (*kind == "stage-node") {
        if (!d.object(value, pointer, {"kind", "slot", "address"}))
            return std::nullopt;
        const auto* slot_value = d.member(value, "slot", pointer);
        const auto* address_value = d.member(value, "address", pointer);
        auto slot =
            slot_value ? d.id<StageMountSlotId>(*slot_value, child(pointer, "slot")) : std::nullopt;
        auto address = address_value
                           ? decode_stage_address(d, *address_value, child(pointer, "address"))
                           : std::nullopt;
        if (!slot || !address)
            return std::nullopt;
        return StageNodeMaterialOccurrence{std::move(*slot), std::move(*address)};
    }
    if (*kind == "interactable") {
        d.object(value, pointer, {"interactable", "kind"});
        const auto* interactable_value = d.member(value, "interactable", pointer);
        auto interactable =
            interactable_value
                ? d.id<InteractableInstanceId>(*interactable_value, child(pointer, "interactable"))
                : std::nullopt;
        return interactable
                   ? std::optional<SavedMaterialOccurrence>{SavedInteractableMaterialOccurrence{
                         std::move(*interactable)}}
                   : std::nullopt;
    }
    if (*kind == "layout") {
        d.object(value, pointer, {"key", "kind", "material"});
        const auto* key_value = d.member(value, "key", pointer);
        const auto* material_value = d.member(value, "material", pointer);
        auto key =
            key_value ? decode_mount_key(d, *key_value, child(pointer, "key")) : std::nullopt;
        auto material = material_value
                            ? d.id<MaterialId>(*material_value, child(pointer, "material"))
                            : std::nullopt;
        return key && material
                   ? std::optional<SavedMaterialOccurrence>{SavedLayoutMaterialOccurrence{
                         std::move(*key), std::move(*material)}}
                   : std::nullopt;
    }
    if (*kind == "postprocess") {
        d.object(value, pointer, {"instance", "kind"});
        const auto* instance_value = d.member(value, "instance", pointer);
        auto instance =
            instance_value
                ? d.id<PostprocessEffectInstanceId>(*instance_value, child(pointer, "instance"))
                : std::nullopt;
        return instance ? std::optional<SavedMaterialOccurrence>{SavedPostprocessMaterialOccurrence{
                              std::move(*instance)}}
                        : std::nullopt;
    }
    d.error(k_variant, "Unknown Material occurrence kind '" + *kind + "'.", child(pointer, "kind"));
    return std::nullopt;
}

jsoncons::json encode_policy(const MountedLayoutPolicy& value,
                             const LayoutScaleOverrides& scale_overrides)
{
    jsoncons::json encoded =
        jsoncons::json::object({{"plane", encode_enum(value.plane)},
                                {"order", value.local_order},
                                {"clock", encode_enum(value.clock)},
                                {"input", encode_enum(value.input)},
                                {"gameplayPause", encode_enum(value.gameplay_pause)},
                                {"visibility", encode_enum(value.visibility)},
                                {"escapeDismissal", encode_enum(value.escape_dismissal)}});
    if (value.during_modal_activity != LayoutDuringModalActivity::Hide)
        encoded.insert_or_assign("duringModalActivity", encode_enum(value.during_modal_activity));
    if (scale_overrides.ui || scale_overrides.text) {
        jsoncons::json overrides = jsoncons::json::object();
        if (scale_overrides.ui)
            overrides.insert_or_assign("ui", encode_enum(*scale_overrides.ui));
        if (scale_overrides.text)
            overrides.insert_or_assign("text", encode_enum(*scale_overrides.text));
        encoded.insert_or_assign("scaleOverrides", std::move(overrides));
    }
    return encoded;
}

struct DecodedMountedLayoutPolicy {
    MountedLayoutPolicy policy;
    LayoutScaleOverrides scale_overrides;
};

std::optional<DecodedMountedLayoutPolicy> decode_policy(Decoder& d, const jsoncons::json& value,
                                                        std::string_view pointer)
{
    if (!d.object(value, pointer,
                  {"plane", "order", "clock", "input", "gameplayPause", "visibility",
                   "escapeDismissal", "duringModalActivity", "scaleOverrides"}))
        return std::nullopt;
    const auto* plane_value = d.member(value, "plane", pointer);
    const auto* order_value = d.member(value, "order", pointer);
    const auto* clock_value = d.member(value, "clock", pointer);
    const auto* input_value = d.member(value, "input", pointer);
    const auto* pause_value = d.member(value, "gameplayPause", pointer);
    const auto* visibility_value = d.member(value, "visibility", pointer);
    const auto* escape_value = d.member(value, "escapeDismissal", pointer);
    const auto* scale_overrides_value = json_access::member(value, "scaleOverrides");
    auto plane = plane_value ? decode_enum(d, *plane_value, child(pointer, "plane"),
                                           PresentationPlane::Debug)
                             : std::nullopt;
    auto order =
        order_value ? decode_order(d, *order_value, child(pointer, "order")) : std::nullopt;
    auto clock = clock_value ? decode_enum(d, *clock_value, child(pointer, "clock"),
                                           LayoutClockDomain::UnscaledPresentation)
                             : std::nullopt;
    auto input = input_value
                     ? decode_enum(d, *input_value, child(pointer, "input"), LayoutInputMode::Modal)
                     : std::nullopt;
    auto pause = pause_value ? decode_enum(d, *pause_value, child(pointer, "gameplayPause"),
                                           GameplayPausePolicy::PauseWhileVisible)
                             : std::nullopt;
    auto visibility = visibility_value
                          ? decode_enum(d, *visibility_value, child(pointer, "visibility"),
                                        LayoutVisibility::Visible)
                          : std::nullopt;
    auto escape = escape_value ? decode_enum(d, *escape_value, child(pointer, "escapeDismissal"),
                                             EscapeDismissalPolicy::Dismiss)
                               : std::nullopt;
    // Omitted at its default, like the other optional policy fields.
    const auto* modal_value = json_access::member(value, "duringModalActivity");
    auto modal = modal_value ? decode_enum(d, *modal_value, child(pointer, "duringModalActivity"),
                                           LayoutDuringModalActivity::Visible)
                             : std::optional{LayoutDuringModalActivity::Hide};
    LayoutScaleOverrides scale_overrides;
    bool scale_overrides_ok = true;
    if (scale_overrides_value) {
        const auto scale_pointer = child(pointer, "scaleOverrides");
        scale_overrides_ok = d.object(*scale_overrides_value, scale_pointer, {"ui", "text"});
        if (scale_overrides_ok) {
            if (const auto* ui_value = json_access::member(*scale_overrides_value, "ui")) {
                auto ui = decode_enum(d, *ui_value, child(scale_pointer, "ui"),
                                      LayoutScaleInheritance::Ignore);
                if (ui)
                    scale_overrides.ui = *ui;
                else
                    scale_overrides_ok = false;
            }
            if (const auto* text_value = json_access::member(*scale_overrides_value, "text")) {
                auto text = decode_enum(d, *text_value, child(scale_pointer, "text"),
                                        LayoutScaleInheritance::Ignore);
                if (text)
                    scale_overrides.text = *text;
                else
                    scale_overrides_ok = false;
            }
        }
    }
    return plane && order && clock && input && pause && visibility && escape && modal &&
                   scale_overrides_ok
               ? std::optional<DecodedMountedLayoutPolicy>{{.policy =
                                                                {.plane = *plane,
                                                                 .local_order = *order,
                                                                 .clock = *clock,
                                                                 .input = *input,
                                                                 .gameplay_pause = *pause,
                                                                 .visibility = *visibility,
                                                                 .escape_dismissal = *escape,
                                                                 .entrance_operation = std::nullopt,
                                                                 .exit_operation = std::nullopt,
                                                                 .during_modal_activity = *modal},
                                                            .scale_overrides = scale_overrides}}
               : std::nullopt;
}

template<class T, class Decode>
std::optional<std::vector<T>> decode_required_array(Decoder& d, const jsoncons::json& value,
                                                    std::string_view pointer, Decode&& decode)
{
    if (!value.is_array()) {
        d.error(k_type, "Expected an array.", std::string(pointer));
        return std::nullopt;
    }
    std::vector<T> result;
    result.reserve(value.size());
    for (std::size_t item = 0; item < value.size(); ++item) {
        const auto* entry = json_access::element(value, item);
        auto decoded = entry ? decode(*entry, index(pointer, item)) : std::nullopt;
        if (decoded)
            result.push_back(std::move(*decoded));
    }
    return result;
}

jsoncons::json encode_presented_text(const CompiledProject& project,
                                     const std::optional<PresentedTextState>& value)
{
    if (!value)
        return jsoncons::json::null();
    std::string text = value->text;
    if (value->localized_message) {
        const MessageRealizer realizer(project.localization());
        if (const auto realized = realizer.realize(
                {value->localized_message->message_id, project.localization().source_locale,
                 value->localized_message->arguments, value->markup});
            realized)
            text = realized->text;
    }
    return jsoncons::json::object(
        {{"speaker", encode_optional_id(value->speaker)},
         {"text", std::move(text)},
         {"markup", encode_enum(value->markup)},
         {"localizedMessage", encode_captured_message(value->localized_message)}});
}

std::optional<std::optional<PresentedTextState>>
decode_presented_text(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (value.is_null())
        return std::optional<PresentedTextState>{};
    if (!d.object(value, pointer, {"speaker", "text", "markup", "localizedMessage"}))
        return std::nullopt;
    const auto* speaker_value = d.member(value, "speaker", pointer);
    const auto* text_value = d.member(value, "text", pointer);
    const auto* markup_value = d.member(value, "markup", pointer);
    const auto* localized_message_value = d.member(value, "localizedMessage", pointer);
    auto speaker = speaker_value ? decode_optional_id_value<CharacterId>(d, *speaker_value,
                                                                         child(pointer, "speaker"))
                                 : std::nullopt;
    auto text = text_value ? d.string(*text_value, child(pointer, "text")) : std::nullopt;
    auto markup = markup_value ? decode_enum(d, *markup_value, child(pointer, "markup"),
                                             TextMarkup::ActiveText)
                               : std::nullopt;
    auto localized_message = localized_message_value
                                 ? decode_captured_message(d, *localized_message_value,
                                                           child(pointer, "localizedMessage"))
                                 : std::nullopt;
    return speaker && text && markup && localized_message
               ? std::optional<std::optional<PresentedTextState>>{PresentedTextState{
                     std::move(*speaker), std::move(*text), *markup, std::move(*localized_message)}}
               : std::nullopt;
}

jsoncons::json encode_choice(const CompiledProject& project,
                             const std::optional<ActiveChoiceState>& value)
{
    if (!value)
        return jsoncons::json::null();
    const MessageRealizer realizer(project.localization());
    const auto canonical_text = [&](std::string_view current,
                                    const std::optional<CapturedMessageOccurrence>& occurrence,
                                    TextMarkup markup = TextMarkup::Plain) {
        if (!occurrence)
            return std::string(current);
        const auto realized =
            realizer.realize({occurrence->message_id, project.localization().source_locale,
                              occurrence->arguments, markup});
        return realized ? realized->text : std::string(current);
    };
    return std::visit(
        [&](const auto& choice) -> jsoncons::json {
            using T = std::decay_t<decltype(choice)>;
            jsoncons::json options = jsoncons::json::array();
            if constexpr (std::is_same_v<T, SceneChoiceState>) {
                for (const auto& option : choice.options)
                    options.push_back(jsoncons::json::object(
                        {{"option", option.option.text()},
                         {"label", canonical_text(option.label, option.localized_message)},
                         {"enabled", option.enabled},
                         {"localizedMessage", encode_captured_message(option.localized_message)}}));
                return jsoncons::json::object(
                    {{"kind", "scene"},
                     {"scene", choice.scene.text()},
                     {"step", choice.step.text()},
                     {"prompt", choice.prompt ? jsoncons::json(canonical_text(
                                                    *choice.prompt, choice.localized_prompt))
                                              : jsoncons::json::null()},
                     {"localizedPrompt", encode_captured_message(choice.localized_prompt)},
                     {"options", std::move(options)}});
            } else {
                for (const auto& option : choice.options)
                    options.push_back(jsoncons::json::object(
                        {{"edge", option.edge.text()},
                         {"label",
                          canonical_text(option.label, option.localized_message, option.markup)},
                         {"enabled", option.enabled},
                         {"markup", encode_enum(option.markup)},
                         {"localizedMessage", encode_captured_message(option.localized_message)}}));
                return jsoncons::json::object({{"kind", "dialogue"},
                                               {"dialogue", choice.dialogue.text()},
                                               {"block", choice.block.text()},
                                               {"options", std::move(options)}});
            }
        },
        *value);
}

std::optional<std::optional<ActiveChoiceState>>
decode_choice(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (value.is_null())
        return std::optional<ActiveChoiceState>{};
    if (!value.is_object()) {
        d.error(k_type, "Expected a choice object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = d.member(value, "kind", pointer);
    auto kind = kind_value ? d.string(*kind_value, child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "scene") {
        d.object(value, pointer, {"kind", "scene", "step", "prompt", "localizedPrompt", "options"});
        const auto* scene_value = d.member(value, "scene", pointer);
        const auto* step_value = d.member(value, "step", pointer);
        const auto* prompt_value = d.member(value, "prompt", pointer);
        const auto* localized_prompt_value = d.member(value, "localizedPrompt", pointer);
        const auto* options_value = d.member(value, "options", pointer);
        auto scene =
            scene_value ? d.id<SceneId>(*scene_value, child(pointer, "scene")) : std::nullopt;
        auto step =
            step_value ? d.id<SceneStepId>(*step_value, child(pointer, "step")) : std::nullopt;
        auto prompt = prompt_value
                          ? decode_optional_string(d, *prompt_value, child(pointer, "prompt"))
                          : std::nullopt;
        auto localized_prompt = localized_prompt_value
                                    ? decode_captured_message(d, *localized_prompt_value,
                                                              child(pointer, "localizedPrompt"))
                                    : std::nullopt;
        auto options =
            options_value
                ? decode_required_array<SceneChoiceOptionState>(
                      d, *options_value, child(pointer, "options"),
                      [&d](const jsoncons::json& entry, const std::string& entry_pointer)
                          -> std::optional<SceneChoiceOptionState> {
                          if (!d.object(entry, entry_pointer,
                                        {"option", "label", "enabled", "localizedMessage"}))
                              return std::nullopt;
                          const auto* option_value = d.member(entry, "option", entry_pointer);
                          const auto* label_value = d.member(entry, "label", entry_pointer);
                          const auto* enabled_value = d.member(entry, "enabled", entry_pointer);
                          const auto* localized_message_value =
                              d.member(entry, "localizedMessage", entry_pointer);
                          auto option = option_value
                                            ? d.id<SceneChoiceOptionId>(
                                                  *option_value, child(entry_pointer, "option"))
                                            : std::nullopt;
                          auto label = label_value
                                           ? d.string(*label_value, child(entry_pointer, "label"))
                                           : std::nullopt;
                          auto enabled = enabled_value ? d.boolean(*enabled_value,
                                                                   child(entry_pointer, "enabled"))
                                                       : std::nullopt;
                          auto localized_message =
                              localized_message_value
                                  ? decode_captured_message(
                                        d, *localized_message_value,
                                        child(entry_pointer, "localizedMessage"))
                                  : std::nullopt;
                          return option && label && enabled && localized_message
                                     ? std::optional<SceneChoiceOptionState>{SceneChoiceOptionState{
                                           std::move(*option), std::move(*label), *enabled,
                                           std::move(*localized_message)}}
                                     : std::nullopt;
                      })
                : std::nullopt;
        return scene && step && prompt && localized_prompt && options
                   ? std::optional<std::optional<ActiveChoiceState>>{ActiveChoiceState{
                         SceneChoiceState{std::move(*scene), std::move(*step), std::move(*prompt),
                                          std::move(*options), std::move(*localized_prompt)}}}
                   : std::nullopt;
    }
    if (*kind == "dialogue") {
        d.object(value, pointer, {"kind", "dialogue", "block", "options"});
        const auto* dialogue_value = d.member(value, "dialogue", pointer);
        const auto* block_value = d.member(value, "block", pointer);
        const auto* options_value = d.member(value, "options", pointer);
        auto dialogue = dialogue_value
                            ? d.id<DialogueId>(*dialogue_value, child(pointer, "dialogue"))
                            : std::nullopt;
        auto block = block_value ? d.id<DialogueBlockId>(*block_value, child(pointer, "block"))
                                 : std::nullopt;
        auto options =
            options_value
                ? decode_required_array<DialogueChoiceOptionState>(
                      d, *options_value, child(pointer, "options"),
                      [&d](const jsoncons::json& entry, const std::string& entry_pointer)
                          -> std::optional<DialogueChoiceOptionState> {
                          if (!d.object(entry, entry_pointer,
                                        {"edge", "label", "enabled", "markup", "localizedMessage"}))
                              return std::nullopt;
                          const auto* edge_value = d.member(entry, "edge", entry_pointer);
                          const auto* label_value = d.member(entry, "label", entry_pointer);
                          const auto* enabled_value = d.member(entry, "enabled", entry_pointer);
                          const auto* markup_value = d.member(entry, "markup", entry_pointer);
                          const auto* localized_message_value =
                              d.member(entry, "localizedMessage", entry_pointer);
                          auto edge =
                              edge_value
                                  ? d.id<DialogueEdgeId>(*edge_value, child(entry_pointer, "edge"))
                                  : std::nullopt;
                          auto label = label_value
                                           ? d.string(*label_value, child(entry_pointer, "label"))
                                           : std::nullopt;
                          auto enabled = enabled_value ? d.boolean(*enabled_value,
                                                                   child(entry_pointer, "enabled"))
                                                       : std::nullopt;
                          auto markup = markup_value ? decode_enum(d, *markup_value,
                                                                   child(entry_pointer, "markup"),
                                                                   TextMarkup::ActiveText)
                                                     : std::nullopt;
                          auto localized_message =
                              localized_message_value
                                  ? decode_captured_message(
                                        d, *localized_message_value,
                                        child(entry_pointer, "localizedMessage"))
                                  : std::nullopt;
                          return edge && label && enabled && markup && localized_message
                                     ? std::optional<
                                           DialogueChoiceOptionState>{DialogueChoiceOptionState{
                                           std::move(*edge), std::move(*label), *enabled, *markup,
                                           std::move(*localized_message)}}
                                     : std::nullopt;
                      })
                : std::nullopt;
        return dialogue && block && options
                   ? std::optional<std::optional<ActiveChoiceState>>{ActiveChoiceState{
                         DialogueChoiceState{std::move(*dialogue), std::move(*block),
                                             std::move(*options)}}}
                   : std::nullopt;
    }
    d.error(k_variant, "Unknown choice kind '" + *kind + "'.", child(pointer, "kind"));
    return std::nullopt;
}

jsoncons::json encode_layout_state_owner(const SavedLayoutStateScopeOwner& owner)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, SavedVisitLayoutStateOwner>)
                return jsoncons::json::object({{"kind", "visit"}, {"room", value.room.text()}});
            else if constexpr (std::is_same_v<T, SavedRoomLayoutStateOwner>)
                return jsoncons::json::object({{"kind", "room"}, {"room", value.room.text()}});
            else if constexpr (std::is_same_v<T, SavedFlowLayoutStateOwner>)
                return jsoncons::json::object({{"kind", "flow"}, {"flow", value.flow.value}});
            else
                return jsoncons::json::object({{"kind", "session"}});
        },
        owner);
}

std::optional<SavedLayoutStateScopeOwner>
decode_layout_state_owner(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!d.object(value, pointer, {"kind", "room", "flow"}))
        return std::nullopt;
    const auto* kind_value = d.member(value, "kind", pointer);
    auto kind = kind_value ? d.string(*kind_value, child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "visit" || *kind == "room") {
        if (!d.object(value, pointer, {"kind", "room"}))
            return std::nullopt;
        const auto* room_value = d.member(value, "room", pointer);
        auto room = room_value ? d.id<RoomId>(*room_value, child(pointer, "room")) : std::nullopt;
        if (!room)
            return std::nullopt;
        return *kind == "visit"
                   ? std::optional<SavedLayoutStateScopeOwner>{SavedVisitLayoutStateOwner{
                         std::move(*room)}}
                   : std::optional<SavedLayoutStateScopeOwner>{
                         SavedRoomLayoutStateOwner{std::move(*room)}};
    }
    if (*kind == "flow") {
        if (!d.object(value, pointer, {"kind", "flow"}))
            return std::nullopt;
        const auto* flow_value = d.member(value, "flow", pointer);
        auto flow = flow_value ? d.unsigned_integer<std::uint64_t>(*flow_value,
                                                                   child(pointer, "flow"), true)
                               : std::nullopt;
        return flow ? std::optional<SavedLayoutStateScopeOwner>{SavedFlowLayoutStateOwner{
                          SavedFlowFrameId{*flow}}}
                    : std::nullopt;
    }
    if (*kind == "session") {
        if (!d.object(value, pointer, {"kind"}))
            return std::nullopt;
        return SavedLayoutStateScopeOwner{SavedSessionLayoutStateOwner{}};
    }
    d.error(k_variant, "Unknown Layout state scope kind '" + *kind + "'.", child(pointer, "kind"));
    return std::nullopt;
}

std::optional<SavedBackgroundOverride>
decode_stage_backgrounds(Decoder& d, const jsoncons::json& entry, const std::string& entry_pointer,
                         const SavedPresentationOwner& record_owner)
{
    if (!d.object(entry, entry_pointer, {"kind", "background"}))
        return std::nullopt;
    const auto* background_value = d.member(entry, "background", entry_pointer);
    auto owner = std::optional{record_owner};
    auto background = background_value ? decode_background(d, *background_value,
                                                           child(entry_pointer, "background"))
                                       : std::nullopt;
    return owner && background
               ? std::optional<SavedBackgroundOverride>{{std::move(*owner), std::move(*background)}}
               : std::nullopt;
}

std::optional<SavedCameraView> decode_stage_camera_views(Decoder& d, const jsoncons::json& entry,
                                                         const std::string& entry_pointer,
                                                         const SavedPresentationOwner& record_owner)
{
    if (!d.object(entry, entry_pointer, {"kind", "view"}))
        return std::nullopt;
    const auto* view_value = d.member(entry, "view", entry_pointer);
    auto owner = std::optional{record_owner};
    std::optional<compiled::CameraView> view;
    if (view_value && d.object(*view_value, child(entry_pointer, "view"),
                               {"center", "rotationDegrees", "zoom"})) {
        const auto view_pointer = child(entry_pointer, "view");
        const auto* center_value = d.member(*view_value, "center", view_pointer);
        const auto* zoom_value = d.member(*view_value, "zoom", view_pointer);
        const auto* rotation_value = d.member(*view_value, "rotationDegrees", view_pointer);
        std::optional<compiled::Vector2> center;
        if (center_value && d.object(*center_value, child(view_pointer, "center"), {"x", "y"})) {
            const auto center_pointer = child(view_pointer, "center");
            const auto* x_value = d.member(*center_value, "x", center_pointer);
            const auto* y_value = d.member(*center_value, "y", center_pointer);
            auto x =
                x_value ? decode_number(d, *x_value, child(center_pointer, "x")) : std::nullopt;
            auto y =
                y_value ? decode_number(d, *y_value, child(center_pointer, "y")) : std::nullopt;
            if (x && y)
                center = compiled::Vector2{*x, *y};
        }
        auto zoom =
            zoom_value ? decode_number(d, *zoom_value, child(view_pointer, "zoom")) : std::nullopt;
        auto rotation = rotation_value ? decode_number(d, *rotation_value,
                                                       child(view_pointer, "rotationDegrees"))
                                       : std::nullopt;
        if (center && zoom && *zoom > 0.0 && rotation)
            view = compiled::CameraView{std::move(*center), *zoom, *rotation};
    }
    return owner && view ? std::optional<SavedCameraView>{{std::move(*owner), std::move(*view)}}
                         : std::nullopt;
}

std::optional<SavedActorPresentation>
decode_stage_actors(Decoder& d, const jsoncons::json& entry, const std::string& entry_pointer,
                    const SavedPresentationOwner& record_owner)
{
    if (!d.object(entry, entry_pointer,
                  {"appearance", "character", "expression", "idle", "key", "kind", "placement",
                   "pose", "presentationComplete", "profile", "visible", "weight"}))
        return std::nullopt;
    const auto* key_value = d.member(entry, "key", entry_pointer);
    const auto* character_value = d.member(entry, "character", entry_pointer);
    const auto* profile_value = d.member(entry, "profile", entry_pointer);
    const auto* pose_value = d.member(entry, "pose", entry_pointer);
    const auto* expression_value = d.member(entry, "expression", entry_pointer);
    const auto* appearance_value = d.member(entry, "appearance", entry_pointer);
    const auto* idle_value = d.member(entry, "idle", entry_pointer);
    const auto* placement_value = d.member(entry, "placement", entry_pointer);
    const auto* visible_value = d.member(entry, "visible", entry_pointer);
    const auto* complete_value = d.member(entry, "presentationComplete", entry_pointer);
    auto key =
        key_value ? decode_actor_key(d, *key_value, child(entry_pointer, "key")) : std::nullopt;
    auto owner = std::optional{record_owner};
    auto character = character_value
                         ? d.id<CharacterId>(*character_value, child(entry_pointer, "character"))
                         : std::nullopt;
    auto profile =
        profile_value
            ? d.id<CharacterPresentationProfileId>(*profile_value, child(entry_pointer, "profile"))
            : std::nullopt;
    auto pose = pose_value ? d.id<CharacterPoseId>(*pose_value, child(entry_pointer, "pose"))
                           : std::nullopt;
    auto expression =
        expression_value
            ? d.id<CharacterExpressionId>(*expression_value, child(entry_pointer, "expression"))
            : std::nullopt;
    auto appearance = appearance_value
                          ? decode_optional_id_value<CharacterAppearanceId>(
                                d, *appearance_value, child(entry_pointer, "appearance"))
                          : std::nullopt;
    auto idle = idle_value ? decode_optional_id_value<CharacterIdleId>(d, *idle_value,
                                                                       child(entry_pointer, "idle"))
                           : std::nullopt;
    auto placement = placement_value ? decode_actor_placement(d, *placement_value,
                                                              child(entry_pointer, "placement"))
                                     : std::nullopt;
    auto visible =
        visible_value ? d.boolean(*visible_value, child(entry_pointer, "visible")) : std::nullopt;
    auto complete = complete_value
                        ? d.boolean(*complete_value, child(entry_pointer, "presentationComplete"))
                        : std::nullopt;
    const auto weight = decode_expression_weight(d, entry, entry_pointer);
    return key && owner && character && profile && pose && expression && appearance && idle &&
                   placement && visible && complete && weight
               ? std::optional<SavedActorPresentation>{{std::move(*key), std::move(*owner),
                                                        std::move(*character), std::move(*profile),
                                                        std::move(*pose), std::move(*expression),
                                                        std::move(*appearance), std::move(*idle),
                                                        std::move(*placement), *visible, *complete,
                                                        *weight}}
               : std::nullopt;
}

std::optional<SavedPresentationProp> decode_stage_props(Decoder& d, const jsoncons::json& entry,
                                                        const std::string& entry_pointer,
                                                        const SavedPresentationOwner& record_owner)
{
    if (!d.object(entry, entry_pointer,
                  {"instance", "kind", "asset", "material", "placement", "bounds", "plane", "order",
                   "visible"}))
        return std::nullopt;
    const auto* instance_value = d.member(entry, "instance", entry_pointer);
    const auto* asset_value = d.member(entry, "asset", entry_pointer);
    const auto* material_value = d.member(entry, "material", entry_pointer);
    const auto* placement_value = d.member(entry, "placement", entry_pointer);
    const auto* bounds_value = d.member(entry, "bounds", entry_pointer);
    const auto* plane_value = d.member(entry, "plane", entry_pointer);
    const auto* order_value = d.member(entry, "order", entry_pointer);
    const auto* visible_value = d.member(entry, "visible", entry_pointer);
    auto instance =
        instance_value
            ? d.id<PresentationPropInstanceId>(*instance_value, child(entry_pointer, "instance"))
            : std::nullopt;
    auto owner = std::optional{record_owner};
    auto asset = asset_value ? decode_optional_id_value<AssetId>(d, *asset_value,
                                                                 child(entry_pointer, "asset"))
                             : std::nullopt;
    auto material = material_value ? decode_optional_id_value<MaterialId>(
                                         d, *material_value, child(entry_pointer, "material"))
                                   : std::nullopt;
    auto placement = placement_value ? decode_optional_placement(d, *placement_value,
                                                                 child(entry_pointer, "placement"))
                                     : std::nullopt;
    auto bounds =
        bounds_value ? decode_rect(d, *bounds_value, child(entry_pointer, "bounds")) : std::nullopt;
    auto plane = plane_value ? decode_enum(d, *plane_value, child(entry_pointer, "plane"),
                                           PresentationPlane::Debug)
                             : std::nullopt;
    auto order =
        order_value ? decode_order(d, *order_value, child(entry_pointer, "order")) : std::nullopt;
    auto visible =
        visible_value ? d.boolean(*visible_value, child(entry_pointer, "visible")) : std::nullopt;
    return instance && owner && asset && material && placement && bounds && plane && order &&
                   visible
               ? std::optional<SavedPresentationProp>{{std::move(*instance), std::move(*owner),
                                                       std::move(*asset), std::move(*material),
                                                       std::move(*placement), *bounds, *plane,
                                                       *order, *visible}}
               : std::nullopt;
}

std::optional<SavedPresentationEnvironment>
decode_stage_environments(Decoder& d, const jsoncons::json& entry, const std::string& entry_pointer,
                          const SavedPresentationOwner& record_owner)
{
    if (!d.object(entry, entry_pointer,
                  {"instance", "kind", "stopKey", "asset", "material", "bounds", "plane", "order",
                   "clock", "scrollPerSecond", "opacity", "visible"}))
        return std::nullopt;
    const auto* instance_value = d.member(entry, "instance", entry_pointer);
    const auto* stop_key_value = d.member(entry, "stopKey", entry_pointer);
    const auto* asset_value = d.member(entry, "asset", entry_pointer);
    const auto* material_value = d.member(entry, "material", entry_pointer);
    const auto* bounds_value = d.member(entry, "bounds", entry_pointer);
    const auto* plane_value = d.member(entry, "plane", entry_pointer);
    const auto* order_value = d.member(entry, "order", entry_pointer);
    const auto* clock_value = d.member(entry, "clock", entry_pointer);
    const auto* scroll_value = d.member(entry, "scrollPerSecond", entry_pointer);
    const auto* opacity_value = d.member(entry, "opacity", entry_pointer);
    const auto* visible_value = d.member(entry, "visible", entry_pointer);
    auto instance = instance_value ? d.id<PresentationEnvironmentInstanceId>(
                                         *instance_value, child(entry_pointer, "instance"))
                                   : std::nullopt;
    auto owner = std::optional{record_owner};
    auto stop_key =
        stop_key_value
            ? d.id<PresentationEnvironmentStopKey>(*stop_key_value, child(entry_pointer, "stopKey"))
            : std::nullopt;
    auto asset = asset_value ? decode_optional_id_value<AssetId>(d, *asset_value,
                                                                 child(entry_pointer, "asset"))
                             : std::nullopt;
    auto material = material_value
                        ? d.id<MaterialId>(*material_value, child(entry_pointer, "material"))
                        : std::nullopt;
    auto bounds =
        bounds_value ? decode_rect(d, *bounds_value, child(entry_pointer, "bounds")) : std::nullopt;
    auto plane = plane_value ? decode_enum(d, *plane_value, child(entry_pointer, "plane"),
                                           PresentationPlane::Debug)
                             : std::nullopt;
    auto order =
        order_value ? decode_order(d, *order_value, child(entry_pointer, "order")) : std::nullopt;
    auto clock = clock_value ? decode_enum(d, *clock_value, child(entry_pointer, "clock"),
                                           LayoutClockDomain::UnscaledPresentation)
                             : std::nullopt;
    std::optional<compiled::Vector2> scroll;
    if (scroll_value &&
        d.object(*scroll_value, child(entry_pointer, "scrollPerSecond"), {"x", "y"})) {
        const auto scroll_pointer = child(entry_pointer, "scrollPerSecond");
        const auto* x_value = d.member(*scroll_value, "x", scroll_pointer);
        const auto* y_value = d.member(*scroll_value, "y", scroll_pointer);
        auto x = x_value ? decode_number(d, *x_value, child(scroll_pointer, "x")) : std::nullopt;
        auto y = y_value ? decode_number(d, *y_value, child(scroll_pointer, "y")) : std::nullopt;
        if (x && y)
            scroll = compiled::Vector2{*x, *y};
    }
    auto opacity = opacity_value ? decode_number(d, *opacity_value, child(entry_pointer, "opacity"))
                                 : std::nullopt;
    auto visible =
        visible_value ? d.boolean(*visible_value, child(entry_pointer, "visible")) : std::nullopt;
    return instance && owner && stop_key && asset && material && bounds && plane && order &&
                   clock && scroll && opacity && visible
               ? std::optional<SavedPresentationEnvironment>{{std::move(*instance),
                                                              std::move(*owner),
                                                              std::move(*stop_key),
                                                              std::move(*asset),
                                                              std::move(*material), *bounds, *plane,
                                                              *order, *clock, *scroll, *opacity,
                                                              *visible}}
               : std::nullopt;
}

std::optional<SavedStageFeature> decode_stage_feature(Decoder& d, const jsoncons::json& entry,
                                                      const std::string& pointer,
                                                      const SavedPresentationOwner& owner)
{
    const auto* kind_value = d.member(entry, "kind", pointer);
    const auto kind = kind_value ? d.string(*kind_value, child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "sprite-background") {
        auto feature = decode_stage_backgrounds(d, entry, pointer, owner);
        if (feature)
            return SavedStageFeature{std::move(*feature)};
        return std::nullopt;
    }
    if (*kind == "camera") {
        auto feature = decode_stage_camera_views(d, entry, pointer, owner);
        if (feature)
            return SavedStageFeature{std::move(*feature)};
        return std::nullopt;
    }
    if (*kind == "sprite-track") {
        auto feature = decode_stage_actors(d, entry, pointer, owner);
        if (feature)
            return SavedStageFeature{std::move(*feature)};
        return std::nullopt;
    }
    if (*kind == "sprite-prop") {
        auto feature = decode_stage_props(d, entry, pointer, owner);
        if (feature)
            return SavedStageFeature{std::move(*feature)};
        return std::nullopt;
    }
    if (*kind == "sprite-environment") {
        auto feature = decode_stage_environments(d, entry, pointer, owner);
        if (feature)
            return SavedStageFeature{std::move(*feature)};
        return std::nullopt;
    }
    d.error(k_variant, "Unknown Stage feature kind.", child(pointer, "kind"));
    return std::nullopt;
}

jsoncons::json encode_stage_feature(const SavedStageFeature& feature)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, SavedBackgroundOverride>) {
                return jsoncons::json::object(
                    {{"kind", "sprite-background"},
                     {"background", encode_background(value.background)}});
            } else if constexpr (std::is_same_v<T, SavedCameraView>) {
                return jsoncons::json::object(
                    {{"kind", "camera"},
                     {"view", jsoncons::json::object(
                                  {{"center", jsoncons::json::object({{"x", value.view.center.x},
                                                                      {"y", value.view.center.y}})},
                                   {"zoom", value.view.zoom},
                                   {"rotationDegrees", value.view.rotation_degrees}})}});
            } else if constexpr (std::is_same_v<T, SavedActorPresentation>) {
                return with_expression_weight(
                    jsoncons::json::object({{"key", encode_actor_key(value.key)},
                                            {"kind", "sprite-track"},
                                            {"character", value.character.text()},
                                            {"profile", value.profile.text()},
                                            {"pose", value.pose.text()},
                                            {"expression", value.expression.text()},
                                            {"appearance", encode_optional_id(value.appearance)},
                                            {"idle", encode_optional_id(value.idle)},
                                            {"placement", encode_actor_placement(value.placement)},
                                            {"visible", value.visible},
                                            {"presentationComplete", value.presentation_complete}}),
                    value.expression_weight);
            } else if constexpr (std::is_same_v<T, SavedPresentationProp>) {
                return jsoncons::json::object(
                    {{"instance", value.instance.text()},
                     {"kind", "sprite-prop"},
                     {"asset", encode_optional_id(value.asset)},
                     {"material", encode_optional_id(value.material)},
                     {"placement", encode_optional_placement(value.placement)},
                     {"bounds", encode_rect(value.bounds)},
                     {"plane", encode_enum(value.plane)},
                     {"order", value.order},
                     {"visible", value.visible}});
            } else {
                return jsoncons::json::object(
                    {{"instance", value.instance.text()},
                     {"kind", "sprite-environment"},
                     {"stopKey", value.stop_key.text()},
                     {"asset", encode_optional_id(value.asset)},
                     {"material", value.material.text()},
                     {"bounds", encode_rect(value.bounds)},
                     {"plane", encode_enum(value.plane)},
                     {"order", value.order},
                     {"clock", encode_enum(value.clock)},
                     {"scrollPerSecond",
                      jsoncons::json::object(
                          {{"x", value.scroll_per_second.x}, {"y", value.scroll_per_second.y}})},
                     {"opacity", value.opacity},
                     {"visible", value.visible}});
            }
        },
        feature);
}

jsoncons::json encode_stage_motion(const DesiredStageNodeMotion& value)
{
    if (std::holds_alternative<DisabledStageNodeMotion>(value))
        return jsoncons::json::object({{"mode", "disabled"}});
    const auto& bound = std::get<BoundStageNodeMotion>(value);
    return jsoncons::json::object(
        {{"mode", "track"},
         {"track",
          jsoncons::json::object(
              {{"kind", bound.track.kind == MotionTrackRefKind::Record ? "record" : "inline"},
               {"id", bound.track.id.text()}})},
         {"enabled", bound.enabled},
         {"playbackRate", bound.playback_rate}});
}

jsoncons::json encode_ambient_motion(const DesiredAmbientMotion& entries)
{
    auto result = jsoncons::json::object();
    for (const auto& [id, value] : entries)
        result.insert_or_assign(id.text(), encode_stage_motion(value));
    return result;
}

std::optional<DesiredStageNodeMotion> decode_stage_motion(Decoder& d, const jsoncons::json& value,
                                                          std::string_view pointer)
{
    if (!value.is_object()) {
        d.error(k_type, "Expected a Stage Node motion object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* mode_value = d.member(value, "mode", pointer);
    auto mode = mode_value ? d.string(*mode_value, child(pointer, "mode")) : std::nullopt;
    if (!mode)
        return std::nullopt;
    if (*mode == "disabled") {
        if (!d.object(value, pointer, {"mode"}))
            return std::nullopt;
        return DesiredStageNodeMotion{DisabledStageNodeMotion{}};
    }
    if (*mode == "track") {
        if (!d.object(value, pointer, {"mode", "track", "enabled", "playbackRate"}))
            return std::nullopt;
        const auto* track_value = d.member(value, "track", pointer);
        const auto* enabled_value = d.member(value, "enabled", pointer);
        const auto* rate_value = d.member(value, "playbackRate", pointer);
        if (!track_value || !enabled_value || !rate_value)
            return std::nullopt;
        const auto track_pointer = child(pointer, "track");
        if (!d.object(*track_value, track_pointer, {"kind", "id"}))
            return std::nullopt;
        const auto* kind_value = d.member(*track_value, "kind", track_pointer);
        const auto* id_value = d.member(*track_value, "id", track_pointer);
        auto kind_text =
            kind_value ? d.string(*kind_value, child(track_pointer, "kind")) : std::nullopt;
        auto id =
            id_value ? d.id<MotionTrackId>(*id_value, child(track_pointer, "id")) : std::nullopt;
        auto enabled = d.boolean(*enabled_value, child(pointer, "enabled"));
        auto rate = decode_number(d, *rate_value, child(pointer, "playbackRate"));
        if (!kind_text || !id || !enabled || !rate)
            return std::nullopt;
        MotionTrackRefKind kind;
        if (*kind_text == "record")
            kind = MotionTrackRefKind::Record;
        else if (*kind_text == "inline")
            kind = MotionTrackRefKind::Inline;
        else {
            d.error(k_variant, "Unknown Motion Track reference kind '" + *kind_text + "'.",
                    child(track_pointer, "kind"));
            return std::nullopt;
        }
        BoundStageNodeMotion bound{{kind, std::move(*id)}, *enabled, *rate};
        if (!valid_stage_node_motion(bound)) {
            d.error(k_value, "Stage Node motion playbackRate must be in (0, 64].",
                    child(pointer, "playbackRate"));
            return std::nullopt;
        }
        return DesiredStageNodeMotion{std::move(bound)};
    }
    d.error(k_variant, "Unknown Stage Node motion mode '" + *mode + "'.", child(pointer, "mode"));
    return std::nullopt;
}

jsoncons::json encode_composition_value(const CompositionValue& value)
{
    return std::visit(
        [](const auto& item) -> jsoncons::json {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, Vec2>)
                return jsoncons::json::array({item.x, item.y});
            else if constexpr (std::is_same_v<T, Vec3>)
                return jsoncons::json::array({item.x, item.y, item.z});
            else if constexpr (std::is_same_v<T, Color>) {
                // Desired colors use the authored hex spelling, not the effective float color.
                return jsoncons::json::null();
            } else if constexpr (std::is_same_v<T, AssetId> || std::is_same_v<T, AnimationId> ||
                                 std::is_same_v<T, MaterialId> ||
                                 std::is_same_v<T, MotionTrackId> ||
                                 std::is_same_v<T, TextStyleId>) {
                constexpr auto type = std::is_same_v<T, AssetId>         ? "asset"
                                      : std::is_same_v<T, AnimationId>   ? "animation"
                                      : std::is_same_v<T, MaterialId>    ? "material"
                                      : std::is_same_v<T, MotionTrackId> ? "motion-track"
                                                                         : "text-style";
                return jsoncons::json::object(
                    {{"kind", "resource"}, {"type", type}, {"id", item.text()}});
            } else
                return jsoncons::json(item);
        },
        value);
}

std::optional<CompositionValue> decode_composition_value(Decoder& d, const jsoncons::json& value,
                                                         std::string_view pointer)
{
    if (value.is_object()) {
        if (!d.object(value, pointer, {"kind", "type", "id"}))
            return std::nullopt;
        const auto* kind = d.member(value, "kind", pointer);
        const auto* type = d.member(value, "type", pointer);
        const auto* id = d.member(value, "id", pointer);
        if (!kind || !type || !id)
            return std::nullopt;
        const auto kind_sv = json_access::get<std::string_view>(*kind);
        const auto type_sv = json_access::get<std::string_view>(*type);
        if (kind_sv && *kind_sv == "resource" && type_sv) {
            if (*type_sv == "asset") {
                if (auto parsed = d.id<AssetId>(*id, child(pointer, "id")))
                    return CompositionValue{std::move(*parsed)};
            } else if (*type_sv == "animation") {
                if (auto parsed = d.id<AnimationId>(*id, child(pointer, "id")))
                    return CompositionValue{std::move(*parsed)};
            } else if (*type_sv == "material") {
                if (auto parsed = d.id<MaterialId>(*id, child(pointer, "id")))
                    return CompositionValue{std::move(*parsed)};
            } else if (*type_sv == "motion-track") {
                if (auto parsed = d.id<MotionTrackId>(*id, child(pointer, "id")))
                    return CompositionValue{std::move(*parsed)};
            } else if (*type_sv == "text-style") {
                if (auto parsed = d.id<TextStyleId>(*id, child(pointer, "id")))
                    return CompositionValue{std::move(*parsed)};
            }
        }
        d.error(k_variant, "Invalid typed Composition resource reference.", std::string(pointer));
        return std::nullopt;
    }
    if (value.is_array() && (value.size() == 2 || value.size() == 3)) {
        std::array<float, 3> components{};
        for (std::size_t i = 0; i < value.size(); ++i) {
            const auto* elem = json_access::element(value, i);
            const auto component =
                elem ? decode_number(d, *elem, child(pointer, std::to_string(i))) : std::nullopt;
            if (!component || std::abs(*component) > std::numeric_limits<float>::max()) {
                d.error(k_value, "Invalid Composition vector component.", std::string(pointer));
                return std::nullopt;
            }
            components[i] = static_cast<float>(*component);
        }
        if (value.size() == 2)
            return CompositionValue{Vec2{components[0], components[1]}};
        return CompositionValue{Vec3{components[0], components[1], components[2]}};
    }
    if (value.is_bool() || value.is_number() || value.is_string()) {
        auto parsed = decode_persistable_value(d, value, pointer);
        if (!parsed)
            return std::nullopt;
        if (auto* item = std::get_if<bool>(&parsed->value))
            return CompositionValue{*item};
        if (auto* item = std::get_if<std::int64_t>(&parsed->value))
            return CompositionValue{*item};
        if (auto* item = std::get_if<double>(&parsed->value))
            return CompositionValue{*item};
        if (auto* item = std::get_if<std::string>(&parsed->value))
            return CompositionValue{std::move(*item)};
    }
    d.error(k_type, "Invalid persisted Composition input value.", std::string(pointer));
    return std::nullopt;
}

jsoncons::json encode_composition_inputs(const CompositionInputs& inputs)
{
    jsoncons::json result = jsoncons::json::object();
    for (const auto& [name, value] : inputs)
        result.insert_or_assign(name, encode_composition_value(value));
    return result;
}

std::optional<CompositionInputs> decode_composition_inputs(Decoder& d, const jsoncons::json& value,
                                                           std::string_view pointer)
{
    if (!value.is_object() || value.empty()) {
        d.error(k_type, "Expected a non-empty Composition inputs object.", std::string(pointer));
        return std::nullopt;
    }
    CompositionInputs result;
    for (const auto& entry : value.object_range()) {
        const auto name = std::string(entry.key());
        if (name.empty()) {
            d.error(k_value, "Empty Composition input name.", std::string(pointer));
            return std::nullopt;
        }
        auto decoded = decode_composition_value(d, entry.value(), child(pointer, name));
        if (!decoded)
            return std::nullopt;
        result.emplace(name, std::move(*decoded));
    }
    return result;
}

jsoncons::json model_target_vector(Vec3 v) { return jsoncons::json::array({v.x, v.y, v.z}); }

template<class Target> jsoncons::json encode_model_target(const Target& target)
{
    return std::visit(
        [](const auto& v) -> jsoncons::json {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, ModelGazeNone>)
                return jsoncons::json::object({{"kind", "none"}});
            else if constexpr (std::is_same_v<T, ModelGazeActiveCamera>)
                return jsoncons::json::object({{"kind", "activeCamera"}});
            else if constexpr (std::is_same_v<T, ModelWorldPointTarget>)
                return jsoncons::json::object(
                    {{"kind", "worldPoint"}, {"position", model_target_vector(v.position)}});
            else {
                jsoncons::json result;
                if constexpr (std::is_same_v<T, ModelStageNodeTarget>)
                    result = jsoncons::json::object(
                        {{"kind", "stageNode"}, {"address", encode_stage_address(v.address)}});
                else
                    result =
                        jsoncons::json::object({{"kind", "anchor"}, {"anchor", v.anchor.text()}});
                if (v.offset)
                    result.insert_or_assign("offset", model_target_vector(*v.offset));
                return result;
            }
        },
        target);
}

std::optional<Vec3> decode_model_target_vector(Decoder& d, const jsoncons::json& v,
                                               std::string_view path)
{
    const auto vec = decode_stage_vector<3>(d, v, path);
    if (!vec)
        return std::nullopt;
    return Vec3{(*vec)[0], (*vec)[1], (*vec)[2]};
}

std::optional<ModelAuthoritativeGaze> decode_model_target(Decoder& d, const jsoncons::json& value,
                                                          std::string_view path)
{
    if (!value.is_object()) {
        d.error(k_value, "Expected a Model target object.", std::string(path));
        return std::nullopt;
    }
    const auto* kind_v = d.member(value, "kind", path);
    const auto kind = kind_v ? d.string(*kind_v, child(path, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "none" || *kind == "activeCamera") {
        if (!d.object(value, path, {"kind"}))
            return std::nullopt;
        if (*kind == "none")
            return ModelGazeNone{};
        return ModelGazeActiveCamera{};
    }
    if (*kind == "worldPoint") {
        if (!d.object(value, path, {"kind", "position"}))
            return std::nullopt;
        const auto* position = d.member(value, "position", path);
        if (position)
            if (const auto point =
                    decode_model_target_vector(d, *position, child(path, "position")))
                return ModelWorldPointTarget{*point};
        return std::nullopt;
    }
    if (*kind != "stageNode" && *kind != "anchor") {
        d.error(k_value, "Invalid authoritative Model target kind.", child(path, "kind"));
        return std::nullopt;
    }
    std::optional<Vec3> offset;
    if (const auto* field = json_access::member(value, "offset")) {
        offset = decode_model_target_vector(d, *field, child(path, "offset"));
        if (!offset)
            return std::nullopt;
    }
    if (*kind == "stageNode") {
        if (!d.object(value, path, {"kind", "address", "offset"}))
            return std::nullopt;
        const auto* address = d.member(value, "address", path);
        if (address)
            if (auto parsed = decode_stage_address(d, *address, child(path, "address")))
                return ModelStageNodeTarget{std::move(*parsed), offset};
    } else {
        if (!d.object(value, path, {"kind", "anchor", "offset"}))
            return std::nullopt;
        const auto* anchor = d.member(value, "anchor", path);
        if (anchor)
            if (auto parsed = d.id<RoomAnchorId>(*anchor, child(path, "anchor")))
                return ModelAnchorTarget{std::move(*parsed), offset};
    }
    return std::nullopt;
}

constexpr std::array<std::string_view, 4> model_limb_names{"leftArm", "rightArm", "leftLeg",
                                                           "rightLeg"};

jsoncons::json encode_model_ik(const ModelIkChain& chain)
{
    jsoncons::json binding;
    if (const auto* limb = std::get_if<ModelHumanoidLimb>(&chain.binding)) {
        const auto index = static_cast<std::size_t>(*limb);
        binding = jsoncons::json::object(
            {{"limb", index < model_limb_names.size() ? model_limb_names[index] : "invalid"}});
    } else if (const auto* nodes = std::get_if<ModelIkNodes>(&chain.binding))
        binding = jsoncons::json::object(
            {{"start", nodes->start}, {"mid", nodes->mid}, {"end", nodes->end}});
    jsoncons::json result = jsoncons::json::object(
        {{"binding", std::move(binding)}, {"target", encode_model_target(chain.target)}});
    if (chain.pole)
        result.insert_or_assign("poleVector", model_target_vector(*chain.pole));
    if (chain.weight != 1)
        result.insert_or_assign("weight", chain.weight);
    if (chain.twist_angle_deg != 0)
        result.insert_or_assign("twistAngleDeg", chain.twist_angle_deg);
    if (chain.soften != 1)
        result.insert_or_assign("soften", chain.soften);
    return result;
}

std::optional<ModelIkChain> decode_model_ik(Decoder& d, const jsoncons::json& value,
                                            std::string_view path)
{
    if (!d.object(value, path,
                  {"binding", "target", "poleVector", "weight", "twistAngleDeg", "soften"}))
        return std::nullopt;
    const auto* binding = d.member(value, "binding", path);
    const auto* target = d.member(value, "target", path);
    if (!binding || !target)
        return std::nullopt;
    ModelIkChain result;
    const auto bp = child(path, "binding");
    if (json_access::member(*binding, "limb") != nullptr) {
        if (!d.object(*binding, bp, {"limb"}))
            return std::nullopt;
        const auto* limb_value = d.member(*binding, "limb", bp);
        const auto limb = limb_value ? d.string(*limb_value, child(bp, "limb")) : std::nullopt;
        if (!limb)
            return std::nullopt;
        const auto found = std::ranges::find(model_limb_names, *limb);
        if (found == model_limb_names.end()) {
            d.error(k_value, "Unknown Model humanoid limb.", bp);
            return std::nullopt;
        }
        result.binding = static_cast<ModelHumanoidLimb>(found - model_limb_names.begin());
    } else {
        if (!d.object(*binding, bp, {"start", "mid", "end"}))
            return std::nullopt;
        const auto node = [&](std::string_view key) -> std::optional<std::uint32_t> {
            const auto* field = d.member(*binding, key, bp);
            return field ? d.unsigned_integer<std::uint32_t>(*field, child(bp, key)) : std::nullopt;
        };
        const auto start = node("start"), mid = node("mid"), end = node("end");
        if (!start || !mid || !end)
            return std::nullopt;
        result.binding = ModelIkNodes{*start, *mid, *end};
    }
    const auto tp = child(path, "target");
    const auto parsed = decode_model_target(d, *target, tp);
    if (!parsed)
        return std::nullopt;
    if (!std::visit(
            [&](const auto& v) {
                using T = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<T, ModelGazeNone> ||
                              std::is_same_v<T, ModelGazeActiveCamera>)
                    return false;
                else {
                    result.target = v;
                    return true;
                }
            },
            *parsed)) {
        d.error(k_value, "Model IK requires a spatial target.", tp);
        return std::nullopt;
    }
    if (const auto* pole = json_access::member(value, "poleVector")) {
        result.pole = decode_model_target_vector(d, *pole, child(path, "poleVector"));
        if (!result.pole)
            return std::nullopt;
    }
    const auto number = [&](const char* key, float& out, bool bounded = false) {
        const auto* found = json_access::member(value, key);
        if (!found)
            return true;
        const auto v = d.finite_number(*found, child(path, key));
        if (!v || std::abs(*v) > std::numeric_limits<float>::max() ||
            (bounded && (*v < 0 || *v > 1))) {
            d.error(k_value, "Invalid Model IK parameter.", child(path, key));
            return false;
        }
        out = static_cast<float>(*v);
        return true;
    };
    if (!number("weight", result.weight, true) || !number("soften", result.soften, true) ||
        !number("twistAngleDeg", result.twist_angle_deg))
        return std::nullopt;
    return result;
}

jsoncons::json encode_model_playback(const SavedModelPlayback& playback)
{
    jsoncons::json entries = jsoncons::json::array();
    for (const auto& entry : playback.entries) {
        jsoncons::json channels = jsoncons::json::array();
        for (const auto channel : entry.definition.channels)
            channels.push_back(jsoncons::json::object(
                {{"node", channel.node}, {"property", encode_enum(channel.property)}}));
        jsoncons::json item = jsoncons::json::object({{"id", entry.id.number()},
                                                      {"clip", entry.request.clip},
                                                      {"loopMode", encode_enum(entry.request.loop)},
                                                      {"clock", encode_enum(entry.request.clock)},
                                                      {"rate", entry.request.rate},
                                                      {"paused", entry.request.paused},
                                                      {"elapsed", entry.elapsed},
                                                      {"duration", entry.definition.duration},
                                                      {"channels", std::move(channels)}});
        if (entry.request.layer != 0)
            item.insert_or_assign("layer", entry.request.layer);
        if (entry.request.clip_asset)
            item.insert_or_assign("clipAsset", entry.request.clip_asset->text());
        if (!entry.definition.expression_channels.empty())
            item.insert_or_assign("expressionChannels",
                                  jsoncons::json(entry.definition.expression_channels));
        if (entry.definition.look_at)
            item.insert_or_assign("lookAt", true);
        if (!entry.definition.morph_channels.empty()) {
            jsoncons::json morph_channels = jsoncons::json::array();
            for (const auto channel : entry.definition.morph_channels)
                morph_channels.push_back(
                    jsoncons::json::object({{"node", channel.node}, {"target", channel.target}}));
            item.insert_or_assign("morphChannels", std::move(morph_channels));
        }
        entries.push_back(std::move(item));
    }
    jsoncons::json overrides = jsoncons::json::array();
    for (const auto& [node, value] : playback.overrides) {
        jsoncons::json item =
            jsoncons::json::object({{"node", node},
                                    {"additive", value.additive},
                                    {"transform", encode_stage_transform(value.transform)}});
        if (value.additive_delta != TransformOverride{})
            item.insert_or_assign("additiveDelta", encode_stage_transform(value.additive_delta));
        overrides.push_back(std::move(item));
    }
    jsoncons::json result = jsoncons::json::object({{"lastId", playback.last_id},
                                                    {"entries", std::move(entries)},
                                                    {"overrides", std::move(overrides)}});
    if (!playback.layers.empty()) {
        jsoncons::json layers = jsoncons::json::array();
        for (const auto& [layer, settings] : playback.layers)
            layers.push_back(jsoncons::json::object(
                {{"layer", layer},
                 {"mode", settings.mode == ModelLayerMode::Additive ? "additive" : "override"},
                 {"weight", settings.weight},
                 {"mask", settings.mask}}));
        result.insert_or_assign("layers", std::move(layers));
    }
    if (!playback.morph_weights.empty()) {
        jsoncons::json weights = jsoncons::json::array();
        for (const auto& [target, weight] : playback.morph_weights)
            weights.push_back(jsoncons::json::object({{"target", target}, {"weight", weight}}));
        result.insert_or_assign("morphWeights", std::move(weights));
    }
    if (!playback.node_visibility.empty()) {
        jsoncons::json visibility = jsoncons::json::array();
        for (const auto& [node, visible] : playback.node_visibility)
            visibility.push_back(jsoncons::json::object({{"node", node}, {"visible", visible}}));
        result.insert_or_assign("nodeVisibility", std::move(visibility));
    }
    if (!playback.expression_weights.empty()) {
        jsoncons::json weights = jsoncons::json::array();
        for (const auto& [name, weight] : playback.expression_weights)
            weights.push_back(jsoncons::json::object({{"expression", name}, {"weight", weight}}));
        result.insert_or_assign("expressionWeights", std::move(weights));
    }
    if (playback.gaze)
        result.insert_or_assign("gaze", encode_model_target(*playback.gaze));
    if (playback.gaze_settings && !playback.gaze_settings->empty()) {
        jsoncons::json settings = jsoncons::json::object();
        if (playback.gaze_settings->head_weight)
            settings.insert_or_assign("headWeight", *playback.gaze_settings->head_weight);
        if (playback.gaze_settings->neck_weight)
            settings.insert_or_assign("neckWeight", *playback.gaze_settings->neck_weight);
        if (playback.gaze_settings->chest_weight)
            settings.insert_or_assign("chestWeight", *playback.gaze_settings->chest_weight);
        if (playback.gaze_settings->eye_offset_deg)
            settings.insert_or_assign(
                "eyeOffsetDeg",
                jsoncons::json::object(
                    {{"yaw", playback.gaze_settings->eye_offset_deg->yaw_deg},
                     {"pitch", playback.gaze_settings->eye_offset_deg->pitch_deg}}));
        result.insert_or_assign("gazeSettings", std::move(settings));
    }
    if (!playback.ik.empty()) {
        jsoncons::json chains = jsoncons::json::array();
        for (const auto& chain : playback.ik)
            chains.push_back(encode_model_ik(chain));
        result.insert_or_assign("ik", std::move(chains));
    }
    return result;
}

std::optional<SavedModelPlayback> decode_model_playback(Decoder& d, const jsoncons::json& value,
                                                        std::string_view pointer)
{
    if (!d.object(value, pointer,
                  {"lastId", "entries", "overrides", "layers", "morphWeights", "nodeVisibility",
                   "expressionWeights", "gaze", "gazeSettings", "ik"}))
        return std::nullopt;
    const auto* last_v = d.member(value, "lastId", pointer);
    const auto* entries_v = d.member(value, "entries", pointer);
    const auto* overrides_v = d.member(value, "overrides", pointer);
    auto last_id = last_v ? d.unsigned_integer<std::uint64_t>(*last_v, child(pointer, "lastId"))
                          : std::nullopt;
    if (!last_id || !entries_v || !overrides_v)
        return std::nullopt;
    if (!entries_v->is_array() ||
        entries_v->size() > model_limits::clips + model_layer_count - 1u ||
        !overrides_v->is_array() || overrides_v->size() > model_limits::scene_nodes) {
        d.error(k_value, "Invalid saved Model playback dimensions.", std::string(pointer));
        return std::nullopt;
    }
    SavedModelPlayback result{.last_id = *last_id, .entries = {}, .overrides = {}};
    for (std::size_t i = 0; i < entries_v->size(); ++i) {
        const auto* item_ptr = json_access::element(*entries_v, i);
        if (!item_ptr)
            return std::nullopt;
        const auto& item = *item_ptr;
        const auto path = child(child(pointer, "entries"), std::to_string(i));
        if (!d.object(item, path,
                      {"id", "clip", "loopMode", "clock", "rate", "paused", "elapsed", "duration",
                       "channels", "layer", "morphChannels", "clipAsset", "expressionChannels",
                       "lookAt"}))
            return std::nullopt;
        const auto number = [&](std::string_view key) -> std::optional<double> {
            const auto* field = d.member(item, key, path);
            return field ? d.finite_number(*field, child(path, key)) : std::nullopt;
        };
        const auto* id_v = d.member(item, "id", path);
        const auto* clip_v = d.member(item, "clip", path);
        const auto* loop_v = d.member(item, "loopMode", path);
        const auto* clock_v = d.member(item, "clock", path);
        const auto* paused_v = d.member(item, "paused", path);
        const auto* channels_v = d.member(item, "channels", path);
        if (!id_v || !clip_v || !loop_v || !clock_v || !paused_v || !channels_v)
            return std::nullopt;
        auto id = d.unsigned_integer<std::uint64_t>(*id_v, child(path, "id"), true);
        auto clip = d.unsigned_integer<std::uint32_t>(*clip_v, child(path, "clip"));
        auto loop = decode_enum(d, *loop_v, child(path, "loopMode"), MotionTrackLoop::PingPong);
        auto clock = decode_enum(d, *clock_v, child(path, "clock"), ModelClock::Ambient);
        auto paused = d.boolean(*paused_v, child(path, "paused"));
        auto rate = number("rate");
        auto elapsed = number("elapsed");
        auto duration = number("duration");
        if (!id || !clip || !loop || !clock || !paused || !rate || !elapsed || !duration)
            return std::nullopt;
        if (!channels_v->is_array() || channels_v->size() > model_limits::scene_nodes * 3u) {
            d.error(k_value, "Invalid saved Model Clip channel count.", child(path, "channels"));
            return std::nullopt;
        }
        ModelClipDefinition definition{*duration, {}};
        if (const auto* field = json_access::member(item, "expressionChannels")) {
            const auto ep = child(path, "expressionChannels");
            if (!field->is_array() || field->empty() || field->size() > model_limits::asset_nodes) {
                d.error(k_value, "Invalid saved VRMA expression channels.", ep);
                return std::nullopt;
            }
            for (std::size_t j = 0; j < field->size(); ++j) {
                const auto jp = child(ep, std::to_string(j));
                const auto name = d.string((*field)[j], jp);
                if (!name || name->empty() ||
                    !definition.expression_channels.insert(*name).second) {
                    d.error(k_value, "Invalid saved VRMA expression name.", jp);
                    return std::nullopt;
                }
            }
        }
        if (const auto* field = json_access::member(item, "lookAt")) {
            const auto lp = child(path, "lookAt");
            const auto enabled = d.boolean(*field, lp);
            if (!enabled || !*enabled) {
                d.error(k_value, "Invalid saved VRMA look-at channel.", lp);
                return std::nullopt;
            }
            definition.look_at = true;
        }
        for (std::size_t j = 0; j < channels_v->size(); ++j) {
            const auto* channel_ptr = json_access::element(*channels_v, j);
            if (!channel_ptr)
                return std::nullopt;
            const auto& channel = *channel_ptr;
            const auto cp = child(child(path, "channels"), std::to_string(j));
            if (!d.object(channel, cp, {"node", "property"}))
                return std::nullopt;
            const auto* node_v = d.member(channel, "node", cp);
            const auto* property_v = d.member(channel, "property", cp);
            if (!node_v || !property_v)
                return std::nullopt;
            auto node = d.unsigned_integer<std::uint32_t>(*node_v, child(cp, "node"));
            auto property =
                decode_enum(d, *property_v, child(cp, "property"), ModelProperty::Scale);
            if (!node || !property)
                return std::nullopt;
            if (!definition.channels.insert({*node, *property}).second) {
                d.error(k_value, "Duplicate saved Model Clip channel.", cp);
                return std::nullopt;
            }
        }
        if (const auto* morph = json_access::member(item, "morphChannels")) {
            const auto mp = child(path, "morphChannels");
            if (!morph->is_array() || morph->empty() ||
                morph->size() > model_limits::scene_nodes * 64u) {
                d.error(k_value, "Invalid saved Model morph channel count.", mp);
                return std::nullopt;
            }
            for (std::size_t j = 0; j < morph->size(); ++j) {
                const auto* channel_ptr = json_access::element(*morph, j);
                if (!channel_ptr)
                    return std::nullopt;
                const auto& channel = *channel_ptr;
                const auto cp = child(mp, std::to_string(j));
                if (!d.object(channel, cp, {"node", "target"}))
                    return std::nullopt;
                const auto* node_v = d.member(channel, "node", cp);
                const auto* target_v = d.member(channel, "target", cp);
                if (!node_v || !target_v)
                    return std::nullopt;
                const auto node = d.unsigned_integer<std::uint32_t>(*node_v, child(cp, "node"));
                const auto target =
                    d.unsigned_integer<std::uint32_t>(*target_v, child(cp, "target"));
                if (!node || !target || *node >= model_limits::asset_nodes ||
                    *target >= model_limits::morph_targets ||
                    !definition.morph_channels.insert({*node, *target}).second) {
                    d.error(k_value, "Invalid or duplicate saved Model morph channel.", cp);
                    return std::nullopt;
                }
            }
        }
        std::uint8_t layer = 0;
        if (const auto* field = json_access::member(item, "layer")) {
            const auto parsed = d.unsigned_integer<std::uint8_t>(*field, child(path, "layer"));
            if (!parsed || *parsed == 0 || *parsed >= model_layer_count) {
                d.error(k_value, "Invalid saved Model Clip layer.", child(path, "layer"));
                return std::nullopt;
            }
            layer = *parsed;
        }
        ModelClipRequest request{*clip, *loop, *clock, *rate, *paused, layer};
        if (const auto* field = json_access::member(item, "clipAsset")) {
            request.clip_asset = d.id<AssetId>(*field, child(path, "clipAsset"));
            if (!request.clip_asset)
                return std::nullopt;
        }
        result.entries.push_back(
            {ModelEntryId::from_number(*id), std::move(request), *elapsed, std::move(definition)});
    }
    for (std::size_t i = 0; i < overrides_v->size(); ++i) {
        const auto* item_ptr = json_access::element(*overrides_v, i);
        if (!item_ptr)
            return std::nullopt;
        const auto& item = *item_ptr;
        const auto path = child(child(pointer, "overrides"), std::to_string(i));
        if (!d.object(item, path, {"node", "additive", "transform", "additiveDelta"}))
            return std::nullopt;
        const auto* node_v = d.member(item, "node", path);
        const auto* additive_v = d.member(item, "additive", path);
        const auto* transform_v = d.member(item, "transform", path);
        if (!node_v || !additive_v || !transform_v)
            return std::nullopt;
        auto node = d.unsigned_integer<std::uint32_t>(*node_v, child(path, "node"));
        auto additive = d.boolean(*additive_v, child(path, "additive"));
        auto transform = decode_stage_transform(d, *transform_v, child(path, "transform"));
        if (!node || !additive || !transform)
            return std::nullopt;
        TransformOverride delta;
        if (const auto* delta_value = json_access::member(item, "additiveDelta")) {
            const auto decoded =
                decode_stage_transform(d, *delta_value, child(path, "additiveDelta"));
            if (!decoded)
                return std::nullopt;
            delta = *decoded;
        }
        if (!result.overrides.emplace(*node, ModelNodeOverride{*transform, *additive, delta})
                 .second) {
            d.error(k_value, "Duplicate saved Model Node override.", path);
            return std::nullopt;
        }
    }
    if (const auto* layers = json_access::member(value, "layers")) {
        const auto path = child(pointer, "layers");
        if (!layers->is_array() || layers->empty() || layers->size() > model_layer_count) {
            d.error(k_value, "Invalid saved Model layer count.", path);
            return std::nullopt;
        }
        for (std::size_t i = 0; i < layers->size(); ++i) {
            const auto* item_ptr = json_access::element(*layers, i);
            if (!item_ptr)
                return std::nullopt;
            const auto& item = *item_ptr;
            const auto lp = child(path, std::to_string(i));
            if (!d.object(item, lp, {"layer", "mode", "weight", "mask"}))
                return std::nullopt;
            const auto* layer_v = d.member(item, "layer", lp);
            const auto* mode_v = d.member(item, "mode", lp);
            const auto* weight_v = d.member(item, "weight", lp);
            const auto* mask_v = d.member(item, "mask", lp);
            if (!layer_v || !mode_v || !weight_v || !mask_v)
                return std::nullopt;
            const auto layer = d.unsigned_integer<std::uint8_t>(*layer_v, child(lp, "layer"));
            const auto weight = d.finite_number(*weight_v, child(lp, "weight"));
            const auto mode = json_access::get<std::string_view>(*mode_v);
            if (!layer || !weight || !mode || (*mode != "override" && *mode != "additive") ||
                !mask_v->is_array() || mask_v->size() > 512) {
                d.error(k_value, "Invalid saved Model layer.", lp);
                return std::nullopt;
            }
            ModelLayerSettings settings{
                *mode == "additive" ? ModelLayerMode::Additive : ModelLayerMode::Override, *weight};
            for (std::size_t j = 0; j < mask_v->size(); ++j) {
                const auto* mask_elem = json_access::element(*mask_v, j);
                const auto node = mask_elem
                                      ? d.unsigned_integer<std::uint32_t>(
                                            *mask_elem, child(child(lp, "mask"), std::to_string(j)))
                                      : std::nullopt;
                if (!node || !settings.mask.insert(*node).second) {
                    d.error(k_value, "Invalid or duplicate saved Model layer mask node.", lp);
                    return std::nullopt;
                }
            }
            if (!result.layers.emplace(*layer, std::move(settings)).second) {
                d.error(k_value, "Duplicate saved Model layer.", lp);
                return std::nullopt;
            }
        }
    }
    if (const auto* weights = json_access::member(value, "morphWeights")) {
        const auto path = child(pointer, "morphWeights");
        if (!weights->is_array() || weights->empty() ||
            weights->size() > model_limits::scene_nodes * 64u) {
            d.error(k_value, "Invalid saved Model morph override count.", path);
            return std::nullopt;
        }
        for (std::size_t i = 0; i < weights->size(); ++i) {
            const auto* item_ptr = json_access::element(*weights, i);
            if (!item_ptr)
                return std::nullopt;
            const auto& item = *item_ptr;
            const auto wp = child(path, std::to_string(i));
            if (!d.object(item, wp, {"target", "weight"}))
                return std::nullopt;
            const auto* target_v = d.member(item, "target", wp);
            const auto* weight_v = d.member(item, "weight", wp);
            if (!target_v || !weight_v)
                return std::nullopt;
            const auto target = d.string(*target_v, child(wp, "target"));
            const auto weight = d.finite_number(*weight_v, child(wp, "weight"));
            if (!target || !weight || !result.morph_weights.emplace(*target, *weight).second) {
                d.error(k_value, "Invalid or duplicate saved Model morph override.", wp);
                return std::nullopt;
            }
        }
    }
    if (const auto* visibility = json_access::member(value, "nodeVisibility")) {
        const auto path = child(pointer, "nodeVisibility");
        if (!visibility->is_array() || visibility->empty() ||
            visibility->size() > model_limits::scene_nodes) {
            d.error(k_value, "Invalid saved Model visibility override count.", path);
            return std::nullopt;
        }
        for (std::size_t i = 0; i < visibility->size(); ++i) {
            const auto* item_ptr = json_access::element(*visibility, i);
            if (!item_ptr)
                return std::nullopt;
            const auto& item = *item_ptr;
            const auto vp = child(path, std::to_string(i));
            if (!d.object(item, vp, {"node", "visible"}))
                return std::nullopt;
            const auto* node_v = d.member(item, "node", vp);
            const auto* visible_v = d.member(item, "visible", vp);
            if (!node_v || !visible_v)
                return std::nullopt;
            const auto node = d.unsigned_integer<std::uint32_t>(*node_v, child(vp, "node"));
            const auto visible = d.boolean(*visible_v, child(vp, "visible"));
            if (!node || !visible || !result.node_visibility.emplace(*node, *visible).second) {
                d.error(k_value, "Invalid or duplicate saved Model visibility override.", vp);
                return std::nullopt;
            }
        }
    }
    if (const auto* weights = json_access::member(value, "expressionWeights")) {
        const auto path = child(pointer, "expressionWeights");
        if (!weights->is_array() || weights->empty()) {
            d.error(k_value, "Invalid saved Model expression weights.", path);
            return std::nullopt;
        }
        for (std::size_t i = 0; i < weights->size(); ++i) {
            const auto* item_ptr = json_access::element(*weights, i);
            if (!item_ptr)
                return std::nullopt;
            const auto& item = *item_ptr;
            const auto wp = child(path, std::to_string(i));
            if (!d.object(item, wp, {"expression", "weight"}))
                return std::nullopt;
            const auto* name_v = d.member(item, "expression", wp);
            const auto* weight_v = d.member(item, "weight", wp);
            const auto name = name_v ? d.string(*name_v, child(wp, "expression")) : std::nullopt;
            const auto weight =
                weight_v ? d.finite_number(*weight_v, child(wp, "weight")) : std::nullopt;
            if (!name || !weight || !result.expression_weights.emplace(*name, *weight).second) {
                d.error(k_value, "Invalid or duplicate saved Model expression weight.", wp);
                return std::nullopt;
            }
        }
    }
    if (const auto* gaze = json_access::member(value, "gaze")) {
        result.gaze = decode_model_target(d, *gaze, child(pointer, "gaze"));
        if (!result.gaze)
            return std::nullopt;
    }
    if (const auto* settings_v = json_access::member(value, "gazeSettings")) {
        const auto sp = child(pointer, "gazeSettings");
        if (!d.object(*settings_v, sp, {"headWeight", "neckWeight", "chestWeight", "eyeOffsetDeg"}))
            return std::nullopt;
        ModelGazeSettings settings;
        const auto read_weight = [&](const char* name, std::optional<float>& dest) {
            if (const auto* raw = json_access::member(*settings_v, name)) {
                const auto parsed = d.finite_number(*raw, child(sp, name));
                if (!parsed || *parsed < 0.0 || *parsed > 1.0) {
                    d.error(k_value, "Invalid saved Model gaze weight.", child(sp, name));
                    return false;
                }
                dest = static_cast<float>(*parsed);
            }
            return true;
        };
        if (!read_weight("headWeight", settings.head_weight) ||
            !read_weight("neckWeight", settings.neck_weight) ||
            !read_weight("chestWeight", settings.chest_weight))
            return std::nullopt;
        if (const auto* offset_v = json_access::member(*settings_v, "eyeOffsetDeg")) {
            const auto op = child(sp, "eyeOffsetDeg");
            if (!d.object(*offset_v, op, {"yaw", "pitch"}))
                return std::nullopt;
            const auto* yaw_v = d.member(*offset_v, "yaw", op);
            const auto* pitch_v = d.member(*offset_v, "pitch", op);
            const auto yaw = yaw_v ? d.finite_number(*yaw_v, child(op, "yaw")) : std::nullopt;
            const auto pitch =
                pitch_v ? d.finite_number(*pitch_v, child(op, "pitch")) : std::nullopt;
            if (!yaw || !pitch || *yaw < -model_gaze_eye_offset_limit_deg ||
                *yaw > model_gaze_eye_offset_limit_deg ||
                *pitch < -model_gaze_eye_offset_limit_deg ||
                *pitch > model_gaze_eye_offset_limit_deg) {
                d.error(k_value, "Invalid saved Model eyeOffsetDeg.", op);
                return std::nullopt;
            }
            settings.eye_offset_deg =
                ModelGazeEyeOffset{static_cast<float>(*yaw), static_cast<float>(*pitch)};
        }
        result.gaze_settings = settings;
    }
    if (const auto* chains = json_access::member(value, "ik")) {
        const auto path = child(pointer, "ik");
        if (!chains->is_array() || chains->empty() || chains->size() > model_ik_chain_limit) {
            d.error(k_value, "Invalid saved Model IK chain count.", path);
            return std::nullopt;
        }
        for (std::size_t i = 0; i < chains->size(); ++i) {
            const auto* elem = json_access::element(*chains, i);
            auto chain =
                elem ? decode_model_ik(d, *elem, child(path, std::to_string(i))) : std::nullopt;
            if (!chain)
                return std::nullopt;
            result.ik.push_back(std::move(*chain));
        }
    }
    if (auto restored = ModelPlayback::restore(result); !restored) {
        d.error(k_value, restored.error().message, std::string(pointer));
        return std::nullopt;
    }
    if (result.empty()) {
        d.error(k_value, "Empty saved Model playback must be omitted.", std::string(pointer));
        return std::nullopt;
    }
    return result;
}

// Members of a Stage Node record that hold parameter overrides, keyed by the path inside the
// attachment.
constexpr std::array<std::string_view, 5> k_parameter_attachments{
    "audioSource", "compositing", "deformation", "particleEmitter", "simulationSurface"};

void encode_stage_parameters(jsoncons::json& record, const StageParameterOverride& parameters)
{
    for (const auto attachment : k_parameter_attachments) {
        jsoncons::json member = jsoncons::json::object();
        for (const auto& [path, value] : parameters) {
            if (!path.starts_with(attachment) || path.size() <= attachment.size() ||
                path[attachment.size()] != '.')
                continue;
            member.insert_or_assign(
                path.substr(attachment.size() + 1),
                std::visit(
                    [](const auto& v) {
                        if constexpr (std::is_same_v<std::decay_t<decltype(v)>, double>)
                            return jsoncons::json(v);
                        else {
                            jsoncons::json components = jsoncons::json::array();
                            for (const double component : v)
                                components.push_back(component);
                            return components;
                        }
                    },
                    value));
        }
        if (!member.empty())
            record.insert_or_assign(std::string(attachment), std::move(member));
    }
}

std::optional<StageParameterOverride>
decode_stage_parameters(Decoder& d, const jsoncons::json& record, const std::string& path)
{
    StageParameterOverride result;
    for (const auto attachment : k_parameter_attachments) {
        const std::string name(attachment);
        const auto* member = json_access::member(record, name.c_str());
        if (!member)
            continue;
        const auto member_path = child(path, name);
        if (!member->is_object() || member->empty()) {
            d.error(k_value, "Expected a non-empty parameter override.", member_path);
            return std::nullopt;
        }
        for (const auto& item : member->object_range()) {
            const std::string parameter(item.key());
            const auto item_path = child(member_path, parameter);
            std::optional<StageParameterValue> value;
            if (item.value().is_array() && item.value().size() == 2) {
                const auto x = d.finite_number(item.value()[0], item_path);
                const auto y = d.finite_number(item.value()[1], item_path);
                if (x && y)
                    value = std::array<double, 2>{*x, *y};
            } else if (item.value().is_array() && item.value().size() == 3) {
                const auto r = d.finite_number(item.value()[0], item_path);
                const auto g = d.finite_number(item.value()[1], item_path);
                const auto b = d.finite_number(item.value()[2], item_path);
                if (r && g && b)
                    value = StageRgb{*r, *g, *b};
            } else if (const auto number = d.finite_number(item.value(), item_path))
                value = *number;
            const auto canonical = name + "." + parameter;
            if (!value || !valid_stage_parameter(canonical, *value,
                                                 stage_node_registry::ParameterWriter::authored)) {
                d.error(k_value, "Unknown parameter or value outside its domain.", item_path);
                return std::nullopt;
            }
            result.emplace(canonical, *value);
        }
    }
    return result;
}

jsoncons::json encode_stage_audio(const StageAudioOverride& value)
{
    auto result = jsoncons::json::object();
    if (value.playing)
        result.insert_or_assign("playing", *value.playing);
    // Null means "no override" everywhere else, so an explicit inherit stays a word.
    if (value.loop_range)
        result.insert_or_assign("loopRange",
                                std::holds_alternative<std::monostate>(*value.loop_range)
                                    ? jsoncons::json("inherit")
                                    : encode_saved_audio_loop_override(*value.loop_range));
    return result;
}

std::optional<StageAudioOverride> decode_stage_audio(Decoder& d, const jsoncons::json& value,
                                                     std::string_view path)
{
    if (!d.object(value, path, {"playing", "loopRange"}))
        return std::nullopt;
    StageAudioOverride result;
    if (const auto* playing = json_access::member(value, "playing")) {
        result.playing = d.boolean(*playing, child(path, "playing"));
        if (!result.playing)
            return std::nullopt;
    }
    if (const auto* range = json_access::member(value, "loopRange")) {
        result.loop_range =
            decode_audio_loop_override(d, *range, child(path, "loopRange"), k_value, false);
        if (!result.loop_range)
            return std::nullopt;
    }
    if (result.empty()) {
        d.error(k_value, "An audio playback override needs at least one field.", std::string(path));
        return std::nullopt;
    }
    return result;
}

jsoncons::json encode_camera_lens(const CameraLens& lens)
{
    auto result = jsoncons::json::object();
    result.insert_or_assign(std::string(camera_lens_name(lens.kind)),
                            static_cast<double>(lens.value));
    return result;
}

std::optional<CameraLens> decode_camera_lens(Decoder& d, const jsoncons::json& value,
                                             std::string_view path)
{
    if (!d.object(value, path, {"zoom", "fovDeg", "verticalSize"}))
        return std::nullopt;
    if (value.size() == 1) {
        const auto field = value.object_range().begin();
        const auto name = std::string(field->key());
        const auto number = d.finite_number(field->value(), child(path, name));
        if (!number)
            return std::nullopt;
        const CameraLens lens{*camera_lens_kind(name), static_cast<float>(*number)};
        if (valid_camera_lens(lens))
            return lens;
    }
    d.error(k_value, "A saved Camera lens needs exactly one valid lens value.", std::string(path));
    return std::nullopt;
}

jsoncons::json encode_light_override(const LightOverride& value)
{
    jsoncons::json result = jsoncons::json::object();
    const auto color = [&](const char* key, const std::optional<Color>& c) {
        if (c)
            result.insert_or_assign(key, jsoncons::json::array({c->r, c->g, c->b, c->a}));
    };
    color("color", value.color);
    color("groundColor", value.ground_color);
    if (value.enabled)
        result.insert_or_assign("enabled", *value.enabled);
    if (value.intensity)
        result.insert_or_assign("intensity", *value.intensity);
    if (value.range)
        result.insert_or_assign("range", *value.range);
    if (value.inner_cone_angle_deg)
        result.insert_or_assign("innerConeAngleDeg", *value.inner_cone_angle_deg);
    if (value.outer_cone_angle_deg)
        result.insert_or_assign("outerConeAngleDeg", *value.outer_cone_angle_deg);
    return result;
}

std::optional<LightOverride> decode_light_override(Decoder& d, const jsoncons::json& value,
                                                   std::string_view pointer)
{
    if (!d.object(value, pointer,
                  {"enabled", "color", "groundColor", "intensity", "range", "innerConeAngleDeg",
                   "outerConeAngleDeg"}))
        return std::nullopt;
    LightOverride result;
    const auto color = [&](const char* key, std::optional<Color>& out) {
        const auto* it = json_access::member(value, key);
        if (!it)
            return true;
        const auto rgba = decode_stage_vector<4>(d, *it, child(pointer, key));
        if (!rgba)
            return false;
        out = Color{(*rgba)[0], (*rgba)[1], (*rgba)[2], (*rgba)[3]};
        return true;
    };
    const auto number = [&](const char* key, std::optional<float>& out) {
        const auto* it = json_access::member(value, key);
        if (!it)
            return true;
        const auto n = d.finite_number(*it, child(pointer, key));
        if (!n || std::abs(*n) > std::numeric_limits<float>::max()) {
            d.error(k_value, "Light value is outside finite float range.", child(pointer, key));
            return false;
        }
        out = static_cast<float>(*n);
        return true;
    };
    if (const auto* it = json_access::member(value, "enabled")) {
        result.enabled = d.boolean(*it, child(pointer, "enabled"));
        if (!result.enabled)
            return std::nullopt;
    }
    if (!color("color", result.color) || !color("groundColor", result.ground_color) ||
        !number("intensity", result.intensity) || !number("range", result.range) ||
        !number("innerConeAngleDeg", result.inner_cone_angle_deg) ||
        !number("outerConeAngleDeg", result.outer_cone_angle_deg))
        return std::nullopt;
    if (result == LightOverride{} || !valid_light_override(result)) {
        d.error(k_value, "Invalid or empty desired Light.", std::string(pointer));
        return std::nullopt;
    }
    return result;
}

jsoncons::json encode_playback_transport(const ControlledStagePlayback& value)
{
    auto range = value.range ? jsoncons::json::object({{"startMs", value.range->start_ms},
                                                       {"endMs", value.range->end_ms}})
                             : jsoncons::json::null();
    return jsoncons::json::object({{"timeMs", value.time_ms},
                                   {"speed", value.speed},
                                   {"paused", value.paused},
                                   {"stopped", value.stopped},
                                   {"loop", value.loop},
                                   {"range", std::move(range)}});
}

std::optional<ControlledStagePlayback>
decode_playback_transport(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!d.object(value, pointer, {"timeMs", "speed", "paused", "stopped", "loop", "range"}))
        return std::nullopt;
    const auto number = [&](std::string_view name) {
        const auto* field = d.member(value, name, pointer);
        return field ? d.finite_number(*field, child(pointer, name)) : std::nullopt;
    };
    const auto flag = [&](std::string_view name) {
        const auto* field = d.member(value, name, pointer);
        return field ? d.boolean(*field, child(pointer, name)) : std::nullopt;
    };
    auto time = number("timeMs"), speed = number("speed");
    auto paused = flag("paused"), stopped = flag("stopped"), loop = flag("loop");
    const auto* range = d.member(value, "range", pointer);
    if (!time || !speed || !paused || !stopped || !loop || !range)
        return std::nullopt;
    ControlledStagePlayback state{*time, *speed, *paused, *stopped, *loop, {}};
    if (!range->is_null()) {
        const auto rp = child(pointer, "range");
        if (!d.object(*range, rp, {"startMs", "endMs"}))
            return std::nullopt;
        const auto* start = d.member(*range, "startMs", rp);
        const auto* end = d.member(*range, "endMs", rp);
        if (!start || !end)
            return std::nullopt;
        auto from = d.unsigned_integer<std::uint32_t>(*start, child(rp, "startMs"));
        auto to = d.unsigned_integer<std::uint32_t>(*end, child(rp, "endMs"));
        if (!from || !to)
            return std::nullopt;
        state.range = StageMotionRange{*from, *to};
    }
    return state;
}

jsoncons::json encode_cinematic(const SavedCinematic& value)
{
    const auto& view = value.presentation;
    auto target_rect = view.target_rect
                           ? jsoncons::json::object({{"x", view.target_rect->x},
                                                     {"y", view.target_rect->y},
                                                     {"width", view.target_rect->width},
                                                     {"height", view.target_rect->height}})
                           : jsoncons::json::null();
    auto background = view.background ? jsoncons::json::object({{"r", view.background->r},
                                                                {"g", view.background->g},
                                                                {"b", view.background->b},
                                                                {"a", view.background->a}})
                                      : jsoncons::json::null();
    auto source_event =
        value.source_event
            ? jsoncons::json::object({{"invocation", value.source_event->invocation.value},
                                      {"scene", value.source_event->scene.text()},
                                      {"event", value.source_event->event.text()}})
            : jsoncons::json::null();
    return jsoncons::json::object(
        {{"owner", encode_presentation_owner(value.owner)},
         {"video", value.video.text()},
         {"audioSource", encode_enum(value.audio_source)},
         {"audioAsset", encode_optional_id(value.audio_asset)},
         {"backgroundAudioMix", encode_enum(value.background_audio_mix)},
         {"presentation",
          jsoncons::json::object({{"fit", encode_enum(view.fit)},
                                  {"targetRect", std::move(target_rect)},
                                  {"background", std::move(background)},
                                  {"skipPolicy", encode_enum(view.skip_policy)},
                                  {"allowPlayerControls", view.allow_player_controls},
                                  {"order", view.order}})},
         {"volume", value.volume},
         {"muted", value.muted},
         {"playback", encode_playback_transport(value.playback.transport)},
         {"loopCount", value.playback.loop_count},
         {"sourceEvent", std::move(source_event)}});
}

std::optional<std::array<float, 4>>
decode_float_fields(Decoder& d, const jsoncons::json& value, std::string_view pointer,
                    const std::array<std::string_view, 4>& names)
{
    if (!d.object(value, pointer, {names[0], names[1], names[2], names[3]}))
        return std::nullopt;
    std::array<float, 4> result{};
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto* field = d.member(value, names[i], pointer);
        const auto number =
            field ? d.finite_number(*field, child(pointer, names[i])) : std::nullopt;
        if (!number)
            return std::nullopt;
        if (std::abs(*number) > std::numeric_limits<float>::max()) {
            d.error(k_value, "Value exceeds the finite float range.", child(pointer, names[i]));
            return std::nullopt;
        }
        result[i] = static_cast<float>(*number);
    }
    return result;
}

std::optional<CinematicPresentationOptions>
decode_cinematic_presentation(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!d.object(
            value, pointer,
            {"fit", "targetRect", "background", "skipPolicy", "allowPlayerControls", "order"}))
        return std::nullopt;
    const auto* fit_value = d.member(value, "fit", pointer);
    const auto* rect_value = d.member(value, "targetRect", pointer);
    const auto* background_value = d.member(value, "background", pointer);
    const auto* skip_value = d.member(value, "skipPolicy", pointer);
    const auto* controls_value = d.member(value, "allowPlayerControls", pointer);
    const auto* order_value = d.member(value, "order", pointer);
    if (!fit_value || !rect_value || !background_value || !skip_value || !controls_value ||
        !order_value)
        return std::nullopt;
    const auto fit = decode_enum(d, *fit_value, child(pointer, "fit"), CinematicFitMode::Stretch);
    const auto skip =
        decode_enum(d, *skip_value, child(pointer, "skipPolicy"), CinematicSkipPolicy::Never);
    const auto controls = d.boolean(*controls_value, child(pointer, "allowPlayerControls"));
    const auto order = decode_order(d, *order_value, child(pointer, "order"));
    if (!fit || !skip || !controls || !order)
        return std::nullopt;
    CinematicPresentationOptions result{.fit = *fit,
                                        .target_rect = std::nullopt,
                                        .background = std::nullopt,
                                        .skip_policy = *skip,
                                        .allow_player_controls = *controls,
                                        .order = *order};
    if (!rect_value->is_null()) {
        const auto rect = decode_float_fields(d, *rect_value, child(pointer, "targetRect"),
                                              {"x", "y", "width", "height"});
        if (!rect)
            return std::nullopt;
        result.target_rect =
            CinematicNormalizedRect{(*rect)[0], (*rect)[1], (*rect)[2], (*rect)[3]};
    }
    if (!background_value->is_null()) {
        const auto color = decode_float_fields(d, *background_value, child(pointer, "background"),
                                               {"r", "g", "b", "a"});
        if (!color)
            return std::nullopt;
        result.background = CinematicRgbaColor{(*color)[0], (*color)[1], (*color)[2], (*color)[3]};
    }
    return result;
}

std::optional<SavedCinematic> decode_cinematic(Decoder& d, const jsoncons::json& value,
                                               std::string_view pointer)
{
    if (!d.object(value, pointer,
                  {"owner", "video", "audioSource", "audioAsset", "backgroundAudioMix",
                   "presentation", "volume", "muted", "playback", "loopCount", "sourceEvent"}))
        return std::nullopt;
    const auto* owner_value = d.member(value, "owner", pointer);
    const auto* video_value = d.member(value, "video", pointer);
    const auto* source_value = d.member(value, "audioSource", pointer);
    const auto* asset_value = d.member(value, "audioAsset", pointer);
    const auto* mix_value = d.member(value, "backgroundAudioMix", pointer);
    const auto* presentation_value = d.member(value, "presentation", pointer);
    const auto* volume_value = d.member(value, "volume", pointer);
    const auto* muted_value = d.member(value, "muted", pointer);
    const auto* playback_value = d.member(value, "playback", pointer);
    const auto* loop_count_value = d.member(value, "loopCount", pointer);
    const auto* event_value = d.member(value, "sourceEvent", pointer);
    if (!owner_value || !video_value || !source_value || !asset_value || !mix_value ||
        !presentation_value || !volume_value || !muted_value || !playback_value ||
        !loop_count_value || !event_value)
        return std::nullopt;
    auto owner = decode_presentation_owner(d, *owner_value, child(pointer, "owner"));
    auto video = d.id<AssetId>(*video_value, child(pointer, "video"));
    const auto source = decode_enum(d, *source_value, child(pointer, "audioSource"),
                                    compiled::CinematicAudioSource::External);
    std::optional<AssetId> audio_asset;
    if (!asset_value->is_null()) {
        audio_asset = d.id<AssetId>(*asset_value, child(pointer, "audioAsset"));
        if (!audio_asset)
            return std::nullopt;
    }
    const auto mix = decode_enum(d, *mix_value, child(pointer, "backgroundAudioMix"),
                                 compiled::CinematicBackgroundAudioMix::Continue);
    auto presentation =
        decode_cinematic_presentation(d, *presentation_value, child(pointer, "presentation"));
    const auto volume = d.finite_number(*volume_value, child(pointer, "volume"));
    const auto muted = d.boolean(*muted_value, child(pointer, "muted"));
    const auto transport =
        decode_playback_transport(d, *playback_value, child(pointer, "playback"));
    const auto loop_count =
        d.unsigned_integer<std::uint64_t>(*loop_count_value, child(pointer, "loopCount"));
    std::optional<SavedCinematicSceneEvent> source_event;
    if (!event_value->is_null()) {
        const auto ep = child(pointer, "sourceEvent");
        if (!d.object(*event_value, ep, {"invocation", "scene", "event"}))
            return std::nullopt;
        const auto* invocation_value = d.member(*event_value, "invocation", ep);
        const auto* scene_value = d.member(*event_value, "scene", ep);
        const auto* step_value = d.member(*event_value, "event", ep);
        if (!invocation_value || !scene_value || !step_value)
            return std::nullopt;
        const auto invocation =
            d.unsigned_integer<std::uint64_t>(*invocation_value, child(ep, "invocation"), true);
        auto scene = d.id<SceneId>(*scene_value, child(ep, "scene"));
        auto step = d.id<SceneStepId>(*step_value, child(ep, "event"));
        if (!invocation || !scene || !step)
            return std::nullopt;
        source_event = SavedCinematicSceneEvent{SavedFlowFrameId{*invocation}, std::move(*scene),
                                                std::move(*step)};
    }
    if (!owner || !video || !source || !mix || !presentation || !volume || !muted || !transport ||
        !loop_count)
        return std::nullopt;
    return SavedCinematic{std::move(*owner),
                          std::move(*video),
                          *source,
                          std::move(audio_asset),
                          *mix,
                          std::move(*presentation),
                          *volume,
                          *muted,
                          CinematicPlaybackState{*transport, *loop_count},
                          std::move(source_event)};
}

jsoncons::json encode_stage_nodes(const SaveState& save)
{
    std::set<SavedStageNodeKey> keys;
    for (const auto& [key, value] : save.stage_desired)
        keys.insert(key);
    for (const auto& [key, value] : save.controlled_playback)
        keys.insert(key);
    for (const auto& [key, value] : save.stage_parameters)
        keys.insert(key);
    for (const auto& [key, value] : save.stage_lights)
        keys.insert(key);
    for (const auto& [key, value] : save.stage_audio)
        keys.insert(key);
    for (const auto& [key, value] : save.stage_camera_lenses)
        keys.insert(key);
    for (const auto& [key, value] : save.stage_particle_emitting)
        keys.insert(key);
    for (const auto& [key, value] : save.stage_features)
        keys.insert(key);
    for (const auto& [key, value] : save.stage_motion)
        keys.insert(key);
    for (const auto& [key, value] : save.model_motion_phases)
        keys.insert(key);
    for (const auto& [key, value] : save.model_playback)
        keys.insert(key);
    for (const auto& [key, value] : save.stage_composition_inputs)
        keys.insert(key);
    jsoncons::json records = jsoncons::json::array();
    for (const auto& key : keys) {
        const auto transform = save.stage_desired.find(key);
        const auto feature = save.stage_features.find(key);
        const auto motion = save.stage_motion.find(key);
        const auto phase = save.model_motion_phases.find(key);
        const auto playback = save.model_playback.find(key);
        const auto inputs = save.stage_composition_inputs.find(key);
        jsoncons::json record = jsoncons::json::object(
            {{"owner", encode_presentation_owner(key.owner)},
             {"slot", key.slot.text()},
             {"address", encode_stage_address(key.address)},
             {"transform", transform == save.stage_desired.end()
                               ? jsoncons::json::null()
                               : encode_stage_transform(transform->second)},
             {"feature", feature == save.stage_features.end()
                             ? jsoncons::json::null()
                             : encode_stage_feature(feature->second)},
             {"motion", motion == save.stage_motion.end() ? jsoncons::json::null()
                                                          : encode_ambient_motion(motion->second)},
             {"compositionInputs", inputs == save.stage_composition_inputs.end()
                                       ? jsoncons::json::null()
                                       : encode_composition_inputs(inputs->second)}});
        if (const auto it = save.controlled_playback.find(key);
            it != save.controlled_playback.end()) {
            record.insert_or_assign("controlledPlayback", encode_playback_transport(it->second));
        }
        if (playback != save.model_playback.end())
            record.insert_or_assign("modelPlayback", encode_model_playback(playback->second));
        if (const auto light = save.stage_lights.find(key); light != save.stage_lights.end())
            record.insert_or_assign("light", encode_light_override(light->second));
        if (const auto parameters = save.stage_parameters.find(key);
            parameters != save.stage_parameters.end())
            encode_stage_parameters(record, parameters->second);
        if (const auto audio = save.stage_audio.find(key); audio != save.stage_audio.end())
            record.insert_or_assign("audioPlayback", encode_stage_audio(audio->second));
        if (const auto lens = save.stage_camera_lenses.find(key);
            lens != save.stage_camera_lenses.end())
            record.insert_or_assign("cameraLens", encode_camera_lens(lens->second));
        if (const auto emitting = save.stage_particle_emitting.find(key);
            emitting != save.stage_particle_emitting.end())
            record.insert_or_assign("particleEmitting", emitting->second);
        if (phase != save.model_motion_phases.end()) {
            auto phases = jsoncons::json::object();
            for (const auto& [id, value] : phase->second) {
                auto encoded = encode_stage_motion(
                    BoundStageNodeMotion{value.track, true, value.playback_rate});
                encoded.insert_or_assign("elapsedUs", static_cast<std::int64_t>(value.elapsed_us));
                phases.insert_or_assign(id.text(), std::move(encoded));
            }
            record.insert_or_assign("modelMotionPhases", std::move(phases));
        }
        records.push_back(std::move(record));
    }
    return records;
}

struct SavedStageRecords {
    SavedStageDesiredState desired;
    SavedStageFeatureState features;
    SavedStageMotionState motion;
    SavedModelMotionPhases phases;
    SavedModelPlaybackState playback;
    SavedStageCompositionInputs inputs;
    SavedStageLightState lights;
    SavedStageParameterState parameters;
    SavedStageAudioState audio;
    SavedStageCameraLensState camera_lenses;
    SavedStageParticleEmittingState particle_emitting;
    SavedControlledStagePlayback controlled;
};

template<class Emplace>
bool decode_ambient_entries(Decoder& d, const jsoncons::json& value, const std::string& pointer,
                            Emplace&& emplace)
{
    if (!value.is_object() || value.empty()) {
        d.error(k_type, "Expected a nonempty object of Ambient Motion Entries.", pointer);
        return false;
    }
    for (const auto& member : value.object_range()) {
        const std::string name(member.key());
        const auto path = child(pointer, name);
        auto id = AmbientMotionEntryId::create(name);
        if (!id) {
            d.error(k_value, "Invalid Ambient Motion Entry ID.", path);
            return false;
        }
        if (!emplace(std::move(id).value(), member.value(), path))
            return false;
    }
    return true;
}

std::optional<ModelMotionPhase> decode_model_motion_phase(Decoder& d, const jsoncons::json& value,
                                                          std::string_view pointer)
{
    if (!d.object(value, pointer, {"mode", "track", "enabled", "playbackRate", "elapsedUs"}))
        return std::nullopt;
    const auto* elapsed = d.member(value, "elapsedUs", pointer);
    const auto micros =
        elapsed ? d.unsigned_integer<std::uint64_t>(*elapsed, child(pointer, "elapsedUs"))
                : std::nullopt;
    auto binding = value;
    binding.erase("elapsedUs");
    const auto motion = decode_stage_motion(d, binding, pointer);
    const auto* bound = motion ? std::get_if<BoundStageNodeMotion>(&*motion) : nullptr;
    if (!bound || !bound->enabled || !micros ||
        *micros > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        d.error(k_value, "Invalid durable Model Motion phase.", std::string(pointer));
        return std::nullopt;
    }
    return ModelMotionPhase{bound->track, bound->playback_rate, static_cast<std::int64_t>(*micros)};
}

std::optional<SavedStageRecords> decode_stage_nodes(Decoder& d, const jsoncons::json& value,
                                                    std::string_view pointer)
{
    if (!value.is_array()) {
        d.error(k_type, "Expected a Stage Node record array.", std::string(pointer));
        return std::nullopt;
    }
    SavedStageRecords result;
    std::set<SavedStageNodeKey> keys;
    for (std::size_t i = 0; i < value.size(); ++i) {
        const auto* entry_ptr = json_access::element(value, i);
        if (!entry_ptr)
            return std::nullopt;
        const auto& entry = *entry_ptr;
        const auto path = child(pointer, std::to_string(i));
        if (!d.object(entry, path,
                      {"owner", "slot", "address", "transform", "feature", "motion",
                       "modelPlayback", "modelMotionPhases", "compositionInputs", "light",
                       "audioSource", "audioPlayback", "compositing", "deformation",
                       "particleEmitter", "particleEmitting", "simulationSurface",
                       "controlledPlayback", "cameraLens"}))
            return std::nullopt;
        const auto* owner_value = d.member(entry, "owner", path);
        const auto* slot_value = d.member(entry, "slot", path);
        const auto* address_value = d.member(entry, "address", path);
        const auto* transform_value = d.member(entry, "transform", path);
        const auto* feature_value = d.member(entry, "feature", path);
        const auto* motion_value = d.member(entry, "motion", path);
        const auto* controlled = json_access::member(entry, "controlledPlayback");
        const auto* playback_value = json_access::member(entry, "modelPlayback");
        const auto* phase_value = json_access::member(entry, "modelMotionPhases");
        const auto* light_value = json_access::member(entry, "light");
        const auto* audio_value = json_access::member(entry, "audioPlayback");
        const auto* lens_value = json_access::member(entry, "cameraLens");
        const auto* particle_emitting_value = json_access::member(entry, "particleEmitting");
        const bool has_parameters =
            std::ranges::any_of(k_parameter_attachments, [&](std::string_view attachment) {
                return entry.is_object() && entry.contains(attachment);
            });
        const auto* composition_inputs_value = d.member(entry, "compositionInputs", path);
        if (!owner_value || !slot_value || !address_value || !transform_value || !feature_value ||
            !motion_value || !composition_inputs_value)
            return std::nullopt;
        auto owner = decode_presentation_owner(d, *owner_value, child(path, "owner"));
        auto slot = d.id<StageMountSlotId>(*slot_value, child(path, "slot"));
        auto address = decode_stage_address(d, *address_value, child(path, "address"));
        if (!owner || !slot || !address)
            return std::nullopt;
        SavedStageNodeKey key{std::move(*owner), std::move(*slot), std::move(*address)};
        if (!keys.insert(key).second ||
            (transform_value->is_null() && feature_value->is_null() && motion_value->is_null() &&
             !controlled && !playback_value && !phase_value && !light_value && !audio_value &&
             !lens_value && !particle_emitting_value && !has_parameters &&
             composition_inputs_value->is_null())) {
            d.error(k_value, "Duplicate or empty saved Stage Node record.", path);
            return std::nullopt;
        }
        if (!transform_value->is_null()) {
            auto transform = decode_stage_transform(d, *transform_value, child(path, "transform"));
            if (!transform)
                return std::nullopt;
            result.desired.emplace(key, std::move(*transform));
        }
        if (light_value) {
            auto light = decode_light_override(d, *light_value, child(path, "light"));
            if (!light)
                return std::nullopt;
            result.lights.emplace(key, *light);
        }
        if (has_parameters) {
            auto parameters = decode_stage_parameters(d, entry, path);
            if (!parameters)
                return std::nullopt;
            result.parameters.emplace(key, std::move(*parameters));
        }
        if (!feature_value->is_null()) {
            auto feature =
                decode_stage_feature(d, *feature_value, child(path, "feature"), key.owner);
            if (!feature)
                return std::nullopt;
            if (saved_stage_feature_key(*feature) != key) {
                d.error(k_value, "Stage feature does not match its durable node key.", path);
                return std::nullopt;
            }
            result.features.emplace(key, std::move(*feature));
        }
        if (!motion_value->is_null()) {
            DesiredAmbientMotion entries;
            if (!decode_ambient_entries(
                    d, *motion_value, child(path, "motion"),
                    [&](AmbientMotionEntryId id, const jsoncons::json& item, std::string_view ep) {
                        auto motion = decode_stage_motion(d, item, ep);
                        return motion && entries.emplace(std::move(id), std::move(*motion)).second;
                    }))
                return std::nullopt;
            result.motion.emplace(key, std::move(entries));
        }
        if (controlled) {
            const auto state =
                decode_playback_transport(d, *controlled, child(path, "controlledPlayback"));
            if (!state)
                return std::nullopt;
            result.controlled.emplace(key, *state);
        }
        if (audio_value) {
            auto audio = decode_stage_audio(d, *audio_value, child(path, "audioPlayback"));
            if (!audio)
                return std::nullopt;
            result.audio.emplace(key, *audio);
        }
        if (lens_value) {
            const auto lens = decode_camera_lens(d, *lens_value, child(path, "cameraLens"));
            if (!lens)
                return std::nullopt;
            result.camera_lenses.emplace(key, *lens);
        }
        if (particle_emitting_value) {
            auto emitting = d.boolean(*particle_emitting_value, child(path, "particleEmitting"));
            if (!emitting)
                return std::nullopt;
            result.particle_emitting.emplace(key, *emitting);
        }
        if (playback_value) {
            auto playback = decode_model_playback(d, *playback_value, child(path, "modelPlayback"));
            if (!playback)
                return std::nullopt;
            result.playback.emplace(key, std::move(*playback));
        }
        if (phase_value) {
            ModelMotionPhases phases;
            if (!decode_ambient_entries(
                    d, *phase_value, child(path, "modelMotionPhases"),
                    [&](AmbientMotionEntryId id, const jsoncons::json& item, std::string_view ep) {
                        auto phase = decode_model_motion_phase(d, item, ep);
                        return phase && phases.emplace(std::move(id), std::move(*phase)).second;
                    }))
                return std::nullopt;
            result.phases.emplace(key, std::move(phases));
        }
        if (!composition_inputs_value->is_null()) {
            auto inputs = decode_composition_inputs(d, *composition_inputs_value,
                                                    child(path, "compositionInputs"));
            if (!inputs)
                return std::nullopt;
            result.inputs.emplace(std::move(key), std::move(*inputs));
        }
    }
    return result;
}

} // namespace

jsoncons::json encode_durable_stage_address(const StageNodeAddress& address)
{
    return encode_stage_address(address);
}
std::optional<StageNodeAddress>
decode_durable_stage_address(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    return decode_stage_address(d, value, pointer);
}

jsoncons::json encode_presentation_records(const CompiledProject& project, const SaveState& save)
{
    jsoncons::json motion_selections = jsoncons::json::array();
    for (const auto& value : save.motion_selections)
        motion_selections.push_back(
            jsoncons::json::object({{"owner", encode_presentation_owner(value.owner)},
                                    {"target", encode_selection_target(value.target)},
                                    {"motion", value.motion.text()},
                                    {"policy", encode_motion_policy(value.policy)}}));
    jsoncons::json material_selections = jsoncons::json::array();
    for (const auto& value : save.material_selections)
        material_selections.push_back(
            jsoncons::json::object({{"owner", encode_presentation_owner(value.owner)},
                                    {"target", encode_selection_target(value.target)},
                                    {"material", value.material.text()}}));

    jsoncons::json material_parameters = jsoncons::json::array();
    for (const auto& value : save.material_parameters)
        material_parameters.push_back(jsoncons::json::object(
            {{"owner", encode_presentation_owner(value.owner)},
             {"occurrence", encode_material_occurrence(value.occurrence)},
             {"material", value.material.text()},
             {"parameter", value.parameter},
             {"value",
              value.value ? encode_material_parameter_value(*value.value) : jsoncons::json::null()},
             {"binding", encode_material_binding(value.binding)},
             {"clock", encode_enum(value.clock)}}));

    jsoncons::json postprocess_effects = jsoncons::json::array();
    for (const auto& value : save.postprocess_effects) {
        jsoncons::json parameters = jsoncons::json::array();
        for (const auto& parameter : value.material_parameters)
            parameters.push_back(encode_material_application_parameter(parameter));
        jsoncons::json textures = jsoncons::json::array();
        for (const auto& texture : value.material_textures)
            textures.push_back(jsoncons::json::object(
                {{"name", texture.name}, {"source", texture.source.text()}}));
        postprocess_effects.push_back(
            jsoncons::json::object({{"instance", value.instance.text()},
                                    {"owner", encode_presentation_owner(value.owner)},
                                    {"material", value.material.text()},
                                    {"scope", encode_enum(value.scope)},
                                    {"order", value.order},
                                    {"clock", encode_enum(value.clock)},
                                    {"materialParameters", std::move(parameters)},
                                    {"materialTextures", std::move(textures)},
                                    {"visible", value.visible}}));
    }

    jsoncons::json mounted_stages = jsoncons::json::array();
    for (const auto& mount : save.desired_mounted_stages)
        mounted_stages.push_back(jsoncons::json::object(
            {{"owner", encode_presentation_owner(mount.owner)},
             {"slot", mount.slot.text()},
             {"stage", mount.stage.text()},
             {"order", mount.order},
             {"bounds", mount.bounds ? encode_rect(*mount.bounds) : jsoncons::json::null()},
             {"visible", mount.visible},
             {"admitsInput", mount.admits_input},
             {"duringModalActivity",
              mount.during_modal_activity == StageDuringModalActivity::Visible ? "visible"
                                                                               : "hide"}}));
    jsoncons::json layouts = jsoncons::json::array();
    for (const auto& value : save.mounted_layouts) {
        jsoncons::json inputs = jsoncons::json::array();
        for (const auto& input : value.inputs)
            inputs.push_back(
                jsoncons::json::object({{"input", input.input.text()},
                                        {"source", encode_layout_input_source(input.source)}}));
        jsoncons::json connected_signals = jsoncons::json::array();
        for (const auto& signal : value.connected_signals)
            connected_signals.push_back(signal.text());
        jsoncons::json encoded =
            jsoncons::json::object({{"key", encode_mount_key(value.key)},
                                    {"owner", encode_presentation_owner(value.owner)},
                                    {"layout", value.layout.text()},
                                    {"policy", encode_policy(value.policy, value.scale_overrides)},
                                    {"compositionGroup", encode_enum(value.composition_group)}});
        if (!inputs.empty())
            encoded.insert_or_assign("inputs", std::move(inputs));
        if (!connected_signals.empty())
            encoded.insert_or_assign("connectedSignals", std::move(connected_signals));
        if (value.hud_controller)
            encoded.insert_or_assign(
                "hudController",
                jsoncons::json::object(
                    {{"owner", encode_presentation_owner(value.hud_controller->owner)},
                     {"slot", value.hud_controller->slot.text()},
                     {"address", encode_stage_address(value.hud_controller->address)}}));
        if (!value.feed_bindings.empty()) {
            jsoncons::json feed_bindings = jsoncons::json::array();
            for (const auto& binding : value.feed_bindings)
                feed_bindings.push_back(
                    jsoncons::json::object({{"port", binding.port},
                                            {"owner", encode_presentation_owner(binding.owner)},
                                            {"slot", binding.slot.text()},
                                            {"surface", binding.surface.text()}}));
            encoded.insert_or_assign("feedBindings", std::move(feed_bindings));
        }
        layouts.push_back(std::move(encoded));
    }

    jsoncons::json layout_state_slots = jsoncons::json::array();
    for (const auto& value : save.layout_state_slots)
        layout_state_slots.push_back(
            jsoncons::json::object({{"owner", encode_layout_state_owner(value.scope_owner)},
                                    {"key", encode_mount_key(value.key)},
                                    {"layout", value.layout.text()},
                                    {"value", encode_persistable_value(value.value)}}));

    jsoncons::json desired_audio = jsoncons::json::array();
    for (const auto& value : save.desired_audio)
        desired_audio.push_back(jsoncons::json::object(
            {{"instance", value.instance.text()},
             {"owner", encode_presentation_owner(value.owner)},
             {"purpose", encode_enum(value.purpose)},
             {"pausePolicy", encode_enum(value.pause_policy)},
             {"asset", value.asset.text()},
             {"gain", value.gain},
             {"pan", value.pan},
             {"spatialBinding", encode_audio_spatial_binding(value.spatial_binding)},
             {"fadeInMs", static_cast<std::int64_t>(value.fade_in.count())},
             {"fadeOutMs", static_cast<std::int64_t>(value.fade_out.count())},
             {"replacementKey", encode_optional_id(value.replacement_key)},
             {"loopRange", encode_saved_audio_loop_override(value.loop_range)}}));

    jsoncons::json desired_audio_filters = jsoncons::json::array();
    for (const auto& value : save.desired_audio_filters) {
        auto target = std::visit(
            [](const auto& item) -> jsoncons::json {
                using T = std::decay_t<decltype(item)>;
                if constexpr (std::is_same_v<T, AudioFilterBusTarget>) {
                    constexpr std::array purposes{"music", "ambience", "voice", "sound-effect"};
                    return jsoncons::json::object(
                        {{"kind", "bus"},
                         {"purpose", purposes[static_cast<std::size_t>(item.purpose)]}});
                } else {
                    return jsoncons::json::object(
                        {{"kind", "instance"},
                         {"instanceOwner", encode_presentation_owner(item.instance_owner)},
                         {"instanceId", item.instance_id.text()}});
                }
            },
            value.target);
        auto params = std::visit(
            [](const auto& item) -> jsoncons::json {
                using T = std::decay_t<decltype(item)>;
                if constexpr (std::is_same_v<T, AudioPassFilter>)
                    return jsoncons::json::object(
                        {{"cutoffHz", item.cutoff_hz}, {"order", item.order}, {"wet", item.wet}});
                else
                    return jsoncons::json::object({{"roomSize", item.room_size},
                                                   {"damping", item.damping},
                                                   {"wet", item.wet},
                                                   {"width", item.width}});
            },
            value.params);
        constexpr std::array kinds{"high-pass", "low-pass", "reverb"};
        desired_audio_filters.push_back(
            jsoncons::json::object({{"owner", encode_presentation_owner(value.owner)},
                                    {"target", std::move(target)},
                                    {"filterKind", kinds[static_cast<std::size_t>(value.kind)]},
                                    {"params", std::move(params)}}));
    }

    jsoncons::json cinematics = jsoncons::json::array();
    for (const auto& cinematic : save.cinematics)
        cinematics.push_back(encode_cinematic(cinematic));

    auto presentation = jsoncons::json::object(
        {{"stageNodes", encode_stage_nodes(save)},
         {"cinematics", std::move(cinematics)},
         {"motionSelections", std::move(motion_selections)},
         {"materialSelections", std::move(material_selections)},
         {"materialParameters", std::move(material_parameters)},
         {"postprocessEffects", std::move(postprocess_effects)},
         {"desiredMountedStages", std::move(mounted_stages)},
         {"mountedLayouts", std::move(layouts)},
         {"layoutStateSlots", std::move(layout_state_slots)},
         {"desiredAudio", std::move(desired_audio)},
         {"desiredAudioFilters", std::move(desired_audio_filters)},
         {"presentedText", encode_presented_text(project, save.presented_text)},
         {"activeChoice", encode_choice(project, save.active_choice)}});
    if (!save.inherited_stage_cameras.empty()) {
        auto cameras = jsoncons::json::array();
        for (const auto& [stage, inherited] : save.inherited_stage_cameras) {
            auto record = jsoncons::json::object(
                {{"stage", stage.text()}, {"camera", encode_stage_address(inherited.camera)}});
            if (const auto& offset = inherited.position_offset) {
                auto encoded = jsoncons::json::array();
                encoded.push_back(offset->x);
                encoded.push_back(offset->y);
                encoded.push_back(offset->z);
                record.insert_or_assign("positionOffset", std::move(encoded));
            }
            cameras.push_back(std::move(record));
        }
        presentation.insert_or_assign("inheritedStageCameras", std::move(cameras));
    }
    if (!save.stage_cameras.empty()) {
        auto cameras = jsoncons::json::array();
        for (const auto& [key, camera] : save.stage_cameras) {
            auto record = jsoncons::json::object(
                {{"owner", encode_presentation_owner(key.owner)},
                 {"slot", key.slot.text()},
                 {"selectionOwner", encode_presentation_owner(key.selection_owner)},
                 {"camera", encode_stage_address(camera)}});
            if (key.output.id)
                record.insert_or_assign("output", key.output.id->text());
            cameras.push_back(std::move(record));
        }
        presentation.insert_or_assign("stageCameras", std::move(cameras));
    }
    return presentation;
}

std::optional<SavedInheritedStageCameras>
decode_inherited_stage_cameras(Decoder& d, const jsoncons::json& value, const std::string& pointer)
{
    if (!value.is_array() || value.empty()) {
        d.error(k_type, "Expected a nonempty array of inherited Stage Cameras.", pointer);
        return std::nullopt;
    }
    SavedInheritedStageCameras result;
    for (std::size_t i = 0; i < value.size(); ++i) {
        const auto path = child(pointer, std::to_string(i));
        const auto& entry = *json_access::element(value, i);
        if (!d.object(entry, path, {"stage", "camera", "positionOffset"}))
            return std::nullopt;
        const auto* stage_value = d.member(entry, "stage", path);
        const auto* camera_value = d.member(entry, "camera", path);
        if (!stage_value || !camera_value)
            return std::nullopt;
        auto stage = d.id<StageId>(*stage_value, child(path, "stage"));
        auto camera = decode_stage_address(d, *camera_value, child(path, "camera"));
        if (!stage || !camera)
            return std::nullopt;
        InheritedStageCamera inherited{std::move(*camera)};
        if (const auto* offset = json_access::member(entry, "positionOffset")) {
            const auto decoded = decode_stage_vector<3>(d, *offset, child(path, "positionOffset"));
            if (!decoded)
                return std::nullopt;
            inherited.position_offset = Vec3{(*decoded)[0], (*decoded)[1], (*decoded)[2]};
        }
        if (!result.emplace(std::move(*stage), std::move(inherited)).second) {
            d.error(k_value, "Duplicate inherited Stage Camera.", path);
            return std::nullopt;
        }
    }
    return result;
}

// A record without `output` selects for the first authored viewport.
std::optional<SavedStageCameraSelections>
decode_stage_cameras(Decoder& d, const jsoncons::json& value, const std::string& pointer)
{
    if (!value.is_array() || value.empty()) {
        d.error(k_type, "Expected a nonempty array of Camera Selections.", pointer);
        return std::nullopt;
    }
    SavedStageCameraSelections result;
    for (std::size_t i = 0; i < value.size(); ++i) {
        const auto path = child(pointer, std::to_string(i));
        const auto& entry = *json_access::element(value, i);
        if (!d.object(entry, path, {"owner", "slot", "output", "selectionOwner", "camera"}))
            return std::nullopt;
        const auto* owner_value = d.member(entry, "owner", path);
        const auto* slot_value = d.member(entry, "slot", path);
        const auto* selection_value = d.member(entry, "selectionOwner", path);
        const auto* camera_value = d.member(entry, "camera", path);
        if (!owner_value || !slot_value || !selection_value || !camera_value)
            return std::nullopt;
        auto owner = decode_presentation_owner(d, *owner_value, child(path, "owner"));
        auto slot = d.id<StageMountSlotId>(*slot_value, child(path, "slot"));
        auto selection =
            decode_presentation_owner(d, *selection_value, child(path, "selectionOwner"));
        auto camera = decode_stage_address(d, *camera_value, child(path, "camera"));
        StageOutputKey output;
        if (const auto* output_value = json_access::member(entry, "output")) {
            output.id = d.id<StageOutputId>(*output_value, child(path, "output"));
            if (!output.id)
                return std::nullopt;
        }
        if (!owner || !slot || !selection || !camera)
            return std::nullopt;
        if (!result
                 .emplace(SavedStageCameraSelectionKey{std::move(*owner), std::move(*slot),
                                                       std::move(output), std::move(*selection)},
                          std::move(*camera))
                 .second) {
            d.error(k_value, "Duplicate Camera Selection.", path);
            return std::nullopt;
        }
    }
    return result;
}

std::optional<SavedPresentationRecords>
decode_presentation_records(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!d.object(value, pointer,
                  {"stageNodes", "cinematics", "motionSelections", "materialSelections",
                   "materialParameters", "postprocessEffects", "desiredMountedStages",
                   "mountedLayouts", "layoutStateSlots", "desiredAudio", "desiredAudioFilters",
                   "presentedText", "activeChoice", "inheritedStageCameras", "stageCameras"}))
        return std::nullopt;
    SavedStageCameraSelections stage_cameras;
    if (const auto* cameras = json_access::member(value, "stageCameras")) {
        auto decoded = decode_stage_cameras(d, *cameras, child(pointer, "stageCameras"));
        if (!decoded)
            return std::nullopt;
        stage_cameras = std::move(*decoded);
    }
    SavedInheritedStageCameras inherited_cameras;
    if (const auto* cameras = json_access::member(value, "inheritedStageCameras")) {
        auto decoded =
            decode_inherited_stage_cameras(d, *cameras, child(pointer, "inheritedStageCameras"));
        if (!decoded)
            return std::nullopt;
        inherited_cameras = std::move(*decoded);
    }
    const auto* stage_nodes_value = d.member(value, "stageNodes", pointer);
    auto stage_records =
        stage_nodes_value ? decode_stage_nodes(d, *stage_nodes_value, child(pointer, "stageNodes"))
                          : std::nullopt;
    const auto* cinematics_value = d.member(value, "cinematics", pointer);
    auto cinematics = cinematics_value
                          ? decode_required_array<SavedCinematic>(
                                d, *cinematics_value, child(pointer, "cinematics"),
                                [&d](const jsoncons::json& entry, const std::string& path) {
                                    return decode_cinematic(d, entry, path);
                                })
                          : std::nullopt;
    const auto* motion_selections_value = d.member(value, "motionSelections", pointer);
    const auto* material_selections_value = d.member(value, "materialSelections", pointer);
    const auto* material_parameters_value = d.member(value, "materialParameters", pointer);
    const auto* postprocess_effects_value = d.member(value, "postprocessEffects", pointer);
    const auto* mounted_stages_value = d.member(value, "desiredMountedStages", pointer);
    const auto* layouts_value = d.member(value, "mountedLayouts", pointer);
    const auto* layout_state_slots_value = d.member(value, "layoutStateSlots", pointer);
    const auto* desired_audio_value = d.member(value, "desiredAudio", pointer);
    const auto* desired_audio_filters_value = d.member(value, "desiredAudioFilters", pointer);
    const auto* text_value = d.member(value, "presentedText", pointer);
    const auto* choice_value = d.member(value, "activeChoice", pointer);

    auto motion_selections =
        motion_selections_value
            ? decode_required_array<SavedMotionSelection>(
                  d, *motion_selections_value, child(pointer, "motionSelections"),
                  [&d](const jsoncons::json& entry,
                       const std::string& path) -> std::optional<SavedMotionSelection> {
                      if (!d.object(entry, path, {"owner", "target", "motion", "policy"}))
                          return std::nullopt;
                      const auto* owner_value = d.member(entry, "owner", path);
                      const auto* target_value = d.member(entry, "target", path);
                      const auto* motion_value = d.member(entry, "motion", path);
                      const auto* policy_value = d.member(entry, "policy", path);
                      auto owner = owner_value ? decode_presentation_owner(d, *owner_value,
                                                                           child(path, "owner"))
                                               : std::nullopt;
                      auto target =
                          target_value ? decode_selection_target<MotionSelectionTarget,
                                                                 InteractableDefinitionMotionTarget,
                                                                 InteractableMotionTarget>(
                                             d, *target_value, child(path, "target"))
                                       : std::nullopt;
                      auto motion = motion_value ? d.id<AnimationMotionId>(*motion_value,
                                                                           child(path, "motion"))
                                                 : std::nullopt;
                      auto policy = policy_value ? decode_motion_policy(d, *policy_value,
                                                                        child(path, "policy"))
                                                 : std::nullopt;
                      if (!owner || !target || !motion || !policy)
                          return std::nullopt;
                      return SavedMotionSelection{std::move(*owner), std::move(*target),
                                                  std::move(*motion), std::move(*policy)};
                  })
            : std::nullopt;
    auto material_selections =
        material_selections_value
            ? decode_required_array<SavedMaterialSelection>(
                  d, *material_selections_value, child(pointer, "materialSelections"),
                  [&d](const jsoncons::json& entry,
                       const std::string& entry_pointer) -> std::optional<SavedMaterialSelection> {
                      if (!d.object(entry, entry_pointer, {"material", "owner", "target"}))
                          return std::nullopt;
                      const auto* owner_value = d.member(entry, "owner", entry_pointer);
                      const auto* target_value = d.member(entry, "target", entry_pointer);
                      const auto* material_value = d.member(entry, "material", entry_pointer);
                      auto owner = owner_value ? decode_presentation_owner(
                                                     d, *owner_value, child(entry_pointer, "owner"))
                                               : std::nullopt;
                      auto target =
                          target_value
                              ? decode_selection_target<MaterialSelectionTarget,
                                                        InteractableDefinitionMaterialOccurrence,
                                                        InteractableMaterialOccurrence>(
                                    d, *target_value, child(entry_pointer, "target"))
                              : std::nullopt;
                      auto material =
                          material_value
                              ? d.id<MaterialId>(*material_value, child(entry_pointer, "material"))
                              : std::nullopt;
                      return owner && target && material
                                 ? std::optional<SavedMaterialSelection>{SavedMaterialSelection{
                                       std::move(*owner), std::move(*target), std::move(*material)}}
                                 : std::nullopt;
                  })
            : std::nullopt;

    auto material_parameters =
        material_parameters_value
            ? decode_required_array<SavedMaterialParameter>(
                  d, *material_parameters_value, child(pointer, "materialParameters"),
                  [&d](const jsoncons::json& entry,
                       const std::string& entry_pointer) -> std::optional<SavedMaterialParameter> {
                      if (!d.object(entry, entry_pointer,
                                    {"binding", "clock", "material", "occurrence", "owner",
                                     "parameter", "value"}))
                          return std::nullopt;
                      const auto* owner_value = d.member(entry, "owner", entry_pointer);
                      const auto* occurrence_value = d.member(entry, "occurrence", entry_pointer);
                      const auto* material_value = d.member(entry, "material", entry_pointer);
                      const auto* parameter_value = d.member(entry, "parameter", entry_pointer);
                      const auto* payload_value = d.member(entry, "value", entry_pointer);
                      const auto* binding_value = d.member(entry, "binding", entry_pointer);
                      const auto* clock_value = d.member(entry, "clock", entry_pointer);
                      auto owner = owner_value ? decode_presentation_owner(
                                                     d, *owner_value, child(entry_pointer, "owner"))
                                               : std::nullopt;
                      auto occurrence =
                          occurrence_value
                              ? decode_material_occurrence(d, *occurrence_value,
                                                           child(entry_pointer, "occurrence"))
                              : std::nullopt;
                      auto material =
                          material_value
                              ? d.id<MaterialId>(*material_value, child(entry_pointer, "material"))
                              : std::nullopt;
                      auto parameter = parameter_value ? d.string(*parameter_value,
                                                                  child(entry_pointer, "parameter"))
                                                       : std::nullopt;
                      std::optional<std::optional<compiled::MaterialParameterValue>> payload;
                      if (payload_value) {
                          if (payload_value->is_null())
                              payload = std::optional<compiled::MaterialParameterValue>{};
                          else if (auto decoded = decode_material_parameter_value(
                                       d, *payload_value, child(entry_pointer, "value")))
                              payload = std::optional<compiled::MaterialParameterValue>{
                                  std::move(*decoded)};
                      }
                      auto binding = binding_value
                                         ? decode_material_binding(d, *binding_value,
                                                                   child(entry_pointer, "binding"))
                                         : std::nullopt;
                      auto clock = clock_value
                                       ? decode_enum(d, *clock_value, child(entry_pointer, "clock"),
                                                     MaterialClockPolicy::UnscaledPresentation)
                                       : std::nullopt;
                      return owner && occurrence && material && parameter && !parameter->empty() &&
                                     payload && binding && clock
                                 ? std::optional<SavedMaterialParameter>{SavedMaterialParameter{
                                       std::move(*owner), std::move(*occurrence),
                                       std::move(*material), std::move(*parameter),
                                       std::move(*payload), std::move(*binding), *clock}}
                                 : std::nullopt;
                  })
            : std::nullopt;

    auto postprocess_effects =
        postprocess_effects_value
            ? decode_required_array<SavedPostprocessEffect>(
                  d, *postprocess_effects_value, child(pointer, "postprocessEffects"),
                  [&d](const jsoncons::json& entry, const std::string& entry_pointer)
                      -> std::
                          optional<SavedPostprocessEffect> {
                              if (!d.object(entry, entry_pointer,
                                            {"clock", "instance", "material", "materialParameters",
                                             "materialTextures", "order", "owner", "scope",
                                             "visible"}))
                                  return std::nullopt;
                              const auto* instance_value =
                                  d.member(entry, "instance", entry_pointer);
                              const auto* owner_value = d.member(entry, "owner", entry_pointer);
                              const auto* material_value =
                                  d.member(entry, "material", entry_pointer);
                              const auto* scope_value = d.member(entry, "scope", entry_pointer);
                              const auto* material_parameters_value =
                                  d.member(entry, "materialParameters", entry_pointer);
                              const auto* material_textures_value =
                                  d.member(entry, "materialTextures", entry_pointer);
                              const auto* order_value = d.member(entry, "order", entry_pointer);
                              const auto* clock_value = d.member(entry, "clock", entry_pointer);
                              const auto* visible_value = d.member(entry, "visible", entry_pointer);
                              auto instance = instance_value ? d.id<PostprocessEffectInstanceId>(
                                                                   *instance_value,
                                                                   child(entry_pointer, "instance"))
                                                             : std::nullopt;
                              auto owner = owner_value
                                               ? decode_presentation_owner(
                                                     d, *owner_value, child(entry_pointer, "owner"))
                                               : std::nullopt;
                              auto material =
                                  material_value
                                      ? d.id<MaterialId>(*material_value,
                                                         child(entry_pointer, "material"))
                                      : std::nullopt;
                              auto scope =
                                  scope_value
                                      ? decode_enum(
                                            d, *scope_value, child(entry_pointer, "scope"),
                                            compiled::MaterialPostprocessScope::FullGameViewport)
                                      : std::nullopt;
                              auto order = order_value ? decode_order(d, *order_value,
                                                                      child(entry_pointer, "order"))
                                                       : std::nullopt;
                              auto clock =
                                  clock_value
                                      ? decode_enum(d, *clock_value, child(entry_pointer, "clock"),
                                                    MaterialClockPolicy::UnscaledPresentation)
                                      : std::nullopt;
                              auto material_parameters =
                                  material_parameters_value
                                      ? d.array<compiled::MaterialApplicationParameterOverride>(
                                            *material_parameters_value,
                                            child(entry_pointer, "materialParameters"),
                                            [&](const jsoncons::json& item,
                                                const std::string& item_pointer) {
                                                return decode_material_application_parameter(
                                                    d, item, item_pointer);
                                            })
                                      : std::nullopt;
                              auto material_textures =
                                  material_textures_value
                                      ? d
                                            .array<compiled::MaterialApplicationTextureOverride>(
                                                *material_textures_value,
                                                child(entry_pointer, "materialTextures"),
                                                [&](const jsoncons::json& item, const std::string&
                                                                                    item_pointer) -> std::
                                                                                                      optional<
                                                                                                          compiled::
                                                                                                              MaterialApplicationTextureOverride> {
                                                                                                          if (!d.object(
                                                                                                                  item,
                                                                                                                  item_pointer,
                                                                                                                  {"name",
                                                                                                                   "source"}))
                                                                                                              return std::
                                                                                                                  nullopt;
                                                                                                          const auto* name_value =
                                                                                                              d.member(
                                                                                                                  item,
                                                                                                                  "name",
                                                                                                                  item_pointer);
                                                                                                          const auto* source_value =
                                                                                                              d.member(
                                                                                                                  item,
                                                                                                                  "source",
                                                                                                                  item_pointer);
                                                                                                          auto name =
                                                                                                              name_value
                                                                                                                  ? d.string(
                                                                                                                        *name_value,
                                                                                                                        child(
                                                                                                                            item_pointer,
                                                                                                                            "name"))
                                                                                                                  : std::
                                                                                                                        nullopt;
                                                                                                          auto source =
                                                                                                              source_value
                                                                                                                  ? d.id<
                                                                                                                        AssetId>(
                                                                                                                        *source_value,
                                                                                                                        child(
                                                                                                                            item_pointer,
                                                                                                                            "source"))
                                                                                                                  : std::
                                                                                                                        nullopt;
                                                                                                          return name && source
                                                                                                                     ? std::optional<
                                                                                                                           compiled::
                                                                                                                               MaterialApplicationTextureOverride>{{std::move(
                                                                                                                                                                        *name),
                                                                                                                                                                    std::move(
                                                                                                                                                                        *source)}}
                                                                                                                     : std::
                                                                                                                           nullopt;
                                                                                                      })
                                      : std::nullopt;
                              auto visible =
                                  visible_value
                                      ? d.boolean(*visible_value, child(entry_pointer, "visible"))
                                      : std::nullopt;
                              return instance && owner && material && scope && order && clock &&
                                             material_parameters && material_textures && visible
                                         ? std::optional<
                                               SavedPostprocessEffect>{SavedPostprocessEffect{
                                               std::move(*instance), std::move(*owner),
                                               std::move(*material), *scope, *order, *clock,
                                               std::move(*material_parameters),
                                               std::move(*material_textures), *visible}}
                                         : std::nullopt;
                          })
            : std::nullopt;

    auto mounted_stages =
        mounted_stages_value
            ? decode_required_array<SavedMountedStage>(
                  d, *mounted_stages_value, child(pointer, "desiredMountedStages"),
                  [&d](const jsoncons::json& entry,
                       const std::string& path) -> std::optional<SavedMountedStage> {
                      if (!d.object(entry, path,
                                    {"owner", "slot", "stage", "order", "bounds", "visible",
                                     "admitsInput", "duringModalActivity"}))
                          return std::nullopt;
                      const auto* owner_value = d.member(entry, "owner", path);
                      const auto* slot_value = d.member(entry, "slot", path);
                      const auto* stage_value = d.member(entry, "stage", path);
                      const auto* order_value = d.member(entry, "order", path);
                      const auto* bounds_value = d.member(entry, "bounds", path);
                      const auto* visible_value = d.member(entry, "visible", path);
                      const auto* input_value = d.member(entry, "admitsInput", path);
                      const auto* modal_value = d.member(entry, "duringModalActivity", path);
                      if (!owner_value || !slot_value || !stage_value || !order_value ||
                          !bounds_value || !visible_value || !input_value || !modal_value)
                          return std::nullopt;
                      auto owner = decode_presentation_owner(d, *owner_value, child(path, "owner"));
                      auto slot = d.id<StageMountSlotId>(*slot_value, child(path, "slot"));
                      auto stage = d.id<StageId>(*stage_value, child(path, "stage"));
                      auto order = decode_order(d, *order_value, child(path, "order"));
                      std::optional<compiled::NormalizedRect> bounds;
                      if (!bounds_value->is_null()) {
                          bounds = decode_rect(d, *bounds_value, child(path, "bounds"));
                          if (!bounds || !valid_stage_mount_bounds(*bounds)) {
                              d.error(k_type, "Expected normalized Stage viewport bounds.",
                                      child(path, "bounds"));
                              return std::nullopt;
                          }
                      }
                      auto visible = d.boolean(*visible_value, child(path, "visible"));
                      auto input = d.boolean(*input_value, child(path, "admitsInput"));
                      auto modal = d.string(*modal_value, child(path, "duringModalActivity"));
                      if (modal && *modal != "hide" && *modal != "visible") {
                          d.error(k_type, "Expected hide or visible.",
                                  child(path, "duringModalActivity"));
                          return std::nullopt;
                      }
                      if (!owner || !slot || !stage || !order || !visible || !input || !modal)
                          return std::nullopt;
                      return SavedMountedStage{std::move(*owner),
                                               std::move(*slot),
                                               std::move(*stage),
                                               *order,
                                               bounds,
                                               *visible,
                                               *input,
                                               *modal == "visible"
                                                   ? StageDuringModalActivity::Visible
                                                   : StageDuringModalActivity::Hide};
                  })
            : std::nullopt;

    auto layouts =
        layouts_value
            ? decode_required_array<SavedMountedLayout>(
                  d, *layouts_value, child(pointer, "mountedLayouts"),
                  [&d](const jsoncons::json& entry,
                       const std::string& entry_pointer) -> std::optional<SavedMountedLayout> {
                      if (!d.object(entry, entry_pointer,
                                    {"key", "owner", "layout", "policy", "compositionGroup",
                                     "inputs", "connectedSignals", "hudController",
                                     "feedBindings"}))
                          return std::nullopt;
                      const auto* key_value = d.member(entry, "key", entry_pointer);
                      const auto* owner_value = d.member(entry, "owner", entry_pointer);
                      const auto* layout_value = d.member(entry, "layout", entry_pointer);
                      const auto* policy_value = d.member(entry, "policy", entry_pointer);
                      const auto* group_value = d.member(entry, "compositionGroup", entry_pointer);
                      const auto* inputs_value = json_access::member(entry, "inputs");
                      const auto* signals_value = json_access::member(entry, "connectedSignals");
                      auto key = key_value
                                     ? decode_mount_key(d, *key_value, child(entry_pointer, "key"))
                                     : std::nullopt;
                      auto owner = owner_value ? decode_presentation_owner(
                                                     d, *owner_value, child(entry_pointer, "owner"))
                                               : std::nullopt;
                      auto layout = layout_value ? d.id<LayoutId>(*layout_value,
                                                                  child(entry_pointer, "layout"))
                                                 : std::nullopt;
                      auto policy = policy_value ? decode_policy(d, *policy_value,
                                                                 child(entry_pointer, "policy"))
                                                 : std::nullopt;
                      auto group = group_value
                                       ? decode_enum(d, *group_value,
                                                     child(entry_pointer, "compositionGroup"),
                                                     PresentationCompositionGroup::Debug)
                                       : std::nullopt;
                      std::optional<std::vector<LayoutInputAssignment>> inputs =
                          std::vector<LayoutInputAssignment>{};
                      if (inputs_value)
                          inputs = decode_required_array<LayoutInputAssignment>(
                              d, *inputs_value, child(entry_pointer, "inputs"),
                              [&d](const jsoncons::json& input, const std::string& input_pointer)
                                  -> std::optional<LayoutInputAssignment> {
                                  if (!d.object(input, input_pointer, {"input", "source"}))
                                      return std::nullopt;
                                  const auto* id_value = d.member(input, "input", input_pointer);
                                  const auto* source_value =
                                      d.member(input, "source", input_pointer);
                                  auto id = id_value ? d.id<LayoutInputId>(
                                                           *id_value, child(input_pointer, "input"))
                                                     : std::nullopt;
                                  auto source = source_value ? decode_layout_input_source(
                                                                   d, *source_value,
                                                                   child(input_pointer, "source"))
                                                             : std::nullopt;
                                  return id && source
                                             ? std::optional<LayoutInputAssignment>{{std::move(*id),
                                                                                     std::move(
                                                                                         *source)}}
                                             : std::nullopt;
                              });
                      std::optional<std::vector<LayoutSignalId>> signals =
                          std::vector<LayoutSignalId>{};
                      if (signals_value)
                          signals = decode_required_array<LayoutSignalId>(
                              d, *signals_value, child(entry_pointer, "connectedSignals"),
                              [&d](const jsoncons::json& signal, const std::string& signal_pointer)
                                  -> std::optional<LayoutSignalId> {
                                  return d.id<LayoutSignalId>(signal, signal_pointer);
                              });
                      std::optional<SavedStageNodeKey> hud_controller;
                      if (const auto* hud = json_access::member(entry, "hudController")) {
                          const auto hud_pointer = child(entry_pointer, "hudController");
                          if (!d.object(*hud, hud_pointer, {"owner", "slot", "address"}))
                              return std::nullopt;
                          const auto* hud_owner_value = d.member(*hud, "owner", hud_pointer);
                          const auto* slot_value = d.member(*hud, "slot", hud_pointer);
                          const auto* address_value = d.member(*hud, "address", hud_pointer);
                          auto hud_owner =
                              hud_owner_value
                                  ? decode_presentation_owner(d, *hud_owner_value,
                                                              child(hud_pointer, "owner"))
                                  : std::nullopt;
                          auto slot =
                              slot_value
                                  ? d.id<StageMountSlotId>(*slot_value, child(hud_pointer, "slot"))
                                  : std::nullopt;
                          auto address = address_value
                                             ? decode_stage_address(d, *address_value,
                                                                    child(hud_pointer, "address"))
                                             : std::nullopt;
                          if (!hud_owner || !slot || !address)
                              return std::nullopt;
                          hud_controller = SavedStageNodeKey{std::move(*hud_owner),
                                                             std::move(*slot), std::move(*address)};
                      }
                      std::optional<std::vector<SavedLayoutFeedBinding>> feed_bindings =
                          std::vector<SavedLayoutFeedBinding>{};
                      if (const auto* feeds_value = json_access::member(entry, "feedBindings")) {
                          feed_bindings = decode_required_array<SavedLayoutFeedBinding>(
                              d, *feeds_value, child(entry_pointer, "feedBindings"),
                              [&d](const jsoncons::json& feed, const std::string& feed_pointer)
                                  -> std::optional<SavedLayoutFeedBinding> {
                                  if (!d.object(feed, feed_pointer,
                                                {"port", "owner", "slot", "surface"}))
                                      return std::nullopt;
                                  const auto* port_value = d.member(feed, "port", feed_pointer);
                                  const auto* feed_owner_value =
                                      d.member(feed, "owner", feed_pointer);
                                  const auto* slot_value = d.member(feed, "slot", feed_pointer);
                                  const auto* surface_value =
                                      d.member(feed, "surface", feed_pointer);
                                  auto port = port_value ? d.string(*port_value,
                                                                    child(feed_pointer, "port"))
                                                         : std::nullopt;
                                  auto feed_owner =
                                      feed_owner_value
                                          ? decode_presentation_owner(d, *feed_owner_value,
                                                                      child(feed_pointer, "owner"))
                                          : std::nullopt;
                                  auto slot = slot_value
                                                  ? d.id<StageMountSlotId>(
                                                        *slot_value, child(feed_pointer, "slot"))
                                                  : std::nullopt;
                                  auto surface =
                                      surface_value
                                          ? d.id<RenderSurfaceId>(*surface_value,
                                                                  child(feed_pointer, "surface"))
                                          : std::nullopt;
                                  if (!port || port->empty() || !feed_owner || !slot || !surface)
                                      return std::nullopt;
                                  return SavedLayoutFeedBinding{
                                      std::move(*port), std::move(*feed_owner), std::move(*slot),
                                      std::move(*surface)};
                              });
                      }
                      return key && owner && layout && policy && group && inputs && signals &&
                                     feed_bindings
                                 ? std::optional<SavedMountedLayout>{{std::move(*key),
                                                                      std::move(*owner),
                                                                      std::move(*layout),
                                                                      std::move(policy->policy),
                                                                      std::move(
                                                                          policy->scale_overrides),
                                                                      *group, std::move(*inputs),
                                                                      std::move(*signals),
                                                                      std::move(hud_controller),
                                                                      std::move(*feed_bindings)}}
                                 : std::nullopt;
                  })
            : std::nullopt;

    auto layout_state_slots =
        layout_state_slots_value
            ? decode_required_array<SavedLayoutStateSlot>(
                  d, *layout_state_slots_value, child(pointer, "layoutStateSlots"),
                  [&d](const jsoncons::json& entry,
                       const std::string& entry_pointer) -> std::optional<SavedLayoutStateSlot> {
                      if (!d.object(entry, entry_pointer, {"owner", "key", "layout", "value"}))
                          return std::nullopt;
                      const auto* owner_value = d.member(entry, "owner", entry_pointer);
                      const auto* key_value = d.member(entry, "key", entry_pointer);
                      const auto* layout_value = d.member(entry, "layout", entry_pointer);
                      const auto* state_value = d.member(entry, "value", entry_pointer);
                      auto owner = owner_value ? decode_layout_state_owner(
                                                     d, *owner_value, child(entry_pointer, "owner"))
                                               : std::nullopt;
                      auto key = key_value
                                     ? decode_mount_key(d, *key_value, child(entry_pointer, "key"))
                                     : std::nullopt;
                      auto layout = layout_value ? d.id<LayoutId>(*layout_value,
                                                                  child(entry_pointer, "layout"))
                                                 : std::nullopt;
                      auto state = state_value ? decode_persistable_value(
                                                     d, *state_value, child(entry_pointer, "value"))
                                               : std::nullopt;
                      return owner && key && layout && state
                                 ? std::optional<SavedLayoutStateSlot>{{std::move(*owner),
                                                                        std::move(*key),
                                                                        std::move(*layout),
                                                                        std::move(*state)}}
                                 : std::nullopt;
                  })
            : std::nullopt;

    auto desired_audio =
        desired_audio_value
            ? decode_required_array<SavedDesiredAudio>(
                  d, *desired_audio_value, child(pointer, "desiredAudio"),
                  [&d](const jsoncons::json& entry,
                       const std::string& entry_pointer) -> std::optional<SavedDesiredAudio> {
                      if (!d.object(entry, entry_pointer,
                                    {"instance", "owner", "purpose", "pausePolicy", "asset", "gain",
                                     "pan", "spatialBinding", "fadeInMs", "fadeOutMs",
                                     "replacementKey", "loopRange"}))
                          return std::nullopt;
                      const auto* instance_value = d.member(entry, "instance", entry_pointer);
                      const auto* owner_value = d.member(entry, "owner", entry_pointer);
                      const auto* purpose_value = d.member(entry, "purpose", entry_pointer);
                      const auto* pause_value = d.member(entry, "pausePolicy", entry_pointer);
                      const auto* asset_value = d.member(entry, "asset", entry_pointer);
                      const auto* gain_value = d.member(entry, "gain", entry_pointer);
                      const auto* pan_value = d.member(entry, "pan", entry_pointer);
                      const auto* spatial_binding_value =
                          d.member(entry, "spatialBinding", entry_pointer);
                      const auto* fade_in_value = d.member(entry, "fadeInMs", entry_pointer);
                      const auto* fade_out_value = d.member(entry, "fadeOutMs", entry_pointer);
                      const auto* replacement_value =
                          d.member(entry, "replacementKey", entry_pointer);
                      auto instance = instance_value
                                          ? d.id<DesiredAudioInstanceId>(
                                                *instance_value, child(entry_pointer, "instance"))
                                          : std::nullopt;
                      auto owner = owner_value ? decode_presentation_owner(
                                                     d, *owner_value, child(entry_pointer, "owner"))
                                               : std::nullopt;
                      auto purpose = purpose_value ? decode_enum(d, *purpose_value,
                                                                 child(entry_pointer, "purpose"),
                                                                 compiled::AudioPurpose::UiSound)
                                                   : std::nullopt;
                      auto pause_policy =
                          pause_value
                              ? decode_enum(d, *pause_value, child(entry_pointer, "pausePolicy"),
                                            compiled::AudioPausePolicy::Unscaled)
                              : std::nullopt;
                      auto asset = asset_value
                                       ? d.id<AssetId>(*asset_value, child(entry_pointer, "asset"))
                                       : std::nullopt;
                      auto gain = gain_value
                                      ? decode_number(d, *gain_value, child(entry_pointer, "gain"))
                                      : std::nullopt;
                      auto pan = pan_value
                                     ? decode_number(d, *pan_value, child(entry_pointer, "pan"))
                                     : std::nullopt;
                      auto spatial_binding =
                          spatial_binding_value
                              ? decode_audio_spatial_binding(d, *spatial_binding_value,
                                                             child(entry_pointer, "spatialBinding"))
                              : std::nullopt;
                      auto fade_in = fade_in_value
                                         ? d.unsigned_integer<std::uint64_t>(
                                               *fade_in_value, child(entry_pointer, "fadeInMs"))
                                         : std::nullopt;
                      auto fade_out = fade_out_value
                                          ? d.unsigned_integer<std::uint64_t>(
                                                *fade_out_value, child(entry_pointer, "fadeOutMs"))
                                          : std::nullopt;
                      auto replacement =
                          replacement_value
                              ? decode_optional_id_value<DesiredAudioReplacementKey>(
                                    d, *replacement_value, child(entry_pointer, "replacementKey"))
                              : std::nullopt;
                      const auto* range_value = d.member(entry, "loopRange", entry_pointer);
                      auto loop_range = range_value
                                            ? decode_audio_loop_override(
                                                  d, *range_value,
                                                  child(entry_pointer, "loopRange"), k_value, true)
                                            : std::nullopt;
                      if (!loop_range || !instance || !owner || !purpose || !pause_policy ||
                          !asset || !gain || !pan || !spatial_binding || !fade_in || !fade_out ||
                          !replacement ||
                          *fade_in > static_cast<std::uint64_t>(
                                         std::numeric_limits<std::int64_t>::max()) ||
                          *fade_out >
                              static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
                          return std::nullopt;
                      return SavedDesiredAudio{
                          std::move(*instance),
                          std::move(*owner),
                          *purpose,
                          *pause_policy,
                          std::move(*asset),
                          *gain,
                          *pan,
                          std::move(*spatial_binding),
                          std::chrono::milliseconds{static_cast<std::int64_t>(*fade_in)},
                          std::chrono::milliseconds{static_cast<std::int64_t>(*fade_out)},
                          std::move(*replacement),
                          std::move(*loop_range)};
                  })
            : std::nullopt;

    auto desired_audio_filters =
        desired_audio_filters_value
            ? decode_required_array<SavedDesiredAudioFilter>(
                  d, *desired_audio_filters_value, child(pointer, "desiredAudioFilters"),
                  [&d](const jsoncons::json& entry,
                       const std::string& path) -> std::optional<SavedDesiredAudioFilter> {
                      if (!d.object(entry, path, {"owner", "target", "filterKind", "params"}))
                          return std::nullopt;
                      const auto* owner_value = d.member(entry, "owner", path);
                      const auto* target_value = d.member(entry, "target", path);
                      const auto* kind_value = d.member(entry, "filterKind", path);
                      const auto* params_value = d.member(entry, "params", path);
                      if (!owner_value || !target_value || !kind_value || !params_value)
                          return std::nullopt;
                      auto owner = decode_presentation_owner(d, *owner_value, child(path, "owner"));
                      const auto kind_text = d.string(*kind_value, child(path, "filterKind"));
                      auto kind =
                          kind_text ? audio_filter_kind_from_name(*kind_text) : std::nullopt;
                      if (!kind)
                          d.error(k_variant, "Invalid Audio Filter kind.",
                                  child(path, "filterKind"));
                      const auto target_path = child(path, "target");
                      const auto* target_kind_value = d.member(*target_value, "kind", target_path);
                      const auto target_kind =
                          target_kind_value
                              ? d.string(*target_kind_value, child(target_path, "kind"))
                              : std::nullopt;
                      std::optional<SavedAudioFilterTarget> target;
                      if (target_kind == "bus") {
                          if (!d.object(*target_value, target_path, {"kind", "purpose"}))
                              return std::nullopt;
                          const auto* purpose_value =
                              d.member(*target_value, "purpose", target_path);
                          const auto purpose =
                              purpose_value
                                  ? d.string(*purpose_value, child(target_path, "purpose"))
                                  : std::nullopt;
                          const auto bus =
                              purpose ? audio_filter_bus_from_name(*purpose) : std::nullopt;
                          if (bus)
                              target = AudioFilterBusTarget{*bus};
                          else
                              d.error(k_variant, "Invalid Audio Filter bus purpose.",
                                      child(target_path, "purpose"));
                      } else if (target_kind == "instance") {
                          if (!d.object(*target_value, target_path,
                                        {"kind", "instanceOwner", "instanceId"}))
                              return std::nullopt;
                          const auto* instance_owner_value =
                              d.member(*target_value, "instanceOwner", target_path);
                          const auto* instance_id_value =
                              d.member(*target_value, "instanceId", target_path);
                          auto instance_owner =
                              instance_owner_value
                                  ? decode_presentation_owner(d, *instance_owner_value,
                                                              child(target_path, "instanceOwner"))
                                  : std::nullopt;
                          auto instance_id =
                              instance_id_value
                                  ? d.id<DesiredAudioInstanceId>(*instance_id_value,
                                                                 child(target_path, "instanceId"))
                                  : std::nullopt;
                          if (instance_owner && instance_id)
                              target = SavedAudioFilterInstanceTarget{std::move(*instance_owner),
                                                                      std::move(*instance_id)};
                      } else {
                          d.error(k_variant, "Invalid Audio Filter target kind.",
                                  child(target_path, "kind"));
                      }
                      if (!owner || !target || !kind)
                          return std::nullopt;
                      auto params = decode_audio_filter_parameters(d, *kind, *params_value,
                                                                   child(path, "params"), k_value);
                      if (!params)
                          return std::nullopt;
                      return SavedDesiredAudioFilter{std::move(*owner), std::move(*target), *kind,
                                                     std::move(*params)};
                  })
            : std::nullopt;

    auto presented_text =
        text_value ? decode_presented_text(d, *text_value, child(pointer, "presentedText"))
                   : std::nullopt;
    auto active_choice = choice_value
                             ? decode_choice(d, *choice_value, child(pointer, "activeChoice"))
                             : std::nullopt;

    if (!stage_records || !motion_selections || !material_selections || !material_parameters ||
        !postprocess_effects || !mounted_stages || !layouts || !layout_state_slots ||
        !desired_audio || !desired_audio_filters || !presented_text || !active_choice ||
        !cinematics)
        return std::nullopt;
    return SavedPresentationRecords{std::move(stage_records->desired),
                                    std::move(stage_records->features),
                                    std::move(stage_records->motion),
                                    std::move(stage_records->phases),
                                    std::move(stage_records->playback),
                                    std::move(stage_records->inputs),
                                    std::move(*motion_selections),
                                    std::move(*material_selections),
                                    std::move(*material_parameters),
                                    std::move(*postprocess_effects),
                                    std::move(*mounted_stages),
                                    std::move(*layouts),
                                    std::move(*layout_state_slots),
                                    std::move(*desired_audio),
                                    std::move(*desired_audio_filters),
                                    std::move(*presented_text),
                                    std::move(*active_choice),
                                    std::move(stage_records->lights),
                                    std::move(stage_records->parameters),
                                    std::move(stage_records->audio),
                                    std::move(stage_records->particle_emitting),
                                    std::move(stage_records->controlled),
                                    std::move(*cinematics),
                                    std::move(inherited_cameras),
                                    std::move(stage_cameras),
                                    std::move(stage_records->camera_lenses)};
}

} // namespace noveltea::core::save_state_codec
