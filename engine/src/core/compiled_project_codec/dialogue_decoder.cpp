#include "internal.hpp"
#include "../audio_loop_codec.hpp"

namespace noveltea::core::compiled::wire::detail {

namespace {

template<class T, class Decode>
bool decode_optional_array(Decoder& decoder, const jsoncons::json& value, std::string_view pointer,
                           std::string_view name, std::vector<T>& result, Decode&& decode)
{
    const auto* member = json_access::member(value, name);
    if (member == nullptr)
        return true;
    auto decoded =
        decoder.array<T>(*member, pointer_child(pointer, name), std::forward<Decode>(decode));
    if (!decoded)
        return false;
    result = std::move(*decoded);
    return true;
}

bool decode_optional_boolean(Decoder& decoder, const jsoncons::json& value,
                             std::string_view pointer, std::string_view name,
                             std::optional<bool>& result)
{
    const auto* member = json_access::member(value, name);
    if (member == nullptr)
        return true;
    result = decoder.boolean(*member, pointer_child(pointer, name));
    return result.has_value();
}

bool decode_continuation_policy(Decoder& decoder, const jsoncons::json& value,
                                std::string_view pointer, InterruptContinuationPolicy& result)
{
    const auto* member = json_access::member(value, "interruptContinuations");
    if (member == nullptr)
        return true;
    auto policy = decoder.enumeration<InterruptContinuationPolicy>(
        *member, pointer_child(pointer, "interruptContinuations"),
        {{"preserve", InterruptContinuationPolicy::Preserve},
         {"discard-current", InterruptContinuationPolicy::DiscardCurrent},
         {"discard-all", InterruptContinuationPolicy::DiscardAll}});
    if (!policy)
        return false;
    result = *policy;
    return true;
}

template<class Id>
std::optional<Id> decode_member_id(Decoder& decoder, const jsoncons::json& value,
                                   std::string_view pointer, std::string_view name)
{
    const auto* member = decoder.member(value, name, pointer);
    return member ? decoder.id<Id>(*member, pointer_child(pointer, name)) : std::nullopt;
}

std::optional<DialogueInterruptTarget>
decode_interrupt_target(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected a Line Interrupt target object.",
                      std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "block") {
        decoder.object(value, pointer, {"blockId", "kind"});
        auto block = decode_member_id<DialogueBlockId>(decoder, value, pointer, "blockId");
        return block ? std::optional<DialogueInterruptTarget>(
                           DialogueInterruptBlockTarget{std::move(*block)})
                     : std::nullopt;
    }
    if (*kind == "handoff") {
        decoder.object(value, pointer, {"kind", "payload", "resumeBlockId"});
        auto block = decode_member_id<DialogueBlockId>(decoder, value, pointer, "resumeBlockId");
        std::optional<GameplayValueOperand> payload;
        if (const auto* member = json_access::member(value, "payload")) {
            payload =
                decode_gameplay_value_operand(decoder, *member, pointer_child(pointer, "payload"));
            if (!payload)
                return std::nullopt;
        }
        return block ? std::optional<DialogueInterruptTarget>(
                           DialogueInterruptHandoffTarget{std::move(*block), std::move(payload)})
                     : std::nullopt;
    }
    decoder.error(k_code_variant, "Unknown Line Interrupt target variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<DialogueInterruptRoute>
decode_interrupt_route(Decoder& decoder, const jsoncons::json& value, const std::string& pointer)
{
    if (!decoder.object(value, pointer,
                        {"canReturn", "condition", "dismissSource", "effects", "id", "target"}))
        return std::nullopt;
    auto id = decode_member_id<DialogueInterruptRouteId>(decoder, value, pointer, "id");
    bool condition_ok = false;
    auto condition = decode_optional_condition(decoder, value, pointer, condition_ok);
    const auto* effects_value = decoder.member(value, "effects", pointer);
    auto effects = effects_value ? decode_gameplay_commands(decoder, *effects_value,
                                                            pointer_child(pointer, "effects"))
                                 : std::nullopt;
    const auto* target_value = decoder.member(value, "target", pointer);
    auto target = target_value ? decode_interrupt_target(decoder, *target_value,
                                                         pointer_child(pointer, "target"))
                               : std::nullopt;
    std::optional<bool> dismiss = false;
    std::optional<bool> returnable = false;
    if (!decode_optional_boolean(decoder, value, pointer, "dismissSource", dismiss) ||
        !decode_optional_boolean(decoder, value, pointer, "canReturn", returnable) || !id ||
        !condition_ok || !effects || !target)
        return std::nullopt;
    return DialogueInterruptRoute{std::move(*id), std::move(condition), std::move(*effects),
                                  *dismiss,       *returnable,          std::move(*target)};
}

bool decode_interrupt_routes(Decoder& decoder, const jsoncons::json& value,
                             std::string_view pointer, std::vector<DialogueInterruptRoute>& result)
{
    return decode_optional_array(
        decoder, value, pointer, "routes", result,
        [&](const jsoncons::json& route, const std::string& route_pointer) {
            return decode_interrupt_route(decoder, route, route_pointer);
        });
}

bool decode_interrupt_overrides(Decoder& decoder, const jsoncons::json& value,
                                std::string_view pointer,
                                std::vector<DialogueInterruptOverride>& result)
{
    return decode_optional_array(
        decoder, value, pointer, "interrupts", result,
        [&](const jsoncons::json& item,
            const std::string& item_pointer) -> std::optional<DialogueInterruptOverride> {
            if (!decoder.object(item, item_pointer, {"disabled", "interruptId", "routes"}))
                return std::nullopt;
            auto id =
                decode_member_id<DialogueInterruptId>(decoder, item, item_pointer, "interruptId");
            std::optional<bool> disabled = false;
            std::vector<DialogueInterruptRoute> routes;
            if (!decode_optional_boolean(decoder, item, item_pointer, "disabled", disabled) ||
                !decode_interrupt_routes(decoder, item, item_pointer, routes) || !id)
                return std::nullopt;
            return DialogueInterruptOverride{std::move(*id), *disabled, std::move(routes)};
        });
}

std::optional<DialogueInterruptSource>
decode_interrupt_source(Decoder& decoder, const jsoncons::json& value, const std::string& pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected a Line Interrupt source object.", pointer);
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "input-action") {
        decoder.object(value, pointer, {"action", "kind"});
        const auto* member = decoder.member(value, "action", pointer);
        auto action =
            member ? decoder.string(*member, pointer_child(pointer, "action"), true) : std::nullopt;
        return action ? std::optional<DialogueInterruptSource>(
                            DialogueInterruptInputActionSource{std::move(*action)})
                      : std::nullopt;
    }
    if (*kind == "dialogue-control") {
        decoder.object(value, pointer, {"kind"});
        return DialogueInterruptSource{DialogueInterruptControlSource{}};
    }
    if (*kind == "layout-signal") {
        decoder.object(value, pointer, {"kind", "layout", "signalId"});
        const auto* member = decoder.member(value, "layout", pointer);
        auto layout = member ? decode_reference<LayoutId>(
                                   decoder, *member, pointer_child(pointer, "layout"), "layout")
                             : std::nullopt;
        auto signal = decode_member_id<LayoutSignalId>(decoder, value, pointer, "signalId");
        return layout && signal
                   ? std::optional<DialogueInterruptSource>(DialogueInterruptLayoutSignalSource{
                         std::move(*layout), std::move(*signal)})
                   : std::nullopt;
    }
    decoder.error(k_code_variant, "Unknown Line Interrupt source variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

bool decode_interrupt_definitions(Decoder& decoder, const jsoncons::json& value,
                                  std::string_view pointer,
                                  std::vector<DialogueInterruptDefinition>& result)
{
    return decode_optional_array(
        decoder, value, pointer, "interrupts", result,
        [&](const jsoncons::json& item,
            const std::string& item_pointer) -> std::optional<DialogueInterruptDefinition> {
            if (!decoder.object(
                    item, item_pointer,
                    {"hideFromBuiltIn", "icon", "id", "label", "payload", "routes", "sources"}))
                return std::nullopt;
            auto id = decode_member_id<DialogueInterruptId>(decoder, item, item_pointer, "id");
            std::optional<TextContent> label;
            if (const auto* label_value = json_access::member(item, "label")) {
                label = decode_text(decoder, *label_value, pointer_child(item_pointer, "label"));
                if (!label)
                    return std::nullopt;
            }
            std::optional<AssetId> icon;
            if (const auto* icon_value = json_access::member(item, "icon")) {
                icon = decode_reference<AssetId>(decoder, *icon_value,
                                                 pointer_child(item_pointer, "icon"), "asset");
                if (!icon)
                    return std::nullopt;
            }
            bool hide_from_built_in = false;
            if (const auto* hide_value = json_access::member(item, "hideFromBuiltIn")) {
                auto parsed =
                    decoder.boolean(*hide_value, pointer_child(item_pointer, "hideFromBuiltIn"));
                if (!parsed)
                    return std::nullopt;
                hide_from_built_in = *parsed;
            }
            std::vector<DialogueInterruptPayloadField> payload;
            std::vector<DialogueInterruptSource> sources;
            std::vector<DialogueInterruptRoute> routes;
            const bool payload_ok = decode_optional_array(
                decoder, item, item_pointer, "payload", payload,
                [&](const jsoncons::json& field, const std::string& field_pointer)
                    -> std::optional<DialogueInterruptPayloadField> {
                    if (!decoder.object(field, field_pointer, {"id", "type"}))
                        return std::nullopt;
                    auto field_id = decode_member_id<DialogueInterruptFieldId>(decoder, field,
                                                                               field_pointer, "id");
                    const auto* type_value = decoder.member(field, "type", field_pointer);
                    auto type = type_value
                                    ? decoder.enumeration<DialogueInterruptValueType>(
                                          *type_value, pointer_child(field_pointer, "type"),
                                          {{"boolean", DialogueInterruptValueType::Boolean},
                                           {"integer", DialogueInterruptValueType::Integer},
                                           {"number", DialogueInterruptValueType::Number},
                                           {"string", DialogueInterruptValueType::String},
                                           {"interactable-instance",
                                            DialogueInterruptValueType::InteractableInstance}})
                                    : std::nullopt;
                    if (!field_id || !type)
                        return std::nullopt;
                    return DialogueInterruptPayloadField{std::move(*field_id), *type};
                });
            const bool sources_ok = decode_optional_array(
                decoder, item, item_pointer, "sources", sources,
                [&](const jsoncons::json& source, const std::string& source_pointer) {
                    return decode_interrupt_source(decoder, source, source_pointer);
                });
            if (!payload_ok || !sources_ok ||
                !decode_interrupt_routes(decoder, item, item_pointer, routes) || !id)
                return std::nullopt;
            return DialogueInterruptDefinition{
                std::move(*id),   std::move(payload), std::move(sources), std::move(routes),
                std::move(label), std::move(icon),    hide_from_built_in};
        });
}

std::optional<std::vector<SceneInputBinding>>
decode_dialogue_scene_input_bindings(Decoder& decoder, const jsoncons::json& value,
                                     std::string_view pointer)
{
    return decoder.array<SceneInputBinding>(
        value, pointer,
        [&](const jsoncons::json& binding,
            const std::string& binding_pointer) -> std::optional<SceneInputBinding> {
            if (!decoder.object(binding, binding_pointer, {"inputId", "value"}))
                return std::nullopt;
            const auto* input_value = decoder.member(binding, "inputId", binding_pointer);
            const auto* runtime_value = decoder.member(binding, "value", binding_pointer);
            auto input = input_value ? decoder.id<SceneInputId>(
                                           *input_value, pointer_child(binding_pointer, "inputId"))
                                     : std::nullopt;
            auto decoded_value = runtime_value
                                     ? decode_runtime_value(decoder, *runtime_value,
                                                            pointer_child(binding_pointer, "value"))
                                     : std::nullopt;
            return input && decoded_value ? std::optional<SceneInputBinding>(SceneInputBinding{
                                                std::move(*input), std::move(*decoded_value)})
                                          : std::nullopt;
        });
}

std::optional<ActorPosition> decode_dialogue_actor_position(Decoder& decoder,
                                                            const jsoncons::json& value,
                                                            std::string_view pointer)
{
    return decoder.enumeration<ActorPosition>(value, pointer,
                                              {{"left", ActorPosition::Left},
                                               {"center", ActorPosition::Center},
                                               {"right", ActorPosition::Right}});
}

std::optional<DialogueSlotMutationAction>
decode_dialogue_slot_action(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    return decoder.enumeration<DialogueSlotMutationAction>(
        value, pointer,
        {{"update", DialogueSlotMutationAction::Update},
         {"show", DialogueSlotMutationAction::Show},
         {"hide", DialogueSlotMutationAction::Hide},
         {"clear", DialogueSlotMutationAction::Clear}});
}

std::optional<DialogueMediaContent>
decode_dialogue_media(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected Dialogue media content object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "image") {
        decoder.object(value, pointer, {"asset", "kind"});
        const auto* asset_value = decoder.member(value, "asset", pointer);
        auto asset = asset_value
                         ? decode_reference<AssetId>(decoder, *asset_value,
                                                     pointer_child(pointer, "asset"), "asset")
                         : std::nullopt;
        return asset ? std::optional<DialogueMediaContent>(DialogueImageMedia{std::move(*asset)})
                     : std::nullopt;
    }
    if (*kind == "character") {
        decoder.object(
            value, pointer,
            {"appearanceId", "character", "expressionId", "kind", "poseId", "profileId", "weight"});
        const auto* character_value = decoder.member(value, "character", pointer);
        const auto* profile_value = decoder.member(value, "profileId", pointer);
        const auto* pose_value = decoder.member(value, "poseId", pointer);
        const auto* expression_value = decoder.member(value, "expressionId", pointer);
        const auto* appearance_value = decoder.member(value, "appearanceId", pointer);
        auto character =
            character_value
                ? decode_reference<CharacterId>(decoder, *character_value,
                                                pointer_child(pointer, "character"), "character")
                : std::nullopt;
        auto profile = profile_value ? decoder.id<CharacterPresentationProfileId>(
                                           *profile_value, pointer_child(pointer, "profileId"))
                                     : std::nullopt;
        auto pose = pose_value
                        ? decoder.id<CharacterPoseId>(*pose_value, pointer_child(pointer, "poseId"))
                        : std::nullopt;
        auto expression = expression_value
                              ? decoder.id<CharacterExpressionId>(
                                    *expression_value, pointer_child(pointer, "expressionId"))
                              : std::nullopt;
        std::optional<CharacterAppearanceId> appearance;
        bool appearance_ok = appearance_value != nullptr;
        if (appearance_value && !appearance_value->is_null()) {
            appearance = decoder.id<CharacterAppearanceId>(*appearance_value,
                                                           pointer_child(pointer, "appearanceId"));
            appearance_ok = appearance.has_value();
        }
        std::optional<double> weight;
        const bool weight_ok = decode_expression_weight(decoder, value, pointer, weight);
        return character && profile && pose && expression && appearance_ok && weight_ok
                   ? std::optional<DialogueMediaContent>(DialogueCharacterMedia{
                         std::move(*character), std::move(*profile), std::move(*pose),
                         std::move(*expression), std::move(appearance), weight.value_or(1.0)})
                   : std::nullopt;
    }
    decoder.error(k_code_variant, "Unknown Dialogue media variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<DialogueStageSlotState>
decode_dialogue_stage_state(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!decoder.object(value, pointer,
                        {"appearanceId", "character", "expressionId", "offset", "poseId",
                         "position", "profileId", "scale", "visible", "weight"}))
        return std::nullopt;
    const auto* character_value = decoder.member(value, "character", pointer);
    const auto* profile_value = decoder.member(value, "profileId", pointer);
    const auto* pose_value = decoder.member(value, "poseId", pointer);
    const auto* expression_value = decoder.member(value, "expressionId", pointer);
    const auto* appearance_value = decoder.member(value, "appearanceId", pointer);
    const auto* position_value = decoder.member(value, "position", pointer);
    const auto* offset_value = decoder.member(value, "offset", pointer);
    const auto* scale_value = decoder.member(value, "scale", pointer);
    const auto* visible_value = decoder.member(value, "visible", pointer);
    auto character =
        character_value
            ? decode_reference<CharacterId>(decoder, *character_value,
                                            pointer_child(pointer, "character"), "character")
            : std::nullopt;
    auto profile = profile_value ? decoder.id<CharacterPresentationProfileId>(
                                       *profile_value, pointer_child(pointer, "profileId"))
                                 : std::nullopt;
    auto pose = pose_value
                    ? decoder.id<CharacterPoseId>(*pose_value, pointer_child(pointer, "poseId"))
                    : std::nullopt;
    auto expression =
        expression_value ? decoder.id<CharacterExpressionId>(*expression_value,
                                                             pointer_child(pointer, "expressionId"))
                         : std::nullopt;
    std::optional<CharacterAppearanceId> appearance;
    bool appearance_ok = appearance_value != nullptr;
    if (appearance_value && !appearance_value->is_null()) {
        appearance = decoder.id<CharacterAppearanceId>(*appearance_value,
                                                       pointer_child(pointer, "appearanceId"));
        appearance_ok = appearance.has_value();
    }
    auto position = position_value
                        ? decode_dialogue_actor_position(decoder, *position_value,
                                                         pointer_child(pointer, "position"))
                        : std::nullopt;
    auto offset = offset_value
                      ? decode_vector2(decoder, *offset_value, pointer_child(pointer, "offset"))
                      : std::nullopt;
    auto scale = scale_value ? decoder.finite_number(*scale_value, pointer_child(pointer, "scale"))
                             : std::nullopt;
    auto visible = visible_value
                       ? decoder.boolean(*visible_value, pointer_child(pointer, "visible"))
                       : std::nullopt;
    if (scale && *scale <= 0.0) {
        decoder.error(k_code_type, "Dialogue Stage Slot scale must be positive.",
                      pointer_child(pointer, "scale"));
        scale.reset();
    }
    std::optional<double> weight;
    const bool weight_ok = decode_expression_weight(decoder, value, pointer, weight);
    return character && profile && pose && expression && appearance_ok && position && offset &&
                   scale && visible && weight_ok
               ? std::optional<DialogueStageSlotState>(DialogueStageSlotState{
                     std::move(*character), std::move(*profile), std::move(*pose),
                     std::move(*expression), std::move(appearance), *position, *offset, *scale,
                     *visible, weight.value_or(1.0)})
               : std::nullopt;
}

} // namespace

struct DecodedDialogueLinePresentation {
    std::optional<CharacterExpressionId> speaker_expression_id;
    std::vector<DialogueStageMutation> stage;
    std::vector<DialogueMediaMutation> media;
};

std::optional<DecodedDialogueLinePresentation>
decode_dialogue_line_presentation(Decoder& decoder, const jsoncons::json& value,
                                  std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"media", "speakerExpressionId", "stage"}))
        return std::nullopt;
    const auto* speaker_expression_it = json_access::member(value, "speakerExpressionId");
    const auto* stage_value = decoder.member(value, "stage", pointer);
    const auto* media_value = decoder.member(value, "media", pointer);
    std::optional<CharacterExpressionId> speaker_expression;
    bool speaker_expression_ok = true;
    if (speaker_expression_it) {
        speaker_expression = decoder.id<CharacterExpressionId>(
            *speaker_expression_it, pointer_child(pointer, "speakerExpressionId"));
        speaker_expression_ok = speaker_expression.has_value();
    }
    auto stage =
        stage_value
            ? decoder.array<DialogueStageMutation>(
                  *stage_value, pointer_child(pointer, "stage"),
                  [&](const jsoncons::json& mutation,
                      const std::string& mutation_pointer) -> std::optional<DialogueStageMutation> {
                      if (!mutation.is_object()) {
                          decoder.error(k_code_type, "Expected Dialogue Stage mutation object.",
                                        mutation_pointer);
                          return std::nullopt;
                      }
                      decoder.object(mutation, mutation_pointer,
                                     {"action", "appearanceId", "character", "expressionId",
                                      "offset", "poseId", "position", "profileId", "scale",
                                      "slotId", "weight"});
                      const auto* slot_value = decoder.member(mutation, "slotId", mutation_pointer);
                      const auto* action_value =
                          decoder.member(mutation, "action", mutation_pointer);
                      auto slot = slot_value
                                      ? decoder.id<DialogueStageSlotId>(
                                            *slot_value, pointer_child(mutation_pointer, "slotId"))
                                      : std::nullopt;
                      auto action = action_value ? decode_dialogue_slot_action(
                                                       decoder, *action_value,
                                                       pointer_child(mutation_pointer, "action"))
                                                 : std::nullopt;
                      if (!slot || !action)
                          return std::nullopt;
                      DialogueStageMutation result{
                          .slot_id = std::move(*slot),
                          .action = *action,
                          .character = std::nullopt,
                          .profile_id = std::nullopt,
                          .pose_id = std::nullopt,
                          .expression_id = std::nullopt,
                          .appearance_id = std::nullopt,
                          .position = std::nullopt,
                          .offset = std::nullopt,
                          .scale = std::nullopt,
                      };
                      if (const auto* it = json_access::member(mutation, "character")) {
                          auto decoded = decode_reference<CharacterId>(
                              decoder, *it, pointer_child(mutation_pointer, "character"),
                              "character");
                          if (!decoded)
                              return std::nullopt;
                          result.character = std::move(*decoded);
                      }
                      if (const auto* it = json_access::member(mutation, "profileId")) {
                          auto decoded = decoder.id<CharacterPresentationProfileId>(
                              *it, pointer_child(mutation_pointer, "profileId"));
                          if (!decoded)
                              return std::nullopt;
                          result.profile_id = std::move(*decoded);
                      }
                      if (const auto* it = json_access::member(mutation, "poseId")) {
                          auto decoded = decoder.id<CharacterPoseId>(
                              *it, pointer_child(mutation_pointer, "poseId"));
                          if (!decoded)
                              return std::nullopt;
                          result.pose_id = std::move(*decoded);
                      }
                      if (const auto* it = json_access::member(mutation, "expressionId")) {
                          auto decoded = decoder.id<CharacterExpressionId>(
                              *it, pointer_child(mutation_pointer, "expressionId"));
                          if (!decoded)
                              return std::nullopt;
                          result.expression_id = std::move(*decoded);
                      }
                      if (const auto* it = json_access::member(mutation, "appearanceId")) {
                          if (it->is_null()) {
                              result.appearance_id = std::optional<CharacterAppearanceId>{};
                          } else {
                              auto decoded = decoder.id<CharacterAppearanceId>(
                                  *it, pointer_child(mutation_pointer, "appearanceId"));
                              if (!decoded)
                                  return std::nullopt;
                              result.appearance_id =
                                  std::optional<CharacterAppearanceId>{std::move(*decoded)};
                          }
                      }
                      if (const auto* it = json_access::member(mutation, "position")) {
                          auto decoded = decode_dialogue_actor_position(
                              decoder, *it, pointer_child(mutation_pointer, "position"));
                          if (!decoded)
                              return std::nullopt;
                          result.position = *decoded;
                      }
                      if (const auto* it = json_access::member(mutation, "offset")) {
                          auto decoded = decode_vector2(decoder, *it,
                                                        pointer_child(mutation_pointer, "offset"));
                          if (!decoded)
                              return std::nullopt;
                          result.offset = *decoded;
                      }
                      if (const auto* it = json_access::member(mutation, "scale")) {
                          auto decoded =
                              decoder.finite_number(*it, pointer_child(mutation_pointer, "scale"));
                          if (!decoded || *decoded <= 0.0) {
                              decoder.error(k_code_type,
                                            "Dialogue Stage mutation scale must be positive.",
                                            pointer_child(mutation_pointer, "scale"));
                              return std::nullopt;
                          }
                          result.scale = *decoded;
                      }
                      if (!decode_expression_weight(decoder, mutation, mutation_pointer,
                                                    result.expression_weight))
                          return std::nullopt;
                      return result;
                  })
            : std::nullopt;
    auto media =
        media_value
            ? decoder.array<DialogueMediaMutation>(
                  *media_value, pointer_child(pointer, "media"),
                  [&](const jsoncons::json& mutation,
                      const std::string& mutation_pointer) -> std::optional<DialogueMediaMutation> {
                      if (!mutation.is_object()) {
                          decoder.error(k_code_type, "Expected Dialogue Media mutation object.",
                                        mutation_pointer);
                          return std::nullopt;
                      }
                      decoder.object(mutation, mutation_pointer, {"action", "content", "slotId"});
                      const auto* slot_value = decoder.member(mutation, "slotId", mutation_pointer);
                      const auto* action_value =
                          decoder.member(mutation, "action", mutation_pointer);
                      auto slot = slot_value
                                      ? decoder.id<DialogueMediaSlotId>(
                                            *slot_value, pointer_child(mutation_pointer, "slotId"))
                                      : std::nullopt;
                      auto action = action_value ? decode_dialogue_slot_action(
                                                       decoder, *action_value,
                                                       pointer_child(mutation_pointer, "action"))
                                                 : std::nullopt;
                      if (!slot || !action)
                          return std::nullopt;
                      DialogueMediaMutation result{
                          .slot_id = std::move(*slot), .action = *action, .content = std::nullopt};
                      if (const auto* it = json_access::member(mutation, "content")) {
                          auto decoded = decode_dialogue_media(
                              decoder, *it, pointer_child(mutation_pointer, "content"));
                          if (!decoded)
                              return std::nullopt;
                          result.content = std::move(*decoded);
                      }
                      return result;
                  })
            : std::nullopt;
    return speaker_expression_ok && stage && media
               ? std::optional<DecodedDialogueLinePresentation>(DecodedDialogueLinePresentation{
                     std::move(speaker_expression), std::move(*stage), std::move(*media)})
               : std::nullopt;
}

std::optional<DialogueSemanticCue> decode_dialogue_semantic_cue(Decoder& decoder,
                                                                const jsoncons::json& value,
                                                                std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected a Dialogue cue object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* id_value = decoder.member(value, "id", pointer);
    const auto* kind_value = decoder.member(value, "kind", pointer);
    const auto* position_value = decoder.member(value, "position", pointer);
    auto id = id_value ? decoder.id<DialogueCueId>(*id_value, pointer_child(pointer, "id"))
                       : std::nullopt;
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    auto position = position_value
                        ? decode_dialogue_cue_position(decoder, *position_value,
                                                       pointer_child(pointer, "position"))
                        : std::nullopt;
    if (!id || !kind || !position)
        return std::nullopt;

    if (*kind == "speaker-expression") {
        decoder.object(value, pointer,
                       {"easing", "expressionId", "fadeInMs", "fadeOutMs", "id", "kind", "position",
                        "weight"});
        const auto* expression_value = decoder.member(value, "expressionId", pointer);
        auto expression = expression_value
                              ? decoder.id<CharacterExpressionId>(
                                    *expression_value, pointer_child(pointer, "expressionId"))
                              : std::nullopt;
        std::optional<double> weight;
        const bool weight_ok = decode_expression_weight(decoder, value, pointer, weight);
        const auto fade = decode_expression_span_fade(decoder, value, pointer);
        if (fade && *fade != ExpressionSpanFade{} && !position->end) {
            decoder.error("compiled_project.invalid_dialogue_cue",
                          "Only an Expression span can fade.", std::string(pointer));
            return std::nullopt;
        }
        return expression && weight_ok && fade
                   ? std::optional<DialogueSemanticCue>(DialogueSpeakerExpressionCue{
                         std::move(*id), *position, std::move(*expression), weight.value_or(1.0),
                         *fade})
                   : std::nullopt;
    }
    if (*kind == "gesture") {
        decoder.object(
            value, pointer,
            {"gestureId", "id", "kind", "position", "skippable", "slotId", "waitForCompletion"});
        const auto* slot_value = decoder.member(value, "slotId", pointer);
        const auto* gesture_value = decoder.member(value, "gestureId", pointer);
        const auto* wait_value = decoder.member(value, "waitForCompletion", pointer);
        const auto* skippable_value = decoder.member(value, "skippable", pointer);
        auto slot = slot_value ? decoder.id<DialogueStageSlotId>(*slot_value,
                                                                 pointer_child(pointer, "slotId"))
                               : std::nullopt;
        auto gesture = gesture_value ? decoder.id<CharacterGestureId>(
                                           *gesture_value, pointer_child(pointer, "gestureId"))
                                     : std::nullopt;
        auto wait = wait_value
                        ? decoder.boolean(*wait_value, pointer_child(pointer, "waitForCompletion"))
                        : std::nullopt;
        auto skippable =
            skippable_value ? decoder.boolean(*skippable_value, pointer_child(pointer, "skippable"))
                            : std::nullopt;
        return slot && gesture && wait && skippable
                   ? std::optional<DialogueSemanticCue>(
                         DialogueGestureCue{std::move(*id), *position, std::move(*slot),
                                            std::move(*gesture), *wait, *skippable})
                   : std::nullopt;
    }
    if (*kind == "audio-filter") {
        if (!decoder.object(
                value, pointer,
                {"id", "kind", "position", "action", "filterKind", "params", "target", "fadeMs"}))
            return std::nullopt;
        auto filter = decode_audio_filter_mutation(decoder, value, pointer);
        if (filter)
            return DialogueAudioFilterCue{std::move(*id), *position, std::move(*filter)};
        return std::nullopt;
    }
    if (*kind == "model-playback") {
        if (!decoder.object(value, pointer, {"id",
                                             "kind",
                                             "position",
                                             "owner",
                                             "target",
                                             "action",
                                             "clip",
                                             "loopMode",
                                             "clock",
                                             "rate",
                                             "paused",
                                             "replace",
                                             "seconds",
                                             "node",
                                             "transform",
                                             "additive",
                                             "layer",
                                             "mode",
                                             "weight",
                                             "mask",
                                             "morphTarget",
                                             "morphWeight",
                                             "visible",
                                             "fadeMs",
                                             "clipAsset",
                                             "gaze",
                                             "ik",
                                             "expression",
                                             "expressionWeight"}))
            return std::nullopt;
        auto cmd = decode_model_playback_command(decoder, value, pointer);
        if (cmd)
            return DialogueModelPlaybackCue{std::move(*id), *position, std::move(*cmd)};
        return std::nullopt;
    }
    if (*kind == "set-stage-transform" || *kind == "set-camera-lens") {
        auto command = decode_stage_transform_command(decoder, value, pointer, *kind, "position");
        if (command)
            return DialogueStageTransformCue{std::move(*id), *position, std::move(*command)};
        return std::nullopt;
    }
    if (*kind == "set-stage-camera") {
        auto command = decode_stage_camera_command(decoder, value, pointer, "position");
        if (command)
            return DialogueStageCameraCue{std::move(*id), *position, std::move(*command)};
        return std::nullopt;
    }
    if (*kind == "voice" || *kind == "sound-effect") {
        if (*kind == "voice")
            decoder.object(value, pointer,
                           {"asset", "gain", "id", "kind", "pan", "pausePolicy", "position",
                            "skipBehavior", "waitForCompletion", "startMs", "speechSync", "duck",
                            "spatialBinding"});
        else
            decoder.object(value, pointer,
                           {"asset", "causality", "gain", "id", "kind", "pan", "pausePolicy",
                            "position", "skipBehavior", "spatialBinding", "synchronized",
                            "waitForCompletion"});
        const auto* asset_value = decoder.member(value, "asset", pointer);
        const auto* pause_value = decoder.member(value, "pausePolicy", pointer);
        const auto* gain_value = decoder.member(value, "gain", pointer);
        const auto* pan_value = decoder.member(value, "pan", pointer);
        const auto* wait_value = decoder.member(value, "waitForCompletion", pointer);
        const auto* skip_value = decoder.member(value, "skipBehavior", pointer);
        auto asset = asset_value
                         ? decode_reference<AssetId>(decoder, *asset_value,
                                                     pointer_child(pointer, "asset"), "asset")
                         : std::nullopt;
        auto pause = pause_value ? decoder.enumeration<AudioPausePolicy>(
                                       *pause_value, pointer_child(pointer, "pausePolicy"),
                                       {{"gameplay", AudioPausePolicy::Gameplay},
                                        {"owner", AudioPausePolicy::Owner},
                                        {"unscaled", AudioPausePolicy::Unscaled}})
                                 : std::nullopt;
        auto gain = gain_value ? decoder.finite_number(*gain_value, pointer_child(pointer, "gain"))
                               : std::nullopt;
        auto pan = pan_value ? decoder.finite_number(*pan_value, pointer_child(pointer, "pan"))
                             : std::nullopt;
        auto wait = wait_value
                        ? decoder.boolean(*wait_value, pointer_child(pointer, "waitForCompletion"))
                        : std::nullopt;
        auto skip = skip_value ? decoder.enumeration<AudioSkipBehavior>(
                                     *skip_value, pointer_child(pointer, "skipBehavior"),
                                     {{"stop", AudioSkipBehavior::Stop},
                                      {"suppress", AudioSkipBehavior::Suppress},
                                      {"play", AudioSkipBehavior::Play}})
                               : std::nullopt;
        if (!asset || !pause || !gain || !pan || !wait || !skip)
            return std::nullopt;
        std::optional<AudioSpatialBinding> spatial_binding;
        if (const auto* binding = json_access::member(value, "spatialBinding")) {
            spatial_binding = decode_audio_spatial_binding(
                decoder, *binding, pointer_child(pointer, "spatialBinding"));
            if (!spatial_binding)
                return std::nullopt;
        }
        if (*kind == "voice") {
            std::optional<std::uint64_t> start_ms;
            if (const auto* start_value = json_access::member(value, "startMs")) {
                start_ms = decode_audio_time_ms(decoder, *start_value,
                                                pointer_child(pointer, "startMs"), k_code_type);
                if (!start_ms)
                    return std::nullopt;
            }
            bool speech_sync = true;
            if (const auto* field = json_access::member(value, "speechSync")) {
                auto parsed = decoder.boolean(*field, pointer_child(pointer, "speechSync"));
                if (!parsed)
                    return std::nullopt;
                speech_sync = *parsed;
            }
            std::optional<bool> duck = true;
            if (const auto* field = json_access::member(value, "duck"))
                duck = decoder.boolean(*field, pointer_child(pointer, "duck"));
            if (!duck)
                return std::nullopt;
            return DialogueVoiceCue{std::move(*id),
                                    *position,
                                    std::move(*asset),
                                    *pause,
                                    *gain,
                                    *pan,
                                    std::move(spatial_binding),
                                    *wait,
                                    *skip,
                                    start_ms,
                                    speech_sync,
                                    *duck};
        }
        const auto* causality_value = decoder.member(value, "causality", pointer);
        const auto* synchronized_value = decoder.member(value, "synchronized", pointer);
        auto causality = causality_value
                             ? decoder.enumeration<AudioCausality>(
                                   *causality_value, pointer_child(pointer, "causality"),
                                   {{"causal", AudioCausality::Causal},
                                    {"disposable", AudioCausality::Disposable}})
                             : std::nullopt;
        auto synchronized =
            synchronized_value
                ? decoder.boolean(*synchronized_value, pointer_child(pointer, "synchronized"))
                : std::nullopt;
        return causality && synchronized
                   ? std::optional<DialogueSemanticCue>(DialogueSoundEffectCue{
                         std::move(*id), *position, std::move(*asset), *pause, *gain, *pan,
                         std::move(spatial_binding), *wait, *causality, *synchronized, *skip})
                   : std::nullopt;
    }
    if (*kind == "camera") {
        decoder.object(value, pointer, {"emphasis", "id", "kind", "position"});
        const auto* emphasis_value = decoder.member(value, "emphasis", pointer);
        if (emphasis_value == nullptr || !emphasis_value->is_object()) {
            decoder.error(k_code_type, "Expected Dialogue camera emphasis object.",
                          pointer_child(pointer, "emphasis"));
            return std::nullopt;
        }
        const auto emphasis_pointer = pointer_child(pointer, "emphasis");
        const auto* emphasis_kind_value = decoder.member(*emphasis_value, "kind", emphasis_pointer);
        auto emphasis_kind =
            emphasis_kind_value
                ? decoder.string(*emphasis_kind_value, pointer_child(emphasis_pointer, "kind"))
                : std::nullopt;
        if (!emphasis_kind)
            return std::nullopt;
        const auto decode_common = [&]() -> std::optional<std::tuple<std::uint64_t, bool, bool>> {
            const auto* duration_value =
                decoder.member(*emphasis_value, "durationMs", emphasis_pointer);
            const auto* skippable_value =
                decoder.member(*emphasis_value, "skippable", emphasis_pointer);
            const auto* wait_value =
                decoder.member(*emphasis_value, "waitForCompletion", emphasis_pointer);
            auto duration =
                duration_value ? decoder.unsigned_integer<std::uint64_t>(
                                     *duration_value, pointer_child(emphasis_pointer, "durationMs"))
                               : std::nullopt;
            auto skippable = skippable_value
                                 ? decoder.boolean(*skippable_value,
                                                   pointer_child(emphasis_pointer, "skippable"))
                                 : std::nullopt;
            auto wait = wait_value
                            ? decoder.boolean(*wait_value,
                                              pointer_child(emphasis_pointer, "waitForCompletion"))
                            : std::nullopt;
            return duration && skippable && wait
                       ? std::optional<std::tuple<std::uint64_t, bool, bool>>{std::tuple{
                             *duration, *skippable, *wait}}
                       : std::nullopt;
        };
        if (*emphasis_kind == "shake") {
            decoder.object(*emphasis_value, emphasis_pointer,
                           {"amplitude", "durationMs", "frequencyHz", "kind", "skippable",
                            "waitForCompletion"});
            auto common = decode_common();
            const auto* amplitude_value =
                decoder.member(*emphasis_value, "amplitude", emphasis_pointer);
            const auto* frequency_value =
                decoder.member(*emphasis_value, "frequencyHz", emphasis_pointer);
            auto amplitude = amplitude_value
                                 ? decode_vector2(decoder, *amplitude_value,
                                                  pointer_child(emphasis_pointer, "amplitude"))
                                 : std::nullopt;
            auto frequency =
                frequency_value
                    ? decoder.finite_number(*frequency_value,
                                            pointer_child(emphasis_pointer, "frequencyHz"))
                    : std::nullopt;
            if (common && amplitude && frequency) {
                const auto [duration, skippable, wait] = *common;
                return DialogueCameraCue{
                    std::move(*id), *position,
                    DialogueCameraShakeEmphasis{*amplitude, *frequency, duration, skippable, wait}};
            }
            return std::nullopt;
        }
        if (*emphasis_kind == "punch") {
            decoder.object(*emphasis_value, emphasis_pointer,
                           {"durationMs", "kind", "rotationDegrees", "skippable", "translation",
                            "waitForCompletion", "zoomDelta"});
            auto common = decode_common();
            const auto* translation_value =
                decoder.member(*emphasis_value, "translation", emphasis_pointer);
            const auto* zoom_value = decoder.member(*emphasis_value, "zoomDelta", emphasis_pointer);
            const auto* rotation_value =
                decoder.member(*emphasis_value, "rotationDegrees", emphasis_pointer);
            auto translation = translation_value
                                   ? decode_vector2(decoder, *translation_value,
                                                    pointer_child(emphasis_pointer, "translation"))
                                   : std::nullopt;
            auto zoom = zoom_value ? decoder.finite_number(
                                         *zoom_value, pointer_child(emphasis_pointer, "zoomDelta"))
                                   : std::nullopt;
            auto rotation =
                rotation_value
                    ? decoder.finite_number(*rotation_value,
                                            pointer_child(emphasis_pointer, "rotationDegrees"))
                    : std::nullopt;
            if (common && translation && zoom && rotation) {
                const auto [duration, skippable, wait] = *common;
                return DialogueCameraCue{std::move(*id), *position,
                                         DialogueCameraPunchEmphasis{*translation, *zoom, *rotation,
                                                                     duration, skippable, wait}};
            }
            return std::nullopt;
        }
        if (*emphasis_kind == "flash") {
            decoder.object(
                *emphasis_value, emphasis_pointer,
                {"color", "durationMs", "kind", "opacity", "skippable", "waitForCompletion"});
            auto common = decode_common();
            const auto* color_value = decoder.member(*emphasis_value, "color", emphasis_pointer);
            const auto* opacity_value =
                decoder.member(*emphasis_value, "opacity", emphasis_pointer);
            auto color =
                color_value ? decoder.string(*color_value, pointer_child(emphasis_pointer, "color"))
                            : std::nullopt;
            auto opacity = opacity_value
                               ? decoder.finite_number(*opacity_value,
                                                       pointer_child(emphasis_pointer, "opacity"))
                               : std::nullopt;
            if (common && color && opacity) {
                const auto [duration, skippable, wait] = *common;
                return DialogueCameraCue{std::move(*id), *position,
                                         DialogueCameraFlashEmphasis{std::move(*color), *opacity,
                                                                     duration, skippable, wait}};
            }
            return std::nullopt;
        }
        decoder.error(k_code_variant,
                      "Unknown Dialogue camera emphasis variant '" + *emphasis_kind + "'.",
                      pointer_child(emphasis_pointer, "kind"));
        return std::nullopt;
    }
    if (*kind == "stage" || *kind == "media") {
        decoder.object(value, pointer, {"id", "kind", "mutation", "position"});
        const auto* mutation = decoder.member(value, "mutation", pointer);
        if (mutation == nullptr)
            return std::nullopt;
        auto presentation = jsoncons::json::object(
            {{"stage", jsoncons::json::array()}, {"media", jsoncons::json::array()}});
        presentation.insert_or_assign(*kind, jsoncons::json::array({*mutation}));
        auto decoded = decode_dialogue_line_presentation(decoder, presentation,
                                                         pointer_child(pointer, "mutation"));
        if (!decoded)
            return std::nullopt;
        if (*kind == "stage" && decoded->stage.size() == 1)
            return DialogueStageCue{std::move(*id), *position, std::move(decoded->stage.front())};
        if (*kind == "media" && decoded->media.size() == 1)
            return DialogueMediaCue{std::move(*id), *position, std::move(decoded->media.front())};
        return std::nullopt;
    }
    decoder.object(value, pointer, {"id", "kind", "position"});
    decoder.error(k_code_variant, "Unknown Dialogue cue variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<DialogueWindowPresentation>
decode_dialogue_window_presentation(Decoder& decoder, const jsoncons::json& value,
                                    std::string_view pointer)
{
    DialogueWindowPresentation result;
    if (const auto* it = json_access::member(value, "presentationMode")) {
        result.presentation_mode =
            decoder.string(*it, pointer_child(pointer, "presentationMode"), true);
        if (!result.presentation_mode)
            return std::nullopt;
    }
    if (const auto* it = json_access::member(value, "windowPolicy")) {
        result.window_policy = decoder.enumeration<DialogueWindowPolicy>(
            *it, pointer_child(pointer, "windowPolicy"),
            {{"replace", DialogueWindowPolicy::Replace}, {"append", DialogueWindowPolicy::Append}});
        if (!result.window_policy)
            return std::nullopt;
    }
    if (const auto* it = json_access::member(value, "meta")) {
        auto meta = decode_persistable_value(decoder, *it, pointer_child(pointer, "meta"));
        if (!meta || !std::holds_alternative<PersistableValue::Object>(meta->value)) {
            decoder.error(k_code_type, "Dialogue Window metadata must be an object.",
                          pointer_child(pointer, "meta"));
            return std::nullopt;
        }
        result.meta = std::get<PersistableValue::Object>(std::move(meta->value));
    }
    return result;
}

std::optional<DialogueSegment>
decode_dialogue_segment(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected a Dialogue segment object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    const auto* id_value = decoder.member(value, "id", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    auto id = id_value ? decoder.id<DialogueSegmentId>(*id_value, pointer_child(pointer, "id"))
                       : std::nullopt;
    bool condition_ok = false;
    auto condition = decode_optional_condition(decoder, value, pointer, condition_ok);
    if (!kind || !id || !condition_ok)
        return std::nullopt;
    if (*kind == "line") {
        decoder.object(value, pointer,
                       {"autosaveSafePoint", "condition", "cues", "effects", "id", "kind", "logged",
                        "showOnce", "speaker", "text", "presentationMode", "windowPolicy", "meta",
                        "clearWindow", "seenTracking", "seenKey", "blockRollback", "interrupts"});
        const auto* safe_value = decoder.member(value, "autosaveSafePoint", pointer);
        const auto* cues_value = decoder.member(value, "cues", pointer);
        const auto* effects_value = decoder.member(value, "effects", pointer);
        const auto* logged_value = decoder.member(value, "logged", pointer);
        const auto* once_value = decoder.member(value, "showOnce", pointer);
        const auto* speaker_value = decoder.member(value, "speaker", pointer);
        const auto* text_value = decoder.member(value, "text", pointer);
        auto safe = safe_value
                        ? decoder.boolean(*safe_value, pointer_child(pointer, "autosaveSafePoint"))
                        : std::nullopt;
        auto effects = effects_value ? decode_gameplay_commands(decoder, *effects_value,
                                                                pointer_child(pointer, "effects"))
                                     : std::nullopt;
        auto logged = logged_value
                          ? decoder.boolean(*logged_value, pointer_child(pointer, "logged"))
                          : std::nullopt;
        auto once = once_value ? decoder.boolean(*once_value, pointer_child(pointer, "showOnce"))
                               : std::nullopt;
        std::optional<CharacterId> speaker;
        bool speaker_ok = speaker_value != nullptr;
        if (speaker_value && !speaker_value->is_null()) {
            speaker = decode_reference<CharacterId>(decoder, *speaker_value,
                                                    pointer_child(pointer, "speaker"), "character");
            speaker_ok = speaker.has_value();
        }
        auto text = text_value ? decode_text(decoder, *text_value, pointer_child(pointer, "text"))
                               : std::nullopt;
        auto cues = cues_value
                        ? decoder.array<DialogueSemanticCue>(
                              *cues_value, pointer_child(pointer, "cues"),
                              [&](const jsoncons::json& cue, const std::string& cue_pointer) {
                                  return decode_dialogue_semantic_cue(decoder, cue, cue_pointer);
                              })
                        : std::nullopt;
        auto window = decode_dialogue_window_presentation(decoder, value, pointer);
        if (safe && cues && effects && logged && once && speaker_ok && text && window) {
            DialogueLineSegment line{std::move(*id),
                                     *safe,
                                     std::move(condition),
                                     std::move(*effects),
                                     *logged,
                                     *once,
                                     std::move(speaker),
                                     std::move(*text),
                                     std::move(*cues),
                                     std::move(*window)};
            if (const auto* it = json_access::member(value, "clearWindow")) {
                auto clear = decoder.boolean(*it, pointer_child(pointer, "clearWindow"));
                if (!clear)
                    return std::nullopt;
                line.clear_window = *clear;
            }
            if (!decode_seen_fields(decoder, value, pointer, line))
                return std::nullopt;
            if (const auto* it = json_access::member(value, "blockRollback")) {
                auto block = decoder.boolean(*it, pointer_child(pointer, "blockRollback"));
                if (!block)
                    return std::nullopt;
                line.block_rollback = *block;
            }
            if (!decode_interrupt_overrides(decoder, value, pointer, line.interrupts))
                return std::nullopt;
            return line;
        }
        return std::nullopt;
    }
    if (*kind == "run-lua") {
        decoder.object(value, pointer, {"condition", "id", "kind", "mayYield", "source"});
        const auto* yield_value = decoder.member(value, "mayYield", pointer);
        const auto* source_value = decoder.member(value, "source", pointer);
        auto may_yield = yield_value
                             ? decoder.boolean(*yield_value, pointer_child(pointer, "mayYield"))
                             : std::nullopt;
        auto source = source_value
                          ? decoder.string(*source_value, pointer_child(pointer, "source"), true)
                          : std::nullopt;
        return may_yield && source
                   ? std::optional<DialogueSegment>(DialogueRunLuaSegment{
                         std::move(*id), std::move(condition), *may_yield, std::move(*source)})
                   : std::nullopt;
    }
    if (*kind == "call-scene") {
        decoder.object(value, pointer, {"condition", "id", "inputs", "kind", "scene", "uiPolicy"});
        const auto* scene_value = decoder.member(value, "scene", pointer);
        const auto* inputs_value = decoder.member(value, "inputs", pointer);
        const auto* policy_value = decoder.member(value, "uiPolicy", pointer);
        auto scene = scene_value
                         ? decode_reference<SceneId>(decoder, *scene_value,
                                                     pointer_child(pointer, "scene"), "scene")
                         : std::nullopt;
        auto inputs = inputs_value ? decode_dialogue_scene_input_bindings(
                                         decoder, *inputs_value, pointer_child(pointer, "inputs"))
                                   : std::nullopt;
        auto policy = policy_value ? decoder.enumeration<DialogueChildSceneUiPolicy>(
                                         *policy_value, pointer_child(pointer, "uiPolicy"),
                                         {{"preserve", DialogueChildSceneUiPolicy::Preserve},
                                          {"conceal", DialogueChildSceneUiPolicy::Conceal}})
                                   : std::nullopt;
        if (inputs)
            decoder.duplicate_ids(*inputs, pointer_child(pointer, "inputs"),
                                  [](const SceneInputBinding& binding) -> const SceneInputId& {
                                      return binding.input_id;
                                  });
        return scene && inputs && policy ? std::optional<DialogueSegment>(DialogueCallSceneSegment{
                                               std::move(*id), std::move(condition),
                                               std::move(*scene), std::move(*inputs), *policy})
                                         : std::nullopt;
    }
    if (*kind == "handoff") {
        decoder.object(value, pointer, {"condition", "id", "kind", "payload"});
        std::optional<RuntimeValue> payload;
        bool payload_ok = true;
        if (const auto* it = json_access::member(value, "payload")) {
            payload = decode_runtime_value(decoder, *it, pointer_child(pointer, "payload"));
            payload_ok = payload.has_value();
        }
        return payload_ok ? std::optional<DialogueSegment>(DialogueHandoffSegment{
                                std::move(*id), std::move(condition), std::move(payload)})
                          : std::nullopt;
    }
    if (*kind == "return-from-interrupt") {
        decoder.object(value, pointer, {"condition", "id", "kind", "position"});
        const auto* member = decoder.member(value, "position", pointer);
        auto position = member ? decoder.enumeration<InterruptReturnPosition>(
                                     *member, pointer_child(pointer, "position"),
                                     {{"current-line", InterruptReturnPosition::CurrentLine},
                                      {"next-line", InterruptReturnPosition::NextLine}})
                               : std::nullopt;
        return position ? std::optional<DialogueSegment>(DialogueReturnFromInterruptSegment{
                              std::move(*id), std::move(condition), *position})
                        : std::nullopt;
    }
    if (*kind == "clear-window") {
        if (!decoder.object(value, pointer, {"condition", "id", "kind"}))
            return std::nullopt;
        return DialogueClearWindowSegment{std::move(*id), std::move(condition)};
    }
    decoder.object(value, pointer, {"condition", "id", "kind"});
    decoder.error(k_code_variant, "Unknown Dialogue segment variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<DialogueProgram>
decode_dialogue_program(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"blocks", "edges", "entryBlockId"}))
        return std::nullopt;
    const auto* blocks_value = decoder.member(value, "blocks", pointer);
    const auto* edges_value = decoder.member(value, "edges", pointer);
    const auto* entry_value = decoder.member(value, "entryBlockId", pointer);
    auto blocks =
        blocks_value
            ? decoder.array<DialogueBlock>(
                  *blocks_value, pointer_child(pointer, "blocks"),
                  [&](const jsoncons::json& block,
                      const std::string& block_pointer) -> std::optional<DialogueBlock> {
                      if (!block.is_object()) {
                          decoder.error(k_code_type, "Expected a Dialogue block object.",
                                        block_pointer);
                          return std::nullopt;
                      }
                      const auto* kind_value = decoder.member(block, "kind", block_pointer);
                      const auto* id_value = decoder.member(block, "id", block_pointer);
                      auto kind = kind_value ? decoder.string(*kind_value,
                                                              pointer_child(block_pointer, "kind"))
                                             : std::nullopt;
                      auto id = id_value ? decoder.id<DialogueBlockId>(
                                               *id_value, pointer_child(block_pointer, "id"))
                                         : std::nullopt;
                      if (!kind || !id)
                          return std::nullopt;
                      if (*kind == "choice") {
                          decoder.object(
                              block, block_pointer,
                              {"id", "kind", "presentationMode", "windowPolicy", "meta"});
                          auto window =
                              decode_dialogue_window_presentation(decoder, block, block_pointer);
                          return window ? std::optional<DialogueBlock>(DialogueChoiceBlock{
                                              std::move(*id), std::move(*window)})
                                        : std::nullopt;
                      }
                      if (*kind == "redirect") {
                          decoder.object(block, block_pointer,
                                         {"id", "interruptContinuations", "kind", "targetBlockId"});
                          const auto* target_value =
                              decoder.member(block, "targetBlockId", block_pointer);
                          auto target = target_value
                                            ? decoder.id<DialogueBlockId>(
                                                  *target_value,
                                                  pointer_child(block_pointer, "targetBlockId"))
                                            : std::nullopt;
                          auto policy = InterruptContinuationPolicy::Preserve;
                          return decode_continuation_policy(decoder, block, block_pointer,
                                                            policy) &&
                                         target
                                     ? std::optional<DialogueBlock>(DialogueRedirectBlock{
                                           std::move(*id), std::move(*target), policy})
                                     : std::nullopt;
                      }
                      if (*kind == "sequence") {
                          decoder.object(block, block_pointer,
                                         {"defaultSpeaker", "id", "kind", "segments",
                                          "presentationMode", "windowPolicy", "meta", "interrupts",
                                          "statementNavigation", "manualAdvance"});
                          const auto* speaker_value =
                              decoder.member(block, "defaultSpeaker", block_pointer);
                          const auto* segments_value =
                              decoder.member(block, "segments", block_pointer);
                          std::optional<CharacterId> speaker;
                          bool speaker_ok = speaker_value != nullptr;
                          if (speaker_value && !speaker_value->is_null()) {
                              speaker = decode_reference<CharacterId>(
                                  decoder, *speaker_value,
                                  pointer_child(block_pointer, "defaultSpeaker"), "character");
                              speaker_ok = speaker.has_value();
                          }
                          auto segments =
                              segments_value
                                  ? decoder.array<DialogueSegment>(
                                        *segments_value, pointer_child(block_pointer, "segments"),
                                        [&](const jsoncons::json& segment,
                                            const std::string& segment_pointer) {
                                            return decode_dialogue_segment(decoder, segment,
                                                                           segment_pointer);
                                        })
                                  : std::nullopt;
                          if (segments)
                              decoder.duplicate_ids(
                                  *segments, pointer_child(block_pointer, "segments"),
                                  [](const DialogueSegment& segment) -> const DialogueSegmentId& {
                                      return std::visit(
                                          [](const auto& typed) -> const DialogueSegmentId& {
                                              return typed.id;
                                          },
                                          segment);
                                  });
                          auto window =
                              decode_dialogue_window_presentation(decoder, block, block_pointer);
                          if (!speaker_ok || !segments || !window)
                              return std::nullopt;
                          DialogueSequenceBlock sequence{std::move(*id), std::move(speaker),
                                                         std::move(*segments), std::move(*window)};
                          if (!decode_interrupt_overrides(decoder, block, block_pointer,
                                                          sequence.interrupts) ||
                              !decode_optional_boolean(decoder, block, block_pointer,
                                                       "manualAdvance", sequence.manual_advance))
                              return std::nullopt;
                          if (const auto* navigation =
                                  json_access::member(block, "statementNavigation")) {
                              const auto path = pointer_child(block_pointer, "statementNavigation");
                              std::optional<bool> wrap = false;
                              if (!decoder.object(*navigation, path, {"wrap"}) ||
                                  !decode_optional_boolean(decoder, *navigation, path, "wrap",
                                                           wrap))
                                  return std::nullopt;
                              sequence.statement_navigation = DialogueStatementNavigation{*wrap};
                          }
                          return DialogueBlock{std::move(sequence)};
                      }
                      decoder.object(block, block_pointer, {"id", "kind"});
                      decoder.error(k_code_variant,
                                    "Unknown Dialogue block variant '" + *kind + "'.",
                                    pointer_child(block_pointer, "kind"));
                      return std::nullopt;
                  })
            : std::nullopt;
    auto edges =
        edges_value
            ? decoder.array<DialogueEdge>(
                  *edges_value, pointer_child(pointer, "edges"),
                  [&](const jsoncons::json& edge,
                      const std::string& edge_pointer) -> std::optional<DialogueEdge> {
                      if (!edge.is_object()) {
                          decoder.error(k_code_type, "Expected a Dialogue edge object.",
                                        edge_pointer);
                          return std::nullopt;
                      }
                      const auto* kind_value = decoder.member(edge, "kind", edge_pointer);
                      const auto* id_value = decoder.member(edge, "id", edge_pointer);
                      const auto* from_value = decoder.member(edge, "fromBlockId", edge_pointer);
                      const auto* to_value = decoder.member(edge, "toBlockId", edge_pointer);
                      auto kind = kind_value ? decoder.string(*kind_value,
                                                              pointer_child(edge_pointer, "kind"))
                                             : std::nullopt;
                      auto id = id_value ? decoder.id<DialogueEdgeId>(
                                               *id_value, pointer_child(edge_pointer, "id"))
                                         : std::nullopt;
                      auto from = from_value
                                      ? decoder.id<DialogueBlockId>(
                                            *from_value, pointer_child(edge_pointer, "fromBlockId"))
                                      : std::nullopt;
                      auto to = to_value ? decoder.id<DialogueBlockId>(
                                               *to_value, pointer_child(edge_pointer, "toBlockId"))
                                         : std::nullopt;
                      if (!kind || !id || !from || !to)
                          return std::nullopt;
                      if (*kind == "next") {
                          decoder.object(
                              edge, edge_pointer,
                              {"fromBlockId", "id", "interruptContinuations", "kind", "toBlockId"});
                          auto policy = InterruptContinuationPolicy::Preserve;
                          if (!decode_continuation_policy(decoder, edge, edge_pointer, policy))
                              return std::nullopt;
                          return DialogueEdge{DialogueNextEdge{std::move(*id), std::move(*from),
                                                               std::move(*to), policy}};
                      }
                      if (*kind == "choice") {
                          decoder.object(edge, edge_pointer,
                                         {"autosaveSafePoint", "condition", "effects",
                                          "fromBlockId", "id", "kind", "label", "logged",
                                          "toBlockId", "seenTracking", "seenKey",
                                          "interruptContinuations"});
                          const auto* safe_value =
                              decoder.member(edge, "autosaveSafePoint", edge_pointer);
                          const auto* effects_value = decoder.member(edge, "effects", edge_pointer);
                          const auto* label_value = decoder.member(edge, "label", edge_pointer);
                          const auto* logged_value = decoder.member(edge, "logged", edge_pointer);
                          bool condition_ok = false;
                          auto condition =
                              decode_optional_condition(decoder, edge, edge_pointer, condition_ok);
                          auto safe =
                              safe_value
                                  ? decoder.boolean(*safe_value, pointer_child(edge_pointer,
                                                                               "autosaveSafePoint"))
                                  : std::nullopt;
                          auto effects =
                              effects_value
                                  ? decode_gameplay_commands(decoder, *effects_value,
                                                             pointer_child(edge_pointer, "effects"))
                                  : std::nullopt;
                          auto label = label_value
                                           ? decode_text(decoder, *label_value,
                                                         pointer_child(edge_pointer, "label"))
                                           : std::nullopt;
                          auto logged = logged_value
                                            ? decoder.boolean(*logged_value,
                                                              pointer_child(edge_pointer, "logged"))
                                            : std::nullopt;
                          if (condition_ok && safe && effects && label && logged) {
                              DialogueChoiceEdge result{std::move(*id),
                                                        *safe,
                                                        std::move(condition),
                                                        std::move(*effects),
                                                        std::move(*from),
                                                        std::move(*label),
                                                        *logged,
                                                        std::move(*to)};
                              if (decode_seen_fields(decoder, edge, edge_pointer, result) &&
                                  decode_continuation_policy(decoder, edge, edge_pointer,
                                                             result.interrupt_continuations))
                                  return result;
                          }
                          return std::nullopt;
                      }
                      decoder.object(edge, edge_pointer,
                                     {"fromBlockId", "id", "kind", "toBlockId"});
                      decoder.error(k_code_variant,
                                    "Unknown Dialogue edge variant '" + *kind + "'.",
                                    pointer_child(edge_pointer, "kind"));
                      return std::nullopt;
                  })
            : std::nullopt;
    auto entry = entry_value ? decoder.id<DialogueBlockId>(*entry_value,
                                                           pointer_child(pointer, "entryBlockId"))
                             : std::nullopt;
    if (blocks)
        decoder.duplicate_ids(
            *blocks, pointer_child(pointer, "blocks"),
            [](const DialogueBlock& block) -> const DialogueBlockId& {
                return std::visit(
                    [](const auto& typed) -> const DialogueBlockId& { return typed.id; }, block);
            });
    if (edges)
        decoder.duplicate_ids(
            *edges, pointer_child(pointer, "edges"),
            [](const DialogueEdge& edge) -> const DialogueEdgeId& {
                return std::visit(
                    [](const auto& typed) -> const DialogueEdgeId& { return typed.id; }, edge);
            });
    return blocks && edges && entry ? std::optional<DialogueProgram>(DialogueProgram{
                                          std::move(*blocks), std::move(*edges), std::move(*entry)})
                                    : std::nullopt;
}

std::optional<DialogueDefinition> decode_dialogue(Decoder& decoder, const jsoncons::json& value,
                                                  std::string_view pointer)
{
    if (!decoder.object(value, pointer,
                        {"completion", "defaultSpeaker", "displayName", "id", "mediaSlots",
                         "program", "settings", "stageSlots", "layout", "presentationMode",
                         "windowPolicy", "meta", "includeChoicesInWindow", "maxWindowEntries",
                         "interrupts", "manualAdvance"}))
        return std::nullopt;
    auto identity = decode_definition_identity<DialogueId>(decoder, value, pointer);
    const auto* display_value = decoder.member(value, "displayName", pointer);
    const auto* speaker_value = decoder.member(value, "defaultSpeaker", pointer);
    const auto* settings_value = decoder.member(value, "settings", pointer);
    const auto* program_value = decoder.member(value, "program", pointer);
    const auto* completion_value = decoder.member(value, "completion", pointer);
    const auto* stage_slots_value = decoder.member(value, "stageSlots", pointer);
    const auto* media_slots_value = decoder.member(value, "mediaSlots", pointer);
    auto display = display_value
                       ? decode_text(decoder, *display_value, pointer_child(pointer, "displayName"))
                       : std::nullopt;
    std::optional<CharacterId> speaker;
    bool speaker_ok = speaker_value != nullptr;
    if (speaker_value && !speaker_value->is_null()) {
        speaker = decode_reference<CharacterId>(
            decoder, *speaker_value, pointer_child(pointer, "defaultSpeaker"), "character");
        speaker_ok = speaker.has_value();
    }
    std::optional<DialogueSettings> settings;
    if (settings_value && decoder.object(*settings_value, pointer_child(pointer, "settings"),
                                         {"logMode", "showDisabledChoices"})) {
        const auto settings_pointer = pointer_child(pointer, "settings");
        const auto* log_value = decoder.member(*settings_value, "logMode", settings_pointer);
        const auto* disabled_value =
            decoder.member(*settings_value, "showDisabledChoices", settings_pointer);
        auto log = log_value ? decoder.enumeration<DialogueLogMode>(
                                   *log_value, pointer_child(settings_pointer, "logMode"),
                                   {{"everything", DialogueLogMode::Everything},
                                    {"nothing", DialogueLogMode::Nothing},
                                    {"only-choices", DialogueLogMode::OnlyChoices},
                                    {"only-lines", DialogueLogMode::OnlyLines}})
                             : std::nullopt;
        auto disabled =
            disabled_value ? decoder.boolean(*disabled_value,
                                             pointer_child(settings_pointer, "showDisabledChoices"))
                           : std::nullopt;
        if (log && disabled)
            settings = DialogueSettings{*log, *disabled};
    }
    auto program = program_value ? decode_dialogue_program(decoder, *program_value,
                                                           pointer_child(pointer, "program"))
                                 : std::nullopt;
    auto completion = completion_value
                          ? decode_flow_target_impl(decoder, *completion_value,
                                                    pointer_child(pointer, "completion"))
                          : std::nullopt;
    auto stage_slots =
        stage_slots_value
            ? decoder.array<DialogueStageSlotDefinition>(
                  *stage_slots_value, pointer_child(pointer, "stageSlots"),
                  [&](const jsoncons::json& slot, const std::string& slot_pointer)
                      -> std::optional<DialogueStageSlotDefinition> {
                      if (!decoder.object(slot, slot_pointer, {"id", "initial", "speakerSync"}))
                          return std::nullopt;
                      const auto* id_value = decoder.member(slot, "id", slot_pointer);
                      const auto* initial_value = decoder.member(slot, "initial", slot_pointer);
                      const auto* sync_value = decoder.member(slot, "speakerSync", slot_pointer);
                      auto id = id_value ? decoder.id<DialogueStageSlotId>(
                                               *id_value, pointer_child(slot_pointer, "id"))
                                         : std::nullopt;
                      auto sync = sync_value
                                      ? decoder.boolean(*sync_value,
                                                        pointer_child(slot_pointer, "speakerSync"))
                                      : std::nullopt;
                      std::optional<DialogueStageSlotState> initial;
                      bool initial_ok = initial_value != nullptr;
                      if (initial_value && !initial_value->is_null()) {
                          initial = decode_dialogue_stage_state(
                              decoder, *initial_value, pointer_child(slot_pointer, "initial"));
                          initial_ok = initial.has_value();
                      }
                      return id && sync && initial_ok
                                 ? std::optional<DialogueStageSlotDefinition>(
                                       DialogueStageSlotDefinition{std::move(*id), *sync,
                                                                   std::move(initial)})
                                 : std::nullopt;
                  })
            : std::nullopt;
    auto media_slots =
        media_slots_value
            ? decoder.array<DialogueMediaSlotDefinition>(
                  *media_slots_value, pointer_child(pointer, "mediaSlots"),
                  [&](const jsoncons::json& slot, const std::string& slot_pointer)
                      -> std::optional<DialogueMediaSlotDefinition> {
                      if (!decoder.object(slot, slot_pointer, {"id", "initial", "visible"}))
                          return std::nullopt;
                      const auto* id_value = decoder.member(slot, "id", slot_pointer);
                      const auto* initial_value = decoder.member(slot, "initial", slot_pointer);
                      const auto* visible_value = decoder.member(slot, "visible", slot_pointer);
                      auto id = id_value ? decoder.id<DialogueMediaSlotId>(
                                               *id_value, pointer_child(slot_pointer, "id"))
                                         : std::nullopt;
                      auto visible = visible_value
                                         ? decoder.boolean(*visible_value,
                                                           pointer_child(slot_pointer, "visible"))
                                         : std::nullopt;
                      std::optional<DialogueMediaContent> initial;
                      bool initial_ok = initial_value != nullptr;
                      if (initial_value && !initial_value->is_null()) {
                          initial = decode_dialogue_media(decoder, *initial_value,
                                                          pointer_child(slot_pointer, "initial"));
                          initial_ok = initial.has_value();
                      }
                      return id && visible && initial_ok
                                 ? std::optional<DialogueMediaSlotDefinition>(
                                       DialogueMediaSlotDefinition{std::move(*id),
                                                                   std::move(initial), *visible})
                                 : std::nullopt;
                  })
            : std::nullopt;
    if (stage_slots)
        decoder.duplicate_ids(
            *stage_slots, pointer_child(pointer, "stageSlots"),
            [](const DialogueStageSlotDefinition& slot) -> const DialogueStageSlotId& {
                return slot.id;
            });
    if (media_slots)
        decoder.duplicate_ids(
            *media_slots, pointer_child(pointer, "mediaSlots"),
            [](const DialogueMediaSlotDefinition& slot) -> const DialogueMediaSlotId& {
                return slot.id;
            });
    if (!identity || !display || !speaker_ok || !program || !settings || !completion ||
        !stage_slots || !media_slots)
        return std::nullopt;
    auto window = decode_dialogue_window_presentation(decoder, value, pointer);
    if (!window)
        return std::nullopt;
    DialogueDefinition result{std::move(*identity),    std::move(*display),     std::move(speaker),
                              std::move(*stage_slots), std::move(*media_slots), std::move(*program),
                              std::move(*settings),    std::move(*completion)};
    result.window = std::move(*window);
    if (const auto* it = json_access::member(value, "layout"); it && !it->is_null()) {
        result.layout =
            decode_reference<LayoutId>(decoder, *it, pointer_child(pointer, "layout"), "layout");
        if (!result.layout)
            return std::nullopt;
    }
    if (const auto* it = json_access::member(value, "includeChoicesInWindow")) {
        auto include = decoder.boolean(*it, pointer_child(pointer, "includeChoicesInWindow"));
        if (!include)
            return std::nullopt;
        result.include_choices_in_window = *include;
    }
    if (const auto* it = json_access::member(value, "maxWindowEntries")) {
        auto max = decoder.unsigned_integer<std::size_t>(
            *it, pointer_child(pointer, "maxWindowEntries"), true);
        if (!max || *max > 100000) {
            decoder.error(k_code_number, "Dialogue Window limit must be between 1 and 100000.",
                          pointer_child(pointer, "maxWindowEntries"));
            return std::nullopt;
        }
        result.max_window_entries = *max;
    }
    std::optional<bool> manual_advance = false;
    if (!decode_interrupt_definitions(decoder, value, pointer, result.interrupts) ||
        !decode_optional_boolean(decoder, value, pointer, "manualAdvance", manual_advance))
        return std::nullopt;
    result.manual_advance = *manual_advance;
    return result;
}

} // namespace noveltea::core::compiled::wire::detail
