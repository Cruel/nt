#pragma once
#include "noveltea/core/motion_loop.hpp"
#include "noveltea/core/spatial_math.hpp"
#include "noveltea/core/stage_node_key.hpp"
#include "noveltea/core/prepared_model.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <vector>

namespace noveltea::core {

enum class ModelProperty {
    Translation,
    Rotation,
    Scale
};
struct ModelChannel {
    std::uint32_t node;
    ModelProperty property;
    auto operator<=>(const ModelChannel&) const = default;
};

struct ModelClipDefinition {
    double duration;
    std::set<ModelChannel> channels;
    bool operator==(const ModelClipDefinition&) const = default;
};

struct ModelPlaybackCatalog {
    std::vector<ModelClipDefinition> clips;
    std::set<std::uint32_t> excluded;
    std::vector<bool> writable;
    // Parent indices within the selected occurrence (promoted roots have none).
    std::optional<std::vector<std::optional<std::uint32_t>>> parents = std::nullopt;
    // Derived from explicit tracked regions, not authored or saved independently.
    std::set<std::uint32_t> gameplay_tracked_ancestors = {};
    bool operator==(const ModelPlaybackCatalog&) const = default;
};

[[nodiscard]] std::optional<std::set<std::uint32_t>>
model_tracking_ancestry(const ModelPlaybackCatalog& catalog, std::uint32_t node);

using ModelClipPose = std::vector<TransformOverride>;
using ModelClipEvaluator =
    std::function<std::optional<ModelClipPose>(std::span<const std::byte>, std::uint32_t, float)>;

struct ModelClipRequest {
    std::uint32_t clip;
    MotionTrackLoop loop = MotionTrackLoop::Once;
    ModelClock clock = ModelClock::Gameplay;
    double rate = 1;
    bool paused = false;
    bool operator==(const ModelClipRequest&) const = default;
};

using ModelEntryId = SessionSequence<struct ModelEntryTag>;
struct ModelClipEntry {
    ModelClipRequest request;
    // A ping-pong phase retains its return leg across reconstruction.
    double elapsed = 0;
    ModelClipDefinition definition;
    bool operator==(const ModelClipEntry&) const = default;
};

// Saved entries carry the resolved clip definition so a save is self-contained. The
// definition is revalidated against the mounted Model's catalog before publication.
struct SavedModelClipEntry {
    ModelEntryId id;
    ModelClipRequest request;
    double elapsed = 0;
    ModelClipDefinition definition;
    bool operator==(const SavedModelClipEntry&) const = default;
};

struct SavedModelPlayback {
    std::uint64_t last_id = 0;
    std::vector<SavedModelClipEntry> entries;
    std::map<std::uint32_t, ModelNodeOverride> overrides;
    bool operator==(const SavedModelPlayback&) const = default;
};

class ModelPlayback {
public:
    [[nodiscard]] DiagnosticResult<ModelEntryId>
    play(const ModelPlaybackCatalog& catalog, ModelClipRequest request, bool replace = false);
    [[nodiscard]] bool pause(ModelEntryId id, bool paused);
    [[nodiscard]] bool seek(ModelEntryId id, double seconds);
    [[nodiscard]] bool stop(ModelEntryId id);
    bool clear_clips() noexcept;
    [[nodiscard]] bool advance(double gameplay, double ambient);
    bool skip();
    [[nodiscard]] bool override_node(const ModelPlaybackCatalog& catalog, std::uint32_t node,
                                     TransformOverride value, bool additive = false);
    // A terminal Motion Track writes only its own channels, retaining unrelated
    // desired channels and their replace/additive semantics.
    [[nodiscard]] bool commit_node_motion(const ModelPlaybackCatalog& catalog, std::uint32_t node,
                                          const TransformOverride& sample, bool additive);
    [[nodiscard]] std::optional<ModelClipPose>
    sample_clips(const PreparedModel& model, const ModelClipEvaluator& evaluate) const;
    [[nodiscard]] std::optional<double> time(ModelEntryId id) const;
    [[nodiscard]] std::optional<ModelEntryId> find_clip(std::uint32_t clip) const noexcept;
    [[nodiscard]] const auto& entries() const { return m_entries; }
    [[nodiscard]] const auto& overrides() const { return m_overrides; }
    [[nodiscard]] std::uint64_t last_id() const noexcept { return m_last_id; }
    [[nodiscard]] bool empty() const noexcept { return m_entries.empty() && m_overrides.empty(); }
    [[nodiscard]] SavedModelPlayback save_snapshot() const;
    [[nodiscard]] static DiagnosticResult<ModelPlayback> restore(const SavedModelPlayback& saved);
    // Fails closed when the mounted Model's clips, exclusions or locks changed since capture.
    [[nodiscard]] DiagnosticResult<void> validate(const ModelPlaybackCatalog& catalog) const;
    bool operator==(const ModelPlayback&) const = default;

private:
    std::map<std::uint32_t, ModelNodeOverride> m_overrides;
    std::uint64_t m_last_id = 0;
    std::map<ModelEntryId, ModelClipEntry> m_entries;
};
using ModelPlaybackState = std::map<StageNodeKey, ModelPlayback>;
} // namespace noveltea::core
