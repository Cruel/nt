#pragma once
#ifndef NOVELTEA_CORE_STAGE_ACOUSTICS_HPP
#define NOVELTEA_CORE_STAGE_ACOUSTICS_HPP

#include "noveltea/core/acoustic_evaluator.hpp"
#include "noveltea/core/audio_spatial_source.hpp"
#include "noveltea/core/presentation_contracts.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/stage_playback.hpp"

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace noveltea::core {

// Final lens of one viewport output, after every live effect.
struct StageAcousticView {
    StageOccurrenceId camera;
    CameraProjection projection;
    Mat4 camera_world = identity_matrix;
    Rect viewport;
};

struct StageAcousticLevels {
    StageAudioLevels logical; // Stops before Reactive Drivers.
    StageAudioLevels final;
};

struct StageAcousticMount {
    StageMountKey key;
    // Parallel to MountedStage::nodes. `logical` stops before Reactive Drivers.
    std::vector<Transform> logical = {};
    std::vector<Transform> final = {};
    std::map<StageOccurrenceId, StageAcousticLevels> levels = {}; // One per Audio Source.
    std::optional<StageAcousticView> view =
        std::nullopt; // First visible viewport in authored order.
    std::optional<AcousticListener> listener = std::nullopt;
    // The Stage names a listener that has no usable pose. The mount stays silent.
    bool listener_unavailable = false;
    // Parallel to MountedStage::nodes when any node is suppressed (e.g. unresolved Model Socket).
    // Empty when nothing is suppressed.
    std::vector<bool> suppressed = {};
};

// Transport of one audible direct Stage video at one presentation sample. Positions are in the
// trimmed placement, as the Stage Playback Instance counts them.
struct StageVideoCursor {
    double anchor_ms = 0;
    std::chrono::microseconds elapsed{0}; // Since the anchor, on the clock of the Visual.
    std::chrono::microseconds anchored_at{0};
    double speed = 1;
    bool loop = true;
    bool paused = false;
    std::optional<StageMotionRange> range = std::nullopt;
    // Seeks and other controls move the anchor. A running clock does not.
    [[nodiscard]] bool same_anchor(const StageVideoCursor& other) const noexcept
    {
        return anchor_ms == other.anchor_ms && anchored_at == other.anchored_at;
    }
};

// A whole-Stage transition at one presentation sample.
struct StageAcousticTransition {
    PresentationOperationRef operation;
    // Fade through color. Dissolve and Material overlap both sides at equal power.
    bool through_silence = false;
    float progress = 0; // Eased, as the picture uses it.
};

// Poses of every mounted Stage at one presentation sample. Disposable: nothing here may reach
// picking, saves, Replay or Flow.
struct StageAcousticFrame {
    std::shared_ptr<const StageSnapshot> snapshot;
    Size reference_size{1920, 1080};
    // Only the transform, lens and Audio Source channels, so a newer snapshot can be posed without
    // advancing any clock.
    StageEvaluationSamples inputs;
    std::vector<StageAcousticMount> mounts;
    // One per mounted audible video, drawn or not. During a transition also the outgoing ones.
    std::map<StageOccurrenceId, StageVideoCursor> videos = {};
    std::optional<StageAcousticTransition> transition = std::nullopt;
};

[[nodiscard]] StageEvaluationSamples stage_acoustic_inputs(const StageEvaluationSamples& samples);

// The output whose Camera listens by default. Surface outputs never qualify.
[[nodiscard]] const StageOutputSnapshot* default_listening_output(const StageSnapshot& snapshot,
                                                                  const StageMountKey& mount);

// Resolves the listener once the mount's poses and view are final.
void elect_stage_listener(const MountedStage& stage, Size reference_size,
                          StageAcousticMount& mount);

// Poses `snapshot` from the live sample. Occurrences whose committed pose is unchanged keep their
// live pose exactly. Changed or new ones use the committed pose with the last driver offset.
[[nodiscard]] StageAcousticFrame
refresh_stage_acoustics(const StageAcousticFrame& live,
                        std::shared_ptr<const StageSnapshot> snapshot);

// A bound source on one mounted occurrence.
enum class AcousticSourcePoint : std::uint8_t {
    Placement,
    Pivot,
    BoundsCenter
};

struct StageAcousticTarget {
    StageMountKey mount;
    std::optional<RoomVisitInstanceId> mount_reset;
    StageOccurrenceId node;
    AcousticPose pose;
    std::optional<AcousticCanvasPlacement> canvas;
    AcousticSourcePoint point = AcousticSourcePoint::Placement;
};

// `room` is the current Room, the only one whose Anchors are available.
[[nodiscard]] std::optional<StageAcousticTarget>
resolve_stage_acoustic_target(const StageAcousticFrame& frame, const std::optional<RoomId>& room,
                              const AudioSpatialOrigin& origin);

// The pivot of one exact occurrence, which may be a transient Node.
[[nodiscard]] std::optional<StageAcousticTarget>
resolve_stage_acoustic_occurrence(const StageAcousticFrame& frame, StageOccurrenceId node);

// The mount this target was resolved on, or null once that mount has ended. A later mount can
// reuse its key, so callers must stop looking after the first null.
[[nodiscard]] const StageAcousticMount* find_acoustic_mount(const StageAcousticFrame& frame,
                                                            const StageAcousticTarget& target);
// Moves the target to its occurrence's current pose. False once the occurrence has ended.
[[nodiscard]] bool track_stage_acoustic_target(const StageAcousticFrame& frame,
                                               StageAcousticTarget& target);

} // namespace noveltea::core

#endif // NOVELTEA_CORE_STAGE_ACOUSTICS_HPP
