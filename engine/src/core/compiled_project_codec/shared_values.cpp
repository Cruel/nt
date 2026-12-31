#include "internal.hpp"
#include "../audio_filter_codec.hpp"
#include "noveltea/core/stage_node_key.hpp"

namespace noveltea::core::compiled::wire::detail {

std::optional<AudioFilterMutation>
decode_audio_filter_mutation(Decoder& d, const jsoncons::json& value, std::string_view path)
{
    const auto invalid = [&]() -> std::optional<AudioFilterMutation> {
        d.error("compiled_project.invalid_audio_filter", "Invalid Audio Filter mutation.",
                std::string(path));
        return std::nullopt;
    };
    const auto* action_value = d.member(value, "action", path);
    const auto* kind_value = d.member(value, "filterKind", path);
    const auto* params = d.member(value, "params", path);
    const auto* target = d.member(value, "target", path);
    const auto* fade_value = d.member(value, "fadeMs", path);
    if (!action_value || !kind_value || !params || !target || !fade_value)
        return std::nullopt;
    auto action = d.string(*action_value, pointer_child(path, "action"));
    auto kind = d.string(*kind_value, pointer_child(path, "filterKind"));
    auto fade = d.unsigned_integer<std::uint32_t>(*fade_value, pointer_child(path, "fadeMs"));
    if (!action || !kind || !fade || *fade > max_audio_filter_fade_ms || !target->is_object())
        return invalid();
    AudioFilterMutation result{};
    result.fade_ms = *fade;
    result.kind = audio_filter_kind_from_name(*kind);
    if (!result.kind && *kind != "all")
        return invalid();
    if (*action == "remove") {
        if (!params->is_null())
            return invalid();
    } else if (*action == "upsert" && result.kind) {
        result.params =
            decode_audio_filter_parameters(d, *result.kind, *params, pointer_child(path, "params"),
                                           "compiled_project.invalid_audio_filter");
        if (!result.params)
            return std::nullopt;
    } else
        return invalid();
    const auto tp = pointer_child(path, "target");
    const auto* tk = d.member(*target, "kind", tp);
    auto target_kind = tk ? d.string(*tk, pointer_child(tp, "kind")) : std::nullopt;
    if (!target_kind)
        return invalid();
    if (*target_kind == "bus") {
        if (!d.object(*target, tp, {"kind", "purpose"}))
            return std::nullopt;
        const auto* p = d.member(*target, "purpose", tp);
        auto name = p ? d.string(*p, pointer_child(tp, "purpose")) : std::nullopt;
        auto purpose = name ? audio_filter_bus_from_name(*name) : std::nullopt;
        if (!purpose)
            return invalid();
        result.target = AudioFilterBusSelector{*purpose};
    } else if (*target_kind == "instance") {
        const auto* id = d.member(*target, "instanceId", tp);
        const auto* own = d.member(*target, "instanceOwner", tp);
        auto instance =
            id ? d.id<DesiredAudioInstanceId>(*id, pointer_child(tp, "instanceId")) : std::nullopt;
        auto owner = own ? d.enumeration<AudioFilterOwnerSelector>(
                               *own, pointer_child(tp, "instanceOwner"),
                               {{"declaring", AudioFilterOwnerSelector::Declaring},
                                {"scene", AudioFilterOwnerSelector::Scene},
                                {"dialogue", AudioFilterOwnerSelector::Dialogue},
                                {"current-room", AudioFilterOwnerSelector::CurrentRoom},
                                {"session", AudioFilterOwnerSelector::Session},
                                {"room", AudioFilterOwnerSelector::Room}})
                         : std::nullopt;
        if (!instance || !owner)
            return invalid();
        std::optional<RoomId> room;
        if (*owner == AudioFilterOwnerSelector::Room) {
            if (!d.object(*target, tp, {"kind", "instanceId", "instanceOwner", "instanceRoom"}))
                return std::nullopt;
            const auto* r = d.member(*target, "instanceRoom", tp);
            room = r ? decode_reference<RoomId>(d, *r, pointer_child(tp, "instanceRoom"), "room")
                     : std::nullopt;
            if (!room)
                return invalid();
        } else if (!d.object(*target, tp, {"kind", "instanceId", "instanceOwner"}))
            return std::nullopt;
        result.target = AudioFilterInstanceSelector{std::move(*instance), *owner, std::move(room)};
    } else
        return invalid();
    return result;
}

std::optional<RuntimeValue> decode_runtime_value(Decoder& decoder, const jsoncons::json& value,
                                                 std::string_view pointer, bool allow_null)
{
    if (value.is_null()) {
        if (allow_null)
            return RuntimeValue{std::monostate{}};
        decoder.error(k_code_type, "Null is not allowed here.", std::string(pointer));
        return std::nullopt;
    }
    if (const auto decoded = json_access::get<bool>(value))
        return RuntimeValue{*decoded};
    if (value.is_int64() || value.is_uint64()) {
        if (const auto integer = json_access::get<std::int64_t>(value))
            return RuntimeValue{*integer};
        decoder.error(k_code_number, "Integer is outside the signed 64-bit runtime range.",
                      std::string(pointer));
        return std::nullopt;
    }
    if (value.is_double()) {
        const auto number = json_access::get<double>(value);
        if (number && std::isfinite(*number))
            return RuntimeValue{*number};
        decoder.error(k_code_number, "Number must be finite.", std::string(pointer));
        return std::nullopt;
    }
    if (const auto decoded = json_access::get<std::string>(value))
        return RuntimeValue{*decoded};
    if (value.is_object()) {
        if (!decoder.object(value, pointer, {"kind", "id"}))
            return std::nullopt;
        const auto* kind_value = decoder.member(value, "kind", pointer);
        const auto* id_value = decoder.member(value, "id", pointer);
        auto kind =
            kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
        auto message_id = id_value
                              ? decoder.integer<MessageId>(*id_value, pointer_child(pointer, "id"))
                              : std::nullopt;
        if (!kind || !message_id)
            return std::nullopt;
        if (*kind != "message") {
            decoder.error(k_code_enum, "Unknown runtime reference kind '" + *kind + "'.",
                          pointer_child(pointer, "kind"));
            return std::nullopt;
        }
        return RuntimeValue{MessageRef{*message_id}};
    }
    decoder.error(k_code_type, "Expected a scalar or typed Message runtime value.",
                  std::string(pointer));
    return std::nullopt;
}

std::optional<PersistableValue>
decode_persistable_value(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (value.is_null())
        return PersistableValue{std::monostate{}};
    if (const auto decoded = json_access::get<bool>(value))
        return PersistableValue{*decoded};
    if (value.is_int64() || value.is_uint64()) {
        if (const auto integer = json_access::get<std::int64_t>(value))
            return PersistableValue{*integer};
        decoder.error(k_code_number, "Integer is outside the signed 64-bit persistable range.",
                      std::string(pointer));
        return std::nullopt;
    }
    if (value.is_double()) {
        const auto number = json_access::get<double>(value);
        if (number && std::isfinite(*number))
            return PersistableValue{*number};
        decoder.error(k_code_number, "Persistable number must be finite.", std::string(pointer));
        return std::nullopt;
    }
    if (const auto decoded = json_access::get<std::string>(value))
        return PersistableValue{*decoded};
    if (value.is_array()) {
        PersistableValue::Array array;
        array.reserve(value.size());
        for (std::size_t index = 0; index < value.size(); ++index) {
            const auto item_pointer = pointer_child(pointer, std::to_string(index));
            const auto* elem = json_access::element(value, index);
            auto item =
                elem ? decode_persistable_value(decoder, *elem, item_pointer) : std::nullopt;
            if (!item)
                return std::nullopt;
            array.push_back(std::move(*item));
        }
        return PersistableValue{std::move(array)};
    }
    if (value.is_object()) {
        PersistableValue::Object object;
        object.reserve(value.size());
        for (const auto& entry : value.object_range()) {
            const auto key = std::string(entry.key());
            if (key.empty()) {
                decoder.error(k_code_type, "Persistable object keys must not be empty.",
                              std::string(pointer));
                return std::nullopt;
            }
            auto decoded =
                decode_persistable_value(decoder, entry.value(), pointer_child(pointer, key));
            if (!decoded)
                return std::nullopt;
            object.emplace_back(key, std::move(*decoded));
        }
        return PersistableValue{std::move(object)};
    }
    decoder.error(k_code_type, "Expected a recursive persistable value.", std::string(pointer));
    return std::nullopt;
}

std::optional<TextContent> decode_text(Decoder& decoder, const jsoncons::json& value,
                                       std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"markup", "source"}))
        return std::nullopt;
    const auto* markup_value = decoder.member(value, "markup", pointer);
    const auto* source_value = decoder.member(value, "source", pointer);
    auto markup = markup_value
                      ? decoder.enumeration<TextMarkup>(
                            *markup_value, pointer_child(pointer, "markup"),
                            {{"plain", TextMarkup::Plain}, {"active-text", TextMarkup::ActiveText}})
                      : std::nullopt;
    std::optional<TextSource> source;
    if (source_value && decoder.object(*source_value, pointer_child(pointer, "source"),
                                       {"id", "kind", "text", "source"})) {
        const auto source_pointer = pointer_child(pointer, "source");
        const auto* kind_value = decoder.member(*source_value, "kind", source_pointer);
        auto kind = kind_value ? decoder.string(*kind_value, pointer_child(source_pointer, "kind"))
                               : std::nullopt;
        if (kind && *kind == "inline") {
            decoder.object(*source_value, source_pointer, {"kind", "text"});
            const auto* text_value = decoder.member(*source_value, "text", source_pointer);
            auto text = text_value
                            ? decoder.string(*text_value, pointer_child(source_pointer, "text"))
                            : std::nullopt;
            if (text)
                source = InlineText{std::move(*text)};
        } else if (kind && *kind == "message") {
            decoder.object(*source_value, source_pointer, {"id", "kind"});
            const auto* id_value = decoder.member(*source_value, "id", source_pointer);
            auto message_id = id_value ? decoder.unsigned_integer<MessageId>(
                                             *id_value, pointer_child(source_pointer, "id"))
                                       : std::nullopt;
            if (message_id)
                source = MessageRef{*message_id};
        } else if (kind && *kind == "lua-expression") {
            decoder.object(*source_value, source_pointer, {"kind", "source"});
            const auto* lua_value = decoder.member(*source_value, "source", source_pointer);
            auto lua = lua_value ? decoder.string(*lua_value,
                                                  pointer_child(source_pointer, "source"), true)
                                 : std::nullopt;
            if (lua)
                source = LuaTextExpression{std::move(*lua)};
        } else if (kind) {
            decoder.error(k_code_variant, "Unknown text source variant '" + *kind + "'.",
                          pointer_child(source_pointer, "kind"));
        }
    }
    if (!markup || !source)
        return std::nullopt;
    return TextContent{std::move(*source), *markup};
}

namespace {
std::optional<GameplayIdentityOperand> decode_gameplay_identity_operand(Decoder& decoder,
                                                                        const jsoncons::json& value,
                                                                        std::string_view pointer);
std::optional<LocationSubjectOperand> decode_location_subject_operand(Decoder& decoder,
                                                                      const jsoncons::json& value,
                                                                      std::string_view pointer);
std::optional<InteractableOperand> decode_interactable_operand(Decoder& decoder,
                                                               const jsoncons::json& value,
                                                               std::string_view pointer);
std::optional<LocationOperand>
decode_location_operand(Decoder& decoder, const jsoncons::json& value, std::string_view pointer);
std::optional<InventoryOperand>
decode_inventory_operand(Decoder& decoder, const jsoncons::json& value, std::string_view pointer);
std::optional<ConditionInteractableMatcher>
decode_condition_interactable_matcher(Decoder& decoder, const jsoncons::json& value,
                                      std::string_view pointer);
} // namespace

std::optional<GameplayValueOperand> decode_gameplay_value_operand(Decoder& decoder,
                                                                  const jsoncons::json& value,
                                                                  std::string_view pointer)
{
    const auto* kind = value.is_object() ? json_access::member(value, "kind") : nullptr;
    if (kind && kind->is_string() && kind->as<std::string>() == "interrupt-payload") {
        decoder.object(value, pointer, {"fieldId", "kind"});
        const auto* field_value = decoder.member(value, "fieldId", pointer);
        auto field = field_value ? decoder.id<DialogueInterruptFieldId>(
                                       *field_value, pointer_child(pointer, "fieldId"))
                                 : std::nullopt;
        return field ? std::optional<GameplayValueOperand>(InterruptPayloadOperand{*field})
                     : std::nullopt;
    }
    auto scalar = decode_runtime_value(decoder, value, pointer);
    return scalar ? std::optional<GameplayValueOperand>(std::move(*scalar)) : std::nullopt;
}

std::optional<Condition> decode_condition_impl(Decoder& decoder, const jsoncons::json& value,
                                               std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected a condition object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "always") {
        decoder.object(value, pointer, {"kind"});
        return Condition{Always{}};
    }
    if (*kind == "all" || *kind == "any") {
        decoder.object(value, pointer, {"conditions", "kind"});
        const auto* conditions_value = decoder.member(value, "conditions", pointer);
        auto conditions =
            conditions_value
                ? decoder.array<Condition>(
                      *conditions_value, pointer_child(pointer, "conditions"),
                      [&](const jsoncons::json& item,
                          const std::string& item_pointer) -> std::optional<Condition> {
                          return decode_condition_impl(decoder, item, item_pointer);
                      })
                : std::nullopt;
        if (!conditions)
            return std::nullopt;
        return *kind == "all" ? std::optional<Condition>(AllCondition{std::move(*conditions)})
                              : std::optional<Condition>(AnyCondition{std::move(*conditions)});
    }
    if (*kind == "not") {
        decoder.object(value, pointer, {"condition", "kind"});
        const auto* condition_value = decoder.member(value, "condition", pointer);
        auto condition = condition_value
                             ? decode_condition_impl(decoder, *condition_value,
                                                     pointer_child(pointer, "condition"))
                             : std::nullopt;
        if (!condition)
            return std::nullopt;
        std::vector<Condition> nested;
        nested.push_back(std::move(*condition));
        return Condition{NotCondition{std::move(nested)}};
    }
    if (*kind == "lua-predicate") {
        decoder.object(value, pointer, {"kind", "source"});
        const auto* source_value = decoder.member(value, "source", pointer);
        auto source = source_value
                          ? decoder.string(*source_value, pointer_child(pointer, "source"), true)
                          : std::nullopt;
        return source ? std::optional<Condition>(LuaPredicate{std::move(*source)}) : std::nullopt;
    }
    if (*kind == "profile-unlocked") {
        decoder.object(value, pointer, {"kind", "unlockId", "unlocked"});
        const auto* unlock_value = decoder.member(value, "unlockId", pointer);
        auto unlock = unlock_value
                          ? decoder.id<UnlockId>(*unlock_value, pointer_child(pointer, "unlockId"))
                          : std::nullopt;
        const auto* unlocked_value = json_access::member(value, "unlocked");
        auto unlocked = unlocked_value
                            ? decoder.boolean(*unlocked_value, pointer_child(pointer, "unlocked"))
                            : std::optional<bool>{true};
        if (unlock && unlocked)
            return Condition{ProfileUnlockedCondition{std::move(*unlock), *unlocked}};
        return std::nullopt;
    }
    if (*kind == "profile-property") {
        decoder.object(value, pointer, {"kind", "propertyId", "operator", "value"});
        const auto* property_value = decoder.member(value, "propertyId", pointer);
        const auto* operation_value = decoder.member(value, "operator", pointer);
        const auto* comparison_value = decoder.member(value, "value", pointer);
        auto property = property_value ? decoder.id<ProfilePropertyId>(
                                             *property_value, pointer_child(pointer, "propertyId"))
                                       : std::nullopt;
        auto operation = operation_value
                             ? decoder.enumeration<ValueComparisonOperator>(
                                   *operation_value, pointer_child(pointer, "operator"),
                                   {{"equal", ValueComparisonOperator::Equal},
                                    {"not-equal", ValueComparisonOperator::NotEqual},
                                    {"less", ValueComparisonOperator::Less},
                                    {"less-equal", ValueComparisonOperator::LessEqual},
                                    {"greater", ValueComparisonOperator::Greater},
                                    {"greater-equal", ValueComparisonOperator::GreaterEqual}})
                             : std::nullopt;
        auto comparison = comparison_value
                              ? decode_persistable_value(decoder, *comparison_value,
                                                         pointer_child(pointer, "value"))
                              : std::nullopt;
        if (property && operation && comparison)
            return Condition{ProfilePropertyComparison{std::move(*property), *operation,
                                                       std::move(*comparison)}};
        return std::nullopt;
    }
    if (*kind == "interrupt-payload-comparison") {
        decoder.object(value, pointer, {"fieldId", "kind", "operator", "value"});
        const auto* field_value = decoder.member(value, "fieldId", pointer);
        const auto* operation_value = decoder.member(value, "operator", pointer);
        auto field = field_value ? decoder.id<DialogueInterruptFieldId>(
                                       *field_value, pointer_child(pointer, "fieldId"))
                                 : std::nullopt;
        auto operation = operation_value
                             ? decoder.string(*operation_value, pointer_child(pointer, "operator"))
                             : std::nullopt;
        if (!field || !operation)
            return std::nullopt;
        if (*operation == "truthy" || *operation == "falsy") {
            if (json_access::member(value, "value"))
                decoder.error(k_code_unknown, "Truthiness comparisons do not accept 'value'.",
                              pointer_child(pointer, "value"));
            return Condition{InterruptPayloadComparison{InterruptPayloadTruthiness{
                std::move(*field),
                *operation == "truthy" ? TruthinessOperator::Truthy : TruthinessOperator::Falsy}}};
        }
        auto comparison_operator = decoder.enumeration<ValueComparisonOperator>(
            *operation_value, pointer_child(pointer, "operator"),
            {{"equal", ValueComparisonOperator::Equal},
             {"not-equal", ValueComparisonOperator::NotEqual},
             {"less", ValueComparisonOperator::Less},
             {"less-equal", ValueComparisonOperator::LessEqual},
             {"greater", ValueComparisonOperator::Greater},
             {"greater-equal", ValueComparisonOperator::GreaterEqual}});
        const auto* comparison_value = decoder.member(value, "value", pointer);
        if (!comparison_operator || !comparison_value)
            return std::nullopt;
        const auto value_pointer = pointer_child(pointer, "value");
        std::optional<InterruptPayloadConstant> constant;
        if (comparison_value->is_object() &&
            json_access::member(*comparison_value, "interactable")) {
            decoder.object(*comparison_value, value_pointer, {"interactable"});
            if (auto instance = decode_reference<InteractableInstanceId>(
                    decoder, *json_access::member(*comparison_value, "interactable"),
                    pointer_child(value_pointer, "interactable"), "interactable"))
                constant = std::move(*instance);
        } else if (auto scalar = decode_runtime_value(decoder, *comparison_value, value_pointer)) {
            constant = std::move(*scalar);
        }
        return constant ? std::optional<Condition>(
                              InterruptPayloadComparison{InterruptPayloadValueComparison{
                                  std::move(*field), *comparison_operator, std::move(*constant)}})
                        : std::nullopt;
    }
    if (*kind == "global-property-comparison") {
        decoder.object(value, pointer, {"kind", "operator", "property", "value"});
        const auto* operation_value = decoder.member(value, "operator", pointer);
        const auto* property_value = decoder.member(value, "property", pointer);
        auto operation = operation_value
                             ? decoder.string(*operation_value, pointer_child(pointer, "operator"))
                             : std::nullopt;
        auto property =
            property_value
                ? decode_reference<PropertyId>(decoder, *property_value,
                                               pointer_child(pointer, "property"), "property")
                : std::nullopt;
        if (!operation || !property)
            return std::nullopt;
        if (*operation == "truthy" || *operation == "falsy") {
            if (json_access::member(value, "value"))
                decoder.error(k_code_unknown, "Truthiness comparisons do not accept 'value'.",
                              pointer_child(pointer, "value"));
            return Condition{GlobalPropertyComparison{GlobalPropertyTruthiness{
                std::move(*property),
                *operation == "truthy" ? TruthinessOperator::Truthy : TruthinessOperator::Falsy}}};
        }
        const auto* comparison_value = decoder.member(value, "value", pointer);
        auto comparison = comparison_value ? decode_runtime_value(decoder, *comparison_value,
                                                                  pointer_child(pointer, "value"))
                                           : std::nullopt;
        auto comparison_operator = decoder.enumeration<ValueComparisonOperator>(
            *operation_value, pointer_child(pointer, "operator"),
            {{"equal", ValueComparisonOperator::Equal},
             {"not-equal", ValueComparisonOperator::NotEqual},
             {"less", ValueComparisonOperator::Less},
             {"less-equal", ValueComparisonOperator::LessEqual},
             {"greater", ValueComparisonOperator::Greater},
             {"greater-equal", ValueComparisonOperator::GreaterEqual}});
        if (!comparison || !comparison_operator)
            return std::nullopt;
        return Condition{GlobalPropertyComparison{GlobalPropertyValueComparison{
            std::move(*property), *comparison_operator, std::move(*comparison)}}};
    }
    if (*kind == "property-comparison") {
        decoder.object(value, pointer, {"kind", "operator", "owner", "propertyId", "value"});
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* property_value = decoder.member(value, "propertyId", pointer);
        const auto* operation_value = decoder.member(value, "operator", pointer);
        auto owner = owner_value ? decode_gameplay_identity_operand(decoder, *owner_value,
                                                                    pointer_child(pointer, "owner"))
                                 : std::nullopt;
        auto property =
            property_value
                ? decoder.id<PropertyId>(*property_value, pointer_child(pointer, "propertyId"))
                : std::nullopt;
        auto operation = operation_value
                             ? decoder.string(*operation_value, pointer_child(pointer, "operator"))
                             : std::nullopt;
        if (!owner || !property || !operation)
            return std::nullopt;
        if (*operation == "truthy" || *operation == "falsy") {
            if (json_access::member(value, "value"))
                decoder.error(k_code_unknown, "Truthiness comparisons do not accept 'value'.",
                              pointer_child(pointer, "value"));
            return Condition{IdentityPropertyComparison{IdentityPropertyTruthiness{
                std::move(*owner), std::move(*property),
                *operation == "truthy" ? TruthinessOperator::Truthy : TruthinessOperator::Falsy}}};
        }
        const auto* comparison_value = decoder.member(value, "value", pointer);
        auto comparison = comparison_value ? decode_runtime_value(decoder, *comparison_value,
                                                                  pointer_child(pointer, "value"))
                                           : std::nullopt;
        auto comparison_operator = decoder.enumeration<ValueComparisonOperator>(
            *operation_value, pointer_child(pointer, "operator"),
            {{"equal", ValueComparisonOperator::Equal},
             {"not-equal", ValueComparisonOperator::NotEqual},
             {"less", ValueComparisonOperator::Less},
             {"less-equal", ValueComparisonOperator::LessEqual},
             {"greater", ValueComparisonOperator::Greater},
             {"greater-equal", ValueComparisonOperator::GreaterEqual}});
        if (!comparison || !comparison_operator)
            return std::nullopt;
        return Condition{IdentityPropertyComparison{
            IdentityPropertyValueComparison{std::move(*owner), std::move(*property),
                                            *comparison_operator, std::move(*comparison)}}};
    }
    if (*kind == "trait-presence") {
        decoder.object(value, pointer, {"kind", "owner", "present", "trait"});
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* trait_value = decoder.member(value, "trait", pointer);
        const auto* present_value = decoder.member(value, "present", pointer);
        auto owner = owner_value ? decode_gameplay_identity_operand(decoder, *owner_value,
                                                                    pointer_child(pointer, "owner"))
                                 : std::nullopt;
        auto trait = trait_value
                         ? decode_reference<TraitId>(decoder, *trait_value,
                                                     pointer_child(pointer, "trait"), "trait")
                         : std::nullopt;
        auto present = present_value
                           ? decoder.boolean(*present_value, pointer_child(pointer, "present"))
                           : std::nullopt;
        return owner && trait && present ? std::optional<Condition>(TraitPresenceCondition{
                                               std::move(*owner), std::move(*trait), *present})
                                         : std::nullopt;
    }
    if (*kind == "location-comparison") {
        decoder.object(value, pointer, {"kind", "location", "operator", "subject"});
        const auto* subject_value = decoder.member(value, "subject", pointer);
        const auto* operation_value = decoder.member(value, "operator", pointer);
        const auto* location_value = decoder.member(value, "location", pointer);
        auto subject = subject_value
                           ? decode_location_subject_operand(decoder, *subject_value,
                                                             pointer_child(pointer, "subject"))
                           : std::nullopt;
        auto operation = operation_value
                             ? decoder.enumeration<EqualityComparisonOperator>(
                                   *operation_value, pointer_child(pointer, "operator"),
                                   {{"equal", EqualityComparisonOperator::Equal},
                                    {"not-equal", EqualityComparisonOperator::NotEqual}})
                             : std::nullopt;
        auto location = location_value ? decode_location_operand(decoder, *location_value,
                                                                 pointer_child(pointer, "location"))
                                       : std::nullopt;
        return subject && operation && location
                   ? std::optional<Condition>(LocationComparisonCondition{
                         std::move(*subject), *operation, std::move(*location)})
                   : std::nullopt;
    }
    if (*kind == "inventory-quantity-comparison") {
        decoder.object(value, pointer, {"inventory", "kind", "matcher", "operator", "quantity"});
        const auto* inventory_value = decoder.member(value, "inventory", pointer);
        const auto* matcher_value = decoder.member(value, "matcher", pointer);
        const auto* operation_value = decoder.member(value, "operator", pointer);
        const auto* quantity_value = decoder.member(value, "quantity", pointer);
        auto inventory = inventory_value
                             ? decode_inventory_operand(decoder, *inventory_value,
                                                        pointer_child(pointer, "inventory"))
                             : std::nullopt;
        auto matcher =
            matcher_value ? decode_condition_interactable_matcher(decoder, *matcher_value,
                                                                  pointer_child(pointer, "matcher"))
                          : std::nullopt;
        auto operation = operation_value
                             ? decoder.enumeration<ValueComparisonOperator>(
                                   *operation_value, pointer_child(pointer, "operator"),
                                   {{"equal", ValueComparisonOperator::Equal},
                                    {"not-equal", ValueComparisonOperator::NotEqual},
                                    {"less", ValueComparisonOperator::Less},
                                    {"less-equal", ValueComparisonOperator::LessEqual},
                                    {"greater", ValueComparisonOperator::Greater},
                                    {"greater-equal", ValueComparisonOperator::GreaterEqual}})
                             : std::nullopt;
        auto quantity = quantity_value ? decoder.unsigned_integer<std::uint64_t>(
                                             *quantity_value, pointer_child(pointer, "quantity"))
                                       : std::nullopt;
        return inventory && matcher && operation && quantity
                   ? std::optional<Condition>(InventoryQuantityComparisonCondition{
                         std::move(*inventory), std::move(*matcher), *operation, *quantity})
                   : std::nullopt;
    }
    decoder.object(value, pointer, {"kind"});
    decoder.error(k_code_variant, "Unknown condition variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<Effect> decode_effect_impl(Decoder& decoder, const jsoncons::json& value,
                                         std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected an effect object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "set-global-property") {
        decoder.object(value, pointer, {"kind", "property", "value"});
        const auto* property_value = decoder.member(value, "property", pointer);
        const auto* assignment_value = decoder.member(value, "value", pointer);
        auto property =
            property_value
                ? decode_reference<PropertyId>(decoder, *property_value,
                                               pointer_child(pointer, "property"), "property")
                : std::nullopt;
        auto assignment = assignment_value ? decode_runtime_value(decoder, *assignment_value,
                                                                  pointer_child(pointer, "value"))
                                           : std::nullopt;
        if (property && assignment)
            return Effect{SetGlobalProperty{std::move(*property), std::move(*assignment)}};
        return std::nullopt;
    }
    if (*kind == "run-lua-effect") {
        decoder.object(value, pointer, {"kind", "source"});
        const auto* source_value = decoder.member(value, "source", pointer);
        auto source = source_value
                          ? decoder.string(*source_value, pointer_child(pointer, "source"), true)
                          : std::nullopt;
        return source ? std::optional<Effect>(RunLuaEffect{std::move(*source)}) : std::nullopt;
    }
    decoder.object(value, pointer, {"kind"});
    decoder.error(k_code_variant, "Unknown effect variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<GameplayCommand> decode_gameplay_command_impl(Decoder& decoder,
                                                            const jsoncons::json& value,
                                                            std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected a Gameplay Command object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* id_value = decoder.member(value, "id", pointer);
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto id = id_value
                  ? decoder.id<InteractionInstructionId>(*id_value, pointer_child(pointer, "id"))
                  : std::nullopt;
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!id || !kind)
        return std::nullopt;

    const auto binding = [&](std::string_view name) -> std::optional<CommandResultBindingId> {
        const auto* member = json_access::member(value, name);
        return member ? decoder.id<CommandResultBindingId>(*member, pointer_child(pointer, name))
                      : std::nullopt;
    };
    const auto property = [&](std::string_view name) -> std::optional<PropertyId> {
        const auto* member = decoder.member(value, name, pointer);
        return member ? decode_reference<PropertyId>(decoder, *member, pointer_child(pointer, name),
                                                     "property")
                      : std::nullopt;
    };
    const auto value_operand = [&](std::string_view name) -> std::optional<GameplayValueOperand> {
        const auto* member = decoder.member(value, name, pointer);
        return member
                   ? decode_gameplay_value_operand(decoder, *member, pointer_child(pointer, name))
                   : std::nullopt;
    };
    const auto identity = [&](std::string_view name) -> std::optional<GameplayIdentityOperand> {
        const auto* member = decoder.member(value, name, pointer);
        return member ? decode_gameplay_identity_operand(decoder, *member,
                                                         pointer_child(pointer, name))
                      : std::nullopt;
    };
    const auto location_subject =
        [&](std::string_view name) -> std::optional<LocationSubjectOperand> {
        const auto* member = decoder.member(value, name, pointer);
        return member
                   ? decode_location_subject_operand(decoder, *member, pointer_child(pointer, name))
                   : std::nullopt;
    };
    const auto location = [&](std::string_view name) -> std::optional<LocationOperand> {
        const auto* member = decoder.member(value, name, pointer);
        return member ? decode_location_operand(decoder, *member, pointer_child(pointer, name))
                      : std::nullopt;
    };
    const auto interactable = [&](std::string_view name) -> std::optional<InteractableOperand> {
        const auto* member = decoder.member(value, name, pointer);
        return member ? decode_interactable_operand(decoder, *member, pointer_child(pointer, name))
                      : std::nullopt;
    };
    const auto room = [&](std::string_view name) -> std::optional<RoomOperand> {
        const auto* member = decoder.member(value, name, pointer);
        if (!member)
            return std::nullopt;
        auto decoded =
            decode_gameplay_identity_operand(decoder, *member, pointer_child(pointer, name));
        if (!decoded)
            return std::nullopt;
        if (const auto* exact = std::get_if<RoomId>(&*decoded))
            return RoomOperand{*exact};
        if (std::holds_alternative<CurrentRoomOperand>(*decoded))
            return RoomOperand{CurrentRoomOperand{}};
        if (const auto* result = std::get_if<CommandResultOperand>(&*decoded))
            return RoomOperand{*result};
        decoder.error(k_code_variant, "Gameplay Command requires a Room operand.",
                      pointer_child(pointer, name));
        return std::nullopt;
    };
    const auto quantity = [&](std::string_view name) -> std::optional<std::uint64_t> {
        const auto* member = decoder.member(value, name, pointer);
        return member
                   ? decoder.unsigned_integer<std::uint64_t>(*member, pointer_child(pointer, name))
                   : std::nullopt;
    };
    const auto configuration_source = [&]() -> std::optional<GameplayConfigurationSource> {
        const auto* source_value = decoder.member(value, "source", pointer);
        if (!source_value || !source_value->is_object()) {
            if (source_value)
                decoder.error(k_code_type, "Expected a Gameplay configuration source object.",
                              pointer_child(pointer, "source"));
            return std::nullopt;
        }
        const auto source_pointer = pointer_child(pointer, "source");
        const auto* source_kind_value = decoder.member(*source_value, "kind", source_pointer);
        auto source_kind = source_kind_value ? decoder.string(*source_kind_value,
                                                              pointer_child(source_pointer, "kind"))
                                             : std::nullopt;
        if (!source_kind)
            return std::nullopt;
        if (*source_kind == "archetype") {
            decoder.object(*source_value, source_pointer, {"archetype", "kind"});
            const auto* archetype_value =
                decoder.member(*source_value, "archetype", source_pointer);
            auto archetype = archetype_value
                                 ? decode_reference<ArchetypeId>(
                                       decoder, *archetype_value,
                                       pointer_child(source_pointer, "archetype"), "archetype")
                                 : std::nullopt;
            return archetype
                       ? std::optional<GameplayConfigurationSource>(GameplayConfigurationSource{
                             GameplayConfigurationSourceKind::Archetype, std::move(*archetype)})
                       : std::nullopt;
        }
        if (*source_kind == "compiled-instance" || *source_kind == "effective-instance") {
            decoder.object(*source_value, source_pointer, {"instance", "kind"});
            const auto* instance_value = decoder.member(*source_value, "instance", source_pointer);
            auto instance =
                instance_value
                    ? decode_gameplay_identity_operand(decoder, *instance_value,
                                                       pointer_child(source_pointer, "instance"))
                    : std::nullopt;
            if (!instance)
                return std::nullopt;
            return GameplayConfigurationSource{
                *source_kind == "compiled-instance"
                    ? GameplayConfigurationSourceKind::CompiledInstance
                    : GameplayConfigurationSourceKind::EffectiveInstance,
                std::move(*instance)};
        }
        decoder.object(*source_value, source_pointer, {"kind"});
        decoder.error(k_code_variant,
                      "Unknown Gameplay configuration source variant '" + *source_kind + "'.",
                      pointer_child(source_pointer, "kind"));
        return std::nullopt;
    };

    if (*kind == "unlock-profile-entry") {
        decoder.object(value, pointer, {"id", "kind", "unlockId"});
        const auto* unlock_value = decoder.member(value, "unlockId", pointer);
        auto unlock = unlock_value
                          ? decoder.id<UnlockId>(*unlock_value, pointer_child(pointer, "unlockId"))
                          : std::nullopt;
        if (unlock)
            return GameplayCommand{std::move(*id), UnlockProfileEntryCommand{std::move(*unlock)}};
        return std::nullopt;
    }
    if (*kind == "set-profile-property" || *kind == "clear-profile-property") {
        const bool setting = *kind == "set-profile-property";
        decoder.object(
            value, pointer,
            setting ? std::initializer_list<std::string_view>{"id", "kind", "propertyId", "value"}
                    : std::initializer_list<std::string_view>{"id", "kind", "propertyId"});
        const auto* property_value = decoder.member(value, "propertyId", pointer);
        auto profile_property =
            property_value ? decoder.id<ProfilePropertyId>(*property_value,
                                                           pointer_child(pointer, "propertyId"))
                           : std::nullopt;
        if (!profile_property)
            return std::nullopt;
        if (!setting)
            return GameplayCommand{std::move(*id),
                                   ClearProfilePropertyCommand{std::move(*profile_property)}};
        const auto* assigned_value = decoder.member(value, "value", pointer);
        auto assigned = assigned_value ? decode_persistable_value(decoder, *assigned_value,
                                                                  pointer_child(pointer, "value"))
                                       : std::nullopt;
        if (assigned)
            return GameplayCommand{
                std::move(*id),
                SetProfilePropertyCommand{std::move(*profile_property), std::move(*assigned)}};
        return std::nullopt;
    }
    if (*kind == "set-global-property") {
        decoder.object(value, pointer, {"id", "kind", "property", "value"});
        auto p = property("property");
        auto v = value_operand("value");
        return p && v ? std::optional<GameplayCommand>(GameplayCommand{
                            std::move(*id), SetGlobalPropertyCommand{std::move(*p), std::move(*v)}})
                      : std::nullopt;
    }
    if (*kind == "unset-global-property") {
        decoder.object(value, pointer, {"id", "kind", "property"});
        auto p = property("property");
        return p ? std::optional<GameplayCommand>(
                       GameplayCommand{std::move(*id), UnsetGlobalPropertyCommand{std::move(*p)}})
                 : std::nullopt;
    }
    if (*kind == "set-property" || *kind == "unset-property") {
        decoder.object(
            value, pointer,
            *kind == "set-property"
                ? std::initializer_list<std::string_view>{"id", "kind", "owner", "property",
                                                          "value"}
                : std::initializer_list<std::string_view>{"id", "kind", "owner", "property"});
        auto owner = identity("owner");
        auto p = property("property");
        if (!owner || !p)
            return std::nullopt;
        if (*kind == "unset-property")
            return GameplayCommand{std::move(*id),
                                   UnsetPropertyCommand{std::move(*owner), std::move(*p)}};
        auto v = value_operand("value");
        return v ? std::optional<GameplayCommand>(GameplayCommand{
                       std::move(*id),
                       SetPropertyCommand{std::move(*owner), std::move(*p), std::move(*v)}})
                 : std::nullopt;
    }
    if (*kind == "add-trait" || *kind == "remove-trait") {
        decoder.object(value, pointer, {"id", "kind", "owner", "trait"});
        auto owner = identity("owner");
        const auto* trait_value = decoder.member(value, "trait", pointer);
        auto trait = trait_value
                         ? decode_reference<TraitId>(decoder, *trait_value,
                                                     pointer_child(pointer, "trait"), "trait")
                         : std::nullopt;
        if (!owner || !trait)
            return std::nullopt;
        return GameplayCommand{
            std::move(*id),
            *kind == "add-trait"
                ? GameplayCommand::Value(AddTraitCommand{std::move(*owner), std::move(*trait)})
                : GameplayCommand::Value(RemoveTraitCommand{std::move(*owner), std::move(*trait)})};
    }
    if (*kind == "set-enabled" || *kind == "set-visible") {
        decoder.object(
            value, pointer,
            *kind == "set-enabled"
                ? std::initializer_list<std::string_view>{"enabled", "id", "kind", "subject"}
                : std::initializer_list<std::string_view>{"id", "kind", "subject", "visible"});
        auto subject = location_subject("subject");
        const auto field = *kind == "set-enabled" ? "enabled" : "visible";
        const auto* state_value = decoder.member(value, field, pointer);
        auto state = state_value ? decoder.boolean(*state_value, pointer_child(pointer, field))
                                 : std::nullopt;
        if (!subject || !state)
            return std::nullopt;
        return GameplayCommand{
            std::move(*id),
            *kind == "set-enabled"
                ? GameplayCommand::Value(SetEnabledCommand{std::move(*subject), *state})
                : GameplayCommand::Value(SetVisibleCommand{std::move(*subject), *state})};
    }
    if (*kind == "move-instance") {
        decoder.object(value, pointer,
                       {"id", "kind", "location", "roomPresentation", "subject", "drop"});
        auto subject = location_subject("subject");
        auto target = location("location");
        auto presentation = RoomPresentationPolicy::Resolve;
        if (const auto* presentation_value = json_access::member(value, "roomPresentation")) {
            auto text =
                decoder.string(*presentation_value, pointer_child(pointer, "roomPresentation"));
            if (!text)
                return std::nullopt;
            if (*text == "resolve")
                presentation = RoomPresentationPolicy::Resolve;
            else if (*text == "none")
                presentation = RoomPresentationPolicy::None;
            else if (*text == "drop")
                presentation = RoomPresentationPolicy::Drop;
            else {
                decoder.error(k_code_variant,
                              "Room presentation policy must be 'resolve', 'none', or 'drop'.",
                              pointer_child(pointer, "roomPresentation"));
                return std::nullopt;
            }
        }
        std::optional<DropSelection> drop;
        if (const auto* selection = json_access::member(value, "drop")) {
            const auto p = pointer_child(pointer, "drop");
            if (presentation != RoomPresentationPolicy::Drop ||
                !decoder.object(*selection, p, {"claimIndex", "target"})) {
                decoder.error(k_code_variant, "Drop selection requires Drop policy.", p);
                return std::nullopt;
            }
            const auto* index = decoder.member(*selection, "claimIndex", p);
            const auto claim = index ? decoder.unsigned_integer<std::uint32_t>(
                                           *index, pointer_child(p, "claimIndex"))
                                     : std::nullopt;
            if (!claim)
                return std::nullopt;
            drop = DropSelection{*claim};
            if (const auto* selected = json_access::member(*selection, "target")) {
                const auto tp = pointer_child(p, "target");
                const auto* kind_value = decoder.member(*selected, "kind", tp);
                const auto kind = kind_value
                                      ? decoder.string(*kind_value, pointer_child(tp, "kind"))
                                      : std::nullopt;
                const auto coordinate = [&](const char* name) -> std::optional<float> {
                    const auto* member = decoder.member(*selected, name, tp);
                    const auto parsed =
                        member ? decoder.finite_number(*member, pointer_child(tp, name))
                               : std::nullopt;
                    if (!parsed || std::abs(*parsed) > std::numeric_limits<float>::max()) {
                        decoder.error(k_code_variant, "Invalid Drop target coordinate.",
                                      pointer_child(tp, name));
                        return std::nullopt;
                    }
                    return static_cast<float>(*parsed);
                };
                if (kind == "uv") {
                    if (!decoder.object(*selected, tp, {"kind", "u", "v"}))
                        return std::nullopt;
                    const auto u = coordinate("u"), v = coordinate("v");
                    if (!u || !v || *u < 0 || *u > 1 || *v < 0 || *v > 1) {
                        decoder.error(k_code_variant, "Drop UV must be normalized.", tp);
                        return std::nullopt;
                    }
                    drop->target = Vec2{*u, *v};
                } else if (kind == "slot") {
                    if (!decoder.object(*selected, tp, {"kind", "index", "offsetX", "offsetY"}))
                        return std::nullopt;
                    const auto* index_value = decoder.member(*selected, "index", tp);
                    const auto slot = index_value ? decoder.unsigned_integer<std::uint32_t>(
                                                        *index_value, pointer_child(tp, "index"))
                                                  : std::nullopt;
                    const auto x = coordinate("offsetX"), y = coordinate("offsetY");
                    if (!slot || !x || !y)
                        return std::nullopt;
                    drop->target = DropSlotTarget{*slot, {*x, *y}};
                } else {
                    decoder.error(k_code_variant, "Unknown Drop target kind.", tp);
                    return std::nullopt;
                }
            }
        }
        return subject && target ? std::optional<GameplayCommand>(GameplayCommand{
                                       std::move(*id),
                                       MoveInstanceCommand{std::move(*subject), std::move(*target),
                                                           presentation, std::move(drop)}})
                                 : std::nullopt;
    }
    if (*kind == "create-room" || *kind == "create-character") {
        if (*kind == "create-room")
            decoder.object(value, pointer, {"id", "kind", "result", "source"});
        else
            decoder.object(value, pointer,
                           {"enabled", "id", "kind", "location", "result", "source", "visible"});
        auto source = configuration_source();
        if (!source)
            return std::nullopt;
        auto result = binding("result");
        if (*kind == "create-room")
            return GameplayCommand{std::move(*id), CreateRoomCommand{std::move(*source), result}};
        auto target = location("location");
        const auto* enabled_value = decoder.member(value, "enabled", pointer);
        const auto* visible_value = decoder.member(value, "visible", pointer);
        auto enabled = enabled_value
                           ? decoder.boolean(*enabled_value, pointer_child(pointer, "enabled"))
                           : std::nullopt;
        auto visible = visible_value
                           ? decoder.boolean(*visible_value, pointer_child(pointer, "visible"))
                           : std::nullopt;
        if (!target || !enabled || !visible)
            return std::nullopt;
        return GameplayCommand{std::move(*id),
                               CreateCharacterCommand{std::move(*source), std::move(*target),
                                                      *enabled, *visible, result}};
    }
    if (*kind == "create-interactable") {
        decoder.object(value, pointer,
                       {"definition", "enabled", "id", "kind", "location", "quantity", "result",
                        "roomPresentation", "visible"});
        const auto* definition_value = decoder.member(value, "definition", pointer);
        auto definition = definition_value
                              ? decode_reference<InteractableDefinitionId>(
                                    decoder, *definition_value,
                                    pointer_child(pointer, "definition"), "interactable-definition")
                              : std::nullopt;
        auto count = quantity("quantity");
        auto target = location("location");
        auto result = binding("result");
        const auto* enabled_value = decoder.member(value, "enabled", pointer);
        const auto* visible_value = decoder.member(value, "visible", pointer);
        auto enabled = enabled_value
                           ? decoder.boolean(*enabled_value, pointer_child(pointer, "enabled"))
                           : std::nullopt;
        auto visible = visible_value
                           ? decoder.boolean(*visible_value, pointer_child(pointer, "visible"))
                           : std::nullopt;
        auto presentation = RoomPresentationPolicy::Resolve;
        if (const auto* presentation_value = json_access::member(value, "roomPresentation")) {
            auto text =
                decoder.string(*presentation_value, pointer_child(pointer, "roomPresentation"));
            if (!text)
                return std::nullopt;
            if (*text == "resolve")
                presentation = RoomPresentationPolicy::Resolve;
            else if (*text == "none")
                presentation = RoomPresentationPolicy::None;
            else {
                decoder.error(k_code_variant,
                              "Room presentation policy must be 'resolve' or 'none'.",
                              pointer_child(pointer, "roomPresentation"));
                return std::nullopt;
            }
        }
        return definition && count && target && enabled && visible
                   ? std::optional<GameplayCommand>(GameplayCommand{
                         std::move(*id), CreateInteractableCommand{std::move(*definition), *count,
                                                                   std::move(*target), *enabled,
                                                                   *visible, presentation, result}})
                   : std::nullopt;
    }
    if (*kind == "destroy-instance") {
        decoder.object(value, pointer, {"id", "instance", "kind"});
        auto instance = identity("instance");
        return instance ? std::optional<GameplayCommand>(GameplayCommand{
                              std::move(*id), DestroyInstanceCommand{std::move(*instance)}})
                        : std::nullopt;
    }
    if (*kind == "split-quantity") {
        decoder.object(value, pointer, {"id", "kind", "quantity", "result", "source"});
        auto source = interactable("source");
        auto count = quantity("quantity");
        auto result = binding("result");
        return source && count
                   ? std::optional<GameplayCommand>(GameplayCommand{
                         std::move(*id), SplitQuantityCommand{std::move(*source), *count, result}})
                   : std::nullopt;
    }
    if (*kind == "merge-quantity") {
        decoder.object(value, pointer, {"donor", "id", "kind", "receiver"});
        auto receiver = interactable("receiver");
        auto donor = interactable("donor");
        return receiver && donor ? std::optional<GameplayCommand>(GameplayCommand{
                                       std::move(*id), MergeQuantityCommand{std::move(*receiver),
                                                                            std::move(*donor)}})
                                 : std::nullopt;
    }
    if (*kind == "transfer-quantity" || *kind == "consume-quantity") {
        const bool transfer = *kind == "transfer-quantity";
        decoder.object(
            value, pointer,
            transfer
                ? std::initializer_list<std::string_view>{"id", "kind", "location", "matcher",
                                                          "mode", "quantity", "result", "source",
                                                          "sourceInventory"}
                : std::initializer_list<std::string_view>{"id", "kind", "matcher", "mode",
                                                          "quantity", "source", "sourceInventory"});
        const auto* mode_value = decoder.member(value, "mode", pointer);
        auto mode =
            mode_value ? decoder.string(*mode_value, pointer_child(pointer, "mode")) : std::nullopt;
        auto count = quantity("quantity");
        if (!mode || !count)
            return std::nullopt;
        std::optional<std::variant<InteractableOperand, ConditionInteractableMatcher>> source;
        std::optional<InventoryOperand> source_inventory;
        if (*mode == "exact") {
            auto exact = interactable("source");
            if (!exact)
                return std::nullopt;
            source = std::move(*exact);
        } else if (*mode == "aggregate") {
            const auto* matcher_value = decoder.member(value, "matcher", pointer);
            auto matcher = matcher_value
                               ? decode_condition_interactable_matcher(
                                     decoder, *matcher_value, pointer_child(pointer, "matcher"))
                               : std::nullopt;
            if (!matcher)
                return std::nullopt;
            source = std::move(*matcher);
            const auto* inventory_value = json_access::member(value, "sourceInventory");
            if (inventory_value) {
                auto inventory = decode_inventory_operand(
                    decoder, *inventory_value, pointer_child(pointer, "sourceInventory"));
                if (!inventory)
                    return std::nullopt;
                source_inventory = std::move(*inventory);
            }
        } else {
            decoder.error(k_code_variant, "Quantity command mode must be 'exact' or 'aggregate'.",
                          pointer_child(pointer, "mode"));
            return std::nullopt;
        }
        if (transfer) {
            auto target = location("location");
            if (!target)
                return std::nullopt;
            auto result = binding("result");
            if (*mode == "aggregate" && result) {
                decoder.error(k_code_variant,
                              "Aggregate Transfer cannot bind a singular command result.",
                              pointer_child(pointer, "result"));
                return std::nullopt;
            }
            return GameplayCommand{std::move(*id),
                                   TransferQuantityCommand{std::move(*source),
                                                           std::move(source_inventory), *count,
                                                           std::move(*target), result}};
        }
        return GameplayCommand{
            std::move(*id),
            ConsumeQuantityCommand{std::move(*source), std::move(source_inventory), *count}};
    }
    if (*kind == "add-quantity") {
        decoder.object(value, pointer, {"definition", "id", "kind", "location", "quantity"});
        const auto* definition_value = decoder.member(value, "definition", pointer);
        auto definition = definition_value
                              ? decode_reference<InteractableDefinitionId>(
                                    decoder, *definition_value,
                                    pointer_child(pointer, "definition"), "interactable-definition")
                              : std::nullopt;
        auto count = quantity("quantity");
        auto target = location("location");
        return definition && count && target
                   ? std::optional<GameplayCommand>(GameplayCommand{
                         std::move(*id),
                         AddQuantityCommand{std::move(*definition), *count, std::move(*target)}})
                   : std::nullopt;
    }
    if (*kind == "present-inventory") {
        decoder.object(value, pointer,
                       {"coexist", "id", "inventory", "kind", "layout", "parentToTriggeringLayout",
                        "useTriggerAnchor"});
        const auto* inventory_value = decoder.member(value, "inventory", pointer);
        const auto* layout_value = json_access::member(value, "layout");
        auto inventory = inventory_value
                             ? decode_inventory_operand(decoder, *inventory_value,
                                                        pointer_child(pointer, "inventory"))
                             : std::nullopt;
        std::optional<LayoutId> layout;
        bool layout_ok = true;
        if (layout_value && !layout_value->is_null()) {
            layout = decode_reference<LayoutId>(decoder, *layout_value,
                                                pointer_child(pointer, "layout"), "layout");
            layout_ok = layout.has_value();
        }
        const auto optional_bool = [&](std::string_view name,
                                       bool fallback) -> std::optional<bool> {
            const auto* member = json_access::member(value, name);
            return member ? decoder.boolean(*member, pointer_child(pointer, name))
                          : std::optional<bool>{fallback};
        };
        auto use_trigger_anchor = optional_bool("useTriggerAnchor", true);
        auto parent_to_triggering = optional_bool("parentToTriggeringLayout", false);
        auto coexist = optional_bool("coexist", false);
        return inventory && layout_ok && use_trigger_anchor && parent_to_triggering && coexist
                   ? std::optional<GameplayCommand>(GameplayCommand{
                         std::move(*id),
                         PresentInventoryCommand{std::move(*inventory), layout, *use_trigger_anchor,
                                                 *parent_to_triggering, *coexist}})
                   : std::nullopt;
    }
    if (*kind == "navigate-exit") {
        decoder.object(value, pointer, {"exitId", "id", "kind"});
        const auto* exit_value = decoder.member(value, "exitId", pointer);
        auto exit_text = exit_value ? decoder.string(*exit_value, pointer_child(pointer, "exitId"))
                                    : std::nullopt;
        if (!exit_text)
            return std::nullopt;
        auto exit = RoomExitId::create(std::move(*exit_text));
        if (!exit) {
            decoder.error(k_code_variant, "Gameplay Command Exit ID is invalid.",
                          pointer_child(pointer, "exitId"));
            return std::nullopt;
        }
        return GameplayCommand{std::move(*id), NavigateExitCommand{std::move(*exit.value_if())}};
    }
    if (*kind == "change-room") {
        decoder.object(value, pointer, {"id", "kind", "room"});
        auto target = room("room");
        return target ? std::optional<GameplayCommand>(
                            GameplayCommand{std::move(*id), ChangeRoomCommand{std::move(*target)}})
                      : std::nullopt;
    }
    if (*kind == "call-scene" || *kind == "call-dialogue") {
        const auto name = *kind == "call-scene" ? "scene" : "dialogue";
        decoder.object(value, pointer, {"id", "kind", name});
        const auto* reference = decoder.member(value, name, pointer);
        if (*kind == "call-scene") {
            auto scene = reference ? decode_reference<SceneId>(
                                         decoder, *reference, pointer_child(pointer, name), "scene")
                                   : std::nullopt;
            return scene ? std::optional<GameplayCommand>(
                               GameplayCommand{std::move(*id), CallSceneCommand{std::move(*scene)}})
                         : std::nullopt;
        }
        auto dialogue = reference
                            ? decode_reference<DialogueId>(decoder, *reference,
                                                           pointer_child(pointer, name), "dialogue")
                            : std::nullopt;
        return dialogue ? std::optional<GameplayCommand>(GameplayCommand{
                              std::move(*id), CallDialogueCommand{std::move(*dialogue)}})
                        : std::nullopt;
    }
    if (*kind == "notify") {
        decoder.object(value, pointer, {"id", "kind", "message"});
        const auto* message_value = decoder.member(value, "message", pointer);
        auto message = message_value
                           ? decode_text(decoder, *message_value, pointer_child(pointer, "message"))
                           : std::nullopt;
        return message ? std::optional<GameplayCommand>(
                             GameplayCommand{std::move(*id), NotifyCommand{std::move(*message)}})
                       : std::nullopt;
    }
    if (*kind == "run-lua") {
        decoder.object(value, pointer, {"id", "kind", "source"});
        const auto* source_value = decoder.member(value, "source", pointer);
        auto source = source_value
                          ? decoder.string(*source_value, pointer_child(pointer, "source"), true)
                          : std::nullopt;
        return source ? std::optional<GameplayCommand>(
                            GameplayCommand{std::move(*id), RunLuaCommand{std::move(*source)}})
                      : std::nullopt;
    }
    if (*kind == "if") {
        decoder.object(value, pointer, {"condition", "else", "id", "kind", "then"});
        const auto* condition_value = decoder.member(value, "condition", pointer);
        const auto* then_value = decoder.member(value, "then", pointer);
        const auto* else_value = decoder.member(value, "else", pointer);
        auto condition = condition_value
                             ? decode_condition_impl(decoder, *condition_value,
                                                     pointer_child(pointer, "condition"))
                             : std::nullopt;
        auto then_commands = then_value ? decode_gameplay_commands(decoder, *then_value,
                                                                   pointer_child(pointer, "then"))
                                        : std::nullopt;
        auto else_commands = else_value ? decode_gameplay_commands(decoder, *else_value,
                                                                   pointer_child(pointer, "else"))
                                        : std::nullopt;
        return condition && then_commands && else_commands
                   ? std::optional<GameplayCommand>(GameplayCommand{
                         std::move(*id),
                         IfGameplayCommand{std::move(*condition), std::move(*then_commands),
                                           std::move(*else_commands)}})
                   : std::nullopt;
    }

    decoder.object(value, pointer, {"id", "kind"});
    decoder.error(k_code_variant, "Unknown Gameplay Command variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<FlowTarget> decode_flow_target_impl(Decoder& decoder, const jsoncons::json& value,
                                                  std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected a flow target object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "return") {
        decoder.object(value, pointer, {"kind"});
        return FlowTarget{ReturnFlow{}};
    }
    if (*kind == "end") {
        decoder.object(value, pointer, {"kind"});
        return FlowTarget{EndFlow{}};
    }
    if (*kind == "scene") {
        decoder.object(value, pointer, {"kind", "scene"});
        const auto* reference = decoder.member(value, "scene", pointer);
        auto id = reference ? decode_reference<SceneId>(decoder, *reference,
                                                        pointer_child(pointer, "scene"), "scene")
                            : std::nullopt;
        return id ? std::optional<FlowTarget>(std::move(*id)) : std::nullopt;
    }
    if (*kind == "dialogue") {
        decoder.object(value, pointer, {"kind", "dialogue"});
        const auto* reference = decoder.member(value, "dialogue", pointer);
        auto id = reference
                      ? decode_reference<DialogueId>(decoder, *reference,
                                                     pointer_child(pointer, "dialogue"), "dialogue")
                      : std::nullopt;
        return id ? std::optional<FlowTarget>(std::move(*id)) : std::nullopt;
    }
    if (*kind == "room") {
        decoder.object(value, pointer, {"kind", "room"});
        const auto* reference = decoder.member(value, "room", pointer);
        auto id = reference ? decode_reference<RoomId>(decoder, *reference,
                                                       pointer_child(pointer, "room"), "room")
                            : std::nullopt;
        return id ? std::optional<FlowTarget>(std::move(*id)) : std::nullopt;
    }
    decoder.object(value, pointer, {"kind"});
    decoder.error(k_code_variant, "Unknown flow target variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<Vector2> decode_vector2(Decoder& decoder, const jsoncons::json& value,
                                      std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"x", "y"}))
        return std::nullopt;
    const auto* x_value = decoder.member(value, "x", pointer);
    const auto* y_value = decoder.member(value, "y", pointer);
    auto x = x_value ? decoder.finite_number(*x_value, pointer_child(pointer, "x")) : std::nullopt;
    auto y = y_value ? decoder.finite_number(*y_value, pointer_child(pointer, "y")) : std::nullopt;
    return x && y ? std::optional<Vector2>(Vector2{*x, *y}) : std::nullopt;
}

std::optional<DialogueCuePosition> decode_dialogue_cue_position(Decoder& decoder,
                                                                const jsoncons::json& value,
                                                                std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"end", "order", "start"}))
        return std::nullopt;
    const auto number = [&](std::string_view name) {
        const auto* member = decoder.member(value, name, pointer);
        return member
                   ? decoder.unsigned_integer<std::uint64_t>(*member, pointer_child(pointer, name))
                   : std::nullopt;
    };
    const auto start = number("start");
    const auto order = number("order");
    std::optional<std::uint64_t> end;
    if (json_access::member(value, "end")) {
        end = number("end");
        if (!end)
            return std::nullopt;
    }
    return start && order ? std::optional(DialogueCuePosition{*start, *order, end}) : std::nullopt;
}

bool decode_expression_weight(Decoder& decoder, const jsoncons::json& owner,
                              std::string_view pointer, std::optional<double>& weight)
{
    const auto* value = json_access::member(owner, "weight");
    if (value == nullptr)
        return true;
    weight = decoder.finite_number(*value, pointer_child(pointer, "weight"));
    if (weight && !valid_expression_weight(*weight)) {
        decoder.error(k_code_number, "Expression weight must be between zero and one.",
                      pointer_child(pointer, "weight"));
        weight.reset();
    }
    return weight.has_value();
}

std::optional<ExpressionSpanFade>
decode_expression_span_fade(Decoder& decoder, const jsoncons::json& owner, std::string_view pointer)
{
    ExpressionSpanFade fade;
    const auto duration = [&](std::string_view name, std::uint32_t& output) {
        const auto* value = json_access::member(owner, name);
        if (value == nullptr)
            return true;
        const auto parsed =
            decoder.unsigned_integer<std::uint32_t>(*value, pointer_child(pointer, name));
        if (parsed && *parsed > ExpressionSpanFade::max_ms) {
            decoder.error(k_code_number, "Expression fade cannot exceed 10000 ms.",
                          pointer_child(pointer, name));
            return false;
        }
        output = parsed.value_or(0);
        return parsed.has_value();
    };
    bool valid = duration("fadeInMs", fade.in_ms);
    valid = duration("fadeOutMs", fade.out_ms) && valid;
    if (const auto* value = json_access::member(owner, "easing")) {
        const auto easing =
            decoder.enumeration<TransitionEasing>(*value, pointer_child(pointer, "easing"),
                                                  {{"linear", TransitionEasing::Linear},
                                                   {"ease-in", TransitionEasing::EaseIn},
                                                   {"ease-out", TransitionEasing::EaseOut},
                                                   {"ease-in-out", TransitionEasing::EaseInOut}});
        fade.easing = easing.value_or(TransitionEasing::Linear);
        valid = easing.has_value() && valid;
    }
    return valid ? std::optional{fade} : std::nullopt;
}

std::optional<NormalizedRect> decode_rect(Decoder& decoder, const jsoncons::json& value,
                                          std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"height", "width", "x", "y"}))
        return std::nullopt;
    const auto* height_value = decoder.member(value, "height", pointer);
    const auto* width_value = decoder.member(value, "width", pointer);
    const auto* x_value = decoder.member(value, "x", pointer);
    const auto* y_value = decoder.member(value, "y", pointer);
    auto height = height_value
                      ? decoder.finite_number(*height_value, pointer_child(pointer, "height"))
                      : std::nullopt;
    auto width = width_value ? decoder.finite_number(*width_value, pointer_child(pointer, "width"))
                             : std::nullopt;
    auto x = x_value ? decoder.finite_number(*x_value, pointer_child(pointer, "x")) : std::nullopt;
    auto y = y_value ? decoder.finite_number(*y_value, pointer_child(pointer, "y")) : std::nullopt;
    if (height && (*height <= 0.0 || *height > 1.0)) {
        decoder.error(k_code_number, "Height must be greater than zero and at most one.",
                      pointer_child(pointer, "height"));
        height.reset();
    }
    if (width && (*width <= 0.0 || *width > 1.0)) {
        decoder.error(k_code_number, "Width must be greater than zero and at most one.",
                      pointer_child(pointer, "width"));
        width.reset();
    }
    if (x && (*x < 0.0 || *x > 1.0)) {
        decoder.error(k_code_number, "X must be between zero and one.",
                      pointer_child(pointer, "x"));
        x.reset();
    }
    if (y && (*y < 0.0 || *y > 1.0)) {
        decoder.error(k_code_number, "Y must be between zero and one.",
                      pointer_child(pointer, "y"));
        y.reset();
    }
    if (x && width && *x + *width > 1.0) {
        decoder.error(k_code_number, "Rectangle exceeds normalized width.",
                      pointer_child(pointer, "width"));
        width.reset();
    }
    if (y && height && *y + *height > 1.0) {
        decoder.error(k_code_number, "Rectangle exceeds normalized height.",
                      pointer_child(pointer, "height"));
        height.reset();
    }
    return height && width && x && y
               ? std::optional<NormalizedRect>(NormalizedRect{*x, *y, *width, *height})
               : std::nullopt;
}

std::optional<BackgroundPresentation>
decode_background(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!decoder.object(
            value, pointer,
            {"asset", "color", "fit", "material", "materialParameters", "materialTextures"}))
        return std::nullopt;
    const auto* asset_value = decoder.member(value, "asset", pointer);
    const auto* color_value = decoder.member(value, "color", pointer);
    const auto* fit_value = decoder.member(value, "fit", pointer);
    const auto* material_value = decoder.member(value, "material", pointer);
    const auto* material_parameters_value = json_access::member(value, "materialParameters");
    const auto* material_textures_value = json_access::member(value, "materialTextures");
    std::optional<AssetId> asset;
    bool asset_ok = asset_value != nullptr;
    if (asset_value && !asset_value->is_null()) {
        asset = decode_reference<AssetId>(decoder, *asset_value, pointer_child(pointer, "asset"),
                                          "asset");
        asset_ok = asset.has_value();
    }
    std::optional<std::string> color;
    bool color_ok = color_value != nullptr;
    if (color_value && !color_value->is_null()) {
        color = decoder.string(*color_value, pointer_child(pointer, "color"));
        color_ok = color.has_value();
    }
    auto fit = fit_value
                   ? decoder.enumeration<BackgroundFit>(*fit_value, pointer_child(pointer, "fit"),
                                                        {{"cover", BackgroundFit::Cover},
                                                         {"contain", BackgroundFit::Contain},
                                                         {"stretch", BackgroundFit::Stretch},
                                                         {"center", BackgroundFit::Center}})
                   : std::nullopt;
    std::optional<MaterialId> material;
    std::vector<MaterialApplicationParameterOverride> material_parameters;
    std::vector<MaterialApplicationTextureOverride> material_textures;
    bool material_ok = material_value != nullptr;
    if (material_value && !material_value->is_null()) {
        auto application = jsoncons::json::object(
            {{"material", *material_value},
             {"parameters",
              material_parameters_value ? *material_parameters_value : jsoncons::json::array()},
             {"textures",
              material_textures_value ? *material_textures_value : jsoncons::json::array()}});
        auto decoded = decode_material_application(decoder, application, pointer);
        material_ok = decoded.has_value();
        if (decoded) {
            material = std::move(decoded->material);
            material_parameters = std::move(decoded->parameters);
            material_textures = std::move(decoded->textures);
        }
    } else if ((material_parameters_value && !material_parameters_value->empty()) ||
               (material_textures_value && !material_textures_value->empty())) {
        decoder.error(k_code_variant, "Material Application overrides require a selected Material.",
                      std::string(pointer));
        material_ok = false;
    }
    if (!asset_ok || !color_ok || !fit || !material_ok)
        return std::nullopt;
    return BackgroundPresentation{std::move(asset),
                                  std::move(color),
                                  *fit,
                                  std::move(material),
                                  std::move(material_parameters),
                                  std::move(material_textures)};
}

std::optional<RoomPlacementRef> decode_placement_ref(Decoder& decoder, const jsoncons::json& value,
                                                     std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"placementId", "room"}))
        return std::nullopt;
    const auto* placement_value = decoder.member(value, "placementId", pointer);
    const auto* room_value = decoder.member(value, "room", pointer);
    auto placement =
        placement_value
            ? decoder.id<RoomPlacementId>(*placement_value, pointer_child(pointer, "placementId"))
            : std::nullopt;
    auto room = room_value ? decode_reference<RoomId>(decoder, *room_value,
                                                      pointer_child(pointer, "room"), "room")
                           : std::nullopt;
    return placement && room ? std::optional<RoomPlacementRef>(
                                   RoomPlacementRef{std::move(*room), std::move(*placement)})
                             : std::nullopt;
}

namespace {
std::optional<InventoryOwnerRef>
decode_inventory_owner(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected an Inventory owner object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "project") {
        decoder.object(value, pointer, {"kind"});
        return InventoryOwnerRef{ProjectInventoryOwner{}};
    }
    if (*kind == "character") {
        decoder.object(value, pointer, {"character", "kind"});
        const auto* character_value = decoder.member(value, "character", pointer);
        auto character =
            character_value
                ? decode_reference<CharacterId>(decoder, *character_value,
                                                pointer_child(pointer, "character"), "character")
                : std::nullopt;
        return character ? std::optional<InventoryOwnerRef>(CharacterInventoryOwner{*character})
                         : std::nullopt;
    }
    if (*kind == "interactable") {
        decoder.object(value, pointer, {"interactable", "kind"});
        const auto* interactable_value = decoder.member(value, "interactable", pointer);
        auto interactable = interactable_value
                                ? decode_reference<InteractableInstanceId>(
                                      decoder, *interactable_value,
                                      pointer_child(pointer, "interactable"), "interactable")
                                : std::nullopt;
        return interactable
                   ? std::optional<InventoryOwnerRef>(InteractableInventoryOwner{*interactable})
                   : std::nullopt;
    }
    if (*kind == "room-feature") {
        decoder.object(value, pointer, {"featureId", "kind", "room"});
        const auto* feature_value = decoder.member(value, "featureId", pointer);
        const auto* room_value = decoder.member(value, "room", pointer);
        auto feature = feature_value ? decoder.id<FeatureId>(*feature_value,
                                                             pointer_child(pointer, "featureId"))
                                     : std::nullopt;
        auto room = room_value ? decode_reference<RoomId>(decoder, *room_value,
                                                          pointer_child(pointer, "room"), "room")
                               : std::nullopt;
        return feature && room ? std::optional<InventoryOwnerRef>(RoomFeatureRef{*room, *feature})
                               : std::nullopt;
    }
    if (*kind == "interactable-feature") {
        decoder.object(value, pointer, {"featureId", "interactable", "kind"});
        const auto* feature_value = decoder.member(value, "featureId", pointer);
        const auto* interactable_value = decoder.member(value, "interactable", pointer);
        auto feature = feature_value ? decoder.id<FeatureId>(*feature_value,
                                                             pointer_child(pointer, "featureId"))
                                     : std::nullopt;
        auto interactable = interactable_value
                                ? decode_reference<InteractableInstanceId>(
                                      decoder, *interactable_value,
                                      pointer_child(pointer, "interactable"), "interactable")
                                : std::nullopt;
        return feature && interactable ? std::optional<InventoryOwnerRef>(
                                             InteractableFeatureRef{*interactable, *feature})
                                       : std::nullopt;
    }
    decoder.object(value, pointer, {"kind"});
    decoder.error(k_code_variant, "Unknown Inventory owner variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<InventoryRef> decode_inventory_ref(Decoder& decoder, const jsoncons::json& value,
                                                 std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"inventoryId", "owner"}))
        return std::nullopt;
    const auto* owner_value = decoder.member(value, "owner", pointer);
    const auto* inventory_value = decoder.member(value, "inventoryId", pointer);
    auto owner =
        owner_value ? decode_inventory_owner(decoder, *owner_value, pointer_child(pointer, "owner"))
                    : std::nullopt;
    auto inventory =
        inventory_value
            ? decoder.id<InventoryId>(*inventory_value, pointer_child(pointer, "inventoryId"))
            : std::nullopt;
    return owner && inventory
               ? std::optional<InventoryRef>(InventoryRef{std::move(*owner), *inventory})
               : std::nullopt;
}

std::optional<GameplayIdentityOperand> decode_gameplay_identity_operand(Decoder& decoder,
                                                                        const jsoncons::json& value,
                                                                        std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected a gameplay identity operand object.",
                      std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "room") {
        decoder.object(value, pointer, {"kind", "room"});
        const auto* member = decoder.member(value, "room", pointer);
        auto room = member ? decode_reference<RoomId>(decoder, *member,
                                                      pointer_child(pointer, "room"), "room")
                           : std::nullopt;
        return room ? std::optional<GameplayIdentityOperand>(*room) : std::nullopt;
    }
    if (*kind == "character") {
        decoder.object(value, pointer, {"character", "kind"});
        const auto* member = decoder.member(value, "character", pointer);
        auto character =
            member ? decode_reference<CharacterId>(decoder, *member,
                                                   pointer_child(pointer, "character"), "character")
                   : std::nullopt;
        return character ? std::optional<GameplayIdentityOperand>(*character) : std::nullopt;
    }
    if (*kind == "interactable") {
        decoder.object(value, pointer, {"interactable", "kind"});
        const auto* member = decoder.member(value, "interactable", pointer);
        auto interactable =
            member ? decode_reference<InteractableInstanceId>(
                         decoder, *member, pointer_child(pointer, "interactable"), "interactable")
                   : std::nullopt;
        return interactable ? std::optional<GameplayIdentityOperand>(*interactable) : std::nullopt;
    }
    if (*kind == "room-feature") {
        decoder.object(value, pointer, {"featureId", "kind", "room"});
        const auto* room_value = decoder.member(value, "room", pointer);
        const auto* feature_value = decoder.member(value, "featureId", pointer);
        auto room = room_value ? decode_reference<RoomId>(decoder, *room_value,
                                                          pointer_child(pointer, "room"), "room")
                               : std::nullopt;
        auto feature = feature_value ? decoder.id<FeatureId>(*feature_value,
                                                             pointer_child(pointer, "featureId"))
                                     : std::nullopt;
        return room && feature
                   ? std::optional<GameplayIdentityOperand>(RoomFeatureRef{*room, *feature})
                   : std::nullopt;
    }
    if (*kind == "interactable-feature") {
        decoder.object(value, pointer, {"featureId", "interactable", "kind"});
        const auto* interactable_value = decoder.member(value, "interactable", pointer);
        const auto* feature_value = decoder.member(value, "featureId", pointer);
        auto interactable = interactable_value
                                ? decode_reference<InteractableInstanceId>(
                                      decoder, *interactable_value,
                                      pointer_child(pointer, "interactable"), "interactable")
                                : std::nullopt;
        auto feature = feature_value ? decoder.id<FeatureId>(*feature_value,
                                                             pointer_child(pointer, "featureId"))
                                     : std::nullopt;
        return interactable && feature ? std::optional<GameplayIdentityOperand>(
                                             InteractableFeatureRef{*interactable, *feature})
                                       : std::nullopt;
    }
    if (*kind == "current-room") {
        decoder.object(value, pointer, {"kind"});
        return GameplayIdentityOperand{CurrentRoomOperand{}};
    }
    if (*kind == "interaction-slot") {
        decoder.object(value, pointer, {"kind", "slotId"});
        const auto* slot_value = decoder.member(value, "slotId", pointer);
        auto slot = slot_value
                        ? decoder.id<VerbSlotId>(*slot_value, pointer_child(pointer, "slotId"))
                        : std::nullopt;
        return slot ? std::optional<GameplayIdentityOperand>(InteractionSlotOperand{*slot})
                    : std::nullopt;
    }
    if (*kind == "command-result") {
        decoder.object(value, pointer, {"bindingId", "kind"});
        const auto* binding_value = decoder.member(value, "bindingId", pointer);
        auto binding = binding_value ? decoder.id<CommandResultBindingId>(
                                           *binding_value, pointer_child(pointer, "bindingId"))
                                     : std::nullopt;
        return binding ? std::optional<GameplayIdentityOperand>(CommandResultOperand{*binding})
                       : std::nullopt;
    }
    if (*kind == "interrupt-payload") {
        decoder.object(value, pointer, {"fieldId", "kind"});
        const auto* field_value = decoder.member(value, "fieldId", pointer);
        auto field = field_value ? decoder.id<DialogueInterruptFieldId>(
                                       *field_value, pointer_child(pointer, "fieldId"))
                                 : std::nullopt;
        return field ? std::optional<GameplayIdentityOperand>(InterruptPayloadOperand{*field})
                     : std::nullopt;
    }
    decoder.object(value, pointer, {"kind"});
    decoder.error(k_code_variant, "Unknown gameplay identity operand variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<InteractableOperand>
decode_interactable_operand(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    auto decoded = decode_gameplay_identity_operand(decoder, value, pointer);
    if (!decoded)
        return std::nullopt;
    if (const auto* interactable = std::get_if<InteractableInstanceId>(&*decoded))
        return InteractableOperand{*interactable};
    if (const auto* slot = std::get_if<InteractionSlotOperand>(&*decoded))
        return InteractableOperand{*slot};
    if (const auto* result = std::get_if<CommandResultOperand>(&*decoded))
        return InteractableOperand{*result};
    if (const auto* payload = std::get_if<InterruptPayloadOperand>(&*decoded))
        return InteractableOperand{*payload};
    decoder.error(k_code_variant, "Operand cannot resolve an Interactable.", std::string(pointer));
    return std::nullopt;
}

std::optional<LocationSubjectOperand> decode_location_subject_operand(Decoder& decoder,
                                                                      const jsoncons::json& value,
                                                                      std::string_view pointer)
{
    auto decoded = decode_gameplay_identity_operand(decoder, value, pointer);
    if (!decoded)
        return std::nullopt;
    if (const auto* character = std::get_if<CharacterId>(&*decoded))
        return LocationSubjectOperand{*character};
    if (const auto* interactable = std::get_if<InteractableInstanceId>(&*decoded))
        return LocationSubjectOperand{*interactable};
    if (const auto* slot = std::get_if<InteractionSlotOperand>(&*decoded))
        return LocationSubjectOperand{*slot};
    if (const auto* result = std::get_if<CommandResultOperand>(&*decoded))
        return LocationSubjectOperand{*result};
    if (const auto* payload = std::get_if<InterruptPayloadOperand>(&*decoded))
        return LocationSubjectOperand{*payload};
    decoder.error(k_code_variant, "Operand cannot expose a Location.", std::string(pointer));
    return std::nullopt;
}

std::optional<RoomOperand> decode_room_operand(Decoder& decoder, const jsoncons::json& value,
                                               std::string_view pointer)
{
    auto decoded = decode_gameplay_identity_operand(decoder, value, pointer);
    if (!decoded)
        return std::nullopt;
    if (const auto* room = std::get_if<RoomId>(&*decoded))
        return RoomOperand{*room};
    if (std::holds_alternative<CurrentRoomOperand>(*decoded))
        return RoomOperand{CurrentRoomOperand{}};
    if (const auto* result = std::get_if<CommandResultOperand>(&*decoded))
        return RoomOperand{*result};
    decoder.error(k_code_variant, "Operand cannot resolve a Room.", std::string(pointer));
    return std::nullopt;
}

std::optional<InventoryOwnerOperand> decode_inventory_owner_operand(Decoder& decoder,
                                                                    const jsoncons::json& value,
                                                                    std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected an Inventory owner operand object.",
                      std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "project") {
        decoder.object(value, pointer, {"kind"});
        return InventoryOwnerOperand{ProjectInventoryOwnerOperand{}};
    }
    auto identity = decode_gameplay_identity_operand(decoder, value, pointer);
    if (!identity)
        return std::nullopt;
    if (const auto* character = std::get_if<CharacterId>(&*identity))
        return InventoryOwnerOperand{*character};
    if (const auto* interactable = std::get_if<InteractableInstanceId>(&*identity))
        return InventoryOwnerOperand{*interactable};
    if (const auto* room_feature = std::get_if<RoomFeatureRef>(&*identity))
        return InventoryOwnerOperand{*room_feature};
    if (const auto* interactable_feature = std::get_if<InteractableFeatureRef>(&*identity))
        return InventoryOwnerOperand{*interactable_feature};
    if (const auto* slot = std::get_if<InteractionSlotOperand>(&*identity))
        return InventoryOwnerOperand{*slot};
    if (const auto* result = std::get_if<CommandResultOperand>(&*identity))
        return InventoryOwnerOperand{*result};
    if (const auto* payload = std::get_if<InterruptPayloadOperand>(&*identity))
        return InventoryOwnerOperand{*payload};
    decoder.error(k_code_variant, "Operand cannot own an Inventory.", std::string(pointer));
    return std::nullopt;
}

std::optional<InventoryOperand>
decode_inventory_operand(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected an Inventory operand object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "inventory") {
        decoder.object(value, pointer, {"inventory", "kind"});
        const auto* inventory_value = decoder.member(value, "inventory", pointer);
        auto inventory = inventory_value ? decode_inventory_ref(decoder, *inventory_value,
                                                                pointer_child(pointer, "inventory"))
                                         : std::nullopt;
        return inventory ? std::optional<InventoryOperand>(ExactInventoryOperand{*inventory})
                         : std::nullopt;
    }
    if (*kind == "player-inventory") {
        decoder.object(value, pointer, {"kind"});
        return InventoryOperand{PlayerInventoryOperand{}};
    }
    if (*kind == "owner-inventory") {
        decoder.object(value, pointer, {"inventoryId", "kind", "owner"});
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* inventory_value = decoder.member(value, "inventoryId", pointer);
        auto owner = owner_value ? decode_inventory_owner_operand(decoder, *owner_value,
                                                                  pointer_child(pointer, "owner"))
                                 : std::nullopt;
        auto inventory =
            inventory_value
                ? decoder.id<InventoryId>(*inventory_value, pointer_child(pointer, "inventoryId"))
                : std::nullopt;
        return owner && inventory ? std::optional<InventoryOperand>(
                                        OwnerInventoryOperand{std::move(*owner), *inventory})
                                  : std::nullopt;
    }
    if (*kind == "command-result") {
        decoder.object(value, pointer, {"bindingId", "kind"});
        const auto* binding_value = decoder.member(value, "bindingId", pointer);
        auto binding = binding_value ? decoder.id<CommandResultBindingId>(
                                           *binding_value, pointer_child(pointer, "bindingId"))
                                     : std::nullopt;
        return binding ? std::optional<InventoryOperand>(CommandResultOperand{*binding})
                       : std::nullopt;
    }
    decoder.object(value, pointer, {"kind"});
    decoder.error(k_code_variant, "Unknown Inventory operand variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<LocationOperand>
decode_location_operand(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected a Location operand object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "unplaced") {
        decoder.object(value, pointer, {"kind"});
        return LocationOperand{UnplacedLocation{}};
    }
    if (*kind == "room") {
        decoder.object(value, pointer, {"kind", "room"});
        const auto* room_value = decoder.member(value, "room", pointer);
        auto room = room_value
                        ? decode_room_operand(decoder, *room_value, pointer_child(pointer, "room"))
                        : std::nullopt;
        return room ? std::optional<LocationOperand>(RoomLocationOperand{std::move(*room)})
                    : std::nullopt;
    }
    if (*kind == "inventory") {
        decoder.object(value, pointer, {"inventory", "kind"});
        const auto* inventory_value = decoder.member(value, "inventory", pointer);
        auto inventory = inventory_value
                             ? decode_inventory_operand(decoder, *inventory_value,
                                                        pointer_child(pointer, "inventory"))
                             : std::nullopt;
        return inventory
                   ? std::optional<LocationOperand>(InventoryLocationOperand{std::move(*inventory)})
                   : std::nullopt;
    }
    decoder.object(value, pointer, {"kind"});
    decoder.error(k_code_variant, "Unknown Location operand variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<ConditionInteractableMatcher>
decode_condition_interactable_matcher(Decoder& decoder, const jsoncons::json& value,
                                      std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"definition", "exact", "properties", "traits"}))
        return std::nullopt;
    std::optional<InteractableDefinitionId> definition;
    if (const auto* definition_value = json_access::member(value, "definition")) {
        definition = decode_reference<InteractableDefinitionId>(
            decoder, *definition_value, pointer_child(pointer, "definition"),
            "interactable-definition");
        if (!definition)
            return std::nullopt;
    }
    const auto* traits_value = decoder.member(value, "traits", pointer);
    const auto* properties_value = decoder.member(value, "properties", pointer);
    auto traits =
        traits_value
            ? decoder.array<TraitId>(
                  *traits_value, pointer_child(pointer, "traits"),
                  [&](const jsoncons::json& trait,
                      const std::string& item_pointer) -> std::optional<TraitId> {
                      return decode_reference<TraitId>(decoder, trait, item_pointer, "trait");
                  })
            : std::nullopt;
    auto properties =
        properties_value
            ? decoder.array<InteractablePropertyMatch>(
                  *properties_value, pointer_child(pointer, "properties"),
                  [&](const jsoncons::json& item,
                      const std::string& item_pointer) -> std::optional<InteractablePropertyMatch> {
                      if (!decoder.object(item, item_pointer, {"propertyId", "value"}))
                          return std::nullopt;
                      const auto* property_value = decoder.member(item, "propertyId", item_pointer);
                      const auto* runtime_value = decoder.member(item, "value", item_pointer);
                      auto property =
                          property_value
                              ? decoder.id<PropertyId>(*property_value,
                                                       pointer_child(item_pointer, "propertyId"))
                              : std::nullopt;
                      auto decoded_value =
                          runtime_value ? decode_runtime_value(decoder, *runtime_value,
                                                               pointer_child(item_pointer, "value"))
                                        : std::nullopt;
                      return property && decoded_value
                                 ? std::optional<InteractablePropertyMatch>(
                                       InteractablePropertyMatch{*property, *decoded_value})
                                 : std::nullopt;
                  })
            : std::nullopt;
    std::optional<InteractableOperand> exact;
    if (const auto* exact_value = json_access::member(value, "exact")) {
        exact = decode_interactable_operand(decoder, *exact_value, pointer_child(pointer, "exact"));
        if (!exact)
            return std::nullopt;
    }
    return traits && properties
               ? std::optional<ConditionInteractableMatcher>(
                     ConditionInteractableMatcher{std::move(definition), std::move(*traits),
                                                  std::move(*properties), std::move(exact)})
               : std::nullopt;
}
} // namespace

std::optional<GameplayIdentityOperand>
decode_prediction_identity_operand(Decoder& decoder, const jsoncons::json& value,
                                   std::string_view pointer)
{
    return decode_gameplay_identity_operand(decoder, value, pointer);
}

std::optional<LocationSubjectOperand>
decode_prediction_location_subject_operand(Decoder& decoder, const jsoncons::json& value,
                                           std::string_view pointer)
{
    return decode_location_subject_operand(decoder, value, pointer);
}

std::optional<LocationOperand> decode_prediction_location_operand(Decoder& decoder,
                                                                  const jsoncons::json& value,
                                                                  std::string_view pointer)
{
    return decode_location_operand(decoder, value, pointer);
}

std::optional<InteractableLocation> decode_location(Decoder& decoder, const jsoncons::json& value,
                                                    std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected a location object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "inventory") {
        decoder.object(value, pointer, {"inventory", "kind"});
        const auto* inventory_value = decoder.member(value, "inventory", pointer);
        auto inventory = inventory_value ? decode_inventory_ref(decoder, *inventory_value,
                                                                pointer_child(pointer, "inventory"))
                                         : std::nullopt;
        return inventory
                   ? std::optional<InteractableLocation>(InventoryLocation{std::move(*inventory)})
                   : std::nullopt;
    }
    if (*kind == "unplaced") {
        decoder.object(value, pointer, {"kind"});
        return InteractableLocation{UnplacedLocation{}};
    }
    if (*kind == "room") {
        decoder.object(value, pointer, {"kind", "room"});
        const auto* room_value = decoder.member(value, "room", pointer);
        auto room = room_value ? decode_reference<RoomId>(decoder, *room_value,
                                                          pointer_child(pointer, "room"), "room")
                               : std::nullopt;
        return room ? std::optional<InteractableLocation>(RoomLocation{*room}) : std::nullopt;
    }
    decoder.object(value, pointer, {"kind"});
    decoder.error(k_code_variant, "Unknown interactable location variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<LayoutSource> decode_layout_source(Decoder& decoder, const jsoncons::json& value,
                                                 std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected a layout source object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "inline") {
        decoder.object(value, pointer, {"kind", "text"});
        const auto* text_value = decoder.member(value, "text", pointer);
        auto text =
            text_value ? decoder.string(*text_value, pointer_child(pointer, "text")) : std::nullopt;
        return text ? std::optional<LayoutSource>(InlineLayoutSource{std::move(*text)})
                    : std::nullopt;
    }
    if (*kind == "asset") {
        decoder.object(value, pointer, {"asset", "kind"});
        const auto* asset_value = decoder.member(value, "asset", pointer);
        auto asset = asset_value
                         ? decode_reference<AssetId>(decoder, *asset_value,
                                                     pointer_child(pointer, "asset"), "asset")
                         : std::nullopt;
        return asset ? std::optional<LayoutSource>(AssetLayoutSource{std::move(*asset)})
                     : std::nullopt;
    }
    decoder.object(value, pointer, {"kind"});
    decoder.error(k_code_variant, "Unknown layout source variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<ScriptSource> decode_script_source(Decoder& decoder, const jsoncons::json& value,
                                                 std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected a script source object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "inline-lua") {
        decoder.object(value, pointer, {"kind", "source"});
        const auto* source_value = decoder.member(value, "source", pointer);
        auto source = source_value ? decoder.string(*source_value, pointer_child(pointer, "source"))
                                   : std::nullopt;
        return source ? std::optional<ScriptSource>(InlineLuaSource{std::move(*source)})
                      : std::nullopt;
    }
    if (*kind == "project-file") {
        decoder.object(value, pointer, {"kind", "path"});
        const auto* path_value = decoder.member(value, "path", pointer);
        auto path =
            path_value ? decoder.string(*path_value, pointer_child(pointer, "path")) : std::nullopt;
        return path ? std::optional<ScriptSource>(ProjectFileScriptSource{std::move(*path)})
                    : std::nullopt;
    }
    decoder.object(value, pointer, {"kind"});
    decoder.error(k_code_variant, "Unknown script source variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

namespace {
std::optional<StageNodeAddress> decode_binding_address(Decoder& d, const jsoncons::json& value,
                                                       const std::string& path)
{
    if (!d.object(value, path, {"compositionInstances", "terminal"}))
        return std::nullopt;
    const auto* instances = d.member(value, "compositionInstances", path);
    const auto* terminal = d.member(value, "terminal", path);
    if (!instances || !terminal)
        return std::nullopt;
    const auto node_path = [&](const jsoncons::json& item, const std::string& p) {
        return d.array<StageNodeId>(item, p, [&](const auto& segment, const auto& sp) {
            return d.id<StageNodeId>(segment, sp);
        });
    };
    auto instance_paths =
        d.array<StageNodePath>(*instances, pointer_child(path, "compositionInstances"), node_path);
    auto terminal_path = node_path(*terminal, pointer_child(path, "terminal"));
    if (!instance_paths || !terminal_path)
        return std::nullopt;
    StageNodeAddress address{std::move(*instance_paths), std::move(*terminal_path)};
    if (!valid_stage_node_address(address)) {
        d.error(k_code_type, "Invalid Stage Node target address.", path);
        return std::nullopt;
    }
    return address;
}

std::optional<CharacterPresentationAudioSpatialBinding>
decode_binding_actor(Decoder& d, const jsoncons::json& value, const std::string& path)
{
    const auto* kind_value = value.is_object() ? d.member(value, "kind", path) : nullptr;
    auto kind = kind_value ? d.string(*kind_value, pointer_child(path, "kind")) : std::nullopt;
    if (!kind) {
        if (!value.is_object())
            d.error(k_code_type, "Expected an actor presentation key object.", path);
        return std::nullopt;
    }
    if (*kind == "character") {
        if (!d.object(value, path, {"character", "kind"}))
            return std::nullopt;
        const auto* item = d.member(value, "character", path);
        auto character = item ? decode_reference<CharacterId>(
                                    d, *item, pointer_child(path, "character"), "character")
                              : std::nullopt;
        return character ? std::optional{CharacterPresentationAudioSpatialBinding{
                               CharacterActorKey{std::move(*character)}}}
                         : std::nullopt;
    }
    if (*kind == "room-cast") {
        if (!d.object(value, path, {"entryId", "kind", "room", "slotId"}))
            return std::nullopt;
        const auto* room_value = d.member(value, "room", path);
        const auto* entry_value = d.member(value, "entryId", path);
        auto room = room_value ? decode_reference<RoomId>(d, *room_value,
                                                          pointer_child(path, "room"), "room")
                               : std::nullopt;
        auto entry = entry_value
                         ? d.id<StageCastEntryId>(*entry_value, pointer_child(path, "entryId"))
                         : std::nullopt;
        const auto* slot_value = d.member(value, "slotId", path);
        auto slot = slot_value ? d.id<StageMountSlotId>(*slot_value, pointer_child(path, "slotId"))
                               : std::nullopt;
        return room && slot && entry
                   ? std::optional{CharacterPresentationAudioSpatialBinding{
                         RoomCastActor{std::move(*room), std::move(*slot), std::move(*entry)}}}
                   : std::nullopt;
    }
    if (*kind == "dialogue-slot") {
        if (!d.object(value, path, {"kind", "slotId"}))
            return std::nullopt;
        const auto* item = d.member(value, "slotId", path);
        auto slot =
            item ? d.id<DialogueStageSlotId>(*item, pointer_child(path, "slotId")) : std::nullopt;
        return slot ? std::optional{CharacterPresentationAudioSpatialBinding{
                          DialogueSlotActor{std::move(*slot)}}}
                    : std::nullopt;
    }
    if (*kind == "scoped") {
        if (!d.object(value, path, {"instanceId", "kind"}))
            return std::nullopt;
        const auto* item = d.member(value, "instanceId", path);
        auto instance =
            item ? d.id<StrongId<ScopedActorInstanceTag>>(*item, pointer_child(path, "instanceId"))
                 : std::nullopt;
        return instance ? std::optional{CharacterPresentationAudioSpatialBinding{
                              ScopedActorKey{std::move(*instance)}}}
                        : std::nullopt;
    }
    d.error(k_code_enum, "Unknown actor presentation key kind '" + *kind + "'.",
            pointer_child(path, "kind"));
    return std::nullopt;
}

std::optional<AudioSpatialTarget> decode_binding_target(Decoder& d, const jsoncons::json& value,
                                                        const std::string& path)
{
    const auto* kind_value = d.member(value, "kind", path);
    auto kind = kind_value ? d.string(*kind_value, pointer_child(path, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "scene-actor") {
        if (!d.object(value, path, {"attenuation", "cone", "kind", "mode", "sampling", "slotId"}))
            return std::nullopt;
        const auto* item = d.member(value, "slotId", path);
        auto slot = item ? d.id<ActorSlotId>(*item, pointer_child(path, "slotId")) : std::nullopt;
        return slot ? std::optional<AudioSpatialTarget>{SceneActorAudioSpatialBinding{
                          std::move(*slot)}}
                    : std::nullopt;
    }
    if (*kind == "room-anchor") {
        if (!d.object(value, path,
                      {"anchorId", "attenuation", "cone", "kind", "mode", "room", "sampling"}))
            return std::nullopt;
        const auto* room_value = d.member(value, "room", path);
        const auto* anchor_value = d.member(value, "anchorId", path);
        auto room = room_value ? decode_reference<RoomId>(d, *room_value,
                                                          pointer_child(path, "room"), "room")
                               : std::nullopt;
        auto anchor = anchor_value
                          ? d.id<RoomAnchorId>(*anchor_value, pointer_child(path, "anchorId"))
                          : std::nullopt;
        return room && anchor ? std::optional<AudioSpatialTarget>{RoomAnchorAudioSpatialBinding{
                                    std::move(*room), std::move(*anchor)}}
                              : std::nullopt;
    }
    if (*kind == "stage-node") {
        if (!d.object(value, path,
                      {"address", "attenuation", "cone", "kind", "mode", "owner", "room",
                       "sampling", "slotId"}))
            return std::nullopt;
        std::optional<AudioSpatialNodeOwner> owner;
        if (const auto* item = json_access::member(value, "owner")) {
            owner = d.enumeration<AudioSpatialNodeOwner>(
                *item, pointer_child(path, "owner"),
                {{"invocation", AudioSpatialNodeOwner::Invocation},
                 {"runtime-session", AudioSpatialNodeOwner::RuntimeSession},
                 {"active-room", AudioSpatialNodeOwner::ActiveRoom},
                 {"room", AudioSpatialNodeOwner::Room}});
            if (!owner)
                return std::nullopt;
        }
        const auto* room_value = json_access::member(value, "room");
        if ((room_value != nullptr) != (owner == AudioSpatialNodeOwner::Room)) {
            d.error(k_code_variant, "A Stage Node binding names a Room exactly when owner is room.",
                    pointer_child(path, "room"));
            return std::nullopt;
        }
        std::optional<RoomId> room;
        if (room_value) {
            room = decode_reference<RoomId>(d, *room_value, pointer_child(path, "room"), "room");
            if (!room)
                return std::nullopt;
        }
        const auto* slot_value = d.member(value, "slotId", path);
        const auto* address_value = d.member(value, "address", path);
        auto slot = slot_value ? d.id<StageMountSlotId>(*slot_value, pointer_child(path, "slotId"))
                               : std::nullopt;
        auto address = address_value ? decode_binding_address(d, *address_value,
                                                              pointer_child(path, "address"))
                                     : std::nullopt;
        return slot && address ? std::optional<AudioSpatialTarget>{StageNodeAudioSpatialBinding{
                                     owner, std::move(room), std::move(*slot), std::move(*address)}}
                               : std::nullopt;
    }
    if (*kind == "character-presentation") {
        if (!d.object(value, path, {"actor", "attenuation", "cone", "kind", "mode", "sampling"}))
            return std::nullopt;
        const auto* item = d.member(value, "actor", path);
        auto actor =
            item ? decode_binding_actor(d, *item, pointer_child(path, "actor")) : std::nullopt;
        return actor ? std::optional<AudioSpatialTarget>{std::move(*actor)} : std::nullopt;
    }
    d.error(k_code_enum, "Unknown audio Spatial Binding kind '" + *kind + "'.",
            pointer_child(path, "kind"));
    return std::nullopt;
}

bool decode_binding_number(Decoder& d, const jsoncons::json& value, const std::string& path,
                           std::string_view name, float& target)
{
    const auto* item = json_access::member(value, name);
    if (!item)
        return true;
    const auto number = d.finite_number(*item, pointer_child(path, name));
    if (number)
        target = static_cast<float>(*number);
    return number.has_value();
}
} // namespace

bool decode_acoustic_settings(Decoder& d, const jsoncons::json& value, const std::string& path,
                              std::optional<AcousticMode>& mode,
                              std::optional<AcousticAttenuation>& attenuation,
                              std::optional<AcousticCone>& result_cone)
{
    if (const auto* item = json_access::member(value, "mode")) {
        mode = d.enumeration<AcousticMode>(
            *item, pointer_child(path, "mode"),
            {{"pan", AcousticMode::Pan}, {"spatial", AcousticMode::Spatial}});
        if (!mode)
            return false;
    }
    if (const auto* item = json_access::member(value, "attenuation")) {
        const auto p = pointer_child(path, "attenuation");
        AcousticAttenuation a;
        if (!d.object(*item, p,
                      {"maxDistance", "minDistance", "model", "rolloff", "silenceDistance"}))
            return false;
        if (const auto* model = json_access::member(*item, "model")) {
            const auto parsed =
                d.enumeration<AcousticFalloff>(*model, pointer_child(p, "model"),
                                               {{"inverse", AcousticFalloff::Inverse},
                                                {"linear", AcousticFalloff::Linear},
                                                {"exponential", AcousticFalloff::Exponential}});
            if (!parsed)
                return false;
            a.model = *parsed;
        }
        float silence = 0;
        if (!decode_binding_number(d, *item, p, "minDistance", a.min_distance) ||
            !decode_binding_number(d, *item, p, "maxDistance", a.max_distance) ||
            !decode_binding_number(d, *item, p, "rolloff", a.rolloff) ||
            !decode_binding_number(d, *item, p, "silenceDistance", silence))
            return false;
        if (json_access::member(*item, "silenceDistance"))
            a.silence_distance = silence;
        attenuation = a;
    }
    if (const auto* item = json_access::member(value, "cone")) {
        const auto p = pointer_child(path, "cone");
        AcousticCone cone;
        if (!d.object(*item, p, {"innerDegrees", "outerDegrees", "outerGain"}) ||
            !decode_binding_number(d, *item, p, "innerDegrees", cone.inner_degrees) ||
            !decode_binding_number(d, *item, p, "outerDegrees", cone.outer_degrees) ||
            !decode_binding_number(d, *item, p, "outerGain", cone.outer_gain))
            return false;
        result_cone = cone;
    }
    return true;
}

std::optional<AudioSpatialBinding>
decode_audio_spatial_binding(Decoder& d, const jsoncons::json& value, const std::string& path)
{
    if (!value.is_object()) {
        d.error(k_code_type, "Expected an Audio Spatial Binding object.", path);
        return std::nullopt;
    }
    auto target = decode_binding_target(d, value, path);
    if (!target)
        return std::nullopt;
    AudioSpatialBinding result{std::move(*target)};
    if (const auto* item = json_access::member(value, "sampling")) {
        result.sampling = d.enumeration<AudioSpatialSampling>(
            *item, pointer_child(path, "sampling"),
            {{"snapshot", AudioSpatialSampling::Snapshot}, {"track", AudioSpatialSampling::Track}});
        if (!result.sampling)
            return std::nullopt;
    }
    if (!decode_acoustic_settings(d, value, path, result.mode, result.attenuation, result.cone))
        return std::nullopt;
    return result;
}

std::optional<MotionTrackRef> decode_motion_track_ref(Decoder& decoder, const jsoncons::json& value,
                                                      const std::string& path)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected a Motion Track reference object.", path);
        return std::nullopt;
    }
    if (!decoder.object(value, path, {"id", "kind"}))
        return std::nullopt;
    const auto* kind_value = decoder.member(value, "kind", path);
    const auto* id_value = decoder.member(value, "id", path);
    auto kind =
        kind_value
            ? decoder.enumeration<MotionTrackRefKind>(
                  *kind_value, pointer_child(path, "kind"),
                  {{"record", MotionTrackRefKind::Record}, {"inline", MotionTrackRefKind::Inline}})
            : std::nullopt;
    auto id =
        id_value ? decoder.id<MotionTrackId>(*id_value, pointer_child(path, "id")) : std::nullopt;
    if (!kind || !id)
        return std::nullopt;
    return MotionTrackRef{*kind, std::move(*id)};
}

} // namespace noveltea::core::compiled::wire::detail
