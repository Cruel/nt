#pragma once

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/core/compiled_package.hpp"
#include "noveltea/core/compiled_project.hpp"
#include "noveltea/presentation/runtime_presentation.hpp"
#include "noveltea/core/runtime_clock.hpp"
#include "noveltea/math/geometry.hpp"
#include "noveltea/render/quad_batch.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace noveltea {

class WorldVideoStream {
public:
    virtual ~WorldVideoStream() = default;
    [[nodiscard]] virtual core::Result<std::optional<assets::AssetLease<assets::TextureAsset>>,
                                       core::Diagnostics>
    sample(std::uint64_t presentation_time_ms) = 0;
    virtual void suspend() noexcept = 0;
    [[nodiscard]] virtual assets::AssetRequestState state() const noexcept = 0;
    [[nodiscard]] virtual const char* backend() const noexcept { return "unknown"; }
    [[nodiscard]] virtual std::string fallback_reason() const { return {}; }
    [[nodiscard]] virtual bool frame_addressable() const noexcept { return false; }
    [[nodiscard]] virtual bool sample_ready(std::uint64_t) const noexcept { return false; }
    [[nodiscard]] virtual bool has_alpha_mask() const noexcept { return false; }
    [[nodiscard]] virtual std::uint64_t alpha_upload_count() const noexcept { return 0; }
    [[nodiscard]] virtual std::optional<Texture> alpha_mask() const noexcept
    {
        return std::nullopt;
    }
    [[nodiscard]] virtual bool alpha_hit(float, float) const noexcept { return false; }
};

struct WorldPreparedVisual {
    struct AnimationFrame {
        std::uint64_t duration_ms = 0;
        assets::TextureAsset texture;
        std::optional<assets::AssetLease<assets::TextureAsset>> texture_lease;
    };
    std::optional<assets::TextureAsset> texture;
    std::optional<MaterialId> material;
    Color tint{};
    std::optional<assets::AssetLease<assets::TextureAsset>> texture_lease;
    std::optional<assets::AssetLease<assets::MaterialAsset>> material_lease;
    std::optional<Size> logical_size;
    std::string animation_key;
    std::optional<core::AnimationMotionId> animation_motion;
    std::vector<AnimationFrame> animation_frames;
    std::shared_ptr<WorldVideoStream> video_stream = nullptr;
    std::optional<core::MotionPlaybackPolicy> motion_policy;
    std::uint64_t motion_initial_ms = 0;
    std::optional<std::pair<std::uint64_t, std::uint64_t>> motion_loop_ms;
};

struct WorldPreparedHotspotResources {
    MaterialId material;
    std::optional<assets::AssetLease<assets::MaterialAsset>> material_lease;
    std::optional<assets::HotspotMaskAsset> mask;
    std::optional<assets::AssetLease<assets::HotspotMaskAsset>> mask_lease;
};

class WorldPresentationResourceResolver {
public:
    virtual ~WorldPresentationResourceResolver() = default;

    [[nodiscard]] virtual core::Result<WorldPreparedVisual, core::Diagnostics>
    resolve(std::optional<core::AssetId> asset, std::optional<core::MaterialId> material,
            std::string_view context) = 0;
    [[nodiscard]] virtual core::Result<WorldPreparedVisual, core::Diagnostics>
    resolve_visual(const core::compiled::Visual& visual, std::optional<core::MaterialId> material,
                   std::string_view context)
    {
        if (const auto* image = std::get_if<core::compiled::ImageVisual>(&visual))
            return resolve(image->image, material, context);
        return core::Result<WorldPreparedVisual, core::Diagnostics>::failure(
            {{.code = "presentation.world_animation_unsupported",
              .message = "World presentation resource resolver does not support Animation Visuals.",
              .source_path = std::string(context)}});
    }
    [[nodiscard]] virtual core::Result<WorldPreparedHotspotResources, core::Diagnostics>
    resolve_hotspot(const core::PresentationHotspot& hotspot,
                    std::span<const core::PresentationHotspot> owner_hotspots,
                    std::string_view context) = 0;
};

struct WorldPresentationImageResource {
    core::AssetId asset_id;
    std::string logical_path;
    MaterialTextureSampler sampler = MaterialTextureSampler::ClampLinear;
};

struct WorldPresentationResourceCatalog {
    std::vector<WorldPresentationImageResource> images;
    std::vector<core::compiled::AnimationResource> animations;
    std::vector<core::PreparedVideoMotion> prepared_video_motions;
};

class AssetWorldPresentationResourceResolver final : public WorldPresentationResourceResolver {
public:
    explicit AssetWorldPresentationResourceResolver(
        assets::AssetManager& assets,
        assets::AssetLeaseLookupScope lookup_scope = assets::AssetLeaseLookupScope::Runtime)
        : m_assets(assets), m_lookup_scope(lookup_scope)
    {
    }

    void bind_project(const core::CompiledProject& project, std::string_view active_locale = {});
    void bind_package(const core::LoadedCompiledPackage& package,
                      std::string_view active_locale = {});
    void bind_catalog(WorldPresentationResourceCatalog catalog);
    void clear();
    void set_asset_lease_lookup_scope(assets::AssetLeaseLookupScope scope) noexcept
    {
        m_lookup_scope = scope;
    }

    [[nodiscard]] core::Result<WorldPreparedVisual, core::Diagnostics>
    resolve(std::optional<core::AssetId> asset, std::optional<core::MaterialId> material,
            std::string_view context) override;
    [[nodiscard]] core::Result<WorldPreparedVisual, core::Diagnostics>
    resolve_visual(const core::compiled::Visual& visual, std::optional<core::MaterialId> material,
                   std::string_view context) override;
    [[nodiscard]] core::Result<WorldPreparedHotspotResources, core::Diagnostics>
    resolve_hotspot(const core::PresentationHotspot& hotspot,
                    std::span<const core::PresentationHotspot> owner_hotspots,
                    std::string_view context) override;

private:
    assets::AssetManager& m_assets;
    assets::AssetLeaseLookupScope m_lookup_scope = assets::AssetLeaseLookupScope::Runtime;
    std::unordered_map<std::string, WorldPresentationImageResource> m_images;
    std::unordered_map<std::string, core::compiled::AnimationResource> m_animations;
    std::unordered_map<std::string, core::PreparedVideoMotion> m_prepared_video_motions;
};

struct WorldFittedRect {
    Rect rect{};
    Rect uv{0.0f, 0.0f, 1.0f, 1.0f};
};

struct WorldProjectedRect {
    Rect rect{};
    float rotation_degrees = 0.0f;
    Vec2 rotation_origin{};
};

class WorldPresentationLayoutPolicy {
public:
    [[nodiscard]] static Rect normalized_rect(const core::compiled::NormalizedRect& bounds,
                                              Size viewport) noexcept;
    [[nodiscard]] static WorldProjectedRect
    project_room_rect(const core::compiled::NormalizedRect& bounds,
                      const core::PresentationCamera& camera, Size viewport) noexcept;
    [[nodiscard]] static WorldFittedRect fit_background(Size viewport, Size texture,
                                                        core::compiled::BackgroundFit fit) noexcept;
    [[nodiscard]] static Rect actor_rect(const core::PresentationActor& actor,
                                         const core::PresentationActorLayer& layer, Size viewport,
                                         Size texture) noexcept;
};

enum class WorldDrawFamily : std::uint8_t {
    Background,
    Environment,
    Prop,
    Interactable,
    Actor,
    MapUnderlay,
};

struct WorldPresentationDraw {
    core::PresentationPlane plane = core::PresentationPlane::WorldContent;
    WorldDrawFamily family = WorldDrawFamily::Prop;
    std::int32_t order = 0;
    std::string stable_identity;
    std::uint8_t sublayer = 0;
    std::optional<core::PresentationOwner> material_owner;
    std::optional<core::MaterialOccurrence> material_occurrence;
    QuadCommand command;
    std::optional<core::compiled::CharacterIdle> actor_idle;
    std::optional<core::LayoutClockDomain> environment_clock;
    core::compiled::Vector2 environment_scroll_per_second{0.0, 0.0};
    std::optional<assets::AssetLease<assets::TextureAsset>> texture_lease;
    std::optional<assets::AssetLease<assets::MaterialAsset>> material_lease;
    std::optional<assets::AssetLease<assets::HotspotMaskAsset>> hotspot_mask_lease;
    struct ActorAnimationFrame {
        std::uint64_t duration_ms = 0;
        std::optional<QuadCommand> command;
        std::optional<assets::AssetLease<assets::TextureAsset>> texture_lease;
        std::optional<assets::AssetLease<assets::MaterialAsset>> material_lease;
        std::vector<WorldPreparedVisual::AnimationFrame> visual_frames;
        bool overrides_visual = false;
        std::shared_ptr<WorldVideoStream> video_stream = nullptr;

        [[nodiscard]] std::optional<QuadCommand>
        sample(std::uint64_t elapsed_ms, const QuadCommand& underlying,
               core::Diagnostics* diagnostics = nullptr) const;
    };
    struct ActorAnimationClip {
        core::CharacterAnimationClipId id;
        core::LayoutClockDomain clock = core::LayoutClockDomain::Gameplay;
        std::vector<ActorAnimationFrame> frames;
    };
    std::vector<ActorAnimationClip> actor_animation_clips;
    core::compiled::CharacterAutomaticAnimations actor_automatic_animations;
    bool actor_speaking = false;
    std::vector<core::PresentationHotspotMaterialParameter> authored_hotspot_parameters{};
    struct RasterAnimationFrame {
        std::uint64_t duration_ms = 0;
        Texture texture;
        MaterialTextureSampler sampler = MaterialTextureSampler::ClampLinear;
        std::optional<assets::AssetLease<assets::TextureAsset>> texture_lease;
    };
    std::string raster_animation_key;
    std::vector<RasterAnimationFrame> raster_animation_frames;
    std::shared_ptr<WorldVideoStream> video_stream = nullptr;
    std::optional<core::AnimationMotionId> raster_animation_motion = std::nullopt;
    std::uint64_t raster_animation_epoch = 0;
    std::optional<core::CharacterPresentationLayerId> actor_layer_id = std::nullopt;
    std::optional<Texture> sampled_visual_texture = std::nullopt;
    MaterialTextureSampler sampled_visual_sampler = MaterialTextureSampler::ClampLinear;
    std::optional<core::MotionPlaybackPolicy> motion_policy = std::nullopt;
    std::uint64_t motion_initial_ms = 0;
    std::optional<std::pair<std::uint64_t, std::uint64_t>> motion_loop_ms = std::nullopt;
};

struct WorldPreparedHotspotSurface {
    core::compiled::HotspotRef ref;
    WorldPresentationDraw overlay;
};

struct WorldHotspotHitTarget {
    core::compiled::HotspotRef ref;
    core::compiled::ResolvedHotspotTarget target;
    core::PresentationPlane plane = core::PresentationPlane::WorldBackground;
    WorldDrawFamily family = WorldDrawFamily::Background;
    std::int32_t owner_order = 0;
    std::string stable_identity;
    std::uint8_t base_sublayer = 0;
    std::int32_t input_order = 0;
    Rect owner_rect{};
    Rect owner_uv{};
    std::variant<core::AlphaHotspotShape, core::compiled::RectHotspotShape> authored_shape;
    std::variant<core::AlphaHotspotShape, core::compiled::NormalizedRect> shape;
    bool active = true;
    std::optional<assets::AssetLease<assets::TextureAsset>> source_texture_lease;
    std::shared_ptr<WorldVideoStream> source_video_stream;
    std::optional<core::compiled::CursorTarget> cursor;
};

struct HotspotInteractionVisualState {
    std::optional<core::compiled::HotspotRef> hovered;
    std::optional<core::compiled::HotspotRef> pressed;
    std::optional<std::string> owner_identity = std::nullopt;
};

struct OrderedWorldOverlayBatch {
    std::int32_t order = 0;
    QuadBatch batch;
};

struct WorldAnimationOccurrence {
    std::string identity;
    core::compiled::AnimationVisual visual;
    core::LayoutClockDomain clock;
    std::uint64_t epoch = 0;
    std::string resource_key{};
    std::uint64_t initial_ms = 0;
    std::optional<std::pair<std::uint64_t, std::uint64_t>> loop_ms = std::nullopt;
};

struct WorldPresentationFrame {
    core::PresentationSnapshotRevision revision =
        core::PresentationSnapshotRevision::from_number(0);
    std::optional<core::PresentationCamera> camera;
    std::vector<core::PresentationMaterialParameter> material_parameters;
    std::vector<WorldPresentationDraw> draws;
    std::vector<WorldAnimationOccurrence> animation_occurrences;
    std::vector<WorldPreparedHotspotSurface> hotspot_surfaces;
    std::vector<WorldHotspotHitTarget> hotspot_hit_targets;
    QuadBatch base_world_composition_batch;
    std::vector<OrderedWorldOverlayBatch> base_world_overlay_batches;
    QuadBatch base_game_ui_underlay_batch;
    QuadBatch base_batch;
    QuadBatch world_composition_batch;
    std::vector<OrderedWorldOverlayBatch> world_overlay_batches;
    QuadBatch game_ui_underlay_batch;
    QuadBatch batch;
};

enum class WorldPointerEventKind : std::uint8_t {
    MouseMove,
    MouseDown,
    MouseUp,
    TouchDown,
    TouchMove,
    TouchUp,
    Cancel,
};

struct WorldPointerEvent {
    WorldPointerEventKind kind = WorldPointerEventKind::MouseMove;
    Vec2 host_position{};
    Vec2 reference_position{};
    std::uint64_t pointer_id = 0;
    bool primary = false;
    bool admitted = false;
    bool secondary = false;
};

struct WorldPointerEventResult {
    bool consumed = false;
    bool primary_activation = true;
    bool hit_test_performed = false;
    std::optional<core::compiled::HotspotRef> hit;
    std::optional<core::compiled::HotspotRef> hovered;
    std::optional<core::compiled::HotspotRef> pressed;
    std::optional<core::compiled::ResolvedHotspotTarget> target;
    std::optional<core::TriggerContext> trigger_context;
};

struct WorldHotspotDebugObservation {
    std::optional<core::compiled::HotspotRef> hovered;
    std::optional<core::compiled::HotspotRef> pressed;
    std::optional<core::compiled::HotspotRef> under_pointer;
    Vec2 last_mouse_reference{};
    bool last_mouse_valid = false;
    bool capture_active = false;
};

class WorldPresentationBackend;

class WorldHotspotController {
public:
    explicit WorldHotspotController(WorldPresentationBackend& backend) : m_backend(backend) {}

    [[nodiscard]] WorldPointerEventResult handle(const WorldPointerEvent& event);
    [[nodiscard]] const WorldHotspotHitTarget* hovered_target() const;
    [[nodiscard]] WorldHotspotDebugObservation debug_observation() const;
    void target_completed();
    void presentation_changed();
    void realization_changed();
    void cancel() noexcept;

private:
    struct Capture {
        core::compiled::HotspotRef ref;
        std::string owner_identity;
        Vec2 host_origin{};
        Vec2 reference_position{};
        std::uint64_t pointer_id = 0;
        bool touch = false;
        bool primary = true;
        bool target_canceled = false;
    };

    [[nodiscard]] const WorldHotspotHitTarget* hit_target_at(Vec2 point) const;
    [[nodiscard]] std::optional<core::compiled::HotspotRef> hit_test(Vec2 point) const;
    [[nodiscard]] const WorldHotspotHitTarget*
    hit_target(const core::compiled::HotspotRef& ref,
               const std::optional<std::string>& owner_identity) const;
    [[nodiscard]] bool contains(const core::compiled::HotspotRef& ref,
                                const std::string& owner_identity, Vec2 point) const;
    void set_visual_state(std::optional<core::compiled::HotspotRef> hovered,
                          std::optional<core::compiled::HotspotRef> pressed);
    void synchronize_generation();

    WorldPresentationBackend& m_backend;
    std::optional<Capture> m_capture;
    std::optional<core::compiled::HotspotRef> m_hovered;
    std::optional<std::string> m_hovered_owner_identity;
    Vec2 m_last_mouse_reference{};
    bool m_last_mouse_valid = false;
    bool m_last_mouse_admitted = false;
    std::uint64_t m_generation = 0;
};

[[nodiscard]] std::string world_actor_identity(const core::ActorPresentationKey& key);
[[nodiscard]] std::string world_hotspot_identity(const core::compiled::HotspotRef& ref);

struct WorldVisualOccurrence {
    WorldDrawFamily family;
    std::string stable_identity;
    std::uint8_t sublayer = 0;
    bool operator==(const WorldVisualOccurrence&) const = default;
};
enum class FiniteMotionSampleStatus {
    Pending,
    Ready,
    Failed
};

struct WorldPreparedMotionOverride {
    WorldVisualOccurrence occurrence;
    WorldPresentationDraw draw;
    std::chrono::milliseconds duration{0};
};
struct PauseMotion {};
struct ResumeMotion {};
struct RestartMotion {};
struct SeekMotionTime {
    double time_ms;
};
struct SeekMotionFrame {
    std::size_t frame_index;
};
using MotionControl =
    std::variant<PauseMotion, ResumeMotion, RestartMotion, SeekMotionTime, SeekMotionFrame>;
enum class MotionControlError {
    MissingOccurrence,
    Unsupported,
    InvalidPosition,
    FiniteOperationActive
};
struct MotionPosition {
    double time_ms = 0;
    std::size_t frame_index = 0;
    std::size_t frame_count = 0;
    bool paused = false;
};

class WorldPresentationBackend {
public:
    explicit WorldPresentationBackend(WorldPresentationResourceResolver& resources)
        : m_resources(resources)
    {
    }

    [[nodiscard]] core::Result<bool, core::Diagnostics>
    reconcile(const core::RuntimePresentationSnapshot& snapshot, Size viewport);
    // Finish resource preparation before admitting the other publication participants.
    // A rejected participant leaves the committed frame, leases, and hit generation untouched.
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    reconcile(const core::RuntimePresentationSnapshot& snapshot, Size viewport,
              const std::function<core::Result<void, core::Diagnostics>()>& admit);
    void invalidate_resources() noexcept { m_resources_dirty = true; }
    void realize(const core::RuntimeClockUpdate& clock);
    [[nodiscard]] core::Diagnostics take_media_diagnostics()
    {
        return std::exchange(m_media_diagnostics, {});
    }
    [[nodiscard]] core::Result<bool, core::Diagnostics> resize(Size viewport);
    void reset();
    [[nodiscard]] core::Result<MotionPosition, MotionControlError>
    motion_position(const WorldVisualOccurrence& occurrence,
                    const core::RuntimeClockUpdate& clock) const;
    [[nodiscard]] core::Result<bool, MotionControlError>
    control_motion(const WorldVisualOccurrence& occurrence, const MotionControl& control,
                   const core::RuntimeClockUpdate& clock);
    [[nodiscard]] core::Result<WorldPreparedMotionOverride, core::Diagnostics>
    prepare_motion_override(core::PresentationSnapshotRevision revision,
                            const core::MotionOperationTarget& target,
                            const core::AnimationMotionId& motion,
                            const core::MotionPlaybackPolicy& playback);
    [[nodiscard]] FiniteMotionSampleStatus
    finite_motion_sample_status(const WorldVisualOccurrence& occurrence) const noexcept;
    [[nodiscard]] bool update_hotspot_visual_state(HotspotInteractionVisualState state);

    [[nodiscard]] const WorldPresentationFrame* frame() const noexcept;
    [[nodiscard]] const WorldPresentationFrame*
    frame(core::PresentationSnapshotRevision revision) const noexcept;
    [[nodiscard]] const core::RuntimePresentationSnapshot*
    snapshot(core::PresentationSnapshotRevision revision) const noexcept;
    [[nodiscard]] Size viewport() const noexcept { return m_viewport; }
    [[nodiscard]] bool restore_revision(core::PresentationSnapshotRevision revision) noexcept;
    void preserve_animation_epochs_from(const WorldPresentationBackend& previous);
    void swap_prepared(WorldPresentationBackend& prepared) noexcept;
    void discard_revision(core::PresentationSnapshotRevision revision) noexcept;
    void retain_only(std::span<const core::PresentationSnapshotRevision> revisions);
    [[nodiscard]] std::uint64_t generation() const noexcept { return m_generation; }
    [[nodiscard]] std::uint32_t unchanged_structure_rebuilds() const noexcept
    {
        return m_unchanged_structure_rebuilds;
    }
    [[nodiscard]] std::uint32_t unchanged_batch_rebuilds() const noexcept
    {
        return m_unchanged_batch_rebuilds;
    }

private:
    friend class WorldTransitionBackend;

    struct LoopEpoch {
        core::LayoutClockDomain clock = core::LayoutClockDomain::Gameplay;
        std::chrono::microseconds started_at{0};
        std::string compatibility;
        std::optional<long double> motion_anchor_ms = std::nullopt;
        bool paused = false;
    };

    void rebuild_batches(WorldPresentationFrame& frame,
                         const core::RuntimeClockUpdate* clock = nullptr);
    void rebuild_hotspot_overlays(WorldPresentationFrame& frame);
    void prune_loop_epochs();
    core::Diagnostics m_media_diagnostics;
    void begin_finite_motion(const WorldPreparedMotionOverride& motion);
    void sample_finite_motion(const WorldVisualOccurrence& occurrence, long double elapsed_ms);
    void end_finite_motion(const WorldVisualOccurrence& occurrence) noexcept;
    [[nodiscard]] bool finite_motion_active(const WorldVisualOccurrence& occurrence) const noexcept;

    WorldPresentationResourceResolver& m_resources;
    std::optional<core::RuntimePresentationSnapshot> m_snapshot;
    Size m_viewport{};
    std::optional<WorldPresentationFrame> m_frame;
    std::unordered_map<std::uint64_t, core::RuntimePresentationSnapshot> m_snapshots;
    std::unordered_map<std::uint64_t, WorldPresentationFrame> m_frames;
    std::unordered_map<std::string, LoopEpoch> m_loop_epochs;
    struct FiniteMotionSample {
        WorldPreparedMotionOverride motion;
        long double elapsed_ms = 0;
    };
    std::vector<FiniteMotionSample> m_finite_motion_samples;
    std::optional<core::RuntimeClockUpdate> m_last_clock;
    std::uint64_t m_animation_epoch_generation = 0;
    std::uint32_t m_unchanged_structure_rebuilds = 0;
    std::uint32_t m_unchanged_batch_rebuilds = 0;
    std::uint64_t m_generation = 0;
    HotspotInteractionVisualState m_hotspot_visual_state;
    bool m_resources_dirty = false;
};

} // namespace noveltea
