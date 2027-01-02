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

inline constexpr std::size_t max_hud_contract_fields = 64;
inline constexpr std::size_t max_hud_contract_events = 64;
inline constexpr std::size_t max_hud_shape_depth = 16;
inline constexpr std::size_t max_hud_snapshot_bytes = 64 * 1024;
inline constexpr std::size_t max_hud_event_payload_bytes = 8 * 1024;
inline constexpr std::size_t max_hud_pending_events = 64;
inline constexpr std::size_t max_feed_contract_ports = 32;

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
    // Allowed only inside HUD Channel declarations (contract.hud), never persisted scopes.
    Any,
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

struct LayoutHudFieldDefinition {
    std::string id;
    LayoutStateShape shape;
    bool operator==(const LayoutHudFieldDefinition&) const = default;
};

struct LayoutHudEventFieldDefinition {
    std::string id;
    bool required = true;
    LayoutStateShape shape;
    bool operator==(const LayoutHudEventFieldDefinition&) const = default;
};

struct LayoutHudEventDefinition {
    std::string id;
    std::vector<LayoutHudEventFieldDefinition> fields;
    bool operator==(const LayoutHudEventDefinition&) const = default;
};

struct LayoutHudContract {
    std::vector<LayoutHudFieldDefinition> fields;
    std::vector<LayoutHudEventDefinition> events;
    bool operator==(const LayoutHudContract&) const = default;
};

struct LayoutFeedPortDefinition {
    std::string id;
    // Takes effect only when the connected Surface Output also consents.
    bool forward_input = false;
    bool operator==(const LayoutFeedPortDefinition&) const = default;
};

struct LayoutContract {
    std::vector<LayoutInputDefinition> inputs;
    std::vector<LayoutSignalDefinition> signals;
    std::optional<LayoutStateShape> state;
    std::optional<LayoutHudContract> hud;
    std::vector<LayoutFeedPortDefinition> feeds;
    [[nodiscard]] bool has_entries() const noexcept
    {
        return !inputs.empty() || !signals.empty() || state.has_value() || hud.has_value() ||
               !feeds.empty();
    }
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
                                             const PersistableValue& value, bool allow_any = false,
                                             std::size_t max_depth = 0) noexcept;

[[nodiscard]] bool layout_state_shape_valid(const LayoutStateShape& shape, bool allow_any = false,
                                            std::size_t max_depth = 0) noexcept;

[[nodiscard]] bool persistable_value_valid(const PersistableValue& value,
                                           std::size_t max_depth = max_hud_shape_depth) noexcept;

// Deterministic, endian- and formatting-independent logical byte accounting for native and Web:
// null=1, bool=1, integer=8, number=8, string=4+utf8_bytes, array=4+sum(items),
// object=4+sum(4+utf8_bytes(key)+value). Returns std::nullopt on overflow.
[[nodiscard]] std::optional<std::size_t>
persistable_value_logical_bytes(const PersistableValue& value) noexcept;

[[nodiscard]] bool layout_hud_contract_valid(const LayoutHudContract& hud,
                                             Diagnostics* diagnostics = nullptr,
                                             std::string_view path = "/contract/hud");

// Every declared field at its default, in contract order.
[[nodiscard]] PersistableValue layout_hud_defaults(const LayoutHudContract& hud);

// Replaces whole fields of a snapshot made by layout_hud_defaults. Names, shapes and the resulting
// snapshot size are all checked first, so a failure leaves the snapshot unchanged.
[[nodiscard]] Result<void, Diagnostics> apply_layout_hud_patch(const LayoutHudContract& hud,
                                                               PersistableValue& snapshot,
                                                               PersistableValue::Object patch);

// Lua cannot tell an empty array from an empty object, so an empty object in an Array field is
// rewritten as an empty array before validation.
[[nodiscard]] Result<void, Diagnostics> validate_layout_hud_event(const LayoutHudContract& hud,
                                                                  std::string_view event,
                                                                  PersistableValue& payload);

[[nodiscard]] bool layout_feed_contract_valid(const std::vector<LayoutFeedPortDefinition>& feeds,
                                              Diagnostics* diagnostics = nullptr,
                                              std::string_view path = "/contract/feeds");

[[nodiscard]] bool rml_has_camera_feed_element(std::string_view rml) noexcept;

// Checks literal <nt-camera-feed> attributes against declared feed ports and bounds.
// Dynamic bindings (data-attr-* or {{...}}) are admitted here and fail closed at runtime.
[[nodiscard]] bool validate_layout_camera_feed_rml(
    std::string_view rml, const std::vector<LayoutFeedPortDefinition>& feeds,
    Diagnostics* diagnostics = nullptr, std::string_view path = "/rml/sourceText");

[[nodiscard]] bool layout_contract_value_matches(const LayoutContractValueShape& shape,
                                                 const RuntimeValue& value) noexcept;

} // namespace noveltea::core

#endif // NOVELTEA_CORE_LAYOUT_CONTRACTS_HPP
