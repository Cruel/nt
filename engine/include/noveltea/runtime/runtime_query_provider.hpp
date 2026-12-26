#pragma once
#ifndef NOVELTEA_RUNTIME_RUNTIME_QUERY_PROVIDER_HPP
#define NOVELTEA_RUNTIME_RUNTIME_QUERY_PROVIDER_HPP

#include "noveltea/core/compiled_types.hpp"
#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/layout_contracts.hpp"
#include "noveltea/core/property.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/runtime_capability_types.hpp"
#include "noveltea/runtime/runtime_identity.hpp"

#include <string>

namespace noveltea::runtime {

class RuntimeQueryProvider {
public:
    virtual ~RuntimeQueryProvider() = default;
    virtual void close() noexcept {}

    [[nodiscard]] virtual bool active(CapabilityGeneration generation) const noexcept = 0;
    [[nodiscard]] virtual core::Result<core::ProjectDefinitionSummary, core::Diagnostics>
    definition(core::ProjectDefinitionKind kind, std::string id) const = 0;
    [[nodiscard]] virtual core::Result<core::RuntimeValue, core::Diagnostics>
    global_property(const core::PropertyId& id) const = 0;
    [[nodiscard]] virtual core::Result<bool, core::Diagnostics>
    profile_unlocked(const core::UnlockId&) const
    {
        return core::Result<bool, core::Diagnostics>::failure(
            {core::Diagnostic{.code = "runtime.profile_unavailable",
                              .message = "No active Player Profile is available"}});
    }
    [[nodiscard]] virtual core::Result<core::PersistableValue, core::Diagnostics>
    profile_property(const core::ProfilePropertyId&) const
    {
        return core::Result<core::PersistableValue, core::Diagnostics>::failure(
            {core::Diagnostic{.code = "runtime.profile_unavailable",
                              .message = "No active Player Profile is available"}});
    }
    [[nodiscard]] virtual core::Result<core::LayoutStateShape, core::Diagnostics>
    profile_property_shape(const core::ProfilePropertyId&) const
    {
        return core::Result<core::LayoutStateShape, core::Diagnostics>::failure(
            {core::Diagnostic{.code = "runtime.profile_unavailable",
                              .message = "No active Player Profile is available"}});
    }
    [[nodiscard]] virtual core::Result<core::PropertyLookupResult, core::Diagnostics>
    global_property_lookup(const core::PropertyId& id) const
    {
        auto value = global_property(id);
        if (!value)
            return core::Result<core::PropertyLookupResult, core::Diagnostics>::failure(
                value.error());
        return core::Result<core::PropertyLookupResult, core::Diagnostics>::success(
            *value.value_if());
    }
    [[nodiscard]] virtual core::Result<core::PropertyLookupResult, core::Diagnostics>
    property(const core::PropertyOwnerRef& owner, const core::PropertyId& property) const = 0;
    [[nodiscard]] virtual core::Result<core::compiled::InteractableLocation, core::Diagnostics>
    interactable_location(const core::InteractableInstanceId& interactable) const = 0;
    [[nodiscard]] virtual core::Result<core::CharacterWorldLocation, core::Diagnostics>
    character_location(const core::CharacterId& character) const = 0;
};

} // namespace noveltea::runtime

#endif // NOVELTEA_RUNTIME_RUNTIME_QUERY_PROVIDER_HPP
