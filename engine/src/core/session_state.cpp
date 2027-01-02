#include "noveltea/core/session_state.hpp"
#include "noveltea/core/video_motion_markers.hpp"
#include "noveltea/core/session_random.hpp"
#include "noveltea/core/layout_policies.hpp"
#include "noveltea/core/property_resolver.hpp"
#include "noveltea/core/spatial_stage.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <limits>
#include <type_traits>
#include <utility>

namespace noveltea::core {

compiled::DialogueWindowPresentation
resolve_dialogue_window_presentation(const compiled::DialogueWindowPresentation& dialogue,
                                     const compiled::DialogueWindowPresentation& block,
                                     const compiled::DialogueWindowPresentation& line)
{
    compiled::DialogueWindowPresentation result{
        std::string{"adv"}, compiled::DialogueWindowPolicy::Replace, {}};
    for (const auto* scope : {&dialogue, &block, &line}) {
        if (scope->presentation_mode)
            result.presentation_mode = scope->presentation_mode;
        if (scope->window_policy)
            result.window_policy = scope->window_policy;
        for (const auto& member : scope->meta) {
            auto found = std::ranges::find(result.meta, member.first,
                                           &PersistableValue::Object::value_type::first);
            if (found == result.meta.end())
                result.meta.push_back(member);
            else
                found->second = member.second;
        }
    }
    std::ranges::sort(result.meta, {}, &PersistableValue::Object::value_type::first);
    return result;
}

void DialogueWindow::clear() noexcept
{
    entries.clear();
    previous_line.reset();
}

void DialogueWindow::retain(DialogueWindowEntry entry, compiled::DialogueWindowPolicy policy,
                            std::size_t max_entries, bool clear_first)
{
    if (clear_first)
        clear();
    previous_line.reset();
    if (policy == compiled::DialogueWindowPolicy::Replace) {
        if (!entries.empty())
            previous_line = std::move(entries.back());
        entries.clear();
    }
    entry.sequence = next_sequence++;
    entries.push_back(std::move(entry));
    if (entries.size() > max_entries)
        entries.erase(entries.begin(), entries.begin() + (entries.size() - max_entries));
}

const DialogueFrame* presented_dialogue_frame(const FlowStack& stack) noexcept
{
    for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
        if (const auto* dialogue = std::get_if<DialogueFrame>(&*it))
            return it == stack.rbegin() ? dialogue : nullptr;
        const auto* scene = std::get_if<SceneFrame>(&*it);
        if (!scene)
            return nullptr;
        if (scene->preserved_dialogue_caller) {
            for (auto caller = std::next(it); caller != stack.rend(); ++caller) {
                if (const auto* dialogue = std::get_if<DialogueFrame>(&*caller))
                    return dialogue->frame_id == *scene->preserved_dialogue_caller ? dialogue
                                                                                   : nullptr;
            }
            return nullptr;
        }
    }
    return nullptr;
}

const FlowFrameId& flow_frame_id(const FlowFrame& frame) noexcept
{
    return std::visit([](const auto& value) -> const FlowFrameId& { return value.frame_id; },
                      frame);
}

const ReturnDestination& flow_return_destination(const FlowFrame& frame) noexcept
{
    return std::visit(
        [](const auto& value) -> const ReturnDestination& { return value.destination; }, frame);
}

FlowFramePosition flow_frame_position(const FlowFrame& frame)
{
    return std::visit([](const auto& value) -> FlowFramePosition { return value.position; }, frame);
}

const FlowFrameId& flow_blocker_owner(const FlowBlocker& blocker) noexcept
{
    return std::visit([](const auto& value) -> const FlowFrameId& { return value.owner; }, blocker);
}

AnyFlowBlockerHandle flow_blocker_handle(const FlowBlocker& blocker)
{
    return std::visit([](const auto& value) -> AnyFlowBlockerHandle { return value.handle; },
                      blocker);
}

FlowBlockerKind flow_blocker_kind(const FlowBlocker& blocker) noexcept
{
    return std::visit(
        [](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, InputFlowBlocker>)
                return FlowBlockerKind::Input;
            else if constexpr (std::is_same_v<T, DurationFlowBlocker>)
                return FlowBlockerKind::Duration;
            else if constexpr (std::is_same_v<T, PresentationFlowBlocker>)
                return FlowBlockerKind::Presentation;
            else if constexpr (std::is_same_v<T, AudioFlowBlocker>)
                return FlowBlockerKind::Audio;
            else if constexpr (std::is_same_v<T, StageActivityFlowBlocker>)
                return FlowBlockerKind::StageActivity;
            else
                return FlowBlockerKind::Script;
        },
        blocker);
}

namespace {

std::atomic<std::uint64_t> g_next_presentation_session_id{1};
std::atomic<std::uint64_t> g_next_shell_presentation_scope_id{1};
std::atomic<std::uint64_t> g_next_room_visit_instance_id{1};

Diagnostics feature_error(std::string code, std::string message)
{
    return Diagnostics{Diagnostic{.code = std::move(code), .message = std::move(message)}};
}

bool material_parameter_value_matches(compiled::MaterialParameterType type,
                                      const compiled::MaterialParameterValue& value) noexcept
{
    switch (type) {
    case compiled::MaterialParameterType::Float:
        return std::holds_alternative<double>(value);
    case compiled::MaterialParameterType::Vec2:
        return std::holds_alternative<std::array<double, 2>>(value);
    case compiled::MaterialParameterType::Vec3:
        return std::holds_alternative<std::array<double, 3>>(value);
    case compiled::MaterialParameterType::Vec4:
        return std::holds_alternative<std::array<double, 4>>(value);
    case compiled::MaterialParameterType::Color:
        return std::holds_alternative<compiled::MaterialColorValue>(value);
    case compiled::MaterialParameterType::Int: {
        const auto* integer = std::get_if<std::int64_t>(&value);
        return integer != nullptr && compiled::material_int_is_exact(*integer);
    }
    case compiled::MaterialParameterType::Bool:
        return std::holds_alternative<bool>(value);
    case compiled::MaterialParameterType::Curve: {
        const auto* curve = std::get_if<MaterialCurveValue>(&value);
        return curve != nullptr && valid_material_curve(*curve);
    }
    case compiled::MaterialParameterType::Gradient: {
        const auto* gradient = std::get_if<MaterialGradientValue>(&value);
        return gradient != nullptr && valid_material_gradient(*gradient);
    }
    }
    return false;
}

bool material_parameter_value_finite(const compiled::MaterialParameterValue& value) noexcept
{
    return std::visit(
        [](const auto& item) {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, double>)
                return std::isfinite(item);
            else if constexpr (std::is_same_v<T, std::array<double, 2>> ||
                               std::is_same_v<T, std::array<double, 3>> ||
                               std::is_same_v<T, std::array<double, 4>>)
                return std::all_of(item.begin(), item.end(),
                                   [](double component) { return std::isfinite(component); });
            else if constexpr (std::is_same_v<T, compiled::MaterialColorValue>)
                return std::isfinite(item.r) && std::isfinite(item.g) && std::isfinite(item.b) &&
                       std::isfinite(item.a);
            else
                return true;
        },
        value);
}

bool property_can_drive_material_parameter(const PropertyDefinition& property,
                                           compiled::MaterialParameterType type) noexcept
{
    switch (type) {
    case compiled::MaterialParameterType::Float:
        return std::holds_alternative<NumberPropertyType>(property.value_type()) ||
               std::holds_alternative<IntegerPropertyType>(property.value_type());
    case compiled::MaterialParameterType::Int:
        return std::holds_alternative<IntegerPropertyType>(property.value_type());
    case compiled::MaterialParameterType::Bool:
        return std::holds_alternative<BooleanPropertyType>(property.value_type());
    default:
        return false;
    }
}

std::string runtime_mode_text(const RuntimeMode& mode)
{
    if (std::holds_alternative<RoomMode>(mode))
        return "room";
    if (std::holds_alternative<FlowMode>(mode))
        return "flow";
    return "ended";
}

Result<RuntimeValue, Diagnostics> resolve_layout_input_source(const CompiledProject& project,
                                                              SessionState& state,
                                                              const LayoutInputSource& source)
{
    return std::visit(
        [&](const auto& value) -> Result<RuntimeValue, Diagnostics> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, LayoutLiteralInput>) {
                if (!runtime_value_is_finite(value.value))
                    return Result<RuntimeValue, Diagnostics>::failure(feature_error(
                        "runtime.layout_input_non_finite", "Layout literal input must be finite"));
                return Result<RuntimeValue, Diagnostics>::success(value.value);
            } else if constexpr (std::is_same_v<T, LayoutVariableBinding>) {
                PropertyResolver resolver(project, state);
                auto result = resolver.get_global(value.variable);
                if (!result)
                    return Result<RuntimeValue, Diagnostics>::failure(std::move(result).error());
                if (const auto* resolved = std::get_if<RuntimeValue>(result.value_if()))
                    return Result<RuntimeValue, Diagnostics>::success(*resolved);
                return Result<RuntimeValue, Diagnostics>::success(RuntimeValue{std::monostate{}});
            } else if constexpr (std::is_same_v<T, LayoutPropertyBinding>) {
                PropertyResolver resolver(project, state);
                return std::visit(
                    [&](const auto& target) -> Result<RuntimeValue, Diagnostics> {
                        using Target = std::decay_t<decltype(target)>;
                        if constexpr (std::is_same_v<Target, GlobalPropertyTarget>) {
                            auto result = resolver.get_global(value.property);
                            if (!result)
                                return Result<RuntimeValue, Diagnostics>::failure(
                                    std::move(result).error());
                            if (const auto* resolved = std::get_if<RuntimeValue>(result.value_if()))
                                return Result<RuntimeValue, Diagnostics>::success(*resolved);
                        } else {
                            auto result = resolver.get(PropertyOwnerRef{target}, value.property);
                            if (!result)
                                return Result<RuntimeValue, Diagnostics>::failure(
                                    std::move(result).error());
                            if (const auto* resolved = std::get_if<RuntimeValue>(result.value_if()))
                                return Result<RuntimeValue, Diagnostics>::success(*resolved);
                        }
                        return Result<RuntimeValue, Diagnostics>::success(
                            RuntimeValue{std::monostate{}});
                    },
                    value.target);
            } else {
                switch (value.facet) {
                case LayoutStandardFacet::RuntimeMode:
                    return Result<RuntimeValue, Diagnostics>::success(
                        RuntimeValue{runtime_mode_text(state.mode())});
                case LayoutStandardFacet::CurrentRoom:
                    return Result<RuntimeValue, Diagnostics>::success(
                        state.room_visit() ? RuntimeValue{state.room_visit()->room.text()}
                                           : RuntimeValue{std::monostate{}});
                case LayoutStandardFacet::GameplayPaused:
                    return Result<RuntimeValue, Diagnostics>::success(
                        RuntimeValue{state.gameplay_paused()});
                }
            }
            return Result<RuntimeValue, Diagnostics>::failure(feature_error(
                "runtime.invalid_layout_input_source", "Layout input source is invalid"));
        },
        source);
}

const compiled::RoomDefinition* runtime_room(const SessionState& state, const RoomId& id) noexcept
{
    const auto found = std::find_if(state.runtime_rooms().begin(), state.runtime_rooms().end(),
                                    [&](const auto& value) { return value.id == id; });
    return found == state.runtime_rooms().end() ? nullptr : &found->effective_configuration();
}

const compiled::CharacterDefinition* runtime_character(const SessionState& state,
                                                       const CharacterId& id) noexcept
{
    const auto found =
        std::find_if(state.runtime_characters().begin(), state.runtime_characters().end(),
                     [&](const auto& value) { return value.id == id; });
    return found == state.runtime_characters().end() ? nullptr : &found->effective_configuration();
}

const compiled::InteractableDefinition*
runtime_interactable(const SessionState& state, const InteractableInstanceId& id) noexcept
{
    const auto found =
        std::find_if(state.runtime_interactables().begin(), state.runtime_interactables().end(),
                     [&](const auto& value) { return value.id == id; });
    return found == state.runtime_interactables().end() ? nullptr
                                                        : &found->effective_configuration();
}

bool valid_room_placement(const SessionState& state,
                          const compiled::RoomPlacementRef& placement) noexcept
{
    const auto* room = runtime_room(state, placement.room);
    return room != nullptr && std::any_of(room->placements.begin(), room->placements.end(),
                                          [&placement](const compiled::RoomPlacement& item) {
                                              return item.id == placement.placement_id;
                                          });
}

template<class Variant, class Id>
bool variant_has_id(const std::vector<Variant>& values, const Id& id) noexcept
{
    return std::any_of(values.begin(), values.end(), [&id](const Variant& value) {
        return std::visit([&id](const auto& item) { return item.id == id; }, value);
    });
}

const compiled::ActorCueInstruction* find_actor_cue(const compiled::SceneDefinition& scene,
                                                    const SceneActorKey& key,
                                                    const CharacterId& character) noexcept
{
    for (const auto& instruction : scene.program.instructions) {
        const auto* cue = std::get_if<compiled::ActorCueInstruction>(&instruction);
        if (cue != nullptr && cue->slot_id == key.slot && cue->character == character)
            return cue;
    }
    return nullptr;
}

bool valid_character_state(const compiled::CharacterDefinition& character,
                           const DesiredActorPresentation& actor) noexcept
{
    const auto profile = std::find_if(character.profiles.begin(), character.profiles.end(),
                                      [&](const auto& item) { return item.id == actor.profile; });
    if (profile == character.profiles.end())
        return false;
    const auto pose = std::find_if(
        profile->poses.begin(), profile->poses.end(),
        [&actor](const compiled::CharacterPose& item) { return item.id == actor.pose; });
    const auto expression = std::find_if(character.expressions.begin(), character.expressions.end(),
                                         [&actor](const compiled::CharacterExpression& item) {
                                             return item.id == actor.expression;
                                         });
    const bool idle_valid =
        !actor.idle || std::any_of(character.idles.begin(), character.idles.end(),
                                   [&actor](const compiled::CharacterIdle& item) {
                                       return item.id == *actor.idle;
                                   });
    const bool appearance_valid =
        !actor.appearance || std::any_of(character.appearances.begin(), character.appearances.end(),
                                         [&actor](const compiled::CharacterAppearance& item) {
                                             return item.id == *actor.appearance;
                                         });
    return pose != profile->poses.end() && expression != character.expressions.end() &&
           appearance_valid && idle_valid &&
           actor.placement.position <= compiled::ActorPosition::Custom &&
           std::isfinite(actor.placement.offset.x) && std::isfinite(actor.placement.offset.y) &&
           std::isfinite(actor.placement.scale) && actor.placement.scale > 0.0 &&
           compiled::valid_expression_weight(actor.expression_weight);
}

template<class SemanticEntry>
const compiled::CharacterProfileLayerOverrides*
profile_overrides(const SemanticEntry* entry,
                  const CharacterPresentationProfileId& profile) noexcept
{
    if (entry == nullptr)
        return nullptr;
    const auto found = std::ranges::find_if(
        entry->profiles, [&](const auto& candidate) { return candidate.profile_id == profile; });
    return found == entry->profiles.end() ? nullptr : &*found;
}

std::optional<MaterialId>
resolved_actor_layer_material(const compiled::CharacterDefinition& character,
                              const DesiredActorPresentation& actor,
                              const CharacterPresentationLayerId& layer_id) noexcept
{
    const auto profile = std::ranges::find_if(
        character.profiles, [&](const auto& candidate) { return candidate.id == actor.profile; });
    if (profile == character.profiles.end())
        return std::nullopt;
    const auto pose = std::ranges::find_if(
        profile->poses, [&](const auto& candidate) { return candidate.id == actor.pose; });
    if (pose == profile->poses.end())
        return std::nullopt;
    const auto layer = std::ranges::find_if(
        pose->layers, [&](const auto& candidate) { return candidate.layer_id == layer_id; });
    if (layer == pose->layers.end())
        return std::nullopt;
    auto result = layer->material;
    const auto apply_material = [&](const compiled::CharacterProfileLayerOverrides* overrides) {
        if (overrides == nullptr)
            return;
        const auto item = std::ranges::find_if(overrides->layers, [&](const auto& candidate) {
            return candidate.layer_id == layer_id;
        });
        if (item != overrides->layers.end() && item->material.specified)
            result = item->material.value;
    };
    apply_material(
        compiled::character_expression_contributions(character, actor.profile, actor.expression)
            .discrete(actor.expression_weight));
    if (actor.appearance) {
        const auto appearance =
            std::ranges::find_if(character.appearances, [&](const auto& candidate) {
                return candidate.id == *actor.appearance;
            });
        if (appearance != character.appearances.end())
            apply_material(profile_overrides(&*appearance, actor.profile));
    }
    return result;
}

bool has_inventory_id(const std::vector<compiled::InventoryDefinition>& inventories,
                      const InventoryId& id) noexcept
{
    return std::any_of(inventories.begin(), inventories.end(),
                       [&](const auto& inventory) { return inventory.id == id; });
}

bool runtime_inventory_exists(const CompiledProject& project, const SessionState& state,
                              const compiled::InventoryRef& inventory) noexcept
{
    return std::visit(
        [&](const auto& owner) {
            using T = std::decay_t<decltype(owner)>;
            if constexpr (std::is_same_v<T, compiled::ProjectInventoryOwner>)
                return has_inventory_id(project.inventories(), inventory.inventory_id);
            else if constexpr (std::is_same_v<T, compiled::CharacterInventoryOwner>) {
                const auto* definition = runtime_character(state, owner.character);
                return definition &&
                       has_inventory_id(definition->inventories, inventory.inventory_id);
            } else if constexpr (std::is_same_v<T, compiled::InteractableInventoryOwner>) {
                const auto* definition = runtime_interactable(state, owner.interactable);
                return definition &&
                       has_inventory_id(definition->inventories, inventory.inventory_id);
            } else if constexpr (std::is_same_v<T, RoomFeatureRef>) {
                const auto* definition = runtime_room(state, owner.room);
                if (!definition)
                    return false;
                const auto feature = std::find_if(
                    definition->features.begin(), definition->features.end(),
                    [&](const auto& value) { return value.identity.id == owner.feature_id; });
                return feature != definition->features.end() &&
                       has_inventory_id(feature->inventories, inventory.inventory_id);
            } else {
                const auto* definition = runtime_interactable(state, owner.interactable);
                if (!definition)
                    return false;
                const auto feature = std::find_if(
                    definition->features.begin(), definition->features.end(),
                    [&](const auto& value) { return value.identity.id == owner.feature_id; });
                return feature != definition->features.end() &&
                       has_inventory_id(feature->inventories, inventory.inventory_id);
            }
        },
        inventory.owner);
}

bool valid_interactable_location(const CompiledProject& project,
                                 const compiled::InteractableLocation& location) noexcept
{
    if (const auto* room = std::get_if<compiled::RoomLocation>(&location))
        return project.find_room(room->room) != nullptr;
    if (const auto* inventory = std::get_if<compiled::InventoryLocation>(&location))
        return project.find_inventory(inventory->inventory) != nullptr;
    return true;
}

bool valid_interactable_location(const CompiledProject& project, const SessionState& state,
                                 const compiled::InteractableLocation& location) noexcept
{
    if (const auto* room = std::get_if<compiled::RoomLocation>(&location))
        return runtime_room(state, room->room) != nullptr;
    if (const auto* inventory = std::get_if<compiled::InventoryLocation>(&location))
        return runtime_inventory_exists(project, state, inventory->inventory);
    return true;
}

std::optional<InteractableInstanceId>
inventory_interactable_owner(const compiled::InventoryRef& inventory) noexcept
{
    return std::visit(
        [](const auto& owner) -> std::optional<InteractableInstanceId> {
            using T = std::decay_t<decltype(owner)>;
            if constexpr (std::is_same_v<T, compiled::InteractableInventoryOwner>)
                return owner.interactable;
            else if constexpr (std::is_same_v<T, InteractableFeatureRef>)
                return owner.interactable;
            else
                return std::nullopt;
        },
        inventory.owner);
}

const compiled::DialogueLineSegment*
find_dialogue_line(const compiled::DialogueDefinition& dialogue,
                   const DialogueSegmentId& segment) noexcept
{
    for (const auto& block : dialogue.program.blocks) {
        const auto* sequence = std::get_if<compiled::DialogueSequenceBlock>(&block);
        if (sequence == nullptr)
            continue;
        for (const auto& item : sequence->segments) {
            const auto* line = std::get_if<compiled::DialogueLineSegment>(&item);
            if (line != nullptr && line->id == segment)
                return line;
        }
    }
    return nullptr;
}

bool has_dialogue_choice_edge(const compiled::DialogueDefinition& dialogue,
                              const DialogueEdgeId& edge) noexcept
{
    return std::any_of(dialogue.program.edges.begin(), dialogue.program.edges.end(),
                       [&edge](const compiled::DialogueEdge& item) {
                           const auto* choice = std::get_if<compiled::DialogueChoiceEdge>(&item);
                           return choice != nullptr && choice->id == edge;
                       });
}

template<class Key>
std::uint64_t history_count(const std::vector<std::pair<Key, std::uint64_t>>& values,
                            const Key& key) noexcept
{
    const auto found = std::find_if(values.begin(), values.end(),
                                    [&key](const auto& item) { return item.first == key; });
    return found == values.end() ? 0 : found->second;
}

template<class Key>
Result<void, Diagnostics> increment_history(std::vector<std::pair<Key, std::uint64_t>>& values,
                                            const Key& key)
{
    const auto found = std::find_if(values.begin(), values.end(),
                                    [&key](const auto& item) { return item.first == key; });
    if (found == values.end()) {
        values.emplace_back(key, 1);
        return Result<void, Diagnostics>::success();
    }
    if (found->second == std::numeric_limits<std::uint64_t>::max())
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.history_overflow", "Feature history counter cannot be incremented"));
    ++found->second;
    return Result<void, Diagnostics>::success();
}

bool valid_scene_log_origin(const CompiledProject& project,
                            const SceneTextLogOrigin& origin) noexcept
{
    const auto* scene = project.find_scene(origin.scene);
    if (scene == nullptr)
        return false;
    return std::any_of(scene->program.instructions.begin(), scene->program.instructions.end(),
                       [&origin](const compiled::SceneInstruction& instruction) {
                           const auto* text =
                               std::get_if<compiled::ShowTextInstruction>(&instruction);
                           return text != nullptr && text->id == origin.step;
                       });
}

bool valid_dialogue_line_origin(const CompiledProject& project,
                                const DialogueLineTextLogOrigin& origin) noexcept
{
    const auto* dialogue = project.find_dialogue(origin.dialogue);
    return dialogue != nullptr && find_dialogue_line(*dialogue, origin.segment) != nullptr;
}

bool valid_dialogue_choice_origin(const CompiledProject& project,
                                  const DialogueChoiceTextLogOrigin& origin) noexcept
{
    const auto* dialogue = project.find_dialogue(origin.dialogue);
    return dialogue != nullptr && has_dialogue_choice_edge(*dialogue, origin.edge);
}

bool valid_interaction_log_origin(const CompiledProject& project,
                                  const InteractionTextLogOrigin& origin) noexcept
{
    const auto* interaction = project.find_interaction(origin.interaction);
    if (interaction == nullptr)
        return false;
    const auto contains_notification = [&](const auto& self,
                                           const GameplayCommand& command) -> bool {
        if (command.id == origin.instruction &&
            std::holds_alternative<NotifyCommand>(command.value))
            return true;
        const auto* conditional = std::get_if<IfGameplayCommand>(&command.value);
        if (conditional == nullptr)
            return false;
        return std::ranges::any_of(conditional->then_commands,
                                   [&](const auto& child) { return self(self, child); }) ||
               std::ranges::any_of(conditional->else_commands,
                                   [&](const auto& child) { return self(self, child); });
    };
    return std::any_of(interaction->rules.begin(), interaction->rules.end(),
                       [&](const compiled::InteractionRule& rule) {
                           return std::ranges::any_of(
                               rule.program.instructions, [&](const auto& command) {
                                   return contains_notification(contains_notification, command);
                               });
                       });
}

bool text_log_kind_matches_origin(TextLogEntryKind kind, const TextLogOrigin& origin) noexcept
{
    switch (kind) {
    case TextLogEntryKind::Line:
        return std::holds_alternative<SceneTextLogOrigin>(origin) ||
               std::holds_alternative<DialogueLineTextLogOrigin>(origin);
    case TextLogEntryKind::Choice:
        return std::holds_alternative<DialogueChoiceTextLogOrigin>(origin);
    case TextLogEntryKind::Notification:
        return std::holds_alternative<InteractionTextLogOrigin>(origin) ||
               std::holds_alternative<SystemTextLogOrigin>(origin);
    }
    return false;
}

bool valid_text_log_origin(const CompiledProject& project, const TextLogOrigin& origin) noexcept
{
    return std::visit(
        [&project](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, SceneTextLogOrigin>)
                return valid_scene_log_origin(project, value);
            else if constexpr (std::is_same_v<T, DialogueLineTextLogOrigin>)
                return valid_dialogue_line_origin(project, value);
            else if constexpr (std::is_same_v<T, DialogueChoiceTextLogOrigin>)
                return valid_dialogue_choice_origin(project, value);
            else if constexpr (std::is_same_v<T, InteractionTextLogOrigin>)
                return valid_interaction_log_origin(project, value);
            else
                return true;
        },
        origin);
}

bool valid_background(const CompiledProject& project,
                      const compiled::BackgroundPresentation& background) noexcept
{
    return background.fit <= compiled::BackgroundFit::Center &&
           (!background.asset || project.find_asset(*background.asset) != nullptr);
}

bool valid_camera_view(const compiled::CameraView& view) noexcept
{
    return std::isfinite(view.center.x) && std::isfinite(view.center.y) &&
           std::isfinite(view.zoom) && view.zoom > 0.0 && std::isfinite(view.rotation_degrees);
}

bool valid_plane(PresentationPlane plane) noexcept { return plane <= PresentationPlane::Debug; }

bool valid_layout_policy(const MountedLayoutPolicy& policy) noexcept
{
    return valid_plane(policy.plane) && policy.clock <= LayoutClockDomain::UnscaledPresentation &&
           policy.input <= LayoutInputMode::Modal &&
           policy.gameplay_pause <= GameplayPausePolicy::PauseWhileVisible &&
           policy.visibility <= LayoutVisibility::Visible &&
           policy.escape_dismissal <= EscapeDismissalPolicy::Dismiss &&
           policy.during_modal_activity <= LayoutDuringModalActivity::Visible &&
           !policy.entrance_operation && !policy.exit_operation;
}

bool valid_layout_scale_overrides(const LayoutScaleOverrides& overrides) noexcept
{
    return (!overrides.ui || *overrides.ui <= LayoutScaleInheritance::Ignore) &&
           (!overrides.text || *overrides.text <= LayoutScaleInheritance::Ignore);
}

bool owner_matches_scene_key(const PresentationOwner& owner, const SceneActorKey& key) noexcept
{
    const auto* scene_owner = std::get_if<ScenePresentationOwner>(&owner);
    return scene_owner != nullptr && *scene_owner == key.owner;
}

bool valid_prop_bounds(const compiled::NormalizedRect& bounds) noexcept
{
    return std::isfinite(bounds.x) && std::isfinite(bounds.y) && std::isfinite(bounds.width) &&
           std::isfinite(bounds.height) && bounds.width >= 0.0 && bounds.height >= 0.0;
}

bool valid_scene_choice(const CompiledProject& project, const SceneChoiceState& state) noexcept
{
    const auto* scene = project.find_scene(state.scene);
    if (scene == nullptr || state.options.empty())
        return false;
    const compiled::ChoiceSceneInstruction* choice = nullptr;
    for (const auto& instruction : scene->program.instructions) {
        const auto* candidate = std::get_if<compiled::ChoiceSceneInstruction>(&instruction);
        if (candidate != nullptr && candidate->id == state.step) {
            choice = candidate;
            break;
        }
    }
    if (choice == nullptr)
        return false;
    std::vector<SceneChoiceOptionId> seen;
    for (const auto& option : state.options) {
        if (std::find(seen.begin(), seen.end(), option.option) != seen.end() ||
            std::none_of(choice->options.begin(), choice->options.end(),
                         [&option](const compiled::SceneChoiceOption& item) {
                             return item.id == option.option;
                         }))
            return false;
        seen.push_back(option.option);
    }
    return true;
}

bool valid_dialogue_choice(const CompiledProject& project,
                           const DialogueChoiceState& state) noexcept
{
    const auto* dialogue = project.find_dialogue(state.dialogue);
    if (dialogue == nullptr || state.options.empty())
        return false;
    const bool choice_block =
        std::any_of(dialogue->program.blocks.begin(), dialogue->program.blocks.end(),
                    [&state](const compiled::DialogueBlock& block) {
                        const auto* choice = std::get_if<compiled::DialogueChoiceBlock>(&block);
                        return choice != nullptr && choice->id == state.block;
                    });
    if (!choice_block)
        return false;
    std::vector<DialogueEdgeId> seen;
    for (const auto& option : state.options) {
        const bool exists =
            std::any_of(dialogue->program.edges.begin(), dialogue->program.edges.end(),
                        [&state, &option](const compiled::DialogueEdge& edge) {
                            const auto* choice = std::get_if<compiled::DialogueChoiceEdge>(&edge);
                            return choice != nullptr && choice->id == option.edge &&
                                   choice->from_block_id == state.block;
                        });
        if (!exists || option.markup > TextMarkup::ActiveText ||
            std::find(seen.begin(), seen.end(), option.edge) != seen.end())
            return false;
        seen.push_back(option.edge);
    }
    return true;
}

std::optional<SceneStepId> first_scene_step(const compiled::SceneDefinition& scene)
{
    if (scene.program.instructions.empty())
        return std::nullopt;
    return std::visit([](const auto& instruction) { return instruction.id; },
                      scene.program.instructions.front());
}

std::vector<compiled::SceneInputBinding>
initial_scene_inputs(const compiled::SceneDefinition& scene)
{
    std::vector<compiled::SceneInputBinding> inputs;
    inputs.reserve(scene.inputs.size());
    for (const auto& input : scene.inputs) {
        if (input.default_value)
            inputs.push_back({input.id, *input.default_value});
        else if (input.nullable)
            inputs.push_back({input.id, RuntimeValue{std::monostate{}}});
    }
    return inputs;
}

Result<FlowStack, Diagnostics> initial_flow_stack(const CompiledProject& project,
                                                  const FlowFrameId& frame_id)
{
    FlowStack stack;
    const bool valid = std::visit(
        [&project, &stack, &frame_id](const auto& id) {
            using T = std::decay_t<decltype(id)>;
            if constexpr (std::is_same_v<T, RoomId>) {
                if (project.find_room(id) == nullptr)
                    return false;
                stack.emplace_back(RoomTransitionFrame{
                    .frame_id = frame_id,
                    .source_room = std::nullopt,
                    .target_room = id,
                    .selected_exit = std::nullopt,
                    .kind = RoomTransitionKind::DirectedRoomChange,
                    .entry_cause = RoomEntryCause::Entrypoint,
                    .source_context = std::nullopt,
                    .position = {RoomTransitionStage::TargetCanEnter, 0},
                    .destination = NoReturnDestination{},
                    .rejection_stage = std::nullopt,
                    .command_results = {},
                });
                return true;
            } else if constexpr (std::is_same_v<T, SceneId>) {
                const auto* scene = project.find_scene(id);
                if (scene == nullptr)
                    return false;
                stack.emplace_back(SceneFrame{frame_id,
                                              id,
                                              {first_scene_step(*scene), {}},
                                              NoReturnDestination{},
                                              initial_scene_inputs(*scene),
                                              std::nullopt,
                                              std::nullopt,
                                              std::nullopt});
                return true;
            } else {
                const auto* dialogue = project.find_dialogue(id);
                if (dialogue == nullptr)
                    return false;
                std::vector<DialogueStageSlotRuntimeState> stage_slots;
                stage_slots.reserve(dialogue->stage_slots.size());
                for (const auto& slot : dialogue->stage_slots)
                    stage_slots.push_back({slot.id, slot.initial});
                std::vector<DialogueMediaSlotRuntimeState> media_slots;
                media_slots.reserve(dialogue->media_slots.size());
                for (const auto& slot : dialogue->media_slots)
                    media_slots.push_back({slot.id, slot.initial, slot.visible});
                stack.emplace_back(
                    DialogueFrame{frame_id,
                                  id,
                                  {dialogue->program.entry_block_id, std::nullopt, std::nullopt,
                                   DialogueFramePosition::Stage::EnterBlock, 0},
                                  std::move(stage_slots),
                                  std::move(media_slots),
                                  NoReturnDestination{},
                                  {}});
                return true;
            }
        },
        project.entrypoint());
    if (!valid)
        return Result<FlowStack, Diagnostics>::failure(Diagnostics{
            Diagnostic{.code = "execution.invalid_entrypoint",
                       .message = "Compiled project entrypoint cannot initialize a flow frame"}});
    return Result<FlowStack, Diagnostics>::success(std::move(stack));
}

Result<LayoutStateScopeOwner, Diagnostics>
resolve_layout_state_scope_owner(const SessionState& state, const PresentationOwner& mount_owner,
                                 LayoutStateScope scope)
{
    if (!state.presentation_owner_is_active(mount_owner) ||
        presentation_authority(mount_owner) != PresentationAuthority::Gameplay)
        return Result<LayoutStateScopeOwner, Diagnostics>::failure(feature_error(
            "runtime.layout_state_stale_mount", "Layout state references an inactive Mount owner"));

    switch (scope) {
    case LayoutStateScope::Visit: {
        const auto* owner = std::get_if<CurrentRoomPresentationOwner>(&mount_owner);
        if (!owner)
            return Result<LayoutStateScopeOwner, Diagnostics>::failure(
                feature_error("runtime.layout_state_scope_mismatch",
                              "Visit Layout state requires an Active Room Context-owned Mount"));
        return Result<LayoutStateScopeOwner, Diagnostics>::success(
            LayoutVisitStateOwner{owner->visit});
    }
    case LayoutStateScope::Room: {
        if (const auto* owner = std::get_if<CurrentRoomPresentationOwner>(&mount_owner))
            return Result<LayoutStateScopeOwner, Diagnostics>::success(
                LayoutRoomStateOwner{owner->room});
        if (const auto* owner = std::get_if<RoomPresentationOwner>(&mount_owner))
            return Result<LayoutStateScopeOwner, Diagnostics>::success(
                LayoutRoomStateOwner{owner->room});
        return Result<LayoutStateScopeOwner, Diagnostics>::failure(
            feature_error("runtime.layout_state_scope_mismatch",
                          "Room Layout state requires an Active Room Context or Room-owned Mount"));
    }
    case LayoutStateScope::Flow: {
        if (const auto* owner = std::get_if<ScenePresentationOwner>(&mount_owner))
            return Result<LayoutStateScopeOwner, Diagnostics>::success(
                LayoutFlowStateOwner{owner->invocation});
        if (const auto* owner = std::get_if<DialoguePresentationOwner>(&mount_owner))
            return Result<LayoutStateScopeOwner, Diagnostics>::success(
                LayoutFlowStateOwner{owner->invocation});
        else
            return Result<LayoutStateScopeOwner, Diagnostics>::failure(
                feature_error("runtime.layout_state_scope_mismatch",
                              "Flow Layout state requires a Flow-owned Mount"));
    }
    case LayoutStateScope::Session:
        return Result<LayoutStateScopeOwner, Diagnostics>::success(
            LayoutSessionStateOwner{state.presentation_session_id()});
    }
    return Result<LayoutStateScopeOwner, Diagnostics>::failure(
        feature_error("runtime.layout_state_scope_invalid", "Layout state scope is invalid"));
}

std::optional<LayoutStateScope> layout_state_scope(const LayoutStateScopeOwner& owner) noexcept
{
    return std::visit(
        [](const auto& scoped) -> std::optional<LayoutStateScope> {
            using T = std::decay_t<decltype(scoped)>;
            if constexpr (std::is_same_v<T, LayoutVisitStateOwner>)
                return LayoutStateScope::Visit;
            else if constexpr (std::is_same_v<T, LayoutRoomStateOwner>)
                return LayoutStateScope::Room;
            else if constexpr (std::is_same_v<T, LayoutFlowStateOwner>)
                return LayoutStateScope::Flow;
            else if constexpr (std::is_same_v<T, LayoutSessionStateOwner>)
                return LayoutStateScope::Session;
            else
                return std::nullopt;
        },
        owner);
}

bool layout_state_slot_applies_to_mount(const SessionState& state, const LayoutStateSlot& slot,
                                        const PresentationOwner& mount_owner)
{
    const auto scope = layout_state_scope(slot.scope_owner);
    if (!scope)
        return false;
    auto resolved = resolve_layout_state_scope_owner(state, mount_owner, *scope);
    return resolved && *resolved.value_if() == slot.scope_owner;
}

} // namespace

Result<SessionState, Diagnostics> SessionState::create(const CompiledProject& project)
{
    const auto presentation_session =
        allocate_process_identity<PresentationSessionId>(g_next_presentation_session_id);
    const auto shell_presentation_scope =
        allocate_process_identity<ShellPresentationScopeId>(g_next_shell_presentation_scope_id);
    if (!presentation_session || !shell_presentation_scope)
        return Result<SessionState, Diagnostics>::failure(
            feature_error("runtime.presentation_identity_exhausted",
                          "Presentation session or shell-scope identities are exhausted"));

    auto stack = initial_flow_stack(project, FlowFrameId{1});
    auto* initial_stack = stack.value_if();
    if (initial_stack == nullptr)
        return Result<SessionState, Diagnostics>::failure(stack.error());
    std::vector<RuntimeRoomConfiguration> rooms;
    rooms.reserve(project.rooms().size());
    for (const auto& definition : project.rooms()) {
        rooms.push_back(RuntimeRoomConfiguration{
            definition.identity.id,
            true,
            CompiledRoomConfigurationSource{definition.identity.id},
            std::nullopt,
            RuntimeInstanceProvenance{RuntimeInstanceProvenanceKind::Declared, std::nullopt,
                                      std::nullopt},
            definition,
            std::nullopt,
            {},
            {},
            {}});
    }

    std::vector<RuntimeInteractableConfiguration> interactable_configurations;
    interactable_configurations.reserve(project.interactable_instances().size());
    std::vector<InteractableState> interactables;
    interactables.reserve(project.interactable_instances().size());
    for (const auto& declaration : project.interactable_instances()) {
        const auto* definition = project.find_interactable_definition(declaration.definition);
        if (definition == nullptr || !valid_interactable_location(project, declaration.location))
            return Result<SessionState, Diagnostics>::failure(
                feature_error("runtime.invalid_interactable_location",
                              "Interactable Instance declaration is unresolved"));
        auto effective_definition =
            realize_declared_interactable_configuration(*definition, declaration);
        interactable_configurations.push_back(RuntimeInteractableConfiguration{
            declaration.id, true, CompiledInteractableConfigurationSource{declaration.definition},
            std::nullopt,
            RuntimeInstanceProvenance{RuntimeInstanceProvenanceKind::Declared, std::nullopt,
                                      std::nullopt},
            std::move(effective_definition), std::nullopt});
        interactables.push_back(InteractableState{declaration.id, declaration.location,
                                                  declaration.enabled, declaration.visible,
                                                  declaration.quantity, std::nullopt});
    }
    std::vector<RuntimeCharacterConfiguration> character_configurations;
    character_configurations.reserve(project.characters().size());
    std::vector<CharacterWorldState> characters;
    characters.reserve(project.characters().size());
    for (const auto& definition : project.characters()) {
        if (const auto* placed =
                std::get_if<compiled::RoomLocation>(&definition.initial_world_state.location);
            placed && project.find_room(placed->room) == nullptr)
            return Result<SessionState, Diagnostics>::failure(
                feature_error("runtime.invalid_character_location",
                              "Character initial Room Location is unresolved"));
        character_configurations.push_back(RuntimeCharacterConfiguration{
            definition.identity.id, true,
            CompiledCharacterConfigurationSource{definition.identity.id}, std::nullopt,
            RuntimeInstanceProvenance{RuntimeInstanceProvenanceKind::Declared, std::nullopt,
                                      std::nullopt},
            definition, std::nullopt});
        characters.push_back(CharacterWorldState{
            definition.identity.id, definition.initial_world_state.location,
            definition.initial_world_state.enabled, definition.initial_world_state.visible});
    }
    SessionState state(FlowMode{}, std::move(*initial_stack), std::move(rooms),
                       std::move(character_configurations), std::move(interactable_configurations),
                       std::move(characters), std::move(interactables), 2, *presentation_session,
                       *shell_presentation_scope);
    if (const auto* spatial = project.spatial())
        for (const auto& mount : spatial->session_stages) {
            auto mounted = state.upsert_mounted_stage(
                project, {{state.session_presentation_owner(), mount.slot},
                          mount.stage,
                          mount.order,
                          mount.bounds,
                          mount.visible,
                          mount.admits_input,
                          mount.during_modal_activity});
            if (!mounted)
                return Result<SessionState, Diagnostics>::failure(std::move(mounted).error());
        }
    return Result<SessionState, Diagnostics>::success(std::move(state));
}

Result<RoomVisitInstanceId, Diagnostics> SessionState::allocate_room_visit_instance_id()
{
    const auto id = allocate_process_identity<RoomVisitInstanceId>(g_next_room_visit_instance_id);
    return id ? Result<RoomVisitInstanceId, Diagnostics>::success(*id)
              : Result<RoomVisitInstanceId, Diagnostics>::failure(
                    feature_error("runtime.room_visit_instance_exhausted",
                                  "Room visit instance identities are exhausted"));
}

std::uint64_t SessionState::next_random_u64() noexcept
{
    return advance_session_random(m_random_state);
}

double SessionState::next_random_unit() noexcept
{
    return advance_session_random_unit(m_random_state);
}

Result<std::int64_t, Diagnostics> SessionState::next_random_integer(std::int64_t minimum,
                                                                    std::int64_t maximum)
{
    if (minimum > maximum)
        return Result<std::int64_t, Diagnostics>::failure(feature_error(
            "runtime.invalid_random_range", "Random integer minimum cannot exceed maximum"));

    constexpr std::uint64_t sign_bit = std::uint64_t{1} << 63U;
    const auto ordered = [](std::int64_t value) {
        return std::bit_cast<std::uint64_t>(value) ^ sign_bit;
    };
    const std::uint64_t lower = ordered(minimum);
    const std::uint64_t upper = ordered(maximum);
    const std::uint64_t span = upper - lower + 1U;
    if (span == 0U)
        return Result<std::int64_t, Diagnostics>::success(
            std::bit_cast<std::int64_t>(next_random_u64()));

    const std::uint64_t threshold = (std::uint64_t{0} - span) % span;
    std::uint64_t draw = 0;
    do {
        draw = next_random_u64();
    } while (draw < threshold);
    const std::uint64_t result_bits = (lower + draw % span) ^ sign_bit;
    return Result<std::int64_t, Diagnostics>::success(std::bit_cast<std::int64_t>(result_bits));
}

Result<void, Diagnostics> SessionState::advance_time(std::chrono::milliseconds elapsed)
{
    if (elapsed.count() < 0)
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_elapsed_time", "Elapsed logical time cannot be negative"));
    if (elapsed.count() > std::chrono::milliseconds::max().count() - m_play_time.count())
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.elapsed_time_overflow", "Logical play time would overflow"));

    auto timers = m_logical_timers;
    auto completions = m_pending_timer_completions;
    for (auto& timer : timers) {
        if (elapsed < timer.remaining) {
            timer.remaining -= elapsed;
            continue;
        }

        if (!timer.repeat_interval) {
            completions.push_back(LogicalTimerCompletion{timer.id, 1});
            timer.remaining = std::chrono::milliseconds{-1};
            continue;
        }

        const auto beyond_first = elapsed - timer.remaining;
        const auto interval = *timer.repeat_interval;
        const auto extra = static_cast<std::uint64_t>(beyond_first.count() / interval.count());
        if (extra == std::numeric_limits<std::uint64_t>::max())
            return Result<void, Diagnostics>::failure(feature_error(
                "runtime.timer_completion_overflow", "Logical timer occurrence count overflowed"));
        const auto occurrences = extra + 1;
        const auto remainder = beyond_first.count() % interval.count();
        timer.remaining =
            remainder == 0 ? interval : std::chrono::milliseconds{interval.count() - remainder};
        const auto existing = std::find_if(
            completions.begin(), completions.end(),
            [&timer](const LogicalTimerCompletion& item) { return item.id == timer.id; });
        if (existing != completions.end()) {
            if (occurrences > std::numeric_limits<std::uint64_t>::max() - existing->occurrences)
                return Result<void, Diagnostics>::failure(
                    feature_error("runtime.timer_completion_overflow",
                                  "Logical timer occurrence count overflowed"));
            existing->occurrences += occurrences;
        } else {
            completions.push_back(LogicalTimerCompletion{timer.id, occurrences});
        }
    }
    timers.erase(
        std::remove_if(timers.begin(), timers.end(),
                       [](const LogicalTimer& timer) { return timer.remaining.count() < 0; }),
        timers.end());

    m_play_time += elapsed;
    m_logical_timers = std::move(timers);
    m_pending_timer_completions = std::move(completions);
    return Result<void, Diagnostics>::success();
}

Result<LogicalTimerId, Diagnostics>
SessionState::start_logical_timer(std::chrono::milliseconds initial_duration,
                                  std::optional<std::chrono::milliseconds> repeat_interval)
{
    if (initial_duration.count() < 0 || (repeat_interval && repeat_interval->count() <= 0))
        return Result<LogicalTimerId, Diagnostics>::failure(feature_error(
            "runtime.invalid_logical_timer",
            "Logical timers require a nonnegative duration and a positive repeat interval"));
    if (m_next_logical_timer_id == 0)
        return Result<LogicalTimerId, Diagnostics>::failure(feature_error(
            "runtime.logical_timer_id_exhausted", "Logical timer identifiers are exhausted"));
    const LogicalTimerId id{m_next_logical_timer_id++};
    m_logical_timers.push_back(LogicalTimer{id, initial_duration, repeat_interval});
    return Result<LogicalTimerId, Diagnostics>::success(id);
}

bool SessionState::cancel_logical_timer(const LogicalTimerId& id) noexcept
{
    const auto found = std::find_if(m_logical_timers.begin(), m_logical_timers.end(),
                                    [&id](const LogicalTimer& timer) { return timer.id == id; });
    if (found == m_logical_timers.end())
        return false;
    m_logical_timers.erase(found);
    return true;
}

std::vector<LogicalTimerCompletion> SessionState::take_timer_completions() noexcept
{
    auto completions = std::move(m_pending_timer_completions);
    m_pending_timer_completions.clear();
    return completions;
}

const RuntimeValue* SessionState::property_override(const PropertyTargetRef& target,
                                                    const PropertyId& property) const noexcept
{
    const auto found =
        std::find_if(m_property_overrides.begin(), m_property_overrides.end(),
                     [&target, &property](const PropertyOverride& value) {
                         return value.target() == target && value.property_id() == property;
                     });
    return found == m_property_overrides.end() ? nullptr : &found->value();
}

void SessionState::store_property_override(PropertyOverride value)
{
    const auto found = std::find_if(m_property_overrides.begin(), m_property_overrides.end(),
                                    [&value](const PropertyOverride& current) {
                                        return current.target() == value.target() &&
                                               current.property_id() == value.property_id();
                                    });
    if (found == m_property_overrides.end())
        m_property_overrides.push_back(std::move(value));
    else
        *found = std::move(value);
}

void SessionState::erase_property_override(const PropertyTargetRef& target,
                                           const PropertyId& property) noexcept
{
    const auto found =
        std::find_if(m_property_overrides.begin(), m_property_overrides.end(),
                     [&target, &property](const PropertyOverride& value) {
                         return value.target() == target && value.property_id() == property;
                     });
    if (found != m_property_overrides.end())
        m_property_overrides.erase(found);
}

std::optional<CurrentRoomPresentationOwner>
SessionState::current_room_presentation_owner() const noexcept
{
    if (!m_room_visit || !m_room_visit_instance)
        return std::nullopt;
    return CurrentRoomPresentationOwner{*m_room_visit_instance, m_room_visit->room};
}

bool SessionState::presentation_owner_is_active(const PresentationOwner& owner) const noexcept
{
    return std::visit(
        [this](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, ScenePresentationOwner>) {
                return std::any_of(
                    m_flow_stack.begin(), m_flow_stack.end(), [&value](const auto& f) {
                        const auto* scene = std::get_if<SceneFrame>(&f);
                        return scene != nullptr && scene->frame_id == value.invocation &&
                               scene->scene == value.scene;
                    });
            } else if constexpr (std::is_same_v<T, DialoguePresentationOwner>) {
                return std::any_of(
                    m_flow_stack.begin(), m_flow_stack.end(), [&value](const auto& f) {
                        const auto* dialogue = std::get_if<DialogueFrame>(&f);
                        return dialogue != nullptr && dialogue->frame_id == value.invocation &&
                               dialogue->dialogue == value.dialogue;
                    });
            } else if constexpr (std::is_same_v<T, CurrentRoomPresentationOwner>) {
                const auto current = current_room_presentation_owner();
                return current && *current == value;
            } else if constexpr (std::is_same_v<T, RoomPresentationOwner>) {
                return m_room_visit && m_room_visit->room == value.room;
            } else if constexpr (std::is_same_v<T, SessionPresentationOwner>) {
                return value.session == m_presentation_session;
            } else if constexpr (std::is_same_v<T, ContinuousStagePresentationOwner>) {
                return m_continuous_stages.contains(value.stage);
            } else {
                return value.scope == m_shell_presentation_scope;
            }
        },
        owner);
}

Result<void, Diagnostics>
SessionState::validate_presentation_owner(const PresentationOwner& owner) const
{
    const bool valid = std::visit(
        [this](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, RoomPresentationOwner>)
                return true;
            else if constexpr (std::is_same_v<T, SessionPresentationOwner>)
                return value.session == m_presentation_session;
            else if constexpr (std::is_same_v<T, ShellPresentationOwner>)
                return value.scope == m_shell_presentation_scope;
            else
                return presentation_owner_is_active(PresentationOwner{value});
        },
        owner);
    return valid ? Result<void, Diagnostics>::success()
                 : Result<void, Diagnostics>::failure(feature_error(
                       "runtime.invalid_presentation_owner",
                       "Presentation owner is stale, inactive, or belongs to another session"));
}

Result<void, Diagnostics>
SessionState::validate_presentation_owner(const CompiledProject& project,
                                          const PresentationOwner& owner) const
{
    auto valid = validate_presentation_owner(owner);
    if (!valid)
        return valid;
    const auto* room_owner = std::get_if<RoomPresentationOwner>(&owner);
    if (room_owner != nullptr && runtime_room(*this, room_owner->room) == nullptr)
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_presentation_owner", "Presentation owner references a missing Room"));
    return Result<void, Diagnostics>::success();
}

void SessionState::remove_presentation_owned_by(const PresentationOwner& owner) noexcept
{
    std::erase_if(m_cinematics, [&owner](const auto& value) { return value.owner == owner; });
    std::erase_if(m_desired_mounted_stages,
                  [&owner](const auto& mount) { return mount.key.owner == owner; });
    std::erase_if(m_stage_desired,
                  [&owner](const auto& value) { return value.first.mount.owner == owner; });
    if (const auto* continuous = std::get_if<ContinuousStagePresentationOwner>(&owner))
        m_inherited_stage_cameras.erase(continuous->stage);
    std::erase_if(m_stage_cameras, [&owner](const auto& value) {
        return value.first.selection_owner == owner || value.first.mount.owner == owner;
    });
    std::erase_if(m_stage_lights,
                  [&owner](const auto& value) { return value.first.mount.owner == owner; });
    std::erase_if(m_stage_parameters,
                  [&owner](const auto& value) { return value.first.mount.owner == owner; });
    std::erase_if(m_stage_audio,
                  [&owner](const auto& value) { return value.first.mount.owner == owner; });
    std::erase_if(m_stage_camera_lenses,
                  [&owner](const auto& value) { return value.first.mount.owner == owner; });
    std::erase_if(m_stage_particle_emitting,
                  [&owner](const auto& value) { return value.first.mount.owner == owner; });
    std::erase_if(m_stage_audio_triggers,
                  [&owner](const auto& value) { return value.first.mount.owner == owner; });
    std::erase_if(m_stage_blur_reservations,
                  [&owner](const auto& value) { return value.mount.owner == owner; });
    std::erase_if(m_stage_motion,
                  [&owner](const auto& value) { return value.first.mount.owner == owner; });
    std::erase_if(m_controlled_playback,
                  [&owner](const auto& value) { return value.first.mount.owner == owner; });
    std::erase_if(m_model_motion_phases,
                  [&owner](const auto& value) { return value.first.mount.owner == owner; });
    std::erase_if(m_model_playback,
                  [&owner](const auto& value) { return value.first.mount.owner == owner; });
    std::erase_if(m_stage_composition_inputs,
                  [&owner](const auto& value) { return value.first.mount.owner == owner; });
    std::erase_if(m_stage_composition_input_writes,
                  [&owner](const auto& value) { return value.first.mount.owner == owner; });
    std::erase_if(m_stage_channel_writes,
                  [&owner](const auto& value) { return value.first.mount.owner == owner; });
    std::erase_if(m_motion_selections,
                  [&owner](const auto& value) { return value.owner == owner; });
    std::erase_if(m_material_selections,
                  [&owner](const auto& value) { return value.owner == owner; });
    std::erase_if(m_stage_features,
                  [&owner](const auto& value) { return value.first.mount.owner == owner; });
    std::erase_if(m_material_parameters,
                  [&owner](const auto& value) { return value.owner == owner; });
    std::erase_if(m_postprocess_effects,
                  [&owner](const auto& value) { return value.owner == owner; });
    std::erase_if(m_mounted_layouts, [&owner](const auto& value) { return value.owner == owner; });
    std::erase_if(m_layout_state_slots, [&owner](const LayoutStateSlot& slot) {
        return std::visit(
            [&](const auto& scoped) {
                using T = std::decay_t<decltype(scoped)>;
                if constexpr (std::is_same_v<T, LayoutVisitStateOwner>) {
                    const auto* current = std::get_if<CurrentRoomPresentationOwner>(&owner);
                    return current && current->visit == scoped.visit;
                } else if constexpr (std::is_same_v<T, LayoutRoomStateOwner>) {
                    const auto* room = std::get_if<RoomPresentationOwner>(&owner);
                    return room && room->room == scoped.room;
                } else if constexpr (std::is_same_v<T, LayoutFlowStateOwner>) {
                    const auto* flow = std::get_if<ScenePresentationOwner>(&owner);
                    const auto* dialogue = std::get_if<DialoguePresentationOwner>(&owner);
                    return (flow && flow->invocation == scoped.flow) ||
                           (dialogue && dialogue->invocation == scoped.flow);
                } else {
                    const auto* session = std::get_if<SessionPresentationOwner>(&owner);
                    return session && session->session == scoped.session;
                }
            },
            slot.scope_owner);
    });
    std::erase_if(m_desired_audio, [&owner](const auto& value) { return value.owner == owner; });
    std::erase_if(m_desired_audio_filters, [&owner](const auto& value) {
        const auto* instance = std::get_if<AudioFilterInstanceTarget>(&value.target);
        return value.owner == owner || (instance && instance->instance_owner == owner);
    });
    std::erase_if(m_audio_filter_transitions, [&owner](const auto& hint) {
        const auto* instance = std::get_if<AudioFilterInstanceTarget>(&hint.target);
        return (hint.to && hint.to->owner == owner) ||
               (instance && instance->instance_owner == owner);
    });
}

const DesiredMountedStage* SessionState::mounted_stage(const StageMountKey& key) const
{
    const auto found = std::ranges::find(m_desired_mounted_stages, key, &DesiredMountedStage::key);
    return found == m_desired_mounted_stages.end() ? nullptr : &*found;
}

Result<void, Diagnostics> SessionState::remove_mounted_stage(const StageMountKey& key)
{
    if (!valid_dynamic_stage_owner(key.owner))
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.invalid_mounted_stage", "Invalid dynamic Stage mount owner"));
    auto valid = validate_presentation_owner(key.owner);
    if (!valid)
        return valid;
    if (!mounted_stage(key))
        return Result<void, Diagnostics>::success();
    std::erase_if(m_desired_mounted_stages, [&](const auto& mount) { return mount.key == key; });
    std::erase_if(m_stage_desired, [&](const auto& entry) { return entry.first.mount == key; });
    std::erase_if(m_stage_cameras, [&](const auto& entry) { return entry.first.mount == key; });
    std::erase_if(m_stage_lights, [&](const auto& entry) { return entry.first.mount == key; });
    std::erase_if(m_stage_parameters, [&](const auto& entry) { return entry.first.mount == key; });
    std::erase_if(m_stage_audio, [&](const auto& entry) { return entry.first.mount == key; });
    std::erase_if(m_stage_camera_lenses,
                  [&](const auto& entry) { return entry.first.mount == key; });
    std::erase_if(m_stage_particle_emitting,
                  [&](const auto& entry) { return entry.first.mount == key; });
    std::erase_if(m_stage_audio_triggers,
                  [&](const auto& entry) { return entry.first.mount == key; });
    std::erase_if(m_stage_blur_reservations, [&](const auto& entry) { return entry.mount == key; });
    std::erase_if(m_stage_motion, [&](const auto& entry) { return entry.first.mount == key; });
    std::erase_if(m_controlled_playback,
                  [&](const auto& entry) { return entry.first.mount == key; });
    std::erase_if(m_model_motion_phases,
                  [&](const auto& entry) { return entry.first.mount == key; });
    std::erase_if(m_model_playback, [&](const auto& entry) { return entry.first.mount == key; });
    std::erase_if(m_stage_composition_inputs,
                  [&](const auto& entry) { return entry.first.mount == key; });
    std::erase_if(m_stage_composition_input_writes,
                  [&](const auto& entry) { return entry.first.mount == key; });
    std::erase_if(m_stage_channel_writes,
                  [&](const auto& entry) { return entry.first.mount == key; });
    std::erase_if(m_stage_features, [&](const auto& entry) { return entry.first.mount == key; });
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::upsert_mounted_stage(const CompiledProject& project,
                                                             DesiredMountedStage mount)
{
    auto valid = validate_presentation_owner(project, mount.key.owner);
    if (!valid)
        return valid;
    const auto& owner = mount.key.owner;
    const auto* spatial = project.spatial();
    if (!valid_dynamic_stage_owner(owner) || !spatial ||
        !valid_dynamic_stage_target(*spatial, mount.stage) ||
        mount.during_modal_activity > StageDuringModalActivity::Visible ||
        (mount.bounds && !valid_stage_mount_bounds(*mount.bounds)))
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_mounted_stage", "Invalid Stage mount owner, target, or bounds"));
    const auto found =
        std::ranges::find(m_desired_mounted_stages, mount.key, &DesiredMountedStage::key);
    if (found != m_desired_mounted_stages.end()) {
        mount.mount_sequence = found->mount_sequence;
        if (found->stage != mount.stage) {
            const auto key = mount.key;
            std::erase_if(m_stage_desired,
                          [&](const auto& entry) { return entry.first.mount == key; });
            std::erase_if(m_stage_cameras,
                          [&](const auto& entry) { return entry.first.mount == key; });
            std::erase_if(m_stage_lights,
                          [&](const auto& entry) { return entry.first.mount == key; });
            std::erase_if(m_stage_parameters,
                          [&](const auto& entry) { return entry.first.mount == key; });
            std::erase_if(m_stage_audio,
                          [&](const auto& entry) { return entry.first.mount == key; });
            std::erase_if(m_stage_camera_lenses,
                          [&](const auto& entry) { return entry.first.mount == key; });
            std::erase_if(m_stage_particle_emitting,
                          [&](const auto& entry) { return entry.first.mount == key; });
            std::erase_if(m_stage_audio_triggers,
                          [&](const auto& entry) { return entry.first.mount == key; });
            std::erase_if(m_stage_blur_reservations,
                          [&](const auto& entry) { return entry.mount == key; });
            std::erase_if(m_stage_motion,
                          [&](const auto& entry) { return entry.first.mount == key; });
            std::erase_if(m_controlled_playback,
                          [&](const auto& entry) { return entry.first.mount == key; });
            std::erase_if(m_model_motion_phases,
                          [&](const auto& entry) { return entry.first.mount == key; });
            std::erase_if(m_model_playback,
                          [&](const auto& entry) { return entry.first.mount == key; });
            std::erase_if(m_stage_composition_inputs,
                          [&](const auto& entry) { return entry.first.mount == key; });
            std::erase_if(m_stage_composition_input_writes,
                          [&](const auto& entry) { return entry.first.mount == key; });
            std::erase_if(m_stage_channel_writes,
                          [&](const auto& entry) { return entry.first.mount == key; });
            std::erase_if(m_stage_features,
                          [&](const auto& entry) { return entry.first.mount == key; });
        }
        *found = std::move(mount);
    } else {
        mount.mount_sequence = m_desired_mounted_stages.empty()
                                   ? 0
                                   : m_desired_mounted_stages.back().mount_sequence + 1;
        m_desired_mounted_stages.push_back(std::move(mount));
    }
    return Result<void, Diagnostics>::success();
}

void SessionState::reconcile_continuous_stages(const CompiledProject& project, const RoomId& room,
                                               bool reset)
{
    std::set<StageId> next;
    if (const auto* spatial = project.spatial()) {
        const auto record = std::ranges::find(m_runtime_rooms, room, &RuntimeRoomConfiguration::id);
        const auto* configuration =
            record == m_runtime_rooms.end() ? nullptr : &record->effective_configuration();
        if (const auto* mounts = room_configuration_mounts(*spatial, room, configuration))
            for (const auto& mount : *mounts)
                if (std::holds_alternative<ContinuousStagePresentationOwner>(
                        normalize_configured_room_mount(*spatial, RoomPresentationOwner{room},
                                                        mount)
                            .owner))
                    next.insert(mount.stage);
    }
    for (const auto& stage : m_continuous_stages)
        if (reset || !next.contains(stage))
            remove_presentation_owned_by(ContinuousStagePresentationOwner{stage});
    m_continuous_stages = std::move(next);
}

Vec3 SessionState::inherited_camera_offset(const StageNodeKey& key) const
{
    const auto* continuous = std::get_if<ContinuousStagePresentationOwner>(&key.mount.owner);
    const auto found = continuous ? m_inherited_stage_cameras.find(continuous->stage)
                                  : m_inherited_stage_cameras.end();
    return found != m_inherited_stage_cameras.end() && found->second.value.camera == key.address
               ? found->second.value.position_offset.value_or(Vec3{})
               : Vec3{};
}

bool SessionState::adopt_inherited_stage_cameras(const StageSnapshot& published)
{
    bool changed = false;
    for (const auto& stage : published.stages) {
        const auto* owner = std::get_if<ContinuousStagePresentationOwner>(&stage.key.owner);
        if (!owner || !stage.inherited_camera || !m_continuous_stages.contains(owner->stage))
            continue;
        const auto [entry, fresh] = m_inherited_stage_cameras.try_emplace(owner->stage);
        // A fresh baseline is re-derived on Load, so storing it is not a durable change.
        changed |= !fresh && entry->second.value != *stage.inherited_camera;
        entry->second = {*stage.inherited_camera, m_room_visit_instance};
    }
    return changed;
}

void SessionState::seed_outgoing_inherited_camera(const MountedStage& source)
{
    const auto* owner = std::get_if<ContinuousStagePresentationOwner>(&source.key.owner);
    if (owner && source.inherited_camera && source.reset == m_continuous_reset &&
        m_continuous_stages.contains(owner->stage))
        m_inherited_stage_cameras.try_emplace(
            owner->stage, InheritedStageCameraRecord{*source.inherited_camera, std::nullopt});
}

void SessionState::consume_inherited_camera_offset(const StageNodeKey& key)
{
    const auto* continuous = std::get_if<ContinuousStagePresentationOwner>(&key.mount.owner);
    if (!continuous)
        return;
    const auto found = m_inherited_stage_cameras.find(continuous->stage);
    if (found == m_inherited_stage_cameras.end() || found->second.value.camera != key.address)
        return;
    found->second.value.position_offset.reset();
    // The new position belongs to this visit, so a handoff must not move it.
    found->second.visit = m_room_visit_instance;
}

Result<void, Diagnostics> SessionState::set_stage_node_transform(const CompiledProject& project,
                                                                 StageNodeKey key,
                                                                 TransformOverride value,
                                                                 bool keep_inherited_offset)
{
    auto owner = validate_presentation_owner(project, key.mount.owner);
    if (!owner)
        return owner;
    if (!valid_stage_node_address(key.address) || !valid_stage_transform_override(value) ||
        (project.spatial() && !valid_continuous_stage_node(*project.spatial(), key)))
        return Result<void, Diagnostics>::failure(feature_error(
            "spatial.invalid_desired_transform", "Invalid Stage Node address or transform"));
    const auto existing = m_stage_desired.find(key);
    const bool writes_position = value.position || value == TransformOverride{} ||
                                 (existing != m_stage_desired.end() && existing->second.position);
    if (writes_position && !keep_inherited_offset)
        consume_inherited_camera_offset(key);
    if (value == TransformOverride{})
        m_stage_desired.erase(key);
    else
        m_stage_desired.insert_or_assign(std::move(key), std::move(value));
    return Result<void, Diagnostics>::success();
}

namespace {
std::optional<StageId> resolve_mounted_stage(const CompiledProject& project,
                                             const SessionState& state, const StageMountKey& key)
{
    const auto* spatial = project.spatial();
    if (!spatial)
        return std::nullopt;
    std::optional<StageId> stage_id;
    if (const auto* mounted = state.mounted_stage(key))
        stage_id = mounted->stage;
    else if (const auto* continuous = std::get_if<ContinuousStagePresentationOwner>(&key.owner)) {
        if (key != continuous_stage_mount_key(continuous->stage))
            return std::nullopt;
        stage_id = continuous->stage;
    } else {
        const auto room = std::visit(
            [&](const auto& value) -> std::optional<RoomId> {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, CurrentRoomPresentationOwner> ||
                              std::is_same_v<T, RoomPresentationOwner>)
                    return value.room;
                else if constexpr (std::is_same_v<T, ScenePresentationOwner>) {
                    if (const auto* scene = project.find_scene(value.scene))
                        if (const auto* staged =
                                std::get_if<compiled::StagedRoomSceneStage>(&scene->stage))
                            return staged->room;
                }
                return std::nullopt;
            },
            key.owner);
        if (room)
            if (const auto* mounts =
                    room_configuration_mounts(*spatial, *room, runtime_room(state, *room))) {
                const auto mount = std::ranges::find(*mounts, key.slot, &RoomStageMount::slot);
                if (mount != mounts->end())
                    stage_id = mount->stage;
            }
    }
    if (!stage_id)
        return std::nullopt;
    const auto stage = spatial->stages.find(*stage_id);
    if (stage == spatial->stages.end())
        return std::nullopt;
    return stage_id;
}

std::optional<StageId> resolve_authored_stage(const CompiledProject& project,
                                              const SessionState& state, const StageNodeKey& key)
{
    const auto* spatial = project.spatial();
    if (!spatial || !valid_stage_node_address(key.address) ||
        (std::holds_alternative<ContinuousStagePresentationOwner>(key.mount.owner) &&
         !state.mounted_stage(key.mount) && !valid_continuous_stage_node(*spatial, key)))
        return std::nullopt;
    return resolve_mounted_stage(project, state, key.mount);
}

std::optional<StageId> resolve_authored_world_stage(const CompiledProject& project,
                                                    const SessionState& state,
                                                    const StageNodeKey& key)
{
    auto stage_id = resolve_authored_stage(project, state, key);
    if (!stage_id)
        return std::nullopt;
    const auto& stages = project.spatial()->stages;
    const auto stage = stages.find(*stage_id);
    if (stage == stages.end() || stage->second.space != StageSpace::World3D)
        return std::nullopt;
    return stage_id;
}

const StageNode* resolve_authored_world_node(const CompiledProject& project,
                                             const SessionState& state, const StageNodeKey& key)
{
    const auto stage_id = resolve_authored_world_stage(project, state, key);
    return stage_id
               ? find_mounted_stage_node(*project.spatial(),
                                         RoomStageMount{key.mount.slot, *stage_id}, key.address)
               : nullptr;
}

struct BoundNode {
    std::vector<StageAttachment> attachments;
    std::vector<AmbientMotionEntry> motion;
    bool flatten = false;
};

// Composition bindings can differ for each occurrence, so this returns the bound Node.
Result<std::optional<BoundNode>, Diagnostics> resolve_bound_node(const CompiledProject& project,
                                                                 const SessionState& state,
                                                                 const StageNodeKey& key)
{
    using Result = core::Result<std::optional<BoundNode>, Diagnostics>;
    const auto stage_id = resolve_authored_stage(project, state, key);
    if (!stage_id)
        return Result::success(std::nullopt);
    const auto found = [](const auto* node) {
        return Result::success(
            node ? std::optional{BoundNode{node->attachments, node->motion, node->flatten}}
                 : std::nullopt);
    };
    if (key.address.composition_instances.empty())
        return found(find_mounted_stage_node(
            *project.spatial(), RoomStageMount{key.mount.slot, *stage_id}, key.address));
    StageOccurrences empty;
    auto expanded = empty.prepare_with_composition_inputs(
        *project.spatial(), {{key.mount, *stage_id}},
        property_bound_stage(project, state, key.mount, *stage_id),
        state.stage_composition_inputs());
    if (!expanded)
        return Result::failure(expanded.error());
    return found(expanded.value().resolve(key));
}
} // namespace

Result<void, Diagnostics> SessionState::set_stage_node_light(const CompiledProject& project,
                                                             StageNodeKey key, LightOverride patch)
{
    return set_stage_node_light(project, std::move(key), std::move(patch),
                                LightOverridePolicy::Strict);
}

Result<void, Diagnostics> SessionState::set_stage_node_light(const CompiledProject& project,
                                                             StageNodeKey key, LightOverride patch,
                                                             LightOverridePolicy policy)
{
    auto owner = validate_presentation_owner(project, key.mount.owner);
    if (!owner)
        return owner;
    const auto invalid = [] {
        return Result<void, Diagnostics>::failure(feature_error(
            "spatial.invalid_desired_light", "Invalid Light override target or fields"));
    };
    if (!valid_light_override(patch))
        return invalid();
    const auto stage_id = resolve_authored_world_stage(project, *this, key);
    const auto* spatial = project.spatial();
    if (!stage_id || !spatial)
        return invalid();
    std::optional<Light> light;
    if (key.address.composition_instances.empty()) {
        const auto* node = find_mounted_stage_node(
            *spatial, RoomStageMount{key.mount.slot, *stage_id}, key.address);
        if (node)
            for (const auto& attachment : node->attachments)
                if (const auto* candidate = std::get_if<Light>(&attachment))
                    light = *candidate;
    } else {
        // Private Light attachments may have occurrence-local Composition
        // bindings. Validate the effective bound Light, not the template.
        StageOccurrences empty;
        auto expanded = empty.prepare_with_composition_inputs(
            *spatial, {{key.mount, *stage_id}},
            property_bound_stage(project, *this, key.mount, *stage_id), m_stage_composition_inputs);
        if (!expanded)
            return Result<void, Diagnostics>::failure(expanded.error());
        if (const auto* node = expanded.value().resolve(key))
            for (const auto& attachment : node->attachments)
                if (const auto* candidate = std::get_if<Light>(&attachment))
                    light = *candidate;
    }
    if (!light)
        return invalid();
    if (patch == LightOverride{}) {
        m_stage_lights.erase(key);
        return Result<void, Diagnostics>::success();
    }
    auto combined = LightOverride{};
    if (const auto found = m_stage_lights.find(key); found != m_stage_lights.end())
        combined = found->second;
    if (policy == LightOverridePolicy::Strict && !patch.range && !patch.inner_cone_angle_deg &&
        !patch.outer_cone_angle_deg && !apply_light_override(*light, combined))
        policy = LightOverridePolicy::Sampled;
    merge_light_override(combined, patch);
    if (!apply_light_override(*light, combined, policy))
        return invalid();
    m_stage_lights.insert_or_assign(std::move(key), combined);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
SessionState::set_stage_node_parameters(const CompiledProject& project, StageNodeKey key,
                                        const StageParameterOverride& patch)
{
    auto owner = validate_presentation_owner(project, key.mount.owner);
    if (!owner)
        return owner;
    const auto invalid = [] {
        return Result<void, Diagnostics>::failure(
            feature_error("spatial.invalid_desired_parameters",
                          "Invalid Compositing or Deformation override target or value"));
    };
    auto target = resolve_bound_node(project, *this, key);
    if (!target)
        return Result<void, Diagnostics>::failure(target.error());
    if (!*target.value_if())
        return invalid();
    auto& [attachments, motion, flatten] = **target.value_if();
    if (patch.empty()) {
        m_stage_parameters.erase(key);
        return Result<void, Diagnostics>::success();
    }
    auto combined = StageParameterOverride{};
    if (const auto found = m_stage_parameters.find(key); found != m_stage_parameters.end())
        combined = found->second;
    merge_stage_parameters(combined, patch);
    if (!apply_stage_parameters(attachments, flatten, combined))
        return invalid();
    m_stage_parameters.insert_or_assign(std::move(key), std::move(combined));
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::set_stage_node_audio(const CompiledProject& project,
                                                             StageNodeKey key,
                                                             const StageAudioWrite& write)
{
    auto owner = validate_presentation_owner(project, key.mount.owner);
    if (!owner)
        return owner;
    auto target = resolve_bound_node(project, *this, key);
    if (!target)
        return Result<void, Diagnostics>::failure(target.error());
    const auto* source =
        *target.value_if() ? stage_audio_source((*target.value_if())->attachments) : nullptr;
    if (!source || !accepts_stage_audio_write(*source, write))
        return Result<void, Diagnostics>::failure(feature_error(
            "spatial.invalid_desired_audio", "Invalid Audio Source override target or value"));
    if (std::holds_alternative<StageAudioTrigger>(write)) {
        // Playback remembers the last serial it fired across Sessions, so serials never repeat.
        static std::atomic<std::uint64_t> next_serial{0};
        m_stage_audio_triggers.insert_or_assign(std::move(key), ++next_serial);
        return Result<void, Diagnostics>::success();
    }
    auto combined = StageAudioOverride{};
    if (const auto found = m_stage_audio.find(key); found != m_stage_audio.end())
        combined = found->second;
    merge_stage_audio(combined, write);
    if (combined.empty())
        m_stage_audio.erase(key);
    else
        m_stage_audio.insert_or_assign(std::move(key), combined);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::set_stage_camera_lens(const CompiledProject& project,
                                                              StageNodeKey key,
                                                              std::optional<CameraLens> lens)
{
    auto owner = validate_presentation_owner(project, key.mount.owner);
    if (!owner)
        return owner;
    auto target = resolve_bound_node(project, *this, key);
    if (!target)
        return Result<void, Diagnostics>::failure(target.error());
    const auto* camera =
        *target.value_if() ? stage_camera((*target.value_if())->attachments) : nullptr;
    if (!key.address.composition_instances.empty() || !camera ||
        (lens && (!valid_camera_lens(*lens) || camera_lens(camera->projection).kind != lens->kind)))
        return Result<void, Diagnostics>::failure(feature_error(
            "spatial.invalid_desired_camera_lens", "Invalid Camera lens override target or value"));
    if (!lens)
        m_stage_camera_lenses.erase(key);
    else
        m_stage_camera_lenses.insert_or_assign(std::move(key), *lens);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
SessionState::set_stage_node_particle_emitting(const CompiledProject& project, StageNodeKey key,
                                               std::optional<bool> emitting)
{
    auto owner = validate_presentation_owner(project, key.mount.owner);
    if (!owner)
        return owner;
    auto target = resolve_bound_node(project, *this, key);
    if (!target)
        return Result<void, Diagnostics>::failure(target.error());
    const auto* emitter =
        *target.value_if() ? stage_particle_emitter((*target.value_if())->attachments) : nullptr;
    if (!emitter)
        return Result<void, Diagnostics>::failure(feature_error(
            "spatial.invalid_particle_emitting", "Invalid Particle Emitter emitting target"));
    if (!emitting)
        m_stage_particle_emitting.erase(key);
    else
        m_stage_particle_emitting.insert_or_assign(std::move(key), *emitting);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::validate_particle_burst(const CompiledProject& project,
                                                                const StageNodeKey& key,
                                                                std::uint32_t count) const
{
    auto owner = validate_presentation_owner(project, key.mount.owner);
    if (!owner)
        return owner;
    auto target = resolve_bound_node(project, *this, key);
    if (!target)
        return Result<void, Diagnostics>::failure(target.error());
    const auto* emitter =
        *target.value_if() ? stage_particle_emitter((*target.value_if())->attachments) : nullptr;
    if (!emitter || count < 1 || count > emitter->max_particles)
        return Result<void, Diagnostics>::failure(feature_error(
            "spatial.invalid_particle_burst",
            "Particle burst requires a Particle Emitter and count in [1, maxParticles]"));
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
SessionState::set_stage_node_motion(const CompiledProject& project, StageNodeKey key,
                                    std::optional<AmbientMotionEntryId> entry,
                                    std::optional<DesiredStageNodeMotion> value)
{
    auto owner = validate_presentation_owner(project, key.mount.owner);
    if (!owner)
        return owner;
    if (!valid_stage_node_address(key.address) ||
        (project.spatial() && !valid_continuous_stage_node(*project.spatial(), key)))
        return Result<void, Diagnostics>::failure(
            feature_error("spatial.invalid_desired_motion", "Invalid Stage Node address"));
    const auto erase_phase = [&](const AmbientMotionEntryId& id) {
        const auto phases = m_model_motion_phases.find(key);
        if (phases != m_model_motion_phases.end() && phases->second.erase(id) != 0 &&
            phases->second.empty())
            m_model_motion_phases.erase(phases);
    };
    const auto current = m_stage_motion.find(key);
    if (!value) {
        if (!entry) {
            if (current != m_stage_motion.end()) {
                for (const auto& [id, _] : current->second)
                    erase_phase(id);
                m_stage_motion.erase(current);
            }
        } else if (current != m_stage_motion.end() && current->second.erase(*entry) != 0) {
            erase_phase(*entry);
            if (current->second.empty())
                m_stage_motion.erase(current);
        }
        return Result<void, Diagnostics>::success();
    }
    const auto* bound = std::get_if<BoundStageNodeMotion>(&*value);
    if (!valid_stage_node_motion(*value) || (bound && !entry))
        return Result<void, Diagnostics>::failure(
            feature_error("spatial.invalid_desired_motion", "Invalid Stage Node motion override"));
    if (bound && bound->track.kind == MotionTrackRefKind::Record) {
        const auto* spatial = project.spatial();
        if (!spatial || !spatial->motion_tracks.contains(bound->track.id))
            return Result<void, Diagnostics>::failure(
                feature_error("motion.missing_track",
                              "Unknown standalone Motion Track: " + bound->track.id.text()));
    }
    auto target = resolve_bound_node(project, *this, key);
    if (!target)
        return Result<void, Diagnostics>::failure(target.error());
    const auto authored =
        *target.value_if() ? (*target.value_if())->motion : std::vector<AmbientMotionEntry>{};
    auto next = current == m_stage_motion.end() ? DesiredAmbientMotion{} : current->second;
    if (entry) {
        // Disabling an entry that does not play is not an override.
        if (!bound && *target.value_if() && !next.contains(*entry) &&
            std::ranges::find(authored, *entry, &AmbientMotionEntry::id) == authored.end())
            return Result<void, Diagnostics>::success();
        next.insert_or_assign(*entry, *value);
    } else {
        for (auto& [id, motion] : next)
            motion = *value;
        for (const auto& authored_entry : authored)
            next.insert_or_assign(authored_entry.id, *value);
        // Only the generated idle can be playing here.
        if (next.empty())
            next.emplace(idle_ambient_motion_entry(), *value);
    }
    if (!within_ambient_motion_limit(authored, next))
        return Result<void, Diagnostics>::failure(feature_error(
            "motion.entry_limit", "A Stage Node plays at most 8 Ambient Motion Entries"));
    for (const auto& [id, motion] : next) {
        if (current != m_stage_motion.end())
            if (const auto previous = current->second.find(id);
                previous != current->second.end() && previous->second == motion)
                continue;
        erase_phase(id);
    }
    m_stage_motion.insert_or_assign(std::move(key), std::move(next));
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::set_model_playback(const CompiledProject& project,
                                                           StageNodeKey key,
                                                           std::optional<ModelPlayback> value)
{
    auto owner = validate_presentation_owner(project, key.mount.owner);
    if (!owner)
        return owner;
    if (!valid_stage_node_address(key.address) ||
        (project.spatial() && !valid_continuous_stage_node(*project.spatial(), key)))
        return Result<void, Diagnostics>::failure(
            feature_error("model.invalid_playback_target", "Invalid Model playback address"));
    if (!value || (value->empty() && value->last_id() == 0)) {
        m_model_playback.erase(key);
        return Result<void, Diagnostics>::success();
    }
    m_model_playback.insert_or_assign(std::move(key), std::move(*value));
    return Result<void, Diagnostics>::success();
}

bool SessionState::advance_model_motion_phases(std::chrono::microseconds elapsed)
{
    if (elapsed.count() <= 0 || gameplay_paused())
        return false;
    bool changed = false;
    for (auto& [key, entries] : m_model_motion_phases) {
        if (!presentation_owner_is_active(key.mount.owner))
            continue;
        for (auto& [id, phase] : entries) {
            const auto next =
                phase.elapsed_us +
                std::min<std::int64_t>(elapsed.count(),
                                       std::numeric_limits<std::int64_t>::max() - phase.elapsed_us);
            changed |= next != phase.elapsed_us;
            phase.elapsed_us = next;
        }
    }
    return changed;
}

bool SessionState::advance_model_playback(double gameplay_seconds, double ambient_seconds)
{
    bool changed = false;
    for (auto& [key, playback] : m_model_playback) {
        if (!presentation_owner_is_active(key.mount.owner))
            continue;
        const auto before = playback;
        if (!playback.advance(gameplay_seconds, ambient_seconds))
            continue;
        changed |= !(playback == before);
    }
    return changed;
}

bool SessionState::skip_model_playback()
{
    bool changed = false;
    for (auto& [key, playback] : m_model_playback)
        if (presentation_owner_is_active(key.mount.owner))
            changed |= playback.skip();
    return changed;
}

Result<void, Diagnostics> SessionState::set_stage_composition_inputs(const CompiledProject& project,
                                                                     StageNodeKey key,
                                                                     CompositionInputs inputs)
{
    auto owner = validate_presentation_owner(project, key.mount.owner);
    if (!owner)
        return owner;
    const auto room = std::visit(
        [&](const auto& value) -> std::optional<RoomId> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, CurrentRoomPresentationOwner> ||
                          std::is_same_v<T, RoomPresentationOwner>)
                return value.room;
            else if constexpr (std::is_same_v<T, ContinuousStagePresentationOwner>)
                return m_room_visit ? std::optional{m_room_visit->room} : std::nullopt;
            else if constexpr (std::is_same_v<T, ScenePresentationOwner>) {
                if (const auto* scene = project.find_scene(value.scene))
                    if (const auto* staged =
                            std::get_if<compiled::StagedRoomSceneStage>(&scene->stage))
                        return staged->room;
            }
            return std::nullopt;
        },
        key.mount.owner);
    if (!room)
        return Result<void, Diagnostics>::failure(feature_error(
            "composition.invalid_desired_target", "Composition inputs require a Room Stage owner"));
    auto slot = key.mount.slot;
    if (const auto* continuous = std::get_if<ContinuousStagePresentationOwner>(&key.mount.owner)) {
        const auto* spatial = project.spatial();
        const auto* mount =
            spatial ? find_continuous_room_mount(*spatial, *room, continuous->stage) : nullptr;
        if (!mount || !valid_continuous_stage_node(*spatial, key))
            return Result<void, Diagnostics>::failure(feature_error(
                "composition.invalid_desired_target", "Invalid continuous Stage node"));
        slot = mount->slot;
    }
    auto checked = validate_composition_mount_inputs(project, *room, slot, key.address, inputs);
    if (!checked)
        return checked;
    if (inputs.empty())
        m_stage_composition_inputs.erase(key);
    else
        m_stage_composition_inputs.insert_or_assign(std::move(key), std::move(inputs));
    return Result<void, Diagnostics>::success();
}

std::uint64_t SessionState::mark_stage_composition_input_writes(const StageNodeKey& key,
                                                                const std::set<std::string>& names,
                                                                bool all)
{
    // Serials never repeat across Sessions, so no easing can match a later Session's change.
    static std::atomic<std::uint64_t> next_serial{0};
    const auto serial = ++next_serial;
    auto& writes = m_stage_composition_input_writes[key];
    if (all)
        for (auto& [_, latest] : writes)
            latest = serial;
    for (const auto& name : names)
        writes.insert_or_assign(name, serial);
    return serial;
}

std::uint64_t SessionState::mark_stage_channel_writes(
    const std::map<StageNodeKey, std::set<StageNodeChannel>>& channels, StageChannelWriter writer)
{
    // Serials never repeat across Sessions, so no operation can match a later Session's write.
    static std::atomic<std::uint64_t> next_serial{0};
    const auto serial = ++next_serial;
    for (const auto& [key, written] : channels) {
        if (written.empty())
            continue;
        auto& writes = m_stage_channel_writes[key];
        for (const auto channel : written) {
            writes.latest[static_cast<std::size_t>(channel)] = serial;
            if (writer == StageChannelWriter::Direct)
                writes.direct[static_cast<std::size_t>(channel)] = serial;
        }
    }
    return serial;
}

Result<StageDirectWrite, Diagnostics>
SessionState::write_stage_node_transform(const CompiledProject& project, const StageNodeKey& key,
                                         const TransformOverride& value)
{
    const auto existing = m_stage_desired.find(key);
    const auto previous =
        existing == m_stage_desired.end() ? TransformOverride{} : existing->second;
    auto changed = set_stage_node_transform(project, key, value);
    if (!changed)
        return Result<StageDirectWrite, Diagnostics>::failure(std::move(changed).error());
    StageDirectWrite write;
    std::set<StageNodeChannel> named;
    const auto name = [&](StageNodeChannel channel, bool set, bool was_set) {
        if (!set && !was_set)
            return;
        (set ? write.set : write.clear).insert(channel);
        named.insert(channel);
    };
    name(StageNodeChannel::Position, value.position.has_value(), previous.position.has_value());
    name(StageNodeChannel::Rotation, value.rotation.has_value(), previous.rotation.has_value());
    name(StageNodeChannel::Scale, value.scale.has_value(), previous.scale.has_value());
    write.serial = mark_stage_channel_writes({{key, std::move(named)}}, StageChannelWriter::Direct);
    return Result<StageDirectWrite, Diagnostics>::success(std::move(write));
}

Result<StageDirectWrite, Diagnostics>
SessionState::change_stage_node_transform(const CompiledProject& project, const StageNodeKey& key,
                                          const StageTransformChange& change)
{
    using Result = core::Result<StageDirectWrite, Diagnostics>;
    const auto stage = resolve_authored_stage(project, *this, key);
    // Only authored public Nodes: Composition internals and generated Nodes stay out.
    const auto* node =
        stage && key.address.composition_instances.empty()
            ? find_mounted_stage_node(*project.spatial(), RoomStageMount{key.mount.slot, *stage},
                                      key.address)
            : nullptr;
    if (!node)
        return Result::failure(
            feature_error("spatial.invalid_transform_target",
                          "A direct transform requires a public Node of a mounted Stage"));
    if (auto valid = validate_stage_transform_change(
            change, project.spatial()->stages.find(*stage)->second.space);
        !valid)
        return Result::failure(std::move(valid).error());
    if (auto valid = validate_stage_lens_change(change, node->attachments); !valid)
        return Result::failure(std::move(valid).error());
    if (change.look_at)
        return Result::failure(feature_error("spatial.unsolved_look_at",
                                             "Solve lookAt before the transform is committed"));
    const auto existing = m_stage_desired.find(key);
    auto value = apply_stage_transform_change(
        existing == m_stage_desired.end() ? TransformOverride{} : existing->second, change);
    if (auto changed = set_stage_node_transform(project, key, std::move(value), true); !changed)
        return Result::failure(std::move(changed).error());
    // Validated above, so the transform and the lens change together.
    if (change.lens)
        m_stage_camera_lenses.insert_or_assign(key, *change.lens);
    else if (change.clears(StageNodeChannel::Lens))
        m_stage_camera_lenses.erase(key);
    StageDirectWrite write;
    std::set<StageNodeChannel> named;
    for (const auto channel : stage_node_channels) {
        if (change.sets(channel))
            write.set.insert(channel);
        else if (change.clears(channel))
            write.clear.insert(channel);
        else
            continue;
        named.insert(channel);
    }
    if (named.contains(StageNodeChannel::Position))
        consume_inherited_camera_offset(key);
    write.serial = mark_stage_channel_writes({{key, std::move(named)}}, StageChannelWriter::Direct);
    return Result::success(std::move(write));
}

const StageNodeAddress* SessionState::selected_stage_camera(const StageMountKey& mount,
                                                            const StageOutputKey& output) const
{
    if (m_stage_cameras.empty())
        return nullptr;
    const auto layer = [&](PresentationOwner owner) -> const StageNodeAddress* {
        const auto found = m_stage_cameras.find({mount, output, std::move(owner)});
        return found == m_stage_cameras.end() ? nullptr : &found->second;
    };
    std::set<FlowFrameId> suspended;
    for (const auto& frame : m_flow_stack)
        if (const auto* scene = std::get_if<SceneFrame>(&frame); scene && scene->dialogue_handoff)
            suspended.insert(scene->dialogue_handoff->dialogue_frame);
    for (auto frame = m_flow_stack.rbegin(); frame != m_flow_stack.rend(); ++frame) {
        const StageNodeAddress* selected = nullptr;
        if (const auto* scene = std::get_if<SceneFrame>(&*frame))
            selected = layer(ScenePresentationOwner{scene->frame_id, scene->scene});
        else if (const auto* dialogue = std::get_if<DialogueFrame>(&*frame);
                 dialogue && !suspended.contains(dialogue->frame_id))
            selected = layer(DialoguePresentationOwner{dialogue->frame_id, dialogue->dialogue});
        if (selected)
            return selected;
    }
    if (const auto current = current_room_presentation_owner())
        if (const auto* selected = layer(*current))
            return selected;
    // A continuous or Session layer always belongs to the owner of its mount.
    return std::holds_alternative<ContinuousStagePresentationOwner>(mount.owner) ||
                   std::holds_alternative<SessionPresentationOwner>(mount.owner)
               ? layer(mount.owner)
               : nullptr;
}

Result<bool, Diagnostics> SessionState::set_stage_camera(const CompiledProject& project,
                                                         const PresentationOwner& selection_owner,
                                                         const StageMountKey& mount,
                                                         const std::optional<StageOutputId>& output,
                                                         std::optional<StageNodeAddress> camera)
{
    using Result = core::Result<bool, Diagnostics>;
    if (!presentation_owner_is_active(selection_owner) ||
        !valid_stage_camera_selection_owner(selection_owner, mount.owner))
        return Result::failure(
            feature_error("spatial.invalid_camera_selection_owner",
                          "This owner cannot select a Camera on the target Stage mount"));
    const auto stage = validate_presentation_owner(project, mount.owner)
                           ? resolve_mounted_stage(project, *this, mount)
                           : std::nullopt;
    // Aliases are not physical mounts. An authored Room mount belongs to its visit, or to the
    // continuous Stage.
    if (!stage ||
        (!mounted_stage(mount) && (std::holds_alternative<RoomPresentationOwner>(mount.owner) ||
                                   normalize_configured_room_mount(*project.spatial(), mount.owner,
                                                                   {mount.slot, *stage}) != mount)))
        return Result::failure(feature_error("spatial.invalid_camera_selection_target",
                                             "A Camera Selection requires a mounted Stage"));
    const auto& definition = project.spatial()->stages.find(*stage)->second;
    const auto resolved = resolve_stage_output(definition.outputs, output);
    if (!resolved)
        return Result::failure(feature_error(
            "spatial.invalid_camera_selection_output",
            output ? "The target Stage has no output named " + output->text()
                   : "The target Stage has no viewport output. Name a surface output"));
    if (camera && !valid_public_stage_camera(*project.spatial(), {mount.slot, *stage}, *camera))
        return Result::failure(feature_error("spatial.invalid_camera_selection",
                                             "A Camera Selection requires a public Camera Node of "
                                             "the target Stage"));
    const auto winner = [&]() -> std::optional<StageNodeAddress> {
        const auto* selected = selected_stage_camera(mount, resolved->key);
        return selected ? std::optional{*selected} : std::nullopt;
    };
    const auto before = winner();
    const StageCameraSelectionKey key{mount, resolved->key, selection_owner};
    if (camera)
        m_stage_cameras.insert_or_assign(key, std::move(*camera));
    else
        m_stage_cameras.erase(key);
    return Result::success(before != winner());
}

void SessionState::remove_scene_presentation(const FlowFrame& frame) noexcept
{
    if (const auto* scene = std::get_if<SceneFrame>(&frame))
        remove_presentation_owned_by(ScenePresentationOwner{scene->frame_id, scene->scene});
    else if (const auto* dialogue = std::get_if<DialogueFrame>(&frame))
        remove_presentation_owned_by(
            DialoguePresentationOwner{dialogue->frame_id, dialogue->dialogue});
}

Result<void, Diagnostics> SessionState::upsert_background_override(const CompiledProject& project,
                                                                   DesiredBackgroundOverride value)
{
    auto owner = validate_presentation_owner(project, value.owner);
    if (!owner || !valid_background(project, value.background))
        return Result<void, Diagnostics>::failure(
            !owner ? owner.error()
                   : feature_error("runtime.invalid_background_override",
                                   "Background override contains an invalid owner or resource"));
    const auto key = stage_background_key(value.owner);
    m_stage_features.insert_or_assign(key, std::move(value));
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::remove_background_override(const PresentationOwner& owner)
{
    m_stage_features.erase(stage_background_key(owner));
    return Result<void, Diagnostics>::success();
}

const DesiredCameraView* SessionState::camera_view(const PresentationOwner& owner) const noexcept
{
    return stage_feature<DesiredCameraView>(m_stage_features, stage_camera_key(owner));
}

Result<void, Diagnostics> SessionState::set_camera_view(const CompiledProject& project,
                                                        DesiredCameraView value)
{
    auto owner = validate_presentation_owner(project, value.owner);
    if (!owner || !valid_camera_view(value.view))
        return Result<void, Diagnostics>::failure(
            !owner ? owner.error()
                   : feature_error("runtime.invalid_camera_view",
                                   "Camera View must use finite coordinates, positive zoom, and "
                                   "finite rotation"));
    const auto key = stage_camera_key(value.owner);
    m_stage_features.insert_or_assign(key, std::move(value));
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::remove_camera_view(const PresentationOwner& owner)
{
    m_stage_features.erase(stage_camera_key(owner));
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::set_background(const CompiledProject& project,
                                                       PresentationOwner owner,
                                                       compiled::BackgroundPresentation background)
{
    return upsert_background_override(
        project, DesiredBackgroundOverride{std::move(owner), std::move(background)});
}

const DesiredActorPresentation* SessionState::actor(const ActorPresentationKey& key,
                                                    const PresentationOwner& owner) const noexcept
{
    return stage_feature<DesiredActorPresentation>(m_stage_features, stage_actor_key(owner, key));
}

Result<void, Diagnostics> SessionState::set_actor(const CompiledProject& project,
                                                  DesiredActorPresentation value)
{
    const auto* character = runtime_character(*this, value.character);
    auto owner = validate_presentation_owner(project, value.owner);
    bool key_valid = false;
    std::visit(
        [&](const auto& key) {
            using T = std::decay_t<decltype(key)>;
            if constexpr (std::is_same_v<T, CharacterActorKey>) {
                key_valid = key.character == value.character;
            } else if constexpr (std::is_same_v<T, RoomCastActorKey>) {
                const auto* room = runtime_room(*this, key.room);
                const auto* found =
                    room == nullptr ? nullptr : [&]() -> const compiled::RoomCastEntry* {
                    const auto item = std::find_if(room->cast.begin(), room->cast.end(),
                                                   [&key](const compiled::RoomCastEntry& entry) {
                                                       return entry.id == key.entry;
                                                   });
                    return item == room->cast.end() ? nullptr : &*item;
                }();
                const auto* room_owner = std::get_if<RoomPresentationOwner>(&value.owner);
                key_valid = found != nullptr && found->character == value.character &&
                            room_owner != nullptr && room_owner->room == key.room;
            } else if constexpr (std::is_same_v<T, SceneActorKey>) {
                const auto* scene = project.find_scene(key.owner.scene);
                key_valid = scene != nullptr && owner_matches_scene_key(value.owner, key) &&
                            find_actor_cue(*scene, key, value.character) != nullptr;
            } else {
                key_valid = true;
            }
        },
        value.key);
    if (!owner || character == nullptr || !key_valid || !valid_character_state(*character, value))
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_actor_state", "Actor desired state must reference a valid owner, "
                                           "identity, Character, pose, expression, and idle"));
    const auto address = stage_actor_key(value.owner, value.key);
    m_stage_features.insert_or_assign(address, std::move(value));
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::remove_actor(const CompiledProject& project,
                                                     const ActorPresentationKey& key,
                                                     const PresentationOwner& owner)
{
    (void)project;
    if (!m_stage_features.erase(stage_actor_key(owner, key)))
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.unknown_actor", "Actor slot has no live state"));
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
SessionState::set_actor_presentation_complete(const CompiledProject& project,
                                              const ActorPresentationKey& key,
                                              const PresentationOwner& owner, bool complete)
{
    (void)project;
    auto* found =
        stage_feature<DesiredActorPresentation>(m_stage_features, stage_actor_key(owner, key));
    if (!found)
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.unknown_actor", "Actor slot has no live state"));
    found->presentation_complete = complete;
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::set_actor_speaking(const CompiledProject& project,
                                                           const ActorPresentationKey& key,
                                                           const PresentationOwner& owner,
                                                           bool speaking)
{
    (void)project;
    auto* found =
        stage_feature<DesiredActorPresentation>(m_stage_features, stage_actor_key(owner, key));
    if (!found)
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.unknown_actor", "Actor slot has no live state"));
    found->speaking = speaking;
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::upsert_presentation_prop(const CompiledProject& project,
                                                                 DesiredPresentationProp value)
{
    auto owner = validate_presentation_owner(project, value.owner);
    const bool resources_valid = !value.asset || project.find_asset(*value.asset) != nullptr;
    const bool placement_valid = !value.placement || valid_room_placement(*this, *value.placement);
    if (!owner || !resources_valid || !placement_valid || !valid_prop_bounds(value.bounds) ||
        !valid_plane(value.plane))
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_presentation_prop",
            "Presentation prop contains an invalid owner, resource, placement, bounds, or plane"));
    const auto key = stage_prop_key(value.owner, value.instance);
    m_stage_features.insert_or_assign(key, std::move(value));
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
SessionState::remove_presentation_prop(const PresentationPropInstanceId& instance,
                                       const PresentationOwner& owner)
{
    m_stage_features.erase(stage_prop_key(owner, instance));
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
SessionState::upsert_presentation_environment(const CompiledProject& project,
                                              DesiredPresentationEnvironment value)
{
    auto owner = validate_presentation_owner(project, value.owner);
    const auto* asset = value.asset ? project.find_asset(*value.asset) : nullptr;
    const bool asset_valid =
        !value.asset || (asset != nullptr && asset->kind == compiled::AssetKind::Image);
    const bool environment_plane = value.plane >= PresentationPlane::WorldBackground &&
                                   value.plane <= PresentationPlane::WorldOverlay;
    if (!owner || !asset_valid || !valid_prop_bounds(value.bounds) || !environment_plane ||
        value.clock > LayoutClockDomain::UnscaledPresentation ||
        !std::isfinite(value.scroll_per_second.x) || !std::isfinite(value.scroll_per_second.y) ||
        !std::isfinite(value.opacity) || value.opacity < 0.0 || value.opacity > 1.0)
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_presentation_environment",
            "Presentation environment contains an invalid owner, resource, bounds, plane, clock, "
            "scroll rate, or opacity"));
    const auto key = stage_environment_key(value.owner, value.instance);
    m_stage_features.insert_or_assign(key, std::move(value));
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
SessionState::remove_presentation_environment(const PresentationEnvironmentInstanceId& instance,
                                              const PresentationOwner& owner)
{
    m_stage_features.erase(stage_environment_key(owner, instance));
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
SessionState::remove_presentation_environments(const PresentationEnvironmentStopKey& stop_key,
                                               const PresentationOwner& owner)
{
    std::erase_if(m_stage_features, [&stop_key, &owner](const auto& entry) {
        const auto* value = std::get_if<DesiredPresentationEnvironment>(&entry.second);
        return value && value->stop_key == stop_key && value->owner == owner;
    });
    return Result<void, Diagnostics>::success();
}

const DesiredMotionSelection*
SessionState::motion_selection(const MotionSelectionTarget& target,
                               const PresentationOwner& owner) const noexcept
{
    const auto found = std::ranges::find_if(m_motion_selections, [&](const auto& value) {
        return value.target == target && value.owner == owner;
    });
    return found == m_motion_selections.end() ? nullptr : &*found;
}

Result<void, Diagnostics> SessionState::upsert_motion_selection(const CompiledProject& project,
                                                                DesiredMotionSelection value)
{
    auto owner = validate_presentation_owner(project, value.owner);
    if (!owner)
        return owner;
    const auto* definition = std::visit(
        [&](const auto& target) -> const compiled::InteractableDefinition* {
            using T = std::decay_t<decltype(target)>;
            if constexpr (std::is_same_v<T, InteractableDefinitionMotionTarget>)
                return project.find_interactable_definition(target.definition);
            else
                return runtime_interactable(*this, target.interactable);
        },
        value.target);
    const auto* visual =
        definition && definition->presentation.visual
            ? std::get_if<compiled::AnimationVisual>(&*definition->presentation.visual)
            : nullptr;
    const auto* animation = visual ? project.find_animation(visual->animation) : nullptr;
    if (!animation)
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.motion_selection_invalid_target",
                          "Motion selection requires an animated Interactable target"));
    const auto motion = std::ranges::find_if(
        animation->motions, [&](const auto& candidate) { return candidate.id == value.motion; });
    if (motion == animation->motions.end() ||
        !compiled::valid_selection(project, *motion, value.policy))
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.motion_selection_invalid_policy",
                          "Motion, playback policy, or initial marker is invalid"));
    const auto found = std::ranges::find_if(m_motion_selections, [&](const auto& current) {
        return current.target == value.target && current.owner == value.owner;
    });
    if (found == m_motion_selections.end())
        m_motion_selections.push_back(std::move(value));
    else
        *found = std::move(value);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::remove_motion_selection(const MotionSelectionTarget& target,
                                                                const PresentationOwner& owner)
{
    std::erase_if(m_motion_selections, [&](const auto& value) {
        return value.target == target && value.owner == owner;
    });
    return Result<void, Diagnostics>::success();
}

const DesiredMaterialSelection*
SessionState::material_selection(const MaterialSelectionTarget& target,
                                 const PresentationOwner& owner) const noexcept
{
    const auto found = std::find_if(m_material_selections.begin(), m_material_selections.end(),
                                    [&](const DesiredMaterialSelection& value) {
                                        return value.target == target && value.owner == owner;
                                    });
    return found == m_material_selections.end() ? nullptr : &*found;
}

Result<void, Diagnostics> SessionState::upsert_material_selection(const CompiledProject& project,
                                                                  DesiredMaterialSelection value)
{
    auto owner = validate_presentation_owner(project, value.owner);
    if (!owner)
        return owner;
    const auto* material = project.find_material_interface(value.material);
    if (material == nullptr || material->role != compiled::MaterialRole::Engine2D)
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.material_selection_invalid_material",
            "Interactable Material selection requires a compiled Engine 2D Material"));

    const bool target_valid = std::visit(
        [&](const auto& target) {
            using T = std::decay_t<decltype(target)>;
            if constexpr (std::is_same_v<T, InteractableDefinitionMaterialOccurrence>)
                return project.find_interactable_definition(target.definition) != nullptr;
            else
                return runtime_interactable(*this, target.interactable) != nullptr;
        },
        value.target);
    if (!target_valid)
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.material_selection_invalid_target",
            "Material selection target does not name a live Interactable Definition or Instance"));

    const auto found =
        std::find_if(m_material_selections.begin(), m_material_selections.end(),
                     [&](const DesiredMaterialSelection& current) {
                         return current.target == value.target && current.owner == value.owner;
                     });
    if (found == m_material_selections.end())
        m_material_selections.push_back(std::move(value));
    else
        *found = std::move(value);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
SessionState::remove_material_selection(const MaterialSelectionTarget& target,
                                        const PresentationOwner& owner)
{
    std::erase_if(m_material_selections, [&](const DesiredMaterialSelection& value) {
        return value.target == target && value.owner == owner;
    });
    return Result<void, Diagnostics>::success();
}

const DesiredMaterialParameter*
SessionState::material_parameter(const MaterialParameterTarget& occurrence,
                                 const PresentationOwner& owner, const MaterialId& material,
                                 std::string_view parameter) const noexcept
{
    const auto found = std::find_if(m_material_parameters.begin(), m_material_parameters.end(),
                                    [&](const DesiredMaterialParameter& value) {
                                        return value.occurrence == occurrence &&
                                               value.owner == owner && value.material == material &&
                                               value.parameter == parameter;
                                    });
    return found == m_material_parameters.end() ? nullptr : &*found;
}

Result<void, Diagnostics> SessionState::upsert_material_parameter(const CompiledProject& project,
                                                                  DesiredMaterialParameter value)
{
    auto owner = validate_presentation_owner(project, value.owner);
    if (!owner)
        return owner;
    const auto* material = project.find_material_interface(value.material);
    if (material == nullptr)
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.material_parameter_unknown_material",
            "Material Parameter references a Material without a compiled runtime interface"));
    const auto declaration = std::find_if(material->parameters.begin(), material->parameters.end(),
                                          [&](const compiled::MaterialParameterDeclaration& item) {
                                              return item.name == value.parameter;
                                          });
    if (declaration == material->parameters.end())
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.material_parameter_unknown_uniform",
                          "Material Parameter does not name a declared Shader uniform"));
    if (declaration->renderer_binding)
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.material_parameter_renderer_bound",
                          "Renderer-bound Shader uniforms cannot be controlled by occurrence "
                          "Material Parameters"));
    if (value.value.has_value() == value.binding.has_value())
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.material_parameter_invalid_source",
            "Material Parameter must have exactly one literal value or binding authority"));
    if (value.value && (!material_parameter_value_matches(declaration->type, *value.value) ||
                        !material_parameter_value_finite(*value.value)))
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.material_parameter_type_mismatch",
            "Material Parameter value does not match the declared Shader uniform type"));
    if (value.binding) {
        const bool binding_valid = std::visit(
            [&](const auto& binding) {
                using B = std::decay_t<decltype(binding)>;
                if constexpr (std::is_same_v<B, MaterialPropertyBinding>) {
                    const auto owner = property_target_owner(binding.target);
                    const auto* property = owner ? project.find_property(*owner, binding.property)
                                                 : project.find_property(binding.property);
                    if (property == nullptr || property->nullable() ||
                        !property_can_drive_material_parameter(*property, declaration->type))
                        return false;
                    if (std::holds_alternative<GlobalPropertyTarget>(binding.target))
                        return property->is_global();
                    if (property->exact_owner())
                        return owner && *property->exact_owner() == *owner;
                    const auto target_kind = property_target_owner_kind(binding.target);
                    return !property->is_global() && target_kind &&
                           std::binary_search(property->allowed_owners().begin(),
                                              property->allowed_owners().end(), *target_kind);
                } else {
                    return declaration->type == compiled::MaterialParameterType::Float &&
                           binding.facet <= MaterialStandardFacet::CameraZoom;
                }
            },
            *value.binding);
        if (!binding_valid)
            return Result<void, Diagnostics>::failure(feature_error(
                "runtime.material_parameter_invalid_binding",
                "Material Parameter binding is incompatible with the declared uniform type"));
    }

    const bool occurrence_valid = std::visit(
        [&](const auto& occurrence) {
            using O = std::decay_t<decltype(occurrence)>;
            if constexpr (std::is_same_v<O, MaterialWideMaterialOccurrence>) {
                return true;
            } else if constexpr (std::is_same_v<O, InteractableDefinitionMaterialOccurrence>) {
                return project.find_interactable_definition(occurrence.definition) != nullptr &&
                       material->role == compiled::MaterialRole::Engine2D;
            } else if constexpr (std::is_same_v<O, StageNodeMaterialOccurrence>) {
                if (material->role == compiled::MaterialRole::Engine3D) {
                    const auto* node = resolve_authored_world_node(
                        project, *this, {{value.owner, occurrence.slot}, occurrence.address});
                    return node && std::ranges::any_of(node->attachments, [&](const auto& item) {
                               const auto* mesh = std::get_if<Mesh>(&item);
                               return mesh && mesh->material &&
                                      mesh->material->material == value.material;
                           });
                }
                if (material->role != compiled::MaterialRole::Engine2D ||
                    !valid_stage_node_address(occurrence.address))
                    return false;
                if (occurrence == stage_background_material())
                    return std::ranges::any_of(background_overrides(), [&](const auto& item) {
                        return item.owner == value.owner &&
                               item.background.material == std::optional{value.material};
                    });
                for (const auto& desired : actors()) {
                    if (desired.owner != value.owner)
                        continue;
                    const auto* character = runtime_character(*this, desired.character);
                    if (!character)
                        continue;
                    const auto profile =
                        std::ranges::find_if(character->profiles, [&](const auto& entry) {
                            return entry.id == desired.profile;
                        });
                    if (profile == character->profiles.end())
                        continue;
                    const auto pose = std::ranges::find_if(profile->poses, [&](const auto& entry) {
                        return entry.id == desired.pose;
                    });
                    if (pose == profile->poses.end())
                        continue;
                    for (const auto& layer : pose->layers)
                        if (occurrence == stage_actor_material(desired.key, layer.layer_id))
                            return resolved_actor_layer_material(*character, desired,
                                                                 layer.layer_id) ==
                                   std::optional{value.material};
                }
                if (std::ranges::any_of(presentation_props(), [&](const auto& item) {
                        return item.owner == value.owner &&
                               occurrence == stage_prop_material(item.instance) &&
                               item.material == std::optional{value.material};
                    }))
                    return true;
                return std::ranges::any_of(presentation_environments(), [&](const auto& item) {
                    return item.owner == value.owner &&
                           occurrence == stage_environment_material(item.instance) &&
                           item.material == value.material;
                });
            } else if constexpr (std::is_same_v<O, InteractableMaterialOccurrence>) {
                return runtime_interactable(*this, occurrence.interactable) != nullptr &&
                       material->role == compiled::MaterialRole::Engine2D;
            } else if constexpr (std::is_same_v<O, LayoutMaterialOccurrence>) {
                const auto found =
                    std::ranges::find_if(m_mounted_layouts, [&](const DesiredMountedLayout& item) {
                        return item.key == occurrence.key && item.owner == value.owner;
                    });
                if (found == m_mounted_layouts.end() || occurrence.material != value.material)
                    return false;
                const auto* layout = project.find_layout(found->layout);
                return layout != nullptr &&
                       std::ranges::find_if(layout->dependencies.materials,
                                            [&](const compiled::MaterialApplication& application) {
                                                return application.material == value.material;
                                            }) != layout->dependencies.materials.end() &&
                       material->role == compiled::MaterialRole::RmlUiDecorator;
            } else {
                const auto found = std::ranges::find_if(
                    m_postprocess_effects, [&](const DesiredPostprocessEffect& item) {
                        return item.instance == occurrence.instance && item.owner == value.owner;
                    });
                return found != m_postprocess_effects.end() && found->material == value.material &&
                       material->role == compiled::MaterialRole::Postprocess;
            }
        },
        value.occurrence);
    if (!occurrence_valid)
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.material_parameter_invalid_occurrence",
            "Material Parameter target does not own the selected Material with a compatible role"));

    const auto found = std::find_if(m_material_parameters.begin(), m_material_parameters.end(),
                                    [&](const DesiredMaterialParameter& current) {
                                        return current.occurrence == value.occurrence &&
                                               current.owner == value.owner &&
                                               current.material == value.material &&
                                               current.parameter == value.parameter;
                                    });
    if (found != m_material_parameters.end() && found->binding && value.value)
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.material_parameter_binding_authoritative",
                          "Remove the Material Parameter binding before assigning a direct value"));
    if (found == m_material_parameters.end())
        m_material_parameters.push_back(std::move(value));
    else
        *found = std::move(value);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
SessionState::remove_material_parameter(const MaterialParameterTarget& occurrence,
                                        const PresentationOwner& owner, const MaterialId& material,
                                        std::string_view parameter)
{
    std::erase_if(m_material_parameters, [&](const DesiredMaterialParameter& value) {
        return value.occurrence == occurrence && value.owner == owner &&
               value.material == material && value.parameter == parameter;
    });
    return Result<void, Diagnostics>::success();
}

const DesiredPostprocessEffect*
SessionState::postprocess_effect(const PostprocessEffectInstanceId& instance,
                                 const PresentationOwner& owner) const noexcept
{
    const auto found =
        std::ranges::find_if(m_postprocess_effects, [&](const DesiredPostprocessEffect& value) {
            return value.instance == instance && value.owner == owner;
        });
    return found == m_postprocess_effects.end() ? nullptr : &*found;
}

Result<void, Diagnostics> SessionState::upsert_postprocess_effect(const CompiledProject& project,
                                                                  DesiredPostprocessEffect value)
{
    auto owner = validate_presentation_owner(project, value.owner);
    if (!owner)
        return owner;
    const auto* material = project.find_material_interface(value.material);
    if (material == nullptr || material->role != compiled::MaterialRole::Postprocess ||
        value.clock > MaterialClockPolicy::UnscaledPresentation)
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.invalid_postprocess_effect",
                          "Postprocess Effect requires a postprocess Material and valid clock"));
    const auto existing =
        std::ranges::find_if(m_postprocess_effects, [&](const DesiredPostprocessEffect& item) {
            return item.instance == value.instance && item.owner == value.owner;
        });
    const auto count =
        std::ranges::count_if(m_postprocess_effects, [&](const DesiredPostprocessEffect& item) {
            return item.scope == value.scope &&
                   (existing == m_postprocess_effects.end() || &item != &*existing);
        });
    if (count >= static_cast<std::ptrdiff_t>(max_postprocess_effects_per_scope))
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.postprocess_stack_limit",
                          "Postprocess Effect exceeds the bounded stack for this scope"));
    if (existing == m_postprocess_effects.end())
        m_postprocess_effects.push_back(std::move(value));
    else
        *existing = std::move(value);
    std::stable_sort(
        m_postprocess_effects.begin(), m_postprocess_effects.end(),
        [](const DesiredPostprocessEffect& left, const DesiredPostprocessEffect& right) {
            if (left.scope != right.scope)
                return left.scope < right.scope;
            if (left.order != right.order)
                return left.order < right.order;
            return left.instance.text() < right.instance.text();
        });
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
SessionState::remove_postprocess_effect(const PostprocessEffectInstanceId& instance,
                                        const PresentationOwner& owner)
{
    std::erase_if(m_postprocess_effects, [&](const DesiredPostprocessEffect& value) {
        return value.instance == instance && value.owner == owner;
    });
    std::erase_if(m_material_parameters, [&](const DesiredMaterialParameter& value) {
        const auto* target = std::get_if<PostprocessMaterialOccurrence>(&value.occurrence);
        return target != nullptr && target->instance == instance && value.owner == owner;
    });
    return Result<void, Diagnostics>::success();
}

const DesiredAudioInstance*
SessionState::desired_audio(const DesiredAudioInstanceId& instance,
                            const PresentationOwner& owner) const noexcept
{
    const auto found = std::find_if(m_desired_audio.begin(), m_desired_audio.end(),
                                    [&instance, &owner](const DesiredAudioInstance& value) {
                                        return value.instance == instance && value.owner == owner;
                                    });
    return found == m_desired_audio.end() ? nullptr : &*found;
}

Result<void, Diagnostics>
SessionState::validate_audio_filter_target(const CompiledProject& project,
                                           const PresentationOwner& owner,
                                           const AudioFilterTarget& target) const
{
    const auto valid_owner = [&](const PresentationOwner& candidate) {
        if (std::holds_alternative<ShellPresentationOwner>(candidate) ||
            std::holds_alternative<ContinuousStagePresentationOwner>(candidate))
            return false;
        if (validate_presentation_owner(project, candidate))
            return true;
        if (m_detached_flow_active &&
            std::ranges::find(m_audio_filter_foreground_owners, candidate) !=
                m_audio_filter_foreground_owners.end())
            return true;
        // Stored detached Flow declarations remain valid identities, but cannot
        // participate in foreground presentation arbitration.
        return std::ranges::any_of(m_detached_flow_executions, [&](const auto& execution) {
            return std::ranges::any_of(execution.context.flow_stack, [&](const auto& frame) {
                if (const auto* scene = std::get_if<SceneFrame>(&frame))
                    return candidate ==
                           PresentationOwner{ScenePresentationOwner{scene->frame_id, scene->scene}};
                if (const auto* dialogue = std::get_if<DialogueFrame>(&frame))
                    return candidate == PresentationOwner{DialoguePresentationOwner{
                                            dialogue->frame_id, dialogue->dialogue}};
                return false;
            });
        });
    };
    const bool valid_target = std::visit(
        [&](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, AudioFilterBusTarget>)
                return filterable_audio_purpose(value.purpose);
            else
                return valid_owner(value.instance_owner);
        },
        target);
    if (!valid_owner(owner) || !valid_target)
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_audio_filter_target", "Audio Filter requires a valid gameplay owner "
                                                   "and a filterable bus or qualified instance"));
    return Result<void, Diagnostics>::success();
}

const DesiredAudioFilter* SessionState::desired_audio_filter(const PresentationOwner& owner,
                                                             const AudioFilterTarget& target,
                                                             AudioFilterKind kind) const noexcept
{
    const auto found = std::ranges::find_if(m_desired_audio_filters, [&](const auto& value) {
        return value.owner == owner && value.target == target && value.kind == kind;
    });
    return found == m_desired_audio_filters.end() ? nullptr : &*found;
}

const DesiredAudioFilter* SessionState::effective_audio_filter(const AudioFilterTarget& target,
                                                               AudioFilterKind kind) const noexcept
{
    const auto active = [&](const PresentationOwner& owner) {
        if (m_detached_flow_active && (std::holds_alternative<ScenePresentationOwner>(owner) ||
                                       std::holds_alternative<DialoguePresentationOwner>(owner)))
            return std::ranges::find(m_audio_filter_foreground_owners, owner) !=
                   m_audio_filter_foreground_owners.end();
        return presentation_owner_is_active(owner);
    };
    if (const auto* instance = std::get_if<AudioFilterInstanceTarget>(&target)) {
        if (!active(instance->instance_owner) ||
            !desired_audio(instance->instance_id, instance->instance_owner))
            return nullptr;
    }
    const auto precedence =
        [&](const PresentationOwner& owner) -> std::optional<std::pair<int, std::size_t>> {
        if (!active(owner))
            return std::nullopt;
        return std::visit(
            [&](const auto& value) -> std::optional<std::pair<int, std::size_t>> {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, DialoguePresentationOwner> ||
                              std::is_same_v<T, ScenePresentationOwner>) {
                    if (m_detached_flow_active) {
                        const auto found =
                            std::ranges::find(m_audio_filter_foreground_owners, owner);
                        return std::pair{std::is_same_v<T, DialoguePresentationOwner> ? 4 : 3,
                                         static_cast<std::size_t>(
                                             found - m_audio_filter_foreground_owners.begin())};
                    }
                    for (std::size_t i = 0; i < m_flow_stack.size(); ++i) {
                        if (flow_frame_id(m_flow_stack[i]) == value.invocation)
                            return std::pair{std::is_same_v<T, DialoguePresentationOwner> ? 4 : 3,
                                             i};
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<T, CurrentRoomPresentationOwner>) {
                    return std::pair{2, std::size_t{0}};
                } else if constexpr (std::is_same_v<T, RoomPresentationOwner>) {
                    return std::pair{1, std::size_t{0}};
                } else if constexpr (std::is_same_v<T, SessionPresentationOwner>) {
                    return std::pair{0, std::size_t{0}};
                } else {
                    return std::nullopt;
                }
            },
            owner);
    };
    const DesiredAudioFilter* result = nullptr;
    std::optional<std::pair<int, std::size_t>> best;
    for (const auto& filter : m_desired_audio_filters) {
        if (filter.target != target || filter.kind != kind)
            continue;
        const auto rank = precedence(filter.owner);
        if (rank && (!best || *rank > *best)) {
            best = rank;
            result = &filter;
        }
    }
    return result;
}

Result<void, Diagnostics> SessionState::apply_audio_filter_mutation(
    const CompiledProject& project, const PresentationOwner& owner,
    const compiled::AudioFilterMutation& mutation, bool skipping)
{
    using Selector = compiled::AudioFilterOwnerSelector;
    const auto invalid = [] {
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.invalid_audio_filter_target",
                          "Audio Filter target owner or instance is invalid"));
    };
    AudioFilterTarget target;
    if (const auto* bus = std::get_if<compiled::AudioFilterBusSelector>(&mutation.target)) {
        target = AudioFilterBusTarget{bus->purpose};
    } else {
        const auto& instance = std::get<compiled::AudioFilterInstanceSelector>(mutation.target);
        std::optional<PresentationOwner> selected;
        switch (instance.owner) {
        case Selector::Declaring:
            selected = owner;
            break;
        case Selector::Session:
            selected = session_presentation_owner();
            break;
        case Selector::CurrentRoom:
            if (auto room = current_room_presentation_owner())
                selected = *room;
            break;
        case Selector::Room:
            if (instance.room)
                selected = RoomPresentationOwner{*instance.room};
            break;
        case Selector::Scene:
        case Selector::Dialogue:
            for (auto frame = m_flow_stack.rbegin(); frame != m_flow_stack.rend(); ++frame) {
                if (instance.owner == Selector::Scene) {
                    if (const auto* scene = std::get_if<SceneFrame>(&*frame)) {
                        selected = ScenePresentationOwner{scene->frame_id, scene->scene};
                        break;
                    }
                } else if (const auto* dialogue = std::get_if<DialogueFrame>(&*frame)) {
                    selected = DialoguePresentationOwner{dialogue->frame_id, dialogue->dialogue};
                    break;
                }
            }
            break;
        }
        if (!selected || (instance.room.has_value() != (instance.owner == Selector::Room)))
            return invalid();
        target = AudioFilterInstanceTarget{*selected, instance.instance_id};
    }
    if (mutation.fade_ms > max_audio_filter_fade_ms)
        return invalid();
    const auto fade = skipping ? 0U : mutation.fade_ms;
    if (mutation.params) {
        if (!mutation.kind)
            return invalid();
        return upsert_desired_audio_filter(project,
                                           {owner, target, *mutation.kind, *mutation.params}, fade);
    }
    return remove_desired_audio_filter(project, owner, target, mutation.kind, fade);
}

void SessionState::record_audio_filter_transition(const AudioFilterTarget& target,
                                                  AudioFilterKind kind,
                                                  std::optional<DesiredAudioFilter> before,
                                                  std::uint32_t fade_ms)
{
    const auto* winner = effective_audio_filter(target, kind);
    const auto after = winner ? std::optional<DesiredAudioFilter>{*winner} : std::nullopt;
    if (before == after)
        return;
    auto previous = std::ranges::find_if(m_audio_filter_transitions, [&](const auto& hint) {
        return hint.target == target && hint.kind == kind;
    });
    if (previous != m_audio_filter_transitions.end()) {
        if (previous->to == before)
            before = previous->from;
        m_audio_filter_transitions.erase(previous);
    }
    // A zero-duration intermediate mutation may share the publication with
    // a later authored fade. Retain the original effective predecessor even
    // when this individual mutation did not request a ramp.
    if (before != after)
        m_audio_filter_transitions.push_back({target, kind, std::move(before), after, fade_ms});
}

Result<void, Diagnostics> SessionState::upsert_desired_audio_filter(const CompiledProject& project,
                                                                    DesiredAudioFilter value,
                                                                    std::uint32_t fade_ms)
{
    auto valid = validate_audio_filter_target(project, value.owner, value.target);
    if (!valid)
        return valid;
    if (fade_ms > max_audio_filter_fade_ms ||
        !valid_audio_filter_parameters(value.kind, value.params))
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_audio_filter_parameters", "Audio Filter parameters are invalid"));
    const auto target = value.target;
    const auto kind = value.kind;
    const auto* winner = effective_audio_filter(target, kind);
    const auto before = winner ? std::optional<DesiredAudioFilter>{*winner} : std::nullopt;
    const auto found = std::ranges::find_if(m_desired_audio_filters, [&](const auto& existing) {
        return existing.owner == value.owner && existing.target == value.target &&
               existing.kind == value.kind;
    });
    if (found == m_desired_audio_filters.end())
        m_desired_audio_filters.push_back(std::move(value));
    else
        *found = std::move(value);
    record_audio_filter_transition(target, kind, before, fade_ms);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::remove_desired_audio_filter(
    const CompiledProject& project, const PresentationOwner& owner, const AudioFilterTarget& target,
    std::optional<AudioFilterKind> kind, std::uint32_t fade_ms)
{
    auto valid = validate_audio_filter_target(project, owner, target);
    if (!valid)
        return valid;
    if (fade_ms > max_audio_filter_fade_ms || (kind && *kind > AudioFilterKind::Reverb))
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_audio_filter_parameters", "Audio Filter kind is invalid"));
    for (const auto k :
         {AudioFilterKind::HighPass, AudioFilterKind::LowPass, AudioFilterKind::Reverb}) {
        if (kind && *kind != k)
            continue;
        const auto* winner = effective_audio_filter(target, k);
        const auto before = winner ? std::optional<DesiredAudioFilter>{*winner} : std::nullopt;
        std::erase_if(m_desired_audio_filters, [&](const auto& filter) {
            return filter.owner == owner && filter.target == target && filter.kind == k;
        });
        record_audio_filter_transition(target, k, before, fade_ms);
    }
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::admit_desired_audio(const CompiledProject& project,
                                                            DesiredAudioInstance value,
                                                            const ResolvedRoomPresentation* room)
{
    if (!value.spatial_binding)
        return upsert_desired_audio(project, std::move(value));
    auto& target = value.spatial_binding->target;
    auto* node = std::get_if<compiled::StageNodeAudioSpatialBinding>(&target);
    // The loop may outlive this visit, so keep the Room and not the visit that is active now.
    if (node && m_room_visit &&
        (node->owner == compiled::AudioSpatialNodeOwner::ActiveRoom ||
         (!node->owner && std::holds_alternative<DialoguePresentationOwner>(value.owner)))) {
        node->owner = compiled::AudioSpatialNodeOwner::Room;
        node->room = m_room_visit->room;
    }
    const auto origin = resolve_audio_spatial_origin(project, value.owner, target, room);
    const bool durable = std::holds_alternative<SessionPresentationOwner>(value.owner) ||
                         std::holds_alternative<RoomPresentationOwner>(value.owner);
    const bool returns = std::visit(
        [&](const auto& source) {
            using T = std::decay_t<decltype(source)>;
            if constexpr (std::is_same_v<T, compiled::RoomAnchorAudioSpatialBinding>) {
                return true;
            } else if constexpr (std::is_same_v<T, compiled::StageNodeAudioSpatialBinding>) {
                const auto* owned = std::get_if<RoomPresentationOwner>(&value.owner);
                const auto id = source.room              ? source.room
                                : owned && !source.owner ? std::optional{owned->room}
                                                         : std::nullopt;
                const auto* spatial = project.spatial();
                if (id && spatial) {
                    const auto mounts = spatial->room_mounts.find(*id);
                    if (mounts != spatial->room_mounts.end() &&
                        std::ranges::find(mounts->second, source.slot, &RoomStageMount::slot) !=
                            mounts->second.end())
                        return true;
                }
                if (!origin)
                    return false;
                // A Stage that a command mounted for this visit never comes back.
                const auto& mounted_by = std::get<StageNodeKey>(*origin).mount.owner;
                return !durable ||
                       !std::holds_alternative<CurrentRoomPresentationOwner>(mounted_by);
            } else if constexpr (std::is_same_v<
                                     T, compiled::CharacterPresentationAudioSpatialBinding>) {
                const auto* scoped = std::get_if<ScopedActorKey>(&source.actor);
                if (!scoped)
                    return true;
                if (!origin)
                    return false;
                // It resolved, so exactly one owner presents it.
                for (const auto& actor : actors())
                    if (actor.key == ActorPresentationKey{*scoped})
                        return actor.owner == value.owner ||
                               std::holds_alternative<SessionPresentationOwner>(actor.owner);
                return false;
            } else {
                return origin.has_value();
            }
        },
        target);
    if (!returns)
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.audio_spatial_binding_unavailable",
                          "Audio Spatial Binding target is missing, ambiguous or ends before the "
                          "loop does"));
    return upsert_desired_audio(project, std::move(value));
}

Result<void, Diagnostics> SessionState::upsert_desired_audio(const CompiledProject& project,
                                                             DesiredAudioInstance value)
{
    auto owner = validate_presentation_owner(project, value.owner);
    const auto* asset = project.find_asset(value.asset);
    const bool purpose_valid = value.purpose == compiled::AudioPurpose::Music ||
                               value.purpose == compiled::AudioPurpose::Ambience;
    const bool spatial_binding_valid = [&] {
        if (!value.spatial_binding)
            return true;
        const auto& target = value.spatial_binding->target;
        const auto* node = std::get_if<compiled::StageNodeAudioSpatialBinding>(&target);
        const auto* presentation =
            std::get_if<compiled::CharacterPresentationAudioSpatialBinding>(&target);
        const auto* character =
            presentation ? std::get_if<CharacterActorKey>(&presentation->actor) : nullptr;
        if (!compiled::valid_audio_spatial_binding(*value.spatial_binding, value.purpose,
                                                   value.pan) ||
            unresolved_audio_spatial_member(
                target, project.spatial(),
                [&](const RoomId& id) { return project.find_room(id); }) ||
            (character && !project.find_character(character->character)) ||
            (presentation &&
             std::holds_alternative<compiled::DialogueSlotActor>(presentation->actor)) ||
            (node && node->owner == compiled::AudioSpatialNodeOwner::Invocation &&
             !std::holds_alternative<ScenePresentationOwner>(value.owner)) ||
            (node && node->owner == compiled::AudioSpatialNodeOwner::ActiveRoom))
            return false;
        // A scene-actor slot lives and dies with the Scene that owns the loop. Other targets may be
        // unmounted now and return later.
        return !std::holds_alternative<compiled::SceneActorAudioSpatialBinding>(target) ||
               (std::holds_alternative<ScenePresentationOwner>(value.owner) &&
                resolve_audio_spatial_origin(project, value.owner, target).has_value());
    }();
    // Tracking is the only sampling a loop can restore, so it is never stored.
    if (value.spatial_binding &&
        value.spatial_binding->sampling == compiled::AudioSpatialSampling::Track)
        value.spatial_binding->sampling.reset();
    if (!owner || !purpose_valid || asset == nullptr || asset->kind != compiled::AssetKind::Audio ||
        !std::isfinite(value.gain) || value.gain < 0.0 || value.gain > 1.0 ||
        !std::isfinite(value.pan) || value.pan < -1.0 || value.pan > 1.0 ||
        !spatial_binding_valid || (value.spatial_binding && value.spatial_binding->sampling) ||
        value.pause_policy > compiled::AudioPausePolicy::Unscaled || value.fade_in.count() < 0 ||
        value.fade_out.count() < 0 || !compiled::valid_audio_loop_override(value.loop_range) ||
        (value.start_ms && *value.start_ms > compiled::max_audio_time_ms))
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_desired_audio",
            "Desired audio requires an active owner, Music or Ambience Purpose, Audio Asset, valid "
            "Pause Policy/gain/pan/Spatial Binding, and nonnegative fade policy"));

    if (value.replacement_key) {
        std::erase_if(m_desired_audio, [&value](const DesiredAudioInstance& current) {
            return current.owner == value.owner &&
                   current.replacement_key == value.replacement_key &&
                   current.instance != value.instance;
        });
    }
    const auto found =
        std::find_if(m_desired_audio.begin(), m_desired_audio.end(),
                     [&value](const DesiredAudioInstance& current) {
                         return current.instance == value.instance && current.owner == value.owner;
                     });
    if (found == m_desired_audio.end())
        m_desired_audio.push_back(std::move(value));
    else
        *found = std::move(value);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::remove_desired_audio(const DesiredAudioInstanceId& instance,
                                                             const PresentationOwner& owner)
{
    std::erase_if(m_desired_audio, [&instance, &owner](const DesiredAudioInstance& value) {
        return value.instance == instance && value.owner == owner;
    });
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::remove_desired_audio_purpose(compiled::AudioPurpose purpose,
                                                                     const PresentationOwner& owner)
{
    if (purpose != compiled::AudioPurpose::Music && purpose != compiled::AudioPurpose::Ambience)
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.invalid_desired_audio_purpose",
                          "Only Music and Ambience are persistent desired-audio Purposes"));
    std::erase_if(m_desired_audio, [&purpose, &owner](const DesiredAudioInstance& value) {
        return value.purpose == purpose && value.owner == owner;
    });
    return Result<void, Diagnostics>::success();
}

std::optional<AudioSpatialOrigin> SessionState::resolve_audio_spatial_origin(
    const CompiledProject& project, const PresentationOwner& owner,
    const compiled::AudioSpatialTarget& target, const ResolvedRoomPresentation* room) const
{
    using Origin = std::optional<AudioSpatialOrigin>;
    // Only the current Room is mounted.
    const auto current_room = [&](const RoomId& id) -> const compiled::RoomDefinition* {
        if (!m_room_visit || m_room_visit->room != id)
            return nullptr;
        const auto* configured = runtime_room(*this, id);
        return configured ? configured : project.find_room(id);
    };
    const auto actor_origin = [&](const ActorPresentationKey& key) -> Origin {
        // Two owners may reuse a scoped instance name. Neither is the exact one.
        return std::ranges::count(actors(), key, &DesiredActorPresentation::key) == 1
                   ? Origin{ActorAudioOrigin{key}}
                   : std::nullopt;
    };
    // A Scene that owns the playback, or the innermost Scene that invoked it.
    const auto invoking_scene = [&]() -> std::optional<ScenePresentationOwner> {
        if (const auto* scene = std::get_if<ScenePresentationOwner>(&owner))
            return *scene;
        const auto* dialogue = std::get_if<DialoguePresentationOwner>(&owner);
        bool found = dialogue == nullptr;
        for (auto it = m_flow_stack.rbegin(); it != m_flow_stack.rend(); ++it) {
            const auto* frame = std::get_if<DialogueFrame>(&*it);
            found = found || (frame && frame->frame_id == dialogue->invocation);
            if (const auto* scene = std::get_if<SceneFrame>(&*it); found && scene)
                return ScenePresentationOwner{scene->frame_id, scene->scene};
        }
        return std::nullopt;
    };
    const auto stage_node = [&](const compiled::StageNodeAudioSpatialBinding& value,
                                const PresentationOwner& mounted_by,
                                const std::optional<RoomId>& authored_by) -> Origin {
        const auto* spatial = project.spatial();
        if (!spatial)
            return std::nullopt;
        StageMountKey key{mounted_by, value.slot};
        std::optional<StageId> stage;
        if (const auto* mounted = mounted_stage(key)) {
            stage = mounted->stage;
        } else if (authored_by) {
            const auto* mounts = room_configuration_mounts(*spatial, *authored_by,
                                                           runtime_room(*this, *authored_by));
            if (!mounts)
                return std::nullopt;
            const auto mount = std::ranges::find(*mounts, value.slot, &RoomStageMount::slot);
            if (mount == mounts->end())
                return std::nullopt;
            key = normalize_configured_room_mount(*spatial, mounted_by, *mount);
            stage = mount->stage;
        }
        return stage && value.address.composition_instances.empty() &&
                       find_mounted_stage_node(*spatial, RoomStageMount{value.slot, *stage},
                                               value.address)
                   ? Origin{StageNodeKey{std::move(key), value.address}}
                   : std::nullopt;
    };
    const auto room_node = [&](const compiled::StageNodeAudioSpatialBinding& value,
                               const RoomId& id) -> Origin {
        const auto current = current_room_presentation_owner();
        if (!current || current->room != id)
            return std::nullopt;
        // A command may mount a Stage for this visit or for the Room itself.
        const RoomPresentationOwner durable{id};
        return mounted_stage({*current, value.slot}) || !mounted_stage({durable, value.slot})
                   ? stage_node(value, *current, id)
                   : stage_node(value, durable, id);
    };
    const auto scene_node = [&](const compiled::StageNodeAudioSpatialBinding& value) -> Origin {
        const auto scene = invoking_scene();
        const auto* definition = scene ? project.find_scene(scene->scene) : nullptr;
        if (!definition)
            return std::nullopt;
        const auto* staged = std::get_if<compiled::StagedRoomSceneStage>(&definition->stage);
        return stage_node(value, *scene, staged ? std::optional{staged->room} : std::nullopt);
    };
    return std::visit(
        [&](const auto& value) -> Origin {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, compiled::SceneActorAudioSpatialBinding>) {
                if (!std::holds_alternative<ScenePresentationOwner>(owner) &&
                    !std::holds_alternative<DialoguePresentationOwner>(owner))
                    return std::nullopt;
                const auto scene = invoking_scene();
                return scene ? actor_origin(SceneActorKey{*scene, value.slot}) : std::nullopt;
            } else if constexpr (std::is_same_v<T, compiled::RoomAnchorAudioSpatialBinding>) {
                const auto* configured = current_room(value.room);
                return configured && std::ranges::find(configured->anchors, value.anchor,
                                                       &compiled::RoomAnchor::id) !=
                                         configured->anchors.end()
                           ? Origin{value}
                           : std::nullopt;
            } else if constexpr (std::is_same_v<T, compiled::StageNodeAudioSpatialBinding>) {
                using Owner = compiled::AudioSpatialNodeOwner;
                if (value.owner == Owner::Invocation)
                    return scene_node(value);
                if (value.owner == Owner::RuntimeSession)
                    return stage_node(value, session_presentation_owner(), std::nullopt);
                if (value.owner == Owner::Room)
                    return value.room ? room_node(value, *value.room) : std::nullopt;
                const auto active = [&]() -> Origin {
                    return m_room_visit ? room_node(value, m_room_visit->room) : std::nullopt;
                };
                if (value.owner == Owner::ActiveRoom)
                    return active();
                return std::visit(
                    [&](const auto& declared) -> Origin {
                        using O = std::decay_t<decltype(declared)>;
                        if constexpr (std::is_same_v<O, ScenePresentationOwner>)
                            return scene_node(value);
                        else if constexpr (std::is_same_v<O, DialoguePresentationOwner>)
                            return active();
                        else if constexpr (std::is_same_v<O, CurrentRoomPresentationOwner> ||
                                           std::is_same_v<O, RoomPresentationOwner>)
                            return room_node(value, declared.room);
                        else if constexpr (std::is_same_v<O, SessionPresentationOwner>)
                            return stage_node(value, declared, std::nullopt);
                        else
                            return std::nullopt;
                    },
                    owner);
            } else {
                return std::visit(
                    [&](const auto& key) -> Origin {
                        using K = std::decay_t<decltype(key)>;
                        if constexpr (std::is_same_v<K, CharacterActorKey>) {
                            if (!m_room_visit ||
                                effective_room(project, key.character) != m_room_visit->room)
                                return std::nullopt;
                            if (room && std::ranges::find(
                                            room->actors,
                                            ResolvedRoomActorId{
                                                PersistentCharacterPresentationId{key.character}},
                                            &ResolvedRoomActor::id) == room->actors.end())
                                return std::nullopt;
                            return ActorAudioOrigin{key};
                        } else if constexpr (std::is_same_v<K, compiled::RoomCastActor>) {
                            const auto* spatial = project.spatial();
                            const auto current = current_room_presentation_owner();
                            if (!spatial || !current || current->room != key.room)
                                return std::nullopt;
                            const auto* mounts = room_configuration_mounts(
                                *spatial, key.room, runtime_room(*this, key.room));
                            if (!mounts)
                                return std::nullopt;
                            const auto mount =
                                std::ranges::find(*mounts, key.slot, &RoomStageMount::slot);
                            const auto stage = mount == mounts->end()
                                                   ? spatial->stages.end()
                                                   : spatial->stages.find(mount->stage);
                            if (stage == spatial->stages.end() ||
                                std::ranges::find(stage->second.cast, key.entry,
                                                  &StageCastEntry::id) == stage->second.cast.end())
                                return std::nullopt;
                            if (room) {
                                const auto draft = std::ranges::find(room->stage_drafts, key.slot,
                                                                     &RoomStageResolveDraft::slot);
                                if (draft == room->stage_drafts.end() ||
                                    std::ranges::find(draft->visible_cast, key.entry) ==
                                        draft->visible_cast.end())
                                    return std::nullopt;
                            }
                            return ActorAudioOrigin{
                                stage_cast_actor_key(mount->stage, key.entry),
                                normalize_configured_room_mount(*spatial, *current, *mount)};
                        } else if constexpr (std::is_same_v<K, ScopedActorKey>) {
                            return actor_origin(key);
                        } else {
                            const auto* dialogue = std::get_if<DialoguePresentationOwner>(&owner);
                            for (const auto& entry : m_flow_stack) {
                                const auto* frame = std::get_if<DialogueFrame>(&entry);
                                if (!dialogue || !frame || frame->frame_id != dialogue->invocation)
                                    continue;
                                const auto slot =
                                    std::ranges::find(frame->stage_slots, key.slot,
                                                      &DialogueStageSlotRuntimeState::slot);
                                if (slot == frame->stage_slots.end() || !slot->value)
                                    return std::nullopt;
                                const auto instance = StrongId<ScopedActorInstanceTag>::create(
                                    "dialogue-" + std::to_string(frame->frame_id.number()) + "-" +
                                    slot->slot.text());
                                return instance ? Origin{ActorAudioOrigin{
                                                      ScopedActorKey{*instance.value_if()}}}
                                                : std::nullopt;
                            }
                            return std::nullopt;
                        }
                    },
                    value.actor);
            }
        },
        target);
}

const InteractableState* SessionState::interactable(const InteractableInstanceId& id) const noexcept
{
    const auto found =
        std::find_if(m_interactables.begin(), m_interactables.end(),
                     [&id](const InteractableState& value) { return value.interactable == id; });
    return found == m_interactables.end() ? nullptr : &*found;
}

const CharacterWorldState* SessionState::character_world(const CharacterId& id) const noexcept
{
    const auto found =
        std::find_if(m_character_world.begin(), m_character_world.end(),
                     [&id](const CharacterWorldState& value) { return value.character == id; });
    return found == m_character_world.end() ? nullptr : &*found;
}

std::optional<RoomId> SessionState::effective_room(const CompiledProject& project,
                                                   const CharacterId& id) const noexcept
{
    if (runtime_character(*this, id) == nullptr)
        return std::nullopt;
    const auto* state = character_world(id);
    if (state == nullptr)
        return std::nullopt;
    const auto* room = std::get_if<compiled::RoomLocation>(&state->location);
    return room ? std::optional<RoomId>{room->room} : std::nullopt;
}

std::optional<RoomId> SessionState::effective_room(const CompiledProject& project,
                                                   const InteractableInstanceId& id) const noexcept
{
    if (runtime_interactable(*this, id) == nullptr)
        return std::nullopt;
    std::vector<InteractableInstanceId> visited;
    InteractableInstanceId current = id;
    while (std::find(visited.begin(), visited.end(), current) == visited.end()) {
        visited.push_back(current);
        const auto* state = interactable(current);
        if (state == nullptr)
            return std::nullopt;
        if (const auto* room = std::get_if<compiled::RoomLocation>(&state->location))
            return room->room;
        const auto* inventory = std::get_if<compiled::InventoryLocation>(&state->location);
        if (inventory == nullptr)
            return std::nullopt;
        std::optional<RoomId> resolved_room;
        std::optional<InteractableInstanceId> next_interactable;
        std::visit(
            [&](const auto& owner) {
                using T = std::decay_t<decltype(owner)>;
                if constexpr (std::is_same_v<T, compiled::CharacterInventoryOwner>)
                    resolved_room = effective_room(project, owner.character);
                else if constexpr (std::is_same_v<T, RoomFeatureRef>)
                    resolved_room = owner.room;
                else if constexpr (std::is_same_v<T, compiled::InteractableInventoryOwner>)
                    next_interactable = owner.interactable;
                else if constexpr (std::is_same_v<T, InteractableFeatureRef>)
                    next_interactable = owner.interactable;
            },
            inventory->inventory.owner);
        if (resolved_room)
            return resolved_room;
        if (!next_interactable)
            return std::nullopt;
        current = *next_interactable;
    }
    return std::nullopt;
}

std::vector<InteractableInstanceId>
SessionState::inventory_members(const compiled::InventoryRef& inventory) const
{
    std::vector<InteractableInstanceId> members;
    for (const auto& state : m_interactables) {
        const auto* location = std::get_if<compiled::InventoryLocation>(&state.location);
        if (location && location->inventory == inventory)
            members.push_back(state.interactable);
    }
    return members;
}

Result<void, Diagnostics> SessionState::move_character(const CompiledProject& project,
                                                       const CharacterId& id,
                                                       CharacterWorldLocation location)
{
    auto found =
        std::find_if(m_character_world.begin(), m_character_world.end(),
                     [&id](const CharacterWorldState& value) { return value.character == id; });
    if (runtime_character(*this, id) == nullptr || found == m_character_world.end())
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.unknown_character", "Character has no definition or live world state"));
    if (const auto* room = std::get_if<compiled::RoomLocation>(&location);
        room && runtime_room(*this, room->room) == nullptr)
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_character_location", "Character Room Location is unresolved"));
    found->location = std::move(location);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::set_character_enabled(const CompiledProject& project,
                                                              const CharacterId& id, bool enabled)
{
    (void)project;
    auto found =
        std::find_if(m_character_world.begin(), m_character_world.end(),
                     [&id](const CharacterWorldState& value) { return value.character == id; });
    if (runtime_character(*this, id) == nullptr || found == m_character_world.end())
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.unknown_character", "Character has no definition or live world state"));
    found->enabled = enabled;
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::set_character_visible(const CompiledProject& project,
                                                              const CharacterId& id, bool visible)
{
    (void)project;
    auto found =
        std::find_if(m_character_world.begin(), m_character_world.end(),
                     [&id](const CharacterWorldState& value) { return value.character == id; });
    if (runtime_character(*this, id) == nullptr || found == m_character_world.end())
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.unknown_character", "Character has no definition or live world state"));
    found->visible = visible;
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::move_interactable(const CompiledProject& project,
                                                          const InteractableInstanceId& id,
                                                          compiled::InteractableLocation location)
{
    auto found =
        std::find_if(m_interactables.begin(), m_interactables.end(),
                     [&id](const InteractableState& value) { return value.interactable == id; });
    if (runtime_interactable(*this, id) == nullptr || found == m_interactables.end())
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.unknown_interactable", "Interactable has no definition or live state"));
    if (!valid_interactable_location(project, *this, location))
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_interactable_location", "Interactable Location is unresolved"));
    if (const auto* inventory = std::get_if<compiled::InventoryLocation>(&location)) {
        std::vector<InteractableInstanceId> visited{id};
        auto owner = inventory_interactable_owner(inventory->inventory);
        while (owner) {
            if (std::find(visited.begin(), visited.end(), *owner) != visited.end())
                return Result<void, Diagnostics>::failure(
                    feature_error("runtime.inventory_containment_cycle",
                                  "Inventory containment must be acyclic"));
            visited.push_back(*owner);
            const auto* owner_state = interactable(*owner);
            if (owner_state == nullptr)
                return Result<void, Diagnostics>::failure(
                    feature_error("runtime.invalid_inventory_owner",
                                  "Inventory owner has no live Interactable state"));
            const auto* owner_inventory =
                std::get_if<compiled::InventoryLocation>(&owner_state->location);
            owner = owner_inventory ? inventory_interactable_owner(owner_inventory->inventory)
                                    : std::nullopt;
        }
    }
    found->location = std::move(location);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::set_interactable_enabled(const CompiledProject& project,
                                                                 const InteractableInstanceId& id,
                                                                 bool enabled)
{
    (void)project;
    auto found =
        std::find_if(m_interactables.begin(), m_interactables.end(),
                     [&id](const InteractableState& value) { return value.interactable == id; });
    if (runtime_interactable(*this, id) == nullptr || found == m_interactables.end())
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.unknown_interactable", "Interactable has no definition or live state"));
    found->enabled = enabled;
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::set_interactable_visible(const CompiledProject& project,
                                                                 const InteractableInstanceId& id,
                                                                 bool visible)
{
    (void)project;
    auto found =
        std::find_if(m_interactables.begin(), m_interactables.end(),
                     [&id](const InteractableState& value) { return value.interactable == id; });
    if (runtime_interactable(*this, id) == nullptr || found == m_interactables.end())
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.unknown_interactable", "Interactable has no definition or live state"));
    found->visible = visible;
    return Result<void, Diagnostics>::success();
}

std::uint64_t SessionState::room_visits(const RoomId& room) const noexcept
{
    const auto found = m_room_visits.find(room);
    return found == m_room_visits.end() ? 0 : found->second;
}

Result<void, Diagnostics> SessionState::record_room_visit(const CompiledProject& project,
                                                          const RoomId& room)
{
    if (runtime_room(*this, room) == nullptr)
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.unknown_room", "Room visit target does not exist"));
    auto found = m_room_visits.find(room);
    if (found == m_room_visits.end()) {
        m_room_visits.emplace(room, 1);
        return Result<void, Diagnostics>::success();
    }
    if (found->second == std::numeric_limits<std::uint64_t>::max())
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.history_overflow", "Room visit counter cannot be incremented"));
    ++found->second;
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
SessionState::commit_room_entry(const CompiledProject& project, const RoomId& room,
                                std::optional<compiled::RoomExitRef> entry_exit,
                                bool reset_continuous)
{
    const auto* definition = runtime_room(*this, room);
    if (definition == nullptr)
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.unknown_room", "Room entry target does not exist"));
    if (!valid_background(project, definition->background))
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.invalid_background",
                          "Room entry background contains an invalid Asset reference"));

    const auto visit = m_room_visits.find(room);
    if (visit != m_room_visits.end() && visit->second == std::numeric_limits<std::uint64_t>::max())
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.history_overflow", "Room visit counter cannot be incremented"));
    if (m_room_entry_sequence == std::numeric_limits<std::uint64_t>::max())
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.history_overflow", "Room entry sequence cannot be incremented"));

    SessionState candidate = *this;
    for (const auto& overlay : definition->overlays) {
        auto mounted = candidate.upsert_mounted_layout(
            project, DesiredMountedLayout{RoomOverlayLayoutMountKey{room, overlay.id},
                                          RoomPresentationOwner{room},
                                          overlay.layout,
                                          room_overlay_policy(overlay.order, overlay.visible,
                                                              overlay.during_modal_activity),
                                          {},
                                          PresentationCompositionGroup::World,
                                          std::nullopt,
                                          {},
                                          {}});
        if (!mounted)
            return mounted;
    }
    for (const auto& placement : definition->placements) {
        if (!placement.presentation.layout || !placement.presentation.layout_order)
            continue;
        auto mounted = candidate.upsert_mounted_layout(
            project, DesiredMountedLayout{
                         RoomPlacementLayoutMountKey{room, placement.id},
                         RoomPresentationOwner{room},
                         *placement.presentation.layout,
                         room_overlay_policy(*placement.presentation.layout_order, true,
                                             placement.presentation.layout_during_modal_activity),
                         {},
                         PresentationCompositionGroup::World,
                         std::nullopt,
                         {},
                         {}});
        if (!mounted)
            return mounted;
    }

    const auto* previous_mode = std::get_if<RoomMode>(&candidate.m_mode);
    const std::optional<RoomId> source_room = previous_mode ? std::optional(previous_mode->room)
                                              : entry_exit  ? std::optional(entry_exit->room)
                                                            : std::nullopt;
    if (entry_exit) {
        const auto* source = runtime_room(*this, entry_exit->room);
        const auto* exit = source == nullptr ? nullptr : [&]() -> const compiled::RoomExit* {
            const auto found = std::find_if(source->exits.begin(), source->exits.end(),
                                            [&entry_exit](const compiled::RoomExit& candidate) {
                                                return candidate.id == entry_exit->exit_id;
                                            });
            return found == source->exits.end() ? nullptr : &*found;
        }();
        if (source == nullptr || exit == nullptr || exit->target != room || !source_room ||
            *source_room != entry_exit->room)
            return Result<void, Diagnostics>::failure(
                feature_error("runtime.invalid_room_visit_context",
                              "Room entry exit does not match the source and target Rooms"));
    }
    auto visit_instance = candidate.allocate_room_visit_instance_id();
    if (!visit_instance)
        return Result<void, Diagnostics>::failure(visit_instance.error());
    auto candidate_visit = candidate.m_room_visits.find(room);
    if (candidate_visit == candidate.m_room_visits.end())
        candidate.m_room_visits.emplace(room, 1);
    else
        ++candidate_visit->second;
    if (const auto current_owner = candidate.current_room_presentation_owner())
        candidate.remove_presentation_owned_by(*current_owner);
    candidate.reconcile_continuous_stages(project, room, reset_continuous);
    if (reset_continuous)
        candidate.m_continuous_reset = *visit_instance.value_if();
    ++candidate.m_room_entry_sequence;
    candidate.m_room_visit = RoomVisitContext{room,
                                              source_room,
                                              std::move(entry_exit),
                                              RoomEntryCause::DirectedRoomChange,
                                              candidate.m_room_entry_sequence,
                                              candidate.room_visits(room)};
    candidate.m_room_visit_instance = *visit_instance.value_if();
    candidate.m_presented_text.reset();
    candidate.m_active_choice.reset();
    *this = std::move(candidate);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::commit_room_navigation(
    const CompiledProject& project, const RoomPresentationResolution& target, bool reset_continuous)
{
    const auto& target_visit = target.presentation.visit;
    const auto* definition = runtime_room(*this, target_visit.room);
    if (definition == nullptr)
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.unknown_room", "Prepared Room target does not exist"));
    if (!valid_background(project, target.presentation.background))
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.invalid_background",
                          "Prepared Room background contains an invalid Asset reference"));
    const auto expected_visit = room_visits(target_visit.room);
    if (expected_visit == std::numeric_limits<std::uint64_t>::max() ||
        target_visit.visit_index != expected_visit + 1 ||
        m_room_entry_sequence == std::numeric_limits<std::uint64_t>::max() ||
        target_visit.entry_sequence != m_room_entry_sequence + 1)
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.invalid_room_visit_context",
                          "Prepared Room navigation context does not follow committed history"));

    if (target_visit.entry_exit) {
        const auto* source = runtime_room(*this, target_visit.entry_exit->room);
        const auto* exit = source == nullptr ? nullptr : [&]() -> const compiled::RoomExit* {
            const auto found =
                std::find_if(source->exits.begin(), source->exits.end(),
                             [&target_visit](const compiled::RoomExit& candidate) {
                                 return candidate.id == target_visit.entry_exit->exit_id;
                             });
            return found == source->exits.end() ? nullptr : &*found;
        }();
        if (!target_visit.source_room || source == nullptr || exit == nullptr ||
            *target_visit.source_room != target_visit.entry_exit->room ||
            exit->target != target_visit.room)
            return Result<void, Diagnostics>::failure(
                feature_error("runtime.invalid_room_visit_context",
                              "Prepared Room exit does not match the source and target Rooms"));
    }

    SessionState candidate = *this;
    auto visit_instance = candidate.allocate_room_visit_instance_id();
    if (!visit_instance)
        return Result<void, Diagnostics>::failure(visit_instance.error());
    auto visit = candidate.m_room_visits.find(target_visit.room);
    if (visit == candidate.m_room_visits.end())
        candidate.m_room_visits.emplace(target_visit.room, target_visit.visit_index);
    else
        visit->second = target_visit.visit_index;
    if (const auto current_owner = candidate.current_room_presentation_owner())
        candidate.remove_presentation_owned_by(*current_owner);
    candidate.reconcile_continuous_stages(project, target_visit.room, reset_continuous);
    if (reset_continuous)
        candidate.m_continuous_reset = *visit_instance.value_if();

    for (const auto& overlay : target.presentation.overlays) {
        const auto authored = std::find_if(
            definition->overlays.begin(), definition->overlays.end(),
            [&overlay](const compiled::RoomOverlay& value) { return value.id == overlay.overlay; });
        if (authored == definition->overlays.end() || authored->layout != overlay.layout)
            return Result<void, Diagnostics>::failure(
                feature_error("runtime.invalid_room_overlay",
                              "Prepared Room overlay does not match the compiled Room definition"));
        auto mounted = candidate.upsert_mounted_layout(
            project,
            DesiredMountedLayout{RoomOverlayLayoutMountKey{target_visit.room, overlay.overlay},
                                 RoomPresentationOwner{target_visit.room},
                                 overlay.layout,
                                 room_overlay_policy(authored->order, overlay.visible,
                                                     authored->during_modal_activity),
                                 {},
                                 PresentationCompositionGroup::World,
                                 std::nullopt,
                                 {},
                                 {}});
        if (!mounted)
            return mounted;
    }
    for (const auto& placement : definition->placements) {
        if (!placement.presentation.layout || !placement.presentation.layout_order)
            continue;
        auto mounted = candidate.upsert_mounted_layout(
            project, DesiredMountedLayout{
                         RoomPlacementLayoutMountKey{target_visit.room, placement.id},
                         RoomPresentationOwner{target_visit.room},
                         *placement.presentation.layout,
                         room_overlay_policy(*placement.presentation.layout_order, true,
                                             placement.presentation.layout_during_modal_activity),
                         {},
                         PresentationCompositionGroup::World,
                         std::nullopt,
                         {},
                         {}});
        if (!mounted)
            return mounted;
    }

    candidate.m_room_entry_sequence = target_visit.entry_sequence;
    candidate.m_room_visit = target_visit;
    candidate.m_room_visit_instance = *visit_instance.value_if();
    candidate.m_presented_text.reset();
    candidate.m_active_choice.reset();
    if (!candidate.m_room_visit || *candidate.m_room_visit != target_visit)
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_room_visit_context",
            "Committed Room navigation did not reproduce the prepared visit context"));
    *this = std::move(candidate);
    return Result<void, Diagnostics>::success();
}

std::uint64_t SessionState::dialogue_line_visits(const DialogueLineHistoryKey& key) const noexcept
{
    return history_count(m_dialogue_line_history, key);
}

std::uint64_t
SessionState::dialogue_choice_visits(const DialogueChoiceHistoryKey& key) const noexcept
{
    return history_count(m_dialogue_choice_history, key);
}

Result<void, Diagnostics> SessionState::record_dialogue_line(const CompiledProject& project,
                                                             const DialogueLineHistoryKey& key)
{
    const auto* dialogue = project.find_dialogue(key.dialogue);
    if (dialogue == nullptr || find_dialogue_line(*dialogue, key.segment) == nullptr)
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_dialogue_line", "Dialogue line history target does not exist"));
    return increment_history(m_dialogue_line_history, key);
}

Result<void, Diagnostics> SessionState::record_dialogue_choice(const CompiledProject& project,
                                                               const DialogueChoiceHistoryKey& key)
{
    const auto* dialogue = project.find_dialogue(key.dialogue);
    if (dialogue == nullptr || !has_dialogue_choice_edge(*dialogue, key.edge))
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_dialogue_choice", "Dialogue choice history target does not exist"));
    return increment_history(m_dialogue_choice_history, key);
}

Result<void, Diagnostics> SessionState::append_text_log(const CompiledProject& project,
                                                        TextLogEntry entry)
{
    if (entry.kind > TextLogEntryKind::Notification ||
        !text_log_kind_matches_origin(entry.kind, entry.origin) ||
        (entry.speaker && runtime_character(*this, *entry.speaker) == nullptr) ||
        !valid_text_log_origin(project, entry.origin))
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.invalid_text_log_entry",
                          "Text-log entry contains an invalid typed reference"));
    if (m_next_text_log_occurrence_id == std::numeric_limits<std::uint64_t>::max())
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.text_log_occurrence_overflow", "Text log identity exhausted"));
    entry.occurrence_id = m_next_text_log_occurrence_id++;
    m_text_log.push_back(std::move(entry));
    return Result<void, Diagnostics>::success();
}

Result<std::optional<LayoutId>, Diagnostics> SessionState::layout(compiled::LayoutSlot slot) const
{
    if (slot > compiled::LayoutSlot::Custom)
        return Result<std::optional<LayoutId>, Diagnostics>::failure(
            feature_error("runtime.invalid_layout_slot", "Layout slot is invalid"));
    const MountedLayoutPresentationKey key = ReservedLayoutMountKey{slot};
    const auto found =
        std::find_if(m_mounted_layouts.begin(), m_mounted_layouts.end(),
                     [&key](const DesiredMountedLayout& state) {
                         return state.key == key && presentation_authority(state.owner) ==
                                                        PresentationAuthority::Gameplay;
                     });
    return Result<std::optional<LayoutId>, Diagnostics>::success(
        found == m_mounted_layouts.end() ? std::nullopt : std::optional<LayoutId>{found->layout});
}

Result<void, Diagnostics> SessionState::upsert_mounted_layout(const CompiledProject& project,
                                                              DesiredMountedLayout value)
{
    auto owner = validate_presentation_owner(project, value.owner);
    const auto* layout_definition = project.find_layout(value.layout);
    bool key_valid = false;
    std::visit(
        [&](const auto& key) {
            using T = std::decay_t<decltype(key)>;
            if constexpr (std::is_same_v<T, ReservedLayoutMountKey>) {
                key_valid = key.slot <= compiled::LayoutSlot::Custom;
            } else if constexpr (std::is_same_v<T, RoomOverlayLayoutMountKey>) {
                const auto* room = runtime_room(*this, key.room);
                const auto found = room == nullptr
                                       ? static_cast<const compiled::RoomOverlay*>(nullptr)
                                       : [&]() -> const compiled::RoomOverlay* {
                    const auto item = std::find_if(room->overlays.begin(), room->overlays.end(),
                                                   [&key](const compiled::RoomOverlay& overlay) {
                                                       return overlay.id == key.overlay;
                                                   });
                    return item == room->overlays.end() ? nullptr : &*item;
                }();
                const auto* room_owner = std::get_if<RoomPresentationOwner>(&value.owner);
                key_valid = found != nullptr && found->layout == value.layout &&
                            room_owner != nullptr && room_owner->room == key.room &&
                            value.policy.plane == PresentationPlane::WorldOverlay &&
                            value.composition_group == PresentationCompositionGroup::World;
            } else if constexpr (std::is_same_v<T, RoomPlacementLayoutMountKey>) {
                const auto* room = runtime_room(*this, key.room);
                const auto found = room == nullptr
                                       ? static_cast<const compiled::RoomPlacement*>(nullptr)
                                       : [&]() -> const compiled::RoomPlacement* {
                    const auto item =
                        std::find_if(room->placements.begin(), room->placements.end(),
                                     [&key](const compiled::RoomPlacement& placement) {
                                         return placement.id == key.placement;
                                     });
                    return item == room->placements.end() ? nullptr : &*item;
                }();
                const auto* room_owner = std::get_if<RoomPresentationOwner>(&value.owner);
                key_valid = found != nullptr && found->presentation.layout &&
                            *found->presentation.layout == value.layout && room_owner != nullptr &&
                            room_owner->room == key.room &&
                            value.policy.plane == PresentationPlane::WorldOverlay &&
                            value.composition_group == PresentationCompositionGroup::World;
            } else {
                key_valid = true;
            }
        },
        value.key);
    if (!owner || layout_definition == nullptr || !key_valid ||
        !valid_layout_policy(value.policy) ||
        !valid_layout_scale_overrides(value.scale_overrides) ||
        value.composition_group > PresentationCompositionGroup::Debug)
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_mounted_layout",
            "Mounted Layout contains an invalid owner, key, Layout, policy, or composition group"));

    if (value.trigger_context) {
        const auto finite = [](double number) { return std::isfinite(number); };
        const bool pointer_valid =
            !value.trigger_context->pointer || (finite(value.trigger_context->pointer->x) &&
                                                finite(value.trigger_context->pointer->y));
        const bool bounds_valid = !value.trigger_context->source_bounds ||
                                  (finite(value.trigger_context->source_bounds->x) &&
                                   finite(value.trigger_context->source_bounds->y) &&
                                   finite(value.trigger_context->source_bounds->width) &&
                                   finite(value.trigger_context->source_bounds->height) &&
                                   value.trigger_context->source_bounds->width >= 0.0 &&
                                   value.trigger_context->source_bounds->height >= 0.0);
        if (!pointer_valid || !bounds_valid)
            return Result<void, Diagnostics>::failure(
                feature_error("runtime.invalid_layout_trigger_context",
                              "Mounted Layout Trigger Context contains invalid geometry"));
    }

    if (value.presentation_parent) {
        auto current_parent = *value.presentation_parent;
        std::vector<LayoutPresentationParent> visited;
        bool invalid_parent = false;
        while (true) {
            if (current_parent.owner == value.owner && current_parent.key == value.key) {
                invalid_parent = true;
                break;
            }
            if (std::find(visited.begin(), visited.end(), current_parent) != visited.end()) {
                invalid_parent = true;
                break;
            }
            visited.push_back(current_parent);
            const auto parent =
                std::find_if(m_mounted_layouts.begin(), m_mounted_layouts.end(),
                             [&](const DesiredMountedLayout& item) {
                                 return item.owner == current_parent.owner &&
                                        item.key == current_parent.key && item.occurrence &&
                                        *item.occurrence == current_parent.occurrence;
                             });
            if (parent == m_mounted_layouts.end()) {
                invalid_parent = true;
                break;
            }
            if (!parent->presentation_parent)
                break;
            current_parent = *parent->presentation_parent;
        }
        if (invalid_parent)
            return Result<void, Diagnostics>::failure(
                feature_error("runtime.invalid_layout_presentation_parent",
                              "Mounted Layout presentation parent is stale, missing, "
                              "self-referential, or cyclic"));
    }

    for (const auto& slot : m_layout_state_slots) {
        if (slot.key != value.key || !layout_state_slot_applies_to_mount(*this, slot, value.owner))
            continue;
        if (!layout_definition->contract.state ||
            !persistable_value_matches(*layout_definition->contract.state, slot.value))
            return Result<void, Diagnostics>::failure(feature_error(
                "runtime.layout_state_reconstruction_failed",
                "Persisted Layout Slot state does not match the Mount's declared State Shape"));
    }

    std::vector<LayoutInputId> assigned_inputs;
    assigned_inputs.reserve(value.inputs.size());
    for (const auto& assignment : value.inputs) {
        if (std::find(assigned_inputs.begin(), assigned_inputs.end(), assignment.input) !=
            assigned_inputs.end())
            return Result<void, Diagnostics>::failure(
                feature_error("runtime.duplicate_layout_input",
                              "Mounted Layout assigns one input more than once"));
        const auto input = std::find_if(layout_definition->contract.inputs.begin(),
                                        layout_definition->contract.inputs.end(),
                                        [&](const LayoutInputDefinition& definition) {
                                            return definition.id == assignment.input;
                                        });
        const bool reserved_context_input =
            assignment.input.text() == inventory_layout_context_input ||
            assignment.input.text() == verb_menu_layout_subject_input;
        if (input == layout_definition->contract.inputs.end() && reserved_context_input) {
            const auto* literal = std::get_if<LayoutLiteralInput>(&assignment.source);
            if (!literal || !std::holds_alternative<std::string>(literal->value))
                return Result<void, Diagnostics>::failure(
                    feature_error("runtime.layout_reserved_context_type_mismatch",
                                  "Reserved Layout context inputs must be literal strings"));
            assigned_inputs.push_back(assignment.input);
            continue;
        }
        if (input == layout_definition->contract.inputs.end())
            return Result<void, Diagnostics>::failure(
                feature_error("runtime.undeclared_layout_input",
                              "Mounted Layout input is not declared by the Layout contract"));
        auto resolved = resolve_layout_input_source(project, *this, assignment.source);
        if (!resolved || !layout_contract_value_matches(input->shape, *resolved.value_if()))
            return Result<void, Diagnostics>::failure(
                !resolved ? std::move(resolved).error()
                          : feature_error("runtime.layout_input_type_mismatch",
                                          "Mounted Layout input does not match its declared type"));
        assigned_inputs.push_back(assignment.input);
    }
    for (const auto& input : layout_definition->contract.inputs) {
        if (!input.default_value && std::find(assigned_inputs.begin(), assigned_inputs.end(),
                                              input.id) == assigned_inputs.end())
            return Result<void, Diagnostics>::failure(
                feature_error("runtime.layout_input_required",
                              "Mounted Layout is missing a required contract input"));
    }

    std::vector<LayoutSignalId> connected_signals;
    connected_signals.reserve(value.connected_signals.size());
    for (const auto& signal : value.connected_signals) {
        if (std::find(connected_signals.begin(), connected_signals.end(), signal) !=
            connected_signals.end())
            return Result<void, Diagnostics>::failure(
                feature_error("runtime.duplicate_layout_signal_connection",
                              "Mounted Layout connects one signal more than once"));
        if (std::none_of(
                layout_definition->contract.signals.begin(),
                layout_definition->contract.signals.end(),
                [&](const LayoutSignalDefinition& definition) { return definition.id == signal; }))
            return Result<void, Diagnostics>::failure(feature_error(
                "runtime.undeclared_layout_signal",
                "Mounted Layout signal connection is not declared by the Layout contract"));
        connected_signals.push_back(signal);
    }
    if (value.hud_controller && (!layout_definition->contract.hud ||
                                 !valid_stage_node_address(value.hud_controller->address) ||
                                 !value.hud_controller->address.composition_instances.empty()))
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_hud_connection",
            "A HUD connection requires contract.hud and a public Controller Node path"));
    if (!value.feed_bindings.empty()) {
        if (std::holds_alternative<ShellPresentationOwner>(value.owner) ||
            std::holds_alternative<RoomOverlayLayoutMountKey>(value.key) ||
            std::holds_alternative<RoomPlacementLayoutMountKey>(value.key) ||
            (value.policy.plane != PresentationPlane::GameUi &&
             value.policy.plane != PresentationPlane::Modal))
            return Result<void, Diagnostics>::failure(feature_error(
                "layout.camera_feed_unsupported_context",
                "Camera feed bindings are allowed only on custom screen GameUi or Modal Mounts"));
        for (std::size_t index = 0; index < value.feed_bindings.size(); ++index) {
            const auto& binding = value.feed_bindings[index];
            const auto declared = std::ranges::any_of(
                layout_definition->contract.feeds,
                [&](const LayoutFeedPortDefinition& port) { return port.id == binding.port; });
            if (!declared)
                return Result<void, Diagnostics>::failure(
                    feature_error("runtime.undeclared_layout_feed_port",
                                  "Mounted Layout feed binding '" + binding.port +
                                      "' is not declared by the Layout contract"));
            if (std::holds_alternative<ShellPresentationOwner>(binding.mount.owner))
                return Result<void, Diagnostics>::failure(
                    feature_error("runtime.invalid_layout_feed_binding",
                                  "A camera feed binding cannot target a Shell owner"));
            if (const auto* continuous =
                    std::get_if<ContinuousStagePresentationOwner>(&binding.mount.owner);
                continuous && project.spatial() &&
                !valid_continuous_stage_surface(*project.spatial(), binding.mount, binding.surface))
                return Result<void, Diagnostics>::failure(feature_error(
                    "runtime.invalid_layout_feed_binding",
                    "Camera feed binding targets an unknown continuous Stage surface"));
            for (std::size_t other = 0; other < index; ++other) {
                if (value.feed_bindings[other].port == binding.port)
                    return Result<void, Diagnostics>::failure(feature_error(
                        "runtime.duplicate_layout_feed_binding",
                        "Mounted Layout binds feed port '" + binding.port + "' more than once"));
            }
        }
    }

    const auto mounted_layout = value.layout;
    const auto mounted_key = value.key;
    const auto mounted_owner = value.owner;
    auto erase_descendants = [&](const PresentationOwner& parent_owner,
                                 const MountedLayoutPresentationKey& parent_key,
                                 LayoutMountOccurrenceId parent_occurrence) {
        std::vector<LayoutPresentationParent> retired{
            {parent_owner, parent_key, parent_occurrence}};
        for (std::size_t index = 0; index < retired.size(); ++index) {
            const auto current = retired[index];
            for (const auto& mounted : m_mounted_layouts) {
                if (!mounted.presentation_parent || *mounted.presentation_parent != current ||
                    !mounted.occurrence)
                    continue;
                const LayoutPresentationParent descendant{mounted.owner, mounted.key,
                                                          *mounted.occurrence};
                if (std::find(retired.begin(), retired.end(), descendant) == retired.end())
                    retired.push_back(descendant);
            }
        }
        std::erase_if(m_mounted_layouts, [&](const DesiredMountedLayout& mounted) {
            return mounted.presentation_parent &&
                   std::find(retired.begin(), retired.end(), *mounted.presentation_parent) !=
                       retired.end();
        });
    };

    if (value.replacement_group) {
        std::vector<LayoutPresentationParent> replaced;
        for (const auto& mounted : m_mounted_layouts) {
            if (mounted.replacement_group == value.replacement_group &&
                !(mounted.owner == value.owner && mounted.key == value.key) && mounted.occurrence)
                replaced.push_back({mounted.owner, mounted.key, *mounted.occurrence});
        }
        for (const auto& mount : replaced)
            erase_descendants(mount.owner, mount.key, mount.occurrence);
        std::erase_if(m_mounted_layouts, [&](const DesiredMountedLayout& mounted) {
            return mounted.replacement_group == value.replacement_group &&
                   !(mounted.owner == value.owner && mounted.key == value.key);
        });
    }

    auto found = std::find_if(m_mounted_layouts.begin(), m_mounted_layouts.end(),
                              [&value](const DesiredMountedLayout& current) {
                                  return current.key == value.key && current.owner == value.owner;
                              });
    const auto allocate_occurrence = [&]() -> std::optional<LayoutMountOccurrenceId> {
        if (m_next_layout_mount_occurrence == 0)
            return std::nullopt;
        const auto occurrence =
            LayoutMountOccurrenceId::from_number(m_next_layout_mount_occurrence);
        m_next_layout_mount_occurrence =
            m_next_layout_mount_occurrence == std::numeric_limits<std::uint64_t>::max()
                ? 0
                : m_next_layout_mount_occurrence + 1;
        return occurrence;
    };
    if (found == m_mounted_layouts.end()) {
        auto occurrence = allocate_occurrence();
        if (!occurrence)
            return Result<void, Diagnostics>::failure(
                feature_error("runtime.layout_mount_identity_exhausted",
                              "Layout Mount occurrence identity space is exhausted"));
        value.occurrence = *occurrence;
        m_mounted_layouts.push_back(std::move(value));
    } else {
        if (found->layout == value.layout) {
            value.occurrence = found->occurrence;
        } else {
            if (found->occurrence)
                erase_descendants(found->owner, found->key, *found->occurrence);
            found =
                std::find_if(m_mounted_layouts.begin(), m_mounted_layouts.end(),
                             [&value](const DesiredMountedLayout& current) {
                                 return current.key == value.key && current.owner == value.owner;
                             });
            if (found == m_mounted_layouts.end()) {
                auto occurrence = allocate_occurrence();
                if (!occurrence)
                    return Result<void, Diagnostics>::failure(
                        feature_error("runtime.layout_mount_identity_exhausted",
                                      "Layout Mount occurrence identity space is exhausted"));
                value.occurrence = *occurrence;
                m_mounted_layouts.push_back(std::move(value));
                return Result<void, Diagnostics>::success();
            }
            auto occurrence = allocate_occurrence();
            if (!occurrence)
                return Result<void, Diagnostics>::failure(
                    feature_error("runtime.layout_mount_identity_exhausted",
                                  "Layout Mount occurrence identity space is exhausted"));
            value.occurrence = *occurrence;
        }
        *found = std::move(value);
    }
    for (auto& slot : m_layout_state_slots) {
        if (slot.key == mounted_key &&
            layout_state_slot_applies_to_mount(*this, slot, mounted_owner))
            slot.layout = mounted_layout;
    }
    return Result<void, Diagnostics>::success();
}

Result<std::vector<LayoutResolvedInput>, Diagnostics>
SessionState::resolve_layout_inputs(const CompiledProject& project,
                                    const DesiredMountedLayout& value) const
{
    const auto* layout = project.find_layout(value.layout);
    if (!layout)
        return Result<std::vector<LayoutResolvedInput>, Diagnostics>::failure(
            feature_error("runtime.layout_contract_missing",
                          "Mounted Layout references a missing Layout contract"));

    std::vector<LayoutResolvedInput> resolved;
    resolved.reserve(layout->contract.inputs.size() + 1);
    for (const auto& definition : layout->contract.inputs) {
        const auto assignment =
            std::find_if(value.inputs.begin(), value.inputs.end(),
                         [&](const auto& candidate) { return candidate.input == definition.id; });
        RuntimeValue input_value;
        if (assignment != value.inputs.end()) {
            auto current = resolve_layout_input_source(project, const_cast<SessionState&>(*this),
                                                       assignment->source);
            if (!current)
                return Result<std::vector<LayoutResolvedInput>, Diagnostics>::failure(
                    std::move(current).error());
            input_value = std::move(*current.value_if());
        } else if (definition.default_value) {
            input_value = *definition.default_value;
        } else {
            return Result<std::vector<LayoutResolvedInput>, Diagnostics>::failure(feature_error(
                "runtime.layout_input_required", "Mounted Layout is missing a required input"));
        }
        if (!layout_contract_value_matches(definition.shape, input_value))
            return Result<std::vector<LayoutResolvedInput>, Diagnostics>::failure(
                feature_error("runtime.layout_input_type_mismatch",
                              "Resolved Layout input no longer matches its declared type"));
        resolved.push_back(LayoutResolvedInput{definition.id, std::move(input_value)});
    }
    for (const auto& assignment : value.inputs) {
        const bool reserved_context_input =
            assignment.input.text() == inventory_layout_context_input ||
            assignment.input.text() == verb_menu_layout_subject_input;
        if (!reserved_context_input ||
            std::any_of(layout->contract.inputs.begin(), layout->contract.inputs.end(),
                        [&](const auto& definition) { return definition.id == assignment.input; }))
            continue;
        auto current = resolve_layout_input_source(project, const_cast<SessionState&>(*this),
                                                   assignment.source);
        if (!current)
            return Result<std::vector<LayoutResolvedInput>, Diagnostics>::failure(
                std::move(current).error());
        resolved.push_back(LayoutResolvedInput{assignment.input, std::move(*current.value_if())});
    }
    return Result<std::vector<LayoutResolvedInput>, Diagnostics>::success(std::move(resolved));
}

Result<void, Diagnostics> SessionState::validate_layout_signal(
    const CompiledProject& project, const PresentationOwner& owner,
    const MountedLayoutPresentationKey& key, LayoutMountOccurrenceId occurrence,
    const LayoutSignalId& signal, const std::vector<LayoutSignalFieldValue>& fields) const
{
    const auto mounted = std::find_if(
        m_mounted_layouts.begin(), m_mounted_layouts.end(), [&](const DesiredMountedLayout& value) {
            return value.owner == owner && value.key == key && value.occurrence &&
                   *value.occurrence == occurrence;
        });
    if (mounted == m_mounted_layouts.end() || !presentation_owner_is_active(owner))
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.stale_layout_signal",
                          "Layout Signal references a stale or retired Mount occurrence"));
    if (std::find(mounted->connected_signals.begin(), mounted->connected_signals.end(), signal) ==
        mounted->connected_signals.end())
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.layout_signal_not_connected",
                          "Layout Signal is not connected for this Mount occurrence"));

    const auto* layout = project.find_layout(mounted->layout);
    if (!layout)
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.layout_contract_missing",
                          "Mounted Layout references a missing Layout contract"));
    const auto definition = std::find_if(
        layout->contract.signals.begin(), layout->contract.signals.end(),
        [&](const LayoutSignalDefinition& candidate) { return candidate.id == signal; });
    if (definition == layout->contract.signals.end())
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.undeclared_layout_signal", "Layout Signal is not declared by the contract"));

    std::vector<LayoutSignalFieldId> seen;
    seen.reserve(fields.size());
    for (const auto& field : fields) {
        if (std::find(seen.begin(), seen.end(), field.field) != seen.end())
            return Result<void, Diagnostics>::failure(
                feature_error("runtime.duplicate_layout_signal_field",
                              "Layout Signal payload contains one field more than once"));
        const auto field_definition =
            std::find_if(definition->fields.begin(), definition->fields.end(),
                         [&](const LayoutSignalFieldDefinition& candidate) {
                             return candidate.id == field.field;
                         });
        if (field_definition == definition->fields.end())
            return Result<void, Diagnostics>::failure(
                feature_error("runtime.undeclared_layout_signal_field",
                              "Layout Signal payload contains an undeclared field"));
        if (!runtime_value_is_finite(field.value) ||
            !layout_contract_value_matches(field_definition->shape, field.value))
            return Result<void, Diagnostics>::failure(
                feature_error("runtime.layout_signal_field_type_mismatch",
                              "Layout Signal field does not match its declared type"));
        seen.push_back(field.field);
    }
    for (const auto& field : definition->fields) {
        if (field.required && std::find(seen.begin(), seen.end(), field.id) == seen.end())
            return Result<void, Diagnostics>::failure(
                feature_error("runtime.layout_signal_field_required",
                              "Layout Signal payload is missing a required field"));
    }
    return Result<void, Diagnostics>::success();
}

Result<std::optional<PersistableValue>, Diagnostics>
SessionState::layout_state(const CompiledProject& project, const PresentationOwner& owner,
                           const MountedLayoutPresentationKey& key,
                           LayoutMountOccurrenceId occurrence, LayoutStateScope scope) const
{
    const auto mounted = std::find_if(
        m_mounted_layouts.begin(), m_mounted_layouts.end(), [&](const DesiredMountedLayout& value) {
            return value.owner == owner && value.key == key && value.occurrence &&
                   *value.occurrence == occurrence;
        });
    if (mounted == m_mounted_layouts.end())
        return Result<std::optional<PersistableValue>, Diagnostics>::failure(
            feature_error("runtime.layout_state_stale_mount",
                          "Layout state references a stale Mount occurrence"));
    const auto* layout = project.find_layout(mounted->layout);
    if (!layout || !layout->contract.state)
        return Result<std::optional<PersistableValue>, Diagnostics>::failure(feature_error(
            "runtime.layout_state_undeclared", "Layout does not declare a State Shape"));
    auto scope_owner = resolve_layout_state_scope_owner(*this, owner, scope);
    if (!scope_owner)
        return Result<std::optional<PersistableValue>, Diagnostics>::failure(scope_owner.error());
    const auto found = std::find_if(
        m_layout_state_slots.begin(), m_layout_state_slots.end(), [&](const LayoutStateSlot& slot) {
            return slot.scope_owner == *scope_owner.value_if() && slot.key == key;
        });
    if (found == m_layout_state_slots.end())
        return Result<std::optional<PersistableValue>, Diagnostics>::success(
            layout->contract.state->default_value);
    if (!persistable_value_matches(*layout->contract.state, found->value))
        return Result<std::optional<PersistableValue>, Diagnostics>::failure(
            feature_error("runtime.layout_state_reconstruction_failed",
                          "Persisted Layout Slot state does not match the declared State Shape"));
    return Result<std::optional<PersistableValue>, Diagnostics>::success(found->value);
}

Result<void, Diagnostics> SessionState::commit_layout_state(const CompiledProject& project,
                                                            const PresentationOwner& owner,
                                                            const MountedLayoutPresentationKey& key,
                                                            LayoutMountOccurrenceId occurrence,
                                                            LayoutStateScope scope,
                                                            PersistableValue state)
{
    const auto mounted = std::find_if(
        m_mounted_layouts.begin(), m_mounted_layouts.end(), [&](const DesiredMountedLayout& value) {
            return value.owner == owner && value.key == key && value.occurrence &&
                   *value.occurrence == occurrence;
        });
    if (mounted == m_mounted_layouts.end())
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.layout_state_stale_mount",
                          "Layout state references a stale Mount occurrence"));
    const auto* layout = project.find_layout(mounted->layout);
    if (!layout || !layout->contract.state)
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.layout_state_undeclared", "Layout does not declare a State Shape"));
    if (!persistable_value_matches(*layout->contract.state, state))
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.layout_state_shape_mismatch",
                          "Committed Layout state does not match the declared State Shape"));
    auto scope_owner = resolve_layout_state_scope_owner(*this, owner, scope);
    if (!scope_owner)
        return Result<void, Diagnostics>::failure(scope_owner.error());

    auto candidate = m_layout_state_slots;
    const auto found =
        std::find_if(candidate.begin(), candidate.end(), [&](const LayoutStateSlot& slot) {
            return slot.scope_owner == *scope_owner.value_if() && slot.key == key;
        });
    LayoutStateSlot replacement{*scope_owner.value_if(), key, mounted->layout, std::move(state)};
    if (found == candidate.end())
        candidate.push_back(std::move(replacement));
    else
        *found = std::move(replacement);
    m_layout_state_slots = std::move(candidate);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::clear_layout_state(const CompiledProject& project,
                                                           const PresentationOwner& owner,
                                                           const MountedLayoutPresentationKey& key,
                                                           LayoutMountOccurrenceId occurrence,
                                                           LayoutStateScope scope)
{
    const auto mounted = std::find_if(
        m_mounted_layouts.begin(), m_mounted_layouts.end(), [&](const DesiredMountedLayout& value) {
            return value.owner == owner && value.key == key && value.occurrence &&
                   *value.occurrence == occurrence;
        });
    if (mounted == m_mounted_layouts.end())
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.layout_state_stale_mount",
                          "Layout state references a stale Mount occurrence"));
    const auto* layout = project.find_layout(mounted->layout);
    if (!layout || !layout->contract.state)
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.layout_state_undeclared", "Layout does not declare a State Shape"));
    auto scope_owner = resolve_layout_state_scope_owner(*this, owner, scope);
    if (!scope_owner)
        return Result<void, Diagnostics>::failure(scope_owner.error());
    std::erase_if(m_layout_state_slots, [&](const LayoutStateSlot& slot) {
        return slot.scope_owner == *scope_owner.value_if() && slot.key == key;
    });
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
SessionState::remove_mounted_layout(const MountedLayoutPresentationKey& key,
                                    const PresentationOwner& owner)
{
    std::vector<LayoutPresentationParent> retired;
    for (const auto& mounted : m_mounted_layouts)
        if (mounted.key == key && mounted.owner == owner && mounted.occurrence)
            retired.push_back({mounted.owner, mounted.key, *mounted.occurrence});
    for (std::size_t index = 0; index < retired.size(); ++index) {
        const auto parent = retired[index];
        for (const auto& mounted : m_mounted_layouts) {
            if (!mounted.presentation_parent || *mounted.presentation_parent != parent ||
                !mounted.occurrence)
                continue;
            const LayoutPresentationParent descendant{mounted.owner, mounted.key,
                                                      *mounted.occurrence};
            if (std::find(retired.begin(), retired.end(), descendant) == retired.end())
                retired.push_back(descendant);
        }
    }
    std::erase_if(m_mounted_layouts, [&](const DesiredMountedLayout& value) {
        if (value.key == key && value.owner == owner)
            return true;
        return value.presentation_parent && std::find(retired.begin(), retired.end(),
                                                      *value.presentation_parent) != retired.end();
    });
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::set_layout(const CompiledProject& project,
                                                   compiled::LayoutSlot slot, LayoutId layout,
                                                   LayoutScaleOverrides scale_overrides)
{
    return set_layout(project, session_presentation_owner(), slot, std::move(layout),
                      std::move(scale_overrides));
}

Result<void, Diagnostics> SessionState::set_layout(const CompiledProject& project,
                                                   PresentationOwner owner,
                                                   compiled::LayoutSlot slot, LayoutId layout,
                                                   LayoutScaleOverrides scale_overrides,
                                                   LayoutDuringModalActivity during_modal_activity,
                                                   std::vector<LayoutFeedBinding> feed_bindings)
{
    auto policy = reserved_layout_policy(slot);
    policy.during_modal_activity = during_modal_activity;
    return upsert_mounted_layout(project,
                                 DesiredMountedLayout{ReservedLayoutMountKey{slot},
                                                      std::move(owner),
                                                      std::move(layout),
                                                      std::move(policy),
                                                      std::move(scale_overrides),
                                                      slot == compiled::LayoutSlot::Overlay
                                                          ? PresentationCompositionGroup::World
                                                          : PresentationCompositionGroup::Interface,
                                                      std::nullopt,
                                                      {},
                                                      {},
                                                      std::nullopt,
                                                      std::nullopt,
                                                      std::nullopt,
                                                      std::nullopt,
                                                      std::move(feed_bindings)});
}

Result<void, Diagnostics> SessionState::clear_layout(compiled::LayoutSlot slot)
{
    return clear_layout(session_presentation_owner(), slot);
}

Result<void, Diagnostics> SessionState::clear_layout(const PresentationOwner& owner,
                                                     compiled::LayoutSlot slot)
{
    if (slot > compiled::LayoutSlot::Custom)
        return Result<void, Diagnostics>::failure(
            feature_error("runtime.invalid_layout_slot", "Layout slot is invalid"));
    return remove_mounted_layout(ReservedLayoutMountKey{slot}, owner);
}

Result<void, Diagnostics>
SessionState::apply_presentation_target(const CompiledProject& project,
                                        const PresentationTargetDraft& target)
{
    SessionState candidate = *this;
    candidate.m_stage_features.clear();
    candidate.m_mounted_layouts.erase(
        std::remove_if(candidate.m_mounted_layouts.begin(), candidate.m_mounted_layouts.end(),
                       [&](const DesiredMountedLayout& mounted) {
                           return std::none_of(target.layouts.begin(), target.layouts.end(),
                                               [&](const DesiredMountedLayout& desired) {
                                                   return mounted.owner == desired.owner &&
                                                          mounted.key == desired.key;
                                               });
                       }),
        candidate.m_mounted_layouts.end());

    for (const auto& [key, feature] : target.nodes) {
        if (key != stage_feature_key(feature))
            return Result<void, Diagnostics>::failure(
                feature_error("spatial.invalid_stage_feature_key",
                              "Feature state does not match its Stage Node key"));
        auto applied = std::visit(
            [&](const auto& value) -> Result<void, Diagnostics> {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, DesiredBackgroundOverride>)
                    return candidate.upsert_background_override(project, value);
                else if constexpr (std::is_same_v<T, DesiredCameraView>)
                    return candidate.set_camera_view(project, value);
                else if constexpr (std::is_same_v<T, DesiredActorPresentation>)
                    return candidate.set_actor(project, value);
                else if constexpr (std::is_same_v<T, DesiredPresentationProp>)
                    return candidate.upsert_presentation_prop(project, value);
                else
                    return candidate.upsert_presentation_environment(project, value);
            },
            feature);
        if (!applied)
            return applied;
    }
    for (const auto& layout : target.layouts) {
        auto applied = candidate.upsert_mounted_layout(project, layout);
        if (!applied)
            return applied;
    }

    m_stage_features = std::move(candidate.m_stage_features);
    m_mounted_layouts = std::move(candidate.m_mounted_layouts);
    m_next_layout_mount_occurrence = candidate.m_next_layout_mount_occurrence;
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::set_overlay(const CompiledProject& project, RoomId room,
                                                    RoomOverlayId overlay, bool visible)
{
    const auto* definition = runtime_room(*this, room);
    const auto found = definition == nullptr ? static_cast<const compiled::RoomOverlay*>(nullptr)
                                             : [&]() -> const compiled::RoomOverlay* {
        const auto item = std::find_if(
            definition->overlays.begin(), definition->overlays.end(),
            [&overlay](const compiled::RoomOverlay& candidate) { return candidate.id == overlay; });
        return item == definition->overlays.end() ? nullptr : &*item;
    }();
    if (found == nullptr)
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_room_overlay", "Room overlay state references a missing overlay"));
    return upsert_mounted_layout(
        project, DesiredMountedLayout{
                     RoomOverlayLayoutMountKey{room, overlay},
                     RoomPresentationOwner{room},
                     found->layout,
                     room_overlay_policy(found->order, visible, found->during_modal_activity),
                     {},
                     PresentationCompositionGroup::World,
                     std::nullopt,
                     {},
                     {}});
}

Result<void, Diagnostics> SessionState::present_text(const CompiledProject& project,
                                                     PresentedTextState text)
{
    if ((text.speaker && runtime_character(*this, *text.speaker) == nullptr) ||
        text.markup > TextMarkup::ActiveText)
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_presented_text", "Presented text contains invalid typed state"));
    m_presented_text = std::move(text);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> SessionState::present_choice(const CompiledProject& project,
                                                       ActiveChoiceState choice)
{
    const bool valid = std::visit(
        [&project](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, SceneChoiceState>)
                return valid_scene_choice(project, value);
            else
                return valid_dialogue_choice(project, value);
        },
        choice);
    if (!valid)
        return Result<void, Diagnostics>::failure(feature_error(
            "runtime.invalid_choice", "Choice state does not match its compiled program"));
    m_active_choice = std::move(choice);
    return Result<void, Diagnostics>::success();
}

SessionState::~SessionState() = default;
SessionState::SessionState(const SessionState&) = default;
SessionState& SessionState::operator=(const SessionState&) = default;
SessionState::SessionState(SessionState&&) noexcept = default;
SessionState& SessionState::operator=(SessionState&&) noexcept = default;

namespace session_state_detail {

FlowState::FlowState(RuntimeMode mode, FlowStack flow_stack, std::uint64_t next_frame_id)
    : m_mode(std::move(mode)), m_flow_stack(std::move(flow_stack)), m_next_frame_id(next_frame_id)
{
}

GameplayState::GameplayState(
    std::vector<RuntimeRoomConfiguration> rooms,
    std::vector<RuntimeCharacterConfiguration> character_configurations,
    std::vector<RuntimeInteractableConfiguration> interactable_configurations,
    std::vector<CharacterWorldState> characters, std::vector<InteractableState> interactables)
    : m_runtime_rooms(std::move(rooms)), m_runtime_characters(std::move(character_configurations)),
      m_runtime_interactables(std::move(interactable_configurations)),
      m_character_world(std::move(characters)), m_interactables(std::move(interactables))
{
}

PresentationState::PresentationState(PresentationSessionId presentation_session,
                                     ShellPresentationScopeId shell_presentation_scope)
    : m_presentation_session(presentation_session),
      m_shell_presentation_scope(shell_presentation_scope)
{
}

} // namespace session_state_detail

SessionState::SessionState(
    RuntimeMode mode, FlowStack flow_stack, std::vector<RuntimeRoomConfiguration> rooms,
    std::vector<RuntimeCharacterConfiguration> character_configurations,
    std::vector<RuntimeInteractableConfiguration> interactable_configurations,
    std::vector<CharacterWorldState> characters, std::vector<InteractableState> interactables,
    std::uint64_t next_frame_id, PresentationSessionId presentation_session,
    ShellPresentationScopeId shell_presentation_scope)
    : FlowState(std::move(mode), std::move(flow_stack), next_frame_id),
      GameplayState(std::move(rooms), std::move(character_configurations),
                    std::move(interactable_configurations), std::move(characters),
                    std::move(interactables)),
      PresentationState(presentation_session, shell_presentation_scope)
{
    if (!m_flow_stack.empty()) {
        const auto root = flow_frame_id(m_flow_stack.front());
        m_execution_provenance.reserve(m_flow_stack.size());
        for (std::size_t index = 0; index < m_flow_stack.size(); ++index) {
            const auto frame = flow_frame_id(m_flow_stack[index]);
            const auto parent = index == 0 ? std::optional<FlowFrameId>{}
                                           : std::optional{flow_frame_id(m_flow_stack[index - 1])};
            m_execution_provenance.push_back(ExecutionProvenance{
                frame, parent, root,
                index == 0 ? ExecutionRelationship::Root : ExecutionRelationship::Call, parent,
                index + 1 == m_flow_stack.size() ? ExecutionState::Running
                                                 : ExecutionState::Suspended});
        }
    }
}

void bind_property_inputs(const CompiledProject& project, const SessionState& state, Stage& stage)
{
    const PropertyResolver resolver(project, const_cast<SessionState&>(state));
    bind_property_inputs(stage.nodes, [&](const PropertyId& id) -> std::optional<RuntimeValue> {
        const auto lookup = resolver.get_global(id);
        const auto* value = lookup ? std::get_if<RuntimeValue>(lookup.value_if()) : nullptr;
        return value ? std::optional{*value} : std::nullopt;
    });
}

std::map<StageMountKey, Stage> property_bound_stage(const CompiledProject& project,
                                                    const SessionState& state,
                                                    const StageMountKey& mount,
                                                    const StageId& stage)
{
    const auto* spatial = project.spatial();
    if (!spatial)
        return {};
    const auto found = spatial->stages.find(stage);
    if (found == spatial->stages.end() || !reads_property_input(found->second.nodes))
        return {};
    std::map<StageMountKey, Stage> result{{mount, found->second}};
    bind_property_inputs(project, state, result.begin()->second);
    return result;
}

} // namespace noveltea::core
