#pragma once
#ifndef NOVELTEA_CORE_PROPERTY_HPP
#define NOVELTEA_CORE_PROPERTY_HPP

#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/domain_ids.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/runtime_value.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace noveltea::core {

enum class PropertyScope : std::uint8_t {
    Global,
    Identity
};

struct GlobalPropertyTarget {
    bool operator==(const GlobalPropertyTarget&) const = default;
};
using PropertyTargetRef =
    std::variant<GlobalPropertyTarget, RoomId, CharacterId, InteractableInstanceId, RoomFeatureRef,
                 InteractableFeatureRef>;

struct BooleanPropertyType {};
struct IntegerPropertyType {};
struct NumberPropertyType {};
struct StringPropertyType {};
struct MessagePropertyType {};
struct EnumPropertyType {
    std::vector<std::string> values;
};
using PropertyValueType = std::variant<BooleanPropertyType, IntegerPropertyType, NumberPropertyType,
                                       StringPropertyType, MessagePropertyType, EnumPropertyType>;

struct PropertyDefinitionInput {
    PropertyId id;
    PropertyValueType value_type;
    bool nullable;
    std::optional<RuntimeValue> default_value;
    PropertyScope scope;
    std::vector<PropertyOwnerKind> allowed_owners;
    std::optional<PropertyOwnerRef> exact_owner{};
    std::string label{};
    std::string description{};
};

class PropertyDefinition {
public:
    PropertyDefinition() = delete;
    [[nodiscard]] const PropertyId& id() const noexcept { return m_id; }
    [[nodiscard]] const PropertyValueType& value_type() const noexcept { return m_value_type; }
    [[nodiscard]] bool nullable() const noexcept { return m_nullable; }
    [[nodiscard]] const std::optional<RuntimeValue>& default_value() const noexcept
    {
        return m_default_value;
    }
    [[nodiscard]] PropertyScope scope() const noexcept { return m_scope; }
    [[nodiscard]] bool is_global() const noexcept { return m_scope == PropertyScope::Global; }
    [[nodiscard]] const std::vector<PropertyOwnerKind>& allowed_owners() const noexcept
    {
        return m_allowed_owners;
    }
    [[nodiscard]] const std::optional<PropertyOwnerRef>& exact_owner() const noexcept
    {
        return m_exact_owner;
    }
    [[nodiscard]] const std::string& label() const noexcept { return m_label; }
    [[nodiscard]] const std::string& description() const noexcept { return m_description; }

private:
    friend Result<PropertyDefinition, Diagnostics>
        make_property_definition(PropertyDefinitionInput);
    explicit PropertyDefinition(PropertyDefinitionInput input);
    PropertyId m_id;
    PropertyValueType m_value_type;
    bool m_nullable;
    std::optional<RuntimeValue> m_default_value;
    PropertyScope m_scope;
    std::vector<PropertyOwnerKind> m_allowed_owners;
    std::optional<PropertyOwnerRef> m_exact_owner;
    std::string m_label;
    std::string m_description;
};

class PropertyAssignment {
public:
    PropertyAssignment() = delete;
    [[nodiscard]] const PropertyId& property_id() const noexcept { return m_property_id; }
    [[nodiscard]] const RuntimeValue& value() const noexcept { return m_value; }
    [[nodiscard]] const RuntimeValue& assigned_value() const noexcept { return m_value; }

private:
    friend Result<PropertyAssignment, Diagnostics>
    make_property_assignment(PropertyOwnerKind, const PropertyDefinition&, RuntimeValue);
    PropertyAssignment(PropertyId property_id, RuntimeValue value)
        : m_property_id(std::move(property_id)), m_value(std::move(value))
    {
    }
    PropertyId m_property_id;
    RuntimeValue m_value;
};

class PropertyOverride {
public:
    PropertyOverride() = delete;
    [[nodiscard]] const PropertyTargetRef& target() const noexcept { return m_target; }
    [[nodiscard]] const PropertyId& property_id() const noexcept { return m_property_id; }
    [[nodiscard]] const RuntimeValue& value() const noexcept { return m_value; }
    [[nodiscard]] const RuntimeValue& override_value() const noexcept { return m_value; }

private:
    friend Result<PropertyOverride, Diagnostics>
    make_property_override(PropertyTargetRef, const PropertyDefinition&, RuntimeValue);
    friend Result<PropertyOverride, Diagnostics>
        make_dynamic_property_override(PropertyTargetRef, PropertyId, RuntimeValue);
    PropertyOverride(PropertyTargetRef target, PropertyId property_id, RuntimeValue value)
        : m_target(std::move(target)), m_property_id(std::move(property_id)),
          m_value(std::move(value))
    {
    }
    PropertyTargetRef m_target;
    PropertyId m_property_id;
    RuntimeValue m_value;
};

struct MissingPropertyValue {
    PropertyTargetRef target;
    PropertyId property_id;
};
using PropertyLookupResult = std::variant<RuntimeValue, MissingPropertyValue>;

[[nodiscard]] PropertyOwnerKind property_owner_kind(const PropertyOwnerRef& owner) noexcept;

[[nodiscard]] PropertyTargetRef property_target(const PropertyOwnerRef& owner);

[[nodiscard]] std::optional<PropertyOwnerRef>
property_target_owner(const PropertyTargetRef& target) noexcept;

[[nodiscard]] std::optional<PropertyOwnerKind>
property_target_owner_kind(const PropertyTargetRef& target) noexcept;

[[nodiscard]] inline bool runtime_value_is_finite(const RuntimeValue& value) noexcept
{
    const auto* number = std::get_if<double>(&value);
    return number == nullptr || std::isfinite(*number);
}

[[nodiscard]] bool property_value_matches(const PropertyDefinition& definition,
                                          const RuntimeValue& value) noexcept;

[[nodiscard]] Result<PropertyDefinition, Diagnostics>
make_property_definition(PropertyDefinitionInput input);

[[nodiscard]] Result<PropertyAssignment, Diagnostics>
make_property_assignment(PropertyOwnerKind owner_kind, const PropertyDefinition& definition,
                         RuntimeValue value);

[[nodiscard]] Result<PropertyOverride, Diagnostics>
make_property_override(PropertyTargetRef target, const PropertyDefinition& definition,
                       RuntimeValue value);

[[nodiscard]] inline Result<PropertyOverride, Diagnostics>
make_dynamic_property_override(PropertyTargetRef target, PropertyId property, RuntimeValue value)
{
    if (!runtime_value_is_finite(value))
        return Result<PropertyOverride, Diagnostics>::failure(Diagnostics{
            Diagnostic{.code = "domain.invalid_dynamic_property_override",
                       .message = "Dynamic Property values must be finite scalar RuntimeValues"}});
    return Result<PropertyOverride, Diagnostics>::success(
        PropertyOverride(std::move(target), std::move(property), std::move(value)));
}

} // namespace noveltea::core

#endif // NOVELTEA_CORE_PROPERTY_HPP
