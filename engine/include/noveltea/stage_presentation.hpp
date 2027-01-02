#pragma once
#ifndef NOVELTEA_STAGE_PRESENTATION_HPP
#define NOVELTEA_STAGE_PRESENTATION_HPP

#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/stage_acoustics.hpp"
#include "noveltea/core/character_automatic_motion.hpp"
#include "noveltea/core/character_viseme_rig.hpp"
#include "noveltea/core/focused_model_preview.hpp"
#include "noveltea/core/particle_spawner.hpp"
#include "noveltea/core/stage_motion.hpp"
#include "noveltea/core/runtime_clock.hpp"
#include "noveltea/core/runtime_presentation_contracts.hpp"
#include "noveltea/render/sprite_resources.hpp"
#include "noveltea/render/stage_blur.hpp"
#include "noveltea/render/stage_surface_pass.hpp"
#include "noveltea/vrm/spring_bones.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <set>
#include <span>

namespace noveltea {

struct StageSpriteKey {
    core::StageOccurrenceId node;
    std::size_t attachment;
    auto operator<=>(const StageSpriteKey&) const = default;
};

struct StagePlaybackOverrides {
    std::optional<StageMotionRange> range = {};
    std::optional<double> speed = {};
    std::optional<bool> loop = {};
    bool stopped = false;
    std::uint64_t loop_count = 0;
    std::shared_ptr<const PlaybackIdentity> identity = {};
};

struct PreparedSpriteTrackFrame {
    core::SpriteTrackFrame pose;
    std::optional<PreparedSpriteVisual> replacement;
    std::vector<assets::AssetLease<assets::TextureAsset>> texture_overrides;
    std::vector<MaterialTextureOverride> texture_bindings;
    // Disposable media cache, shared by all views of this track sample.
    mutable std::optional<assets::AssetLease<assets::TextureAsset>> sampled_lease = std::nullopt;
};
struct PreparedSpriteTrack {
    std::string id;
    core::LayoutClockDomain clock;
    std::vector<PreparedSpriteTrackFrame> frames;
};

// Layered art cannot blend, so the outgoing layer stays until the eased fade is halfway.
struct SpriteExpressionHold {
    PreparedSpriteTrack outgoing;
    double duration_ms = 0;
    std::optional<std::chrono::microseconds> started_at = std::nullopt;
};

// Sprite resource ownership is by occurrence/attachment, not by output. A
// Stage observed through two cameras has one playback stream and one lease set.
struct StageSpriteResource {
    core::Visual visual;
    PreparedSpriteVisual resource;
    std::vector<assets::AssetLease<assets::TextureAsset>> texture_overrides;
    std::vector<MaterialTextureOverride> texture_bindings;
    std::optional<assets::AssetLease<assets::TextureAsset>> displayed_lease;
    std::optional<assets::TextureAsset> displayed_texture;
    std::optional<std::chrono::microseconds> started_at;
    std::optional<std::chrono::microseconds> material_started_at;
    std::optional<std::chrono::microseconds> material_unscaled_started_at = std::nullopt;
    std::optional<std::chrono::microseconds> scroll_started_at = std::nullopt;
    std::vector<PreparedSpriteTrack> tracks = {};
    std::optional<std::chrono::microseconds> automatic_started_at = std::nullopt;
    core::CharacterBlinkSchedule blink_schedule = {};
    core::CharacterBlinkSample blink_sample = {};
    std::optional<std::chrono::microseconds> blink_sample_time = std::nullopt;
    std::uint64_t blink_seed = 0;
    core::SpeechSpeakingState speaking_state = {};
    std::optional<std::chrono::microseconds> speech_sample_time = std::nullopt;
    bool speech_needs_rebuild = false;
    long double motion_phase_ms = 0;
    std::optional<long double> motion_anchor_ms = std::nullopt;
    bool motion_paused = false;
    bool awaiting_initial_fixed_video_sample = false;
    StagePlaybackOverrides playback = {};
    std::optional<SpriteExpressionHold> expression_hold = std::nullopt;
};

// Leases of the surfaces one mounted Stage produces, shared by its outputs.
using StageSurfaceLeases =
    std::map<std::pair<core::StageMountKey, core::RenderSurfaceId>, RenderSurfaceLease>;

struct RealizedStageOutput {
    core::CanvasStageOutputFrame geometry;
    QuadBatch batch;
    struct Group {
        core::StageOccurrenceId node;
        std::optional<core::StageOccurrenceId> parent;
        core::CanvasPlacement placement;
        RenderSurfaceLease surface;
        QuadCommand composite;
        PreparedSpriteVisual material;
        std::vector<assets::AssetLease<assets::TextureAsset>> texture_leases;
        std::optional<core::compiled::MaterialApplication> application = std::nullopt;
        std::optional<std::chrono::microseconds> started_at = std::nullopt;
        std::map<std::string, core::compiled::MaterialParameterValue> controller_parameters = {};
        std::vector<core::StageMotionNodeSamples::MaterialSample> motion_parameters = {};
        float blur_radius = 0;
        // Reserved while this group is published, whatever the current radius is.
        StageBlurRange blur_range = {};
        // Surface texels per output logical pixel.
        Vec2 raster_scale{1, 1};
        std::optional<core::Deformation> deformation = std::nullopt;
        Vec2 deformation_size{};
    };
    // Children are evaluated before their enclosing flattened group.
    std::vector<Group> groups = {};
    std::map<core::StageOccurrenceId, core::StageOccurrenceId> sprite_groups = {};
    std::map<core::StageOccurrenceId, std::size_t> node_order = {};
    std::optional<core::RenderSurfaceId> surface_id = std::nullopt;
    // A forwarding surface collects Input Regions too, but only its displays can reach them.
    [[nodiscard]] bool admits_viewport_input() const noexcept
    {
        return !surface_id && geometry.admits_input;
    }
    RenderSurfaceLease surface = nullptr;
    RenderSurfaceLease filtered_canvas_viewport = nullptr;
    std::optional<StageSurfaceEffect> output_effect = std::nullopt;
    // Resolved parameter sources of the chain, in pass order.
    std::vector<core::StageOutputPassSnapshot> postprocess_passes = {};
    std::vector<assets::AssetLease<assets::MaterialAsset>> postprocess_materials = {};
    std::vector<assets::AssetLease<assets::TextureAsset>> postprocess_textures = {};
    // Producers that come before this output. Transition samples rebind from these.
    StageSurfaceLeases stage_surfaces = {};
    // Sibling slots as this output's own snapshot resolved them.
    std::map<std::pair<core::StageMountKey, core::StageMountSlotId>, core::StageMountKey>
        surface_mounts = {};
    // Samples Stage surfaces, so it must be drawn after their views.
    bool samples_surfaces = false;
    // Resident mask images of every masked Node, including hidden ones.
    std::map<core::StageOccurrenceId, PreparedSpriteVisual> emission_masks = {};
    std::map<core::StageOccurrenceId, PreparedSpriteVisual> visual_masks = {};
    // The same for deformation influences.
    std::map<core::StageOccurrenceId, PreparedSpriteVisual> deformation_weights = {};
    // The pool and draw Material of every Particle Emitter in this Stage.
    std::map<core::StageOccurrenceId, std::shared_ptr<const ParticleDrawSource>> particles = {};
    bool input_transforms_sampled = false;
    struct MotionSample {
        std::optional<core::AnimationMotionId> motion;
        long double phase_ms;
        std::optional<assets::AssetLease<assets::TextureAsset>> texture;
        std::shared_ptr<SpriteVideoStream> stream;
        std::map<float, std::shared_ptr<const SpriteVideoAlphaHighlight>> video_highlights = {};
    };
    std::map<StageSpriteKey, MotionSample> motion_samples = {};
    struct World {
        core::StageOutputSnapshot definition;
        core::WorldStageOutputFrame geometry;
        StageSurfacePass pass;
        // Finite Stage Motion samples the producer paint along with the mesh.
        // The retained frame still owns the neutral producer lease.
        std::map<core::StageOccurrenceId, StageSurfacePass> layout_material_samples = {};
    };
    std::optional<World> world = std::nullopt;
    bool reactive_visual_only = false;
    std::optional<core::StageMaterialReadback> material_readback = std::nullopt;
    std::uint32_t authored_index = 0;
};

// Final driver poses, parallel to each mounted Stage's nodes. Empty without Reactive Drivers.
using StageReactivePoses = std::map<core::StageMountKey, std::vector<core::Transform>>;
// Audio Sources whose gain or pitch a Reactive Driver moved.
using StageReactiveAudio = std::map<core::StageOccurrenceId, core::StageAudioLevels>;

struct CanvasOutputComposition {
    std::vector<StageSurfacePass> passes;
    QuadBatch batch;
    std::vector<core::CanvasPlacement> placements;
};

struct StageHotspotSelection {
    core::StageOccurrenceId node;
    core::InputRegionId region;
    auto operator<=>(const StageHotspotSelection&) const = default;
};
struct CanvasHighlight {
    std::size_t sprite;
    QuadCommand command;
    std::vector<QuadCommand> additional_commands = {};
};

struct StageDirectReplay;
struct RealizedStageFrame;

// What the Audio Listener of each mounted Stage hears: the poses and lenses these outputs draw.
[[nodiscard]] core::StageAcousticFrame
stage_acoustic_frame(const RealizedStageFrame& frame, std::span<const RealizedStageOutput> outputs,
                     const StageReactivePoses& reactive,
                     const StageReactiveAudio& reactive_audio = {},
                     const core::RuntimeClockUpdate* clock = nullptr,
                     // The source of a whole-Stage transition. Its videos keep running.
                     const RealizedStageFrame* outgoing = nullptr);

[[nodiscard]] CanvasOutputComposition
compose_canvas_groups(const RealizedStageOutput& output, const CanvasHighlight* highlight = nullptr,
                      core::StageMaterialReadback* readback = nullptr);

using StageMotionNodeSamples = core::StageMotionNodeSamples;

// Disposable editor audition policy; not part of a gameplay snapshot.
struct FocusedCharacterAudition {
    std::optional<double> speech_level;
    std::optional<core::ModelGesturePlayback> gesture;
};

struct RealizedStageFrame {
    std::shared_ptr<const core::StageSnapshot> snapshot;
    Size viewport;
    bool workspace_viewport = false;
    std::vector<RealizedStageOutput> outputs;
    std::map<core::StageOccurrenceId, StageSurfacePass> layout_surfaces;
    std::map<core::StageOccurrenceId, StageSurfacePass> layout_surface_materials;
    std::map<StageSpriteKey, StageSpriteResource> sprites;
    std::map<StageSpriteKey, PreparedStageText> texts;
    std::optional<std::size_t> fixed_text_graphemes = std::nullopt;
    std::map<core::StageOccurrenceId, PreparedStageModel> models;
    struct AmbientMotion {
        core::AmbientMotionEntryId entry;
        core::StageMountKey mount;
        core::MotionTrack track;
        core::MotionTrackRefKind track_kind = core::MotionTrackRefKind::Record;
        std::optional<std::chrono::microseconds> started_at = std::nullopt;
        core::PreparedMotionTrack prepared;
    };
    std::map<core::StageOccurrenceId, std::vector<AmbientMotion>> ambient_motions = {};
    // Disposable clocks of mounted deformations, hidden ones included.
    struct DeformationClock {
        core::LayoutClockDomain clock = core::LayoutClockDomain::Gameplay;
        std::optional<std::chrono::microseconds> started_at = std::nullopt;
    };
    std::map<core::StageOccurrenceId, DeformationClock> deformation_clocks = {};
    struct SpatialImpulseQueue {
        std::array<float, 32> positions{};
        std::array<float, 32> directions{};
        std::uint8_t count = 0;

        void push(const std::array<float, 4>& position, const std::array<float, 4>& direction)
        {
            if (count == positions.size() / position.size())
                return;
            std::ranges::copy(position, positions.begin() + 4 * count);
            std::ranges::copy(direction, directions.begin() + 4 * count);
            ++count;
        }
    };

    struct StageSimulationCell {
        SimulationSurfaceLease lease = nullptr;
        std::uint64_t step_index = 0;
        double accumulator_steps = 0.0;
        std::uint32_t seed = 0;
        std::optional<std::chrono::microseconds> sampled_at = std::nullopt;
        bool needs_reset = true;
        SpatialImpulseQueue impulses;
        std::optional<std::chrono::microseconds> brushed_at = std::nullopt;
        core::ParticleSpawnState spawn = {};
    };
    // A Particle Emitter steps as a simulation whose `config` describes its pool and process
    // Material. `particles` then holds the parts that only an emitter has.
    struct RealizedParticles {
        core::ParticleEmitter emitter;
        bool emitting = true;
        float rate_scale = 1.0f;
        float speed_scale = 1.0f;
        std::vector<MaterialUniformOverride> uniforms = {};
        std::vector<MaterialTextureOverride> textures = {};
        std::optional<assets::AssetLease<assets::MaterialAsset>> material_lease = std::nullopt;
    };
    struct RealizedStageSimulation {
        core::SimulationAttachment config;
        std::optional<RealizedParticles> particles = std::nullopt;
        std::shared_ptr<StageSimulationCell> cell = nullptr;
        std::vector<MaterialUniformOverride> uniforms = {};
        std::vector<MaterialTextureOverride> textures = {};
        std::vector<assets::AssetLease<assets::TextureAsset>> texture_leases = {};
        std::optional<assets::AssetLease<assets::MaterialAsset>> material_lease = std::nullopt;
        bool linear_consumer = false;
        float time_scale = 1.0f;
    };
    std::map<core::StageOccurrenceId, RealizedStageSimulation> simulations = {};
    // Topological execution order of simulations (producers before consumers).
    std::vector<core::StageOccurrenceId> simulation_order = {};
    // Disposable epochs of output passes, one per mounted Stage. Hidden outputs keep theirs.
    struct OutputClock {
        std::optional<std::chrono::microseconds> gameplay_start = std::nullopt;
        std::optional<std::chrono::microseconds> unscaled_start = std::nullopt;
    };
    std::map<core::StageMountKey, OutputClock> output_clocks = {};
    StageReactivePoses reactive_poses = {};
    StageReactiveAudio reactive_audio = {};
    std::map<core::StageOccurrenceId, float> reactive_simulation_time_scales = {};
    std::map<core::StageOccurrenceId, core::EvaluatedParticleEmitter> reactive_particle_scales = {};
    // Driven world transforms of Particle Emitters.
    std::map<core::StageOccurrenceId, core::Mat4> reactive_emitter_transforms = {};
    // Detached editor-only clip clocks. Runtime poses always come from the
    // authoritative StageSnapshot playback state, never this preview state.
    struct FocusedModelPlayback {
        core::StageNodeKey owner;
        core::ModelPlayback base;
        std::optional<std::chrono::microseconds> gameplay_start;
        std::optional<std::chrono::microseconds> ambient_start;
        // Initial settled sample for deterministic scrubbing. Live audition
        // may carry a previous phase and disposable crossfades in base.
        std::optional<core::ModelPlayback> audition_initial = std::nullopt;
        std::optional<core::PreparedModelStaticOccurrence> audition_selection = std::nullopt;
    };
    std::map<core::StageOccurrenceId, FocusedModelPlayback> focused_model_playbacks = {};
    struct CharacterModelPlayback {
        core::CharacterModelPresentation semantic;
        core::ModelPlayback initial;
        core::ModelPlayback playback;
        std::optional<std::chrono::microseconds> sampled_at = std::nullopt;
        bool reset = false;
        core::CharacterBlinkSchedule blink = {};
        core::CharacterSpeechMorphState speech_morph = {};
        core::CharacterSpeechClipState speech_clip = {};
        core::CharacterMouthState mouth = {};
        // Resolved when the Character first speaks.
        std::shared_ptr<const core::CharacterVisemeRig> viseme_rig = {};
        std::optional<std::chrono::microseconds> automatic_sampled_at = std::nullopt;
        double last_blink_weight = 0.0;
        float last_mouth_override = 0.0f;
        std::optional<double> last_speech_rms = std::nullopt;
        struct MaterialSmoothingChannel {
            core::MaterialId material;
            core::compiled::MaterialParameterValue from;
            core::compiled::MaterialParameterValue to;
            core::compiled::MaterialParameterValue current;
            std::array<double, 4> velocity = {};
        };
        using MaterialSmoothingKey = std::pair<std::uint32_t, std::string>;
        std::optional<core::ModelMorphPose> expression_from = std::nullopt;
        double expression_fade_elapsed = 0;
        // Set while a span boundary, not the authored Expression fade, times the ease.
        std::optional<core::ExpressionTransition> expression_transition = std::nullopt;
        std::map<std::string, float> expression_weights_from = {};
        // Compatible numeric material parameter overrides smoothed alongside expressions.
        std::map<MaterialSmoothingKey, MaterialSmoothingChannel> expression_materials = {};
        // Strictly disposable Twink reactive filter state for Profile.expressionSmoothing.
        bool expression_reactive_active = false;
        std::map<core::ModelMorphChannel, core::ReactiveScalarChannel> expression_morph_filters =
            {};
        std::map<std::string, core::ReactiveScalarChannel> expression_weight_filters = {};
        [[nodiscard]] double expression_fade_ms() const noexcept
        {
            return static_cast<double>(expression_transition
                                           ? expression_transition->duration_ms
                                           : semantic.expression_fade_ms.value_or(0));
        }
        // One when settled (timed ease path only).
        [[nodiscard]] double expression_fade_progress() const noexcept;
        [[nodiscard]] bool expression_smoothing_active() const noexcept
        {
            return expression_reactive_active || expression_fade_progress() < 1.0;
        }
        void settle_expression() noexcept
        {
            expression_from.reset();
            expression_fade_elapsed = 0;
            expression_transition.reset();
            expression_weights_from.clear();
            expression_materials.clear();
            expression_reactive_active = false;
            expression_morph_filters.clear();
            expression_weight_filters.clear();
        }
        std::optional<core::ModelGesturePlayback> preview_gesture = std::nullopt;
    };
    std::map<core::StageOccurrenceId, CharacterModelPlayback> character_model_playbacks = {};
    struct ModelSpringState {
        std::shared_ptr<const core::PreparedModel> model;
        vrm::SpringSimulation simulation;
        std::optional<std::chrono::microseconds> sampled_at;
        core::LayoutClockDomain clock = core::LayoutClockDomain::Gameplay;
    };
    std::map<core::StageOccurrenceId, ModelSpringState> model_springs = {};
    struct ModelDampingState {
        std::shared_ptr<const core::PreparedModel> model;
        core::ModelDampingValues values;
        // Disposable 4D quaternion / scalar velocities for Twink SmoothDamp.
        std::map<core::ModelDampingKey, std::variant<std::array<float, 4>, float>> velocities;
        std::optional<std::chrono::microseconds> sampled_at;
        core::LayoutClockDomain clock = core::LayoutClockDomain::Gameplay;
        bool pending = false;
    };
    std::map<core::StageOccurrenceId, ModelDampingState> model_damping = {};
    bool focused_model_sample_clips = false;
    bool lock_focused_hips_horizontal = false;
    bool neutral_model_springs = false;
    StageMotionNodeSamples ambient_samples = {};
    StageMotionNodeSamples pending_ambient_samples = {};
    // Hidden mounted Animation occurrences retain clock anchors, not media
    // leases or decoders. A reappearance resumes its elapsed phase without keeping an
    // invisible video decoder alive. Removing the node drops the anchor.
    struct DormantMotion {
        core::compiled::Visual source;
        core::LayoutClockDomain clock;
        std::optional<std::chrono::microseconds> started_at;
        std::optional<long double> anchor_ms;
        bool paused = false;
        std::string resource_key;
        std::uint64_t initial_ms = 0;
        std::optional<std::pair<std::uint64_t, std::uint64_t>> loop_ms;
        StagePlaybackOverrides playback = {};
        // Retained only in focused editor preview so toggling visibility does
        // not destroy the decoded video stream and flash frame 0 on reappearance.
        std::shared_ptr<SpriteVideoStream> video_stream = {};
        std::optional<assets::AssetLease<assets::TextureAsset>> displayed_lease = std::nullopt;
        std::optional<assets::TextureAsset> displayed_texture = std::nullopt;
        long double motion_phase_ms = 0;
    };
    std::map<StageSpriteKey, DormantMotion> dormant_motions;
    std::map<core::AssetId, PreparedSpriteVisual> alpha_masks;
    std::map<core::AssetId, PreparedSpriteVisual> explicit_region_masks;
    struct HotspotHighlight {
        core::PresentationHotspot definition;
        PreparedHotspotResources resources;
        std::optional<std::chrono::microseconds> gameplay_start;
        std::optional<std::chrono::microseconds> unscaled_start;
    };
    std::map<StageHotspotSelection, HotspotHighlight> highlights;
    struct RegionHighlight {
        std::optional<core::InputRegionMaskDependency> dependency;
        core::compiled::HotspotHighlight definition;
        std::size_t owner_attachment;
        // Explicit masks use an empty path as a wildcard. Visual-alpha
        // masks use the resolved Image path, not a recyclable GPU handle.
        std::map<std::string, PreparedRegionHighlight> resources;
        std::optional<std::chrono::microseconds> gameplay_start;
        std::optional<std::chrono::microseconds> unscaled_start;
        std::optional<std::vector<std::array<Vec2, 3>>> triangles = std::nullopt;
        std::optional<float> visual_alpha_threshold = std::nullopt;
    };
    std::map<StageHotspotSelection, RegionHighlight> region_highlights;
    std::map<StageHotspotSelection, core::compiled::RectHotspotShape> animated_regions;
    // Renderer-owned, immutable CPU sample; installed only by successful
    // admission or complete frame preparation. Never stores transient slices.
    mutable std::shared_ptr<const StageDirectReplay> direct_replay = nullptr;
    mutable std::shared_ptr<const RealizedStageFrame> direct_input_sample = nullptr;
    // The last plan drawn together with the images now in this frame's surfaces.
    mutable std::shared_ptr<const StageDirectReplay> complete_sample = nullptr;
    // Only immutable replay resource snapshots populate these. The normal
    // realized frame continues to own the stream's speculative current page.
    std::vector<std::shared_ptr<const assets::VideoTextureReplayPin>> replay_video_pages = {};
    std::map<std::uint16_t, std::shared_ptr<const SpriteVideoAlphaSample>> replay_video_alpha = {};
    // Deferred visual batch/world-geometry rebuilds during non-rendered continuous capture
    // sub-ticks.
    bool batches_dirty = false;
    bool world_geometry_dirty = false;
};

// Source-image coverage of an actual realized draw. Includes current
// animation/video sample and evaluated opacity. Unknown shader/surface
// coverage remains unknown, never an invented opaque or transparent pixel.
[[nodiscard]] std::optional<float> sample_stage_draw_alpha(const RealizedStageFrame& frame,
                                                           const RealizedStageOutput& output,
                                                           StageSpriteKey key, Vec2 uv);

// Direct Canvas uses ordinary quads, not a separately promoted render surface.
[[nodiscard]] inline bool direct_canvas_output(const RealizedStageOutput& output) noexcept
{
    return !output.world && !output.surface && !output.filtered_canvas_viewport &&
           output.groups.empty() && !output.samples_surfaces;
}

struct DirectCanvasDemand {
    std::size_t quads = 0;
    std::size_t text_quads = 0;
    // Grids on every screen Canvas, including outputs that also hold groups.
    // Like Text, this covers all mounted occurrences, not only visible ones.
    std::vector<GridSize> grids;
    std::vector<const QuadBatch*> batches;
    std::vector<std::pair<const RealizedStageFrame*, const RealizedStageOutput*>> outputs;
    void add(const QuadBatch& batch, std::size_t extra = 0);
    void add_quads(std::size_t count) noexcept;
    void add_grids(const RealizedStageFrame& frame, const RealizedStageOutput& output);
    void add_text_quads(std::size_t count) noexcept;
    void add_frame(const RealizedStageFrame& frame);
    void add_output(const RealizedStageFrame& frame, const RealizedStageOutput& output,
                    std::size_t extra = 0);
};

struct PreparedStageMotion {
    StageSpriteKey key;
    StageSpriteResource sprite;
    std::chrono::milliseconds duration;
};

// The Canvas Feature Modules produce an immutable structural candidate and
// a resource-owning realized frame. No candidate output is visible or input
// eligible until all outputs have prepared and the publication is admitted.
class StagePresentationBackend {
public:
    using SurfaceAllocator =
        std::function<core::Result<RenderSurfaceLease, core::Diagnostics>(Rect)>;
    // Allocates one named Stage output at its own size. The lease holds the resolved pixels.
    using OutputSurfaceAllocator =
        std::function<core::Result<RenderSurfaceLease, core::Diagnostics>(
            const core::StageSurfaceSize&, bool with_depth)>;
    // Allocates linear RGBA16F storage for one Canvas group of an HDR output. `size` is the
    // named output's own size, or null for a viewport output.
    using GroupSurfaceAllocator = std::function<core::Result<RenderSurfaceLease, core::Diagnostics>(
        Rect, const core::StageSurfaceSize* size)>;
    explicit StagePresentationBackend(SpriteResourceResolver& resources,
                                      SurfaceAllocator surfaces = {},
                                      SurfaceAllocator depth_surfaces = {},
                                      OutputSurfaceAllocator output_surfaces = {},
                                      GroupSurfaceAllocator linear_groups = {})
        : m_resources(resources), m_surfaces(std::move(surfaces)),
          m_depth_surfaces(std::move(depth_surfaces)),
          m_output_surfaces(std::move(output_surfaces)), m_linear_groups(std::move(linear_groups))
    {
    }

    using Admission =
        std::function<core::Result<void, core::Diagnostics>(const RealizedStageFrame&)>;
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    reconcile(std::shared_ptr<const core::StageSnapshot> snapshot,
              core::PresentationSnapshotRevision revision, Size viewport,
              const Admission& admit = {});
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    reconcile(const core::RuntimePresentationSnapshot& snapshot, Size viewport,
              const Admission& admit = {});
    // Focused preview resources belong to the candidate's manifest, not the
    // currently published catalog. Prepare independently, preserving only
    // compatible playback epochs; publish after the asset transaction commits.
    // With continue_playback, the replacement keeps the live frame's clocks, video decoders and
    // parked videos. Only valid while the asset source generation is unchanged.
    [[nodiscard]] core::Result<std::unique_ptr<StagePresentationBackend>, core::Diagnostics>
    prepare_replacement(
        SpriteResourceResolver& resources, const core::RuntimePresentationSnapshot& snapshot,
        Size viewport, const Admission& admit = {},
        std::optional<std::uint64_t> sample_time_ms = std::nullopt,
        std::optional<core::FocusedModelPreviewFadePolicy> model_preview_fades = std::nullopt,
        std::optional<FocusedCharacterAudition> character_audition = std::nullopt,
        bool live_spring_preview = false, bool workspace_viewport = false,
        bool continue_playback = false);
    void adopt_replacement(StagePresentationBackend& prepared);
    // Publish a compatible focused Stage revision using the committed leases and
    // playback clocks. Failed preparation/admission leaves the live frame intact.
    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconcile_focused_in_place(const core::RuntimePresentationSnapshot& snapshot, Size viewport,
                               const Admission& admit = {});
    // Focused-only publication: evaluate new authored transforms using the
    // current frame's leases, without changing its resource generation.
    [[nodiscard]] core::Result<void, core::Diagnostics>
    apply_focused_transform_snapshot(std::shared_ptr<const core::StageSnapshot> snapshot);
    [[nodiscard]] bool set_focused_preview_sample_time(
        std::optional<std::uint64_t> time_ms,
        const std::optional<std::vector<core::StageNodeId>>& video_target_node_path = std::nullopt,
        const core::SpeechVoiceSample* speech_audition = nullptr,
        bool continuous_speech_audition = false);
#if NOVELTEA_ENABLE_EDITOR_VIEWPORT
    [[nodiscard]] bool
    resume_focused_video_samples(std::optional<core::StageOccurrenceId> play_video);
#endif
    void set_focused_model_live(bool live);
    // Turns a fixed focused sample into a continuous one. Clips hold their first
    // pose until clip_start, while springs already follow the caller's clock.
    [[nodiscard]] bool begin_continuous_capture(std::chrono::microseconds clip_start,
                                                bool lock_hips_horizontal = false,
                                                bool retain_visual_model_poses = false);
    // Orbits the focused World camera around target in world Y without moving
    // the avatar or its springs.
    [[nodiscard]] bool set_continuous_capture_orbit(std::optional<Vec3> target, double yaw_radians);
    struct CapturedModelNodePose {
        std::uint32_t index = 0;
        std::string name;
        std::optional<std::uint32_t> parent;
        core::Mat4 local_matrix = core::identity_matrix;
        std::optional<core::Transform> local;
        core::Mat4 model_matrix = core::identity_matrix;
        std::optional<core::Transform> model;
    };
    // Evaluates the drawn pose (including springs) of the focused Model in local
    // and model space, ordered by glTF node index.
    [[nodiscard]] core::DiagnosticResult<std::vector<CapturedModelNodePose>>
    focused_model_pose() const;
    struct CapturedSpeechVisemeBinding {
        std::string tier;
        std::vector<std::string> morphs;
        std::vector<std::string> expressions;
    };
    struct CapturedSpeechTelemetry {
        std::string projection_tier;
        bool plays_visemes = false;
        std::array<CapturedSpeechVisemeBinding, core::viseme_count> viseme_targets = {};
        std::string fallback_target_kind;
        std::vector<std::string> fallback_targets;
        bool auto_mouth_mask = true;
        bool explicit_mouth_morphs = false;
        std::string mouth_policy;
        std::size_t mouth_channel_count = 0;
        core::VisemeWeights sampled_visemes = {};
        float closure = 0.0f;
        float speaking_presence = 0.0f;
        float mouth_override = 0.0f;
        double blink_weight = 0.0;
        std::optional<double> rms = std::nullopt;
    };
    [[nodiscard]] core::DiagnosticResult<CapturedSpeechTelemetry>
    focused_speech_telemetry(const core::CharacterId& character) const;
    [[nodiscard]] bool sample_focused_text_playback(std::uint64_t time_ms, bool seek, bool click,
                                                    bool reveal_complete = false);
    [[nodiscard]] bool set_focused_text_graphemes(std::size_t revealed);
    [[nodiscard]] const core::RuntimeClockUpdate* fixed_clock() const noexcept
    {
        return m_fixed_sample && m_clock ? &*m_clock : nullptr;
    }
    [[nodiscard]] const core::RuntimePresentationSnapshot*
    snapshot(core::PresentationSnapshotRevision revision) const noexcept;
    void invalidate_resources() noexcept { m_resources_dirty = true; }
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    resize(Size viewport, bool raster_changed = false, const Admission& admit = {},
           bool current_only = false, std::optional<bool> workspace_viewport = std::nullopt);
    void realize(const core::RuntimeClockUpdate& clock, bool rebuild_visuals = true);
    struct RipplePointerState {
        Vec2 reference_position{};
        bool admitted = true;
        bool capture_active = false;
        bool explicit_preview = false;
        bool pressed = false;
        bool replay = false;
        bool stage_capture_active = false;
        bool operator==(const RipplePointerState&) const = default;
    };
    void set_model_pointer(std::optional<Vec2> pointer) noexcept { m_model_pointer = pointer; }
    void set_ripple_pointer(std::optional<RipplePointerState> pointer) noexcept
    {
        m_previous_ripple_pointer = m_ripple_pointer;
        m_ripple_pointer = pointer;
    }
    // One live host sample, after ActiveText advances. Never publishes a new
    // Stage snapshot or changes occurrence identity.
    void sample_character_speech(const core::RuntimeClockUpdate& clock,
                                 const core::SpeechSignalFrame& speech, bool audition = false,
                                 const core::CharacterId* continuous_capture_target = nullptr,
                                 bool immediate_mouth = false, bool rebuild_visuals = true);
    void set_controller_samples(
        const std::map<core::StageOccurrenceId, core::StageControllerSample>& samples)
    {
        m_controller_samples = samples;
    }
    // A render-only copy. Never publish these outputs as gameplay input.
    [[nodiscard]] std::optional<RealizedStageFrame>
    sample_reactive(const RealizedStageFrame& source,
                    const std::vector<RealizedStageOutput>& neutral,
                    const core::RuntimeClockUpdate& clock, std::optional<Vec2> pointer,
                    const core::SpeechSignalFrame& speech = {});
    void inject_stage_impulse(core::StageOccurrenceId occurrence, const core::StageImpulse& impulse,
                              const core::RuntimeClockUpdate& clock);
    void trigger_particle_burst(core::StageOccurrenceId occurrence, std::uint32_t count);
    [[nodiscard]] bool trigger_character_blink(core::StageOccurrenceId occurrence);
    void reset_reactive() noexcept { m_reactive.clear(); }
    void reset_speech() noexcept;
    // The Characters whose Voices `sample_character_speech` needs.
    [[nodiscard]] std::set<core::CharacterId> talking_model_characters() const;
    void reset_model_springs() noexcept;
    // The next live sample starts output pass time from zero.
    void reset_output_clocks() noexcept;
    void reset_simulations() noexcept;
    using SimulationAdmitter =
        std::function<core::Result<void, core::Diagnostics>(RealizedStageFrame&)>;
    void set_simulation_admitter(SimulationAdmitter admitter)
    {
        m_simulation_admitter = std::move(admitter);
    }
    [[nodiscard]] core::Diagnostics take_diagnostics();

    [[nodiscard]] const RealizedStageFrame* frame() const noexcept;
    // Tooling samples use the committed resource leases but never replace the
    // authoritative frame, revision, or gameplay input geometry.
    [[nodiscard]] core::Result<RealizedStageFrame, core::Diagnostics>
    sample_disposable(const core::StageTransformSamples& transforms,
                      const core::StageViewOverrides& views = {},
                      const core::StageBoundsSamples& bounds = {},
                      const core::StageEvaluationSamples::ModelMotionSamples& models = {},
                      const core::StageEvaluationSamples::StageParameterSamples& parameters = {});
    // Also used to prepare a replacement or resize with an editor workspace
    // lens before its first GPU surface submission.
    [[nodiscard]] core::Result<RealizedStageFrame, core::Diagnostics> sample_disposable(
        const RealizedStageFrame& source, const core::StageTransformSamples& transforms,
        const core::StageViewOverrides& views, const core::StageBoundsSamples& bounds = {},
        std::optional<Size> camera_preview_viewport = std::nullopt,
        const std::function<RenderSurfaceLease(Rect, bool, RenderSurfaceFormat)>&
            camera_preview_surface = {},
        const core::StageEvaluationSamples::ModelMotionSamples& models = {},
        const core::StageEvaluationSamples::StageParameterSamples& parameters = {});
    [[nodiscard]] const RealizedStageFrame*
    frame(core::PresentationSnapshotRevision revision) const noexcept;
    [[nodiscard]] std::optional<core::PresentationSnapshotRevision> revision() const noexcept
    {
        return m_revision;
    }
    [[nodiscard]] std::uint64_t generation() const noexcept { return m_generation; }
    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> rebuild_counts() const noexcept
    {
        return {m_retained_structure_rebuilds, m_clock_batch_rebuilds};
    }
    // The clock of the last sampled frame.
    [[nodiscard]] const core::RuntimeClockUpdate* sampled_clock() const noexcept
    {
        return m_clock ? &*m_clock : nullptr;
    }
    [[nodiscard]] bool restore_revision(core::PresentationSnapshotRevision revision) noexcept;
    void retain_only(std::span<const core::PresentationSnapshotRevision> revisions);
    void reset() noexcept;
    [[nodiscard]] core::Result<StageMotionPosition, StageMotionControlError>
    motion_position(StageSpriteKey key, const core::RuntimeClockUpdate& clock) const;

    // A finite Sprite motion owns an independent decoder and its leases until
    // its operation is retired. Preparation does not change the published frame.
    [[nodiscard]] core::Result<PreparedStageMotion, core::Diagnostics>
    prepare_motion(const RealizedStageFrame& frame, StageSpriteKey key,
                   const core::AnimationMotionId& motion, const core::MotionPlaybackPolicy& policy);
    [[nodiscard]] static core::Result<bool, core::Diagnostics>
    sample_motion(PreparedStageMotion& motion, std::chrono::microseconds elapsed);
    static void apply_motion(const PreparedStageMotion& motion, QuadCommand& command);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    sample_track(core::PresentationSnapshotRevision revision, StageSpriteKey key,
                 std::string_view track, std::uint64_t elapsed_ms,
                 const core::CanvasSpriteDraw& draw, QuadCommand& command);

    // Screen UI admission is decided before selecting the topmost admitting
    // output. A miss in that output never falls through to a lower camera.
    [[nodiscard]] std::optional<core::SpatialHitResult>
    pick(Vec2 logical_position, core::LayoutInputMode screen_ui = core::LayoutInputMode::Normal,
         bool screen_consumed = false) const;
    struct LogicalHit {
        core::StageMountKey stage;
        std::uint32_t output = 0; // StageOutputSnapshot::authored_index
        core::SpatialHitResult hit;
    };
    // The view an operation shows instead of the output's own Camera, or empty.
    using LogicalView =
        std::function<std::optional<core::StageViewOverride>(const core::StageOutputSnapshot&)>;
    // The same stack over logical state that is not drawn yet, with the admitted rasters. The
    // caller applies Screen UI admission.
    [[nodiscard]] std::optional<LogicalHit>
    pick_logical(const core::StageSnapshot& snapshot, const core::StageEvaluationSamples& samples,
                 const LogicalView& displayed_view, Vec2 logical_position,
                 const core::StageOutputSnapshot* surface = nullptr) const;
    // One forwarding surface at a point in its own pixels, over the last submitted picture.
    [[nodiscard]] std::optional<core::SpatialHitResult>
    pick_surface(const core::StageMountKey& stage, const core::RenderSurfaceId& surface,
                 Vec2 pixel) const;
    void set_input_sample(std::vector<RealizedStageOutput> outputs,
                          std::shared_ptr<const RealizedStageFrame> resources = {});
    [[nodiscard]] std::span<const RealizedStageOutput> input_outputs() const noexcept;
    [[nodiscard]] bool has_controller_material_readback() const noexcept;
    [[nodiscard]] std::optional<core::StageMotionNodeSamples> controller_motion_sample() const;
    [[nodiscard]] const RealizedStageFrame* input_resource_frame() const noexcept;

    [[nodiscard]] std::optional<CanvasHighlight>
    highlight(core::PresentationSnapshotRevision revision, const RealizedStageOutput& output,
              const StageHotspotSelection& selection, bool pressed) const;
    [[nodiscard]] core::Result<QuadBatch, core::Diagnostics>
    direct_canvas_binding_samples(const DirectCanvasDemand& demand) const;

private:
    [[nodiscard]] std::optional<CanvasHighlight> highlight(const RealizedStageFrame& source,
                                                           const RealizedStageOutput& output,
                                                           const StageHotspotSelection& selection,
                                                           bool pressed) const;
    friend class StageTransitionBackend;
    [[nodiscard]] core::Result<bool, StageMotionControlError>
    control_motion(StageSpriteKey key, const StageMotionControl& control,
                   const core::RuntimeClockUpdate& clock);
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    reconcile(std::shared_ptr<const core::StageSnapshot> snapshot,
              core::PresentationSnapshotRevision revision, Size viewport, const Admission& admit,
              const core::RuntimePresentationSnapshot* metadata);
    [[nodiscard]] core::Result<std::shared_ptr<RealizedStageFrame>, core::Diagnostics>
    prepare(std::shared_ptr<const core::StageSnapshot> snapshot, Size viewport,
            core::PresentationSnapshotRevision revision, const RealizedStageFrame* previous,
            bool refresh_resources, const core::RuntimePresentationSnapshot* metadata,
            bool workspace_viewport = false,
            const std::map<core::StageOccurrenceId, StageSurfacePass>& kept_panels = {});
    [[nodiscard]] core::Result<void, core::Diagnostics>
    prepare_highlights(RealizedStageFrame& frame, const RealizedStageFrame* previous,
                       const core::RuntimePresentationSnapshot& metadata);
    // Color and depth allocators for one output, honoring the size its producer chose.
    [[nodiscard]] std::pair<SurfaceAllocator, SurfaceAllocator>
    output_allocators(const core::StageOutputSnapshot& output) const;
    [[nodiscard]] SurfaceAllocator group_allocator(const core::StageOutputSnapshot& output) const;
    [[nodiscard]] std::map<core::StageOccurrenceId, Vec2>
    resolve_ripple_pointers(const RealizedStageFrame& frame) const;
    [[nodiscard]] std::vector<core::RipplePointerOutput>
    pointer_outputs(const RealizedStageFrame& frame) const;
    [[nodiscard]] std::map<core::StageOccurrenceId, core::LocalPointerSample>
    resolve_local_pointers(const RealizedStageFrame& frame,
                           const std::map<core::StageOccurrenceId, Rect>& bounds) const;
    bool update_local_pointers(RealizedStageFrame& frame) const;
    void rebuild_batches(RealizedStageFrame& frame, bool sample_media = true);
    void
    retire_unreferenced_streams(const std::vector<std::shared_ptr<RealizedStageFrame>>& retired);

    SpriteResourceResolver& m_resources;
    SurfaceAllocator m_surfaces;
    SurfaceAllocator m_depth_surfaces;
    OutputSurfaceAllocator m_output_surfaces;
    GroupSurfaceAllocator m_linear_groups;
    SimulationAdmitter m_simulation_admitter;
    std::map<core::PresentationSnapshotRevision, std::shared_ptr<RealizedStageFrame>> m_frames;
    std::map<core::PresentationSnapshotRevision, core::RuntimePresentationSnapshot> m_snapshots;
    std::optional<core::PresentationSnapshotRevision> m_revision;
    std::optional<core::RuntimeClockUpdate> m_clock;
    std::optional<Vec2> m_model_pointer;
    std::optional<RipplePointerState> m_ripple_pointer;
    std::optional<RipplePointerState> m_previous_ripple_pointer;
    std::map<core::StageOccurrenceId, core::StageControllerSample> m_controller_samples;
    std::vector<RealizedStageOutput> m_input_sample;
    std::shared_ptr<const RealizedStageFrame> m_input_sample_resources;
    std::uint64_t m_input_sample_generation = 0;
    core::Diagnostics m_diagnostics;
    std::map<core::PresentationSnapshotRevision, std::set<core::StageMountKey>> m_light_cap_reports;
    std::set<core::PresentationSnapshotRevision> m_blend_shadow_checked;
    std::optional<core::PresentationSnapshotRevision> m_motion_conflict_revision;
    std::set<core::AmbientMotionConflict> m_motion_conflicts;
    std::uint64_t m_generation = 0;
    std::uint32_t m_retained_structure_rebuilds = 0;
    std::uint32_t m_clock_batch_rebuilds = 0;
    bool m_resources_dirty = false;
    bool m_fixed_sample = false;
    std::map<std::vector<core::StageNodeId>, std::uint64_t> m_video_preview_samples;
    bool m_continue_playback = false; // Only while this backend is a replacement candidate.
    bool m_focused_replacement = false;
    bool m_focused_model_live = false;
    bool m_live_spring_preview = false;
    bool m_focused_live_mode = false;
    bool m_capture_visual_model_poses = false;
    std::optional<std::chrono::microseconds> m_capture_clip_start;
    struct ContinuousCaptureOrbit {
        Vec3 target{};
        double yaw_radians = 0.0;
    };
    std::optional<ContinuousCaptureOrbit> m_capture_orbit;
    std::map<std::size_t, core::Mat4> m_capture_orbit_base_cameras;
    std::optional<core::FocusedModelPreviewFadePolicy> m_model_preview_fades;
    std::optional<FocusedCharacterAudition> m_character_audition;
    bool m_character_audition_live = false;
    std::optional<std::uint64_t> m_speech_audition_time_ms;
    struct ReactiveEpoch {
        core::ReactiveDriver driver;
        core::ReactiveFilterState filter;
        std::chrono::microseconds time;
        std::optional<std::chrono::microseconds> brushed_at = std::nullopt;
    };
    std::map<std::pair<core::StageOccurrenceId, std::size_t>, ReactiveEpoch> m_reactive;
    void prune_reactive(const core::StageSnapshot& snapshot);
};

} // namespace noveltea

#endif // NOVELTEA_STAGE_PRESENTATION_HPP
