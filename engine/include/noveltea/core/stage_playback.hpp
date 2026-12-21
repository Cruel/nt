#pragma once
#include <optional>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <variant>

namespace noveltea {
struct PlaybackIdentity {};
struct StageMotionPause {};
struct StageMotionResume {};
struct StageMotionRestart {};
struct StageMotionSeekTime {
    double time_ms;
};
struct StageMotionSeekFrame {
    std::size_t frame_index;
};
struct StageMotionPlay {};
struct StageMotionStop {};
struct StageMotionSpeed {
    double speed;
};
struct StageMotionLoop {
    bool loop;
};
struct StageMotionRange {
    std::uint32_t start_ms, end_ms;
    bool operator==(const StageMotionRange&) const = default;
};
using StageMotionControl =
    std::variant<StageMotionPlay, StageMotionStop, StageMotionSpeed, StageMotionLoop,
                 StageMotionRange, StageMotionPause, StageMotionResume, StageMotionRestart,
                 StageMotionSeekTime, StageMotionSeekFrame>;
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

    [[nodiscard]] ControlledStagePlayback snapshot() const
    {
        return {time_ms, speed, paused, stopped, loop, range};
    }
};

} // namespace noveltea
