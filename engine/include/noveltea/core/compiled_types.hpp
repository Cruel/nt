#pragma once
#ifndef NOVELTEA_CORE_COMPILED_TYPES_HPP
#define NOVELTEA_CORE_COMPILED_TYPES_HPP

#include "noveltea/core/domain_ids.hpp"
#include "noveltea/core/gameplay_references.hpp"
#include "noveltea/core/material_parameter_lut.hpp"

#include <array>
#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace noveltea::core::compiled {

struct Vector2 {
    double x;
    double y;
    bool operator==(const Vector2&) const = default;
};

struct NormalizedRect {
    double x;
    double y;
    double width;
    double height;
    bool operator==(const NormalizedRect&) const = default;
};

enum class PluralOperand : std::uint8_t {
    N,
    I,
    V,
    W,
    F,
    T,
    E
};

struct PluralRange {
    double minimum = 0.0;
    double maximum = 0.0;
};

struct PluralRelation {
    PluralOperand operand = PluralOperand::N;
    std::optional<std::uint64_t> modulo;
    bool negated = false;
    std::vector<PluralRange> ranges;
};

struct PluralRule {
    std::string category;
    std::vector<std::vector<PluralRelation>> alternatives;
};

struct LocaleNumberFormat {
    std::string decimal_separator = ".";
    std::string group_separator = ",";
    std::uint8_t primary_group_size = 3;
    std::uint8_t secondary_group_size = 3;
    std::array<std::string, 10> digits{"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"};
};

struct LocaleDefinition {
    std::string locale;
    std::optional<std::string> parent_locale;
    bool supported = false;
    std::string native_name;
    std::string display_name;
    bool right_to_left = false;
    std::vector<FontFamilyId> font_stack;
    std::vector<std::string> plural_categories{"other"};
    std::vector<PluralRule> plural_rules;
    LocaleNumberFormat number_format;
    std::optional<std::string> catalog_path;
};

enum class AssetKind : std::uint8_t {
    Image,
    Font,
    Audio,
    Video,
    Text,
    Data,
    Binary,
    Model
};

enum class ImageSampling : std::uint8_t {
    Linear,
    Nearest
};

struct InlineLayoutSource {
    std::string text;
};

struct AssetLayoutSource {
    AssetId asset;
};

using LayoutSource = std::variant<InlineLayoutSource, AssetLayoutSource>;

struct MaterialColorValue {
    double r = 1.0;
    double g = 1.0;
    double b = 1.0;
    double a = 1.0;
    bool operator==(const MaterialColorValue&) const = default;
};

using MaterialParameterValue =
    std::variant<double, std::array<double, 2>, std::array<double, 3>, std::array<double, 4>,
                 MaterialColorValue, std::int64_t, bool, MaterialCurveValue, MaterialGradientValue>;

inline constexpr std::int64_t material_int_exact_limit = 16'777'216;
[[nodiscard]] inline constexpr bool material_int_is_exact(std::int64_t value) noexcept
{
    return value >= -material_int_exact_limit && value <= material_int_exact_limit;
}

enum class MaterialParameterType : std::uint8_t {
    Float,
    Vec2,
    Vec3,
    Vec4,
    Color,
    Int,
    Bool,
    Curve,
    Gradient,
};

enum class MaterialApplicationStandardFacet : std::uint8_t {
    OccurrenceTime,
    PaintWidth,
    PaintHeight,
    ViewportWidth,
    ViewportHeight,
    CameraZoom,
};

struct MaterialApplicationLiteralSource {
    MaterialParameterValue value;
    bool operator==(const MaterialApplicationLiteralSource&) const = default;
};

struct MaterialApplicationPropertySource {
    PropertyId property;
    bool operator==(const MaterialApplicationPropertySource&) const = default;
};

struct MaterialApplicationStandardFacetSource {
    MaterialApplicationStandardFacet facet = MaterialApplicationStandardFacet::OccurrenceTime;
    bool operator==(const MaterialApplicationStandardFacetSource&) const = default;
};

using MaterialApplicationParameterSource =
    std::variant<MaterialApplicationLiteralSource, MaterialApplicationPropertySource,
                 MaterialApplicationStandardFacetSource>;

struct MaterialApplicationParameterOverride {
    std::string name;
    MaterialParameterType type = MaterialParameterType::Float;
    MaterialApplicationParameterSource source;
    bool operator==(const MaterialApplicationParameterOverride&) const = default;
};

struct MaterialApplicationTextureOverride {
    std::string name;
    AssetId source;
    bool operator==(const MaterialApplicationTextureOverride&) const = default;
};

// Samples a live Simulation Surface of the same Stage or Composition definition,
// or an explicitly exported surface on a local mounted Composition.
struct MaterialApplicationSimulationOverride {
    std::string name;
    StageNodePath node;
    std::optional<std::string> export_name = std::nullopt;
    std::uint8_t attachment = 0;
    bool linear = false;
    bool operator==(const MaterialApplicationSimulationOverride&) const = default;
};

struct MaterialApplication {
    MaterialId material;
    std::vector<MaterialApplicationParameterOverride> parameters;
    std::vector<MaterialApplicationTextureOverride> textures;
    // Only applications on Stage Nodes have these. On the wire they share the texture list.
    std::vector<MaterialApplicationSimulationOverride> simulations = {};
    bool operator==(const MaterialApplication&) const = default;
};

enum class SystemLayoutRole : std::uint8_t {
    Title,
    GameHud,
    PauseMenu,
    LoadMenu,
    SettingsMenu,
    Modal,
    DebugOverlay,
    SaveMenu,
    TextLog,
    CommandBuilder,
    SceneText,
    SceneChoice,
    Dialogue,
    Licenses
};

enum class AudioPurpose : std::uint8_t {
    Music,
    Ambience,
    Voice,
    SoundEffect,
    UiSound
};

enum class LayoutSlot : std::uint8_t {
    Hud,
    DialogueBox,
    Overlay,
    Custom
};

struct CharacterInteractionSubject {
    CharacterId character;
    bool operator==(const CharacterInteractionSubject&) const = default;
};

struct InteractableInteractionSubject {
    InteractableInstanceId interactable;
    bool operator==(const InteractableInteractionSubject&) const = default;
};

struct FeatureInteractionSubject {
    FeatureRef feature;
    bool operator==(const FeatureInteractionSubject&) const = default;
};

using InteractionSubject = std::variant<CharacterInteractionSubject, InteractableInteractionSubject,
                                        FeatureInteractionSubject>;

struct RoomHotspotOwnerRef {
    RoomId room;
    auto operator<=>(const RoomHotspotOwnerRef&) const = default;
};

struct InteractableHotspotOwnerRef {
    InteractableInstanceId interactable;
    auto operator<=>(const InteractableHotspotOwnerRef&) const = default;
};

using HotspotOwnerRef = std::variant<RoomHotspotOwnerRef, InteractableHotspotOwnerRef>;

using InteractableLocation = std::variant<InventoryLocation, UnplacedLocation, RoomLocation>;
using CharacterInitialWorldLocation = std::variant<UnplacedLocation, RoomLocation>;

} // namespace noveltea::core::compiled

namespace noveltea::core {
using CharacterWorldLocation = compiled::CharacterInitialWorldLocation;

enum class CharacterBlinkMode : std::uint8_t {
    Interval,
    RandomRange
};

struct CharacterBlinkTiming {
    CharacterBlinkMode mode = CharacterBlinkMode::Interval;
    std::uint64_t interval_ms = 0;
    std::uint64_t min_interval_ms = 0;
    std::uint64_t max_interval_ms = 0;
    double double_blink_chance = 0;
    bool operator==(const CharacterBlinkTiming&) const = default;
};
} // namespace noveltea::core

#endif // NOVELTEA_CORE_COMPILED_TYPES_HPP
