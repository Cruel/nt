#pragma once

#include "noveltea/core/compiled_project.hpp"

#include <nlohmann/json_fwd.hpp>

#include <optional>
#include <string>
#include <vector>

namespace noveltea::core::compiled::wire {

// Structural boundary DTOs. They are intentionally not direct CompiledProject inputs: structural
// decoding completes here, while semantic linking, validation, indexing, and atomic publication are
// separate responsibilities.
struct PropertyAssignment {
    PropertyId property_id;
    RuntimeValue value;
};

struct TraitProperty {
    PropertyId property_id;
    PropertyValueType value_type;
    bool nullable;
    std::vector<std::string> enum_values;
    std::optional<RuntimeValue> configured_value;
    std::string label;
    std::string description;
};
using OwnerPropertyContract = TraitProperty;
struct InstanceLocalProperty {
    OwnerPropertyContract contract;
    RuntimeValue value;
};
struct TraitDeclaration {
    TraitId id;
    std::string label;
    std::string description;
    std::vector<PropertyOwnerKind> allowed_owners;
    std::vector<TraitProperty> properties;
};

template<class Id> struct DefinitionIdentity {
    Id id;
};

template<class Id> struct PropertyBearingDefinition {
    Id id;
    std::vector<TraitId> traits;
    std::vector<PropertyAssignment> property_assignments;
};

struct PropertyDeclaration {
    PropertyId id;
    PropertyValueType value_type;
    bool nullable;
    std::optional<RuntimeValue> default_value;
    PropertyScope scope;
    std::vector<std::string> enum_values;
    std::optional<PropertyOwnerRef> exact_owner;
    std::string label;
    std::string description;
};

struct CharacterDefinition {
    PropertyBearingDefinition<CharacterId> identity;
    TextContent display_name;
    std::vector<OwnerPropertyContract> properties;
    CharacterDialoguePresentation dialogue;
    CharacterDefaults defaults;
    std::vector<CharacterPresentationProfile> profiles;
    std::vector<CharacterExpression> expressions;
    std::vector<CharacterAppearance> appearances;
    std::vector<CharacterGesture> gestures;
    std::vector<CharacterIdle> idles;
    std::vector<InventoryDefinition> inventories;
    CharacterInitialWorldState initial_world_state;
};

struct FeatureDefinition {
    PropertyBearingDefinition<FeatureId> identity;
    std::string label;
    std::vector<OwnerPropertyContract> properties;
    std::vector<InventoryDefinition> inventories;
};

struct RoomLifecycle {
    Condition can_enter;
    Condition can_leave;
    std::vector<GameplayCommand> before_enter;
    std::vector<GameplayCommand> after_enter;
    std::vector<GameplayCommand> before_leave;
    std::vector<GameplayCommand> after_leave;
    std::vector<GameplayCommand> on_enter_rejected;
    std::vector<GameplayCommand> on_leave_rejected;
};
struct RoomDefinition {
    PropertyBearingDefinition<RoomId> identity;
    TextContent display_name;
    std::vector<OwnerPropertyContract> properties;
    TextContent description;
    BackgroundPresentation background;
    WorldPresentationSpace presentation_space;
    std::vector<RoomAnchor> anchors;
    RoomLifecycle lifecycle;
    std::vector<RoomOverlay> overlays;
    std::vector<RoomCastEntry> cast;
    std::vector<RoomInteractableEntry> interactables;
    std::optional<RoomPlacementId> fallback_interactable_placement;
    std::vector<RoomProp> props;
    std::vector<RoomEnvironment> environments;
    std::vector<RoomScriptHookMapping> script_hooks;
    std::vector<RoomPlacement> placements;
    std::vector<RoomExit> exits;
    std::vector<FeatureDefinition> features;
    std::vector<RoomHotspot> hotspots;
    std::vector<ReachabilityRule> reachability = {};
};

struct InteractableDefinition {
    PropertyBearingDefinition<InteractableDefinitionId> identity;
    TextContent display_name;
    bool stackable = false;
    std::optional<std::uint64_t> stack_limit;
    std::vector<OwnerPropertyContract> properties;
    std::vector<FeatureDefinition> features;
    std::vector<InventoryDefinition> inventories;
    InteractablePresentation presentation;
};

struct InteractableFeatureOverride {
    FeatureId feature_id;
    std::vector<TraitId> trait_adds;
    std::vector<TraitId> trait_removes;
    std::vector<PropertyAssignment> property_overrides;
};

struct InteractableInstanceDeclaration {
    InteractableInstanceId id;
    InteractableDefinitionId definition;
    InteractableLocation location;
    bool enabled;
    bool visible;
    std::uint64_t quantity = 1;
    std::vector<TraitId> trait_adds;
    std::vector<TraitId> trait_removes;
    std::vector<PropertyAssignment> property_overrides;
    std::vector<InstanceLocalProperty> local_properties;
    std::optional<MaterialId> material_override;
    std::vector<MaterialApplicationParameterOverride> material_parameters;
    std::vector<MaterialApplicationTextureOverride> material_textures;
    std::vector<InteractableFeatureOverride> feature_overrides;
};

using ArchetypeConfiguration =
    std::variant<RoomDefinition, CharacterDefinition, InteractableDefinition>;
struct ArchetypeDefinition {
    ArchetypeId id;
    GameplayInstanceKind kind;
    ArchetypeConfiguration configuration;
};

struct VerbDefinition {
    DefinitionIdentity<VerbId> identity;
    TextContent action_text;
    TextContent completed_command_text;
    std::vector<VerbSlot> slots;
    std::vector<VerbSlotId> binding_order;
    std::vector<VerbOffer> offers;
    Condition availability;
    InteractionProgram default_program;
};
struct InteractionDefinition {
    DefinitionIdentity<InteractionId> identity;
    std::vector<InteractionRule> rules;
};
struct SceneDefinition {
    DefinitionIdentity<SceneId> identity;
    TextContent display_name;
    SceneStage stage;
    std::vector<SceneInputDefinition> inputs;
    std::vector<SceneOutcomeDefinition> outcomes;
    SceneProgram program;
    SceneTerminal terminal;
};
struct DialogueDefinition {
    DefinitionIdentity<DialogueId> identity;
    TextContent display_name;
    std::optional<CharacterId> default_speaker;
    std::vector<DialogueStageSlotDefinition> stage_slots;
    std::vector<DialogueMediaSlotDefinition> media_slots;
    DialogueProgram program;
    DialogueSettings settings;
    FlowTarget completion;
};
struct MapDefinition {
    DefinitionIdentity<MapId> identity;
    std::vector<MapConnection> connections;
    std::vector<MapLocation> locations;
    MapPresentation presentation;
};

struct TitleScreenSettings {
    bool show_author;
    bool show_project_title;
    TextContent start_label;
    TextContent subtitle;
    std::optional<AssetId> title_image;
};

struct RuntimeSettings {
    DisplaySettings display;
    AccessibilitySettings accessibility;
    std::vector<SystemLayout> system_layouts;
    TitleScreenSettings title_screen;
    RoomNavigationTransition room_navigation_transition;
    AudioMixSettings audio;
    InventorySettings inventory;
    InteractionPresentationSettings interaction;
    CursorSettings cursors;
};

struct SharedProject {
    ProjectIdentity identity;
    RuntimeSettings settings;
    Entrypoint entrypoint;
    std::optional<FlowPredictionIndex> flow_prediction;
    ScriptId bootstrap_module;
    std::string save_contract;
    Localization localization;
    std::vector<PropertyDeclaration> properties;
    std::vector<TraitDeclaration> traits;
    std::vector<ArchetypeDefinition> archetypes;
    std::vector<InventoryDefinition> inventories;
    std::vector<AssetResource> assets;
    std::vector<AnimationResource> animations;
    std::vector<LayoutResource> layouts;
    std::vector<MaterialInterfaceResource> material_interfaces;
    std::vector<ScriptResource> scripts;
    std::vector<CharacterDefinition> characters;
    std::vector<RoomDefinition> rooms;
    std::vector<InteractableDefinition> interactables;
    std::vector<InteractableInstanceDeclaration> interactable_instances;
    std::vector<VerbDefinition> verbs;
    std::vector<InteractionDefinition> interactions;
    std::optional<InteractionProgram> undefined_interaction_program;
    std::vector<SceneDefinition> scenes;
    std::vector<DialogueDefinition> dialogues;
    std::vector<MapDefinition> maps;
    std::shared_ptr<const SpatialDefinitions> spatial = {};
    Typography typography = {};
};

[[nodiscard]] Result<SharedProject, Diagnostics>
decode_shared_project(const nlohmann::json& document, std::string source_path = {});

// Shared closed primitives are exposed only from this codec namespace so 5C can reuse exactly these
// decoders instead of introducing program-local substitutes.
[[nodiscard]] Result<Condition, Diagnostics> decode_condition(const nlohmann::json& value,
                                                              std::string source_path = {},
                                                              std::string json_pointer = {});
[[nodiscard]] Result<Effect, Diagnostics> decode_effect(const nlohmann::json& value,
                                                        std::string source_path = {},
                                                        std::string json_pointer = {});
[[nodiscard]] Result<FlowTarget, Diagnostics> decode_flow_target(const nlohmann::json& value,
                                                                 std::string source_path = {},
                                                                 std::string json_pointer = {});

} // namespace noveltea::core::compiled::wire
