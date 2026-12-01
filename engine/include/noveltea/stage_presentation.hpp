#pragma once

#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/runtime_clock.hpp"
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
};

struct RealizedCanvasOutput {
    core::CanvasStageOutputFrame geometry;
    QuadBatch batch;
};

struct RealizedStageFrame {
    std::shared_ptr<const core::StageSnapshot> snapshot;
    Size viewport;
    std::vector<RealizedCanvasOutput> outputs;
    std::map<StageSpriteKey, StageSpriteResource> sprites;
    std::map<core::AssetId, PreparedSpriteVisual> alpha_masks;
};

// The Canvas Feature Modules produce an immutable structural candidate and
// a resource-owning realized frame. No candidate output is visible or input
// eligible until all outputs have prepared and the publication is admitted.
class StagePresentationBackend {
public:
    explicit StagePresentationBackend(SpriteResourceResolver& resources) : m_resources(resources) {}

    using Admission = std::function<core::Result<void, core::Diagnostics>()>;
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    reconcile(std::shared_ptr<const core::StageSnapshot> snapshot,
              core::PresentationSnapshotRevision revision, Size viewport,
              const Admission& admit = {});
    void invalidate_resources() noexcept { m_resources_dirty = true; }
    [[nodiscard]] core::Result<bool, core::Diagnostics> resize(Size viewport);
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

    // Screen UI admission is decided before selecting the topmost admitting
    // output. A miss in that output never falls through to a lower camera.
    [[nodiscard]] std::optional<core::SpatialHitResult>
    pick(Vec2 logical_position, core::LayoutInputMode screen_ui = core::LayoutInputMode::Normal,
         bool screen_consumed = false) const;

private:
    [[nodiscard]] core::Result<std::shared_ptr<RealizedStageFrame>, core::Diagnostics>
    prepare(std::shared_ptr<const core::StageSnapshot> snapshot, Size viewport,
            const RealizedStageFrame* previous, bool refresh_resources);
    void rebuild_batches(RealizedStageFrame& frame);
    void
    retire_unreferenced_streams(const std::vector<std::shared_ptr<RealizedStageFrame>>& retired);

    SpriteResourceResolver& m_resources;
    std::map<core::PresentationSnapshotRevision, std::shared_ptr<RealizedStageFrame>> m_frames;
    std::optional<core::PresentationSnapshotRevision> m_revision;
    std::optional<core::RuntimeClockUpdate> m_clock;
    core::Diagnostics m_diagnostics;
    std::uint64_t m_generation = 0;
    bool m_resources_dirty = false;
};

} // namespace noveltea
