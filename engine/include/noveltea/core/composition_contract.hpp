#pragma once
#ifndef NOVELTEA_CORE_COMPOSITION_CONTRACT_HPP
#define NOVELTEA_CORE_COMPOSITION_CONTRACT_HPP

#include "noveltea/core/compiled_types.hpp"
#include "noveltea/core/composition_value.hpp"
#include "noveltea/core/material_parameter_lut.hpp"
#include "noveltea/core/property.hpp"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace noveltea::core {

enum class CompositionInputKind {
    Boolean,
    Integer,
    Number,
    String,
    Enum,
    Color,
    Vec2,
    Vec3,
    Asset,
    Animation,
    Material,
    MotionTrack,
    TextStyle
};

struct CompositionInputType {
    CompositionInputKind kind;
    std::vector<std::string> enum_values = {};
    std::vector<compiled::AssetKind> allowed_kinds = {};
    std::vector<TextStyleId> allowed_styles = {};
    bool operator==(const CompositionInputType&) const = default;
};

using CompositionAssetKinds = std::map<AssetId, compiled::AssetKind>;

struct CompositionInput {
    CompositionInputType type;
    CompositionValue default_value;
    std::optional<std::string> label = std::nullopt;
    std::optional<std::string> group = std::nullopt;
    std::optional<double> min = std::nullopt;
    std::optional<double> max = std::nullopt;
    std::optional<double> step = std::nullopt;
    bool viewport_handle = false;
    bool operator==(const CompositionInput&) const = default;
};

using CompositionSignal = std::map<std::string, CompositionInputType>;

struct CompositionSurfaceExport {
    StageNodePath node;
    std::optional<std::string> export_name = std::nullopt;
    bool operator==(const CompositionSurfaceExport&) const = default;
};

struct CompositionContract {
    std::map<std::string, CompositionInput> inputs;
    std::map<std::string, CompositionSignal> signals;
    std::map<std::string, CompositionSurfaceExport> surfaces = {};
    bool operator==(const CompositionContract&) const = default;
};

using CompositionResponseEndpoint = std::variant<double, Vec2, Vec3, Color>;

struct CompositionResponseMapping {
    std::string input;
    std::array<double, 2> from = {0.0, 1.0};
    std::array<CompositionResponseEndpoint, 2> to = {0.0, 1.0};
    std::optional<MaterialCurveValue> curve = std::nullopt;
    bool operator==(const CompositionResponseMapping&) const = default;
};

struct CompositionBinding {
    std::string input;
    std::optional<CompositionResponseMapping> mapping = std::nullopt;
    CompositionBinding() = default;
    CompositionBinding(std::string name) : input(std::move(name)) {}
    CompositionBinding(const char* name) : input(name) {}
    CompositionBinding(CompositionResponseMapping map) : input(map.input), mapping(std::move(map))
    {
    }
    bool operator==(const CompositionBinding&) const = default;
};

// Keys name a local property, never a private descendant address.
// model.morphWeight.<key> selects a logical morph binding on the local Model.
using CompositionBindings = std::map<std::string, CompositionBinding>;

struct CompositionInputReference {
    std::string input;
    bool operator==(const CompositionInputReference&) const = default;
};
using CompositionPayloadSource = std::variant<CompositionValue, CompositionInputReference>;
struct CompositionSignalEmission {
    std::string name;
    std::map<std::string, CompositionPayloadSource> payload;
    bool operator==(const CompositionSignalEmission&) const = default;
};

[[nodiscard]] Result<CompositionInputs, Diagnostics>
resolve_composition_signal(const CompositionContract& contract, const CompositionInputs& inputs,
                           const CompositionSignalEmission& emission, std::string_view path = "",
                           const CompositionAssetKinds* assets = nullptr);

[[nodiscard]] Result<void, Diagnostics> validate_composition_type(const CompositionInputType& type,
                                                                  std::string_view path = "");
[[nodiscard]] Result<void, Diagnostics>
validate_composition_value(const CompositionInputType& type, const CompositionValue& value,
                           std::string_view path = "",
                           const CompositionAssetKinds* assets = nullptr);
[[nodiscard]] Result<void, Diagnostics>
validate_composition_contract(const CompositionContract& contract, std::string_view path = "",
                              const CompositionAssetKinds* assets = nullptr);
[[nodiscard]] Result<CompositionInputs, Diagnostics>
resolve_composition_inputs(const CompositionContract& contract, const CompositionInputs& mount = {},
                           const CompositionInputs& desired = {}, std::string_view path = "/inputs",
                           const CompositionAssetKinds* assets = nullptr);
[[nodiscard]] std::optional<CompositionInputType>
property_composition_type(const PropertyValueType& type);
// Null and Message values have no Composition equivalent.
[[nodiscard]] std::optional<CompositionValue> scalar_composition_value(const RuntimeValue& value);
[[nodiscard]] bool composition_type_assignable(const CompositionInputType& source,
                                               const CompositionInputType& destination);
[[nodiscard]] CompositionInputKind
composition_response_endpoint_kind(const CompositionResponseEndpoint& endpoint) noexcept;
[[nodiscard]] CompositionValue
composition_response_endpoint_value(const CompositionResponseEndpoint& endpoint) noexcept;
[[nodiscard]] double evaluate_material_curve(const MaterialCurveValue& curve, double t) noexcept;
[[nodiscard]] Result<void, Diagnostics>
validate_response_mapping(const CompositionResponseMapping& mapping,
                          const CompositionInputType& source_type, std::string_view path = "");
[[nodiscard]] std::optional<CompositionValue>
evaluate_response_mapping(const CompositionResponseMapping& mapping,
                          const CompositionValue& source) noexcept;
[[nodiscard]] std::string composition_pointer_child(std::string_view path, std::string_view key);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_COMPOSITION_CONTRACT_HPP
