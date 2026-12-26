#pragma once
#ifndef NOVELTEA_CORE_PROPERTY_RESOLVER_HPP
#define NOVELTEA_CORE_PROPERTY_RESOLVER_HPP

#include "noveltea/core/property.hpp"
#include "noveltea/core/result.hpp"

namespace noveltea::core {

class CompiledProject;
class SessionState;

class PropertyResolver {
public:
    PropertyResolver(const CompiledProject& project, SessionState& state) noexcept
        : m_project(project), m_state(state)
    {
    }

    [[nodiscard]] Result<PropertyLookupResult, Diagnostics>
    get_global(const PropertyId& property) const;
    [[nodiscard]] Result<void, Diagnostics> set_global(const PropertyId& property,
                                                       RuntimeValue value);
    [[nodiscard]] Result<void, Diagnostics> unset_global(const PropertyId& property);
    [[nodiscard]] Result<void, Diagnostics>
    validate_global_write(const PropertyId& property,
                          const std::optional<RuntimeValue>& value) const;

    [[nodiscard]] Result<PropertyLookupResult, Diagnostics> get(const PropertyOwnerRef& owner,
                                                                const PropertyId& property) const;
    [[nodiscard]] Result<void, Diagnostics> set(PropertyOwnerRef owner, const PropertyId& property,
                                                RuntimeValue value);
    [[nodiscard]] Result<void, Diagnostics> unset(const PropertyOwnerRef& owner,
                                                  const PropertyId& property);
    [[nodiscard]] Result<void, Diagnostics>
    validate_write(const PropertyOwnerRef& owner, const PropertyId& property,
                   const std::optional<RuntimeValue>& value) const;

private:
    [[nodiscard]] Result<PropertyOverride, Diagnostics>
    prepare_global_override(const PropertyId& property, RuntimeValue value) const;
    [[nodiscard]] Result<PropertyOverride, Diagnostics>
    prepare_override(const PropertyOwnerRef& owner, const PropertyId& property,
                     RuntimeValue value) const;
    [[nodiscard]] Result<const PropertyDefinition*, Diagnostics>
    validate_global(const PropertyId& property) const;
    [[nodiscard]] Result<std::optional<PropertyDefinition>, Diagnostics>
    validate_identity(const PropertyOwnerRef& owner, const PropertyId& property) const;
    [[nodiscard]] bool owner_exists(const PropertyOwnerRef& owner) const noexcept;

    const CompiledProject& m_project;
    SessionState& m_state;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_PROPERTY_RESOLVER_HPP
