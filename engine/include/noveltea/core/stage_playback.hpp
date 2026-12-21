#pragma once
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
};

} // namespace noveltea
