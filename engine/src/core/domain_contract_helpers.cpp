#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/execution_primitives.hpp"
#include "noveltea/core/feature_state.hpp"
#include "noveltea/core/feature_view.hpp"
#include "noveltea/core/gameplay_references.hpp"
#include "noveltea/core/layout_contracts.hpp"
#include "noveltea/core/presentation_operation_contracts.hpp"
#include "noveltea/core/property.hpp"
#include "noveltea/core/runtime_instance.hpp"
#include "noveltea/core/runtime_presentation_contracts.hpp"
#include "noveltea/core/stage_feature_state.hpp"
#include "noveltea/core/stage_node_key.hpp"
#include "noveltea/core/video_motion_markers.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <ranges>
#include <string>
#include <type_traits>
#include <utility>

namespace noveltea::core {

RuntimeRoomConfiguration::RuntimeRoomConfiguration(
    RoomId id_value, bool declared_value, RuntimeConfigurationSource birth_source_value,
    std::optional<RuntimeConfigurationSource> structural_override_source_value,
    RuntimeInstanceProvenance provenance_value, compiled::RoomDefinition birth_configuration_value,
    std::optional<compiled::RoomDefinition> structural_override_value,
    std::vector<RuntimeRoomExitTargetOverride> birth_exit_target_overrides_value,
    std::vector<RuntimeRoomExitTargetOverride> structural_override_exit_target_overrides_value,
    std::vector<RuntimeRoomExitTargetOverride> exit_target_overrides_value)
    : id(std::move(id_value)), declared(declared_value),
      birth_source(std::move(birth_source_value)),
      structural_override_source(std::move(structural_override_source_value)),
      provenance(std::move(provenance_value)),
      birth_configuration(std::move(birth_configuration_value)),
      structural_override(std::move(structural_override_value)),
      birth_exit_target_overrides(std::move(birth_exit_target_overrides_value)),
      structural_override_exit_target_overrides(
          std::move(structural_override_exit_target_overrides_value)),
      exit_target_overrides(std::move(exit_target_overrides_value))
{
}

RuntimeRoomConfiguration::~RuntimeRoomConfiguration() = default;
RuntimeRoomConfiguration::RuntimeRoomConfiguration(const RuntimeRoomConfiguration&) = default;
RuntimeRoomConfiguration&
RuntimeRoomConfiguration::operator=(const RuntimeRoomConfiguration&) = default;
RuntimeRoomConfiguration::RuntimeRoomConfiguration(RuntimeRoomConfiguration&&) noexcept = default;
RuntimeRoomConfiguration&
RuntimeRoomConfiguration::operator=(RuntimeRoomConfiguration&&) noexcept = default;

RuntimePresentationSnapshot::RuntimePresentationSnapshot() = default;
RuntimePresentationSnapshot::~RuntimePresentationSnapshot() = default;
RuntimePresentationSnapshot::RuntimePresentationSnapshot(const RuntimePresentationSnapshot&) =
    default;
RuntimePresentationSnapshot&
RuntimePresentationSnapshot::operator=(const RuntimePresentationSnapshot&) = default;
RuntimePresentationSnapshot::RuntimePresentationSnapshot(RuntimePresentationSnapshot&&) noexcept =
    default;
RuntimePresentationSnapshot&
RuntimePresentationSnapshot::operator=(RuntimePresentationSnapshot&&) noexcept = default;

TypedRuntimeUIViewState::TypedRuntimeUIViewState() = default;
TypedRuntimeUIViewState::~TypedRuntimeUIViewState() = default;
TypedRuntimeUIViewState::TypedRuntimeUIViewState(const TypedRuntimeUIViewState&) = default;
TypedRuntimeUIViewState&
TypedRuntimeUIViewState::operator=(const TypedRuntimeUIViewState&) = default;
TypedRuntimeUIViewState::TypedRuntimeUIViewState(TypedRuntimeUIViewState&&) noexcept = default;
TypedRuntimeUIViewState&
TypedRuntimeUIViewState::operator=(TypedRuntimeUIViewState&&) noexcept = default;

compiled::InteractableDefinition realize_declared_interactable_configuration(
    const compiled::InteractableDefinition& definition,
    const compiled::InteractableInstanceDeclaration& declaration)
{
    auto effective = definition;
    auto& traits = effective.identity.traits;
    for (const auto& removed : declaration.trait_removes)
        std::erase(traits, removed);
    for (const auto& added : declaration.trait_adds)
        if (std::find(traits.begin(), traits.end(), added) == traits.end())
            traits.push_back(added);
    std::ranges::sort(traits, {}, [](const auto& id) { return id.text(); });

    auto& assignments = effective.identity.property_assignments;
    for (const auto& local : declaration.local_properties) {
        const auto contract = std::find_if(
            effective.properties.begin(), effective.properties.end(),
            [&](const auto& value) { return value.property_id == local.contract.property_id; });
        if (contract == effective.properties.end())
            effective.properties.push_back(local.contract);
        const auto assignment =
            std::find_if(assignments.begin(), assignments.end(), [&](const auto& value) {
                return value.property_id() == local.contract.property_id;
            });
        auto local_value = make_property_definition(PropertyDefinitionInput{
            .id = local.contract.property_id,
            .value_type = local.contract.value_type,
            .nullable = local.contract.nullable,
            .default_value = std::nullopt,
            .scope = PropertyScope::Identity,
            .allowed_owners = {PropertyOwnerKind::Interactable},
            .exact_owner = std::nullopt,
            .label = local.contract.label,
            .description = local.contract.description,
        });
        if (!local_value)
            continue;
        auto value = make_property_assignment(PropertyOwnerKind::Interactable,
                                              *local_value.value_if(), local.value);
        if (!value)
            continue;
        if (assignment == assignments.end())
            assignments.push_back(*value.value_if());
        else
            *assignment = *value.value_if();
    }
    for (const auto& override : declaration.property_overrides) {
        const auto found =
            std::find_if(assignments.begin(), assignments.end(), [&](const auto& value) {
                return value.property_id() == override.property_id();
            });
        if (found == assignments.end())
            assignments.push_back(override);
        else
            *found = override;
    }
    std::ranges::sort(assignments, {},
                      [](const auto& value) { return value.property_id().text(); });

    if (declaration.material_override)
        effective.presentation.material = declaration.material_override;
    for (const auto& override : declaration.material_parameters) {
        const auto found =
            std::ranges::find_if(effective.presentation.material_parameters,
                                 [&](const auto& value) { return value.name == override.name; });
        if (found == effective.presentation.material_parameters.end())
            effective.presentation.material_parameters.push_back(override);
        else
            *found = override;
    }
    for (const auto& override : declaration.material_textures) {
        const auto found =
            std::ranges::find_if(effective.presentation.material_textures,
                                 [&](const auto& value) { return value.name == override.name; });
        if (found == effective.presentation.material_textures.end())
            effective.presentation.material_textures.push_back(override);
        else
            *found = override;
    }
    std::ranges::sort(effective.presentation.material_parameters, {},
                      [](const auto& value) { return value.name; });
    std::ranges::sort(effective.presentation.material_textures, {},
                      [](const auto& value) { return value.name; });

    for (const auto& override : declaration.feature_overrides) {
        const auto feature = std::ranges::find_if(
            effective.features, [&](const compiled::FeatureDefinition& candidate) {
                return candidate.identity.id == override.feature_id;
            });
        if (feature == effective.features.end())
            continue;
        auto& feature_traits = feature->identity.traits;
        for (const auto& removed : override.trait_removes)
            std::erase(feature_traits, removed);
        for (const auto& added : override.trait_adds)
            if (std::find(feature_traits.begin(), feature_traits.end(), added) ==
                feature_traits.end())
                feature_traits.push_back(added);
        std::ranges::sort(feature_traits, {}, [](const auto& id) { return id.text(); });

        auto& feature_assignments = feature->identity.property_assignments;
        for (const auto& property_override : override.property_overrides) {
            const auto found = std::find_if(
                feature_assignments.begin(), feature_assignments.end(), [&](const auto& value) {
                    return value.property_id() == property_override.property_id();
                });
            if (found == feature_assignments.end())
                feature_assignments.push_back(property_override);
            else
                *found = property_override;
        }
        std::ranges::sort(feature_assignments, {},
                          [](const auto& value) { return value.property_id().text(); });
    }
    return effective;
}

Condition::Condition() : value(Always{}) {}

StageNodeId stage_qualified_node_id(std::string_view kind,
                                    std::span<const std::string_view> components)
{
    std::string name(kind);
    for (const auto component : components) {
        name.push_back('-');
        name += std::to_string(component.size());
        name.push_back('-');
        name.append(component);
    }
    return StageNodeId::create(std::move(name)).value();
}

StageNodeAddress stage_actor_address(const ActorPresentationKey& key)
{
    const auto node = std::visit(
        [](const auto& value) -> StageNodeId {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, CharacterActorKey>)
                return stage_semantic_node("character", value.character);
            else if constexpr (std::is_same_v<T, RoomCastActorKey>)
                return stage_semantic_node("cast", value.room, value.entry);
            else if constexpr (std::is_same_v<T, SceneActorKey>)
                // The Stage mount owner supplies the invocation identity.
                // Embedding a transient frame number here would invalidate saved paths.
                return stage_semantic_node("scene-actor", value.owner.scene, value.slot);
            else
                return stage_semantic_node("scoped-actor", value.instance);
        },
        key);
    return {{}, {node}};
}

StageNodeAddress stage_actor_layer_address(const ActorPresentationKey& key,
                                           const CharacterPresentationLayerId& layer)
{
    auto address = stage_actor_address(key);
    address.terminal.push_back(stage_semantic_node("layer", layer));
    return address;
}

MaterialParameterTarget material_parameter_target(const MaterialOccurrence& value)
{
    return std::visit([](const auto& occurrence) -> MaterialParameterTarget { return occurrence; },
                      value);
}

std::optional<MaterialOccurrence> concrete_material_occurrence(const MaterialParameterTarget& value)
{
    return std::visit(
        [](const auto& target) -> std::optional<MaterialOccurrence> {
            if constexpr (std::is_constructible_v<MaterialOccurrence, decltype(target)>)
                return MaterialOccurrence{target};
            else
                return std::nullopt;
        },
        value);
}

StageNodeKey stage_feature_key(const PresentationOwner& owner,
                               const StageNodeMaterialOccurrence& occurrence)
{
    return {{owner, occurrence.slot}, occurrence.address};
}

StageNodeKey stage_feature_key(const DesiredStageFeature& feature)
{
    return std::visit(
        [](const auto& value) -> StageNodeKey {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, DesiredBackgroundOverride>)
                return stage_background_key(value.owner);
            else if constexpr (std::is_same_v<T, DesiredCameraView>)
                return stage_camera_key(value.owner);
            else if constexpr (std::is_same_v<T, DesiredActorPresentation>)
                return stage_actor_key(value.owner, value.key);
            else if constexpr (std::is_same_v<T, DesiredPresentationProp>)
                return stage_prop_key(value.owner, value.instance);
            else
                return stage_environment_key(value.owner, value.instance);
        },
        feature);
}

TransitionGroupStageNodeMutation stage_node_mutation(DesiredStageFeature replacement)
{
    auto key = stage_feature_key(replacement);
    return {std::move(key), std::move(replacement)};
}

TransitionGroupLayoutMutation layout_mutation(DesiredMountedLayout replacement)
{
    LayoutOperationTarget key{replacement.key, replacement.owner};
    return {std::move(key), std::move(replacement)};
}

PropertyDefinition::PropertyDefinition(PropertyDefinitionInput input)
    : m_id(std::move(input.id)), m_value_type(std::move(input.value_type)),
      m_nullable(input.nullable), m_default_value(std::move(input.default_value)),
      m_scope(input.scope), m_allowed_owners(std::move(input.allowed_owners)),
      m_exact_owner(std::move(input.exact_owner)), m_label(std::move(input.label)),
      m_description(std::move(input.description))
{
}

PropertyOwnerKind property_owner_kind(const PropertyOwnerRef& owner) noexcept
{
    return std::visit(
        [](const auto& id) {
            using T = std::decay_t<decltype(id)>;
            if constexpr (std::is_same_v<T, RoomId>)
                return PropertyOwnerKind::Room;
            else if constexpr (std::is_same_v<T, CharacterId>)
                return PropertyOwnerKind::Character;
            else if constexpr (std::is_same_v<T, InteractableInstanceId>)
                return PropertyOwnerKind::Interactable;
            else if constexpr (std::is_same_v<T, RoomFeatureRef> ||
                               std::is_same_v<T, InteractableFeatureRef>)
                return PropertyOwnerKind::Feature;
            else
                static_assert(std::is_same_v<T, void>, "Unhandled property owner type");
        },
        owner);
}

PropertyTargetRef property_target(const PropertyOwnerRef& owner)
{
    return std::visit([](const auto& id) { return PropertyTargetRef{id}; }, owner);
}

std::optional<PropertyOwnerRef> property_target_owner(const PropertyTargetRef& target) noexcept
{
    return std::visit(
        [](const auto& value) -> std::optional<PropertyOwnerRef> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, GlobalPropertyTarget>)
                return std::nullopt;
            else
                return PropertyOwnerRef{value};
        },
        target);
}

std::optional<PropertyOwnerKind>
property_target_owner_kind(const PropertyTargetRef& target) noexcept
{
    if (std::holds_alternative<GlobalPropertyTarget>(target))
        return std::nullopt;
    return std::visit(
        [](const auto& value) -> std::optional<PropertyOwnerKind> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, GlobalPropertyTarget>)
                return std::nullopt;
            else
                return property_owner_kind(PropertyOwnerRef{value});
        },
        target);
}

bool property_value_matches(const PropertyDefinition& definition,
                            const RuntimeValue& value) noexcept
{
    if (!runtime_value_is_finite(value))
        return false;
    if (std::holds_alternative<std::monostate>(value))
        return definition.nullable();
    return std::visit(
        [&value](const auto& type) {
            using T = std::decay_t<decltype(type)>;
            if constexpr (std::is_same_v<T, BooleanPropertyType>)
                return std::holds_alternative<bool>(value);
            else if constexpr (std::is_same_v<T, IntegerPropertyType>)
                return std::holds_alternative<std::int64_t>(value);
            else if constexpr (std::is_same_v<T, NumberPropertyType>)
                return std::holds_alternative<std::int64_t>(value) ||
                       std::holds_alternative<double>(value);
            else if constexpr (std::is_same_v<T, StringPropertyType>)
                return std::holds_alternative<std::string>(value);
            else if constexpr (std::is_same_v<T, MessagePropertyType>)
                return std::holds_alternative<MessageRef>(value);
            else {
                const auto* string = std::get_if<std::string>(&value);
                return string != nullptr && std::find(type.values.begin(), type.values.end(),
                                                      *string) != type.values.end();
            }
        },
        definition.value_type());
}

Result<PropertyDefinition, Diagnostics> make_property_definition(PropertyDefinitionInput input)
{
    const bool exact_identity =
        input.scope == PropertyScope::Identity && input.exact_owner.has_value();
    if (input.scope > PropertyScope::Identity ||
        (input.scope == PropertyScope::Global &&
         (!input.default_value || !input.allowed_owners.empty() ||
          input.exact_owner.has_value())) ||
        (input.scope == PropertyScope::Identity && !exact_identity &&
         input.allowed_owners.empty()) ||
        (exact_identity && !input.allowed_owners.empty()))
        return Result<PropertyDefinition, Diagnostics>::failure(Diagnostics{
            Diagnostic{.code = "domain.invalid_property_definition",
                       .message = "Global Properties require a default and no owner; identity "
                                  "Properties require either owner kinds or one exact owner"}});
    for (const auto owner : input.allowed_owners) {
        if (owner > PropertyOwnerKind::Feature)
            return Result<PropertyDefinition, Diagnostics>::failure(
                Diagnostics{Diagnostic{.code = "domain.invalid_property_definition",
                                       .message = "Property owner kind is invalid"}});
    }
    std::sort(input.allowed_owners.begin(), input.allowed_owners.end());
    if (std::adjacent_find(input.allowed_owners.begin(), input.allowed_owners.end()) !=
        input.allowed_owners.end())
        return Result<PropertyDefinition, Diagnostics>::failure(
            Diagnostics{Diagnostic{.code = "domain.invalid_property_definition",
                                   .message = "Property owner kinds must be unique"}});

    if (auto* enumeration = std::get_if<EnumPropertyType>(&input.value_type)) {
        if (enumeration->values.empty() ||
            std::any_of(enumeration->values.begin(), enumeration->values.end(),
                        [](const std::string& value) { return value.empty(); }))
            return Result<PropertyDefinition, Diagnostics>::failure(
                Diagnostics{Diagnostic{.code = "domain.invalid_property_definition",
                                       .message = "Enum values cannot be empty"}});
        auto sorted_values = enumeration->values;
        std::sort(sorted_values.begin(), sorted_values.end());
        if (std::adjacent_find(sorted_values.begin(), sorted_values.end()) != sorted_values.end())
            return Result<PropertyDefinition, Diagnostics>::failure(
                Diagnostics{Diagnostic{.code = "domain.invalid_property_definition",
                                       .message = "Enum values must be unique"}});
    }

    PropertyDefinition definition(std::move(input));
    if (definition.default_value() &&
        !property_value_matches(definition, *definition.default_value()))
        return Result<PropertyDefinition, Diagnostics>::failure(
            Diagnostics{Diagnostic{.code = "domain.invalid_property_definition",
                                   .message = "Property default is invalid"}});
    return Result<PropertyDefinition, Diagnostics>::success(std::move(definition));
}

Result<PropertyAssignment, Diagnostics>
make_property_assignment(PropertyOwnerKind owner_kind, const PropertyDefinition& definition,
                         RuntimeValue value)
{
    const bool owner_allowed =
        definition.exact_owner()
            ? property_owner_kind(*definition.exact_owner()) == owner_kind
            : std::binary_search(definition.allowed_owners().begin(),
                                 definition.allowed_owners().end(), owner_kind);
    if (!owner_allowed || !property_value_matches(definition, value))
        return Result<PropertyAssignment, Diagnostics>::failure(Diagnostics{
            Diagnostic{.code = "domain.invalid_property_assignment",
                       .message = "Property assignment does not match its declaration"}});
    return Result<PropertyAssignment, Diagnostics>::success(
        PropertyAssignment(definition.id(), std::move(value)));
}

Result<PropertyOverride, Diagnostics> make_property_override(PropertyTargetRef target,
                                                             const PropertyDefinition& definition,
                                                             RuntimeValue value)
{
    const auto owner_kind = property_target_owner_kind(target);
    const bool target_allowed =
        definition.is_global() ? !owner_kind.has_value()
        : definition.exact_owner()
            ? property_target(*definition.exact_owner()) == target
            : owner_kind.has_value() &&
                  std::binary_search(definition.allowed_owners().begin(),
                                     definition.allowed_owners().end(), *owner_kind);
    if (!target_allowed || !property_value_matches(definition, value))
        return Result<PropertyOverride, Diagnostics>::failure(Diagnostics{
            Diagnostic{.code = "domain.invalid_property_override",
                       .message = "Property override does not match its declaration or target"}});
    return Result<PropertyOverride, Diagnostics>::success(
        PropertyOverride(std::move(target), definition.id(), std::move(value)));
}

namespace {

bool checked_add_bytes(std::size_t& total, std::size_t amount) noexcept
{
    if (total > std::numeric_limits<std::size_t>::max() - amount)
        return false;
    total += amount;
    return true;
}

bool persistable_value_valid_impl(const PersistableValue& value, std::size_t max_depth,
                                  std::size_t depth) noexcept
{
    if (max_depth != 0 && depth > max_depth)
        return false;
    if (std::holds_alternative<std::monostate>(value.value) ||
        std::holds_alternative<bool>(value.value) ||
        std::holds_alternative<std::int64_t>(value.value) ||
        std::holds_alternative<std::string>(value.value))
        return true;
    if (const auto* number = std::get_if<double>(&value.value))
        return std::isfinite(*number);
    if (const auto* array = std::get_if<PersistableValue::Array>(&value.value)) {
        for (const auto& item : *array) {
            if (!persistable_value_valid_impl(item, max_depth, depth + 1))
                return false;
        }
        return true;
    }
    if (const auto* object = std::get_if<PersistableValue::Object>(&value.value)) {
        for (std::size_t index = 0; index < object->size(); ++index) {
            const auto& [name, member] = (*object)[index];
            if (name.empty())
                return false;
            for (std::size_t other = index + 1; other < object->size(); ++other) {
                if ((*object)[other].first == name)
                    return false;
            }
            if (!persistable_value_valid_impl(member, max_depth, depth + 1))
                return false;
        }
        return true;
    }
    return false;
}

bool persistable_value_matches_impl(const LayoutStateShape& shape, const PersistableValue& value,
                                    bool allow_any, std::size_t max_depth,
                                    std::size_t depth) noexcept
{
    if (max_depth != 0 && depth > max_depth)
        return false;
    if (std::holds_alternative<std::monostate>(value.value))
        return shape.nullable;
    switch (shape.type) {
    case LayoutStateShapeType::Boolean:
        return std::holds_alternative<bool>(value.value);
    case LayoutStateShapeType::Integer:
        return std::holds_alternative<std::int64_t>(value.value);
    case LayoutStateShapeType::Number:
        if (const auto* number = std::get_if<double>(&value.value))
            return std::isfinite(*number);
        return std::holds_alternative<std::int64_t>(value.value);
    case LayoutStateShapeType::String:
        return std::holds_alternative<std::string>(value.value);
    case LayoutStateShapeType::Any:
        return allow_any && persistable_value_valid_impl(value, max_depth, depth);
    case LayoutStateShapeType::Array: {
        const auto* array = std::get_if<PersistableValue::Array>(&value.value);
        if (!array || shape.items.size() != 1)
            return false;
        for (const auto& item : *array) {
            if (!persistable_value_matches_impl(shape.items.front(), item, allow_any, max_depth,
                                                depth + 1))
                return false;
        }
        return true;
    }
    case LayoutStateShapeType::Object: {
        const auto* object = std::get_if<PersistableValue::Object>(&value.value);
        if (!object)
            return false;
        for (std::size_t index = 0; index < object->size(); ++index) {
            const auto& [name, member] = (*object)[index];
            if (name.empty())
                return false;
            for (std::size_t other = index + 1; other < object->size(); ++other) {
                if ((*object)[other].first == name)
                    return false;
            }
            const auto field =
                std::find_if(shape.fields.begin(), shape.fields.end(), [&](const auto& candidate) {
                    return candidate.id == name && candidate.shape.size() == 1;
                });
            if (field == shape.fields.end() ||
                !persistable_value_matches_impl(field->shape.front(), member, allow_any, max_depth,
                                                depth + 1))
                return false;
        }
        for (const auto& field : shape.fields) {
            if (!field.required)
                continue;
            const auto present =
                std::find_if(object->begin(), object->end(),
                             [&](const auto& member) { return member.first == field.id; });
            if (present == object->end())
                return false;
        }
        return true;
    }
    }
    return false;
}

bool layout_state_shape_valid_impl(const LayoutStateShape& shape, bool allow_any,
                                   std::size_t max_depth, std::size_t depth) noexcept
{
    if (max_depth != 0 && depth > max_depth)
        return false;
    if (shape.type == LayoutStateShapeType::Any && !allow_any)
        return false;
    if (shape.default_value &&
        !persistable_value_matches_impl(shape, *shape.default_value, allow_any, max_depth, depth))
        return false;
    if (shape.type == LayoutStateShapeType::Array) {
        return shape.fields.empty() && shape.items.size() == 1 &&
               layout_state_shape_valid_impl(shape.items.front(), allow_any, max_depth, depth + 1);
    }
    if (shape.type == LayoutStateShapeType::Object) {
        if (!shape.items.empty())
            return false;
        for (std::size_t index = 0; index < shape.fields.size(); ++index) {
            if (!valid_strong_id(shape.fields[index].id, StrongIdSyntax::KebabOrSnakeCase) ||
                shape.fields[index].shape.size() != 1 ||
                !layout_state_shape_valid_impl(shape.fields[index].shape.front(), allow_any,
                                               max_depth, depth + 1))
                return false;
            for (std::size_t other = index + 1; other < shape.fields.size(); ++other) {
                if (shape.fields[index].id == shape.fields[other].id)
                    return false;
            }
        }
        return true;
    }
    return shape.items.empty() && shape.fields.empty();
}

void push_hud_diag(Diagnostics* diagnostics, std::string_view code, std::string message,
                   std::string path)
{
    if (diagnostics)
        diagnostics->push_back(Diagnostic{
            .code = std::string(code),
            .message = std::move(message),
            .source_path = std::move(path),
        });
}

bool validate_hud_shape_diag(const LayoutStateShape& shape, std::size_t depth,
                             const std::string& path, Diagnostics* diagnostics)
{
    if (depth > max_hud_shape_depth) {
        push_hud_diag(diagnostics, "layout.hud_shape_depth_exceeded",
                      "HUD shape nesting exceeds the maximum depth of 16.", path);
        return false;
    }
    if (shape.type == LayoutStateShapeType::Array) {
        if (!shape.fields.empty() || shape.items.size() != 1) {
            push_hud_diag(diagnostics, "layout.hud_invalid_shape",
                          "Array HUD shape requires exactly one items shape and no fields.", path);
            return false;
        }
        if (!validate_hud_shape_diag(shape.items.front(), depth + 1, path + "/items", diagnostics))
            return false;
    } else if (shape.type == LayoutStateShapeType::Object) {
        if (!shape.items.empty()) {
            push_hud_diag(diagnostics, "layout.hud_invalid_shape",
                          "Object HUD shape must not declare items.", path);
            return false;
        }
        for (std::size_t index = 0; index < shape.fields.size(); ++index) {
            const auto& field = shape.fields[index];
            const auto field_path = path + "/fields/" + field.id;
            if (!valid_strong_id(field.id, StrongIdSyntax::KebabOrSnakeCase)) {
                push_hud_diag(diagnostics, "layout.hud_invalid_id",
                              "HUD object field ID must use valid contract identifier syntax.",
                              field_path);
                return false;
            }
            for (std::size_t other = index + 1; other < shape.fields.size(); ++other) {
                if (shape.fields[other].id == field.id) {
                    push_hud_diag(diagnostics, "layout.hud_duplicate_id",
                                  "Duplicate HUD object field ID '" + field.id + "'.", field_path);
                    return false;
                }
            }
            if (field.shape.size() != 1 ||
                !validate_hud_shape_diag(field.shape.front(), depth + 1, field_path + "/shape",
                                         diagnostics))
                return false;
        }
    } else if (!shape.items.empty() || !shape.fields.empty()) {
        push_hud_diag(diagnostics, "layout.hud_invalid_shape",
                      "Scalar or 'any' HUD shape must not declare items or fields.", path);
        return false;
    }
    if (shape.default_value && !persistable_value_matches_impl(shape, *shape.default_value, true,
                                                               max_hud_shape_depth, depth)) {
        push_hud_diag(diagnostics, "layout.hud_invalid_default",
                      "HUD defaultValue must match its declared shape, nullability, required "
                      "fields, and depth limit of 16.",
                      path + "/defaultValue");
        return false;
    }
    return true;
}

} // namespace

bool persistable_value_valid(const PersistableValue& value, std::size_t max_depth) noexcept
{
    return persistable_value_valid_impl(value, max_depth, 1);
}

std::optional<std::size_t> persistable_value_logical_bytes(const PersistableValue& value) noexcept
{
    if (std::holds_alternative<std::monostate>(value.value) ||
        std::holds_alternative<bool>(value.value))
        return std::size_t{1};
    if (std::holds_alternative<std::int64_t>(value.value) ||
        std::holds_alternative<double>(value.value))
        return std::size_t{8};
    if (const auto* text = std::get_if<std::string>(&value.value)) {
        std::size_t total = 4;
        if (!checked_add_bytes(total, text->size()))
            return std::nullopt;
        return total;
    }
    if (const auto* array = std::get_if<PersistableValue::Array>(&value.value)) {
        std::size_t total = 4;
        for (const auto& item : *array) {
            const auto item_bytes = persistable_value_logical_bytes(item);
            if (!item_bytes || !checked_add_bytes(total, *item_bytes))
                return std::nullopt;
        }
        return total;
    }
    if (const auto* object = std::get_if<PersistableValue::Object>(&value.value)) {
        std::size_t total = 4;
        for (const auto& [key, member] : *object) {
            if (!checked_add_bytes(total, 4) || !checked_add_bytes(total, key.size()))
                return std::nullopt;
            const auto member_bytes = persistable_value_logical_bytes(member);
            if (!member_bytes || !checked_add_bytes(total, *member_bytes))
                return std::nullopt;
        }
        return total;
    }
    return std::nullopt;
}

bool persistable_value_matches(const LayoutStateShape& shape, const PersistableValue& value,
                               bool allow_any, std::size_t max_depth) noexcept
{
    return persistable_value_matches_impl(shape, value, allow_any, max_depth, 1);
}

bool layout_state_shape_valid(const LayoutStateShape& shape, bool allow_any,
                              std::size_t max_depth) noexcept
{
    return layout_state_shape_valid_impl(shape, allow_any, max_depth, 1);
}

bool layout_hud_contract_valid(const LayoutHudContract& hud, Diagnostics* diagnostics,
                               std::string_view path)
{
    const std::string base(path);
    bool valid = true;
    if (hud.fields.size() > max_hud_contract_fields) {
        push_hud_diag(diagnostics, "layout.hud_field_limit_exceeded",
                      "HUD contract may declare at most 64 fields.", base + "/fields");
        valid = false;
    }
    if (hud.events.size() > max_hud_contract_events) {
        push_hud_diag(diagnostics, "layout.hud_event_limit_exceeded",
                      "HUD contract may declare at most 64 events.", base + "/events");
        valid = false;
    }
    PersistableValue::Object default_snapshot;
    default_snapshot.reserve(hud.fields.size());
    for (std::size_t index = 0; index < hud.fields.size(); ++index) {
        const auto& field = hud.fields[index];
        const auto field_path = base + "/fields/" + field.id;
        if (!valid_strong_id(field.id, StrongIdSyntax::KebabOrSnakeCase)) {
            push_hud_diag(diagnostics, "layout.hud_invalid_id",
                          "HUD field ID must use valid contract identifier syntax.", field_path);
            valid = false;
            continue;
        }
        bool duplicate = false;
        for (std::size_t other = 0; other < index; ++other) {
            if (hud.fields[other].id == field.id) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            push_hud_diag(diagnostics, "layout.hud_duplicate_id",
                          "Duplicate HUD field ID '" + field.id + "'.", field_path);
            valid = false;
            continue;
        }
        if (!field.shape.default_value) {
            push_hud_diag(diagnostics, "layout.hud_missing_default",
                          "HUD field '" + field.id + "' requires a defaultValue.",
                          field_path + "/defaultValue");
            valid = false;
        }
        if (!validate_hud_shape_diag(field.shape, 1, field_path, diagnostics)) {
            valid = false;
            continue;
        }
        if (field.shape.default_value)
            default_snapshot.emplace_back(field.id, *field.shape.default_value);
    }
    if (const auto bytes = persistable_value_logical_bytes(PersistableValue{default_snapshot});
        !bytes || *bytes > max_hud_snapshot_bytes) {
        push_hud_diag(diagnostics, "layout.hud_snapshot_bytes_exceeded",
                      "HUD contract defaults exceed the 64 KiB logical byte limit.",
                      base + "/fields");
        valid = false;
    }
    for (std::size_t index = 0; index < hud.events.size(); ++index) {
        const auto& event = hud.events[index];
        const auto event_path = base + "/events/" + event.id;
        if (!valid_strong_id(event.id, StrongIdSyntax::KebabOrSnakeCase)) {
            push_hud_diag(diagnostics, "layout.hud_invalid_id",
                          "HUD event ID must use valid contract identifier syntax.", event_path);
            valid = false;
            continue;
        }
        bool duplicate = false;
        for (std::size_t other = 0; other < index; ++other) {
            if (hud.events[other].id == event.id) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            push_hud_diag(diagnostics, "layout.hud_duplicate_id",
                          "Duplicate HUD event ID '" + event.id + "'.", event_path);
            valid = false;
            continue;
        }
        for (std::size_t field_index = 0; field_index < event.fields.size(); ++field_index) {
            const auto& field = event.fields[field_index];
            const auto field_path = event_path + "/fields/" + field.id;
            if (!valid_strong_id(field.id, StrongIdSyntax::KebabOrSnakeCase)) {
                push_hud_diag(diagnostics, "layout.hud_invalid_id",
                              "HUD event field ID must use valid contract identifier syntax.",
                              field_path);
                valid = false;
                continue;
            }
            bool duplicate_field = false;
            for (std::size_t other = 0; other < field_index; ++other) {
                if (event.fields[other].id == field.id) {
                    duplicate_field = true;
                    break;
                }
            }
            if (duplicate_field) {
                push_hud_diag(diagnostics, "layout.hud_duplicate_id",
                              "Duplicate HUD event field ID '" + field.id + "'.", field_path);
                valid = false;
                continue;
            }
            if (!validate_hud_shape_diag(field.shape, 1, field_path + "/shape", diagnostics))
                valid = false;
        }
    }
    return valid;
}

PersistableValue layout_hud_defaults(const LayoutHudContract& hud)
{
    PersistableValue::Object values;
    values.reserve(hud.fields.size());
    for (const auto& field : hud.fields)
        values.emplace_back(field.id, field.shape.default_value.value_or(PersistableValue{}));
    return PersistableValue{std::move(values)};
}

Result<void, Diagnostics> apply_layout_hud_patch(const LayoutHudContract& hud,
                                                 PersistableValue& snapshot,
                                                 PersistableValue::Object patch)
{
    using Output = Result<void, Diagnostics>;
    const auto fail = [](std::string code, std::string message) {
        return Output::failure(
            {Diagnostic{.code = std::move(code), .message = std::move(message)}});
    };
    auto* values = std::get_if<PersistableValue::Object>(&snapshot.value);
    std::size_t total = 0;
    if (const auto bytes = persistable_value_logical_bytes(snapshot); values && bytes)
        total = *bytes;
    else
        return fail("layout.hud_invalid_snapshot", "HUD snapshot is invalid");
    std::vector<PersistableValue*> targets;
    targets.reserve(patch.size());
    for (const auto& [name, value] : patch) {
        const auto field = std::ranges::find(hud.fields, name, &LayoutHudFieldDefinition::id);
        const auto target =
            std::ranges::find(*values, name, &PersistableValue::Object::value_type::first);
        if (field == hud.fields.end() || target == values->end())
            return fail("layout.hud_unknown_field", "HUD field '" + name + "' is not declared");
        if (std::ranges::find(targets, &target->second) != targets.end())
            return fail("layout.hud_duplicate_field", "HUD field '" + name + "' repeats");
        if (!persistable_value_matches(field->shape, value, true, max_hud_shape_depth))
            return fail("layout.hud_type_mismatch",
                        "HUD field '" + name + "' does not match its declared shape");
        const auto added = persistable_value_logical_bytes(value);
        const auto removed = persistable_value_logical_bytes(target->second);
        if (!added || !removed || !checked_add_bytes(total, *added))
            return fail("layout.hud_snapshot_bytes_exceeded", "HUD snapshot is too large");
        total -= *removed;
        targets.push_back(&target->second);
    }
    if (total > max_hud_snapshot_bytes)
        return fail("layout.hud_snapshot_bytes_exceeded",
                    "HUD snapshot exceeds 64 KiB of logical data");
    for (std::size_t index = 0; index < patch.size(); ++index)
        *targets[index] = std::move(patch[index].second);
    return Output::success();
}

namespace {
void restore_empty_arrays(const LayoutStateShape& shape, PersistableValue& value)
{
    if (auto* object = std::get_if<PersistableValue::Object>(&value.value)) {
        if (shape.type == LayoutStateShapeType::Array && object->empty()) {
            value.value = PersistableValue::Array{};
            return;
        }
        for (auto& [name, child] : *object) {
            const auto field = std::ranges::find(shape.fields, name, &LayoutStateObjectField::id);
            if (field != shape.fields.end() && !field->shape.empty())
                restore_empty_arrays(field->shape.front(), child);
        }
    } else if (auto* array = std::get_if<PersistableValue::Array>(&value.value);
               array && !shape.items.empty()) {
        for (auto& child : *array)
            restore_empty_arrays(shape.items.front(), child);
    }
}
} // namespace

Result<void, Diagnostics> validate_layout_hud_event(const LayoutHudContract& hud,
                                                    std::string_view event,
                                                    PersistableValue& payload)
{
    using Output = Result<void, Diagnostics>;
    const auto fail = [&](std::string code, std::string message) {
        return Output::failure({Diagnostic{.code = std::move(code),
                                           .message = "HUD event '" + std::string(event) + "' " +
                                                      std::move(message)}});
    };
    const auto definition = std::ranges::find(hud.events, event, &LayoutHudEventDefinition::id);
    if (definition == hud.events.end())
        return fail("layout.hud_unknown_event", "is not declared");
    const auto bytes = persistable_value_logical_bytes(payload);
    if (!bytes || *bytes > max_hud_event_payload_bytes)
        return fail("layout.hud_event_bytes_exceeded", "payload exceeds 8 KiB of logical data");
    auto* object = std::get_if<PersistableValue::Object>(&payload.value);
    if (!object)
        return fail("layout.hud_type_mismatch", "payload must be an object");
    std::size_t known = 0;
    for (const auto& field : definition->fields) {
        const auto value =
            std::ranges::find(*object, field.id, &PersistableValue::Object::value_type::first);
        if (value == object->end()) {
            if (field.required)
                return fail("layout.hud_type_mismatch", "requires field '" + field.id + "'");
            continue;
        }
        ++known;
        restore_empty_arrays(field.shape, value->second);
        if (!persistable_value_matches(field.shape, value->second, true, max_hud_shape_depth))
            return fail("layout.hud_type_mismatch",
                        "field '" + field.id + "' does not match its declared shape");
    }
    if (known != object->size())
        return fail("layout.hud_unknown_field", "has an undeclared or repeated field");
    return Output::success();
}

bool layout_feed_contract_valid(const std::vector<LayoutFeedPortDefinition>& feeds,
                                Diagnostics* diagnostics, std::string_view path)
{
    const std::string base(path);
    bool valid = true;
    if (feeds.size() > max_feed_contract_ports) {
        push_hud_diag(diagnostics, "layout.feed_port_limit_exceeded",
                      "Layout contract may declare at most 32 feed ports.", base);
        valid = false;
    }
    for (std::size_t index = 0; index < feeds.size(); ++index) {
        const auto& port = feeds[index];
        const auto port_path = base + "/" + std::to_string(index) + "/id";
        if (!valid_strong_id(port.id, StrongIdSyntax::KebabOrSnakeCase)) {
            push_hud_diag(diagnostics, "layout.feed_invalid_id",
                          "Layout feed port ID must use valid contract identifier syntax.",
                          port_path);
            valid = false;
            continue;
        }
        for (std::size_t other = 0; other < index; ++other) {
            if (feeds[other].id == port.id) {
                push_hud_diag(diagnostics, "layout.feed_duplicate_id",
                              "Duplicate Layout feed port ID '" + port.id + "'.", port_path);
                valid = false;
                break;
            }
        }
    }
    return valid;
}

namespace {

[[nodiscard]] bool ascii_iequals(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto ca = static_cast<unsigned char>(a[i]);
        const auto cb = static_cast<unsigned char>(b[i]);
        if (std::tolower(ca) != std::tolower(cb))
            return false;
    }
    return true;
}

[[nodiscard]] bool is_xml_space(char ch) noexcept
{
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

[[nodiscard]] bool is_tag_name_char(char ch) noexcept
{
    const auto c = static_cast<unsigned char>(ch);
    return std::isalnum(c) != 0 || ch == '-' || ch == '_' || ch == ':' || ch == '.';
}

struct ParsedTagAttribute {
    std::string name;
    std::string value;
    bool has_value = false;
};

template<typename Callback> void for_each_camera_feed_tag(std::string_view rml, Callback&& callback)
{
    constexpr std::string_view kTag = "nt-camera-feed";
    std::size_t pos = 0;
    while (pos < rml.size()) {
        const auto lt = rml.find('<', pos);
        if (lt == std::string_view::npos)
            break;
        if (rml.substr(lt, 4) == "<!--") {
            const auto end = rml.find("-->", lt + 4);
            if (end == std::string_view::npos)
                break;
            pos = end + 3;
            continue;
        }
        std::size_t cursor = lt + 1;
        if (cursor >= rml.size() || rml[cursor] == '/' || rml[cursor] == '!' ||
            rml[cursor] == '?') {
            pos = lt + 1;
            continue;
        }
        const std::size_t name_start = cursor;
        while (cursor < rml.size() && is_tag_name_char(rml[cursor]))
            ++cursor;
        const std::string_view tag_name = rml.substr(name_start, cursor - name_start);
        if (!ascii_iequals(tag_name, kTag) || (cursor < rml.size() && !is_xml_space(rml[cursor]) &&
                                               rml[cursor] != '>' && rml[cursor] != '/')) {
            pos = std::max(cursor, lt + 1);
            continue;
        }

        std::vector<ParsedTagAttribute> attrs;
        while (cursor < rml.size()) {
            while (cursor < rml.size() && is_xml_space(rml[cursor]))
                ++cursor;
            if (cursor >= rml.size() || rml[cursor] == '>' ||
                (rml[cursor] == '/' && cursor + 1 < rml.size() && rml[cursor + 1] == '>')) {
                if (cursor < rml.size() && rml[cursor] == '/')
                    ++cursor;
                if (cursor < rml.size() && rml[cursor] == '>')
                    ++cursor;
                break;
            }
            const std::size_t attr_start = cursor;
            while (cursor < rml.size() && is_tag_name_char(rml[cursor]))
                ++cursor;
            if (cursor == attr_start) {
                ++cursor;
                continue;
            }
            std::string attr_name(rml.substr(attr_start, cursor - attr_start));
            std::transform(attr_name.begin(), attr_name.end(), attr_name.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            while (cursor < rml.size() && is_xml_space(rml[cursor]))
                ++cursor;
            ParsedTagAttribute attr{std::move(attr_name), {}, false};
            if (cursor < rml.size() && rml[cursor] == '=') {
                attr.has_value = true;
                ++cursor;
                while (cursor < rml.size() && is_xml_space(rml[cursor]))
                    ++cursor;
                if (cursor < rml.size() && (rml[cursor] == '"' || rml[cursor] == '\'')) {
                    const char quote = rml[cursor++];
                    const std::size_t val_start = cursor;
                    while (cursor < rml.size() && rml[cursor] != quote)
                        ++cursor;
                    attr.value = std::string(rml.substr(val_start, cursor - val_start));
                    if (cursor < rml.size())
                        ++cursor;
                } else {
                    const std::size_t val_start = cursor;
                    while (cursor < rml.size() && !is_xml_space(rml[cursor]) &&
                           rml[cursor] != '>' && rml[cursor] != '/')
                        ++cursor;
                    attr.value = std::string(rml.substr(val_start, cursor - val_start));
                }
            }
            attrs.push_back(std::move(attr));
        }
        callback(attrs);
        pos = cursor;
    }
}

[[nodiscard]] std::optional<double> parse_finite_number(std::string_view text) noexcept
{
    if (text.empty())
        return std::nullopt;
    const std::string owned(text);
    char* end = nullptr;
    const double value = std::strtod(owned.c_str(), &end);
    if (end != owned.c_str() + owned.size() || !std::isfinite(value))
        return std::nullopt;
    return value;
}

[[nodiscard]] bool is_valid_bool_attr(std::string_view value, bool has_value) noexcept
{
    if (!has_value)
        return true;
    return value.empty() || ascii_iequals(value, "true") || ascii_iequals(value, "false") ||
           value == "1" || value == "0" || ascii_iequals(value, "flip-x") ||
           ascii_iequals(value, "flip-y");
}

} // namespace

bool rml_has_camera_feed_element(std::string_view rml) noexcept
{
    bool found = false;
    for_each_camera_feed_tag(rml, [&](const std::vector<ParsedTagAttribute>&) { found = true; });
    return found;
}

bool validate_layout_camera_feed_rml(std::string_view rml,
                                     const std::vector<LayoutFeedPortDefinition>& feeds,
                                     Diagnostics* diagnostics, std::string_view path)
{
    bool valid = true;
    const auto find_attr = [](const std::vector<ParsedTagAttribute>& attrs,
                              std::string_view name) -> const ParsedTagAttribute* {
        for (const auto& attr : attrs) {
            if (attr.name == name)
                return &attr;
        }
        return nullptr;
    };
    const auto is_dynamic = [](std::string_view value) noexcept {
        return value.find("{{") != std::string_view::npos;
    };
    const auto has_port = [&](std::string_view name) noexcept {
        for (const auto& port : feeds) {
            if (port.id == name)
                return true;
        }
        return false;
    };

    for_each_camera_feed_tag(rml, [&](const std::vector<ParsedTagAttribute>& attrs) {
        const auto* port = find_attr(attrs, "port");
        const auto* dyn_port = find_attr(attrs, "data-attr-port");
        if (!port && !dyn_port) {
            push_hud_diag(diagnostics, "layout.camera_feed_missing_port",
                          "<nt-camera-feed> requires a 'port' attribute bound to a declared "
                          "contract.feeds port.",
                          std::string(path));
            valid = false;
        } else if (port && !is_dynamic(port->value)) {
            if (port->value.empty()) {
                push_hud_diag(diagnostics, "layout.camera_feed_invalid_port",
                              "<nt-camera-feed> 'port' attribute cannot be empty.",
                              std::string(path));
                valid = false;
            } else if (!has_port(port->value)) {
                push_hud_diag(diagnostics, "layout.camera_feed_undeclared_port",
                              "<nt-camera-feed> references undeclared feed port '" + port->value +
                                  "'.",
                              std::string(path));
                valid = false;
            }
        }

        if (const auto* fit = find_attr(attrs, "fit"); fit && !is_dynamic(fit->value)) {
            if (fit->value != "contain" && fit->value != "cover" && fit->value != "stretch") {
                push_hud_diag(diagnostics, "layout.camera_feed_invalid_fit",
                              "<nt-camera-feed> 'fit' must be 'contain', 'cover', or 'stretch'.",
                              std::string(path));
                valid = false;
            }
        }

        double crop_x = 0.0;
        double crop_y = 0.0;
        double crop_w = 1.0;
        double crop_h = 1.0;
        bool check_x_bounds = true;
        bool check_y_bounds = true;
        const auto parse_crop = [&](std::string_view name, double& out, bool& bound_ok) {
            if (const auto* attr = find_attr(attrs, name)) {
                if (is_dynamic(attr->value)) {
                    bound_ok = false;
                    return;
                }
                const auto parsed = parse_finite_number(attr->value);
                if (!parsed) {
                    push_hud_diag(diagnostics, "layout.camera_feed_invalid_crop",
                                  "<nt-camera-feed> '" + std::string(name) +
                                      "' must be a finite number.",
                                  std::string(path));
                    valid = false;
                    bound_ok = false;
                    return;
                }
                out = *parsed;
            }
        };
        parse_crop("crop-x", crop_x, check_x_bounds);
        parse_crop("crop-y", crop_y, check_y_bounds);
        parse_crop("crop-width", crop_w, check_x_bounds);
        parse_crop("crop-height", crop_h, check_y_bounds);
        if (check_x_bounds && (crop_x < 0.0 || crop_w <= 0.0 || crop_x + crop_w > 1.0 + 1e-6)) {
            push_hud_diag(diagnostics, "layout.camera_feed_invalid_crop",
                          "<nt-camera-feed> horizontal crop must satisfy 0 <= crop-x, crop-width "
                          "> 0, and crop-x + crop-width <= 1.",
                          std::string(path));
            valid = false;
        }
        if (check_y_bounds && (crop_y < 0.0 || crop_h <= 0.0 || crop_y + crop_h > 1.0 + 1e-6)) {
            push_hud_diag(diagnostics, "layout.camera_feed_invalid_crop",
                          "<nt-camera-feed> vertical crop must satisfy 0 <= crop-y, crop-height > "
                          "0, and crop-y + crop-height <= 1.",
                          std::string(path));
            valid = false;
        }

        for (std::string_view flip_name : {"flip-x", "flip-y"}) {
            if (const auto* flip = find_attr(attrs, flip_name);
                flip && !is_dynamic(flip->value) &&
                !is_valid_bool_attr(flip->value, flip->has_value)) {
                push_hud_diag(diagnostics, "layout.camera_feed_invalid_flip",
                              "<nt-camera-feed> '" + std::string(flip_name) +
                                  "' must be a boolean attribute.",
                              std::string(path));
                valid = false;
            }
        }
    });
    return valid;
}

bool layout_contract_value_matches(const LayoutContractValueShape& shape,
                                   const RuntimeValue& value) noexcept
{
    if (std::holds_alternative<std::monostate>(value))
        return shape.nullable;
    switch (shape.type) {
    case LayoutContractValueType::Boolean:
        return std::holds_alternative<bool>(value);
    case LayoutContractValueType::Integer:
        return std::holds_alternative<std::int64_t>(value);
    case LayoutContractValueType::Number:
        return std::holds_alternative<std::int64_t>(value) || std::holds_alternative<double>(value);
    case LayoutContractValueType::String:
        return std::holds_alternative<std::string>(value);
    }
    return false;
}

namespace compiled {

std::string inventory_ref_key(const InventoryRef& inventory)
{
    std::string prefix = std::visit(
        [](const auto& owner) -> std::string {
            using T = std::decay_t<decltype(owner)>;
            if constexpr (std::is_same_v<T, ProjectInventoryOwner>)
                return "project";
            else if constexpr (std::is_same_v<T, CharacterInventoryOwner>)
                return "character:" + owner.character.text();
            else if constexpr (std::is_same_v<T, InteractableInventoryOwner>)
                return "interactable:" + owner.interactable.text();
            else if constexpr (std::is_same_v<T, RoomFeatureRef>)
                return "room-feature:" + owner.room.text() + ":" + owner.feature_id.text();
            else
                return "interactable-feature:" + owner.interactable.text() + ":" +
                       owner.feature_id.text();
        },
        inventory.owner);
    return prefix + ":" + inventory.inventory_id.text();
}

void project_video_markers(SpriteAnimationMotion& motion,
                           const std::vector<AnimationMarker>& shared)
{
    for (const auto& marker : shared) {
        if (std::ranges::find(motion.markers, marker.id, &AnimationMarker::id) !=
            motion.markers.end())
            continue;
        if (const auto time = motion_marker_time(motion, marker.id, std::nullopt, &shared))
            motion.markers.push_back({marker.id, *time});
    }
}

SpriteAnimationMotion localized_video_motion(const CompiledProject& project,
                                             SpriteAnimationMotion motion, std::string_view locale)
{
    if (motion.video)
        project_video_markers(motion, project.resolve_video_markers(*motion.video, locale));
    return motion;
}

bool valid_selection(const SpriteAnimationMotion& motion, const MotionPlaybackPolicy& policy,
                     const AssetResource* asset)
{
    if (!asset || asset->markers.empty())
        return motion_policy_valid_for_selection(motion, policy);
    auto projected = motion;
    project_video_markers(projected, asset->markers);
    return motion_policy_valid_for_selection(projected, policy);
}

bool valid_selection(const CompiledProject& project, const SpriteAnimationMotion& motion,
                     const MotionPlaybackPolicy& policy)
{
    return valid_selection(motion, policy,
                           motion.video ? project.find_asset(*motion.video) : nullptr);
}

} // namespace compiled

} // namespace noveltea::core
