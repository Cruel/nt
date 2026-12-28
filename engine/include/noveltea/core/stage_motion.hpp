#pragma once
#ifndef NOVELTEA_CORE_STAGE_MOTION_HPP
#define NOVELTEA_CORE_STAGE_MOTION_HPP

#include "noveltea/core/presentation_operation_contracts.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include <chrono>

namespace noveltea::core {

using StageMaterialReadback =
    std::map<StageOccurrenceId, std::map<std::string, compiled::MaterialParameterValue>>;

struct StageMotionNodeSamples {
    StageEvaluationSamples eval = {};
    std::map<StageOccurrenceId, std::pair<MotionBlend, double>> opacity = {};
    std::map<StageOccurrenceId, double> text_reveal = {};
    struct MaterialSample {
        MotionBlend blend;
        std::string parameter;
        MotionValue value;
    };
    std::map<StageOccurrenceId, std::vector<MaterialSample>> material_parameters = {};
    // CPU-side paint uniforms, after standard facets and motion but before
    // disposable Controller overrides. No GPU readback or synchronization.
    StageMaterialReadback evaluated_material_parameters = {};
    struct ViewportOscillation {
        Vec2 translation{0, 0};
        Vec2 scale{1, 1};
    };
    std::map<StageOccurrenceId, ViewportOscillation> viewport_oscillation = {};
    // Seconds since each deformation started, shared by every output that draws the occurrence.
    std::map<StageOccurrenceId, double> deformation_seconds = {};
    // Resolved undeformed artwork UV (y down) per occurrence for pointer-driven ripples.
    std::map<StageOccurrenceId, Vec2> deformation_pointer_uv = {};
    std::map<StageOccurrenceId, LocalPointerSample> local_pointer = {};
};

[[nodiscard]] Result<std::optional<std::pair<MotionTrack, MotionTrackRefKind>>, Diagnostics>
resolve_node_ambient_motion(const StageSnapshot& snapshot, const MountedStage& stage,
                            const MountedStageNode& node);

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
void accumulate_motion_track_sample(const MountedStage& stage, StageOccurrenceId binding_node,
                                    MotionTrackRefKind track_kind,
                                    const MotionTrackSampleView& sample, bool as_finite,
                                    StageMotionNodeSamples& out);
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

private:
    struct Entry {
        StageMountKey mount;
        MotionTrack track;
        MotionTrackRefKind kind;
        std::chrono::microseconds started_at;
        PreparedMotionTrack prepared;
    };
    std::map<StageOccurrenceId, Entry> m_tracks;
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
