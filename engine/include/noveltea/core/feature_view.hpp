#pragma once
#ifndef NOVELTEA_CORE_FEATURE_VIEW_HPP
#define NOVELTEA_CORE_FEATURE_VIEW_HPP

#include "noveltea/core/gameplay_pause.hpp"

#include "noveltea/core/feature_state.hpp"
#include "noveltea/core/flow.hpp"
#include "noveltea/core/player_profile.hpp"
#include "noveltea/core/session_operation_id.hpp"

#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace noveltea::core {

struct ActorView {
    ActorPresentationKey key;
    CharacterId character;
    CharacterPoseId pose;
    CharacterExpressionId expression;
    ActorLogicalPlacement placement;
    bool visible;
    bool presentation_complete;
    double expression_weight = 1.0;
};

struct SceneLayoutView {
    compiled::LayoutSlot slot;
    LayoutId layout;
};

struct SceneView {
    SceneId scene;
    std::optional<SceneStepId> text_step;
    std::optional<compiled::BackgroundPresentation> background;
    std::vector<ActorView> actors;
    std::optional<PresentedTextState> text;
    std::optional<SceneChoiceState> choice;
    std::vector<std::optional<SeenContentId>> choice_seen_identities = {};
    std::vector<SceneLayoutView> layouts;
    std::vector<DesiredAudioInstance> desired_audio;
};

struct DialogueInterruptView {
    DialogueInterruptId id;
    std::string label;
    std::optional<AssetId> icon;
    bool enabled = false;
    bool payload_required = false;
    bool hide_from_built_in = false;
    std::vector<std::string> input_actions = {};
};

struct DialogueView {
    FlowFrameId frame;
    DialogueId dialogue;
    std::optional<DialogueSegmentId> segment;
    std::optional<InputFlowBlockerHandle> line_wait = std::nullopt;
    double reveal_progress = 0.0;
    std::optional<PresentedTextState> line;
    std::optional<DialogueChoiceState> choice;
    std::vector<std::optional<SeenContentId>> choice_seen_identities = {};
    struct StageSlot {
        DialogueStageSlotId slot;
        std::optional<compiled::DialogueStageSlotState> presentation;
        bool speaker_sync = false;
        bool speaking = false;
    };
    struct MediaSlot {
        DialogueMediaSlotId slot;
        std::optional<compiled::DialogueMediaContent> content;
        bool visible = true;
    };
    std::vector<StageSlot> stage_slots;
    std::vector<MediaSlot> media_slots;
    std::size_t reveal_page = 0;
    struct WindowEntry {
        DialogueWindowEntry entry;
        std::string text;
        bool is_current = false;
    };
    std::vector<WindowEntry> window_entries = {};
    std::optional<WindowEntry> previous_line = std::nullopt;
    std::string presentation_mode = "adv";
    bool manual_advance = false;
    std::vector<DialogueInterruptView> interrupts = {};
    bool can_navigate_previous = false;
    bool can_navigate_next = false;
};

struct RoomPlacementView {
    RoomPlacementId placement;
    compiled::NormalizedRect bounds;
    std::optional<std::string> label;
    TextMarkup label_markup = TextMarkup::Plain;
    std::optional<LayoutId> layout;
    std::optional<std::int32_t> layout_order;
    struct Occupant {
        compiled::InteractionSubject subject;
        bool enabled;
        bool visible;
    };
    std::vector<Occupant> occupants;
};

struct RoomOverlayView {
    RoomOverlayId overlay;
    LayoutId layout;
    bool visible;
};

struct RoomExitView {
    RoomExitId exit;
    RoomId target;
    compiled::RoomExitDirection direction;
    std::string label;
    bool enabled;
};

struct InteractionControlView {
    VerbId verb;
    std::string label;
    std::vector<VerbSlotId> binding_order;
    bool enabled = false;
};

struct VerbOfferView {
    VerbId verb;
    VerbSlotId slot;
    std::string label;
    std::vector<VerbSlotId> binding_order;
    std::int64_t rank = 0;
    bool primary = false;
    bool operator==(const VerbOfferView&) const = default;
};

struct RoomView {
    RoomId room;
    std::uint64_t visits = 0;
    std::string description;
    TextMarkup description_markup;
    compiled::BackgroundPresentation background;
    std::vector<RoomOverlayView> overlays;
    std::vector<RoomPlacementView> placements;
    std::vector<RoomExitView> exits;
    std::vector<InteractionControlView> controls;
};

struct InteractionView {
    VerbId verb;
    std::optional<RoomId> room;
    std::vector<InteractionSubjectBinding> bindings;
    std::optional<InteractionProgramRef> program;
    std::optional<std::string> notification;
};

struct InventoryContainerView {
    compiled::InventoryRef inventory;
    std::string label;
    std::optional<RoomId> effective_room;
};
struct InventoryItemView {
    InteractableInstanceId interactable;
    std::optional<InteractableDefinitionId> definition;
    compiled::InventoryRef inventory;
    std::optional<RoomId> effective_room;
    std::string display_name;
    compiled::InteractablePresentation presentation;
    std::uint64_t quantity = 1;
    bool stackable = false;
    std::optional<std::uint64_t> stack_limit;
    std::vector<TraitId> traits;
    bool enabled;
    bool visible;
};
struct InventoryView {
    std::vector<InventoryContainerView> inventories;
    std::vector<InventoryItemView> items;
    std::string presented_inventory_key;
    bool player_inventory_available = false;
    std::optional<compiled::InventoryRef> player_inventory;
    std::vector<InteractionControlView> controls;
};

struct TextLogView {
    std::vector<TextLogEntry> entries;
    std::vector<std::uint64_t> jumpable_occurrences = {};
    bool can_rollback = false;
    bool can_rollforward = false;
};

struct MapLocationView {
    MapLocationId location;
    RoomId room;
    std::vector<compiled::MapPolygon> regions;
    std::optional<std::string> label;
    std::optional<AssetId> icon;
    std::optional<std::string> style;
    std::optional<compiled::Vector2> label_anchor;
    std::optional<compiled::Vector2> connection_anchor;
    std::int64_t pick_order = 0;
    std::int64_t logical_order = 0;
    bool current = false;
    bool visible = true;
    bool actionable = false;
    std::optional<compiled::RoomExitRef> convenience_exit;
};
struct MapConnectionView {
    MapConnectionId connection;
    std::vector<compiled::RoomExitRef> exits;
    MapLocationId source;
    MapLocationId target;
    std::optional<compiled::RoomExitRef> active_exit;
    std::optional<std::string> label;
    std::optional<AssetId> icon;
    std::optional<std::string> style;
    std::int64_t logical_order = 0;
    std::vector<compiled::Vector2> path;
    std::vector<compiled::MapPolygon> hit_regions;
    bool visible = true;
    bool actionable = false;
};
struct MapView {
    MapId map;
    compiled::InitialMapMode initial_mode;
    std::optional<RoomId> current_room;
    std::optional<std::string> title;
    std::optional<AssetId> background;
    std::optional<LayoutId> layout;
    std::vector<MapLocationView> locations;
    std::vector<MapConnectionView> connections;
};

struct CommandBuilderWatchedReferenceView {
    compiled::InteractionSubject subject;
    bool live = false;
    bool available = false;
    bool enabled = false;
    bool visible = false;
    std::optional<RoomId> effective_room;
    std::vector<TraitId> traits;
    std::vector<VerbOfferView> offers;
    bool operator==(const CommandBuilderWatchedReferenceView&) const = default;
};

struct CommandBuilderView {
    bool active = false;
    std::optional<CommandBuilderOccurrenceId> occurrence;
    std::uint64_t capture_revision = 0;
    std::optional<compiled::InteractionSubject> captured_subject;
    std::vector<CommandBuilderWatchedReferenceView> watched;
    bool operator==(const CommandBuilderView&) const = default;
};

struct RuntimeLocaleOptionView {
    std::string locale;
    std::string native_name;
    std::string display_name;
    bool right_to_left = false;
    std::vector<std::string> font_families;
    bool operator==(const RuntimeLocaleOptionView&) const = default;
};

struct RuntimeLocaleView {
    std::string active_locale;
    std::vector<RuntimeLocaleOptionView> available_locales;
    bool operator==(const RuntimeLocaleView&) const = default;
};

struct TypedRuntimeUIViewState {
    TypedRuntimeUIViewState();
    ~TypedRuntimeUIViewState();
    TypedRuntimeUIViewState(const TypedRuntimeUIViewState&);
    TypedRuntimeUIViewState& operator=(const TypedRuntimeUIViewState&);
    TypedRuntimeUIViewState(TypedRuntimeUIViewState&&) noexcept;
    TypedRuntimeUIViewState& operator=(TypedRuntimeUIViewState&&) noexcept;

    std::string mode;
    // Authored/session source reported by Game.paused() and persisted by the runtime policy.
    bool gameplay_paused = false;
    // Derived shell/Layout/platform fact. This is presentation/runtime-loop state, not save state.
    EffectiveGameplayPause effective_gameplay_pause;
    RuntimeLocaleView locale;
    std::optional<SceneView> scene;
    std::optional<DialogueView> dialogue;
    std::optional<RoomView> room;
    std::optional<InteractionView> interaction;
    InventoryView inventory;
    TextLogView text_log;
    std::vector<MapView> maps;
    std::vector<compiled::InteractionSubject> selected_subjects;
    std::vector<VerbOfferView> verb_offers;
    bool verb_menu_open = false;
    CommandBuilderView command_builder;
    bool can_continue = false;
};

using FeatureView =
    std::variant<SceneView, DialogueView, RoomView, InteractionView, InventoryView, MapView>;

} // namespace noveltea::core

#endif // NOVELTEA_CORE_FEATURE_VIEW_HPP
