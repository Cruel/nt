#pragma once

#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/runtime_clock.hpp"
#include "noveltea/core/runtime_presentation_contracts.hpp"
#include "noveltea/render/sprite_resources.hpp"

#include <map>
#include <memory>
#include <span>

namespace noveltea {

struct StageSpriteKey {
    core::StageOccurrenceId node;
    std::size_t attachment;
    auto operator<=>(const StageSpriteKey&) const = default;
};

struct PreparedSpriteTrackFrame {
    core::SpriteTrackFrame pose;
    std::optional<PreparedSpriteVisual> replacement;
    std::vector<assets::AssetLease<assets::TextureAsset>> texture_overrides;
    std::vector<MaterialTextureOverride> texture_bindings;
    std::optional<assets::AssetLease<assets::TextureAsset>> sampled_lease = std::nullopt;
};
struct PreparedSpriteTrack {
    std::string id;
    core::LayoutClockDomain clock;
    std::vector<PreparedSpriteTrackFrame> frames;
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
    std::optional<std::chrono::microseconds> oscillation_started_at = std::nullopt;
};

struct RealizedCanvasOutput {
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
    };
    // Children are evaluated before their enclosing flattened group.
    std::vector<Group> groups = {};
    std::map<core::StageOccurrenceId, core::StageOccurrenceId> sprite_groups = {};
    std::map<core::StageOccurrenceId, std::size_t> node_order = {};
    std::optional<core::RenderSurfaceId> surface_id = std::nullopt;
    RenderSurfaceLease surface = nullptr;
};

struct CanvasOutputComposition {
    std::vector<CanvasSurfacePass> passes;
    QuadBatch batch;
    std::vector<core::CanvasPlacement> placements;
};

[[nodiscard]] CanvasOutputComposition compose_canvas_groups(const RealizedCanvasOutput& output);

struct RealizedStageFrame {
    std::shared_ptr<const core::StageSnapshot> snapshot;
    Size viewport;
    std::vector<RealizedCanvasOutput> outputs;
    std::map<StageSpriteKey, StageSpriteResource> sprites;
    std::map<core::AssetId, PreparedSpriteVisual> alpha_masks;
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
    explicit StagePresentationBackend(SpriteResourceResolver& resources,
                                      SurfaceAllocator surfaces = {})
        : m_resources(resources), m_surfaces(std::move(surfaces))
    {
    }

    using Admission = std::function<core::Result<void, core::Diagnostics>()>;
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    reconcile(std::shared_ptr<const core::StageSnapshot> snapshot,
              core::PresentationSnapshotRevision revision, Size viewport,
              const Admission& admit = {});
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    reconcile(const core::RuntimePresentationSnapshot& snapshot, Size viewport,
              const Admission& admit = {});
    [[nodiscard]] const core::RuntimePresentationSnapshot*
    snapshot(core::PresentationSnapshotRevision revision) const noexcept;
    void invalidate_resources() noexcept { m_resources_dirty = true; }
    [[nodiscard]] core::Result<bool, core::Diagnostics> resize(Size viewport,
                                                               bool raster_changed = false);
    void realize(const core::RuntimeClockUpdate& clock);
    [[nodiscard]] core::Diagnostics take_diagnostics() { return std::exchange(m_diagnostics, {}); }

    [[nodiscard]] const RealizedStageFrame* frame() const noexcept;
    [[nodiscard]] const RealizedStageFrame*
    frame(core::PresentationSnapshotRevision revision) const noexcept;
    [[nodiscard]] std::optional<core::PresentationSnapshotRevision> revision() const noexcept
    {
        return m_revision;
    }
    [[nodiscard]] std::uint64_t generation() const noexcept { return m_generation; }
    [[nodiscard]] bool restore_revision(core::PresentationSnapshotRevision revision) noexcept;
    void retain_only(std::span<const core::PresentationSnapshotRevision> revisions);
    void reset() noexcept;

    // A finite Sprite motion owns an independent decoder and its leases until
    // its operation is retired. Preparation does not change the published frame.
    [[nodiscard]] core::Result<PreparedStageMotion, core::Diagnostics>
    prepare_motion(core::PresentationSnapshotRevision revision, StageSpriteKey key,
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

private:
    [[nodiscard]] core::Result<std::shared_ptr<RealizedStageFrame>, core::Diagnostics>
    prepare(std::shared_ptr<const core::StageSnapshot> snapshot, Size viewport,
            const RealizedStageFrame* previous, bool refresh_resources);
    void rebuild_batches(RealizedStageFrame& frame, bool sample_media = true);
    void
    retire_unreferenced_streams(const std::vector<std::shared_ptr<RealizedStageFrame>>& retired);

    SpriteResourceResolver& m_resources;
    SurfaceAllocator m_surfaces;
    std::map<core::PresentationSnapshotRevision, std::shared_ptr<RealizedStageFrame>> m_frames;
    std::map<core::PresentationSnapshotRevision, core::RuntimePresentationSnapshot> m_snapshots;
    std::optional<core::PresentationSnapshotRevision> m_revision;
    std::optional<core::RuntimeClockUpdate> m_clock;
    core::Diagnostics m_diagnostics;
    std::uint64_t m_generation = 0;
    bool m_resources_dirty = false;
};

} // namespace noveltea
