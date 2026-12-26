#pragma once
#ifndef NOVELTEA_CORE_RUNTIME_INSTANCE_HPP
#define NOVELTEA_CORE_RUNTIME_INSTANCE_HPP

#include "noveltea/core/compiled_project.hpp"

#include <algorithm>
#include <optional>
#include <variant>

namespace noveltea::core {

struct CompiledRoomConfigurationSource {
    RoomId room;
    auto operator<=>(const CompiledRoomConfigurationSource&) const = default;
};
struct CompiledCharacterConfigurationSource {
    CharacterId character;
    auto operator<=>(const CompiledCharacterConfigurationSource&) const = default;
};
struct CompiledInteractableConfigurationSource {
    InteractableDefinitionId definition;
    auto operator<=>(const CompiledInteractableConfigurationSource&) const = default;
};
struct ArchetypeConfigurationSource {
    ArchetypeId archetype;
    auto operator<=>(const ArchetypeConfigurationSource&) const = default;
};
using RuntimeConfigurationSource =
    std::variant<CompiledRoomConfigurationSource, CompiledCharacterConfigurationSource,
                 CompiledInteractableConfigurationSource, ArchetypeConfigurationSource>;

using GameplayInstanceRef = std::variant<RoomId, CharacterId, InteractableInstanceId>;

enum class RuntimeInstanceProvenanceKind : std::uint8_t {
    Declared,
    Archetype,
    CompiledDefinition,
    Clone,
};

struct RuntimeInstanceProvenance {
    RuntimeInstanceProvenanceKind kind = RuntimeInstanceProvenanceKind::Declared;
    std::optional<ArchetypeId> archetype;
    std::optional<GameplayInstanceRef> source_instance;
    bool operator==(const RuntimeInstanceProvenance&) const = default;
};

template<class Id, class Definition> struct RuntimeInstanceConfiguration {
    Id id;
    bool declared = false;
    RuntimeConfigurationSource birth_source;
    std::optional<RuntimeConfigurationSource> structural_override_source;
    RuntimeInstanceProvenance provenance;
    Definition birth_configuration;
    std::optional<Definition> structural_override;

    [[nodiscard]] const Definition& effective_configuration() const noexcept
    {
        return structural_override ? *structural_override : birth_configuration;
    }
};

struct RuntimeRoomExitTargetOverride {
    RoomExitId exit;
    RoomId target;
    bool operator==(const RuntimeRoomExitTargetOverride&) const = default;
};

struct RuntimeRoomConfiguration {
    RuntimeRoomConfiguration(
        RoomId id, bool declared, RuntimeConfigurationSource birth_source,
        std::optional<RuntimeConfigurationSource> structural_override_source,
        RuntimeInstanceProvenance provenance, compiled::RoomDefinition birth_configuration,
        std::optional<compiled::RoomDefinition> structural_override = std::nullopt,
        std::vector<RuntimeRoomExitTargetOverride> birth_exit_target_overrides = {},
        std::vector<RuntimeRoomExitTargetOverride> structural_override_exit_target_overrides = {},
        std::vector<RuntimeRoomExitTargetOverride> exit_target_overrides = {});
    ~RuntimeRoomConfiguration();
    RuntimeRoomConfiguration(const RuntimeRoomConfiguration&);
    RuntimeRoomConfiguration& operator=(const RuntimeRoomConfiguration&);
    RuntimeRoomConfiguration(RuntimeRoomConfiguration&&) noexcept;
    RuntimeRoomConfiguration& operator=(RuntimeRoomConfiguration&&) noexcept;

    RoomId id;
    bool declared = false;
    RuntimeConfigurationSource birth_source;
    std::optional<RuntimeConfigurationSource> structural_override_source;
    RuntimeInstanceProvenance provenance;
    compiled::RoomDefinition birth_configuration;
    std::optional<compiled::RoomDefinition> structural_override;
    std::vector<RuntimeRoomExitTargetOverride> birth_exit_target_overrides;
    std::vector<RuntimeRoomExitTargetOverride> structural_override_exit_target_overrides;
    std::vector<RuntimeRoomExitTargetOverride> exit_target_overrides;

    [[nodiscard]] const compiled::RoomDefinition& effective_configuration() const noexcept
    {
        return structural_override ? *structural_override : birth_configuration;
    }
};
using RuntimeCharacterConfiguration =
    RuntimeInstanceConfiguration<CharacterId, compiled::CharacterDefinition>;
using RuntimeInteractableConfiguration =
    RuntimeInstanceConfiguration<InteractableInstanceId, compiled::InteractableDefinition>;

[[nodiscard]] compiled::InteractableDefinition realize_declared_interactable_configuration(
    const compiled::InteractableDefinition& definition,
    const compiled::InteractableInstanceDeclaration& declaration);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_RUNTIME_INSTANCE_HPP
