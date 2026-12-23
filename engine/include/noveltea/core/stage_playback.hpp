#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace noveltea {
struct PlaybackIdentity {};
struct StagePlaybackMarker {
    std::string id;
    double time_ms = 0.0;
    bool operator==(const StagePlaybackMarker&) const = default;
};
enum class PlaybackWaitKind : std::uint8_t {
    Completion,
    Loop,
    Position,
    Marker,
};
struct PlaybackWaitSpec {
    PlaybackWaitKind kind = PlaybackWaitKind::Completion;
    double time_ms = 0.0;
    std::string marker = {};
    bool skippable = true;
    bool operator==(const PlaybackWaitSpec&) const = default;
};
enum class PlaybackWaitOutcomeKind : std::uint8_t {
    Completed,
    Skipped,
    Stopped,
    Replaced,
    Cancelled,
    Failed,
};
[[nodiscard]] constexpr std::string_view
playback_wait_outcome_name(PlaybackWaitOutcomeKind kind) noexcept
{
    switch (kind) {
    case PlaybackWaitOutcomeKind::Completed:
        return "completed";
    case PlaybackWaitOutcomeKind::Skipped:
        return "skipped";
    case PlaybackWaitOutcomeKind::Stopped:
        return "stopped";
    case PlaybackWaitOutcomeKind::Replaced:
        return "replaced";
    case PlaybackWaitOutcomeKind::Cancelled:
        return "cancelled";
    case PlaybackWaitOutcomeKind::Failed:
        return "failed";
    }
    return "failed";
}
struct StageMotionPause {};
struct StageMotionResume {};
struct StageMotionRestart {};
struct StageMotionSeekTime {
    double time_ms;
    bool operator==(const StageMotionSeekTime&) const = default;
};
struct StageMotionSeekFrame {
    std::size_t frame_index;
    bool operator==(const StageMotionSeekFrame&) const = default;
};
struct StageMotionSeekMarker {
    std::string marker;
    bool operator==(const StageMotionSeekMarker&) const = default;
};
struct StageMotionPlay {};
struct StageMotionStop {};
struct StageMotionCancelWaits {};
struct StageMotionSpeed {
    double speed;
    bool operator==(const StageMotionSpeed&) const = default;
};
struct StageMotionLoop {
    bool loop;
    bool operator==(const StageMotionLoop&) const = default;
};
struct StageMotionRange {
    std::uint32_t start_ms, end_ms;
    bool operator==(const StageMotionRange&) const = default;
};
using StageMotionControl =
    std::variant<StageMotionPlay, StageMotionStop, StageMotionSpeed, StageMotionLoop,
                 StageMotionRange, StageMotionPause, StageMotionResume, StageMotionRestart,
                 StageMotionSeekTime, StageMotionSeekFrame, StageMotionSeekMarker,
                 StageMotionCancelWaits>;
enum class StageMotionControlError {
    MissingOccurrence,
    Unsupported,
    InvalidPosition,
    FiniteOperationActive
};
struct ControlledStagePlayback {
    double time_ms;
    double speed;
    bool paused;
    bool stopped;
    bool loop;
    std::optional<StageMotionRange> range;
    bool operator==(const ControlledStagePlayback&) const = default;
};

struct StageMotionPosition {
    double time_ms = 0;
    std::size_t frame_index = 0;
    std::size_t frame_count = 0;
    bool paused = false;
    double duration_ms = 0;
    double speed = 1;
    bool loop = false;
    bool stopped = false;
    bool completed = false;
    std::shared_ptr<const PlaybackIdentity> identity = {};
    std::optional<StageMotionRange> range = {};
    std::uint64_t loop_count = 0;
    std::vector<StagePlaybackMarker> markers = {};

    [[nodiscard]] std::optional<double> marker_time(std::string_view name) const noexcept
    {
        for (const auto& m : markers) {
            if (m.id == name)
                return m.time_ms;
        }
        if (name == "start")
            return 0.0;
        if (name == "end")
            return duration_ms;
        return std::nullopt;
    }

    [[nodiscard]] ControlledStagePlayback snapshot() const
    {
        return {time_ms, speed, paused, stopped, loop, range};
    }
};

} // namespace noveltea
