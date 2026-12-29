#include "internal.hpp"
#include <noveltea/core/spatial_stage.hpp>

namespace noveltea::core::compiled::wire {
using namespace detail;

namespace {
// Lets checks without a session expand each Stage with the values a new game starts with.
std::shared_ptr<const SpatialDefinitions>
with_default_property_inputs(std::shared_ptr<const SpatialDefinitions> spatial,
                             const std::vector<PropertyDeclaration>& properties)
{
    if (!spatial)
        return spatial;
    const auto seed = [&](const auto& self, std::vector<StageNode>& nodes) -> bool {
        bool changed = false;
        for (auto& node : nodes) {
            for (const auto& [name, id] : node.input_properties) {
                const auto found = std::ranges::find_if(properties, [&](const auto& property) {
                    return property.scope == PropertyScope::Global && property.id == id;
                });
                if (found == properties.end() || !found->default_value)
                    continue;
                if (auto value = scalar_composition_value(*found->default_value)) {
                    node.inputs.insert_or_assign(name, std::move(*value));
                    changed = true;
                }
            }
            changed = self(self, node.children) || changed;
        }
        return changed;
    };
    auto stages = spatial->stages;
    bool changed = false;
    for (auto& [_, stage] : stages)
        changed = seed(seed, stage.nodes) || changed;
    if (!changed)
        return spatial;
    auto result = std::make_shared<SpatialDefinitions>(*spatial);
    result->stages = std::move(stages);
    return result;
}
} // namespace

Result<Condition, Diagnostics> decode_condition(const jsoncons::json& value,
                                                std::string source_path, std::string json_pointer)
{
    Decoder decoder(std::move(source_path));
    auto result = decode_condition_impl(decoder, value, json_pointer);
    if (!result || decoder.failed())
        return Result<Condition, Diagnostics>::failure(decoder.take_diagnostics());
    return Result<Condition, Diagnostics>::success(std::move(*result));
}

Result<Effect, Diagnostics> decode_effect(const jsoncons::json& value, std::string source_path,
                                          std::string json_pointer)
{
    Decoder decoder(std::move(source_path));
    auto result = decode_effect_impl(decoder, value, json_pointer);
    if (!result || decoder.failed())
        return Result<Effect, Diagnostics>::failure(decoder.take_diagnostics());
    return Result<Effect, Diagnostics>::success(std::move(*result));
}

Result<FlowTarget, Diagnostics>
decode_flow_target(const jsoncons::json& value, std::string source_path, std::string json_pointer)
{
    Decoder decoder(std::move(source_path));
    auto result = decode_flow_target_impl(decoder, value, json_pointer);
    if (!result || decoder.failed())
        return Result<FlowTarget, Diagnostics>::failure(decoder.take_diagnostics());
    return Result<FlowTarget, Diagnostics>::success(std::move(*result));
}

namespace {

std::optional<FlowPredictionDependency>
decode_flow_prediction_dependency(Decoder& decoder, const jsoncons::json& value,
                                  std::string_view pointer)
{
    if (!decoder.object(value, pointer,
                        {"kind", "asset", "character", "profileId", "poseId", "expressionId",
                         "appearanceId", "layout", "material", "room", "purpose"}))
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
        if (!room)
            return std::nullopt;
        return FlowPredictionDependency{FlowPredictionRoomDependency{std::move(*room)}};
    }
    if (*kind == "layout") {
        const auto* layout_value = decoder.member(value, "layout", pointer);
        auto layout = layout_value
                          ? decode_reference<LayoutId>(decoder, *layout_value,
                                                       pointer_child(pointer, "layout"), "layout")
                          : std::nullopt;
        return layout ? std::optional<FlowPredictionDependency>{FlowPredictionLayoutDependency{
                            std::move(*layout)}}
                      : std::nullopt;
    }
    if (*kind == "material") {
        const auto* material_value = decoder.member(value, "material", pointer);
        auto material =
            material_value
                ? decode_reference<MaterialId>(decoder, *material_value,
                                               pointer_child(pointer, "material"), "material")
                : std::nullopt;
        return material ? std::optional<FlowPredictionDependency>{FlowPredictionMaterialDependency{
                              std::move(*material)}}
                        : std::nullopt;
    }
    if (*kind == "character") {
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
        auto optional_id = [&]<typename Id>(const jsoncons::json* item, std::string_view name,
                                            std::optional<Id>& output) -> bool {
            if (item == nullptr)
                return false;
            if (item->is_null())
                return true;
            auto parsed = decoder.id<Id>(*item, pointer_child(pointer, name));
            if (!parsed)
                return false;
            output = std::move(*parsed);
            return true;
        };
        std::optional<CharacterPresentationProfileId> profile;
        std::optional<CharacterPoseId> pose;
        std::optional<CharacterExpressionId> expression;
        std::optional<CharacterAppearanceId> appearance;
        if (!character || !optional_id(profile_value, "profileId", profile) ||
            !optional_id(pose_value, "poseId", pose) ||
            !optional_id(expression_value, "expressionId", expression) ||
            !optional_id(appearance_value, "appearanceId", appearance))
            return std::nullopt;
        return FlowPredictionDependency{FlowPredictionCharacterDependency{
            std::move(*character), std::move(profile), std::move(pose), std::move(expression),
            std::move(appearance)}};
    }
    if (*kind == "audio") {
        const auto* asset_value = decoder.member(value, "asset", pointer);
        const auto* purpose_value = decoder.member(value, "purpose", pointer);
        auto asset = asset_value
                         ? decode_reference<AssetId>(decoder, *asset_value,
                                                     pointer_child(pointer, "asset"), "asset")
                         : std::nullopt;
        auto purpose = purpose_value ? decoder.enumeration<AudioPurpose>(
                                           *purpose_value, pointer_child(pointer, "purpose"),
                                           {{"music", AudioPurpose::Music},
                                            {"ambience", AudioPurpose::Ambience},
                                            {"voice", AudioPurpose::Voice},
                                            {"sound-effect", AudioPurpose::SoundEffect},
                                            {"ui-sound", AudioPurpose::UiSound}})
                                     : std::nullopt;
        if (!asset || !purpose)
            return std::nullopt;
        return FlowPredictionDependency{FlowPredictionAudioDependency{std::move(*asset), *purpose}};
    }
    if (*kind != "asset") {
        decoder.error(k_code_variant, "Unknown Flow Prediction dependency kind '" + *kind + "'.",
                      pointer_child(pointer, "kind"));
        return std::nullopt;
    }
    const auto* asset_value = decoder.member(value, "asset", pointer);
    auto asset = asset_value ? decode_reference<AssetId>(decoder, *asset_value,
                                                         pointer_child(pointer, "asset"), "asset")
                             : std::nullopt;
    if (!asset)
        return std::nullopt;
    return FlowPredictionDependency{FlowPredictionAssetDependency{std::move(*asset)}};
}

std::optional<FlowPredictionPoint> decode_flow_prediction_point(Decoder& decoder,
                                                                const jsoncons::json& value,
                                                                std::string_view pointer)
{
    if (!decoder.object(value, pointer,
                        {"kind", "scene", "stepId", "dialogue", "blockId", "segmentId", "edgeId",
                         "stage", "cursor", "room", "interaction", "ruleId", "verb", "layout"}))
        return std::nullopt;
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "dialogue-entry") {
        const auto* dialogue_value = decoder.member(value, "dialogue", pointer);
        auto dialogue =
            dialogue_value
                ? decode_reference<DialogueId>(decoder, *dialogue_value,
                                               pointer_child(pointer, "dialogue"), "dialogue")
                : std::nullopt;
        if (!dialogue)
            return std::nullopt;
        return FlowPredictionPoint{DialogueEntryPredictionPoint{std::move(*dialogue)}};
    }
    if (*kind == "dialogue-terminal") {
        const auto* dialogue_value = decoder.member(value, "dialogue", pointer);
        auto dialogue =
            dialogue_value
                ? decode_reference<DialogueId>(decoder, *dialogue_value,
                                               pointer_child(pointer, "dialogue"), "dialogue")
                : std::nullopt;
        if (!dialogue)
            return std::nullopt;
        return FlowPredictionPoint{DialogueTerminalPredictionPoint{std::move(*dialogue)}};
    }
    if (*kind == "dialogue-position") {
        const auto* dialogue_value = decoder.member(value, "dialogue", pointer);
        const auto* block_value = decoder.member(value, "blockId", pointer);
        const auto* segment_value = json_access::member(value, "segmentId");
        const auto* edge_value = json_access::member(value, "edgeId");
        const auto* stage_value = decoder.member(value, "stage", pointer);
        const auto* cursor_value = decoder.member(value, "cursor", pointer);
        auto dialogue =
            dialogue_value
                ? decode_reference<DialogueId>(decoder, *dialogue_value,
                                               pointer_child(pointer, "dialogue"), "dialogue")
                : std::nullopt;
        auto block = block_value ? decoder.id<DialogueBlockId>(*block_value,
                                                               pointer_child(pointer, "blockId"))
                                 : std::nullopt;
        auto stage = stage_value ? decoder.string(*stage_value, pointer_child(pointer, "stage"))
                                 : std::nullopt;
        auto cursor = cursor_value ? decoder.unsigned_integer<std::size_t>(
                                         *cursor_value, pointer_child(pointer, "cursor"))
                                   : std::nullopt;
        std::optional<DialogueSegmentId> segment;
        if (segment_value) {
            auto parsed =
                decoder.id<DialogueSegmentId>(*segment_value, pointer_child(pointer, "segmentId"));
            if (!parsed)
                return std::nullopt;
            segment = std::move(*parsed);
        }
        std::optional<DialogueEdgeId> edge;
        if (edge_value) {
            auto parsed = decoder.id<DialogueEdgeId>(*edge_value, pointer_child(pointer, "edgeId"));
            if (!parsed)
                return std::nullopt;
            edge = std::move(*parsed);
        }
        if (!dialogue || !block || !stage || !cursor)
            return std::nullopt;
        std::optional<DialoguePredictionStage> parsed_stage;
        if (*stage == "enter-block")
            parsed_stage = DialoguePredictionStage::EnterBlock;
        else if (*stage == "present-segment")
            parsed_stage = DialoguePredictionStage::PresentSegment;
        else if (*stage == "apply-segment-effects")
            parsed_stage = DialoguePredictionStage::ApplySegmentEffects;
        else if (*stage == "present-choices")
            parsed_stage = DialoguePredictionStage::PresentChoices;
        else if (*stage == "apply-choice-effects")
            parsed_stage = DialoguePredictionStage::ApplyChoiceEffects;
        else if (*stage == "follow-edge")
            parsed_stage = DialoguePredictionStage::FollowEdge;
        else {
            decoder.error(k_code_variant,
                          "Unknown Flow Prediction Dialogue stage '" + *stage + "'.",
                          pointer_child(pointer, "stage"));
            return std::nullopt;
        }
        return FlowPredictionPoint{DialoguePositionPredictionPoint{
            std::move(*dialogue), std::move(*block), std::move(segment), std::move(edge),
            *parsed_stage, *cursor}};
    }
    if (*kind == "room-lifecycle") {
        const auto* room_value = decoder.member(value, "room", pointer);
        const auto* stage_value = decoder.member(value, "stage", pointer);
        auto room = room_value ? decode_reference<RoomId>(decoder, *room_value,
                                                          pointer_child(pointer, "room"), "room")
                               : std::nullopt;
        auto stage = stage_value ? decoder.string(*stage_value, pointer_child(pointer, "stage"))
                                 : std::nullopt;
        if (!room || !stage)
            return std::nullopt;
        std::optional<RoomLifecyclePredictionStage> parsed_stage;
        if (*stage == "before-leave")
            parsed_stage = RoomLifecyclePredictionStage::BeforeLeave;
        else if (*stage == "before-enter")
            parsed_stage = RoomLifecyclePredictionStage::BeforeEnter;
        else if (*stage == "presentation")
            parsed_stage = RoomLifecyclePredictionStage::Presentation;
        else if (*stage == "after-leave")
            parsed_stage = RoomLifecyclePredictionStage::AfterLeave;
        else if (*stage == "after-enter")
            parsed_stage = RoomLifecyclePredictionStage::AfterEnter;
        else {
            decoder.error(k_code_variant,
                          "Unknown Flow Prediction Room lifecycle stage '" + *stage + "'.",
                          pointer_child(pointer, "stage"));
            return std::nullopt;
        }
        return FlowPredictionPoint{RoomLifecyclePredictionPoint{std::move(*room), *parsed_stage}};
    }
    if (*kind == "interaction-rule") {
        const auto* interaction_value = decoder.member(value, "interaction", pointer);
        const auto* rule_value = decoder.member(value, "ruleId", pointer);
        auto interaction = interaction_value
                               ? decode_reference<InteractionId>(
                                     decoder, *interaction_value,
                                     pointer_child(pointer, "interaction"), "interaction")
                               : std::nullopt;
        auto rule = rule_value ? decoder.id<InteractionRuleId>(*rule_value,
                                                               pointer_child(pointer, "ruleId"))
                               : std::nullopt;
        if (!interaction || !rule)
            return std::nullopt;
        return FlowPredictionPoint{
            InteractionRulePredictionPoint{std::move(*interaction), std::move(*rule)}};
    }
    if (*kind == "verb-default") {
        const auto* verb_value = decoder.member(value, "verb", pointer);
        auto verb = verb_value ? decode_reference<VerbId>(decoder, *verb_value,
                                                          pointer_child(pointer, "verb"), "verb")
                               : std::nullopt;
        if (!verb)
            return std::nullopt;
        return FlowPredictionPoint{VerbDefaultPredictionPoint{std::move(*verb)}};
    }
    if (*kind == "undefined-interaction")
        return FlowPredictionPoint{UndefinedInteractionPredictionPoint{}};
    if (*kind == "resident-layout") {
        const auto* layout_value = decoder.member(value, "layout", pointer);
        auto layout = layout_value
                          ? decode_reference<LayoutId>(decoder, *layout_value,
                                                       pointer_child(pointer, "layout"), "layout")
                          : std::nullopt;
        if (!layout)
            return std::nullopt;
        return FlowPredictionPoint{ResidentLayoutPredictionPoint{std::move(*layout)}};
    }
    if (*kind != "scene-entry" && *kind != "scene-step" && *kind != "scene-terminal") {
        decoder.error(k_code_variant, "Unknown Flow Prediction point kind '" + *kind + "'.",
                      pointer_child(pointer, "kind"));
        return std::nullopt;
    }
    const auto* scene_value = decoder.member(value, "scene", pointer);
    auto scene = scene_value ? decode_reference<SceneId>(decoder, *scene_value,
                                                         pointer_child(pointer, "scene"), "scene")
                             : std::nullopt;
    if (!scene)
        return std::nullopt;
    if (*kind == "scene-step") {
        const auto* step_value = decoder.member(value, "stepId", pointer);
        auto step = step_value
                        ? decoder.id<SceneStepId>(*step_value, pointer_child(pointer, "stepId"))
                        : std::nullopt;
        return step ? std::optional<FlowPredictionPoint>{SceneStepPredictionPoint{std::move(*scene),
                                                                                  std::move(*step)}}
                    : std::nullopt;
    }
    if (*kind == "scene-terminal")
        return FlowPredictionPoint{SceneTerminalPredictionPoint{std::move(*scene)}};
    return FlowPredictionPoint{SceneEntryPredictionPoint{std::move(*scene)}};
}

std::optional<FlowPredictionCommand> decode_flow_prediction_command(Decoder& decoder,
                                                                    const jsoncons::json& value,
                                                                    std::string_view pointer)
{
    if (!decoder.object(value, pointer,
                        {"commandId", "kind", "property", "value", "owner", "trait", "present",
                         "subject", "location", "scene", "dialogue", "room", "condition",
                         "thenCommands", "elseCommands"}))
        return std::nullopt;
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;

    std::optional<InteractionInstructionId> command_id;
    if (const auto* found = json_access::member(value, "commandId")) {
        auto parsed =
            decoder.id<InteractionInstructionId>(*found, pointer_child(pointer, "commandId"));
        if (!parsed)
            return std::nullopt;
        command_id = std::move(*parsed);
    }
    const auto make_command = [&command_id](auto command) {
        return FlowPredictionCommand{command_id, std::move(command)};
    };

    if (*kind == "opaque")
        return make_command(FlowPredictionOpaque{});
    if (*kind == "invalidate-condition-facts")
        return make_command(FlowPredictionInvalidateConditionFacts{});
    if (*kind == "invalidate-prediction-state")
        return make_command(FlowPredictionInvalidateState{});
    if (*kind == "set-global-property" || *kind == "invalidate-global-property") {
        const auto* property_value = decoder.member(value, "property", pointer);
        auto property =
            property_value
                ? decode_reference<PropertyId>(decoder, *property_value,
                                               pointer_child(pointer, "property"), "property")
                : std::nullopt;
        if (!property)
            return std::nullopt;
        if (*kind == "invalidate-global-property")
            return make_command(FlowPredictionInvalidateGlobalProperty{std::move(*property)});
        const auto* runtime_value = decoder.member(value, "value", pointer);
        auto parsed_value = runtime_value ? decode_runtime_value(decoder, *runtime_value,
                                                                 pointer_child(pointer, "value"))
                                          : std::nullopt;
        if (!parsed_value)
            return std::nullopt;
        return make_command(
            FlowPredictionSetGlobalProperty{std::move(*property), std::move(*parsed_value)});
    }
    if (*kind == "set-identity-property") {
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* property_value = decoder.member(value, "property", pointer);
        const auto* runtime_value = decoder.member(value, "value", pointer);
        auto owner = owner_value ? decode_prediction_identity_operand(
                                       decoder, *owner_value, pointer_child(pointer, "owner"))
                                 : std::nullopt;
        auto property =
            property_value
                ? decode_reference<PropertyId>(decoder, *property_value,
                                               pointer_child(pointer, "property"), "property")
                : std::nullopt;
        auto parsed_value = runtime_value ? decode_runtime_value(decoder, *runtime_value,
                                                                 pointer_child(pointer, "value"))
                                          : std::nullopt;
        return owner && property && parsed_value
                   ? std::optional<FlowPredictionCommand>{make_command(
                         FlowPredictionSetIdentityProperty{std::move(*owner), std::move(*property),
                                                           std::move(*parsed_value)})}
                   : std::nullopt;
    }
    if (*kind == "set-trait-presence") {
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* trait_value = decoder.member(value, "trait", pointer);
        const auto* present_value = decoder.member(value, "present", pointer);
        auto owner = owner_value ? decode_prediction_identity_operand(
                                       decoder, *owner_value, pointer_child(pointer, "owner"))
                                 : std::nullopt;
        auto trait = trait_value
                         ? decode_reference<TraitId>(decoder, *trait_value,
                                                     pointer_child(pointer, "trait"), "trait")
                         : std::nullopt;
        auto present = present_value
                           ? decoder.boolean(*present_value, pointer_child(pointer, "present"))
                           : std::nullopt;
        return owner && trait && present ? std::optional<FlowPredictionCommand>{make_command(
                                               FlowPredictionSetTraitPresence{
                                                   std::move(*owner), std::move(*trait), *present})}
                                         : std::nullopt;
    }
    if (*kind == "set-location") {
        const auto* subject_value = decoder.member(value, "subject", pointer);
        const auto* location_value = decoder.member(value, "location", pointer);
        auto subject = subject_value
                           ? decode_prediction_location_subject_operand(
                                 decoder, *subject_value, pointer_child(pointer, "subject"))
                           : std::nullopt;
        auto location = location_value
                            ? decode_prediction_location_operand(decoder, *location_value,
                                                                 pointer_child(pointer, "location"))
                            : std::nullopt;
        return subject && location
                   ? std::optional<FlowPredictionCommand>{make_command(
                         FlowPredictionSetLocation{std::move(*subject), std::move(*location)})}
                   : std::nullopt;
    }
    if (*kind == "call-scene" || *kind == "start-detached-scene") {
        const auto* scene_value = decoder.member(value, "scene", pointer);
        auto scene = scene_value
                         ? decode_reference<SceneId>(decoder, *scene_value,
                                                     pointer_child(pointer, "scene"), "scene")
                         : std::nullopt;
        if (!scene)
            return std::nullopt;
        if (*kind == "start-detached-scene")
            return make_command(FlowPredictionStartDetachedScene{std::move(*scene)});
        return make_command(FlowPredictionCallScene{std::move(*scene)});
    }
    if (*kind == "call-dialogue") {
        const auto* dialogue_value = decoder.member(value, "dialogue", pointer);
        auto dialogue =
            dialogue_value
                ? decode_reference<DialogueId>(decoder, *dialogue_value,
                                               pointer_child(pointer, "dialogue"), "dialogue")
                : std::nullopt;
        return dialogue ? std::optional<FlowPredictionCommand>{make_command(
                              FlowPredictionCallDialogue{std::move(*dialogue)})}
                        : std::nullopt;
    }
    if (*kind == "enter-room") {
        const auto* room_value = decoder.member(value, "room", pointer);
        auto room = room_value ? decode_reference<RoomId>(decoder, *room_value,
                                                          pointer_child(pointer, "room"), "room")
                               : std::nullopt;
        return room ? std::optional<FlowPredictionCommand>{make_command(
                          FlowPredictionEnterRoom{std::move(*room)})}
                    : std::nullopt;
    }
    if (*kind == "if") {
        const auto* condition_value = decoder.member(value, "condition", pointer);
        const auto* then_value = decoder.member(value, "thenCommands", pointer);
        const auto* else_value = decoder.member(value, "elseCommands", pointer);
        auto condition = condition_value
                             ? decode_condition_impl(decoder, *condition_value,
                                                     pointer_child(pointer, "condition"))
                             : std::nullopt;
        auto decode_commands =
            [&](const jsoncons::json* commands,
                std::string_view name) -> std::optional<std::vector<FlowPredictionCommand>> {
            return commands
                       ? decoder.array<FlowPredictionCommand>(
                             *commands, pointer_child(pointer, name),
                             [&](const jsoncons::json& item, const std::string& item_pointer) {
                                 return decode_flow_prediction_command(decoder, item, item_pointer);
                             })
                       : std::nullopt;
        };
        auto then_commands = decode_commands(then_value, "thenCommands");
        auto else_commands = decode_commands(else_value, "elseCommands");
        if (!condition || !then_commands || !else_commands)
            return std::nullopt;
        return make_command(FlowPredictionIf{std::move(*condition), std::move(*then_commands),
                                             std::move(*else_commands)});
    }

    decoder.error(k_code_variant, "Unknown Flow Prediction command kind '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<std::vector<std::size_t>> decode_flow_prediction_indexes(Decoder& decoder,
                                                                       const jsoncons::json& value,
                                                                       std::string_view pointer)
{
    return decoder.array<std::size_t>(
        value, pointer, [&](const jsoncons::json& item, const std::string& item_pointer) {
            return decoder.unsigned_integer<std::size_t>(item, item_pointer);
        });
}

std::optional<std::size_t> decode_flow_prediction_target(Decoder& decoder,
                                                         const jsoncons::json& value,
                                                         std::string_view pointer)
{
    return decoder.unsigned_integer<std::size_t>(value, pointer);
}

std::optional<FlowPredictionControl> decode_flow_prediction_control(Decoder& decoder,
                                                                    const jsoncons::json& value,
                                                                    std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"kind", "successor", "branches", "fallback", "options"}))
        return std::nullopt;
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "sequential") {
        const auto* successor_value = decoder.member(value, "successor", pointer);
        if (successor_value == nullptr)
            return std::nullopt;
        std::optional<std::size_t> successor;
        if (!successor_value->is_null()) {
            successor = decode_flow_prediction_target(decoder, *successor_value,
                                                      pointer_child(pointer, "successor"));
            if (!successor)
                return std::nullopt;
        }
        return FlowPredictionControl{FlowPredictionSequentialControl{successor}};
    }
    if (*kind == "branch") {
        const auto* branches_value = decoder.member(value, "branches", pointer);
        const auto* fallback_value = decoder.member(value, "fallback", pointer);
        auto branches =
            branches_value
                ? decoder.array<FlowPredictionBranchEdge>(
                      *branches_value, pointer_child(pointer, "branches"),
                      [&](const jsoncons::json& branch, const std::string& branch_pointer)
                          -> std::optional<FlowPredictionBranchEdge> {
                          if (!decoder.object(branch, branch_pointer, {"condition", "target"}))
                              return std::nullopt;
                          const auto* condition_value =
                              decoder.member(branch, "condition", branch_pointer);
                          const auto* target_value =
                              decoder.member(branch, "target", branch_pointer);
                          auto condition = condition_value
                                               ? decode_condition_impl(
                                                     decoder, *condition_value,
                                                     pointer_child(branch_pointer, "condition"))
                                               : std::nullopt;
                          auto target = target_value ? decode_flow_prediction_target(
                                                           decoder, *target_value,
                                                           pointer_child(branch_pointer, "target"))
                                                     : std::nullopt;
                          if (!condition || !target)
                              return std::nullopt;
                          return FlowPredictionBranchEdge{std::move(*condition), *target};
                      })
                : std::nullopt;
        auto fallback = fallback_value
                            ? decode_flow_prediction_target(decoder, *fallback_value,
                                                            pointer_child(pointer, "fallback"))
                            : std::nullopt;
        if (!branches || !fallback)
            return std::nullopt;
        return FlowPredictionControl{FlowPredictionBranchControl{std::move(*branches), *fallback}};
    }
    if (*kind == "choice") {
        const auto* options_value = decoder.member(value, "options", pointer);
        auto options =
            options_value
                ? decoder.array<FlowPredictionChoiceEdge>(
                      *options_value, pointer_child(pointer, "options"),
                      [&](const jsoncons::json& option, const std::string& option_pointer)
                          -> std::optional<FlowPredictionChoiceEdge> {
                          if (!decoder.object(option, option_pointer,
                                              {"optionId", "condition", "programs", "target"}))
                              return std::nullopt;
                          const auto* option_id_value =
                              decoder.member(option, "optionId", option_pointer);
                          std::optional<Condition> condition;
                          if (const auto* condition_value =
                                  json_access::member(option, "condition")) {
                              auto parsed =
                                  decode_condition_impl(decoder, *condition_value,
                                                        pointer_child(option_pointer, "condition"));
                              if (!parsed)
                                  return std::nullopt;
                              condition = std::move(*parsed);
                          }
                          const auto* programs_value =
                              decoder.member(option, "programs", option_pointer);
                          const auto* target_value =
                              decoder.member(option, "target", option_pointer);
                          auto option_id =
                              option_id_value
                                  ? decoder.id<SceneChoiceOptionId>(
                                        *option_id_value, pointer_child(option_pointer, "optionId"))
                                  : std::nullopt;
                          auto programs =
                              programs_value
                                  ? decoder.array<std::vector<FlowPredictionCommand>>(
                                        *programs_value, pointer_child(option_pointer, "programs"),
                                        [&](const jsoncons::json& program,
                                            const std::string& program_pointer) {
                                            return decoder.array<FlowPredictionCommand>(
                                                program, program_pointer,
                                                [&](const jsoncons::json& command,
                                                    const std::string& command_pointer) {
                                                    return decode_flow_prediction_command(
                                                        decoder, command, command_pointer);
                                                });
                                        })
                                  : std::nullopt;
                          auto target = target_value ? decode_flow_prediction_target(
                                                           decoder, *target_value,
                                                           pointer_child(option_pointer, "target"))
                                                     : std::nullopt;
                          if (!option_id || !programs || !target)
                              return std::nullopt;
                          return FlowPredictionChoiceEdge{std::move(*option_id),
                                                          std::move(condition),
                                                          std::move(*programs), *target};
                      })
                : std::nullopt;
        if (!options)
            return std::nullopt;
        return FlowPredictionControl{FlowPredictionChoiceControl{std::move(*options)}};
    }
    decoder.error(k_code_variant, "Unknown Flow Prediction control kind '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<FlowPredictionFrontier> decode_flow_prediction_frontier(Decoder& decoder,
                                                                      const jsoncons::json& value,
                                                                      std::string_view pointer)
{
    auto frontier = decoder.string(value, pointer);
    if (!frontier)
        return std::nullopt;
    if (*frontier == "normal")
        return FlowPredictionFrontier::Normal;
    if (*frontier == "short-wait")
        return FlowPredictionFrontier::ShortWait;
    if (*frontier == "strong-wait")
        return FlowPredictionFrontier::StrongWait;
    if (*frontier == "decision")
        return FlowPredictionFrontier::Decision;
    decoder.error(k_code_variant, "Unknown Flow Prediction frontier '" + *frontier + "'.",
                  std::string(pointer));
    return std::nullopt;
}

std::optional<FlowPredictionHintTarget>
decode_flow_prediction_hint_target(Decoder& decoder, const jsoncons::json& value,
                                   std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"kind", "asset", "scene", "dialogue", "room", "layout"}))
        return std::nullopt;
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "asset") {
        const auto* member = decoder.member(value, "asset", pointer);
        auto parsed = member ? decode_reference<AssetId>(decoder, *member,
                                                         pointer_child(pointer, "asset"), "asset")
                             : std::nullopt;
        return parsed ? std::optional<FlowPredictionHintTarget>{FlowPredictionHintAssetTarget{
                            std::move(*parsed)}}
                      : std::nullopt;
    }
    if (*kind == "scene") {
        const auto* member = decoder.member(value, "scene", pointer);
        auto parsed = member ? decode_reference<SceneId>(decoder, *member,
                                                         pointer_child(pointer, "scene"), "scene")
                             : std::nullopt;
        return parsed ? std::optional<FlowPredictionHintTarget>{FlowPredictionHintSceneTarget{
                            std::move(*parsed)}}
                      : std::nullopt;
    }
    if (*kind == "dialogue") {
        const auto* member = decoder.member(value, "dialogue", pointer);
        auto parsed = member ? decode_reference<DialogueId>(
                                   decoder, *member, pointer_child(pointer, "dialogue"), "dialogue")
                             : std::nullopt;
        return parsed ? std::optional<FlowPredictionHintTarget>{FlowPredictionHintDialogueTarget{
                            std::move(*parsed)}}
                      : std::nullopt;
    }
    if (*kind == "room") {
        const auto* member = decoder.member(value, "room", pointer);
        auto parsed = member ? decode_reference<RoomId>(decoder, *member,
                                                        pointer_child(pointer, "room"), "room")
                             : std::nullopt;
        return parsed ? std::optional<FlowPredictionHintTarget>{FlowPredictionHintRoomTarget{
                            std::move(*parsed)}}
                      : std::nullopt;
    }
    if (*kind == "layout") {
        const auto* member = decoder.member(value, "layout", pointer);
        auto parsed = member ? decode_reference<LayoutId>(
                                   decoder, *member, pointer_child(pointer, "layout"), "layout")
                             : std::nullopt;
        return parsed ? std::optional<FlowPredictionHintTarget>{FlowPredictionHintLayoutTarget{
                            std::move(*parsed)}}
                      : std::nullopt;
    }
    decoder.error(k_code_variant, "Unknown Flow Prediction hint target kind '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<FlowPredictionHintAttachment>
decode_flow_prediction_hint_attachment(Decoder& decoder, const jsoncons::json& value,
                                       std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"kind", "slice", "room", "scope"}))
        return std::nullopt;
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "point") {
        const auto* slice_value = decoder.member(value, "slice", pointer);
        auto slice = slice_value ? decode_flow_prediction_target(decoder, *slice_value,
                                                                 pointer_child(pointer, "slice"))
                                 : std::nullopt;
        return slice
                   ? std::optional<FlowPredictionHintAttachment>{FlowPredictionHintPointAttachment{
                         *slice}}
                   : std::nullopt;
    }
    if (*kind == "room") {
        const auto* room_value = decoder.member(value, "room", pointer);
        const auto* scope_value = decoder.member(value, "scope", pointer);
        auto room = room_value ? decode_reference<RoomId>(decoder, *room_value,
                                                          pointer_child(pointer, "room"), "room")
                               : std::nullopt;
        auto scope = scope_value ? decoder.enumeration<FlowPredictionRoomHintScope>(
                                       *scope_value, pointer_child(pointer, "scope"),
                                       {{"entry-path", FlowPredictionRoomHintScope::EntryPath},
                                        {"resident", FlowPredictionRoomHintScope::Resident}})
                                 : std::nullopt;
        if (!room || !scope)
            return std::nullopt;
        return FlowPredictionHintAttachment{
            FlowPredictionHintRoomAttachment{std::move(*room), *scope}};
    }
    decoder.error(k_code_variant, "Unknown Flow Prediction hint attachment kind '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<FlowPredictionIndex> decode_flow_prediction_index(Decoder& decoder,
                                                                const jsoncons::json& value,
                                                                std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"dependencyGroups", "supplementalHints", "slices"}))
        return std::nullopt;
    const auto* groups_value = decoder.member(value, "dependencyGroups", pointer);
    const auto* hints_value = json_access::member(value, "supplementalHints");
    const auto* slices_value = decoder.member(value, "slices", pointer);
    auto groups =
        groups_value ? decoder.array<std::vector<FlowPredictionDependency>>(
                           *groups_value, pointer_child(pointer, "dependencyGroups"),
                           [&](const jsoncons::json& group, const std::string& group_pointer) {
                               return decoder.array<FlowPredictionDependency>(
                                   group, group_pointer,
                                   [&](const jsoncons::json& dependency,
                                       const std::string& dependency_pointer) {
                                       return decode_flow_prediction_dependency(decoder, dependency,
                                                                                dependency_pointer);
                                   });
                           })
                     : std::nullopt;
    std::optional<std::vector<FlowPredictionSupplementalHint>> hints =
        std::vector<FlowPredictionSupplementalHint>{};
    if (hints_value) {
        hints = decoder.array<FlowPredictionSupplementalHint>(
            *hints_value, pointer_child(pointer, "supplementalHints"),
            [&](const jsoncons::json& hint,
                const std::string& hint_pointer) -> std::optional<FlowPredictionSupplementalHint> {
                if (!decoder.object(hint, hint_pointer,
                                    {"id", "target", "attachment", "potentialExpansionSlices"}))
                    return std::nullopt;
                const auto* id_value = decoder.member(hint, "id", hint_pointer);
                const auto* target_value = decoder.member(hint, "target", hint_pointer);
                const auto* attachment_value = decoder.member(hint, "attachment", hint_pointer);
                const auto* expansion_value = json_access::member(hint, "potentialExpansionSlices");
                auto id = id_value ? decoder.string(*id_value, pointer_child(hint_pointer, "id"))
                                   : std::nullopt;
                auto target =
                    target_value
                        ? decode_flow_prediction_hint_target(decoder, *target_value,
                                                             pointer_child(hint_pointer, "target"))
                        : std::nullopt;
                auto attachment = attachment_value ? decode_flow_prediction_hint_attachment(
                                                         decoder, *attachment_value,
                                                         pointer_child(hint_pointer, "attachment"))
                                                   : std::nullopt;
                std::optional<std::vector<std::size_t>> potential_expansion =
                    std::vector<std::size_t>{};
                if (expansion_value)
                    potential_expansion = decode_flow_prediction_indexes(
                        decoder, *expansion_value,
                        pointer_child(hint_pointer, "potentialExpansionSlices"));
                if (!id || !target || !attachment || !potential_expansion)
                    return std::nullopt;
                return FlowPredictionSupplementalHint{std::move(*id), std::move(*target),
                                                      std::move(*attachment),
                                                      std::move(*potential_expansion)};
            });
    }
    auto slices =
        slices_value
            ? decoder.array<FlowPredictionSlice>(
                  *slices_value, pointer_child(pointer, "slices"),
                  [&](const jsoncons::json& slice,
                      const std::string& slice_pointer) -> std::optional<FlowPredictionSlice> {
                      if (!decoder.object(slice, slice_pointer,
                                          {"point", "resumePoints", "dependencyGroups", "condition",
                                           "conditionFalseSuccessor", "control", "frontier",
                                           "program"}))
                          return std::nullopt;
                      const auto* point_value = decoder.member(slice, "point", slice_pointer);
                      const auto* resume_points_value = json_access::member(slice, "resumePoints");
                      const auto* dependency_groups_value =
                          decoder.member(slice, "dependencyGroups", slice_pointer);
                      const auto* false_successor_value =
                          decoder.member(slice, "conditionFalseSuccessor", slice_pointer);
                      const auto* control_value = decoder.member(slice, "control", slice_pointer);
                      const auto* frontier_value = decoder.member(slice, "frontier", slice_pointer);
                      const auto* program_value = decoder.member(slice, "program", slice_pointer);
                      auto point =
                          point_value
                              ? decode_flow_prediction_point(decoder, *point_value,
                                                             pointer_child(slice_pointer, "point"))
                              : std::nullopt;
                      std::optional<std::vector<FlowPredictionPoint>> resume_points =
                          std::vector<FlowPredictionPoint>{};
                      if (resume_points_value) {
                          resume_points = decoder.array<FlowPredictionPoint>(
                              *resume_points_value, pointer_child(slice_pointer, "resumePoints"),
                              [&](const jsoncons::json& resume_point,
                                  const std::string& resume_pointer) {
                                  return decode_flow_prediction_point(decoder, resume_point,
                                                                      resume_pointer);
                              });
                      }
                      auto dependency_groups =
                          dependency_groups_value
                              ? decode_flow_prediction_indexes(
                                    decoder, *dependency_groups_value,
                                    pointer_child(slice_pointer, "dependencyGroups"))
                              : std::nullopt;
                      std::optional<Condition> condition;
                      if (const auto* condition_value = json_access::member(slice, "condition")) {
                          auto parsed = decode_condition_impl(
                              decoder, *condition_value, pointer_child(slice_pointer, "condition"));
                          if (!parsed)
                              return std::nullopt;
                          condition = std::move(*parsed);
                      }
                      bool false_successor_ok = false_successor_value != nullptr;
                      std::optional<std::size_t> false_successor;
                      if (false_successor_value && !false_successor_value->is_null()) {
                          false_successor = decode_flow_prediction_target(
                              decoder, *false_successor_value,
                              pointer_child(slice_pointer, "conditionFalseSuccessor"));
                          false_successor_ok = false_successor.has_value();
                      }
                      auto control = control_value ? decode_flow_prediction_control(
                                                         decoder, *control_value,
                                                         pointer_child(slice_pointer, "control"))
                                                   : std::nullopt;
                      auto frontier = frontier_value ? decode_flow_prediction_frontier(
                                                           decoder, *frontier_value,
                                                           pointer_child(slice_pointer, "frontier"))
                                                     : std::nullopt;
                      auto program = program_value ? decoder.array<FlowPredictionCommand>(
                                                         *program_value,
                                                         pointer_child(slice_pointer, "program"),
                                                         [&](const jsoncons::json& command,
                                                             const std::string& command_pointer) {
                                                             return decode_flow_prediction_command(
                                                                 decoder, command, command_pointer);
                                                         })
                                                   : std::nullopt;
                      if (!point || !resume_points || !dependency_groups || !false_successor_ok ||
                          !control || !frontier || !program)
                          return std::nullopt;
                      return FlowPredictionSlice{std::move(*point),
                                                 std::move(*resume_points),
                                                 std::move(*dependency_groups),
                                                 std::move(condition),
                                                 false_successor,
                                                 std::move(*control),
                                                 *frontier,
                                                 std::move(*program)};
                  })
            : std::nullopt;
    if (!groups || !hints || !slices)
        return std::nullopt;
    return FlowPredictionIndex{std::move(*groups), std::move(*hints), std::move(*slices), {}};
}

} // namespace

ProjectInputActions detail::decode_input_actions(Decoder& decoder, const jsoncons::json& document,
                                                 const std::string& parent)
{
    ProjectInputActions result;
    const auto* declarations = json_access::member(document, "inputActions");
    if (!declarations)
        return result;
    if (!declarations->is_object()) {
        decoder.error(k_code_type, "Expected Input Actions keyed by ID.",
                      pointer_child(parent, "inputActions"));
        return result;
    }
    for (const auto& entry : declarations->object_range()) {
        const auto id = std::string(entry.key());
        const auto& value = entry.value();
        const auto path = pointer_child(pointer_child(parent, "inputActions"), id);
        if (!decoder.object(value, path, {"keyboard", "gamepad"}))
            continue;
        InputBindingOverride defaults;
        for (const auto* device : {"keyboard", "gamepad"}) {
            const auto* tokens = json_access::member(value, device);
            if (!tokens)
                continue;
            const auto device_path = pointer_child(path, device);
            if (!tokens->is_array() || tokens->size() > 2) {
                decoder.error(k_code_type, "Expected up to two Input Action key tokens.",
                              device_path);
                continue;
            }
            const bool gamepad = std::string_view(device) == "gamepad";
            if (gamepad)
                defaults.gamepad.emplace();
            else
                defaults.keyboard.emplace();
            for (std::size_t i = 0; i < tokens->size(); ++i) {
                const auto* token = json_access::element(*tokens, i);
                const auto token_text =
                    token ? json_access::get<std::string_view>(*token) : std::nullopt;
                const auto key = token_text ? stage_controller_key_from_name(*token_text)
                                            : StageControllerKey::Unknown;
                if ((gamepad ? !is_gamepad_key(key) : !is_keyboard_key(key)) ||
                    key == StageControllerKey::F10) {
                    decoder.error("input_action.invalid_declaration",
                                  "Invalid or reserved key token.",
                                  pointer_child(device_path, std::to_string(i)));
                    continue;
                }
                if (gamepad)
                    defaults.gamepad->push_back(key);
                else
                    defaults.keyboard->push_back(key);
            }
        }
        result.emplace(id, std::move(defaults));
    }
    return result;
}
std::optional<MaterialInterfaceResource>
detail::decode_material_interface(Decoder& decoder, const jsoncons::json& item,
                                  const std::string& pointer)
{
    if (!decoder.object(item, pointer,
                        {"id", "parameters", "role", "textureAssets", "modelTextureChannels",
                         "requiresModelVrm", "shaderOutput"}))
        return std::nullopt;
    const auto* id_value = decoder.member(item, "id", pointer);
    const auto* role_value = decoder.member(item, "role", pointer);
    const auto* parameters_value = decoder.member(item, "parameters", pointer);
    auto id =
        id_value ? decoder.id<MaterialId>(*id_value, pointer_child(pointer, "id")) : std::nullopt;
    auto role = role_value ? decoder.enumeration<MaterialRole>(
                                 *role_value, pointer_child(pointer, "role"),
                                 {{"engine-2d", MaterialRole::Engine2D},
                                  {"active-text", MaterialRole::ActiveText},
                                  {"rmlui-decorator", MaterialRole::RmlUiDecorator},
                                  {"rmlui-filter", MaterialRole::RmlUiFilter},
                                  {"postprocess", MaterialRole::Postprocess},
                                  {"hotspot-overlay", MaterialRole::HotspotOverlay},
                                  {"transition", MaterialRole::Transition},
                                  {"engine-3d", MaterialRole::Engine3D},
                                  {"simulation", MaterialRole::Simulation},
                                  {"particle-process", MaterialRole::ParticleProcess},
                                  {"particle-draw", MaterialRole::ParticleDraw}})
                           : std::nullopt;
    auto parameters =
        parameters_value
            ? decoder.array<MaterialParameterDeclaration>(
                  *parameters_value, pointer_child(pointer, "parameters"),
                  [&](const jsoncons::json& parameter, const std::string& parameter_pointer)
                      -> std::optional<MaterialParameterDeclaration> {
                      if (!decoder.object(parameter, parameter_pointer,
                                          {"name", "rendererBinding", "type"}))
                          return std::nullopt;
                      const auto* name_value = decoder.member(parameter, "name", parameter_pointer);
                      const auto* type_value = decoder.member(parameter, "type", parameter_pointer);
                      const auto* binding_value =
                          decoder.member(parameter, "rendererBinding", parameter_pointer);
                      auto name = name_value
                                      ? decoder.string(*name_value,
                                                       pointer_child(parameter_pointer, "name"))
                                      : std::nullopt;
                      auto type = type_value
                                      ? decoder.enumeration<MaterialParameterType>(
                                            *type_value, pointer_child(parameter_pointer, "type"),
                                            {{"float", MaterialParameterType::Float},
                                             {"vec2", MaterialParameterType::Vec2},
                                             {"vec3", MaterialParameterType::Vec3},
                                             {"vec4", MaterialParameterType::Vec4},
                                             {"color", MaterialParameterType::Color},
                                             {"int", MaterialParameterType::Int},
                                             {"bool", MaterialParameterType::Bool},
                                             {"curve", MaterialParameterType::Curve},
                                             {"gradient", MaterialParameterType::Gradient}})
                                      : std::nullopt;
                      std::optional<std::string> binding;
                      bool binding_ok = binding_value != nullptr;
                      if (binding_value && !binding_value->is_null()) {
                          binding = decoder.string(
                              *binding_value, pointer_child(parameter_pointer, "rendererBinding"));
                          binding_ok = binding.has_value();
                      }
                      return name && type && binding_ok
                                 ? std::optional<MaterialParameterDeclaration>(
                                       MaterialParameterDeclaration{std::move(*name), *type,
                                                                    std::move(binding)})
                                 : std::nullopt;
                  })
            : std::nullopt;
    if (parameters) {
        std::unordered_set<std::string> names;
        for (std::size_t index = 0; index < parameters->size(); ++index) {
            if (!names.emplace((*parameters)[index].name).second)
                decoder.error(
                    k_code_duplicate, "Duplicate Material Parameter declaration name.",
                    pointer_child(pointer_child(pointer, "parameters"), std::to_string(index)) +
                        "/name");
        }
    }
    std::vector<AssetId> textures;
    if (const auto* it = json_access::member(item, "textureAssets")) {
        auto decoded = decoder.array<AssetId>(
            *it, pointer_child(pointer, "textureAssets"),
            [&](const jsoncons::json& value, const std::string& path) {
                return decode_reference<AssetId>(decoder, value, path, "asset");
            });
        if (!decoded)
            return std::nullopt;
        textures = std::move(*decoded);
    }
    std::optional<std::vector<ModelTextureChannel>> channels;
    if (const auto* it = json_access::member(item, "modelTextureChannels")) {
        channels = decoder.array<ModelTextureChannel>(
            *it, pointer_child(pointer, "modelTextureChannels"),
            [&](const jsoncons::json& value, const std::string& path) {
                return decoder.enumeration<ModelTextureChannel>(
                    value, path,
                    {{"baseColor", ModelTextureChannel::BaseColor},
                     {"metallicRoughness", ModelTextureChannel::MetallicRoughness},
                     {"normal", ModelTextureChannel::Normal},
                     {"occlusion", ModelTextureChannel::Occlusion},
                     {"emissive", ModelTextureChannel::Emissive}});
            });
        if (!channels || role != MaterialRole::Engine3D ||
            std::set(channels->begin(), channels->end()).size() != channels->size()) {
            decoder.error(k_code_type, "Invalid Engine3D Model texture channel contract.",
                          pointer_child(pointer, "modelTextureChannels"));
            return std::nullopt;
        }
    }
    bool requires_vrm = false;
    if (const auto* it = json_access::member(item, "requiresModelVrm")) {
        const auto required = decoder.boolean(*it, pointer_child(pointer, "requiresModelVrm"));
        if (!required || !*required || role != MaterialRole::Engine3D) {
            decoder.error(k_code_type, "Invalid Engine3D VRM capability.",
                          pointer_child(pointer, "requiresModelVrm"));
            return std::nullopt;
        }
        requires_vrm = true;
    }
    const bool scene_role = role == MaterialRole::Engine2D || role == MaterialRole::Engine3D ||
                            role == MaterialRole::ParticleDraw;
    MaterialShaderOutput shader_output =
        scene_role ? MaterialShaderOutput::SdrAndLinearHdr : MaterialShaderOutput::Sdr;
    if (const auto* it = json_access::member(item, "shaderOutput")) {
        const auto decoded = decoder.enumeration<MaterialShaderOutput>(
            *it, pointer_child(pointer, "shaderOutput"),
            {{"sdr", MaterialShaderOutput::Sdr},
             {"sdr-and-linear-hdr", MaterialShaderOutput::SdrAndLinearHdr}});
        if (!decoded || !scene_role) {
            decoder.error(k_code_type, "Invalid Material shaderOutput capability.",
                          pointer_child(pointer, "shaderOutput"));
            return std::nullopt;
        }
        shader_output = *decoded;
    }
    return id && role && parameters
               ? std::optional<MaterialInterfaceResource>(MaterialInterfaceResource{
                     std::move(*id), *role, std::move(*parameters), std::move(textures),
                     std::move(channels), requires_vrm, shader_output})
               : std::nullopt;
}

namespace {
ProfileDeclarations decode_profile_declarations(Decoder& decoder, const jsoncons::json& document)
{
    ProfileDeclarations result;
    if (const auto* profiles = json_access::member(document, "profiles")) {
        if (decoder.object(*profiles, "/profiles", {"allowMultiple"})) {
            if (const auto* value = decoder.member(*profiles, "allowMultiple", "/profiles")) {
                if (auto allowed = decoder.boolean(*value, "/profiles/allowMultiple"))
                    result.allow_multiple = *allowed;
            }
        }
    }
    if (const auto* unlocks = json_access::member(document, "unlocks")) {
        if (!unlocks->is_object()) {
            decoder.error(k_code_type, "Expected Unlock declarations keyed by ID.", "/unlocks");
        } else {
            for (const auto& entry : unlocks->object_range()) {
                const auto key = std::string(entry.key());
                const auto& value = entry.value();
                const auto path = pointer_child("/unlocks", key);
                auto id = UnlockId::create(key);
                if (!id) {
                    decoder.error(k_code_id, "Invalid Unlock ID.", path);
                    continue;
                }
                if (!decoder.object(value, path, {"kind", "title", "description", "asset"}))
                    continue;
                const auto* kind_field = decoder.member(value, "kind", path);
                auto kind =
                    kind_field
                        ? decoder.enumeration<UnlockKind>(*kind_field, pointer_child(path, "kind"),
                                                          {{"cg", UnlockKind::Cg},
                                                           {"music", UnlockKind::Music},
                                                           {"ending", UnlockKind::Ending},
                                                           {"achievement", UnlockKind::Achievement},
                                                           {"custom", UnlockKind::Custom}})
                        : std::nullopt;
                if (!kind)
                    continue;
                UnlockDefinition definition{*kind, {}, {}, {}};
                const auto decode_message = [&](const char* field, std::optional<MessageRef>& out) {
                    const auto* it = json_access::member(value, field);
                    if (!it)
                        return;
                    auto decoded =
                        decode_runtime_value(decoder, *it, pointer_child(path, field), false);
                    const auto* message = decoded ? std::get_if<MessageRef>(&*decoded) : nullptr;
                    if (message)
                        out = *message;
                    else
                        decoder.error(k_code_type, "Expected a Message reference.",
                                      pointer_child(path, field));
                };
                decode_message("title", definition.title);
                decode_message("description", definition.description);
                if (const auto* asset = json_access::member(value, "asset"))
                    definition.asset = decode_reference<AssetId>(
                        decoder, *asset, pointer_child(path, "asset"), "asset");
                result.unlocks.emplace(std::move(id).value(), std::move(definition));
            }
        }
    }
    if (const auto* properties = json_access::member(document, "profileProperties")) {
        if (!properties->is_object()) {
            decoder.error(k_code_type, "Expected Profile Properties keyed by ID.",
                          "/profileProperties");
        } else {
            for (const auto& entry : properties->object_range()) {
                const auto key = std::string(entry.key());
                const auto& value = entry.value();
                const auto path = pointer_child("/profileProperties", key);
                auto id = ProfilePropertyId::create(key);
                if (!id) {
                    decoder.error(k_code_id, "Invalid Profile Property ID.", path);
                    continue;
                }
                auto shape = decode_layout_state_shape(decoder, value, path);
                if (!shape)
                    continue;
                if (!shape->default_value) {
                    decoder.error("player_profile.missing_default",
                                  "Profile Property requires a default.", path);
                    continue;
                }
                auto default_value = *shape->default_value;
                result.properties.emplace(
                    std::move(id).value(),
                    ProfilePropertyDefinition{std::move(*shape), std::move(default_value)});
            }
        }
    }
    return result;
}
} // namespace

Result<SharedProject, Diagnostics> decode_shared_project(const jsoncons::json& document,
                                                         std::string source_path)
{
    Decoder decoder(source_path);
    if (!decoder.object(document, "",
                        {"archetypes",
                         "bootstrapModule",
                         "definitions",
                         "entrypoint",
                         "flowPrediction",
                         "interactableInstances",
                         "inputActions",
                         "inventories",
                         "localization",
                         "project",
                         "properties",
                         "profiles",
                         "profileProperties",
                         "unlocks",
                         "resources",
                         "saveContract",
                         "schema",
                         "schemaVersion",
                         "settings",
                         "traits",
                         "typography",
                         "undefinedInteractionProgram",
                         "stages",
                         "sessionStages",
                         "compositions",
                         "motionTracks",
                         "roomStageMounts",
                         "roomDropSurfaces",
                         "roomArchetypeStageMounts",
                         "roomArchetypeDropSurfaces"}))
        return Result<SharedProject, Diagnostics>::failure(decoder.take_diagnostics());

    const auto* schema_value = decoder.member(document, "schema", "");
    const auto* version_value = decoder.member(document, "schemaVersion", "");
    const auto* project_value = decoder.member(document, "project", "");
    const auto* settings_value = decoder.member(document, "settings", "");
    const auto* entrypoint_value = decoder.member(document, "entrypoint", "");
    const auto* flow_prediction_value = json_access::member(document, "flowPrediction");
    const auto* bootstrap_value = decoder.member(document, "bootstrapModule", "");
    const auto* save_contract_value = decoder.member(document, "saveContract", "");
    const auto* localization_value = decoder.member(document, "localization", "");
    const auto* inventories_value = decoder.member(document, "inventories", "");
    const auto* interactable_instances_value =
        decoder.member(document, "interactableInstances", "");
    const auto* properties_value = decoder.member(document, "properties", "");
    const auto* traits_value = decoder.member(document, "traits", "");
    const auto* archetypes_value = decoder.member(document, "archetypes", "");
    const auto* resources_value = decoder.member(document, "resources", "");
    const auto* definitions_value = decoder.member(document, "definitions", "");
    const auto* undefined_interaction_value =
        json_access::member(document, "undefinedInteractionProgram");
    auto spatial = decode_spatial_definitions(decoder, document);
    auto typography = decode_typography(decoder, document);
    auto profile_declarations = decode_profile_declarations(decoder, document);
    auto input_actions = decode_input_actions(decoder, document);

    auto schema = schema_value ? decoder.string(*schema_value, "/schema") : std::nullopt;
    if (schema && *schema != "noveltea.compiled.project") {
        if (*schema == "noveltea.runtime.project")
            decoder.error("compiled_project.unsupported_provisional_schema",
                          "The provisional 'noveltea.runtime.project' schema is unsupported; "
                          "expected 'noveltea.compiled.project' format version 1.",
                          "/schema");
        else
            decoder.error("compiled_project.unsupported_schema",
                          "Expected schema 'noveltea.compiled.project'.", "/schema");
        schema.reset();
    }
    auto version = version_value
                       ? decoder.unsigned_integer<std::uint32_t>(*version_value, "/schemaVersion")
                       : std::nullopt;
    if (version && *version != 1) {
        decoder.error("compiled_project.unsupported_version", "Only format version 1 is supported.",
                      "/schemaVersion");
        version.reset();
    }
    auto identity =
        project_value ? decode_project_identity(decoder, *project_value, "/project") : std::nullopt;
    auto settings =
        settings_value ? decode_settings(decoder, *settings_value, "/settings") : std::nullopt;
    auto entrypoint = entrypoint_value
                          ? decode_entrypoint(decoder, *entrypoint_value, "/entrypoint")
                          : std::nullopt;
    std::optional<FlowPredictionIndex> flow_prediction;
    if (flow_prediction_value && !flow_prediction_value->is_null()) {
        Decoder prediction_decoder(source_path);
        auto decoded = decode_flow_prediction_index(prediction_decoder, *flow_prediction_value,
                                                    "/flowPrediction");
        auto prediction_diagnostics = prediction_decoder.take_diagnostics();
        for (auto& diagnostic : prediction_diagnostics)
            diagnostic.severity = ErrorSeverity::Warning;
        if (decoded) {
            decoded->diagnostics = std::move(prediction_diagnostics);
            flow_prediction = std::move(*decoded);
        } else {
            FlowPredictionIndex degraded;
            degraded.diagnostics = std::move(prediction_diagnostics);
            flow_prediction = std::move(degraded);
        }
    }
    auto bootstrap = bootstrap_value ? decode_reference<ScriptId>(decoder, *bootstrap_value,
                                                                  "/bootstrapModule", "script")
                                     : std::nullopt;
    auto save_contract =
        save_contract_value ? decoder.string(*save_contract_value, "/saveContract") : std::nullopt;
    if (save_contract) {
        const auto suffix = std::string_view(*save_contract)
                                .substr(std::min<std::size_t>(4, save_contract->size()));
        const bool lowercase_hex = std::ranges::all_of(suffix, [](const char character) {
            return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f');
        });
        if (!save_contract->starts_with("sc2:") || save_contract->size() != 36 || !lowercase_hex) {
            decoder.error("compiled_project.invalid_save_contract",
                          "Save Contract must use canonical 'sc2:' identity spelling.",
                          "/saveContract");
            save_contract.reset();
        }
    }
    auto localization = localization_value
                            ? decode_localization(decoder, *localization_value, "/localization")
                            : std::nullopt;
    bool undefined_interaction_valid = true;
    std::optional<InteractionProgram> undefined_interaction_program;
    if (undefined_interaction_value && !undefined_interaction_value->is_null()) {
        auto decoded = decode_interaction_program(decoder, *undefined_interaction_value,
                                                  "/undefinedInteractionProgram");
        undefined_interaction_valid = decoded.has_value();
        if (decoded)
            undefined_interaction_program = std::move(*decoded);
    }
    auto inventories =
        inventories_value
            ? decoder.array<InventoryDefinition>(
                  *inventories_value, "/inventories",
                  [&](const jsoncons::json& item,
                      const std::string& pointer) -> std::optional<InventoryDefinition> {
                      if (!decoder.object(item, pointer, {"id", "label"}))
                          return std::nullopt;
                      const auto* id_value = decoder.member(item, "id", pointer);
                      const auto* label_value = decoder.member(item, "label", pointer);
                      auto id = id_value ? decoder.id<InventoryId>(*id_value,
                                                                   pointer_child(pointer, "id"))
                                         : std::nullopt;
                      auto label = label_value ? decoder.string(*label_value,
                                                                pointer_child(pointer, "label"))
                                               : std::nullopt;
                      return id && label ? std::optional<InventoryDefinition>(InventoryDefinition{
                                               std::move(*id), std::move(*label)})
                                         : std::nullopt;
                  })
            : std::nullopt;
    auto properties = properties_value
                          ? decoder.array<PropertyDeclaration>(
                                *properties_value, "/properties",
                                [&](const jsoncons::json& item, const std::string& pointer) {
                                    return decode_property(decoder, item, pointer);
                                })
                          : std::nullopt;
    auto interactable_instances =
        interactable_instances_value
            ? decoder.array<InteractableInstanceDeclaration>(
                  *interactable_instances_value, "/interactableInstances",
                  [&](const jsoncons::json& item, const std::string& pointer)
                      -> std::optional<InteractableInstanceDeclaration> {
                      if (!decoder.object(item, pointer,
                                          {"definition", "enabled", "featureOverrides", "id",
                                           "location", "localProperties", "materialOverride",
                                           "materialParameters", "materialTextures",
                                           "propertyOverrides", "quantity", "traitAdds",
                                           "traitRemoves", "visible"}))
                          return std::nullopt;
                      const auto* id_value = decoder.member(item, "id", pointer);
                      const auto* definition_value = decoder.member(item, "definition", pointer);
                      const auto* location_value = decoder.member(item, "location", pointer);
                      const auto* enabled_value = decoder.member(item, "enabled", pointer);
                      const auto* visible_value = decoder.member(item, "visible", pointer);
                      const auto* quantity_value = decoder.member(item, "quantity", pointer);
                      const auto* adds_value = decoder.member(item, "traitAdds", pointer);
                      const auto* removes_value = decoder.member(item, "traitRemoves", pointer);
                      const auto* overrides_value =
                          decoder.member(item, "propertyOverrides", pointer);
                      const auto* local_properties_value =
                          decoder.member(item, "localProperties", pointer);
                      const auto* material_override_value =
                          json_access::member(item, "materialOverride");
                      const auto* material_parameters_value =
                          json_access::member(item, "materialParameters");
                      const auto* material_textures_value =
                          json_access::member(item, "materialTextures");
                      const auto* feature_overrides_value =
                          decoder.member(item, "featureOverrides", pointer);
                      auto id = id_value ? decoder.id<InteractableInstanceId>(
                                               *id_value, pointer_child(pointer, "id"))
                                         : std::nullopt;
                      auto definition =
                          definition_value
                              ? decode_reference<InteractableDefinitionId>(
                                    decoder, *definition_value,
                                    pointer_child(pointer, "definition"), "interactable-definition")
                              : std::nullopt;
                      auto location = location_value
                                          ? decode_location(decoder, *location_value,
                                                            pointer_child(pointer, "location"))
                                          : std::nullopt;
                      auto enabled =
                          enabled_value
                              ? decoder.boolean(*enabled_value, pointer_child(pointer, "enabled"))
                              : std::nullopt;
                      auto visible =
                          visible_value
                              ? decoder.boolean(*visible_value, pointer_child(pointer, "visible"))
                              : std::nullopt;
                      auto quantity = quantity_value ? decoder.unsigned_integer<std::uint64_t>(
                                                           *quantity_value,
                                                           pointer_child(pointer, "quantity"), true)
                                                     : std::nullopt;
                      if (quantity && *quantity > max_interactable_quantity) {
                          decoder.error(k_code_number,
                                        "Interactable quantity exceeds the portable numeric range.",
                                        pointer_child(pointer, "quantity"));
                          quantity = std::nullopt;
                      }
                      const auto decode_traits =
                          [&](const jsoncons::json* value,
                              std::string_view member) -> std::optional<std::vector<TraitId>> {
                          if (!value)
                              return std::nullopt;
                          return decoder.array<TraitId>(
                              *value, pointer_child(pointer, member),
                              [&](const jsoncons::json& trait,
                                  const std::string& item_pointer) -> std::optional<TraitId> {
                                  return decoder.id<TraitId>(trait, item_pointer);
                              });
                      };
                      auto trait_adds = decode_traits(adds_value, "traitAdds");
                      auto trait_removes = decode_traits(removes_value, "traitRemoves");
                      auto property_overrides =
                          overrides_value
                              ? decoder.array<PropertyAssignment>(
                                    *overrides_value, pointer_child(pointer, "propertyOverrides"),
                                    [&](const jsoncons::json& assignment,
                                        const std::string& item_pointer)
                                        -> std::optional<PropertyAssignment> {
                                        if (!decoder.object(assignment, item_pointer,
                                                            {"propertyId", "value"}))
                                            return std::nullopt;
                                        const auto* property_value =
                                            decoder.member(assignment, "propertyId", item_pointer);
                                        const auto* value_value =
                                            decoder.member(assignment, "value", item_pointer);
                                        auto property =
                                            property_value
                                                ? decoder.id<PropertyId>(
                                                      *property_value,
                                                      pointer_child(item_pointer, "propertyId"))
                                                : std::nullopt;
                                        auto runtime_value =
                                            value_value ? decode_runtime_value(
                                                              decoder, *value_value,
                                                              pointer_child(item_pointer, "value"))
                                                        : std::nullopt;
                                        return property && runtime_value
                                                   ? std::optional<PropertyAssignment>(
                                                         PropertyAssignment{
                                                             std::move(*property),
                                                             std::move(*runtime_value)})
                                                   : std::nullopt;
                                    })
                              : std::nullopt;
                      auto local_properties =
                          local_properties_value
                              ? decoder.array<InstanceLocalProperty>(
                                    *local_properties_value,
                                    pointer_child(pointer, "localProperties"),
                                    [&](const jsoncons::json& local,
                                        const std::string& item_pointer)
                                        -> std::optional<InstanceLocalProperty> {
                                        if (!local.is_object())
                                            return std::nullopt;
                                        auto contract_json = local;
                                        const auto* value_value =
                                            decoder.member(local, "value", item_pointer);
                                        contract_json.erase("value");
                                        auto contract = decode_owner_property_contract(
                                            decoder, contract_json, item_pointer);
                                        auto runtime_value =
                                            value_value ? decode_runtime_value(
                                                              decoder, *value_value,
                                                              pointer_child(item_pointer, "value"))
                                                        : std::nullopt;
                                        return contract && runtime_value
                                                   ? std::optional<InstanceLocalProperty>(
                                                         InstanceLocalProperty{
                                                             std::move(*contract),
                                                             std::move(*runtime_value)})
                                                   : std::nullopt;
                                    })
                              : std::nullopt;
                      std::optional<MaterialId> material_override;
                      bool material_override_ok = true;
                      if (material_override_value) {
                          material_override = decode_reference<MaterialId>(
                              decoder, *material_override_value,
                              pointer_child(pointer, "materialOverride"), "material");
                          material_override_ok = material_override.has_value();
                      }
                      std::vector<MaterialApplicationParameterOverride> material_parameters;
                      std::vector<MaterialApplicationTextureOverride> material_textures;
                      bool material_specialization_ok = true;
                      if (material_parameters_value || material_textures_value) {
                          auto application = jsoncons::json::object({
                              {"material", jsoncons::json::object({
                                               {"kind", "material"},
                                               {"id", "instance-specialization"},
                                           })},
                              {"parameters", material_parameters_value ? *material_parameters_value
                                                                       : jsoncons::json::array()},
                              {"textures", material_textures_value ? *material_textures_value
                                                                   : jsoncons::json::array()},
                          });
                          auto decoded_application =
                              decode_material_application(decoder, application, pointer);
                          material_specialization_ok = decoded_application.has_value();
                          if (decoded_application) {
                              material_parameters = std::move(decoded_application->parameters);
                              material_textures = std::move(decoded_application->textures);
                          }
                      }
                      auto feature_overrides =
                          feature_overrides_value
                              ? decoder.array<InteractableFeatureOverride>(
                                    *feature_overrides_value,
                                    pointer_child(pointer, "featureOverrides"),
                                    [&](const jsoncons::json& override_value,
                                        const std::string& override_pointer)
                                        -> std::optional<InteractableFeatureOverride> {
                                        if (!decoder.object(override_value, override_pointer,
                                                            {"featureId", "propertyOverrides",
                                                             "traitAdds", "traitRemoves"}))
                                            return std::nullopt;
                                        const auto* feature_value = decoder.member(
                                            override_value, "featureId", override_pointer);
                                        const auto* override_adds = decoder.member(
                                            override_value, "traitAdds", override_pointer);
                                        const auto* override_removes = decoder.member(
                                            override_value, "traitRemoves", override_pointer);
                                        const auto* override_properties = decoder.member(
                                            override_value, "propertyOverrides", override_pointer);
                                        auto feature =
                                            feature_value
                                                ? decoder.id<FeatureId>(
                                                      *feature_value,
                                                      pointer_child(override_pointer, "featureId"))
                                                : std::nullopt;
                                        const auto decode_override_traits =
                                            [&](const jsoncons::json* values,
                                                std::string_view member)
                                            -> std::optional<std::vector<TraitId>> {
                                            if (!values)
                                                return std::nullopt;
                                            return decoder.array<TraitId>(
                                                *values, pointer_child(override_pointer, member),
                                                [&](const jsoncons::json& trait,
                                                    const std::string& trait_pointer)
                                                    -> std::optional<TraitId> {
                                                    return decoder.id<TraitId>(trait,
                                                                               trait_pointer);
                                                });
                                        };
                                        auto adds =
                                            decode_override_traits(override_adds, "traitAdds");
                                        auto removes = decode_override_traits(override_removes,
                                                                              "traitRemoves");
                                        auto properties =
                                            override_properties
                                                ? decoder.array<PropertyAssignment>(
                                                      *override_properties,
                                                      pointer_child(override_pointer,
                                                                    "propertyOverrides"),
                                                      [&](const jsoncons::json& assignment,
                                                          const std::string& assignment_pointer)
                                                          -> std::optional<PropertyAssignment> {
                                                          if (!decoder.object(
                                                                  assignment, assignment_pointer,
                                                                  {"propertyId", "value"}))
                                                              return std::nullopt;
                                                          const auto* property_value =
                                                              decoder.member(assignment,
                                                                             "propertyId",
                                                                             assignment_pointer);
                                                          const auto* runtime_value =
                                                              decoder.member(assignment, "value",
                                                                             assignment_pointer);
                                                          auto property =
                                                              property_value
                                                                  ? decoder.id<PropertyId>(
                                                                        *property_value,
                                                                        pointer_child(
                                                                            assignment_pointer,
                                                                            "propertyId"))
                                                                  : std::nullopt;
                                                          auto value =
                                                              runtime_value
                                                                  ? decode_runtime_value(
                                                                        decoder, *runtime_value,
                                                                        pointer_child(
                                                                            assignment_pointer,
                                                                            "value"))
                                                                  : std::nullopt;
                                                          return property && value
                                                                     ? std::optional<
                                                                           PropertyAssignment>(
                                                                           PropertyAssignment{
                                                                               std::move(*property),
                                                                               std::move(*value)})
                                                                     : std::nullopt;
                                                      })
                                                : std::nullopt;
                                        return feature && adds && removes && properties
                                                   ? std::optional<InteractableFeatureOverride>(
                                                         InteractableFeatureOverride{
                                                             std::move(*feature), std::move(*adds),
                                                             std::move(*removes),
                                                             std::move(*properties)})
                                                   : std::nullopt;
                                    })
                              : std::nullopt;
                      if (!id || !definition || !location || !enabled || !visible || !quantity ||
                          !trait_adds || !trait_removes || !property_overrides ||
                          !local_properties || !material_override_ok ||
                          !material_specialization_ok || !feature_overrides)
                          return std::nullopt;
                      return InteractableInstanceDeclaration{std::move(*id),
                                                             std::move(*definition),
                                                             std::move(*location),
                                                             *enabled,
                                                             *visible,
                                                             *quantity,
                                                             std::move(*trait_adds),
                                                             std::move(*trait_removes),
                                                             std::move(*property_overrides),
                                                             std::move(*local_properties),
                                                             std::move(material_override),
                                                             std::move(material_parameters),
                                                             std::move(material_textures),
                                                             std::move(*feature_overrides)};
                  })
            : std::nullopt;
    auto traits = traits_value ? decoder.array<TraitDeclaration>(
                                     *traits_value, "/traits",
                                     [&](const jsoncons::json& item, const std::string& pointer) {
                                         return decode_trait(decoder, item, pointer);
                                     })
                               : std::nullopt;
    auto archetypes = archetypes_value
                          ? decoder.array<ArchetypeDefinition>(
                                *archetypes_value, "/archetypes",
                                [&](const jsoncons::json& item, const std::string& pointer) {
                                    return decode_archetype(decoder, item, pointer);
                                })
                          : std::nullopt;

    std::optional<std::vector<AssetResource>> assets;
    std::optional<std::vector<AnimationResource>> animations{std::in_place};
    std::optional<std::vector<LayoutResource>> layouts;
    std::optional<std::vector<MaterialInterfaceResource>> material_interfaces;
    std::optional<std::vector<ScriptResource>> scripts;
    if (resources_value &&
        decoder.object(*resources_value, "/resources",
                       {"animations", "assets", "layouts", "materialInterfaces", "scripts"})) {
        const auto* assets_value = decoder.member(*resources_value, "assets", "/resources");
        const auto* animations_value =
            resources_value->contains("animations")
                ? decoder.member(*resources_value, "animations", "/resources")
                : nullptr;
        const auto* layouts_value = decoder.member(*resources_value, "layouts", "/resources");
        const auto* material_interfaces_value =
            decoder.member(*resources_value, "materialInterfaces", "/resources");
        const auto* scripts_value = decoder.member(*resources_value, "scripts", "/resources");
        if (assets_value)
            assets = decoder.array<AssetResource>(
                *assets_value, "/resources/assets",
                [&](const jsoncons::json& item, const std::string& pointer) {
                    return decode_asset(decoder, item, pointer);
                });
        if (animations_value)
            animations = decoder.array<AnimationResource>(
                *animations_value, "/resources/animations",
                [&](const jsoncons::json& item, const std::string& pointer) {
                    return decode_animation(decoder, item, pointer);
                });
        if (layouts_value)
            layouts = decoder.array<LayoutResource>(
                *layouts_value, "/resources/layouts",
                [&](const jsoncons::json& item, const std::string& pointer) {
                    return decode_layout(decoder, item, pointer);
                });
        if (material_interfaces_value)
            material_interfaces = decoder.array<MaterialInterfaceResource>(
                *material_interfaces_value, "/resources/materialInterfaces",
                [&](const jsoncons::json& item, const std::string& pointer) {
                    return decode_material_interface(decoder, item, pointer);
                });
        if (scripts_value)
            scripts = decoder.array<ScriptResource>(
                *scripts_value, "/resources/scripts",
                [&](const jsoncons::json& item, const std::string& pointer) {
                    return decode_script(decoder, item, pointer);
                });
    }

    std::optional<std::vector<CharacterDefinition>> characters;
    std::optional<std::vector<RoomDefinition>> rooms;
    std::optional<std::vector<InteractableDefinition>> interactables;
    std::optional<std::vector<VerbDefinition>> verbs;
    std::optional<std::vector<InteractionDefinition>> interactions;
    std::optional<std::vector<SceneDefinition>> scenes;
    std::optional<std::vector<DialogueDefinition>> dialogues;
    std::optional<std::vector<MapDefinition>> maps;
    if (definitions_value && decoder.object(*definitions_value, "/definitions",
                                            {"characters", "dialogues", "interactables",
                                             "interactions", "maps", "rooms", "scenes", "verbs"})) {
#define NOVELTEA_DECODE_DEFINITION(member_name, variable_name, type_name, function_name)           \
    if (const auto* collection = decoder.member(*definitions_value, member_name, "/definitions"))  \
    variable_name =                                                                                \
        decoder.array<type_name>(*collection, "/definitions/" member_name,                         \
                                 [&](const jsoncons::json& item, const std::string& pointer) {     \
                                     return function_name(decoder, item, pointer);                 \
                                 })
        NOVELTEA_DECODE_DEFINITION("characters", characters, CharacterDefinition, decode_character);
        NOVELTEA_DECODE_DEFINITION("rooms", rooms, RoomDefinition, decode_room);
        NOVELTEA_DECODE_DEFINITION("interactables", interactables, InteractableDefinition,
                                   decode_interactable);
        NOVELTEA_DECODE_DEFINITION("verbs", verbs, VerbDefinition, decode_verb);
        NOVELTEA_DECODE_DEFINITION("interactions", interactions, InteractionDefinition,
                                   decode_interaction);
        NOVELTEA_DECODE_DEFINITION("scenes", scenes, SceneDefinition, decode_scene);
        NOVELTEA_DECODE_DEFINITION("dialogues", dialogues, DialogueDefinition, decode_dialogue);
        NOVELTEA_DECODE_DEFINITION("maps", maps, MapDefinition, decode_map);
#undef NOVELTEA_DECODE_DEFINITION
    }
    if (rooms) {
        for (const auto& room : *rooms)
            if (!spatial || !spatial->room_mounts.contains(room.identity.id))
                decoder.error("spatial.room_stage_stack_required",
                              "Compiled Room requires an explicit ordered Stage stack.",
                              "/roomStageMounts/" + room.identity.id.text());
        if (spatial)
            for (const auto& [room, mounts] : spatial->room_mounts) {
                (void)mounts;
                if (std::ranges::none_of(
                        *rooms, [&](const auto& value) { return value.identity.id == room; }))
                    decoder.error("spatial.unknown_room_mount_owner",
                                  "Stage mount stack refers to an unknown Room.",
                                  "/roomStageMounts/" + room.text());
            }
    }
    if (archetypes) {
        for (const auto& archetype : *archetypes)
            if (archetype.kind == GameplayInstanceKind::Room &&
                (!spatial || !spatial->room_archetypes.contains(archetype.id)))
                decoder.error("spatial.room_stage_stack_required",
                              "Room Archetype requires an explicit Stage stack.",
                              "/roomArchetypeStageMounts/" + archetype.id.text());
        if (spatial)
            for (const auto& [id, configuration] : spatial->room_archetypes) {
                (void)configuration;
                if (std::ranges::none_of(*archetypes, [&](const auto& archetype) {
                        return archetype.id == id && archetype.kind == GameplayInstanceKind::Room;
                    }))
                    decoder.error("spatial.unknown_room_mount_owner",
                                  "Stage stack owner must be a Room Archetype.",
                                  "/roomArchetypeStageMounts/" + id.text());
            }
    }

    if (inventories)
        decoder.duplicate_ids(
            *inventories, "/inventories",
            [](const InventoryDefinition& value) -> const InventoryId& { return value.id; });
    if (properties) {
        for (std::size_t index = 0; index < properties->size(); ++index) {
            const auto& property = (*properties)[index];
            for (std::size_t previous = 0; previous < index; ++previous) {
                const auto& candidate = (*properties)[previous];
                const bool same_registry_identity =
                    !property.exact_owner && !candidate.exact_owner && property.id == candidate.id;
                const bool same_exact_identity = property.exact_owner && candidate.exact_owner &&
                                                 property.id == candidate.id &&
                                                 *property.exact_owner == *candidate.exact_owner;
                if (!same_registry_identity && !same_exact_identity)
                    continue;
                decoder.error("compiled_project.duplicate_id",
                              "Duplicate Property identity '" + property.id.text() + "'.",
                              "/properties/" + std::to_string(index) + "/id");
                break;
            }
        }
    }
    if (interactable_instances)
        decoder.duplicate_ids(
            *interactable_instances, "/interactableInstances",
            [](const InteractableInstanceDeclaration& value) -> const InteractableInstanceId& {
                return value.id;
            });
    if (traits)
        decoder.duplicate_ids(
            *traits, "/traits",
            [](const TraitDeclaration& value) -> const TraitId& { return value.id; });
    if (archetypes)
        decoder.duplicate_ids(
            *archetypes, "/archetypes",
            [](const ArchetypeDefinition& value) -> const ArchetypeId& { return value.id; });
    if (assets)
        decoder.duplicate_ids(
            *assets, "/resources/assets",
            [](const AssetResource& value) -> const AssetId& { return value.id; });
    if (animations)
        decoder.duplicate_ids(
            *animations, "/resources/animations",
            [](const AnimationResource& value) -> const AnimationId& { return value.id; });
    if (layouts)
        decoder.duplicate_ids(
            *layouts, "/resources/layouts",
            [](const LayoutResource& value) -> const LayoutId& { return value.id; });
    if (material_interfaces)
        decoder.duplicate_ids(
            *material_interfaces, "/resources/materialInterfaces",
            [](const MaterialInterfaceResource& value) -> const MaterialId& { return value.id; });
    if (scripts)
        decoder.duplicate_ids(
            *scripts, "/resources/scripts",
            [](const ScriptResource& value) -> const ScriptId& { return value.id; });
#define NOVELTEA_DUPLICATE_DEFINITION(variable_name, pointer, id_type)                             \
    if (variable_name)                                                                             \
    decoder.duplicate_ids(*variable_name, pointer,                                                 \
                          [](const auto& value) -> const id_type& { return value.identity.id; })
    NOVELTEA_DUPLICATE_DEFINITION(characters, "/definitions/characters", CharacterId);
    NOVELTEA_DUPLICATE_DEFINITION(rooms, "/definitions/rooms", RoomId);
    NOVELTEA_DUPLICATE_DEFINITION(interactables, "/definitions/interactables",
                                  InteractableDefinitionId);
    NOVELTEA_DUPLICATE_DEFINITION(verbs, "/definitions/verbs", VerbId);
    NOVELTEA_DUPLICATE_DEFINITION(interactions, "/definitions/interactions", InteractionId);
    NOVELTEA_DUPLICATE_DEFINITION(scenes, "/definitions/scenes", SceneId);
    NOVELTEA_DUPLICATE_DEFINITION(dialogues, "/definitions/dialogues", DialogueId);
    NOVELTEA_DUPLICATE_DEFINITION(maps, "/definitions/maps", MapId);
#undef NOVELTEA_DUPLICATE_DEFINITION

    const bool complete = schema && version && identity && settings && entrypoint && bootstrap &&
                          save_contract && localization && inventories && properties && traits &&
                          archetypes && interactable_instances && assets && animations && layouts &&
                          material_interfaces && scripts && characters && rooms && interactables &&
                          verbs && interactions && undefined_interaction_valid && scenes &&
                          dialogues && maps;
    if (!complete || decoder.failed())
        return Result<SharedProject, Diagnostics>::failure(decoder.take_diagnostics());
    spatial = with_default_property_inputs(std::move(spatial), *properties);

    return Result<SharedProject, Diagnostics>::success(
        SharedProject{std::move(*identity),
                      std::move(*settings),
                      std::move(*entrypoint),
                      std::move(flow_prediction),
                      std::move(*bootstrap),
                      std::move(*save_contract),
                      std::move(*localization),
                      std::move(*properties),
                      std::move(*traits),
                      std::move(*archetypes),
                      std::move(*inventories),
                      std::move(*assets),
                      std::move(*animations),
                      std::move(*layouts),
                      std::move(*material_interfaces),
                      std::move(*scripts),
                      std::move(*characters),
                      std::move(*rooms),
                      std::move(*interactables),
                      std::move(*interactable_instances),
                      std::move(*verbs),
                      std::move(*interactions),
                      std::move(undefined_interaction_program),
                      std::move(*scenes),
                      std::move(*dialogues),
                      std::move(*maps),
                      std::move(spatial),
                      std::move(typography),
                      std::move(profile_declarations),
                      std::move(input_actions)});
}

} // namespace noveltea::core::compiled::wire
