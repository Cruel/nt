#pragma once
#include "noveltea/core/motion_track.hpp"
#include "noveltea/core/stage_node_key.hpp"
#include "noveltea/core/prepared_model.hpp"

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
};

using ModelClipPose = std::vector<TransformOverride>;
using ModelClipEvaluator =
    std::function<std::optional<ModelClipPose>(std::span<const std::byte>, std::uint32_t, float)>;

enum class ModelClock {
    Gameplay,
    Ambient
};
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
class ModelPlayback {
public:
    [[nodiscard]] DiagnosticResult<ModelEntryId>
    play(const ModelPlaybackCatalog& catalog, ModelClipRequest request, bool replace = false);
    [[nodiscard]] bool pause(ModelEntryId id, bool paused);
    [[nodiscard]] bool seek(ModelEntryId id, double seconds);
    [[nodiscard]] bool stop(ModelEntryId id);
    [[nodiscard]] bool advance(double gameplay, double ambient);
    void skip();
    [[nodiscard]] bool override_node(const ModelPlaybackCatalog& catalog, std::uint32_t node,
                                     TransformOverride value);
    [[nodiscard]] std::optional<ModelClipPose> sample(const PreparedModel& model,
                                                      const ModelClipEvaluator& evaluate) const;
    [[nodiscard]] std::optional<double> time(ModelEntryId id) const;
    [[nodiscard]] const auto& entries() const { return m_entries; }
    bool operator==(const ModelPlayback&) const = default;

private:
    std::map<std::uint32_t, TransformOverride> m_overrides;
    std::uint64_t m_last_id = 0;
    std::map<ModelEntryId, ModelClipEntry> m_entries;
};
using ModelPlaybackState = std::map<StageNodeKey, ModelPlayback>;
} // namespace noveltea::core
