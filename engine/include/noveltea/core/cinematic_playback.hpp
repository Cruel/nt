#pragma once
#ifndef NOVELTEA_CORE_CINEMATIC_PLAYBACK_HPP
#define NOVELTEA_CORE_CINEMATIC_PLAYBACK_HPP

#include "noveltea/core/stage_playback.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::core {

enum class CinematicFitMode : std::uint8_t {
    Fit,
    Fill,
    Stretch,
};

enum class CinematicSkipPolicy : std::uint8_t {
    Always,
    AfterViewed,
    Never,
};

struct CinematicNormalizedRect {
    float x = 0.0f;
    float y = 0.0f;
    float width = 1.0f;
    float height = 1.0f;
    bool operator==(const CinematicNormalizedRect&) const = default;
};

struct CinematicRgbaColor {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
    bool operator==(const CinematicRgbaColor&) const = default;
};

struct CinematicPresentationOptions {
    CinematicFitMode fit = CinematicFitMode::Fit;
    // nullopt means full reference viewport {0, 0, 1, 1}.
    std::optional<CinematicNormalizedRect> target_rect = std::nullopt;
    // nullopt means transparent over existing Stage content.
    std::optional<CinematicRgbaColor> background = CinematicRgbaColor{0.0f, 0.0f, 0.0f, 1.0f};
    CinematicSkipPolicy skip_policy = CinematicSkipPolicy::Always;
    // When false, excludes player-initiated cinematic controls (skip, pause, mute, subtitle
    // toggles) while keeping global shell/escape pause and authoritative runtime control intact.
    bool allow_player_controls = true;
    // Higher values draw in front. Equal values stack in start order, latest in front.
    std::int32_t order = 0;
    bool operator==(const CinematicPresentationOptions&) const = default;
};

struct CinematicQuadGeometry {
    // Destination rectangle in reference canvas pixels [x, y, width, height].
    CinematicNormalizedRect rect;
    // Source UV sub-rectangle in [0, 1]^2.
    CinematicNormalizedRect uv;
    bool operator==(const CinematicQuadGeometry&) const = default;
};

[[nodiscard]] bool valid_cinematic_target_rect(const CinematicNormalizedRect& rect) noexcept;
[[nodiscard]] std::optional<CinematicRgbaColor>
parse_cinematic_color(std::string_view text) noexcept;
[[nodiscard]] bool cinematic_skip_permitted(CinematicSkipPolicy policy, bool allow_player_controls,
                                            bool previously_viewed) noexcept;
[[nodiscard]] CinematicQuadGeometry compute_cinematic_quad(
    float canvas_width, float canvas_height, std::uint16_t video_width, std::uint16_t video_height,
    CinematicFitMode fit,
    const std::optional<CinematicNormalizedRect>& target_rect = std::nullopt) noexcept;

enum class CinematicMasterClock : std::uint8_t {
    Gameplay,
    Audio,
};

struct CinematicMarker {
    std::string name;
    std::uint64_t time_ms = 0;
    bool operator==(const CinematicMarker&) const = default;
};

// Logical playback restored by Save, Load and Rollback. The transport time is relative to the
// active range. Picture, audio and subtitle cues are derived from it in the current locale.
struct CinematicPlaybackState {
    ControlledStagePlayback transport{0.0, 1.0, false, false, false, std::nullopt};
    std::uint64_t loop_count = 0;
    bool operator==(const CinematicPlaybackState&) const = default;
};

[[nodiscard]] bool valid_cinematic_playback_state(const CinematicPlaybackState& state) noexcept;

struct CinematicPlaybackConfig {
    std::uint64_t duration_ms = 0;
    std::optional<std::uint64_t> audio_duration_ms = std::nullopt;
    bool has_audio = false;
    double speed = 1.0;
    bool muted = false;
    std::vector<CinematicMarker> markers;
};

struct CinematicAudioObservation {
    bool active = false;
    std::optional<double> position_ms = std::nullopt;
    bool seek_pending = false;
    bool output_suspended = false;
};

struct CinematicSyncDirective {
    double position_ms = 0.0;
    CinematicMasterClock master_clock = CinematicMasterClock::Gameplay;
    bool audio_should_pause = false;
    bool audio_should_mute = false;
    bool stop_audio = false;
    std::optional<std::uint64_t> seek_audio_ms = std::nullopt;
    bool autoplay_blocked = false;
    bool completed = false;
    std::vector<std::size_t> crossed_markers;
};

// Synchronized cinematic A/V timeline controller.
//
// Sync contract:
// - Audio clock is master while audio is present, unmuted, at 1.0x speed, active,
//   unpaused, and audio output is running.
// - Gameplay clock is fallback when the source is silent, muted, outside 1.0x
//   speed, or after an audio stream finishes earlier than the picture timeline.
// - Outside 1.0x speed, cinematic audio is muted and paused to avoid pitch
//   distortion; returning to 1.0x seeks audio to the live visual playhead and
//   resumes audio-master tracking without jumping the playhead.
// - Drift within kDriftDeadbandMs (15 ms) is absorbed monotonically without
//   backward frame steps; drift between 15 ms and kDriftResyncThresholdMs
//   (80 ms) slews smoothly; drift exceeding 80 ms snaps or seeks to resync.
// - When WebAudio output is suspended (autoplay blocked) for an audible 1.0x
//   cinematic, playback holds at the current position until unlocked by a user
//   gesture, then starts picture and audio together.
class CinematicPlaybackController final {
public:
    static constexpr double kDriftDeadbandMs = 15.0;
    static constexpr double kDriftResyncThresholdMs = 80.0;

    explicit CinematicPlaybackController(CinematicPlaybackConfig config = {});

    [[nodiscard]] bool valid() const noexcept { return m_duration_ms > 0; }
    [[nodiscard]] std::uint64_t duration_ms() const noexcept { return m_duration_ms; }
    [[nodiscard]] std::uint64_t source_duration_ms() const noexcept { return m_duration_ms; }
    [[nodiscard]] std::uint64_t range_start_ms() const noexcept
    {
        return m_range ? static_cast<std::uint64_t>(m_range->start_ms) : 0;
    }
    [[nodiscard]] std::uint64_t range_end_ms() const noexcept
    {
        return m_range ? static_cast<std::uint64_t>(m_range->end_ms) : m_duration_ms;
    }
    [[nodiscard]] std::uint64_t clip_duration_ms() const noexcept
    {
        const auto start = range_start_ms();
        const auto end = range_end_ms();
        return end > start ? end - start : 0;
    }
    [[nodiscard]] double position_ms() const noexcept { return m_position_ms; }
    [[nodiscard]] double clip_position_ms() const noexcept
    {
        const double start = static_cast<double>(range_start_ms());
        const double clip_len = static_cast<double>(clip_duration_ms());
        return std::clamp(m_position_ms - start, 0.0, clip_len);
    }
    [[nodiscard]] double speed() const noexcept { return m_speed; }
    [[nodiscard]] bool muted() const noexcept { return m_muted; }
    [[nodiscard]] bool has_audio() const noexcept { return m_has_audio; }
    [[nodiscard]] bool gameplay_paused() const noexcept { return m_gameplay_paused; }
    [[nodiscard]] bool paused() const noexcept { return m_transport_paused; }
    [[nodiscard]] bool stopped() const noexcept { return m_stopped; }
    [[nodiscard]] bool loop() const noexcept { return m_loop; }
    [[nodiscard]] std::uint64_t loop_count() const noexcept { return m_loop_count; }
    [[nodiscard]] const std::optional<StageMotionRange>& range() const noexcept { return m_range; }
    [[nodiscard]] bool autoplay_blocked() const noexcept { return m_autoplay_blocked; }
    [[nodiscard]] bool completed() const noexcept { return m_completed; }
    [[nodiscard]] CinematicMasterClock master_clock() const noexcept { return m_master_clock; }
    [[nodiscard]] const std::vector<CinematicMarker>& markers() const noexcept { return m_markers; }

    void set_gameplay_paused(bool paused) noexcept;
    void pause() noexcept;
    void resume() noexcept;
    void play() noexcept;
    void restart() noexcept;
    void stop() noexcept;
    void set_muted(bool muted) noexcept;
    void set_loop(bool loop) noexcept;
    [[nodiscard]] bool set_speed(double speed) noexcept;
    [[nodiscard]] bool set_range(std::uint32_t start_ms, std::uint32_t end_ms) noexcept;
    // Reconstructs logical playback on a fresh controller. Markers at or before the restored
    // position count as already emitted. Fails when the range starts beyond this media.
    [[nodiscard]] bool restore(const CinematicPlaybackState& state) noexcept;
    void seek(double target_ms) noexcept;
    [[nodiscard]] bool seek_clip(double clip_ms) noexcept;
    void mark_audio_seek_settled() noexcept;
    // The sound ended before a requested seek applied. Requests it again at the live position.
    void mark_audio_seek_lost() noexcept;
    void attach_audio(std::optional<std::uint64_t> audio_duration_ms) noexcept;

    [[nodiscard]] CinematicSyncDirective advance(double gameplay_dt_ms,
                                                 const CinematicAudioObservation& audio);

private:
    [[nodiscard]] bool audio_audible_at_normal_speed() const noexcept;
    void sync_emitted_markers_to_position(double source_ms) noexcept;
    void collect_crossed_markers(double previous_ms, double current_ms,
                                 std::vector<std::size_t>& out);

    std::uint64_t m_duration_ms = 0;
    std::optional<std::uint64_t> m_audio_duration_ms = std::nullopt;
    bool m_has_audio = false;
    double m_speed = 1.0;
    bool m_muted = false;
    bool m_gameplay_paused = false;
    bool m_transport_paused = false;
    bool m_stopped = false;
    bool m_loop = false;
    std::uint64_t m_loop_count = 0;
    std::optional<StageMotionRange> m_range = std::nullopt;
    bool m_autoplay_blocked = false;
    bool m_completed = false;
    bool m_started = false;
    bool m_audio_needs_seek = false;
    bool m_waiting_audio_seek = false;
    double m_position_ms = 0.0;
    CinematicMasterClock m_master_clock = CinematicMasterClock::Gameplay;
    std::vector<CinematicMarker> m_markers;
    std::vector<bool> m_emitted_markers;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_CINEMATIC_PLAYBACK_HPP
