#include "noveltea/runtime/runtime_world.hpp"

#include "noveltea/core/property_resolver.hpp"
#include "noveltea/core/session_state.hpp"
#include "noveltea/core/spatial_stage.hpp"

#include <algorithm>
#include <limits>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace noveltea::runtime {
namespace {

core::Diagnostics world_error(std::string code, std::string message)
{
    return core::Diagnostics{
        core::Diagnostic{.code = std::move(code), .message = std::move(message)}};
}

core::Result<void, core::Diagnostics>
validate_override_against_contract(const core::PropertyOwnerRef& owner,
                                   const core::PropertyOverride& override,
                                   const core::compiled::OwnerPropertyContract& contract)
{
    auto declaration = core::make_property_definition(core::PropertyDefinitionInput{
        .id = contract.property_id,
        .value_type = contract.value_type,
        .nullable = contract.nullable,
        .default_value = contract.configured_value,
        .scope = core::PropertyScope::Identity,
        .allowed_owners = {},
        .exact_owner = owner,
        .label = contract.label,
        .description = contract.description,
    });
    if (!declaration || !core::make_property_override(override.target(), *declaration.value_if(),
                                                      override.override_value()))
        return core::Result<void, core::Diagnostics>::failure(world_error(
            "runtime.invalid_structural_edit",
            "Structural configuration would introduce a Property schema incompatible with live "
            "dynamic Property state"));
    return core::Result<void, core::Diagnostics>::success();
}

template<class Id>
const core::compiled::OwnerPropertyContract* find_configuration_property_contract(
    const core::CompiledProject& project,
    const core::compiled::PropertyBearingDefinition<Id>& identity,
    const std::vector<core::compiled::OwnerPropertyContract>& properties,
    const core::PropertyId& property)
{
    const auto own = std::ranges::find_if(
        properties, [&](const auto& value) { return value.property_id == property; });
    if (own != properties.end())
        return &*own;
    for (const auto& trait_id : identity.traits) {
        const auto* trait = project.find_trait(trait_id);
        if (trait == nullptr)
            continue;
        const auto member = std::ranges::find_if(
            trait->properties, [&](const auto& value) { return value.property_id == property; });
        if (member != trait->properties.end())
            return &*member;
    }
    return nullptr;
}

template<class Id>
core::Result<void, core::Diagnostics> validate_configuration_property_overrides(
    const core::CompiledProject& project, const std::vector<core::PropertyOverride>& overrides,
    const core::PropertyOwnerRef& owner,
    const core::compiled::PropertyBearingDefinition<Id>& identity,
    const std::vector<core::compiled::OwnerPropertyContract>& properties)
{
    const auto target = core::property_target(owner);
    for (const auto& override : overrides) {
        if (override.target() != target)
            continue;
        const auto* contract = find_configuration_property_contract(project, identity, properties,
                                                                    override.property_id());
        if (contract == nullptr)
            continue;
        auto valid = validate_override_against_contract(owner, override, *contract);
        if (!valid)
            return valid;
    }
    return core::Result<void, core::Diagnostics>::success();
}

template<class Id>
core::Result<void, core::Diagnostics>
validate_property_requirements(const core::CompiledProject& project,
                               const core::compiled::PropertyBearingDefinition<Id>& identity,
                               const std::vector<core::compiled::OwnerPropertyContract>& properties,
                               std::string_view owner_label)
{
    const auto has_assignment = [&](const core::PropertyId& property) {
        return std::ranges::any_of(identity.property_assignments, [&](const auto& assignment) {
            return assignment.property_id() == property;
        });
    };
    const auto has_trait_default = [&](const core::PropertyId& property) {
        for (const auto& trait_id : identity.traits) {
            const auto* trait = project.find_trait(trait_id);
            if (trait == nullptr)
                continue;
            if (std::ranges::any_of(trait->properties, [&](const auto& member) {
                    return member.property_id == property && member.configured_value.has_value();
                }))
                return true;
        }
        return false;
    };
    const auto has_value = [&](const core::compiled::OwnerPropertyContract& contract) {
        return has_assignment(contract.property_id) || contract.configured_value.has_value() ||
               has_trait_default(contract.property_id);
    };

    for (const auto& contract : properties) {
        if (!has_value(contract))
            return core::Result<void, core::Diagnostics>::failure(
                world_error("runtime.missing_required_property",
                            std::string(owner_label) + " requires Property '" +
                                contract.property_id.text() + "' to have a Value before creation"));
    }
    for (const auto& trait_id : identity.traits) {
        const auto* trait = project.find_trait(trait_id);
        if (trait == nullptr)
            return core::Result<void, core::Diagnostics>::failure(world_error(
                "runtime.invalid_trait_attachment",
                std::string(owner_label) + " references missing Trait '" + trait_id.text() + "'"));
        for (const auto& member : trait->properties) {
            const auto own = std::ranges::find_if(properties, [&](const auto& value) {
                return value.property_id == member.property_id;
            });
            if (own != properties.end())
                continue;
            if (!has_assignment(member.property_id) && !has_trait_default(member.property_id))
                return core::Result<void, core::Diagnostics>::failure(world_error(
                    "runtime.missing_required_property",
                    std::string(owner_label) + " requires Trait Property '" +
                        member.property_id.text() + "' to have a Value before creation"));
        }
    }
    return core::Result<void, core::Diagnostics>::success();
}

template<class Id>
core::Result<void, core::Diagnostics>
validate_trait_configuration(const core::CompiledProject& project,
                             const core::compiled::PropertyBearingDefinition<Id>& identity,
                             const std::vector<core::compiled::OwnerPropertyContract>& properties,
                             core::PropertyOwnerKind owner_kind, std::string_view owner_label)
{
    std::unordered_map<core::PropertyId, const core::compiled::TraitProperty*> contributed;
    std::unordered_map<core::PropertyId, core::RuntimeValue> configured;
    for (const auto& trait_id : identity.traits) {
        const auto* trait = project.find_trait(trait_id);
        if (trait == nullptr)
            return core::Result<void, core::Diagnostics>::failure(world_error(
                "runtime.invalid_trait_attachment",
                std::string(owner_label) + " references missing Trait '" + trait_id.text() + "'"));
        if (std::find(trait->allowed_owners.begin(), trait->allowed_owners.end(), owner_kind) ==
            trait->allowed_owners.end())
            return core::Result<void, core::Diagnostics>::failure(world_error(
                "runtime.invalid_trait_attachment",
                "Trait '" + trait_id.text() + "' cannot be attached to this owner kind"));
        for (const auto& member : trait->properties) {
            const auto [previous, inserted] = contributed.emplace(member.property_id, &member);
            if (!inserted) {
                const auto* value = previous->second;
                if (value->value_type.index() != member.value_type.index() ||
                    value->nullable != member.nullable || value->enum_values != member.enum_values)
                    return core::Result<void, core::Diagnostics>::failure(world_error(
                        "runtime.invalid_trait_property",
                        "Attached Traits contribute incompatible schemas for Property '" +
                            member.property_id.text() + "'"));
            }
            const auto own =
                std::find_if(properties.begin(), properties.end(), [&](const auto& value) {
                    return value.property_id == member.property_id;
                });
            if (own != properties.end() &&
                (own->value_type.index() != member.value_type.index() ||
                 own->nullable != member.nullable || own->enum_values != member.enum_values))
                return core::Result<void, core::Diagnostics>::failure(
                    world_error("runtime.invalid_trait_property",
                                "Trait Property '" + member.property_id.text() +
                                    "' is incompatible with the owner's Property contract"));
            if (member.configured_value) {
                const auto [existing, value_inserted] =
                    configured.emplace(member.property_id, *member.configured_value);
                if (!value_inserted && existing->second != *member.configured_value)
                    return core::Result<void, core::Diagnostics>::failure(
                        world_error("runtime.conflicting_trait_configuration",
                                    "Attached Traits configure Property '" +
                                        member.property_id.text() + "' with conflicting values"));
            }
        }
    }
    return validate_property_requirements(project, identity, properties, owner_label);
}

core::Result<void, core::Diagnostics> validate_feature_property_requirements(
    const core::CompiledProject& project,
    const std::vector<core::compiled::FeatureDefinition>& features, std::string_view owner_label)
{
    for (const auto& feature : features) {
        auto result = validate_property_requirements(project, feature.identity, feature.properties,
                                                     std::string(owner_label) + " Feature '" +
                                                         feature.identity.id.text() + "'");
        if (!result)
            return result;
    }
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
validate_room_property_requirements(const core::CompiledProject& project,
                                    const core::compiled::RoomDefinition& configuration)
{
    auto result = validate_property_requirements(project, configuration.identity,
                                                 configuration.properties, "Room configuration");
    if (!result)
        return result;
    return validate_feature_property_requirements(project, configuration.features,
                                                  "Room configuration");
}

core::Result<void, core::Diagnostics>
validate_character_property_requirements(const core::CompiledProject& project,
                                         const core::compiled::CharacterDefinition& configuration)
{
    return validate_property_requirements(project, configuration.identity, configuration.properties,
                                          "Character configuration");
}

core::Result<void, core::Diagnostics> validate_interactable_property_requirements(
    const core::CompiledProject& project,
    const core::compiled::InteractableDefinition& configuration)
{
    auto result = validate_property_requirements(
        project, configuration.identity, configuration.properties, "Interactable configuration");
    if (!result)
        return result;
    return validate_feature_property_requirements(project, configuration.features,
                                                  "Interactable configuration");
}

template<class Record, class Id>
Record* find_record(std::vector<Record>& records, const Id& id) noexcept
{
    const auto found = std::find_if(records.begin(), records.end(),
                                    [&id](const Record& record) { return record.id == id; });
    return found == records.end() ? nullptr : &*found;
}

template<class Record, class Id>
const Record* find_record(const std::vector<Record>& records, const Id& id) noexcept
{
    const auto found = std::find_if(records.begin(), records.end(),
                                    [&id](const Record& record) { return record.id == id; });
    return found == records.end() ? nullptr : &*found;
}

core::InteractableState* find_record(std::vector<core::InteractableState>& records,
                                     const core::InteractableInstanceId& id) noexcept
{
    const auto found = std::find_if(records.begin(), records.end(), [&id](const auto& record) {
        return record.interactable == id;
    });
    return found == records.end() ? nullptr : &*found;
}

std::optional<core::InteractableDefinitionId>
interactable_origin_definition(const core::RuntimeInteractableConfiguration& record) noexcept
{
    const auto* source =
        std::get_if<core::CompiledInteractableConfigurationSource>(&record.birth_source);
    return source != nullptr ? std::optional<core::InteractableDefinitionId>{source->definition}
                             : std::nullopt;
}

template<class Definition> void replace_definition_identity(Definition& definition, const auto& id)
{
    definition.identity.id = id;
}

bool has_inventory_id(const std::vector<core::compiled::InventoryDefinition>& inventories,
                      const core::InventoryId& id) noexcept
{
    return std::any_of(
        inventories.begin(), inventories.end(),
        [&id](const core::compiled::InventoryDefinition& inventory) { return inventory.id == id; });
}

bool property_target_owned_by(const core::PropertyTargetRef& target,
                              const core::GameplayInstanceRef& instance) noexcept
{
    if (const auto* room = std::get_if<core::RoomId>(&instance)) {
        if (const auto* value = std::get_if<core::RoomId>(&target))
            return *value == *room;
        if (const auto* value = std::get_if<core::RoomFeatureRef>(&target))
            return value->room == *room;
        return false;
    }
    if (const auto* character = std::get_if<core::CharacterId>(&instance)) {
        const auto* value = std::get_if<core::CharacterId>(&target);
        return value != nullptr && *value == *character;
    }
    const auto* interactable = std::get_if<core::InteractableInstanceId>(&instance);
    if (interactable == nullptr)
        return false;
    if (const auto* value = std::get_if<core::InteractableInstanceId>(&target))
        return *value == *interactable;
    if (const auto* value = std::get_if<core::InteractableFeatureRef>(&target))
        return value->interactable == *interactable;
    return false;
}

template<class Id>
bool instance_is(const core::GameplayInstanceRef& instance, const Id& id) noexcept
{
    const auto* value = std::get_if<Id>(&instance);
    return value != nullptr && *value == id;
}

bool interaction_subject_references(const core::compiled::InteractionSubject& subject,
                                    const core::GameplayInstanceRef& instance) noexcept
{
    return std::visit(
        [&](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::compiled::CharacterInteractionSubject>)
                return instance_is(instance, value.character);
            else if constexpr (std::is_same_v<T, core::compiled::InteractableInteractionSubject>)
                return instance_is(instance, value.interactable);
            else if constexpr (std::is_same_v<T, core::compiled::FeatureInteractionSubject>)
                return std::visit(
                    [&](const auto& feature) {
                        using F = std::decay_t<decltype(feature)>;
                        if constexpr (std::is_same_v<F, core::RoomFeatureRef>)
                            return instance_is(instance, feature.room);
                        else
                            return instance_is(instance, feature.interactable);
                    },
                    value.feature);
            else
                return false;
        },
        subject);
}

bool presentation_owner_references(const core::PresentationOwner& owner,
                                   const core::RoomId& room) noexcept
{
    return std::visit(
        [&](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::CurrentRoomPresentationOwner> ||
                          std::is_same_v<T, core::RoomPresentationOwner>)
                return value.room == room;
            else
                return false;
        },
        owner);
}

bool return_destination_references(const core::ReturnDestination& destination,
                                   const core::RoomId& room) noexcept
{
    const auto* resume = std::get_if<core::ResumeRoomDestination>(&destination);
    return resume != nullptr && resume->room == room;
}

bool flow_frame_references(const core::FlowFrame& frame,
                           const core::GameplayInstanceRef& instance) noexcept
{
    return std::visit(
        [&](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::InteractionFrame>) {
                if (const auto* room = std::get_if<core::RoomId>(&instance);
                    room != nullptr && value.invocation.room == *room)
                    return true;
                if (std::any_of(value.invocation.bindings.begin(), value.invocation.bindings.end(),
                                [&](const auto& binding) {
                                    return interaction_subject_references(binding.subject,
                                                                          instance);
                                }))
                    return true;
            } else if constexpr (std::is_same_v<T, core::RoomTransitionFrame>) {
                if (const auto* room = std::get_if<core::RoomId>(&instance)) {
                    if (value.target_room == *room || value.source_room == *room ||
                        (value.selected_exit && value.selected_exit->room == *room))
                        return true;
                }
            }
            if (const auto* room = std::get_if<core::RoomId>(&instance))
                return return_destination_references(value.destination, *room);
            return false;
        },
        frame);
}

void upsert_exit_override(std::vector<core::RuntimeRoomExitTargetOverride>& values,
                          core::RuntimeRoomExitTargetOverride edit)
{
    const auto found = std::find_if(values.begin(), values.end(),
                                    [&](const auto& value) { return value.exit == edit.exit; });
    if (found == values.end())
        values.push_back(std::move(edit));
    else
        found->target = std::move(edit.target);
}

std::optional<core::InteractableInstanceId>
inventory_interactable_owner(const core::compiled::InventoryRef& inventory) noexcept
{
    return std::visit(
        [](const auto& owner) -> std::optional<core::InteractableInstanceId> {
            using T = std::decay_t<decltype(owner)>;
            if constexpr (std::is_same_v<T, core::compiled::InteractableInventoryOwner>)
                return owner.interactable;
            else if constexpr (std::is_same_v<T, core::InteractableFeatureRef>)
                return owner.interactable;
            else
                return std::nullopt;
        },
        inventory.owner);
}

std::vector<core::RuntimeRoomExitTargetOverride>
effective_source_exit_overrides(const core::RuntimeRoomConfiguration& record)
{
    std::vector<core::RuntimeRoomExitTargetOverride> result =
        record.structural_override_source ? record.structural_override_exit_target_overrides
                                          : record.birth_exit_target_overrides;
    for (const auto& edit : record.exit_target_overrides)
        upsert_exit_override(result, edit);
    return result;
}

struct ResolvedRoomRequest {
    core::compiled::RoomDefinition configuration;
    core::RuntimeConfigurationSource source;
    core::RuntimeInstanceProvenance provenance;
    std::vector<core::RuntimeRoomExitTargetOverride> source_exit_overrides;
};

core::Result<ResolvedRoomRequest, core::Diagnostics>
resolve_room_request(const core::CompiledProject& project, const core::SessionState& state,
                     const RuntimeWorld& world, const RuntimeInstanceConfigurationRequest& request)
{
    std::optional<ResolvedRoomRequest> resolved;
    std::visit(
        [&](const auto& source) {
            using T = std::decay_t<decltype(source)>;
            if constexpr (std::is_same_v<T, ArchetypeInstanceConfiguration>) {
                const auto* archetype = project.find_archetype(source.archetype);
                const auto* definition =
                    archetype != nullptr &&
                            archetype->kind == core::compiled::GameplayInstanceKind::Room
                        ? std::get_if<core::compiled::RoomDefinition>(&archetype->configuration)
                        : nullptr;
                if (definition != nullptr)
                    resolved =
                        ResolvedRoomRequest{*definition,
                                            core::ArchetypeConfigurationSource{source.archetype},
                                            core::RuntimeInstanceProvenance{
                                                core::RuntimeInstanceProvenanceKind::Archetype,
                                                source.archetype, std::nullopt},
                                            {}};
            } else {
                const auto* id = std::get_if<core::RoomId>(&source.instance);
                if (id == nullptr)
                    return;
                if constexpr (std::is_same_v<T, CompiledInstanceConfiguration>) {
                    const auto* definition = project.find_room(*id);
                    if (definition != nullptr)
                        resolved = ResolvedRoomRequest{
                            *definition,
                            core::CompiledRoomConfigurationSource{*id},
                            core::RuntimeInstanceProvenance{
                                core::RuntimeInstanceProvenanceKind::CompiledDefinition,
                                std::nullopt, source.instance},
                            {}};
                } else {
                    const auto* definition = world.resolved_configuration(*id);
                    const auto* record = find_record(state.runtime_rooms(), *id);
                    if (definition != nullptr && record != nullptr)
                        resolved = ResolvedRoomRequest{
                            *definition,
                            record->structural_override_source.value_or(record->birth_source),
                            core::RuntimeInstanceProvenance{
                                core::RuntimeInstanceProvenanceKind::Clone, std::nullopt,
                                source.instance},
                            effective_source_exit_overrides(*record)};
                }
            }
        },
        request);
    return resolved
               ? core::Result<ResolvedRoomRequest, core::Diagnostics>::success(std::move(*resolved))
               : core::Result<ResolvedRoomRequest, core::Diagnostics>::failure(world_error(
                     "runtime.invalid_instance_configuration_source",
                     "Room configuration source does not resolve to compiled Room vocabulary"));
}

struct ResolvedCharacterRequest {
    core::compiled::CharacterDefinition configuration;
    core::RuntimeConfigurationSource source;
    core::RuntimeInstanceProvenance provenance;
};

core::Result<ResolvedCharacterRequest, core::Diagnostics>
resolve_character_request(const core::CompiledProject& project, const core::SessionState& state,
                          const RuntimeWorld& world,
                          const RuntimeInstanceConfigurationRequest& request)
{
    std::optional<ResolvedCharacterRequest> resolved;
    std::visit(
        [&](const auto& source) {
            using T = std::decay_t<decltype(source)>;
            if constexpr (std::is_same_v<T, ArchetypeInstanceConfiguration>) {
                const auto* archetype = project.find_archetype(source.archetype);
                const auto* definition =
                    archetype != nullptr &&
                            archetype->kind == core::compiled::GameplayInstanceKind::Character
                        ? std::get_if<core::compiled::CharacterDefinition>(
                              &archetype->configuration)
                        : nullptr;
                if (definition != nullptr)
                    resolved = ResolvedCharacterRequest{
                        *definition, core::ArchetypeConfigurationSource{source.archetype},
                        core::RuntimeInstanceProvenance{
                            core::RuntimeInstanceProvenanceKind::Archetype, source.archetype,
                            std::nullopt}};
            } else {
                const auto* id = std::get_if<core::CharacterId>(&source.instance);
                if (id == nullptr)
                    return;
                if constexpr (std::is_same_v<T, CompiledInstanceConfiguration>) {
                    const auto* definition = project.find_character(*id);
                    if (definition != nullptr)
                        resolved = ResolvedCharacterRequest{
                            *definition, core::CompiledCharacterConfigurationSource{*id},
                            core::RuntimeInstanceProvenance{
                                core::RuntimeInstanceProvenanceKind::CompiledDefinition,
                                std::nullopt, source.instance}};
                } else {
                    const auto* definition = world.resolved_configuration(*id);
                    const auto* record = find_record(state.runtime_characters(), *id);
                    if (definition != nullptr && record != nullptr)
                        resolved = ResolvedCharacterRequest{
                            *definition,
                            record->structural_override_source.value_or(record->birth_source),
                            core::RuntimeInstanceProvenance{
                                core::RuntimeInstanceProvenanceKind::Clone, std::nullopt,
                                source.instance}};
                }
            }
        },
        request);
    return resolved ? core::Result<ResolvedCharacterRequest, core::Diagnostics>::success(
                          std::move(*resolved))
                    : core::Result<ResolvedCharacterRequest, core::Diagnostics>::failure(
                          world_error("runtime.invalid_instance_configuration_source",
                                      "Character configuration source does not resolve to compiled "
                                      "Character vocabulary"));
}

struct ResolvedInteractableRequest {
    core::compiled::InteractableDefinition configuration;
    core::RuntimeConfigurationSource source;
    core::RuntimeInstanceProvenance provenance;
};

core::Result<ResolvedInteractableRequest, core::Diagnostics>
resolve_interactable_request(const core::CompiledProject& project, const core::SessionState& state,
                             const RuntimeWorld& world,
                             const RuntimeInstanceConfigurationRequest& request)
{
    std::optional<ResolvedInteractableRequest> resolved;
    std::visit(
        [&](const auto& source) {
            using T = std::decay_t<decltype(source)>;
            if constexpr (std::is_same_v<T, ArchetypeInstanceConfiguration>) {
                const auto* archetype = project.find_archetype(source.archetype);
                const auto* definition =
                    archetype != nullptr &&
                            archetype->kind == core::compiled::GameplayInstanceKind::Interactable
                        ? std::get_if<core::compiled::InteractableDefinition>(
                              &archetype->configuration)
                        : nullptr;
                if (definition != nullptr)
                    resolved = ResolvedInteractableRequest{
                        *definition, core::ArchetypeConfigurationSource{source.archetype},
                        core::RuntimeInstanceProvenance{
                            core::RuntimeInstanceProvenanceKind::Archetype, source.archetype,
                            std::nullopt}};
            } else {
                const auto* id = std::get_if<core::InteractableInstanceId>(&source.instance);
                if (id == nullptr)
                    return;
                if constexpr (std::is_same_v<T, CompiledInstanceConfiguration>) {
                    const auto* declaration = project.find_interactable_instance(*id);
                    const auto* definition =
                        declaration != nullptr
                            ? project.find_interactable_definition(declaration->definition)
                            : nullptr;
                    if (definition != nullptr && declaration != nullptr)
                        resolved = ResolvedInteractableRequest{
                            *definition,
                            core::CompiledInteractableConfigurationSource{declaration->definition},
                            core::RuntimeInstanceProvenance{
                                core::RuntimeInstanceProvenanceKind::CompiledDefinition,
                                std::nullopt, source.instance}};
                } else {
                    const auto* definition = world.resolved_configuration(*id);
                    const auto* record = find_record(state.runtime_interactables(), *id);
                    if (definition != nullptr && record != nullptr)
                        resolved = ResolvedInteractableRequest{
                            *definition,
                            record->structural_override_source.value_or(record->birth_source),
                            core::RuntimeInstanceProvenance{
                                core::RuntimeInstanceProvenanceKind::Clone, std::nullopt,
                                source.instance}};
                }
            }
        },
        request);
    return resolved ? core::Result<ResolvedInteractableRequest, core::Diagnostics>::success(
                          std::move(*resolved))
                    : core::Result<ResolvedInteractableRequest, core::Diagnostics>::failure(
                          world_error("runtime.invalid_instance_configuration_source",
                                      "Interactable configuration source does not resolve to "
                                      "compiled Interactable vocabulary"));
}

} // namespace

const core::compiled::RoomDefinition*
RuntimeWorld::resolved_configuration(const core::RoomId& id) const noexcept
{
    const auto* record = find_record(m_state.m_runtime_rooms, id);
    return record != nullptr ? &record->effective_configuration() : nullptr;
}

const core::compiled::CharacterDefinition*
RuntimeWorld::resolved_configuration(const core::CharacterId& id) const noexcept
{
    const auto* record = find_record(m_state.m_runtime_characters, id);
    return record != nullptr ? &record->effective_configuration() : nullptr;
}

const core::compiled::InteractableDefinition*
RuntimeWorld::resolved_configuration(const core::InteractableInstanceId& id) const noexcept
{
    const auto* record = find_record(m_state.m_runtime_interactables, id);
    return record != nullptr ? &record->effective_configuration() : nullptr;
}

const core::RuntimeInstanceProvenance*
RuntimeWorld::provenance(const core::GameplayInstanceRef& instance) const noexcept
{
    return std::visit(
        [&](const auto& id) -> const core::RuntimeInstanceProvenance* {
            using T = std::decay_t<decltype(id)>;
            if constexpr (std::is_same_v<T, core::RoomId>) {
                const auto* record = find_record(m_state.m_runtime_rooms, id);
                return record != nullptr ? &record->provenance : nullptr;
            } else if constexpr (std::is_same_v<T, core::CharacterId>) {
                const auto* record = find_record(m_state.m_runtime_characters, id);
                return record != nullptr ? &record->provenance : nullptr;
            } else {
                const auto* record = find_record(m_state.m_runtime_interactables, id);
                return record != nullptr ? &record->provenance : nullptr;
            }
        },
        instance);
}

bool RuntimeWorld::runtime_created(const core::GameplayInstanceRef& instance) const noexcept
{
    return std::visit(
        [&](const auto& id) {
            using T = std::decay_t<decltype(id)>;
            if constexpr (std::is_same_v<T, core::RoomId>) {
                const auto* record = find_record(m_state.m_runtime_rooms, id);
                return record != nullptr && !record->declared;
            } else if constexpr (std::is_same_v<T, core::CharacterId>) {
                const auto* record = find_record(m_state.m_runtime_characters, id);
                return record != nullptr && !record->declared;
            } else {
                const auto* record = find_record(m_state.m_runtime_interactables, id);
                return record != nullptr && !record->declared;
            }
        },
        instance);
}

// A reusable configuration may share a continuous Stage definition, but
// cannot claim a slot already owned by another live Room.
static bool conflicts_with_live_stage_claims(const core::CompiledProject& project,
                                             const core::SessionState& state,
                                             const core::compiled::RoomDefinition& configuration,
                                             const std::optional<core::RoomId>& replacing)
{
    const auto* spatial = project.spatial();
    if (!spatial || !configuration.spatial_configuration)
        return false;
    for (const auto& mount : configuration.spatial_configuration->mounts) {
        const auto stage = spatial->stages.find(mount.stage);
        if (stage == spatial->stages.end() ||
            stage->second.continuity != core::StageContinuity::Continuous)
            continue;
        for (const auto& record : state.runtime_rooms()) {
            if (replacing && record.id == *replacing)
                continue;
            const auto* other = core::find_configured_continuous_mount(
                *spatial,
                core::room_configuration_mounts(*spatial, record.id,
                                                &record.effective_configuration()),
                mount.stage);
            if (other && std::ranges::any_of(mount.slot_claims, [&](const auto& claim) {
                    return std::ranges::any_of(other->slot_claims, [&](const auto& candidate) {
                        return claim.node == candidate.node;
                    });
                }))
                return true;
        }
    }
    return false;
}

core::Result<core::RoomId, core::Diagnostics>
RuntimeWorld::create_room(RuntimeInstanceConfigurationRequest source)
{
    auto resolved = resolve_room_request(m_project, m_state, *this, source);
    auto* request = resolved.value_if();
    if (request == nullptr)
        return core::Result<core::RoomId, core::Diagnostics>::failure(resolved.error());
    if (conflicts_with_live_stage_claims(m_project, m_state, request->configuration, std::nullopt))
        return core::Result<core::RoomId, core::Diagnostics>::failure(
            world_error("spatial.conflicting_slot_claim",
                        "Room creation would duplicate a continuous Stage slot claim"));
    auto property_requirements =
        validate_room_property_requirements(m_project, request->configuration);
    if (!property_requirements)
        return core::Result<core::RoomId, core::Diagnostics>::failure(
            property_requirements.error());

    for (;;) {
        const auto ordinal = m_state.m_next_runtime_instance_id;
        if (ordinal == std::numeric_limits<std::uint64_t>::max())
            return core::Result<core::RoomId, core::Diagnostics>::failure(
                world_error("runtime.instance_identity_exhausted",
                            "Runtime Gameplay Instance identity allocator is exhausted"));
        auto candidate = core::RoomId::create("runtime-room-" + std::to_string(ordinal));
        const auto* id = candidate.value_if();
        if (id == nullptr)
            return core::Result<core::RoomId, core::Diagnostics>::failure(candidate.error());
        if (resolved_configuration(*id) != nullptr) {
            ++m_state.m_next_runtime_instance_id;
            continue;
        }
        auto birth = request->configuration;
        replace_definition_identity(birth, *id);
        m_state.m_runtime_rooms.push_back(
            core::RuntimeRoomConfiguration{*id,
                                           false,
                                           request->source,
                                           std::nullopt,
                                           request->provenance,
                                           std::move(birth),
                                           std::nullopt,
                                           request->source_exit_overrides,
                                           {},
                                           {}});
        ++m_state.m_next_runtime_instance_id;
        return core::Result<core::RoomId, core::Diagnostics>::success(*id);
    }
}

core::Result<core::CharacterId, core::Diagnostics>
RuntimeWorld::create_character(RuntimeInstanceConfigurationRequest source,
                               core::CharacterWorldLocation location, bool enabled, bool visible)
{
    if (const auto* room = std::get_if<core::compiled::RoomLocation>(&location);
        room != nullptr && resolved_configuration(room->room) == nullptr)
        return core::Result<core::CharacterId, core::Diagnostics>::failure(world_error(
            "runtime.invalid_character_location", "Character Room Location is unresolved"));

    auto resolved = resolve_character_request(m_project, m_state, *this, source);
    auto* request = resolved.value_if();
    if (request == nullptr)
        return core::Result<core::CharacterId, core::Diagnostics>::failure(resolved.error());
    auto property_requirements =
        validate_character_property_requirements(m_project, request->configuration);
    if (!property_requirements)
        return core::Result<core::CharacterId, core::Diagnostics>::failure(
            property_requirements.error());

    for (;;) {
        const auto ordinal = m_state.m_next_runtime_instance_id;
        if (ordinal == std::numeric_limits<std::uint64_t>::max())
            return core::Result<core::CharacterId, core::Diagnostics>::failure(
                world_error("runtime.instance_identity_exhausted",
                            "Runtime Gameplay Instance identity allocator is exhausted"));
        auto candidate = core::CharacterId::create("runtime-character-" + std::to_string(ordinal));
        const auto* id = candidate.value_if();
        if (id == nullptr)
            return core::Result<core::CharacterId, core::Diagnostics>::failure(candidate.error());
        if (resolved_configuration(*id) != nullptr) {
            ++m_state.m_next_runtime_instance_id;
            continue;
        }
        auto birth = request->configuration;
        replace_definition_identity(birth, *id);
        birth.initial_world_state = {location, enabled, visible};
        m_state.m_runtime_characters.push_back(core::RuntimeCharacterConfiguration{
            *id, false, request->source, std::nullopt, request->provenance, birth, std::nullopt});
        m_state.m_character_world.push_back(
            core::CharacterWorldState{*id, std::move(location), enabled, visible});
        ++m_state.m_next_runtime_instance_id;
        return core::Result<core::CharacterId, core::Diagnostics>::success(*id);
    }
}

core::Result<void, core::Diagnostics> RuntimeWorld::validate_room_configuration_change(
    const core::RoomId& id, const core::compiled::RoomDefinition& configuration) const
{
    if (conflicts_with_live_stage_claims(m_project, m_state, configuration, id))
        return core::Result<void, core::Diagnostics>::failure(
            world_error("spatial.conflicting_slot_claim",
                        "Room replacement would duplicate a continuous Stage slot claim"));
    auto property_state = validate_configuration_property_overrides(
        m_project, m_state.m_property_overrides, core::PropertyOwnerRef{id}, configuration.identity,
        configuration.properties);
    if (!property_state)
        return property_state;
    for (const auto& feature : configuration.features) {
        const core::PropertyOwnerRef owner{core::RoomFeatureRef{id, feature.identity.id}};
        property_state = validate_configuration_property_overrides(
            m_project, m_state.m_property_overrides, owner, feature.identity, feature.properties);
        if (!property_state)
            return property_state;
    }

    for (const auto& frame : m_state.m_flow_stack) {
        const auto* transition = std::get_if<core::RoomTransitionFrame>(&frame);
        if (transition != nullptr &&
            (transition->target_room == id || transition->source_room == id))
            return core::Result<void, core::Diagnostics>::failure(world_error(
                "runtime.lifecycle_critical_structural_edit",
                "Room configuration cannot change while an active Room transition references it"));
        const auto* interaction = std::get_if<core::InteractionFrame>(&frame);
        if (interaction == nullptr)
            continue;
        for (const auto& binding : interaction->invocation.bindings) {
            const auto* feature_subject =
                std::get_if<core::compiled::FeatureInteractionSubject>(&binding.subject);
            if (feature_subject == nullptr)
                continue;
            const auto* feature = std::get_if<core::RoomFeatureRef>(&feature_subject->feature);
            if (feature != nullptr && feature->room == id &&
                std::none_of(
                    configuration.features.begin(), configuration.features.end(),
                    [&](const auto& value) { return value.identity.id == feature->feature_id; }))
                return core::Result<void, core::Diagnostics>::failure(world_error(
                    "runtime.invalid_structural_edit",
                    "Room configuration change would invalidate an active Feature subject"));
        }
    }
    for (const auto& state : m_state.m_interactables) {
        const auto* inventory = std::get_if<core::compiled::InventoryLocation>(&state.location);
        const auto* owner = inventory == nullptr
                                ? nullptr
                                : std::get_if<core::RoomFeatureRef>(&inventory->inventory.owner);
        if (owner == nullptr || owner->room != id)
            continue;
        const auto feature =
            std::find_if(configuration.features.begin(), configuration.features.end(),
                         [&](const auto& value) { return value.identity.id == owner->feature_id; });
        if (feature == configuration.features.end() ||
            !has_inventory_id(feature->inventories, inventory->inventory.inventory_id))
            return core::Result<void, core::Diagnostics>::failure(world_error(
                "runtime.invalid_structural_edit",
                "Room configuration change would invalidate a live Feature Inventory membership"));
    }
    for (const auto& property : m_state.m_property_overrides) {
        const auto* feature = std::get_if<core::RoomFeatureRef>(&property.target());
        if (feature != nullptr && feature->room == id &&
            std::none_of(
                configuration.features.begin(), configuration.features.end(),
                [&](const auto& value) { return value.identity.id == feature->feature_id; }))
            return core::Result<void, core::Diagnostics>::failure(world_error(
                "runtime.invalid_structural_edit",
                "Room configuration change would invalidate a live Feature Property override"));
    }
    for (const auto& actor : m_state.actors()) {
        const auto* key = std::get_if<core::RoomCastActorKey>(&actor.key);
        if (key == nullptr || key->room != id)
            continue;
        const auto cast = std::find_if(configuration.cast.begin(), configuration.cast.end(),
                                       [&](const auto& value) { return value.id == key->entry; });
        if (cast == configuration.cast.end() || cast->character != actor.character)
            return core::Result<void, core::Diagnostics>::failure(world_error(
                "runtime.invalid_structural_edit",
                "Room configuration change would invalidate live cast presentation state"));
    }
    for (const auto& prop : m_state.presentation_props()) {
        if (!prop.placement || prop.placement->room != id)
            continue;
        if (std::none_of(
                configuration.placements.begin(), configuration.placements.end(),
                [&](const auto& value) { return value.id == prop.placement->placement_id; }))
            return core::Result<void, core::Diagnostics>::failure(world_error(
                "runtime.invalid_structural_edit",
                "Room configuration change would invalidate live presentation placement state"));
    }
    for (const auto& layout : m_state.m_mounted_layouts) {
        if (const auto* key = std::get_if<core::RoomOverlayLayoutMountKey>(&layout.key);
            key != nullptr && key->room == id) {
            const auto overlay =
                std::find_if(configuration.overlays.begin(), configuration.overlays.end(),
                             [&](const auto& value) { return value.id == key->overlay; });
            if (overlay == configuration.overlays.end() || overlay->layout != layout.layout)
                return core::Result<void, core::Diagnostics>::failure(world_error(
                    "runtime.invalid_structural_edit",
                    "Room configuration change would invalidate live overlay presentation state"));
        } else if (const auto* key = std::get_if<core::RoomPlacementLayoutMountKey>(&layout.key);
                   key != nullptr && key->room == id) {
            const auto placement =
                std::find_if(configuration.placements.begin(), configuration.placements.end(),
                             [&](const auto& value) { return value.id == key->placement; });
            if (placement == configuration.placements.end() || !placement->presentation.layout ||
                *placement->presentation.layout != layout.layout)
                return core::Result<void, core::Diagnostics>::failure(world_error(
                    "runtime.invalid_structural_edit",
                    "Room configuration change would invalidate live placement Layout state"));
        }
    }
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> RuntimeWorld::validate_character_configuration_change(
    const core::CharacterId& id, const core::compiled::CharacterDefinition& configuration) const
{
    auto property_state = validate_configuration_property_overrides(
        m_project, m_state.m_property_overrides, core::PropertyOwnerRef{id}, configuration.identity,
        configuration.properties);
    if (!property_state)
        return property_state;

    for (const auto& state : m_state.m_interactables) {
        const auto* inventory = std::get_if<core::compiled::InventoryLocation>(&state.location);
        if (inventory == nullptr)
            continue;
        const auto* owner =
            std::get_if<core::compiled::CharacterInventoryOwner>(&inventory->inventory.owner);
        if (owner != nullptr && owner->character == id &&
            !has_inventory_id(configuration.inventories, inventory->inventory.inventory_id))
            return core::Result<void, core::Diagnostics>::failure(world_error(
                "runtime.invalid_structural_edit",
                "Character configuration change would invalidate a live Inventory membership"));
    }
    for (const auto& actor : m_state.actors()) {
        if (actor.character != id)
            continue;
        const auto profile =
            std::find_if(configuration.profiles.begin(), configuration.profiles.end(),
                         [&](const auto& value) { return value.id == actor.profile; });
        const bool pose = profile != configuration.profiles.end() &&
                          std::any_of(profile->poses.begin(), profile->poses.end(),
                                      [&](const auto& value) { return value.id == actor.pose; });
        const auto expression =
            std::find_if(configuration.expressions.begin(), configuration.expressions.end(),
                         [&](const auto& value) { return value.id == actor.expression; });
        const bool appearance =
            !actor.appearance ||
            std::any_of(configuration.appearances.begin(), configuration.appearances.end(),
                        [&](const auto& value) { return value.id == *actor.appearance; });
        const bool idle =
            !actor.idle || std::any_of(configuration.idles.begin(), configuration.idles.end(),
                                       [&](const auto& value) { return value.id == *actor.idle; });
        if (!pose || expression == configuration.expressions.end() || !appearance || !idle)
            return core::Result<void, core::Diagnostics>::failure(world_error(
                "runtime.invalid_structural_edit",
                "Character configuration change would invalidate live actor presentation state"));
    }
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> RuntimeWorld::validate_interactable_configuration_change(
    const core::InteractableInstanceId& id,
    const core::compiled::InteractableDefinition& configuration) const
{
    const auto* record = find_record(m_state.m_runtime_interactables, id);
    const auto origin = record != nullptr ? interactable_origin_definition(*record) : std::nullopt;
    const auto* origin_definition =
        origin ? m_project.find_interactable_definition(*origin) : nullptr;
    if (origin_definition != nullptr &&
        (configuration.stackable != origin_definition->stackable ||
         configuration.stack_limit != origin_definition->stack_limit))
        return core::Result<void, core::Diagnostics>::failure(world_error(
            "runtime.invalid_structural_edit", "Interactable structural replacement cannot change "
                                               "intrinsic stackability or Stack limit"));
    if (configuration.stackable &&
        (!configuration.features.empty() || !configuration.inventories.empty()))
        return core::Result<void, core::Diagnostics>::failure(world_error(
            "runtime.invalid_structural_edit", "Stackable Interactable configuration cannot own "
                                               "identity-bearing Features or Inventories"));

    auto property_state = validate_configuration_property_overrides(
        m_project, m_state.m_property_overrides, core::PropertyOwnerRef{id}, configuration.identity,
        configuration.properties);
    if (!property_state)
        return property_state;
    for (const auto& feature : configuration.features) {
        const core::PropertyOwnerRef owner{core::InteractableFeatureRef{id, feature.identity.id}};
        property_state = validate_configuration_property_overrides(
            m_project, m_state.m_property_overrides, owner, feature.identity, feature.properties);
        if (!property_state)
            return property_state;
    }

    for (const auto& frame : m_state.m_flow_stack) {
        const auto* interaction = std::get_if<core::InteractionFrame>(&frame);
        if (interaction == nullptr)
            continue;
        for (const auto& binding : interaction->invocation.bindings) {
            const auto* feature_subject =
                std::get_if<core::compiled::FeatureInteractionSubject>(&binding.subject);
            if (feature_subject == nullptr)
                continue;
            const auto* feature =
                std::get_if<core::InteractableFeatureRef>(&feature_subject->feature);
            if (feature != nullptr && feature->interactable == id &&
                std::none_of(
                    configuration.features.begin(), configuration.features.end(),
                    [&](const auto& value) { return value.identity.id == feature->feature_id; }))
                return core::Result<void, core::Diagnostics>::failure(world_error(
                    "runtime.invalid_structural_edit", "Interactable configuration change would "
                                                       "invalidate an active Feature subject"));
        }
    }
    for (const auto& state : m_state.m_interactables) {
        const auto* inventory = std::get_if<core::compiled::InventoryLocation>(&state.location);
        if (inventory == nullptr)
            continue;
        bool owned = false;
        bool valid = true;
        std::visit(
            [&](const auto& owner) {
                using T = std::decay_t<decltype(owner)>;
                if constexpr (std::is_same_v<T, core::compiled::InteractableInventoryOwner>) {
                    if (owner.interactable == id) {
                        owned = true;
                        valid = has_inventory_id(configuration.inventories,
                                                 inventory->inventory.inventory_id);
                    }
                } else if constexpr (std::is_same_v<T, core::InteractableFeatureRef>) {
                    if (owner.interactable == id) {
                        owned = true;
                        const auto feature =
                            std::find_if(configuration.features.begin(),
                                         configuration.features.end(), [&](const auto& value) {
                                             return value.identity.id == owner.feature_id;
                                         });
                        valid = feature != configuration.features.end() &&
                                has_inventory_id(feature->inventories,
                                                 inventory->inventory.inventory_id);
                    }
                }
            },
            inventory->inventory.owner);
        if (owned && !valid)
            return core::Result<void, core::Diagnostics>::failure(world_error(
                "runtime.invalid_structural_edit",
                "Interactable configuration change would invalidate a live Inventory membership"));
    }
    for (const auto& property : m_state.m_property_overrides) {
        const auto* feature = std::get_if<core::InteractableFeatureRef>(&property.target());
        if (feature == nullptr || feature->interactable != id)
            continue;
        if (std::none_of(
                configuration.features.begin(), configuration.features.end(),
                [&](const auto& value) { return value.identity.id == feature->feature_id; }))
            return core::Result<void, core::Diagnostics>::failure(world_error(
                "runtime.invalid_structural_edit", "Interactable configuration change would "
                                                   "invalidate a live Feature Property override"));
    }
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeWorld::replace_structural_configuration(const core::RoomId& id,
                                               RuntimeInstanceConfigurationRequest source)
{
    auto* target = find_record(m_state.m_runtime_rooms, id);
    if (target == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            world_error("runtime.unknown_room", "Room Gameplay Instance is not live"));
    auto resolved = resolve_room_request(m_project, m_state, *this, source);
    const auto* request = resolved.value_if();
    if (request == nullptr)
        return core::Result<void, core::Diagnostics>::failure(resolved.error());

    auto configuration = request->configuration;
    replace_definition_identity(configuration, id);
    for (const auto& edit : target->exit_target_overrides) {
        const auto found = std::find_if(configuration.exits.begin(), configuration.exits.end(),
                                        [&](const auto& exit) { return exit.id == edit.exit; });
        if (found == configuration.exits.end() || resolved_configuration(edit.target) == nullptr)
            return core::Result<void, core::Diagnostics>::failure(world_error(
                "runtime.invalid_structural_edit",
                "Existing Room structural edit is incompatible with replacement configuration"));
        found->target = edit.target;
    }
    for (const auto& state : m_state.m_interactables) {
        const auto* inventory = std::get_if<core::compiled::InventoryLocation>(&state.location);
        const auto* owner = inventory == nullptr
                                ? nullptr
                                : std::get_if<core::RoomFeatureRef>(&inventory->inventory.owner);
        if (owner == nullptr || owner->room != id)
            continue;
        const auto feature =
            std::find_if(configuration.features.begin(), configuration.features.end(),
                         [&](const auto& value) { return value.identity.id == owner->feature_id; });
        if (feature == configuration.features.end() ||
            !has_inventory_id(feature->inventories, inventory->inventory.inventory_id))
            return core::Result<void, core::Diagnostics>::failure(world_error(
                "runtime.invalid_structural_edit",
                "Room replacement would invalidate a live Feature Inventory membership"));
    }
    for (const auto& property : m_state.m_property_overrides) {
        const auto* feature = std::get_if<core::RoomFeatureRef>(&property.target());
        if (feature != nullptr && feature->room == id &&
            std::none_of(
                configuration.features.begin(), configuration.features.end(),
                [&](const auto& value) { return value.identity.id == feature->feature_id; }))
            return core::Result<void, core::Diagnostics>::failure(
                world_error("runtime.invalid_structural_edit",
                            "Room replacement would invalidate a live Feature Property override"));
    }
    for (const auto& actor : m_state.actors()) {
        const auto* key = std::get_if<core::RoomCastActorKey>(&actor.key);
        if (key == nullptr || key->room != id)
            continue;
        const auto cast = std::find_if(configuration.cast.begin(), configuration.cast.end(),
                                       [&](const auto& value) { return value.id == key->entry; });
        if (cast == configuration.cast.end() || cast->character != actor.character)
            return core::Result<void, core::Diagnostics>::failure(
                world_error("runtime.invalid_structural_edit",
                            "Room replacement would invalidate live cast presentation state"));
    }
    for (const auto& prop : m_state.presentation_props()) {
        if (!prop.placement || prop.placement->room != id)
            continue;
        if (std::none_of(
                configuration.placements.begin(), configuration.placements.end(),
                [&](const auto& value) { return value.id == prop.placement->placement_id; }))
            return core::Result<void, core::Diagnostics>::failure(
                world_error("runtime.invalid_structural_edit",
                            "Room replacement would invalidate live presentation placement state"));
    }
    for (const auto& layout : m_state.m_mounted_layouts) {
        if (const auto* key = std::get_if<core::RoomOverlayLayoutMountKey>(&layout.key);
            key != nullptr && key->room == id) {
            const auto overlay =
                std::find_if(configuration.overlays.begin(), configuration.overlays.end(),
                             [&](const auto& value) { return value.id == key->overlay; });
            if (overlay == configuration.overlays.end() || overlay->layout != layout.layout)
                return core::Result<void, core::Diagnostics>::failure(world_error(
                    "runtime.invalid_structural_edit",
                    "Room replacement would invalidate live overlay presentation state"));
        } else if (const auto* key = std::get_if<core::RoomPlacementLayoutMountKey>(&layout.key);
                   key != nullptr && key->room == id) {
            const auto placement =
                std::find_if(configuration.placements.begin(), configuration.placements.end(),
                             [&](const auto& value) { return value.id == key->placement; });
            if (placement == configuration.placements.end() || !placement->presentation.layout ||
                *placement->presentation.layout != layout.layout)
                return core::Result<void, core::Diagnostics>::failure(
                    world_error("runtime.invalid_structural_edit",
                                "Room replacement would invalidate live placement Layout state"));
        }
    }

    auto valid = validate_room_configuration_change(id, configuration);
    if (!valid)
        return valid;
    target->structural_override_source = request->source;
    target->structural_override = std::move(configuration);
    target->structural_override_exit_target_overrides = request->source_exit_overrides;
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeWorld::replace_structural_configuration(const core::CharacterId& id,
                                               RuntimeInstanceConfigurationRequest source)
{
    auto* target = find_record(m_state.m_runtime_characters, id);
    if (target == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            world_error("runtime.unknown_character", "Character Gameplay Instance is not live"));
    auto resolved = resolve_character_request(m_project, m_state, *this, source);
    const auto* request = resolved.value_if();
    if (request == nullptr)
        return core::Result<void, core::Diagnostics>::failure(resolved.error());

    auto configuration = request->configuration;
    for (const auto& state : m_state.m_interactables) {
        const auto* inventory = std::get_if<core::compiled::InventoryLocation>(&state.location);
        if (inventory == nullptr)
            continue;
        const auto* owner =
            std::get_if<core::compiled::CharacterInventoryOwner>(&inventory->inventory.owner);
        if (owner != nullptr && owner->character == id &&
            !has_inventory_id(configuration.inventories, inventory->inventory.inventory_id))
            return core::Result<void, core::Diagnostics>::failure(
                world_error("runtime.invalid_structural_edit",
                            "Character replacement would invalidate a live Inventory membership"));
    }
    for (const auto& actor : m_state.actors()) {
        if (actor.character != id)
            continue;
        const auto profile =
            std::find_if(configuration.profiles.begin(), configuration.profiles.end(),
                         [&](const auto& value) { return value.id == actor.profile; });
        const bool pose = profile != configuration.profiles.end() &&
                          std::any_of(profile->poses.begin(), profile->poses.end(),
                                      [&](const auto& value) { return value.id == actor.pose; });
        const auto expression =
            std::find_if(configuration.expressions.begin(), configuration.expressions.end(),
                         [&](const auto& value) { return value.id == actor.expression; });
        const bool appearance =
            !actor.appearance ||
            std::any_of(configuration.appearances.begin(), configuration.appearances.end(),
                        [&](const auto& value) { return value.id == *actor.appearance; });
        const bool idle =
            !actor.idle || std::any_of(configuration.idles.begin(), configuration.idles.end(),
                                       [&](const auto& value) { return value.id == *actor.idle; });
        if (!pose || expression == configuration.expressions.end() || !appearance || !idle)
            return core::Result<void, core::Diagnostics>::failure(world_error(
                "runtime.invalid_structural_edit",
                "Character replacement would invalidate live actor presentation state"));
    }

    auto valid = validate_character_configuration_change(id, configuration);
    if (!valid)
        return valid;
    target->structural_override_source = request->source;
    target->structural_override = std::move(configuration);
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeWorld::replace_structural_configuration(const core::InteractableInstanceId& id,
                                               RuntimeInstanceConfigurationRequest source)
{
    auto* target = find_record(m_state.m_runtime_interactables, id);
    if (target == nullptr)
        return core::Result<void, core::Diagnostics>::failure(world_error(
            "runtime.unknown_interactable", "Interactable Gameplay Instance is not live"));
    auto resolved = resolve_interactable_request(m_project, m_state, *this, source);
    const auto* request = resolved.value_if();
    if (request == nullptr)
        return core::Result<void, core::Diagnostics>::failure(resolved.error());

    auto configuration = request->configuration;
    for (const auto& state : m_state.m_interactables) {
        const auto* inventory = std::get_if<core::compiled::InventoryLocation>(&state.location);
        if (inventory == nullptr)
            continue;
        bool owned = false;
        bool valid = true;
        std::visit(
            [&](const auto& owner) {
                using T = std::decay_t<decltype(owner)>;
                if constexpr (std::is_same_v<T, core::compiled::InteractableInventoryOwner>) {
                    if (owner.interactable == id) {
                        owned = true;
                        valid = has_inventory_id(configuration.inventories,
                                                 inventory->inventory.inventory_id);
                    }
                } else if constexpr (std::is_same_v<T, core::InteractableFeatureRef>) {
                    if (owner.interactable == id) {
                        owned = true;
                        const auto feature =
                            std::find_if(configuration.features.begin(),
                                         configuration.features.end(), [&](const auto& value) {
                                             return value.identity.id == owner.feature_id;
                                         });
                        valid = feature != configuration.features.end() &&
                                has_inventory_id(feature->inventories,
                                                 inventory->inventory.inventory_id);
                    }
                }
            },
            inventory->inventory.owner);
        if (owned && !valid)
            return core::Result<void, core::Diagnostics>::failure(world_error(
                "runtime.invalid_structural_edit",
                "Interactable replacement would invalidate a live Inventory membership"));
    }
    for (const auto& property : m_state.m_property_overrides) {
        const auto* feature = std::get_if<core::InteractableFeatureRef>(&property.target());
        if (feature == nullptr || feature->interactable != id)
            continue;
        if (std::none_of(
                configuration.features.begin(), configuration.features.end(),
                [&](const auto& value) { return value.identity.id == feature->feature_id; }))
            return core::Result<void, core::Diagnostics>::failure(world_error(
                "runtime.invalid_structural_edit",
                "Interactable replacement would invalidate a live Feature Property override"));
    }

    auto valid = validate_interactable_configuration_change(id, configuration);
    if (!valid)
        return valid;
    target->structural_override_source = request->source;
    target->structural_override = std::move(configuration);
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeWorld::clear_structural_configuration(const core::RoomId& id)
{
    auto* record = find_record(m_state.m_runtime_rooms, id);
    if (record == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            world_error("runtime.unknown_room", "Room Gameplay Instance is not live"));
    auto valid = validate_room_configuration_change(id, record->birth_configuration);
    if (!valid)
        return valid;
    record->structural_override_source.reset();
    record->structural_override.reset();
    record->structural_override_exit_target_overrides.clear();
    record->exit_target_overrides.clear();
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeWorld::clear_structural_configuration(const core::CharacterId& id)
{
    auto* record = find_record(m_state.m_runtime_characters, id);
    if (record == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            world_error("runtime.unknown_character", "Character Gameplay Instance is not live"));
    auto valid = validate_character_configuration_change(id, record->birth_configuration);
    if (!valid)
        return valid;
    record->structural_override_source.reset();
    record->structural_override.reset();
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeWorld::clear_structural_configuration(const core::InteractableInstanceId& id)
{
    auto* record = find_record(m_state.m_runtime_interactables, id);
    if (record == nullptr)
        return core::Result<void, core::Diagnostics>::failure(world_error(
            "runtime.unknown_interactable", "Interactable Gameplay Instance is not live"));
    auto valid = validate_interactable_configuration_change(id, record->birth_configuration);
    if (!valid)
        return valid;
    record->structural_override_source.reset();
    record->structural_override.reset();
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> RuntimeWorld::set_trait(const core::PropertyOwnerRef& owner,
                                                              core::TraitId trait, bool present)
{
    const auto mutate = [&](auto& identity) {
        auto& traits = identity.traits;
        const auto found = std::find(traits.begin(), traits.end(), trait);
        if (present) {
            if (found == traits.end())
                traits.push_back(trait);
        } else if (found != traits.end()) {
            traits.erase(found);
        }
        std::ranges::sort(traits, {}, [](const auto& value) { return value.text(); });
    };

    return std::visit(
        [&](const auto& target) -> core::Result<void, core::Diagnostics> {
            using T = std::decay_t<decltype(target)>;
            if constexpr (std::is_same_v<T, core::RoomId>) {
                auto* record = find_record(m_state.m_runtime_rooms, target);
                if (record == nullptr)
                    return core::Result<void, core::Diagnostics>::failure(
                        world_error("runtime.unknown_room", "Room Gameplay Instance is not live"));
                auto configuration = record->effective_configuration();
                mutate(configuration.identity);
                auto valid = validate_trait_configuration(
                    m_project, configuration.identity, configuration.properties,
                    core::PropertyOwnerKind::Room, "Room configuration");
                if (!valid)
                    return valid;
                valid = validate_room_property_requirements(m_project, configuration);
                if (!valid)
                    return valid;
                valid = validate_room_configuration_change(target, configuration);
                if (!valid)
                    return valid;
                record->structural_override_source.reset();
                record->structural_override = std::move(configuration);
                return core::Result<void, core::Diagnostics>::success();
            } else if constexpr (std::is_same_v<T, core::CharacterId>) {
                auto* record = find_record(m_state.m_runtime_characters, target);
                if (record == nullptr)
                    return core::Result<void, core::Diagnostics>::failure(world_error(
                        "runtime.unknown_character", "Character Gameplay Instance is not live"));
                auto configuration = record->effective_configuration();
                mutate(configuration.identity);
                auto valid = validate_trait_configuration(
                    m_project, configuration.identity, configuration.properties,
                    core::PropertyOwnerKind::Character, "Character configuration");
                if (!valid)
                    return valid;
                valid = validate_character_property_requirements(m_project, configuration);
                if (!valid)
                    return valid;
                valid = validate_character_configuration_change(target, configuration);
                if (!valid)
                    return valid;
                record->structural_override_source.reset();
                record->structural_override = std::move(configuration);
                return core::Result<void, core::Diagnostics>::success();
            } else if constexpr (std::is_same_v<T, core::InteractableInstanceId>) {
                auto* record = find_record(m_state.m_runtime_interactables, target);
                if (record == nullptr)
                    return core::Result<void, core::Diagnostics>::failure(
                        world_error("runtime.unknown_interactable",
                                    "Interactable Gameplay Instance is not live"));
                auto configuration = record->effective_configuration();
                mutate(configuration.identity);
                auto valid = validate_trait_configuration(
                    m_project, configuration.identity, configuration.properties,
                    core::PropertyOwnerKind::Interactable, "Interactable configuration");
                if (!valid)
                    return valid;
                valid = validate_interactable_property_requirements(m_project, configuration);
                if (!valid)
                    return valid;
                valid = validate_interactable_configuration_change(target, configuration);
                if (!valid)
                    return valid;
                record->structural_override_source.reset();
                record->structural_override = std::move(configuration);
                return core::Result<void, core::Diagnostics>::success();
            } else if constexpr (std::is_same_v<T, core::RoomFeatureRef>) {
                auto* record = find_record(m_state.m_runtime_rooms, target.room);
                if (record == nullptr)
                    return core::Result<void, core::Diagnostics>::failure(
                        world_error("runtime.unknown_room", "Room Gameplay Instance is not live"));
                auto configuration = record->effective_configuration();
                const auto feature = std::find_if(
                    configuration.features.begin(), configuration.features.end(),
                    [&](const auto& value) { return value.identity.id == target.feature_id; });
                if (feature == configuration.features.end())
                    return core::Result<void, core::Diagnostics>::failure(
                        world_error("runtime.unknown_feature", "Room Feature is not live"));
                mutate(feature->identity);
                auto valid = validate_trait_configuration(
                    m_project, feature->identity, feature->properties,
                    core::PropertyOwnerKind::Feature, "Room Feature configuration");
                if (!valid)
                    return valid;
                valid = validate_room_property_requirements(m_project, configuration);
                if (!valid)
                    return valid;
                valid = validate_room_configuration_change(target.room, configuration);
                if (!valid)
                    return valid;
                record->structural_override_source.reset();
                record->structural_override = std::move(configuration);
                return core::Result<void, core::Diagnostics>::success();
            } else {
                auto* record = find_record(m_state.m_runtime_interactables, target.interactable);
                if (record == nullptr)
                    return core::Result<void, core::Diagnostics>::failure(
                        world_error("runtime.unknown_interactable",
                                    "Interactable Gameplay Instance is not live"));
                auto configuration = record->effective_configuration();
                const auto feature = std::find_if(
                    configuration.features.begin(), configuration.features.end(),
                    [&](const auto& value) { return value.identity.id == target.feature_id; });
                if (feature == configuration.features.end())
                    return core::Result<void, core::Diagnostics>::failure(
                        world_error("runtime.unknown_feature", "Interactable Feature is not live"));
                mutate(feature->identity);
                auto valid = validate_trait_configuration(
                    m_project, feature->identity, feature->properties,
                    core::PropertyOwnerKind::Feature, "Interactable Feature configuration");
                if (!valid)
                    return valid;
                valid = validate_interactable_property_requirements(m_project, configuration);
                if (!valid)
                    return valid;
                valid =
                    validate_interactable_configuration_change(target.interactable, configuration);
                if (!valid)
                    return valid;
                record->structural_override_source.reset();
                record->structural_override = std::move(configuration);
                return core::Result<void, core::Diagnostics>::success();
            }
        },
        owner);
}

core::Result<void, core::Diagnostics> RuntimeWorld::retarget_room_exit(const core::RoomId& room,
                                                                       const core::RoomExitId& exit,
                                                                       const core::RoomId& target)
{
    auto* record = find_record(m_state.m_runtime_rooms, room);
    if (record == nullptr || resolved_configuration(target) == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            world_error("runtime.invalid_structural_edit",
                        "Room or target Room Gameplay Instance is unresolved"));
    auto candidate = record->effective_configuration();
    auto found = std::find_if(candidate.exits.begin(), candidate.exits.end(),
                              [&](const auto& value) { return value.id == exit; });
    if (found == candidate.exits.end())
        return core::Result<void, core::Diagnostics>::failure(
            world_error("runtime.invalid_structural_edit", "Room Exit is unresolved"));
    found->target = target;
    auto existing =
        std::find_if(record->exit_target_overrides.begin(), record->exit_target_overrides.end(),
                     [&](const auto& value) { return value.exit == exit; });
    if (existing == record->exit_target_overrides.end())
        record->exit_target_overrides.push_back({exit, target});
    else
        existing->target = target;
    record->structural_override = std::move(candidate);
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeWorld::destroy(const core::GameplayInstanceRef& instance)
{
    const bool exists = provenance(instance) != nullptr;
    if (!exists)
        return core::Result<void, core::Diagnostics>::failure(
            world_error("runtime.unknown_gameplay_instance", "Gameplay Instance is not live"));
    if (!runtime_created(instance) &&
        !std::holds_alternative<core::InteractableInstanceId>(instance))
        return core::Result<void, core::Diagnostics>::failure(
            world_error("runtime.declared_instance_not_destroyable",
                        "Declared Room and Character Gameplay Instances cannot be destroyed"));

    const auto provenance_depends = [&](const auto& record) {
        return record.provenance.source_instance && *record.provenance.source_instance == instance;
    };
    if (std::any_of(m_state.m_runtime_rooms.begin(), m_state.m_runtime_rooms.end(),
                    provenance_depends) ||
        std::any_of(m_state.m_runtime_characters.begin(), m_state.m_runtime_characters.end(),
                    provenance_depends) ||
        std::any_of(m_state.m_runtime_interactables.begin(), m_state.m_runtime_interactables.end(),
                    provenance_depends) ||
        std::any_of(m_state.m_flow_stack.begin(), m_state.m_flow_stack.end(),
                    [&](const auto& frame) { return flow_frame_references(frame, instance); }))
        return core::Result<void, core::Diagnostics>::failure(world_error(
            "runtime.instance_has_dependents", "Gameplay Instance cannot be destroyed while "
                                               "provenance or active Flow references remain"));

    const bool dependent = std::visit(
        [&](const auto& id) {
            using T = std::decay_t<decltype(id)>;
            if constexpr (std::is_same_v<T, core::RoomId>) {
                if (const auto* mode = std::get_if<core::RoomMode>(&m_state.m_mode);
                    mode != nullptr && mode->room == id)
                    return true;
                if (m_state.room_visit() &&
                    (m_state.room_visit()->room == id || m_state.room_visit()->source_room == id ||
                     (m_state.room_visit()->entry_exit &&
                      m_state.room_visit()->entry_exit->room == id)))
                    return true;
                const auto presentation_owner_uses_room = [&](const auto& value) {
                    return presentation_owner_references(value.owner, id);
                };
                if (std::any_of(m_state.m_motion_selections.begin(),
                                m_state.m_motion_selections.end(), presentation_owner_uses_room) ||
                    std::ranges::any_of(m_state.background_overrides(),
                                        presentation_owner_uses_room) ||
                    std::ranges::any_of(m_state.actors(), presentation_owner_uses_room) ||
                    std::ranges::any_of(m_state.presentation_props(),
                                        presentation_owner_uses_room) ||
                    std::ranges::any_of(m_state.presentation_environments(),
                                        presentation_owner_uses_room) ||
                    std::any_of(m_state.m_mounted_layouts.begin(), m_state.m_mounted_layouts.end(),
                                presentation_owner_uses_room) ||
                    std::any_of(m_state.m_desired_audio.begin(), m_state.m_desired_audio.end(),
                                presentation_owner_uses_room))
                    return true;
                if (std::ranges::any_of(m_state.presentation_props(), [&](const auto& value) {
                        return value.placement && value.placement->room == id;
                    }))
                    return true;
                for (const auto& character : m_state.m_character_world)
                    if (const auto* location =
                            std::get_if<core::compiled::RoomLocation>(&character.location);
                        location != nullptr && location->room == id)
                        return true;
                for (const auto& interactable : m_state.m_interactables) {
                    if (const auto* location =
                            std::get_if<core::compiled::RoomLocation>(&interactable.location);
                        location != nullptr && location->room == id)
                        return true;
                    const auto* inventory =
                        std::get_if<core::compiled::InventoryLocation>(&interactable.location);
                    if (inventory != nullptr &&
                        std::visit(
                            [&](const auto& owner) {
                                using O = std::decay_t<decltype(owner)>;
                                if constexpr (std::is_same_v<O, core::RoomFeatureRef>)
                                    return owner.room == id;
                                else
                                    return false;
                            },
                            inventory->inventory.owner))
                        return true;
                }
                for (const auto& room : m_state.m_runtime_rooms)
                    if (room.id != id &&
                        std::any_of(room.effective_configuration().exits.begin(),
                                    room.effective_configuration().exits.end(),
                                    [&](const auto& value) { return value.target == id; }))
                        return true;
            } else if constexpr (std::is_same_v<T, core::CharacterId>) {
                if ((m_state.m_presented_text && m_state.m_presented_text->speaker == id) ||
                    std::any_of(m_state.m_text_log.begin(), m_state.m_text_log.end(),
                                [&](const auto& entry) { return entry.speaker == id; }))
                    return true;
                for (const auto& interactable : m_state.m_interactables) {
                    const auto* location =
                        std::get_if<core::compiled::InventoryLocation>(&interactable.location);
                    if (location != nullptr &&
                        std::visit(
                            [&](const auto& owner) {
                                using O = std::decay_t<decltype(owner)>;
                                if constexpr (std::is_same_v<
                                                  O, core::compiled::CharacterInventoryOwner>)
                                    return owner.character == id;
                                else
                                    return false;
                            },
                            location->inventory.owner))
                        return true;
                }
                for (const auto& room : m_state.m_runtime_rooms)
                    if (std::any_of(room.effective_configuration().cast.begin(),
                                    room.effective_configuration().cast.end(),
                                    [&](const auto& value) { return value.character == id; }))
                        return true;
                if (std::ranges::any_of(m_state.actors(),
                                        [&](const auto& value) { return value.character == id; }))
                    return true;
            } else {
                // Room occurrences are presentation references to an exact Interactable identity,
                // not ownership of that identity. Destroying an Interactable intentionally leaves
                // authored/runtime references stale; presentation simply stops resolving the dead
                // Instance. Containment remains ownership and is checked below.
                for (const auto& interactable : m_state.m_interactables) {
                    const auto* location =
                        std::get_if<core::compiled::InventoryLocation>(&interactable.location);
                    if (location == nullptr)
                        continue;
                    const bool owned = std::visit(
                        [&](const auto& owner) {
                            using O = std::decay_t<decltype(owner)>;
                            if constexpr (std::is_same_v<
                                              O, core::compiled::InteractableInventoryOwner>)
                                return owner.interactable == id;
                            else if constexpr (std::is_same_v<O, core::InteractableFeatureRef>)
                                return owner.interactable == id;
                            else
                                return false;
                        },
                        location->inventory.owner);
                    if (owned)
                        return true;
                }
            }
            return false;
        },
        instance);
    if (dependent)
        return core::Result<void, core::Diagnostics>::failure(
            world_error("runtime.instance_has_dependents",
                        "Gameplay Instance cannot be destroyed while dependent or "
                        "lifecycle-critical references remain"));

    std::visit(
        [&](const auto& id) {
            using T = std::decay_t<decltype(id)>;
            if constexpr (std::is_same_v<T, core::RoomId>) {
                m_state.m_runtime_rooms.erase(
                    std::remove_if(m_state.m_runtime_rooms.begin(), m_state.m_runtime_rooms.end(),
                                   [&](const auto& value) { return value.id == id; }),
                    m_state.m_runtime_rooms.end());
                m_state.m_room_visits.erase(id);
            } else if constexpr (std::is_same_v<T, core::CharacterId>) {
                m_state.m_runtime_characters.erase(
                    std::remove_if(m_state.m_runtime_characters.begin(),
                                   m_state.m_runtime_characters.end(),
                                   [&](const auto& value) { return value.id == id; }),
                    m_state.m_runtime_characters.end());
                m_state.m_character_world.erase(
                    std::remove_if(m_state.m_character_world.begin(),
                                   m_state.m_character_world.end(),
                                   [&](const auto& value) { return value.character == id; }),
                    m_state.m_character_world.end());
            } else {
                std::erase_if(m_state.m_motion_selections, [&](const auto& value) {
                    const auto* target = std::get_if<core::InteractableMotionTarget>(&value.target);
                    return target && target->interactable == id;
                });
                m_state.m_runtime_interactables.erase(
                    std::remove_if(m_state.m_runtime_interactables.begin(),
                                   m_state.m_runtime_interactables.end(),
                                   [&](const auto& value) { return value.id == id; }),
                    m_state.m_runtime_interactables.end());
                m_state.m_interactables.erase(
                    std::remove_if(m_state.m_interactables.begin(), m_state.m_interactables.end(),
                                   [&](const auto& value) { return value.interactable == id; }),
                    m_state.m_interactables.end());
            }
        },
        instance);
    m_state.m_property_overrides.erase(
        std::remove_if(
            m_state.m_property_overrides.begin(), m_state.m_property_overrides.end(),
            [&](const auto& value) { return property_target_owned_by(value.target(), instance); }),
        m_state.m_property_overrides.end());
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<core::PropertyLookupResult, core::Diagnostics>
RuntimeWorld::resolve_property(const core::RoomId& id, const core::PropertyId& property) const
{
    core::PropertyResolver resolver(m_project, m_state);
    return resolver.get(core::PropertyOwnerRef{id}, property);
}

core::Result<core::PropertyLookupResult, core::Diagnostics>
RuntimeWorld::resolve_property(const core::CharacterId& id, const core::PropertyId& property) const
{
    core::PropertyResolver resolver(m_project, m_state);
    return resolver.get(core::PropertyOwnerRef{id}, property);
}

core::Result<core::PropertyLookupResult, core::Diagnostics>
RuntimeWorld::resolve_property(const core::InteractableInstanceId& id,
                               const core::PropertyId& property) const
{
    core::PropertyResolver resolver(m_project, m_state);
    return resolver.get(core::PropertyOwnerRef{id}, property);
}

const core::CharacterWorldState*
RuntimeWorld::character_state(const core::CharacterId& id) const noexcept
{
    const auto found =
        std::find_if(m_state.m_character_world.begin(), m_state.m_character_world.end(),
                     [&](const auto& value) { return value.character == id; });
    return found == m_state.m_character_world.end() ? nullptr : &*found;
}

const core::InteractableState*
RuntimeWorld::interactable_state(const core::InteractableInstanceId& id) const noexcept
{
    const auto found = std::find_if(m_state.m_interactables.begin(), m_state.m_interactables.end(),
                                    [&](const auto& value) { return value.interactable == id; });
    return found == m_state.m_interactables.end() ? nullptr : &*found;
}

bool RuntimeWorld::has_room_placement(
    const core::compiled::RoomPlacementRef& placement) const noexcept
{
    const auto* definition = resolved_configuration(placement.room);
    return definition != nullptr &&
           std::any_of(definition->placements.begin(), definition->placements.end(),
                       [&placement](const core::compiled::RoomPlacement& candidate) {
                           return candidate.id == placement.placement_id;
                       });
}

bool RuntimeWorld::has_inventory(const core::compiled::InventoryRef& inventory) const noexcept
{
    return std::visit(
        [&](const auto& owner) {
            using T = std::decay_t<decltype(owner)>;
            if constexpr (std::is_same_v<T, core::compiled::ProjectInventoryOwner>)
                return has_inventory_id(m_project.inventories(), inventory.inventory_id);
            else if constexpr (std::is_same_v<T, core::compiled::CharacterInventoryOwner>) {
                const auto* definition = resolved_configuration(owner.character);
                return definition != nullptr &&
                       has_inventory_id(definition->inventories, inventory.inventory_id);
            } else if constexpr (std::is_same_v<T, core::compiled::InteractableInventoryOwner>) {
                const auto* definition = resolved_configuration(owner.interactable);
                return definition != nullptr &&
                       has_inventory_id(definition->inventories, inventory.inventory_id);
            } else if constexpr (std::is_same_v<T, core::RoomFeatureRef>) {
                const auto* definition = resolved_configuration(owner.room);
                if (definition == nullptr)
                    return false;
                const auto feature = std::find_if(
                    definition->features.begin(), definition->features.end(),
                    [&](const auto& value) { return value.identity.id == owner.feature_id; });
                return feature != definition->features.end() &&
                       has_inventory_id(feature->inventories, inventory.inventory_id);
            } else {
                const auto* definition = resolved_configuration(owner.interactable);
                if (definition == nullptr)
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

std::optional<core::RoomId> RuntimeWorld::effective_room(const core::CharacterId& id) const noexcept
{
    const auto* state = character_state(id);
    if (state == nullptr)
        return std::nullopt;
    if (const auto* room = std::get_if<core::compiled::RoomLocation>(&state->location))
        return room->room;
    return std::nullopt;
}

std::optional<core::RoomId>
RuntimeWorld::effective_room(const core::InteractableInstanceId& id) const noexcept
{
    core::InteractableInstanceId current = id;
    for (std::size_t depth = 0; depth <= m_state.m_interactables.size(); ++depth) {
        const auto* state = interactable_state(current);
        if (state == nullptr)
            return std::nullopt;
        if (const auto* room = std::get_if<core::compiled::RoomLocation>(&state->location))
            return room->room;
        const auto* inventory = std::get_if<core::compiled::InventoryLocation>(&state->location);
        if (inventory == nullptr)
            return std::nullopt;
        std::optional<core::RoomId> direct_room;
        std::optional<core::InteractableInstanceId> next_interactable;
        std::visit(
            [&](const auto& owner) {
                using T = std::decay_t<decltype(owner)>;
                if constexpr (std::is_same_v<T, core::compiled::CharacterInventoryOwner>)
                    direct_room = effective_room(owner.character);
                else if constexpr (std::is_same_v<T, core::compiled::InteractableInventoryOwner>)
                    next_interactable = owner.interactable;
                else if constexpr (std::is_same_v<T, core::RoomFeatureRef>)
                    direct_room = owner.room;
                else if constexpr (std::is_same_v<T, core::InteractableFeatureRef>)
                    next_interactable = owner.interactable;
            },
            inventory->inventory.owner);
        if (direct_room)
            return direct_room;
        if (!next_interactable)
            return std::nullopt;
        current = *next_interactable;
    }
    return std::nullopt;
}

std::vector<core::InteractableInstanceId>
RuntimeWorld::inventory_members(const core::compiled::InventoryRef& inventory) const
{
    std::vector<core::InteractableInstanceId> members;
    for (const auto& state : m_state.m_interactables) {
        const auto* location = std::get_if<core::compiled::InventoryLocation>(&state.location);
        if (location != nullptr && location->inventory == inventory)
            members.push_back(state.interactable);
    }
    return members;
}

bool RuntimeWorld::valid_interactable_location(
    const core::compiled::InteractableLocation& location) const noexcept
{
    if (std::holds_alternative<core::compiled::UnplacedLocation>(location))
        return true;
    if (const auto* room = std::get_if<core::compiled::RoomLocation>(&location))
        return resolved_configuration(room->room) != nullptr;
    const auto* inventory = std::get_if<core::compiled::InventoryLocation>(&location);
    return inventory != nullptr && has_inventory(inventory->inventory);
}

core::Result<core::InteractableInstanceId, core::Diagnostics>
RuntimeWorld::allocate_interactable_instance_id()
{
    for (;;) {
        const auto ordinal = m_state.m_next_runtime_instance_id;
        if (ordinal == std::numeric_limits<std::uint64_t>::max())
            return core::Result<core::InteractableInstanceId, core::Diagnostics>::failure(
                world_error("runtime.instance_identity_exhausted",
                            "Runtime Gameplay Instance identity allocator is exhausted"));
        auto candidate =
            core::InteractableInstanceId::create("runtime-interactable-" + std::to_string(ordinal));
        if (!candidate)
            return core::Result<core::InteractableInstanceId, core::Diagnostics>::failure(
                candidate.error());
        ++m_state.m_next_runtime_instance_id;
        const auto* id = candidate.value_if();
        if (id != nullptr && resolved_configuration(*id) == nullptr)
            return core::Result<core::InteractableInstanceId, core::Diagnostics>::success(*id);
    }
}

bool RuntimeWorld::interactable_quantity_matches(const core::InteractableState& state,
                                                 const InteractableQuantityFilter& filter) const
{
    return matches_interactable(state.interactable, filter.matcher) &&
           (!filter.location || state.location == *filter.location);
}

bool RuntimeWorld::matches_interactable(const core::InteractableInstanceId& instance,
                                        const InteractableMatcher& matcher) const
{
    const auto* state = interactable_state(instance);
    const auto* record = find_record(m_state.m_runtime_interactables, instance);
    const auto* configuration = resolved_configuration(instance);
    if (state == nullptr || record == nullptr || configuration == nullptr)
        return false;
    const auto origin = interactable_origin_definition(*record);
    if (!origin || (matcher.definition && *origin != *matcher.definition) ||
        (matcher.instance && instance != *matcher.instance))
        return false;
    for (const auto& trait : matcher.traits) {
        if (std::ranges::find(configuration->identity.traits, trait) ==
            configuration->identity.traits.end())
            return false;
    }
    for (const auto& property : matcher.properties) {
        auto resolved = resolve_property(instance, property.property_id);
        const auto* result = resolved.value_if();
        const auto* value = result != nullptr ? std::get_if<core::RuntimeValue>(result) : nullptr;
        if (value == nullptr || *value != property.value)
            return false;
    }
    return true;
}

std::optional<ResolvedInteractableRoomPlacement>
RuntimeWorld::resolve_interactable_room_placement(const core::InteractableInstanceId& instance,
                                                  const core::RoomId& room) const
{
    const auto* state = interactable_state(instance);
    const auto* configuration = resolved_configuration(room);
    if (state == nullptr || configuration == nullptr)
        return std::nullopt;

    if (state->dynamic_room_occurrence && state->dynamic_room_occurrence->room == room) {
        const auto* placement =
            std::get_if<core::RoomPlacementId>(&state->dynamic_room_occurrence->placement);
        if (placement && has_room_placement(core::compiled::RoomPlacementRef{room, *placement}))
            return ResolvedInteractableRoomPlacement{
                *placement, InteractableRoomPlacementSource::Dynamic, std::nullopt};
        if (!placement)
            return std::nullopt;
    }

    const core::compiled::RoomInteractableEntry* authored = nullptr;
    for (const auto& occurrence : configuration->interactables) {
        if (occurrence.interactable != instance)
            continue;
        if (authored == nullptr ||
            std::tie(occurrence.order, occurrence.id) < std::tie(authored->order, authored->id))
            authored = &occurrence;
    }
    if (authored != nullptr &&
        has_room_placement(core::compiled::RoomPlacementRef{room, authored->placement_id}))
        return ResolvedInteractableRoomPlacement{
            authored->placement_id, InteractableRoomPlacementSource::Authored, authored->id};

    return std::nullopt;
}

namespace {

bool same_quantity_property_contracts(const std::vector<core::compiled::TraitProperty>& left,
                                      const std::vector<core::compiled::TraitProperty>& right)
{
    if (left.size() != right.size())
        return false;
    for (const auto& property : left) {
        const auto match = std::ranges::find(right, property.property_id,
                                             &core::compiled::TraitProperty::property_id);
        if (match == right.end() || match->value_type.index() != property.value_type.index() ||
            match->nullable != property.nullable || match->enum_values != property.enum_values)
            return false;
    }
    return true;
}

} // namespace

bool RuntimeWorld::interactable_quantity_compatible(const core::InteractableInstanceId& left,
                                                    const core::InteractableInstanceId& right) const
{
    const auto* left_state = interactable_state(left);
    const auto* right_state = interactable_state(right);
    const auto* left_record = find_record(m_state.m_runtime_interactables, left);
    const auto* right_record = find_record(m_state.m_runtime_interactables, right);
    const auto left_origin =
        left_record != nullptr ? interactable_origin_definition(*left_record) : std::nullopt;
    const auto right_origin =
        right_record != nullptr ? interactable_origin_definition(*right_record) : std::nullopt;
    if (left_state == nullptr || right_state == nullptr || left_record == nullptr ||
        right_record == nullptr || !left_origin || !right_origin || *left_origin != *right_origin ||
        left_state->enabled != right_state->enabled || left_state->visible != right_state->visible)
        return false;

    const auto* left_room = std::get_if<core::compiled::RoomLocation>(&left_state->location);
    const auto* right_room = std::get_if<core::compiled::RoomLocation>(&right_state->location);
    const auto spatial_drop = [](const core::InteractableState& state) {
        return state.dynamic_room_occurrence &&
               std::holds_alternative<core::StageRootDropPlacement>(
                   state.dynamic_room_occurrence->placement);
    };
    if ((spatial_drop(*left_state) || spatial_drop(*right_state)) &&
        left_state->dynamic_room_occurrence != right_state->dynamic_room_occurrence)
        return false;
    if (left_room != nullptr && right_room != nullptr && left_room->room == right_room->room) {
        const auto left_placement = resolve_interactable_room_placement(left, left_room->room);
        const auto right_placement = resolve_interactable_room_placement(right, right_room->room);
        if (left_placement.has_value() != right_placement.has_value() ||
            (left_placement && left_placement->placement != right_placement->placement))
            return false;
    } else if (left_state->dynamic_room_occurrence != right_state->dynamic_room_occurrence) {
        return false;
    }
    const auto& left_configuration = left_record->effective_configuration();
    const auto& right_configuration = right_record->effective_configuration();
    if (left_configuration.identity.traits != right_configuration.identity.traits ||
        !same_quantity_property_contracts(left_configuration.properties,
                                          right_configuration.properties))
        return false;
    std::vector<core::PropertyId> properties;
    for (const auto& property : left_configuration.properties)
        properties.push_back(property.property_id);
    for (const auto& property : right_configuration.properties)
        if (std::ranges::find(properties, property.property_id) == properties.end())
            properties.push_back(property.property_id);
    for (const auto& override_value : m_state.m_property_overrides) {
        const auto* owner = std::get_if<core::InteractableInstanceId>(&override_value.target());
        if (owner != nullptr && (*owner == left || *owner == right) &&
            std::ranges::find(properties, override_value.property_id()) == properties.end())
            properties.push_back(override_value.property_id());
    }
    core::PropertyResolver resolver(m_project, m_state);
    for (const auto& property : properties) {
        const auto left_value = resolver.get(core::PropertyOwnerRef{left}, property);
        const auto right_value = resolver.get(core::PropertyOwnerRef{right}, property);
        if (!left_value || !right_value)
            return false;
        const auto* left_runtime = std::get_if<core::RuntimeValue>(left_value.value_if());
        const auto* right_runtime = std::get_if<core::RuntimeValue>(right_value.value_if());
        if ((left_runtime == nullptr) != (right_runtime == nullptr) ||
            (left_runtime != nullptr && *left_runtime != *right_runtime))
            return false;
    }
    return true;
}

bool RuntimeWorld::default_interactable_quantity_state(
    const core::InteractableInstanceId& id,
    const core::compiled::InteractableDefinition& definition) const
{
    const auto* state = interactable_state(id);
    const auto* record = find_record(m_state.m_runtime_interactables, id);
    const auto origin = record != nullptr ? interactable_origin_definition(*record) : std::nullopt;
    if (state == nullptr || record == nullptr || !state->enabled || !state->visible || !origin ||
        *origin != definition.identity.id || record->structural_override ||
        record->birth_configuration.identity.traits != definition.identity.traits ||
        !same_quantity_property_contracts(record->birth_configuration.properties,
                                          definition.properties))
        return false;
    if (std::ranges::any_of(m_state.m_property_overrides, [&](const auto& value) {
            const auto* owner = std::get_if<core::InteractableInstanceId>(&value.target());
            return owner != nullptr && *owner == id;
        }))
        return false;
    core::PropertyResolver resolver(m_project, m_state);
    for (const auto& property : definition.properties) {
        const auto current = resolver.get(core::PropertyOwnerRef{id}, property.property_id);
        if (!current)
            return false;
        const auto configured = property.configured_value;
        if (configured) {
            const auto* runtime = std::get_if<core::RuntimeValue>(current.value_if());
            if (runtime == nullptr || *runtime != *configured)
                return false;
        } else if (std::get_if<core::MissingPropertyValue>(current.value_if()) == nullptr)
            return false;
    }
    return true;
}

core::Result<core::InteractableInstanceId, core::Diagnostics>
RuntimeWorld::clone_interactable_quantity_instance(const core::InteractableInstanceId& source,
                                                   std::uint64_t quantity,
                                                   core::compiled::InteractableLocation location)
{
    const auto* source_state = interactable_state(source);
    const auto* source_record = find_record(m_state.m_runtime_interactables, source);
    const auto origin =
        source_record != nullptr ? interactable_origin_definition(*source_record) : std::nullopt;
    if (source_state == nullptr || source_record == nullptr || quantity == 0 || !origin ||
        !valid_interactable_location(location))
        return core::Result<core::InteractableInstanceId, core::Diagnostics>::failure(world_error(
            "runtime.invalid_interactable_quantity",
            "Quantity clone requires a live source, positive quantity, and valid Location"));
    const auto* definition = m_project.find_interactable_definition(*origin);
    if (definition == nullptr || !definition->stackable ||
        (definition->stack_limit && quantity > *definition->stack_limit))
        return core::Result<core::InteractableInstanceId, core::Diagnostics>::failure(
            world_error("runtime.invalid_interactable_quantity",
                        "Quantity clone exceeds the source Interactable Stack contract"));
    auto allocated = allocate_interactable_instance_id();
    if (!allocated)
        return allocated;
    const auto id = *allocated.value_if();
    std::optional<ResolvedInteractableRoomPlacement> inherited_room_placement;
    std::optional<core::InteractableState::DynamicRoomOccurrence> inherited_drop;
    if (location == source_state->location) {
        if (source_state->dynamic_room_occurrence &&
            std::holds_alternative<core::StageRootDropPlacement>(
                source_state->dynamic_room_occurrence->placement))
            inherited_drop = source_state->dynamic_room_occurrence;
        else if (const auto* room = std::get_if<core::compiled::RoomLocation>(&location))
            inherited_room_placement = resolve_interactable_room_placement(source, room->room);
    }
    m_state.m_runtime_interactables.push_back(core::RuntimeInteractableConfiguration{
        id, false, core::CompiledInteractableConfigurationSource{definition->identity.id},
        std::nullopt,
        core::RuntimeInstanceProvenance{core::RuntimeInstanceProvenanceKind::Clone, std::nullopt,
                                        core::GameplayInstanceRef{source}},
        source_record->effective_configuration(), std::nullopt});
    m_state.m_interactables.push_back(
        core::InteractableState{id, core::compiled::UnplacedLocation{}, source_state->enabled,
                                source_state->visible, quantity, std::nullopt});
    if (inherited_drop) {
        auto* created_state = find_record(m_state.m_interactables, id);
        created_state->location = location;
        created_state->dynamic_room_occurrence = std::move(inherited_drop);
    } else if (const auto* room = std::get_if<core::compiled::RoomLocation>(&location);
               room != nullptr && inherited_room_placement) {
        auto* created_state = find_record(m_state.m_interactables, id);
        created_state->location = location;
        created_state->dynamic_room_occurrence = core::InteractableState::DynamicRoomOccurrence{
            room->room, inherited_room_placement->placement};
    } else {
        auto moved = move_interactable(id, std::move(location));
        if (!moved) {
            erase_interactable_quantity_instance(id);
            return core::Result<core::InteractableInstanceId, core::Diagnostics>::failure(
                moved.error());
        }
    }
    const auto overrides = m_state.m_property_overrides;
    for (const auto& value : overrides) {
        const auto* owner = std::get_if<core::InteractableInstanceId>(&value.target());
        if (owner == nullptr || *owner != source)
            continue;
        auto copied = core::make_dynamic_property_override(
            core::PropertyTargetRef{id}, value.property_id(), value.override_value());
        if (copied)
            m_state.m_property_overrides.push_back(std::move(*copied.value_if()));
    }
    return core::Result<core::InteractableInstanceId, core::Diagnostics>::success(id);
}

void RuntimeWorld::erase_interactable_quantity_instance(const core::InteractableInstanceId& id)
{
    m_state.m_runtime_interactables.erase(
        std::remove_if(m_state.m_runtime_interactables.begin(),
                       m_state.m_runtime_interactables.end(),
                       [&](const auto& value) { return value.id == id; }),
        m_state.m_runtime_interactables.end());
    m_state.m_interactables.erase(
        std::remove_if(m_state.m_interactables.begin(), m_state.m_interactables.end(),
                       [&](const auto& value) { return value.interactable == id; }),
        m_state.m_interactables.end());
    m_state.m_property_overrides.erase(
        std::remove_if(m_state.m_property_overrides.begin(), m_state.m_property_overrides.end(),
                       [&](const auto& value) {
                           const auto* owner =
                               std::get_if<core::InteractableInstanceId>(&value.target());
                           return owner != nullptr && *owner == id;
                       }),
        m_state.m_property_overrides.end());
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeWorld::create_interactable_quantity(const core::InteractableDefinitionId& definition_id,
                                           std::uint64_t quantity,
                                           core::compiled::InteractableLocation location,
                                           bool enabled, bool visible,
                                           InteractableRoomPresentationPolicy presentation)
{
    const auto* definition = m_project.find_interactable_definition(definition_id);
    if (definition == nullptr || quantity == 0 ||
        quantity > core::compiled::max_interactable_quantity ||
        !valid_interactable_location(location))
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(world_error(
            "runtime.invalid_interactable_quantity_create",
            "Create quantity requires a valid definition, positive quantity, and Location"));
    if (definition->stackable &&
        (!definition->features.empty() || !definition->inventories.empty()))
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
            world_error("runtime.invalid_interactable_stack_definition",
                        "Stackable Interactable definition owns identity-bearing children"));
    auto property_requirements =
        validate_interactable_property_requirements(m_project, *definition);
    if (!property_requirements)
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
            property_requirements.error());
    const auto saved_configurations = m_state.m_runtime_interactables;
    const auto saved_states = m_state.m_interactables;
    const auto saved_allocator = m_state.m_next_runtime_instance_id;
    const auto saved_random = m_state.random_state();
    InteractableQuantityMutation result{quantity, {}, {}, {}, {}};
    auto remaining = quantity;
    const auto limit =
        definition->stackable
            ? definition->stack_limit.value_or(core::compiled::max_interactable_quantity)
            : std::uint64_t{1};
    while (remaining != 0) {
        const auto granted = std::min(remaining, limit);
        auto allocated = allocate_interactable_instance_id();
        if (!allocated) {
            m_state.m_runtime_interactables = saved_configurations;
            m_state.m_interactables = saved_states;
            m_state.m_next_runtime_instance_id = saved_allocator;
            m_state.seed_random(saved_random);
            return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
                allocated.error());
        }
        const auto id = *allocated.value_if();
        m_state.m_runtime_interactables.push_back(core::RuntimeInteractableConfiguration{
            id, false, core::CompiledInteractableConfigurationSource{definition_id}, std::nullopt,
            core::RuntimeInstanceProvenance{core::RuntimeInstanceProvenanceKind::CompiledDefinition,
                                            std::nullopt, std::nullopt},
            *definition, std::nullopt});
        m_state.m_interactables.push_back(core::InteractableState{
            id, core::compiled::UnplacedLocation{}, enabled, visible, granted, std::nullopt});
        auto moved = move_interactable(id, location, presentation);
        if (!moved) {
            m_state.m_runtime_interactables = saved_configurations;
            m_state.m_interactables = saved_states;
            m_state.m_next_runtime_instance_id = saved_allocator;
            m_state.seed_random(saved_random);
            return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
                moved.error());
        }
        result.created.push_back(id);
        result.surviving.push_back(id);
        remaining -= granted;
    }
    return core::Result<InteractableQuantityMutation, core::Diagnostics>::success(
        std::move(result));
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeWorld::split_interactable_quantity(const core::InteractableInstanceId& source,
                                          std::uint64_t quantity)
{
    auto* state = find_record(m_state.m_interactables, source);
    const auto* record = find_record(m_state.m_runtime_interactables, source);
    const auto origin = record != nullptr ? interactable_origin_definition(*record) : std::nullopt;
    const auto* definition = origin ? m_project.find_interactable_definition(*origin) : nullptr;
    if (state == nullptr || definition == nullptr || !definition->stackable || quantity == 0 ||
        quantity >= state->quantity)
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(world_error(
            "runtime.invalid_interactable_quantity_split",
            "Split requires a live stackable Interactable and a smaller positive quantity"));
    const auto saved_configurations = m_state.m_runtime_interactables;
    const auto saved_states = m_state.m_interactables;
    const auto saved_overrides = m_state.m_property_overrides;
    const auto saved_allocator = m_state.m_next_runtime_instance_id;
    const auto location = state->location;
    auto cloned = clone_interactable_quantity_instance(source, quantity, location);
    if (!cloned) {
        m_state.m_runtime_interactables = saved_configurations;
        m_state.m_interactables = saved_states;
        m_state.m_property_overrides = saved_overrides;
        m_state.m_next_runtime_instance_id = saved_allocator;
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
            cloned.error());
    }
    state = find_record(m_state.m_interactables, source);
    state->quantity -= quantity;
    const auto id = *cloned.value_if();
    return core::Result<InteractableQuantityMutation, core::Diagnostics>::success(
        InteractableQuantityMutation{quantity, {source, id}, {source}, {id}, {}});
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeWorld::merge_interactable_quantities(const core::InteractableInstanceId& receiver,
                                            const core::InteractableInstanceId& donor)
{
    auto* target = find_record(m_state.m_interactables, receiver);
    const auto* source = interactable_state(donor);
    const auto* record = find_record(m_state.m_runtime_interactables, receiver);
    const auto origin = record != nullptr ? interactable_origin_definition(*record) : std::nullopt;
    const auto* definition = origin ? m_project.find_interactable_definition(*origin) : nullptr;
    if (target == nullptr || source == nullptr || receiver == donor || definition == nullptr ||
        !definition->stackable || target->location != source->location ||
        !interactable_quantity_compatible(receiver, donor))
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
            world_error("runtime.incompatible_interactable_quantities",
                        "Merge requires compatible live stackable Interactable Instances"));
    const auto limit = definition->stack_limit.value_or(core::compiled::max_interactable_quantity);
    if (source->quantity > limit - target->quantity)
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
            world_error("runtime.interactable_stack_limit_exceeded",
                        "Merged quantity would exceed the Interactable Stack limit"));
    const auto moved = source->quantity;
    target->quantity += moved;
    erase_interactable_quantity_instance(donor);
    return core::Result<InteractableQuantityMutation, core::Diagnostics>::success(
        InteractableQuantityMutation{moved, {receiver}, {receiver}, {}, {donor}});
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeWorld::transfer_interactable_quantity(const core::InteractableInstanceId& source,
                                             std::uint64_t quantity,
                                             core::compiled::InteractableLocation location)
{
    auto* state = find_record(m_state.m_interactables, source);
    const auto* record = find_record(m_state.m_runtime_interactables, source);
    const auto origin = record != nullptr ? interactable_origin_definition(*record) : std::nullopt;
    const auto* definition = origin ? m_project.find_interactable_definition(*origin) : nullptr;
    if (state == nullptr || definition == nullptr || quantity == 0 || quantity > state->quantity ||
        !valid_interactable_location(location) || (!definition->stackable && quantity != 1))
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
            world_error("runtime.invalid_interactable_quantity_transfer",
                        "Transfer quantity, source, or target Location is invalid"));
    if (state->location == location)
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::success(
            InteractableQuantityMutation{quantity, {source}, {}, {}, {}});
    if (quantity == state->quantity) {
        state->location = std::move(location);
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::success(
            InteractableQuantityMutation{quantity, {source}, {source}, {}, {}});
    }
    const auto saved_configurations = m_state.m_runtime_interactables;
    const auto saved_states = m_state.m_interactables;
    const auto saved_overrides = m_state.m_property_overrides;
    const auto saved_allocator = m_state.m_next_runtime_instance_id;
    auto cloned = clone_interactable_quantity_instance(source, quantity, std::move(location));
    if (!cloned) {
        m_state.m_runtime_interactables = saved_configurations;
        m_state.m_interactables = saved_states;
        m_state.m_property_overrides = saved_overrides;
        m_state.m_next_runtime_instance_id = saved_allocator;
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
            cloned.error());
    }
    state = find_record(m_state.m_interactables, source);
    state->quantity -= quantity;
    const auto id = *cloned.value_if();
    return core::Result<InteractableQuantityMutation, core::Diagnostics>::success(
        InteractableQuantityMutation{quantity, {source, id}, {source}, {id}, {}});
}

core::Result<std::uint64_t, core::Diagnostics>
RuntimeWorld::aggregate_interactable_quantity(const InteractableQuantityFilter& filter) const
{
    std::uint64_t quantity = 0;
    for (const auto& state : m_state.m_interactables) {
        if (!interactable_quantity_matches(state, filter))
            continue;
        if (state.quantity > core::compiled::max_interactable_quantity - quantity)
            return core::Result<std::uint64_t, core::Diagnostics>::failure(
                world_error("runtime.interactable_quantity_overflow",
                            "Aggregate Interactable quantity exceeds the portable range"));
        quantity += state.quantity;
    }
    return core::Result<std::uint64_t, core::Diagnostics>::success(quantity);
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeWorld::consume_interactable_quantity(const core::InteractableInstanceId& instance,
                                            std::uint64_t quantity)
{
    auto* state = find_record(m_state.m_interactables, instance);
    if (state == nullptr || quantity == 0 || quantity > state->quantity)
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
            world_error("runtime.invalid_interactable_quantity",
                        "Consume quantity exceeds the live Interactable Instance"));
    if (quantity == state->quantity) {
        erase_interactable_quantity_instance(instance);
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::success(
            InteractableQuantityMutation{quantity, {}, {}, {}, {instance}});
    }
    const auto* record = find_record(m_state.m_runtime_interactables, instance);
    const auto origin = record != nullptr ? interactable_origin_definition(*record) : std::nullopt;
    const auto* definition = origin ? m_project.find_interactable_definition(*origin) : nullptr;
    if (definition == nullptr || !definition->stackable)
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
            world_error("runtime.invalid_interactable_quantity",
                        "Non-stackable Interactable quantity cannot be partially consumed"));
    state->quantity -= quantity;
    return core::Result<InteractableQuantityMutation, core::Diagnostics>::success(
        InteractableQuantityMutation{quantity, {instance}, {instance}, {}, {}});
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeWorld::consume_interactable_quantity(const InteractableQuantityFilter& filter,
                                            std::uint64_t quantity)
{
    if (quantity == 0)
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(world_error(
            "runtime.invalid_interactable_quantity", "Consume quantity must be positive"));
    std::vector<core::InteractableInstanceId> matches;
    for (const auto& state : m_state.m_interactables)
        if (interactable_quantity_matches(state, filter))
            matches.push_back(state.interactable);
    std::ranges::sort(matches, {}, [](const auto& id) { return id.text(); });
    if (matches.empty())
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
            world_error("runtime.insufficient_interactable_quantity",
                        "No matching Interactable quantity is available"));
    for (const auto& id : matches)
        if (!interactable_quantity_compatible(matches.front(), id))
            return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
                world_error("runtime.ambiguous_interactable_quantity_state",
                            "Aggregate mutation matches multiple semantic compatibility classes"));
    auto available = aggregate_interactable_quantity(filter);
    if (!available || *available.value_if() < quantity)
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
            available ? world_error("runtime.insufficient_interactable_quantity",
                                    "Matching Interactables do not contain the requested quantity")
                      : available.error());
    const auto saved_configurations = m_state.m_runtime_interactables;
    const auto saved_states = m_state.m_interactables;
    const auto saved_overrides = m_state.m_property_overrides;
    InteractableQuantityMutation result{quantity, {}, {}, {}, {}};
    auto remaining = quantity;
    for (const auto& id : matches) {
        const auto* state = interactable_state(id);
        if (state == nullptr)
            continue;
        const auto consumed = std::min(remaining, state->quantity);
        auto mutation = consume_interactable_quantity(id, consumed);
        if (!mutation) {
            m_state.m_runtime_interactables = saved_configurations;
            m_state.m_interactables = saved_states;
            m_state.m_property_overrides = saved_overrides;
            return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
                mutation.error());
        }
        const auto& applied = *mutation.value_if();
        result.surviving.insert(result.surviving.end(), applied.surviving.begin(),
                                applied.surviving.end());
        result.changed.insert(result.changed.end(), applied.changed.begin(), applied.changed.end());
        result.ended.insert(result.ended.end(), applied.ended.begin(), applied.ended.end());
        remaining -= consumed;
        if (remaining == 0)
            break;
    }
    return core::Result<InteractableQuantityMutation, core::Diagnostics>::success(
        std::move(result));
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeWorld::transfer_interactable_quantity(const InteractableQuantityFilter& filter,
                                             std::uint64_t quantity,
                                             core::compiled::InteractableLocation location)
{
    if (quantity == 0 || !valid_interactable_location(location))
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
            world_error("runtime.invalid_interactable_quantity_transfer",
                        "Aggregate transfer quantity or target Location is invalid"));
    std::vector<core::InteractableInstanceId> matches;
    for (const auto& state : m_state.m_interactables)
        if (interactable_quantity_matches(state, filter) && state.location != location)
            matches.push_back(state.interactable);
    std::ranges::sort(matches, {}, [](const auto& id) { return id.text(); });
    if (matches.empty())
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
            world_error("runtime.insufficient_interactable_quantity",
                        "No matching Interactable quantity is available for transfer"));
    for (const auto& id : matches)
        if (!interactable_quantity_compatible(matches.front(), id))
            return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
                world_error("runtime.ambiguous_interactable_quantity_state",
                            "Aggregate transfer matches multiple semantic compatibility classes"));
    std::uint64_t available = 0;
    for (const auto& id : matches) {
        const auto* state = interactable_state(id);
        if (state == nullptr)
            continue;
        if (state->quantity > core::compiled::max_interactable_quantity - available)
            return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
                world_error("runtime.interactable_quantity_overflow",
                            "Matching Interactable quantity exceeds the portable range"));
        available += state->quantity;
    }
    if (available < quantity)
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
            world_error("runtime.insufficient_interactable_quantity",
                        "Matching Interactables do not contain the requested transfer quantity"));
    const auto saved_configurations = m_state.m_runtime_interactables;
    const auto saved_states = m_state.m_interactables;
    const auto saved_overrides = m_state.m_property_overrides;
    const auto saved_allocator = m_state.m_next_runtime_instance_id;
    const auto saved_random = m_state.random_state();
    InteractableQuantityMutation result{quantity, {}, {}, {}, {}};
    auto remaining = quantity;
    for (const auto& id : matches) {
        const auto* state = interactable_state(id);
        if (state == nullptr)
            continue;
        const auto moved = std::min(remaining, state->quantity);
        auto mutation = transfer_interactable_quantity(id, moved, location);
        if (!mutation) {
            m_state.m_runtime_interactables = saved_configurations;
            m_state.m_interactables = saved_states;
            m_state.m_property_overrides = saved_overrides;
            m_state.m_next_runtime_instance_id = saved_allocator;
            m_state.seed_random(saved_random);
            return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
                mutation.error());
        }
        const auto& applied = *mutation.value_if();
        result.surviving.insert(result.surviving.end(), applied.surviving.begin(),
                                applied.surviving.end());
        result.changed.insert(result.changed.end(), applied.changed.begin(), applied.changed.end());
        result.created.insert(result.created.end(), applied.created.begin(), applied.created.end());
        remaining -= moved;
        if (remaining == 0)
            break;
    }
    return core::Result<InteractableQuantityMutation, core::Diagnostics>::success(
        std::move(result));
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeWorld::add_interactable_quantity(const core::InteractableDefinitionId& definition_id,
                                        std::uint64_t quantity,
                                        core::compiled::InteractableLocation location)
{
    const auto* definition = m_project.find_interactable_definition(definition_id);
    if (definition == nullptr || !definition->stackable || quantity == 0 ||
        quantity > core::compiled::max_interactable_quantity ||
        !valid_interactable_location(location))
        return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(world_error(
            "runtime.invalid_interactable_quantity_add",
            "Add Quantity requires a stackable definition, positive quantity, and valid Location"));
    const auto saved_configurations = m_state.m_runtime_interactables;
    const auto saved_states = m_state.m_interactables;
    const auto saved_overrides = m_state.m_property_overrides;
    const auto saved_allocator = m_state.m_next_runtime_instance_id;
    const auto limit = definition->stack_limit.value_or(core::compiled::max_interactable_quantity);
    InteractableQuantityMutation result{quantity, {}, {}, {}, {}};
    std::vector<core::InteractableInstanceId> candidates;
    for (const auto& state : m_state.m_interactables)
        if (state.location == location && state.quantity < limit &&
            default_interactable_quantity_state(state.interactable, *definition))
            candidates.push_back(state.interactable);
    std::ranges::sort(candidates, {}, [](const auto& id) { return id.text(); });
    auto remaining = quantity;
    for (const auto& id : candidates) {
        auto* state = find_record(m_state.m_interactables, id);
        const auto moved = std::min(remaining, limit - state->quantity);
        state->quantity += moved;
        remaining -= moved;
        if (moved != 0) {
            result.surviving.push_back(id);
            result.changed.push_back(id);
        }
        if (remaining == 0)
            break;
    }
    if (remaining != 0) {
        auto created = create_interactable_quantity(definition_id, remaining, location);
        if (!created) {
            m_state.m_runtime_interactables = saved_configurations;
            m_state.m_interactables = saved_states;
            m_state.m_property_overrides = saved_overrides;
            m_state.m_next_runtime_instance_id = saved_allocator;
            return core::Result<InteractableQuantityMutation, core::Diagnostics>::failure(
                created.error());
        }
        const auto& applied = *created.value_if();
        result.surviving.insert(result.surviving.end(), applied.surviving.begin(),
                                applied.surviving.end());
        result.created.insert(result.created.end(), applied.created.begin(), applied.created.end());
    }
    std::ranges::sort(result.surviving, {}, [](const auto& id) { return id.text(); });
    std::ranges::sort(result.changed, {}, [](const auto& id) { return id.text(); });
    return core::Result<InteractableQuantityMutation, core::Diagnostics>::success(
        std::move(result));
}

core::Result<void, core::Diagnostics>
RuntimeWorld::move_character(const core::CharacterId& id, core::CharacterWorldLocation location)
{
    auto found = std::find_if(m_state.m_character_world.begin(), m_state.m_character_world.end(),
                              [&](const auto& value) { return value.character == id; });
    if (found == m_state.m_character_world.end())
        return core::Result<void, core::Diagnostics>::failure(
            world_error("runtime.unknown_character", "Character Gameplay Instance is not live"));
    if (const auto* room = std::get_if<core::compiled::RoomLocation>(&location);
        room != nullptr && resolved_configuration(room->room) == nullptr)
        return core::Result<void, core::Diagnostics>::failure(world_error(
            "runtime.invalid_character_location", "Character Room Location is unresolved"));
    found->location = std::move(location);
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeWorld::set_character_enabled(const core::CharacterId& id, bool enabled)
{
    auto found = std::find_if(m_state.m_character_world.begin(), m_state.m_character_world.end(),
                              [&](const auto& value) { return value.character == id; });
    if (found == m_state.m_character_world.end())
        return core::Result<void, core::Diagnostics>::failure(
            world_error("runtime.unknown_character", "Character Gameplay Instance is not live"));
    found->enabled = enabled;
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeWorld::set_character_visible(const core::CharacterId& id, bool visible)
{
    auto found = std::find_if(m_state.m_character_world.begin(), m_state.m_character_world.end(),
                              [&](const auto& value) { return value.character == id; });
    if (found == m_state.m_character_world.end())
        return core::Result<void, core::Diagnostics>::failure(
            world_error("runtime.unknown_character", "Character Gameplay Instance is not live"));
    found->visible = visible;
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeWorld::move_interactable(const core::InteractableInstanceId& id,
                                const core::compiled::RoomLocation& location,
                                const DropMoveRequest& drop)
{
    auto found =
        std::ranges::find(m_state.m_interactables, id, &core::InteractableState::interactable);
    const auto reject = [](std::string message) {
        return core::Result<void, core::Diagnostics>::failure(
            world_error("runtime.drop_rejected", std::move(message)));
    };
    if (found == m_state.m_interactables.end() || !resolved_configuration(location.room))
        return reject("Drop requires a live Interactable and destination Room");
    const auto* spatial = m_project.spatial();
    if (!spatial || !drop.evaluated_matrix)
        return reject("Drop requires evaluated Stage data");
    const auto* configuration = resolved_configuration(location.room);
    const auto* claims =
        core::room_configuration_drop_surfaces(*spatial, location.room, configuration);
    const auto* mounts = core::room_configuration_mounts(*spatial, location.room, configuration);
    if (!claims || claims->empty() || !mounts)
        return reject("Destination Room has no claimed Drop Surface");
    if ((drop.target && !drop.claim_index) ||
        (drop.claim_index && *drop.claim_index >= claims->size()))
        return reject("Explicit Drop must identify a claimed surface");

    // Every candidate starts from the same session state. Only the selected
    // candidate's final RNG state is committed, together with the Location.
    for (std::size_t i = 0; i < claims->size(); ++i) {
        if (drop.claim_index && *drop.claim_index != i)
            continue;
        const auto& claim = (*claims)[i];
        const auto mount = std::ranges::find(*mounts, claim.mount, &core::RoomStageMount::slot);
        if (mount == mounts->end())
            continue;
        const auto durable_key = core::normalize_configured_room_mount(
            *spatial, core::RoomPresentationOwner{location.room}, *mount);
        const auto stage = std::ranges::find_if(drop.stages.stages, [&](const auto& candidate) {
            if (candidate.stage != mount->stage)
                return false;
            if (candidate.key == durable_key)
                return true;
            const auto* owner =
                std::get_if<core::CurrentRoomPresentationOwner>(&candidate.key.owner);
            return owner && owner->room == location.room && candidate.key.slot == claim.mount &&
                   std::holds_alternative<core::RoomPresentationOwner>(durable_key.owner);
        });
        if (stage == drop.stages.stages.end())
            continue;
        const auto node = std::ranges::find_if(stage->nodes, [&](const auto& candidate) {
            return candidate.key.address == claim.node;
        });
        if (node == stage->nodes.end() || !core::stage_node_visible(*stage, *node))
            continue;
        const auto surface = std::ranges::find_if(node->attachments, [](const auto& attachment) {
            return std::holds_alternative<core::DropSurface>(attachment);
        });
        if (surface == node->attachments.end())
            continue;
        const auto matrix = drop.evaluated_matrix(node->occurrence);
        if (!matrix)
            continue;
        const auto anchor =
            [&](const core::StageNodeAddress& address) -> std::optional<core::Mat4> {
            const auto target = std::ranges::find_if(stage->nodes, [&](const auto& candidate) {
                return candidate.key.address == address;
            });
            if (target == stage->nodes.end())
                return std::nullopt;
            return drop.evaluated_matrix(target->occurrence);
        };
        const auto sampled =
            core::sample_drop_surface(std::get<core::DropSurface>(*surface), *matrix, node->canvas,
                                      m_state.random_state(), drop.masks, anchor, drop.target);
        if (!sampled)
            continue;
        const auto& value = sampled.value();
        found->location = location;
        found->dynamic_room_occurrence = core::InteractableState::DynamicRoomOccurrence{
            location.room,
            core::StageRootDropPlacement{durable_key, value.position, value.rotation, value.scale,
                                         value.painter_order, value.zpos}};
        m_state.seed_random(value.random_state);
        return core::Result<void, core::Diagnostics>::success();
    }
    return reject("No claimed Drop Surface admitted the requested placement");
}

core::Result<void, core::Diagnostics>
RuntimeWorld::move_interactable(const core::InteractableInstanceId& id,
                                core::compiled::InteractableLocation location,
                                InteractableRoomPresentationPolicy presentation,
                                const std::optional<core::DropSelection>& selection)
{
    auto found = std::find_if(m_state.m_interactables.begin(), m_state.m_interactables.end(),
                              [&](const auto& value) { return value.interactable == id; });
    if (found == m_state.m_interactables.end())
        return core::Result<void, core::Diagnostics>::failure(world_error(
            "runtime.unknown_interactable", "Interactable Gameplay Instance is not live"));
    std::optional<core::InteractableState::DynamicRoomOccurrence> dynamic_occurrence;
    if (selection && presentation != InteractableRoomPresentationPolicy::Drop)
        return core::Result<void, core::Diagnostics>::failure(
            world_error("runtime.invalid_drop_selection", "Explicit target requires Drop policy"));
    if (presentation == InteractableRoomPresentationPolicy::Drop &&
        !std::holds_alternative<core::compiled::RoomLocation>(location))
        return core::Result<void, core::Diagnostics>::failure(
            world_error("runtime.invalid_drop_location", "Drop requires a Room Location"));
    if (const auto* room = std::get_if<core::compiled::RoomLocation>(&location)) {
        if (resolved_configuration(room->room) == nullptr)
            return core::Result<void, core::Diagnostics>::failure(
                world_error("runtime.invalid_interactable_location",
                            "Interactable Room Location is unresolved"));
        if (presentation != InteractableRoomPresentationPolicy::None) {
            const auto* spatial = m_project.spatial();
            const bool has_claims = [&] {
                if (!spatial)
                    return false;
                const auto* claims = core::room_configuration_drop_surfaces(
                    *spatial, room->room, resolved_configuration(room->room));
                return claims && !claims->empty();
            }();
            const auto resolved = presentation == InteractableRoomPresentationPolicy::Resolve
                                      ? resolve_interactable_room_placement(id, room->room)
                                      : std::nullopt;
            if (presentation == InteractableRoomPresentationPolicy::Drop ||
                (!resolved && has_claims)) {
                auto request = m_drop_move_source ? m_drop_move_source() : std::nullopt;
                if (!request)
                    return core::Result<void, core::Diagnostics>::failure(world_error(
                        "runtime.drop_unready", "Destination Drop Surface is not realized"));
                if (selection) {
                    request->claim_index = selection->claim_index;
                    request->target = selection->target;
                }
                return move_interactable(id, *room, *request);
            }
            if (!resolved)
                return core::Result<void, core::Diagnostics>::failure(
                    world_error("runtime.interactable_presentation_unresolved",
                                "Interactable Room move requires an authored occurrence, "
                                "explicit Stage slot, or Drop Surface"));
            if (resolved->source == InteractableRoomPlacementSource::Dynamic)
                dynamic_occurrence =
                    core::InteractableState::DynamicRoomOccurrence{room->room, resolved->placement};
        }
    }
    if (const auto* inventory = std::get_if<core::compiled::InventoryLocation>(&location)) {
        if (!has_inventory(inventory->inventory))
            return core::Result<void, core::Diagnostics>::failure(
                world_error("runtime.invalid_interactable_location",
                            "Interactable Inventory Location is unresolved"));
        std::vector<core::InteractableInstanceId> visited{id};
        auto owner = inventory_interactable_owner(inventory->inventory);
        while (owner) {
            if (std::find(visited.begin(), visited.end(), *owner) != visited.end())
                return core::Result<void, core::Diagnostics>::failure(world_error(
                    "runtime.inventory_cycle", "Inventory containment must be acyclic"));
            visited.push_back(*owner);
            const auto* owner_state = interactable_state(*owner);
            if (owner_state == nullptr)
                return core::Result<void, core::Diagnostics>::failure(
                    world_error("runtime.invalid_inventory_owner",
                                "Inventory owner has no live Interactable state"));
            const auto* owner_inventory =
                std::get_if<core::compiled::InventoryLocation>(&owner_state->location);
            owner = owner_inventory ? inventory_interactable_owner(owner_inventory->inventory)
                                    : std::nullopt;
        }
    }
    found->location = std::move(location);
    found->dynamic_room_occurrence = std::move(dynamic_occurrence);
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> RuntimeWorld::move_interactable_to_slot(
    const core::InteractableInstanceId& id, const core::RoomId& room,
    const core::StageMountSlotId& mount, const core::StageNodePath& node)
{
    const auto* spatial = m_project.spatial();
    const auto found =
        std::ranges::find(m_state.m_interactables, id, &core::InteractableState::interactable);
    if (!spatial || found == m_state.m_interactables.end() || !resolved_configuration(room))
        return core::Result<void, core::Diagnostics>::failure(world_error(
            "runtime.invalid_slot_move", "Slot relocation requires a live Interactable and Room"));
    const auto* mounts =
        core::room_configuration_mounts(*spatial, room, resolved_configuration(room));
    if (mounts) {
        const auto selected = std::ranges::find(*mounts, mount, &core::RoomStageMount::slot);
        if (selected != mounts->end()) {
            const auto claim =
                std::ranges::find(selected->slot_claims, node, &core::RoomStageSlotClaim::node);
            if (claim != selected->slot_claims.end() &&
                has_room_placement({room, claim->placement})) {
                found->location = core::compiled::RoomLocation{room};
                found->dynamic_room_occurrence =
                    core::InteractableState::DynamicRoomOccurrence{room, claim->placement};
                return core::Result<void, core::Diagnostics>::success();
            }
        }
    }
    return core::Result<void, core::Diagnostics>::failure(world_error(
        "runtime.invalid_slot_move", "Target slot must be claimed by the destination Room"));
}

core::Result<void, core::Diagnostics>
RuntimeWorld::set_interactable_enabled(const core::InteractableInstanceId& id, bool enabled)
{
    auto found = std::find_if(m_state.m_interactables.begin(), m_state.m_interactables.end(),
                              [&](const auto& value) { return value.interactable == id; });
    if (found == m_state.m_interactables.end())
        return core::Result<void, core::Diagnostics>::failure(world_error(
            "runtime.unknown_interactable", "Interactable Gameplay Instance is not live"));
    found->enabled = enabled;
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeWorld::set_interactable_visible(const core::InteractableInstanceId& id, bool visible)
{
    auto found = std::find_if(m_state.m_interactables.begin(), m_state.m_interactables.end(),
                              [&](const auto& value) { return value.interactable == id; });
    if (found == m_state.m_interactables.end())
        return core::Result<void, core::Diagnostics>::failure(world_error(
            "runtime.unknown_interactable", "Interactable Gameplay Instance is not live"));
    found->visible = visible;
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeWorld::commit_room_navigation(const core::RoomPresentationResolution& target,
                                     bool reset_continuous)
{
    if (resolved_configuration(target.view.room) == nullptr)
        return core::Result<void, core::Diagnostics>::failure(world_error(
            "runtime.unknown_room", "Navigation target Room Gameplay Instance is not live"));
    return m_state.commit_room_navigation(m_project, target, reset_continuous);
}

} // namespace noveltea::runtime
