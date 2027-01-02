#pragma once
#ifndef NOVELTEA_CORE_EDITOR_PREVIEW_CONTRACTS_HPP
#define NOVELTEA_CORE_EDITOR_PREVIEW_CONTRACTS_HPP

#include "noveltea/core/compiled_package.hpp"
#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/focused_model_preview.hpp"
#include "noveltea/core/layout_scale_policy.hpp"
#include "noveltea/core/prepared_speech.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/stage_controller_resources.hpp"
#include "noveltea/core/viseme_track.hpp"
#include "noveltea/render/material.hpp"

#include <cstdint>
#include <cstddef>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace noveltea::core::editor {

inline constexpr std::size_t kFocusedPreviewMaxResourceBytes = 128U * 1024U * 1024U;
inline constexpr std::size_t kFocusedPreviewMaxTotalResourceBytes = 512U * 1024U * 1024U;

enum class EditorPreviewShaderVariant : std::uint8_t {
    Glsl330,
    Essl300,
    Metal,
};

struct FocusedEditorDocumentLimits {
    std::size_t max_request_bytes = 16U * 1024U * 1024U;
    std::size_t max_source_bytes = 4U * 1024U * 1024U;
    std::size_t max_string_bytes = 16U * 1024U;
    std::size_t max_json_depth = 64U;
    std::size_t max_layouts = 512U;
    std::size_t max_resources = 16'384U;
    std::size_t max_items_per_array = 8'192U;
    std::size_t max_admission_items_per_source = 8'192U;
    std::size_t max_resource_bytes = kFocusedPreviewMaxResourceBytes;
    std::size_t max_total_resource_bytes = kFocusedPreviewMaxTotalResourceBytes;
};

struct FocusedEditorManifestProjection {
    std::string resource_id;
    std::string source_kind;
    std::string logical_path;
    std::string content_hash;
    std::uint64_t byte_size = 0;
    std::string kind;
    std::optional<std::string> sampling;
    bool retain_alpha_coverage = false;
    bool retain_region_mask_coverage = false;
    std::optional<std::string> asset_id;
    std::optional<std::uint32_t> width;
    std::optional<std::uint32_t> height;
    std::optional<std::string> shader_id;
    std::optional<std::string> shader_stage;
    std::optional<EditorPreviewShaderVariant> shader_variant;
};

enum class FocusedEditorDocumentKind : std::uint8_t {
    Layout,
    Shader,
    Stage
};

struct FocusedEditorDocumentRequest {
    std::string request_id;
    std::uint64_t apply_sequence = 0;
    std::string project_instance_id;
    std::uint64_t resource_stage_generation = 0;
    FocusedEditorDocumentKind kind = FocusedEditorDocumentKind::Layout;
    std::string record_id;
    std::string revision;
    std::string resource_revision;
    std::vector<FocusedEditorManifestProjection> resources;
    std::string data_json;
    // Room Edit is a frozen transport adapter, not a separate presenter kind.
    bool room_adapter = true;
    bool composition_adapter = false;
    // Native worker policy, never accepted from the editor wire protocol.
    bool static_only = false;
    bool text_style_adapter = false;
    bool material_adapter = false;
    bool model_adapter = false;
    bool character_adapter = false;
    bool dialogue_speech_adapter = false;
};

enum class FocusedApplyState : std::uint8_t {
    Pending,
    Applied,
    Failed,
    Superseded,
};

struct FocusedApplyResult {
    std::string request_id;
    std::uint64_t apply_sequence = 0;
    FocusedApplyState state = FocusedApplyState::Pending;
    std::optional<std::string> committed_revision;
    Diagnostics diagnostics;
};

struct StageTransformDelta {
    std::string project_instance_id;
    std::string record_id;
    std::string base_revision;
    std::string next_revision;
    std::vector<std::string> retired_overlay_ids;
    std::vector<std::pair<StageNodeAddress, Transform>> transforms;
};

struct StageTransformDeltaRequest {
    std::string request_id;
    std::uint64_t apply_sequence = 0;
    std::uint64_t resource_stage_generation = 0;
    StageTransformDelta delta;
};

enum class FocusedControllerMode : std::uint8_t {
    Neutral,
    LivePlay,
    LivePaused
};
struct FocusedControllerRequest {
    enum class Action : std::uint8_t {
        Play,
        Pause,
        Reset
    };
    std::uint64_t generation = 0;
    std::uint64_t request_seq = 0;
    Action action = Action::Reset;
    // Omitted inputs resume an existing paused VM. A supplied map starts a
    // new preview and is checked against the primary Activity contract.
    std::optional<CompositionInputs> inputs;
};

struct FocusedSimulationRequest {
    enum class Action : std::uint8_t {
        Play,
        Pause,
        Restart,
        Step,
        Speed,
        Seed,
        Prewarm,
        View,
        Surface,
        Impulse,
        Burst
    };
    std::uint64_t generation = 0;
    Action action = Action::Pause;
    std::optional<double> value;
};

enum class FocusedAudioAction : std::uint8_t {
    Play,
    Stop,
    SoloSource,
    SoloVideo,
    Trigger,
    Restart
};

struct FocusedPreviewSampleTimeRequest {
    std::uint64_t generation = 0;
    std::uint64_t request_seq = 0;
    std::optional<std::uint64_t> sample_time_ms;
    enum class TextPlaybackAction {
        Sample,
        Advance,
        Click,
        Replay
    };
    enum class RevealMode : std::uint8_t {
        Ordinary,
        Instant,
        ClickAhead
    };
    TextPlaybackAction text_playback_action = TextPlaybackAction::Sample;
    std::optional<RevealMode> reveal_mode;
    std::optional<std::vector<StageNodeId>> video_target_node_path;
    struct SpeechAudition {
        double rms = 0;
        VisemeTrack window;
        bool continuous = false;
    };
    std::optional<SpeechAudition> speech_audition;
    struct DialogueSpeechScrub {
        struct Voice {
            std::uint32_t start = 0;
            std::uint32_t length = 0;
            std::vector<RevealTimingMarker> markers;
        };
        std::optional<Voice> voice;
        std::vector<compiled::DialogueSpeakerExpressionCue> expressions;
    };
    std::optional<DialogueSpeechScrub> dialogue_speech_scrub;
};

struct TypedFocusedRoomPreviewEnvironment {
    std::string profile_name;
    compiled::ReferenceResolution native_resolution{};
    compiled::ReferenceResolution reference_resolution{};
    std::string world_raster_policy;
    std::string bar_color;
    compiled::AccessibilitySettings accessibility{};
};

struct TypedEditorLayoutSourceComponent {
    enum class Kind : std::uint8_t {
        Inline,
        LogicalAsset,
    };

    Kind kind = Kind::Inline;
    std::string value;
};

struct TypedFocusedRoomLayoutDefinition {
    enum class SourceKind : std::uint8_t {
        BuiltinGameHud,
        Authored,
    };
    enum class LayoutKind : std::uint8_t {
        Document,
        Fragment,
    };
    enum class MountKind : std::uint8_t {
        GameHud,
        RoomOverlay,
        RoomPlacement,
    };

    std::string instance_id;
    std::optional<std::string> layout_id;
    SourceKind source_kind = SourceKind::BuiltinGameHud;
    LayoutKind layout_kind = LayoutKind::Document;
    MountKind mount_kind = MountKind::GameHud;
    std::optional<std::string> overlay_id;
    std::optional<std::string> placement_id;
    std::optional<std::string> template_id;
    std::string source_url;
    std::optional<std::string> default_parent;
    bool scoped_styles = true;
    std::optional<std::string> script_namespace;
    TypedEditorLayoutSourceComponent rml;
    TypedEditorLayoutSourceComponent rcss;
    TypedEditorLayoutSourceComponent lua;
    LayoutScalePolicy scale_policy{};
    std::int32_t order = 0;
    bool visible = true;
    bool script_enabled = false;
    bool contains_dedicated_lua_source = false;
    bool contains_executable_rml_lua = false;
    std::string rcss_prefix;
    bool standalone_fragment_host = false;
    bool synthetic_semantic_mount = false;
    LayoutContract contract;
    std::vector<LayoutResolvedInput> preview_inputs;
    std::optional<PersistableValue> preview_state;
    std::optional<PersistableValue> preview_hud;
    std::optional<StageOccurrenceId> surface_node = std::nullopt;
    LayoutSurfaceSize surface_size{};
};

struct TypedFocusedRoomLuaAdmission {
    struct Definition {
        std::string collection;
        std::string id;
    };
    struct Property {
        std::string owner_kind;
        std::string owner_id;
        std::string property_id;
    };

    std::vector<std::string> variable_ids;
    std::vector<Definition> definitions;
    std::vector<Property> properties;
    std::vector<std::string> interactable_location_ids;
    std::vector<std::string> composition_draft_character_ids;
    std::vector<std::string> composition_draft_interactable_ids;
};

using TypedFocusedScalar = std::variant<std::monostate, bool, std::int64_t, double, std::string>;

struct TypedFocusedRoomQueryState {
    struct Variable {
        std::string id;
        std::string type;
        TypedFocusedScalar value;
    };
    struct Property {
        TypedFocusedRoomLuaAdmission::Property identity;
        bool missing = false;
        TypedFocusedScalar value;
    };
    struct Definition {
        std::string collection;
        std::string id;
        std::optional<std::string> display_name;
    };
    struct InteractableLocation {
        std::string interactable_id;
        compiled::InteractableLocation location = compiled::UnplacedLocation{};
    };
    struct CharacterLocation {
        std::string character_id;
        compiled::CharacterInitialWorldLocation location = compiled::UnplacedLocation{};
    };
    std::vector<Variable> variables;
    std::vector<Property> properties;
    std::vector<Definition> definitions;
    std::vector<InteractableLocation> interactable_locations;
    std::vector<CharacterLocation> character_locations{};
};

struct TypedFocusedCondition {
    enum class Kind : std::uint8_t {
        Always,
        All,
        Any,
        Not,
        VariableComparison,
        LuaPredicate,
        RuntimeOnly,
    };
    Kind kind = Kind::Always;
    std::vector<TypedFocusedCondition> conditions;
    std::string variable_id;
    std::string comparison_operator;
    std::optional<TypedFocusedScalar> value;
    std::string lua_source;
    std::string runtime_condition_kind;
};

struct TypedFocusedText {
    enum class Markup : std::uint8_t {
        Plain,
        ActiveText,
    };
    enum class SourceKind : std::uint8_t {
        Resolved,
        LuaExpression,
    };
    Markup markup = Markup::Plain;
    SourceKind source_kind = SourceKind::Resolved;
    std::string source;
};

struct TypedFocusedVector2 {
    double x = 0.0;
    double y = 0.0;
};

struct TypedFocusedNormalizedRect {
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
};

struct TypedFocusedVisual {
    std::string kind;
    std::string resource_id;
    std::optional<std::string> motion_id;
    std::optional<MotionPlaybackPolicy> playback = std::nullopt;
};

struct TypedFocusedCharacterVisual {
    struct Layer {
        std::string id;
        std::optional<std::string> role;
        std::optional<TypedFocusedVisual> visual;
        std::optional<std::string> material_id;
        std::vector<compiled::MaterialApplicationParameterOverride> material_parameters;
        std::vector<compiled::MaterialApplicationTextureOverride> material_textures;
        TypedFocusedVector2 offset;
        double scale = 1.0;
        TypedFocusedVector2 anchor;
        bool visible = true;
    };
    struct Idle {
        std::string kind;
        double amplitude = 0.0;
        std::uint64_t period_ms = 0;
        std::string clock;
    };
    std::string profile_id;
    std::string requested_pose_id;
    std::string resolved_pose_id;
    std::string expression_id;
    std::optional<std::string> appearance_id;
    std::optional<std::string> idle_id;
    std::vector<Layer> layers;
    std::optional<Idle> idle;
    bool model_3d = false;
};

struct TypedFocusedRoomWorldDefinition {
    using Visual = TypedFocusedVisual;
    struct Animation {
        struct Frame {
            std::string asset_id;
            std::uint64_t duration_ms = 0;
        };
        struct Motion {
            std::string id;
            std::vector<Frame> frames;
            std::vector<compiled::AnimationMarker> markers = {};
        };
        std::string id;
        compiled::ReferenceResolution canvas{};
        std::string default_motion_id;
        std::vector<Motion> motions;
    };
    struct PresentationSpace {
        compiled::Vector2 size{1920.0, 1080.0};
        std::optional<compiled::WorldPresentationRect> bounds;
        compiled::WorldPresentationEdgePolicy edge_policy =
            compiled::WorldPresentationEdgePolicy::Contain;
        compiled::CameraView view{{960.0, 540.0}, 1.0, 0.0};
    };
    struct Anchor {
        std::string id;
        TypedFocusedNormalizedRect bounds;
    };
    struct Background {
        std::optional<std::string> asset_id;
        std::optional<std::string> material_id;
        std::vector<compiled::MaterialApplicationParameterOverride> material_parameters;
        std::vector<compiled::MaterialApplicationTextureOverride> material_textures;
        std::string fit;
        std::optional<std::string> color;
    };
    struct Placement {
        std::string id;
        TypedFocusedNormalizedRect bounds;
        std::optional<std::int32_t> layout_order;
        std::optional<TypedFocusedText> label;
        std::optional<std::string> layout_id;
    };
    struct PersistentCharacter {
        std::string character_id;
        std::string placement_id;
        bool enabled = false;
        bool visible = false;
        TypedFocusedCharacterVisual visual;
    };
    struct CastEntry {
        std::string entry_id;
        std::string character_id;
        TypedFocusedCondition condition;
        std::string placement_id;
        bool enabled = false;
        bool visible = false;
        bool occurrence_visible = false;
        std::int32_t order = 0;
        TypedFocusedCharacterVisual visual;
        std::string stage_slot_id;
        std::vector<std::string> stage_node_path;
    };
    struct Interactable {
        std::string occurrence_id;
        std::string interactable_id;
        TypedFocusedCondition condition;
        std::string placement_id;
        std::optional<Visual> visual;
        std::optional<std::string> material_id;
        std::vector<compiled::MaterialApplicationParameterOverride> material_parameters;
        std::vector<compiled::MaterialApplicationTextureOverride> material_textures;
        bool enabled = false;
        bool visible = false;
        bool occurrence_visible = false;
        std::int32_t order = 0;
    };
    struct Prop {
        std::string prop_id;
        TypedFocusedCondition condition;
        std::string placement_id;
        std::optional<std::string> asset_id;
        std::optional<std::string> material_id;
        std::vector<compiled::MaterialApplicationParameterOverride> material_parameters;
        std::vector<compiled::MaterialApplicationTextureOverride> material_textures;
        bool visible = false;
        std::int32_t order = 0;
    };
    struct Environment {
        std::string environment_id;
        TypedFocusedCondition condition;
        std::optional<Visual> visual;
        std::string material_id;
        std::vector<compiled::MaterialApplicationParameterOverride> material_parameters;
        std::vector<compiled::MaterialApplicationTextureOverride> material_textures;
        TypedFocusedNormalizedRect bounds;
        std::string plane;
        std::int32_t order = 0;
        std::string clock;
        TypedFocusedVector2 scroll_per_second;
        double opacity = 1.0;
        bool visible = false;
    };
    struct Overlay {
        std::string overlay_id;
        TypedFocusedCondition condition;
        std::string layout_id;
        bool visible = false;
        std::int32_t order = 0;
    };
    struct HotspotTarget {
        std::string kind;
        std::string primary_id;
        std::optional<std::string> secondary_id;
    };
    struct Hotspot {
        std::string owner_kind;
        std::optional<std::string> occurrence_id;
        std::string owner_id;
        std::string hotspot_id;
        std::string label;
        TypedFocusedCondition condition;
        std::int32_t input_order = 0;
        bool alpha_shape = false;
        std::optional<TypedFocusedNormalizedRect> bounds;
        HotspotTarget target;
        std::string cursor;
        std::optional<AssetId> source_asset;
        std::uint16_t source_width = 0;
        std::uint16_t source_height = 0;
        std::optional<std::string> placement_id;
        // A bounded, non-dispatching projection of the additive Interactable
        // Input Region. Semantic target and condition stay in the fields above.
        std::optional<compiled::InteractableInputRegion> input_region = std::nullopt;
    };
    PresentationSpace presentation_space;
    std::vector<Animation> animations;
    std::vector<Anchor> anchors;
    Background background;
    std::vector<Placement> placements;
    std::vector<PersistentCharacter> persistent_characters;
    std::vector<CastEntry> cast;
    std::vector<Interactable> interactables;
    std::vector<Prop> props;
    std::vector<Environment> environments;
    std::vector<Overlay> overlays;
    std::vector<Hotspot> hotspots;
};

struct TypedFocusedRoomUiDefinition {
    struct Exit {
        std::string exit_id;
        std::string label;
        std::string direction;
        std::string target_room_id;
        TypedFocusedCondition condition;
    };
    TypedFocusedText description;
    std::vector<Exit> exits;
};

struct TypedEditorPreviewCursorDefinition {
    std::string id;
    std::string logical_path;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t hotspot_x = 0;
    std::uint32_t hotspot_y = 0;
};

struct TypedEditorPreviewCursorSettings {
    std::string default_cursor = "default";
    std::string pointer_cursor = "pointer";
    std::string hotspot_cursor = "pointer";
    std::vector<TypedEditorPreviewCursorDefinition> named;
};

struct TypedFocusedRoomCompositionDefinition {
    struct Source {
        bool inline_source = true;
        std::string value;
    };
    std::string module_id;
    std::string export_name;
    Source source;
};

struct TypedEditorStagePreviewDocument;

struct TypedEditorRoomPreviewDocument {
    TypedFocusedRoomPreviewEnvironment environment;
    std::string room_id;
    std::string record_label;
    std::string display_name;
    std::vector<TypedFocusedRoomLayoutDefinition> layouts;
    TypedFocusedRoomLuaAdmission lua_admission;
    TypedFocusedRoomQueryState query_state;
    ShaderMaterialProject shader_materials;
    TypedEditorPreviewCursorSettings cursors;
    TypedFocusedRoomWorldDefinition world;
    TypedFocusedRoomUiDefinition ui;
    std::optional<TypedFocusedRoomCompositionDefinition> composition;
    // Presence (even with no mounts) replaces the implicit Room Canvas.
    std::shared_ptr<const TypedEditorStagePreviewDocument> spatial;
    // One-shot Room authority: a bounded compiled initial world. Interactive
    // Room Edit still uses the ordinary authored preview projection above.
    std::shared_ptr<const CompiledProject> static_project;
    // Bounded presentation definitions only; not executable Project authority.
    std::vector<compiled::CharacterDefinition> model_characters;
    std::vector<compiled::AssetResource> model_assets;
};

enum class EditorPreviewLayoutKind : std::uint8_t {
    Document,
    Fragment,
};

struct TypedEditorAuthoredPreviewEnvironment {
    std::string profile_name;
    compiled::ReferenceResolution native_resolution{};
    LayoutScalePolicy scale_policy{};
    compiled::DisplaySettings project_display{};
    compiled::AccessibilitySettings accessibility{};
};

struct TypedEditorLayoutPreviewDocument {
    std::string layout_id;
    EditorPreviewLayoutKind layout_kind = EditorPreviewLayoutKind::Document;
    std::optional<std::string> template_id;
    std::string source_url;
    std::optional<std::string> default_parent;
    bool scoped_styles = true;
    TypedEditorLayoutSourceComponent rml;
    TypedEditorLayoutSourceComponent rcss;
    TypedEditorLayoutSourceComponent lua;
    bool script_enabled = true;
    std::optional<std::string> script_namespace;
    LayoutContract contract;
    std::vector<LayoutResolvedInput> preview_inputs;
    std::optional<PersistableValue> preview_state;
    std::optional<PersistableValue> preview_hud;
    std::optional<ShaderMaterialProject> shader_materials;
    TypedEditorPreviewCursorSettings cursors;
    TypedEditorAuthoredPreviewEnvironment environment;
    // Native one-shot preview metadata; interactive documents omit it.
    std::optional<compiled::Localization> localization;
    std::optional<compiled::Typography> typography;
    std::optional<std::uint64_t> sample_time_ms;
};

struct TypedEditorShaderPreviewDocument {
    ShaderMaterialProject shader_materials;
    std::string preview_material_id = "ui/noise_panel";
    std::string shader_id;
    std::string template_id;
    EditorPreviewShaderVariant active_shader_variant = EditorPreviewShaderVariant::Glsl330;
};

// The projection contains no flow programs, mutable runtime state, or bootstrap.
struct TypedFocusedControllerResources {
    StageControllerResourceCatalog catalog;
    TypedFocusedRoomQueryState queries;
};

enum class FocusedSpringBonePreview : std::uint8_t {
    Neutral,
    Live
};

struct TypedEditorStagePreviewDocument {
    TypedEditorAuthoredPreviewEnvironment environment;
    std::shared_ptr<const SpatialDefinitions> definitions;
    struct Mount {
        StageMountSlotId slot;
        StageId stage;
        // The Room slot this mount stands in for. Sibling surface references use it.
        std::optional<StageMountSlotId> context_slot = std::nullopt;
    };
    // The first is focused. Any others only supply surfaces to it.
    std::vector<Mount> mounts;
    // A detached inline Stage has exactly one Room-owned mount.
    std::optional<RoomId> inline_stage_room;
    std::vector<compiled::AnimationResource> animations;
    struct PreparedVideo {
        AssetId asset;
        std::string content_hash;
        std::string stream_asset_id;
        std::uint16_t width = 0;
        std::uint16_t height = 0;
        std::vector<PreparedVideoSample> samples;
        struct Alpha {
            std::string content_hash;
            std::string asset_id;
            std::uint16_t width = 0;
            std::uint16_t height = 0;
        };
        std::optional<Alpha> alpha = std::nullopt;
        std::optional<Alpha> mask_alpha = std::nullopt;
        struct Audio {
            std::string content_hash;
            std::string asset_id;
            std::uint64_t duration_ms;
        };
        std::optional<Audio> audio = std::nullopt;
        bool no_source_audio = false;
    };
    std::vector<PreparedVideo> prepared_videos;
    std::vector<TypedEditorLayoutPreviewDocument> layouts;
    ShaderMaterialProject shader_materials;
    std::optional<std::uint64_t> sample_time_ms;
    // Presence identifies declarative Model audition. All settled channels
    // are in the privately lowered Model attachment; only fades are transient.
    std::optional<FocusedModelPreviewFadePolicy> model_preview_fades;
    FocusedSpringBonePreview spring_bone_preview = FocusedSpringBonePreview::Neutral;
    struct CharacterPreview {
        std::shared_ptr<const CompiledProject> project;
        CharacterId character;
        std::optional<CharacterGestureId> gesture;
        std::optional<double> speech_level;
    };
    std::optional<CharacterPreview> character_preview;
    bool text_style_playback = false;
    // Optional pinned locale and typography projection for Stage Text.
    // Non-text interactive documents may omit both fields.
    std::optional<compiled::Localization> localization;
    std::optional<compiled::Typography> typography;
    std::optional<TypedFocusedControllerResources> controllers;
    struct CompositionContext {
        CompositionId composition;
        StageSpace space;
        CompositionInputs inputs;
    };
    std::optional<CompositionContext> composition_context;
    struct HotspotFocus {
        StageNodePath node_path;
        InputRegionId region;
    };
    std::optional<HotspotFocus> hotspot_focus;
};

using TypedEditorPreviewDocument =
    std::variant<TypedEditorLayoutPreviewDocument, TypedEditorShaderPreviewDocument>;

} // namespace noveltea::core::editor

#endif // NOVELTEA_CORE_EDITOR_PREVIEW_CONTRACTS_HPP
