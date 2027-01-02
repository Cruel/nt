#pragma once
#ifndef NOVELTEA_CORE_COMPILED_PROJECT_HPP
#define NOVELTEA_CORE_COMPILED_PROJECT_HPP
#include "noveltea/core/transition_easing.hpp"
#include "noveltea/core/accessibility_settings.hpp"
#include "noveltea/core/acoustic_evaluator.hpp"
#include "noveltea/core/compiled_types.hpp"
#include "noveltea/core/character_blink_policy.hpp"
#include "noveltea/core/character_mouth_policy.hpp"
#include "noveltea/core/speech_sync_mode.hpp"
#include "noveltea/core/viseme_track.hpp"
#include "noveltea/core/input_region_mask.hpp"
#include "noveltea/core/presentation_keys.hpp"
#include "noveltea/core/stage_playback.hpp"
#include "noveltea/core/typography.hpp"

#include "noveltea/core/audio_loop_range.hpp"
#include "noveltea/core/cinematic_playback.hpp"

#include "noveltea/core/model_humanoid_intent.hpp"
#include "noveltea/core/motion_loop.hpp"
#include "noveltea/core/motion_policy.hpp"
#include "noveltea/core/reactive_driver.hpp"
#include "noveltea/core/spatial_math.hpp"
#include "noveltea/core/stage_audio.hpp"
#include "noveltea/core/stage_light.hpp"
#include "noveltea/core/stage_node_key.hpp"
#include "noveltea/core/stage_parameter.hpp"
#include "noveltea/core/audio_filter_parameters.hpp"
#include "noveltea/core/composition_value.hpp"

#include "noveltea/core/execution_primitives.hpp"
#include "noveltea/core/gameplay_references.hpp"
#include "noveltea/core/dialogue_interrupts.hpp"
#include "noveltea/core/input_actions.hpp"
#include "noveltea/core/layout_contracts.hpp"
#include "noveltea/core/layout_scale_policy.hpp"
#include "noveltea/core/player_profile.hpp"
#include "noveltea/core/property.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/text_content.hpp"
#include "noveltea/core/wait.hpp"
#include "noveltea/math/geometry.hpp"

#include <cstddef>
#include <cstdint>
#include <array>
#include <memory>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace noveltea::core {
struct SpatialDefinitions;
struct ModelSpawnCatalog;
struct RoomSpatialConfiguration;
class FeatureContractGraph;
enum class PresentationPlane : std::uint8_t;
enum class ModelLayerMode : std::uint8_t;
enum class ModelTextureChannel : std::uint8_t;
enum class LayoutClockDomain : std::uint8_t;
enum class LayoutDuringModalActivity : std::uint8_t;
enum class StageDuringModalActivity : std::uint8_t {
    Hide,
    Visible
};
enum class MeshPrimitive {
    Box,
    Plane
};
struct InputBox {
    Vec3 minimum;
    Vec3 maximum;
    bool operator==(const InputBox&) const = default;
};
} // namespace noveltea::core

namespace noveltea::core::compiled {

inline constexpr std::string_view builtin_inventory_layout_id = "builtin-inventory";
inline constexpr std::string_view builtin_verb_menu_layout_id = "builtin-verb-menu";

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
struct TraitDefinition {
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

struct StageMountDeclaration {
    StageMountSlotId slot;
    StageId stage;
    std::int32_t order = 0;
    std::optional<NormalizedRect> bounds;
    bool visible = true;
    bool admits_input = true;
    StageDuringModalActivity during_modal_activity = StageDuringModalActivity::Hide;
};

struct ProjectIdentity {
    ProjectId id;
    std::string name;
    std::string version;
    std::string author;
    std::string description;
};
using Entrypoint = std::variant<RoomId, SceneId, DialogueId>;

enum class MessageArgumentType : std::uint8_t {
    Printable,
    String,
    Number,
    Integer,
    PluralNumber
};
struct MessageArgumentDefinition {
    std::string name;
    MessageArgumentType type = MessageArgumentType::Printable;
    bool operator==(const MessageArgumentDefinition&) const = default;
};
enum class MessagePatternNodeKind : std::uint8_t {
    Text,
    Plural,
    Select
};
struct MessagePatternCase {
    std::string key;
    std::uint32_t node = 0;
    bool operator==(const MessagePatternCase&) const = default;
};
struct MessagePatternNode {
    MessagePatternNodeKind kind = MessagePatternNodeKind::Text;
    std::string text;
    std::string argument;
    std::vector<MessagePatternCase> cases;
    bool operator==(const MessagePatternNode&) const = default;
};
struct MessagePattern {
    std::uint32_t root = 0;
    std::vector<MessagePatternNode> nodes;
    bool operator==(const MessagePattern&) const = default;
};
// Zero-based boundaries between authored displayed units. Without `end`, the cue is a point.
struct DialogueCuePosition {
    std::uint64_t start = 0;
    std::uint64_t order = 0;
    std::optional<std::uint64_t> end = std::nullopt;
    bool operator==(const DialogueCuePosition&) const = default;
};
struct LocalizedDialogueCuePlacement {
    DialogueCueId id;
    DialogueCuePosition position;
    bool operator==(const LocalizedDialogueCuePlacement&) const = default;
};
struct LocalizationEntry {
    MessageId message_id = 0;
    std::string value;
    std::vector<MessageArgumentDefinition> arguments;
    std::optional<MessagePattern> pattern;
    std::vector<LocalizedDialogueCuePlacement> dialogue_cues;
};
struct LocalizationCatalog {
    std::string locale;
    std::vector<LocalizationEntry> entries;
};
struct Localization {
    std::string source_locale;
    std::string default_locale;
    std::vector<LocaleDefinition> locales;
    std::vector<LocalizationCatalog> catalogs;
    // Additional voice-only locales. They have no Message catalog or font policy.
    std::vector<std::string> audio_locales;

    [[nodiscard]] bool supports_voice_locale(std::string_view locale) const noexcept
    {
        for (const auto& audio_locale : audio_locales)
            if (audio_locale == locale)
                return true;
        for (const auto& entry : locales)
            if (entry.supported && entry.locale == locale)
                return true;
        return false;
    }
};

struct InventoryDefinition {
    InventoryId id;
    std::string label;
    bool operator==(const InventoryDefinition&) const = default;
};
enum class LocalizedAssetRealizationState : std::uint8_t {
    Source,
    Variant
};
struct LocalizedAssetRealization {
    std::string locale;
    LocalizedAssetRealizationState state = LocalizedAssetRealizationState::Source;
    std::optional<AssetId> asset;
    bool operator==(const LocalizedAssetRealization&) const = default;
};
struct ModelVrmCapabilities {
    bool animation_only = false;
    bool has_bone_tracks = false;
    bool operator==(const ModelVrmCapabilities&) const = default;
};
struct VideoSubtitleTrack {
    std::string locale;
    AssetId asset;
    bool operator==(const VideoSubtitleTrack&) const = default;
};
struct AnimationMarker {
    std::string id;
    std::uint64_t time_ms = 0;
    bool operator==(const AnimationMarker&) const = default;
};
struct VideoMarkerLocaleOverride {
    std::string locale;
    std::vector<AnimationMarker> markers = {};
    bool operator==(const VideoMarkerLocaleOverride&) const = default;
};
struct AssetResource {
    AssetId id;
    AssetKind kind;
    std::string path;
    std::vector<std::string> aliases;
    std::optional<ImageSampling> sampling;
    std::optional<std::uint32_t> width;
    std::optional<std::uint32_t> height;
    std::vector<LocalizedAssetRealization> localized;
    std::optional<AudioLoopRange> audio_loop = std::nullopt;
    std::shared_ptr<const ModelSpawnCatalog> model_spawn = {};
    std::optional<ModelVrmCapabilities> model_vrm = std::nullopt;
    bool cinematic = false;
    bool direct_video = false;
    std::vector<VideoSubtitleTrack> subtitles = {};
    std::vector<AnimationMarker> markers = {};
    std::vector<VideoMarkerLocaleOverride> marker_overrides = {};
    // A direct Stage placement opts into this video's soundtrack.
    bool stage_video_audio = false;
    // The package holds prepared speech timing for this recording. Its loss is then an error,
    // while a recording without timing is ordinary.
    bool speech_timing = false;
};
[[nodiscard]] inline std::optional<AudioLoopRange>
resolve_audio_loop_range(const AssetResource& physical_asset,
                         const AudioLoopOverride& policy) noexcept
{
    return resolve_audio_loop_range(physical_asset.audio_loop, policy);
}
enum class LayoutKind : std::uint8_t {
    Document,
    Fragment
};
enum class LayoutTarget : std::uint8_t {
    DefaultUi,
    DialogueUi,
    SceneOverlay,
    RoomOverlay,
    MenuUi,
    CustomOverlay
};
struct MaterialApplication;
struct LayoutDependencies {
    std::vector<AssetId> fonts;
    std::vector<AssetId> images;
    std::vector<MaterialApplication> materials;
    std::vector<std::string> scripts;
    std::vector<AssetId> stylesheets;
    std::vector<AssetId> data;
};
struct LayoutResource {
    LayoutId id;
    LayoutKind kind;
    LayoutTarget target;
    LayoutScalePolicy scale_policy;
    LayoutContract contract;
    LayoutSource rml;
    LayoutSource rcss;
    LayoutSource lua;
    LayoutDependencies dependencies;
    std::optional<std::string> default_parent;
    bool scoped_styles;
    bool script_enabled;
    std::optional<std::string> script_namespace;
};
struct InlineLuaSource {
    std::string source;
};
struct ProjectFileScriptSource {
    std::string path;
};
using ScriptSource = std::variant<InlineLuaSource, ProjectFileScriptSource>;
struct ScriptResource {
    ScriptId id;
    ScriptSource source;
};

enum class MaterialRole : std::uint8_t {
    Engine2D,
    ActiveText,
    RmlUiDecorator,
    RmlUiFilter,
    Postprocess,
    HotspotOverlay,
    Transition,
    Engine3D,
    Simulation,
    ParticleProcess,
    ParticleDraw,
};
enum class MaterialPostprocessScope : std::uint8_t {
    World,
    FullGameViewport,
};
struct MaterialParameterDeclaration {
    std::string name;
    MaterialParameterType type = MaterialParameterType::Float;
    std::optional<std::string> renderer_binding;
    bool operator==(const MaterialParameterDeclaration&) const = default;
};
enum class MaterialShaderOutput : std::uint8_t {
    Sdr,
    SdrAndLinearHdr,
};
struct MaterialInterfaceResource {
    MaterialId id;
    MaterialRole role = MaterialRole::Engine2D;
    std::vector<MaterialParameterDeclaration> parameters;
    std::vector<AssetId> texture_assets{};
    std::optional<std::vector<ModelTextureChannel>> model_texture_channels = std::nullopt;
    bool requires_model_vrm = false;
    MaterialShaderOutput shader_output = MaterialShaderOutput::Sdr;
    [[nodiscard]] bool supports_linear_hdr() const noexcept
    {
        return shader_output == MaterialShaderOutput::SdrAndLinearHdr;
    }
    bool operator==(const MaterialInterfaceResource&) const = default;
};

struct AspectRatio {
    std::uint32_t width;
    std::uint32_t height;
};
inline constexpr std::uint32_t max_reference_resolution_dimension = 10'000;
struct ReferenceResolution {
    std::uint32_t width;
    std::uint32_t height;
    bool operator==(const ReferenceResolution&) const = default;
};
struct ImageVisual {
    AssetId image;
    bool operator==(const ImageVisual&) const = default;
};
struct AnimationVisual {
    AnimationId animation;
    std::optional<AnimationMotionId> motion;
    std::optional<MotionPlaybackPolicy> playback = std::nullopt;
    bool operator==(const AnimationVisual&) const = default;
};
enum class VideoTransparencyMode : std::uint8_t {
    Auto,
    Opaque,
    ExternalMask,
};
struct VideoTransparency {
    VideoTransparencyMode mode = VideoTransparencyMode::Auto;
    std::optional<AssetId> mask = std::nullopt;
    bool operator==(const VideoTransparency&) const = default;
};
enum class VideoFiltering : std::uint8_t {
    Linear,
    Nearest,
};
struct VideoVisual {
    AssetId video;
    std::uint64_t start_ms = 0;
    std::optional<std::uint64_t> end_ms = std::nullopt;
    bool autoplay = true;
    double speed = 1.0;
    bool loop = true;
    VideoTransparency transparency = {};
    VideoFiltering filtering = VideoFiltering::Linear;
    [[nodiscard]] MotionPlaybackPolicy policy() const
    {
        MotionPlaybackPolicy result;
        result.rate = speed;
        result.repeat = loop ? MotionRepeat::Loop : MotionRepeat::Once;
        return result;
    }
    bool operator==(const VideoVisual&) const = default;
};
using Visual = std::variant<ImageVisual, AnimationVisual, VideoVisual>;
struct SpriteAnimationFrame {
    AssetId image;
    std::uint64_t duration_ms = 0;
    bool operator==(const SpriteAnimationFrame&) const = default;
};
enum class AnimationMotionKind : std::uint8_t {
    SpriteSequence,
    Video
};
struct VideoAnimationSourceRange {
    std::uint64_t start_ms = 0;
    std::uint64_t end_ms = 0;
    bool operator==(const VideoAnimationSourceRange&) const = default;
};
enum class VideoFrameSamplingMode : std::uint8_t {
    Source,
    TargetFps,
    RetainPercent
};
struct VideoFrameRate {
    std::uint64_t numerator = 0;
    std::uint64_t denominator = 0;
    bool operator==(const VideoFrameRate&) const = default;
};
struct VideoFrameSampling {
    VideoFrameSamplingMode mode = VideoFrameSamplingMode::Source;
    std::optional<VideoFrameRate> fps = std::nullopt;
    std::optional<std::uint32_t> percent = std::nullopt;
    bool operator==(const VideoFrameSampling&) const = default;
};
struct SpriteAnimationMotion {
    AnimationMotionId id;
    std::vector<SpriteAnimationFrame> frames;
    std::vector<AnimationMarker> markers = {};
    AnimationMotionKind kind = AnimationMotionKind::SpriteSequence;
    std::optional<AssetId> video = std::nullopt;
    std::optional<VideoAnimationSourceRange> source_range = std::nullopt;
    std::optional<VideoFrameSampling> frame_sampling = std::nullopt;
    bool operator==(const SpriteAnimationMotion&) const = default;
};
struct AnimationResource {
    AnimationId id;
    ReferenceResolution canvas;
    AnimationMotionId default_motion;
    std::vector<SpriteAnimationMotion> motions;
    bool operator==(const AnimationResource&) const = default;
};
[[nodiscard]] inline std::optional<std::uint64_t>
motion_duration_ms(const SpriteAnimationMotion& motion,
                   std::optional<std::uint64_t> prepared_video_duration = std::nullopt) noexcept
{
    if (motion.kind == AnimationMotionKind::Video) {
        if (prepared_video_duration)
            return prepared_video_duration;
        if (!motion.source_range || motion.source_range->end_ms <= motion.source_range->start_ms)
            return std::nullopt;
        return motion.source_range->end_ms - motion.source_range->start_ms;
    }
    std::uint64_t duration = 0;
    for (const auto& frame : motion.frames)
        duration += frame.duration_ms;
    return duration;
}
[[nodiscard]] inline std::optional<std::uint64_t>
motion_marker_time(const SpriteAnimationMotion& motion, std::string_view id,
                   std::optional<std::uint64_t> prepared_video_duration = std::nullopt,
                   const std::vector<AnimationMarker>* shared_video_markers = nullptr) noexcept
{
    if (id == "start")
        return 0;
    if (id == "end")
        return motion_duration_ms(motion, prepared_video_duration);
    for (const auto& marker : motion.markers)
        if (marker.id == id)
            return marker.time_ms;
    if (motion.kind == AnimationMotionKind::Video && shared_video_markers) {
        for (const auto& marker : *shared_video_markers) {
            if (marker.id != id)
                continue;
            if (!motion.source_range)
                return marker.time_ms;
            if (marker.time_ms >= motion.source_range->start_ms &&
                marker.time_ms <= motion.source_range->end_ms)
                return marker.time_ms - motion.source_range->start_ms;
            return std::nullopt;
        }
    }
    return std::nullopt;
}
[[nodiscard]] inline std::optional<std::pair<std::uint64_t, std::uint64_t>>
motion_loop_times(const SpriteAnimationMotion& motion, const MotionPlaybackPolicy& policy) noexcept
{
    const auto start =
        motion_marker_time(motion, policy.loop_range ? policy.loop_range->start : "start");
    const auto end = motion_marker_time(motion, policy.loop_range ? policy.loop_range->end : "end");
    if (!start || !end || *start >= *end)
        return std::nullopt;
    return std::pair{*start, *end};
}
[[nodiscard]] inline std::optional<std::pair<std::uint64_t, std::uint64_t>>
motion_loop_times(const SpriteAnimationMotion& motion, const MotionPlaybackPolicy& policy,
                  std::optional<std::uint64_t> prepared_video_duration) noexcept
{
    const auto start = motion_marker_time(
        motion, policy.loop_range ? policy.loop_range->start : "start", prepared_video_duration);
    const auto end = motion_marker_time(motion, policy.loop_range ? policy.loop_range->end : "end",
                                        prepared_video_duration);
    if (!start || !end || *start >= *end)
        return std::nullopt;
    return std::pair{*start, *end};
}
[[nodiscard]] inline std::optional<std::uint64_t>
motion_initial_time(const SpriteAnimationMotion& motion,
                    const MotionPlaybackPolicy& policy) noexcept
{
    if (!valid_motion_policy(policy) || !motion_loop_times(motion, policy))
        return std::nullopt;
    return motion_marker_time(motion, policy.initial_marker.value_or("start"));
}
[[nodiscard]] inline std::optional<std::uint64_t>
motion_initial_time(const SpriteAnimationMotion& motion, const MotionPlaybackPolicy& policy,
                    std::optional<std::uint64_t> prepared_video_duration) noexcept
{
    if (!valid_motion_policy(policy) || !motion_loop_times(motion, policy, prepared_video_duration))
        return std::nullopt;
    return motion_marker_time(motion, policy.initial_marker.value_or("start"),
                              prepared_video_duration);
}

// Pure SessionState/SaveState validation cannot know an unranged video's prepared endpoint.
// Validate all resolvable markers now; the presentation resolver checks the final endpoint.
[[nodiscard]] inline bool
motion_policy_valid_for_selection(const SpriteAnimationMotion& motion,
                                  const MotionPlaybackPolicy& policy) noexcept
{
    if (motion.kind != AnimationMotionKind::Video || motion_duration_ms(motion))
        return motion_initial_time(motion, policy).has_value();
    if (!valid_motion_policy(policy))
        return false;
    const auto known = [&](std::string_view marker) {
        return marker == "end" || motion_marker_time(motion, marker).has_value();
    };
    if (!known(policy.initial_marker.value_or("start")))
        return false;
    const auto start = policy.loop_range ? std::string_view(policy.loop_range->start) : "start";
    const auto end = policy.loop_range ? std::string_view(policy.loop_range->end) : "end";
    if (!known(start) || !known(end))
        return false;
    if (end == "end")
        return start != "end";
    const auto start_ms = motion_marker_time(motion, start);
    const auto end_ms = motion_marker_time(motion, end);
    return start_ms && end_ms && *start_ms < *end_ms;
}

enum class DisplayOrientation : std::uint8_t {
    Landscape,
    Portrait
};
enum class WorldRasterPolicy : std::uint8_t {
    Capped,
    Native
};
struct DisplaySettings {
    ReferenceResolution reference_resolution;
    std::string bar_color;
    WorldRasterPolicy world_raster_policy;
};
struct SystemLayout {
    SystemLayoutRole role;
    std::optional<LayoutId> layout;
};
struct TitleScreenSettings {
    bool show_author;
    bool show_project_title;
    std::string start_label;
    std::string subtitle;
    std::optional<AssetId> title_image;
};
struct AudioPurposeMixSettings {
    double volume = 1.0;
    bool muted = false;
};
struct VoiceDuckingSettings {
    bool enabled = false;
    double music_gain = 0.5;
    double ambience_gain = 0.5;
    std::uint32_t attack_ms = 80;
    std::uint32_t release_ms = 350;
    std::uint32_t hold_ms = 100;
};
struct AudioMixSettings {
    AudioPurposeMixSettings music;
    AudioPurposeMixSettings ambience;
    AudioPurposeMixSettings voice;
    AudioPurposeMixSettings sound_effect;
    AudioPurposeMixSettings ui_sound;
    VoiceDuckingSettings voice_ducking;
};
struct InventorySettings {
    std::optional<InventoryId> player_inventory;
    std::optional<LayoutId> default_layout;
};
struct InteractionPresentationSettings {
    std::optional<LayoutId> default_verb_menu_layout;
};
enum class CursorSystemName : std::uint8_t {
    Default,
    Pointer,
    Text,
    Wait,
    Progress,
    Crosshair,
    Move,
    NotAllowed,
    NsResize,
    EwResize,
    NeswResize,
    NwseResize,
    None,
};
enum class CursorTargetKind : std::uint8_t {
    System,
    Named,
    None,
    InheritPointer,
};
struct CursorTarget {
    CursorTargetKind kind = CursorTargetKind::System;
    CursorSystemName system = CursorSystemName::Default;
    std::string named_id;
    bool operator==(const CursorTarget&) const = default;
};
struct NamedCursorDefinition {
    std::string id;
    AssetId image;
    std::uint32_t hotspot_x = 0;
    std::uint32_t hotspot_y = 0;
    bool operator==(const NamedCursorDefinition&) const = default;
};
struct CursorSettings {
    CursorTarget default_cursor;
    CursorTarget pointer_cursor;
    CursorTarget hotspot_cursor;
    std::vector<NamedCursorDefinition> named;
};
enum class TransitionKind : std::uint8_t {
    Fade,
    Cut,
    Dissolve,
    Material,
    CameraBlend,
    CameraTrack
};
[[nodiscard]] constexpr bool is_room_camera_transition(TransitionKind kind) noexcept
{
    return kind == TransitionKind::CameraBlend || kind == TransitionKind::CameraTrack;
}
struct RoomNavigationTransition {
    TransitionKind kind;
    std::uint64_t duration_ms;
    std::optional<std::string> color;
    bool skippable;
    bool reset_continuous = false;
    std::optional<MaterialId> material = std::nullopt;
    std::optional<StageId> camera_stage = std::nullopt;
    std::optional<MotionTrackId> camera_track = std::nullopt;
    TransitionEasing easing = TransitionEasing::Linear;
};
struct RollbackSettings {
    static constexpr std::uint32_t max_steps_cap = 1000;
    static constexpr std::uint32_t memory_budget_cap = 256u * 1024u * 1024u;
    bool enabled = true;
    std::uint32_t max_steps = 100;
    std::uint32_t memory_budget_bytes = 32u * 1024u * 1024u;
    bool allow_across_choices = true;
    bool allow_across_room_transitions = true;
    bool allow_across_stage_activities = true;
};
struct RuntimeSettings {
    DisplaySettings display;
    AccessibilitySettings accessibility;
    std::vector<SystemLayout> system_layouts;
    TitleScreenSettings title_screen;
    RoomNavigationTransition room_navigation_transition{TransitionKind::Cut, 0, std::nullopt, true};
    AudioMixSettings audio;
    InventorySettings inventory;
    InteractionPresentationSettings interaction;
    CursorSettings cursors;
    std::optional<LayoutStateShape> dialogue_line_meta_shape = std::nullopt;
    RollbackSettings rollback = {};
};

enum class BackgroundFit : std::uint8_t {
    Cover,
    Contain,
    Stretch,
    Center
};
struct BackgroundPresentation {
    std::optional<AssetId> asset;
    std::optional<std::string> color;
    BackgroundFit fit;
    std::optional<MaterialId> material;
    std::vector<MaterialApplicationParameterOverride> material_parameters;
    std::vector<MaterialApplicationTextureOverride> material_textures;
    bool operator==(const BackgroundPresentation&) const = default;
};
struct RoomPlacementRef {
    RoomId room;
    RoomPlacementId placement_id;
    bool operator==(const RoomPlacementRef&) const = default;
};

struct CharacterPresentationLayer {
    CharacterPresentationLayerId id;
    std::optional<std::string> role;
    bool operator==(const CharacterPresentationLayer&) const = default;
};
struct CharacterLayerComposition {
    CharacterPresentationLayerId layer_id;
    std::optional<Visual> visual;
    std::optional<MaterialId> material;
    std::vector<MaterialApplicationParameterOverride> material_parameters;
    std::vector<MaterialApplicationTextureOverride> material_textures;
    Vector2 offset;
    double scale;
    Vector2 anchor;
    bool visible;
    bool operator==(const CharacterLayerComposition&) const = default;
};
using CharacterModelMorphWeights = std::map<std::string, double>;
using CharacterModelMaterials = std::map<std::string, MaterialApplication>;
struct CharacterModelNodeOverride {
    TransformOverride transform;
    bool additive = false;
    bool operator==(const CharacterModelNodeOverride&) const = default;
};
struct CharacterModelPose {
    std::optional<std::string> clip;
    MotionTrackLoop loop_mode = MotionTrackLoop::Loop;
    double rate = 1;
    std::map<std::string, CharacterModelNodeOverride> node_overrides;
    CharacterModelMorphWeights morph_weights;
    std::uint64_t fade_ms = 0;
    std::optional<AssetId> clip_asset = std::nullopt;
    bool operator==(const CharacterModelPose&) const = default;
};
struct CharacterPose {
    CharacterPoseId id;
    std::vector<CharacterLayerComposition> layers;
    std::optional<CharacterModelPose> model = std::nullopt;
    bool operator==(const CharacterPose&) const = default;
};
template<typename T> struct CharacterOptionalOverride {
    bool specified = false;
    std::optional<T> value;
    bool operator==(const CharacterOptionalOverride&) const = default;
};
struct CharacterAnimationLayerFrame {
    CharacterPresentationLayerId layer_id;
    CharacterOptionalOverride<Visual> visual;
    CharacterOptionalOverride<MaterialId> material;
    std::vector<MaterialApplicationParameterOverride> material_parameters;
    std::vector<MaterialApplicationTextureOverride> material_textures;
    std::optional<Vector2> offset;
    std::optional<double> scale;
    std::optional<Vector2> anchor;
    std::optional<bool> visible;
    bool operator==(const CharacterAnimationLayerFrame&) const = default;
};
struct CharacterAnimationFrame {
    std::uint64_t duration_ms;
    std::vector<CharacterAnimationLayerFrame> layers;
    bool operator==(const CharacterAnimationFrame&) const = default;
};
struct CharacterAnimationClip {
    CharacterAnimationClipId id;
    LayoutClockDomain clock;
    std::vector<CharacterAnimationFrame> frames;
    bool operator==(const CharacterAnimationClip&) const = default;
};
struct CharacterAutomaticBlink {
    CharacterAnimationClipId clip_id;
    std::string role;
    std::uint64_t interval_ms = 0;
    CharacterBlinkMode mode = CharacterBlinkMode::Interval;
    std::uint64_t min_interval_ms = 0;
    std::uint64_t max_interval_ms = 0;
    double double_blink_chance = 0;
    [[nodiscard]] CharacterBlinkTiming timing() const
    {
        return {mode, interval_ms, min_interval_ms, max_interval_ms, double_blink_chance};
    }
    bool operator==(const CharacterAutomaticBlink&) const = default;
};
struct CharacterAutomaticSpeaking {
    CharacterAnimationClipId clip_id;
    std::string role;
    SpeechSyncMode sync_mode = SpeechSyncMode::Auto;
    double voice_threshold = .04;
    bool operator==(const CharacterAutomaticSpeaking&) const = default;
};
struct CharacterAutomaticAnimations {
    std::optional<CharacterAutomaticBlink> blink;
    std::optional<CharacterAutomaticSpeaking> speaking;
    bool operator==(const CharacterAutomaticAnimations&) const = default;
};
struct CharacterModelBlink {
    CharacterBlinkTiming timing;
    std::uint64_t close_ms = 70;
    std::uint64_t hold_ms = 50;
    std::uint64_t open_ms = 90;
    enum class VrmDefault {
        Blink
    };
    std::variant<CharacterModelMorphWeights, std::string, VrmDefault> target;
    bool blink_on_gaze_shift = false;
    double gaze_shift_threshold_deg = 20.0;
    std::uint64_t gaze_shift_cooldown_ms = 400;
    bool operator==(const CharacterModelBlink&) const = default;
};
struct CharacterModelSpeechMorphs {
    CharacterModelMorphWeights weights;
    double attack_ms = 35;
    double release_ms = 120;
    double gain = 1;
    bool operator==(const CharacterModelSpeechMorphs&) const = default;
};
struct CharacterModelClip {
    std::string clip;
    std::optional<std::string> layer_mask;
    std::optional<AssetId> clip_asset = std::nullopt;
    bool operator==(const CharacterModelClip&) const = default;
};
struct CharacterModelVisemeBinding {
    CharacterModelMorphWeights morph_weights;
    std::map<std::string, double> expression_weights;
    bool operator==(const CharacterModelVisemeBinding&) const = default;
};
using CharacterModelVisemeBindings = std::map<Viseme, CharacterModelVisemeBinding>;
struct CharacterModelSpeaking {
    SpeechSyncMode sync_mode = SpeechSyncMode::Auto;
    double voice_threshold = .04;
    enum class VrmDefault {
        Aa
    };
    std::variant<std::monostate, CharacterModelSpeechMorphs, CharacterModelClip, VrmDefault> target;
    CharacterModelVisemeBindings visemes = {};
    double loudness_emphasis = 0.35;
    // nullopt uses default asymmetric Twink smoothing (15 ms close / 30 ms release); 0 is raw.
    std::optional<std::uint32_t> viseme_smooth_ms = std::nullopt;
    bool operator==(const CharacterModelSpeaking&) const = default;
};
struct CharacterModelGazeBinding {
    std::string head;
    std::optional<std::string> neck;
    std::optional<std::string> chest;
    bool operator==(const CharacterModelGazeBinding&) const = default;
};
struct CharacterModelIkIntent {
    ModelIkIntent intent;
    std::optional<std::array<std::string, 3>> nodes;
    bool operator==(const CharacterModelIkIntent&) const = default;
};
enum class CharacterExpressionSmoothingMode : std::uint8_t {
    SmoothDamp,
    Spring
};
struct CharacterExpressionSmoothing {
    CharacterExpressionSmoothingMode mode = CharacterExpressionSmoothingMode::SmoothDamp;
    std::uint32_t smooth_time_ms = 120;
    double stiffness = 180.0;
    double damping_ratio = 0.7;
    bool operator==(const CharacterExpressionSmoothing&) const = default;
};
struct CharacterModelProfile {
    AssetId asset;
    std::optional<std::string> scene = std::nullopt;
    std::optional<std::vector<std::string>> roots = std::nullopt;
    Transform transform = {};
    CharacterModelMaterials material_overrides = {};
    std::map<std::string, std::vector<std::string>> layer_masks = {};
    bool cast_shadows = true;
    bool receive_shadows = true;
    std::optional<std::vector<std::string>> mouth_morphs = std::nullopt;
    bool auto_mouth_mask = true;
    std::optional<CharacterModelBlink> blink = std::nullopt;
    std::optional<CharacterModelSpeaking> speaking = std::nullopt;
    std::optional<ModelGazeIntent> gaze = std::nullopt;
    std::vector<CharacterModelIkIntent> ik = {};
    std::optional<Vec3> spring_wind = std::nullopt;
    std::optional<CharacterModelGazeBinding> gaze_binding = std::nullopt;
    CharacterExpressionSmoothing expression_smoothing = {};
    bool operator==(const CharacterModelProfile&) const = default;
};
enum class CharacterProfileKind : std::uint8_t {
    Layered2D,
    Model3D
};
struct CharacterPresentationProfile {
    CharacterPresentationProfileId id;
    std::vector<CharacterPresentationLayer> layers;
    CharacterPoseId default_pose_id;
    std::vector<CharacterPose> poses;
    std::vector<CharacterAnimationClip> animation_clips;
    CharacterAutomaticAnimations automatic_animations;
    std::optional<CharacterModelProfile> model = std::nullopt;
    [[nodiscard]] CharacterProfileKind kind() const
    {
        return model ? CharacterProfileKind::Model3D : CharacterProfileKind::Layered2D;
    }
    bool operator==(const CharacterPresentationProfile&) const = default;
};
inline constexpr double discrete_expression_threshold = 0.5;
[[nodiscard]] constexpr bool valid_expression_weight(double weight) noexcept
{
    return weight >= 0.0 && weight <= 1.0;
}
// Selecting an Expression without a weight restarts at full intensity; omitting both preserves it.
[[nodiscard]] constexpr double updated_expression_weight(bool expression_selected,
                                                         std::optional<double> weight,
                                                         double current) noexcept
{
    return weight ? *weight : expression_selected ? 1.0 : current;
}
struct CharacterLayerOverride {
    CharacterPresentationLayerId layer_id;
    CharacterOptionalOverride<Visual> visual;
    CharacterOptionalOverride<MaterialId> material;
    std::vector<MaterialApplicationParameterOverride> material_parameters;
    std::vector<MaterialApplicationTextureOverride> material_textures;
    std::optional<bool> visible;
    bool operator==(const CharacterLayerOverride&) const = default;
};
struct CharacterProfileLayerOverrides {
    CharacterPresentationProfileId profile_id;
    std::vector<CharacterLayerOverride> layers;
    struct ModelOverrides {
        CharacterModelMorphWeights morph_weights;
        std::optional<std::string> clip;
        std::optional<std::string> layer_mask;
        CharacterModelMaterials material_overrides;
        std::map<std::string, bool> node_visibility;
        std::optional<std::uint64_t> fade_ms = std::nullopt;
        std::map<std::string, double> expression_weights = {};
        std::optional<AssetId> clip_asset = std::nullopt;
        CharacterExpressionBlinkPolicy blink_policy = CharacterExpressionBlinkPolicy::Inherit;
        CharacterExpressionMouthPolicy mouth_policy = CharacterExpressionMouthPolicy::Override;
        bool operator==(const ModelOverrides&) const = default;
    };
    std::optional<ModelOverrides> model = std::nullopt;
    bool operator==(const CharacterProfileLayerOverrides&) const = default;
};
struct CharacterExpression {
    CharacterExpressionId id;
    std::vector<CharacterProfileLayerOverrides> profiles;
    bool operator==(const CharacterExpression&) const = default;
};
struct CharacterAppearance {
    CharacterAppearanceId id;
    std::vector<CharacterProfileLayerOverrides> profiles;
    bool operator==(const CharacterAppearance&) const = default;
};
enum class CharacterIdleKind : std::uint8_t {
    Bob,
    Sway,
    Pulse,
};
struct CharacterIdleProfile {
    CharacterPresentationProfileId profile_id;
    CharacterModelClip clip;
    bool additive = false;
    double weight = 1;
    bool operator==(const CharacterIdleProfile&) const = default;
};
struct CharacterIdle {
    CharacterIdleId id;
    CharacterIdleKind kind;
    double amplitude;
    std::uint64_t period_ms;
    LayoutClockDomain clock;
    std::vector<CharacterIdleProfile> profiles = {};
    bool operator==(const CharacterIdle&) const = default;
};
struct CharacterPresentationGestureCue {
    CharacterGestureCueId id;
    std::uint64_t at_ms;
    CharacterGestureEventId event;
    bool operator==(const CharacterPresentationGestureCue&) const = default;
};
struct CharacterAudioGestureCue {
    CharacterGestureCueId id;
    std::uint64_t at_ms;
    AssetId asset;
    double gain = 1.0;
    double pan = 0.0;
    bool operator==(const CharacterAudioGestureCue&) const = default;
};
using CharacterGestureCue = std::variant<CharacterPresentationGestureCue, CharacterAudioGestureCue>;
struct CharacterGestureProfile {
    CharacterPresentationProfileId profile_id;
    std::optional<CharacterAnimationClipId> clip_id;
    std::vector<CharacterGestureCue> cues;
    std::optional<CharacterModelClip> model_clip = std::nullopt;
    std::uint64_t fade_in_ms = 0;
    std::uint64_t fade_out_ms = 0;
    bool operator==(const CharacterGestureProfile&) const = default;
};
struct CharacterGesture {
    CharacterGestureId id;
    std::vector<CharacterGestureProfile> profiles;
    bool operator==(const CharacterGesture&) const = default;
};
struct CharacterDialoguePresentation {
    std::string name;
    std::optional<std::string> name_color;
    std::string style_class;
    std::optional<std::string> text_color;
    std::optional<SpeechBlipOverride> speech_blip;
};
struct CharacterDefaults {
    CharacterPresentationProfileId profile_id;
    CharacterExpressionId expression_id;
    std::optional<CharacterAppearanceId> appearance_id;
    std::optional<CharacterIdleId> idle_id;
};
struct CharacterInitialWorldState {
    CharacterInitialWorldLocation location;
    bool enabled;
    bool visible;
};
struct CharacterDefinition {
    PropertyBearingDefinition<CharacterId> identity;
    std::string display_name;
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
// One Profile's Expression contributions. An absent underlying set exposes the Pose.
struct CharacterExpressionContributions {
    const CharacterProfileLayerOverrides* selected = nullptr;
    const CharacterProfileLayerOverrides* underlying = nullptr;
    [[nodiscard]] const CharacterProfileLayerOverrides* discrete(double weight) const noexcept
    {
        return weight >= discrete_expression_threshold ? selected : underlying;
    }
};
// Falls back to the default Expression when the selection has no set for the Profile. Beneath any
// other Expression lies the default one, and beneath the default lies the Pose.
[[nodiscard]] CharacterExpressionContributions
character_expression_contributions(const CharacterDefinition& character,
                                   const CharacterPresentationProfileId& profile,
                                   const CharacterExpressionId& expression) noexcept;

struct FeatureDefinition {
    PropertyBearingDefinition<FeatureId> identity;
    std::string label;
    std::vector<OwnerPropertyContract> properties;
    std::vector<InventoryDefinition> inventories;
};

struct FullReachability {
    bool operator==(const FullReachability&) const = default;
};
struct VisualOnlyReachability {
    bool operator==(const VisualOnlyReachability&) const = default;
};
struct DistantVerbReachability {
    std::vector<VerbId> verbs;
    bool operator==(const DistantVerbReachability&) const = default;
};
struct ApproachExitReachability {
    RoomExitId exit;
    bool operator==(const ApproachExitReachability&) const = default;
};
using Reachability = std::variant<FullReachability, VisualOnlyReachability, DistantVerbReachability,
                                  ApproachExitReachability>;
struct SlotGroupReachabilityMatch {
    std::string group;
    bool operator==(const SlotGroupReachabilityMatch&) const = default;
};
using ReachabilityMatch = std::variant<InteractionSubject, SlotGroupReachabilityMatch, RoomId>;
struct ReachabilityRule {
    ReachabilityMatch match;
    Reachability policy;
    bool operator==(const ReachabilityRule&) const = default;
};

// Only projected/otherwise eligible subjects reach this resolver. First matching rule
// within a specificity tier wins, independent of the ordering of other tiers.
[[nodiscard]] Reachability resolve_reachability(const std::vector<ReachabilityRule>& rules,
                                                const InteractionSubject& subject,
                                                const RoomId& current_room,
                                                const std::optional<RoomId>& presence_room,
                                                const std::vector<std::string>& slot_groups = {});
[[nodiscard]] bool reachability_allows(const Reachability& policy, const VerbId& verb);

struct RoomExitRef {
    RoomId room;
    RoomExitId exit_id;
    auto operator<=>(const RoomExitRef&) const = default;
};
struct RoomHotspotRef {
    RoomId room;
    HotspotId hotspot_id;
    auto operator<=>(const RoomHotspotRef&) const = default;
};
struct InteractableHotspotRef {
    InteractableInstanceId interactable;
    HotspotId hotspot_id;
    auto operator<=>(const InteractableHotspotRef&) const = default;
};
using HotspotRef = std::variant<RoomHotspotRef, InteractableHotspotRef>;
struct DefaultHotspotHighlight {
    auto operator<=>(const DefaultHotspotHighlight&) const = default;
};
struct NoHotspotHighlight {
    auto operator<=>(const NoHotspotHighlight&) const = default;
};
struct MaterialHotspotHighlight {
    MaterialId material;
    std::vector<MaterialApplicationParameterOverride> material_parameters;
    std::vector<MaterialApplicationTextureOverride> material_textures;
    bool operator==(const MaterialHotspotHighlight&) const = default;
};
using HotspotHighlight =
    std::variant<DefaultHotspotHighlight, MaterialHotspotHighlight, NoHotspotHighlight>;
struct NoHotspotTarget {
    auto operator<=>(const NoHotspotTarget&) const = default;
};
struct HotspotOwnerTarget {
    auto operator<=>(const HotspotOwnerTarget&) const = default;
};
struct HotspotOwnerFeatureTarget {
    FeatureId feature_id;
    auto operator<=>(const HotspotOwnerFeatureTarget&) const = default;
};
struct HotspotSubjectTarget {
    InteractionSubject subject;
    bool operator==(const HotspotSubjectTarget&) const = default;
};
struct RoomExitHotspotTarget {
    RoomExitId exit_id;
    auto operator<=>(const RoomExitHotspotTarget&) const = default;
};
using RoomHotspotTarget = std::variant<NoHotspotTarget, HotspotOwnerFeatureTarget,
                                       HotspotSubjectTarget, RoomExitHotspotTarget>;
using InteractableHotspotTarget = std::variant<NoHotspotTarget, HotspotOwnerTarget,
                                               HotspotOwnerFeatureTarget, HotspotSubjectTarget>;
using ResolvedHotspotTarget = std::variant<InteractionSubject, RoomExitRef>;
struct RectHotspotShape {
    NormalizedRect bounds;
    enum class Interpolation : std::uint8_t {
        Hold,
        Linear
    };
    struct Keyframe {
        std::uint64_t time_ms = 0;
        Interpolation interpolation = Interpolation::Hold;
        bool active = true;
        NormalizedRect bounds;
        bool operator==(const Keyframe&) const = default;
    };
    struct MotionTrack {
        AnimationMotionId motion_id;
        std::vector<Keyframe> keyframes;
        bool operator==(const MotionTrack&) const = default;
    };
    std::vector<MotionTrack> motion_tracks;
    RectHotspotShape(NormalizedRect initial_bounds, std::vector<MotionTrack> tracks = {})
        : bounds(initial_bounds), motion_tracks(std::move(tracks))
    {
    }
    bool operator==(const RectHotspotShape&) const = default;
};

[[nodiscard]] std::vector<NormalizedRect>
hotspot_motion_coverage_regions(const RectHotspotShape& shape);
[[nodiscard]] std::optional<NormalizedRect>
sample_hotspot_shape(const RectHotspotShape& shape, const std::optional<AnimationMotionId>& motion,
                     long double time_ms);
struct RoomHotspot {
    HotspotId id;
    std::string label;
    Condition condition;
    std::int32_t input_order;
    HotspotHighlight highlight;
    RectHotspotShape shape;
    RoomHotspotTarget target;
    std::optional<CursorTarget> cursor;
};
struct InteractableHotspotBehavior {
    HotspotId id;
    std::string label;
    Condition condition;
    std::int32_t input_order;
    HotspotHighlight highlight;
    InteractableHotspotTarget target;
    std::optional<CursorTarget> cursor;
};
// A normalized raster envelope (Canvas Visual or World Plane) or a
// World-local InputBox. Polygon vertices are normalized within that envelope.
struct InteractableInputRegion : InteractableHotspotBehavior {
    std::variant<RectHotspotShape, InputBox> shape;
    std::vector<Vector2> polygon = {};
    std::optional<AssetId> alpha_mask = std::nullopt;
    float alpha_threshold = .5f;
    bool sample_visual_alpha = false;
    float hit_tolerance_px = 0;
    InputMaskMode mask_mode = InputMaskMode::Alpha;
    std::optional<std::uint8_t> mask_index = std::nullopt;
};
struct RoomPlacementPresentation {
    std::optional<TextContent> label;
    std::optional<LayoutId> layout;
    std::optional<std::int32_t> layout_order;
    LayoutDuringModalActivity layout_during_modal_activity{};
};
struct RoomPlacement {
    RoomPlacementId id;
    NormalizedRect bounds;
    RoomPlacementPresentation presentation;
};
struct WorldPresentationRect {
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
    bool operator==(const WorldPresentationRect&) const = default;
};
struct CameraView {
    Vector2 center{0.0, 0.0};
    double zoom = 1.0;
    double rotation_degrees = 0.0;
    bool operator==(const CameraView&) const = default;
};
struct NamedCameraView {
    CameraViewId id;
    CameraView view;
    bool operator==(const NamedCameraView&) const = default;
};
enum class WorldPresentationEdgePolicy : std::uint8_t {
    Contain,
    Overscan,
};
struct WorldPresentationSpace {
    Vector2 size{1920.0, 1080.0};
    std::optional<WorldPresentationRect> bounds;
    WorldPresentationEdgePolicy edge_policy = WorldPresentationEdgePolicy::Contain;
    CameraView default_view{{960.0, 540.0}, 1.0, 0.0};
    std::vector<NamedCameraView> views;
    bool operator==(const WorldPresentationSpace&) const = default;
};
struct RoomAnchor {
    RoomAnchorId id;
    NormalizedRect bounds;
    bool operator==(const RoomAnchor&) const = default;
};
enum class RoomExitDirection : std::uint8_t {
    Northwest,
    North,
    Northeast,
    West,
    East,
    Southwest,
    South,
    Southeast,
    Custom
};
struct RoomExit {
    RoomExitId id;
    Condition condition;
    RoomExitDirection direction;
    TextContent label;
    RoomId target;
    std::optional<RoomNavigationTransition> transition;
    std::vector<GameplayCommand> on_rejected;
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
struct RoomOverlay {
    RoomOverlayId id;
    LayoutId layout;
    Condition condition;
    bool visible;
    std::int32_t order = 0;
    LayoutDuringModalActivity during_modal_activity{};
};
struct RoomCastEntry {
    RoomCastEntryId id;
    CharacterId character;
    Condition condition;
    RoomPlacementId placement_id;
    std::optional<CharacterPresentationProfileId> profile_id;
    std::optional<CharacterPoseId> pose_id;
    std::optional<CharacterExpressionId> expression_id;
    std::optional<CharacterAppearanceId> appearance_id;
    std::optional<CharacterIdleId> idle_id;
    bool visible;
    std::int32_t order = 0;
};
struct RoomInteractableEntry {
    RoomInteractableEntryId id;
    InteractableInstanceId interactable;
    Condition condition;
    RoomPlacementId placement_id;
    bool visible;
    std::int32_t order = 0;
};
struct RoomProp {
    RoomPropId id;
    Condition condition;
    RoomPlacementId placement_id;
    std::optional<AssetId> asset;
    std::optional<MaterialId> material;
    std::vector<MaterialApplicationParameterOverride> material_parameters;
    std::vector<MaterialApplicationTextureOverride> material_textures;
    bool visible;
    std::int32_t order = 0;
};
struct RoomEnvironment {
    RoomEnvironmentId id;
    Condition condition;
    std::optional<Visual> visual;
    MaterialId material;
    std::vector<MaterialApplicationParameterOverride> material_parameters;
    std::vector<MaterialApplicationTextureOverride> material_textures;
    NormalizedRect bounds;
    PresentationPlane plane;
    std::int32_t order;
    LayoutClockDomain clock;
    Vector2 scroll_per_second;
    double opacity;
    bool visible;
    bool operator==(const RoomEnvironment&) const = default;
};
enum class RoomScriptHookKind : std::uint8_t {
    CanEnter,
    CanLeave,
    RejectEnter,
    RejectLeave,
    BeforeEnter,
    AfterEnter,
    BeforeLeave,
    AfterLeave,
    Resolve
};
struct ScriptHookHandlerReference {
    ScriptId module;
    std::string export_name;
};
struct RoomScriptHookMapping {
    RoomScriptHookKind hook;
    ScriptHookHandlerReference handler;
};
struct RoomDefinition {
    PropertyBearingDefinition<RoomId> identity;
    std::string display_name;
    std::vector<OwnerPropertyContract> properties;
    TextContent description;
    BackgroundPresentation background;
    WorldPresentationSpace presentation_space;
    std::vector<RoomAnchor> anchors;
    RoomLifecycle lifecycle;
    std::vector<RoomOverlay> overlays;
    std::vector<RoomCastEntry> cast;
    std::vector<RoomInteractableEntry> interactables;
    std::vector<RoomProp> props;
    std::vector<RoomEnvironment> environments;
    std::vector<RoomScriptHookMapping> script_hooks;
    std::vector<RoomPlacement> placements;
    std::vector<RoomExit> exits;
    std::vector<FeatureDefinition> features;
    std::vector<RoomHotspot> hotspots;
    std::vector<ReachabilityRule> reachability = {};
    // Immutable admitted Stage claims travel with configuration provenance,
    // not the live Room identity. Runtime clones share definitions only.
    std::shared_ptr<const RoomSpatialConfiguration> spatial_configuration = {};
};

// Placement and transform belong to the mounted Stage occurrence.
struct InteractableMesh {
    MeshPrimitive primitive;
    Vec3 size{1, 1, 1};
    std::optional<AssetId> texture = std::nullopt;
    bool transparent = false;
    bool operator==(const InteractableMesh&) const = default;
};
struct InteractablePresentation {
    std::optional<MaterialId> material;
    std::vector<MaterialApplicationParameterOverride> material_parameters;
    std::vector<MaterialApplicationTextureOverride> material_textures;
    std::optional<Visual> visual;
    std::optional<CursorTarget> cursor;
    std::vector<InteractableInputRegion> input_regions = {};
    std::optional<InteractableMesh> mesh = std::nullopt;
};
struct InteractableDefinition {
    PropertyBearingDefinition<InteractableDefinitionId> identity;
    std::string display_name;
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

inline constexpr std::uint64_t max_interactable_quantity = 9'007'199'254'740'991ULL;

enum class GameplayInstanceKind : std::uint8_t {
    Room,
    Character,
    Interactable,
};

// Archetype configuration is compiled, fully resolved vocabulary. The contained definition-shaped
// value is a template only: its identity field is never indexed or exposed as a Gameplay Instance.
// RuntimeWorld replaces that placeholder with a session-owned identity when creating an instance.
using ArchetypeConfiguration =
    std::variant<RoomDefinition, CharacterDefinition, InteractableDefinition>;
struct ArchetypeDefinition {
    ArchetypeId id;
    GameplayInstanceKind kind;
    ArchetypeConfiguration configuration;
};

enum class InteractionOutcome : std::uint8_t {
    Handled,
    Unhandled
};
struct InteractionProgram {
    std::vector<GameplayCommand> instructions;
    FlowTarget completion;
    InteractionOutcome outcome;
};
enum class SubjectFamily : std::uint8_t {
    Character,
    Interactable,
    Feature
};
struct AnySubjectSelector {};
struct FamilySubjectSelector {
    SubjectFamily family;
};
struct TraitSubjectSelector {
    TraitId trait;
};
struct InteractableDefinitionSubjectSelector {
    InteractableDefinitionId interactable_definition;
};
struct InteractableFeatureSubjectSelector {
    InteractableDefinitionId interactable_definition;
    FeatureId feature_id;
};
struct QualifiedPatternSubjectSelector {
    SubjectFamily family;
    std::string pattern;
};
struct ExactSubjectSelector {
    InteractionSubject subject;
};
using SubjectSelector =
    std::variant<AnySubjectSelector, FamilySubjectSelector, TraitSubjectSelector,
                 InteractableDefinitionSubjectSelector, InteractableFeatureSubjectSelector,
                 QualifiedPatternSubjectSelector, ExactSubjectSelector>;
struct InteractionSlotSelector {
    VerbSlotId slot_id;
    std::vector<SubjectSelector> selectors;
};
struct InteractionOffer {
    VerbSlotId slot_id;
    std::optional<Condition> condition;
    std::int64_t rank = 0;
    bool primary = false;
};
struct InteractionRule {
    InteractionRuleId id;
    VerbId verb;
    std::vector<InteractionSlotSelector> slots;
    std::optional<InteractionOffer> offer;
    Condition guard;
    std::int64_t priority = 0;
    InteractionProgram program;
};
struct InteractionDefinition {
    DefinitionIdentity<InteractionId> identity;
    std::vector<InteractionRule> rules;
};
struct VerbSlot {
    VerbSlotId id;
    TextContent label;
    TextContent prompt;
    std::vector<SubjectSelector> selectors;
};
struct VerbOffer {
    VerbOfferId id;
    VerbSlotId slot_id;
    std::vector<SubjectSelector> selectors;
    std::optional<Condition> condition;
    std::int64_t rank = 0;
    bool primary = false;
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

enum class BackgroundTransition : std::uint8_t {
    None,
    Fade,
    Cut
};
enum class ScenePresentationOwner : std::uint8_t {
    Invocation,
    ActiveRoom,
    RuntimeSession,
};
struct SetBackgroundInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::Invocation;
    BackgroundPresentation background;
    BackgroundTransition transition;
    std::uint64_t duration_ms;
    PresentationInstructionWait wait;
    bool skippable;
};
enum class ActorCueAction : std::uint8_t {
    Show,
    Hide,
    Move,
    Profile,
    Pose,
    Expression,
    Appearance
};
enum class ActorPosition : std::uint8_t {
    Left,
    Center,
    Right,
    Custom
};
enum class ActorTransition : std::uint8_t {
    None,
    Fade,
    Slide
};
struct ActorCueInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::Invocation;
    ActorCueAction action;
    CharacterId character;
    std::optional<CharacterPresentationProfileId> profile_id;
    std::optional<CharacterExpressionId> expression_id;
    std::optional<CharacterAppearanceId> appearance_id;
    Vector2 offset;
    std::optional<CharacterPoseId> pose_id;
    ActorPosition position;
    double scale;
    ActorSlotId slot_id;
    ActorTransition transition;
    std::uint64_t duration_ms;
    PresentationInstructionWait wait;
    bool skippable;
    std::optional<double> expression_weight = std::nullopt;
};
struct SceneInputBinding {
    SceneInputId input_id;
    RuntimeValue value;

    bool operator==(const SceneInputBinding&) const = default;
};
struct CallSceneSceneInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    bool autosave_safe_point;
    SceneId scene;
    std::vector<SceneInputBinding> inputs;
};
enum class DetachedSceneOwner : std::uint8_t {
    Flow,
    ActiveRoom,
    RuntimeSession,
};
struct StartDetachedSceneInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    bool autosave_safe_point;
    SceneId scene;
    std::vector<SceneInputBinding> inputs;
    DetachedSceneOwner owner = DetachedSceneOwner::Flow;
};
struct CallDialogueSceneInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    bool autosave_safe_point;
    DialogueId dialogue;
    std::optional<DialogueBlockId> start_block_id;
};
struct ResumeDialogueSceneInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    bool autosave_safe_point;
};
struct ShowTextInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    bool autosave_safe_point;
    std::optional<CharacterId> speaker;
    TextContent text;
    InputInstructionWait wait;
    bool seen_tracking = true;
    std::optional<std::string> seen_key = std::nullopt;
};
enum class AudioAction : std::uint8_t {
    Play,
    Stop,
    FadeIn,
    FadeOut
};
enum class AudioLifetime : std::uint8_t {
    DesiredLoop,
    OneShot
};
enum class AudioPausePolicy : std::uint8_t {
    Gameplay,
    Owner,
    Unscaled
};
enum class AudioCausality : std::uint8_t {
    Causal,
    Disposable
};
enum class AudioSkipBehavior : std::uint8_t {
    Stop,
    Suppress,
    Play
};
struct SceneActorAudioSpatialBinding {
    ActorSlotId slot;
    bool operator==(const SceneActorAudioSpatialBinding&) const = default;
};
struct RoomAnchorAudioSpatialBinding {
    RoomId room;
    RoomAnchorId anchor;
    bool operator==(const RoomAnchorAudioSpatialBinding&) const = default;
};
// Absent `owner` means the Stage of the playback's own owner. Dialogue uses the active Room.
enum class AudioSpatialNodeOwner : std::uint8_t {
    Invocation,
    RuntimeSession,
    ActiveRoom,
    Room
};
struct StageNodeAudioSpatialBinding {
    std::optional<AudioSpatialNodeOwner> owner;
    std::optional<RoomId> room; // Present exactly for a named Room.
    StageMountSlotId slot;
    StageNodeAddress address;
    bool operator==(const StageNodeAudioSpatialBinding&) const = default;
};
// A cast entry of one Stage that the Room mounts. Another mount may show the same entry.
struct RoomCastActor {
    RoomId room;
    StageMountSlotId slot;
    StageCastEntryId entry;
    bool operator==(const RoomCastActor&) const = default;
};
struct DialogueSlotActor {
    DialogueStageSlotId slot;
    bool operator==(const DialogueSlotActor&) const = default;
};
struct CharacterPresentationAudioSpatialBinding {
    // DialogueSlotActor names the scoped occurrence of the Dialogue's own Stage slot.
    std::variant<CharacterActorKey, RoomCastActor, ScopedActorKey, DialogueSlotActor> actor;
    bool operator==(const CharacterPresentationAudioSpatialBinding&) const = default;
};
using AudioSpatialTarget =
    std::variant<SceneActorAudioSpatialBinding, RoomAnchorAudioSpatialBinding,
                 StageNodeAudioSpatialBinding, CharacterPresentationAudioSpatialBinding>;
enum class AudioSpatialSampling : std::uint8_t {
    Snapshot,
    Track
};
struct AudioSpatialBinding {
    AudioSpatialTarget target;
    // Absent selects the default for the cue. Desired loops always track and leave this absent.
    std::optional<AudioSpatialSampling> sampling = std::nullopt;
    // Absent selects the default for the purpose. A Canvas always pans.
    std::optional<AcousticMode> mode = std::nullopt;
    std::optional<AcousticAttenuation> attenuation = std::nullopt;
    std::optional<AcousticCone> cone = std::nullopt;
    bool operator==(const AudioSpatialBinding&) const = default;
};
[[nodiscard]] constexpr AcousticMode default_spatial_mode(AudioPurpose purpose) noexcept
{
    return purpose == AudioPurpose::SoundEffect || purpose == AudioPurpose::Ambience
               ? AcousticMode::Spatial
               : AcousticMode::Pan;
}
[[nodiscard]] constexpr AcousticMode spatial_binding_mode(const AudioSpatialBinding& binding,
                                                          AudioPurpose purpose) noexcept
{
    return binding.mode.value_or(default_spatial_mode(purpose));
}
// The rules every reader shares: settings in range, no attenuation or cone in an explicit pan, no
// numeric pan in spatial mode, and no binding on UI Sound.
[[nodiscard]] bool valid_audio_spatial_settings(
    std::optional<AcousticMode> mode, const std::optional<AcousticAttenuation>& attenuation,
    const std::optional<AcousticCone>& cone, AudioPurpose purpose, double pan);
[[nodiscard]] bool valid_audio_spatial_binding(const AudioSpatialBinding& binding,
                                               AudioPurpose purpose, double pan);
[[nodiscard]] constexpr AudioSpatialSampling
one_shot_spatial_sampling(const AudioSpatialBinding& binding, AudioPurpose purpose) noexcept
{
    return binding.sampling.value_or(purpose == AudioPurpose::Voice
                                         ? AudioSpatialSampling::Track
                                         : AudioSpatialSampling::Snapshot);
}
struct AudioCueInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::Invocation;
    AudioAction action;
    std::optional<AssetId> asset;
    AudioPurpose purpose = AudioPurpose::SoundEffect;
    AudioLifetime lifetime = AudioLifetime::OneShot;
    AudioPausePolicy pause_policy = AudioPausePolicy::Gameplay;
    double gain = 1.0;
    double pan = 0.0;
    std::optional<AudioSpatialBinding> spatial_binding;
    std::uint64_t fade_ms = 0;
    AudioInstructionWait wait = ImmediateWait{};
    AudioCausality causality = AudioCausality::Causal;
    bool synchronized = false;
    AudioSkipBehavior skip_behavior = AudioSkipBehavior::Suppress;
    std::optional<std::string> instance_id;
    std::optional<std::string> replacement_group;
    AudioLoopOverride loop_range{};
    std::optional<std::uint64_t> start_ms = std::nullopt;
    std::optional<CharacterId> speaker = std::nullopt;
    bool speech_sync = true;
    bool duck = true;
};
enum class AudioFilterOwnerSelector : std::uint8_t {
    Declaring,
    Scene,
    Dialogue,
    CurrentRoom,
    Session,
    Room
};
struct AudioFilterBusSelector {
    AudioPurpose purpose;
};
struct AudioFilterInstanceSelector {
    DesiredAudioInstanceId instance_id;
    AudioFilterOwnerSelector owner = AudioFilterOwnerSelector::Declaring;
    std::optional<RoomId> room;
};
using AudioFilterTargetSelector = std::variant<AudioFilterBusSelector, AudioFilterInstanceSelector>;
struct AudioFilterMutation {
    AudioFilterTargetSelector target;
    // No kind means remove all; no parameters means remove.
    std::optional<AudioFilterKind> kind;
    std::optional<AudioFilterParameters> params;
    std::uint32_t fade_ms = 0;
};
struct AudioFilterInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::Invocation;
    AudioFilterMutation filter;
};
struct GameplayEffectBatchSceneInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    std::vector<GameplayCommand> operations;
};
using SceneGameplayInstanceRef = std::variant<RoomId, CharacterId, InteractableInstanceId>;
struct SceneArchetypeConfigurationSource {
    ArchetypeId archetype;
};
struct SceneCompiledInstanceConfigurationSource {
    SceneGameplayInstanceRef instance;
};
struct SceneEffectiveInstanceConfigurationSource {
    SceneGameplayInstanceRef instance;
};
using SceneInstanceConfigurationSource =
    std::variant<SceneArchetypeConfigurationSource, SceneCompiledInstanceConfigurationSource,
                 SceneEffectiveInstanceConfigurationSource>;
struct CreateRoomSceneWorldOperation {
    SceneInstanceConfigurationSource source;
};
struct CreateCharacterSceneWorldOperation {
    SceneInstanceConfigurationSource source;
    CharacterInitialWorldLocation location;
    bool enabled = true;
    bool visible = true;
};
struct CreateInteractableSceneWorldOperation {
    InteractableDefinitionId definition;
    std::uint64_t quantity = 1;
    InteractableLocation location;
    bool enabled = true;
    bool visible = true;
    RoomPresentationPolicy room_presentation = RoomPresentationPolicy::Resolve;
};
struct ReplaceConfigurationSceneWorldOperation {
    SceneGameplayInstanceRef instance;
    SceneInstanceConfigurationSource source;
};
struct ClearConfigurationSceneWorldOperation {
    SceneGameplayInstanceRef instance;
};
struct RetargetRoomExitSceneWorldOperation {
    RoomId room;
    RoomExitId exit;
    RoomId target;
};
struct DestroyInstanceSceneWorldOperation {
    SceneGameplayInstanceRef instance;
};
using SceneRuntimeWorldOperation =
    std::variant<CreateRoomSceneWorldOperation, CreateCharacterSceneWorldOperation,
                 CreateInteractableSceneWorldOperation, ReplaceConfigurationSceneWorldOperation,
                 ClearConfigurationSceneWorldOperation, RetargetRoomExitSceneWorldOperation,
                 DestroyInstanceSceneWorldOperation>;
struct RuntimeWorldTransactionSceneInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    std::vector<SceneRuntimeWorldOperation> operations;
};
struct DirectedRoomChangeSceneInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    RoomId room;
};
struct NavigationAttemptSceneInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    RoomId room;
    RoomExitId exit;
};
struct SceneInteractionBinding {
    VerbSlotId slot;
    InteractionSubject subject;
};
struct CallInteractionSceneInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    VerbId verb;
    std::vector<SceneInteractionBinding> bindings;
};
struct RunLuaSceneInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    bool autosave_safe_point;
    bool may_yield;
    std::string source;
};
struct WaitDurationInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    DurationWait wait;
    bool skippable;
};
struct WaitInputInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    bool skippable;
};
struct WaitConditionInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    Condition wait_condition;
    bool skippable;
};
struct WaitOperationInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    SceneStepId event;
    bool skippable;
};
struct WaitAudioInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    SceneStepId event;
    bool skippable;
};
struct WaitLayoutSignalInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::Invocation;
    LayoutSlot slot;
    LayoutSignalId signal;
    bool skippable;
};
struct CompositionSignalInstanceTarget {
    StageMountSlotId slot;
    StageNodeAddress address;
    bool operator==(const CompositionSignalInstanceTarget&) const = default;
};
using CompositionSignalSelector = std::variant<CompositionSignalInstanceTarget, CompositionId>;
struct WaitCompositionSignalInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::Invocation;
    CompositionSignalSelector target;
    std::string signal;
    bool skippable;
};
struct SceneBranch {
    SceneBranchId id;
    Condition condition;
    SceneStepId target_instruction_id;
};
struct ConditionalBranchInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    std::vector<SceneBranch> branches;
    SceneStepId fallback_instruction_id;
};
struct SceneChoiceOption {
    SceneChoiceOptionId id;
    std::optional<Condition> condition;
    std::vector<GameplayCommand> effects;
    TextContent label;
    SceneStepId target_instruction_id;
    bool seen_tracking = true;
    std::optional<std::string> seen_key = std::nullopt;
};
struct ChoiceSceneInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    bool autosave_safe_point;
    std::vector<SceneChoiceOption> options;
    std::optional<TextContent> prompt;
};
enum class LayoutAction : std::uint8_t {
    Show,
    Hide,
    Swap
};
enum class LayoutTransition : std::uint8_t {
    None,
    Fade
};
struct SetLayoutFeedMountSlot {
    ScenePresentationOwner owner = ScenePresentationOwner::Invocation;
    StageMountSlotId slot;
    auto operator<=>(const SetLayoutFeedMountSlot&) const = default;
};
struct SetLayoutFeedContinuousMount {
    StageId stage;
    auto operator<=>(const SetLayoutFeedContinuousMount&) const = default;
};
using SetLayoutFeedMountSelector =
    std::variant<SetLayoutFeedMountSlot, SetLayoutFeedContinuousMount>;
struct SetLayoutFeedBinding {
    std::string port;
    SetLayoutFeedMountSelector mount;
    RenderSurfaceId surface;
    bool operator==(const SetLayoutFeedBinding&) const = default;
};
struct SetLayoutInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::Invocation;
    LayoutAction action;
    std::optional<LayoutId> layout;
    LayoutScaleOverrides scale_overrides;
    LayoutSlot slot;
    LayoutTransition transition;
    std::uint64_t duration_ms;
    PresentationInstructionWait wait;
    bool skippable;
    LayoutDuringModalActivity during_modal_activity{};
    std::vector<SetLayoutFeedBinding> feeds = {};
};
struct BackgroundMaterialInstructionTarget {
    auto operator<=>(const BackgroundMaterialInstructionTarget&) const = default;
};
struct ActorMaterialInstructionTarget {
    ActorSlotId slot;
    CharacterPresentationLayerId layer;
    auto operator<=>(const ActorMaterialInstructionTarget&) const = default;
};
struct LayoutMaterialInstructionTarget {
    LayoutSlot slot = LayoutSlot::Overlay;
    auto operator<=>(const LayoutMaterialInstructionTarget&) const = default;
};
struct PostprocessMaterialInstructionTarget {
    PostprocessEffectInstanceId instance;
    auto operator<=>(const PostprocessMaterialInstructionTarget&) const = default;
};
using MaterialOccurrenceInstructionTarget =
    std::variant<BackgroundMaterialInstructionTarget, ActorMaterialInstructionTarget,
                 LayoutMaterialInstructionTarget, PostprocessMaterialInstructionTarget>;
enum class MaterialParameterTransition : std::uint8_t {
    None,
    Tween,
};
enum class MaterialClock : std::uint8_t {
    Gameplay,
    UnscaledPresentation,
};
enum class MaterialEasing : std::uint8_t {
    Linear,
    EaseIn,
    EaseOut,
    EaseInOut,
};
struct MaterialParameterInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::Invocation;
    MaterialOccurrenceInstructionTarget target;
    MaterialId material;
    std::string parameter;
    MaterialParameterValue value;
    MaterialParameterTransition transition = MaterialParameterTransition::None;
    std::uint64_t duration_ms = 0;
    MaterialEasing easing = MaterialEasing::Linear;
    MaterialClock clock = MaterialClock::Gameplay;
    PresentationInstructionWait wait;
    bool skippable = true;
};
enum class PostprocessEffectAction : std::uint8_t {
    Upsert,
    Remove,
};
struct PostprocessEffectInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::Invocation;
    PostprocessEffectAction action = PostprocessEffectAction::Upsert;
    PostprocessEffectInstanceId instance;
    std::optional<MaterialId> material;
    MaterialPostprocessScope scope = MaterialPostprocessScope::World;
    std::int32_t order = 0;
    MaterialClock clock = MaterialClock::Gameplay;
    std::vector<MaterialApplicationParameterOverride> material_parameters;
    std::vector<MaterialApplicationTextureOverride> material_textures;
};
enum class StageMotionMode : std::uint8_t {
    Ambient,
    Once,
};
enum class StageMotionAmbientAction : std::uint8_t {
    Set,
    Disable,
    Clear,
};
enum class StageMotionPersistence : std::uint8_t {
    Commit,
    Transient,
};
struct StageMotionInstructionTarget {
    StageMountSlotId slot;
    StageNodeAddress address;
    bool operator==(const StageMotionInstructionTarget&) const = default;
};
struct StageMotionInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::Invocation;
    StageMotionInstructionTarget target;
    StageMotionMode mode = StageMotionMode::Ambient;
    StageMotionAmbientAction action = StageMotionAmbientAction::Clear;
    std::optional<MotionTrackRef> track = std::nullopt;
    bool enabled = true;
    double playback_rate = 1.0;
    StageMotionPersistence persistence = StageMotionPersistence::Transient;
    PresentationInstructionWait wait;
    bool skippable = true;
    LayoutClockDomain clock;
    // Ambient only. Absent means every entry, which Set does not allow.
    std::optional<AmbientMotionEntryId> entry = std::nullopt;
};
struct SetCompositionInputsInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::Invocation;
    StageMotionInstructionTarget target;
    CompositionInputs set;
    std::vector<std::string> clear;
    bool reset_all = false;
    std::uint64_t duration_ms = 0;
    TransitionEasing easing = TransitionEasing::Linear;
    LayoutClockDomain clock = LayoutClockDomain::Gameplay;
    bool skippable = true;
    PresentationInstructionWait wait = ImmediateWait{};
};
// Shared by Scene Events and Dialogue cues. `set-camera-lens` changes only the lens channel.
struct StageTransformCommand {
    ScenePresentationOwner owner = ScenePresentationOwner::Invocation;
    StageMotionInstructionTarget target;
    StageTransformChange change;
    std::uint64_t duration_ms = 0;
    TransitionEasing easing = TransitionEasing::Linear;
    LayoutClockDomain clock = LayoutClockDomain::Gameplay;
    bool skippable = true;
    PresentationInstructionWait wait = ImmediateWait{};
};
enum class CameraSelectionOwner : std::uint8_t {
    Invocation,
    ActiveRoom,
    Continuous,
    RuntimeSession,
};
struct StageCameraCommand {
    ScenePresentationOwner owner = ScenePresentationOwner::Invocation;
    StageMountSlotId slot;
    std::optional<StageOutputId> output;
    CameraSelectionOwner selection_owner = CameraSelectionOwner::Invocation;
    // Absent clears the selection owner's layer.
    std::optional<StageNodeAddress> camera;
    std::uint64_t duration_ms = 0;
    TransitionEasing easing = TransitionEasing::Linear;
    LayoutClockDomain clock = LayoutClockDomain::Gameplay;
    bool skippable = true;
    PresentationInstructionWait wait = ImmediateWait{};
};
struct SetStageTransformInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    StageTransformCommand command;
};
struct SetStageCameraInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    StageCameraCommand command;
};
struct SetStageLightInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::ActiveRoom;
    StageMotionInstructionTarget target;
    LightOverride patch;
};
// Sparse Compositing and Deformation values. An empty patch clears every saved override.
struct SetStageParametersInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::ActiveRoom;
    StageMotionInstructionTarget target;
    StageParameterOverride patch;
};
// Writes or clears one discrete playback override of an Audio Source, or triggers a one-shot.
struct SetStageAudioInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::ActiveRoom;
    StageMotionInstructionTarget target;
    StageAudioWrite write;
};
// Writes or clears the durable emitting override of a Particle Emitter.
struct SetParticleEmittingInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::ActiveRoom;
    StageMotionInstructionTarget target;
    std::optional<bool> emitting;
};
// Queues a disposable burst of the exact requested particle count without rearming oneShot.
struct TriggerParticleBurstInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::ActiveRoom;
    StageMotionInstructionTarget target;
    std::uint32_t count = 1;
};
struct InjectStageImpulseInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner;
    StageMotionInstructionTarget target;
    StageImpulse impulse;
};
enum class ModelPlaybackAction : std::uint8_t {
    Play,
    Pause,
    Resume,
    Seek,
    Stop,
    OverrideNode,
    ClearNodeOverride,
    SetLayer,
    SetMorphWeight,
    ClearMorphWeight,
    SetNodeVisibility,
    ClearNodeVisibility,
    SetGaze,
    ClearGaze,
    SetIk,
    ClearIk,
    SetExpression,
};
using ModelSelectorValue = std::variant<std::uint32_t, std::string>;
struct ModelPlaybackCommand {
    ScenePresentationOwner owner = ScenePresentationOwner::ActiveRoom;
    StageMotionInstructionTarget target;
    ModelPlaybackAction action = ModelPlaybackAction::Play;
    std::optional<ModelSelectorValue> clip = std::nullopt;
    MotionTrackLoop loop = MotionTrackLoop::Once;
    ModelClock clock = ModelClock::Gameplay;
    double rate = 1.0;
    bool paused = false;
    bool replace = false;
    std::optional<double> seconds = std::nullopt;
    std::optional<ModelSelectorValue> node = std::nullopt;
    std::optional<TransformOverride> transform = std::nullopt;
    bool additive = false;
    std::optional<std::uint8_t> layer = std::nullopt;
    std::optional<ModelLayerMode> mode = std::nullopt;
    std::optional<double> weight = std::nullopt;
    std::optional<std::vector<ModelSelectorValue>> mask = std::nullopt;
    std::optional<std::string> morph_target = std::nullopt;
    std::optional<double> morph_weight = std::nullopt;
    std::optional<bool> visible = std::nullopt;
    std::uint32_t fade_ms = 0;
    std::optional<AssetId> clip_asset = std::nullopt;
    std::optional<ModelGazeIntent> gaze = std::nullopt;
    std::optional<std::vector<ModelIkIntent>> ik = std::nullopt;
    std::optional<std::string> expression = std::nullopt;
    std::optional<double> expression_weight = std::nullopt;
    bool operator==(const ModelPlaybackCommand&) const = default;
};
struct StagePlaybackWaitTarget {
    ScenePresentationOwner owner = ScenePresentationOwner::Invocation;
    StageMotionInstructionTarget target;
};
struct VideoEventPlaybackWaitTarget {
    SceneStepId event;
};
using PlaybackWaitTarget = std::variant<StagePlaybackWaitTarget, VideoEventPlaybackWaitTarget>;
struct WaitPlaybackInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    PlaybackWaitTarget target;
    PlaybackWaitSpec wait;
};
struct StagePlaybackInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner;
    StageMotionInstructionTarget target;
    StageMotionControl command;
    std::optional<PlaybackWaitSpec> wait = std::nullopt;
};
struct VideoPlaybackInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    SceneStepId event;
    VideoPlaybackControl command;
    std::optional<PlaybackWaitSpec> wait = std::nullopt;
};
struct ModelPlaybackInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ModelPlaybackCommand command;
};
struct TransitionGroupSetBackgroundMutation {
    TransitionGroupChildId id;
    BackgroundPresentation background;
};
struct TransitionGroupClearBackgroundMutation {
    TransitionGroupChildId id;
};
struct TransitionGroupActorMutation {
    TransitionGroupChildId id;
    ActorCueAction action;
    CharacterId character;
    std::optional<CharacterPresentationProfileId> profile_id;
    std::optional<CharacterExpressionId> expression_id;
    std::optional<CharacterAppearanceId> appearance_id;
    Vector2 offset;
    std::optional<CharacterPoseId> pose_id;
    ActorPosition position;
    double scale;
    ActorSlotId slot_id;
    std::optional<double> expression_weight = std::nullopt;
};
struct TransitionGroupLayoutMutation {
    TransitionGroupChildId id;
    LayoutAction action;
    std::optional<LayoutId> layout;
    LayoutScaleOverrides scale_overrides;
    LayoutSlot slot;
};
using TransitionGroupMutation =
    std::variant<TransitionGroupSetBackgroundMutation, TransitionGroupClearBackgroundMutation,
                 TransitionGroupActorMutation, TransitionGroupLayoutMutation>;
enum class CinematicAudioSource : std::uint8_t {
    Embedded,
    External,
};
enum class CinematicBackgroundAudioMix : std::uint8_t {
    Pause,
    Duck,
    Continue,
};
struct PlayVideoInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::Invocation;
    AssetId video;
    CinematicAudioSource audio_source = CinematicAudioSource::Embedded;
    std::optional<AssetId> audio_asset = std::nullopt;
    double volume = 1.0;
    bool muted = false;
    CinematicBackgroundAudioMix background_audio_mix = CinematicBackgroundAudioMix::Pause;
    bool wait_for_completion = true;
    CinematicPresentationOptions presentation{};
    bool operator==(const PlayVideoInstruction&) const = default;
};
struct TransitionGroupInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner = ScenePresentationOwner::Invocation;
    std::optional<std::string> color;
    std::uint64_t duration_ms;
    TransitionKind transition_kind;
    PresentationInstructionWait wait;
    bool skippable;
    std::vector<TransitionGroupMutation> children;
};
struct MountStageInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner;
    StageMountDeclaration mount;
};
struct UnmountStageInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    ScenePresentationOwner owner;
    StageMountSlotId slot;
};
struct StageActivityGlobalInput {
    PropertyId property;
};
struct StageActivitySceneInput {
    SceneInputId input;
};
using StageActivityInputSource =
    std::variant<CompositionValue, StageActivityGlobalInput, StageActivitySceneInput>;
struct StageActivityOutcomeBranch {
    SceneStepId target;
    std::optional<PropertyId> payload_property;
};
struct RunStageActivityInstruction {
    SceneStepId id;
    std::optional<Condition> condition;
    StageId stage;
    std::optional<NormalizedRect> bounds;
    std::map<std::string, StageActivityInputSource> inputs;
    std::map<std::string, StageActivityOutcomeBranch> outcomes;
    std::optional<SceneStepId> on_cancel;
    std::optional<SceneStepId> on_fault;
    // False launches without the HUD that the primary Controller's hudLayout would mount.
    bool show_hud = true;
};
using SceneInstruction = std::variant<
    SetBackgroundInstruction, ActorCueInstruction, CallSceneSceneInstruction,
    StartDetachedSceneInstruction, CallDialogueSceneInstruction, ResumeDialogueSceneInstruction,
    ShowTextInstruction, AudioCueInstruction, GameplayEffectBatchSceneInstruction,
    RuntimeWorldTransactionSceneInstruction, DirectedRoomChangeSceneInstruction,
    NavigationAttemptSceneInstruction, CallInteractionSceneInstruction, RunLuaSceneInstruction,
    WaitDurationInstruction, WaitInputInstruction, WaitConditionInstruction,
    WaitOperationInstruction, WaitAudioInstruction, WaitLayoutSignalInstruction,
    ConditionalBranchInstruction, ChoiceSceneInstruction, SetLayoutInstruction,
    MaterialParameterInstruction, PostprocessEffectInstruction, StageMotionInstruction,
    TransitionGroupInstruction, SetCompositionInputsInstruction, WaitCompositionSignalInstruction,
    MountStageInstruction, UnmountStageInstruction, RunStageActivityInstruction,
    AudioFilterInstruction, StagePlaybackInstruction, VideoPlaybackInstruction,
    WaitPlaybackInstruction, ModelPlaybackInstruction, SetStageTransformInstruction,
    SetStageCameraInstruction, SetStageLightInstruction, SetStageParametersInstruction,
    SetStageAudioInstruction, SetParticleEmittingInstruction, TriggerParticleBurstInstruction,
    InjectStageImpulseInstruction, PlayVideoInstruction>;
struct SceneEventTimeline {
    std::string track_id;
    std::uint64_t start_ms = 0;
    std::uint64_t duration_ms = 0;
};
struct SceneEventMetadata {
    SceneStepId id;
    SceneEventTimeline timeline;
    std::vector<SceneStepId> completion_dependencies;
    bool block_rollback = false;
};
struct SceneProgram {
    std::vector<SceneInstruction> instructions;
    std::vector<SceneEventMetadata> events;
};
struct InheritedSceneStage {};
struct StagedRoomSceneStage {
    RoomId room;
};
struct BlankSceneStage {
    BackgroundPresentation background;
    std::optional<LayoutId> layout;
};
using SceneStage = std::variant<InheritedSceneStage, StagedRoomSceneStage, BlankSceneStage>;
enum class SceneInputType : std::uint8_t {
    Boolean,
    Integer,
    Number,
    String,
};
struct SceneInputDefinition {
    SceneInputId id;
    std::string label;
    SceneInputType type = SceneInputType::String;
    bool nullable = false;
    std::optional<RuntimeValue> default_value;
};
struct SceneOutcomeDefinition {
    SceneOutcomeId id;
    std::string label;
};
struct ReturnSceneTerminal {
    std::optional<SceneOutcomeId> outcome;
};
struct ContinueSceneTerminal {
    SceneId scene;
    std::vector<SceneInputBinding> inputs;
};
struct ContinueDialogueSceneTerminal {
    DialogueId dialogue;
};
struct ReleaseToExplorationSceneTerminal {};
struct CompleteGameSceneTerminal {};
using SceneTerminal =
    std::variant<ReturnSceneTerminal, ContinueSceneTerminal, ContinueDialogueSceneTerminal,
                 ReleaseToExplorationSceneTerminal, CompleteGameSceneTerminal>;
struct SceneDefinition {
    DefinitionIdentity<SceneId> identity;
    std::string display_name;
    SceneStage stage;
    std::vector<SceneInputDefinition> inputs;
    std::vector<SceneOutcomeDefinition> outcomes;
    SceneProgram program;
    SceneTerminal terminal;
};

struct DialogueStageSlotState {
    CharacterId character;
    CharacterPresentationProfileId profile_id;
    CharacterPoseId pose_id;
    CharacterExpressionId expression_id;
    std::optional<CharacterAppearanceId> appearance_id;
    ActorPosition position = ActorPosition::Center;
    Vector2 offset{0.0, 0.0};
    double scale = 1.0;
    bool visible = true;
    // Selected Character Expression intensity in [0, 1].
    double expression_weight = 1.0;

    bool operator==(const DialogueStageSlotState&) const = default;
};
struct DialogueStageSlotDefinition {
    DialogueStageSlotId id;
    bool speaker_sync = true;
    std::optional<DialogueStageSlotState> initial;
};
struct DialogueImageMedia {
    AssetId asset;

    bool operator==(const DialogueImageMedia&) const = default;
};
struct DialogueCharacterMedia {
    CharacterId character;
    CharacterPresentationProfileId profile_id;
    CharacterPoseId pose_id;
    CharacterExpressionId expression_id;
    std::optional<CharacterAppearanceId> appearance_id;
    double expression_weight = 1.0;

    bool operator==(const DialogueCharacterMedia&) const = default;
};
using DialogueMediaContent = std::variant<DialogueImageMedia, DialogueCharacterMedia>;
struct DialogueMediaSlotDefinition {
    DialogueMediaSlotId id;
    std::optional<DialogueMediaContent> initial;
    bool visible = true;
};
enum class DialogueSlotMutationAction : std::uint8_t {
    Update,
    Show,
    Hide,
    Clear,
};
struct DialogueStageMutation {
    DialogueStageSlotId slot_id;
    DialogueSlotMutationAction action = DialogueSlotMutationAction::Update;
    std::optional<CharacterId> character;
    std::optional<CharacterPresentationProfileId> profile_id;
    std::optional<CharacterPoseId> pose_id;
    std::optional<CharacterExpressionId> expression_id;
    std::optional<std::optional<CharacterAppearanceId>> appearance_id;
    std::optional<ActorPosition> position;
    std::optional<Vector2> offset;
    std::optional<double> scale;
    std::optional<double> expression_weight = std::nullopt;
};
struct DialogueMediaMutation {
    DialogueMediaSlotId slot_id;
    DialogueSlotMutationAction action = DialogueSlotMutationAction::Update;
    std::optional<DialogueMediaContent> content;
};
struct ExpressionSpanFade {
    static constexpr std::uint32_t max_ms = 10'000;
    std::uint32_t in_ms = 0;
    std::uint32_t out_ms = 0;
    TransitionEasing easing = TransitionEasing::Linear;
    bool operator==(const ExpressionSpanFade&) const = default;
};
struct DialogueSpeakerExpressionCue {
    DialogueCueId id;
    DialogueCuePosition position;
    CharacterExpressionId expression_id;
    double expression_weight = 1.0;
    // Only a span fades. A point changes the durable Expression.
    ExpressionSpanFade fade = {};
};
struct DialogueStageCue {
    DialogueCueId id;
    DialogueCuePosition position;
    DialogueStageMutation mutation;
};
struct DialogueMediaCue {
    DialogueCueId id;
    DialogueCuePosition position;
    DialogueMediaMutation mutation;
};
struct DialogueGestureCue {
    DialogueCueId id;
    DialogueCuePosition position;
    DialogueStageSlotId slot_id;
    CharacterGestureId gesture_id;
    bool wait_for_completion = false;
    bool skippable = true;
};
struct DialogueVoiceCue {
    DialogueCueId id;
    DialogueCuePosition position;
    AssetId asset;
    AudioPausePolicy pause_policy = AudioPausePolicy::Gameplay;
    double gain = 1.0;
    double pan = 0.0;
    std::optional<AudioSpatialBinding> spatial_binding = std::nullopt;
    bool wait_for_completion = false;
    AudioSkipBehavior skip_behavior = AudioSkipBehavior::Stop;
    std::optional<std::uint64_t> start_ms = std::nullopt;
    bool speech_sync = true;
    bool duck = true;
};
struct DialogueSoundEffectCue {
    DialogueCueId id;
    DialogueCuePosition position;
    AssetId asset;
    AudioPausePolicy pause_policy = AudioPausePolicy::Gameplay;
    double gain = 1.0;
    double pan = 0.0;
    std::optional<AudioSpatialBinding> spatial_binding = std::nullopt;
    bool wait_for_completion = false;
    AudioCausality causality = AudioCausality::Disposable;
    bool synchronized = false;
    AudioSkipBehavior skip_behavior = AudioSkipBehavior::Suppress;
};
struct DialogueCameraShakeEmphasis {
    Vector2 amplitude;
    double frequency_hz = 12.0;
    std::uint64_t duration_ms = 0;
    bool skippable = true;
    bool wait_for_completion = false;
};
struct DialogueCameraPunchEmphasis {
    Vector2 translation;
    double zoom_delta = 0.0;
    double rotation_degrees = 0.0;
    std::uint64_t duration_ms = 0;
    bool skippable = true;
    bool wait_for_completion = false;
};
struct DialogueCameraFlashEmphasis {
    std::string color;
    double opacity = 1.0;
    std::uint64_t duration_ms = 0;
    bool skippable = true;
    bool wait_for_completion = false;
};
using DialogueCameraEmphasis =
    std::variant<DialogueCameraShakeEmphasis, DialogueCameraPunchEmphasis,
                 DialogueCameraFlashEmphasis>;
struct DialogueCameraCue {
    DialogueCueId id;
    DialogueCuePosition position;
    DialogueCameraEmphasis emphasis;
};
struct DialogueAudioFilterCue {
    DialogueCueId id;
    DialogueCuePosition position;
    AudioFilterMutation filter;
};
struct DialogueModelPlaybackCue {
    DialogueCueId id;
    DialogueCuePosition position;
    ModelPlaybackCommand command;
};
struct DialogueStageTransformCue {
    DialogueCueId id;
    DialogueCuePosition position;
    StageTransformCommand command;
};
struct DialogueStageCameraCue {
    DialogueCueId id;
    DialogueCuePosition position;
    StageCameraCommand command;
};
using DialogueSemanticCue =
    std::variant<DialogueSpeakerExpressionCue, DialogueStageCue, DialogueMediaCue,
                 DialogueGestureCue, DialogueVoiceCue, DialogueSoundEffectCue, DialogueCameraCue,
                 DialogueAudioFilterCue, DialogueModelPlaybackCue, DialogueStageTransformCue,
                 DialogueStageCameraCue>;
enum class DialogueWindowPolicy : std::uint8_t {
    Replace,
    Append,
};

struct DialogueWindowPresentation {
    std::optional<std::string> presentation_mode = std::nullopt;
    std::optional<DialogueWindowPolicy> window_policy = std::nullopt;
    PersistableValue::Object meta = {};
};

struct DialogueInterruptInputActionSource {
    std::string action;
    bool operator==(const DialogueInterruptInputActionSource&) const = default;
};
struct DialogueInterruptControlSource {
    bool operator==(const DialogueInterruptControlSource&) const = default;
};
struct DialogueInterruptLayoutSignalSource {
    LayoutId layout;
    LayoutSignalId signal;
    bool operator==(const DialogueInterruptLayoutSignalSource&) const = default;
};
using DialogueInterruptSource =
    std::variant<DialogueInterruptInputActionSource, DialogueInterruptControlSource,
                 DialogueInterruptLayoutSignalSource>;
struct DialogueInterruptBlockTarget {
    DialogueBlockId block;
};
// The Dialogue enters `resume_block` when the awaiting Scene resumes it.
struct DialogueInterruptHandoffTarget {
    DialogueBlockId resume_block;
    std::optional<GameplayValueOperand> payload;
};
using DialogueInterruptTarget =
    std::variant<DialogueInterruptBlockTarget, DialogueInterruptHandoffTarget>;
struct DialogueInterruptRoute {
    DialogueInterruptRouteId id;
    std::optional<Condition> condition;
    std::vector<GameplayCommand> effects;
    bool dismiss_source = false;
    bool returnable = false;
    DialogueInterruptTarget target;
};
struct DialogueInterruptOverride {
    DialogueInterruptId interrupt;
    bool disabled = false;
    std::vector<DialogueInterruptRoute> routes;
};
struct DialogueInterruptDefinition {
    DialogueInterruptId id;
    std::vector<DialogueInterruptPayloadField> payload;
    std::vector<DialogueInterruptSource> sources;
    std::vector<DialogueInterruptRoute> routes;
    std::optional<TextContent> label = std::nullopt;
    std::optional<AssetId> icon = std::nullopt;
    bool hide_from_built_in = false;
};
enum class InterruptContinuationPolicy : std::uint8_t {
    Preserve,
    DiscardCurrent,
    DiscardAll,
};
enum class InterruptReturnPosition : std::uint8_t {
    CurrentLine,
    NextLine,
};
struct DialogueStatementNavigation {
    bool wrap = false;
};

struct DialogueLineSegment {
    DialogueSegmentId id;
    bool autosave_safe_point;
    std::optional<Condition> condition;
    std::vector<GameplayCommand> effects;
    bool logged;
    bool show_once;
    std::optional<CharacterId> speaker;
    TextContent text;
    std::vector<DialogueSemanticCue> cues;
    DialogueWindowPresentation window = {};
    bool clear_window = false;
    bool seen_tracking = true;
    std::optional<std::string> seen_key = std::nullopt;
    bool block_rollback = false;
    std::vector<DialogueInterruptOverride> interrupts = {};
};
struct DialogueRunLuaSegment {
    DialogueSegmentId id;
    std::optional<Condition> condition;
    bool may_yield;
    std::string source;
};
enum class DialogueChildSceneUiPolicy : std::uint8_t {
    Preserve,
    Conceal,
};
struct DialogueCallSceneSegment {
    DialogueSegmentId id;
    std::optional<Condition> condition;
    SceneId scene;
    std::vector<SceneInputBinding> inputs;
    DialogueChildSceneUiPolicy ui_policy = DialogueChildSceneUiPolicy::Conceal;
};
struct DialogueHandoffSegment {
    DialogueSegmentId id;
    std::optional<Condition> condition;
    std::optional<RuntimeValue> payload;
};
struct DialogueClearWindowSegment {
    DialogueSegmentId id;
    std::optional<Condition> condition;
};
struct DialogueReturnFromInterruptSegment {
    DialogueSegmentId id;
    std::optional<Condition> condition;
    InterruptReturnPosition position = InterruptReturnPosition::CurrentLine;
};
using DialogueSegment =
    std::variant<DialogueLineSegment, DialogueRunLuaSegment, DialogueCallSceneSegment,
                 DialogueHandoffSegment, DialogueClearWindowSegment,
                 DialogueReturnFromInterruptSegment>;
struct DialogueSequenceBlock {
    DialogueBlockId id;
    std::optional<CharacterId> default_speaker;
    std::vector<DialogueSegment> segments;
    DialogueWindowPresentation window = {};
    std::vector<DialogueInterruptOverride> interrupts = {};
    std::optional<DialogueStatementNavigation> statement_navigation = std::nullopt;
    std::optional<bool> manual_advance = std::nullopt;
};
struct DialogueChoiceBlock {
    DialogueBlockId id;
    DialogueWindowPresentation window = {};
};
struct DialogueRedirectBlock {
    DialogueBlockId id;
    DialogueBlockId target_block_id;
    InterruptContinuationPolicy interrupt_continuations = InterruptContinuationPolicy::Preserve;
};
using DialogueBlock =
    std::variant<DialogueSequenceBlock, DialogueChoiceBlock, DialogueRedirectBlock>;
struct DialogueNextEdge {
    DialogueEdgeId id;
    DialogueBlockId from_block_id;
    DialogueBlockId to_block_id;
    InterruptContinuationPolicy interrupt_continuations = InterruptContinuationPolicy::Preserve;
};
struct DialogueChoiceEdge {
    DialogueEdgeId id;
    bool autosave_safe_point;
    std::optional<Condition> condition;
    std::vector<GameplayCommand> effects;
    DialogueBlockId from_block_id;
    TextContent label;
    bool logged;
    DialogueBlockId to_block_id;
    bool seen_tracking = true;
    std::optional<std::string> seen_key = std::nullopt;
    InterruptContinuationPolicy interrupt_continuations = InterruptContinuationPolicy::Preserve;
};
using DialogueEdge = std::variant<DialogueNextEdge, DialogueChoiceEdge>;
struct DialogueProgram {
    std::vector<DialogueBlock> blocks;
    std::vector<DialogueEdge> edges;
    DialogueBlockId entry_block_id;
};
enum class DialogueLogMode : std::uint8_t {
    Everything,
    Nothing,
    OnlyChoices,
    OnlyLines
};
struct DialogueSettings {
    DialogueLogMode log_mode;
    bool show_disabled_choices;
};
struct DialogueDefinition {
    DefinitionIdentity<DialogueId> identity;
    std::string display_name;
    std::optional<CharacterId> default_speaker;
    std::vector<DialogueStageSlotDefinition> stage_slots;
    std::vector<DialogueMediaSlotDefinition> media_slots;
    DialogueProgram program;
    DialogueSettings settings;
    FlowTarget completion;
    std::optional<LayoutId> layout = std::nullopt;
    DialogueWindowPresentation window = {};
    bool include_choices_in_window = false;
    std::size_t max_window_entries = 100;
    std::vector<DialogueInterruptDefinition> interrupts = {};
    bool manual_advance = false;
};
[[nodiscard]] const DialogueInterruptDefinition*
find_dialogue_interrupt(const DialogueDefinition& dialogue, const DialogueInterruptId& interrupt);
// Most specific scope first. A disabled scope hides its own and every broader route.
[[nodiscard]] std::vector<const DialogueInterruptRoute*>
effective_interrupt_routes(const DialogueInterruptDefinition& definition,
                           const DialogueSequenceBlock& sequence, const DialogueLineSegment& line);
[[nodiscard]] const DialogueInterruptRoute*
find_interrupt_route(const DialogueDefinition& dialogue, const DialogueBlockId& block,
                     const DialogueSegmentId& segment, const ActiveDialogueInterrupt& active);
[[nodiscard]] bool dialogue_manual_advance(const DialogueDefinition& dialogue,
                                           const DialogueBlockId& block);

struct MapPolygon {
    std::vector<Vector2> points;
};
struct MapLocation {
    MapLocationId id;
    RoomId room;
    std::vector<MapPolygon> regions;
    std::optional<TextContent> label;
    std::optional<AssetId> icon;
    std::optional<std::string> style;
    std::optional<Vector2> label_anchor;
    std::optional<Vector2> connection_anchor;
    Condition visibility;
    std::int64_t pick_order = 0;
    std::int64_t logical_order = 0;
};
struct MapConnection {
    MapConnectionId id;
    std::vector<RoomExitRef> exits;
    MapLocationId source_location_id;
    MapLocationId target_location_id;
    std::optional<TextContent> label;
    std::optional<AssetId> icon;
    std::optional<std::string> style;
    Condition visibility;
    std::int64_t logical_order = 0;
    std::vector<Vector2> path;
    std::vector<MapPolygon> hit_regions;
};
enum class InitialMapMode : std::uint8_t {
    Minimap,
    FullMap
};
struct MapPresentation {
    std::optional<AssetId> background;
    InitialMapMode initial_mode;
    std::optional<LayoutId> layout;
    std::optional<TextContent> title;
};
struct MapDefinition {
    DefinitionIdentity<MapId> identity;
    std::vector<MapConnection> connections;
    std::vector<MapLocation> locations;
    MapPresentation presentation;
};

struct FlowPredictionAssetDependency {
    AssetId asset;
    bool operator==(const FlowPredictionAssetDependency&) const = default;
};
struct FlowPredictionAudioDependency {
    AssetId asset;
    AudioPurpose purpose = AudioPurpose::SoundEffect;
    bool operator==(const FlowPredictionAudioDependency&) const = default;
};
struct FlowPredictionCharacterDependency {
    CharacterId character;
    std::optional<CharacterPresentationProfileId> profile_id;
    std::optional<CharacterPoseId> pose_id;
    std::optional<CharacterExpressionId> expression_id;
    std::optional<CharacterAppearanceId> appearance_id;
    bool operator==(const FlowPredictionCharacterDependency&) const = default;
};
struct FlowPredictionLayoutDependency {
    LayoutId layout;
    bool operator==(const FlowPredictionLayoutDependency&) const = default;
};
struct FlowPredictionMaterialDependency {
    MaterialId material;
    bool operator==(const FlowPredictionMaterialDependency&) const = default;
};
struct FlowPredictionRoomDependency {
    RoomId room;
    bool operator==(const FlowPredictionRoomDependency&) const = default;
};
using FlowPredictionDependency =
    std::variant<FlowPredictionAssetDependency, FlowPredictionAudioDependency,
                 FlowPredictionCharacterDependency, FlowPredictionLayoutDependency,
                 FlowPredictionMaterialDependency, FlowPredictionRoomDependency>;

struct SceneEntryPredictionPoint {
    SceneId scene;
    bool operator==(const SceneEntryPredictionPoint&) const = default;
};
struct SceneStepPredictionPoint {
    SceneId scene;
    SceneStepId step;
    bool operator==(const SceneStepPredictionPoint&) const = default;
};
struct SceneTerminalPredictionPoint {
    SceneId scene;
    bool operator==(const SceneTerminalPredictionPoint&) const = default;
};
struct DialogueEntryPredictionPoint {
    DialogueId dialogue;
    bool operator==(const DialogueEntryPredictionPoint&) const = default;
};
enum class DialoguePredictionStage : std::uint8_t {
    EnterBlock,
    PresentSegment,
    ApplySegmentEffects,
    PresentChoices,
    ApplyChoiceEffects,
    FollowEdge,
};
struct DialoguePositionPredictionPoint {
    DialogueId dialogue;
    DialogueBlockId block;
    std::optional<DialogueSegmentId> segment;
    std::optional<DialogueEdgeId> edge;
    DialoguePredictionStage stage = DialoguePredictionStage::EnterBlock;
    std::size_t cursor = 0;
    bool operator==(const DialoguePositionPredictionPoint&) const = default;
};
struct DialogueTerminalPredictionPoint {
    DialogueId dialogue;
    bool operator==(const DialogueTerminalPredictionPoint&) const = default;
};
enum class RoomLifecyclePredictionStage : std::uint8_t {
    BeforeLeave,
    BeforeEnter,
    Presentation,
    AfterLeave,
    AfterEnter,
};
struct RoomLifecyclePredictionPoint {
    RoomId room;
    RoomLifecyclePredictionStage stage = RoomLifecyclePredictionStage::Presentation;
    bool operator==(const RoomLifecyclePredictionPoint&) const = default;
};
struct InteractionRulePredictionPoint {
    InteractionId interaction;
    InteractionRuleId rule;
    bool operator==(const InteractionRulePredictionPoint&) const = default;
};
struct VerbDefaultPredictionPoint {
    VerbId verb;
    bool operator==(const VerbDefaultPredictionPoint&) const = default;
};
struct UndefinedInteractionPredictionPoint {
    bool operator==(const UndefinedInteractionPredictionPoint&) const = default;
};
struct ResidentLayoutPredictionPoint {
    LayoutId layout;
    bool operator==(const ResidentLayoutPredictionPoint&) const = default;
};
using FlowPredictionPoint =
    std::variant<SceneEntryPredictionPoint, SceneStepPredictionPoint, SceneTerminalPredictionPoint,
                 DialogueEntryPredictionPoint, DialoguePositionPredictionPoint,
                 DialogueTerminalPredictionPoint, RoomLifecyclePredictionPoint,
                 InteractionRulePredictionPoint, VerbDefaultPredictionPoint,
                 UndefinedInteractionPredictionPoint, ResidentLayoutPredictionPoint>;

struct FlowPredictionSetGlobalProperty {
    PropertyId property;
    RuntimeValue value;
};
struct FlowPredictionSetIdentityProperty {
    GameplayIdentityOperand owner;
    PropertyId property;
    RuntimeValue value;
};
struct FlowPredictionSetTraitPresence {
    GameplayIdentityOperand owner;
    TraitId trait;
    bool present = true;
};
struct FlowPredictionSetLocation {
    LocationSubjectOperand subject;
    LocationOperand location;
};
struct FlowPredictionInvalidateGlobalProperty {
    PropertyId property;
};
struct FlowPredictionInvalidateConditionFacts {};
struct FlowPredictionInvalidateState {};
struct FlowPredictionCallScene {
    SceneId scene;
};
struct FlowPredictionStartDetachedScene {
    SceneId scene;
};
struct FlowPredictionCallDialogue {
    DialogueId dialogue;
};
struct FlowPredictionEnterRoom {
    RoomId room;
};
struct FlowPredictionOpaque {};
struct FlowPredictionCommand;
struct FlowPredictionIf {
    Condition condition;
    std::vector<FlowPredictionCommand> then_commands;
    std::vector<FlowPredictionCommand> else_commands;
};
struct FlowPredictionCommand {
    using Value =
        std::variant<FlowPredictionSetGlobalProperty, FlowPredictionSetIdentityProperty,
                     FlowPredictionSetTraitPresence, FlowPredictionSetLocation,
                     FlowPredictionInvalidateGlobalProperty, FlowPredictionInvalidateConditionFacts,
                     FlowPredictionInvalidateState, FlowPredictionCallScene,
                     FlowPredictionStartDetachedScene, FlowPredictionCallDialogue,
                     FlowPredictionEnterRoom, FlowPredictionOpaque, FlowPredictionIf>;
    std::optional<InteractionInstructionId> command_id;
    Value value;
};

struct FlowPredictionSequentialControl {
    std::optional<std::size_t> successor;
};
struct FlowPredictionBranchEdge {
    Condition condition;
    std::size_t target = 0;
};
struct FlowPredictionBranchControl {
    std::vector<FlowPredictionBranchEdge> branches;
    std::size_t fallback = 0;
};
struct FlowPredictionChoiceEdge {
    SceneChoiceOptionId option;
    std::optional<Condition> condition;
    std::vector<std::vector<FlowPredictionCommand>> programs;
    std::size_t target = 0;
};
struct FlowPredictionChoiceControl {
    std::vector<FlowPredictionChoiceEdge> options;
};
using FlowPredictionControl =
    std::variant<FlowPredictionSequentialControl, FlowPredictionBranchControl,
                 FlowPredictionChoiceControl>;

enum class FlowPredictionFrontier : std::uint8_t {
    Normal,
    ShortWait,
    StrongWait,
    Decision,
};

struct FlowPredictionSlice {
    FlowPredictionPoint point;
    std::vector<FlowPredictionPoint> resume_points;
    std::vector<std::size_t> dependency_groups;
    std::optional<Condition> condition;
    std::optional<std::size_t> condition_false_successor;
    FlowPredictionControl control;
    FlowPredictionFrontier frontier = FlowPredictionFrontier::Normal;
    std::vector<FlowPredictionCommand> program;
};

struct FlowPredictionHintAssetTarget {
    AssetId asset;
};
struct FlowPredictionHintSceneTarget {
    SceneId scene;
};
struct FlowPredictionHintDialogueTarget {
    DialogueId dialogue;
};
struct FlowPredictionHintRoomTarget {
    RoomId room;
};
struct FlowPredictionHintLayoutTarget {
    LayoutId layout;
};
using FlowPredictionHintTarget =
    std::variant<FlowPredictionHintAssetTarget, FlowPredictionHintSceneTarget,
                 FlowPredictionHintDialogueTarget, FlowPredictionHintRoomTarget,
                 FlowPredictionHintLayoutTarget>;

struct FlowPredictionHintPointAttachment {
    std::size_t slice = 0;
};
enum class FlowPredictionRoomHintScope : std::uint8_t {
    EntryPath,
    Resident,
};
struct FlowPredictionHintRoomAttachment {
    RoomId room;
    FlowPredictionRoomHintScope scope = FlowPredictionRoomHintScope::EntryPath;
};
using FlowPredictionHintAttachment =
    std::variant<FlowPredictionHintPointAttachment, FlowPredictionHintRoomAttachment>;

struct FlowPredictionSupplementalHint {
    std::string id;
    FlowPredictionHintTarget target;
    FlowPredictionHintAttachment attachment;
    std::vector<std::size_t> potential_expansion_slices;
};

struct FlowPredictionIndex {
    std::vector<std::vector<FlowPredictionDependency>> dependency_groups;
    std::vector<FlowPredictionSupplementalHint> supplemental_hints;
    std::vector<FlowPredictionSlice> slices;
    // Decode/validation failures in this non-authoritative optimization payload are retained as
    // warnings so gameplay can continue through mandatory loading while tooling explains why
    // speculative prediction degraded.
    core::Diagnostics diagnostics;
};

struct FlowPredictionLookup;

struct CompiledProjectInput {
    CompiledProjectInput(ProjectIdentity identity, RuntimeSettings settings, Entrypoint entrypoint,
                         ScriptId bootstrap_module, std::string save_contract,
                         Localization localization);
    ~CompiledProjectInput();
    CompiledProjectInput(const CompiledProjectInput&);
    CompiledProjectInput& operator=(const CompiledProjectInput&);
    CompiledProjectInput(CompiledProjectInput&&) noexcept;
    CompiledProjectInput& operator=(CompiledProjectInput&&) noexcept;

    ProjectIdentity identity;
    RuntimeSettings settings;
    Entrypoint entrypoint;
    std::optional<FlowPredictionIndex> flow_prediction;
    ScriptId bootstrap_module;
    std::string save_contract;
    Localization localization;
    std::vector<PropertyDefinition> properties;
    std::vector<TraitDefinition> traits;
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
    ProfileDeclarations profile_declarations = {};
    ProjectInputActions input_actions = {};
};

} // namespace noveltea::core::compiled

namespace noveltea::core {

class CompiledProject {
public:
    CompiledProject() = delete;
    ~CompiledProject();
    CompiledProject(const CompiledProject&);
    CompiledProject& operator=(const CompiledProject&);
    CompiledProject(CompiledProject&&) noexcept;
    CompiledProject& operator=(CompiledProject&&) noexcept;

    [[nodiscard]] static Result<CompiledProject, Diagnostics>
    create(compiled::CompiledProjectInput input);

    [[nodiscard]] const compiled::ProjectIdentity& identity() const noexcept { return m_identity; }
    [[nodiscard]] const compiled::RuntimeSettings& settings() const noexcept { return m_settings; }
    [[nodiscard]] const compiled::Entrypoint& entrypoint() const noexcept { return m_entrypoint; }
    [[nodiscard]] const std::optional<compiled::FlowPredictionIndex>&
    flow_prediction() const noexcept
    {
        return m_flow_prediction;
    }
    [[nodiscard]] std::optional<std::size_t>
    find_flow_prediction_slice(const compiled::FlowPredictionPoint& point) const noexcept;
    [[nodiscard]] const std::vector<std::size_t>*
    flow_prediction_point_hints(std::size_t slice_index) const noexcept;
    [[nodiscard]] const std::vector<std::size_t>*
    flow_prediction_room_hints(const RoomId& room,
                               compiled::FlowPredictionRoomHintScope scope) const noexcept;
    [[nodiscard]] const ScriptId& bootstrap_module() const noexcept { return m_bootstrap_module; }
    [[nodiscard]] const std::string& save_contract() const noexcept { return m_save_contract; }
    [[nodiscard]] const compiled::Localization& localization() const noexcept
    {
        return m_localization;
    }
    [[nodiscard]] const compiled::Typography& typography() const noexcept { return m_typography; }
    [[nodiscard]] const ProfileDeclarations& profile_declarations() const noexcept
    {
        return m_profile_declarations;
    }
    [[nodiscard]] const InputActionCatalog& input_actions() const noexcept
    {
        return m_input_actions;
    }
    [[nodiscard]] bool is_active_text_message(MessageId id) const noexcept
    {
        return m_active_text_messages.contains(id);
    }
    [[nodiscard]] const std::set<AssetId>& literal_text_icon_assets() const noexcept
    {
        return m_literal_text_icons;
    }
    [[nodiscard]] std::set<AssetId> active_text_icon_assets() const;
    [[nodiscard]] const compiled::LocalizationCatalog*
    find_localization_catalog(std::string_view locale) const noexcept;
    [[nodiscard]] Result<void, Diagnostics>
    install_runtime_localization_catalog(compiled::LocalizationCatalog catalog);
    void retain_runtime_localization_catalogs(std::string_view active_locale);

    [[nodiscard]] const std::vector<PropertyDefinition>& properties() const noexcept
    {
        return m_properties;
    }
    [[nodiscard]] const std::vector<compiled::TraitDefinition>& traits() const noexcept
    {
        return m_traits;
    }
    [[nodiscard]] const std::vector<compiled::ArchetypeDefinition>& archetypes() const noexcept
    {
        return m_archetypes;
    }
    [[nodiscard]] const std::vector<compiled::InventoryDefinition>& inventories() const noexcept
    {
        return m_inventories;
    }
    [[nodiscard]] const std::vector<compiled::AssetResource>& assets() const noexcept
    {
        return m_assets;
    }
    [[nodiscard]] const std::vector<compiled::AnimationResource>& animations() const noexcept
    {
        return m_animations;
    }
    [[nodiscard]] const std::vector<compiled::LayoutResource>& layouts() const noexcept
    {
        return m_layouts;
    }
    [[nodiscard]] const std::vector<compiled::MaterialInterfaceResource>&
    material_interfaces() const noexcept
    {
        return m_material_interfaces;
    }
    [[nodiscard]] const std::vector<compiled::ScriptResource>& scripts() const noexcept
    {
        return m_scripts;
    }
    [[nodiscard]] const std::vector<compiled::CharacterDefinition>& characters() const noexcept
    {
        return m_characters;
    }
    [[nodiscard]] const std::vector<compiled::RoomDefinition>& rooms() const noexcept
    {
        return m_rooms;
    }
    [[nodiscard]] const std::vector<compiled::InteractableDefinition>&
    interactables() const noexcept
    {
        return m_interactables;
    }
    [[nodiscard]] const std::vector<compiled::InteractableInstanceDeclaration>&
    interactable_instances() const noexcept
    {
        return m_interactable_instances;
    }
    [[nodiscard]] const std::vector<compiled::VerbDefinition>& verbs() const noexcept
    {
        return m_verbs;
    }
    [[nodiscard]] const std::vector<compiled::InteractionDefinition>& interactions() const noexcept
    {
        return m_interactions;
    }
    [[nodiscard]] const std::optional<compiled::InteractionProgram>&
    undefined_interaction_program() const noexcept
    {
        return m_undefined_interaction_program;
    }
    [[nodiscard]] const std::vector<compiled::SceneDefinition>& scenes() const noexcept
    {
        return m_scenes;
    }
    [[nodiscard]] const std::vector<compiled::DialogueDefinition>& dialogues() const noexcept
    {
        return m_dialogues;
    }
    [[nodiscard]] const std::vector<compiled::MapDefinition>& maps() const noexcept
    {
        return m_maps;
    }
    [[nodiscard]] const std::set<std::string>& required_features() const noexcept;
    [[nodiscard]] const SpatialDefinitions* spatial() const noexcept { return m_spatial.get(); }
    [[nodiscard]] const FeatureContractGraph* feature_contract() const noexcept
    {
        return m_feature_contract.get();
    }

    [[nodiscard]] const PropertyDefinition* find_property(const PropertyId& id) const noexcept;
    [[nodiscard]] const PropertyDefinition* find_property(const PropertyOwnerRef& owner,
                                                          const PropertyId& id) const noexcept;
    [[nodiscard]] const compiled::TraitDefinition* find_trait(const TraitId& id) const noexcept;
    [[nodiscard]] const compiled::ArchetypeDefinition*
    find_archetype(const ArchetypeId& id) const noexcept;
    [[nodiscard]] const compiled::InventoryDefinition*
    find_inventory(const compiled::InventoryRef& reference) const noexcept;
    [[nodiscard]] const compiled::AssetResource* find_asset(const AssetId& id) const noexcept;
    [[nodiscard]] const compiled::AnimationResource*
    find_animation(const AnimationId& id) const noexcept;
    [[nodiscard]] const compiled::AssetResource*
    resolve_asset(const AssetId& id, std::string_view locale) const noexcept;
    // A null result means no authored realization, not an explicit Source realization.
    [[nodiscard]] const compiled::AssetResource*
    find_asset_realization(const AssetId& id, std::string_view locale) const noexcept;
    [[nodiscard]] const compiled::AssetResource*
    resolve_audio_asset(const AssetId& id, compiled::AudioPurpose purpose,
                        std::string_view text_locale,
                        std::optional<std::string_view> voice_locale = std::nullopt) const noexcept;
    [[nodiscard]] std::optional<std::pair<std::string, const compiled::AssetResource*>>
    resolve_video_subtitle_asset(const AssetId& video_id, std::string_view locale) const noexcept;
    [[nodiscard]] std::vector<compiled::AnimationMarker>
    resolve_video_markers(const AssetId& video_id, std::string_view locale) const;
    [[nodiscard]] std::optional<std::uint64_t>
    resolve_video_marker_time(const AssetId& video_id, std::string_view marker_id,
                              std::string_view locale) const noexcept;
    [[nodiscard]] const compiled::LayoutResource* find_layout(const LayoutId& id) const noexcept;
    [[nodiscard]] const compiled::MaterialInterfaceResource*
    find_material_interface(const MaterialId& id) const noexcept;
    [[nodiscard]] const compiled::ScriptResource* find_script(const ScriptId& id) const noexcept;
    [[nodiscard]] const compiled::CharacterDefinition*
    find_character(const CharacterId& id) const noexcept;
    [[nodiscard]] const compiled::RoomDefinition* find_room(const RoomId& id) const noexcept;
    [[nodiscard]] const compiled::InteractableDefinition*
    find_interactable_definition(const InteractableDefinitionId& id) const noexcept;
    [[nodiscard]] const compiled::InteractableInstanceDeclaration*
    find_interactable_instance(const InteractableInstanceId& id) const noexcept;
    [[nodiscard]] const compiled::FeatureDefinition*
    find_feature(const RoomFeatureRef& reference) const noexcept;
    [[nodiscard]] const compiled::FeatureDefinition*
    find_feature(const InteractableFeatureRef& reference) const noexcept;
    [[nodiscard]] const compiled::FeatureDefinition*
    find_feature(const FeatureRef& reference) const noexcept;
    [[nodiscard]] const compiled::VerbDefinition* find_verb(const VerbId& id) const noexcept;
    [[nodiscard]] const compiled::InteractionDefinition*
    find_interaction(const InteractionId& id) const noexcept;
    [[nodiscard]] const compiled::SceneDefinition* find_scene(const SceneId& id) const noexcept;
    [[nodiscard]] const compiled::DialogueDefinition*
    find_dialogue(const DialogueId& id) const noexcept;
    [[nodiscard]] const compiled::MapDefinition* find_map(const MapId& id) const noexcept;

private:
    explicit CompiledProject(compiled::CompiledProjectInput input,
                             std::shared_ptr<const FeatureContractGraph> features);

    compiled::ProjectIdentity m_identity;
    compiled::RuntimeSettings m_settings;
    compiled::Entrypoint m_entrypoint;
    std::optional<compiled::FlowPredictionIndex> m_flow_prediction;
    std::shared_ptr<const compiled::FlowPredictionLookup> m_flow_prediction_lookup;
    ScriptId m_bootstrap_module;
    std::string m_save_contract;
    compiled::Localization m_localization;
    std::vector<PropertyDefinition> m_properties;
    std::vector<compiled::TraitDefinition> m_traits;
    std::vector<compiled::ArchetypeDefinition> m_archetypes;
    std::vector<compiled::InventoryDefinition> m_inventories;
    std::vector<compiled::AssetResource> m_assets;
    std::vector<compiled::AnimationResource> m_animations;
    std::vector<compiled::LayoutResource> m_layouts;
    std::vector<compiled::MaterialInterfaceResource> m_material_interfaces;
    std::vector<compiled::ScriptResource> m_scripts;
    std::vector<compiled::CharacterDefinition> m_characters;
    std::vector<compiled::RoomDefinition> m_rooms;
    std::vector<compiled::InteractableDefinition> m_interactables;
    std::vector<compiled::InteractableInstanceDeclaration> m_interactable_instances;
    std::vector<compiled::VerbDefinition> m_verbs;
    std::vector<compiled::InteractionDefinition> m_interactions;
    std::optional<compiled::InteractionProgram> m_undefined_interaction_program;
    std::vector<compiled::SceneDefinition> m_scenes;
    std::vector<compiled::DialogueDefinition> m_dialogues;
    std::vector<compiled::MapDefinition> m_maps;
    std::shared_ptr<const SpatialDefinitions> m_spatial;
    std::shared_ptr<const FeatureContractGraph> m_feature_contract;
    compiled::Typography m_typography;
    ProfileDeclarations m_profile_declarations;
    InputActionCatalog m_input_actions;
    std::set<MessageId> m_active_text_messages;
    std::set<AssetId> m_literal_text_icons;

#define NOVELTEA_COMPILED_INDEX(type, name) std::unordered_map<type, std::size_t> m_##name##_index
    NOVELTEA_COMPILED_INDEX(PropertyId, property);
    NOVELTEA_COMPILED_INDEX(TraitId, trait);
    NOVELTEA_COMPILED_INDEX(ArchetypeId, archetype);
    NOVELTEA_COMPILED_INDEX(AssetId, asset);
    NOVELTEA_COMPILED_INDEX(AnimationId, animation);
    NOVELTEA_COMPILED_INDEX(LayoutId, layout);
    NOVELTEA_COMPILED_INDEX(MaterialId, material_interface);
    NOVELTEA_COMPILED_INDEX(ScriptId, script);
    NOVELTEA_COMPILED_INDEX(CharacterId, character);
    NOVELTEA_COMPILED_INDEX(RoomId, room);
    NOVELTEA_COMPILED_INDEX(InteractableDefinitionId, interactable_definition);
    NOVELTEA_COMPILED_INDEX(InteractableInstanceId, interactable_instance);
    NOVELTEA_COMPILED_INDEX(VerbId, verb);
    NOVELTEA_COMPILED_INDEX(InteractionId, interaction);
    NOVELTEA_COMPILED_INDEX(SceneId, scene);
    NOVELTEA_COMPILED_INDEX(DialogueId, dialogue);
    NOVELTEA_COMPILED_INDEX(MapId, map);
#undef NOVELTEA_COMPILED_INDEX
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_COMPILED_PROJECT_HPP
