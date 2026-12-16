#include "internal.hpp"

namespace noveltea::core::save_state_codec {
jsoncons::json encode_value(const RuntimeValue& value)
{
    return std::visit(
        [](const auto& item) -> jsoncons::json {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, std::monostate>)
                return jsoncons::json::null();
            else if constexpr (std::is_same_v<T, MessageRef>)
                return jsoncons::json::object({{"kind", "message"}, {"id", item.id}});
            else
                return jsoncons::json(item);
        },
        value);
}

std::optional<RuntimeValue> decode_value(Decoder& d, const jsoncons::json& value,
                                         std::string_view pointer)
{
    if (value.is_null())
        return RuntimeValue{std::monostate{}};
    if (const auto result = json_access::get<bool>(value))
        return RuntimeValue{*result};
    if (value.is_int64() || value.is_uint64()) {
        if (const auto integer = json_access::get<std::int64_t>(value))
            return RuntimeValue{*integer};
    } else if (value.is_double()) {
        if (const auto number = json_access::get<double>(value)) {
            if (std::isfinite(*number))
                return RuntimeValue{*number};
            d.error(k_value, "Numbers must be finite.", std::string(pointer));
            return std::nullopt;
        }
    }
    if (const auto result = json_access::get<std::string>(value))
        return RuntimeValue{*result};
    if (value.is_object()) {
        if (!d.object(value, pointer, {"kind", "id"}))
            return std::nullopt;
        const auto* kind_value = d.member(value, "kind", pointer);
        const auto* id_value = d.member(value, "id", pointer);
        const auto kind_path = std::string(pointer) + "/kind";
        const auto id_path = std::string(pointer) + "/id";
        auto kind = kind_value ? d.string(*kind_value, kind_path) : std::nullopt;
        auto message_id = id_value ? d.integer<MessageId>(*id_value, id_path) : std::nullopt;
        if (!kind || !message_id)
            return std::nullopt;
        if (*kind != "message") {
            d.error(k_value, "Unknown runtime reference kind '" + *kind + "'.", kind_path);
            return std::nullopt;
        }
        return RuntimeValue{MessageRef{*message_id}};
    }
    d.error(k_type, "Expected a scalar or typed Message runtime value.", std::string(pointer));
    return std::nullopt;
}

jsoncons::json encode_persistable_value(const PersistableValue& value)
{
    return std::visit(
        [](const auto& item) -> jsoncons::json {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, std::monostate>) {
                return jsoncons::json::null();
            } else if constexpr (std::is_same_v<T, PersistableValue::Array>) {
                jsoncons::json result = jsoncons::json::array();
                for (const auto& child_value : item)
                    result.push_back(encode_persistable_value(child_value));
                return result;
            } else if constexpr (std::is_same_v<T, PersistableValue::Object>) {
                jsoncons::json result = jsoncons::json::object();
                for (const auto& [key, child_value] : item)
                    result[key] = encode_persistable_value(child_value);
                return result;
            } else {
                return jsoncons::json(item);
            }
        },
        value.value);
}

std::optional<PersistableValue> decode_persistable_value(Decoder& d, const jsoncons::json& value,
                                                         std::string_view pointer)
{
    if (value.is_null())
        return PersistableValue{std::monostate{}};
    if (const auto result = json_access::get<bool>(value))
        return PersistableValue{*result};
    if (value.is_int64() || value.is_uint64()) {
        if (const auto integer = json_access::get<std::int64_t>(value))
            return PersistableValue{*integer};
        d.error(k_value, "Integer is outside the signed 64-bit persistable range.",
                std::string(pointer));
        return std::nullopt;
    }
    if (value.is_double()) {
        if (const auto number = json_access::get<double>(value)) {
            if (std::isfinite(*number))
                return PersistableValue{*number};
            d.error(k_value, "Persistable numbers must be finite.", std::string(pointer));
            return std::nullopt;
        }
    }
    if (const auto result = json_access::get<std::string>(value))
        return PersistableValue{*result};
    if (value.is_array()) {
        PersistableValue::Array result;
        result.reserve(value.size());
        std::size_t index = 0;
        for (const auto& element : value.array_range()) {
            auto child_value =
                decode_persistable_value(d, element, child(pointer, std::to_string(index++)));
            if (!child_value)
                return std::nullopt;
            result.push_back(std::move(*child_value));
        }
        return PersistableValue{std::move(result)};
    }
    if (value.is_object()) {
        PersistableValue::Object result;
        result.reserve(value.size());
        for (const auto& entry : value.object_range()) {
            const auto& key = entry.key();
            if (key.empty()) {
                d.error(k_value, "Persistable object keys must not be empty.",
                        std::string(pointer));
                return std::nullopt;
            }
            auto child_value = decode_persistable_value(d, entry.value(), child(pointer, key));
            if (!child_value)
                return std::nullopt;
            result.emplace_back(key, std::move(*child_value));
        }
        return PersistableValue{std::move(result)};
    }
    d.error(k_type, "Expected a recursive persistable value.", std::string(pointer));
    return std::nullopt;
}

jsoncons::json encode_owner(const PropertyOwnerRef& owner)
{
    return std::visit(
        [](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, RoomId>)
                return jsoncons::json::object({{"kind", "room"}, {"id", value.text()}});
            else if constexpr (std::is_same_v<T, CharacterId>)
                return jsoncons::json::object({{"kind", "character"}, {"id", value.text()}});
            else if constexpr (std::is_same_v<T, InteractableInstanceId>)
                return jsoncons::json::object({{"kind", "interactable"}, {"id", value.text()}});
            else if constexpr (std::is_same_v<T, RoomFeatureRef>)
                return jsoncons::json::object({{"kind", "feature"},
                                               {"ownerKind", "room"},
                                               {"ownerId", value.room.text()},
                                               {"featureId", value.feature_id.text()}});
            else if constexpr (std::is_same_v<T, InteractableFeatureRef>)
                return jsoncons::json::object({{"kind", "feature"},
                                               {"ownerKind", "interactable"},
                                               {"ownerId", value.interactable.text()},
                                               {"featureId", value.feature_id.text()}});
            else
                static_assert(std::is_same_v<T, void>, "Unhandled Property owner kind");
        },
        owner);
}

std::optional<PropertyOwnerRef> decode_owner(Decoder& d, const jsoncons::json& value,
                                             std::string_view pointer)
{
    if (!value.is_object()) {
        d.error(k_type, "Expected a property owner object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind = d.member(value, "kind", pointer);
    auto name = kind ? d.string(*kind, child(pointer, "kind")) : std::nullopt;
    if (!name)
        return std::nullopt;
    if (*name == "room") {
        if (!d.object(value, pointer, {"kind", "id"}))
            return std::nullopt;
        const auto* id = d.member(value, "id", pointer);
        if (!id)
            return std::nullopt;
        auto result = d.id<RoomId>(*id, child(pointer, "id"));
        return result ? std::optional<PropertyOwnerRef>(*result) : std::nullopt;
    }
    if (*name == "character") {
        if (!d.object(value, pointer, {"kind", "id"}))
            return std::nullopt;
        const auto* id = d.member(value, "id", pointer);
        if (!id)
            return std::nullopt;
        auto result = d.id<CharacterId>(*id, child(pointer, "id"));
        return result ? std::optional<PropertyOwnerRef>(*result) : std::nullopt;
    }
    if (*name == "interactable") {
        if (!d.object(value, pointer, {"kind", "id"}))
            return std::nullopt;
        const auto* id = d.member(value, "id", pointer);
        if (!id)
            return std::nullopt;
        auto result = d.id<InteractableInstanceId>(*id, child(pointer, "id"));
        return result ? std::optional<PropertyOwnerRef>(*result) : std::nullopt;
    }
    if (*name == "feature") {
        if (!d.object(value, pointer, {"kind", "ownerKind", "ownerId", "featureId"}))
            return std::nullopt;
        const auto* owner_kind = d.member(value, "ownerKind", pointer);
        const auto* owner_id = d.member(value, "ownerId", pointer);
        const auto* feature_id = d.member(value, "featureId", pointer);
        auto owner_name =
            owner_kind ? d.string(*owner_kind, child(pointer, "ownerKind")) : std::nullopt;
        auto parsed_feature =
            feature_id ? d.id<FeatureId>(*feature_id, child(pointer, "featureId")) : std::nullopt;
        if (!owner_name || !owner_id || !parsed_feature)
            return std::nullopt;
        if (*owner_name == "room") {
            auto parsed_owner = d.id<RoomId>(*owner_id, child(pointer, "ownerId"));
            return parsed_owner ? std::optional<PropertyOwnerRef>(RoomFeatureRef{
                                      std::move(*parsed_owner), std::move(*parsed_feature)})
                                : std::nullopt;
        }
        if (*owner_name == "interactable") {
            auto parsed_owner = d.id<InteractableInstanceId>(*owner_id, child(pointer, "ownerId"));
            return parsed_owner ? std::optional<PropertyOwnerRef>(InteractableFeatureRef{
                                      std::move(*parsed_owner), std::move(*parsed_feature)})
                                : std::nullopt;
        }
        d.error(k_variant, "Unknown Feature owner kind '" + *owner_name + "'.",
                child(pointer, "ownerKind"));
        return std::nullopt;
    }
    d.error(k_variant, "Unknown property owner kind '" + *name + "'.", child(pointer, "kind"));
    return std::nullopt;
}

jsoncons::json encode_property_target(const PropertyTargetRef& target)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, GlobalPropertyTarget>)
                return jsoncons::json::object({{"kind", "global"}});
            else
                return encode_owner(PropertyOwnerRef{value});
        },
        target);
}

std::optional<PropertyTargetRef> decode_property_target(Decoder& d, const jsoncons::json& value,
                                                        std::string_view pointer)
{
    if (!value.is_object()) {
        d.error(k_type, "Expected a Property target object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind = d.member(value, "kind", pointer);
    auto name = kind ? d.string(*kind, child(pointer, "kind")) : std::nullopt;
    if (!name)
        return std::nullopt;
    if (*name == "global") {
        if (!d.object(value, pointer, {"kind"}))
            return std::nullopt;
        return PropertyTargetRef{GlobalPropertyTarget{}};
    }
    auto owner = decode_owner(d, value, pointer);
    return owner ? std::optional<PropertyTargetRef>{property_target(*owner)} : std::nullopt;
}

jsoncons::json encode_inventory_owner(const compiled::InventoryOwnerRef& owner)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, compiled::ProjectInventoryOwner>)
                return jsoncons::json::object({{"kind", "project"}});
            else if constexpr (std::is_same_v<T, compiled::CharacterInventoryOwner>)
                return jsoncons::json::object(
                    {{"kind", "character"}, {"character", value.character.text()}});
            else if constexpr (std::is_same_v<T, compiled::InteractableInventoryOwner>)
                return jsoncons::json::object(
                    {{"kind", "interactable"}, {"interactable", value.interactable.text()}});
            else if constexpr (std::is_same_v<T, RoomFeatureRef>)
                return jsoncons::json::object({{"kind", "room-feature"},
                                               {"room", value.room.text()},
                                               {"feature", value.feature_id.text()}});
            else
                return jsoncons::json::object({{"kind", "interactable-feature"},
                                               {"interactable", value.interactable.text()},
                                               {"feature", value.feature_id.text()}});
        },
        owner);
}

std::optional<compiled::InventoryOwnerRef>
decode_inventory_owner(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object()) {
        d.error(k_type, "Expected an Inventory owner object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind = d.member(value, "kind", pointer);
    auto name = kind ? d.string(*kind, child(pointer, "kind")) : std::nullopt;
    if (!name)
        return std::nullopt;
    if (*name == "project") {
        d.object(value, pointer, {"kind"});
        return compiled::ProjectInventoryOwner{};
    }
    if (*name == "character") {
        d.object(value, pointer, {"character", "kind"});
        const auto* id = d.member(value, "character", pointer);
        auto parsed = id ? d.id<CharacterId>(*id, child(pointer, "character")) : std::nullopt;
        return parsed ? std::optional<compiled::InventoryOwnerRef>(
                            compiled::CharacterInventoryOwner{std::move(*parsed)})
                      : std::nullopt;
    }
    if (*name == "interactable") {
        d.object(value, pointer, {"interactable", "kind"});
        const auto* id = d.member(value, "interactable", pointer);
        auto parsed =
            id ? d.id<InteractableInstanceId>(*id, child(pointer, "interactable")) : std::nullopt;
        return parsed ? std::optional<compiled::InventoryOwnerRef>(
                            compiled::InteractableInventoryOwner{std::move(*parsed)})
                      : std::nullopt;
    }
    if (*name == "room-feature") {
        d.object(value, pointer, {"feature", "kind", "room"});
        const auto* room = d.member(value, "room", pointer);
        const auto* feature = d.member(value, "feature", pointer);
        auto room_id = room ? d.id<RoomId>(*room, child(pointer, "room")) : std::nullopt;
        auto feature_id =
            feature ? d.id<FeatureId>(*feature, child(pointer, "feature")) : std::nullopt;
        return room_id && feature_id ? std::optional<compiled::InventoryOwnerRef>(RoomFeatureRef{
                                           std::move(*room_id), std::move(*feature_id)})
                                     : std::nullopt;
    }
    if (*name == "interactable-feature") {
        d.object(value, pointer, {"feature", "interactable", "kind"});
        const auto* interactable = d.member(value, "interactable", pointer);
        const auto* feature = d.member(value, "feature", pointer);
        auto interactable_id =
            interactable
                ? d.id<InteractableInstanceId>(*interactable, child(pointer, "interactable"))
                : std::nullopt;
        auto feature_id =
            feature ? d.id<FeatureId>(*feature, child(pointer, "feature")) : std::nullopt;
        return interactable_id && feature_id
                   ? std::optional<compiled::InventoryOwnerRef>(InteractableFeatureRef{
                         std::move(*interactable_id), std::move(*feature_id)})
                   : std::nullopt;
    }
    d.error(k_variant, "Unknown Inventory owner kind '" + *name + "'.", child(pointer, "kind"));
    return std::nullopt;
}

jsoncons::json encode_inventory_ref(const compiled::InventoryRef& inventory)
{
    return jsoncons::json::object({{"owner", encode_inventory_owner(inventory.owner)},
                                   {"inventory", inventory.inventory_id.text()}});
}

std::optional<compiled::InventoryRef> decode_inventory_ref(Decoder& d, const jsoncons::json& value,
                                                           std::string_view pointer)
{
    if (!d.object(value, pointer, {"inventory", "owner"}))
        return std::nullopt;
    const auto* owner = d.member(value, "owner", pointer);
    const auto* inventory = d.member(value, "inventory", pointer);
    auto decoded_owner =
        owner ? decode_inventory_owner(d, *owner, child(pointer, "owner")) : std::nullopt;
    auto decoded_inventory =
        inventory ? d.id<InventoryId>(*inventory, child(pointer, "inventory")) : std::nullopt;
    return decoded_owner && decoded_inventory
               ? std::optional<compiled::InventoryRef>(compiled::InventoryRef{
                     std::move(*decoded_owner), std::move(*decoded_inventory)})
               : std::nullopt;
}

jsoncons::json encode_location(const compiled::InteractableLocation& location)
{
    return std::visit(
        [](const auto& item) -> jsoncons::json {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, compiled::InventoryLocation>)
                return jsoncons::json::object(
                    {{"kind", "inventory"}, {"inventory", encode_inventory_ref(item.inventory)}});
            else if constexpr (std::is_same_v<T, compiled::UnplacedLocation>)
                return jsoncons::json::object({{"kind", "unplaced"}});
            else
                return jsoncons::json::object({{"kind", "room"}, {"room", item.room.text()}});
        },
        location);
}

std::optional<compiled::InteractableLocation>
decode_location(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object()) {
        d.error(k_type, "Expected a location object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind = d.member(value, "kind", pointer);
    auto name = kind ? d.string(*kind, child(pointer, "kind")) : std::nullopt;
    if (!name)
        return std::nullopt;
    if (*name == "inventory") {
        d.object(value, pointer, {"inventory", "kind"});
        const auto* inventory = d.member(value, "inventory", pointer);
        auto decoded = inventory ? decode_inventory_ref(d, *inventory, child(pointer, "inventory"))
                                 : std::nullopt;
        return decoded ? std::optional<compiled::InteractableLocation>(
                             compiled::InventoryLocation{std::move(*decoded)})
                       : std::nullopt;
    }
    if (*name == "unplaced") {
        d.object(value, pointer, {"kind"});
        return compiled::UnplacedLocation{};
    }
    if (*name == "room") {
        d.object(value, pointer, {"kind", "room"});
        const auto* room = d.member(value, "room", pointer);
        auto room_id = room ? d.id<RoomId>(*room, child(pointer, "room")) : std::nullopt;
        return room_id ? std::optional<compiled::InteractableLocation>(
                             compiled::RoomLocation{std::move(*room_id)})
                       : std::nullopt;
    }
    d.error(k_variant, "Unknown location kind '" + *name + "'.", child(pointer, "kind"));
    return std::nullopt;
}

jsoncons::json encode_text_origin(const TextLogOrigin& origin)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, SceneTextLogOrigin>)
                return jsoncons::json::object({{"kind", "scene"},
                                               {"scene", value.scene.text()},
                                               {"step", value.step.text()}});
            else if constexpr (std::is_same_v<T, DialogueLineTextLogOrigin>)
                return jsoncons::json::object({{"kind", "dialogue-line"},
                                               {"dialogue", value.dialogue.text()},
                                               {"segment", value.segment.text()}});
            else if constexpr (std::is_same_v<T, DialogueChoiceTextLogOrigin>)
                return jsoncons::json::object({{"kind", "dialogue-choice"},
                                               {"dialogue", value.dialogue.text()},
                                               {"edge", value.edge.text()}});
            else if constexpr (std::is_same_v<T, InteractionTextLogOrigin>)
                return jsoncons::json::object({{"kind", "interaction"},
                                               {"interaction", value.interaction.text()},
                                               {"instruction", value.instruction.text()}});
            else
                return jsoncons::json::object({{"kind", "system"}});
        },
        origin);
}

std::optional<TextLogOrigin> decode_text_origin(Decoder& d, const jsoncons::json& value,
                                                std::string_view pointer)
{
    if (!value.is_object()) {
        d.error(k_type, "Expected a text-log origin object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind = d.member(value, "kind", pointer);
    auto name = kind ? d.string(*kind, child(pointer, "kind")) : std::nullopt;
    if (!name)
        return std::nullopt;
    if (*name == "system") {
        d.object(value, pointer, {"kind"});
        return SystemTextLogOrigin{};
    }
    if (*name == "scene") {
        d.object(value, pointer, {"kind", "scene", "step"});
        const auto* scene = d.member(value, "scene", pointer);
        const auto* step = d.member(value, "step", pointer);
        auto scene_id = scene ? d.id<SceneId>(*scene, child(pointer, "scene")) : std::nullopt;
        auto step_id = step ? d.id<SceneStepId>(*step, child(pointer, "step")) : std::nullopt;
        return scene_id && step_id ? std::optional<TextLogOrigin>(SceneTextLogOrigin{
                                         std::move(*scene_id), std::move(*step_id)})
                                   : std::nullopt;
    }
    if (*name == "dialogue-line") {
        d.object(value, pointer, {"kind", "dialogue", "segment"});
        const auto* dialogue = d.member(value, "dialogue", pointer);
        const auto* segment = d.member(value, "segment", pointer);
        auto dialogue_id =
            dialogue ? d.id<DialogueId>(*dialogue, child(pointer, "dialogue")) : std::nullopt;
        auto segment_id =
            segment ? d.id<DialogueSegmentId>(*segment, child(pointer, "segment")) : std::nullopt;
        return dialogue_id && segment_id ? std::optional<TextLogOrigin>(DialogueLineTextLogOrigin{
                                               std::move(*dialogue_id), std::move(*segment_id)})
                                         : std::nullopt;
    }
    if (*name == "dialogue-choice") {
        d.object(value, pointer, {"kind", "dialogue", "edge"});
        const auto* dialogue = d.member(value, "dialogue", pointer);
        const auto* edge = d.member(value, "edge", pointer);
        auto dialogue_id =
            dialogue ? d.id<DialogueId>(*dialogue, child(pointer, "dialogue")) : std::nullopt;
        auto edge_id = edge ? d.id<DialogueEdgeId>(*edge, child(pointer, "edge")) : std::nullopt;
        return dialogue_id && edge_id ? std::optional<TextLogOrigin>(DialogueChoiceTextLogOrigin{
                                            std::move(*dialogue_id), std::move(*edge_id)})
                                      : std::nullopt;
    }
    if (*name == "interaction") {
        d.object(value, pointer, {"kind", "interaction", "instruction"});
        const auto* interaction = d.member(value, "interaction", pointer);
        const auto* instruction = d.member(value, "instruction", pointer);
        auto interaction_id = interaction
                                  ? d.id<InteractionId>(*interaction, child(pointer, "interaction"))
                                  : std::nullopt;
        auto instruction_id =
            instruction
                ? d.id<InteractionInstructionId>(*instruction, child(pointer, "instruction"))
                : std::nullopt;
        return interaction_id && instruction_id
                   ? std::optional<TextLogOrigin>(InteractionTextLogOrigin{
                         std::move(*interaction_id), std::move(*instruction_id)})
                   : std::nullopt;
    }
    d.error(k_variant, "Unknown text-log origin kind '" + *name + "'.", child(pointer, "kind"));
    return std::nullopt;
}

jsoncons::json encode_captured_message(const std::optional<CapturedMessageOccurrence>& value)
{
    if (!value)
        return jsoncons::json::null();
    jsoncons::json arguments = jsoncons::json::array();
    for (const auto& argument : value->arguments) {
        const RuntimeValue runtime_value =
            std::visit([](const auto& item) -> RuntimeValue { return item; }, argument.value);
        arguments.push_back(jsoncons::json::object(
            {{"name", argument.name}, {"value", encode_value(runtime_value)}}));
    }
    return jsoncons::json::object(
        {{"messageId", value->message_id}, {"arguments", std::move(arguments)}});
}

std::optional<std::optional<CapturedMessageOccurrence>>
decode_captured_message(Decoder& d, const jsoncons::json& value, std::string_view pointer)
{
    if (value.is_null())
        return std::optional<CapturedMessageOccurrence>{};
    if (!d.object(value, pointer, {"messageId", "arguments"}))
        return std::nullopt;
    const auto* id_value = d.member(value, "messageId", pointer);
    const auto* arguments_value = d.member(value, "arguments", pointer);
    auto message_id = id_value
                          ? d.unsigned_integer<MessageId>(*id_value, child(pointer, "messageId"))
                          : std::nullopt;
    if (!message_id || !arguments_value || !arguments_value->is_array())
        return std::nullopt;
    std::vector<MessageArgument> arguments;
    arguments.reserve(arguments_value->size());
    for (std::size_t item = 0; item < arguments_value->size(); ++item) {
        const auto item_pointer = index(child(pointer, "arguments"), item);
        const auto* entry = json_access::element(*arguments_value, item);
        if (!entry || !d.object(*entry, item_pointer, {"name", "value"}))
            return std::nullopt;
        const auto* name_value = d.member(*entry, "name", item_pointer);
        const auto* argument_value = d.member(*entry, "value", item_pointer);
        auto name = name_value ? d.string(*name_value, child(item_pointer, "name")) : std::nullopt;
        auto decoded = argument_value
                           ? decode_value(d, *argument_value, child(item_pointer, "value"))
                           : std::nullopt;
        if (!name || !decoded)
            return std::nullopt;
        MessageArgumentValue message_value;
        if (const auto* text = std::get_if<std::string>(&*decoded))
            message_value = *text;
        else if (const auto* number = std::get_if<double>(&*decoded))
            message_value = *number;
        else if (const auto* integer = std::get_if<std::int64_t>(&*decoded))
            message_value = *integer;
        else if (const auto* flag = std::get_if<bool>(&*decoded))
            message_value = *flag;
        else
            return std::nullopt;
        arguments.push_back({std::move(*name), std::move(message_value)});
    }
    return std::optional<std::optional<CapturedMessageOccurrence>>{
        CapturedMessageOccurrence{*message_id, std::move(arguments)}};
}

jsoncons::json encode_text_log(const CompiledProject& project, const TextLogEntry& entry)
{
    static constexpr std::string_view kinds[] = {"line", "choice", "notification"};
    std::string text = entry.text;
    if (entry.localized_message) {
        const MessageRealizer realizer(project.localization());
        if (const auto realized = realizer.realize(
                {entry.localized_message->message_id, project.localization().source_locale,
                 entry.localized_message->arguments, entry.markup});
            realized)
            text = realized->text;
    }
    return jsoncons::json::object(
        {{"kind", kinds[static_cast<std::size_t>(entry.kind)]},
         {"origin", encode_text_origin(entry.origin)},
         {"speaker", encode_optional_id(entry.speaker)},
         {"text", std::move(text)},
         {"markup", entry.markup == TextMarkup::Plain ? "plain" : "active-text"},
         {"localizedMessage", encode_captured_message(entry.localized_message)}});
}

std::optional<TextLogEntry> decode_text_log(Decoder& d, const jsoncons::json& value,
                                            std::string_view pointer)
{
    if (!d.object(value, pointer,
                  {"kind", "origin", "speaker", "text", "markup", "localizedMessage"}))
        return std::nullopt;
    const auto* kind = d.member(value, "kind", pointer);
    const auto* origin = d.member(value, "origin", pointer);
    const auto* speaker = d.member(value, "speaker", pointer);
    const auto* text = d.member(value, "text", pointer);
    const auto* markup = d.member(value, "markup", pointer);
    const auto* localized_message = d.member(value, "localizedMessage", pointer);
    auto kind_name = kind ? d.string(*kind, child(pointer, "kind")) : std::nullopt;
    auto saved_origin =
        origin ? decode_text_origin(d, *origin, child(pointer, "origin")) : std::nullopt;
    auto speaker_id = speaker ? d.optional_id<CharacterId>(*speaker, child(pointer, "speaker"))
                              : Decoder::OptionalId<CharacterId>{};
    auto contents = text ? d.string(*text, child(pointer, "text")) : std::nullopt;
    auto markup_name = markup ? d.string(*markup, child(pointer, "markup")) : std::nullopt;
    auto captured = localized_message ? decode_captured_message(d, *localized_message,
                                                                child(pointer, "localizedMessage"))
                                      : std::nullopt;
    if (!kind_name || !saved_origin || !speaker_id || !contents || !markup_name || !captured)
        return std::nullopt;
    TextLogEntryKind decoded_kind;
    if (*kind_name == "line")
        decoded_kind = TextLogEntryKind::Line;
    else if (*kind_name == "choice")
        decoded_kind = TextLogEntryKind::Choice;
    else if (*kind_name == "notification")
        decoded_kind = TextLogEntryKind::Notification;
    else {
        d.error(k_variant, "Unknown text-log kind '" + *kind_name + "'.", child(pointer, "kind"));
        return std::nullopt;
    }
    TextMarkup decoded_markup;
    if (*markup_name == "plain")
        decoded_markup = TextMarkup::Plain;
    else if (*markup_name == "active-text")
        decoded_markup = TextMarkup::ActiveText;
    else {
        d.error(k_variant, "Unknown text markup '" + *markup_name + "'.", child(pointer, "markup"));
        return std::nullopt;
    }
    return TextLogEntry{decoded_kind,         std::move(*saved_origin), std::move(speaker_id.value),
                        std::move(*contents), decoded_markup,           std::move(*captured)};
}

jsoncons::json encode_mode(const RuntimeMode& mode)
{
    return std::visit(
        [](const auto& value) -> jsoncons::json {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, RoomMode>)
                return jsoncons::json::object({{"kind", "room"}, {"room", value.room.text()}});
            else if constexpr (std::is_same_v<T, FlowMode>)
                return jsoncons::json::object({{"kind", "flow"}});
            else
                return jsoncons::json::object({{"kind", "ended"}});
        },
        mode);
}

std::optional<RuntimeMode> decode_mode(Decoder& d, const jsoncons::json& value,
                                       std::string_view pointer)
{
    if (!value.is_object()) {
        d.error(k_type, "Expected a mode object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind = d.member(value, "kind", pointer);
    auto name = kind ? d.string(*kind, child(pointer, "kind")) : std::nullopt;
    if (!name)
        return std::nullopt;
    if (*name == "flow") {
        d.object(value, pointer, {"kind"});
        return FlowMode{};
    }
    if (*name == "ended") {
        d.object(value, pointer, {"kind"});
        return EndedMode{};
    }
    if (*name == "room") {
        d.object(value, pointer, {"kind", "room"});
        const auto* room = d.member(value, "room", pointer);
        auto room_id = room ? d.id<RoomId>(*room, child(pointer, "room")) : std::nullopt;
        return room_id ? std::optional<RuntimeMode>(RoomMode{std::move(*room_id)}) : std::nullopt;
    }
    d.error(k_variant, "Unknown runtime mode '" + *name + "'.", child(pointer, "kind"));
    return std::nullopt;
}

} // namespace noveltea::core::save_state_codec
