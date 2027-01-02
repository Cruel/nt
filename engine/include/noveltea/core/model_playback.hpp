#pragma once
#ifndef NOVELTEA_CORE_MODEL_PLAYBACK_HPP
#define NOVELTEA_CORE_MODEL_PLAYBACK_HPP
#include "noveltea/core/model_humanoid_intent.hpp"
#include "noveltea/core/motion_loop.hpp"
#include "noveltea/core/spatial_math.hpp"
#include "noveltea/core/stage_node_key.hpp"
#include "noveltea/core/prepared_model.hpp"
#include "noveltea/core/transition_easing.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <variant>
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

[[nodiscard]] bool valid_model_morph_track(const ModelMorphTrack& track);
// The track must have passed valid_model_morph_track at its admission boundary.
[[nodiscard]] std::optional<float> sample_model_morph_track(const ModelMorphTrack& track,
                                                            float time);

enum class ModelLayerMode : std::uint8_t {
    Override,
    Additive
};
struct ModelLayerSettings {
    ModelLayerMode mode = ModelLayerMode::Override;
    double weight = 1.0;
    std::set<std::uint32_t> mask = {};
    bool operator==(const ModelLayerSettings&) const = default;
};
inline constexpr std::uint8_t model_layer_count = 8;
// Preview-only fade requests, keyed by resolved layer and clip. Never saved.
using ModelPreviewFadePolicy = std::map<std::pair<std::uint8_t, std::uint32_t>, std::uint32_t>;

struct ModelClipDefinition {
    double duration;
    std::set<ModelChannel> channels;
    std::set<ModelMorphChannel> morph_channels = {};
    std::set<std::string> expression_channels = {};
    bool look_at = false;
    [[nodiscard]] bool empty() const noexcept
    {
        return channels.empty() && morph_channels.empty() && expression_channels.empty() &&
               !look_at;
    }
    bool operator==(const ModelClipDefinition&) const = default;
};

struct ModelPlaybackCatalog {
    std::vector<ModelClipDefinition> clips;
    std::set<std::uint32_t> excluded;
    std::vector<bool> writable;
    // Parent indices within the selected occurrence (promoted roots have none).
    std::optional<std::vector<std::optional<std::uint32_t>>> parents = std::nullopt;
    // Derived from explicit tracked regions and sockets, not authored or saved independently.
    std::set<std::uint32_t> gameplay_tracked_ancestors = {};
    std::set<ModelMorphChannel> morph_channels = {};
    std::map<std::string, std::set<ModelMorphChannel>> morph_keys = {};
    // Non-reconstructible pose ancestry cannot drive gameplay Input Regions.
    std::set<std::uint32_t> blocked_tracking_nodes = {};
    // External definitions are resolved against this occurrence, never against
    // the embedded clip index space of the Model.
    std::map<AssetId, std::vector<ModelClipDefinition>> external_clips = {};
    std::map<AssetId, std::map<std::string, std::uint32_t>> external_clip_keys = {};
    // Declared dynamic dependencies, distinct from availability in the catalog.
    // These are package roots only; mounted readiness uses actual playback.
    std::set<AssetId> external_clip_dependencies = {};
    // Presence identifies an admitted VRM humanoid, including rigs with no expressions.
    std::optional<std::set<std::string>> vrm_expression_keys = std::nullopt;
    // Model Nodes that child Stage Nodes follow through a Model Socket.
    std::set<std::uint32_t> socket_nodes = {};
    bool operator==(const ModelPlaybackCatalog&) const = default;
};

[[nodiscard]] std::optional<std::set<std::uint32_t>>
model_tracking_ancestry(const ModelPlaybackCatalog& catalog, std::uint32_t node);
[[nodiscard]] std::set<std::uint32_t> model_spring_tracking_nodes(const PreparedModel& model);

using ModelClipPose = std::vector<TransformOverride>;
using ModelClipEvaluator =
    std::function<std::optional<ModelClipPose>(std::span<const std::byte>, std::uint32_t, float)>;
using ModelAnimationLibraries = std::map<AssetId, std::shared_ptr<const PreparedModel>>;

// Sparse pose channels before hierarchy evaluation. Semantic Character
// composition can interleave clip layers and explicit channel overrides.
struct ModelComposedChannels {
    ModelClipPose trs;
    ModelMorphPose morphs;
};
struct ModelHumanoidChannels {
    std::map<std::string, float, std::less<>> expressions = {};
    std::optional<Quaternion> look_at = std::nullopt;
    bool operator==(const ModelHumanoidChannels&) const = default;
};
struct ModelPoseLayerStep {
    std::uint8_t layer;
};
struct ModelPoseOverrideStep {
    std::map<std::uint32_t, ModelNodeOverride> nodes;
    ModelMorphPose morphs;
    // Opacity over the lower layers; a missing channel replaces them.
    ModelMorphPose morph_blends = {};
    bool operator==(const ModelPoseOverrideStep&) const = default;
};
using ModelPoseCompositionStep = std::variant<ModelPoseLayerStep, ModelPoseOverrideStep>;

// Borrowed only during a command/evaluation. Prepared-model binary ownership
// stays outside the domain. A semantic compositor may provide the exact
// displayed prefix through the interrupted layer, including its lower overrides.
struct ModelPlaybackSampleSource {
    const PreparedModel& model;
    const ModelClipEvaluator& evaluator;
    std::span<const std::vector<ModelMorphTrack>> morph_tracks = {};
    ModelMorphPose morph_defaults = {};
    std::function<std::optional<ModelComposedChannels>(std::uint8_t)> capture_layer = {};
    ModelAnimationLibraries libraries = {};
};

struct ModelClipRequest {
    std::uint32_t clip;
    MotionTrackLoop loop = MotionTrackLoop::Once;
    ModelClock clock = ModelClock::Gameplay;
    double rate = 1;
    bool paused = false;
    std::uint8_t layer = 0;
    // Submission-only settings; the active layer owns the durable policy.
    std::optional<ModelLayerSettings> layer_settings = std::nullopt;
    std::optional<AssetId> clip_asset = std::nullopt;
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

struct ModelLayerCrossfade {
    std::uint8_t layer = 0;
    ModelClock clock = ModelClock::Gameplay;
    double duration = 0;
    double elapsed = 0;
    compiled::TransitionEasing easing = compiled::TransitionEasing::Linear;
    [[nodiscard]] float progress() const noexcept
    {
        return static_cast<float>(compiled::ease_transition(easing, elapsed / duration));
    }
    ModelLayerSettings outgoing_settings;
    std::vector<ModelClipEntry> outgoing;
    std::set<ModelChannel> channels;
    std::set<ModelMorphChannel> morph_channels;
    // Interruption captures the already blended layer result, not another
    // transition or an evaluator/resource pointer.
    std::optional<ModelClipPose> snapshot;
    std::optional<ModelMorphPose> morph_snapshot;
    std::set<std::string> expression_channels = {};
    bool look_at = false;
    std::optional<ModelHumanoidChannels> humanoid_snapshot = std::nullopt;
    bool operator==(const ModelLayerCrossfade&) const = default;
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
    std::map<std::uint8_t, ModelLayerSettings> layers = {};
    std::map<std::string, double> morph_weights = {};
    std::map<std::uint32_t, bool> node_visibility = {};
    std::map<std::string, double> expression_weights = {};
    std::optional<ModelAuthoritativeGaze> gaze = std::nullopt;
    std::optional<ModelGazeSettings> gaze_settings = std::nullopt;
    std::vector<ModelIkChain> ik = {};
    [[nodiscard]] bool empty() const noexcept
    {
        return last_id == 0 && entries.empty() && overrides.empty() && layers.empty() &&
               morph_weights.empty() && node_visibility.empty() && expression_weights.empty() &&
               !gaze && !gaze_settings && ik.empty();
    }
    bool operator==(const SavedModelPlayback&) const = default;
};

class ModelPlayback {
public:
    [[nodiscard]] DiagnosticResult<ModelEntryId>
    play(const ModelPlaybackCatalog& catalog, ModelClipRequest request, bool replace = false,
         std::uint32_t fade_ms = 0, const ModelPlaybackSampleSource* source = nullptr);
    [[nodiscard]] bool set_layer(const ModelPlaybackCatalog& catalog, std::uint8_t layer,
                                 ModelLayerSettings settings);
    [[nodiscard]] bool set_morph_weight(const ModelPlaybackCatalog& catalog, std::string target,
                                        std::optional<double> weight);
    [[nodiscard]] bool set_node_visibility(const ModelPlaybackCatalog& catalog, std::uint32_t node,
                                           std::optional<bool> visible);
    [[nodiscard]] bool set_expression_weight(std::string expression, std::optional<double> weight);
    // A null intent clears only the authoritative target. Pointer gaze has its
    // own lifetime and must never overwrite the authoritative desired state.
    [[nodiscard]] bool set_gaze(std::optional<ModelGazeIntent> intent);
    void clear_pointer_gaze() noexcept { m_pointer_gaze.reset(); }
    [[nodiscard]] bool set_ik(std::vector<ModelIkIntent> intents);
    void snap_humanoid_disposable() noexcept;
    [[nodiscard]] bool pause(ModelEntryId id, bool paused);
    [[nodiscard]] bool seek(ModelEntryId id, double seconds);
    // Sets the phase like seek, but keeps a running crossfade into the entry.
    [[nodiscard]] bool resume_at(ModelEntryId id, double seconds);
    [[nodiscard]] bool stop(ModelEntryId id);
    // Remove the durable writer immediately while fading its visual contribution.
    [[nodiscard]] bool fade_out(ModelEntryId id, std::uint32_t fade_ms,
                                const ModelPlaybackSampleSource* source = nullptr);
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
    sample_clips(const PreparedModel& model, const ModelClipEvaluator& evaluate,
                 bool visual = false, const ModelAnimationLibraries& libraries = {}) const;
    // A semantic Character compositor can interleave overrides between layer evaluations.
    [[nodiscard]] std::optional<ModelClipPose>
    compose_clip_layer(const PreparedModel& model, const ModelClipEvaluator& evaluate,
                       std::uint8_t layer, ModelClipPose lower, bool visual = false,
                       const ModelAnimationLibraries& libraries = {}) const;
    // The Prepared Model decoder supplies admitted tracks and rest/default weights.
    [[nodiscard]] std::optional<ModelMorphPose>
    compose_morph_layer(const PreparedModel& model,
                        std::span<const std::vector<ModelMorphTrack>> tracks,
                        const ModelMorphPose& defaults, std::uint8_t layer, ModelMorphPose lower,
                        bool visual = false) const;
    [[nodiscard]] std::optional<ModelMorphPose>
    sample_morphs(const PreparedModel& model, std::span<const std::vector<ModelMorphTrack>> tracks,
                  const ModelMorphPose& defaults, bool visual = false) const;
    [[nodiscard]] std::optional<ModelHumanoidChannels>
    sample_humanoid(const PreparedModel& model, const ModelAnimationLibraries& libraries,
                    bool visual = false, std::uint8_t last_layer = model_layer_count - 1,
                    ModelHumanoidChannels lower = {}) const;
    // Apply durable logical weights after clip layers, resolving every node target.
    [[nodiscard]] std::optional<ModelMorphPose>
    compose_morph_overrides(const ModelPlaybackCatalog& catalog, ModelMorphPose lower) const;
    [[nodiscard]] std::optional<ModelComposedChannels>
    compose_steps(const ModelPlaybackSampleSource& source,
                  std::span<const ModelPoseCompositionStep> steps, bool visual = false) const;
    // The same result as `compose_steps(...)->morphs` without evaluating any skeleton clip.
    [[nodiscard]] std::optional<ModelMorphPose>
    compose_morph_steps(const ModelPlaybackSampleSource& source,
                        std::span<const ModelPoseCompositionStep> steps, bool visual = false) const;
    [[nodiscard]] std::optional<double> time(ModelEntryId id) const;
    [[nodiscard]] std::optional<ModelEntryId>
    find_clip(std::uint32_t clip, std::uint8_t layer = 0,
              const std::optional<AssetId>& asset = std::nullopt) const noexcept;
    [[nodiscard]] const auto& entries() const { return m_entries; }
    [[nodiscard]] const auto& overrides() const { return m_overrides; }
    [[nodiscard]] const auto& layers() const { return m_layers; }
    [[nodiscard]] const auto& morph_weights() const { return m_morph_weights; }
    [[nodiscard]] const auto& node_visibility() const { return m_node_visibility; }
    [[nodiscard]] const auto& expression_weights() const { return m_expression_weights; }
    [[nodiscard]] const auto& gaze() const { return m_gaze; }
    [[nodiscard]] const auto& gaze_settings() const { return m_gaze_settings; }
    [[nodiscard]] const auto& pointer_gaze() const { return m_pointer_gaze; }
    [[nodiscard]] const auto& gaze_smooth_ms() const { return m_gaze_smooth_ms; }
    [[nodiscard]] const auto& ik() const { return m_ik; }
    [[nodiscard]] const auto& crossfades() const { return m_crossfades; }
    // Curves the fade of `id`. A clip that replaced nothing fades in over the layers below it.
    void ease_fade(ModelEntryId id, std::uint32_t fade_ms, compiled::TransitionEasing easing);
    void snap_crossfades() noexcept { m_crossfades.clear(); }
    [[nodiscard]] std::uint64_t last_id() const noexcept { return m_last_id; }
    [[nodiscard]] bool empty() const noexcept
    {
        return m_entries.empty() && m_overrides.empty() && m_layers.empty() &&
               m_morph_weights.empty() && m_node_visibility.empty() &&
               m_expression_weights.empty() && !m_gaze && !m_gaze_settings && !m_pointer_gaze &&
               m_ik.empty();
    }
    [[nodiscard]] SavedModelPlayback save_snapshot() const;
    [[nodiscard]] static DiagnosticResult<ModelPlayback> restore(const SavedModelPlayback& saved);
    // Fails closed when the mounted Model's clips, exclusions or locks changed since capture.
    [[nodiscard]] DiagnosticResult<void> validate(const ModelPlaybackCatalog& catalog) const;
    bool operator==(const ModelPlayback&) const = default;

private:
    [[nodiscard]] bool capture_fade(ModelLayerCrossfade& fade,
                                    const ModelPlaybackSampleSource& source) const;
    std::map<std::uint32_t, ModelNodeOverride> m_overrides;
    std::uint64_t m_last_id = 0;
    std::map<ModelEntryId, ModelClipEntry> m_entries;
    std::map<std::uint8_t, ModelLayerSettings> m_layers;
    std::map<std::string, double> m_morph_weights;
    std::map<std::uint32_t, bool> m_node_visibility;
    std::map<std::string, double> m_expression_weights;
    std::optional<ModelAuthoritativeGaze> m_gaze;
    std::optional<ModelGazeSettings> m_gaze_settings;
    std::vector<ModelIkIntent> m_ik;
    std::optional<ModelGazeIntent> m_pointer_gaze;
    std::optional<std::uint32_t> m_gaze_smooth_ms;
    // Disposable, intentionally absent from SavedModelPlayback.
    std::map<ModelEntryId, ModelLayerCrossfade> m_crossfades;
};
using ModelPlaybackState = std::map<StageNodeKey, ModelPlayback>;
} // namespace noveltea::core

#endif // NOVELTEA_CORE_MODEL_PLAYBACK_HPP
