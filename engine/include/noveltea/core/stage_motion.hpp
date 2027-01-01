#pragma once
#ifndef NOVELTEA_CORE_STAGE_MOTION_HPP
#define NOVELTEA_CORE_STAGE_MOTION_HPP

#include "noveltea/core/presentation_operation_contracts.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include <chrono>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>

namespace noveltea::core {

using StageMaterialReadback =
    std::map<StageOccurrenceId, std::map<std::string, compiled::MaterialParameterValue>>;

struct StageMotionNodeSamples {
    // Reuse storage within one mounted snapshot. Finish after all ambient entries and before
    // routing.
    void begin_ambient_sample();
    void finish_ambient_sample();
    StageEvaluationSamples eval = {};
    // The additive part applies to the replaced or authored value, in any arrival order.
    struct OpacitySample {
        std::optional<double> replace = std::nullopt;
        double additive = 0;
        [[nodiscard]] double apply(double base) const noexcept;
    };
    std::map<StageOccurrenceId, OpacitySample> opacity = {};
    std::map<StageOccurrenceId, double> text_reveal = {};
    struct MaterialSample {
        MotionBlend blend;
        std::string parameter;
        MotionValue value;
        // Set for a value that a Composition Input feeds, which names its Material exactly.
        enum class Input {
            None,
            Attachment,
            FlattenedGroup
        } input = Input::None;
    };
    // Replace samples precede additive ones.
    std::map<StageOccurrenceId, std::vector<MaterialSample>> material_parameters = {};
    // CPU-side paint uniforms, after standard facets and motion but before
    // disposable Controller overrides. No GPU readback or synchronization.
    StageMaterialReadback evaluated_material_parameters = {};
    struct ViewportOscillation {
        Vec2 replace_translation{0, 0};
        Vec2 replace_scale{1, 1};
        Vec2 additive_translation{0, 0};
        Vec2 additive_scale{1, 1};
    };
    std::map<StageOccurrenceId, ViewportOscillation> viewport_oscillation = {};
    // Seconds since each deformation started, shared by every output that draws the occurrence.
    std::map<StageOccurrenceId, double> deformation_seconds = {};
    // Resolved undeformed artwork UV (y down) per occurrence for pointer-driven ripples.
    std::map<StageOccurrenceId, Vec2> deformation_pointer_uv = {};
    std::map<StageOccurrenceId, LocalPointerSample> local_pointer = {};
};

struct ResolvedAmbientMotion {
    AmbientMotionEntryId entry;
    MotionTrack track;
    MotionTrackRefKind kind;
};
// Tracks an inline reference on this Node can name: those of the Stage or Composition owning it.
[[nodiscard]] std::span<const MotionTrack> inline_motion_tracks(const MountedStage& stage,
                                                                const MountedStageNode& node);
[[nodiscard]] const MotionTrack*
find_motion_track(const std::map<MotionTrackId, MotionTrack>& records,
                  std::span<const MotionTrack> inline_tracks, const MotionTrackRef& ref);
// Enabled replace tracks that write a channel which an earlier entry of the Stage also writes.
// The later entry wins.
struct AmbientMotionConflict {
    StageNodeKey node;
    AmbientMotionEntryId entry;
    StageNodeKey overridden_node;
    AmbientMotionEntryId overridden_entry;
    auto operator<=>(const AmbientMotionConflict&) const = default;
};
[[nodiscard]] std::vector<AmbientMotionConflict>
ambient_motion_conflicts(const StageSnapshot& snapshot, const MountedStage& stage);
// Enabled tracks: authored entries in list order, then added ones by ID.
[[nodiscard]] Result<std::vector<ResolvedAmbientMotion>, Diagnostics>
resolve_node_ambient_motions(const StageSnapshot& snapshot, const MountedStage& stage,
                             const MountedStageNode& node);
[[nodiscard]] std::map<StageOccurrenceId, std::set<AssetId>>
mounted_motion_clip_assets(const StageSnapshot& snapshot, const MountedStage& stage);

std::optional<StageOccurrenceId> resolve_motion_target_occurrence(const MountedStage& stage,
                                                                  StageOccurrenceId binding_node,
                                                                  MotionTrackRefKind track_kind,
                                                                  const StageNodePath& target);
Result<void, Diagnostics> validate_text_reveal_targets(const MountedStage& stage,
                                                       StageOccurrenceId binding_node,
                                                       MotionTrackRefKind track_kind,
                                                       const MotionTrack& track);
[[nodiscard]] Result<void, Diagnostics>
validate_attachment_motion_targets(const MountedStage& stage, StageOccurrenceId binding_node,
                                   MotionTrackRefKind track_kind, const MotionTrack& track);
// Code and message for a channel whose target Node lacks the attachment it needs.
[[nodiscard]] std::pair<std::string, std::string> attachment_motion_error(MotionProperty property);
// Flattened groups whose blur something may raise while this snapshot is shown. They reserve the
// whole legal radius range.
[[nodiscard]] Result<std::set<StageOccurrenceId>, Diagnostics>
stage_blur_writers(const StageSnapshot& snapshot, const MountedStage& stage);
[[nodiscard]] Result<PreparedMotionTrack, Diagnostics>
prepare_mounted_motion_track(const MountedStage& stage, StageOccurrenceId binding_node,
                             MotionTrackRefKind track_kind, const MotionTrack& track);
// The channel of a Node that this lane animates, or nothing for a lane that no direct change names.
[[nodiscard]] std::optional<StageNodeChannel>
stage_node_channel(const MotionChannel& channel) noexcept;
// Ambient tracks own no channels and never yield.
inline constexpr auto unowned_motion_serial = std::numeric_limits<std::uint64_t>::max();
// Whether a direct write after `serial` took this lane of a finite track over.
[[nodiscard]] bool motion_channel_superseded(const MountedStage& stage, StageOccurrenceId target,
                                             const MotionChannel& channel,
                                             std::uint64_t serial) noexcept;
// Skips the lanes that a direct write after `serial` took over.
void accumulate_motion_track_sample(const MountedStage& stage, StageOccurrenceId binding_node,
                                    MotionTrackRefKind track_kind,
                                    const MotionTrackSampleView& sample, bool as_finite,
                                    StageMotionNodeSamples& out,
                                    std::uint64_t serial = unowned_motion_serial);
// The Motion Track form of an animatable input value, and back.
[[nodiscard]] MotionValue input_motion_value(const CompositionValue& value) noexcept;
[[nodiscard]] CompositionValue input_composition_value(const MotionValue& value) noexcept;
// Evaluate the bindings that depend on animated Composition Inputs. Call it after every track and
// operation is accumulated, and again if more are added.
void resolve_stage_input_motion(const MountedStage& stage, StageMotionNodeSamples& samples);
Result<StageMotionNodeSamples, Diagnostics>
sample_static_stage_motion(const StageSnapshot& snapshot, const MountedStage& stage,
                           double elapsed_ms);

// Session-owned logical epochs are independent of renderer frame realization.
// Reconcile only committed publications; retained occurrences keep their epoch.
struct LogicalStageMotionClock {
    std::chrono::microseconds gameplay_time{0};
    std::chrono::microseconds unscaled_presentation_time{0};
    bool operator==(const LogicalStageMotionClock&) const = default;
};

class LogicalStageMotionTimeline {
public:
    void reconcile(const StageSnapshot* snapshot, const LogicalStageMotionClock& clock);
    [[nodiscard]] bool active() const noexcept { return !m_tracks.empty(); }
    [[nodiscard]] Result<StageEvaluationSamples, Diagnostics>
    sample(const StageSnapshot& snapshot, const LogicalStageMotionClock& clock) const;
    [[nodiscard]] Result<void, Diagnostics> sample_into(const StageSnapshot& snapshot,
                                                        const LogicalStageMotionClock& clock,
                                                        StageMotionNodeSamples& samples) const;

private:
    struct Entry {
        AmbientMotionEntryId id;
        StageMountKey mount;
        MotionTrack track;
        MotionTrackRefKind kind;
        std::chrono::microseconds started_at;
        PreparedMotionTrack prepared;
    };
    std::map<StageOccurrenceId, std::vector<Entry>> m_tracks;
    Diagnostics m_diagnostics;
};

[[nodiscard]] StageNodeAddress stage_motion_address(const MotionOperationTarget& target);
// Select the unique visible mounted Animation at the same semantic address
// used by finite operation delivery. No fallback to Room family data.
[[nodiscard]] const compiled::AnimationVisual*
mounted_motion_visual(const StageSnapshot& stages, const MotionOperationTarget& target);
[[nodiscard]] compiled::AnimationVisual* mounted_motion_visual(StageSnapshot& stages,
                                                               const MotionOperationTarget& target);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_STAGE_MOTION_HPP
