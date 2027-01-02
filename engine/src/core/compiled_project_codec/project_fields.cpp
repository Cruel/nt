#include "internal.hpp"
#include "noveltea/core/prepared_model_paths.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "../audio_loop_codec.hpp"
#include "../motion_policy_codec.hpp"

namespace noveltea::core::compiled::wire::detail {
namespace {

std::optional<MessagePattern> decode_message_pattern(Decoder& decoder, const jsoncons::json& value,
                                                     std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"nodes", "root"}))
        return std::nullopt;
    const auto* root_value = decoder.member(value, "root", pointer);
    const auto* nodes_value = decoder.member(value, "nodes", pointer);
    auto root = root_value ? decoder.unsigned_integer<std::uint32_t>(*root_value,
                                                                     pointer_child(pointer, "root"))
                           : std::nullopt;
    auto nodes =
        nodes_value
            ? decoder.array<MessagePatternNode>(
                  *nodes_value, pointer_child(pointer, "nodes"),
                  [&](const jsoncons::json& node,
                      const std::string& node_pointer) -> std::optional<MessagePatternNode> {
                      const auto* kind_value = decoder.member(node, "kind", node_pointer);
                      auto kind = kind_value ? decoder.string(*kind_value,
                                                              pointer_child(node_pointer, "kind"))
                                             : std::nullopt;
                      if (!kind)
                          return std::nullopt;
                      if (*kind == "text") {
                          if (!decoder.object(node, node_pointer, {"kind", "text"}))
                              return std::nullopt;
                          const auto* text_value = decoder.member(node, "text", node_pointer);
                          auto text =
                              text_value
                                  ? decoder.string(*text_value, pointer_child(node_pointer, "text"))
                                  : std::nullopt;
                          if (!text)
                              return std::nullopt;
                          return MessagePatternNode{
                              MessagePatternNodeKind::Text, std::move(*text), {}, {}};
                      }
                      if (*kind != "plural" && *kind != "select") {
                          decoder.error(k_code_variant,
                                        "Unknown Message pattern node kind '" + *kind + "'.",
                                        pointer_child(node_pointer, "kind"));
                          return std::nullopt;
                      }
                      if (!decoder.object(node, node_pointer, {"argument", "cases", "kind"}))
                          return std::nullopt;
                      const auto* argument_value = decoder.member(node, "argument", node_pointer);
                      const auto* cases_value = decoder.member(node, "cases", node_pointer);
                      auto argument =
                          argument_value
                              ? decoder.string(*argument_value,
                                               pointer_child(node_pointer, "argument"), false, true)
                              : std::nullopt;
                      auto cases =
                          cases_value
                              ? decoder.array<MessagePatternCase>(
                                    *cases_value, pointer_child(node_pointer, "cases"),
                                    [&](const jsoncons::json& item, const std::string& item_pointer)
                                        -> std::optional<MessagePatternCase> {
                                        if (!decoder.object(item, item_pointer, {"key", "node"}))
                                            return std::nullopt;
                                        const auto* key_value =
                                            decoder.member(item, "key", item_pointer);
                                        const auto* child_value =
                                            decoder.member(item, "node", item_pointer);
                                        auto key =
                                            key_value
                                                ? decoder.string(*key_value,
                                                                 pointer_child(item_pointer, "key"),
                                                                 false, true)
                                                : std::nullopt;
                                        auto child = child_value
                                                         ? decoder.unsigned_integer<std::uint32_t>(
                                                               *child_value,
                                                               pointer_child(item_pointer, "node"))
                                                         : std::nullopt;
                                        if (!key || !child)
                                            return std::nullopt;
                                        return MessagePatternCase{std::move(*key), *child};
                                    })
                              : std::nullopt;
                      if (!argument || !cases)
                          return std::nullopt;
                      return MessagePatternNode{*kind == "plural" ? MessagePatternNodeKind::Plural
                                                                  : MessagePatternNodeKind::Select,
                                                {},
                                                std::move(*argument),
                                                std::move(*cases)};
                  })
            : std::nullopt;
    if (!root || !nodes)
        return std::nullopt;
    return MessagePattern{*root, std::move(*nodes)};
}

std::optional<PropertyValueType> decode_value_type(Decoder& decoder, const jsoncons::json& value,
                                                   const jsoncons::json& enum_values,
                                                   std::string_view pointer,
                                                   std::vector<std::string>& decoded_enum_values)
{
    auto values = decoder.array<std::string>(
        enum_values, pointer_child(pointer, "enumValues"),
        [&](const jsoncons::json& item, const std::string& item_pointer) {
            return decoder.string(item, item_pointer, true);
        });
    auto type = decoder.string(value, pointer_child(pointer, "type"));
    if (!values || !type)
        return std::nullopt;
    decoded_enum_values = std::move(*values);
    if (*type == "boolean")
        return PropertyValueType{BooleanPropertyType{}};
    if (*type == "integer")
        return PropertyValueType{IntegerPropertyType{}};
    if (*type == "number")
        return PropertyValueType{NumberPropertyType{}};
    if (*type == "string")
        return PropertyValueType{StringPropertyType{}};
    if (*type == "message")
        return PropertyValueType{MessagePropertyType{}};
    if (*type == "enum")
        return PropertyValueType{EnumPropertyType{decoded_enum_values}};
    decoder.error(k_code_enum, "Unknown scalar declaration type '" + *type + "'.",
                  pointer_child(pointer, "type"));
    return std::nullopt;
}

std::optional<PluralOperand> decode_plural_operand(Decoder& decoder, const jsoncons::json& value,
                                                   std::string_view pointer)
{
    auto operand = decoder.string(value, pointer, false, true);
    if (!operand)
        return std::nullopt;
    if (*operand == "n")
        return PluralOperand::N;
    if (*operand == "i")
        return PluralOperand::I;
    if (*operand == "v")
        return PluralOperand::V;
    if (*operand == "w")
        return PluralOperand::W;
    if (*operand == "f")
        return PluralOperand::F;
    if (*operand == "t")
        return PluralOperand::T;
    if (*operand == "e")
        return PluralOperand::E;
    decoder.error(k_code_enum, "Unknown plural operand '" + *operand + "'.", std::string(pointer));
    return std::nullopt;
}

std::optional<PluralRange> decode_plural_range(Decoder& decoder, const jsoncons::json& value,
                                               std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"maximum", "minimum"}))
        return std::nullopt;
    const auto* minimum_value = decoder.member(value, "minimum", pointer);
    const auto* maximum_value = decoder.member(value, "maximum", pointer);
    auto minimum = minimum_value
                       ? decoder.finite_number(*minimum_value, pointer_child(pointer, "minimum"))
                       : std::nullopt;
    auto maximum = maximum_value
                       ? decoder.finite_number(*maximum_value, pointer_child(pointer, "maximum"))
                       : std::nullopt;
    return minimum && maximum ? std::optional<PluralRange>{PluralRange{*minimum, *maximum}}
                              : std::nullopt;
}

std::optional<PluralRelation> decode_plural_relation(Decoder& decoder, const jsoncons::json& value,
                                                     std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"modulo", "negated", "operand", "ranges"}))
        return std::nullopt;
    const auto* operand_value = decoder.member(value, "operand", pointer);
    const auto* modulo_value = decoder.member(value, "modulo", pointer);
    const auto* negated_value = decoder.member(value, "negated", pointer);
    const auto* ranges_value = decoder.member(value, "ranges", pointer);
    auto operand = operand_value ? decode_plural_operand(decoder, *operand_value,
                                                         pointer_child(pointer, "operand"))
                                 : std::nullopt;
    std::optional<std::uint64_t> modulo;
    bool modulo_ok = modulo_value != nullptr;
    if (modulo_value && !modulo_value->is_null()) {
        modulo = decoder.unsigned_integer<std::uint64_t>(*modulo_value,
                                                         pointer_child(pointer, "modulo"));
        modulo_ok = modulo.has_value();
    }
    auto negated = negated_value
                       ? decoder.boolean(*negated_value, pointer_child(pointer, "negated"))
                       : std::nullopt;
    auto ranges = ranges_value
                      ? decoder.array<PluralRange>(
                            *ranges_value, pointer_child(pointer, "ranges"),
                            [&](const jsoncons::json& range, const std::string& range_pointer) {
                                return decode_plural_range(decoder, range, range_pointer);
                            })
                      : std::nullopt;
    return operand && modulo_ok && negated && ranges
               ? std::optional<PluralRelation>{PluralRelation{*operand, std::move(modulo), *negated,
                                                              std::move(*ranges)}}
               : std::nullopt;
}

std::optional<PluralRule> decode_plural_rule(Decoder& decoder, const jsoncons::json& value,
                                             std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"alternatives", "category"}))
        return std::nullopt;
    const auto* category_value = decoder.member(value, "category", pointer);
    const auto* alternatives_value = decoder.member(value, "alternatives", pointer);
    auto category = category_value ? decoder.string(*category_value,
                                                    pointer_child(pointer, "category"), false, true)
                                   : std::nullopt;
    auto alternatives =
        alternatives_value
            ? decoder.array<std::vector<PluralRelation>>(
                  *alternatives_value, pointer_child(pointer, "alternatives"),
                  [&](const jsoncons::json& alternative, const std::string& alternative_pointer) {
                      return decoder.array<PluralRelation>(
                          alternative, alternative_pointer,
                          [&](const jsoncons::json& relation, const std::string& relation_pointer) {
                              return decode_plural_relation(decoder, relation, relation_pointer);
                          });
                  })
            : std::nullopt;
    return category && alternatives ? std::optional<PluralRule>{PluralRule{
                                          std::move(*category), std::move(*alternatives)}}
                                    : std::nullopt;
}

std::optional<LocalizedDialogueCuePlacement>
decode_localized_dialogue_cue_placement(Decoder& decoder, const jsoncons::json& value,
                                        std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"id", "position"}))
        return std::nullopt;
    const auto* cue_id_value = decoder.member(value, "id", pointer);
    const auto* position_value = decoder.member(value, "position", pointer);
    auto cue_id = cue_id_value
                      ? decoder.id<DialogueCueId>(*cue_id_value, pointer_child(pointer, "id"))
                      : std::nullopt;
    auto position = position_value
                        ? decode_dialogue_cue_position(decoder, *position_value,
                                                       pointer_child(pointer, "position"))
                        : std::nullopt;
    return cue_id && position ? std::optional{LocalizedDialogueCuePlacement{*cue_id, *position}}
                              : std::nullopt;
}

} // namespace

std::optional<ProjectIdentity>
decode_project_identity(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"author", "description", "id", "name", "version"}))
        return std::nullopt;
    const auto* id_value = decoder.member(value, "id", pointer);
    const auto* name_value = decoder.member(value, "name", pointer);
    const auto* version_value = decoder.member(value, "version", pointer);
    const auto* author_value = decoder.member(value, "author", pointer);
    const auto* description_value = decoder.member(value, "description", pointer);
    auto id =
        id_value ? decoder.id<ProjectId>(*id_value, pointer_child(pointer, "id")) : std::nullopt;
    auto name =
        name_value ? decoder.string(*name_value, pointer_child(pointer, "name")) : std::nullopt;
    auto version = version_value ? decoder.string(*version_value, pointer_child(pointer, "version"))
                                 : std::nullopt;
    auto author = author_value ? decoder.string(*author_value, pointer_child(pointer, "author"))
                               : std::nullopt;
    auto description = description_value ? decoder.string(*description_value,
                                                          pointer_child(pointer, "description"))
                                         : std::nullopt;
    if (!id || !name || !version || !author || !description)
        return std::nullopt;
    return ProjectIdentity{std::move(*id), std::move(*name), std::move(*version),
                           std::move(*author), std::move(*description)};
}

std::optional<Entrypoint> decode_entrypoint(Decoder& decoder, const jsoncons::json& value,
                                            std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected an entrypoint object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "room") {
        decoder.object(value, pointer, {"kind", "room"});
        const auto* room_value = decoder.member(value, "room", pointer);
        auto room = room_value ? decode_reference<RoomId>(decoder, *room_value,
                                                          pointer_child(pointer, "room"), "room")
                               : std::nullopt;
        return room ? std::optional<Entrypoint>(std::move(*room)) : std::nullopt;
    }
    if (*kind == "scene") {
        decoder.object(value, pointer, {"kind", "scene"});
        const auto* scene_value = decoder.member(value, "scene", pointer);
        auto scene = scene_value
                         ? decode_reference<SceneId>(decoder, *scene_value,
                                                     pointer_child(pointer, "scene"), "scene")
                         : std::nullopt;
        return scene ? std::optional<Entrypoint>(std::move(*scene)) : std::nullopt;
    }
    if (*kind == "dialogue") {
        decoder.object(value, pointer, {"dialogue", "kind"});
        const auto* dialogue_value = decoder.member(value, "dialogue", pointer);
        auto dialogue =
            dialogue_value
                ? decode_reference<DialogueId>(decoder, *dialogue_value,
                                               pointer_child(pointer, "dialogue"), "dialogue")
                : std::nullopt;
        return dialogue ? std::optional<Entrypoint>(std::move(*dialogue)) : std::nullopt;
    }
    decoder.object(value, pointer, {"kind"});
    decoder.error(k_code_variant, "Unknown entrypoint variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<Localization> decode_localization(Decoder& decoder, const jsoncons::json& value,
                                                std::string_view pointer)
{
    if (!decoder.object(value, pointer,
                        {"audioLocales", "catalogs", "defaultLocale", "locales", "sourceLocale"}))
        return std::nullopt;
    const auto* source_value = decoder.member(value, "sourceLocale", pointer);
    const auto* default_value = decoder.member(value, "defaultLocale", pointer);
    const auto* locales_value = decoder.member(value, "locales", pointer);
    const auto* catalogs_value = decoder.member(value, "catalogs", pointer);
    auto source_locale =
        source_value
            ? decoder.string(*source_value, pointer_child(pointer, "sourceLocale"), false, true)
            : std::nullopt;
    auto default_locale =
        default_value
            ? decoder.string(*default_value, pointer_child(pointer, "defaultLocale"), false, true)
            : std::nullopt;
    auto locales =
        locales_value
            ? decoder.array<LocaleDefinition>(
                  *locales_value, pointer_child(pointer, "locales"),
                  [&](const jsoncons::json& item,
                      const std::string& item_pointer) -> std::optional<LocaleDefinition> {
                      if (!decoder.object(item, item_pointer,
                                          {"catalogPath", "displayName", "fontStack", "locale",
                                           "nativeName", "numberFormat", "parentLocale",
                                           "pluralCategories", "pluralRules", "rightToLeft",
                                           "supported"}))
                          return std::nullopt;
                      const auto* locale_value = decoder.member(item, "locale", item_pointer);
                      const auto* parent_value = decoder.member(item, "parentLocale", item_pointer);
                      const auto* supported_value = decoder.member(item, "supported", item_pointer);
                      const auto* native_name_value =
                          decoder.member(item, "nativeName", item_pointer);
                      const auto* display_name_value =
                          decoder.member(item, "displayName", item_pointer);
                      const auto* right_to_left_value =
                          decoder.member(item, "rightToLeft", item_pointer);
                      const auto* font_stack_value =
                          decoder.member(item, "fontStack", item_pointer);
                      const auto* plural_categories_value =
                          decoder.member(item, "pluralCategories", item_pointer);
                      const auto* plural_rules_value =
                          decoder.member(item, "pluralRules", item_pointer);
                      const auto* number_format_value =
                          decoder.member(item, "numberFormat", item_pointer);
                      const auto* catalog_path_value =
                          json_access::member(item, "catalogPath")
                              ? decoder.member(item, "catalogPath", item_pointer)
                              : nullptr;
                      auto locale =
                          locale_value
                              ? decoder.string(*locale_value, pointer_child(item_pointer, "locale"),
                                               false, true)
                              : std::nullopt;
                      std::optional<std::string> parent;
                      bool parent_ok = parent_value != nullptr;
                      if (parent_value && !parent_value->is_null()) {
                          parent = decoder.string(*parent_value,
                                                  pointer_child(item_pointer, "parentLocale"),
                                                  false, true);
                          parent_ok = parent.has_value();
                      }
                      auto supported =
                          supported_value
                              ? decoder.boolean(*supported_value,
                                                pointer_child(item_pointer, "supported"))
                              : std::nullopt;
                      auto native_name =
                          native_name_value
                              ? decoder.string(*native_name_value,
                                               pointer_child(item_pointer, "nativeName"), false,
                                               true)
                              : std::nullopt;
                      auto display_name =
                          display_name_value
                              ? decoder.string(*display_name_value,
                                               pointer_child(item_pointer, "displayName"), false,
                                               true)
                              : std::nullopt;
                      auto right_to_left =
                          right_to_left_value
                              ? decoder.boolean(*right_to_left_value,
                                                pointer_child(item_pointer, "rightToLeft"))
                              : std::nullopt;
                      auto font_stack =
                          font_stack_value
                              ? decoder.array<FontFamilyId>(
                                    *font_stack_value, pointer_child(item_pointer, "fontStack"),
                                    [&](const jsoncons::json& reference,
                                        const std::string& reference_pointer) {
                                        return decoder.id<FontFamilyId>(reference,
                                                                        reference_pointer);
                                    })
                              : std::nullopt;
                      auto plural_categories =
                          plural_categories_value
                              ? decoder.array<std::string>(
                                    *plural_categories_value,
                                    pointer_child(item_pointer, "pluralCategories"),
                                    [&](const jsoncons::json& category,
                                        const std::string& category_pointer) {
                                        return decoder.string(category, category_pointer, false,
                                                              true);
                                    })
                              : std::nullopt;
                      auto plural_rules =
                          plural_rules_value
                              ? decoder.array<PluralRule>(
                                    *plural_rules_value, pointer_child(item_pointer, "pluralRules"),
                                    [&](const jsoncons::json& rule,
                                        const std::string& rule_pointer) {
                                        return decode_plural_rule(decoder, rule, rule_pointer);
                                    })
                              : std::nullopt;
                      std::optional<LocaleNumberFormat> number_format;
                      if (number_format_value &&
                          decoder.object(*number_format_value,
                                         pointer_child(item_pointer, "numberFormat"),
                                         {"decimalSeparator", "digits", "groupSeparator",
                                          "primaryGroupSize", "secondaryGroupSize"})) {
                          const auto number_pointer = pointer_child(item_pointer, "numberFormat");
                          const auto* decimal_value = decoder.member(
                              *number_format_value, "decimalSeparator", number_pointer);
                          const auto* group_value = decoder.member(
                              *number_format_value, "groupSeparator", number_pointer);
                          const auto* primary_value = decoder.member(
                              *number_format_value, "primaryGroupSize", number_pointer);
                          const auto* secondary_value = decoder.member(
                              *number_format_value, "secondaryGroupSize", number_pointer);
                          const auto* digits_value =
                              decoder.member(*number_format_value, "digits", number_pointer);
                          auto decimal = decimal_value
                                             ? decoder.string(*decimal_value,
                                                              pointer_child(number_pointer,
                                                                            "decimalSeparator"),
                                                              false, true)
                                             : std::nullopt;
                          auto group =
                              group_value
                                  ? decoder.string(*group_value,
                                                   pointer_child(number_pointer, "groupSeparator"))
                                  : std::nullopt;
                          auto primary =
                              primary_value ? decoder.unsigned_integer<std::uint8_t>(
                                                  *primary_value,
                                                  pointer_child(number_pointer, "primaryGroupSize"))
                                            : std::nullopt;
                          auto secondary =
                              secondary_value
                                  ? decoder.unsigned_integer<std::uint8_t>(
                                        *secondary_value,
                                        pointer_child(number_pointer, "secondaryGroupSize"))
                                  : std::nullopt;
                          auto digits =
                              digits_value
                                  ? decoder.array<std::string>(
                                        *digits_value, pointer_child(number_pointer, "digits"),
                                        [&](const jsoncons::json& digit,
                                            const std::string& digit_pointer) {
                                            return decoder.string(digit, digit_pointer, false,
                                                                  true);
                                        })
                                  : std::nullopt;
                          if (decimal && group && primary && secondary && digits &&
                              digits->size() == 10) {
                              LocaleNumberFormat decoded_format;
                              decoded_format.decimal_separator = std::move(*decimal);
                              decoded_format.group_separator = std::move(*group);
                              decoded_format.primary_group_size = *primary;
                              decoded_format.secondary_group_size = *secondary;
                              std::move(digits->begin(), digits->end(),
                                        decoded_format.digits.begin());
                              number_format = std::move(decoded_format);
                          }
                      }
                      std::optional<std::string> catalog_path;
                      bool catalog_path_ok = true;
                      if (catalog_path_value) {
                          catalog_path = decoder.string(*catalog_path_value,
                                                        pointer_child(item_pointer, "catalogPath"),
                                                        false, true);
                          catalog_path_ok = catalog_path.has_value();
                      }
                      if (locale && parent_ok && supported && native_name && display_name &&
                          right_to_left && font_stack && plural_categories && plural_rules &&
                          number_format && catalog_path_ok)
                          return LocaleDefinition{std::move(*locale),
                                                  std::move(parent),
                                                  *supported,
                                                  std::move(*native_name),
                                                  std::move(*display_name),
                                                  *right_to_left,
                                                  std::move(*font_stack),
                                                  std::move(*plural_categories),
                                                  std::move(*plural_rules),
                                                  std::move(*number_format),
                                                  std::move(catalog_path)};
                      return std::nullopt;
                  })
            : std::nullopt;
    if (locales) {
        std::unordered_set<std::string> locale_ids;
        for (std::size_t index = 0; index < locales->size(); ++index) {
            if (!locale_ids.insert((*locales)[index].locale).second)
                decoder.error(k_code_duplicate, "Duplicate localization locale definition.",
                              pointer_child(pointer_index(pointer_child(pointer, "locales"), index),
                                            "locale"));
        }
    }

    auto catalogs =
        catalogs_value
            ? decoder.array<LocalizationCatalog>(
                  *catalogs_value, pointer_child(pointer, "catalogs"),
                  [&](const jsoncons::json& catalog,
                      const std::string& catalog_pointer) -> std::optional<LocalizationCatalog> {
                      if (!decoder.object(catalog, catalog_pointer, {"entries", "locale"}))
                          return std::nullopt;
                      const auto* locale_value = decoder.member(catalog, "locale", catalog_pointer);
                      const auto* entries_value =
                          decoder.member(catalog, "entries", catalog_pointer);
                      auto locale = locale_value
                                        ? decoder.string(*locale_value,
                                                         pointer_child(catalog_pointer, "locale"),
                                                         false, true)
                                        : std::nullopt;
                      auto entries =
                          entries_value
                              ? decoder.array<LocalizationEntry>(
                                    *entries_value, pointer_child(catalog_pointer, "entries"),
                                    [&](const jsoncons::json& entry,
                                        const std::string& entry_pointer)
                                        -> std::optional<LocalizationEntry> {
                                        if (!decoder.object(entry, entry_pointer,
                                                            {"arguments", "dialogueCues",
                                                             "messageId", "pattern", "value"}))
                                            return std::nullopt;
                                        const auto* id_value =
                                            decoder.member(entry, "messageId", entry_pointer);
                                        const auto* text_value =
                                            decoder.member(entry, "value", entry_pointer);
                                        const auto* arguments_value =
                                            json_access::member(entry, "arguments")
                                                ? decoder.member(entry, "arguments", entry_pointer)
                                                : nullptr;
                                        const auto* pattern_value =
                                            json_access::member(entry, "pattern")
                                                ? decoder.member(entry, "pattern", entry_pointer)
                                                : nullptr;
                                        const auto* dialogue_cues_value =
                                            json_access::member(entry, "dialogueCues")
                                                ? decoder.member(entry, "dialogueCues",
                                                                 entry_pointer)
                                                : nullptr;
                                        auto message_id =
                                            id_value ? decoder.unsigned_integer<MessageId>(
                                                           *id_value, pointer_child(entry_pointer,
                                                                                    "messageId"))
                                                     : std::nullopt;
                                        auto text = text_value
                                                        ? decoder.string(
                                                              *text_value,
                                                              pointer_child(entry_pointer, "value"))
                                                        : std::nullopt;
                                        std::optional<std::vector<MessageArgumentDefinition>>
                                            arguments{std::vector<MessageArgumentDefinition>{}};
                                        if (arguments_value) {
                                            arguments = decoder.array<MessageArgumentDefinition>(
                                                *arguments_value,
                                                pointer_child(entry_pointer, "arguments"),
                                                [&](const jsoncons::json& argument,
                                                    const std::string& argument_pointer)
                                                    -> std::optional<MessageArgumentDefinition> {
                                                    if (!decoder.object(argument, argument_pointer,
                                                                        {"name", "type"}))
                                                        return std::nullopt;
                                                    const auto* name_value = decoder.member(
                                                        argument, "name", argument_pointer);
                                                    const auto* type_value = decoder.member(
                                                        argument, "type", argument_pointer);
                                                    auto name =
                                                        name_value
                                                            ? decoder.string(
                                                                  *name_value,
                                                                  pointer_child(argument_pointer,
                                                                                "name"),
                                                                  false, true)
                                                            : std::nullopt;
                                                    auto type =
                                                        type_value
                                                            ? decoder.string(
                                                                  *type_value,
                                                                  pointer_child(argument_pointer,
                                                                                "type"),
                                                                  false, true)
                                                            : std::nullopt;
                                                    if (!name || !type)
                                                        return std::nullopt;
                                                    MessageArgumentType decoded_type;
                                                    if (*type == "printable")
                                                        decoded_type =
                                                            MessageArgumentType::Printable;
                                                    else if (*type == "string")
                                                        decoded_type = MessageArgumentType::String;
                                                    else if (*type == "number")
                                                        decoded_type = MessageArgumentType::Number;
                                                    else if (*type == "integer")
                                                        decoded_type = MessageArgumentType::Integer;
                                                    else if (*type == "plural-number")
                                                        decoded_type =
                                                            MessageArgumentType::PluralNumber;
                                                    else {
                                                        decoder.error(
                                                            k_code_variant,
                                                            "Unknown Message argument type '" +
                                                                *type + "'.",
                                                            pointer_child(argument_pointer,
                                                                          "type"));
                                                        return std::nullopt;
                                                    }
                                                    return MessageArgumentDefinition{
                                                        std::move(*name), decoded_type};
                                                });
                                        }
                                        std::optional<MessagePattern> pattern;
                                        if (pattern_value) {
                                            pattern = decode_message_pattern(
                                                decoder, *pattern_value,
                                                pointer_child(entry_pointer, "pattern"));
                                            if (!pattern)
                                                return std::nullopt;
                                        }
                                        std::optional<std::vector<LocalizedDialogueCuePlacement>>
                                            dialogue_cues{
                                                std::vector<LocalizedDialogueCuePlacement>{}};
                                        if (dialogue_cues_value) {
                                            dialogue_cues = decoder.array<
                                                LocalizedDialogueCuePlacement>(
                                                *dialogue_cues_value,
                                                pointer_child(entry_pointer, "dialogueCues"),
                                                [&](const jsoncons::json& placement,
                                                    const std::string& placement_pointer) {
                                                    return decode_localized_dialogue_cue_placement(
                                                        decoder, placement, placement_pointer);
                                                });
                                        }
                                        if (message_id && text && arguments && dialogue_cues)
                                            return LocalizationEntry{*message_id, std::move(*text),
                                                                     std::move(*arguments),
                                                                     std::move(pattern),
                                                                     std::move(*dialogue_cues)};
                                        return std::nullopt;
                                    })
                              : std::nullopt;
                      if (entries) {
                          std::unordered_set<MessageId> ids;
                          for (std::size_t index = 0; index < entries->size(); ++index) {
                              if (!ids.insert((*entries)[index].message_id).second)
                                  decoder.error(
                                      k_code_duplicate,
                                      "Duplicate Message ID in localization catalog.",
                                      pointer_child(
                                          pointer_index(pointer_child(catalog_pointer, "entries"),
                                                        index),
                                          "messageId"));
                          }
                      }
                      if (locale && entries)
                          return LocalizationCatalog{std::move(*locale), std::move(*entries)};
                      return std::nullopt;
                  })
            : std::nullopt;
    if (catalogs) {
        std::unordered_set<std::string> catalog_locales;
        for (std::size_t index = 0; index < catalogs->size(); ++index) {
            if (!catalog_locales.insert((*catalogs)[index].locale).second)
                decoder.error(
                    k_code_duplicate, "Duplicate localization catalog locale.",
                    pointer_child(pointer_index(pointer_child(pointer, "catalogs"), index),
                                  "locale"));
        }
    }
    if (!source_locale || !default_locale || !locales || !catalogs)
        return std::nullopt;
    std::vector<std::string> audio_locales;
    if (const auto* audio = json_access::member(value, "audioLocales")) {
        auto decoded = decoder.array<std::string>(
            *audio, pointer_child(pointer, "audioLocales"),
            [&](const jsoncons::json& item, const std::string& item_pointer) {
                return decoder.string(item, item_pointer, false, true);
            });
        if (!decoded)
            return std::nullopt;
        audio_locales = std::move(*decoded);
    }
    return Localization{std::move(*source_locale), std::move(*default_locale), std::move(*locales),
                        std::move(*catalogs), std::move(audio_locales)};
}

std::optional<LayoutStateShape> decode_layout_state_shape(Decoder& decoder,
                                                          const jsoncons::json& value,
                                                          std::string_view pointer, bool allow_any,
                                                          std::size_t max_depth, std::size_t depth);

std::optional<RuntimeSettings> decode_settings(Decoder& decoder, const jsoncons::json& value,
                                               std::string_view pointer)
{
    if (!decoder.object(value, pointer,
                        {"accessibility", "audio", "cursors", "display", "interaction", "inventory",
                         "roomNavigationTransition", "systemLayouts", "titleScreen",
                         "dialogueLineMetaShape", "rollback"}))
        return std::nullopt;
    const auto* accessibility_value = decoder.member(value, "accessibility", pointer);
    const auto* display_value = decoder.member(value, "display", pointer);
    const auto* audio_value = decoder.member(value, "audio", pointer);
    const auto* cursors_value = decoder.member(value, "cursors", pointer);
    const auto* interaction_value = decoder.member(value, "interaction", pointer);
    const auto* inventory_value = decoder.member(value, "inventory", pointer);
    const auto* layouts_value = decoder.member(value, "systemLayouts", pointer);
    const auto* title_value = decoder.member(value, "titleScreen", pointer);
    const auto* transition_value = decoder.member(value, "roomNavigationTransition", pointer);
    std::optional<DisplaySettings> display;
    if (display_value && decoder.object(*display_value, pointer_child(pointer, "display"),
                                        {"barColor", "referenceResolution", "worldRasterPolicy"})) {
        const auto display_pointer = pointer_child(pointer, "display");
        const auto* resolution_value =
            decoder.member(*display_value, "referenceResolution", display_pointer);
        const auto* bar_value = decoder.member(*display_value, "barColor", display_pointer);
        const auto* raster_value =
            decoder.member(*display_value, "worldRasterPolicy", display_pointer);
        std::optional<ReferenceResolution> resolution;
        if (resolution_value &&
            decoder.object(*resolution_value, pointer_child(display_pointer, "referenceResolution"),
                           {"height", "width"})) {
            const auto resolution_pointer = pointer_child(display_pointer, "referenceResolution");
            const auto* height_value =
                decoder.member(*resolution_value, "height", resolution_pointer);
            const auto* width_value =
                decoder.member(*resolution_value, "width", resolution_pointer);
            auto height =
                height_value ? decoder.unsigned_integer<std::uint32_t>(
                                   *height_value, pointer_child(resolution_pointer, "height"), true)
                             : std::nullopt;
            auto width = width_value
                             ? decoder.unsigned_integer<std::uint32_t>(
                                   *width_value, pointer_child(resolution_pointer, "width"), true)
                             : std::nullopt;
            if (height && *height > max_reference_resolution_dimension) {
                decoder.error("reference_resolution_out_of_range",
                              "Reference resolution dimensions must not exceed 10000.",
                              pointer_child(resolution_pointer, "height"));
                height.reset();
            }
            if (width && *width > max_reference_resolution_dimension) {
                decoder.error("reference_resolution_out_of_range",
                              "Reference resolution dimensions must not exceed 10000.",
                              pointer_child(resolution_pointer, "width"));
                width.reset();
            }
            if (height && width)
                resolution = ReferenceResolution{*width, *height};
        }
        auto bar = bar_value
                       ? decoder.string(*bar_value, pointer_child(display_pointer, "barColor"))
                       : std::nullopt;
        auto raster = raster_value
                          ? decoder.enumeration<WorldRasterPolicy>(
                                *raster_value, pointer_child(display_pointer, "worldRasterPolicy"),
                                {{"capped", WorldRasterPolicy::Capped},
                                 {"native", WorldRasterPolicy::Native}})
                          : std::nullopt;
        if (resolution && bar && raster)
            display = DisplaySettings{std::move(*resolution), std::move(*bar), *raster};
    }
    std::optional<AccessibilitySettings> accessibility;
    if (accessibility_value &&
        decoder.object(*accessibility_value, pointer_child(pointer, "accessibility"),
                       {"textScale", "uiScale"})) {
        const auto accessibility_pointer = pointer_child(pointer, "accessibility");
        const auto decode_policy =
            [&](std::string_view name) -> std::optional<AccessibilityScalePolicy> {
            const auto* policy_value =
                decoder.member(*accessibility_value, name, accessibility_pointer);
            const auto policy_pointer = pointer_child(accessibility_pointer, name);
            if (!policy_value ||
                !decoder.object(*policy_value, policy_pointer, {"enabled", "maximum", "minimum"}))
                return std::nullopt;
            const auto* enabled_value = decoder.member(*policy_value, "enabled", policy_pointer);
            const auto* minimum_value = decoder.member(*policy_value, "minimum", policy_pointer);
            const auto* maximum_value = decoder.member(*policy_value, "maximum", policy_pointer);
            auto enabled = enabled_value ? decoder.boolean(*enabled_value,
                                                           pointer_child(policy_pointer, "enabled"))
                                         : std::nullopt;
            auto minimum = minimum_value
                               ? decoder.finite_number(*minimum_value,
                                                       pointer_child(policy_pointer, "minimum"))
                               : std::nullopt;
            auto maximum = maximum_value
                               ? decoder.finite_number(*maximum_value,
                                                       pointer_child(policy_pointer, "maximum"))
                               : std::nullopt;
            if (!enabled || !minimum || !maximum)
                return std::nullopt;
            if (*minimum <= 0.0 || *maximum <= 0.0 || *minimum > *maximum ||
                (*enabled && (*minimum > 1.0 || *maximum < 1.0))) {
                decoder.error("invalid_accessibility_range",
                              "Accessibility scale ranges must be positive, ordered, and include "
                              "1.0 when enabled.",
                              policy_pointer);
                return std::nullopt;
            }
            return AccessibilityScalePolicy{*enabled, *minimum, *maximum};
        };
        auto ui_scale = decode_policy("uiScale");
        auto text_scale = decode_policy("textScale");
        if (ui_scale && text_scale)
            accessibility = AccessibilitySettings{*ui_scale, *text_scale};
    }
    std::optional<CursorSettings> cursors;
    if (cursors_value &&
        decoder.object(*cursors_value, pointer_child(pointer, "cursors"), {"defaults", "named"})) {
        const auto cursors_pointer = pointer_child(pointer, "cursors");
        const auto* defaults_value = decoder.member(*cursors_value, "defaults", cursors_pointer);
        const auto* named_value = decoder.member(*cursors_value, "named", cursors_pointer);
        const auto decode_cursor_target = [&](const jsoncons::json& target,
                                              const std::string& target_pointer,
                                              bool allow_inherit) -> std::optional<CursorTarget> {
            if (!target.is_object()) {
                decoder.error(k_code_type, "Cursor target must be an object.", target_pointer);
                return std::nullopt;
            }
            const auto* kind_value = decoder.member(target, "kind", target_pointer);
            auto kind = kind_value
                            ? decoder.string(*kind_value, pointer_child(target_pointer, "kind"))
                            : std::nullopt;
            if (!kind)
                return std::nullopt;
            if (*kind == "system") {
                if (!decoder.object(target, target_pointer, {"cursor", "kind"}))
                    return std::nullopt;
                const auto* cursor_value = decoder.member(target, "cursor", target_pointer);
                auto cursor = cursor_value
                                  ? decoder.enumeration<CursorSystemName>(
                                        *cursor_value, pointer_child(target_pointer, "cursor"),
                                        {{"default", CursorSystemName::Default},
                                         {"pointer", CursorSystemName::Pointer},
                                         {"text", CursorSystemName::Text},
                                         {"wait", CursorSystemName::Wait},
                                         {"progress", CursorSystemName::Progress},
                                         {"crosshair", CursorSystemName::Crosshair},
                                         {"move", CursorSystemName::Move},
                                         {"not-allowed", CursorSystemName::NotAllowed},
                                         {"ns-resize", CursorSystemName::NsResize},
                                         {"ew-resize", CursorSystemName::EwResize},
                                         {"nesw-resize", CursorSystemName::NeswResize},
                                         {"nwse-resize", CursorSystemName::NwseResize}})
                                  : std::nullopt;
                return cursor ? std::optional<CursorTarget>(
                                    CursorTarget{CursorTargetKind::System, *cursor, {}})
                              : std::nullopt;
            }
            if (*kind == "named") {
                if (!decoder.object(target, target_pointer, {"id", "kind"}))
                    return std::nullopt;
                const auto* id_value = decoder.member(target, "id", target_pointer);
                auto id_value_text =
                    id_value ? decoder.string(*id_value, pointer_child(target_pointer, "id"))
                             : std::nullopt;
                return id_value_text
                           ? std::optional<CursorTarget>(CursorTarget{CursorTargetKind::Named,
                                                                      CursorSystemName::Default,
                                                                      std::move(*id_value_text)})
                           : std::nullopt;
            }
            if (*kind == "none") {
                if (!decoder.object(target, target_pointer, {"kind"}))
                    return std::nullopt;
                return CursorTarget{CursorTargetKind::None, CursorSystemName::None, {}};
            }
            if (*kind == "inherit" && allow_inherit) {
                if (!decoder.object(target, target_pointer, {"kind", "semantic"}))
                    return std::nullopt;
                const auto* semantic_value = decoder.member(target, "semantic", target_pointer);
                auto semantic =
                    semantic_value
                        ? decoder.string(*semantic_value, pointer_child(target_pointer, "semantic"))
                        : std::nullopt;
                if (semantic && *semantic == "pointer")
                    return CursorTarget{
                        CursorTargetKind::InheritPointer, CursorSystemName::Pointer, {}};
            }
            decoder.error(k_code_enum, "Unknown cursor target kind.",
                          pointer_child(target_pointer, "kind"));
            return std::nullopt;
        };

        std::optional<CursorTarget> default_cursor;
        std::optional<CursorTarget> pointer_cursor;
        std::optional<CursorTarget> hotspot_cursor;
        if (defaults_value &&
            decoder.object(*defaults_value, pointer_child(cursors_pointer, "defaults"),
                           {"default", "hotspot", "pointer"})) {
            const auto defaults_pointer = pointer_child(cursors_pointer, "defaults");
            const auto* default_value =
                decoder.member(*defaults_value, "default", defaults_pointer);
            const auto* pointer_value =
                decoder.member(*defaults_value, "pointer", defaults_pointer);
            const auto* hotspot_value =
                decoder.member(*defaults_value, "hotspot", defaults_pointer);
            if (default_value)
                default_cursor = decode_cursor_target(
                    *default_value, pointer_child(defaults_pointer, "default"), false);
            if (pointer_value)
                pointer_cursor = decode_cursor_target(
                    *pointer_value, pointer_child(defaults_pointer, "pointer"), false);
            if (hotspot_value)
                hotspot_cursor = decode_cursor_target(
                    *hotspot_value, pointer_child(defaults_pointer, "hotspot"), true);
        }
        auto named =
            named_value
                ? decoder.array<NamedCursorDefinition>(
                      *named_value, pointer_child(cursors_pointer, "named"),
                      [&](const jsoncons::json& item,
                          const std::string& item_pointer) -> std::optional<NamedCursorDefinition> {
                          if (!decoder.object(item, item_pointer,
                                              {"hotspotX", "hotspotY", "id", "image"}))
                              return std::nullopt;
                          const auto* id_value = decoder.member(item, "id", item_pointer);
                          const auto* image_value = decoder.member(item, "image", item_pointer);
                          const auto* hotspot_x_value =
                              decoder.member(item, "hotspotX", item_pointer);
                          const auto* hotspot_y_value =
                              decoder.member(item, "hotspotY", item_pointer);
                          auto id_text =
                              id_value
                                  ? decoder.string(*id_value, pointer_child(item_pointer, "id"))
                                  : std::nullopt;
                          auto image = image_value
                                           ? decode_reference<AssetId>(
                                                 decoder, *image_value,
                                                 pointer_child(item_pointer, "image"), "asset")
                                           : std::nullopt;
                          auto hotspot_x =
                              hotspot_x_value
                                  ? decoder.unsigned_integer<std::uint32_t>(
                                        *hotspot_x_value, pointer_child(item_pointer, "hotspotX"))
                                  : std::nullopt;
                          auto hotspot_y =
                              hotspot_y_value
                                  ? decoder.unsigned_integer<std::uint32_t>(
                                        *hotspot_y_value, pointer_child(item_pointer, "hotspotY"))
                                  : std::nullopt;
                          return id_text && image && hotspot_x && hotspot_y
                                     ? std::optional<NamedCursorDefinition>(NamedCursorDefinition{
                                           std::move(*id_text), std::move(*image), *hotspot_x,
                                           *hotspot_y})
                                     : std::nullopt;
                      })
                : std::nullopt;
        if (default_cursor && pointer_cursor && hotspot_cursor && named)
            cursors = CursorSettings{std::move(*default_cursor), std::move(*pointer_cursor),
                                     std::move(*hotspot_cursor), std::move(*named)};
    }

    std::optional<AudioMixSettings> audio;
    if (audio_value && decoder.object(*audio_value, pointer_child(pointer, "audio"),
                                      {"purposes", "voiceDucking"})) {
        const auto audio_pointer = pointer_child(pointer, "audio");
        const auto* purposes_value = decoder.member(*audio_value, "purposes", audio_pointer);
        const auto* ducking_value = decoder.member(*audio_value, "voiceDucking", audio_pointer);
        std::optional<AudioPurposeMixSettings> music;
        std::optional<AudioPurposeMixSettings> ambience;
        std::optional<AudioPurposeMixSettings> voice;
        std::optional<AudioPurposeMixSettings> sound_effect;
        std::optional<AudioPurposeMixSettings> ui_sound;
        if (purposes_value &&
            decoder.object(*purposes_value, pointer_child(audio_pointer, "purposes"),
                           {"ambience", "music", "sound-effect", "ui-sound", "voice"})) {
            const auto purposes_pointer = pointer_child(audio_pointer, "purposes");
            const auto decode_mix =
                [&](std::string_view name) -> std::optional<AudioPurposeMixSettings> {
                const auto* mix_value = decoder.member(*purposes_value, name, purposes_pointer);
                const auto mix_pointer = pointer_child(purposes_pointer, name);
                if (!mix_value || !decoder.object(*mix_value, mix_pointer, {"muted", "volume"}))
                    return std::nullopt;
                const auto* volume_value = decoder.member(*mix_value, "volume", mix_pointer);
                const auto* muted_value = decoder.member(*mix_value, "muted", mix_pointer);
                auto volume =
                    volume_value
                        ? decoder.finite_number(*volume_value, pointer_child(mix_pointer, "volume"))
                        : std::nullopt;
                auto muted =
                    muted_value ? decoder.boolean(*muted_value, pointer_child(mix_pointer, "muted"))
                                : std::nullopt;
                if (!volume || !muted)
                    return std::nullopt;
                if (*volume < 0.0 || *volume > 1.0) {
                    decoder.error(k_code_number,
                                  "Audio Purpose volume must be between zero and one.",
                                  pointer_child(mix_pointer, "volume"));
                    return std::nullopt;
                }
                return AudioPurposeMixSettings{*volume, *muted};
            };
            music = decode_mix("music");
            ambience = decode_mix("ambience");
            voice = decode_mix("voice");
            sound_effect = decode_mix("sound-effect");
            ui_sound = decode_mix("ui-sound");
        }
        std::optional<VoiceDuckingSettings> ducking;
        if (ducking_value &&
            decoder.object(
                *ducking_value, pointer_child(audio_pointer, "voiceDucking"),
                {"ambienceGain", "enabled", "musicGain", "attackMs", "releaseMs", "holdMs"})) {
            const auto ducking_pointer = pointer_child(audio_pointer, "voiceDucking");
            const auto* enabled_value = decoder.member(*ducking_value, "enabled", ducking_pointer);
            const auto* music_gain_value =
                decoder.member(*ducking_value, "musicGain", ducking_pointer);
            const auto* ambience_gain_value =
                decoder.member(*ducking_value, "ambienceGain", ducking_pointer);
            auto enabled =
                enabled_value
                    ? decoder.boolean(*enabled_value, pointer_child(ducking_pointer, "enabled"))
                    : std::nullopt;
            auto music_gain =
                music_gain_value
                    ? decoder.finite_number(*music_gain_value,
                                            pointer_child(ducking_pointer, "musicGain"))
                    : std::nullopt;
            auto ambience_gain =
                ambience_gain_value
                    ? decoder.finite_number(*ambience_gain_value,
                                            pointer_child(ducking_pointer, "ambienceGain"))
                    : std::nullopt;
            if (music_gain && (*music_gain < 0.0 || *music_gain > 1.0)) {
                decoder.error(k_code_number,
                              "Voice ducking Music gain must be between zero and one.",
                              pointer_child(ducking_pointer, "musicGain"));
                music_gain.reset();
            }
            if (ambience_gain && (*ambience_gain < 0.0 || *ambience_gain > 1.0)) {
                decoder.error(k_code_number,
                              "Voice ducking Ambience gain must be between zero and one.",
                              pointer_child(ducking_pointer, "ambienceGain"));
                ambience_gain.reset();
            }
            const auto timing = [&](std::string_view name, std::uint32_t fallback,
                                    std::uint32_t maximum) -> std::optional<std::uint32_t> {
                const auto* value = json_access::member(*ducking_value, name);
                if (!value)
                    return fallback;
                const auto path = pointer_child(ducking_pointer, name);
                auto result = decoder.unsigned_integer<std::uint32_t>(*value, path);
                if (result && *result > maximum) {
                    decoder.error(k_code_number, "Voice ducking timing exceeds its limit.", path);
                    return std::nullopt;
                }
                return result;
            };
            const auto attack = timing("attackMs", 80, 5000);
            const auto release = timing("releaseMs", 350, 10000);
            const auto hold = timing("holdMs", 100, 5000);
            if (enabled && music_gain && ambience_gain && attack && release && hold)
                ducking = VoiceDuckingSettings{*enabled, *music_gain, *ambience_gain,
                                               *attack,  *release,    *hold};
        }
        if (music && ambience && voice && sound_effect && ui_sound && ducking)
            audio = AudioMixSettings{*music, *ambience, *voice, *sound_effect, *ui_sound, *ducking};
    }

    std::optional<InventorySettings> inventory;
    if (inventory_value && decoder.object(*inventory_value, pointer_child(pointer, "inventory"),
                                          {"defaultLayout", "playerInventory"})) {
        const auto inventory_pointer = pointer_child(pointer, "inventory");
        const auto* player_value =
            decoder.member(*inventory_value, "playerInventory", inventory_pointer);
        const auto* layout_value =
            decoder.member(*inventory_value, "defaultLayout", inventory_pointer);
        std::optional<InventoryId> player_inventory;
        bool player_ok = player_value != nullptr;
        if (player_value && !player_value->is_null()) {
            player_inventory = decoder.id<InventoryId>(
                *player_value, pointer_child(inventory_pointer, "playerInventory"));
            player_ok = player_inventory.has_value();
        }
        std::optional<LayoutId> default_layout;
        bool layout_ok = layout_value != nullptr;
        if (layout_value && !layout_value->is_null()) {
            default_layout = decode_reference<LayoutId>(
                decoder, *layout_value, pointer_child(inventory_pointer, "defaultLayout"),
                "layout");
            layout_ok = default_layout.has_value();
        }
        if (player_ok && layout_ok)
            inventory = InventorySettings{std::move(player_inventory), std::move(default_layout)};
    }

    std::optional<InteractionPresentationSettings> interaction;
    if (interaction_value &&
        decoder.object(*interaction_value, pointer_child(pointer, "interaction"),
                       {"defaultVerbMenuLayout"})) {
        const auto interaction_pointer = pointer_child(pointer, "interaction");
        const auto* layout_value =
            decoder.member(*interaction_value, "defaultVerbMenuLayout", interaction_pointer);
        std::optional<LayoutId> default_layout;
        bool layout_ok = layout_value != nullptr;
        if (layout_value && !layout_value->is_null()) {
            default_layout = decode_reference<LayoutId>(
                decoder, *layout_value, pointer_child(interaction_pointer, "defaultVerbMenuLayout"),
                "layout");
            layout_ok = default_layout.has_value();
        }
        if (layout_ok)
            interaction = InteractionPresentationSettings{std::move(default_layout)};
        else
            interaction.reset();
    }

    auto layouts =
        layouts_value
            ? decoder.array<SystemLayout>(
                  *layouts_value, pointer_child(pointer, "systemLayouts"),
                  [&](const jsoncons::json& layout,
                      const std::string& item_pointer) -> std::optional<SystemLayout> {
                      if (!decoder.object(layout, item_pointer, {"layout", "role"}))
                          return std::nullopt;
                      const auto* role_value = decoder.member(layout, "role", item_pointer);
                      const auto* id_value = decoder.member(layout, "layout", item_pointer);
                      auto role = role_value
                                      ? decoder.enumeration<SystemLayoutRole>(
                                            *role_value, pointer_child(item_pointer, "role"),
                                            {{"title", SystemLayoutRole::Title},
                                             {"game-hud", SystemLayoutRole::GameHud},
                                             {"pause-menu", SystemLayoutRole::PauseMenu},
                                             {"load-menu", SystemLayoutRole::LoadMenu},
                                             {"settings-menu", SystemLayoutRole::SettingsMenu},
                                             {"modal", SystemLayoutRole::Modal},
                                             {"debug-overlay", SystemLayoutRole::DebugOverlay},
                                             {"save-menu", SystemLayoutRole::SaveMenu},
                                             {"text-log", SystemLayoutRole::TextLog},
                                             {"command-builder", SystemLayoutRole::CommandBuilder},
                                             {"scene-text", SystemLayoutRole::SceneText},
                                             {"scene-choice", SystemLayoutRole::SceneChoice},
                                             {"dialogue", SystemLayoutRole::Dialogue},
                                             {"licenses", SystemLayoutRole::Licenses}})
                                      : std::nullopt;
                      std::optional<LayoutId> id;
                      bool id_ok = id_value != nullptr;
                      if (id_value && !id_value->is_null()) {
                          id = decode_reference<LayoutId>(
                              decoder, *id_value, pointer_child(item_pointer, "layout"), "layout");
                          id_ok = id.has_value();
                      }
                      return role && id_ok
                                 ? std::optional<SystemLayout>(SystemLayout{*role, std::move(id)})
                                 : std::nullopt;
                  })
            : std::nullopt;
    std::optional<TitleScreenSettings> title;
    if (title_value && decoder.object(*title_value, pointer_child(pointer, "titleScreen"),
                                      {"showAuthor", "showProjectTitle", "startLabel", "subtitle",
                                       "titleImage"})) {
        const auto title_pointer = pointer_child(pointer, "titleScreen");
        const auto* show_author_value = decoder.member(*title_value, "showAuthor", title_pointer);
        const auto* show_title_value =
            decoder.member(*title_value, "showProjectTitle", title_pointer);
        const auto* start_value = decoder.member(*title_value, "startLabel", title_pointer);
        const auto* subtitle_value = decoder.member(*title_value, "subtitle", title_pointer);
        const auto* image_value = decoder.member(*title_value, "titleImage", title_pointer);
        auto show_author =
            show_author_value
                ? decoder.boolean(*show_author_value, pointer_child(title_pointer, "showAuthor"))
                : std::nullopt;
        auto show_title = show_title_value
                              ? decoder.boolean(*show_title_value,
                                                pointer_child(title_pointer, "showProjectTitle"))
                              : std::nullopt;
        auto start = start_value ? decode_text(decoder, *start_value,
                                               pointer_child(title_pointer, "startLabel"))
                                 : std::nullopt;
        auto subtitle = subtitle_value ? decode_text(decoder, *subtitle_value,
                                                     pointer_child(title_pointer, "subtitle"))
                                       : std::nullopt;
        std::optional<AssetId> image;
        bool image_ok = image_value != nullptr;
        if (image_value && !image_value->is_null()) {
            image = decode_reference<AssetId>(decoder, *image_value,
                                              pointer_child(title_pointer, "titleImage"), "asset");
            image_ok = image.has_value();
        }
        if (show_author && show_title && start && subtitle && image_ok)
            title = TitleScreenSettings{*show_author, *show_title, std::move(*start),
                                        std::move(*subtitle), std::move(image)};
    }
    std::optional<RoomNavigationTransition> transition;
    if (transition_value)
        transition = decode_navigation_transition(
            decoder, *transition_value, pointer_child(pointer, "roomNavigationTransition"));
    if (!display || !accessibility || !cursors || !audio || !inventory || !interaction ||
        !layouts || !title || !transition)
        return std::nullopt;
    std::optional<LayoutStateShape> dialogue_meta_shape;
    if (const auto* it = json_access::member(value, "dialogueLineMetaShape")) {
        dialogue_meta_shape = decode_layout_state_shape(
            decoder, *it, pointer_child(pointer, "dialogueLineMetaShape"));
        if (!dialogue_meta_shape)
            return std::nullopt;
    }
    compiled::RollbackSettings rollback;
    if (const auto* it = json_access::member(value, "rollback")) {
        const auto path = pointer_child(pointer, "rollback");
        if (!decoder.object(*it, path,
                            {"enabled", "maxSteps", "memoryBudgetBytes", "allowAcrossChoices",
                             "allowAcrossRoomTransitions", "allowAcrossStageActivities"}))
            return std::nullopt;
        const auto boolean = [&](const char* name, bool& target) {
            if (const auto* field = json_access::member(*it, name)) {
                const auto parsed = decoder.boolean(*field, pointer_child(path, name));
                if (!parsed)
                    return false;
                target = *parsed;
            }
            return true;
        };
        const auto bounded = [&](const char* name, std::uint32_t& target, std::uint32_t cap) {
            if (const auto* field = json_access::member(*it, name)) {
                const auto field_path = pointer_child(path, name);
                const auto parsed =
                    decoder.unsigned_integer<std::uint32_t>(*field, field_path, true);
                if (!parsed)
                    return false;
                if (*parsed > cap) {
                    decoder.error("compiled.rollback_limit", "Rollback limit exceeds engine cap.",
                                  field_path);
                    return false;
                }
                target = *parsed;
            }
            return true;
        };
        if (!boolean("enabled", rollback.enabled) ||
            !bounded("maxSteps", rollback.max_steps, compiled::RollbackSettings::max_steps_cap) ||
            !bounded("memoryBudgetBytes", rollback.memory_budget_bytes,
                     compiled::RollbackSettings::memory_budget_cap) ||
            !boolean("allowAcrossChoices", rollback.allow_across_choices) ||
            !boolean("allowAcrossRoomTransitions", rollback.allow_across_room_transitions) ||
            !boolean("allowAcrossStageActivities", rollback.allow_across_stage_activities))
            return std::nullopt;
    }
    return RuntimeSettings{std::move(*display),
                           std::move(*accessibility),
                           std::move(*layouts),
                           std::move(*title),
                           std::move(*transition),
                           std::move(*audio),
                           std::move(*inventory),
                           std::move(*interaction),
                           std::move(*cursors),
                           std::move(dialogue_meta_shape),
                           rollback};
}

std::optional<PropertyOwnerRef>
decode_exact_property_owner(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"character", "interactable", "kind", "room"}))
        return std::nullopt;
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "room") {
        const auto* room_value = decoder.member(value, "room", pointer);
        auto room = room_value ? decode_reference<RoomId>(decoder, *room_value,
                                                          pointer_child(pointer, "room"), "room")
                               : std::nullopt;
        return room ? std::optional<PropertyOwnerRef>{PropertyOwnerRef{std::move(*room)}}
                    : std::nullopt;
    }
    if (*kind == "character") {
        const auto* character_value = decoder.member(value, "character", pointer);
        auto character =
            character_value
                ? decode_reference<CharacterId>(decoder, *character_value,
                                                pointer_child(pointer, "character"), "character")
                : std::nullopt;
        return character ? std::optional<PropertyOwnerRef>{PropertyOwnerRef{std::move(*character)}}
                         : std::nullopt;
    }
    if (*kind == "interactable") {
        const auto* interactable_value = decoder.member(value, "interactable", pointer);
        auto interactable = interactable_value
                                ? decode_reference<InteractableInstanceId>(
                                      decoder, *interactable_value,
                                      pointer_child(pointer, "interactable"), "interactable")
                                : std::nullopt;
        return interactable
                   ? std::optional<PropertyOwnerRef>{PropertyOwnerRef{std::move(*interactable)}}
                   : std::nullopt;
    }
    decoder.error(k_code_variant,
                  "Expected Property owner kind 'room', 'character', or 'interactable'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<PropertyDeclaration> decode_property(Decoder& decoder, const jsoncons::json& value,
                                                   std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected an object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* scope_value = decoder.member(value, "scope", pointer);
    auto scope =
        scope_value
            ? decoder.enumeration<PropertyScope>(
                  *scope_value, pointer_child(pointer, "scope"),
                  {{"global", PropertyScope::Global}, {"identity", PropertyScope::Identity}})
            : std::nullopt;
    if (!scope)
        return std::nullopt;

    const bool global = *scope == PropertyScope::Global;
    if (!decoder.object(
            value, pointer,
            global ? std::initializer_list<std::string_view>{"defaultValue", "description",
                                                             "enumValues", "id", "label",
                                                             "nullable", "scope", "type"}
                   : std::initializer_list<std::string_view>{"defaultValue", "description",
                                                             "enumValues", "id", "label",
                                                             "nullable", "owner", "scope", "type"}))
        return std::nullopt;

    const auto* id_value = decoder.member(value, "id", pointer);
    const auto* type_value = decoder.member(value, "type", pointer);
    const auto* enum_value = decoder.member(value, "enumValues", pointer);
    const auto* description_value = decoder.member(value, "description", pointer);
    const auto* label_value = decoder.member(value, "label", pointer);
    const auto* nullable_value = decoder.member(value, "nullable", pointer);
    const auto* owner_value = global ? nullptr : decoder.member(value, "owner", pointer);
    auto id =
        id_value ? decoder.id<PropertyId>(*id_value, pointer_child(pointer, "id")) : std::nullopt;
    std::vector<std::string> enum_values;
    auto type = type_value && enum_value
                    ? decode_value_type(decoder, *type_value, *enum_value, pointer, enum_values)
                    : std::nullopt;
    auto description = description_value ? decoder.string(*description_value,
                                                          pointer_child(pointer, "description"))
                                         : std::nullopt;
    auto label = label_value ? decoder.string(*label_value, pointer_child(pointer, "label"), true)
                             : std::nullopt;
    auto nullable = nullable_value
                        ? decoder.boolean(*nullable_value, pointer_child(pointer, "nullable"))
                        : std::nullopt;
    std::optional<PropertyOwnerRef> exact_owner;
    bool owner_ok = global;
    if (!global && owner_value) {
        exact_owner =
            decode_exact_property_owner(decoder, *owner_value, pointer_child(pointer, "owner"));
        owner_ok = exact_owner.has_value();
    }
    const auto* default_value = global ? decoder.member(value, "defaultValue", pointer)
                                       : json_access::member(value, "defaultValue");
    std::optional<RuntimeValue> default_runtime;
    bool default_ok = !global;
    if (default_value != nullptr) {
        default_runtime =
            decode_runtime_value(decoder, *default_value, pointer_child(pointer, "defaultValue"));
        default_ok = default_runtime.has_value();
    }
    if (!id || !type || !description || !label || !nullable || !default_ok || !owner_ok)
        return std::nullopt;
    return PropertyDeclaration{std::move(*id),
                               std::move(*type),
                               *nullable,
                               std::move(default_runtime),
                               *scope,
                               std::move(enum_values),
                               std::move(exact_owner),
                               std::move(*label),
                               std::move(*description)};
}

std::optional<TraitProperty> decode_owner_property_contract(Decoder& decoder,
                                                            const jsoncons::json& value,
                                                            std::string_view pointer)
{
    if (!decoder.object(
            value, pointer,
            {"defaultValue", "description", "enumValues", "id", "label", "nullable", "type"}))
        return std::nullopt;
    const auto* property_value = decoder.member(value, "id", pointer);
    const auto* type_value = decoder.member(value, "type", pointer);
    const auto* enum_value = decoder.member(value, "enumValues", pointer);
    const auto* nullable_value = decoder.member(value, "nullable", pointer);
    const auto* label_value = decoder.member(value, "label", pointer);
    const auto* description_value = decoder.member(value, "description", pointer);
    auto property = property_value
                        ? decoder.id<PropertyId>(*property_value, pointer_child(pointer, "id"))
                        : std::nullopt;
    std::vector<std::string> enum_values;
    auto type = type_value && enum_value
                    ? decode_value_type(decoder, *type_value, *enum_value, pointer, enum_values)
                    : std::nullopt;
    auto nullable = nullable_value
                        ? decoder.boolean(*nullable_value, pointer_child(pointer, "nullable"))
                        : std::nullopt;
    auto label = label_value ? decoder.string(*label_value, pointer_child(pointer, "label"), true)
                             : std::nullopt;
    auto description = description_value ? decoder.string(*description_value,
                                                          pointer_child(pointer, "description"))
                                         : std::nullopt;
    const auto* default_value = json_access::member(value, "defaultValue");
    std::optional<RuntimeValue> configured_value;
    bool value_ok = true;
    if (default_value != nullptr) {
        configured_value =
            decode_runtime_value(decoder, *default_value, pointer_child(pointer, "defaultValue"));
        value_ok = configured_value.has_value();
    }
    return property && type && nullable && label && description && value_ok
               ? std::optional<TraitProperty>(TraitProperty{
                     std::move(*property), std::move(*type), *nullable, std::move(enum_values),
                     std::move(configured_value), std::move(*label), std::move(*description)})
               : std::nullopt;
}

std::optional<TraitDeclaration> decode_trait(Decoder& decoder, const jsoncons::json& value,
                                             std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"description", "id", "label", "ownerKinds", "properties"}))
        return std::nullopt;
    const auto* id_value = decoder.member(value, "id", pointer);
    const auto* label_value = decoder.member(value, "label", pointer);
    const auto* description_value = decoder.member(value, "description", pointer);
    const auto* owners_value = decoder.member(value, "ownerKinds", pointer);
    const auto* properties_value = decoder.member(value, "properties", pointer);
    auto id =
        id_value ? decoder.id<TraitId>(*id_value, pointer_child(pointer, "id")) : std::nullopt;
    auto label = label_value ? decoder.string(*label_value, pointer_child(pointer, "label"), true)
                             : std::nullopt;
    auto description = description_value ? decoder.string(*description_value,
                                                          pointer_child(pointer, "description"))
                                         : std::nullopt;
    auto owners = owners_value
                      ? decoder.array<PropertyOwnerKind>(
                            *owners_value, pointer_child(pointer, "ownerKinds"),
                            [&](const jsoncons::json& owner, const std::string& owner_pointer) {
                                return decoder.enumeration<PropertyOwnerKind>(
                                    owner, owner_pointer,
                                    {{"room", PropertyOwnerKind::Room},
                                     {"character", PropertyOwnerKind::Character},
                                     {"interactable", PropertyOwnerKind::Interactable},
                                     {"feature", PropertyOwnerKind::Feature}});
                            })
                      : std::nullopt;
    auto properties =
        properties_value
            ? decoder.array<TraitProperty>(
                  *properties_value, pointer_child(pointer, "properties"),
                  [&](const jsoncons::json& member,
                      const std::string& member_pointer) -> std::optional<TraitProperty> {
                      if (!member.is_object()) {
                          decoder.error(k_code_type, "Expected an object.", member_pointer);
                          return std::nullopt;
                      }
                      if (!decoder.object(member, member_pointer,
                                          {"defaultValue", "description", "enumValues", "id",
                                           "label", "nullable", "type"}))
                          return std::nullopt;
                      const auto* property_value = decoder.member(member, "id", member_pointer);
                      const auto* type_value = decoder.member(member, "type", member_pointer);
                      const auto* enum_value = decoder.member(member, "enumValues", member_pointer);
                      const auto* nullable_value =
                          decoder.member(member, "nullable", member_pointer);
                      const auto* label_value = decoder.member(member, "label", member_pointer);
                      const auto* description_value =
                          decoder.member(member, "description", member_pointer);
                      auto property =
                          property_value ? decoder.id<PropertyId>(
                                               *property_value, pointer_child(member_pointer, "id"))
                                         : std::nullopt;
                      std::vector<std::string> enum_values;
                      auto type = type_value && enum_value
                                      ? decode_value_type(decoder, *type_value, *enum_value,
                                                          member_pointer, enum_values)
                                      : std::nullopt;
                      auto nullable =
                          nullable_value
                              ? decoder.boolean(*nullable_value,
                                                pointer_child(member_pointer, "nullable"))
                              : std::nullopt;
                      auto label =
                          label_value ? decoder.string(*label_value,
                                                       pointer_child(member_pointer, "label"), true)
                                      : std::nullopt;
                      auto description =
                          description_value
                              ? decoder.string(*description_value,
                                               pointer_child(member_pointer, "description"))
                              : std::nullopt;
                      const auto* default_value = json_access::member(member, "defaultValue");
                      std::optional<RuntimeValue> configured_value;
                      bool value_ok = true;
                      if (default_value != nullptr) {
                          configured_value =
                              decode_runtime_value(decoder, *default_value,
                                                   pointer_child(member_pointer, "defaultValue"));
                          value_ok = configured_value.has_value();
                      }
                      return property && type && nullable && label && description && value_ok
                                 ? std::optional<TraitProperty>(TraitProperty{
                                       std::move(*property), std::move(*type), *nullable,
                                       std::move(enum_values), std::move(configured_value),
                                       std::move(*label), std::move(*description)})
                                 : std::nullopt;
                  })
            : std::nullopt;
    if (owners) {
        auto sorted = *owners;
        std::sort(sorted.begin(), sorted.end());
        if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end())
            decoder.error(k_code_duplicate, "Trait owner kinds must be unique.",
                          pointer_child(pointer, "ownerKinds"));
    }
    if (properties) {
        std::unordered_set<std::string> ids;
        for (std::size_t index = 0; index < properties->size(); ++index) {
            const auto& text = (*properties)[index].property_id.text();
            if (!ids.insert(text).second)
                decoder.error(
                    k_code_duplicate, "Duplicate Trait Property '" + text + "'.",
                    pointer_child(pointer_index(pointer_child(pointer, "properties"), index),
                                  "id"));
        }
    }
    if (!id || !label || !description || !owners || owners->empty() || !properties)
        return std::nullopt;
    return TraitDeclaration{std::move(*id), std::move(*label), std::move(*description),
                            std::move(*owners), std::move(*properties)};
}

std::optional<AssetResource> decode_asset(Decoder& decoder, const jsoncons::json& value,
                                          std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected an object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind = kind_value
                    ? decoder.enumeration<AssetKind>(*kind_value, pointer_child(pointer, "kind"),
                                                     {{"image", AssetKind::Image},
                                                      {"font", AssetKind::Font},
                                                      {"audio", AssetKind::Audio},
                                                      {"video", AssetKind::Video},
                                                      {"text", AssetKind::Text},
                                                      {"data", AssetKind::Data},
                                                      {"binary", AssetKind::Binary},
                                                      {"model", AssetKind::Model}})
                    : std::nullopt;
    if (!kind)
        return std::nullopt;

    if (*kind == AssetKind::Image) {
        decoder.object(
            value, pointer,
            {"aliases", "height", "id", "kind", "localized", "path", "sampling", "width"});
    } else if (*kind == AssetKind::Audio) {
        decoder.object(value, pointer,
                       {"aliases", "audioLoop", "id", "kind", "localized", "path", "speechTiming"});
    } else if (*kind == AssetKind::Video) {
        decoder.object(value, pointer,
                       {"aliases", "cinematic", "directVideo", "id", "kind", "localized",
                        "markerOverrides", "markers", "path", "stageVideoAudio", "subtitles"});
    } else if (*kind == AssetKind::Model) {
        decoder.object(value, pointer,
                       {"aliases", "id", "kind", "localized", "path", "modelSpawn", "modelVrm"});
    } else {
        decoder.object(value, pointer, {"aliases", "id", "kind", "localized", "path"});
    }

    const auto* id_value = decoder.member(value, "id", pointer);
    const auto* path_value = decoder.member(value, "path", pointer);
    const auto* aliases_value = decoder.member(value, "aliases", pointer);
    const auto* localized_value = json_access::member(value, "localized")
                                      ? decoder.member(value, "localized", pointer)
                                      : nullptr;
    const auto* sampling_value =
        *kind == AssetKind::Image ? decoder.member(value, "sampling", pointer) : nullptr;
    const auto* width_value =
        *kind == AssetKind::Image ? decoder.member(value, "width", pointer) : nullptr;
    const auto* height_value =
        *kind == AssetKind::Image ? decoder.member(value, "height", pointer) : nullptr;
    auto id =
        id_value ? decoder.id<AssetId>(*id_value, pointer_child(pointer, "id")) : std::nullopt;
    auto path = path_value ? decoder.string(*path_value, pointer_child(pointer, "path"), true)
                           : std::nullopt;
    if (id && path &&
        (*kind == AssetKind::Model ? *path != prepared_model_path(id->text())
                                   : path->starts_with("assets/.prepared-models/")))
        decoder.error(k_code_type, "Invalid prepared Model resource path.",
                      pointer_child(pointer, "path"));
    auto aliases = aliases_value
                       ? decoder.array<std::string>(
                             *aliases_value, pointer_child(pointer, "aliases"),
                             [&](const jsoncons::json& alias, const std::string& alias_pointer) {
                                 return decoder.string(alias, alias_pointer, true);
                             })
                       : std::nullopt;
    auto localized =
        localized_value
            ? decoder.array<LocalizedAssetRealization>(
                  *localized_value, pointer_child(pointer, "localized"),
                  [&](const jsoncons::json& item,
                      const std::string& item_pointer) -> std::optional<LocalizedAssetRealization> {
                      if (!decoder.object(item, item_pointer, {"asset", "locale", "state"}))
                          return std::nullopt;
                      const auto* locale_value = decoder.member(item, "locale", item_pointer);
                      const auto* state_value = decoder.member(item, "state", item_pointer);
                      auto locale =
                          locale_value ? decoder.string(*locale_value,
                                                        pointer_child(item_pointer, "locale"), true)
                                       : std::nullopt;
                      auto state = state_value
                                       ? decoder.enumeration<LocalizedAssetRealizationState>(
                                             *state_value, pointer_child(item_pointer, "state"),
                                             {{"source", LocalizedAssetRealizationState::Source},
                                              {"variant", LocalizedAssetRealizationState::Variant}})
                                       : std::nullopt;
                      if (!locale || !state)
                          return std::nullopt;
                      std::optional<AssetId> asset;
                      if (*state == LocalizedAssetRealizationState::Variant) {
                          const auto* asset_value = decoder.member(item, "asset", item_pointer);
                          if (!asset_value)
                              return std::nullopt;
                          asset = decode_reference<AssetId>(
                              decoder, *asset_value, pointer_child(item_pointer, "asset"), "asset");
                          if (!asset)
                              return std::nullopt;
                      } else if (json_access::member(item, "asset") != nullptr) {
                          decoder.error(k_code_unknown,
                                        "Source localized Asset realization cannot name an Asset.",
                                        pointer_child(item_pointer, "asset"));
                          return std::nullopt;
                      }
                      return LocalizedAssetRealization{std::move(*locale), *state,
                                                       std::move(asset)};
                  })
            : std::optional<std::vector<LocalizedAssetRealization>>{
                  std::vector<LocalizedAssetRealization>{}};
    auto sampling =
        sampling_value
            ? decoder.enumeration<ImageSampling>(
                  *sampling_value, pointer_child(pointer, "sampling"),
                  {{"linear", ImageSampling::Linear}, {"nearest", ImageSampling::Nearest}})
            : std::optional<ImageSampling>{};
    auto width =
        width_value
            ? decoder.unsigned_integer<std::uint32_t>(*width_value, pointer_child(pointer, "width"))
            : std::optional<std::uint32_t>{};
    auto height = height_value ? decoder.unsigned_integer<std::uint32_t>(
                                     *height_value, pointer_child(pointer, "height"))
                               : std::optional<std::uint32_t>{};
    std::optional<AudioLoopRange> audio_loop;
    if (const auto* loop = json_access::member(value, "audioLoop");
        *kind == AssetKind::Audio && loop) {
        audio_loop = decode_audio_loop_range(decoder, *loop, pointer_child(pointer, "audioLoop"),
                                             k_code_type);
        if (!audio_loop)
            return std::nullopt;
    }
    bool cinematic = false;
    if (const auto* cinematic_value = json_access::member(value, "cinematic");
        *kind == AssetKind::Video && cinematic_value) {
        auto parsed = decoder.boolean(*cinematic_value, pointer_child(pointer, "cinematic"));
        if (!parsed)
            return std::nullopt;
        cinematic = *parsed;
    }
    bool direct_video = false;
    if (const auto* direct_value = json_access::member(value, "directVideo");
        *kind == AssetKind::Video && direct_value) {
        auto parsed = decoder.boolean(*direct_value, pointer_child(pointer, "directVideo"));
        if (!parsed)
            return std::nullopt;
        direct_video = *parsed;
    }
    bool stage_video_audio = false;
    if (const auto* audio_value = json_access::member(value, "stageVideoAudio");
        *kind == AssetKind::Video && audio_value) {
        auto parsed = decoder.boolean(*audio_value, pointer_child(pointer, "stageVideoAudio"));
        if (!parsed)
            return std::nullopt;
        stage_video_audio = *parsed;
    }
    bool speech_timing = false;
    if (const auto* timing = json_access::member(value, "speechTiming");
        timing && *kind == AssetKind::Audio) {
        const auto parsed = decoder.boolean(*timing, pointer_child(pointer, "speechTiming"));
        if (!parsed)
            return std::nullopt;
        speech_timing = *parsed;
    }
    std::vector<VideoSubtitleTrack> subtitles;
    if (const auto* subtitles_value = json_access::member(value, "subtitles");
        *kind == AssetKind::Video && subtitles_value) {
        auto parsed = decoder.array<VideoSubtitleTrack>(
            *subtitles_value, pointer_child(pointer, "subtitles"),
            [&](const jsoncons::json& item,
                const std::string& item_pointer) -> std::optional<VideoSubtitleTrack> {
                if (!decoder.object(item, item_pointer, {"asset", "locale"}))
                    return std::nullopt;
                const auto* locale_value = decoder.member(item, "locale", item_pointer);
                const auto* asset_value = decoder.member(item, "asset", item_pointer);
                auto locale =
                    locale_value
                        ? decoder.string(*locale_value, pointer_child(item_pointer, "locale"), true)
                        : std::nullopt;
                auto asset =
                    asset_value
                        ? decode_reference<AssetId>(decoder, *asset_value,
                                                    pointer_child(item_pointer, "asset"), "asset")
                        : std::nullopt;
                if (!locale || !asset)
                    return std::nullopt;
                return VideoSubtitleTrack{std::move(*locale), std::move(*asset)};
            });
        if (!parsed)
            return std::nullopt;
        subtitles = std::move(*parsed);
    }
    const auto decode_marker_array =
        [&](const jsoncons::json& arr,
            const std::string& arr_pointer) -> std::optional<std::vector<AnimationMarker>> {
        return decoder.array<AnimationMarker>(
            arr, arr_pointer,
            [&](const jsoncons::json& item,
                const std::string& item_pointer) -> std::optional<AnimationMarker> {
                if (!decoder.object(item, item_pointer, {"id", "timeMs"}))
                    return std::nullopt;
                const auto* id_val = decoder.member(item, "id", item_pointer);
                const auto* time_val = decoder.member(item, "timeMs", item_pointer);
                auto marker_id =
                    id_val ? decoder.string(*id_val, pointer_child(item_pointer, "id"), true)
                           : std::nullopt;
                auto marker_time = time_val ? decoder.unsigned_integer<std::uint64_t>(
                                                  *time_val, pointer_child(item_pointer, "timeMs"))
                                            : std::nullopt;
                if (!marker_id || !marker_time)
                    return std::nullopt;
                return AnimationMarker{std::move(*marker_id), *marker_time};
            });
    };
    std::vector<AnimationMarker> video_markers;
    if (const auto* markers_value = json_access::member(value, "markers");
        *kind == AssetKind::Video && markers_value) {
        auto parsed = decode_marker_array(*markers_value, pointer_child(pointer, "markers"));
        if (!parsed)
            return std::nullopt;
        video_markers = std::move(*parsed);
    }
    std::vector<VideoMarkerLocaleOverride> video_marker_overrides;
    if (const auto* overrides_value = json_access::member(value, "markerOverrides");
        *kind == AssetKind::Video && overrides_value) {
        auto parsed = decoder.array<VideoMarkerLocaleOverride>(
            *overrides_value, pointer_child(pointer, "markerOverrides"),
            [&](const jsoncons::json& item,
                const std::string& item_pointer) -> std::optional<VideoMarkerLocaleOverride> {
                if (!decoder.object(item, item_pointer, {"locale", "markers"}))
                    return std::nullopt;
                const auto* locale_value = decoder.member(item, "locale", item_pointer);
                const auto* item_markers_value = decoder.member(item, "markers", item_pointer);
                auto locale =
                    locale_value
                        ? decoder.string(*locale_value, pointer_child(item_pointer, "locale"), true)
                        : std::nullopt;
                auto item_markers =
                    item_markers_value ? decode_marker_array(*item_markers_value,
                                                             pointer_child(item_pointer, "markers"))
                                       : std::nullopt;
                if (!locale || !item_markers)
                    return std::nullopt;
                return VideoMarkerLocaleOverride{std::move(*locale), std::move(*item_markers)};
            });
        if (!parsed)
            return std::nullopt;
        video_marker_overrides = std::move(*parsed);
    }
    if (!id || !path || !aliases || !localized ||
        (*kind == AssetKind::Image &&
         (!sampling || !width || !height || *width == 0 || *height == 0)))
        return std::nullopt;
    const auto* spawn_wire = json_access::member(value, "modelSpawn");
    auto spawn = *kind == AssetKind::Model && spawn_wire
                     ? decode_model_spawn_catalog(decoder, *spawn_wire,
                                                  pointer_child(pointer, "modelSpawn"), *id)
                     : nullptr;
    std::optional<ModelVrmCapabilities> vrm;
    if (const auto* wire = json_access::member(value, "modelVrm")) {
        const auto path = pointer_child(pointer, "modelVrm");
        if (*kind != AssetKind::Model ||
            !decoder.object(*wire, path, {"animationOnly", "hasBoneTracks"}))
            return std::nullopt;
        const auto* animation = decoder.member(*wire, "animationOnly", path);
        const auto* tracks = decoder.member(*wire, "hasBoneTracks", path);
        const auto animation_only =
            animation ? decoder.boolean(*animation, pointer_child(path, "animationOnly"))
                      : std::nullopt;
        const auto has_bone_tracks =
            tracks ? decoder.boolean(*tracks, pointer_child(path, "hasBoneTracks")) : std::nullopt;
        if (!animation_only || !has_bone_tracks)
            return std::nullopt;
        if (*animation_only && spawn) {
            decoder.error(k_code_type, "Animation-only Model cannot have a spawn catalogue.", path);
            return std::nullopt;
        }
        vrm = ModelVrmCapabilities{*animation_only, *has_bone_tracks};
    }
    return AssetResource{std::move(*id),
                         *kind,
                         std::move(*path),
                         std::move(*aliases),
                         std::move(sampling),
                         std::move(width),
                         std::move(height),
                         std::move(*localized),
                         std::move(audio_loop),
                         std::move(spawn),
                         vrm,
                         cinematic,
                         direct_video,
                         std::move(subtitles),
                         std::move(video_markers),
                         std::move(video_marker_overrides),
                         stage_video_audio,
                         speech_timing};
}

static std::optional<core::VideoAudio>
decode_video_audio(Decoder& decoder, const jsoncons::json& value, const std::string& path)
{
    if (!decoder.object(value, path, {"volume", "mode", "attenuation", "cone"}))
        return std::nullopt;
    core::VideoAudio audio;
    if (const auto* item = json_access::member(value, "volume")) {
        const auto volume = decoder.finite_number(*item, pointer_child(path, "volume"));
        if (!volume)
            return std::nullopt;
        audio.volume = static_cast<float>(*volume);
    }
    if (!decode_acoustic_settings(decoder, value, path, audio.mode, audio.attenuation, audio.cone))
        return std::nullopt;
    if (!core::valid_video_audio(audio)) {
        decoder.error(k_code_variant, "Invalid video audio volume or acoustic settings.", path);
        return std::nullopt;
    }
    return audio;
}

std::optional<Visual> decode_visual(Decoder& decoder, const jsoncons::json& value,
                                    std::string_view pointer,
                                    std::optional<core::VideoAudio>* video_audio)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Visual must be an object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind = kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind"), true)
                           : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "image") {
        if (!decoder.object(value, pointer, {"image", "kind"}))
            return std::nullopt;
        const auto* image_value = decoder.member(value, "image", pointer);
        auto image = image_value
                         ? decode_reference<AssetId>(decoder, *image_value,
                                                     pointer_child(pointer, "image"), "asset")
                         : std::nullopt;
        if (!image)
            return std::nullopt;
        return Visual{ImageVisual{std::move(*image)}};
    }
    if (*kind == "video") {
        const auto* audio_value = video_audio ? json_access::member(value, "audio") : nullptr;
        if (audio_value ? !decoder.object(value, pointer,
                                          {"kind", "video", "startMs", "endMs", "autoplay", "speed",
                                           "loop", "transparency", "filtering", "audio"})
                        : !decoder.object(value, pointer,
                                          {"kind", "video", "startMs", "endMs", "autoplay", "speed",
                                           "loop", "transparency", "filtering"}))
            return std::nullopt;
        if (audio_value) {
            *video_audio =
                decode_video_audio(decoder, *audio_value, pointer_child(pointer, "audio"));
            if (!*video_audio)
                return std::nullopt;
        }
        const auto* asset = decoder.member(value, "video", pointer);
        const auto* start = decoder.member(value, "startMs", pointer);
        const auto* end = decoder.member(value, "endMs", pointer);
        const auto* play = decoder.member(value, "autoplay", pointer);
        const auto* rate = decoder.member(value, "speed", pointer);
        const auto* repeat = decoder.member(value, "loop", pointer);
        const auto* transparency_value = json_access::member(value, "transparency");
        const auto* filtering_value = json_access::member(value, "filtering");
        if (!asset || !start || !end || !play || !rate || !repeat)
            return std::nullopt;
        auto video =
            decode_reference<AssetId>(decoder, *asset, pointer_child(pointer, "video"), "asset");
        auto start_ms =
            decoder.unsigned_integer<std::uint64_t>(*start, pointer_child(pointer, "startMs"));
        auto end_ms =
            end->is_null()
                ? std::nullopt
                : decoder.unsigned_integer<std::uint64_t>(*end, pointer_child(pointer, "endMs"));
        auto autoplay = decoder.boolean(*play, pointer_child(pointer, "autoplay"));
        auto speed = decoder.finite_number(*rate, pointer_child(pointer, "speed"));
        auto loop = decoder.boolean(*repeat, pointer_child(pointer, "loop"));
        std::optional<VideoTransparency> transparency = VideoTransparency{};
        if (transparency_value) {
            transparency.reset();
            const auto tp = pointer_child(pointer, "transparency");
            if (transparency_value->is_object()) {
                const auto* mode_value = decoder.member(*transparency_value, "mode", tp);
                const auto mode = mode_value
                                      ? decoder.string(*mode_value, pointer_child(tp, "mode"))
                                      : std::nullopt;
                if (mode && *mode == "auto" && decoder.object(*transparency_value, tp, {"mode"})) {
                    transparency = VideoTransparency{VideoTransparencyMode::Auto, std::nullopt};
                } else if (mode && *mode == "opaque" &&
                           decoder.object(*transparency_value, tp, {"mode"})) {
                    transparency = VideoTransparency{VideoTransparencyMode::Opaque, std::nullopt};
                } else if (mode && *mode == "external-mask" &&
                           decoder.object(*transparency_value, tp, {"mode", "mask"})) {
                    const auto* mask_value = decoder.member(*transparency_value, "mask", tp);
                    auto mask = mask_value
                                    ? decode_reference<AssetId>(decoder, *mask_value,
                                                                pointer_child(tp, "mask"), "asset")
                                    : std::nullopt;
                    if (mask)
                        transparency = VideoTransparency{VideoTransparencyMode::ExternalMask,
                                                         std::move(*mask)};
                } else if (mode) {
                    decoder.error(k_code_unknown, "Unsupported video transparency mode.",
                                  pointer_child(tp, "mode"));
                }
            } else {
                decoder.error(k_code_type, "Expected an object.", tp);
            }
        }
        std::optional<VideoFiltering> filtering = VideoFiltering::Linear;
        if (filtering_value) {
            filtering.reset();
            if (auto f = decoder.string(*filtering_value, pointer_child(pointer, "filtering"))) {
                if (*f == "linear")
                    filtering = VideoFiltering::Linear;
                else if (*f == "nearest")
                    filtering = VideoFiltering::Nearest;
                else
                    decoder.error(k_code_unknown, "Unsupported video filtering mode.",
                                  pointer_child(pointer, "filtering"));
            }
        }
        if (!video || !start_ms || (!end->is_null() && !end_ms) || !autoplay || !speed || !loop ||
            !transparency || !filtering)
            return std::nullopt;
        if (*speed <= 0 || (end_ms && *end_ms <= *start_ms)) {
            decoder.error(k_code_number, "Invalid video playback speed or trim.",
                          std::string(pointer));
            return std::nullopt;
        }
        return Visual{VideoVisual{*video, *start_ms, end_ms, *autoplay, *speed, *loop,
                                  std::move(*transparency), *filtering}};
    }
    if (*kind == "animation") {
        if (!decoder.object(value, pointer, {"animation", "kind", "motionId", "playback"}))
            return std::nullopt;
        const auto* animation_value = decoder.member(value, "animation", pointer);
        const auto* motion_value = decoder.member(value, "motionId", pointer);
        auto animation =
            animation_value
                ? decode_reference<AnimationId>(decoder, *animation_value,
                                                pointer_child(pointer, "animation"), "animation")
                : std::nullopt;
        std::optional<AnimationMotionId> motion;
        bool motion_ok = motion_value != nullptr;
        if (motion_value && !motion_value->is_null()) {
            motion =
                decoder.id<AnimationMotionId>(*motion_value, pointer_child(pointer, "motionId"));
            motion_ok = motion.has_value();
        }
        const auto* playback_value = decoder.member(value, "playback", pointer);
        std::optional<MotionPlaybackPolicy> playback;
        if (playback_value && !playback_value->is_null()) {
            playback =
                decode_motion_policy(decoder, *playback_value, pointer_child(pointer, "playback"));
            if (!playback)
                return std::nullopt;
        }
        if (!animation || !motion_ok || !playback_value)
            return std::nullopt;
        return Visual{
            AnimationVisual{std::move(*animation), std::move(motion), std::move(playback)}};
    }
    decoder.error(k_code_enum, "Visual kind must be 'image', 'video' or 'animation'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<AnimationResource> decode_animation(Decoder& decoder, const jsoncons::json& value,
                                                  std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"canvas", "defaultMotionId", "id", "motions"}))
        return std::nullopt;
    const auto* id_value = decoder.member(value, "id", pointer);
    const auto* canvas_value = decoder.member(value, "canvas", pointer);
    const auto* default_value = decoder.member(value, "defaultMotionId", pointer);
    const auto* motions_value = decoder.member(value, "motions", pointer);
    auto id =
        id_value ? decoder.id<AnimationId>(*id_value, pointer_child(pointer, "id")) : std::nullopt;
    std::optional<ReferenceResolution> canvas;
    if (canvas_value &&
        decoder.object(*canvas_value, pointer_child(pointer, "canvas"), {"height", "width"})) {
        const auto canvas_pointer = pointer_child(pointer, "canvas");
        const auto* width_value = decoder.member(*canvas_value, "width", canvas_pointer);
        const auto* height_value = decoder.member(*canvas_value, "height", canvas_pointer);
        auto width = width_value ? decoder.unsigned_integer<std::uint32_t>(
                                       *width_value, pointer_child(canvas_pointer, "width"))
                                 : std::nullopt;
        auto height = height_value ? decoder.unsigned_integer<std::uint32_t>(
                                         *height_value, pointer_child(canvas_pointer, "height"))
                                   : std::nullopt;
        if (width && height && *width > 0 && *height > 0 &&
            *width <= max_reference_resolution_dimension &&
            *height <= max_reference_resolution_dimension)
            canvas = ReferenceResolution{*width, *height};
        else if (width && height)
            decoder.error(k_code_number, "Animation canvas dimensions are out of range.",
                          canvas_pointer);
    }
    auto default_motion =
        default_value ? decoder.id<AnimationMotionId>(*default_value,
                                                      pointer_child(pointer, "defaultMotionId"))
                      : std::nullopt;
    auto motions =
        motions_value
            ? decoder.array<SpriteAnimationMotion>(
                  *motions_value, pointer_child(pointer, "motions"),
                  [&](const jsoncons::json& motion_value,
                      const std::string& motion_pointer) -> std::optional<SpriteAnimationMotion> {
                      if (!decoder.object(motion_value, motion_pointer,
                                          {"frameSampling", "frames", "id", "kind", "markers",
                                           "sourceRange", "video"}))
                          return std::nullopt;
                      const auto* motion_id_value =
                          decoder.member(motion_value, "id", motion_pointer);
                      const auto* kind_value = decoder.member(motion_value, "kind", motion_pointer);
                      const auto* frames_value = json_access::member(motion_value, "frames");
                      auto motion_id =
                          motion_id_value
                              ? decoder.id<AnimationMotionId>(*motion_id_value,
                                                              pointer_child(motion_pointer, "id"))
                              : std::nullopt;
                      auto kind = kind_value
                                      ? decoder.string(*kind_value,
                                                       pointer_child(motion_pointer, "kind"), true)
                                      : std::nullopt;
                      if (kind && *kind != "sprite-sequence" && *kind != "video") {
                          decoder.error(
                              k_code_enum,
                              "Animation motion kind must be 'sprite-sequence' or 'video'.",
                              pointer_child(motion_pointer, "kind"));
                          kind.reset();
                      }
                      if (kind && *kind == "sprite-sequence" && !frames_value)
                          decoder.error(k_code_missing, "Missing required field 'frames'.",
                                        pointer_child(motion_pointer, "frames"));
                      auto frames =
                          kind && *kind == "sprite-sequence" && frames_value
                              ? decoder.array<SpriteAnimationFrame>(
                                    *frames_value, pointer_child(motion_pointer, "frames"),
                                    [&](const jsoncons::json& frame_value,
                                        const std::string& frame_pointer)
                                        -> std::optional<SpriteAnimationFrame> {
                                        if (!decoder.object(frame_value, frame_pointer,
                                                            {"durationMs", "image"}))
                                            return std::nullopt;
                                        const auto* image_value =
                                            decoder.member(frame_value, "image", frame_pointer);
                                        const auto* duration_value = decoder.member(
                                            frame_value, "durationMs", frame_pointer);
                                        auto image =
                                            image_value ? decode_reference<AssetId>(
                                                              decoder, *image_value,
                                                              pointer_child(frame_pointer, "image"),
                                                              "asset")
                                                        : std::nullopt;
                                        auto duration =
                                            duration_value
                                                ? decoder.unsigned_integer<std::uint64_t>(
                                                      *duration_value,
                                                      pointer_child(frame_pointer, "durationMs"))
                                                : std::nullopt;
                                        if (duration && *duration == 0) {
                                            decoder.error(
                                                k_code_number,
                                                "Animation frame duration must be positive.",
                                                pointer_child(frame_pointer, "durationMs"));
                                            duration.reset();
                                        }
                                        if (!image || !duration)
                                            return std::nullopt;
                                        return SpriteAnimationFrame{std::move(*image), *duration};
                                    })
                              : std::optional<std::vector<SpriteAnimationFrame>>{};
                      if (kind && *kind == "sprite-sequence" && frames && frames->empty()) {
                          decoder.error(k_code_missing,
                                        "Animation motion must contain at least one frame.",
                                        pointer_child(motion_pointer, "frames"));
                          frames.reset();
                      }
                      std::optional<AssetId> video;
                      std::optional<VideoAnimationSourceRange> source_range;
                      std::optional<VideoFrameSampling> frame_sampling;
                      if (kind && *kind == "video") {
                          if (frames_value)
                              decoder.error(k_code_unknown,
                                            "Video Animation motions do not admit sprite frames.",
                                            pointer_child(motion_pointer, "frames"));
                          const auto* video_value =
                              decoder.member(motion_value, "video", motion_pointer);
                          if (video_value)
                              video = decode_reference<AssetId>(
                                  decoder, *video_value, pointer_child(motion_pointer, "video"),
                                  "asset");
                          const auto* range_value =
                              json_access::member(motion_value, "sourceRange");
                          if (range_value &&
                              decoder.object(*range_value,
                                             pointer_child(motion_pointer, "sourceRange"),
                                             {"endMs", "startMs"})) {
                              const auto range_pointer =
                                  pointer_child(motion_pointer, "sourceRange");
                              const auto* start_value =
                                  decoder.member(*range_value, "startMs", range_pointer);
                              const auto* end_value =
                                  decoder.member(*range_value, "endMs", range_pointer);
                              auto start =
                                  start_value
                                      ? decoder.unsigned_integer<std::uint64_t>(
                                            *start_value, pointer_child(range_pointer, "startMs"))
                                      : std::nullopt;
                              auto end =
                                  end_value ? decoder.unsigned_integer<std::uint64_t>(
                                                  *end_value, pointer_child(range_pointer, "endMs"))
                                            : std::nullopt;
                              if (start && end && *end > *start)
                                  source_range = VideoAnimationSourceRange{*start, *end};
                              else if (start && end)
                                  decoder.error(k_code_number,
                                                "Video source range end must be after its start.",
                                                range_pointer);
                          }
                          if (const auto* sampling_value =
                                  json_access::member(motion_value, "frameSampling")) {
                              const auto sampling_pointer =
                                  pointer_child(motion_pointer, "frameSampling");
                              if (decoder.object(*sampling_value, sampling_pointer,
                                                 {"fps", "mode", "percent"})) {
                                  const auto* mode_value =
                                      decoder.member(*sampling_value, "mode", sampling_pointer);
                                  auto mode =
                                      mode_value
                                          ? decoder.string(*mode_value,
                                                           pointer_child(sampling_pointer, "mode"),
                                                           true)
                                          : std::nullopt;
                                  if (mode && *mode == "source") {
                                      if (json_access::member(*sampling_value, "fps") ||
                                          json_access::member(*sampling_value, "percent"))
                                          decoder.error(k_code_unknown,
                                                        "Source frame sampling does not admit fps "
                                                        "or percent.",
                                                        sampling_pointer);
                                      else
                                          frame_sampling = VideoFrameSampling{
                                              .mode = VideoFrameSamplingMode::Source};
                                  } else if (mode && *mode == "target-fps") {
                                      if (json_access::member(*sampling_value, "percent"))
                                          decoder.error(
                                              k_code_unknown,
                                              "Target FPS sampling does not admit percent.",
                                              pointer_child(sampling_pointer, "percent"));
                                      const auto* fps_value =
                                          decoder.member(*sampling_value, "fps", sampling_pointer);
                                      const auto fps_pointer =
                                          pointer_child(sampling_pointer, "fps");
                                      if (fps_value &&
                                          decoder.object(*fps_value, fps_pointer,
                                                         {"denominator", "numerator"})) {
                                          const auto* num_value =
                                              decoder.member(*fps_value, "numerator", fps_pointer);
                                          const auto* den_value = decoder.member(
                                              *fps_value, "denominator", fps_pointer);
                                          auto num =
                                              num_value
                                                  ? decoder.unsigned_integer<std::uint64_t>(
                                                        *num_value,
                                                        pointer_child(fps_pointer, "numerator"))
                                                  : std::nullopt;
                                          auto den =
                                              den_value
                                                  ? decoder.unsigned_integer<std::uint64_t>(
                                                        *den_value,
                                                        pointer_child(fps_pointer, "denominator"))
                                                  : std::nullopt;
                                          if (num && den && *num > 0 && *den > 0)
                                              frame_sampling = VideoFrameSampling{
                                                  .mode = VideoFrameSamplingMode::TargetFps,
                                                  .fps = VideoFrameRate{*num, *den}};
                                          else if (num && den)
                                              decoder.error(
                                                  k_code_number,
                                                  "Target FPS numerator and denominator must be "
                                                  "positive.",
                                                  fps_pointer);
                                      }
                                  } else if (mode && *mode == "retain-percent") {
                                      if (json_access::member(*sampling_value, "fps"))
                                          decoder.error(
                                              k_code_unknown,
                                              "Retain percent sampling does not admit fps.",
                                              pointer_child(sampling_pointer, "fps"));
                                      const auto* percent_value = decoder.member(
                                          *sampling_value, "percent", sampling_pointer);
                                      auto percent =
                                          percent_value
                                              ? decoder.unsigned_integer<std::uint32_t>(
                                                    *percent_value,
                                                    pointer_child(sampling_pointer, "percent"))
                                              : std::nullopt;
                                      if (percent && *percent >= 1 && *percent <= 100)
                                          frame_sampling = VideoFrameSampling{
                                              .mode = VideoFrameSamplingMode::RetainPercent,
                                              .percent = *percent};
                                      else if (percent)
                                          decoder.error(k_code_number,
                                                        "Retain percent must be between 1 and 100.",
                                                        pointer_child(sampling_pointer, "percent"));
                                  } else if (mode) {
                                      decoder.error(k_code_enum,
                                                    "Video frame sampling mode must be 'source', "
                                                    "'target-fps', or 'retain-percent'.",
                                                    pointer_child(sampling_pointer, "mode"));
                                  }
                              }
                          }
                      } else if (kind) {
                          if (json_access::member(motion_value, "video") ||
                              json_access::member(motion_value, "sourceRange") ||
                              json_access::member(motion_value, "frameSampling"))
                              decoder.error(k_code_unknown,
                                            "Sprite Animation motions do not admit video fields.",
                                            motion_pointer);
                      }
                      const auto* markers_value =
                          decoder.member(motion_value, "markers", motion_pointer);
                      auto markers =
                          markers_value
                              ? decoder.array<AnimationMarker>(
                                    *markers_value, pointer_child(motion_pointer, "markers"),
                                    [&](const jsoncons::json& marker,
                                        const std::string& marker_pointer)
                                        -> std::optional<AnimationMarker> {
                                        if (!decoder.object(marker, marker_pointer,
                                                            {"id", "timeMs"}))
                                            return std::nullopt;
                                        const auto* id_value =
                                            decoder.member(marker, "id", marker_pointer);
                                        const auto* time_value =
                                            decoder.member(marker, "timeMs", marker_pointer);
                                        auto id =
                                            id_value
                                                ? decoder.string(
                                                      *id_value,
                                                      pointer_child(marker_pointer, "id"), true)
                                                : std::nullopt;
                                        auto time =
                                            time_value
                                                ? decoder.unsigned_integer<std::uint64_t>(
                                                      *time_value,
                                                      pointer_child(marker_pointer, "timeMs"))
                                                : std::nullopt;
                                        if (!id || !time)
                                            return std::nullopt;
                                        return AnimationMarker{std::move(*id), *time};
                                    })
                              : std::nullopt;
                      if (!motion_id || !kind || !markers ||
                          (*kind == "sprite-sequence" && !frames) || (*kind == "video" && !video))
                          return std::nullopt;
                      SpriteAnimationMotion motion{std::move(*motion_id),
                                                   frames ? std::move(*frames)
                                                          : std::vector<SpriteAnimationFrame>{},
                                                   std::move(*markers)};
                      if (*kind == "video") {
                          motion.kind = AnimationMotionKind::Video;
                          motion.video = std::move(video);
                          motion.source_range = source_range;
                          motion.frame_sampling = frame_sampling;
                      }
                      return motion;
                  })
            : std::nullopt;
    if (!id || !canvas || !default_motion || !motions || motions->empty())
        return std::nullopt;
    return AnimationResource{std::move(*id), *canvas, std::move(*default_motion),
                             std::move(*motions)};
}

std::optional<LayoutStateShape> decode_layout_state_shape(Decoder& decoder,
                                                          const jsoncons::json& value,
                                                          std::string_view pointer, bool allow_any,
                                                          std::size_t max_depth, std::size_t depth)
{
    if (max_depth != 0 && depth > max_depth) {
        decoder.error("compiled.layout_shape_depth_exceeded",
                      "Layout shape nesting exceeds the maximum depth.", std::string(pointer));
        return std::nullopt;
    }
    if (!value.is_object()) {
        decoder.error(k_code_type, "Layout State Shape must be an object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* type_value = decoder.member(value, "type", pointer);
    auto type_name = type_value ? decoder.string(*type_value, pointer_child(pointer, "type"), true)
                                : std::nullopt;
    if (!type_name)
        return std::nullopt;

    const bool array = *type_name == "array";
    const bool object = *type_name == "object";
    const bool any = *type_name == "any";
    if (any && !allow_any) {
        decoder.error("compiled.layout_any_not_allowed",
                      "Type 'any' is permitted only inside Layout contract.hud declarations.",
                      pointer_child(pointer, "type"));
        return std::nullopt;
    }
    if (array) {
        if (!decoder.object(value, pointer,
                            {"defaultValue", "hasDefault", "items", "nullable", "type"}))
            return std::nullopt;
    } else if (object) {
        if (!decoder.object(value, pointer,
                            {"defaultValue", "fields", "hasDefault", "nullable", "type"}))
            return std::nullopt;
    } else if (!decoder.object(value, pointer,
                               {"defaultValue", "hasDefault", "nullable", "type"})) {
        return std::nullopt;
    }

    const auto* nullable_value = decoder.member(value, "nullable", pointer);
    const auto* has_default_value = decoder.member(value, "hasDefault", pointer);
    const auto* default_value = decoder.member(value, "defaultValue", pointer);
    auto nullable = nullable_value
                        ? decoder.boolean(*nullable_value, pointer_child(pointer, "nullable"))
                        : std::nullopt;
    auto has_default = has_default_value ? decoder.boolean(*has_default_value,
                                                           pointer_child(pointer, "hasDefault"))
                                         : std::nullopt;
    if (!nullable || !has_default || !default_value)
        return std::nullopt;

    LayoutStateShapeType type;
    if (*type_name == "boolean")
        type = LayoutStateShapeType::Boolean;
    else if (*type_name == "integer")
        type = LayoutStateShapeType::Integer;
    else if (*type_name == "number")
        type = LayoutStateShapeType::Number;
    else if (*type_name == "string")
        type = LayoutStateShapeType::String;
    else if (any)
        type = LayoutStateShapeType::Any;
    else if (array)
        type = LayoutStateShapeType::Array;
    else if (object)
        type = LayoutStateShapeType::Object;
    else {
        decoder.error(k_code_variant, "Unknown Layout State Shape type '" + *type_name + "'.",
                      pointer_child(pointer, "type"));
        return std::nullopt;
    }

    LayoutStateShape shape{.type = type,
                           .nullable = *nullable,
                           .default_value = std::nullopt,
                           .items = {},
                           .fields = {}};
    if (*has_default) {
        auto decoded = decode_persistable_value(decoder, *default_value,
                                                pointer_child(pointer, "defaultValue"));
        if (!decoded)
            return std::nullopt;
        shape.default_value = std::move(*decoded);
    } else if (!default_value->is_null()) {
        decoder.error("compiled.layout_state_default_presence",
                      "Layout State Shape without a default must encode defaultValue as null",
                      pointer_child(pointer, "defaultValue"));
        return std::nullopt;
    }

    if (array) {
        const auto* items_value = decoder.member(value, "items", pointer);
        auto items = items_value ? decode_layout_state_shape(decoder, *items_value,
                                                             pointer_child(pointer, "items"),
                                                             allow_any, max_depth, depth + 1)
                                 : std::nullopt;
        if (!items)
            return std::nullopt;
        shape.items.push_back(std::move(*items));
    } else if (object) {
        const auto* fields_value = decoder.member(value, "fields", pointer);
        auto fields =
            fields_value
                ? decoder.array<LayoutStateObjectField>(
                      *fields_value, pointer_child(pointer, "fields"),
                      [&](const jsoncons::json& field, const std::string& field_pointer)
                          -> std::optional<LayoutStateObjectField> {
                          if (!decoder.object(field, field_pointer, {"id", "required", "shape"}))
                              return std::nullopt;
                          const auto* id_value = decoder.member(field, "id", field_pointer);
                          const auto* required_value =
                              decoder.member(field, "required", field_pointer);
                          const auto* shape_value = decoder.member(field, "shape", field_pointer);
                          auto id = id_value
                                        ? decoder.string(*id_value,
                                                         pointer_child(field_pointer, "id"), true)
                                        : std::nullopt;
                          auto required =
                              required_value
                                  ? decoder.boolean(*required_value,
                                                    pointer_child(field_pointer, "required"))
                                  : std::nullopt;
                          auto child =
                              shape_value
                                  ? decode_layout_state_shape(decoder, *shape_value,
                                                              pointer_child(field_pointer, "shape"),
                                                              allow_any, max_depth, depth + 1)
                                  : std::nullopt;
                          if (!id || !required || !child)
                              return std::nullopt;
                          LayoutStateObjectField result{
                              .id = std::move(*id), .required = *required, .shape = {}};
                          result.shape.push_back(std::move(*child));
                          return result;
                      })
                : std::nullopt;
        if (!fields)
            return std::nullopt;
        shape.fields = std::move(*fields);
    }

    if (!layout_state_shape_valid(shape, allow_any, max_depth)) {
        decoder.error("compiled.layout_state_shape_invalid",
                      "Layout State Shape defaults or recursive members are invalid",
                      std::string(pointer));
        return std::nullopt;
    }
    return shape;
}

std::optional<LayoutHudContract>
decode_layout_hud_contract(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"events", "fields"}))
        return std::nullopt;
    const auto* fields_value = decoder.member(value, "fields", pointer);
    const auto* events_value = decoder.member(value, "events", pointer);
    auto fields =
        fields_value
            ? decoder.array<LayoutHudFieldDefinition>(
                  *fields_value, pointer_child(pointer, "fields"),
                  [&](const jsoncons::json& field,
                      const std::string& field_pointer) -> std::optional<LayoutHudFieldDefinition> {
                      if (!decoder.object(field, field_pointer, {"id", "shape"}))
                          return std::nullopt;
                      const auto* id_value = decoder.member(field, "id", field_pointer);
                      const auto* shape_value = decoder.member(field, "shape", field_pointer);
                      auto id = id_value ? decoder.string(*id_value,
                                                          pointer_child(field_pointer, "id"), true)
                                         : std::nullopt;
                      auto shape =
                          shape_value
                              ? decode_layout_state_shape(decoder, *shape_value,
                                                          pointer_child(field_pointer, "shape"),
                                                          true, max_hud_shape_depth, 1)
                              : std::nullopt;
                      if (!id || !shape)
                          return std::nullopt;
                      return LayoutHudFieldDefinition{std::move(*id), std::move(*shape)};
                  })
            : std::nullopt;
    auto events =
        events_value
            ? decoder.array<LayoutHudEventDefinition>(
                  *events_value, pointer_child(pointer, "events"),
                  [&](const jsoncons::json& event,
                      const std::string& event_pointer) -> std::optional<LayoutHudEventDefinition> {
                      if (!decoder.object(event, event_pointer, {"fields", "id"}))
                          return std::nullopt;
                      const auto* id_value = decoder.member(event, "id", event_pointer);
                      const auto* event_fields_value =
                          decoder.member(event, "fields", event_pointer);
                      auto id = id_value ? decoder.string(*id_value,
                                                          pointer_child(event_pointer, "id"), true)
                                         : std::nullopt;
                      auto event_fields =
                          event_fields_value
                              ? decoder.array<LayoutHudEventFieldDefinition>(
                                    *event_fields_value, pointer_child(event_pointer, "fields"),
                                    [&](const jsoncons::json& field,
                                        const std::string& field_pointer)
                                        -> std::optional<LayoutHudEventFieldDefinition> {
                                        if (!decoder.object(field, field_pointer,
                                                            {"id", "required", "shape"}))
                                            return std::nullopt;
                                        const auto* fid_value =
                                            decoder.member(field, "id", field_pointer);
                                        const auto* required_value =
                                            decoder.member(field, "required", field_pointer);
                                        const auto* fshape_value =
                                            decoder.member(field, "shape", field_pointer);
                                        auto fid =
                                            fid_value
                                                ? decoder.string(*fid_value,
                                                                 pointer_child(field_pointer, "id"),
                                                                 true)
                                                : std::nullopt;
                                        auto required =
                                            required_value
                                                ? decoder.boolean(
                                                      *required_value,
                                                      pointer_child(field_pointer, "required"))
                                                : std::nullopt;
                                        auto fshape =
                                            fshape_value
                                                ? decode_layout_state_shape(
                                                      decoder, *fshape_value,
                                                      pointer_child(field_pointer, "shape"), true,
                                                      max_hud_shape_depth, 1)
                                                : std::nullopt;
                                        if (!fid || !required || !fshape)
                                            return std::nullopt;
                                        return LayoutHudEventFieldDefinition{
                                            std::move(*fid), *required, std::move(*fshape)};
                                    })
                              : std::nullopt;
                      if (!id || !event_fields)
                          return std::nullopt;
                      return LayoutHudEventDefinition{std::move(*id), std::move(*event_fields)};
                  })
            : std::nullopt;
    if (!fields || !events)
        return std::nullopt;
    LayoutHudContract hud{std::move(*fields), std::move(*events)};
    Diagnostics diagnostics;
    if (!layout_hud_contract_valid(hud, &diagnostics, pointer)) {
        for (const auto& issue : diagnostics)
            decoder.error(issue.code, issue.message, issue.source_path);
        return std::nullopt;
    }
    return hud;
}

std::optional<LayoutResource> decode_layout(Decoder& decoder, const jsoncons::json& value,
                                            std::string_view pointer)
{
    if (!decoder.object(value, pointer,
                        {"contract", "dependencies", "id", "kind", "lua", "mount", "rcss", "rml",
                         "scalePolicy", "script", "target"}))
        return std::nullopt;
    const auto* id_value = decoder.member(value, "id", pointer);
    const auto* kind_value = decoder.member(value, "kind", pointer);
    const auto* target_value = decoder.member(value, "target", pointer);
    const auto* scale_policy_value = decoder.member(value, "scalePolicy", pointer);
    const auto* contract_value = json_access::member(value, "contract");
    const auto* rml_value = decoder.member(value, "rml", pointer);
    const auto* rcss_value = decoder.member(value, "rcss", pointer);
    const auto* lua_value = decoder.member(value, "lua", pointer);
    const auto* dependencies_value = decoder.member(value, "dependencies", pointer);
    const auto* mount_value = decoder.member(value, "mount", pointer);
    const auto* script_value = decoder.member(value, "script", pointer);
    auto id =
        id_value ? decoder.id<LayoutId>(*id_value, pointer_child(pointer, "id")) : std::nullopt;
    auto kind = kind_value
                    ? decoder.enumeration<LayoutKind>(
                          *kind_value, pointer_child(pointer, "kind"),
                          {{"document", LayoutKind::Document}, {"fragment", LayoutKind::Fragment}})
                    : std::nullopt;
    auto target =
        target_value
            ? decoder.enumeration<LayoutTarget>(*target_value, pointer_child(pointer, "target"),
                                                {{"default-ui", LayoutTarget::DefaultUi},
                                                 {"dialogue-ui", LayoutTarget::DialogueUi},
                                                 {"scene-overlay", LayoutTarget::SceneOverlay},
                                                 {"room-overlay", LayoutTarget::RoomOverlay},
                                                 {"menu-ui", LayoutTarget::MenuUi},
                                                 {"custom-overlay", LayoutTarget::CustomOverlay}})
            : std::nullopt;
    std::optional<LayoutScalePolicy> scale_policy;
    if (scale_policy_value &&
        decoder.object(*scale_policy_value, pointer_child(pointer, "scalePolicy"),
                       {"text", "ui"})) {
        const auto policy_pointer = pointer_child(pointer, "scalePolicy");
        const auto* ui_value = decoder.member(*scale_policy_value, "ui", policy_pointer);
        const auto* text_value = decoder.member(*scale_policy_value, "text", policy_pointer);
        auto ui = ui_value ? decoder.enumeration<LayoutScaleInheritance>(
                                 *ui_value, pointer_child(policy_pointer, "ui"),
                                 {{"inherit", LayoutScaleInheritance::Inherit},
                                  {"ignore", LayoutScaleInheritance::Ignore}})
                           : std::nullopt;
        auto text = text_value ? decoder.enumeration<LayoutScaleInheritance>(
                                     *text_value, pointer_child(policy_pointer, "text"),
                                     {{"inherit", LayoutScaleInheritance::Inherit},
                                      {"ignore", LayoutScaleInheritance::Ignore}})
                               : std::nullopt;
        if (ui && text)
            scale_policy = LayoutScalePolicy{*ui, *text};
    }
    std::optional<LayoutContract> contract = LayoutContract{};
    if (contract_value && decoder.object(*contract_value, pointer_child(pointer, "contract"),
                                         {"feeds", "hud", "inputs", "signals", "state"})) {
        const auto contract_pointer = pointer_child(pointer, "contract");
        const auto* feeds_value = decoder.member(*contract_value, "feeds", contract_pointer);
        const auto* hud_value = decoder.member(*contract_value, "hud", contract_pointer);
        const auto* inputs_value = decoder.member(*contract_value, "inputs", contract_pointer);
        const auto* signals_value = decoder.member(*contract_value, "signals", contract_pointer);
        const auto* state_value = decoder.member(*contract_value, "state", contract_pointer);
        auto decode_shape =
            [&](const jsoncons::json& item, const std::string& item_pointer,
                bool allow_required) -> std::optional<std::pair<LayoutContractValueShape, bool>> {
            if (allow_required) {
                if (!decoder.object(item, item_pointer, {"id", "nullable", "required", "type"}))
                    return std::nullopt;
            } else if (!decoder.object(item, item_pointer,
                                       {"defaultValue", "hasDefault", "id", "nullable", "type"})) {
                return std::nullopt;
            }
            const auto* type_value = decoder.member(item, "type", item_pointer);
            const auto* nullable_value = decoder.member(item, "nullable", item_pointer);
            auto type = type_value ? decoder.enumeration<LayoutContractValueType>(
                                         *type_value, pointer_child(item_pointer, "type"),
                                         {{"boolean", LayoutContractValueType::Boolean},
                                          {"integer", LayoutContractValueType::Integer},
                                          {"number", LayoutContractValueType::Number},
                                          {"string", LayoutContractValueType::String}})
                                   : std::nullopt;
            auto nullable =
                nullable_value
                    ? decoder.boolean(*nullable_value, pointer_child(item_pointer, "nullable"))
                    : std::nullopt;
            bool required = true;
            if (allow_required) {
                const auto* required_value = decoder.member(item, "required", item_pointer);
                auto decoded_required =
                    required_value
                        ? decoder.boolean(*required_value, pointer_child(item_pointer, "required"))
                        : std::nullopt;
                if (!decoded_required)
                    return std::nullopt;
                required = *decoded_required;
            }
            if (!type || !nullable)
                return std::nullopt;
            return std::pair{LayoutContractValueShape{*type, *nullable}, required};
        };
        std::optional<std::vector<LayoutInputDefinition>> inputs;
        if (inputs_value) {
            inputs = decoder.array<LayoutInputDefinition>(
                *inputs_value, pointer_child(contract_pointer, "inputs"),
                [&](const jsoncons::json& item,
                    const std::string& item_pointer) -> std::optional<LayoutInputDefinition> {
                    auto shape = decode_shape(item, item_pointer, false);
                    const auto* id_value = decoder.member(item, "id", item_pointer);
                    const auto* has_default_value =
                        decoder.member(item, "hasDefault", item_pointer);
                    const auto* default_value = decoder.member(item, "defaultValue", item_pointer);
                    auto input_id = id_value ? decoder.id<LayoutInputId>(
                                                   *id_value, pointer_child(item_pointer, "id"))
                                             : std::nullopt;
                    auto has_default =
                        has_default_value
                            ? decoder.boolean(*has_default_value,
                                              pointer_child(item_pointer, "hasDefault"))
                            : std::nullopt;
                    std::optional<RuntimeValue> decoded_default;
                    bool default_ok = default_value != nullptr;
                    if (default_value && has_default && *has_default) {
                        decoded_default =
                            decode_runtime_value(decoder, *default_value,
                                                 pointer_child(item_pointer, "defaultValue"), true);
                        default_ok = decoded_default.has_value();
                    } else if (default_value && has_default && !*has_default) {
                        default_ok = default_value->is_null();
                        if (!default_ok)
                            decoder.error(
                                "compiled.layout_contract_default_presence",
                                pointer_child(item_pointer, "defaultValue"),
                                "Layout input without a default must encode defaultValue as null");
                    }
                    if (!shape || !input_id || !has_default || !default_ok ||
                        (decoded_default &&
                         !layout_contract_value_matches(shape->first, *decoded_default))) {
                        if (decoded_default && shape &&
                            !layout_contract_value_matches(shape->first, *decoded_default))
                            decoder.error("compiled.layout_contract_default_type",
                                          pointer_child(item_pointer, "defaultValue"),
                                          "Layout input default does not match its declared type");
                        return std::nullopt;
                    }
                    return LayoutInputDefinition{std::move(*input_id), shape->first,
                                                 std::move(decoded_default)};
                });
        }
        std::optional<std::vector<LayoutSignalDefinition>> signals;
        if (signals_value) {
            signals = decoder.array<LayoutSignalDefinition>(
                *signals_value, pointer_child(contract_pointer, "signals"),
                [&](const jsoncons::json& item,
                    const std::string& item_pointer) -> std::optional<LayoutSignalDefinition> {
                    if (!decoder.object(item, item_pointer, {"fields", "id"}))
                        return std::nullopt;
                    const auto* id_value = decoder.member(item, "id", item_pointer);
                    const auto* fields_value = decoder.member(item, "fields", item_pointer);
                    auto signal_id = id_value ? decoder.id<LayoutSignalId>(
                                                    *id_value, pointer_child(item_pointer, "id"))
                                              : std::nullopt;
                    auto fields =
                        fields_value
                            ? decoder.array<LayoutSignalFieldDefinition>(
                                  *fields_value, pointer_child(item_pointer, "fields"),
                                  [&](const jsoncons::json& field, const std::string& field_pointer)
                                      -> std::optional<LayoutSignalFieldDefinition> {
                                      auto shape = decode_shape(field, field_pointer, true);
                                      const auto* field_id_value =
                                          decoder.member(field, "id", field_pointer);
                                      auto field_id = field_id_value
                                                          ? decoder.id<LayoutSignalFieldId>(
                                                                *field_id_value,
                                                                pointer_child(field_pointer, "id"))
                                                          : std::nullopt;
                                      if (!shape || !field_id)
                                          return std::nullopt;
                                      return LayoutSignalFieldDefinition{
                                          std::move(*field_id), shape->first, shape->second};
                                  })
                            : std::nullopt;
                    if (!signal_id || !fields)
                        return std::nullopt;
                    return LayoutSignalDefinition{std::move(*signal_id), std::move(*fields)};
                });
        }
        std::optional<LayoutStateShape> state;
        bool state_ok = state_value != nullptr;
        if (state_value && !state_value->is_null()) {
            state = decode_layout_state_shape(decoder, *state_value,
                                              pointer_child(contract_pointer, "state"));
            state_ok = state.has_value();
        }
        std::optional<LayoutHudContract> hud;
        bool hud_ok = hud_value != nullptr;
        if (hud_value && !hud_value->is_null()) {
            hud = decode_layout_hud_contract(decoder, *hud_value,
                                             pointer_child(contract_pointer, "hud"));
            hud_ok = hud.has_value();
        }
        std::optional<std::vector<LayoutFeedPortDefinition>> feeds;
        if (feeds_value) {
            feeds = decoder.array<LayoutFeedPortDefinition>(
                *feeds_value, pointer_child(contract_pointer, "feeds"),
                [&](const jsoncons::json& item,
                    const std::string& item_pointer) -> std::optional<LayoutFeedPortDefinition> {
                    if (!decoder.object(item, item_pointer, {"forwardInput", "id"}))
                        return std::nullopt;
                    const auto* forward_value = decoder.member(item, "forwardInput", item_pointer);
                    const auto forward =
                        forward_value ? decoder.boolean(*forward_value,
                                                        pointer_child(item_pointer, "forwardInput"))
                                      : std::nullopt;
                    const auto* id_value = decoder.member(item, "id", item_pointer);
                    auto port_id = id_value ? decoder.id<LayoutSignalId>(
                                                  *id_value, pointer_child(item_pointer, "id"))
                                            : std::nullopt;
                    if (!port_id || !forward)
                        return std::nullopt;
                    return LayoutFeedPortDefinition{port_id->text(), *forward};
                });
            if (feeds) {
                Diagnostics feed_diagnostics;
                if (!layout_feed_contract_valid(*feeds, &feed_diagnostics,
                                                pointer_child(contract_pointer, "feeds"))) {
                    for (const auto& issue : feed_diagnostics)
                        decoder.error(issue.code, issue.source_path, issue.message);
                    feeds.reset();
                }
            }
        }
        if (inputs && signals && state_ok && hud_ok && feeds)
            contract = LayoutContract{std::move(*inputs), std::move(*signals), std::move(state),
                                      std::move(hud), std::move(*feeds)};
    }
    auto rml = rml_value ? decode_layout_source(decoder, *rml_value, pointer_child(pointer, "rml"))
                         : std::nullopt;
    auto rcss = rcss_value
                    ? decode_layout_source(decoder, *rcss_value, pointer_child(pointer, "rcss"))
                    : std::nullopt;
    auto lua = lua_value ? decode_layout_source(decoder, *lua_value, pointer_child(pointer, "lua"))
                         : std::nullopt;
    if (lua && std::holds_alternative<AssetLayoutSource>(*lua)) {
        decoder.error("compiled_project.invalid_layout_lua_source",
                      "Layout Lua source must be inline in compiled data; Project file source is "
                      "projected before compilation.",
                      pointer_child(pointer, "lua"));
        lua.reset();
    }
    std::optional<LayoutDependencies> dependencies;
    if (dependencies_value &&
        decoder.object(*dependencies_value, pointer_child(pointer, "dependencies"),
                       {"fonts", "images", "materials", "scripts", "stylesheets", "data"})) {
        const auto dependency_pointer = pointer_child(pointer, "dependencies");
        auto decode_assets = [&](std::string_view key) -> std::optional<std::vector<AssetId>> {
            const auto* collection = decoder.member(*dependencies_value, key, dependency_pointer);
            return collection
                       ? decoder.array<AssetId>(
                             *collection, pointer_child(dependency_pointer, key),
                             [&](const jsoncons::json& reference, const std::string& item_pointer) {
                                 return decode_reference<AssetId>(decoder, reference, item_pointer,
                                                                  "asset");
                             })
                       : std::nullopt;
        };
        auto fonts = decode_assets("fonts");
        auto images = decode_assets("images");
        const auto* script_collection =
            decoder.member(*dependencies_value, "scripts", dependency_pointer);
        auto scripts = script_collection
                           ? decoder.array<std::string>(
                                 *script_collection, pointer_child(dependency_pointer, "scripts"),
                                 [&](const jsoncons::json& value, const std::string& item_pointer) {
                                     return decoder.string(value, item_pointer);
                                 })
                           : std::nullopt;
        auto stylesheets = decode_assets("stylesheets");
        auto data = decode_assets("data");
        const auto* material_collection =
            decoder.member(*dependencies_value, "materials", dependency_pointer);
        auto materials =
            material_collection
                ? decoder.array<MaterialApplication>(
                      *material_collection, pointer_child(dependency_pointer, "materials"),
                      [&](const jsoncons::json& value,
                          const std::string& item_pointer) -> std::optional<MaterialApplication> {
                          if (!decoder.object(
                                  value, item_pointer,
                                  {"material", "materialParameters", "materialTextures"}))
                              return std::nullopt;
                          const auto* material = decoder.member(value, "material", item_pointer);
                          const auto* parameters = json_access::member(value, "materialParameters");
                          const auto* textures = json_access::member(value, "materialTextures");
                          if (!material)
                              return std::nullopt;
                          auto application = jsoncons::json::object({
                              {"material", *material},
                              {"parameters", parameters ? *parameters : jsoncons::json::array()},
                              {"textures", textures ? *textures : jsoncons::json::array()},
                          });
                          return decode_material_application(decoder, application, item_pointer);
                      })
                : std::nullopt;
        if (fonts && images && materials && scripts && stylesheets && data)
            dependencies = LayoutDependencies{std::move(*fonts),       std::move(*images),
                                              std::move(*materials),   std::move(*scripts),
                                              std::move(*stylesheets), std::move(*data)};
    }
    std::optional<std::string> default_parent;
    std::optional<bool> scoped_styles;
    bool mount_ok = false;
    if (mount_value && decoder.object(*mount_value, pointer_child(pointer, "mount"),
                                      {"defaultParent", "scopedStyles"})) {
        const auto mount_pointer = pointer_child(pointer, "mount");
        const auto* parent_value = decoder.member(*mount_value, "defaultParent", mount_pointer);
        const auto* scoped_value = decoder.member(*mount_value, "scopedStyles", mount_pointer);
        bool parent_ok = parent_value != nullptr;
        if (parent_value && !parent_value->is_null()) {
            default_parent =
                decoder.string(*parent_value, pointer_child(mount_pointer, "defaultParent"));
            parent_ok = default_parent.has_value();
        }
        scoped_styles = scoped_value ? decoder.boolean(*scoped_value,
                                                       pointer_child(mount_pointer, "scopedStyles"))
                                     : std::nullopt;
        mount_ok = parent_ok && scoped_styles.has_value();
    }
    std::optional<bool> script_enabled;
    std::optional<std::string> script_namespace;
    bool script_ok = false;
    if (script_value &&
        decoder.object(*script_value, pointer_child(pointer, "script"), {"enabled", "namespace"})) {
        const auto script_pointer = pointer_child(pointer, "script");
        const auto* enabled_value = decoder.member(*script_value, "enabled", script_pointer);
        const auto* namespace_value = decoder.member(*script_value, "namespace", script_pointer);
        script_enabled = enabled_value ? decoder.boolean(*enabled_value,
                                                         pointer_child(script_pointer, "enabled"))
                                       : std::nullopt;
        bool namespace_ok = namespace_value != nullptr;
        if (namespace_value && !namespace_value->is_null()) {
            script_namespace =
                decoder.string(*namespace_value, pointer_child(script_pointer, "namespace"));
            namespace_ok = script_namespace.has_value();
        }
        script_ok = script_enabled.has_value() && namespace_ok;
    }
    if (!id || !kind || !target || !scale_policy || !contract || !rml || !rcss || !lua ||
        !dependencies || !mount_ok || !script_ok)
        return std::nullopt;
    return LayoutResource{std::move(*id),
                          *kind,
                          *target,
                          *scale_policy,
                          std::move(*contract),
                          std::move(*rml),
                          std::move(*rcss),
                          std::move(*lua),
                          std::move(*dependencies),
                          std::move(default_parent),
                          *scoped_styles,
                          *script_enabled,
                          std::move(script_namespace)};
}

std::optional<ScriptResource> decode_script(Decoder& decoder, const jsoncons::json& value,
                                            std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"id", "source"}))
        return std::nullopt;
    const auto* id_value = decoder.member(value, "id", pointer);
    const auto* source_value = decoder.member(value, "source", pointer);
    auto id =
        id_value ? decoder.id<ScriptId>(*id_value, pointer_child(pointer, "id")) : std::nullopt;
    auto source = source_value ? decode_script_source(decoder, *source_value,
                                                      pointer_child(pointer, "source"))
                               : std::nullopt;
    return id && source
               ? std::optional<ScriptResource>(ScriptResource{std::move(*id), std::move(*source)})
               : std::nullopt;
}

} // namespace noveltea::core::compiled::wire::detail

namespace noveltea::core {

Result<compiled::LocalizationCatalog, Diagnostics>
decode_localization_catalog_json(std::string_view text, std::string source_path)
{
    std::string error;
    auto parsed = json_access::parse(text, &error);
    if (!parsed) {
        return Result<compiled::LocalizationCatalog, Diagnostics>::failure(Diagnostics{Diagnostic{
            .code = std::string(compiled::wire::detail::k_code_type),
            .message = error.empty() ? "Expected an object." : std::move(error),
            .severity = ErrorSeverity::Error,
            .source_path = std::move(source_path),
            .json_pointer = {},
        }});
    }
    auto document = std::move(*parsed);
    std::string locale = "invalid";
    if (const auto* found = json_access::member(document, "locale")) {
        if (const auto decoded_locale = json_access::get<std::string>(*found))
            locale = *decoded_locale;
    }
    auto wrapper = jsoncons::json::object(
        {{"sourceLocale", locale},
         {"defaultLocale", locale},
         {"locales",
          jsoncons::json::array({jsoncons::json::object({
              {"locale", locale},
              {"parentLocale", jsoncons::json::null()},
              {"supported", true},
              {"nativeName", locale},
              {"displayName", locale},
              {"rightToLeft", false},
              {"fontStack", jsoncons::json::array()},
              {"pluralCategories", jsoncons::json::array({"other"})},
              {"pluralRules", jsoncons::json::array()},
              {"numberFormat", jsoncons::json::object({
                                   {"decimalSeparator", "."},
                                   {"groupSeparator", ","},
                                   {"primaryGroupSize", 3},
                                   {"secondaryGroupSize", 3},
                                   {"digits", jsoncons::json::array({"0", "1", "2", "3", "4", "5",
                                                                     "6", "7", "8", "9"})},
                               })},
          })})},
         {"catalogs", jsoncons::json::array({std::move(document)})}});
    compiled::wire::detail::Decoder decoder(std::move(source_path));
    auto localization =
        compiled::wire::detail::decode_localization(decoder, wrapper, "/localization");
    auto diagnostics = decoder.take_diagnostics();
    if (!localization || !diagnostics.empty() || localization->catalogs.size() != 1)
        return Result<compiled::LocalizationCatalog, Diagnostics>::failure(std::move(diagnostics));
    return Result<compiled::LocalizationCatalog, Diagnostics>::success(
        std::move(localization->catalogs.front()));
}

} // namespace noveltea::core
