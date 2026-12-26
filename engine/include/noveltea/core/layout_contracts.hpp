#pragma once
#ifndef NOVELTEA_CORE_LAYOUT_CONTRACTS_HPP
#define NOVELTEA_CORE_LAYOUT_CONTRACTS_HPP

#include "noveltea/core/domain_ids.hpp"
#include "noveltea/core/property.hpp"
#include "noveltea/core/runtime_value.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace noveltea::core {

inline constexpr std::string_view inventory_layout_context_input = "noveltea-inventory";
inline constexpr std::string_view verb_menu_layout_subject_input = "noveltea-verb-menu-subject";

struct PersistableValue {
    using Array = std::vector<PersistableValue>;
    using Object = std::vector<std::pair<std::string, PersistableValue>>;
    using Value =
        std::variant<std::monostate, bool, std::int64_t, double, std::string, Array, Object>;

    Value value;
    PersistableValue() noexcept;
    PersistableValue(Value initial);
    bool operator==(const PersistableValue&) const = default;
};

// Avoid recursive implicit-default-construction checks in std::pair on Clang/libstdc++.
inline PersistableValue::PersistableValue() noexcept = default;
inline PersistableValue::PersistableValue(Value initial) : value(std::move(initial)) {}

enum class LayoutStateShapeType : std::uint8_t {
    Boolean,
    Integer,
    Number,
    String,
    Array,
    Object,
};

struct LayoutStateShape;

struct LayoutStateObjectField {
    std::string id;
    bool required = true;
    std::vector<LayoutStateShape> shape;
    bool operator==(const LayoutStateObjectField&) const = default;
};

struct LayoutStateShape {
    LayoutStateShapeType type = LayoutStateShapeType::Object;
    bool nullable = false;
    std::optional<PersistableValue> default_value;
    std::vector<LayoutStateShape> items;
    std::vector<LayoutStateObjectField> fields;
    bool operator==(const LayoutStateShape&) const = default;
};

enum class LayoutContractValueType : std::uint8_t {
    Boolean,
    Integer,
    Number,
    String,
};

struct LayoutContractValueShape {
    LayoutContractValueType type = LayoutContractValueType::String;
    bool nullable = false;
    auto operator<=>(const LayoutContractValueShape&) const = default;
};

struct LayoutInputDefinition {
    LayoutInputId id;
    LayoutContractValueShape shape;
    std::optional<RuntimeValue> default_value;
    bool operator==(const LayoutInputDefinition&) const = default;
};

struct LayoutSignalFieldDefinition {
    LayoutSignalFieldId id;
    LayoutContractValueShape shape;
    bool required = true;
    bool operator==(const LayoutSignalFieldDefinition&) const = default;
};

struct LayoutSignalDefinition {
    LayoutSignalId id;
    std::vector<LayoutSignalFieldDefinition> fields;
    bool operator==(const LayoutSignalDefinition&) const = default;
};

struct LayoutContract {
    std::vector<LayoutInputDefinition> inputs;
    std::vector<LayoutSignalDefinition> signals;
    std::optional<LayoutStateShape> state;
    bool operator==(const LayoutContract&) const = default;
};

enum class LayoutStandardFacet : std::uint8_t {
    RuntimeMode,
    CurrentRoom,
    GameplayPaused,
};

struct LayoutLiteralInput {
    RuntimeValue value;
    bool operator==(const LayoutLiteralInput&) const = default;
};

struct LayoutVariableBinding {
    PropertyId variable;
    bool operator==(const LayoutVariableBinding&) const = default;
};

struct LayoutPropertyBinding {
    PropertyTargetRef target;
    PropertyId property;
    bool operator==(const LayoutPropertyBinding&) const = default;
};

struct LayoutStandardFacetBinding {
    LayoutStandardFacet facet = LayoutStandardFacet::RuntimeMode;
    auto operator<=>(const LayoutStandardFacetBinding&) const = default;
};

using LayoutInputSource = std::variant<LayoutLiteralInput, LayoutVariableBinding,
                                       LayoutPropertyBinding, LayoutStandardFacetBinding>;

struct LayoutInputAssignment {
    LayoutInputId input;
    LayoutInputSource source;
    bool operator==(const LayoutInputAssignment&) const = default;
};

struct LayoutResolvedInput {
    LayoutInputId input;
    RuntimeValue value;
    bool operator==(const LayoutResolvedInput&) const = default;
};

struct LayoutSignalFieldValue {
    LayoutSignalFieldId field;
    RuntimeValue value;
    bool operator==(const LayoutSignalFieldValue&) const = default;
};

[[nodiscard]] bool persistable_value_matches(const LayoutStateShape& shape,
                                             const PersistableValue& value) noexcept;

[[nodiscard]] bool layout_state_shape_valid(const LayoutStateShape& shape) noexcept;

[[nodiscard]] bool layout_contract_value_matches(const LayoutContractValueShape& shape,
                                                 const RuntimeValue& value) noexcept;

} // namespace noveltea::core

#endif // NOVELTEA_CORE_LAYOUT_CONTRACTS_HPP
