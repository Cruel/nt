#pragma once
#ifndef NOVELTEA_CORE_STAGE_PLAYBACK_HPP
#define NOVELTEA_CORE_STAGE_PLAYBACK_HPP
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
enum class PlaybackEventKind : std::uint8_t {
    Start,
    Pause,
    Resume,
    Marker,
    Loop,
    Complete,
    Stop,
    Fail,
};
[[nodiscard]] constexpr std::string_view playback_event_name(PlaybackEventKind kind) noexcept
{
    switch (kind) {
    case PlaybackEventKind::Start:
        return "start";
    case PlaybackEventKind::Pause:
        return "pause";
    case PlaybackEventKind::Resume:
        return "resume";
    case PlaybackEventKind::Marker:
        return "marker";
    case PlaybackEventKind::Loop:
        return "loop";
    case PlaybackEventKind::Complete:
        return "complete";
    case PlaybackEventKind::Stop:
        return "stop";
    case PlaybackEventKind::Fail:
        return "fail";
    }
    return "fail";
}
[[nodiscard]] constexpr std::optional<PlaybackEventKind>
parse_playback_event_kind(std::string_view name) noexcept
{
    if (name == "start")
        return PlaybackEventKind::Start;
    if (name == "pause")
        return PlaybackEventKind::Pause;
    if (name == "resume")
        return PlaybackEventKind::Resume;
    if (name == "marker")
        return PlaybackEventKind::Marker;
    if (name == "loop")
        return PlaybackEventKind::Loop;
    if (name == "complete")
        return PlaybackEventKind::Complete;
    if (name == "stop")
        return PlaybackEventKind::Stop;
    if (name == "fail")
        return PlaybackEventKind::Fail;
    return std::nullopt;
}
struct PlaybackEventPayload {
    std::uint64_t subscription_id = 0;
    PlaybackEventKind kind = PlaybackEventKind::Start;
    double position_ms = 0.0;
    double duration_ms = 0.0;
    double speed = 1.0;
    bool loop = false;
    std::uint64_t loop_count = 0;
    std::string state;
    std::optional<std::string> marker = std::nullopt;
    std::optional<std::string> error = std::nullopt;
    std::optional<std::size_t> frame = std::nullopt;
    std::optional<std::size_t> frame_count = std::nullopt;
    std::string owner;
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
struct StageMotionPause {
    bool operator==(const StageMotionPause&) const = default;
};
struct StageMotionResume {
    bool operator==(const StageMotionResume&) const = default;
};
struct StageMotionRestart {
    bool operator==(const StageMotionRestart&) const = default;
};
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
struct StageMotionPlay {
    bool operator==(const StageMotionPlay&) const = default;
};
struct StageMotionStop {
    bool operator==(const StageMotionStop&) const = default;
};
struct StageMotionCancelWaits {
    bool operator==(const StageMotionCancelWaits&) const = default;
};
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
struct CinematicVolumeControl {
    double volume = 1.0;
    bool operator==(const CinematicVolumeControl&) const = default;
};
struct CinematicMutedControl {
    bool muted = false;
    bool operator==(const CinematicMutedControl&) const = default;
};
using VideoPlaybackControl =
    std::variant<StageMotionControl, CinematicVolumeControl, CinematicMutedControl>;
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
    double loop_start_ms = 0.0;
    std::optional<double> loop_end_ms = std::nullopt;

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

#endif // NOVELTEA_CORE_STAGE_PLAYBACK_HPP
