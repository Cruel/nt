#pragma once
#ifndef NOVELTEA_CORE_SPATIAL_STAGE_HPP
#define NOVELTEA_CORE_SPATIAL_STAGE_HPP

#include "noveltea/core/character_blink_policy.hpp"
#include "noveltea/core/character_mouth_policy.hpp"
#include "noveltea/core/composition_contract.hpp"
#include "noveltea/core/feature_state.hpp"
#include "noveltea/core/input_region_mask.hpp"
#include "noveltea/core/model_playback.hpp"
#include "noveltea/core/model_ik.hpp"
#include "noveltea/core/model_binding.hpp"
#include "noveltea/core/motion_track.hpp"
#include "noveltea/core/particle_spawner.hpp"
#include "noveltea/core/prepared_model.hpp"
#include "noveltea/core/reactive_driver.hpp"
#include "noveltea/core/spatial_collider.hpp"
#include "noveltea/core/spatial_math.hpp"
#include "noveltea/core/stage_node_attachment_registry.generated.hpp"
#include "noveltea/core/stage_node_key.hpp"
#include "noveltea/core/stage_parameter.hpp"
#include "noveltea/core/deformation_sample.hpp"

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <span>

namespace noveltea::core {

using InputRegionId = StrongId<struct InputRegionIdTag>;

enum class StageSpace {
    Canvas2D,
    World3D
};

enum class ToneMapping {
    Aces,
    Reinhard,
    None
};
[[nodiscard]] constexpr ToneMapping default_stage_tone_mapping(StageSpace space)
{
    return space == StageSpace::Canvas2D ? ToneMapping::None : ToneMapping::Aces;
}

enum class ColorPipeline {
    Sdr,
    Hdr
};

enum class StageContinuity {
    RoomLocal,
    Continuous
};

struct AuthoredStageNodeId {
    std::variant<StageId, CompositionId> record;
    StageNodePath path;
    auto operator<=>(const AuthoredStageNodeId&) const = default;
};

struct CanvasPlacement {
    PresentationPlane plane = PresentationPlane::WorldContent;
    std::int32_t painter_order = 0;
    float zpos = 0;
    bool zzoom = true;
    bool operator==(const CanvasPlacement&) const = default;
};

// Timed Sprite samples are a feature contract, not a Character or Room
// realization family. Legacy pose/gesture clips lower into these tracks.
struct SpriteTrackFrame {
    std::uint64_t duration_ms;
    Rect bounds;
    bool visible;
    bool replace_source;
    bool replace_material;
    std::optional<compiled::Visual> source;
    std::optional<compiled::MaterialApplication> material;
    bool operator==(const SpriteTrackFrame&) const = default;
};
struct SpriteTrack {
    std::string id;
    LayoutClockDomain clock;
    std::vector<SpriteTrackFrame> frames;
    bool operator==(const SpriteTrack&) const = default;
};
struct SpriteAutomaticTrack {
    std::string track;
    std::uint64_t lead_in_ms;
    std::optional<CharacterBlinkTiming> blink_timing = std::nullopt;
    bool operator==(const SpriteAutomaticTrack&) const = default;
};
struct SpriteSpeakingTrack {
    SpriteAutomaticTrack track;
    CharacterId speaker;
    SpeechSyncMode mode = SpeechSyncMode::Auto;
    double voice_threshold = .04;
    bool actor_speaking = false;
    bool operator==(const SpriteSpeakingTrack&) const = default;
};

// Display-only reference to a named surface produced by a Stage output.
struct StageSurfaceSource {
    RenderSurfaceId surface;
    bool flip_x = false;
    bool flip_y = false;
    // A sibling slot of the same Room, Session or Scene. Absent means this Stage mount.
    std::optional<StageMountSlotId> mount = std::nullopt;
    bool operator==(const StageSurfaceSource&) const = default;
};
// Mirrors logical top-left UVs. Backend texture origin is handled at submission.
[[nodiscard]] Rect reflect_surface_uv(const StageSurfaceSource& source, Rect uv) noexcept;

// Opt-in soundtrack of a direct Video Visual. The Stage Playback Instance owns its clock.
struct VideoAudio {
    float volume = 1;
    std::optional<AcousticMode> mode = std::nullopt; // Ordinary stereo when empty.
    std::optional<AcousticAttenuation> attenuation = std::nullopt;
    std::optional<AcousticCone> cone = std::nullopt;
    bool operator==(const VideoAudio&) const = default;
};
[[nodiscard]] bool valid_video_audio(const VideoAudio& audio);

// Identifies the Expression span an occurrence shows, so the renderer can ease its boundaries.
struct ExpressionSpanPresentation {
    DialogueCueId cue;
    compiled::ExpressionSpanFade fade;
    bool operator==(const ExpressionSpanPresentation&) const = default;
};
struct ExpressionChannel {
    std::optional<ExpressionSpanPresentation> span = std::nullopt;
    bool operator==(const ExpressionChannel&) const = default;
};
struct ExpressionTransition {
    std::uint32_t duration_ms = 0;
    compiled::TransitionEasing easing = compiled::TransitionEasing::Linear;
    bool operator==(const ExpressionTransition&) const = default;
};
// Empty when neither side crosses a span boundary.
[[nodiscard]] std::optional<ExpressionTransition>
expression_transition(const std::optional<ExpressionChannel>& before,
                      const std::optional<ExpressionChannel>& after);

struct Visual {
    std::optional<compiled::Visual> source;
    std::optional<compiled::MaterialApplication> material;
    bool transparent = true;
    std::optional<Color> color;
    Rect bounds{0, 0, 1, 1};
    Rect source_uv{0, 0, 1, 1};
    // Evaluated applications carry the clock of each standard facet. Scroll
    // is a Sprite feature, independent of the authoring record that produced it.
    std::map<std::string, MaterialClockPolicy> material_clocks = {};
    LayoutClockDomain clock = LayoutClockDomain::Gameplay;
    Vec2 scroll_per_second = {};
    std::vector<SpriteTrack> tracks = {};
    std::optional<SpriteAutomaticTrack> automatic_track = std::nullopt;
    bool base_visible = true;
    std::optional<SpriteSpeakingTrack> speaking_track = std::nullopt;
    std::optional<StageSurfaceSource> surface = std::nullopt; // Replaces source.
    // Kept beside the source, so a new mix never looks like a new picture.
    std::optional<VideoAudio> video_audio = std::nullopt;
    std::optional<ExpressionChannel> expression_channel = std::nullopt;
    bool operator==(const Visual&) const = default;
};

struct CanvasRasterFit {
    Rect bounds;
    Rect source_uv;
};

// Shared by legacy Canvas lowering and the transitional 2D renderer.
[[nodiscard]] CanvasRasterFit fit_canvas_raster(Size viewport, Size texture,
                                                compiled::BackgroundFit fit) noexcept;
[[nodiscard]] compiled::CameraView
resolve_canvas_camera_view(const compiled::WorldPresentationSpace& space,
                           compiled::CameraView view) noexcept;

struct Mesh {
    MeshPrimitive primitive;
    std::optional<AssetId> texture = std::nullopt;
    std::optional<compiled::MaterialApplication> material = std::nullopt;
    bool transparent = false;
    Vec3 size{1, 1, 1};
    bool cast_shadows = true;
    bool receive_shadows = true;
    std::map<std::string, MaterialClockPolicy> material_clocks = {};
    std::optional<StageSurfaceSource> surface = std::nullopt; // Replaces texture and material.
    bool operator==(const Mesh&) const = default;
};

// Host-resolved Model occurrence. Asset identity remains logical; all model
// selectors are indices into the pinned Prepared Model, with optional host-resolved
// binding/name maps and playback catalog metadata for headless runtime evaluation.
struct ModelMaterialOverride {
    std::optional<compiled::MaterialApplication> application;
    std::optional<ModelAlphaMode> alpha_mode;
    std::optional<float> alpha_cutoff;
    std::optional<bool> double_sided;
    bool operator==(const ModelMaterialOverride&) const = default;
};

// Resolved semantic Character inputs, carried only by projected occurrences.
// Their playback is reconstructed from the semantic actor, not SavedModelPlayback.
struct CharacterModelPresentation {
    CharacterId character;
    CharacterPresentationProfileId profile;
    std::vector<ModelClipRequest> clips = {};
    ModelPoseOverrideStep pose = {};
    ModelPoseOverrideStep expression = {};
    ModelPoseOverrideStep appearance = {};
    std::map<std::string, std::set<std::uint32_t>> masks = {};
    std::uint64_t pose_fade_ms = 0;
    std::optional<std::uint64_t> expression_fade_ms = std::nullopt;
    compiled::CharacterExpressionSmoothing expression_smoothing = {};
    std::optional<compiled::CharacterModelBlink> blink = std::nullopt;
    std::optional<compiled::CharacterModelSpeaking> speaking = std::nullopt;
    CharacterExpressionBlinkPolicy blink_policy = CharacterExpressionBlinkPolicy::Inherit;
    CharacterExpressionMouthPolicy mouth_policy = CharacterExpressionMouthPolicy::Override;
    std::optional<std::vector<std::string>> mouth_morphs = std::nullopt;
    bool auto_mouth_mask = true;
    // False on a Dialogue Stage Slot that does not follow the speaker.
    bool speaker_sync = true;
    bool actor_speaking = false;
    std::optional<CharacterPoseId> pose_id = std::nullopt;
    std::optional<CharacterExpressionId> expression_id = std::nullopt;
    std::optional<CharacterIdleId> idle_id = std::nullopt;
    std::set<AssetId> gesture_libraries = {};
    // VRM channels that blend over the lower layers instead of replacing them.
    std::map<std::string, double> expression_blends = {};
    std::optional<ExpressionChannel> expression_channel = std::nullopt;
    double expression_weight = 1;
    std::map<std::string, compiled::CharacterProfileLayerOverrides::ModelOverrides, std::less<>>
        motion_expressions = {};
    bool operator==(const CharacterModelPresentation&) const = default;
};

// Explicit glTF gaze rig. Absent on VRM Models, where canonical humanoid
// bone bindings and rest orientations provide the aim chain.
struct ModelGazeBinding {
    std::uint32_t head;
    std::optional<std::uint32_t> neck = std::nullopt;
    std::optional<std::uint32_t> chest = std::nullopt;
    bool operator==(const ModelGazeBinding&) const = default;
};

struct Model {
    AssetId asset;
    PreparedModelStaticOccurrence occurrence;
    std::map<ModelTextureKey, AssetId> textures;
    std::vector<std::uint32_t> excluded_clips;
    std::uint32_t ozz_clip_count = 0;
    std::string structure_hash{};
    std::optional<ModelPlaybackCatalog> playback_catalog = std::nullopt;
    std::vector<ModelClipRequest> initial_clips = {};
    std::map<std::string, std::uint32_t> clip_keys = {};
    std::map<std::string, std::uint32_t> node_keys = {};
    // Host-certified number of included glTF nodes, including empty/sheared
    // nodes. Missing denotes legacy compiled data, never valid for transient use.
    std::optional<std::uint32_t> active_node_count = std::nullopt;
    bool cast_shadows = true;
    bool receive_shadows = true;
    // Preserve whether the author explicitly requested casting, for diagnostics
    // after the selected Prepared Model geometry has been admitted.
    bool explicit_cast_shadows = false;
    std::map<std::uint32_t, bool> node_visibility = {};
    std::map<std::string, double> morph_weights = {};
    std::map<std::uint32_t, ModelMaterialOverride> material_overrides = {};
    std::optional<CharacterModelPresentation> character = std::nullopt;
    std::map<std::string, double> expression_weights = {};
    std::optional<ModelGazeIntent> gaze = std::nullopt;
    std::vector<ModelIkIntent> ik = {};
    std::optional<ModelGazeBinding> gaze_binding = std::nullopt;
    std::map<std::string, std::uint32_t> humanoid_bone_keys = {};
    std::optional<Vec3> spring_wind = std::nullopt;

    [[nodiscard]] ModelPlaybackCatalog effective_playback_catalog() const
    {
        ModelPlaybackCatalog catalog = playback_catalog.value_or(ModelPlaybackCatalog{});
        catalog.excluded.clear();
        for (const auto clip : excluded_clips)
            catalog.excluded.insert(clip);
        return catalog;
    }
    [[nodiscard]] std::optional<std::uint32_t> resolve_clip(std::string_view key) const
    {
        if (const auto found = clip_keys.find(std::string(key)); found != clip_keys.end())
            return found->second;
        return std::nullopt;
    }
    [[nodiscard]] std::optional<std::uint32_t>
    resolve_clip(std::string_view key, const std::optional<AssetId>& library) const
    {
        if (!library)
            return resolve_clip(key);
        if (playback_catalog) {
            const auto keys = playback_catalog->external_clip_keys.find(*library);
            if (keys != playback_catalog->external_clip_keys.end()) {
                const auto found = keys->second.find(std::string(key));
                if (found != keys->second.end())
                    return found->second;
            }
        }
        return std::nullopt;
    }
    [[nodiscard]] const ModelClipDefinition*
    clip_definition(std::uint32_t index, const std::optional<AssetId>& library = std::nullopt) const
    {
        if (!playback_catalog)
            return nullptr;
        const auto* clips = &playback_catalog->clips;
        if (library) {
            const auto found = playback_catalog->external_clips.find(*library);
            if (found == playback_catalog->external_clips.end())
                return nullptr;
            clips = &found->second;
        }
        return index < clips->size() ? &(*clips)[index] : nullptr;
    }
    [[nodiscard]] std::optional<std::uint32_t> resolve_node(std::string_view key) const
    {
        if (const auto found = node_keys.find(std::string(key)); found != node_keys.end())
            return found->second;
        return std::nullopt;
    }
    [[nodiscard]] std::optional<std::uint32_t>
    resolve_character_mask_node(std::string_view key) const
    {
        const auto bone = humanoid_bone_keys.find(std::string(key));
        return bone != humanoid_bone_keys.end() ? std::optional{bone->second} : resolve_node(key);
    }
    [[nodiscard]] std::optional<std::uint32_t> resolve_writable_node(std::string_view key) const
    {
        const auto node = resolve_node(key);
        if (!node || !playback_catalog || *node >= playback_catalog->writable.size() ||
            !playback_catalog->writable[*node])
            return std::nullopt;
        return node;
    }
    [[nodiscard]] std::optional<std::uint32_t>
    resolve_motion_channel(const MotionChannel& channel) const
    {
        if (!channel.model_node)
            return std::nullopt;
        if (channel.property != MotionProperty::ModelMorphWeight)
            return resolve_writable_node(*channel.model_node);
        if (!playback_catalog)
            return std::nullopt;
        const auto& keys = playback_catalog->morph_keys;
        const auto found = keys.find(*channel.model_node);
        if (found == keys.end() || found->second.empty())
            return std::nullopt;
        std::uint32_t index = 0;
        for (const auto& [key, targets] : keys) {
            if (targets == found->second)
                return index;
            ++index;
        }
        return std::nullopt;
    }
    bool operator==(const Model&) const = default;
};

[[nodiscard]] DiagnosticResult<ModelClipRequest>
resolve_motion_model_clip(const Model& model, const MotionModelClip& clip, double weight);

// Immutable per-Asset spawn metadata, prepared against the same pinned source
// as the geometry artifact. No physical source parsing is performed in Lua.
struct ModelSpawnScene {
    std::string name;
    Model model;
    std::vector<std::uint32_t> roots;
    std::map<std::uint32_t, std::vector<std::uint32_t>> node_materials;
    std::map<std::string, std::uint32_t> texture_keys;
    std::map<std::string, std::uint32_t> root_keys;
    std::map<std::uint32_t, std::string> node_names = {};
    std::map<std::string, std::uint32_t> node_bindings = {};
    std::set<std::uint32_t> unlit_materials = {};
    // Asset-global mesh indices of scene nodes that instantiate geometry.
    std::map<std::uint32_t, std::uint32_t> node_meshes = {};
};
struct ModelSpawnCatalog {
    std::optional<std::uint32_t> default_scene;
    std::vector<ModelSpawnScene> scenes;
    std::string source_revision;
};

using NamedModelTextures = std::map<std::string, std::map<ModelTextureChannel, AssetId>>;
struct ModelSpawnMaterialOverride {
    std::optional<MaterialId> material;
    std::vector<compiled::MaterialApplicationParameterOverride> parameters;
    std::vector<compiled::MaterialApplicationTextureOverride> textures;
    std::optional<ModelAlphaMode> alpha_mode;
    std::optional<float> alpha_cutoff;
    std::optional<bool> double_sided;
};
using NamedModelMaterials = std::map<std::string, ModelSpawnMaterialOverride>;

[[nodiscard]] Result<void, Diagnostics>
validate_model_slot_application(const Model& model, std::uint32_t slot,
                                const compiled::MaterialInterfaceResource* material_interface);

[[nodiscard]] Result<Model, Diagnostics>
select_spawn_model(const ModelSpawnCatalog& catalog, std::optional<std::string_view> scene,
                   const std::optional<std::vector<std::string>>& roots,
                   const NamedModelTextures& textures,
                   const std::optional<ModelSceneOrdinal>& ordinal = {},
                   const NamedModelMaterials& material_overrides = {});
[[nodiscard]] DiagnosticResult<void>
apply_character_model_humanoid_profile(Model& model,
                                       const compiled::CharacterModelProfile& profile);

// All durable playback entrypoints share selector resolution and arbitration.
struct ModelPoseInputs;
[[nodiscard]] Result<ModelPlayback, Diagnostics>
apply_model_playback_command(const Model& model, const ModelPlayback* previous,
                             const compiled::ModelPlaybackCommand& command, bool skipping = false,
                             const ModelPoseInputs* source = nullptr, bool disposable = false);
[[nodiscard]] bool character_model_intent_command(compiled::ModelPlaybackAction action);
[[nodiscard]] bool character_model_intent_only(const ModelPlayback& playback);

struct Camera {
    CameraProjection projection;
    // A Canvas lens may constrain its view to a world rectangle. A missing
    // constraint means overscan, including for explicitly authored Stages.
    std::optional<compiled::WorldPresentationRect> canvas_containment = std::nullopt;
    bool operator==(const Camera&) const = default;
};

struct InputRegion {
    InputRegionId id;
    std::variant<Rect, InputBox> shape;
    std::optional<AssetId> alpha_mask = std::nullopt;
    float alpha_threshold = 0.5f;
    // Animated and video-backed Regions sample their owning Visual, not a fixed image.
    bool sample_visual_alpha = false;
    bool admits_input = true;
    std::int32_t input_order = 0;
    // Optional source-image UV remapping (legacy cropped raster hotspots).
    Rect source_uv{0, 0, 1, 1};
    bool include_max_x = true;
    bool include_max_y = true;
    std::optional<compiled::ResolvedHotspotTarget> target = std::nullopt;
    std::optional<CompositionSignalEmission> signal = std::nullopt;
    // Retain the authored "bounds" linkage for disposable editor samples.
    // An explicitly authored rect remains independent, even if it has the
    // same initial coordinates.
    bool canvas_bounds_linked = false;
    // Passive editor-only Room hotspot identity, including inert drafts.
    std::optional<HotspotId> room_authoring_hotspot = std::nullopt;
    // Optional simple polygon in normalized coordinates within the Rect.
    // Empty means the entire rectangle, preserving existing V1 lowering.
    std::vector<Vec2> polygon = {};
    float hit_tolerance_px = 0;
    // V1 Room/Interactable Hotspots rank input_order only within their owner.
    bool legacy_owner_order = false;
    InputMaskMode mask_mode = InputMaskMode::Alpha;
    std::optional<std::uint8_t> mask_index = std::nullopt;
    compiled::HotspotHighlight highlight = compiled::NoHotspotHighlight{};
    // Realized crop in the authored polygon's normalized envelope. Keeping
    // the original vertices avoids joining disconnected concave components.
    Rect polygon_uv{0, 0, 1, 1};
    std::optional<compiled::CursorTarget> cursor = std::nullopt;
    // Explicit geometry is expressed in this resolved Model Node's local space.
    std::optional<std::uint32_t> model_node = std::nullopt;
    [[nodiscard]] bool has_highlight() const noexcept
    {
        return !std::holds_alternative<compiled::NoHotspotHighlight>(highlight);
    }
    [[nodiscard]] std::optional<InputRegionMaskDependency> highlight_mask() const
    {
        if (!alpha_mask || sample_visual_alpha || !has_highlight())
            return std::nullopt;
        return InputRegionMaskDependency{
            *alpha_mask,
            {mask_mode, mask_mode == InputMaskMode::Indexed ? .5f : alpha_threshold, mask_index}};
    }
    [[nodiscard]] bool uses_explicit_mask_coverage() const noexcept
    {
        return mask_mode != InputMaskMode::Alpha;
    }
    bool operator==(const InputRegion&) const = default;
};

inline constexpr float max_input_region_hit_tolerance_px = 64;
inline constexpr std::size_t max_input_region_polygon_vertices = 128;

// Triangulate the exact analytic coverage, clipping to the realized crop.
// Each triangle is in visible-envelope UV coordinates; no tolerance or
// raster resampling is applied. nullopt denotes invalid geometry.
[[nodiscard]] std::optional<std::vector<std::array<Vec2, 3>>>
input_region_highlight_triangles(const InputRegion& region);

// Lower a reusable normalized Interactable region into the owning raster's
// local coordinates. Semantic eligibility is resolved per live Instance.
[[nodiscard]] InputRegion
lower_interactable_input_region(const compiled::InteractableInputRegion& region, Rect owner_bounds,
                                bool admits_input, StageSpace space = StageSpace::Canvas2D);

struct LayoutSurface {
    LayoutId layout;
    RenderSurfaceId surface;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::optional<compiled::MaterialApplication> material = std::nullopt;
    bool operator==(const LayoutSurface&) const = default;
};

enum class StageTextAlignment {
    Start,
    Center,
    End
};
enum class StageTextWrap {
    None,
    Word,
    Character
};

struct StageText {
    TextContent content;
    std::optional<TextStyleId> style = std::nullopt;
    Rect bounds{0, 0, 1, 1};
    StageTextAlignment alignment = StageTextAlignment::Start;
    StageTextWrap wrap = StageTextWrap::Word;
    double reveal = 1.0;
    double reveal_feather_glyphs = 1.0;
    double pixels_per_meter = 100.0;
    // Presentation-local override for a transient literal. Not authored or serialized.
    std::optional<MaterialId> transient_material = std::nullopt;
    bool operator==(const StageText&) const = default;
};

struct DropRegion {
    // Local XY envelope; polygon vertices and masks use normalized top-left UVs.
    Rect bounds{0, 0, 1, 1};
    std::vector<Vec2> polygon;
    std::optional<AssetId> mask;
    bool operator==(const DropRegion&) const = default;
};

struct DropDepthMask {
    AssetId image;
    float min_scale = 1;
    float max_scale = 1;
    std::optional<std::array<std::int32_t, 2>> painter_order = std::nullopt;
    std::optional<std::array<float, 2>> zpos = std::nullopt;
    bool operator==(const DropDepthMask&) const = default;
};

struct CanvasDropRegion {
    DropRegion region;
    std::optional<DropDepthMask> depth;
    bool operator==(const CanvasDropRegion&) const = default;
};

struct WorldDropPlane {
    DropRegion region;
    bool operator==(const WorldDropPlane&) const = default;
};

struct DropSlot {
    StageNodeAddress anchor;
    float radius = 0;
    bool operator==(const DropSlot&) const = default;
};

struct WorldDropSlots {
    std::vector<DropSlot> slots;
    bool operator==(const WorldDropSlots&) const = default;
};

struct DropSurface {
    std::variant<CanvasDropRegion, WorldDropPlane, WorldDropSlots> geometry;
    bool operator==(const DropSurface&) const = default;
};

inline constexpr std::uint32_t max_stage_transient_nodes = 2048;
inline constexpr std::uint32_t default_stage_controller_transient_nodes = 512;
inline constexpr std::uint32_t max_stage_controller_live_models = 64;

enum class StageControllerEscapeBehavior {
    ShellPause,
    CancelActivity,
    ControllerInput
};

struct StageActivityContract {
    std::map<std::string, CompositionInputType> inputs = {};
    std::map<std::string, std::optional<CompositionInputType>> outcomes;
    bool allow_cancel = false;
    bool operator==(const StageActivityContract&) const = default;
};

struct StageControllerDependencies {
    std::set<AssetId> assets;
    std::set<AssetId> models;
    std::set<MaterialId> materials;
    std::set<AnimationId> animations;
    std::set<TextStyleId> text_styles;
    std::set<CompositionId> compositions;
    std::set<AssetId> audio;
    std::set<StageId> stages;
    bool operator==(const StageControllerDependencies&) const = default;
};

struct StageControllerAttachment {
    ScriptId script;
    LayoutClockDomain clock = LayoutClockDomain::Gameplay;
    std::optional<std::uint32_t> fixed_step_ms = std::nullopt;
    StageControllerEscapeBehavior escape_behavior = StageControllerEscapeBehavior::ShellPause;
    std::uint32_t max_transient_nodes = default_stage_controller_transient_nodes;
    std::optional<StageActivityContract> activity_contract = std::nullopt;
    StageControllerDependencies dependencies = {};
    // Declares the HUD Channel contract this Controller supplies. Never mounts UI by itself.
    std::optional<LayoutId> hud_layout = std::nullopt;
    // Certified compiler evidence; assets here are specifically Image Assets.
    StageControllerDependencies inferred_dependencies = {};
    bool requires_spatial_3d = false;
    bool operator==(const StageControllerAttachment&) const = default;
};

using StageBlendMode = stage_node_registry::BlendMode;

// Rows R, G, B, A over straight display-referred (r, g, b, a, 1).
using ColorMatrix = std::array<float, 20>;
inline constexpr ColorMatrix identity_color_matrix{1, 0, 0, 0, 0, 0, 1, 0, 0, 0,
                                                   0, 0, 1, 0, 0, 0, 0, 0, 1, 0};

// One channel of an Image Asset or a live Stage output that hides artwork. The mask rectangle
// starts on the drawn artwork, or on the Node-local bounds, then scales and turns around its centre
// and moves by `offset`: fractions of the artwork (y down), or Node-local units along the Node's
// axes.
struct VisualMask {
    std::variant<AssetId, StageSurfaceSource> source;
    stage_node_registry::VisualMaskChannel channel =
        stage_node_registry::default_visual_mask_channel;
    stage_node_registry::VisualMaskCoordinates coordinates =
        stage_node_registry::default_visual_mask_coordinates;
    Vec2 offset{};
    Vec2 scale{1, 1};
    float rotation = 0; // Degrees.
    bool invert = false;
    stage_node_registry::VisualMaskCoverage coverage =
        stage_node_registry::default_visual_mask_coverage;
    float cutoff = 0.5f;
    float feather = 0;
    [[nodiscard]] const AssetId* image() const noexcept { return std::get_if<AssetId>(&source); }
    [[nodiscard]] const StageSurfaceSource* surface() const noexcept
    {
        return std::get_if<StageSurfaceSource>(&source);
    }
    bool operator==(const VisualMask&) const = default;
};

struct EmissionMask {
    AssetId image;
    stage_node_registry::VisualMaskChannel channel = stage_node_registry::default_emission_channel;
    bool operator==(const EmissionMask&) const = default;
};

struct Emission {
    Color tint{1, 1, 1, 1};
    float strength = stage_node_registry::default_emission_strength;
    std::optional<EmissionMask> mask = std::nullopt;
    bool operator==(const Emission&) const = default;
};

// On a flattened Node this targets the completed group, never the Node's own drawable.
struct Compositing {
    StageBlendMode blend_mode = stage_node_registry::default_blend_mode;
    // Node-local. Constrains children only, never the Node's own drawable.
    std::optional<Rect> clip = std::nullopt;
    std::optional<ColorMatrix> color_matrix = std::nullopt;
    std::optional<VisualMask> mask = std::nullopt;
    // Logical pixels of the group's drawing frame. Flattened groups only.
    float blur_radius = 0;
    std::optional<Emission> emission = std::nullopt;
    bool operator==(const Compositing&) const = default;
};

// Optional per-vertex strength, read from one linear channel stretched over the artwork.
struct DeformationInfluence {
    AssetId image;
    stage_node_registry::InfluenceChannel channel = stage_node_registry::default_influence_channel;
    bool operator==(const DeformationInfluence&) const = default;
};

// Bends artwork back and forth like a stem. The line through `anchor` along `direction` stays
// still, and the farthest edge from it moves by the whole amplitude.
struct SwayDeformation {
    Vec2 direction{1, 0};  // Node-local. Only its angle counts.
    float amplitude = 0;   // Node-local units.
    float frequency = .5f; // Hertz.
    float phase = 0;       // Degrees.
    Vec2 anchor{.5f, 0};   // Fractions of the artwork, y down.
    float tilt = 0;
    bool operator==(const SwayDeformation&) const = default;
};

// One planar transform about its own pivot.
struct WeightedTransformSlot {
    Vec2 pivot{.5f, .5f}; // Fractions of the artwork, y down.
    Vec2 translation{};   // Node-local units.
    Vec2 scale{1, 1};     // Negative mirrors.
    float rotation = 0;   // Degrees, in the direction the Node itself turns.
    bool operator==(const WeightedTransformSlot&) const = default;
};

// Independent transforms of the rest shape, weighted by the R, G, B and A of the influence image.
// It has no motion of its own, so the clock and the influence channel do not apply.
struct WeightedTransformDeformation {
    std::array<std::optional<WeightedTransformSlot>, 4> slots;
    bool operator==(const WeightedTransformDeformation&) const = default;
};

// Turns points about the line through `pivot`, more the farther they are along `axis`. Both sides
// curve the same way, and points keep their distance from the line. Tilt 0 stays in the plane, 90
// curves it toward the front.
struct BendDeformation {
    Vec2 axis{0, 1};    // Node-local. Only its angle counts.
    Vec2 pivot{.5f, 0}; // Fractions of the artwork, y down.
    float angle = 0;    // Degrees at the farthest point, in the direction the Node itself turns.
    float falloff = 1;  // Exponent of the relative distance.
    float tilt = 0;     // Degrees.
    bool operator==(const BendDeformation&) const = default;
};

// A sine that travels along `direction` and moves points across it. Phase is measured from the
// middle of the artwork. Tilt 90 moves points toward the front instead.
struct WaveDeformation {
    Vec2 direction{1, 0};   // Node-local. Only its angle counts.
    float amplitude = 0;    // Node-local units.
    float wavelength = 100; // Node-local units.
    float speed = 0;        // Node-local units per second.
    float phase = 0;        // Degrees.
    float tilt = 0;         // Degrees.
    bool operator==(const WaveDeformation&) const = default;
};

// Scales about the pivot. It has no motion of its own.
struct ExpandDeformation {
    Vec2 pivot{.5f, .5f}; // Fractions of the artwork, y down.
    Vec2 scale{1, 1};     // At full strength.
    float strength = 1;
    bool operator==(const ExpandDeformation&) const = default;
};

// Moves points by the signed colors of the influence image, 2 * sample - 1. It has no motion of its
// own, and the influence channel does not apply.
struct DisplacementMapDeformation {
    Vec2 amplitude{}; // Node-local units.
    float depth = 0;  // Node-local units toward the front.
    // The color channel that moves x, y and z.
    std::array<std::uint8_t, 3> channels = stage_node_registry::default_displacement_channels;
    bool alpha_influence = false;
    // Places the map on the artwork: about its middle, in fractions with y down.
    Vec2 uv_offset{};
    Vec2 uv_scale{1, 1};
    float uv_rotation = 0; // Degrees, in the direction the Node itself turns.
    bool operator==(const DisplacementMapDeformation&) const = default;
};

using RippleCenterMode = stage_node_registry::RippleCenterMode;

// One stateless analytic radial disturbance around an authored or pointer-driven center.
struct InteractiveRippleDeformation {
    RippleCenterMode center_mode = stage_node_registry::default_ripple_center_mode;
    Vec2 center{.5f, .5f};  // Fractions of the artwork, y down. Used in parameter mode.
    float radius = 100;     // Node-local units. Zero draws the flat shape.
    float amplitude = 0;    // Node-local units.
    float wavelength = 100; // Node-local units.
    float speed = 0;        // Node-local units per second.
    float phase = 0;        // Degrees.
    bool operator==(const InteractiveRippleDeformation&) const = default;
};

// Moves the vertices of the Node's grid while drawing. Picking and visual alpha never see it. On a
// flattened Node it targets the completed group.
struct Deformation {
    std::variant<SwayDeformation, WeightedTransformDeformation, BendDeformation, WaveDeformation,
                 ExpandDeformation, DisplacementMapDeformation, InteractiveRippleDeformation>
        behavior;
    LayoutClockDomain clock = LayoutClockDomain::Gameplay;
    std::optional<DeformationInfluence> influence = std::nullopt;
    bool operator==(const Deformation&) const = default;
};

enum class AudioSourcePlayback : std::uint8_t {
    Loop,
    OneShot,  // Silent until triggered.
    Interval, // Waits a random delay before each firing.
};

// A sound that follows its Node. Not drawable, and never part of saved desired audio.
struct AudioSource {
    AssetId asset;
    AudioSourcePlayback playback = AudioSourcePlayback::Loop;
    compiled::AudioPurpose purpose = compiled::AudioPurpose::Ambience;
    bool playing = true;
    float gain = 1;
    float pitch = 1;
    compiled::AudioLoopOverride loop_range = {};
    compiled::AudioPausePolicy pause_policy = compiled::AudioPausePolicy::Gameplay;
    // A Canvas always pans and keeps the World settings unused.
    AcousticMode mode = AcousticMode::Spatial;
    std::optional<AcousticAttenuation> attenuation = std::nullopt;
    std::optional<AcousticCone> cone = std::nullopt;
    // Semitones either way, drawn once per firing. Loops have none.
    float pitch_jitter = 0;
    std::uint32_t min_interval_ms = 0;
    std::uint32_t max_interval_ms = 0;
    bool operator==(const AudioSource&) const = default;
};
[[nodiscard]] bool valid_audio_source(const AudioSource& source);
[[nodiscard]] constexpr compiled::AudioPurpose
default_audio_source_purpose(AudioSourcePlayback playback) noexcept
{
    return playback == AudioSourcePlayback::OneShot ? compiled::AudioPurpose::SoundEffect
                                                    : compiled::AudioPurpose::Ambience;
}
inline constexpr float max_audio_pitch_jitter = 12;
inline constexpr std::uint32_t max_audio_interval_ms = 86'400'000;
// Voices of Audio Sources across every mounted Stage, silent and muted ones included. Loops are
// mandatory, so only they can reject a revision. One-shots and intervals share what is left.
inline constexpr std::size_t max_attached_audio_voices = 32;
// Both sides of a whole-Stage transition, with a source on both sides counted once.
inline constexpr std::size_t max_overlapping_audio_voices = 2 * max_attached_audio_voices;

// A 2D GPU field stepped at a fixed rate. Not drawable: Materials of the same definition sample it.
// Its buffers are disposable, so a save keeps only the time scale.
struct SimulationAttachment {
    compiled::MaterialApplication material;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    std::uint8_t attachment_count = 1;
    std::uint16_t fixed_fps = 60;
    std::uint16_t max_substeps = 4;
    std::uint32_t seed = 0;
    std::uint16_t prewarm_steps = 0;
    LayoutClockDomain pause_policy = LayoutClockDomain::Gameplay;
    float time_scale = 1; // 0 freezes the field without clearing it.
    std::optional<PointerBrush> pointer_brush = std::nullopt;
    bool operator==(const SimulationAttachment&) const = default;
};
[[nodiscard]] bool valid_simulation(const SimulationAttachment& simulation);
inline constexpr std::string_view simulation_time_scale_parameter = "simulationSurface.timeScale";

// A drawable GPU particle pool, stepped like a Simulation Surface. Its buffers and spawn state are
// disposable.
struct ParticleEmitter {
    compiled::MaterialApplication process_material;
    compiled::MaterialApplication draw_material;
    std::uint32_t max_particles = 1024;
    bool emitting = true;
    bool one_shot = false; // Emits `burst_count` once instead of following `rate`.
    std::optional<std::uint32_t> burst_count = std::nullopt; // Defaults to `max_particles`.
    float rate = 60;                                         // Particles per second.
    // World-space particles keep their place when the Node moves.
    bool local_space = true;
    std::uint16_t fixed_fps = 60;
    std::uint16_t max_substeps = 4;
    std::uint32_t seed = 0;
    std::uint16_t prewarm_steps = 0;
    LayoutClockDomain pause_policy = LayoutClockDomain::Gameplay;
    // Always has explicit bounds: a pool has no artwork rectangle to derive them from.
    std::optional<PointerBrush> pointer_brush = std::nullopt;
    float rate_scale = 1;
    float speed_scale = 1;
    bool operator==(const ParticleEmitter&) const = default;
};
inline constexpr std::string_view particle_rate_scale_parameter = "particleEmitter.rateScale";
inline constexpr std::string_view particle_speed_scale_parameter = "particleEmitter.speedScale";
// Stands in for artwork where a mask needs a size: one unit around the Node origin.
inline constexpr Rect particle_artwork_bounds{-.5f, -.5f, 1, 1};
inline constexpr float max_particle_rate = 1'000'000;
[[nodiscard]] bool valid_particle_emitter(const ParticleEmitter& emitter);

using StageAttachment =
    std::variant<Visual, Mesh, Camera, InputRegion, LayoutSurface, StageText, DropSurface,
                 StageControllerAttachment, Model, Light, Compositing, Deformation, AudioSource,
                 SimulationAttachment, ParticleEmitter, Collider>;

[[nodiscard]] bool accepts_stage_impulse(std::span<const StageAttachment> attachments,
                                         std::span<const ReactiveDriver> drivers,
                                         const StageImpulse& impulse);

[[nodiscard]] StageBlendMode
stage_blend_mode(std::span<const StageAttachment> attachments) noexcept;
// Reads one Compositing, Deformation, Audio Source or Simulation Surface value. Empty when the Node
// cannot carry that parameter. A flattened group accepts blur even without a Compositing
// attachment.
[[nodiscard]] std::optional<StageParameterValue>
stage_parameter(std::span<const StageAttachment> attachments, bool flatten,
                std::string_view path) noexcept;
[[nodiscard]] std::optional<StageParameterValue>
stage_parameter(const Emission* emission, const VisualMask* mask, const Deformation* deformation,
                std::optional<float> blur_radius, std::string_view path) noexcept;
// Writes a checked value. False when the target or the value does not fit.
[[nodiscard]] bool set_stage_parameter(std::vector<StageAttachment>& attachments, bool flatten,
                                       std::string_view path, const StageParameterValue& value);
[[nodiscard]] bool supports_motion_channel(std::span<const StageAttachment> attachments,
                                           bool flatten, const MotionChannel& channel) noexcept;
[[nodiscard]] bool apply_stage_parameters(std::vector<StageAttachment>& attachments, bool flatten,
                                          const StageParameterOverride& patch);
void apply_stage_parameters(VisualMask& mask, const StageParameterOverride& values);
void apply_stage_parameters(Emission& emission, const StageParameterOverride& values);
void apply_stage_parameters(Deformation& deformation, const StageParameterOverride& values);
[[nodiscard]] const Compositing*
stage_compositing(std::span<const StageAttachment> attachments) noexcept;
// Empty for an absent or identity matrix, so a neutral grade costs nothing.
[[nodiscard]] std::optional<ColorMatrix>
stage_color_matrix(std::span<const StageAttachment> attachments) noexcept;
[[nodiscard]] const VisualMask*
stage_visual_mask(std::span<const StageAttachment> attachments) noexcept;

[[nodiscard]] const AudioSource*
stage_audio_source(std::span<const StageAttachment> attachments) noexcept;
struct StageNode;
struct MountedStage;
struct MountedStageNode;
// Every Material Application that draws this Node. A Simulation Surface's own Material is not one.
[[nodiscard]] std::vector<const compiled::MaterialApplication*>
stage_node_materials(const StageNode& node);
[[nodiscard]] std::vector<const compiled::MaterialApplication*>
stage_node_materials(const MountedStageNode& node);
[[nodiscard]] std::optional<StageOccurrenceId> resolve_mounted_simulation_surface(
    const MountedStage& stage, const MountedStageNode& consumer,
    const compiled::MaterialApplicationSimulationOverride& binding) noexcept;
[[nodiscard]] const SimulationAttachment*
stage_simulation(std::span<const StageAttachment> attachments) noexcept;
[[nodiscard]] const ParticleEmitter*
stage_particle_emitter(std::span<const StageAttachment> attachments) noexcept;
// The direct Video Visual of a Node that opts into its soundtrack.
struct AudibleStageVideo {
    std::size_t attachment;
    const compiled::VideoVisual* video;
    const VideoAudio* audio;
    LayoutClockDomain clock;
};
[[nodiscard]] std::optional<AudibleStageVideo>
audible_stage_video(std::span<const StageAttachment> attachments) noexcept;
[[nodiscard]] float stage_blur_radius(std::span<const StageAttachment> attachments) noexcept;
[[nodiscard]] const Deformation*
stage_deformation(std::span<const StageAttachment> attachments) noexcept;

// A deformation at one moment, as fractions of a y-down artwork rectangle.
struct DeformationSample {
    Vec2 offset;                // Displacement now, at full strength.
    Vec2 reach;                 // Largest displacement on each axis at any time.
    std::array<float, 3> lever; // From (u, v, 1) to -1..1. Strength is its square.
    // At most one is set. It replaces `offset` and `lever`.
    std::optional<WeightedTransformSample> transform = std::nullopt;
    std::optional<CurveSample> curve = std::nullopt;
    float depth = 0;
    float depth_reach = 0;
    bool operator==(const DeformationSample&) const = default;
};
// Whether the shape changes on its own while time passes.
[[nodiscard]] bool deformation_moves(const Deformation& deformation) noexcept;
// `y_up` says which way the Node-local y axis, and so an authored direction, points.
// `pointer_uv` is the resolved local artwork UV (y down) for pointer-driven ripples.
[[nodiscard]] DeformationSample
sample_deformation(const Deformation& deformation, Vec2 size, double seconds, bool y_up = false,
                   std::optional<Vec2> pointer_uv = std::nullopt) noexcept;

// Rows from (u, v, 1) on the base rectangle, top-left origin, to mask UV. `size` is the base
// rectangle in Node-local units; `y_up` says which way its Node-local y axis points.
struct VisualMaskRows {
    std::array<float, 3> u;
    std::array<float, 3> v;
};
[[nodiscard]] VisualMaskRows visual_mask_rows(const VisualMask& mask, Vec2 size,
                                              bool y_up) noexcept;

struct DropSurfaceClaim {
    StageMountSlotId mount;
    StageNodeAddress node;
    bool operator==(const DropSurfaceClaim&) const = default;
};

// Borrowed CPU texels. Region masks use coverage, depth masks use luminance.
struct DropMaskView {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::span<const std::uint8_t> texels;
};
using DropMaskLookup = std::function<std::optional<DropMaskView>(const AssetId&, bool luminance)>;
using DropAnchorLookup = std::function<std::optional<Mat4>(const StageNodeAddress&)>;

struct SampledDropPlacement {
    Vec3 position;
    Quaternion rotation;
    float scale = 1;
    std::int32_t painter_order = 0;
    float zpos = 0;
    std::optional<Vec3> normal;
    std::uint64_t random_state = 0;
};

inline constexpr std::size_t max_drop_attempts = 64;

[[nodiscard]] bool valid_drop_surface(const DropSurface& surface,
                                      std::optional<StageSpace> space = std::nullopt);
// The supplied RNG state is never mutated. The caller commits the returned state
// only together with the successful world move.
[[nodiscard]] Result<SampledDropPlacement, Diagnostics>
sample_drop_surface(const DropSurface& surface, const Mat4& stage_from_node,
                    const CanvasPlacement& canvas, std::uint64_t random_state,
                    const DropMaskLookup& masks, const DropAnchorLookup& anchors,
                    std::optional<DropTarget> target = std::nullopt);

// The caller resolving the live instance's condition and target availability
// may admit input. Validation and dependency traversal use inert regions.
[[nodiscard]] Mesh lower_interactable_mesh(const compiled::InteractableMesh& mesh);
[[nodiscard]] InputRegion lower_world_interactable_input_region(
    const compiled::InteractableInputRegion& region, const compiled::InteractableMesh& mesh,
    const std::optional<InteractableInstanceId>& instance = std::nullopt, bool eligible = false);

// A highlight must have exactly one aligned raster owner. Share this lookup
// between validation, dependency traversal and realization.
[[nodiscard]] std::optional<std::size_t>
input_region_highlight_owner(const InputRegion& region,
                             std::span<const StageAttachment> attachments);
[[nodiscard]] std::optional<compiled::Visual>
input_region_highlight_source(const StageAttachment& attachment);

struct GridMesh {
    std::uint16_t columns = 1;
    std::uint16_t rows = 1;
    bool operator==(const GridMesh&) const = default;
};

inline constexpr std::size_t max_ambient_motion_entries = 8;

struct AmbientMotionEntry {
    AmbientMotionEntryId id;
    // Absent only until a Composition binding supplies it.
    std::optional<MotionTrackRef> track = std::nullopt;
    bool enabled = true;
    double playback_rate = 1;
    bool operator==(const AmbientMotionEntry&) const = default;
};
// Counts authored and added entries together. A disabled idle is not an entry.
[[nodiscard]] bool within_ambient_motion_limit(std::span<const AmbientMotionEntry> authored,
                                               const DesiredAmbientMotion& overrides) noexcept;

// Focused Room authoring provenance. These IDs identify fields in the Room
// record, never the synthetic Stage node name or an external Stage record.
using RoomAuthoringTarget =
    std::variant<RoomPlacementId, RoomAnchorId, RoomInteractableEntryId, RoomPropId,
                 RoomCastEntryId, RoomEnvironmentId, RoomOverlayId, HotspotId>;

// Places a Stage Node in the frame of one Node of its immediate parent's Model, or of an exact
// Stage Cast entry anchored on that parent.
struct ModelSocket {
    enum class Target : std::uint8_t {
        Binding,
        Bone
    };
    Target target = Target::Binding;
    std::string key;
    // Resolved from `key` against the parent Model; for cast sockets, resolved per realized Model.
    std::uint32_t node = 0;
    // Exact Stage Cast entry on the immediate parent anchor. Absent targets the parent's Model.
    std::optional<StageCastEntryId> cast = std::nullopt;
    bool operator==(const ModelSocket&) const = default;
};
// Most socketed Nodes on one path from a Stage root.
inline constexpr std::size_t max_model_socket_links = 8;

struct StageNode {
    StageNodeId id;
    Transform transform{};
    CanvasPlacement canvas{};
    std::vector<StageAttachment> attachments{};
    std::optional<CompositionId> composition = std::nullopt;
    std::vector<StageNode> children{};
    bool visible = true;
    std::optional<Rect> canvas_bounds = std::nullopt;
    bool flatten = false;
    // Fixed Node-local frame of the flattened group. It is never refitted.
    std::optional<Rect> flatten_bounds = std::nullopt;
    std::optional<GridMesh> grid_mesh = std::nullopt;
    std::optional<compiled::MaterialApplication> flatten_material = std::nullopt;
    // Generated idle. It plays only while the Node has no entries.
    std::optional<MotionTrack> ambient_motion = std::nullopt;
    CompositionInputs inputs = {};
    // Inputs read from a Global Property. `inputs` holds the current value: the declared default
    // until a session binds its own, or nothing while the Property is null.
    std::map<std::string, PropertyId> input_properties = {};
    CompositionBindings bindings = {};
    std::vector<AmbientMotionEntry> motion = {};
    std::vector<ReactiveDriver> reactive_drivers = {};
    // Projection-only authoring hint for Room placements carrying a Layout.
    // It is never an attachment or a gameplay draw.
    bool authoring_layout_placeholder = false;
    std::optional<RoomAuthoringTarget> room_authoring_target = std::nullopt;
    std::optional<RoomPlacementId> room_authoring_placement = std::nullopt;
    bool anchor = false;
    struct CanvasLayout {
        LayoutId layout;
        bool screen = false;
        Condition condition;
        std::int32_t order = 0;
        LayoutDuringModalActivity during_modal_activity{};
    };
    std::optional<CanvasLayout> canvas_layout = std::nullopt;
    std::optional<ModelSocket> model_socket = std::nullopt;
};

struct ViewportOutput {
    // Normalized rectangle relative to the fitted game viewport.
    Rect bounds{0, 0, 1, 1};
    bool admits_input = true;
    bool visible = true;
    // Derived only for Session overlay mounts, not authored output data.
    bool miss_pass_through = false;
    bool operator==(const ViewportOutput&) const = default;
};

struct StageSurfaceExtent {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool operator==(const StageSurfaceExtent&) const = default;
};
struct StageSurfaceScale {
    double value = 1; // Of the whole game viewport.
    bool operator==(const StageSurfaceScale&) const = default;
};
using StageSurfaceSize = std::variant<StageSurfaceScale, StageSurfaceExtent>;

[[nodiscard]] bool valid_stage_surface_size(const StageSurfaceSize& size) noexcept;
// Physical pixels for one producer. Relative axes round up.
[[nodiscard]] DiagnosticResult<StageSurfaceExtent>
resolve_stage_surface_extent(const StageSurfaceSize& size, double viewport_width,
                             double viewport_height, std::uint32_t device_max_axis);

struct SurfaceOutput {
    RenderSurfaceId surface;
    StageSurfaceSize size = StageSurfaceScale{};
    // Subtrees left out of this image and of input through it. Other outputs still see them.
    std::vector<StageNodeAddress> exclude = {};
    // Lets a consenting display send its pointer and focused keys to this Stage's Controllers.
    bool forward_input = false;
    bool operator==(const SurfaceOutput&) const = default;
};

inline constexpr std::size_t max_stage_output_postprocess_passes = 4;

struct StageOutputPass : compiled::MaterialApplication {
    LayoutClockDomain clock = LayoutClockDomain::Gameplay;
    bool operator==(const StageOutputPass&) const = default;
};

// Glow from visible pixels brighter than the threshold. HDR outputs only.
struct StageBloom {
    static constexpr float maximum_threshold = 64;
    static constexpr float maximum_intensity = 16;
    float threshold = 1;
    float soft_knee = 0.5f; // Fraction of the threshold.
    float intensity = 0.8f;
    float scatter = 0.7f;
    [[nodiscard]] constexpr bool valid() const noexcept
    {
        // False for NaN as well.
        const auto within = [](float value, float maximum) {
            return value >= 0 && value <= maximum;
        };
        return within(threshold, maximum_threshold) && within(soft_knee, 1) &&
               within(intensity, maximum_intensity) && within(scatter, 1);
    }
    bool operator==(const StageBloom&) const = default;
};

struct StageOutput {
    StageNodeAddress camera;
    std::variant<ViewportOutput, SurfaceOutput> target;
    std::vector<StageOutputPass> postprocess = {};
    ColorPipeline color_pipeline = ColorPipeline::Sdr;
    std::optional<StageBloom> bloom = std::nullopt;
    // Viewports only. A surface output is selected by its surface name.
    std::optional<StageOutputId> id = std::nullopt;
    bool operator==(const StageOutput&) const = default;
};

// Viewport IDs and surface names share one namespace per Stage. Empty when unnamed.
[[nodiscard]] std::string_view stage_output_name(const StageOutput& output) noexcept;

struct ResolvedStageOutput {
    StageOutputKey key;
    std::size_t index = 0; // Valid for these outputs only. Never save it.
};
// An absent selector means the first authored viewport, even when hidden. Empty when no output
// matches. Resolving a canonical key returns the same key.
[[nodiscard]] std::optional<ResolvedStageOutput>
resolve_stage_output(std::span<const StageOutput> outputs,
                     const std::optional<StageOutputId>& selector);
// Every output that a selector can name. A later viewport without an ID is left out.
[[nodiscard]] std::vector<ResolvedStageOutput>
stage_output_keys(std::span<const StageOutput> outputs);

[[nodiscard]] inline bool stage_has_hdr_output(std::span<const StageOutput> outputs) noexcept
{
    for (const auto& output : outputs)
        if (output.color_pipeline == ColorPipeline::Hdr)
            return true;
    return false;
}

struct StageCastEntry {
    StageCastEntryId id;
    StageNodePath node;
    CharacterId character;
    Condition condition;
    bool visible = true;
    std::optional<CharacterPresentationProfileId> profile_id = std::nullopt;
    std::optional<CharacterPoseId> pose_id = std::nullopt;
    std::optional<CharacterExpressionId> expression_id = std::nullopt;
    std::optional<CharacterAppearanceId> appearance_id = std::nullopt;
    std::optional<CharacterIdleId> idle_id = std::nullopt;
    // Supplied by the focused Character preview; authored cast always uses full intensity.
    double expression_weight = 1.0;
};

// Stable derived identity used by cast realization, durable intents, and Save validation.
[[nodiscard]] ScopedActorKey stage_cast_actor_key(const StageId& stage,
                                                  const StageCastEntryId& cast);
[[nodiscard]] StageNodeAddress stage_cast_model_address(const StageId& stage,
                                                        const StageCastEntryId& cast,
                                                        const StageNodePath& anchor);
[[nodiscard]] StageNodeAddress stage_cast_model_address(const StageId& stage,
                                                        const StageCastEntry& cast);
[[nodiscard]] std::optional<std::uint32_t> resolve_model_socket_node(const Model& model,
                                                                     const ModelSocket& socket);
[[nodiscard]] const StageCastEntry* find_stage_cast_model_target(const SpatialDefinitions& spatial,
                                                                 const StageId& stage,
                                                                 const StageNodeAddress& address);
[[nodiscard]] std::optional<Model>
select_stage_cast_model(const CompiledProject& project,
                        const compiled::CharacterDefinition& character, const StageCastEntry& cast);

struct Stage {
    StageId id;
    StageSpace space;
    std::vector<StageNode> nodes;
    std::vector<StageOutput> outputs;
    std::vector<MotionTrack> motion_tracks = {};
    StageContinuity continuity = StageContinuity::RoomLocal;
    std::vector<StageCastEntry> cast = {};
    ToneMapping tone_mapping = default_stage_tone_mapping(space);
    Vec3 spring_wind = {};
    // Absent elects the first visible viewport Camera.
    std::optional<StageNodeAddress> audio_listener = std::nullopt;
    // Synthetic host of one previewed Composition, whose own Stage outputs do not exist here.
    bool preview_host = false;
};

[[nodiscard]] inline bool valid_dynamic_stage_target(const Stage& stage)
{
    return !stage.id.text().starts_with("room:") && !stage.id.text().starts_with("archetype:");
}

// The primary must belong to the Stage itself, never an instantiated Composition.
[[nodiscard]] const StageControllerAttachment*
find_stage_activity_controller(const Stage& stage, StageNodePath* path = nullptr);

struct Composition {
    CompositionId id;
    std::vector<StageNode> nodes;
    std::vector<MotionTrack> motion_tracks = {};
    CompositionContract contract = {};
};

struct StageMount {
    StageMountKey key;
    StageId stage;
    std::optional<RoomVisitInstanceId> reset = std::nullopt;
    // The authored owner and slot when `key` was normalized to a continuous Stage. Sibling
    // surface references resolve among mounts declared by the same owner.
    std::optional<StageMountKey> declared = std::nullopt;
};

struct RoomCompositionSignalBinding {
    StageNodeAddress instance;
    std::string signal;
    std::variant<FeatureId, RoomExitId> target;
    bool operator==(const RoomCompositionSignalBinding&) const = default;
};

struct RoomStageSlotOccupant {
    RoomInteractableEntryId id;
    InteractableInstanceId interactable;
    Condition condition;
    bool visible = true;
    bool operator==(const RoomStageSlotOccupant&) const = default;
};

struct RoomStageSlotClaim {
    StageNodePath node;
    // Additive bridge to the current Room placement contract; the Stage node
    // itself supplies the spatial anchor, not the Room's legacy rectangle.
    RoomPlacementId placement;
    std::optional<std::string> group = std::nullopt;
    std::optional<TextContent> label = std::nullopt;
    std::vector<RoomStageSlotOccupant> occupants = {};
    bool operator==(const RoomStageSlotClaim&) const = default;
};

struct RoomStageRegionBinding {
    StageNodeAddress node;
    InputRegionId region;
    compiled::RoomHotspotTarget target;
    bool operator==(const RoomStageRegionBinding&) const = default;
};

struct RoomStageMount {
    StageMountSlotId slot;
    StageId stage;
    std::vector<RoomCompositionSignalBinding> signal_bindings = {};
    // An absent camera represents inherit, not an override of the authored output.
    std::optional<StageNodeId> camera = std::nullopt;
    std::vector<RoomStageSlotClaim> slot_claims = {};
    std::vector<RoomStageRegionBinding> region_bindings = {};
};

// Derived provenance from the owning Composition contract, not serialized
// runtime state. Editor tooling uses this to avoid editing through a binding
// or exposing arbitrary private nodes of a mounted Composition.
struct CompositionTransformBinding {
    std::string input;
    CompositionInputKind kind;
    bool viewport_handle = false;
    bool operator==(const CompositionTransformBinding&) const = default;
};

struct MountedStageNode {
    StageNodeKey key;
    AuthoredStageNodeId authored;
    StageOccurrenceId occurrence;
    std::optional<StageOccurrenceId> parent;
    Transform authored_transform;
    CanvasPlacement canvas;
    std::vector<StageAttachment> attachments;
    bool visible = true;
    std::optional<Rect> canvas_bounds = std::nullopt;
    bool flatten = false;
    // Fixed Node-local frame of the flattened group. It is never refitted.
    std::optional<Rect> flatten_bounds = std::nullopt;
    std::optional<GridMesh> grid_mesh = std::nullopt;
    std::optional<compiled::MaterialApplication> flatten_material = std::nullopt;
    // Generated idle. It plays only while the Node has no entries.
    std::optional<MotionTrack> ambient_motion = std::nullopt;
    std::optional<CompositionId> composition = std::nullopt;
    CompositionInputs composition_inputs = {};
    std::vector<AmbientMotionEntry> motion = {};
    std::vector<ReactiveDriver> reactive_drivers = {};
    bool authoring_layout_placeholder = false;
    std::map<std::string, CompositionTransformBinding> transform_bindings = {};
    std::optional<RoomAuthoringTarget> room_authoring_target = std::nullopt;
    std::optional<RoomPlacementId> room_authoring_placement = std::nullopt;
    bool operator==(const MountedStageNode&) const = default;
    // Copied from MountedStage::inherited_camera onto the baseline Camera, otherwise zero.
    Vec3 inherited_camera_offset{};
    // Presentation-local occurrence: its synthetic address is never a durable target.
    bool transient = false;
    LightOverride desired_light = {};
    StageParameterOverride desired_parameters = {};
    // A runtime writer may raise the blur later, so its whole legal range stays reserved.
    bool reserve_blur = false;
    bool anchor = false;
    // Latest one-shot trigger, or 0. Playback fires each serial once.
    std::uint64_t audio_trigger = 0;
    CompositionInputWrites composition_input_writes = {};
    StageChannelWrites channel_writes = {};
    // The Camera lens under a bound lens override. Its attachment holds the effective value.
    std::optional<CameraLens> underlying_lens = std::nullopt;
    std::optional<ModelSocket> model_socket = std::nullopt;
    // This Node or an ancestor has a Model Socket, so its world transform depends on a Model pose.
    bool follows_model = false;
};

// One binding that reads an animatable Composition Input.
struct StageInputRoute {
    // Index of the bound Node in its Stage.
    std::size_t node = 0;
    // CompositionInput passes the value to a nested mount. Null is the Visual tint.
    std::optional<MotionProperty> property = std::nullopt;
    std::string parameter = {};
    // The Material parameter belongs to the flattened group.
    bool flatten = false;
    std::optional<CompositionResponseMapping> mapping = std::nullopt;
    bool operator==(const StageInputRoute&) const = default;
};
struct StageInputRoutes {
    CompositionInputKind kind = CompositionInputKind::Number;
    // The value without animation.
    MotionValue base = 0.;
    // The outer input that supplies this one, as a mount Node index and an input name.
    std::optional<std::pair<std::size_t, std::string>> source = std::nullopt;
    std::vector<StageInputRoute> routes = {};
    // JSON pointers of the bindings that forbid animation, or translucent colors.
    std::string rate_binding = {};
    std::string opaque_binding = {};
    bool operator==(const StageInputRoutes&) const = default;
};
// Animatable inputs of every mount Node, by Node index and input name.
using StageInputRouteTable = std::map<std::size_t, std::map<std::string, StageInputRoutes>>;

[[nodiscard]] Result<void, Diagnostics>
validate_motion_input_target(const StageInputRouteTable& table, std::optional<std::size_t> node,
                             const MotionInputWriter& writer);

struct MountedStage {
    MountedStage(StageMountKey key, StageId stage, StageSpace space);
    ~MountedStage();
    MountedStage(const MountedStage&);
    MountedStage& operator=(const MountedStage&);
    MountedStage(MountedStage&&) noexcept;
    MountedStage& operator=(MountedStage&&) noexcept;

    StageMountKey key;
    StageId stage;
    StageSpace space;
    std::vector<MountedStageNode> nodes;
    std::vector<StageOutput> outputs;
    std::vector<MotionTrack> motion_tracks = {};
    std::map<StageNodePath, std::vector<StageNodeAddress>> cast_motion_targets = {};
    std::map<CompositionId, std::vector<MotionTrack>> composition_motion_tracks = {};
    std::optional<RoomVisitInstanceId> reset = std::nullopt;
    ToneMapping tone_mapping = default_stage_tone_mapping(space);
    Vec3 spring_wind = {};
    std::optional<StageNodeAddress> audio_listener = std::nullopt;
    // Continuous mounts only. An accepted publication writes it back to SessionState.
    std::optional<InheritedStageCamera> inherited_camera = std::nullopt;
    // Maps (mounted Composition occurrence, public export name) -> terminal Simulation Surface.
    std::map<std::pair<StageOccurrenceId, std::string>, StageOccurrenceId>
        composition_surface_exports = {};
    StageInputRouteTable input_routes = {};
    bool operator==(const MountedStage&) const = default;
};

// Gain and pitch of one Audio Source after its Stage Parameter writers.
struct StageAudioLevels {
    float gain = 1;
    float pitch = 1;
    bool operator==(const StageAudioLevels&) const = default;
};

// Scale multipliers of one Particle Emitter after its Stage Parameter writers.
struct EvaluatedParticleEmitter {
    float rate_scale = 1;
    float speed_scale = 1;
    bool operator==(const EvaluatedParticleEmitter&) const = default;
};

struct EvaluatedStageNode {
    StageOccurrenceId occurrence;
    EvaluatedTransform transform;
    // Present exactly for Audio Sources sampled with StageEvaluationSamples.
    std::optional<StageAudioLevels> audio = std::nullopt;
    // Likewise for Simulation Surfaces.
    std::optional<float> simulation_time_scale = std::nullopt;
    // Likewise for Particle Emitters.
    std::optional<EvaluatedParticleEmitter> particle_emitter = std::nullopt;
    // A Model Socket above this Node had no pose inputs, so the world transform leaves it out.
    // Such a Node may discover resources but never take input.
    bool socket_unresolved = false;
    // Joint of this Node's own Model Socket, relative to its parent. It comes between the two world
    // transforms, so code that composes the hierarchy itself must include it.
    std::optional<Mat4> socket_joint = std::nullopt;
    // Realized Model owner occurrence of the Model Socket governing this Node, used to invalidate
    // stale pointer captures when a cast Character is replaced under the same anchor.
    std::optional<StageOccurrenceId> socket_owner = std::nullopt;
};

struct EvaluatedDirectLight {
    StageOccurrenceId occurrence;
    Light light;
    Vec3 linear_rgb;
    Vec3 position;
    Vec3 direction;
    std::optional<Mat4> world = std::nullopt;
};

struct StageLighting {
    Vec3 sky{};
    Vec3 ground{};
    std::vector<EvaluatedDirectLight> direct;
    bool cap_exceeded = false;
};

// Evaluation is Stage-local; callers publish cap diagnostics once per Stage revision.
struct StageEvaluationSamples;
[[nodiscard]] StageLighting
evaluate_stage_lighting(const MountedStage& stage, std::span<const EvaluatedStageNode> transforms,
                        const std::map<StageOccurrenceId, bool>& visibility = {},
                        const StageEvaluationSamples* samples = nullptr);
[[nodiscard]] float light_range_attenuation(float distance, float range);
[[nodiscard]] float light_spot_attenuation(float cosine, float inner_deg, float outer_deg);

struct SpatialHitResult {
    StageOccurrenceId node;
    InputRegionId region;
    Vec3 local_position;
    Vec3 world_position;
    std::optional<float> ray_distance; // Present for 3D, absent for canvas.
    std::optional<Vec2> uv;
    std::optional<Vec3> surface_normal;
    bool operator==(const SpatialHitResult&) const = default;
};

// Property bindings are already literals here; facets stay live.
struct StageOutputPassSnapshot : StageOutputPass {
    // Parameters supplied by the Material-wide runtime layer, with that layer's own clock.
    std::map<std::string, MaterialClockPolicy> material_wide = {};
    bool operator==(const StageOutputPassSnapshot&) const = default;
};

struct StageOutputSnapshot {
    StageMountKey stage;
    StageOccurrenceId camera;
    std::variant<ViewportOutput, SurfaceOutput> target;
    std::vector<StageOccurrenceId> excluded = {}; // Mounted SurfaceOutput::exclude roots.
    std::vector<StageOutputPassSnapshot> postprocess = {};
    ColorPipeline color_pipeline = ColorPipeline::Sdr;
    std::optional<StageBloom> bloom = std::nullopt;
    std::uint32_t authored_index = 0; // Position in the Stage's own outputs.
    bool operator==(const StageOutputSnapshot&) const = default;
};

// Authoring scopes can address a concrete mounted application through a
// gameplay owner, Interactable instance, or definition. Resolve these once
// during lowering; the transition backend never traverses Room families.
struct StageMaterialSelector {
    PresentationOwner owner;
    MaterialParameterTarget occurrence;
    bool operator==(const StageMaterialSelector&) const = default;
};

// Gameplay identities attached at the Room lowering boundary. These carry
// no render state: visibility, transforms, materials and motion live on the
// mounted node and its attachments.
struct StageCharacterBinding {
    ActorPresentationKey actor;
    CharacterId character;
    CharacterPresentationProfileId profile;
    std::optional<compiled::RoomPlacementRef> placement = std::nullopt;
    bool operator==(const StageCharacterBinding&) const = default;
};
struct StageInteractableBinding {
    InteractableInstanceId interactable;
    std::optional<compiled::RoomPlacementRef> placement;
    std::optional<ResolvedRoomInteractableOccurrenceId> occurrence;
    bool enabled = true;
    bool operator==(const StageInteractableBinding&) const = default;
};
struct StagePropBinding {
    bool operator==(const StagePropBinding&) const = default;
};
using StageSemanticBinding = std::variant<StageCharacterBinding, StageInteractableBinding,
                                          StagePropBinding, PresentationEnvironmentInstanceId>;

// A displayed surface whose producer is not mounted here. Only authoring previews may keep one.
struct MissingStageSurface {
    StageNodeKey node;
    StageSurfaceSource source;
    bool mask = false;
    bool operator==(const MissingStageSurface&) const = default;
};

struct StageSnapshot {
    StageSnapshot();
    ~StageSnapshot();
    StageSnapshot(const StageSnapshot&);
    StageSnapshot& operator=(const StageSnapshot&);
    StageSnapshot(StageSnapshot&&) noexcept;
    StageSnapshot& operator=(StageSnapshot&&) noexcept;

    struct Activity {
        StageMountKey mount;
        PresentationSessionId session;
        FlowFrameId owner;
        StageActivityFlowBlockerHandle handle;
        CompositionInputs inputs;
        bool operator==(const Activity&) const = default;
    };
    // Both vectors are in stacking order, bottom to top.
    std::vector<MountedStage> stages;
    std::vector<StageOutputSnapshot> outputs;
    // Only overrides belonging to currently mounted nodes. The authoritative
    // state remains in SessionState, including dormant Room-owned values.
    StageDesiredState desired = {};
    StageMotionState desired_motion = {};
    ControlledStagePlaybackState controlled_playback = {};
    ModelMotionPhaseState model_motion_phases = {};
    ModelPlaybackState model_playback = {};
    std::map<MotionTrackId, MotionTrack> motion_tracks = {};
    // Semantic authoring instructions resolve to mounted addresses at the
    // Room lowering boundary. These aliases are never persisted.
    std::map<StageNodeKey, StageNodeKey> operation_aliases = {};
    std::map<StageNodeKey, std::vector<StageMaterialSelector>> material_selectors = {};
    std::map<StageNodeKey, StageSemanticBinding> semantic_bindings = {};
    std::optional<Activity> activity = {};
    // Sibling slots named by each mount's surface references, resolved before continuous
    // normalization in this snapshot's own context.
    std::map<std::pair<StageMountKey, StageMountSlotId>, StageMountKey> surface_mounts = {};
    std::vector<MissingStageSurface> missing_surfaces = {};
    bool operator==(const StageSnapshot&) const = default;
};

// The mount that produces a displayed surface. Null when its sibling slot is not mounted.
[[nodiscard]] const StageMountKey* stage_surface_mount(const StageSnapshot& snapshot,
                                                       const StageMountKey& consumer,
                                                       const StageSurfaceSource& source);
[[nodiscard]] Diagnostics missing_surface_diagnostics(const StageSnapshot& snapshot);
// Every surface a Node shows, as artwork or as a Visual Mask.
struct StageSurfaceUse {
    const StageSurfaceSource* source;
    bool mask;
};
[[nodiscard]] std::vector<StageSurfaceUse>
stage_surface_uses(std::span<const StageAttachment> attachments);

[[nodiscard]] bool stage_has_viewport(const MountedStage& stage);
[[nodiscard]] bool stage_has_visible_viewport(const MountedStage& stage);
// Mounts whose surfaces can appear: those not hidden, and hidden ones that a displayed mount shows.
[[nodiscard]] std::set<StageMountKey> displayed_stage_mounts(const StageSnapshot& snapshot);
struct RetainedRoomCamera {
    StageMountKey stage;
    StageOccurrenceId source_camera;
    StageOccurrenceId target_camera;
};
[[nodiscard]] Result<RetainedRoomCamera, Diagnostics>
resolve_retained_room_camera(const StageSnapshot& source, const StageSnapshot& target,
                             const std::optional<StageId>& selected);
[[nodiscard]] Result<void, Diagnostics> validate_room_camera_track(const MotionTrack& track);
[[nodiscard]] bool stage_node_visible(const MountedStage& stage, const MountedStageNode& node);
// Conservative logical frustum intersection, without host viewport, raster
// animation, reactive drivers, or occlusion. Invalid camera geometry fails closed.
[[nodiscard]] Result<bool, Diagnostics>
canonical_interactable_visible(const StageSnapshot& snapshot,
                               const InteractableInstanceId& instance, Size reference);
[[nodiscard]] const MountedStageNode* mounted_stage_node(const StageSnapshot& stages,
                                                         const StageNodeKey& key);

[[nodiscard]] std::optional<MountedCompositionSignal>
resolve_mounted_composition_signal(const StageSnapshot& snapshot, const StageNodeKey& source,
                                   const CompositionSignalEmission& emission, bool source_is_mount);
[[nodiscard]] std::optional<MountedCompositionSignal>
resolve_stage_region_signal(const StageSnapshot& snapshot, const SpatialHitResult& hit);
class StageControllerResourceView;
[[nodiscard]] Result<void, Diagnostics>
validate_mounted_composition_signal(const StageControllerResourceView& resources,
                                    const StageSnapshot& snapshot,
                                    const MountedCompositionSignal& signal);
[[nodiscard]] Result<void, Diagnostics>
validate_mounted_composition_signal(const CompiledProject& project, const StageSnapshot& snapshot,
                                    const MountedCompositionSignal& signal);
[[nodiscard]] bool matches_composition_signal(const MountedCompositionSignal& signal,
                                              const PresentationOwner& owner,
                                              const compiled::CompositionSignalSelector& selector,
                                              std::string_view name);
[[nodiscard]] std::optional<compiled::ResolvedHotspotTarget>
room_composition_signal_target(const CompiledProject& project,
                               const MountedCompositionSignal& signal,
                               const CurrentRoomPresentationOwner& current,
                               const compiled::RoomDefinition* configuration = nullptr);

// Fails when an unisolated Canvas child clip is not axis-aligned in its enclosing frame.
[[nodiscard]] Result<void, Diagnostics>
validate_canvas_clip_alignment(const MountedStage& stage,
                               std::span<const StageOutputSnapshot> outputs,
                               std::span<const EvaluatedStageNode> evaluated);
// Fails when playing the track from `binding` could turn an unisolated Canvas child clip.
[[nodiscard]] Result<void, Diagnostics> validate_canvas_clip_track(const MountedStage& stage,
                                                                   StageOccurrenceId binding,
                                                                   MotionTrackRefKind kind,
                                                                   const MotionTrack& track);
// Whether turning this Node (or this Camera) could turn an unisolated Canvas child clip.
[[nodiscard]] bool rotates_canvas_clip(const MountedStage& stage, StageOccurrenceId node);
// Admission of an eased direct transform. Two valid endpoints can still have an invalid path: a
// scale through zero, or a turn that leaves the axes above an unisolated child clip.
[[nodiscard]] Result<void, Diagnostics>
validate_stage_transform_ease(const MountedStage& stage, StageOccurrenceId node,
                              const Transform& from, const Transform& to,
                              const StageDirectWrite& write);

// Checks the fields of a direct change. With a Canvas `space`, rotation may only turn around Z.
[[nodiscard]] Result<void, Diagnostics>
validate_stage_transform_change(const StageTransformChange& change,
                                std::optional<StageSpace> space = std::nullopt);
// Whether the Node accepts the lens part of a change, which needs a Camera with that projection.
[[nodiscard]] Result<void, Diagnostics>
validate_stage_lens_change(const StageTransformChange& change,
                           std::span<const StageAttachment> attachments);
[[nodiscard]] const Camera* stage_camera(std::span<const StageAttachment> attachments) noexcept;
// The new transform override, without the lens. Pivot and billboard stay untouched.
[[nodiscard]] TransformOverride apply_stage_transform_change(TransformOverride current,
                                                             const StageTransformChange& change);
// Whether a `lookAt` Node is public, on the same Stage and outside the subtree that turns.
[[nodiscard]] Result<void, Diagnostics>
validate_stage_look_at_target(const SpatialDefinitions& spatial, const RoomStageMount& mount,
                              const StageNodeAddress& turned, const StageTransformChange& change);
struct RoomStageResolveDraft;
// Each overload solves `look_at` once and returns the change with `aimed_rotation` in its place. A
// change without `look_at` returns as is.
//
// Reads the committed picture. Motion, Controller, Model and Reactive offsets stay out.
[[nodiscard]] Result<StageTransformChange, Diagnostics>
solve_stage_look_at(const SpatialDefinitions& spatial, const StageSnapshot& snapshot,
                    const StageNodeKey& key, StageTransformChange change);
// Reads a Stage draft in a resolve hook.
[[nodiscard]] Result<StageTransformChange, Diagnostics>
solve_stage_look_at(const Stage& stage, const RoomStageResolveDraft& draft,
                    const StageNodePath& path, StageTransformChange change);

struct StageSemanticCounts {
    std::size_t characters = 0;
    std::size_t interactables = 0;
    std::size_t props = 0;
    std::size_t environments = 0;
};
[[nodiscard]] StageSemanticCounts stage_semantic_counts(const StageSnapshot* stages);

struct MaterialParameterOperationTarget;
[[nodiscard]] std::vector<StageNodeKey>
stage_material_operation_nodes(const StageSnapshot& stages,
                               const MaterialParameterOperationTarget& target);

// One evaluated Canvas output. Sprite corners are in the target's logical
// coordinates and retain arbitrary planar affine transforms (including shear).
// Input uses the same world and view matrices, not reconstructed rectangles.
struct CanvasSpriteDraw {
    StageOccurrenceId node;
    std::size_t attachment_index;
    Visual visual;
    std::array<Vec2, 4> corners;
    CanvasPlacement canvas;
    Mat4 projected = identity_matrix;
    // Text participates in the same ordered geometry stream as Visuals. The
    // neutral Visual carries authored bounds plus prepared effect padding,
    // never a raster source. Keep culled draws available for editor framing.
    std::optional<StageText> text = std::nullopt;
    bool text_culled = false;
    StageBlendMode blend_mode = stage_node_registry::default_blend_mode;
    std::optional<GridMesh> grid_mesh = std::nullopt;
    std::optional<ColorMatrix> color_matrix = std::nullopt;
    std::optional<VisualMask> visual_mask = std::nullopt;
    std::optional<Emission> emission = std::nullopt;
    std::optional<Deformation> deformation = std::nullopt;
    // Intersected ancestor clips in the coordinates of the enclosing group frame.
    std::optional<Rect> clip = std::nullopt;
    // Set for a Particle Emitter: simulation space to logical coordinates. Like text, it has a
    // neutral Visual. A pool has no extent, so the corners only carry the Node transform.
    std::optional<Mat4> particles = std::nullopt;
};

// Drawing frame of a flattened group. A group without explicit bounds shares the frame of its
// nearest bounded ancestor, or the output's logical coordinates.
struct CanvasGroupFrame {
    Mat4 frame = identity_matrix;
    std::optional<Mat4> frame_inverse = identity_matrix;
    std::optional<Rect> bounds = std::nullopt;
    // Constrains the finished group, in the coordinates of the enclosing group frame.
    std::optional<Rect> clip = std::nullopt;
    // Bounded ancestor whose frame is shared, when this group has no bounds of its own.
    std::optional<Rect> shared_bounds = std::nullopt;
    // Sampled Compositing and Deformation of the finished group.
    float blur_radius = 0;
    std::optional<VisualMask> visual_mask = std::nullopt;
    std::optional<Emission> emission = std::nullopt;
    std::optional<Deformation> deformation = std::nullopt;
};

struct CanvasInputTarget {
    StageOccurrenceId node;
    InputRegion region;
    Mat4 world;
    Mat4 view;
};

struct CanvasStageOutputFrame {
    StageMountKey stage;
    StageOccurrenceId camera;
    Rect viewport;
    bool admits_input;
    std::vector<CanvasSpriteDraw> sprites;
    // Front to back, with region input priority within a single node.
    std::vector<CanvasInputTarget> regions;
    float camera_zoom = 1;
    std::vector<EvaluatedStageNode> evaluated_nodes = {};
    // Evaluated view, including an optional workspace camera, for tooling.
    Canvas2D projection = {};
    Mat4 camera_world = identity_matrix;
    std::map<StageOccurrenceId, CanvasGroupFrame> groups = {};
    ToneMapping tone_mapping = ToneMapping::None;
    ColorPipeline color_pipeline = ColorPipeline::Sdr;
    std::optional<StageBloom> bloom = std::nullopt;
};

struct StageViewOverride {
    CameraProjection projection;
    Mat4 world;
};
using StageViewOverrides = std::map<StageOccurrenceId, StageViewOverride>;

using CanvasAlphaSampler =
    std::function<std::optional<float>(StageOccurrenceId, const InputRegion&, Vec2)>;

// Resolved controller writes are disposable, occurrence-local logical samples.
// Reactive Drivers consume the resulting pose only after logical picking.
struct StageControllerSample {
    TransformOverride transform = {};
    std::optional<bool> visible = std::nullopt;
    std::map<InputRegionId, bool> region_admission = {};
    std::map<ColliderId, ColliderOverride> colliders = {};
    std::optional<double> opacity = std::nullopt;
    std::optional<double> text_reveal = std::nullopt;
    std::optional<std::string> text_content = std::nullopt;
    std::optional<float> camera_zoom = std::nullopt;
    std::optional<float> camera_fov = std::nullopt;
    LightOverride light = {};
    StageParameterOverride stage_parameters = {};
    std::map<std::string, compiled::MaterialParameterValue> material_parameters = {};
    std::map<std::uint32_t, TransformOverride> model_nodes = {};
    std::map<std::uint32_t, TransformOverride> model_clip_nodes = {};
    bool model_activity_local = false;
    std::map<std::uint32_t, bool> model_node_visibility = {};
    std::map<std::string, double> model_morph_weights = {};
    ModelMorphPose model_clip_morphs = {};
    ModelHumanoidChannels model_humanoid = {};
    std::optional<ModelGazeIntent> model_gaze = std::nullopt;
    std::optional<ModelGazeIntent> model_pointer_gaze = std::nullopt;
    std::vector<ModelIkIntent> model_ik = {};
    std::optional<Vec3> model_wind = std::nullopt;
    bool operator==(const StageControllerSample&) const = default;
};

struct WorldModelPrimitive {
    std::uint32_t node;
    std::uint32_t mesh;
    std::size_t primitive;
    Mat4 local;
    PreparedModelBounds bounds;
    bool blended;
    // Populated from effective slot shading by the Model material realization.
    bool unlit = false;
    // Visual-only, per mesh target. The deformation renderer consumes these
    // independently of the rigid transform and authoritative picking bounds.
    std::map<std::uint32_t, float> morph_weights = {};
    // Expression weights that yield to speech by mouth_override * mouth_mask at each vertex.
    std::map<std::uint32_t, float> masked_morph_weights = {};
    float mouth_override = 0;
    std::optional<std::uint32_t> skin = std::nullopt;
    std::shared_ptr<const std::vector<Mat4>> skin_matrices = {};
    std::shared_ptr<const PreparedModelPrimitiveBounds> primitive_bounds = {};
    std::optional<ModelMaterialExpressionSample> material_expression = std::nullopt;

    // Weights away from the mouth, where nothing yields.
    [[nodiscard]] std::map<std::uint32_t, float> total_morph_weights() const
    {
        auto total = morph_weights;
        for (const auto& [target, weight] : masked_morph_weights)
            total[target] += weight;
        return total;
    }
};

struct WorldShadowParticipation {
    bool cast = false;
    bool receive = false;
    bool operator==(const WorldShadowParticipation&) const = default;
};

// Blend surfaces cannot cast; unlit Model surfaces neither cast nor receive.
// Legacy unlit Mesh surfaces may still cast opaque geometry.
[[nodiscard]] constexpr WorldShadowParticipation
mesh_shadow_participation(const Mesh& mesh, bool blended, bool unlit) noexcept
{
    return {mesh.cast_shadows && !mesh.transparent && !blended, mesh.receive_shadows && !unlit};
}
[[nodiscard]] constexpr WorldShadowParticipation
model_shadow_participation(const Model& model, bool blended, bool unlit) noexcept
{
    return {model.cast_shadows && !blended && !unlit, model.receive_shadows && !unlit};
}

// A disposable ease or reactive smoothing of named VRM weights.
// When `smoothed` is set, reactive Twink filter weights override `from`/`progress`.
struct CharacterExpressionFade {
    std::map<std::string, float> from = {};
    float progress = 1;
    std::optional<std::map<std::string, float>> smoothed = std::nullopt;
    bool operator==(const CharacterExpressionFade&) const = default;
};
// The authored weights of `model` over the clip expressions `beneath` them.
[[nodiscard]] std::map<std::string, float>
character_expression_weights(const std::map<std::string, float, std::less<>>& beneath,
                             const Model& model,
                             const std::optional<CharacterExpressionFade>& fade);

// How far speech takes the mouth from the Character Expression in this frame.
struct CharacterMouthOverride {
    float amount = 0;
    bool auto_mask = true;
    // The Expression's own offset per channel, already contained in the clip morphs.
    ModelMorphPose expression_morphs = {};
    // Channels that yield as a whole instead of per vertex.
    std::shared_ptr<const std::set<ModelMorphChannel>> channels = {};
    float speech_presence = 0;
    float closure = 0;
    bool operator==(const CharacterMouthOverride&) const = default;
};

// Immutable candidate-owned pose inputs. Geometry is borrowed from the same
// retained prepared Model lease that owns the draw buffers.
struct ModelPoseInputs {
    std::shared_ptr<const PreparedModel> model;
    std::shared_ptr<const std::vector<std::optional<PreparedModelBounds>>> mesh_bounds;
    ModelClipPose clips;
    std::map<std::uint32_t, ModelNodeOverride> desired;
    ModelClipEvaluator evaluator = {};
    std::map<std::uint32_t, bool> node_visibility = {};
    std::map<std::string, double> morph_weights = {};
    std::optional<ModelClipPose> visual_clips = std::nullopt;
    // #809 supplies these from the immutable prepared asset; no binary cutover here.
    std::shared_ptr<const std::vector<std::vector<ModelMorphTrack>>> morph_tracks = {};
    ModelMorphPose morph_defaults = {};
    ModelMorphPose clip_morphs = {};
    std::optional<ModelMorphPose> visual_clip_morphs = std::nullopt;
    // Stage 5: sparse, visual-only channels evaluated after Motion Tracks.
    std::map<std::uint32_t, TransformOverride> automatic_nodes = {};
    ModelMorphPose blink_morphs = {};
    ModelMorphPose automatic_morphs = {};       // absolute weights of an automatic clip
    ModelMorphPose speech_morphs = {};          // viseme weights added to the pose
    ModelMorphPose speech_fallback_morphs = {}; // least opening without a Viseme Track
    CharacterMouthOverride mouth = {};
    std::map<std::string, float, std::less<>> automatic_expressions = {};
    ModelAnimationLibraries animation_libraries = {};
    ModelHumanoidChannels humanoid = {};
    std::optional<ModelHumanoidChannels> visual_humanoid = std::nullopt;
    std::map<std::string, double> expression_weights = {};
    ModelIkEvaluator ik_evaluator = {};
    std::optional<ModelAuthoritativeGaze> gaze = std::nullopt;
    std::optional<ModelGazeSettings> gaze_settings = std::nullopt;
    std::vector<ModelIkIntent> ik = {};
    std::optional<ModelGazeIntent> pointer_gaze = std::nullopt;
    std::optional<std::uint32_t> gaze_smooth_ms = std::nullopt;
    std::map<std::uint32_t, ModelMaterialExpressionSample> material_expressions = {};
    std::optional<Vec3> spring_wind = std::nullopt;
    std::set<std::string> character_facial_expression_keys = {};
    std::optional<CharacterExpressionFade> character_expression_fade = std::nullopt;
};
using ModelPoseInputMap = std::map<StageOccurrenceId, std::shared_ptr<const ModelPoseInputs>>;

// Re-sample both channel families at the durable phase and, optionally, the
// disposable visual transition phase. Replaces the previous sample atomically.
[[nodiscard]] bool sample_model_playback_inputs(ModelPoseInputs& inputs,
                                                const ModelPlayback& playback, bool visual = true);

[[nodiscard]] DiagnosticResult<ModelPlayback> initial_character_model_playback(const Model& model);
[[nodiscard]] bool
sample_character_model_playback_inputs(ModelPoseInputs& inputs,
                                       const CharacterModelPresentation& character,
                                       const ModelPlayback& playback, bool visual = true);

// Sample durable state from the exact logical snapshot, never from a
// disposable renderer or controller clock.
[[nodiscard]] DiagnosticResult<std::shared_ptr<const ModelPoseInputs>> sample_model_pose_inputs(
    const StageSnapshot& snapshot, const MountedStageNode& node,
    std::shared_ptr<const PreparedModel> model,
    std::shared_ptr<const std::vector<std::optional<PreparedModelBounds>>> bounds,
    const ModelClipEvaluator& evaluator,
    std::shared_ptr<const std::vector<std::vector<ModelMorphTrack>>> morph_tracks = {},
    ModelMorphPose morph_defaults = {}, ModelAnimationLibraries libraries = {},
    ModelIkEvaluator ik_evaluator = {});

// Separate IK, head aim, eye and expression correction identities. Values are
// relative to the current upstream pose, so visual smoothing never owns TRS.
enum class ModelDampingPhase : std::uint8_t {
    Ik0,
    Ik1,
    Ik2,
    Ik3,
    Aim,
    Eye,
    Expression
};
using ModelDampingKey = std::pair<ModelDampingPhase, std::variant<std::uint32_t, std::string>>;
using ModelDampingValue = std::variant<Quaternion, float>;
using ModelDampingValues = std::map<ModelDampingKey, ModelDampingValue>;
using ModelDampingSampler = std::function<ModelDampingValue(
    StageOccurrenceId, const ModelDampingKey&, ModelDampingValue, std::optional<std::uint32_t>)>;
using ModelSpringRotations = std::map<std::uint32_t, Quaternion>;
// A presentation-owned sampler may advance disposable state. The domain
// never retains the callable or mutates the logical Model state.
using ModelSpringSampler = std::function<DiagnosticResult<ModelSpringRotations>(
    StageOccurrenceId, const PreparedModel&, const PreparedModelStaticPose&, const Mat4&)>;

// Immutable target sample for a single occurrence. Target resolution must use
// settled Stage transforms, not the partially evaluated humanoid pose.
struct ModelPoseTargetContext {
    Mat4 model_to_world = identity_matrix;
    std::optional<Vec3> active_camera = std::nullopt;
    std::function<std::optional<Vec3>(const ModelIkTarget&)> resolve = {};
    std::optional<Vec3> pointer = std::nullopt;
    Mat4 visual_model_to_world = identity_matrix;
    const ModelSpringSampler* springs = nullptr;
    const ModelDampingSampler* damping = nullptr;
};

// Models are solved before the Nodes that follow them, so gaze and IK cannot target such a Node.
[[nodiscard]] Result<void, Diagnostics>
validate_model_socket_targets(const MountedStage& stage, const ModelPlayback& playback);

// Borrowed settled node samples must outlive the returned target context.
// The renderer and Controller queries use the same pre-4.5 resolver.
[[nodiscard]] ModelPoseTargetContext
model_pose_target_context(const MountedStage& stage, std::span<const EvaluatedStageNode> settled,
                          StageOccurrenceId occurrence, std::optional<StageOccurrenceId> camera);

// Animation layers of one Composition Input.
struct StageInputMotion {
    // Commit predecessor. It stands in for the committed value.
    std::optional<MotionValue> source = std::nullopt;
    std::optional<MotionValue> replace = std::nullopt;
    struct Ease {
        MotionValue from;
        // Absent when the input was cleared, so the easing follows the value underneath.
        std::optional<MotionValue> to = std::nullopt;
        double progress = 0;
    };
    // At most one of `ease` and `finite` is set, by the operation that started last.
    std::optional<Ease> ease = std::nullopt;
    std::optional<MotionValue> finite = std::nullopt;
    std::optional<MotionValue> additive = std::nullopt;
    [[nodiscard]] MotionValue apply(MotionValue base) const noexcept;
};
// Authored values that animated Composition Inputs replace on one Node.
struct StageInputValues {
    TransformOverride transform = {};
    LightOverride light = {};
    StageParameterOverride parameters = {};
    std::map<std::string, double> morph_weights = {};
    std::optional<double> text_reveal = std::nullopt;
    std::optional<Color> tint = std::nullopt;
};

struct StageEvaluationSamples {
    std::map<StageOccurrenceId, std::map<std::string, StageInputMotion>> input_motion = {};
    // Derived from `input_motion` by resolve_stage_input_motion.
    std::map<StageOccurrenceId, StageInputValues> inputs = {};
    std::map<StageOccurrenceId, std::shared_ptr<const std::vector<WorldModelPrimitive>>> models =
        {};
    ModelPoseInputMap model_pose_inputs = {};
    using ModelMotionSamples =
        std::map<StageOccurrenceId, std::map<std::uint32_t, TransformOverride>>;
    ModelMotionSamples model_motion_replace = {};
    ModelMotionSamples model_motion_finite = {};
    ModelMotionSamples model_motion_additive = {};
    // Editor-only final TRS layer. Never installed in gameplay snapshots.
    ModelMotionSamples model_disposable = {};
    using LightMotionSamples = std::map<StageOccurrenceId, std::map<MotionProperty, MotionValue>>;
    LightMotionSamples light_motion_replace = {};
    LightMotionSamples light_motion_finite = {};
    LightMotionSamples light_motion_additive = {};
    std::map<StageOccurrenceId, LightOverride> light_source_desired = {};
    using StageParameterSamples = std::map<StageOccurrenceId, StageParameterOverride>;
    StageParameterSamples parameter_motion_replace = {};
    StageParameterSamples parameter_motion_finite = {};
    StageParameterSamples parameter_motion_additive = {};
    // Commit predecessors. They stand in for the committed desired values.
    StageParameterSamples parameter_source_desired = {};
    // Editor-only final Stage Parameter layer. Never installed in gameplay snapshots.
    StageParameterSamples parameter_disposable = {};
    using ModelMorphMotionSamples = std::map<StageOccurrenceId, std::map<std::string, double>>;
    ModelMorphMotionSamples model_morph_motion_replace = {};
    ModelMorphMotionSamples model_morph_motion_finite = {};
    ModelMorphMotionSamples model_morph_motion_additive = {};
    struct AvatarMotion {
        struct Expression {
            std::optional<double> replace;
            std::optional<double> finite;
            double additive = 0;
            [[nodiscard]] double weight(double rest) const;
        };
        std::map<std::string, Expression> expressions;
        struct Clip {
            MotionTrackSample::Clip sample;
            bool finite;
        };
        std::vector<Clip> clips;
        ModelGazeEyeOffset eyes;
        bool has_eyes = false;
    };
    std::map<StageOccurrenceId, AvatarMotion> avatar_motion = {};
    ModelAnimationLibraries finite_motion_libraries = {};
    std::map<StageOccurrenceId, TransformOverride> motion_replace = {};
    // Commit predecessors. They stand in for MountedStageNode::inherited_camera_offset, which an
    // admitted position commit has already consumed.
    std::map<StageOccurrenceId, Vec3> inherited_offset_source = {};
    std::map<StageOccurrenceId, TransformOverride> finite = {};
    std::map<StageOccurrenceId, CameraLens> lens_finite = {};
    std::map<StageOccurrenceId, TransformOverride> motion_additive = {};
    std::map<StageOccurrenceId, TransformOverride> disposable = {};
    std::map<StageOccurrenceId, bool> visibility = {};
    // Prepared logical-pixel envelope, independent of reveal and GPU effects.
    std::map<StageOccurrenceId, float> text_effect_padding = {};
    std::map<StageOccurrenceId, StageControllerSample> controllers = {};
    // Last admitted visual spring correction, for read-only output resampling.
    // Never copied into a logical StageSnapshot or used by authoritative picking.
    std::map<StageOccurrenceId, ModelSpringRotations> model_spring_rotations = {};
    std::map<StageOccurrenceId, ModelDampingValues> model_damping = {};
    // Pointer gaze is a render-only world point sampled from a live viewport.
    std::map<StageMountKey, Vec3> model_pointer_targets = {};
};

[[nodiscard]] CharacterExpressionBlinkPolicy
motion_expression_blink_policy(const CharacterModelPresentation& character,
                               const StageEvaluationSamples::AvatarMotion* motion);
[[nodiscard]] CharacterExpressionMouthPolicy
motion_expression_mouth_policy(const Model& model,
                               const StageEvaluationSamples::AvatarMotion* motion);

// Absolute values of every parameter that something overrides, after the desired, replace, finite
// and additive layers. Each result is inside its domain.
[[nodiscard]] StageParameterOverride
evaluate_stage_parameters(const MountedStageNode& node, const StageEvaluationSamples& samples);

// The authored transform, with the fields that animated Composition Inputs feed.
[[nodiscard]] Transform bound_transform(const MountedStageNode& node,
                                        const StageEvaluationSamples& samples);
// The bound transform with the desired override and then the inherited Camera offset. Every motion,
// Controller and Reactive Driver layer applies over this basis.
[[nodiscard]] Transform committed_transform(const MountedStageNode& node,
                                            const TransformOverride& desired,
                                            const StageEvaluationSamples& samples);
// Evaluate the presentation channels without mutating the authored or desired Light.
[[nodiscard]] Light evaluate_sampled_light(Light light, StageOccurrenceId occurrence,
                                           const StageEvaluationSamples& samples);

// Shared pose composition for rendering and controller queries. Callers must
// explicitly supply disposable channels; authoritative picking leaves them empty.
[[nodiscard]] DiagnosticResult<PreparedModelStaticPose>
evaluate_sampled_model_pose(const Model& model, StageOccurrenceId occurrence,
                            const StageEvaluationSamples& samples, const Mat4& world,
                            const std::map<std::uint32_t, TransformOverride>& disposable = {},
                            bool visual = false, const ModelPoseTargetContext* targets = nullptr,
                            ModelHumanoidChannels* humanoid = nullptr,
                            std::optional<Vec3>* authoritative_gaze_dir = nullptr);
// Total weights. `masked` receives the part of them that the renderer attenuates by the mouth
// override; pass it only when drawing.
[[nodiscard]] DiagnosticResult<ModelMorphPose> evaluate_sampled_model_morphs(
    const Model& model, StageOccurrenceId occurrence, const StageEvaluationSamples& samples,
    bool visual = false, const ModelHumanoidChannels* humanoid = nullptr,
    std::map<std::uint32_t, ModelMaterialExpressionSample>* materials = nullptr,
    ModelMorphPose* masked = nullptr, float* mouth_override = nullptr);

[[nodiscard]] Result<std::vector<EvaluatedStageNode>, Diagnostics>
evaluate_stage(const MountedStage& stage, const StageDesiredState& desired,
               const StageEvaluationSamples& samples);
// Logical placement only: no Controller or disposable layers.
[[nodiscard]] Result<std::vector<EvaluatedStageNode>, Diagnostics>
evaluate_settled_stage(const MountedStage& stage, const StageDesiredState& desired,
                       const StageEvaluationSamples& samples);

[[nodiscard]] Result<bool, Diagnostics>
canonical_interactable_visible(const StageSnapshot& snapshot,
                               const InteractableInstanceId& instance, Size reference,
                               const StageEvaluationSamples& logical_samples);

struct SampledCameraLens {
    CameraProjection projection;
    Mat4 world;
};
// The output's authored lens with live Controller zoom, and its world pose after containment.
[[nodiscard]] std::optional<SampledCameraLens>
sample_camera_lens(const MountedStage& stage, const StageOutputSnapshot& output,
                   const StageEvaluationSamples& samples, const Mat4& camera_world);
[[nodiscard]] Rect viewport_output_rect(const ViewportOutput& output, Rect target) noexcept;

// The target viewport is in logical pixels; a ViewportOutput maps its normalized
// rectangle into it. A surface output uses the supplied surface extent directly.
[[nodiscard]] Result<CanvasStageOutputFrame, Diagnostics> evaluate_canvas_output(
    const MountedStage& stage, const StageOutputSnapshot& output, Rect target_viewport,
    const StageDesiredState& desired, const StageEvaluationSamples& samples,
    const StageViewOverride* workspace_view = nullptr, bool workspace_viewport = false);

[[nodiscard]] Result<CanvasStageOutputFrame, Diagnostics>
evaluate_canvas_output(const MountedStage& stage, const StageOutputSnapshot& output,
                       Rect target_viewport, const StageDesiredState& desired,
                       const std::map<StageOccurrenceId, TransformOverride>& finite = {},
                       const std::map<StageOccurrenceId, TransformOverride>& disposable = {},
                       const StageViewOverride* workspace_view = nullptr);

[[nodiscard]] std::optional<SpatialHitResult>
pick_canvas_output(const CanvasStageOutputFrame& output, Vec2 pointer,
                   const CanvasAlphaSampler& alpha = {});

using WorldPrimitive = std::variant<Rect, InputBox>;

// The renderer and ray picker consume the same evaluated geometry and camera.
struct WorldParticles {
    bool local_space = true;
};

struct WorldDraw {
    StageOccurrenceId node;
    std::size_t attachment_index;
    std::variant<Visual, Mesh, StageText, WorldModelPrimitive, WorldParticles> attachment;
    Mat4 world;
    WorldPrimitive shape;
    bool transparent;
    std::optional<LayoutSurface> layout_surface = std::nullopt;
    bool text_culled = false;
    WorldShadowParticipation shadows = {};
    StageBlendMode blend_mode = stage_node_registry::default_blend_mode;
    std::optional<ColorMatrix> color_matrix = std::nullopt;
    std::optional<GridMesh> grid_mesh = std::nullopt;
    std::optional<VisualMask> visual_mask = std::nullopt;
    std::optional<Emission> emission = std::nullopt;
    // Planes only. `shape` stays undeformed for picking and gameplay visibility.
    std::optional<Deformation> deformation = std::nullopt;
};

struct WorldInputTarget {
    StageOccurrenceId node;
    InputRegion region;
    Mat4 world;
    std::optional<Rect> panel_bounds = std::nullopt;
    std::optional<StageOccurrenceId> socket_owner = std::nullopt;
};

struct WorldStageOutputFrame {
    StageMountKey stage;
    StageOccurrenceId camera;
    Rect viewport;
    bool admits_input;
    CameraProjection projection;
    Mat4 camera_world;
    CameraMatrices matrices;
    std::vector<WorldDraw> draws;
    std::vector<WorldInputTarget> regions;
    std::vector<EvaluatedStageNode> evaluated_nodes = {};
    std::map<StageOccurrenceId, PreparedModelStaticPose> model_poses = {};
    std::map<StageOccurrenceId, PreparedModelStaticPose> visual_model_poses = {};
    std::map<StageOccurrenceId, Vec3> authoritative_gaze_directions = {};
    StageLighting lighting = {};
    ToneMapping tone_mapping = ToneMapping::Aces;
    ColorPipeline color_pipeline = ColorPipeline::Sdr;
};

[[nodiscard]] Result<WorldStageOutputFrame, Diagnostics> evaluate_world_output(
    const MountedStage& stage, const StageOutputSnapshot& output, Rect target_viewport,
    const StageDesiredState& desired, const StageEvaluationSamples& samples,
    const StageViewOverride* workspace_view = nullptr, const ModelSpringSampler* springs = nullptr,
    const ModelDampingSampler* damping = nullptr, bool workspace_viewport = false,
    bool retain_visual_model_poses = false);

[[nodiscard]] Result<WorldStageOutputFrame, Diagnostics>
evaluate_world_output(const MountedStage& stage, const StageOutputSnapshot& output,
                      Rect target_viewport, const StageDesiredState& desired,
                      const std::map<StageOccurrenceId, TransformOverride>& finite = {},
                      const std::map<StageOccurrenceId, TransformOverride>& disposable = {},
                      const StageViewOverride* workspace_view = nullptr);

[[nodiscard]] std::optional<SpatialHitResult>
pick_world_output(const WorldStageOutputFrame& output, Vec2 pointer,
                  const CanvasAlphaSampler& alpha = {});

// Headless, controller-neutral evidence. Exhausted candidate budgets are not
// evidence of impossibility.
enum class SpatialClickabilityVerdict {
    Verified,
    ProvenUnreachable,
    Inconclusive
};

struct SpatialClickability {
    SpatialClickabilityVerdict verdict = SpatialClickabilityVerdict::Inconclusive;
    std::optional<Vec2> witness;
    bool provisional = false;
};

using SpatialClickabilityFrame = std::variant<CanvasStageOutputFrame, WorldStageOutputFrame>;

[[nodiscard]] bool stage_output_miss_passes(const StageSnapshot& snapshot,
                                            const StageMountKey& stage);

struct RipplePointerOutput {
    StageMountKey stage;
    Rect viewport;
    bool admits_input = false;
    const CanvasStageOutputFrame* canvas = nullptr;
    const WorldStageOutputFrame* world = nullptr;
    std::function<Rect(const CanvasSpriteDraw&)> content_rect = {};
    const MountedStage* mounted = nullptr;
};

// Resolves one local artwork UV per occurrence from the topmost eligible input-admitting viewport.
// Display-only outputs never acquire authority, and an admitted viewport miss never falls through.
[[nodiscard]] std::map<StageOccurrenceId, Vec2>
resolve_ripple_pointer_uvs(std::span<const RipplePointerOutput> outputs,
                           std::optional<Vec2> pointer, bool admitted = true,
                           bool capture_active = false);

[[nodiscard]] std::map<StageOccurrenceId, Vec2>
resolve_local_pointer_uvs(std::span<const RipplePointerOutput> outputs, std::optional<Vec2> pointer,
                          const std::map<StageOccurrenceId, Rect>& explicit_bounds = {});

struct StageStackInputOutput {
    const StageMountKey& stage;
    Rect viewport;
    bool admits_input;
};

struct StageStackHit {
    std::size_t output_index;
    SpatialHitResult hit;
};

// Both the live renderer and neutral evaluation arbitrate the same admitting
// output stack. Only the source of individual output geometry/raster data differs.
[[nodiscard]] std::optional<StageStackHit>
pick_admitting_stage_stack(const StageSnapshot* snapshot, std::size_t output_count, Vec2 pointer,
                           const std::function<StageStackInputOutput(std::size_t)>& describe,
                           const std::function<std::optional<SpatialHitResult>(std::size_t)>& pick);

[[nodiscard]] SpatialClickability evaluate_spatial_clickability(
    const StageSnapshot& snapshot, std::span<const SpatialClickabilityFrame> frames,
    const compiled::ResolvedHotspotTarget& target, bool controller_dependent = false,
    std::size_t candidate_budget = 256);

[[nodiscard]] Result<SpatialClickability, Diagnostics>
canonical_spatial_clickability(const StageSnapshot& snapshot,
                               const compiled::ResolvedHotspotTarget& target, Size reference,
                               const StageEvaluationSamples& samples = {});

struct StageDrawItem {
    CanvasPlacement canvas;
    float camera_depth = 0; // Positive depth in front of the 3D Camera.
    bool transparent = false;
    Billboard billboard = Billboard::None;
};

// Canvas draws by plane then integer painter order. 3D submits opaque depth-tested
// draws first, then transparent/billboard draws far to near (stable authored-order ties).
[[nodiscard]] Result<std::vector<std::size_t>, Diagnostics>
stage_draw_order(StageSpace space, std::span<const StageDrawItem> items);

// The selection is by output, not by whether any node in that output is hit.
[[nodiscard]] std::optional<std::size_t> pick_stage_output(const StageSnapshot& snapshot,
                                                           Vec2 normalized_pointer,
                                                           LayoutInputMode screen_ui,
                                                           bool screen_consumed);

[[nodiscard]] std::optional<SpatialHitResult>
pick_input_region(StageOccurrenceId node, const InputRegion& region, const SpatialRay& ray,
                  const Mat4& world, std::optional<float> sampled_alpha = std::nullopt);
[[nodiscard]] std::optional<SpatialHitResult>
pick_canvas_region(StageOccurrenceId node, const InputRegion& region, Vec2 stage_point,
                   const Mat4& world, std::optional<float> sampled_alpha = std::nullopt);

struct SpatialPickCandidate {
    std::optional<SpatialHitResult> hit;
    float distance;
    bool opaque_occluder = false;
    std::int32_t input_order = 0;
};

// Visible hits sort by input priority, then depth and stable authored order.
// Opaque geometry may have no input region.
[[nodiscard]] std::optional<SpatialHitResult>
pick_world_hit(const std::vector<SpatialPickCandidate>& candidates);

struct RoomSpatialConfiguration {
    std::vector<RoomStageMount> mounts;
    std::vector<DropSurfaceClaim> drop_surfaces;
};

struct SpatialDefinitions {
    std::map<StageId, Stage> stages;
    std::map<CompositionId, Composition> compositions;
    // Missing Room entry means legacy lowering. A present empty list is
    // explicitly empty and must not synthesize a legacy Canvas.
    std::map<RoomId, std::vector<RoomStageMount>> room_mounts = {};
    std::map<MotionTrackId, MotionTrack> motion_tracks = {};
    std::map<RoomId, std::vector<DropSurfaceClaim>> room_drop_surfaces = {};
    std::map<ArchetypeId, RoomSpatialConfiguration> room_archetypes = {};
    std::vector<compiled::StageMountDeclaration> session_stages = {};
};

[[nodiscard]] inline bool valid_dynamic_stage_target(const SpatialDefinitions& spatial,
                                                     const StageId& id)
{
    const auto stage = spatial.stages.find(id);
    return stage != spatial.stages.end() && valid_dynamic_stage_target(stage->second);
}

[[nodiscard]] const std::vector<RoomStageMount>*
room_configuration_mounts(const SpatialDefinitions& spatial, const RoomId& room,
                          const compiled::RoomDefinition* configuration);
[[nodiscard]] const RoomStageMount*
find_configured_continuous_mount(const SpatialDefinitions& spatial,
                                 const std::vector<RoomStageMount>* mounts, const StageId& stage);
[[nodiscard]] const StageNode* find_mounted_stage_node(const SpatialDefinitions& spatial,
                                                       const RoomStageMount& mount,
                                                       const StageNodeAddress& address);
[[nodiscard]] const std::vector<DropSurfaceClaim>*
room_configuration_drop_surfaces(const SpatialDefinitions& spatial, const RoomId& room,
                                 const compiled::RoomDefinition* configuration);
[[nodiscard]] StageMountKey normalize_configured_room_mount(const SpatialDefinitions& spatial,
                                                            const PresentationOwner& owner,
                                                            const RoomStageMount& mount);

// Internal lowering boundary. The public Room decoder does not accept inline Stages yet.
[[nodiscard]] Result<StageMount, Diagnostics>
lower_inline_room_stage(SpatialDefinitions& spatial, const CurrentRoomPresentationOwner& owner,
                        const StageMountSlotId& local, Stage stage);

// Resolve a focused identity against the lowered catalogue, not an authored record alias.
[[nodiscard]] const Stage* resolve_focused_stage_identity(const SpatialDefinitions& spatial,
                                                          std::string_view identity);

[[nodiscard]] const RoomStageMount* find_continuous_room_mount(const SpatialDefinitions& spatial,
                                                               const RoomId& room,
                                                               const StageId& stage);
[[nodiscard]] const StageNode* find_stage_slot(const Stage& stage, const StageNodePath& path);
[[nodiscard]] StageMountKey normalize_room_stage_mount(const SpatialDefinitions& spatial,
                                                       const PresentationOwner& owner,
                                                       const StageMountSlotId& slot);
// The Camera of the first authored viewport, or null.
[[nodiscard]] const StageNodeAddress* primary_stage_camera(const SpatialDefinitions& spatial,
                                                           const StageId& stage);
// Whether `camera` names a Camera Node outside every Composition of the mounted Stage.
[[nodiscard]] bool valid_public_stage_camera(const SpatialDefinitions& spatial,
                                             const RoomStageMount& mount,
                                             const StageNodeAddress& camera);
// Whether `camera` can be the inherited baseline of a continuous Stage with a viewport.
[[nodiscard]] bool valid_inherited_stage_camera(const SpatialDefinitions& spatial,
                                                const StageId& stage,
                                                const StageNodeAddress& camera);
[[nodiscard]] bool valid_continuous_stage_node(const SpatialDefinitions& spatial,
                                               const StageNodeKey& key);
[[nodiscard]] bool valid_continuous_stage_surface(const SpatialDefinitions& spatial,
                                                  const StageMountKey& mount,
                                                  const RenderSurfaceId& surface);
[[nodiscard]] bool stage_has_surface_output(const Stage& stage,
                                            const RenderSurfaceId& surface) noexcept;

// Runtime overrides address public Stage mounts, not private Composition descendants.
[[nodiscard]] const StageNode* find_public_composition_mount(const SpatialDefinitions& spatial,
                                                             const RoomId& room,
                                                             const StageMountSlotId& slot,
                                                             const StageNodeAddress& address);
[[nodiscard]] const StageNode* find_composition_mount(const SpatialDefinitions& spatial,
                                                      const RoomId& room,
                                                      const StageMountSlotId& slot,
                                                      const StageNodeAddress& address);
[[nodiscard]] const StageNode* find_room_stage_node(const SpatialDefinitions& spatial,
                                                    const RoomId& room,
                                                    const StageMountSlotId& slot,
                                                    const StageNodeAddress& address);
[[nodiscard]] Result<void, Diagnostics>
validate_composition_mount_inputs(const CompiledProject& project, const RoomId& room,
                                  const StageMountSlotId& slot, const StageNodeAddress& address,
                                  const CompositionInputs& overrides);
// Checks the types and resources of inputs for a Node that mounts a Composition.
[[nodiscard]] Result<void, Diagnostics>
validate_composition_mount_inputs(const CompiledProject& project, const StageNode& target,
                                  const CompositionInputs& overrides);

[[nodiscard]] bool reads_property_input(const std::vector<StageNode>& nodes);
// Sets every Property-driven input from `value`. Nothing reveals the Composition default.
void bind_property_inputs(
    std::vector<StageNode>& nodes,
    const std::function<std::optional<RuntimeValue>(const PropertyId&)>& value);

inline constexpr std::size_t max_expanded_stage_nodes = 65536;

struct StageTransientSubtree {
    std::vector<MountedStageNode> nodes;
    std::map<CompositionId, std::vector<MotionTrack>> composition_motion_tracks;
};

// Expand and validate against the parent's actual mounted hierarchy before returning any
// nodes. The caller owns admission, aggregate accounting and publication.
[[nodiscard]] Result<StageTransientSubtree, Diagnostics>
prepare_stage_transient_subtree(const SpatialDefinitions& definitions, const MountedStage& stage,
                                StageOccurrenceId parent, StageNode root, std::size_t node_limit);

[[nodiscard]] Result<void, Diagnostics>
validate_stage_node(const StageNode& node, std::optional<StageSpace> space = std::nullopt);
// Rejects Ambient Motion Entries that would replace one channel twice from the start.
[[nodiscard]] Result<void, Diagnostics>
validate_stage_ambient_motion(const SpatialDefinitions& definitions, const Stage& stage);
// Warnings for bindings that an enabled ambient replace track always hides.
[[nodiscard]] Diagnostics hidden_binding_diagnostics(const SpatialDefinitions& definitions);
// Warns about Scene and Dialogue easings that an ambient replace track covers.
[[nodiscard]] Diagnostics
eased_change_diagnostics(const SpatialDefinitions& definitions,
                         std::span<const compiled::SceneDefinition> scenes,
                         std::span<const compiled::DialogueDefinition> dialogues = {});
[[nodiscard]] Result<void, Diagnostics>
validate_stage_definition(const SpatialDefinitions& definitions, const Stage& stage);
[[nodiscard]] Result<void, Diagnostics> validate_composition_definition(
    const SpatialDefinitions& definitions, const Composition& composition,
    const CompositionAssetKinds* assets = nullptr, const CompositionInputs& overrides = {});
using EffectiveStageNodeVisitor = std::function<void(const StageNode&, const CompositionInputs&)>;
[[nodiscard]] Result<void, Diagnostics>
visit_effective_stage_nodes(const SpatialDefinitions& definitions, const Stage& stage,
                            const EffectiveStageNodeVisitor& visitor,
                            const CompositionAssetKinds* assets = nullptr);

class StageOccurrences {
public:
    StageOccurrences() = default;
    StageOccurrences(const StageOccurrences&) = delete;
    StageOccurrences& operator=(const StageOccurrences&) = delete;
    StageOccurrences(StageOccurrences&&) noexcept = default;
    StageOccurrences& operator=(StageOccurrences&&) noexcept = default;

    // Replaces the complete set of mounted Stages atomically. Retained authored occurrences
    // keep their handle; a removed occurrence can never regain its old handle.
    [[nodiscard]] Result<void, Diagnostics>
    recompose(const SpatialDefinitions& definitions, const std::vector<StageMount>& mounts,
              const std::map<StageMountKey, Stage>& resolved = {});
    // A candidate retains occurrence lineage without modifying the committed registry.
    [[nodiscard]] Result<StageOccurrences, Diagnostics>
    prepare(const SpatialDefinitions& definitions, const std::vector<StageMount>& mounts,
            const std::map<StageMountKey, Stage>& resolved = {}) const;
    [[nodiscard]] Result<StageOccurrences, Diagnostics>
    prepare_with_composition_inputs(const SpatialDefinitions& definitions,
                                    const std::vector<StageMount>& mounts,
                                    const std::map<StageMountKey, Stage>& resolved,
                                    const CompositionDesiredInputs& desired) const;
    // Installs the baseline Camera of a mounted continuous Stage with its stored offset.
    [[nodiscard]] Result<void, Diagnostics> bind_inherited_camera(const StageMountKey& mount,
                                                                  InheritedStageCamera inherited);
    // Binds `outgoing.camera` with a new offset that keeps the world origin it had in `previous`.
    [[nodiscard]] Result<void, Diagnostics>
    inherit_camera_position(const StageOccurrences& previous, const StageMountKey& mount,
                            InheritedStageCamera outgoing, const StageDesiredState& desired);
    // Borrowed nodes are invalidated by successful recomposition; retain IDs instead.
    [[nodiscard]] const MountedStageNode* resolve(StageOccurrenceId occurrence) const;
    [[nodiscard]] const MountedStageNode* resolve(const StageNodeKey& key) const;
    [[nodiscard]] const StageSnapshot& snapshot() const { return m_snapshot; }
    void bind_controlled_playback(const ControlledStagePlaybackState& playback,
                                  const StageOccurrences& previous);
    void bind_activity(StageSnapshot::Activity activity);
    // Preserve mounted occurrence identity while preparing an atomic authored
    // transform edit. Composition-expanded nodes are never writable here.
    [[nodiscard]] Result<StageOccurrences, Diagnostics> prepare_direct_transforms(
        const StageId& stage,
        const std::vector<std::pair<StageNodeAddress, Transform>>& edits) const;
    // Returns stale durable keys for active owners; unmounted owners remain dormant.
    // Validates the complete evaluated candidate before changing its snapshot.
    [[nodiscard]] Result<std::vector<StageNodeKey>, Diagnostics>
    bind_desired(const StageDesiredState& desired);
    [[nodiscard]] Result<void, Diagnostics> bind_desired_lights(const StageLightState& desired);
    [[nodiscard]] Result<void, Diagnostics>
    bind_desired_parameters(const StageParameterState& desired);
    // Writes the overrides into the Audio Sources, so readers see one effective value.
    [[nodiscard]] Result<void, Diagnostics> bind_desired_audio(const StageAudioState& desired);
    // Writes durable lens overrides into the Cameras.
    [[nodiscard]] Result<void, Diagnostics>
    bind_desired_camera_lenses(const StageCameraLensState& desired);
    // Writes durable emitting overrides into the Particle Emitters.
    [[nodiscard]] Result<void, Diagnostics>
    bind_desired_particle_emitting(const StageParticleEmittingState& desired);
    void bind_audio_triggers(const StageAudioTriggers& triggers);
    void bind_composition_input_writes(const StageCompositionInputWrites& writes);
    void bind_stage_channel_writes(const StageNodeChannelWrites& writes);
    // Groups that a running finite operation may blur.
    void bind_blur_reservations(const std::set<StageNodeKey>& nodes);
    void bind_mesh_material_parameter(const StageNodeKey& key, const MaterialId& material,
                                      compiled::MaterialApplicationParameterOverride parameter,
                                      MaterialClockPolicy clock);
    // Resolves the parameter layers of every mounted output pass in place.
    void bind_output_passes(const std::function<void(StageOutputPassSnapshot&)>& bind);
    [[nodiscard]] Result<std::vector<StageNodeKey>, Diagnostics>
    bind_desired_motion(const StageMotionState& desired_motion);
    [[nodiscard]] Result<void, Diagnostics>
    bind_model_motion_phases(const ModelMotionPhaseState& phases);
    [[nodiscard]] Result<void, Diagnostics>
    bind_model_playback(const ModelPlaybackState& model_playback);
    void bind_operation_aliases(std::map<StageNodeKey, StageNodeKey> aliases)
    {
        m_snapshot.operation_aliases = std::move(aliases);
    }
    void
    bind_material_selectors(std::map<StageNodeKey, std::vector<StageMaterialSelector>> selectors)
    {
        m_snapshot.material_selectors = std::move(selectors);
    }
    void bind_semantic_bindings(std::map<StageNodeKey, StageSemanticBinding> bindings)
    {
        m_snapshot.semantic_bindings = std::move(bindings);
    }
    [[nodiscard]] bool bind_region_target(const StageNodeKey& key, const InputRegionId& region,
                                          std::optional<compiled::ResolvedHotspotTarget> target,
                                          bool admits_input);

private:
    StageSnapshot m_snapshot;
    std::map<StageNodeKey, StageOccurrenceId> m_keys;
    std::map<StageOccurrenceId, std::pair<std::size_t, std::size_t>> m_indices;
};

struct StageProjectionTransaction {
    const StageOccurrences& previous;
    std::optional<StageOccurrences> candidate = std::nullopt;
    std::vector<StageNodeKey> missing_desired = {};
    std::vector<StageNodeKey> missing_desired_motion = {};
};

using StageTransformSamples = std::map<StageOccurrenceId, TransformOverride>;
using StageBoundsSamples = std::map<StageOccurrenceId, Rect>;
[[nodiscard]] Result<std::vector<EvaluatedStageNode>, Diagnostics>
evaluate_stage(const MountedStage& stage, const StageDesiredState& desired,
               const StageTransformSamples& finite_operations,
               const StageTransformSamples& disposable);
[[nodiscard]] Result<std::vector<EvaluatedStageNode>, Diagnostics> evaluate_stage(
    const MountedStage& stage, const StageDesiredState& desired,
    const StageTransformSamples& motion_replace, const StageTransformSamples& finite_operations,
    const StageTransformSamples& motion_additive, const StageTransformSamples& disposable);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_SPATIAL_STAGE_HPP
