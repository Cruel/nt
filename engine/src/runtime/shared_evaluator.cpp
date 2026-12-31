#include "noveltea/core/shared_evaluator.hpp"
#include "noveltea/core/message_realization.hpp"
#include "noveltea/core/property_resolver.hpp"
#include "noveltea/runtime/runtime_world.hpp"
#include "noveltea/runtime/runtime_profile_progression.hpp"

#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>

namespace noveltea::core {
namespace {

Diagnostics evaluation_error(std::string code, std::string message)
{
    return Diagnostics{Diagnostic{.code = std::move(code), .message = std::move(message)}};
}

bool is_number(const RuntimeValue& value) noexcept
{
    return std::holds_alternative<std::int64_t>(value) || std::holds_alternative<double>(value);
}

bool finite_number(const RuntimeValue& value) noexcept
{
    const auto* number = std::get_if<double>(&value);
    return number == nullptr || std::isfinite(*number);
}

long double number_value(const RuntimeValue& value) noexcept
{
    if (const auto* integer = std::get_if<std::int64_t>(&value))
        return static_cast<long double>(*integer);
    return static_cast<long double>(*std::get_if<double>(&value));
}

bool values_match_declaration(const PropertyDefinition& declaration, const RuntimeValue& left,
                              const RuntimeValue& right) noexcept
{
    return finite_number(left) && finite_number(right) &&
           property_value_matches(declaration, left) && property_value_matches(declaration, right);
}

Result<bool, Diagnostics> compare_values(const PropertyDefinition& declaration,
                                         ValueComparisonOperator operation,
                                         const RuntimeValue& expected, const RuntimeValue& current)
{
    if (!values_match_declaration(declaration, current, expected))
        return Result<bool, Diagnostics>::failure(evaluation_error(
            "execution.invalid_comparison_value",
            "Property comparison contains a non-finite or type-incompatible value"));

    const bool equality = [&]() {
        if (is_number(current) && is_number(expected))
            return number_value(current) == number_value(expected);
        return current == expected;
    }();
    if (operation == ValueComparisonOperator::Equal)
        return Result<bool, Diagnostics>::success(equality);
    if (operation == ValueComparisonOperator::NotEqual)
        return Result<bool, Diagnostics>::success(!equality);

    if (std::holds_alternative<std::monostate>(current) ||
        std::holds_alternative<std::monostate>(expected) ||
        std::holds_alternative<BooleanPropertyType>(declaration.value_type()) ||
        std::holds_alternative<MessagePropertyType>(declaration.value_type()) ||
        std::holds_alternative<EnumPropertyType>(declaration.value_type()))
        return Result<bool, Diagnostics>::failure(evaluation_error(
            "execution.invalid_comparison_operator",
            "Ordered comparison is incompatible with the Global Property declaration"));

    int order = 0;
    if (is_number(current)) {
        const auto left = number_value(current);
        const auto right = number_value(expected);
        order = left < right ? -1 : (left > right ? 1 : 0);
    } else if (const auto* left = std::get_if<std::string>(&current)) {
        const auto& right = *std::get_if<std::string>(&expected);
        order = *left < right ? -1 : (*left > right ? 1 : 0);
    } else {
        return Result<bool, Diagnostics>::failure(evaluation_error(
            "execution.invalid_comparison_value", "Global Property values are not orderable"));
    }

    if (operation == ValueComparisonOperator::Less)
        return Result<bool, Diagnostics>::success(order < 0);
    if (operation == ValueComparisonOperator::LessEqual)
        return Result<bool, Diagnostics>::success(order <= 0);
    if (operation == ValueComparisonOperator::Greater)
        return Result<bool, Diagnostics>::success(order > 0);
    if (operation == ValueComparisonOperator::GreaterEqual)
        return Result<bool, Diagnostics>::success(order >= 0);
    return Result<bool, Diagnostics>::failure(evaluation_error(
        "execution.invalid_comparison_operator", "Global Property comparison operator is invalid"));
}

Result<bool, Diagnostics> compare_truthiness(const RuntimeValue& current,
                                             TruthinessOperator operation)
{
    const auto* boolean = std::get_if<bool>(&current);
    if (boolean == nullptr)
        return Result<bool, Diagnostics>::failure(
            evaluation_error("execution.invalid_truthiness_value",
                             "Truthy and Falsy conditions require a Boolean Property"));
    const bool expected = operation == TruthinessOperator::Truthy;
    return Result<bool, Diagnostics>::success(*boolean == expected);
}

Result<bool, Diagnostics> compare_quantity(std::uint64_t current, ValueComparisonOperator operation,
                                           std::uint64_t expected)
{
    switch (operation) {
    case ValueComparisonOperator::Equal:
        return Result<bool, Diagnostics>::success(current == expected);
    case ValueComparisonOperator::NotEqual:
        return Result<bool, Diagnostics>::success(current != expected);
    case ValueComparisonOperator::Less:
        return Result<bool, Diagnostics>::success(current < expected);
    case ValueComparisonOperator::LessEqual:
        return Result<bool, Diagnostics>::success(current <= expected);
    case ValueComparisonOperator::Greater:
        return Result<bool, Diagnostics>::success(current > expected);
    case ValueComparisonOperator::GreaterEqual:
        return Result<bool, Diagnostics>::success(current >= expected);
    }
    return Result<bool, Diagnostics>::failure(
        evaluation_error("execution.invalid_comparison_operator",
                         "Inventory quantity comparison operator is invalid"));
}

bool profile_number(const PersistableValue& value) noexcept
{
    return std::holds_alternative<std::int64_t>(value.value) ||
           std::holds_alternative<double>(value.value);
}

long double profile_number_value(const PersistableValue& value) noexcept
{
    if (const auto* integer = std::get_if<std::int64_t>(&value.value))
        return static_cast<long double>(*integer);
    return static_cast<long double>(std::get<double>(value.value));
}

bool profile_values_equal(const PersistableValue& left, const PersistableValue& right)
{
    if (profile_number(left) && profile_number(right))
        return profile_number_value(left) == profile_number_value(right);
    if (const auto* array = std::get_if<PersistableValue::Array>(&left.value)) {
        const auto* other = std::get_if<PersistableValue::Array>(&right.value);
        return other && std::equal(array->begin(), array->end(), other->begin(), other->end(),
                                   profile_values_equal);
    }
    if (const auto* object = std::get_if<PersistableValue::Object>(&left.value)) {
        const auto* other = std::get_if<PersistableValue::Object>(&right.value);
        if (!other || object->size() != other->size())
            return false;
        return std::ranges::all_of(*object, [&](const auto& member) {
            const auto found = std::ranges::find_if(
                *other, [&](const auto& candidate) { return candidate.first == member.first; });
            return found != other->end() && profile_values_equal(member.second, found->second);
        });
    }
    return left == right;
}

Result<bool, Diagnostics> compare_profile_values(const LayoutStateShape& shape,
                                                 const ProfilePropertyComparison& comparison,
                                                 const PersistableValue& current)
{
    const auto& expected = comparison.value;
    if (!persistable_value_matches(shape, current) || !persistable_value_matches(shape, expected))
        return Result<bool, Diagnostics>::failure(
            evaluation_error("execution.invalid_profile_property_value",
                             "Profile Property comparison type mismatch"));
    if (comparison.operation == ValueComparisonOperator::Equal)
        return Result<bool, Diagnostics>::success(profile_values_equal(current, expected));
    if (comparison.operation == ValueComparisonOperator::NotEqual)
        return Result<bool, Diagnostics>::success(!profile_values_equal(current, expected));
    int order = 0;
    if (profile_number(current) && profile_number(expected)) {
        const auto left = profile_number_value(current);
        const auto right = profile_number_value(expected);
        order = left < right ? -1 : (left > right ? 1 : 0);
    } else if (const auto* left = std::get_if<std::string>(&current.value);
               left && std::holds_alternative<std::string>(expected.value)) {
        const auto& right = std::get<std::string>(expected.value);
        order = *left < right ? -1 : (*left > right ? 1 : 0);
    } else {
        return Result<bool, Diagnostics>::failure(evaluation_error(
            "execution.invalid_profile_property_operator",
            "Ordered Profile Property comparisons require non-null numbers or strings"));
    }
    return compare_quantity(static_cast<std::uint64_t>(order + 1), comparison.operation, 1);
}

Result<GameplayOperandValue, Diagnostics>
resolve_command_result(const CommandResultOperand& operand, ConditionEvaluationContext context)
{
    const auto found = std::ranges::find_if(context.command_results, [&](const auto& binding) {
        return binding.binding_id == operand.binding_id;
    });
    if (found == context.command_results.end())
        return Result<GameplayOperandValue, Diagnostics>::failure(
            evaluation_error("execution.condition_result_unavailable",
                             "Condition references command result binding '" +
                                 operand.binding_id.text() + "' outside its scope"));
    return Result<GameplayOperandValue, Diagnostics>::success(found->value);
}

Result<GameplayOperandValue, Diagnostics>
resolve_interaction_slot(const InteractionSlotOperand& operand, ConditionEvaluationContext context)
{
    const auto found = std::ranges::find_if(context.interaction_bindings, [&](const auto& binding) {
        return binding.slot_id == operand.slot_id;
    });
    if (found == context.interaction_bindings.end())
        return Result<GameplayOperandValue, Diagnostics>::failure(
            evaluation_error("execution.condition_slot_unavailable",
                             "Condition references Interaction slot '" + operand.slot_id.text() +
                                 "' outside its bound context"));
    return std::visit(
        [](const auto& subject) -> Result<GameplayOperandValue, Diagnostics> {
            using T = std::decay_t<decltype(subject)>;
            if constexpr (std::is_same_v<T, compiled::CharacterInteractionSubject>)
                return Result<GameplayOperandValue, Diagnostics>::success(subject.character);
            else if constexpr (std::is_same_v<T, compiled::InteractableInteractionSubject>)
                return Result<GameplayOperandValue, Diagnostics>::success(subject.interactable);
            else
                return std::visit(
                    [](const auto& feature) -> Result<GameplayOperandValue, Diagnostics> {
                        return Result<GameplayOperandValue, Diagnostics>::success(feature);
                    },
                    subject.feature);
        },
        found->subject);
}

Result<InterruptPayloadValue, Diagnostics>
resolve_interrupt_payload(const DialogueInterruptFieldId& field, ConditionEvaluationContext context)
{
    const auto found = std::ranges::find_if(
        context.interrupt_payload, [&](const auto& binding) { return binding.field == field; });
    if (found == context.interrupt_payload.end())
        return Result<InterruptPayloadValue, Diagnostics>::failure(evaluation_error(
            "execution.interrupt_payload_unavailable",
            "Line Interrupt payload field '" + field.text() + "' is not bound outside its route"));
    return Result<InterruptPayloadValue, Diagnostics>::success(found->value);
}

Result<bool, Diagnostics> compare_interrupt_payload(const InterruptPayloadComparison& comparison,
                                                    ConditionEvaluationContext context)
{
    return std::visit(
        [&](const auto& value) -> Result<bool, Diagnostics> {
            using T = std::decay_t<decltype(value)>;
            auto resolved = resolve_interrupt_payload(value.field, context);
            const auto* current = resolved.value_if();
            if (current == nullptr)
                return Result<bool, Diagnostics>::failure(resolved.error());
            if constexpr (std::is_same_v<T, InterruptPayloadTruthiness>) {
                return compare_truthiness(interrupt_payload_scalar(*current), value.operation);
            } else {
                if (current->index() != value.value.index())
                    return Result<bool, Diagnostics>::failure(evaluation_error(
                        "execution.invalid_comparison_value",
                        "Line Interrupt payload comparison mixes incompatible types"));
                if (value.operation == ValueComparisonOperator::Equal ||
                    value.operation == ValueComparisonOperator::NotEqual) {
                    const auto left = interrupt_payload_scalar(*current);
                    const auto* constant = std::get_if<RuntimeValue>(&value.value);
                    const auto right =
                        constant
                            ? *constant
                            : RuntimeValue{std::get<InteractableInstanceId>(value.value).text()};
                    const bool equal = is_number(left) && is_number(right)
                                           ? number_value(left) == number_value(right)
                                           : left == right;
                    return Result<bool, Diagnostics>::success(
                        equal == (value.operation == ValueComparisonOperator::Equal));
                }
                const auto* left = std::get_if<RuntimeValue>(current);
                const auto* right = std::get_if<RuntimeValue>(&value.value);
                int order = 0;
                if (left && is_number(*left) && is_number(*right))
                    order = number_value(*left) < number_value(*right)   ? -1
                            : number_value(*left) > number_value(*right) ? 1
                                                                         : 0;
                else if (left && std::holds_alternative<std::string>(*left) &&
                         std::holds_alternative<std::string>(*right))
                    order = std::get<std::string>(*left).compare(std::get<std::string>(*right));
                else
                    return Result<bool, Diagnostics>::failure(
                        evaluation_error("execution.invalid_comparison_operator",
                                         "Line Interrupt payload value is not orderable"));
                return compare_quantity(static_cast<std::uint64_t>((order > 0) - (order < 0) + 1),
                                        value.operation, 1);
            }
        },
        comparison);
}

Result<GameplayOperandValue, Diagnostics>
resolve_identity_operand(const GameplayIdentityOperand& operand, const SessionState& state,
                         ConditionEvaluationContext context)
{
    return std::visit(
        [&](const auto& value) -> Result<GameplayOperandValue, Diagnostics> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, CurrentRoomOperand>) {
                if (!state.room_visit())
                    return Result<GameplayOperandValue, Diagnostics>::failure(evaluation_error(
                        "execution.current_room_unavailable",
                        "Condition references Current Room while no Room is active"));
                return Result<GameplayOperandValue, Diagnostics>::success(state.room_visit()->room);
            } else if constexpr (std::is_same_v<T, InteractionSlotOperand>) {
                return resolve_interaction_slot(value, context);
            } else if constexpr (std::is_same_v<T, CommandResultOperand>) {
                return resolve_command_result(value, context);
            } else if constexpr (std::is_same_v<T, InterruptPayloadOperand>) {
                auto resolved = resolve_interrupt_payload(value.field, context);
                const auto* payload = resolved.value_if();
                if (payload == nullptr)
                    return Result<GameplayOperandValue, Diagnostics>::failure(resolved.error());
                const auto* instance = std::get_if<InteractableInstanceId>(payload);
                return instance
                           ? Result<GameplayOperandValue, Diagnostics>::success(*instance)
                           : Result<GameplayOperandValue, Diagnostics>::failure(evaluation_error(
                                 "execution.condition_operand_type_mismatch",
                                 "Line Interrupt payload field is not an Interactable Instance"));
            } else {
                return Result<GameplayOperandValue, Diagnostics>::success(value);
            }
        },
        operand);
}

Result<PropertyOwnerRef, Diagnostics> resolve_property_owner(const GameplayIdentityOperand& operand,
                                                             const SessionState& state,
                                                             ConditionEvaluationContext context)
{
    auto resolved = resolve_identity_operand(operand, state, context);
    const auto* value = resolved.value_if();
    if (value == nullptr)
        return Result<PropertyOwnerRef, Diagnostics>::failure(resolved.error());
    return std::visit(
        [](const auto& item) -> Result<PropertyOwnerRef, Diagnostics> {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, RoomId> || std::is_same_v<T, CharacterId> ||
                          std::is_same_v<T, InteractableInstanceId> ||
                          std::is_same_v<T, RoomFeatureRef> ||
                          std::is_same_v<T, InteractableFeatureRef>)
                return Result<PropertyOwnerRef, Diagnostics>::success(PropertyOwnerRef{item});
            else
                return Result<PropertyOwnerRef, Diagnostics>::failure(evaluation_error(
                    "execution.condition_operand_type_mismatch",
                    "Condition operand does not resolve to a Property-bearing identity"));
        },
        *value);
}

Result<InteractableInstanceId, Diagnostics>
resolve_interactable_operand(const InteractableOperand& operand, const SessionState& state,
                             ConditionEvaluationContext context)
{
    if (const auto* exact = std::get_if<InteractableInstanceId>(&operand))
        return Result<InteractableInstanceId, Diagnostics>::success(*exact);
    GameplayIdentityOperand identity =
        std::visit([](const auto& value) -> GameplayIdentityOperand { return value; }, operand);
    auto resolved = resolve_identity_operand(identity, state, context);
    const auto* value = resolved.value_if();
    if (value == nullptr)
        return Result<InteractableInstanceId, Diagnostics>::failure(resolved.error());
    const auto* interactable = std::get_if<InteractableInstanceId>(value);
    return interactable ? Result<InteractableInstanceId, Diagnostics>::success(*interactable)
                        : Result<InteractableInstanceId, Diagnostics>::failure(evaluation_error(
                              "execution.condition_operand_type_mismatch",
                              "Condition operand does not resolve to an Interactable Instance"));
}

Result<RoomId, Diagnostics> resolve_room_operand(const RoomOperand& operand,
                                                 const SessionState& state,
                                                 ConditionEvaluationContext context)
{
    if (const auto* room = std::get_if<RoomId>(&operand))
        return Result<RoomId, Diagnostics>::success(*room);
    if (std::holds_alternative<CurrentRoomOperand>(operand)) {
        if (!state.room_visit())
            return Result<RoomId, Diagnostics>::failure(
                evaluation_error("execution.current_room_unavailable",
                                 "Condition references Current Room while no Room is active"));
        return Result<RoomId, Diagnostics>::success(state.room_visit()->room);
    }
    auto resolved = resolve_command_result(std::get<CommandResultOperand>(operand), context);
    const auto* value = resolved.value_if();
    if (value == nullptr)
        return Result<RoomId, Diagnostics>::failure(resolved.error());
    const auto* room = std::get_if<RoomId>(value);
    return room ? Result<RoomId, Diagnostics>::success(*room)
                : Result<RoomId, Diagnostics>::failure(
                      evaluation_error("execution.condition_operand_type_mismatch",
                                       "Command result does not resolve to a Room"));
}

Result<compiled::InventoryOwnerRef, Diagnostics>
resolve_inventory_owner_operand(const InventoryOwnerOperand& operand, const SessionState& state,
                                ConditionEvaluationContext context)
{
    return std::visit(
        [&](const auto& value) -> Result<compiled::InventoryOwnerRef, Diagnostics> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, ProjectInventoryOwnerOperand>)
                return Result<compiled::InventoryOwnerRef, Diagnostics>::success(
                    compiled::ProjectInventoryOwner{});
            else if constexpr (std::is_same_v<T, CharacterId>)
                return Result<compiled::InventoryOwnerRef, Diagnostics>::success(
                    compiled::CharacterInventoryOwner{value});
            else if constexpr (std::is_same_v<T, InteractableInstanceId>)
                return Result<compiled::InventoryOwnerRef, Diagnostics>::success(
                    compiled::InteractableInventoryOwner{value});
            else if constexpr (std::is_same_v<T, RoomFeatureRef> ||
                               std::is_same_v<T, InteractableFeatureRef>)
                return Result<compiled::InventoryOwnerRef, Diagnostics>::success(value);
            else {
                GameplayIdentityOperand identity{value};
                auto resolved = resolve_identity_operand(identity, state, context);
                const auto* item = resolved.value_if();
                if (item == nullptr)
                    return Result<compiled::InventoryOwnerRef, Diagnostics>::failure(
                        resolved.error());
                return std::visit(
                    [](const auto& exact) -> Result<compiled::InventoryOwnerRef, Diagnostics> {
                        using E = std::decay_t<decltype(exact)>;
                        if constexpr (std::is_same_v<E, CharacterId>)
                            return Result<compiled::InventoryOwnerRef, Diagnostics>::success(
                                compiled::CharacterInventoryOwner{exact});
                        else if constexpr (std::is_same_v<E, InteractableInstanceId>)
                            return Result<compiled::InventoryOwnerRef, Diagnostics>::success(
                                compiled::InteractableInventoryOwner{exact});
                        else if constexpr (std::is_same_v<E, RoomFeatureRef> ||
                                           std::is_same_v<E, InteractableFeatureRef>)
                            return Result<compiled::InventoryOwnerRef, Diagnostics>::success(exact);
                        else
                            return Result<compiled::InventoryOwnerRef, Diagnostics>::failure(
                                evaluation_error("execution.condition_operand_type_mismatch",
                                                 "Condition operand cannot own an Inventory"));
                    },
                    *item);
            }
        },
        operand);
}

Result<compiled::InventoryRef, Diagnostics>
resolve_inventory_operand(const InventoryOperand& operand, const CompiledProject& project,
                          const SessionState& state, ConditionEvaluationContext context)
{
    return std::visit(
        [&](const auto& value) -> Result<compiled::InventoryRef, Diagnostics> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, ExactInventoryOperand>)
                return Result<compiled::InventoryRef, Diagnostics>::success(value.inventory);
            else if constexpr (std::is_same_v<T, PlayerInventoryOperand>) {
                const auto& player_inventory = project.settings().inventory.player_inventory;
                return player_inventory
                           ? Result<compiled::InventoryRef, Diagnostics>::success(
                                 compiled::InventoryRef{compiled::ProjectInventoryOwner{},
                                                        *player_inventory})
                           : Result<compiled::InventoryRef, Diagnostics>::failure(
                                 evaluation_error("execution.player_inventory_unconfigured",
                                                  "Player Inventory operand requires a configured "
                                                  "Player Inventory"));
            } else if constexpr (std::is_same_v<T, OwnerInventoryOperand>) {
                auto owner = resolve_inventory_owner_operand(value.owner, state, context);
                const auto* exact = owner.value_if();
                return exact ? Result<compiled::InventoryRef, Diagnostics>::success(
                                   compiled::InventoryRef{*exact, value.inventory_id})
                             : Result<compiled::InventoryRef, Diagnostics>::failure(owner.error());
            } else {
                auto result = resolve_command_result(value, context);
                const auto* item = result.value_if();
                if (item == nullptr)
                    return Result<compiled::InventoryRef, Diagnostics>::failure(result.error());
                const auto* inventory = std::get_if<compiled::InventoryRef>(item);
                return inventory
                           ? Result<compiled::InventoryRef, Diagnostics>::success(*inventory)
                           : Result<compiled::InventoryRef, Diagnostics>::failure(evaluation_error(
                                 "execution.condition_operand_type_mismatch",
                                 "Command result does not resolve to an Inventory"));
            }
        },
        operand);
}

Result<compiled::InteractableLocation, Diagnostics>
resolve_location_operand(const LocationOperand& operand, const CompiledProject& project,
                         const SessionState& state, ConditionEvaluationContext context)
{
    return std::visit(
        [&](const auto& value) -> Result<compiled::InteractableLocation, Diagnostics> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, compiled::UnplacedLocation>)
                return Result<compiled::InteractableLocation, Diagnostics>::success(value);
            else if constexpr (std::is_same_v<T, RoomLocationOperand>) {
                auto room = resolve_room_operand(value.room, state, context);
                const auto* exact = room.value_if();
                return exact ? Result<compiled::InteractableLocation, Diagnostics>::success(
                                   compiled::RoomLocation{*exact})
                             : Result<compiled::InteractableLocation, Diagnostics>::failure(
                                   room.error());
            } else {
                auto inventory =
                    resolve_inventory_operand(value.inventory, project, state, context);
                const auto* exact = inventory.value_if();
                return exact ? Result<compiled::InteractableLocation, Diagnostics>::success(
                                   compiled::InventoryLocation{*exact})
                             : Result<compiled::InteractableLocation, Diagnostics>::failure(
                                   inventory.error());
            }
        },
        operand);
}

Result<GameplayOperandValue, Diagnostics>
resolve_location_subject(const LocationSubjectOperand& operand, const SessionState& state,
                         ConditionEvaluationContext context)
{
    if (const auto* character = std::get_if<CharacterId>(&operand))
        return Result<GameplayOperandValue, Diagnostics>::success(*character);
    if (const auto* interactable = std::get_if<InteractableInstanceId>(&operand))
        return Result<GameplayOperandValue, Diagnostics>::success(*interactable);
    GameplayIdentityOperand identity =
        std::visit([](const auto& value) -> GameplayIdentityOperand { return value; }, operand);
    auto resolved = resolve_identity_operand(identity, state, context);
    const auto* value = resolved.value_if();
    if (value == nullptr)
        return Result<GameplayOperandValue, Diagnostics>::failure(resolved.error());
    if (std::holds_alternative<CharacterId>(*value) ||
        std::holds_alternative<InteractableInstanceId>(*value))
        return Result<GameplayOperandValue, Diagnostics>::success(*value);
    return Result<GameplayOperandValue, Diagnostics>::failure(evaluation_error(
        "execution.condition_operand_type_mismatch",
        "Condition Location subject is neither a Character nor Interactable Instance"));
}

const std::vector<TraitId>* effective_traits(runtime::RuntimeWorld& world,
                                             const PropertyOwnerRef& owner)
{
    return std::visit(
        [&](const auto& exact) -> const std::vector<TraitId>* {
            using T = std::decay_t<decltype(exact)>;
            if constexpr (std::is_same_v<T, RoomId>) {
                const auto* configuration = world.resolved_configuration(exact);
                return configuration ? &configuration->identity.traits : nullptr;
            } else if constexpr (std::is_same_v<T, CharacterId>) {
                const auto* configuration = world.resolved_configuration(exact);
                return configuration ? &configuration->identity.traits : nullptr;
            } else if constexpr (std::is_same_v<T, InteractableInstanceId>) {
                const auto* configuration = world.resolved_configuration(exact);
                return configuration ? &configuration->identity.traits : nullptr;
            } else if constexpr (std::is_same_v<T, RoomFeatureRef>) {
                const auto* configuration = world.resolved_configuration(exact.room);
                if (!configuration)
                    return nullptr;
                const auto feature =
                    std::ranges::find_if(configuration->features, [&](const auto& f) {
                        return f.identity.id == exact.feature_id;
                    });
                return feature == configuration->features.end() ? nullptr
                                                                : &feature->identity.traits;
            } else {
                const auto* configuration = world.resolved_configuration(exact.interactable);
                if (!configuration)
                    return nullptr;
                const auto feature =
                    std::ranges::find_if(configuration->features, [&](const auto& f) {
                        return f.identity.id == exact.feature_id;
                    });
                return feature == configuration->features.end() ? nullptr
                                                                : &feature->identity.traits;
            }
        },
        owner);
}

} // namespace

const PlayerProfileState* SharedPrimitiveEvaluator::profile_state() const noexcept
{
    if (m_profile)
        return &m_profile->state();
    if (m_staged_profile)
        return &*m_staged_profile;
    return m_profile_source ? m_profile_source->profile_state() : nullptr;
}

Result<RuntimeValue, Diagnostics>
SharedPrimitiveEvaluator::resolve_value(const GameplayValueOperand& operand,
                                        ConditionEvaluationContext context) const
{
    if (const auto* value = std::get_if<RuntimeValue>(&operand))
        return Result<RuntimeValue, Diagnostics>::success(*value);
    auto resolved =
        resolve_interrupt_payload(std::get<InterruptPayloadOperand>(operand).field, context);
    const auto* payload = resolved.value_if();
    return payload ? Result<RuntimeValue, Diagnostics>::success(interrupt_payload_scalar(*payload))
                   : Result<RuntimeValue, Diagnostics>::failure(resolved.error());
}

PlayerProfileState* SharedPrimitiveEvaluator::staged_profile()
{
    if (!m_staged_profile) {
        const auto* source = profile_state();
        if (!source)
            return nullptr;
        m_staged_profile = *source;
    }
    return &*m_staged_profile;
}

Result<void, Diagnostics>
SharedPrimitiveEvaluator::apply_profile(const UnlockProfileEntryCommand& command)
{
    if (m_profile)
        return m_profile->unlock(command.unlock_id);
    if (auto* state = staged_profile())
        return state->unlock(m_project.profile_declarations(), command.unlock_id);
    return Result<void, Diagnostics>::failure(evaluation_error(
        "execution.profile_unavailable", "Profile command has no active profile transaction"));
}

Result<void, Diagnostics>
SharedPrimitiveEvaluator::apply_profile(const SetProfilePropertyCommand& command)
{
    if (m_profile)
        return m_profile->set_property(command.property_id, command.value);
    if (auto* state = staged_profile())
        return state->set_property(m_project.profile_declarations(), command.property_id,
                                   command.value);
    return Result<void, Diagnostics>::failure(evaluation_error(
        "execution.profile_unavailable", "Profile command has no active profile transaction"));
}

Result<void, Diagnostics>
SharedPrimitiveEvaluator::apply_profile(const ClearProfilePropertyCommand& command)
{
    if (m_profile)
        return m_profile->clear_property(command.property_id);
    if (auto* state = staged_profile())
        return state->clear_property(m_project.profile_declarations(), command.property_id);
    return Result<void, Diagnostics>::failure(evaluation_error(
        "execution.profile_unavailable", "Profile command has no active profile transaction"));
}

Result<bool, Diagnostics>
SharedPrimitiveEvaluator::evaluate(const Condition& condition,
                                   ConditionEvaluationContext context) const
{
    return std::visit(
        [this, context](const auto& value) -> Result<bool, Diagnostics> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, Always>) {
                return Result<bool, Diagnostics>::success(true);
            } else if constexpr (std::is_same_v<T, AllCondition>) {
                for (const auto& child : value.conditions) {
                    auto result = evaluate(child, context);
                    const auto* passed = result.value_if();
                    if (passed == nullptr)
                        return Result<bool, Diagnostics>::failure(result.error());
                    if (!*passed)
                        return Result<bool, Diagnostics>::success(false);
                }
                return Result<bool, Diagnostics>::success(true);
            } else if constexpr (std::is_same_v<T, AnyCondition>) {
                for (const auto& child : value.conditions) {
                    auto result = evaluate(child, context);
                    const auto* passed = result.value_if();
                    if (passed == nullptr)
                        return Result<bool, Diagnostics>::failure(result.error());
                    if (*passed)
                        return Result<bool, Diagnostics>::success(true);
                }
                return Result<bool, Diagnostics>::success(false);
            } else if constexpr (std::is_same_v<T, NotCondition>) {
                if (value.condition.size() != 1)
                    return Result<bool, Diagnostics>::failure(evaluation_error(
                        "execution.invalid_condition_shape",
                        "Not Condition must contain exactly one nested Condition"));
                auto result = evaluate(value.condition.front(), context);
                const auto* passed = result.value_if();
                return passed ? Result<bool, Diagnostics>::success(!*passed)
                              : Result<bool, Diagnostics>::failure(result.error());
            } else if constexpr (std::is_same_v<T, ProfileUnlockedCondition>) {
                const auto* profile = profile_state();
                if (!profile || !m_project.profile_declarations().unlocks.contains(value.unlock_id))
                    return Result<bool, Diagnostics>::failure(evaluation_error(
                        "execution.unknown_profile_unlock", "Profile or Unlock is unavailable"));
                return Result<bool, Diagnostics>::success(
                    profile->unlocked().contains(value.unlock_id) == value.unlocked);
            } else if constexpr (std::is_same_v<T, ProfilePropertyComparison>) {
                const auto* profile = profile_state();
                const auto& properties = m_project.profile_declarations().properties;
                const auto declaration = properties.find(value.property_id);
                if (!profile || declaration == properties.end())
                    return Result<bool, Diagnostics>::failure(
                        evaluation_error("execution.unknown_profile_property",
                                         "Profile or Profile Property is unavailable"));
                const auto current = profile->properties().find(value.property_id);
                if (current == profile->properties().end())
                    return Result<bool, Diagnostics>::failure(
                        evaluation_error("execution.missing_profile_property",
                                         "Profile Property has no current value"));
                return compare_profile_values(declaration->second.shape, value, current->second);
            } else if constexpr (std::is_same_v<T, InterruptPayloadComparison>) {
                return compare_interrupt_payload(value, context);
            } else if constexpr (std::is_same_v<T, GlobalPropertyComparison>) {
                return std::visit(
                    [this](const auto& comparison) -> Result<bool, Diagnostics> {
                        const auto* declaration = m_project.find_property(comparison.property_id);
                        if (declaration == nullptr || !declaration->is_global())
                            return Result<bool, Diagnostics>::failure(evaluation_error(
                                "execution.unknown_global_property",
                                "Condition references an undeclared Global Property '" +
                                    comparison.property_id.text() + "'"));
                        PropertyResolver resolver(m_project, m_state);
                        auto current = resolver.get_global(comparison.property_id);
                        const auto* lookup = current.value_if();
                        if (lookup == nullptr)
                            return Result<bool, Diagnostics>::failure(current.error());
                        const auto* current_value = std::get_if<RuntimeValue>(lookup);
                        if (current_value == nullptr)
                            return Result<bool, Diagnostics>::failure(evaluation_error(
                                "execution.missing_global_property",
                                "Global Property unexpectedly resolved without a value"));
                        using C = std::decay_t<decltype(comparison)>;
                        if constexpr (std::is_same_v<C, GlobalPropertyValueComparison>) {
                            return compare_values(*declaration, comparison.operation,
                                                  comparison.value, *current_value);
                        } else {
                            return compare_truthiness(*current_value, comparison.operation);
                        }
                    },
                    value);
            } else if constexpr (std::is_same_v<T, IdentityPropertyComparison>) {
                return std::visit(
                    [this, context](const auto& comparison) -> Result<bool, Diagnostics> {
                        auto owner = resolve_property_owner(comparison.owner, m_state, context);
                        const auto* exact_owner = owner.value_if();
                        if (exact_owner == nullptr)
                            return Result<bool, Diagnostics>::failure(owner.error());
                        const auto* declaration =
                            m_project.find_property(*exact_owner, comparison.property_id);
                        if (declaration == nullptr || declaration->is_global())
                            return Result<bool, Diagnostics>::failure(evaluation_error(
                                "execution.unknown_identity_property",
                                "Condition references an unavailable identity Property '" +
                                    comparison.property_id.text() + "'"));
                        PropertyResolver resolver(m_project, m_state);
                        auto current = resolver.get(*exact_owner, comparison.property_id);
                        const auto* lookup = current.value_if();
                        if (lookup == nullptr)
                            return Result<bool, Diagnostics>::failure(current.error());
                        const auto* current_value = std::get_if<RuntimeValue>(lookup);
                        if (current_value == nullptr)
                            return Result<bool, Diagnostics>::failure(evaluation_error(
                                "execution.missing_identity_property",
                                "Identity Property unexpectedly resolved without a value"));
                        using C = std::decay_t<decltype(comparison)>;
                        if constexpr (std::is_same_v<C, IdentityPropertyValueComparison>)
                            return compare_values(*declaration, comparison.operation,
                                                  comparison.value, *current_value);
                        else
                            return compare_truthiness(*current_value, comparison.operation);
                    },
                    value);
            } else if constexpr (std::is_same_v<T, TraitPresenceCondition>) {
                auto owner = resolve_property_owner(value.owner, m_state, context);
                const auto* exact_owner = owner.value_if();
                if (exact_owner == nullptr)
                    return Result<bool, Diagnostics>::failure(owner.error());
                runtime::RuntimeWorld world(m_project, m_state);
                const auto* traits = effective_traits(world, *exact_owner);
                if (traits == nullptr)
                    return Result<bool, Diagnostics>::failure(
                        evaluation_error("execution.condition_owner_unresolved",
                                         "Trait Condition owner is not live"));
                const bool present = std::ranges::find(*traits, value.trait) != traits->end();
                return Result<bool, Diagnostics>::success(present == value.present);
            } else if constexpr (std::is_same_v<T, LocationComparisonCondition>) {
                auto subject = resolve_location_subject(value.subject, m_state, context);
                const auto* exact_subject = subject.value_if();
                if (exact_subject == nullptr)
                    return Result<bool, Diagnostics>::failure(subject.error());
                auto target = resolve_location_operand(value.location, m_project, m_state, context);
                const auto* exact_target = target.value_if();
                if (exact_target == nullptr)
                    return Result<bool, Diagnostics>::failure(target.error());
                bool matches = false;
                runtime::RuntimeWorld world(m_project, m_state);
                if (const auto* character = std::get_if<CharacterId>(exact_subject)) {
                    const auto* state = world.character_state(*character);
                    if (state == nullptr)
                        return Result<bool, Diagnostics>::failure(
                            evaluation_error("execution.condition_owner_unresolved",
                                             "Location Condition Character is not live"));
                    if (std::holds_alternative<compiled::InventoryLocation>(*exact_target))
                        return Result<bool, Diagnostics>::failure(evaluation_error(
                            "execution.condition_operand_type_mismatch",
                            "Character Location cannot be compared with an Inventory Location"));
                    if (const auto* unplaced =
                            std::get_if<compiled::UnplacedLocation>(exact_target))
                        matches =
                            std::holds_alternative<compiled::UnplacedLocation>(state->location);
                    else if (const auto* room = std::get_if<compiled::RoomLocation>(exact_target))
                        matches = state->location == core::CharacterWorldLocation{*room};
                } else if (const auto* interactable =
                               std::get_if<InteractableInstanceId>(exact_subject)) {
                    const auto* state = world.interactable_state(*interactable);
                    if (state == nullptr)
                        return Result<bool, Diagnostics>::failure(
                            evaluation_error("execution.condition_owner_unresolved",
                                             "Location Condition Interactable is not live"));
                    matches = state->location == *exact_target;
                } else {
                    return Result<bool, Diagnostics>::failure(evaluation_error(
                        "execution.condition_operand_type_mismatch",
                        "Location Condition subject is not a Character or Interactable"));
                }
                return Result<bool, Diagnostics>::success(
                    value.operation == EqualityComparisonOperator::Equal ? matches : !matches);
            } else if constexpr (std::is_same_v<T, InventoryQuantityComparisonCondition>) {
                auto inventory =
                    resolve_inventory_operand(value.inventory, m_project, m_state, context);
                const auto* exact_inventory = inventory.value_if();
                if (exact_inventory == nullptr)
                    return Result<bool, Diagnostics>::failure(inventory.error());
                runtime::RuntimeWorld world(m_project, m_state);
                if (!world.has_inventory(*exact_inventory))
                    return Result<bool, Diagnostics>::failure(evaluation_error(
                        "execution.condition_inventory_unresolved",
                        "Inventory quantity Condition references an unavailable Inventory"));
                runtime::InteractableMatcher matcher;
                matcher.definition = value.matcher.definition;
                matcher.traits = value.matcher.traits;
                matcher.properties.reserve(value.matcher.properties.size());
                for (const auto& property : value.matcher.properties)
                    matcher.properties.push_back(
                        runtime::InteractablePropertyMatch{property.property_id, property.value});
                if (value.matcher.exact) {
                    auto exact =
                        resolve_interactable_operand(*value.matcher.exact, m_state, context);
                    const auto* instance = exact.value_if();
                    if (instance == nullptr)
                        return Result<bool, Diagnostics>::failure(exact.error());
                    matcher.instance = *instance;
                }
                runtime::InteractableQuantityFilter filter;
                filter.matcher = std::move(matcher);
                filter.location =
                    compiled::InteractableLocation{compiled::InventoryLocation{*exact_inventory}};
                auto quantity = world.aggregate_interactable_quantity(filter);
                const auto* current = quantity.value_if();
                return current ? compare_quantity(*current, value.operation, value.quantity)
                               : Result<bool, Diagnostics>::failure(quantity.error());
            } else {
                return Result<bool, Diagnostics>::failure(evaluation_error(
                    "execution.lua_condition_requires_script_runtime",
                    "LuaPredicate requires the immediate script evaluation boundary"));
            }
        },
        condition.value);
}

Result<GameplayOperandValue, Diagnostics>
SharedPrimitiveEvaluator::resolve_identity(const GameplayIdentityOperand& operand,
                                           ConditionEvaluationContext context) const
{
    return resolve_identity_operand(operand, m_state, context);
}

Result<PropertyOwnerRef, Diagnostics>
SharedPrimitiveEvaluator::resolve_property_owner_operand(const GameplayIdentityOperand& operand,
                                                         ConditionEvaluationContext context) const
{
    return resolve_property_owner(operand, m_state, context);
}

Result<InteractableInstanceId, Diagnostics>
SharedPrimitiveEvaluator::resolve_interactable(const InteractableOperand& operand,
                                               ConditionEvaluationContext context) const
{
    return resolve_interactable_operand(operand, m_state, context);
}

Result<RoomId, Diagnostics>
SharedPrimitiveEvaluator::resolve_room(const RoomOperand& operand,
                                       ConditionEvaluationContext context) const
{
    return resolve_room_operand(operand, m_state, context);
}

Result<GameplayOperandValue, Diagnostics>
SharedPrimitiveEvaluator::resolve_location_subject_value(const LocationSubjectOperand& operand,
                                                         ConditionEvaluationContext context) const
{
    return resolve_location_subject(operand, m_state, context);
}

Result<compiled::InventoryRef, Diagnostics>
SharedPrimitiveEvaluator::resolve_inventory(const InventoryOperand& operand,
                                            ConditionEvaluationContext context) const
{
    return resolve_inventory_operand(operand, m_project, m_state, context);
}

Result<compiled::InteractableLocation, Diagnostics>
SharedPrimitiveEvaluator::resolve_location(const LocationOperand& operand,
                                           ConditionEvaluationContext context) const
{
    return resolve_location_operand(operand, m_project, m_state, context);
}

Result<void, Diagnostics> SharedPrimitiveEvaluator::apply(const Effect& effect)
{
    return std::visit(
        [this](const auto& value) -> Result<void, Diagnostics> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, SetGlobalProperty>) {
                const auto* declaration = m_project.find_property(value.property_id);
                if (declaration == nullptr || !declaration->is_global())
                    return Result<void, Diagnostics>::failure(
                        evaluation_error("execution.unknown_global_property",
                                         "Effect references an undeclared Global Property '" +
                                             value.property_id.text() + "'"));
                PropertyResolver resolver(m_project, m_state);
                return resolver.set_global(value.property_id, value.value);
            } else
                return Result<void, Diagnostics>::failure(evaluation_error(
                    "execution.lua_effect_requires_script_runtime",
                    "RunLuaEffect requires the yield-capable script invocation boundary"));
        },
        effect);
}

Result<std::string, Diagnostics>
SharedPrimitiveEvaluator::resolve(const TextSource& source, std::string_view runtime_locale) const
{
    return std::visit(
        [this, runtime_locale](const auto& value) -> Result<std::string, Diagnostics> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, InlineText>) {
                return Result<std::string, Diagnostics>::success(value.value);
            } else if constexpr (std::is_same_v<T, MessageRef>) {
                const MessageRealizer realizer(m_project.localization());
                if (const auto resolved = realizer.realize({value.id, runtime_locale}))
                    return Result<std::string, Diagnostics>::success(std::string(resolved->text));
                return Result<std::string, Diagnostics>::failure(evaluation_error(
                    "execution.missing_message", "Message '" + std::to_string(value.id) +
                                                     "' is unavailable for runtime locale '" +
                                                     std::string(runtime_locale) +
                                                     "' and its locale/source fallback chain"));
            } else {
                return Result<std::string, Diagnostics>::failure(evaluation_error(
                    "execution.lua_text_requires_script_runtime",
                    "LuaTextExpression requires the immediate script evaluation boundary"));
            }
        },
        source);
}

Result<WaitEvaluation, Diagnostics> SharedPrimitiveEvaluator::begin(const WaitSpec& wait)
{
    return std::visit(
        [this](const auto& value) -> Result<WaitEvaluation, Diagnostics> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, ImmediateWait>) {
                return Result<WaitEvaluation, Diagnostics>::success(WaitCompleted{});
            } else if constexpr (std::is_same_v<T, InputWait>) {
                auto blocker = m_executor.block_top(FlowBlockerKind::Input);
                const auto* active = blocker.value_if();
                return active ? Result<WaitEvaluation, Diagnostics>::success(WaitBlocked{*active})
                              : Result<WaitEvaluation, Diagnostics>::failure(blocker.error());
            } else if constexpr (std::is_same_v<T, DurationWait>) {
                if (value.duration().count() == 0)
                    return Result<WaitEvaluation, Diagnostics>::success(WaitCompleted{});
                auto blocker = m_executor.block_duration(value);
                const auto* active = blocker.value_if();
                return active ? Result<WaitEvaluation, Diagnostics>::success(WaitBlocked{*active})
                              : Result<WaitEvaluation, Diagnostics>::failure(blocker.error());
            } else if constexpr (std::is_same_v<T, PresentationCompletionWait>) {
                auto blocker = m_executor.block_top(FlowBlockerKind::Presentation);
                const auto* active = blocker.value_if();
                return active ? Result<WaitEvaluation, Diagnostics>::success(WaitBlocked{*active})
                              : Result<WaitEvaluation, Diagnostics>::failure(blocker.error());
            } else if constexpr (std::is_same_v<T, AudioCompletionWait>) {
                auto blocker = m_executor.block_top(FlowBlockerKind::Audio);
                const auto* active = blocker.value_if();
                return active ? Result<WaitEvaluation, Diagnostics>::success(WaitBlocked{*active})
                              : Result<WaitEvaluation, Diagnostics>::failure(blocker.error());
            } else if constexpr (std::is_same_v<T, ChildFlowCompletionWait>) {
                return Result<WaitEvaluation, Diagnostics>::failure(evaluation_error(
                    "execution.child_flow_wait_requires_call",
                    "ChildFlow waits are created only by an atomic typed child call"));
            } else {
                return Result<WaitEvaluation, Diagnostics>::failure(
                    evaluation_error("execution.script_wait_requires_script_runtime",
                                     "Script waits require the script suspension boundary"));
            }
        },
        wait);
}

Result<void, Diagnostics> SharedPrimitiveEvaluator::complete(const FlowFrameId& owner,
                                                             const AnyFlowBlockerHandle& handle)
{
    return m_executor.resume_blocker(owner, handle);
}

Result<void, Diagnostics> SharedPrimitiveEvaluator::cancel(const FlowFrameId& owner,
                                                           const AnyFlowBlockerHandle& handle)
{
    return m_executor.cancel_blocker(owner, handle);
}

Result<bool, Diagnostics> SharedPrimitiveEvaluator::advance(const FlowFrameId& owner,
                                                            const DurationFlowBlockerHandle& handle,
                                                            std::chrono::milliseconds elapsed)
{
    return m_executor.advance_duration_blocker(owner, handle, elapsed);
}

} // namespace noveltea::core
