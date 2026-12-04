#pragma once

#include "noveltea/core/compiled_project.hpp"
#include "noveltea/math/geometry.hpp"

#include <map>
#include <string_view>

namespace noveltea::core {

using MotionTrackId = StrongId<struct MotionTrackIdTag>;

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
    MotionTrack
};

struct CompositionInputType {
    CompositionInputKind kind;
    std::vector<std::string> enum_values = {};
    std::vector<compiled::AssetKind> allowed_kinds = {};
    bool operator==(const CompositionInputType&) const = default;
};

using CompositionValue = std::variant<bool, std::int64_t, double, std::string, Color, Vec2, Vec3,
                                      AssetId, AnimationId, MaterialId, MotionTrackId>;
using CompositionInputs = std::map<std::string, CompositionValue>;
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

struct CompositionContract {
    std::map<std::string, CompositionInput> inputs;
    std::map<std::string, CompositionSignal> signals;
    bool operator==(const CompositionContract&) const = default;
};

// Keys name a local property, never a private descendant address.
using CompositionBindings = std::map<std::string, std::string>;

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
[[nodiscard]] bool composition_type_assignable(const CompositionInputType& source,
                                               const CompositionInputType& destination);
[[nodiscard]] std::string composition_pointer_child(std::string_view path, std::string_view key);

} // namespace noveltea::core
