#include "internal.hpp"
#include "../audio_loop_codec.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/model_playback.hpp"
#include "noveltea/core/particle_spawner.hpp"
#include "noveltea/core/prepared_model.hpp"
#include "noveltea/core/stage_node_key.hpp"

namespace noveltea::core::compiled::wire::detail {

namespace {

std::optional<ScenePresentationOwner> decode_scene_presentation_owner(Decoder& decoder,
                                                                      const jsoncons::json& value,
                                                                      std::string_view pointer)
{
    return decoder.enumeration<ScenePresentationOwner>(
        value, pointer,
        {{"invocation", ScenePresentationOwner::Invocation},
         {"active-room", ScenePresentationOwner::ActiveRoom},
         {"runtime-session", ScenePresentationOwner::RuntimeSession}});
}

std::optional<MaterialParameterValue> decode_material_parameter_value(Decoder& decoder,
                                                                      const jsoncons::json& value,
                                                                      std::string_view pointer)
{
    if (!decoder.object(value, pointer, {"type", "value"}))
        return std::nullopt;
    const auto* type_value = decoder.member(value, "type", pointer);
    const auto* payload = decoder.member(value, "value", pointer);
    auto type =
        type_value ? decoder.string(*type_value, pointer_child(pointer, "type")) : std::nullopt;
    if (!type || payload == nullptr)
        return std::nullopt;
    const auto payload_pointer = pointer_child(pointer, "value");
    if (*type == "float") {
        auto number = decoder.finite_number(*payload, payload_pointer);
        return number ? std::optional<MaterialParameterValue>(*number) : std::nullopt;
    }
    const auto vector = [&](std::size_t size) -> std::optional<std::vector<double>> {
        if (!payload->is_array() || payload->size() != size) {
            decoder.error(k_code_type, "Material vector value has the wrong component count.",
                          payload_pointer);
            return std::nullopt;
        }
        std::vector<double> result;
        result.reserve(size);
        for (std::size_t index = 0; index < size; ++index) {
            const auto* elem = json_access::element(*payload, index);
            auto component =
                elem ? decoder.finite_number(*elem, payload_pointer + "/" + std::to_string(index))
                     : std::nullopt;
            if (!component)
                return std::nullopt;
            result.push_back(*component);
        }
        return result;
    };
    if (*type == "vec2") {
        auto values = vector(2);
        return values ? std::optional<MaterialParameterValue>(
                            std::array<double, 2>{(*values)[0], (*values)[1]})
                      : std::nullopt;
    }
    if (*type == "vec3") {
        auto values = vector(3);
        return values ? std::optional<MaterialParameterValue>(
                            std::array<double, 3>{(*values)[0], (*values)[1], (*values)[2]})
                      : std::nullopt;
    }
    if (*type == "vec4") {
        auto values = vector(4);
        return values ? std::optional<MaterialParameterValue>(std::array<double, 4>{
                            (*values)[0], (*values)[1], (*values)[2], (*values)[3]})
                      : std::nullopt;
    }
    if (*type == "color") {
        if (!decoder.object(*payload, payload_pointer, {"a", "b", "g", "r"}))
            return std::nullopt;
        const auto component = [&](std::string_view name) -> std::optional<double> {
            const auto* item = decoder.member(*payload, name, payload_pointer);
            return item ? decoder.finite_number(*item, pointer_child(payload_pointer, name))
                        : std::nullopt;
        };
        auto r = component("r");
        auto g = component("g");
        auto b = component("b");
        auto a = component("a");
        return r && g && b && a
                   ? std::optional<MaterialParameterValue>(MaterialColorValue{*r, *g, *b, *a})
                   : std::nullopt;
    }
    if (*type == "int") {
        const auto integer = json_access::get<std::int64_t>(*payload);
        if (!integer) {
            decoder.error(k_code_number, "Material integer value must be an integer.",
                          payload_pointer);
            return std::nullopt;
        }
        return MaterialParameterValue{*integer};
    }
    if (*type == "bool") {
        auto flag = decoder.boolean(*payload, payload_pointer);
        return flag ? std::optional<MaterialParameterValue>(*flag) : std::nullopt;
    }
    decoder.error(k_code_variant, "Unknown Material Parameter value type.",
                  pointer_child(pointer, "type"));
    return std::nullopt;
}

bool decode_layout_scale_overrides(Decoder& decoder, const jsoncons::json& owner,
                                   std::string_view pointer, LayoutScaleOverrides& overrides)
{
    const auto* value = json_access::member(owner, "scaleOverrides");
    if (!value)
        return true;
    const auto overrides_pointer = pointer_child(pointer, "scaleOverrides");
    if (!decoder.object(*value, overrides_pointer, {"text", "ui"}))
        return false;
    const auto decode_value = [&](std::string_view name) -> std::optional<LayoutScaleInheritance> {
        const auto* member = json_access::member(*value, name);
        if (!member)
            return std::nullopt;
        return decoder.enumeration<LayoutScaleInheritance>(
            *member, pointer_child(overrides_pointer, name),
            {{"inherit", LayoutScaleInheritance::Inherit},
             {"ignore", LayoutScaleInheritance::Ignore}});
    };
    if (value->contains("ui")) {
        overrides.ui = decode_value("ui");
        if (!overrides.ui)
            return false;
    }
    if (value->contains("text")) {
        overrides.text = decode_value("text");
        if (!overrides.text)
            return false;
    }
    return true;
}

std::optional<std::vector<SceneInputBinding>>
decode_scene_input_bindings(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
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

std::optional<CharacterInitialWorldLocation>
decode_character_world_location(Decoder& decoder, const jsoncons::json& value,
                                std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected Character world location object.",
                      std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "unplaced") {
        decoder.object(value, pointer, {"kind"});
        return UnplacedLocation{};
    }
    if (*kind == "room") {
        decoder.object(value, pointer, {"kind", "room"});
        const auto* room_value = decoder.member(value, "room", pointer);
        auto room = room_value ? decode_reference<RoomId>(decoder, *room_value,
                                                          pointer_child(pointer, "room"), "room")
                               : std::nullopt;
        return room ? std::optional<CharacterInitialWorldLocation>(RoomLocation{*room})
                    : std::nullopt;
    }
    decoder.error(k_code_variant, "Unknown Character world location kind.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<SceneGameplayInstanceRef>
decode_scene_instance_ref(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected Scene Gameplay Instance reference object.",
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
        auto id = member ? decode_reference<RoomId>(decoder, *member,
                                                    pointer_child(pointer, "room"), "room")
                         : std::nullopt;
        return id ? std::optional<SceneGameplayInstanceRef>(*id) : std::nullopt;
    }
    if (*kind == "character") {
        decoder.object(value, pointer, {"character", "kind"});
        const auto* member = decoder.member(value, "character", pointer);
        auto id = member ? decode_reference<CharacterId>(
                               decoder, *member, pointer_child(pointer, "character"), "character")
                         : std::nullopt;
        return id ? std::optional<SceneGameplayInstanceRef>(*id) : std::nullopt;
    }
    if (*kind == "interactable") {
        decoder.object(value, pointer, {"interactable", "kind"});
        const auto* member = decoder.member(value, "interactable", pointer);
        auto id =
            member ? decode_reference<InteractableInstanceId>(
                         decoder, *member, pointer_child(pointer, "interactable"), "interactable")
                   : std::nullopt;
        return id ? std::optional<SceneGameplayInstanceRef>(*id) : std::nullopt;
    }
    decoder.error(k_code_variant, "Unknown Scene Gameplay Instance reference kind.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<SceneInstanceConfigurationSource>
decode_scene_configuration_source(Decoder& decoder, const jsoncons::json& value,
                                  std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected Scene instance configuration source object.",
                      std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "archetype") {
        decoder.object(value, pointer, {"archetype", "kind"});
        const auto* member = decoder.member(value, "archetype", pointer);
        auto id = member ? decode_reference<ArchetypeId>(
                               decoder, *member, pointer_child(pointer, "archetype"), "archetype")
                         : std::nullopt;
        return id ? std::optional<SceneInstanceConfigurationSource>(
                        SceneArchetypeConfigurationSource{*id})
                  : std::nullopt;
    }
    if (*kind == "compiled-instance" || *kind == "effective-instance") {
        decoder.object(value, pointer, {"instance", "kind"});
        const auto* member = decoder.member(value, "instance", pointer);
        auto instance =
            member ? decode_scene_instance_ref(decoder, *member, pointer_child(pointer, "instance"))
                   : std::nullopt;
        if (!instance)
            return std::nullopt;
        if (*kind == "compiled-instance")
            return SceneCompiledInstanceConfigurationSource{std::move(*instance)};
        return SceneEffectiveInstanceConfigurationSource{std::move(*instance)};
    }
    decoder.error(k_code_variant, "Unknown Scene instance configuration source kind.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

} // namespace

namespace {

std::optional<SceneRuntimeWorldOperation> decode_scene_world_operation(Decoder& decoder,
                                                                       const jsoncons::json& value,
                                                                       std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected Scene runtime-world operation object.",
                      std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    if (!kind)
        return std::nullopt;
    if (*kind == "create-room") {
        decoder.object(value, pointer, {"kind", "source"});
        const auto* source_value = decoder.member(value, "source", pointer);
        auto source = source_value ? decode_scene_configuration_source(
                                         decoder, *source_value, pointer_child(pointer, "source"))
                                   : std::nullopt;
        return source ? std::optional<SceneRuntimeWorldOperation>(
                            CreateRoomSceneWorldOperation{std::move(*source)})
                      : std::nullopt;
    }
    if (*kind == "create-character") {
        decoder.object(value, pointer, {"enabled", "kind", "location", "source", "visible"});
        const auto* source_value = decoder.member(value, "source", pointer);
        const auto* location_value = decoder.member(value, "location", pointer);
        const auto* enabled_value = decoder.member(value, "enabled", pointer);
        const auto* visible_value = decoder.member(value, "visible", pointer);
        auto source = source_value ? decode_scene_configuration_source(
                                         decoder, *source_value, pointer_child(pointer, "source"))
                                   : std::nullopt;
        auto location = location_value
                            ? decode_character_world_location(decoder, *location_value,
                                                              pointer_child(pointer, "location"))
                            : std::nullopt;
        auto enabled = enabled_value
                           ? decoder.boolean(*enabled_value, pointer_child(pointer, "enabled"))
                           : std::nullopt;
        auto visible = visible_value
                           ? decoder.boolean(*visible_value, pointer_child(pointer, "visible"))
                           : std::nullopt;
        return source && location && enabled && visible
                   ? std::optional<SceneRuntimeWorldOperation>(CreateCharacterSceneWorldOperation{
                         std::move(*source), std::move(*location), *enabled, *visible})
                   : std::nullopt;
    }
    if (*kind == "create-interactable") {
        decoder.object(value, pointer,
                       {"definition", "enabled", "kind", "location", "quantity", "roomPresentation",
                        "visible"});
        const auto* definition_value = decoder.member(value, "definition", pointer);
        const auto* quantity_value = decoder.member(value, "quantity", pointer);
        const auto* location_value = decoder.member(value, "location", pointer);
        const auto* enabled_value = decoder.member(value, "enabled", pointer);
        const auto* visible_value = decoder.member(value, "visible", pointer);
        const auto* presentation_value = decoder.member(value, "roomPresentation", pointer);
        auto definition = definition_value
                              ? decode_reference<InteractableDefinitionId>(
                                    decoder, *definition_value,
                                    pointer_child(pointer, "definition"), "interactable-definition")
                              : std::nullopt;
        auto quantity = quantity_value ? decoder.unsigned_integer<std::uint64_t>(
                                             *quantity_value, pointer_child(pointer, "quantity"))
                                       : std::nullopt;
        auto location = location_value ? decode_location(decoder, *location_value,
                                                         pointer_child(pointer, "location"))
                                       : std::nullopt;
        auto enabled = enabled_value
                           ? decoder.boolean(*enabled_value, pointer_child(pointer, "enabled"))
                           : std::nullopt;
        auto visible = visible_value
                           ? decoder.boolean(*visible_value, pointer_child(pointer, "visible"))
                           : std::nullopt;
        auto presentation =
            presentation_value
                ? decoder.string(*presentation_value, pointer_child(pointer, "roomPresentation"))
                : std::nullopt;
        if (!definition || !quantity || !location || !enabled || !visible || !presentation)
            return std::nullopt;
        RoomPresentationPolicy room_presentation = RoomPresentationPolicy::Resolve;
        if (*presentation == "none")
            room_presentation = RoomPresentationPolicy::None;
        else if (*presentation != "resolve") {
            decoder.error(k_code_variant,
                          "Create Interactable roomPresentation must be 'resolve' or 'none'.",
                          pointer_child(pointer, "roomPresentation"));
            return std::nullopt;
        }
        return CreateInteractableSceneWorldOperation{
            std::move(*definition), *quantity, std::move(*location), *enabled, *visible,
            room_presentation};
    }
    if (*kind == "replace-configuration") {
        decoder.object(value, pointer, {"instance", "kind", "source"});
        const auto* instance_value = decoder.member(value, "instance", pointer);
        const auto* source_value = decoder.member(value, "source", pointer);
        auto instance = instance_value
                            ? decode_scene_instance_ref(decoder, *instance_value,
                                                        pointer_child(pointer, "instance"))
                            : std::nullopt;
        auto source = source_value ? decode_scene_configuration_source(
                                         decoder, *source_value, pointer_child(pointer, "source"))
                                   : std::nullopt;
        return instance && source ? std::optional<SceneRuntimeWorldOperation>(
                                        ReplaceConfigurationSceneWorldOperation{
                                            std::move(*instance), std::move(*source)})
                                  : std::nullopt;
    }
    if (*kind == "clear-configuration" || *kind == "destroy-instance") {
        decoder.object(value, pointer, {"instance", "kind"});
        const auto* instance_value = decoder.member(value, "instance", pointer);
        auto instance = instance_value
                            ? decode_scene_instance_ref(decoder, *instance_value,
                                                        pointer_child(pointer, "instance"))
                            : std::nullopt;
        if (!instance)
            return std::nullopt;
        if (*kind == "clear-configuration")
            return ClearConfigurationSceneWorldOperation{std::move(*instance)};
        return DestroyInstanceSceneWorldOperation{std::move(*instance)};
    }
    if (*kind == "retarget-room-exit") {
        decoder.object(value, pointer, {"exitId", "kind", "room", "target"});
        const auto* room_value = decoder.member(value, "room", pointer);
        const auto* exit_value = decoder.member(value, "exitId", pointer);
        const auto* target_value = decoder.member(value, "target", pointer);
        auto room = room_value ? decode_reference<RoomId>(decoder, *room_value,
                                                          pointer_child(pointer, "room"), "room")
                               : std::nullopt;
        auto exit = exit_value
                        ? decoder.id<RoomExitId>(*exit_value, pointer_child(pointer, "exitId"))
                        : std::nullopt;
        auto target = target_value
                          ? decode_reference<RoomId>(decoder, *target_value,
                                                     pointer_child(pointer, "target"), "room")
                          : std::nullopt;
        return room && exit && target
                   ? std::optional<SceneRuntimeWorldOperation>(RetargetRoomExitSceneWorldOperation{
                         std::move(*room), std::move(*exit), std::move(*target)})
                   : std::nullopt;
    }
    decoder.error(k_code_variant, "Unknown Scene runtime-world operation kind.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

} // namespace

static std::optional<StageMotionInstructionTarget>
decode_playback_target(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    const auto* target_value = decoder.member(value, "target", pointer);
    const auto target_path = pointer_child(pointer, "target");
    std::optional<StageMotionInstructionTarget> target;
    if (target_value && decoder.object(*target_value, target_path, {"slotId", "address"})) {
        const auto* slot_value = decoder.member(*target_value, "slotId", target_path);
        const auto* address_value = decoder.member(*target_value, "address", target_path);
        auto slot = slot_value ? decoder.id<StageMountSlotId>(*slot_value,
                                                              pointer_child(target_path, "slotId"))
                               : std::nullopt;
        const auto address_path = pointer_child(target_path, "address");
        if (address_value &&
            decoder.object(*address_value, address_path, {"compositionInstances", "terminal"})) {
            const auto* instances_v =
                decoder.member(*address_value, "compositionInstances", address_path);
            const auto* terminal_v = decoder.member(*address_value, "terminal", address_path);
            auto instances =
                instances_v
                    ? decoder.array<StageNodePath>(
                          *instances_v, pointer_child(address_path, "compositionInstances"),
                          [&](const auto& entry, const auto& entry_path) {
                              return decoder.array<StageNodeId>(
                                  entry, entry_path, [&](const auto& seg, const auto& seg_path) {
                                      return decoder.id<StageNodeId>(seg, seg_path);
                                  });
                          })
                    : std::nullopt;
            auto terminal = terminal_v ? decoder.array<StageNodeId>(
                                             *terminal_v, pointer_child(address_path, "terminal"),
                                             [&](const auto& seg, const auto& seg_path) {
                                                 return decoder.id<StageNodeId>(seg, seg_path);
                                             })
                                       : std::nullopt;
            if (slot && instances && terminal) {
                StageNodeAddress addr{std::move(*instances), std::move(*terminal)};
                if (!valid_stage_node_address(addr))
                    decoder.error(k_code_type, "Invalid Stage playback target address.",
                                  address_path);
                else
                    target = StageMotionInstructionTarget{std::move(*slot), std::move(addr)};
            }
        }
    }
    return target;
}

static std::optional<StageNodeAddress>
decode_public_node_address(Decoder& decoder, const jsoncons::json& value, const std::string& path)
{
    if (!decoder.object(value, path, {"compositionInstances", "terminal"}))
        return std::nullopt;
    const auto* instances = decoder.member(value, "compositionInstances", path);
    const auto* terminal_value = decoder.member(value, "terminal", path);
    if (!instances || !terminal_value)
        return std::nullopt;
    if (!instances->is_array() || !instances->empty()) {
        decoder.error(k_code_variant, "Nodes inside a Composition are private.",
                      pointer_child(path, "compositionInstances"));
        return std::nullopt;
    }
    auto terminal = decoder.array<StageNodeId>(
        *terminal_value, pointer_child(path, "terminal"),
        [&](const auto& id, const auto& id_path) { return decoder.id<StageNodeId>(id, id_path); });
    return terminal ? std::optional{StageNodeAddress{{}, std::move(*terminal)}} : std::nullopt;
}

// The timing fields that every eased Stage change shares.
struct StageEaseTiming {
    std::uint64_t duration_ms = 0;
    TransitionEasing easing = TransitionEasing::Linear;
    LayoutClockDomain clock = LayoutClockDomain::Gameplay;
    bool skippable = true;
    PresentationInstructionWait wait = ImmediateWait{};
};

static std::optional<StageEaseTiming>
decode_stage_ease_timing(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    const auto* duration_value = decoder.member(value, "durationMs", pointer);
    const auto* easing_value = decoder.member(value, "easing", pointer);
    const auto* clock_value = decoder.member(value, "clock", pointer);
    const auto* skippable_value = decoder.member(value, "skippable", pointer);
    const auto* await_value = decoder.member(value, "await", pointer);
    const auto duration = duration_value
                              ? decoder.unsigned_integer<std::uint64_t>(
                                    *duration_value, pointer_child(pointer, "durationMs"))
                              : std::nullopt;
    const auto easing =
        easing_value
            ? decoder.enumeration<TransitionEasing>(*easing_value, pointer_child(pointer, "easing"),
                                                    {{"linear", TransitionEasing::Linear},
                                                     {"ease-in", TransitionEasing::EaseIn},
                                                     {"ease-out", TransitionEasing::EaseOut},
                                                     {"ease-in-out", TransitionEasing::EaseInOut}})
            : std::nullopt;
    const auto clock = clock_value ? decoder.enumeration<LayoutClockDomain>(
                                         *clock_value, pointer_child(pointer, "clock"),
                                         {{"gameplay", LayoutClockDomain::Gameplay},
                                          {"unscaled", LayoutClockDomain::UnscaledPresentation}})
                                   : std::nullopt;
    const auto skippable =
        skippable_value ? decoder.boolean(*skippable_value, pointer_child(pointer, "skippable"))
                        : std::nullopt;
    const auto await_flag =
        await_value ? decoder.boolean(*await_value, pointer_child(pointer, "await")) : std::nullopt;
    if (!duration || !easing || !clock || !skippable || !await_flag)
        return std::nullopt;
    StageEaseTiming timing{*duration, *easing, *clock, *skippable, ImmediateWait{}};
    if (*await_flag)
        timing.wait = PresentationCompletionWait{};
    return timing;
}

static std::optional<CameraLens> decode_camera_lens(Decoder& decoder, const jsoncons::json& value,
                                                    std::string_view pointer)
{
    if (value.is_object() && value.size() == 1) {
        const auto field = value.object_range().begin();
        const auto name = std::string(field->key());
        if (const auto kind = camera_lens_kind(name)) {
            const auto number = decoder.finite_number(field->value(), pointer_child(pointer, name));
            if (!number)
                return std::nullopt;
            return CameraLens{*kind, static_cast<float>(*number)};
        }
    }
    decoder.error(k_code_type,
                  "A lens change requires exactly one of zoom, fovDeg or verticalSize.",
                  std::string(pointer));
    return std::nullopt;
}

static bool admit_stage_transform_change(Decoder& decoder, const StageTransformChange& change,
                                         std::string_view pointer)
{
    const auto valid = validate_stage_transform_change(change);
    if (!valid)
        for (const auto& problem : valid.error())
            decoder.error(problem.code, problem.message, std::string(pointer));
    return static_cast<bool>(valid);
}

static std::optional<Vec3> decode_transform_vector(Decoder& decoder, const jsoncons::json& value,
                                                   const std::string& path)
{
    const auto numbers =
        decoder.array<double>(value, path, [&](const auto& number, const auto& number_path) {
            return decoder.finite_number(number, number_path);
        });
    if (!numbers || numbers->size() != 3) {
        decoder.error(k_code_type, "A transform channel requires a complete [x, y, z] vector.",
                      path);
        return std::nullopt;
    }
    return Vec3{static_cast<float>(numbers->at(0)), static_cast<float>(numbers->at(1)),
                static_cast<float>(numbers->at(2))};
}

static std::optional<StageLookAt>
decode_stage_look_at(Decoder& decoder, const jsoncons::json& value, const std::string& pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected a lookAt object.", pointer);
        return std::nullopt;
    }
    StageLookAt aim;
    const auto* up = decoder.member(value, "up", pointer);
    if (!up)
        return std::nullopt;
    for (const auto& entry : value.object_range()) {
        const auto name = std::string(entry.key());
        const auto path = pointer_child(pointer, name);
        if (name == "node") {
            aim.node = decode_public_node_address(decoder, entry.value(), path);
            if (!aim.node)
                return std::nullopt;
            continue;
        }
        if (name != "worldPoint" && name != "offset" && name != "up") {
            decoder.error(k_code_type, "Unknown lookAt field.", path);
            return std::nullopt;
        }
        const auto vector = decode_transform_vector(decoder, entry.value(), path);
        if (!vector)
            return std::nullopt;
        if (name == "up")
            aim.up = *vector;
        else
            (name == "offset" ? aim.offset : aim.world_point) = vector;
    }
    return aim;
}

static std::optional<StageTransformChange>
decode_stage_transform_change(Decoder& decoder, const jsoncons::json& value,
                              std::string_view pointer)
{
    const auto* set_value = decoder.member(value, "set", pointer);
    const auto* clear_value = decoder.member(value, "clear", pointer);
    const auto* reset_value = decoder.member(value, "resetAll", pointer);
    const auto set_path = pointer_child(pointer, "set");
    if (!set_value || !clear_value || !reset_value)
        return std::nullopt;
    if (!set_value->is_object()) {
        decoder.error(k_code_type, "Expected a map of transform channels.", set_path);
        return std::nullopt;
    }
    StageTransformChange change;
    for (const auto& entry : set_value->object_range()) {
        const auto name = std::string(entry.key());
        const auto path = pointer_child(set_path, name);
        if (name == "lens") {
            change.lens = decode_camera_lens(decoder, entry.value(), path);
            if (!change.lens)
                return std::nullopt;
            continue;
        }
        if (name == "lookAt") {
            change.look_at = decode_stage_look_at(decoder, entry.value(), path);
            if (!change.look_at)
                return std::nullopt;
            continue;
        }
        auto* channel = name == "position"      ? &change.position
                        : name == "rotationDeg" ? &change.rotation_deg
                        : name == "scale"       ? &change.scale
                                                : nullptr;
        if (!channel) {
            decoder.error(k_code_type, "Unknown transform channel.", path);
            return std::nullopt;
        }
        *channel = decode_transform_vector(decoder, entry.value(), path);
        if (!*channel)
            return std::nullopt;
    }
    const auto clear_path = pointer_child(pointer, "clear");
    const auto clear = decoder.array<StageNodeChannel>(
        *clear_value, clear_path, [&](const auto& entry, const auto& entry_path) {
            return decoder.enumeration<StageNodeChannel>(entry, entry_path,
                                                         {{"position", StageNodeChannel::Position},
                                                          {"rotation", StageNodeChannel::Rotation},
                                                          {"scale", StageNodeChannel::Scale},
                                                          {"lens", StageNodeChannel::Lens}});
        });
    const auto reset = decoder.boolean(*reset_value, pointer_child(pointer, "resetAll"));
    if (!clear || !reset)
        return std::nullopt;
    for (const auto channel : *clear)
        if (!change.clear.insert(channel).second) {
            decoder.error(k_code_type, "A transform channel is cleared twice.", clear_path);
            return std::nullopt;
        }
    change.reset_all = *reset;
    if (!admit_stage_transform_change(decoder, change, pointer))
        return std::nullopt;
    return change;
}

// `set` holds one native lens value, or is empty with `clear`. The step shares the lens channel of
// a transform change.
static std::optional<StageTransformChange>
decode_stage_lens_change(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    const auto* set_value = decoder.member(value, "set", pointer);
    const auto* clear_value = decoder.member(value, "clear", pointer);
    const auto clear =
        clear_value ? decoder.boolean(*clear_value, pointer_child(pointer, "clear")) : std::nullopt;
    if (!set_value || !clear)
        return std::nullopt;
    StageTransformChange change;
    if (*clear)
        change.clear.insert(StageNodeChannel::Lens);
    if (!*clear || !set_value->is_object() || !set_value->empty()) {
        change.lens = decode_camera_lens(decoder, *set_value, pointer_child(pointer, "set"));
        if (!change.lens)
            return std::nullopt;
    }
    if (!admit_stage_transform_change(decoder, change, pointer))
        return std::nullopt;
    return change;
}

static std::optional<StageMotionControl>
decode_stage_control(Decoder& decoder, const jsoncons::json& value, std::string_view path)
{
    const auto* raw = decoder.member(value, "action", path);
    if (!raw)
        return std::nullopt;
    auto action = decoder.string(*raw, pointer_child(path, "action"));
    if (!action)
        return std::nullopt;
    const auto number = [&](const char* field) -> std::optional<double> {
        const auto* item = decoder.member(value, field, path);
        return item ? decoder.finite_number(*item, pointer_child(path, field)) : std::nullopt;
    };
    const auto integer = [&](const char* field) -> std::optional<std::uint32_t> {
        const auto* item = decoder.member(value, field, path);
        return item ? decoder.unsigned_integer<std::uint32_t>(*item, pointer_child(path, field))
                    : std::nullopt;
    };
    if (*action == "set-range") {
        if (!decoder.object(value, path, {"action", "startMs", "endMs"}))
            return std::nullopt;
        auto start = integer("startMs"), end = integer("endMs");
        if (start && end && *start < *end)
            return StageMotionRange{*start, *end};
    } else if (*action == "set-speed") {
        if (!decoder.object(value, path, {"action", "speed"}))
            return std::nullopt;
        auto speed = number("speed");
        if (speed && *speed > 0 && *speed <= 64)
            return StageMotionSpeed{*speed};
    } else if (*action == "set-loop") {
        if (!decoder.object(value, path, {"action", "loop"}))
            return std::nullopt;
        if (auto* field = decoder.member(value, "loop", path))
            if (auto loop = decoder.boolean(*field, pointer_child(path, "loop")))
                return StageMotionLoop{*loop};
    } else if (*action == "seek-frame") {
        if (!decoder.object(value, path, {"action", "frame"}))
            return std::nullopt;
        if (auto frame = integer("frame"))
            return StageMotionSeekFrame{*frame};
    } else if (*action == "seek") {
        if (!decoder.object(value, path, {"action", "timeMs"}))
            return std::nullopt;
        if (auto time = number("timeMs"); time && *time >= 0)
            return StageMotionSeekTime{*time};
    } else if (*action == "seek-marker") {
        if (!decoder.object(value, path, {"action", "marker"}))
            return std::nullopt;
        if (const auto* field = decoder.member(value, "marker", path))
            if (auto marker = decoder.string(*field, pointer_child(path, "marker"));
                marker && !marker->empty())
                return StageMotionSeekMarker{std::move(*marker)};
    } else if (decoder.object(value, path, {"action"})) {
        if (*action == "play")
            return StageMotionPlay{};
        if (*action == "pause")
            return StageMotionPause{};
        if (*action == "resume")
            return StageMotionResume{};
        if (*action == "stop")
            return StageMotionStop{};
        if (*action == "restart")
            return StageMotionRestart{};
        if (*action == "cancel-waits")
            return StageMotionCancelWaits{};
    }
    decoder.error(k_code_type, "Invalid Stage playback command.", std::string(path));
    return std::nullopt;
}

static std::optional<VideoPlaybackControl>
decode_video_playback_control(Decoder& decoder, const jsoncons::json& value, std::string_view path)
{
    const auto* raw = decoder.member(value, "action", path);
    if (!raw)
        return std::nullopt;
    auto action = decoder.string(*raw, pointer_child(path, "action"));
    if (!action)
        return std::nullopt;
    if (*action == "set-volume") {
        if (!decoder.object(value, path, {"action", "volume"}))
            return std::nullopt;
        const auto* item = decoder.member(value, "volume", path);
        auto volume =
            item ? decoder.finite_number(*item, pointer_child(path, "volume")) : std::nullopt;
        if (volume && *volume >= 0.0 && *volume <= 1.0)
            return VideoPlaybackControl{CinematicVolumeControl{*volume}};
        decoder.error(k_code_number, "Cinematic volume must be between 0 and 1.",
                      std::string(path));
        return std::nullopt;
    }
    if (*action == "set-muted") {
        if (!decoder.object(value, path, {"action", "muted"}))
            return std::nullopt;
        const auto* item = decoder.member(value, "muted", path);
        auto muted = item ? decoder.boolean(*item, pointer_child(path, "muted")) : std::nullopt;
        if (muted)
            return VideoPlaybackControl{CinematicMutedControl{*muted}};
        decoder.error(k_code_type, "Cinematic muted must be a boolean.", std::string(path));
        return std::nullopt;
    }
    if (auto stage = decode_stage_control(decoder, value, path))
        return VideoPlaybackControl{std::move(*stage)};
    return std::nullopt;
}

std::optional<PlaybackWaitSpec>
decode_playback_wait(Decoder& decoder, const jsoncons::json& value, std::string_view path,
                     std::optional<bool> default_skippable = std::nullopt)
{
    const auto* raw_kind = decoder.member(value, "kind", path);
    if (!raw_kind)
        return std::nullopt;
    auto kind = decoder.string(*raw_kind, pointer_child(path, "kind"));
    if (!kind)
        return std::nullopt;
    bool skippable = default_skippable.value_or(true);
    if (value.contains("skippable")) {
        const auto* skip_field = decoder.member(value, "skippable", path);
        auto parsed = skip_field ? decoder.boolean(*skip_field, pointer_child(path, "skippable"))
                                 : std::nullopt;
        if (!parsed)
            return std::nullopt;
        skippable = *parsed;
    }
    if (*kind == "completion") {
        if (!decoder.object(value, path, {"kind", "skippable"}))
            return std::nullopt;
        return PlaybackWaitSpec{PlaybackWaitKind::Completion, 0.0, {}, skippable};
    }
    if (*kind == "loop") {
        if (!decoder.object(value, path, {"kind", "skippable"}))
            return std::nullopt;
        return PlaybackWaitSpec{PlaybackWaitKind::Loop, 0.0, {}, skippable};
    }
    if (*kind == "position") {
        if (!decoder.object(value, path, {"kind", "timeMs", "skippable"}))
            return std::nullopt;
        const auto* time_field = decoder.member(value, "timeMs", path);
        auto time = time_field ? decoder.finite_number(*time_field, pointer_child(path, "timeMs"))
                               : std::nullopt;
        if (!time || *time < 0.0) {
            decoder.error(k_code_type, "Playback position wait requires a non-negative time.",
                          std::string(path));
            return std::nullopt;
        }
        return PlaybackWaitSpec{PlaybackWaitKind::Position, *time, {}, skippable};
    }
    if (*kind == "marker") {
        if (!decoder.object(value, path, {"kind", "marker", "skippable"}))
            return std::nullopt;
        const auto* marker_field = decoder.member(value, "marker", path);
        auto marker = marker_field ? decoder.string(*marker_field, pointer_child(path, "marker"))
                                   : std::nullopt;
        if (!marker || marker->empty()) {
            decoder.error(k_code_type, "Playback marker wait requires a non-empty marker ID.",
                          std::string(path));
            return std::nullopt;
        }
        return PlaybackWaitSpec{PlaybackWaitKind::Marker, 0.0, std::move(*marker), skippable};
    }
    decoder.error(k_code_type, "Invalid playback wait kind.", std::string(path));
    return std::nullopt;
}

// `context_field` is the member that only this kind of host carries: a Scene Event's `condition` or
// a Dialogue cue's `position`.
std::optional<StageTransformCommand> decode_stage_transform_command(Decoder& decoder,
                                                                    const jsoncons::json& value,
                                                                    std::string_view pointer,
                                                                    std::string_view kind,
                                                                    std::string_view context_field)
{
    const bool lens_only = kind == "set-camera-lens";
    if (lens_only
            ? !decoder.object(value, pointer,
                              {"id", "kind", context_field, "await", "clear", "clock", "durationMs",
                               "easing", "owner", "set", "skippable", "target"})
            : !decoder.object(value, pointer,
                              {"id", "kind", context_field, "await", "clear", "clock", "durationMs",
                               "easing", "owner", "resetAll", "set", "skippable", "target"}))
        return std::nullopt;
    const auto* owner_value = decoder.member(value, "owner", pointer);
    auto owner = owner_value ? decode_scene_presentation_owner(decoder, *owner_value,
                                                               pointer_child(pointer, "owner"))
                             : std::nullopt;
    auto target = decode_playback_target(decoder, value, pointer);
    if (target && !target->address.composition_instances.empty()) {
        decoder.error("spatial.invalid_transform_target",
                      "A direct transform requires a public Stage Node.",
                      pointer_child(pointer, "target"));
        return std::nullopt;
    }
    auto change = lens_only ? decode_stage_lens_change(decoder, value, pointer)
                            : decode_stage_transform_change(decoder, value, pointer);
    const auto timing = decode_stage_ease_timing(decoder, value, pointer);
    if (!owner || !target || !change || !timing)
        return std::nullopt;
    return StageTransformCommand{
        *owner,         std::move(*target), std::move(*change), timing->duration_ms,
        timing->easing, timing->clock,      timing->skippable,  timing->wait};
}

std::optional<StageCameraCommand> decode_stage_camera_command(Decoder& decoder,
                                                              const jsoncons::json& value,
                                                              std::string_view pointer,
                                                              std::string_view context_field)
{
    if (!decoder.object(value, pointer,
                        {"id", "kind", context_field, "await", "camera", "clear", "clock",
                         "durationMs", "easing", "owner", "selectionOwner", "skippable", "target"}))
        return std::nullopt;
    const auto* owner_value = decoder.member(value, "owner", pointer);
    const auto* selection_value = decoder.member(value, "selectionOwner", pointer);
    const auto* target_value = decoder.member(value, "target", pointer);
    const auto target_path = pointer_child(pointer, "target");
    if (!owner_value || !selection_value || !target_value ||
        !decoder.object(*target_value, target_path, {"slotId", "output"}))
        return std::nullopt;
    const auto* slot_value = decoder.member(*target_value, "slotId", target_path);
    auto owner =
        decode_scene_presentation_owner(decoder, *owner_value, pointer_child(pointer, "owner"));
    const auto selection = decoder.enumeration<CameraSelectionOwner>(
        *selection_value, pointer_child(pointer, "selectionOwner"),
        {{"invocation", CameraSelectionOwner::Invocation},
         {"active-room", CameraSelectionOwner::ActiveRoom},
         {"continuous", CameraSelectionOwner::Continuous},
         {"runtime-session", CameraSelectionOwner::RuntimeSession}});
    auto slot =
        slot_value ? decoder.id<StageMountSlotId>(*slot_value, pointer_child(target_path, "slotId"))
                   : std::nullopt;
    const auto timing = decode_stage_ease_timing(decoder, value, pointer);
    if (!owner || !selection || !slot || !timing)
        return std::nullopt;
    std::optional<StageOutputId> output;
    if (const auto* output_value = json_access::member(*target_value, "output")) {
        output = decoder.id<StageOutputId>(*output_value, pointer_child(target_path, "output"));
        if (!output)
            return std::nullopt;
    }
    const auto* camera_value = json_access::member(value, "camera");
    const auto* clear_value = json_access::member(value, "clear");
    if ((camera_value != nullptr) == (clear_value != nullptr)) {
        decoder.error(k_code_variant, "Name a Camera or clear the selection.",
                      std::string(pointer));
        return std::nullopt;
    }
    std::optional<StageNodeAddress> camera;
    if (camera_value) {
        camera =
            decode_public_node_address(decoder, *camera_value, pointer_child(pointer, "camera"));
        if (!camera)
            return std::nullopt;
    } else if (const auto clear = decoder.boolean(*clear_value, pointer_child(pointer, "clear"));
               clear != true) {
        if (clear)
            decoder.error(k_code_variant, "`clear` must be true.", pointer_child(pointer, "clear"));
        return std::nullopt;
    }
    return StageCameraCommand{*owner,         std::move(*slot),  std::move(output),
                              *selection,     std::move(camera), timing->duration_ms,
                              timing->easing, timing->clock,     timing->skippable,
                              timing->wait};
}

std::optional<ModelPlaybackCommand> decode_model_playback_command(Decoder& decoder,
                                                                  const jsoncons::json& value,
                                                                  std::string_view pointer)
{
    const auto* owner_value = decoder.member(value, "owner", pointer);
    const auto* action_value = decoder.member(value, "action", pointer);
    auto owner = owner_value ? decode_scene_presentation_owner(decoder, *owner_value,
                                                               pointer_child(pointer, "owner"))
                             : std::nullopt;
    auto action = action_value
                      ? decoder.enumeration<ModelPlaybackAction>(
                            *action_value, pointer_child(pointer, "action"),
                            {{"play", ModelPlaybackAction::Play},
                             {"pause", ModelPlaybackAction::Pause},
                             {"resume", ModelPlaybackAction::Resume},
                             {"seek", ModelPlaybackAction::Seek},
                             {"stop", ModelPlaybackAction::Stop},
                             {"override-node", ModelPlaybackAction::OverrideNode},
                             {"clear-node-override", ModelPlaybackAction::ClearNodeOverride},
                             {"set-layer", ModelPlaybackAction::SetLayer},
                             {"set-morph-weight", ModelPlaybackAction::SetMorphWeight},
                             {"clear-morph-weight", ModelPlaybackAction::ClearMorphWeight},
                             {"set-node-visibility", ModelPlaybackAction::SetNodeVisibility},
                             {"clear-node-visibility", ModelPlaybackAction::ClearNodeVisibility},
                             {"set-gaze", ModelPlaybackAction::SetGaze},
                             {"clear-gaze", ModelPlaybackAction::ClearGaze},
                             {"set-ik", ModelPlaybackAction::SetIk},
                             {"clear-ik", ModelPlaybackAction::ClearIk},
                             {"set-expression", ModelPlaybackAction::SetExpression}})
                      : std::nullopt;
    auto target = decode_playback_target(decoder, value, pointer);
    if (!owner || !action || !target)
        return std::nullopt;

    const auto decode_selector = [&](const char* key,
                                     std::uint32_t max_index) -> std::optional<ModelSelectorValue> {
        const auto* it = json_access::member(value, key);
        if (!it || it->is_null())
            return std::nullopt;
        const auto p = pointer_child(pointer, key);
        if (it->is_string()) {
            auto text = decoder.string(*it, p);
            if (!text || text->empty()) {
                decoder.error(k_code_type, "Model selector must be a nonempty string.", p);
                return std::nullopt;
            }
            return ModelSelectorValue{std::move(*text)};
        }
        auto idx = decoder.unsigned_integer<std::uint32_t>(*it, p);
        if (!idx || *idx >= max_index) {
            decoder.error(k_code_number, "Model selector index is out of range.", p);
            return std::nullopt;
        }
        return ModelSelectorValue{*idx};
    };

    ModelPlaybackCommand cmd{.owner = *owner, .target = std::move(*target), .action = *action};
    cmd.clip = decode_selector("clip", model_limits::clips);
    if (const auto* it = json_access::member(value, "clipAsset")) {
        cmd.clip_asset =
            decode_reference<AssetId>(decoder, *it, pointer_child(pointer, "clipAsset"), "asset");
        if (!cmd.clip_asset)
            return std::nullopt;
    }
    cmd.node = decode_selector("node", model_limits::asset_nodes);
    if (const auto* it = json_access::member(value, "fadeMs")) {
        const auto duration =
            decoder.unsigned_integer<std::uint32_t>(*it, pointer_child(pointer, "fadeMs"));
        if (!duration || *duration > 10000 ||
            (*duration && cmd.action != ModelPlaybackAction::Play)) {
            decoder.error(k_code_number, "Model fade requires play and 0..10000 ms.",
                          pointer_child(pointer, "fadeMs"));
            return std::nullopt;
        }
        cmd.fade_ms = *duration;
    }
    if (const auto* it = json_access::member(value, "layer")) {
        const auto layer =
            decoder.unsigned_integer<std::uint8_t>(*it, pointer_child(pointer, "layer"));
        if (!layer || *layer >= model_layer_count) {
            decoder.error(k_code_number, "Model layer must be in [0, 7].",
                          pointer_child(pointer, "layer"));
            return std::nullopt;
        }
        cmd.layer = *layer;
    }
    if (const auto* it = json_access::member(value, "mode")) {
        cmd.mode = decoder.enumeration<ModelLayerMode>(
            *it, pointer_child(pointer, "mode"),
            {{"override", ModelLayerMode::Override}, {"additive", ModelLayerMode::Additive}});
        if (!cmd.mode)
            return std::nullopt;
    }
    if (const auto* it = json_access::member(value, "weight")) {
        cmd.weight = decoder.finite_number(*it, pointer_child(pointer, "weight"));
        if (!cmd.weight || *cmd.weight < 0 || *cmd.weight > 1) {
            decoder.error(k_code_number, "Model layer weight must be in [0, 1].",
                          pointer_child(pointer, "weight"));
            return std::nullopt;
        }
    }
    if (const auto* it = json_access::member(value, "mask")) {
        const auto path = pointer_child(pointer, "mask");
        if (!it->is_array() || it->size() > model_limits::scene_nodes) {
            decoder.error(k_code_type, "Invalid Model layer mask.", path);
            return std::nullopt;
        }
        cmd.mask.emplace();
        for (std::size_t i = 0; i < it->size(); ++i) {
            const auto* elem = json_access::element(*it, i);
            auto name = elem ? decoder.string(*elem, pointer_index(path, i)) : std::nullopt;
            if (!name || name->empty()) {
                decoder.error(k_code_type, "Expected nonempty Model mask selector.",
                              pointer_index(path, i));
                return std::nullopt;
            }
            cmd.mask->emplace_back(std::move(*name));
        }
    }
    if (const auto* it = json_access::member(value, "morphTarget")) {
        cmd.morph_target = decoder.string(*it, pointer_child(pointer, "morphTarget"));
        if (!cmd.morph_target || cmd.morph_target->empty()) {
            decoder.error(k_code_type, "Expected nonempty Model morph selector.",
                          pointer_child(pointer, "morphTarget"));
            return std::nullopt;
        }
    }
    if (const auto* it = json_access::member(value, "morphWeight")) {
        cmd.morph_weight = decoder.finite_number(*it, pointer_child(pointer, "morphWeight"));
        if (!cmd.morph_weight || *cmd.morph_weight < -4 || *cmd.morph_weight > 4) {
            decoder.error(k_code_number, "Model morph weight must be in [-4, 4].",
                          pointer_child(pointer, "morphWeight"));
            return std::nullopt;
        }
    }
    if (const auto* it = json_access::member(value, "visible")) {
        cmd.visible = decoder.boolean(*it, pointer_child(pointer, "visible"));
        if (!cmd.visible)
            return std::nullopt;
    }

    if (const auto* it = json_access::member(value, "loopMode"); it && !it->is_null()) {
        auto loop =
            decoder.enumeration<MotionTrackLoop>(*it, pointer_child(pointer, "loopMode"),
                                                 {{"once", MotionTrackLoop::Once},
                                                  {"loop", MotionTrackLoop::Loop},
                                                  {"ping-pong", MotionTrackLoop::PingPong}});
        if (!loop)
            return std::nullopt;
        cmd.loop = *loop;
    }
    if (const auto* it = json_access::member(value, "clock"); it && !it->is_null()) {
        auto clock = decoder.enumeration<ModelClock>(
            *it, pointer_child(pointer, "clock"),
            {{"gameplay", ModelClock::Gameplay}, {"ambient", ModelClock::Ambient}});
        if (!clock)
            return std::nullopt;
        cmd.clock = *clock;
    }
    if (const auto* it = json_access::member(value, "rate"); it && !it->is_null()) {
        auto rate = decoder.finite_number(*it, pointer_child(pointer, "rate"));
        if (!rate || !std::isfinite(*rate) || *rate <= 0.0 || *rate > 64.0) {
            decoder.error(k_code_number, "Model playback rate must be in (0, 64].",
                          pointer_child(pointer, "rate"));
            return std::nullopt;
        }
        cmd.rate = *rate;
    }
    if (const auto* it = json_access::member(value, "paused"); it && !it->is_null()) {
        auto b = decoder.boolean(*it, pointer_child(pointer, "paused"));
        if (!b)
            return std::nullopt;
        cmd.paused = *b;
    }
    if (const auto* it = json_access::member(value, "replace"); it && !it->is_null()) {
        auto b = decoder.boolean(*it, pointer_child(pointer, "replace"));
        if (!b)
            return std::nullopt;
        cmd.replace = *b;
    }
    if (const auto* it = json_access::member(value, "seconds"); it && !it->is_null()) {
        auto s = decoder.finite_number(*it, pointer_child(pointer, "seconds"));
        if (!s || !std::isfinite(*s)) {
            decoder.error(k_code_number, "Model seek seconds must be finite.",
                          pointer_child(pointer, "seconds"));
            return std::nullopt;
        }
        cmd.seconds = *s;
    }
    if (const auto* it = json_access::member(value, "additive"); it && !it->is_null()) {
        auto b = decoder.boolean(*it, pointer_child(pointer, "additive"));
        if (!b)
            return std::nullopt;
        cmd.additive = *b;
    }
    if (const auto* it = json_access::member(value, "transform"); it && !it->is_null()) {
        const auto tp = pointer_child(pointer, "transform");
        if (!decoder.object(*it, tp, {"position", "rotationDeg", "scale"}))
            return std::nullopt;
        TransformOverride tr;
        const auto decode_vec3 = [&](const char* key) -> std::optional<Vec3> {
            const auto* f = json_access::member(*it, key);
            if (!f || f->is_null())
                return std::nullopt;
            const auto fp = pointer_child(tp, key);
            if (!f->is_array() || f->size() != 3) {
                decoder.error(k_code_type, "Expected 3-component vector.", fp);
                return std::nullopt;
            }
            const auto* x_val = json_access::element(*f, 0);
            const auto* y_val = json_access::element(*f, 1);
            const auto* z_val = json_access::element(*f, 2);
            auto x = x_val ? decoder.finite_number(*x_val, pointer_index(fp, 0)) : std::nullopt;
            auto y = y_val ? decoder.finite_number(*y_val, pointer_index(fp, 1)) : std::nullopt;
            auto z = z_val ? decoder.finite_number(*z_val, pointer_index(fp, 2)) : std::nullopt;
            if (!x || !y || !z)
                return std::nullopt;
            return Vec3{static_cast<float>(*x), static_cast<float>(*y), static_cast<float>(*z)};
        };
        if (json_access::member(*it, "position"))
            tr.position = decode_vec3("position");
        if (json_access::member(*it, "rotationDeg"))
            if (auto deg = decode_vec3("rotationDeg"))
                tr.rotation = euler_yxz_degrees(*deg);
        if (json_access::member(*it, "scale"))
            tr.scale = decode_vec3("scale");
        if (!valid_stage_transform_override(tr) || tr == TransformOverride{}) {
            decoder.error(k_code_type, "Invalid Model Node transform override.", tp);
            return std::nullopt;
        }
        cmd.transform = tr;
    }
    using Action = ModelPlaybackAction;
    if (const auto* it = json_access::member(value, "gaze")) {
        cmd.gaze = decode_model_gaze_intent(decoder, *it, pointer_child(pointer, "gaze"));
        if (!cmd.gaze)
            return std::nullopt;
    }
    if (const auto* it = json_access::member(value, "ik")) {
        const auto path = pointer_child(pointer, "ik");
        if (!it->is_array() || it->empty() || it->size() > model_ik_chain_limit) {
            decoder.error(k_code_type, "Expected one to four Model IK intents.", path);
            return std::nullopt;
        }
        cmd.ik.emplace();
        for (std::size_t i = 0; i < it->size(); ++i) {
            auto intent = decode_model_ik_intent(decoder, (*it)[i], pointer_index(path, i));
            if (!intent)
                return std::nullopt;
            cmd.ik->push_back(std::move(*intent));
        }
        ModelPlayback probe;
        if (!probe.set_ik(*cmd.ik)) {
            decoder.error(k_code_type, "Invalid Model IK intents.", path);
            return std::nullopt;
        }
    }
    if (const auto* it = json_access::member(value, "expression")) {
        cmd.expression = decoder.string(*it, pointer_child(pointer, "expression"));
        if (!cmd.expression || cmd.expression->empty())
            return std::nullopt;
    }
    if (const auto* it = json_access::member(value, "expressionWeight")) {
        cmd.expression_weight =
            decoder.finite_number(*it, pointer_child(pointer, "expressionWeight"));
        if (!cmd.expression_weight || *cmd.expression_weight < 0 || *cmd.expression_weight > 1) {
            decoder.error(k_code_number, "Expression weight must be in [0, 1].",
                          pointer_child(pointer, "expressionWeight"));
            return std::nullopt;
        }
    }
    const bool humanoid = *action == Action::SetGaze || *action == Action::ClearGaze ||
                          *action == Action::SetIk || *action == Action::ClearIk ||
                          *action == Action::SetExpression;
    if (cmd.gaze.has_value() != (*action == Action::SetGaze) ||
        cmd.ik.has_value() != (*action == Action::SetIk) ||
        cmd.expression.has_value() != (*action == Action::SetExpression) ||
        cmd.expression_weight.has_value() != (*action == Action::SetExpression) ||
        (humanoid && (cmd.clip || cmd.node || cmd.transform || cmd.seconds || cmd.additive))) {
        decoder.error(k_code_type, "Unexpected or missing humanoid command fields.",
                      std::string(pointer));
        return std::nullopt;
    }
    if (cmd.clip_asset && (!cmd.clip || (*action != Action::Play && *action != Action::Pause &&
                                         *action != Action::Resume && *action != Action::Seek &&
                                         *action != Action::Stop))) {
        decoder.error(k_code_type, "clipAsset requires a clip playback action and selector.",
                      pointer_child(pointer, "clipAsset"));
        return std::nullopt;
    }
    const bool layer_action = *action == Action::Play || *action == Action::Pause ||
                              *action == Action::Resume || *action == Action::Seek ||
                              *action == Action::Stop || *action == Action::SetLayer;
    if ((cmd.layer && !layer_action) ||
        ((cmd.mode || cmd.weight || cmd.mask) && *action != Action::Play &&
         *action != Action::SetLayer) ||
        ((cmd.morph_target || cmd.morph_weight) && *action != Action::SetMorphWeight &&
         *action != Action::ClearMorphWeight) ||
        (cmd.visible && *action != Action::SetNodeVisibility)) {
        decoder.error(k_code_type, "Unexpected Model playback action fields.",
                      std::string(pointer));
        return std::nullopt;
    }
    switch (*action) {
    case ModelPlaybackAction::Play:
    case ModelPlaybackAction::Pause:
    case ModelPlaybackAction::Resume:
        if (!cmd.clip) {
            decoder.error(k_code_missing, "Model playback action requires 'clip'.",
                          std::string(pointer));
            return std::nullopt;
        }
        break;
    case ModelPlaybackAction::Seek:
        if (!cmd.clip || !cmd.seconds) {
            decoder.error(k_code_missing, "Model seek action requires 'clip' and 'seconds'.",
                          std::string(pointer));
            return std::nullopt;
        }
        break;
    case ModelPlaybackAction::Stop:
    case ModelPlaybackAction::SetGaze:
    case ModelPlaybackAction::ClearGaze:
    case ModelPlaybackAction::SetIk:
    case ModelPlaybackAction::ClearIk:
    case ModelPlaybackAction::SetExpression:
        break;
    case ModelPlaybackAction::OverrideNode:
        if (!cmd.node || !cmd.transform) {
            decoder.error(k_code_missing,
                          "Model override-node action requires 'node' and 'transform'.",
                          std::string(pointer));
            return std::nullopt;
        }
        break;
    case ModelPlaybackAction::ClearNodeOverride:
        if (!cmd.node) {
            decoder.error(k_code_missing, "Model clear-node-override action requires 'node'.",
                          std::string(pointer));
            return std::nullopt;
        }
        break;
    case ModelPlaybackAction::SetLayer:
        if (!cmd.layer) {
            decoder.error(k_code_missing, "Model set-layer requires 'layer'.",
                          std::string(pointer));
            return std::nullopt;
        }
        break;
    case ModelPlaybackAction::SetMorphWeight:
    case ModelPlaybackAction::ClearMorphWeight:
        if (!cmd.morph_target ||
            (cmd.action == ModelPlaybackAction::SetMorphWeight && !cmd.morph_weight) ||
            (cmd.action == ModelPlaybackAction::ClearMorphWeight && cmd.morph_weight)) {
            decoder.error(k_code_type, "Invalid Model morph override command.",
                          std::string(pointer));
            return std::nullopt;
        }
        break;
    case ModelPlaybackAction::SetNodeVisibility:
    case ModelPlaybackAction::ClearNodeVisibility:
        if (!cmd.node || (cmd.action == ModelPlaybackAction::SetNodeVisibility && !cmd.visible) ||
            (cmd.action == ModelPlaybackAction::ClearNodeVisibility && cmd.visible)) {
            decoder.error(k_code_type, "Invalid Model visibility command.", std::string(pointer));
            return std::nullopt;
        }
        break;
    }
    return cmd;
}

std::optional<SceneInstruction>
decode_scene_instruction(Decoder& decoder, const jsoncons::json& value, std::string_view pointer)
{
    if (!value.is_object()) {
        decoder.error(k_code_type, "Expected a Scene instruction object.", std::string(pointer));
        return std::nullopt;
    }
    const auto* kind_value = decoder.member(value, "kind", pointer);
    const auto* id_value = decoder.member(value, "id", pointer);
    auto kind =
        kind_value ? decoder.string(*kind_value, pointer_child(pointer, "kind")) : std::nullopt;
    auto id =
        id_value ? decoder.id<SceneStepId>(*id_value, pointer_child(pointer, "id")) : std::nullopt;
    bool condition_ok = false;
    auto condition = decode_optional_condition(decoder, value, pointer, condition_ok);
    if (!kind || !id || !condition_ok)
        return std::nullopt;
#define SCENE_FIELDS(...) decoder.object(value, pointer, {"condition", "id", "kind", __VA_ARGS__})
    if (*kind == "run-stage-activity") {
        if (!SCENE_FIELDS("stage", "bounds", "inputs", "outcomes", "onCancel", "onFault",
                          "showHud"))
            return std::nullopt;
        const auto* stage_value = decoder.member(value, "stage", pointer);
        auto stage = stage_value
                         ? decode_reference<StageId>(decoder, *stage_value,
                                                     pointer_child(pointer, "stage"), "stage")
                         : std::nullopt;
        if (!stage)
            return std::nullopt;
        RunStageActivityInstruction result{*id, std::move(condition), *stage, {}, {}, {}, {}, {}};
        if (const auto* show_hud = json_access::member(value, "showHud")) {
            auto decoded = decoder.boolean(*show_hud, pointer_child(pointer, "showHud"));
            if (!decoded)
                return std::nullopt;
            result.show_hud = *decoded;
        }
        if (const auto* bounds = json_access::member(value, "bounds")) {
            const auto path = pointer_child(pointer, "bounds");
            if (!decoder.object(*bounds, path, {"x", "y", "width", "height"}))
                return std::nullopt;
            const auto coordinate = [&](const char* name) -> std::optional<double> {
                const auto* item = decoder.member(*bounds, name, path);
                return item ? decoder.finite_number(*item, pointer_child(path, name))
                            : std::nullopt;
            };
            auto x = coordinate("x"), y = coordinate("y"), width = coordinate("width"),
                 height = coordinate("height");
            if (!x || !y || !width || !height)
                return std::nullopt;
            result.bounds = NormalizedRect{*x, *y, *width, *height};
        }
        const auto* inputs = decoder.member(value, "inputs", pointer);
        const auto* outcomes = decoder.member(value, "outcomes", pointer);
        if (!inputs || !inputs->is_object() || !outcomes || !outcomes->is_object()) {
            decoder.error(k_code_type, "Activity inputs and outcomes must be objects.",
                          std::string(pointer));
            return std::nullopt;
        }
        for (const auto& entry : inputs->object_range()) {
            const auto name = std::string(entry.key());
            const auto& source = entry.value();
            const auto path = pointer_child(pointer_child(pointer, "inputs"), name);
            if (!source.is_object() || source.size() != 1) {
                decoder.error(k_code_type, "Expected one Activity input source.", path);
                return std::nullopt;
            }
            if (const auto* literal = json_access::member(source, "literal")) {
                auto decoded =
                    decode_composition_value(decoder, *literal, pointer_child(path, "literal"));
                if (!decoded)
                    return std::nullopt;
                result.inputs.emplace(name, std::move(*decoded));
            } else if (const auto* property = json_access::member(source, "globalProperty")) {
                auto decoded = decode_reference<PropertyId>(
                    decoder, *property, pointer_child(path, "globalProperty"), "property");
                if (!decoded)
                    return std::nullopt;
                result.inputs.emplace(name, StageActivityGlobalInput{*decoded});
            } else if (const auto* input = json_access::member(source, "sceneInput")) {
                auto decoded = decoder.id<SceneInputId>(*input, pointer_child(path, "sceneInput"));
                if (!decoded)
                    return std::nullopt;
                result.inputs.emplace(name, StageActivitySceneInput{*decoded});
            } else {
                decoder.error(k_code_variant, "Unknown Activity input source.", path);
                return std::nullopt;
            }
        }
        for (const auto& entry : outcomes->object_range()) {
            const auto name = std::string(entry.key());
            const auto& branch = entry.value();
            const auto path = pointer_child(pointer_child(pointer, "outcomes"), name);
            if (!decoder.object(branch, path, {"targetInstructionId", "payloadProperty"}))
                return std::nullopt;
            const auto* target = decoder.member(branch, "targetInstructionId", path);
            auto decoded =
                target
                    ? decoder.id<SceneStepId>(*target, pointer_child(path, "targetInstructionId"))
                    : std::nullopt;
            if (!decoded)
                return std::nullopt;
            StageActivityOutcomeBranch output{*decoded, {}};
            if (const auto* property = json_access::member(branch, "payloadProperty")) {
                auto binding = decode_reference<PropertyId>(
                    decoder, *property, pointer_child(path, "payloadProperty"), "property");
                if (!binding)
                    return std::nullopt;
                output.payload_property = *binding;
            }
            result.outcomes.emplace(name, std::move(output));
        }
        for (const auto& [name, target] :
             {std::pair{"onCancel", &result.on_cancel}, {"onFault", &result.on_fault}}) {
            if (const auto* field = json_access::member(value, name)) {
                auto decoded = decoder.id<SceneStepId>(*field, pointer_child(pointer, name));
                if (!decoded)
                    return std::nullopt;
                *target = *decoded;
            }
        }
        return result;
    }
    if (*kind == "mount-stage" || *kind == "unmount-stage") {
        if (*kind == "mount-stage")
            SCENE_FIELDS("owner", "slotId", "stage", "order", "bounds", "visible", "admitsInput",
                         "duringModalActivity");
        else
            SCENE_FIELDS("owner", "slotId");
        const auto* owner_value = decoder.member(value, "owner", pointer);
        auto owner = owner_value ? decode_scene_presentation_owner(decoder, *owner_value,
                                                                   pointer_child(pointer, "owner"))
                                 : std::nullopt;
        if (!owner)
            return std::nullopt;
        if (*kind == "mount-stage") {
            auto mount = decode_stage_mount_declaration(decoder, value, std::string(pointer));
            if (!mount)
                return std::nullopt;
            return MountStageInstruction{*id, std::move(condition), *owner, std::move(*mount)};
        }
        const auto* slot_value = decoder.member(value, "slotId", pointer);
        auto slot =
            slot_value ? decoder.id<StageMountSlotId>(*slot_value, pointer_child(pointer, "slotId"))
                       : std::nullopt;
        if (!slot)
            return std::nullopt;
        return UnmountStageInstruction{*id, std::move(condition), *owner, *slot};
    }
    if (*kind == "set-background") {
        SCENE_FIELDS("asset", "color", "durationMs", "fit", "material", "materialParameters",
                     "materialTextures", "owner", "skippable", "transition", "waitForCompletion");
        const auto* asset_value = decoder.member(value, "asset", pointer);
        const auto* color_value = decoder.member(value, "color", pointer);
        const auto* duration_value = decoder.member(value, "durationMs", pointer);
        const auto* fit_value = decoder.member(value, "fit", pointer);
        const auto* material_value = decoder.member(value, "material", pointer);
        const auto* material_parameters_value = json_access::member(value, "materialParameters");
        const auto* material_textures_value = json_access::member(value, "materialTextures");
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* skippable_value = decoder.member(value, "skippable", pointer);
        const auto* transition_value = decoder.member(value, "transition", pointer);
        const auto* wait_value = decoder.member(value, "waitForCompletion", pointer);
        std::optional<AssetId> asset;
        bool asset_ok = asset_value != nullptr;
        if (asset_value && !asset_value->is_null()) {
            asset = decode_reference<AssetId>(decoder, *asset_value,
                                              pointer_child(pointer, "asset"), "asset");
            asset_ok = asset.has_value();
        }
        std::optional<std::string> color;
        bool color_ok = color_value != nullptr;
        if (color_value && !color_value->is_null()) {
            color = decoder.string(*color_value, pointer_child(pointer, "color"));
            color_ok = color.has_value();
        }
        auto fit =
            fit_value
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
            auto application = jsoncons::json::object({
                {"material", *material_value},
                {"parameters",
                 material_parameters_value ? *material_parameters_value : jsoncons::json::array()},
                {"textures",
                 material_textures_value ? *material_textures_value : jsoncons::json::array()},
            });
            auto decoded = decode_material_application(decoder, application, pointer);
            material_ok = decoded.has_value();
            if (decoded) {
                material = std::move(decoded->material);
                material_parameters = std::move(decoded->parameters);
                material_textures = std::move(decoded->textures);
            }
        } else if ((material_parameters_value && !material_parameters_value->empty()) ||
                   (material_textures_value && !material_textures_value->empty())) {
            decoder.error(k_code_variant,
                          "Material Application overrides require a selected Material.",
                          std::string(pointer));
            material_ok = false;
        }
        auto transition = transition_value
                              ? decoder.enumeration<BackgroundTransition>(
                                    *transition_value, pointer_child(pointer, "transition"),
                                    {{"none", BackgroundTransition::None},
                                     {"fade", BackgroundTransition::Fade},
                                     {"cut", BackgroundTransition::Cut}})
                              : std::nullopt;
        auto owner = owner_value ? decode_scene_presentation_owner(decoder, *owner_value,
                                                                   pointer_child(pointer, "owner"))
                                 : std::nullopt;
        auto duration = duration_value ? decoder.unsigned_integer<std::uint64_t>(
                                             *duration_value, pointer_child(pointer, "durationMs"))
                                       : std::nullopt;
        auto skippable =
            skippable_value ? decoder.boolean(*skippable_value, pointer_child(pointer, "skippable"))
                            : std::nullopt;
        auto waits = wait_value
                         ? decoder.boolean(*wait_value, pointer_child(pointer, "waitForCompletion"))
                         : std::nullopt;
        if (transition && duration && waits) {
            if (*transition == BackgroundTransition::Fade && *duration == 0) {
                decoder.error(k_code_number,
                              "Animated background transitions require a positive duration.",
                              pointer_child(pointer, "durationMs"));
                duration.reset();
            } else if (*transition != BackgroundTransition::Fade && (*duration != 0 || *waits)) {
                decoder.error(k_code_variant,
                              "Immediate background transitions require zero duration and no wait.",
                              pointer_child(pointer, "transition"));
                duration.reset();
            }
        }
        PresentationInstructionWait wait =
            waits && *waits ? PresentationInstructionWait{PresentationCompletionWait{}}
                            : PresentationInstructionWait{ImmediateWait{}};
        return asset_ok && color_ok && duration && fit && material_ok && owner && skippable &&
                       transition && waits
                   ? std::optional<SceneInstruction>(SetBackgroundInstruction{
                         std::move(*id), std::move(condition), *owner,
                         BackgroundPresentation{std::move(asset), std::move(color), *fit,
                                                std::move(material), std::move(material_parameters),
                                                std::move(material_textures)},
                         *transition, *duration, std::move(wait), *skippable})
                   : std::nullopt;
    }
    if (*kind == "actor-cue") {
        SCENE_FIELDS("action", "appearanceId", "character", "durationMs", "expressionId", "offset",
                     "owner", "poseId", "position", "profileId", "scale", "skippable", "slotId",
                     "transition", "waitForCompletion", "weight");
        const auto* action_value = decoder.member(value, "action", pointer);
        const auto* character_value = decoder.member(value, "character", pointer);
        const auto* profile_value = decoder.member(value, "profileId", pointer);
        const auto* duration_value = decoder.member(value, "durationMs", pointer);
        const auto* expression_value = decoder.member(value, "expressionId", pointer);
        const auto* appearance_value = decoder.member(value, "appearanceId", pointer);
        const auto* offset_value = decoder.member(value, "offset", pointer);
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* pose_value = decoder.member(value, "poseId", pointer);
        const auto* position_value = decoder.member(value, "position", pointer);
        const auto* scale_value = decoder.member(value, "scale", pointer);
        const auto* skippable_value = decoder.member(value, "skippable", pointer);
        const auto* slot_value = decoder.member(value, "slotId", pointer);
        const auto* transition_value = decoder.member(value, "transition", pointer);
        const auto* wait_value = decoder.member(value, "waitForCompletion", pointer);
        auto action = action_value ? decoder.enumeration<ActorCueAction>(
                                         *action_value, pointer_child(pointer, "action"),
                                         {{"show", ActorCueAction::Show},
                                          {"hide", ActorCueAction::Hide},
                                          {"move", ActorCueAction::Move},
                                          {"profile", ActorCueAction::Profile},
                                          {"pose", ActorCueAction::Pose},
                                          {"expression", ActorCueAction::Expression},
                                          {"appearance", ActorCueAction::Appearance}})
                                   : std::nullopt;
        auto character =
            character_value
                ? decode_reference<CharacterId>(decoder, *character_value,
                                                pointer_child(pointer, "character"), "character")
                : std::nullopt;
        std::optional<CharacterPresentationProfileId> profile;
        bool profile_ok = profile_value != nullptr;
        if (profile_value && !profile_value->is_null()) {
            profile = decoder.id<CharacterPresentationProfileId>(
                *profile_value, pointer_child(pointer, "profileId"));
            profile_ok = profile.has_value();
        }
        std::optional<CharacterExpressionId> expression;
        bool expression_ok = expression_value != nullptr;
        if (expression_value && !expression_value->is_null()) {
            expression = decoder.id<CharacterExpressionId>(*expression_value,
                                                           pointer_child(pointer, "expressionId"));
            expression_ok = expression.has_value();
        }
        std::optional<CharacterAppearanceId> appearance;
        bool appearance_ok = appearance_value != nullptr;
        if (appearance_value && !appearance_value->is_null()) {
            appearance = decoder.id<CharacterAppearanceId>(*appearance_value,
                                                           pointer_child(pointer, "appearanceId"));
            appearance_ok = appearance.has_value();
        }
        auto offset = offset_value
                          ? decode_vector2(decoder, *offset_value, pointer_child(pointer, "offset"))
                          : std::nullopt;
        auto owner = owner_value ? decode_scene_presentation_owner(decoder, *owner_value,
                                                                   pointer_child(pointer, "owner"))
                                 : std::nullopt;
        std::optional<CharacterPoseId> pose;
        bool pose_ok = pose_value != nullptr;
        if (pose_value && !pose_value->is_null()) {
            pose = decoder.id<CharacterPoseId>(*pose_value, pointer_child(pointer, "poseId"));
            pose_ok = pose.has_value();
        }
        auto position = position_value ? decoder.enumeration<ActorPosition>(
                                             *position_value, pointer_child(pointer, "position"),
                                             {{"left", ActorPosition::Left},
                                              {"center", ActorPosition::Center},
                                              {"right", ActorPosition::Right},
                                              {"custom", ActorPosition::Custom}})
                                       : std::nullopt;
        auto scale = scale_value
                         ? decoder.finite_number(*scale_value, pointer_child(pointer, "scale"))
                         : std::nullopt;
        if (scale && *scale <= 0.0) {
            decoder.error(k_code_number, "Scale must be positive.",
                          pointer_child(pointer, "scale"));
            scale.reset();
        }
        auto slot = slot_value
                        ? decoder.id<ActorSlotId>(*slot_value, pointer_child(pointer, "slotId"))
                        : std::nullopt;
        auto transition = transition_value
                              ? decoder.enumeration<ActorTransition>(
                                    *transition_value, pointer_child(pointer, "transition"),
                                    {{"none", ActorTransition::None},
                                     {"fade", ActorTransition::Fade},
                                     {"slide", ActorTransition::Slide}})
                              : std::nullopt;
        auto duration = duration_value ? decoder.unsigned_integer<std::uint64_t>(
                                             *duration_value, pointer_child(pointer, "durationMs"))
                                       : std::nullopt;
        auto skippable =
            skippable_value ? decoder.boolean(*skippable_value, pointer_child(pointer, "skippable"))
                            : std::nullopt;
        auto waits = wait_value
                         ? decoder.boolean(*wait_value, pointer_child(pointer, "waitForCompletion"))
                         : std::nullopt;
        if (action && transition && duration && waits) {
            if (*transition == ActorTransition::None && (*duration != 0 || *waits)) {
                decoder.error(k_code_variant,
                              "Immediate actor changes require zero duration and no wait.",
                              pointer_child(pointer, "transition"));
                duration.reset();
            } else if (*transition != ActorTransition::None && *duration == 0) {
                decoder.error(k_code_number,
                              "Animated actor transitions require a positive duration.",
                              pointer_child(pointer, "durationMs"));
                duration.reset();
            }
            if (*transition == ActorTransition::Slide && *action != ActorCueAction::Show &&
                *action != ActorCueAction::Hide && *action != ActorCueAction::Move) {
                decoder.error(k_code_variant,
                              "Slide is valid only for show, hide, and move actor actions.",
                              pointer_child(pointer, "transition"));
                transition.reset();
            }
        }
        std::optional<double> weight;
        if (!decode_expression_weight(decoder, value, pointer, weight))
            return std::nullopt;
        if (!action || !character || !profile_ok || !expression_ok || !appearance_ok || !offset ||
            !owner || !pose_ok || !position || !scale || !skippable || !slot || !transition ||
            !duration || !waits)
            return std::nullopt;
        PresentationInstructionWait wait =
            *waits ? PresentationInstructionWait{PresentationCompletionWait{}}
                   : PresentationInstructionWait{ImmediateWait{}};
        return ActorCueInstruction{std::move(*id),
                                   std::move(condition),
                                   *owner,
                                   *action,
                                   std::move(*character),
                                   std::move(profile),
                                   std::move(expression),
                                   std::move(appearance),
                                   std::move(*offset),
                                   std::move(pose),
                                   *position,
                                   *scale,
                                   std::move(*slot),
                                   *transition,
                                   *duration,
                                   std::move(wait),
                                   *skippable,
                                   weight};
    }
    if (*kind == "call-scene" || *kind == "start-detached-scene") {
        const bool detached = *kind == "start-detached-scene";
        if (detached)
            SCENE_FIELDS("autosaveSafePoint", "inputs", "owner", "scene");
        else
            SCENE_FIELDS("autosaveSafePoint", "inputs", "scene");
        const auto* safe_value = decoder.member(value, "autosaveSafePoint", pointer);
        const auto* inputs_value = decoder.member(value, "inputs", pointer);
        const auto* scene_value = decoder.member(value, "scene", pointer);
        auto safe = safe_value
                        ? decoder.boolean(*safe_value, pointer_child(pointer, "autosaveSafePoint"))
                        : std::nullopt;
        auto inputs = inputs_value ? decode_scene_input_bindings(decoder, *inputs_value,
                                                                 pointer_child(pointer, "inputs"))
                                   : std::nullopt;
        auto scene = scene_value
                         ? decode_reference<SceneId>(decoder, *scene_value,
                                                     pointer_child(pointer, "scene"), "scene")
                         : std::nullopt;
        if (!safe || !inputs || !scene)
            return std::nullopt;
        decoder.duplicate_ids(*inputs, pointer_child(pointer, "inputs"),
                              [](const SceneInputBinding& binding) -> const SceneInputId& {
                                  return binding.input_id;
                              });
        if (!detached)
            return CallSceneSceneInstruction{std::move(*id), std::move(condition), *safe,
                                             std::move(*scene), std::move(*inputs)};
        const auto* owner_value = decoder.member(value, "owner", pointer);
        auto owner = owner_value ? decoder.enumeration<DetachedSceneOwner>(
                                       *owner_value, pointer_child(pointer, "owner"),
                                       {{"flow", DetachedSceneOwner::Flow},
                                        {"active-room", DetachedSceneOwner::ActiveRoom},
                                        {"runtime-session", DetachedSceneOwner::RuntimeSession}})
                                 : std::nullopt;
        return owner ? std::optional<SceneInstruction>(StartDetachedSceneInstruction{
                           std::move(*id), std::move(condition), *safe, std::move(*scene),
                           std::move(*inputs), *owner})
                     : std::nullopt;
    }
    if (*kind == "call-dialogue") {
        SCENE_FIELDS("autosaveSafePoint", "dialogue", "startBlockId");
        const auto* safe_value = decoder.member(value, "autosaveSafePoint", pointer);
        const auto* dialogue_value = decoder.member(value, "dialogue", pointer);
        const auto* block_value = decoder.member(value, "startBlockId", pointer);
        auto safe = safe_value
                        ? decoder.boolean(*safe_value, pointer_child(pointer, "autosaveSafePoint"))
                        : std::nullopt;
        auto dialogue =
            dialogue_value
                ? decode_reference<DialogueId>(decoder, *dialogue_value,
                                               pointer_child(pointer, "dialogue"), "dialogue")
                : std::nullopt;
        std::optional<DialogueBlockId> block;
        bool block_ok = block_value != nullptr;
        if (block_value && !block_value->is_null()) {
            block =
                decoder.id<DialogueBlockId>(*block_value, pointer_child(pointer, "startBlockId"));
            block_ok = block.has_value();
        }
        return safe && dialogue && block_ok
                   ? std::optional<SceneInstruction>(
                         CallDialogueSceneInstruction{std::move(*id), std::move(condition), *safe,
                                                      std::move(*dialogue), std::move(block)})
                   : std::nullopt;
    }
    if (*kind == "resume-dialogue") {
        SCENE_FIELDS("autosaveSafePoint");
        const auto* safe_value = decoder.member(value, "autosaveSafePoint", pointer);
        auto safe = safe_value
                        ? decoder.boolean(*safe_value, pointer_child(pointer, "autosaveSafePoint"))
                        : std::nullopt;
        return safe ? std::optional<SceneInstruction>(ResumeDialogueSceneInstruction{
                          std::move(*id), std::move(condition), *safe})
                    : std::nullopt;
    }
    if (*kind == "show-text") {
        SCENE_FIELDS("autosaveSafePoint", "speaker", "text", "wait", "seenTracking", "seenKey");
        const auto* safe_value = decoder.member(value, "autosaveSafePoint", pointer);
        const auto* speaker_value = decoder.member(value, "speaker", pointer);
        const auto* text_value = decoder.member(value, "text", pointer);
        const auto* wait_value = decoder.member(value, "wait", pointer);
        auto safe = safe_value
                        ? decoder.boolean(*safe_value, pointer_child(pointer, "autosaveSafePoint"))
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
        auto wait_name =
            wait_value ? decoder.string(*wait_value, pointer_child(pointer, "wait")) : std::nullopt;
        std::optional<InputInstructionWait> wait;
        if (wait_name && *wait_name == "input")
            wait = InputWait{};
        else if (wait_name && *wait_name == "immediate")
            wait = ImmediateWait{};
        else if (wait_name)
            decoder.error(k_code_enum, "Unknown wait value '" + *wait_name + "'.",
                          pointer_child(pointer, "wait"));
        if (safe && speaker_ok && text && wait) {
            ShowTextInstruction result{std::move(*id),     std::move(condition), *safe,
                                       std::move(speaker), std::move(*text),     std::move(*wait)};
            if (decode_seen_fields(decoder, value, pointer, result))
                return result;
        }
        return std::nullopt;
    }
    if (*kind == "audio-filter") {
        if (!SCENE_FIELDS("owner", "action", "filterKind", "params", "target", "fadeMs"))
            return std::nullopt;
        const auto* owner_value = decoder.member(value, "owner", pointer);
        auto owner = owner_value ? decode_scene_presentation_owner(decoder, *owner_value,
                                                                   pointer_child(pointer, "owner"))
                                 : std::nullopt;
        auto filter = decode_audio_filter_mutation(decoder, value, pointer);
        if (owner && filter)
            return AudioFilterInstruction{std::move(*id), std::move(condition), *owner,
                                          std::move(*filter)};
        return std::nullopt;
    }
    if (*kind == "audio-cue") {
        SCENE_FIELDS("action", "asset", "causality", "fadeMs", "gain", "instanceId", "lifetime",
                     "owner", "pan", "spatialBinding", "pausePolicy", "purpose", "replacementGroup",
                     "skipBehavior", "synchronized", "waitForCompletion", "loopRange", "startMs",
                     "speaker", "speechSync", "duck");
        const auto* action_value = decoder.member(value, "action", pointer);
        const auto* asset_value = decoder.member(value, "asset", pointer);
        const auto* purpose_value = decoder.member(value, "purpose", pointer);
        const auto* lifetime_value = decoder.member(value, "lifetime", pointer);
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* pause_value = decoder.member(value, "pausePolicy", pointer);
        const auto* gain_value = decoder.member(value, "gain", pointer);
        const auto* pan_value = decoder.member(value, "pan", pointer);
        const auto* spatial_binding_value = decoder.member(value, "spatialBinding", pointer);
        const auto* fade_value = decoder.member(value, "fadeMs", pointer);
        const auto* wait_value = decoder.member(value, "waitForCompletion", pointer);
        const auto* causality_value = decoder.member(value, "causality", pointer);
        const auto* synchronized_value = decoder.member(value, "synchronized", pointer);
        const auto* skip_value = decoder.member(value, "skipBehavior", pointer);
        const auto* instance_value = decoder.member(value, "instanceId", pointer);
        const auto* replacement_value = decoder.member(value, "replacementGroup", pointer);
        auto action =
            action_value
                ? decoder.enumeration<AudioAction>(*action_value, pointer_child(pointer, "action"),
                                                   {{"play", AudioAction::Play},
                                                    {"stop", AudioAction::Stop},
                                                    {"fade-in", AudioAction::FadeIn},
                                                    {"fade-out", AudioAction::FadeOut}})
                : std::nullopt;
        std::optional<AssetId> asset;
        bool asset_ok = asset_value != nullptr;
        if (asset_value && !asset_value->is_null()) {
            asset = decode_reference<AssetId>(decoder, *asset_value,
                                              pointer_child(pointer, "asset"), "asset");
            asset_ok = asset.has_value();
        }
        auto purpose = purpose_value ? decoder.enumeration<AudioPurpose>(
                                           *purpose_value, pointer_child(pointer, "purpose"),
                                           {{"music", AudioPurpose::Music},
                                            {"ambience", AudioPurpose::Ambience},
                                            {"voice", AudioPurpose::Voice},
                                            {"sound-effect", AudioPurpose::SoundEffect},
                                            {"ui-sound", AudioPurpose::UiSound}})
                                     : std::nullopt;
        auto lifetime = lifetime_value ? decoder.enumeration<AudioLifetime>(
                                             *lifetime_value, pointer_child(pointer, "lifetime"),
                                             {{"desired-loop", AudioLifetime::DesiredLoop},
                                              {"one-shot", AudioLifetime::OneShot}})
                                       : std::nullopt;
        auto owner = owner_value ? decode_scene_presentation_owner(decoder, *owner_value,
                                                                   pointer_child(pointer, "owner"))
                                 : std::nullopt;
        auto pause_policy = pause_value ? decoder.enumeration<AudioPausePolicy>(
                                              *pause_value, pointer_child(pointer, "pausePolicy"),
                                              {{"gameplay", AudioPausePolicy::Gameplay},
                                               {"owner", AudioPausePolicy::Owner},
                                               {"unscaled", AudioPausePolicy::Unscaled}})
                                        : std::nullopt;
        auto gain = gain_value ? decoder.finite_number(*gain_value, pointer_child(pointer, "gain"))
                               : std::nullopt;
        if (gain && (*gain < 0.0 || *gain > 1.0)) {
            decoder.error(k_code_number, "Audio gain must be between zero and one.",
                          pointer_child(pointer, "gain"));
            gain.reset();
        }
        auto pan = pan_value ? decoder.finite_number(*pan_value, pointer_child(pointer, "pan"))
                             : std::nullopt;
        if (pan && (*pan < -1.0 || *pan > 1.0)) {
            decoder.error(k_code_number, "Audio pan must be between negative one and one.",
                          pointer_child(pointer, "pan"));
            pan.reset();
        }
        std::optional<AudioSpatialBinding> spatial_binding;
        bool spatial_binding_ok = spatial_binding_value != nullptr;
        if (spatial_binding_value && !spatial_binding_value->is_null()) {
            spatial_binding = decode_audio_spatial_binding(
                decoder, *spatial_binding_value, pointer_child(pointer, "spatialBinding"));
            spatial_binding_ok = spatial_binding.has_value();
        }
        auto fade = fade_value ? decoder.unsigned_integer<std::uint64_t>(
                                     *fade_value, pointer_child(pointer, "fadeMs"))
                               : std::nullopt;
        auto waits = wait_value
                         ? decoder.boolean(*wait_value, pointer_child(pointer, "waitForCompletion"))
                         : std::nullopt;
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
        auto skip = skip_value ? decoder.enumeration<AudioSkipBehavior>(
                                     *skip_value, pointer_child(pointer, "skipBehavior"),
                                     {{"stop", AudioSkipBehavior::Stop},
                                      {"suppress", AudioSkipBehavior::Suppress},
                                      {"play", AudioSkipBehavior::Play}})
                               : std::nullopt;
        std::optional<std::string> instance_id;
        bool instance_ok = instance_value != nullptr;
        if (instance_value && !instance_value->is_null()) {
            instance_id =
                decoder.string(*instance_value, pointer_child(pointer, "instanceId"), true);
            instance_ok = instance_id.has_value();
        }
        std::optional<std::string> replacement_group;
        bool replacement_ok = replacement_value != nullptr;
        if (replacement_value && !replacement_value->is_null()) {
            replacement_group = decoder.string(*replacement_value,
                                               pointer_child(pointer, "replacementGroup"), true);
            replacement_ok = replacement_group.has_value();
        }
        std::optional<bool> duck = true;
        if (const auto* field = json_access::member(value, "duck")) {
            duck = decoder.boolean(*field, pointer_child(pointer, "duck"));
            if (purpose && *purpose != AudioPurpose::Voice) {
                decoder.error(k_code_type, "Ducking is only supported on Voice cues.",
                              pointer_child(pointer, "duck"));
                duck.reset();
            }
        }
        if (!action || !asset_ok || !purpose || !lifetime || !owner || !pause_policy || !gain ||
            !pan || !spatial_binding_ok || !fade || !waits || !causality || !synchronized ||
            !skip || !instance_ok || !replacement_ok || !duck)
            return std::nullopt;
        AudioLoopOverride loop_range{};
        if (const auto* range_value = json_access::member(value, "loopRange")) {
            if (*lifetime != AudioLifetime::DesiredLoop) {
                decoder.error(k_code_type, "Only desired looping audio accepts loopRange.",
                              pointer_child(pointer, "loopRange"));
                return std::nullopt;
            }
            auto decoded_range = decode_audio_loop_override(
                decoder, *range_value, pointer_child(pointer, "loopRange"), k_code_type, false);
            if (!decoded_range)
                return std::nullopt;
            loop_range = *decoded_range;
        }
        std::optional<std::uint64_t> start_ms;
        if (const auto* start_value = json_access::member(value, "startMs")) {
            if (*action != AudioAction::Play && *action != AudioAction::FadeIn) {
                decoder.error(k_code_type, "Audio startMs requires playback.",
                              pointer_child(pointer, "startMs"));
                return std::nullopt;
            }
            start_ms = decode_audio_time_ms(decoder, *start_value,
                                            pointer_child(pointer, "startMs"), k_code_type);
            if (!start_ms)
                return std::nullopt;
        }
        AudioInstructionWait wait = *waits ? AudioInstructionWait{AudioCompletionWait{}}
                                           : AudioInstructionWait{ImmediateWait{}};
        std::optional<CharacterId> speaker;
        if (const auto* field = json_access::member(value, "speaker"); field && !field->is_null()) {
            speaker = decode_reference<CharacterId>(decoder, *field,
                                                    pointer_child(pointer, "speaker"), "character");
            if (!speaker)
                return std::nullopt;
        }
        bool speech_sync = true;
        if (const auto* field = json_access::member(value, "speechSync")) {
            auto parsed = decoder.boolean(*field, pointer_child(pointer, "speechSync"));
            if (!parsed)
                return std::nullopt;
            speech_sync = *parsed;
        }
        return AudioCueInstruction{std::move(*id),
                                   std::move(condition),
                                   *owner,
                                   *action,
                                   std::move(asset),
                                   *purpose,
                                   *lifetime,
                                   *pause_policy,
                                   *gain,
                                   *pan,
                                   std::move(spatial_binding),
                                   *fade,
                                   std::move(wait),
                                   *causality,
                                   *synchronized,
                                   *skip,
                                   std::move(instance_id),
                                   std::move(replacement_group),
                                   loop_range,
                                   start_ms,
                                   std::move(speaker),
                                   speech_sync,
                                   *duck};
    }
    if (*kind == "gameplay-effect-batch") {
        SCENE_FIELDS("operations");
        const auto* operations_value = decoder.member(value, "operations", pointer);
        auto operations = operations_value
                              ? decode_gameplay_commands(decoder, *operations_value,
                                                         pointer_child(pointer, "operations"))
                              : std::nullopt;
        if (operations && operations->empty()) {
            decoder.error(k_code_number, "Gameplay Effect Batch requires at least one operation.",
                          pointer_child(pointer, "operations"));
            operations.reset();
        }
        return operations ? std::optional<SceneInstruction>(GameplayEffectBatchSceneInstruction{
                                std::move(*id), std::move(condition), std::move(*operations)})
                          : std::nullopt;
    }
    if (*kind == "runtime-world-transaction") {
        SCENE_FIELDS("operations");
        const auto* operations_value = decoder.member(value, "operations", pointer);
        auto operations =
            operations_value
                ? decoder.array<SceneRuntimeWorldOperation>(
                      *operations_value, pointer_child(pointer, "operations"),
                      [&](const jsoncons::json& operation, const std::string& operation_pointer) {
                          return decode_scene_world_operation(decoder, operation,
                                                              operation_pointer);
                      })
                : std::nullopt;
        if (operations && operations->empty()) {
            decoder.error(k_code_number,
                          "Runtime World Transaction requires at least one operation.",
                          pointer_child(pointer, "operations"));
            operations.reset();
        }
        return operations ? std::optional<SceneInstruction>(RuntimeWorldTransactionSceneInstruction{
                                std::move(*id), std::move(condition), std::move(*operations)})
                          : std::nullopt;
    }
    if (*kind == "directed-room-change") {
        SCENE_FIELDS("room");
        const auto* room_value = decoder.member(value, "room", pointer);
        auto room = room_value ? decode_reference<RoomId>(decoder, *room_value,
                                                          pointer_child(pointer, "room"), "room")
                               : std::nullopt;
        return room ? std::optional<SceneInstruction>(DirectedRoomChangeSceneInstruction{
                          std::move(*id), std::move(condition), std::move(*room)})
                    : std::nullopt;
    }
    if (*kind == "navigation-attempt") {
        SCENE_FIELDS("exitId", "room");
        const auto* room_value = decoder.member(value, "room", pointer);
        const auto* exit_value = decoder.member(value, "exitId", pointer);
        auto room = room_value ? decode_reference<RoomId>(decoder, *room_value,
                                                          pointer_child(pointer, "room"), "room")
                               : std::nullopt;
        auto exit = exit_value
                        ? decoder.id<RoomExitId>(*exit_value, pointer_child(pointer, "exitId"))
                        : std::nullopt;
        return room && exit
                   ? std::optional<SceneInstruction>(NavigationAttemptSceneInstruction{
                         std::move(*id), std::move(condition), std::move(*room), std::move(*exit)})
                   : std::nullopt;
    }
    if (*kind == "call-interaction") {
        SCENE_FIELDS("bindings", "verb");
        const auto* verb_value = decoder.member(value, "verb", pointer);
        const auto* bindings_value = decoder.member(value, "bindings", pointer);
        auto verb = verb_value ? decode_reference<VerbId>(decoder, *verb_value,
                                                          pointer_child(pointer, "verb"), "verb")
                               : std::nullopt;
        auto bindings =
            bindings_value
                ? decoder.array<SceneInteractionBinding>(
                      *bindings_value, pointer_child(pointer, "bindings"),
                      [&](const jsoncons::json& binding, const std::string& binding_pointer)
                          -> std::optional<SceneInteractionBinding> {
                          if (!decoder.object(binding, binding_pointer, {"slotId", "subject"}))
                              return std::nullopt;
                          const auto* slot_value =
                              decoder.member(binding, "slotId", binding_pointer);
                          const auto* subject_value =
                              decoder.member(binding, "subject", binding_pointer);
                          auto slot =
                              slot_value
                                  ? decoder.id<VerbSlotId>(*slot_value,
                                                           pointer_child(binding_pointer, "slotId"))
                                  : std::nullopt;
                          auto subject = subject_value
                                             ? decode_interaction_subject(
                                                   decoder, *subject_value,
                                                   pointer_child(binding_pointer, "subject"))
                                             : std::nullopt;
                          return slot && subject ? std::optional<SceneInteractionBinding>(
                                                       SceneInteractionBinding{std::move(*slot),
                                                                               std::move(*subject)})
                                                 : std::nullopt;
                      })
                : std::nullopt;
        return verb && bindings ? std::optional<SceneInstruction>(CallInteractionSceneInstruction{
                                      std::move(*id), std::move(condition), std::move(*verb),
                                      std::move(*bindings)})
                                : std::nullopt;
    }
    if (*kind == "run-lua") {
        SCENE_FIELDS("autosaveSafePoint", "mayYield", "source");
        const auto* safe_value = decoder.member(value, "autosaveSafePoint", pointer);
        const auto* yield_value = decoder.member(value, "mayYield", pointer);
        const auto* source_value = decoder.member(value, "source", pointer);
        auto safe = safe_value
                        ? decoder.boolean(*safe_value, pointer_child(pointer, "autosaveSafePoint"))
                        : std::nullopt;
        auto may_yield = yield_value
                             ? decoder.boolean(*yield_value, pointer_child(pointer, "mayYield"))
                             : std::nullopt;
        auto source = source_value
                          ? decoder.string(*source_value, pointer_child(pointer, "source"), true)
                          : std::nullopt;
        return safe && may_yield && source ? std::optional<SceneInstruction>(RunLuaSceneInstruction{
                                                 std::move(*id), std::move(condition), *safe,
                                                 *may_yield, std::move(*source)})
                                           : std::nullopt;
    }
    if (*kind == "wait-duration") {
        SCENE_FIELDS("durationMs", "skippable");
        const auto* duration_value = decoder.member(value, "durationMs", pointer);
        const auto* skippable_value = decoder.member(value, "skippable", pointer);
        auto duration = duration_value ? decoder.unsigned_integer<std::uint64_t>(
                                             *duration_value, pointer_child(pointer, "durationMs"))
                                       : std::nullopt;
        auto skippable =
            skippable_value ? decoder.boolean(*skippable_value, pointer_child(pointer, "skippable"))
                            : std::nullopt;
        if (!duration || !skippable ||
            *duration > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            if (duration)
                decoder.error(k_code_number, "Duration is outside the supported range.",
                              pointer_child(pointer, "durationMs"));
            return std::nullopt;
        }
        auto wait_result = DurationWait::create(std::chrono::milliseconds(*duration));
        std::optional<DurationWait> wait;
        (void)wait_result.transform([&](const DurationWait& decoded) {
            wait = decoded;
            return true;
        });
        return wait ? std::optional<SceneInstruction>(WaitDurationInstruction{
                          std::move(*id), std::move(condition), std::move(*wait), *skippable})
                    : std::nullopt;
    }
    if (*kind == "wait-input") {
        SCENE_FIELDS("skippable");
        const auto* skippable_value = decoder.member(value, "skippable", pointer);
        auto skippable =
            skippable_value ? decoder.boolean(*skippable_value, pointer_child(pointer, "skippable"))
                            : std::nullopt;
        return skippable ? std::optional<SceneInstruction>(WaitInputInstruction{
                               std::move(*id), std::move(condition), *skippable})
                         : std::nullopt;
    }
    if (*kind == "wait-condition") {
        SCENE_FIELDS("skippable", "waitCondition");
        const auto* wait_condition_value = decoder.member(value, "waitCondition", pointer);
        const auto* skippable_value = decoder.member(value, "skippable", pointer);
        auto wait_condition = wait_condition_value
                                  ? decode_condition_impl(decoder, *wait_condition_value,
                                                          pointer_child(pointer, "waitCondition"))
                                  : std::nullopt;
        auto skippable =
            skippable_value ? decoder.boolean(*skippable_value, pointer_child(pointer, "skippable"))
                            : std::nullopt;
        return wait_condition && skippable
                   ? std::optional<SceneInstruction>(
                         WaitConditionInstruction{std::move(*id), std::move(condition),
                                                  std::move(*wait_condition), *skippable})
                   : std::nullopt;
    }
    if (*kind == "wait-operation" || *kind == "wait-audio") {
        SCENE_FIELDS("eventId", "skippable");
        const auto* event_value = decoder.member(value, "eventId", pointer);
        const auto* skippable_value = decoder.member(value, "skippable", pointer);
        auto event = event_value
                         ? decoder.id<SceneStepId>(*event_value, pointer_child(pointer, "eventId"))
                         : std::nullopt;
        auto skippable =
            skippable_value ? decoder.boolean(*skippable_value, pointer_child(pointer, "skippable"))
                            : std::nullopt;
        if (!event || !skippable)
            return std::nullopt;
        if (*kind == "wait-operation")
            return WaitOperationInstruction{std::move(*id), std::move(condition), std::move(*event),
                                            *skippable};
        return WaitAudioInstruction{std::move(*id), std::move(condition), std::move(*event),
                                    *skippable};
    }
    if (*kind == "wait-playback") {
        if (!SCENE_FIELDS("target", "wait", "skippable"))
            return std::nullopt;
        const auto* target_value = decoder.member(value, "target", pointer);
        const auto* wait_value = decoder.member(value, "wait", pointer);
        if (!target_value || !wait_value)
            return std::nullopt;
        std::optional<bool> default_skippable;
        if (value.contains("skippable")) {
            const auto* skippable_field = decoder.member(value, "skippable", pointer);
            default_skippable =
                skippable_field
                    ? decoder.boolean(*skippable_field, pointer_child(pointer, "skippable"))
                    : std::nullopt;
            if (!default_skippable)
                return std::nullopt;
        }
        auto wait = decode_playback_wait(decoder, *wait_value, pointer_child(pointer, "wait"),
                                         default_skippable);
        if (!wait)
            return std::nullopt;
        const auto target_path = pointer_child(pointer, "target");
        const auto* target_kind_value = decoder.member(*target_value, "kind", target_path);
        auto target_kind = target_kind_value ? decoder.string(*target_kind_value,
                                                              pointer_child(target_path, "kind"))
                                             : std::nullopt;
        if (!target_kind)
            return std::nullopt;
        if (*target_kind == "stage") {
            if (!decoder.object(*target_value, target_path, {"kind", "owner", "target"}))
                return std::nullopt;
            const auto* owner_value = decoder.member(*target_value, "owner", target_path);
            auto owner = owner_value
                             ? decode_scene_presentation_owner(decoder, *owner_value,
                                                               pointer_child(target_path, "owner"))
                             : std::nullopt;
            auto stage_target = decode_playback_target(decoder, *target_value, target_path);
            if (!owner || !stage_target)
                return std::nullopt;
            return WaitPlaybackInstruction{
                std::move(*id), std::move(condition),
                StagePlaybackWaitTarget{*owner, std::move(*stage_target)}, std::move(*wait)};
        }
        if (*target_kind == "video-event") {
            if (!decoder.object(*target_value, target_path, {"kind", "eventId"}))
                return std::nullopt;
            const auto* event_value = decoder.member(*target_value, "eventId", target_path);
            auto event =
                event_value
                    ? decoder.id<SceneStepId>(*event_value, pointer_child(target_path, "eventId"))
                    : std::nullopt;
            if (!event)
                return std::nullopt;
            return WaitPlaybackInstruction{std::move(*id), std::move(condition),
                                           VideoEventPlaybackWaitTarget{std::move(*event)},
                                           std::move(*wait)};
        }
        decoder.error(k_code_type, "Invalid playback wait target kind.", target_path);
        return std::nullopt;
    }
    if (*kind == "wait-composition-signal") {
        SCENE_FIELDS("owner", "target", "signalId", "skippable");
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* target_value = decoder.member(value, "target", pointer);
        const auto* signal_value = decoder.member(value, "signalId", pointer);
        const auto* skippable_value = decoder.member(value, "skippable", pointer);
        auto owner = owner_value ? decode_scene_presentation_owner(decoder, *owner_value,
                                                                   pointer_child(pointer, "owner"))
                                 : std::nullopt;
        auto signal = signal_value
                          ? decoder.string(*signal_value, pointer_child(pointer, "signalId"))
                          : std::nullopt;
        auto skippable =
            skippable_value ? decoder.boolean(*skippable_value, pointer_child(pointer, "skippable"))
                            : std::nullopt;
        if (!owner || !signal || !skippable || !target_value)
            return std::nullopt;
        const auto p = pointer_child(pointer, "target");
        const auto* target_kind = decoder.member(*target_value, "kind", p);
        std::optional<CompositionSignalSelector> target;
        if (target_kind && *target_kind == "composition") {
            decoder.object(*target_value, p, {"kind", "composition"});
            const auto* composition = decoder.member(*target_value, "composition", p);
            if (composition)
                if (auto parsed = decode_reference<CompositionId>(
                        decoder, *composition, pointer_child(p, "composition"), "composition"))
                    target = *parsed;
        } else if (target_kind && *target_kind == "instance") {
            decoder.object(*target_value, p, {"kind", "slotId", "address"});
            const auto* slot_value = decoder.member(*target_value, "slotId", p);
            const auto* address_value = decoder.member(*target_value, "address", p);
            auto slot = slot_value
                            ? decoder.id<StageMountSlotId>(*slot_value, pointer_child(p, "slotId"))
                            : std::nullopt;
            const auto ap = pointer_child(p, "address");
            if (slot && address_value &&
                decoder.object(*address_value, ap, {"compositionInstances", "terminal"})) {
                const auto* instances = decoder.member(*address_value, "compositionInstances", ap);
                const auto* terminal = decoder.member(*address_value, "terminal", ap);
                auto decode_path = [&](const auto& path,
                                       const auto& pp) -> std::optional<StageNodePath> {
                    if (!path.is_array() || path.empty() || path.size() > max_stage_node_depth) {
                        decoder.error(k_code_type, "Expected a nonempty bounded Stage Node path.",
                                      pp);
                        return std::nullopt;
                    }
                    return decoder.array<StageNodeId>(path, pp,
                                                      [&](const auto& entry, const auto& ep) {
                                                          return decoder.id<StageNodeId>(entry, ep);
                                                      });
                };
                if (instances && terminal && instances->is_array() &&
                    instances->size() <= max_composition_depth) {
                    auto paths = decoder.array<StageNodePath>(
                        *instances, pointer_child(ap, "compositionInstances"), decode_path);
                    auto tail = decode_path(*terminal, pointer_child(ap, "terminal"));
                    if (paths && tail)
                        target = CompositionSignalInstanceTarget{
                            *slot, {std::move(*paths), std::move(*tail)}};
                }
            }
        }
        if (!target || signal->empty() || *owner == ScenePresentationOwner::RuntimeSession) {
            decoder.error(k_code_variant,
                          "Invalid Composition Signal wait target, owner, or signal.",
                          std::string(pointer));
            return std::nullopt;
        }
        return WaitCompositionSignalInstruction{
            std::move(*id),     std::move(condition), *owner,
            std::move(*target), std::move(*signal),   *skippable};
    }
    if (*kind == "wait-layout-signal") {
        SCENE_FIELDS("owner", "signalId", "skippable", "slot");
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* signal_value = decoder.member(value, "signalId", pointer);
        const auto* skippable_value = decoder.member(value, "skippable", pointer);
        const auto* slot_value = decoder.member(value, "slot", pointer);
        auto owner = owner_value ? decode_scene_presentation_owner(decoder, *owner_value,
                                                                   pointer_child(pointer, "owner"))
                                 : std::nullopt;
        auto signal = signal_value ? decoder.id<LayoutSignalId>(*signal_value,
                                                                pointer_child(pointer, "signalId"))
                                   : std::nullopt;
        auto skippable =
            skippable_value ? decoder.boolean(*skippable_value, pointer_child(pointer, "skippable"))
                            : std::nullopt;
        auto slot =
            slot_value
                ? decoder.enumeration<LayoutSlot>(*slot_value, pointer_child(pointer, "slot"),
                                                  {{"hud", LayoutSlot::Hud},
                                                   {"dialogue-box", LayoutSlot::DialogueBox},
                                                   {"overlay", LayoutSlot::Overlay},
                                                   {"custom", LayoutSlot::Custom}})
                : std::nullopt;
        return owner && signal && skippable && slot
                   ? std::optional<SceneInstruction>(
                         WaitLayoutSignalInstruction{std::move(*id), std::move(condition), *owner,
                                                     *slot, std::move(*signal), *skippable})
                   : std::nullopt;
    }
    if (*kind == "conditional-branch") {
        SCENE_FIELDS("branches", "fallbackInstructionId");
        const auto* branches_value = decoder.member(value, "branches", pointer);
        const auto* fallback_value = decoder.member(value, "fallbackInstructionId", pointer);
        auto branches =
            branches_value
                ? decoder.array<SceneBranch>(
                      *branches_value, pointer_child(pointer, "branches"),
                      [&](const jsoncons::json& branch,
                          const std::string& branch_pointer) -> std::optional<SceneBranch> {
                          if (!decoder.object(branch, branch_pointer,
                                              {"condition", "id", "targetInstructionId"}))
                              return std::nullopt;
                          const auto* branch_id_value =
                              decoder.member(branch, "id", branch_pointer);
                          const auto* branch_condition_value =
                              decoder.member(branch, "condition", branch_pointer);
                          const auto* target_value =
                              decoder.member(branch, "targetInstructionId", branch_pointer);
                          auto branch_id =
                              branch_id_value
                                  ? decoder.id<SceneBranchId>(*branch_id_value,
                                                              pointer_child(branch_pointer, "id"))
                                  : std::nullopt;
                          auto branch_condition =
                              branch_condition_value
                                  ? decode_condition_impl(
                                        decoder, *branch_condition_value,
                                        pointer_child(branch_pointer, "condition"))
                                  : std::nullopt;
                          auto target =
                              target_value
                                  ? decoder.id<SceneStepId>(
                                        *target_value,
                                        pointer_child(branch_pointer, "targetInstructionId"))
                                  : std::nullopt;
                          return branch_id && branch_condition && target
                                     ? std::optional<SceneBranch>(SceneBranch{
                                           std::move(*branch_id), std::move(*branch_condition),
                                           std::move(*target)})
                                     : std::nullopt;
                      })
                : std::nullopt;
        auto fallback = fallback_value
                            ? decoder.id<SceneStepId>(
                                  *fallback_value, pointer_child(pointer, "fallbackInstructionId"))
                            : std::nullopt;
        if (branches)
            decoder.duplicate_ids(
                *branches, pointer_child(pointer, "branches"),
                [](const SceneBranch& branch) -> const SceneBranchId& { return branch.id; });
        return branches && fallback ? std::optional<SceneInstruction>(ConditionalBranchInstruction{
                                          std::move(*id), std::move(condition),
                                          std::move(*branches), std::move(*fallback)})
                                    : std::nullopt;
    }
    if (*kind == "choice") {
        SCENE_FIELDS("autosaveSafePoint", "options", "prompt");
        const auto* safe_value = decoder.member(value, "autosaveSafePoint", pointer);
        const auto* options_value = decoder.member(value, "options", pointer);
        const auto* prompt_value = decoder.member(value, "prompt", pointer);
        auto safe = safe_value
                        ? decoder.boolean(*safe_value, pointer_child(pointer, "autosaveSafePoint"))
                        : std::nullopt;
        auto options =
            options_value
                ? decoder.array<SceneChoiceOption>(
                      *options_value, pointer_child(pointer, "options"),
                      [&](const jsoncons::json& option,
                          const std::string& option_pointer) -> std::optional<SceneChoiceOption> {
                          if (!decoder.object(option, option_pointer,
                                              {"condition", "effects", "id", "label",
                                               "targetInstructionId", "seenTracking", "seenKey"}))
                              return std::nullopt;
                          const auto* option_id_value =
                              decoder.member(option, "id", option_pointer);
                          const auto* effects_value =
                              decoder.member(option, "effects", option_pointer);
                          const auto* label_value = decoder.member(option, "label", option_pointer);
                          const auto* target_value =
                              decoder.member(option, "targetInstructionId", option_pointer);
                          auto option_id =
                              option_id_value
                                  ? decoder.id<SceneChoiceOptionId>(
                                        *option_id_value, pointer_child(option_pointer, "id"))
                                  : std::nullopt;
                          bool option_condition_ok = false;
                          auto option_condition = decode_optional_condition(
                              decoder, option, option_pointer, option_condition_ok);
                          auto effects = effects_value
                                             ? decode_gameplay_commands(
                                                   decoder, *effects_value,
                                                   pointer_child(option_pointer, "effects"))
                                             : std::nullopt;
                          auto label = label_value
                                           ? decode_text(decoder, *label_value,
                                                         pointer_child(option_pointer, "label"))
                                           : std::nullopt;
                          auto target =
                              target_value
                                  ? decoder.id<SceneStepId>(
                                        *target_value,
                                        pointer_child(option_pointer, "targetInstructionId"))
                                  : std::nullopt;
                          if (option_id && option_condition_ok && effects && label && target) {
                              SceneChoiceOption result{
                                  std::move(*option_id), std::move(option_condition),
                                  std::move(*effects), std::move(*label), std::move(*target)};
                              if (decode_seen_fields(decoder, option, option_pointer, result))
                                  return result;
                          }
                          return std::nullopt;
                      })
                : std::nullopt;
        if (options && options->empty()) {
            decoder.error(k_code_type, "At least one choice option is required.",
                          pointer_child(pointer, "options"));
            options.reset();
        }
        std::optional<TextContent> prompt;
        bool prompt_ok = prompt_value != nullptr;
        if (prompt_value && !prompt_value->is_null()) {
            prompt = decode_text(decoder, *prompt_value, pointer_child(pointer, "prompt"));
            prompt_ok = prompt.has_value();
        }
        if (options)
            decoder.duplicate_ids(
                *options, pointer_child(pointer, "options"),
                [](const SceneChoiceOption& option) -> const SceneChoiceOptionId& {
                    return option.id;
                });
        return safe && options && prompt_ok
                   ? std::optional<SceneInstruction>(
                         ChoiceSceneInstruction{std::move(*id), std::move(condition), *safe,
                                                std::move(*options), std::move(prompt)})
                   : std::nullopt;
    }
    if (*kind == "set-layout") {
        SCENE_FIELDS("action", "duringModalActivity", "durationMs", "feeds", "layout", "owner",
                     "scaleOverrides", "skippable", "slot", "transition", "waitForCompletion");
        const auto* action_value = decoder.member(value, "action", pointer);
        const auto* duration_value = decoder.member(value, "durationMs", pointer);
        const auto* layout_value = decoder.member(value, "layout", pointer);
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* skippable_value = decoder.member(value, "skippable", pointer);
        const auto* slot_value = decoder.member(value, "slot", pointer);
        const auto* transition_value = decoder.member(value, "transition", pointer);
        const auto* wait_value = decoder.member(value, "waitForCompletion", pointer);
        auto action =
            action_value
                ? decoder.enumeration<LayoutAction>(*action_value, pointer_child(pointer, "action"),
                                                    {{"show", LayoutAction::Show},
                                                     {"hide", LayoutAction::Hide},
                                                     {"swap", LayoutAction::Swap}})
                : std::nullopt;
        std::optional<LayoutId> layout;
        bool layout_ok = layout_value != nullptr;
        if (layout_value && !layout_value->is_null()) {
            layout = decode_reference<LayoutId>(decoder, *layout_value,
                                                pointer_child(pointer, "layout"), "layout");
            layout_ok = layout.has_value();
        }
        auto slot =
            slot_value
                ? decoder.enumeration<LayoutSlot>(*slot_value, pointer_child(pointer, "slot"),
                                                  {{"hud", LayoutSlot::Hud},
                                                   {"dialogue-box", LayoutSlot::DialogueBox},
                                                   {"overlay", LayoutSlot::Overlay},
                                                   {"custom", LayoutSlot::Custom}})
                : std::nullopt;
        auto owner = owner_value ? decode_scene_presentation_owner(decoder, *owner_value,
                                                                   pointer_child(pointer, "owner"))
                                 : std::nullopt;
        auto transition =
            transition_value
                ? decoder.enumeration<LayoutTransition>(
                      *transition_value, pointer_child(pointer, "transition"),
                      {{"none", LayoutTransition::None}, {"fade", LayoutTransition::Fade}})
                : std::nullopt;
        auto duration = duration_value ? decoder.unsigned_integer<std::uint64_t>(
                                             *duration_value, pointer_child(pointer, "durationMs"))
                                       : std::nullopt;
        auto skippable =
            skippable_value ? decoder.boolean(*skippable_value, pointer_child(pointer, "skippable"))
                            : std::nullopt;
        auto waits = wait_value
                         ? decoder.boolean(*wait_value, pointer_child(pointer, "waitForCompletion"))
                         : std::nullopt;
        LayoutScaleOverrides scale_overrides;
        const bool scale_overrides_ok =
            decode_layout_scale_overrides(decoder, value, pointer, scale_overrides);
        if (action && layout_ok) {
            if ((*action == LayoutAction::Hide) != !layout.has_value()) {
                decoder.error(k_code_variant,
                              "Hide Layout changes require no Layout; show and swap require one.",
                              pointer_child(pointer, "layout"));
                layout_ok = false;
            }
        }
        if (transition && duration && waits) {
            if (*transition == LayoutTransition::None && (*duration != 0 || *waits)) {
                decoder.error(k_code_variant,
                              "Immediate Layout changes require zero duration and no wait.",
                              pointer_child(pointer, "transition"));
                duration.reset();
            } else if (*transition == LayoutTransition::Fade && *duration == 0) {
                decoder.error(k_code_number,
                              "Animated Layout transitions require a positive duration.",
                              pointer_child(pointer, "durationMs"));
                duration.reset();
            }
        }
        PresentationInstructionWait wait =
            waits && *waits ? PresentationInstructionWait{PresentationCompletionWait{}}
                            : PresentationInstructionWait{ImmediateWait{}};
        std::optional<LayoutDuringModalActivity> modal = LayoutDuringModalActivity::Hide;
        if (const auto* raw = json_access::member(value, "duringModalActivity"))
            modal = decoder.enumeration<LayoutDuringModalActivity>(
                *raw, pointer_child(pointer, "duringModalActivity"),
                {{"hide", LayoutDuringModalActivity::Hide},
                 {"visible", LayoutDuringModalActivity::Visible}});
        std::vector<SetLayoutFeedBinding> feeds;
        bool feeds_ok = true;
        if (const auto* raw_feeds = json_access::member(value, "feeds")) {
            const auto feeds_pointer = pointer_child(pointer, "feeds");
            if (!raw_feeds->is_array()) {
                decoder.error(k_code_type, "SetLayout feeds must be an array.", feeds_pointer);
                feeds_ok = false;
            } else {
                const auto& items = raw_feeds->array_range();
                std::size_t index = 0;
                for (const auto& entry : items) {
                    const auto entry_pointer = pointer_index(feeds_pointer, index++);
                    if (!decoder.object(entry, entry_pointer, {"mount", "port", "surface"})) {
                        feeds_ok = false;
                        continue;
                    }
                    const auto* port_value = decoder.member(entry, "port", entry_pointer);
                    const auto* mount_value = decoder.member(entry, "mount", entry_pointer);
                    const auto* surface_value = decoder.member(entry, "surface", entry_pointer);
                    auto port = port_value ? decoder.string(*port_value,
                                                            pointer_child(entry_pointer, "port"))
                                           : std::nullopt;
                    auto surface =
                        surface_value ? decoder.id<RenderSurfaceId>(
                                            *surface_value, pointer_child(entry_pointer, "surface"))
                                      : std::nullopt;
                    std::optional<SetLayoutFeedMountSelector> mount;
                    if (mount_value) {
                        const auto mount_pointer = pointer_child(entry_pointer, "mount");
                        const auto* mount_owner_value =
                            decoder.member(*mount_value, "owner", mount_pointer);
                        auto mount_owner =
                            mount_owner_value
                                ? decoder.string(*mount_owner_value,
                                                 pointer_child(mount_pointer, "owner"))
                                : std::nullopt;
                        if (mount_owner == "continuous") {
                            if (decoder.object(*mount_value, mount_pointer, {"owner", "stage"})) {
                                if (const auto* stage_value =
                                        decoder.member(*mount_value, "stage", mount_pointer)) {
                                    if (auto stage_id = decode_reference<StageId>(
                                            decoder, *stage_value,
                                            pointer_child(mount_pointer, "stage"), "stage"))
                                        mount = SetLayoutFeedContinuousMount{std::move(*stage_id)};
                                }
                            }
                        } else if (mount_owner) {
                            if (decoder.object(*mount_value, mount_pointer, {"owner", "slotId"})) {
                                auto slot_owner = decode_scene_presentation_owner(
                                    decoder, *mount_owner_value,
                                    pointer_child(mount_pointer, "owner"));
                                const auto* slot_id_value =
                                    decoder.member(*mount_value, "slotId", mount_pointer);
                                auto slot_id = slot_id_value
                                                   ? decoder.id<StageMountSlotId>(
                                                         *slot_id_value,
                                                         pointer_child(mount_pointer, "slotId"))
                                                   : std::nullopt;
                                if (slot_owner && slot_id)
                                    mount =
                                        SetLayoutFeedMountSlot{*slot_owner, std::move(*slot_id)};
                            }
                        }
                    }
                    if (!port || port->empty() || !mount || !surface) {
                        feeds_ok = false;
                        continue;
                    }
                    if (std::ranges::any_of(feeds, [&](const SetLayoutFeedBinding& existing) {
                            return existing.port == *port;
                        })) {
                        decoder.error(k_code_duplicate,
                                      "SetLayout binds feed port '" + *port + "' more than once.",
                                      pointer_child(entry_pointer, "port"));
                        feeds_ok = false;
                        continue;
                    }
                    feeds.push_back(SetLayoutFeedBinding{std::move(*port), std::move(*mount),
                                                         std::move(*surface)});
                }
            }
        }
        if (action && *action == LayoutAction::Hide && !feeds.empty()) {
            decoder.error(k_code_variant, "Hide Layout changes cannot bind camera feeds.",
                          pointer_child(pointer, "feeds"));
            feeds_ok = false;
        }
        if (slot && *slot == LayoutSlot::Overlay && !feeds.empty()) {
            decoder.error(k_code_variant, "WorldOverlay Layout slot cannot bind camera feeds.",
                          pointer_child(pointer, "feeds"));
            feeds_ok = false;
        }
        return action && duration && feeds_ok && layout_ok && modal && owner &&
                       scale_overrides_ok && skippable && slot && transition && waits
                   ? std::optional<SceneInstruction>(SetLayoutInstruction{
                         std::move(*id), std::move(condition), *owner, *action, std::move(layout),
                         std::move(scale_overrides), *slot, *transition, *duration, std::move(wait),
                         *skippable, *modal, std::move(feeds)})
                   : std::nullopt;
    }
    if (*kind == "material-parameter") {
        SCENE_FIELDS("clock", "durationMs", "easing", "material", "owner", "parameter", "skippable",
                     "target", "transition", "value", "waitForCompletion");
        const auto* target_value = decoder.member(value, "target", pointer);
        const auto* material_value = decoder.member(value, "material", pointer);
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* parameter_value = decoder.member(value, "parameter", pointer);
        const auto* parameter_payload = decoder.member(value, "value", pointer);
        const auto* transition_value = decoder.member(value, "transition", pointer);
        const auto* duration_value = decoder.member(value, "durationMs", pointer);
        const auto* easing_value = decoder.member(value, "easing", pointer);
        const auto* clock_value = decoder.member(value, "clock", pointer);
        const auto* wait_value = decoder.member(value, "waitForCompletion", pointer);
        const auto* skippable_value = decoder.member(value, "skippable", pointer);

        std::optional<MaterialOccurrenceInstructionTarget> target;
        if (target_value && target_value->is_object()) {
            const auto target_pointer = pointer_child(pointer, "target");
            const auto* target_kind_value = decoder.member(*target_value, "kind", target_pointer);
            auto target_kind =
                target_kind_value
                    ? decoder.string(*target_kind_value, pointer_child(target_pointer, "kind"))
                    : std::nullopt;
            if (target_kind && *target_kind == "background" &&
                decoder.object(*target_value, target_pointer, {"kind"})) {
                target = BackgroundMaterialInstructionTarget{};
            } else if (target_kind && *target_kind == "actor" &&
                       decoder.object(*target_value, target_pointer,
                                      {"kind", "layerId", "slotId"})) {
                const auto* slot_value = decoder.member(*target_value, "slotId", target_pointer);
                const auto* layer_value = decoder.member(*target_value, "layerId", target_pointer);
                auto slot = slot_value ? decoder.id<ActorSlotId>(
                                             *slot_value, pointer_child(target_pointer, "slotId"))
                                       : std::nullopt;
                auto layer = layer_value
                                 ? decoder.id<CharacterPresentationLayerId>(
                                       *layer_value, pointer_child(target_pointer, "layerId"))
                                 : std::nullopt;
                if (slot && layer)
                    target = ActorMaterialInstructionTarget{std::move(*slot), std::move(*layer)};
            } else if (target_kind && *target_kind == "layout" &&
                       decoder.object(*target_value, target_pointer, {"kind", "slot"})) {
                const auto* slot_value = decoder.member(*target_value, "slot", target_pointer);
                auto slot = slot_value ? decoder.enumeration<LayoutSlot>(
                                             *slot_value, pointer_child(target_pointer, "slot"),
                                             {{"hud", LayoutSlot::Hud},
                                              {"dialogue-box", LayoutSlot::DialogueBox},
                                              {"overlay", LayoutSlot::Overlay},
                                              {"custom", LayoutSlot::Custom}})
                                       : std::nullopt;
                if (slot)
                    target = LayoutMaterialInstructionTarget{*slot};
            } else if (target_kind && *target_kind == "postprocess" &&
                       decoder.object(*target_value, target_pointer, {"instanceId", "kind"})) {
                const auto* instance_value =
                    decoder.member(*target_value, "instanceId", target_pointer);
                auto instance = instance_value ? decoder.id<PostprocessEffectInstanceId>(
                                                     *instance_value,
                                                     pointer_child(target_pointer, "instanceId"))
                                               : std::nullopt;
                if (instance)
                    target = PostprocessMaterialInstructionTarget{std::move(*instance)};
            } else if (target_kind) {
                decoder.error(k_code_variant, "Unknown Material occurrence target.",
                              pointer_child(target_pointer, "kind"));
            }
        } else if (target_value) {
            decoder.error(k_code_type, "Expected a Material occurrence target object.",
                          pointer_child(pointer, "target"));
        }
        auto material =
            material_value
                ? decode_reference<MaterialId>(decoder, *material_value,
                                               pointer_child(pointer, "material"), "material")
                : std::nullopt;
        auto owner = owner_value ? decode_scene_presentation_owner(decoder, *owner_value,
                                                                   pointer_child(pointer, "owner"))
                                 : std::nullopt;
        auto parameter = parameter_value
                             ? decoder.string(*parameter_value, pointer_child(pointer, "parameter"))
                             : std::nullopt;
        auto parameter_data = parameter_payload
                                  ? decode_material_parameter_value(decoder, *parameter_payload,
                                                                    pointer_child(pointer, "value"))
                                  : std::nullopt;
        auto transition = transition_value
                              ? decoder.enumeration<MaterialParameterTransition>(
                                    *transition_value, pointer_child(pointer, "transition"),
                                    {{"none", MaterialParameterTransition::None},
                                     {"tween", MaterialParameterTransition::Tween}})
                              : std::nullopt;
        auto duration = duration_value ? decoder.unsigned_integer<std::uint64_t>(
                                             *duration_value, pointer_child(pointer, "durationMs"))
                                       : std::nullopt;
        auto easing = easing_value ? decoder.enumeration<MaterialEasing>(
                                         *easing_value, pointer_child(pointer, "easing"),
                                         {{"linear", MaterialEasing::Linear},
                                          {"ease-in", MaterialEasing::EaseIn},
                                          {"ease-out", MaterialEasing::EaseOut},
                                          {"ease-in-out", MaterialEasing::EaseInOut}})
                                   : std::nullopt;
        auto clock = clock_value
                         ? decoder.enumeration<MaterialClock>(
                               *clock_value, pointer_child(pointer, "clock"),
                               {{"gameplay", MaterialClock::Gameplay},
                                {"unscaled-presentation", MaterialClock::UnscaledPresentation}})
                         : std::nullopt;
        auto waits = wait_value
                         ? decoder.boolean(*wait_value, pointer_child(pointer, "waitForCompletion"))
                         : std::nullopt;
        auto skippable =
            skippable_value ? decoder.boolean(*skippable_value, pointer_child(pointer, "skippable"))
                            : std::nullopt;
        if (transition && duration && waits) {
            if (*transition == MaterialParameterTransition::None && (*duration != 0 || *waits)) {
                decoder.error(
                    k_code_variant,
                    "Immediate Material Parameter assignments require zero duration and no wait.",
                    pointer_child(pointer, "transition"));
                duration.reset();
            } else if (*transition == MaterialParameterTransition::Tween && *duration == 0) {
                decoder.error(k_code_number,
                              "Material Parameter transitions require a positive duration.",
                              pointer_child(pointer, "durationMs"));
                duration.reset();
            }
        }
        PresentationInstructionWait wait =
            waits && *waits ? PresentationInstructionWait{PresentationCompletionWait{}}
                            : PresentationInstructionWait{ImmediateWait{}};
        return target && material && owner && parameter && !parameter->empty() && parameter_data &&
                       transition && duration && easing && clock && waits && skippable
                   ? std::optional<SceneInstruction>(MaterialParameterInstruction{
                         std::move(*id), std::move(condition), *owner, std::move(*target),
                         std::move(*material), std::move(*parameter), std::move(*parameter_data),
                         *transition, *duration, *easing, *clock, std::move(wait), *skippable})
                   : std::nullopt;
    }
    if (*kind == "postprocess-effect") {
        SCENE_FIELDS("action", "clock", "instanceId", "material", "materialParameters",
                     "materialTextures", "order", "owner", "scope");
        const auto* action_value = decoder.member(value, "action", pointer);
        const auto* instance_value = decoder.member(value, "instanceId", pointer);
        const auto* material_value = decoder.member(value, "material", pointer);
        const auto* material_parameters_value = json_access::member(value, "materialParameters");
        const auto* material_textures_value = json_access::member(value, "materialTextures");
        const auto* scope_value = decoder.member(value, "scope", pointer);
        const auto* order_value = decoder.member(value, "order", pointer);
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* clock_value = decoder.member(value, "clock", pointer);
        auto action = action_value ? decoder.enumeration<PostprocessEffectAction>(
                                         *action_value, pointer_child(pointer, "action"),
                                         {{"upsert", PostprocessEffectAction::Upsert},
                                          {"remove", PostprocessEffectAction::Remove}})
                                   : std::nullopt;
        auto instance = instance_value ? decoder.id<PostprocessEffectInstanceId>(
                                             *instance_value, pointer_child(pointer, "instanceId"))
                                       : std::nullopt;
        std::optional<MaterialId> material;
        std::vector<MaterialApplicationParameterOverride> material_parameters;
        std::vector<MaterialApplicationTextureOverride> material_textures;
        bool material_ok = material_value != nullptr;
        if (material_value && !material_value->is_null()) {
            auto application = jsoncons::json::object({
                {"material", *material_value},
                {"parameters",
                 material_parameters_value ? *material_parameters_value : jsoncons::json::array()},
                {"textures",
                 material_textures_value ? *material_textures_value : jsoncons::json::array()},
            });
            auto decoded = decode_material_application(decoder, application, pointer);
            material_ok = decoded.has_value();
            if (decoded) {
                material = std::move(decoded->material);
                material_parameters = std::move(decoded->parameters);
                material_textures = std::move(decoded->textures);
            }
        } else if ((material_parameters_value && !material_parameters_value->empty()) ||
                   (material_textures_value && !material_textures_value->empty())) {
            decoder.error(k_code_variant,
                          "Postprocess Material Application overrides require a selected Material.",
                          std::string(pointer));
            material_ok = false;
        }
        auto scope = scope_value
                         ? decoder.enumeration<MaterialPostprocessScope>(
                               *scope_value, pointer_child(pointer, "scope"),
                               {{"world", MaterialPostprocessScope::World},
                                {"full-game-viewport", MaterialPostprocessScope::FullGameViewport}})
                         : std::nullopt;
        std::optional<std::int32_t> order;
        if (order_value) {
            const auto wide = json_access::get<std::int64_t>(*order_value);
            if (!wide) {
                if (order_value->is_int64() || order_value->is_uint64())
                    decoder.error(k_code_number, "Postprocess order exceeds the supported range.",
                                  pointer_child(pointer, "order"));
                else
                    decoder.error(k_code_number, "Postprocess order must be an integer.",
                                  pointer_child(pointer, "order"));
            } else if (*wide < std::numeric_limits<std::int32_t>::min() ||
                       *wide > std::numeric_limits<std::int32_t>::max()) {
                decoder.error(k_code_number, "Postprocess order exceeds the supported range.",
                              pointer_child(pointer, "order"));
            } else {
                order = static_cast<std::int32_t>(*wide);
            }
        }
        auto clock = clock_value
                         ? decoder.enumeration<MaterialClock>(
                               *clock_value, pointer_child(pointer, "clock"),
                               {{"gameplay", MaterialClock::Gameplay},
                                {"unscaled-presentation", MaterialClock::UnscaledPresentation}})
                         : std::nullopt;
        auto owner = owner_value ? decode_scene_presentation_owner(decoder, *owner_value,
                                                                   pointer_child(pointer, "owner"))
                                 : std::nullopt;
        if (action && material_ok && owner &&
            ((*action == PostprocessEffectAction::Remove) != !material.has_value())) {
            decoder.error(
                k_code_variant,
                "Removing a Postprocess Effect requires no Material; upsert requires one.",
                pointer_child(pointer, "material"));
            material_ok = false;
        }
        if (action && *action == PostprocessEffectAction::Remove &&
            (!material_parameters.empty() || !material_textures.empty())) {
            decoder.error(k_code_variant,
                          "Removing a Postprocess Effect cannot configure a Material Application.",
                          std::string(pointer));
            material_ok = false;
        }
        return action && instance && material_ok && owner && scope && order && clock
                   ? std::optional<SceneInstruction>(PostprocessEffectInstruction{
                         std::move(*id), std::move(condition), *owner, *action,
                         std::move(*instance), std::move(material), *scope, *order, *clock,
                         std::move(material_parameters), std::move(material_textures)})
                   : std::nullopt;
    }
    if (*kind == "stage-playback") {
        if (!SCENE_FIELDS("owner", "target", "command", "wait"))
            return std::nullopt;
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* cmd = decoder.member(value, "command", pointer);
        if (!owner_value || !cmd)
            return std::nullopt;
        auto owner =
            decode_scene_presentation_owner(decoder, *owner_value, pointer_child(pointer, "owner"));
        auto target = decode_playback_target(decoder, value, pointer);
        auto control = decode_stage_control(decoder, *cmd, pointer_child(pointer, "command"));
        std::optional<PlaybackWaitSpec> wait;
        if (value.contains("wait")) {
            const auto* wait_field = decoder.member(value, "wait", pointer);
            if (wait_field && !wait_field->is_null()) {
                wait = decode_playback_wait(decoder, *wait_field, pointer_child(pointer, "wait"));
                if (!wait)
                    return std::nullopt;
            }
        }
        if (!owner || !target || !control)
            return std::nullopt;
        return StagePlaybackInstruction{std::move(*id),     std::move(condition), *owner,
                                        std::move(*target), std::move(*control),  std::move(wait)};
    }
    if (*kind == "video-playback") {
        if (!SCENE_FIELDS("eventId", "command", "wait"))
            return std::nullopt;
        const auto* event_value = decoder.member(value, "eventId", pointer);
        const auto* cmd = decoder.member(value, "command", pointer);
        if (!event_value || !cmd)
            return std::nullopt;
        auto event = decoder.id<SceneStepId>(*event_value, pointer_child(pointer, "eventId"));
        auto control =
            decode_video_playback_control(decoder, *cmd, pointer_child(pointer, "command"));
        std::optional<PlaybackWaitSpec> wait;
        if (value.contains("wait")) {
            const auto* wait_field = decoder.member(value, "wait", pointer);
            if (wait_field && !wait_field->is_null()) {
                wait = decode_playback_wait(decoder, *wait_field, pointer_child(pointer, "wait"));
                if (!wait)
                    return std::nullopt;
            }
        }
        if (!event || !control)
            return std::nullopt;
        return VideoPlaybackInstruction{std::move(*id), std::move(condition), std::move(*event),
                                        std::move(*control), std::move(wait)};
    }
    if (*kind == "model-playback") {
        SCENE_FIELDS("owner", "target", "action", "clip", "loopMode", "clock", "rate", "paused",
                     "replace", "seconds", "node", "transform", "additive", "layer", "mode",
                     "weight", "mask", "morphTarget", "morphWeight", "visible", "fadeMs",
                     "clipAsset", "gaze", "ik", "expression", "expressionWeight");
        auto cmd = decode_model_playback_command(decoder, value, pointer);
        if (!cmd)
            return std::nullopt;
        return SceneInstruction{
            ModelPlaybackInstruction{std::move(*id), std::move(condition), std::move(*cmd)}};
    }
    const bool stage_impulse = *kind == "inject-stage-impulse";
    const bool particle_emitting = *kind == "set-particle-emitting";
    const bool particle_burst = *kind == "trigger-particle-burst";
    const bool stage_parameters = *kind == "set-stage-parameters";
    const bool stage_audio_playing = *kind == "set-stage-audio-playing";
    const bool stage_audio_trigger = *kind == "trigger-stage-audio";
    const bool stage_audio =
        stage_audio_playing || stage_audio_trigger || *kind == "set-stage-audio-loop-range";
    if (*kind == "set-stage-light" || stage_parameters || stage_audio || stage_impulse ||
        particle_emitting || particle_burst) {
        if (stage_impulse) {
            SCENE_FIELDS("owner", "target", "impulse");
        } else if (particle_emitting) {
            SCENE_FIELDS("owner", "target", "emitting");
        } else if (particle_burst) {
            SCENE_FIELDS("owner", "target", "count");
        } else if (stage_audio_playing) {
            SCENE_FIELDS("owner", "target", "playing");
        } else if (stage_audio_trigger) {
            SCENE_FIELDS("owner", "target");
        } else if (stage_audio) {
            SCENE_FIELDS("owner", "target", "loopRange");
        } else {
            SCENE_FIELDS("owner", "target", "patch");
        }
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* target = decoder.member(value, "target", pointer);
        const char* const patch_name = stage_impulse         ? "impulse"
                                       : particle_emitting   ? "emitting"
                                       : particle_burst      ? "count"
                                       : stage_audio_playing ? "playing"
                                       : stage_audio         ? "loopRange"
                                                             : "patch";
        const auto* patch =
            stage_audio_trigger ? target : decoder.member(value, patch_name, pointer);
        auto owner = owner_value ? decode_scene_presentation_owner(decoder, *owner_value,
                                                                   pointer_child(pointer, "owner"))
                                 : std::nullopt;
        const auto target_path = pointer_child(pointer, "target");
        const auto patch_path = pointer_child(pointer, patch_name);
        if (!owner || !target || !patch ||
            !decoder.object(*target, target_path, {"slotId", "address"}) ||
            (!stage_parameters && !stage_audio && !stage_impulse && !particle_emitting &&
             !particle_burst &&
             !decoder.object(*patch, patch_path,
                             {"enabled", "color", "groundColor", "intensity", "range",
                              "innerConeAngleDeg", "outerConeAngleDeg"})))
            return std::nullopt;
        const auto* slot_value = decoder.member(*target, "slotId", target_path);
        const auto* address_value = decoder.member(*target, "address", target_path);
        auto slot = slot_value ? decoder.id<StageMountSlotId>(*slot_value,
                                                              pointer_child(target_path, "slotId"))
                               : std::nullopt;
        const auto address_path = pointer_child(target_path, "address");
        if (!slot || !address_value ||
            !decoder.object(*address_value, address_path, {"compositionInstances", "terminal"}))
            return std::nullopt;
        const auto path = [&](const jsoncons::json& item, const std::string& p) {
            return decoder.array<StageNodeId>(item, p, [&](const auto& segment, const auto& sp) {
                return decoder.id<StageNodeId>(segment, sp);
            });
        };
        const auto* instances =
            decoder.member(*address_value, "compositionInstances", address_path);
        const auto* terminal = decoder.member(*address_value, "terminal", address_path);
        if (!instances || !terminal)
            return std::nullopt;
        auto instance_paths = decoder.array<StageNodePath>(
            *instances, pointer_child(address_path, "compositionInstances"), path);
        auto terminal_path = path(*terminal, pointer_child(address_path, "terminal"));
        if (!instance_paths || !terminal_path)
            return std::nullopt;
        StageNodeAddress address{std::move(*instance_paths), std::move(*terminal_path)};
        if (!valid_stage_node_address(address)) {
            decoder.error(k_code_type, "Invalid Stage Node target address.", address_path);
            return std::nullopt;
        }
        if (stage_impulse) {
            const auto* impulse_kind = decoder.member(*patch, "kind", patch_path);
            const auto name = impulse_kind
                                  ? decoder.string(*impulse_kind, pointer_child(patch_path, "kind"))
                                  : std::nullopt;
            if (name == "simulation" && decoder.object(*patch, patch_path,
                                                       {"kind", "u", "v", "radius", "strength",
                                                        "dirX", "dirY", "dirZ", "flags"})) {
                const auto component = [&](std::string_view key, bool required) {
                    const auto* item = required ? decoder.member(*patch, key, patch_path)
                                                : json_access::member(*patch, key);
                    return item ? static_cast<float>(
                                      decoder.finite_number(*item, pointer_child(patch_path, key))
                                          .value_or(0))
                                : 0.f;
                };
                const SpatialImpulse impulse{{component("u", true), component("v", true),
                                              component("radius", true),
                                              component("strength", true)},
                                             {component("dirX", false), component("dirY", false),
                                              component("dirZ", false), component("flags", false)}};
                if (valid_spatial_impulse(impulse))
                    return SceneInstruction{
                        InjectStageImpulseInstruction{std::move(*id),
                                                      std::move(condition),
                                                      *owner,
                                                      {*slot, std::move(address)},
                                                      impulse}};
            } else if (name == "spring" &&
                       decoder.object(*patch, patch_path,
                                      {"kind", "channel", "velocity", "driverIndex"})) {
                const auto* channel = decoder.member(*patch, "channel", patch_path);
                const auto* velocity = decoder.member(*patch, "velocity", patch_path);
                const auto channel_path = pointer_child(patch_path, "channel");
                const auto velocity_path = pointer_child(patch_path, "velocity");
                if (!channel || !velocity ||
                    !decoder.object(*channel, channel_path, {"property", "parameter"}))
                    return std::nullopt;
                const auto* property_value = decoder.member(*channel, "property", channel_path);
                const auto property_name =
                    property_value
                        ? decoder.string(*property_value, pointer_child(channel_path, "property"))
                        : std::nullopt;
                const auto property =
                    property_name ? reactive_property(*property_name) : std::nullopt;
                if (!property) {
                    decoder.error(k_code_variant, "Unknown ReactiveSpring property.", channel_path);
                    return std::nullopt;
                }
                std::string parameter;
                if (const auto* parameter_value = json_access::member(*channel, "parameter")) {
                    auto parsed =
                        decoder.string(*parameter_value, pointer_child(channel_path, "parameter"));
                    if (!parsed)
                        return std::nullopt;
                    parameter = *parsed;
                }
                ReactiveValue amount;
                if (velocity->is_array() && (velocity->size() == 2 || velocity->size() == 3)) {
                    std::array<float, 3> values{};
                    for (std::size_t i = 0; i < velocity->size(); ++i) {
                        const auto entry =
                            decoder.finite_number((*velocity)[i], pointer_index(velocity_path, i));
                        if (!entry)
                            return std::nullopt;
                        values[i] = static_cast<float>(*entry);
                    }
                    amount = velocity->size() == 2
                                 ? ReactiveValue{Vec2{values[0], values[1]}}
                                 : ReactiveValue{Vec3{values[0], values[1], values[2]}};
                } else {
                    auto scalar = decoder.finite_number(*velocity, velocity_path);
                    if (!scalar)
                        return std::nullopt;
                    amount = *scalar;
                }
                std::optional<std::size_t> driver_index;
                if (const auto* index = json_access::member(*patch, "driverIndex")) {
                    const auto parsed = decoder.unsigned_integer<std::uint32_t>(
                        *index, pointer_child(patch_path, "driverIndex"));
                    if (!parsed || *parsed < 1 || *parsed > 64)
                        return std::nullopt;
                    driver_index = *parsed - 1;
                }
                ReactiveSpringKick kick{*property, std::move(parameter), amount, driver_index};
                if (valid_spring_kick(kick))
                    return SceneInstruction{
                        InjectStageImpulseInstruction{std::move(*id),
                                                      std::move(condition),
                                                      *owner,
                                                      {*slot, std::move(address)},
                                                      std::move(kick)}};
            }
            decoder.error(k_code_variant, "Invalid Stage impulse.", patch_path);
            return std::nullopt;
        }
        if (particle_emitting) {
            std::optional<bool> emitting;
            if (!patch->is_null() && !(emitting = decoder.boolean(*patch, patch_path)))
                return std::nullopt;
            return SceneInstruction{SetParticleEmittingInstruction{std::move(*id),
                                                                   std::move(condition),
                                                                   *owner,
                                                                   {*slot, std::move(address)},
                                                                   emitting}};
        }
        if (particle_burst) {
            const auto count = decoder.unsigned_integer<std::uint32_t>(*patch, patch_path);
            if (!count || *count < 1 || *count > max_particle_count) {
                decoder.error(k_code_number,
                              "Particle burst count must be an integer in [1, maxParticles].",
                              patch_path);
                return std::nullopt;
            }
            return SceneInstruction{TriggerParticleBurstInstruction{
                std::move(*id), std::move(condition), *owner, {*slot, std::move(address)}, *count}};
        }
        if (stage_audio) {
            StageAudioWrite write;
            if (stage_audio_trigger) {
                write = StageAudioTrigger{};
            } else if (stage_audio_playing) {
                StageAudioPlayingWrite playing;
                if (!patch->is_null() && !(playing.value = decoder.boolean(*patch, patch_path)))
                    return std::nullopt;
                write = playing;
            } else {
                StageAudioLoopRangeWrite range;
                if (!patch->is_null() && !(range.value = decode_audio_loop_override(
                                               decoder, *patch, patch_path, k_code_type, false)))
                    return std::nullopt;
                write = range;
            }
            return SceneInstruction{SetStageAudioInstruction{
                std::move(*id), std::move(condition), *owner, {*slot, std::move(address)}, write}};
        }
        if (stage_parameters) {
            if (!patch->is_object()) {
                decoder.error(k_code_type, "Expected an object of Stage parameters.", patch_path);
                return std::nullopt;
            }
            StageParameterOverride values;
            for (const auto& item : patch->object_range()) {
                const std::string name(item.key());
                const auto p = pointer_child(patch_path, name);
                std::optional<StageParameterValue> parsed;
                if (item.value().is_array() && item.value().size() == 2) {
                    const auto x = decoder.finite_number(item.value()[0], p);
                    const auto y = decoder.finite_number(item.value()[1], p);
                    if (x && y)
                        parsed = std::array<double, 2>{*x, *y};
                } else if (item.value().is_array() && item.value().size() == 3) {
                    const auto r = decoder.finite_number(item.value()[0], p);
                    const auto g = decoder.finite_number(item.value()[1], p);
                    const auto b = decoder.finite_number(item.value()[2], p);
                    if (r && g && b)
                        parsed = StageRgb{*r, *g, *b};
                } else if (const auto number = decoder.finite_number(item.value(), p))
                    parsed = *number;
                if (!parsed || !valid_stage_parameter(
                                   name, *parsed, stage_node_registry::ParameterWriter::scene)) {
                    decoder.error(k_code_type,
                                  "Unknown Stage parameter or value outside its domain.", p);
                    return std::nullopt;
                }
                values.emplace(name, *parsed);
            }
            return SceneInstruction{SetStageParametersInstruction{std::move(*id),
                                                                  std::move(condition),
                                                                  *owner,
                                                                  {*slot, std::move(address)},
                                                                  std::move(values)}};
        }
        LightOverride fields;
        const auto color = [&](const char* name, std::optional<Color>& output) {
            const auto* it = json_access::member(*patch, name);
            if (!it)
                return true;
            const auto p = pointer_child(patch_path, name);
            const auto text = decoder.string(*it, p);
            if (text)
                output = parse_light_color(*text);
            if (!output)
                decoder.error(k_code_type, "Expected hexadecimal RGB or RGBA color.", p);
            return output.has_value();
        };
        const auto number = [&](const char* name, std::optional<float>& output) {
            const auto* it = json_access::member(*patch, name);
            if (!it)
                return true;
            const auto p = pointer_child(patch_path, name);
            auto n = decoder.finite_number(*it, p);
            if (!n || std::abs(*n) > std::numeric_limits<float>::max()) {
                decoder.error(k_code_number, "Light field must fit a finite float.", p);
                return false;
            }
            output = static_cast<float>(*n);
            return true;
        };
        if (const auto* it = json_access::member(*patch, "enabled")) {
            fields.enabled = decoder.boolean(*it, pointer_child(patch_path, "enabled"));
            if (!fields.enabled)
                return std::nullopt;
        }
        if (!color("color", fields.color) || !color("groundColor", fields.ground_color) ||
            !number("intensity", fields.intensity) || !number("range", fields.range) ||
            !number("innerConeAngleDeg", fields.inner_cone_angle_deg) ||
            !number("outerConeAngleDeg", fields.outer_cone_angle_deg) ||
            !valid_light_override(fields)) {
            decoder.error(k_code_type, "Invalid Light patch.", patch_path);
            return std::nullopt;
        }
        return SceneInstruction{SetStageLightInstruction{
            std::move(*id), std::move(condition), *owner, {*slot, std::move(address)}, fields}};
    }
    if (*kind == "set-composition-inputs") {
        SCENE_FIELDS("await", "clear", "clock", "durationMs", "easing", "owner", "resetAll", "set",
                     "skippable", "target");
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* target_value = decoder.member(value, "target", pointer);
        const auto* set_value = decoder.member(value, "set", pointer);
        const auto* clear_value = decoder.member(value, "clear", pointer);
        const auto* reset_value = decoder.member(value, "resetAll", pointer);
        auto owner = owner_value ? decode_scene_presentation_owner(decoder, *owner_value,
                                                                   pointer_child(pointer, "owner"))
                                 : std::nullopt;
        const auto target_path = pointer_child(pointer, "target");
        if (!target_value || !decoder.object(*target_value, target_path, {"slotId", "address"}))
            return std::nullopt;
        const auto* slot_value = decoder.member(*target_value, "slotId", target_path);
        const auto* address_value = decoder.member(*target_value, "address", target_path);
        auto slot = slot_value ? decoder.id<StageMountSlotId>(*slot_value,
                                                              pointer_child(target_path, "slotId"))
                               : std::nullopt;
        const auto address_path = pointer_child(target_path, "address");
        if (!address_value ||
            !decoder.object(*address_value, address_path, {"compositionInstances", "terminal"}))
            return std::nullopt;
        const auto* instances =
            decoder.member(*address_value, "compositionInstances", address_path);
        const auto* terminal = decoder.member(*address_value, "terminal", address_path);
        if (!instances || !instances->is_array() || !instances->empty() || !terminal ||
            !terminal->is_array() || terminal->empty() || terminal->size() > max_stage_node_depth) {
            decoder.error(k_code_type,
                          "Composition input cues require a public Stage mount address.",
                          address_path);
            return std::nullopt;
        }
        auto path =
            decoder.array<StageNodeId>(*terminal, pointer_child(address_path, "terminal"),
                                       [&](const auto& entry, const auto& entry_path) {
                                           return decoder.id<StageNodeId>(entry, entry_path);
                                       });
        auto clear =
            clear_value
                ? decoder.array<std::string>(*clear_value, pointer_child(pointer, "clear"),
                                             [&](const auto& entry, const auto& entry_path) {
                                                 return decoder.string(entry, entry_path);
                                             })
                : std::nullopt;
        auto reset = reset_value ? decoder.boolean(*reset_value, pointer_child(pointer, "resetAll"))
                                 : std::nullopt;
        if (!set_value || !set_value->is_object()) {
            decoder.error(k_code_type, "Expected a Composition input map.",
                          pointer_child(pointer, "set"));
            return std::nullopt;
        }
        CompositionInputs set;
        for (const auto& entry : set_value->object_range()) {
            const auto name = std::string(entry.key());
            const auto& input = entry.value();
            auto decoded = decode_composition_value(
                decoder, input, pointer_child(pointer_child(pointer, "set"), name));
            if (!decoded)
                return std::nullopt;
            set.emplace(name, std::move(*decoded));
        }
        const auto timing = decode_stage_ease_timing(decoder, value, pointer);
        if (!owner || !slot || !path || !clear || !reset || !timing)
            return std::nullopt;
        return SceneInstruction{SetCompositionInputsInstruction{std::move(*id),
                                                                std::move(condition),
                                                                *owner,
                                                                {*slot, {{}, std::move(*path)}},
                                                                std::move(set),
                                                                std::move(*clear),
                                                                *reset,
                                                                timing->duration_ms,
                                                                timing->easing,
                                                                timing->clock,
                                                                timing->skippable,
                                                                timing->wait}};
    }
    if (*kind == "set-stage-transform" || *kind == "set-camera-lens") {
        auto command = decode_stage_transform_command(decoder, value, pointer, *kind, "condition");
        if (!command)
            return std::nullopt;
        return SceneInstruction{SetStageTransformInstruction{std::move(*id), std::move(condition),
                                                             std::move(*command)}};
    }
    if (*kind == "set-stage-camera") {
        auto command = decode_stage_camera_command(decoder, value, pointer, "condition");
        if (!command)
            return std::nullopt;
        return SceneInstruction{
            SetStageCameraInstruction{std::move(*id), std::move(condition), std::move(*command)}};
    }
    if (*kind == "stage-motion") {
        const auto* mode_value = decoder.member(value, "mode", pointer);
        auto mode =
            mode_value
                ? decoder.enumeration<StageMotionMode>(
                      *mode_value, pointer_child(pointer, "mode"),
                      {{"ambient", StageMotionMode::Ambient}, {"once", StageMotionMode::Once}})
                : std::nullopt;
        if (!mode)
            return std::nullopt;
        if (*mode == StageMotionMode::Ambient) {
            SCENE_FIELDS("action", "enabled", "entry", "mode", "owner", "playbackRate", "target",
                         "track");
        } else {
            SCENE_FIELDS("await", "clock", "mode", "owner", "persistence", "playbackRate",
                         "skippable", "target", "track");
        }
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* target_value = decoder.member(value, "target", pointer);
        const auto* track_value = decoder.member(value, "track", pointer);
        const auto* rate_value = decoder.member(value, "playbackRate", pointer);
        auto owner = owner_value ? decode_scene_presentation_owner(decoder, *owner_value,
                                                                   pointer_child(pointer, "owner"))
                                 : std::nullopt;
        const auto decode_node_path = [&](const jsoncons::json& item,
                                          const std::string& path) -> std::optional<StageNodePath> {
            if (!item.is_array() || item.empty() || item.size() > max_stage_node_depth) {
                decoder.error(k_code_type, "Expected a nonempty bounded Stage Node path.", path);
                return std::nullopt;
            }
            return decoder.array<StageNodeId>(
                item, path, [&](const jsoncons::json& entry, const std::string& entry_path) {
                    return decoder.id<StageNodeId>(entry, entry_path);
                });
        };
        std::optional<StageMotionInstructionTarget> target;
        if (target_value && target_value->is_object()) {
            const auto target_pointer = pointer_child(pointer, "target");
            if (decoder.object(*target_value, target_pointer, {"address", "slotId"})) {
                const auto* slot_value = decoder.member(*target_value, "slotId", target_pointer);
                const auto* address_value =
                    decoder.member(*target_value, "address", target_pointer);
                auto slot = slot_value ? decoder.id<StageMountSlotId>(
                                             *slot_value, pointer_child(target_pointer, "slotId"))
                                       : std::nullopt;
                std::optional<StageNodeAddress> address;
                if (address_value && address_value->is_object()) {
                    const auto address_pointer = pointer_child(target_pointer, "address");
                    if (decoder.object(*address_value, address_pointer,
                                       {"compositionInstances", "terminal"})) {
                        const auto* instances_value =
                            decoder.member(*address_value, "compositionInstances", address_pointer);
                        const auto* terminal_value =
                            decoder.member(*address_value, "terminal", address_pointer);
                        if (instances_value && (!instances_value->is_array() ||
                                                instances_value->size() > max_composition_depth)) {
                            decoder.error(k_code_type,
                                          "Composition instance address exceeds its limit.",
                                          pointer_child(address_pointer, "compositionInstances"));
                        } else if (instances_value && terminal_value) {
                            auto instances = decoder.array<StageNodePath>(
                                *instances_value,
                                pointer_child(address_pointer, "compositionInstances"),
                                decode_node_path);
                            auto terminal = decode_node_path(
                                *terminal_value, pointer_child(address_pointer, "terminal"));
                            if (instances && terminal)
                                address =
                                    StageNodeAddress{std::move(*instances), std::move(*terminal)};
                        }
                    }
                } else if (address_value) {
                    decoder.error(k_code_type, "Expected a Stage Node address object.",
                                  pointer_child(target_pointer, "address"));
                }
                if (slot && address)
                    target = StageMotionInstructionTarget{std::move(*slot), std::move(*address)};
            }
        } else if (target_value) {
            decoder.error(k_code_type, "Expected a stage-motion target object.",
                          pointer_child(pointer, "target"));
        }
        auto playback_rate =
            rate_value ? decoder.finite_number(*rate_value, pointer_child(pointer, "playbackRate"))
                       : std::nullopt;
        if (playback_rate && (*playback_rate <= 0.0 || *playback_rate > 64.0)) {
            decoder.error(k_code_number, "stage-motion playbackRate must be in (0, 64].",
                          pointer_child(pointer, "playbackRate"));
            playback_rate.reset();
        }
        if (*mode == StageMotionMode::Ambient) {
            const auto* action_value = decoder.member(value, "action", pointer);
            const auto* enabled_value = decoder.member(value, "enabled", pointer);
            auto action = action_value ? decoder.enumeration<StageMotionAmbientAction>(
                                             *action_value, pointer_child(pointer, "action"),
                                             {{"set", StageMotionAmbientAction::Set},
                                              {"disable", StageMotionAmbientAction::Disable},
                                              {"clear", StageMotionAmbientAction::Clear}})
                                       : std::nullopt;
            auto enabled = enabled_value
                               ? decoder.boolean(*enabled_value, pointer_child(pointer, "enabled"))
                               : std::nullopt;
            std::optional<MotionTrackRef> track;
            bool track_ok = track_value != nullptr;
            if (track_value && !track_value->is_null()) {
                track =
                    decode_motion_track_ref(decoder, *track_value, pointer_child(pointer, "track"));
                track_ok = track.has_value();
            }
            if (action && track_ok) {
                if (*action == StageMotionAmbientAction::Set && !track) {
                    decoder.error(k_code_variant,
                                  "Ambient stage-motion set requires a Motion Track.",
                                  pointer_child(pointer, "track"));
                    track_ok = false;
                } else if (*action != StageMotionAmbientAction::Set && track) {
                    decoder.error(k_code_variant,
                                  "Ambient stage-motion disable/clear cannot specify a track.",
                                  pointer_child(pointer, "track"));
                    track_ok = false;
                }
            }
            const auto* entry_value = decoder.member(value, "entry", pointer);
            std::optional<AmbientMotionEntryId> entry;
            bool entry_ok = entry_value != nullptr;
            if (entry_value && !entry_value->is_null()) {
                entry =
                    decoder.id<AmbientMotionEntryId>(*entry_value, pointer_child(pointer, "entry"));
                entry_ok = entry.has_value();
            } else if (entry_value && action == StageMotionAmbientAction::Set) {
                decoder.error(k_code_variant,
                              "Ambient stage-motion set requires an Ambient Motion Entry ID.",
                              pointer_child(pointer, "entry"));
                entry_ok = false;
            }
            return owner && target && action && enabled && playback_rate && track_ok && entry_ok
                       ? std::optional<SceneInstruction>(StageMotionInstruction{
                             std::move(*id), std::move(condition), *owner, std::move(*target),
                             StageMotionMode::Ambient, *action, std::move(track), *enabled,
                             *playback_rate, StageMotionPersistence::Transient, ImmediateWait{},
                             true, LayoutClockDomain::Gameplay, std::move(entry)})
                       : std::nullopt;
        }
        const auto* persistence_value = decoder.member(value, "persistence", pointer);
        const auto* await_value = decoder.member(value, "await", pointer);
        const auto* skippable_value = decoder.member(value, "skippable", pointer);
        const auto* clock_value = decoder.member(value, "clock", pointer);
        auto track = track_value ? decode_motion_track_ref(decoder, *track_value,
                                                           pointer_child(pointer, "track"))
                                 : std::nullopt;
        auto persistence = persistence_value
                               ? decoder.enumeration<StageMotionPersistence>(
                                     *persistence_value, pointer_child(pointer, "persistence"),
                                     {{"commit", StageMotionPersistence::Commit},
                                      {"transient", StageMotionPersistence::Transient}})
                               : std::nullopt;
        auto await_flag = await_value
                              ? decoder.boolean(*await_value, pointer_child(pointer, "await"))
                              : std::nullopt;
        auto skippable =
            skippable_value ? decoder.boolean(*skippable_value, pointer_child(pointer, "skippable"))
                            : std::nullopt;
        auto clock = clock_value ? decoder.enumeration<LayoutClockDomain>(
                                       *clock_value, pointer_child(pointer, "clock"),
                                       {{"gameplay", LayoutClockDomain::Gameplay},
                                        {"unscaled", LayoutClockDomain::UnscaledPresentation}})
                                 : std::nullopt;
        PresentationInstructionWait wait = ImmediateWait{};
        if (await_flag && *await_flag)
            wait = PresentationCompletionWait{};
        return owner && target && track && persistence && await_flag && skippable && clock &&
                       playback_rate
                   ? std::optional<SceneInstruction>(StageMotionInstruction{
                         std::move(*id), std::move(condition), *owner, std::move(*target),
                         StageMotionMode::Once, StageMotionAmbientAction::Clear, std::move(track),
                         true, *playback_rate, *persistence, std::move(wait), *skippable, *clock})
                   : std::nullopt;
    }
    if (*kind == "play-video") {
        SCENE_FIELDS("allowPlayerControls", "audioAsset", "audioSource", "background",
                     "backgroundAudioMix", "fit", "muted", "order", "owner", "skipPolicy",
                     "targetRect", "video", "volume", "waitForCompletion");
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* video_value = decoder.member(value, "video", pointer);
        const auto* audio_source_value = decoder.member(value, "audioSource", pointer);
        const auto* audio_asset_value = json_access::member(value, "audioAsset");
        const auto* volume_value = decoder.member(value, "volume", pointer);
        const auto* muted_value = decoder.member(value, "muted", pointer);
        const auto* mix_value = decoder.member(value, "backgroundAudioMix", pointer);
        const auto* wait_value = decoder.member(value, "waitForCompletion", pointer);
        const auto* fit_value = decoder.member(value, "fit", pointer);
        const auto* rect_value = decoder.member(value, "targetRect", pointer);
        const auto* bg_value = decoder.member(value, "background", pointer);
        const auto* skip_value = decoder.member(value, "skipPolicy", pointer);
        const auto* controls_value = decoder.member(value, "allowPlayerControls", pointer);
        const auto* order_value = decoder.member(value, "order", pointer);
        auto owner = owner_value ? decode_scene_presentation_owner(decoder, *owner_value,
                                                                   pointer_child(pointer, "owner"))
                                 : std::nullopt;
        auto video = video_value
                         ? decode_reference<AssetId>(decoder, *video_value,
                                                     pointer_child(pointer, "video"), "asset")
                         : std::nullopt;
        auto audio_source = audio_source_value
                                ? decoder.enumeration<CinematicAudioSource>(
                                      *audio_source_value, pointer_child(pointer, "audioSource"),
                                      {{"embedded", CinematicAudioSource::Embedded},
                                       {"external", CinematicAudioSource::External}})
                                : std::nullopt;
        std::optional<AssetId> audio_asset;
        bool audio_asset_ok = true;
        if (audio_asset_value) {
            audio_asset = decode_reference<AssetId>(decoder, *audio_asset_value,
                                                    pointer_child(pointer, "audioAsset"), "asset");
            audio_asset_ok = audio_asset.has_value();
        }
        auto volume = volume_value
                          ? decoder.finite_number(*volume_value, pointer_child(pointer, "volume"))
                          : std::nullopt;
        if (volume && (*volume < 0.0 || *volume > 1.0)) {
            decoder.error(k_code_number, "Cinematic volume must be between zero and one.",
                          pointer_child(pointer, "volume"));
            volume.reset();
        }
        auto muted = muted_value ? decoder.boolean(*muted_value, pointer_child(pointer, "muted"))
                                 : std::nullopt;
        auto mix = mix_value ? decoder.enumeration<CinematicBackgroundAudioMix>(
                                   *mix_value, pointer_child(pointer, "backgroundAudioMix"),
                                   {{"pause", CinematicBackgroundAudioMix::Pause},
                                    {"duck", CinematicBackgroundAudioMix::Duck},
                                    {"continue", CinematicBackgroundAudioMix::Continue}})
                             : std::nullopt;
        auto wait_for_completion =
            wait_value ? decoder.boolean(*wait_value, pointer_child(pointer, "waitForCompletion"))
                       : std::nullopt;
        if (audio_source && audio_asset_ok) {
            if (*audio_source == CinematicAudioSource::External && !audio_asset) {
                decoder.error(k_code_variant, "External cinematic audio requires an Audio Asset.",
                              pointer_child(pointer, "audioAsset"));
                audio_asset_ok = false;
            } else if (*audio_source == CinematicAudioSource::Embedded && audio_asset) {
                decoder.error(k_code_variant,
                              "Embedded cinematic audio cannot configure an external Audio Asset.",
                              pointer_child(pointer, "audioAsset"));
                audio_asset_ok = false;
            }
        }
        auto fit =
            fit_value
                ? decoder.enumeration<CinematicFitMode>(*fit_value, pointer_child(pointer, "fit"),
                                                        {{"fit", CinematicFitMode::Fit},
                                                         {"fill", CinematicFitMode::Fill},
                                                         {"stretch", CinematicFitMode::Stretch}})
                : std::nullopt;
        std::optional<CinematicNormalizedRect> target_rect;
        bool target_rect_valid = rect_value != nullptr;
        if (rect_value && !rect_value->is_null()) {
            const auto rect_pointer = pointer_child(pointer, "targetRect");
            if (!decoder.object(*rect_value, rect_pointer, {"height", "width", "x", "y"})) {
                target_rect_valid = false;
            } else {
                const auto* x_v = decoder.member(*rect_value, "x", rect_pointer);
                const auto* y_v = decoder.member(*rect_value, "y", rect_pointer);
                const auto* w_v = decoder.member(*rect_value, "width", rect_pointer);
                const auto* h_v = decoder.member(*rect_value, "height", rect_pointer);
                auto x = x_v ? decoder.finite_number(*x_v, pointer_child(rect_pointer, "x"))
                             : std::nullopt;
                auto y = y_v ? decoder.finite_number(*y_v, pointer_child(rect_pointer, "y"))
                             : std::nullopt;
                auto w = w_v ? decoder.finite_number(*w_v, pointer_child(rect_pointer, "width"))
                             : std::nullopt;
                auto h = h_v ? decoder.finite_number(*h_v, pointer_child(rect_pointer, "height"))
                             : std::nullopt;
                if (x && y && w && h) {
                    CinematicNormalizedRect rect{static_cast<float>(*x), static_cast<float>(*y),
                                                 static_cast<float>(*w), static_cast<float>(*h)};
                    if (valid_cinematic_target_rect(rect)) {
                        target_rect = rect;
                    } else {
                        decoder.error(k_code_number,
                                      "Play Video targetRect must lie within normalized [0, 1] "
                                      "screen bounds with positive width and height.",
                                      rect_pointer);
                        target_rect_valid = false;
                    }
                } else {
                    target_rect_valid = false;
                }
            }
        }
        std::optional<CinematicRgbaColor> background;
        bool background_valid = bg_value != nullptr;
        if (bg_value && !bg_value->is_null()) {
            const auto bg_pointer = pointer_child(pointer, "background");
            auto text = decoder.string(*bg_value, bg_pointer);
            if (!text) {
                background_valid = false;
            } else if (auto parsed = parse_cinematic_color(*text)) {
                background = *parsed;
            } else {
                decoder.error(k_code_type,
                              "Play Video background must be a #RRGGBB or #RRGGBBAA hex color or "
                              "null.",
                              bg_pointer);
                background_valid = false;
            }
        }
        auto skip_policy = skip_value ? decoder.enumeration<CinematicSkipPolicy>(
                                            *skip_value, pointer_child(pointer, "skipPolicy"),
                                            {{"always", CinematicSkipPolicy::Always},
                                             {"after-viewed", CinematicSkipPolicy::AfterViewed},
                                             {"never", CinematicSkipPolicy::Never}})
                                      : std::nullopt;
        auto allow_player_controls =
            controls_value
                ? decoder.boolean(*controls_value, pointer_child(pointer, "allowPlayerControls"))
                : std::nullopt;
        const auto order =
            order_value
                ? decoder.integer<std::int32_t>(*order_value, pointer_child(pointer, "order"))
                : std::nullopt;
        return owner && video && audio_source && audio_asset_ok && volume && muted && mix &&
                       wait_for_completion && fit && target_rect_valid && background_valid &&
                       skip_policy && allow_player_controls && order
                   ? std::optional<SceneInstruction>(PlayVideoInstruction{
                         std::move(*id), std::move(condition), *owner, std::move(*video),
                         *audio_source, std::move(audio_asset), *volume, *muted, *mix,
                         *wait_for_completion,
                         CinematicPresentationOptions{*fit, target_rect, background, *skip_policy,
                                                      *allow_player_controls, *order}})
                   : std::nullopt;
    }
    if (*kind == "transition-group") {
        SCENE_FIELDS("children", "color", "durationMs", "owner", "skippable", "transitionKind",
                     "waitForCompletion");
        const auto* children_value = decoder.member(value, "children", pointer);
        const auto* color_value = decoder.member(value, "color", pointer);
        const auto* duration_value = decoder.member(value, "durationMs", pointer);
        const auto* owner_value = decoder.member(value, "owner", pointer);
        const auto* skippable_value = decoder.member(value, "skippable", pointer);
        const auto* transition_value = decoder.member(value, "transitionKind", pointer);
        const auto* wait_value = decoder.member(value, "waitForCompletion", pointer);
        auto children =
            children_value
                ? decoder.array<TransitionGroupMutation>(
                      *children_value, pointer_child(pointer, "children"),
                      [&](const jsoncons::json& child, const std::string& child_pointer)
                          -> std::optional<TransitionGroupMutation> {
                          if (!child.is_object()) {
                              decoder.error(k_code_type, "Expected a TransitionGroup child object.",
                                            child_pointer);
                              return std::nullopt;
                          }
                          const auto* child_kind_value =
                              decoder.member(child, "kind", child_pointer);
                          const auto* child_id_value = decoder.member(child, "id", child_pointer);
                          auto child_kind =
                              child_kind_value
                                  ? decoder.string(*child_kind_value,
                                                   pointer_child(child_pointer, "kind"))
                                  : std::nullopt;
                          auto child_id = child_id_value ? decoder.id<TransitionGroupChildId>(
                                                               *child_id_value,
                                                               pointer_child(child_pointer, "id"))
                                                         : std::nullopt;
                          if (!child_kind || !child_id)
                              return std::nullopt;
                          if (*child_kind == "clear-background") {
                              if (!decoder.object(child, child_pointer, {"id", "kind"}))
                                  return std::nullopt;
                              return TransitionGroupClearBackgroundMutation{std::move(*child_id)};
                          }
                          if (*child_kind == "set-background") {
                              if (!decoder.object(child, child_pointer,
                                                  {"asset", "color", "fit", "id", "kind",
                                                   "material", "materialParameters",
                                                   "materialTextures"}))
                                  return std::nullopt;
                              const auto* asset_value =
                                  decoder.member(child, "asset", child_pointer);
                              const auto* child_color_value =
                                  decoder.member(child, "color", child_pointer);
                              const auto* fit_value = decoder.member(child, "fit", child_pointer);
                              const auto* material_value =
                                  decoder.member(child, "material", child_pointer);
                              const auto* material_parameters_value =
                                  json_access::member(child, "materialParameters");
                              const auto* material_textures_value =
                                  json_access::member(child, "materialTextures");
                              std::optional<AssetId> asset;
                              bool asset_ok = asset_value != nullptr;
                              if (asset_value && !asset_value->is_null()) {
                                  asset = decode_reference<AssetId>(
                                      decoder, *asset_value, pointer_child(child_pointer, "asset"),
                                      "asset");
                                  asset_ok = asset.has_value();
                              }
                              std::optional<std::string> child_color;
                              bool child_color_ok = child_color_value != nullptr;
                              if (child_color_value && !child_color_value->is_null()) {
                                  child_color = decoder.string(
                                      *child_color_value, pointer_child(child_pointer, "color"));
                                  child_color_ok = child_color.has_value();
                              }
                              auto fit = fit_value
                                             ? decoder.enumeration<BackgroundFit>(
                                                   *fit_value, pointer_child(child_pointer, "fit"),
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
                                  auto application = jsoncons::json::object({
                                      {"material", *material_value},
                                      {"parameters", material_parameters_value
                                                         ? *material_parameters_value
                                                         : jsoncons::json::array()},
                                      {"textures", material_textures_value
                                                       ? *material_textures_value
                                                       : jsoncons::json::array()},
                                  });
                                  auto decoded = decode_material_application(decoder, application,
                                                                             child_pointer);
                                  material_ok = decoded.has_value();
                                  if (decoded) {
                                      material = std::move(decoded->material);
                                      material_parameters = std::move(decoded->parameters);
                                      material_textures = std::move(decoded->textures);
                                  }
                              } else if ((material_parameters_value &&
                                          !material_parameters_value->empty()) ||
                                         (material_textures_value &&
                                          !material_textures_value->empty())) {
                                  decoder.error(
                                      k_code_variant,
                                      "Material Application overrides require a selected Material.",
                                      child_pointer);
                                  material_ok = false;
                              }
                              if (!asset_ok || !child_color_ok || !fit || !material_ok)
                                  return std::nullopt;
                              return TransitionGroupSetBackgroundMutation{
                                  std::move(*child_id),
                                  BackgroundPresentation{std::move(asset), std::move(child_color),
                                                         *fit, std::move(material),
                                                         std::move(material_parameters),
                                                         std::move(material_textures)}};
                          }
                          if (*child_kind == "actor-cue") {
                              if (!decoder.object(child, child_pointer,
                                                  {"action", "appearanceId", "character",
                                                   "expressionId", "id", "kind", "offset", "poseId",
                                                   "position", "profileId", "scale", "slotId",
                                                   "weight"}))
                                  return std::nullopt;
                              const auto* action_value =
                                  decoder.member(child, "action", child_pointer);
                              const auto* character_value =
                                  decoder.member(child, "character", child_pointer);
                              const auto* profile_value =
                                  decoder.member(child, "profileId", child_pointer);
                              const auto* expression_value =
                                  decoder.member(child, "expressionId", child_pointer);
                              const auto* appearance_value =
                                  decoder.member(child, "appearanceId", child_pointer);
                              const auto* offset_value =
                                  decoder.member(child, "offset", child_pointer);
                              const auto* pose_value =
                                  decoder.member(child, "poseId", child_pointer);
                              const auto* position_value =
                                  decoder.member(child, "position", child_pointer);
                              const auto* scale_value =
                                  decoder.member(child, "scale", child_pointer);
                              const auto* slot_value =
                                  decoder.member(child, "slotId", child_pointer);
                              auto action =
                                  action_value
                                      ? decoder.enumeration<ActorCueAction>(
                                            *action_value, pointer_child(child_pointer, "action"),
                                            {{"show", ActorCueAction::Show},
                                             {"hide", ActorCueAction::Hide},
                                             {"move", ActorCueAction::Move},
                                             {"profile", ActorCueAction::Profile},
                                             {"pose", ActorCueAction::Pose},
                                             {"expression", ActorCueAction::Expression},
                                             {"appearance", ActorCueAction::Appearance}})
                                      : std::nullopt;
                              auto character =
                                  character_value
                                      ? decode_reference<CharacterId>(
                                            decoder, *character_value,
                                            pointer_child(child_pointer, "character"), "character")
                                      : std::nullopt;
                              std::optional<CharacterPresentationProfileId> profile;
                              bool profile_ok = profile_value != nullptr;
                              if (profile_value && !profile_value->is_null()) {
                                  profile = decoder.id<CharacterPresentationProfileId>(
                                      *profile_value, pointer_child(child_pointer, "profileId"));
                                  profile_ok = profile.has_value();
                              }
                              std::optional<CharacterExpressionId> expression;
                              bool expression_ok = expression_value != nullptr;
                              if (expression_value && !expression_value->is_null()) {
                                  expression = decoder.id<CharacterExpressionId>(
                                      *expression_value,
                                      pointer_child(child_pointer, "expressionId"));
                                  expression_ok = expression.has_value();
                              }
                              std::optional<CharacterAppearanceId> appearance;
                              bool appearance_ok = appearance_value != nullptr;
                              if (appearance_value && !appearance_value->is_null()) {
                                  appearance = decoder.id<CharacterAppearanceId>(
                                      *appearance_value,
                                      pointer_child(child_pointer, "appearanceId"));
                                  appearance_ok = appearance.has_value();
                              }
                              auto offset =
                                  offset_value
                                      ? decode_vector2(decoder, *offset_value,
                                                       pointer_child(child_pointer, "offset"))
                                      : std::nullopt;
                              std::optional<CharacterPoseId> pose;
                              bool pose_ok = pose_value != nullptr;
                              if (pose_value && !pose_value->is_null()) {
                                  pose = decoder.id<CharacterPoseId>(
                                      *pose_value, pointer_child(child_pointer, "poseId"));
                                  pose_ok = pose.has_value();
                              }
                              auto position = position_value
                                                  ? decoder.enumeration<ActorPosition>(
                                                        *position_value,
                                                        pointer_child(child_pointer, "position"),
                                                        {{"left", ActorPosition::Left},
                                                         {"center", ActorPosition::Center},
                                                         {"right", ActorPosition::Right},
                                                         {"custom", ActorPosition::Custom}})
                                                  : std::nullopt;
                              auto scale =
                                  scale_value
                                      ? decoder.finite_number(*scale_value,
                                                              pointer_child(child_pointer, "scale"))
                                      : std::nullopt;
                              if (scale && *scale <= 0.0) {
                                  decoder.error(k_code_number, "Scale must be positive.",
                                                pointer_child(child_pointer, "scale"));
                                  scale.reset();
                              }
                              auto slot = slot_value ? decoder.id<ActorSlotId>(
                                                           *slot_value,
                                                           pointer_child(child_pointer, "slotId"))
                                                     : std::nullopt;
                              std::optional<double> weight;
                              if (!decode_expression_weight(decoder, child, child_pointer, weight))
                                  return std::nullopt;
                              if (!action || !character || !profile_ok || !expression_ok ||
                                  !appearance_ok || !offset || !pose_ok || !position || !scale ||
                                  !slot)
                                  return std::nullopt;
                              return TransitionGroupActorMutation{std::move(*child_id),
                                                                  *action,
                                                                  std::move(*character),
                                                                  std::move(profile),
                                                                  std::move(expression),
                                                                  std::move(appearance),
                                                                  std::move(*offset),
                                                                  std::move(pose),
                                                                  *position,
                                                                  *scale,
                                                                  std::move(*slot),
                                                                  weight};
                          }
                          if (*child_kind == "set-layout") {
                              if (!decoder.object(child, child_pointer,
                                                  {"action", "id", "kind", "layout", "plane",
                                                   "scaleOverrides", "slot"}))
                                  return std::nullopt;
                              const auto* action_value =
                                  decoder.member(child, "action", child_pointer);
                              const auto* layout_value =
                                  decoder.member(child, "layout", child_pointer);
                              const auto* plane_value =
                                  decoder.member(child, "plane", child_pointer);
                              const auto* slot_value = decoder.member(child, "slot", child_pointer);
                              auto action =
                                  action_value
                                      ? decoder.enumeration<LayoutAction>(
                                            *action_value, pointer_child(child_pointer, "action"),
                                            {{"show", LayoutAction::Show},
                                             {"hide", LayoutAction::Hide},
                                             {"swap", LayoutAction::Swap}})
                                      : std::nullopt;
                              std::optional<LayoutId> layout;
                              bool layout_ok = layout_value != nullptr;
                              if (layout_value && !layout_value->is_null()) {
                                  layout = decode_reference<LayoutId>(
                                      decoder, *layout_value,
                                      pointer_child(child_pointer, "layout"), "layout");
                                  layout_ok = layout.has_value();
                              }
                              auto plane =
                                  plane_value
                                      ? decoder.string(*plane_value,
                                                       pointer_child(child_pointer, "plane"))
                                      : std::nullopt;
                              if (plane && *plane != "world-overlay") {
                                  decoder.error(k_code_enum,
                                                "TransitionGroup Layout children must target "
                                                "world-overlay.",
                                                pointer_child(child_pointer, "plane"));
                                  plane.reset();
                              }
                              auto slot = slot_value ? decoder.enumeration<LayoutSlot>(
                                                           *slot_value,
                                                           pointer_child(child_pointer, "slot"),
                                                           {{"overlay", LayoutSlot::Overlay},
                                                            {"custom", LayoutSlot::Custom}})
                                                     : std::nullopt;
                              LayoutScaleOverrides scale_overrides;
                              const bool scale_overrides_ok = decode_layout_scale_overrides(
                                  decoder, child, child_pointer, scale_overrides);
                              if (!action || !layout_ok || !plane || !scale_overrides_ok || !slot)
                                  return std::nullopt;
                              if ((*action == LayoutAction::Hide) != !layout.has_value()) {
                                  decoder.error(k_code_variant,
                                                "Hide Layout children require no Layout; show and "
                                                "swap require one.",
                                                pointer_child(child_pointer, "layout"));
                                  return std::nullopt;
                              }
                              return TransitionGroupLayoutMutation{
                                  std::move(*child_id), *action, std::move(layout),
                                  std::move(scale_overrides), *slot};
                          }
                          decoder.object(child, child_pointer, {"id", "kind"});
                          decoder.error(k_code_variant,
                                        "Unknown TransitionGroup child variant '" + *child_kind +
                                            "'.",
                                        pointer_child(child_pointer, "kind"));
                          return std::nullopt;
                      })
                : std::nullopt;
        std::optional<std::string> color;
        bool color_ok = color_value != nullptr;
        if (color_value && !color_value->is_null()) {
            color = decoder.string(*color_value, pointer_child(pointer, "color"));
            color_ok = color.has_value();
        }
        auto duration = duration_value ? decoder.unsigned_integer<std::uint64_t>(
                                             *duration_value, pointer_child(pointer, "durationMs"))
                                       : std::nullopt;
        auto owner = owner_value ? decode_scene_presentation_owner(decoder, *owner_value,
                                                                   pointer_child(pointer, "owner"))
                                 : std::nullopt;
        auto skippable =
            skippable_value ? decoder.boolean(*skippable_value, pointer_child(pointer, "skippable"))
                            : std::nullopt;
        auto transition = transition_value
                              ? decoder.enumeration<TransitionKind>(
                                    *transition_value, pointer_child(pointer, "transitionKind"),
                                    {{"fade", TransitionKind::Fade},
                                     {"cut", TransitionKind::Cut},
                                     {"dissolve", TransitionKind::Dissolve}})
                              : std::nullopt;
        auto waits = wait_value
                         ? decoder.boolean(*wait_value, pointer_child(pointer, "waitForCompletion"))
                         : std::nullopt;
        if (children && children->empty()) {
            decoder.error(k_code_type, "TransitionGroup requires at least one child.",
                          pointer_child(pointer, "children"));
            children.reset();
        }
        if (children)
            decoder.duplicate_ids(
                *children, pointer_child(pointer, "children"),
                [](const TransitionGroupMutation& child) -> const TransitionGroupChildId& {
                    return std::visit(
                        [](const auto& typed) -> const TransitionGroupChildId& { return typed.id; },
                        child);
                });
        if (!children || !color_ok || !duration || !owner || !skippable || !transition || !waits)
            return std::nullopt;
        if (*transition == TransitionKind::Cut && (*duration != 0 || *waits || color.has_value())) {
            decoder.error(
                k_code_variant,
                "Cut TransitionGroup values require zero duration, no wait, and no color.",
                pointer_child(pointer, "transitionKind"));
            return std::nullopt;
        }
        if (*transition != TransitionKind::Cut && *duration == 0) {
            decoder.error(k_code_number,
                          "Animated TransitionGroup values require a positive duration.",
                          pointer_child(pointer, "durationMs"));
            return std::nullopt;
        }
        if (*transition == TransitionKind::Dissolve && color.has_value()) {
            decoder.error(k_code_variant, "Dissolve TransitionGroup values do not accept a color.",
                          pointer_child(pointer, "color"));
            return std::nullopt;
        }
        PresentationInstructionWait wait =
            *waits ? PresentationInstructionWait{PresentationCompletionWait{}}
                   : PresentationInstructionWait{ImmediateWait{}};
        return TransitionGroupInstruction{
            std::move(*id), std::move(condition), *owner,     std::move(color),    *duration,
            *transition,    std::move(wait),      *skippable, std::move(*children)};
    }
#undef SCENE_FIELDS
    decoder.object(value, pointer, {"condition", "id", "kind"});
    decoder.error(k_code_variant, "Unknown Scene instruction variant '" + *kind + "'.",
                  pointer_child(pointer, "kind"));
    return std::nullopt;
}

std::optional<SceneDefinition> decode_scene(Decoder& decoder, const jsoncons::json& value,
                                            std::string_view pointer)
{
    if (!decoder.object(
            value, pointer,
            {"displayName", "id", "inputs", "outcomes", "program", "stage", "terminal"}))
        return std::nullopt;
    auto identity = decode_definition_identity<SceneId>(decoder, value, pointer);
    const auto* display_value = decoder.member(value, "displayName", pointer);
    const auto* stage_value = decoder.member(value, "stage", pointer);
    const auto* inputs_value = decoder.member(value, "inputs", pointer);
    const auto* outcomes_value = decoder.member(value, "outcomes", pointer);
    const auto* program_value = decoder.member(value, "program", pointer);
    const auto* terminal_value = decoder.member(value, "terminal", pointer);
    auto display = display_value
                       ? decode_text(decoder, *display_value, pointer_child(pointer, "displayName"))
                       : std::nullopt;
    std::optional<SceneStage> stage;
    if (stage_value && stage_value->is_object()) {
        const auto stage_pointer = pointer_child(pointer, "stage");
        const auto* kind_value = decoder.member(*stage_value, "kind", stage_pointer);
        auto kind = kind_value ? decoder.string(*kind_value, pointer_child(stage_pointer, "kind"))
                               : std::nullopt;
        if (kind && *kind == "inherited") {
            if (decoder.object(*stage_value, stage_pointer, {"kind"}))
                stage = InheritedSceneStage{};
        } else if (kind && *kind == "staged-room") {
            if (decoder.object(*stage_value, stage_pointer, {"kind", "room"})) {
                const auto* room_value = decoder.member(*stage_value, "room", stage_pointer);
                auto room =
                    room_value
                        ? decode_reference<RoomId>(decoder, *room_value,
                                                   pointer_child(stage_pointer, "room"), "room")
                        : std::nullopt;
                if (room)
                    stage = StagedRoomSceneStage{std::move(*room)};
            }
        } else if (kind && *kind == "blank") {
            if (decoder.object(*stage_value, stage_pointer, {"background", "kind", "layout"})) {
                const auto* background_value =
                    decoder.member(*stage_value, "background", stage_pointer);
                const auto* layout_value = decoder.member(*stage_value, "layout", stage_pointer);
                auto background =
                    background_value ? decode_background(decoder, *background_value,
                                                         pointer_child(stage_pointer, "background"))
                                     : std::nullopt;
                std::optional<LayoutId> layout;
                bool layout_ok = layout_value != nullptr;
                if (layout_value && !layout_value->is_null()) {
                    layout = decode_reference<LayoutId>(
                        decoder, *layout_value, pointer_child(stage_pointer, "layout"), "layout");
                    layout_ok = layout.has_value();
                }
                if (background && layout_ok)
                    stage = BlankSceneStage{std::move(*background), std::move(layout)};
            }
        } else if (kind) {
            decoder.error(k_code_variant, "Unknown Scene Stage variant '" + *kind + "'.",
                          pointer_child(stage_pointer, "kind"));
        }
    }
    auto inputs =
        inputs_value
            ? decoder.array<SceneInputDefinition>(
                  *inputs_value, pointer_child(pointer, "inputs"),
                  [&](const jsoncons::json& input,
                      const std::string& input_pointer) -> std::optional<SceneInputDefinition> {
                      if (!decoder.object(input, input_pointer,
                                          {"defaultValue", "id", "label", "nullable", "type"}))
                          return std::nullopt;
                      const auto* id_value = decoder.member(input, "id", input_pointer);
                      const auto* label_value = decoder.member(input, "label", input_pointer);
                      const auto* nullable_value = decoder.member(input, "nullable", input_pointer);
                      const auto* type_value = decoder.member(input, "type", input_pointer);
                      auto input_id = id_value ? decoder.id<SceneInputId>(
                                                     *id_value, pointer_child(input_pointer, "id"))
                                               : std::nullopt;
                      auto label =
                          label_value
                              ? decoder.string(*label_value, pointer_child(input_pointer, "label"))
                              : std::nullopt;
                      auto nullable =
                          nullable_value ? decoder.boolean(*nullable_value,
                                                           pointer_child(input_pointer, "nullable"))
                                         : std::nullopt;
                      auto type = type_value
                                      ? decoder.enumeration<SceneInputType>(
                                            *type_value, pointer_child(input_pointer, "type"),
                                            {{"boolean", SceneInputType::Boolean},
                                             {"integer", SceneInputType::Integer},
                                             {"number", SceneInputType::Number},
                                             {"string", SceneInputType::String}})
                                      : std::nullopt;
                      std::optional<RuntimeValue> default_value;
                      bool default_ok = true;
                      if (const auto* default_json = json_access::member(input, "defaultValue")) {
                          default_value = decode_runtime_value(
                              decoder, *default_json, pointer_child(input_pointer, "defaultValue"));
                          default_ok = default_value.has_value();
                      }
                      return input_id && label && nullable && type && default_ok
                                 ? std::optional<SceneInputDefinition>(SceneInputDefinition{
                                       std::move(*input_id), std::move(*label), *type, *nullable,
                                       std::move(default_value)})
                                 : std::nullopt;
                  })
            : std::nullopt;
    if (inputs)
        decoder.duplicate_ids(
            *inputs, pointer_child(pointer, "inputs"),
            [](const SceneInputDefinition& input) -> const SceneInputId& { return input.id; });
    auto outcomes =
        outcomes_value
            ? decoder.array<SceneOutcomeDefinition>(
                  *outcomes_value, pointer_child(pointer, "outcomes"),
                  [&](const jsoncons::json& outcome,
                      const std::string& outcome_pointer) -> std::optional<SceneOutcomeDefinition> {
                      if (!decoder.object(outcome, outcome_pointer, {"id", "label"}))
                          return std::nullopt;
                      const auto* id_value = decoder.member(outcome, "id", outcome_pointer);
                      const auto* label_value = decoder.member(outcome, "label", outcome_pointer);
                      auto outcome_id = id_value
                                            ? decoder.id<SceneOutcomeId>(
                                                  *id_value, pointer_child(outcome_pointer, "id"))
                                            : std::nullopt;
                      auto label = label_value
                                       ? decoder.string(*label_value,
                                                        pointer_child(outcome_pointer, "label"))
                                       : std::nullopt;
                      return outcome_id && label
                                 ? std::optional<SceneOutcomeDefinition>(SceneOutcomeDefinition{
                                       std::move(*outcome_id), std::move(*label)})
                                 : std::nullopt;
                  })
            : std::nullopt;
    if (outcomes)
        decoder.duplicate_ids(*outcomes, pointer_child(pointer, "outcomes"),
                              [](const SceneOutcomeDefinition& outcome) -> const SceneOutcomeId& {
                                  return outcome.id;
                              });
    std::optional<SceneProgram> program;
    if (program_value &&
        decoder.object(*program_value, pointer_child(pointer, "program"), {"events"})) {
        const auto program_pointer = pointer_child(pointer, "program");
        const auto* events_value = decoder.member(*program_value, "events", program_pointer);
        using DecodedEvent = std::pair<SceneEventMetadata, SceneInstruction>;
        auto events =
            events_value
                ? decoder.array<DecodedEvent>(
                      *events_value, pointer_child(program_pointer, "events"),
                      [&](const jsoncons::json& event,
                          const std::string& event_pointer) -> std::optional<DecodedEvent> {
                          if (!decoder.object(event, event_pointer,
                                              {"completionDependencies", "id", "instruction",
                                               "timeline", "blockRollback"}))
                              return std::nullopt;
                          const auto* id_value = decoder.member(event, "id", event_pointer);
                          const auto* timeline_value =
                              decoder.member(event, "timeline", event_pointer);
                          const auto* dependencies_value =
                              decoder.member(event, "completionDependencies", event_pointer);
                          const auto* instruction_value =
                              decoder.member(event, "instruction", event_pointer);
                          auto event_id =
                              id_value ? decoder.id<SceneStepId>(*id_value,
                                                                 pointer_child(event_pointer, "id"))
                                       : std::nullopt;
                          std::optional<SceneEventTimeline> timeline;
                          if (timeline_value &&
                              decoder.object(*timeline_value,
                                             pointer_child(event_pointer, "timeline"),
                                             {"durationMs", "startMs", "trackId"})) {
                              const auto timeline_pointer =
                                  pointer_child(event_pointer, "timeline");
                              const auto* track_value =
                                  decoder.member(*timeline_value, "trackId", timeline_pointer);
                              const auto* start_value =
                                  decoder.member(*timeline_value, "startMs", timeline_pointer);
                              const auto* duration_value =
                                  decoder.member(*timeline_value, "durationMs", timeline_pointer);
                              auto track =
                                  track_value
                                      ? decoder.string(*track_value,
                                                       pointer_child(timeline_pointer, "trackId"))
                                      : std::nullopt;
                              auto start = start_value
                                               ? decoder.unsigned_integer<std::uint64_t>(
                                                     *start_value,
                                                     pointer_child(timeline_pointer, "startMs"))
                                               : std::nullopt;
                              auto duration =
                                  duration_value
                                      ? decoder.unsigned_integer<std::uint64_t>(
                                            *duration_value,
                                            pointer_child(timeline_pointer, "durationMs"))
                                      : std::nullopt;
                              if (track && start && duration)
                                  timeline =
                                      SceneEventTimeline{std::move(*track), *start, *duration};
                          }
                          auto dependencies =
                              dependencies_value
                                  ? decoder.array<SceneStepId>(
                                        *dependencies_value,
                                        pointer_child(event_pointer, "completionDependencies"),
                                        [&](const jsoncons::json& item,
                                            const std::string& item_pointer) {
                                            return decoder.id<SceneStepId>(item, item_pointer);
                                        })
                                  : std::nullopt;
                          auto instruction = instruction_value
                                                 ? decode_scene_instruction(
                                                       decoder, *instruction_value,
                                                       pointer_child(event_pointer, "instruction"))
                                                 : std::nullopt;
                          if (!event_id || !timeline || !dependencies || !instruction)
                              return std::nullopt;
                          const auto instruction_id =
                              std::visit([](const auto& typed) { return typed.id; }, *instruction);
                          if (instruction_id != *event_id) {
                              decoder.error(k_code_variant,
                                            "Scene Event and instruction IDs must match.",
                                            pointer_child(event_pointer, "instruction/id"));
                              return std::nullopt;
                          }
                          bool block_rollback = false;
                          if (const auto* field = json_access::member(event, "blockRollback")) {
                              const auto parsed = decoder.boolean(
                                  *field, pointer_child(event_pointer, "blockRollback"));
                              if (!parsed)
                                  return std::nullopt;
                              block_rollback = *parsed;
                          }
                          return DecodedEvent{
                              SceneEventMetadata{std::move(*event_id), std::move(*timeline),
                                                 std::move(*dependencies), block_rollback},
                              std::move(*instruction)};
                      })
                : std::nullopt;
        if (events) {
            decoder.duplicate_ids(
                *events, pointer_child(program_pointer, "events"),
                [](const DecodedEvent& event) -> const SceneStepId& { return event.first.id; });
            std::vector<SceneInstruction> instructions;
            std::vector<SceneEventMetadata> metadata;
            instructions.reserve(events->size());
            metadata.reserve(events->size());
            for (auto& event : *events) {
                metadata.push_back(std::move(event.first));
                instructions.push_back(std::move(event.second));
            }
            program = SceneProgram{std::move(instructions), std::move(metadata)};
        }
    }
    std::optional<SceneTerminal> terminal;
    if (terminal_value && terminal_value->is_object()) {
        const auto terminal_pointer = pointer_child(pointer, "terminal");
        const auto* kind_value = decoder.member(*terminal_value, "kind", terminal_pointer);
        auto kind = kind_value
                        ? decoder.string(*kind_value, pointer_child(terminal_pointer, "kind"))
                        : std::nullopt;
        if (kind && *kind == "return") {
            if (decoder.object(*terminal_value, terminal_pointer, {"kind", "outcome"})) {
                const auto* outcome_value =
                    decoder.member(*terminal_value, "outcome", terminal_pointer);
                std::optional<SceneOutcomeId> outcome;
                bool outcome_ok = outcome_value != nullptr;
                if (outcome_value && !outcome_value->is_null()) {
                    outcome = decoder.id<SceneOutcomeId>(
                        *outcome_value, pointer_child(terminal_pointer, "outcome"));
                    outcome_ok = outcome.has_value();
                }
                if (outcome_ok)
                    terminal = ReturnSceneTerminal{std::move(outcome)};
            }
        } else if (kind && *kind == "continue-scene") {
            if (decoder.object(*terminal_value, terminal_pointer, {"inputs", "kind", "scene"})) {
                const auto* target_value =
                    decoder.member(*terminal_value, "scene", terminal_pointer);
                const auto* bindings_value =
                    decoder.member(*terminal_value, "inputs", terminal_pointer);
                auto target = target_value ? decode_reference<SceneId>(
                                                 decoder, *target_value,
                                                 pointer_child(terminal_pointer, "scene"), "scene")
                                           : std::nullopt;
                auto bindings =
                    bindings_value
                        ? decode_scene_input_bindings(decoder, *bindings_value,
                                                      pointer_child(terminal_pointer, "inputs"))
                        : std::nullopt;
                if (target && bindings)
                    terminal = ContinueSceneTerminal{std::move(*target), std::move(*bindings)};
            }
        } else if (kind && *kind == "continue-dialogue") {
            if (decoder.object(*terminal_value, terminal_pointer, {"dialogue", "kind"})) {
                const auto* target_value =
                    decoder.member(*terminal_value, "dialogue", terminal_pointer);
                auto target = target_value
                                  ? decode_reference<DialogueId>(
                                        decoder, *target_value,
                                        pointer_child(terminal_pointer, "dialogue"), "dialogue")
                                  : std::nullopt;
                if (target)
                    terminal = ContinueDialogueSceneTerminal{std::move(*target)};
            }
        } else if (kind && *kind == "release-to-exploration") {
            if (decoder.object(*terminal_value, terminal_pointer, {"kind"}))
                terminal = ReleaseToExplorationSceneTerminal{};
        } else if (kind && *kind == "complete-game") {
            if (decoder.object(*terminal_value, terminal_pointer, {"kind"}))
                terminal = CompleteGameSceneTerminal{};
        } else if (kind) {
            decoder.error(k_code_variant, "Unknown Scene terminal variant '" + *kind + "'.",
                          pointer_child(terminal_pointer, "kind"));
        }
    }
    if (!identity || !display || !stage || !inputs || !outcomes || !program || !terminal)
        return std::nullopt;
    return SceneDefinition{std::move(*identity), std::move(*display),  std::move(*stage),
                           std::move(*inputs),   std::move(*outcomes), std::move(*program),
                           std::move(*terminal)};
}

} // namespace noveltea::core::compiled::wire::detail
