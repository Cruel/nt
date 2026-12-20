#include "noveltea/core/cinematic_playback.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <utility>

namespace noveltea::core {

bool valid_cinematic_target_rect(const CinematicNormalizedRect& rect) noexcept
{
    if (!std::isfinite(rect.x) || !std::isfinite(rect.y) || !std::isfinite(rect.width) ||
        !std::isfinite(rect.height))
        return false;
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return false;
    if (rect.x < 0.0f || rect.y < 0.0f)
        return false;
    constexpr double kEps = 1e-5;
    return static_cast<double>(rect.x) + static_cast<double>(rect.width) <= 1.0 + kEps &&
           static_cast<double>(rect.y) + static_cast<double>(rect.height) <= 1.0 + kEps;
}

std::optional<CinematicRgbaColor> parse_cinematic_color(std::string_view text) noexcept
{
    if ((text.size() != 7 && text.size() != 9) || text.front() != '#')
        return std::nullopt;
    std::uint32_t rgba = 0;
    const auto result = std::from_chars(text.data() + 1, text.data() + text.size(), rgba, 16);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size())
        return std::nullopt;
    if (text.size() == 7)
        rgba = (rgba << 8u) | 0xffu;
    return CinematicRgbaColor{
        .r = static_cast<float>((rgba >> 24u) & 0xffu) / 255.0f,
        .g = static_cast<float>((rgba >> 16u) & 0xffu) / 255.0f,
        .b = static_cast<float>((rgba >> 8u) & 0xffu) / 255.0f,
        .a = static_cast<float>(rgba & 0xffu) / 255.0f,
    };
}

bool cinematic_skip_permitted(CinematicSkipPolicy policy, bool allow_player_controls,
                              bool previously_viewed) noexcept
{
    if (!allow_player_controls)
        return false;
    switch (policy) {
    case CinematicSkipPolicy::Always:
        return true;
    case CinematicSkipPolicy::AfterViewed:
        return previously_viewed;
    case CinematicSkipPolicy::Never:
        return false;
    }
    return false;
}

CinematicQuadGeometry
compute_cinematic_quad(float canvas_width, float canvas_height, std::uint16_t video_width,
                       std::uint16_t video_height, CinematicFitMode fit,
                       const std::optional<CinematicNormalizedRect>& target_rect) noexcept
{
    const float cw = std::isfinite(canvas_width) && canvas_width > 0.0f ? canvas_width : 0.0f;
    const float ch = std::isfinite(canvas_height) && canvas_height > 0.0f ? canvas_height : 0.0f;
    const CinematicNormalizedRect norm = target_rect && valid_cinematic_target_rect(*target_rect)
                                             ? *target_rect
                                             : CinematicNormalizedRect{0.0f, 0.0f, 1.0f, 1.0f};
    const float tx = norm.x * cw;
    const float ty = norm.y * ch;
    const float tw = norm.width * cw;
    const float th = norm.height * ch;
    const CinematicNormalizedRect full_uv{0.0f, 0.0f, 1.0f, 1.0f};

    if (tw <= 0.0f || th <= 0.0f || video_width == 0 || video_height == 0 ||
        fit == CinematicFitMode::Stretch) {
        return {.rect = {tx, ty, tw, th}, .uv = full_uv};
    }

    const double container_aspect = static_cast<double>(tw) / static_cast<double>(th);
    const double media_aspect =
        static_cast<double>(video_width) / static_cast<double>(video_height);
    if (std::abs(media_aspect - container_aspect) <=
        1e-4 * std::max(container_aspect, media_aspect)) {
        return {.rect = {tx, ty, tw, th}, .uv = full_uv};
    }

    if (fit == CinematicFitMode::Fit) {
        if (media_aspect > container_aspect) {
            const float h = static_cast<float>(static_cast<double>(tw) / media_aspect);
            return {.rect = {tx, ty + (th - h) * 0.5f, tw, h}, .uv = full_uv};
        }
        const float w = static_cast<float>(static_cast<double>(th) * media_aspect);
        return {.rect = {tx + (tw - w) * 0.5f, ty, w, th}, .uv = full_uv};
    }

    // Fill (aspect-preserving cover via centered UV crop).
    if (media_aspect > container_aspect) {
        const float u_width = static_cast<float>(container_aspect / media_aspect);
        return {.rect = {tx, ty, tw, th}, .uv = {(1.0f - u_width) * 0.5f, 0.0f, u_width, 1.0f}};
    }
    const float v_height = static_cast<float>(media_aspect / container_aspect);
    return {.rect = {tx, ty, tw, th}, .uv = {0.0f, (1.0f - v_height) * 0.5f, 1.0f, v_height}};
}

CinematicPlaybackController::CinematicPlaybackController(CinematicPlaybackConfig config)
    : m_duration_ms(config.duration_ms), m_audio_duration_ms(config.audio_duration_ms),
      m_has_audio(config.has_audio),
      m_speed(std::isfinite(config.speed) && config.speed > 0.0 ? config.speed : 1.0),
      m_muted(config.muted), m_markers(std::move(config.markers)),
      m_emitted_markers(m_markers.size(), false)
{
    m_master_clock = audio_audible_at_normal_speed() ? CinematicMasterClock::Audio
                                                     : CinematicMasterClock::Gameplay;
}

bool CinematicPlaybackController::audio_audible_at_normal_speed() const noexcept
{
    return m_has_audio && !m_muted && std::abs(m_speed - 1.0) <= 1e-6;
}

void CinematicPlaybackController::set_gameplay_paused(bool paused) noexcept
{
    if (m_gameplay_paused == paused)
        return;
    m_gameplay_paused = paused;
}

void CinematicPlaybackController::set_muted(bool muted) noexcept
{
    if (m_muted == muted)
        return;
    const bool was_audible = audio_audible_at_normal_speed();
    m_muted = muted;
    const bool now_audible = audio_audible_at_normal_speed();
    if (!was_audible && now_audible) {
        // Returning from muted/silent fallback to audible audio must resync
        // audio to the current visual playhead without jumping the playhead.
        m_audio_needs_seek = true;
    } else if (!now_audible) {
        m_autoplay_blocked = false;
        m_master_clock = CinematicMasterClock::Gameplay;
    }
}

bool CinematicPlaybackController::set_speed(double speed) noexcept
{
    if (!std::isfinite(speed) || speed <= 0.0)
        return false;
    if (std::abs(m_speed - speed) <= 1e-6)
        return true;
    const bool was_audible = audio_audible_at_normal_speed();
    m_speed = speed;
    const bool now_audible = audio_audible_at_normal_speed();
    if (!was_audible && now_audible) {
        m_audio_needs_seek = true;
    } else if (!now_audible) {
        m_autoplay_blocked = false;
        m_master_clock = CinematicMasterClock::Gameplay;
    }
    return true;
}

void CinematicPlaybackController::seek(double target_ms) noexcept
{
    if (!std::isfinite(target_ms) || m_duration_ms == 0)
        return;
    const double clamped = std::clamp(target_ms, 0.0, static_cast<double>(m_duration_ms));
    m_position_ms = clamped;
    m_completed = clamped >= static_cast<double>(m_duration_ms);
    m_started = true;
    // Seeking suppresses skipped markers while allowing markers strictly ahead
    // of the new position (including after seeking backward) to fire on later
    // normal forward progress.
    for (std::size_t index = 0; index < m_markers.size(); ++index) {
        m_emitted_markers[index] = static_cast<double>(m_markers[index].time_ms) <= clamped;
    }
    if (m_has_audio && !m_completed) {
        m_audio_needs_seek = true;
    }
}

void CinematicPlaybackController::mark_audio_seek_settled() noexcept
{
    m_waiting_audio_seek = false;
}

void CinematicPlaybackController::collect_crossed_markers(double previous_ms, double current_ms,
                                                          std::vector<std::size_t>& out)
{
    const bool initial_tick = !m_started;
    m_started = true;
    for (std::size_t index = 0; index < m_markers.size(); ++index) {
        if (m_emitted_markers[index])
            continue;
        const double marker_ms = static_cast<double>(m_markers[index].time_ms);
        const bool crossed =
            (initial_tick && marker_ms >= previous_ms && marker_ms <= current_ms) ||
            (!initial_tick && marker_ms > previous_ms && marker_ms <= current_ms);
        if (crossed) {
            m_emitted_markers[index] = true;
            out.push_back(index);
        }
    }
}

CinematicSyncDirective CinematicPlaybackController::advance(double gameplay_dt_ms,
                                                            const CinematicAudioObservation& audio)
{
    CinematicSyncDirective directive;
    directive.position_ms = m_position_ms;
    directive.completed = m_completed;
    directive.audio_should_mute = !audio_audible_at_normal_speed();
    directive.audio_should_pause = m_gameplay_paused || !audio_audible_at_normal_speed();

    if (m_duration_ms == 0 || m_completed) {
        m_completed = true;
        directive.completed = true;
        directive.stop_audio = true;
        directive.audio_should_pause = true;
        return directive;
    }

    const double dt_ms =
        std::isfinite(gameplay_dt_ms) && gameplay_dt_ms > 0.0 ? gameplay_dt_ms : 0.0;
    const bool audible = audio_audible_at_normal_speed();

    if (m_gameplay_paused) {
        m_autoplay_blocked = false;
        directive.position_ms = m_position_ms;
        directive.master_clock = m_master_clock;
        directive.audio_should_pause = true;
        return directive;
    }

    if (audible && audio.output_suspended) {
        // Web autoplay policy suspended the AudioContext before a user gesture.
        // Freeze the movie cleanly until unlocked so picture and audio stay aligned.
        m_autoplay_blocked = true;
        m_master_clock = CinematicMasterClock::Audio;
        directive.autoplay_blocked = true;
        directive.audio_should_pause = true;
        directive.position_ms = m_position_ms;
        directive.master_clock = m_master_clock;
        return directive;
    }
    m_autoplay_blocked = false;

    const bool audio_within_stream =
        !m_audio_duration_ms || m_position_ms < static_cast<double>(*m_audio_duration_ms);
    if (audible && m_audio_needs_seek && audio_within_stream) {
        directive.seek_audio_ms = static_cast<std::uint64_t>(
            std::llround(std::clamp(m_position_ms, 0.0, static_cast<double>(m_duration_ms))));
        m_audio_needs_seek = false;
        m_waiting_audio_seek = true;
    }

    if (!audio.seek_pending && !directive.seek_audio_ms)
        m_waiting_audio_seek = false;

    const double previous_ms = m_position_ms;
    const bool audio_clock_usable = audible && audio.active && audio.position_ms.has_value() &&
                                    std::isfinite(*audio.position_ms) && !audio.seek_pending &&
                                    !m_waiting_audio_seek && audio_within_stream;

    if (audio_clock_usable) {
        m_master_clock = CinematicMasterClock::Audio;
        const double audio_ms =
            std::clamp(*audio.position_ms, 0.0, static_cast<double>(m_duration_ms));
        const double expected_ms =
            std::clamp(previous_ms + dt_ms, 0.0, static_cast<double>(m_duration_ms));
        const double drift_ms = audio_ms - expected_ms;

        if (std::abs(drift_ms) <= kDriftDeadbandMs) {
            // Within deadband: follow audio monotonically so tiny callback jitter
            // never steps frames backward.
            m_position_ms = std::max(previous_ms, audio_ms);
        } else if (std::abs(drift_ms) <= kDriftResyncThresholdMs) {
            // Soft slew toward the audio clock without breaking monotonic forward progress.
            const double slewed = expected_ms + drift_ms * 0.5;
            m_position_ms =
                std::clamp(std::max(previous_ms, slewed), 0.0, static_cast<double>(m_duration_ms));
        } else if (audio_ms >= previous_ms) {
            // Hard snap forward to the audio clock when visual rendering fell behind.
            m_position_ms = audio_ms;
        } else {
            // Audio lagged catastrophically behind the live visual position; hold
            // monotonic visual progress and request an audio resync seek.
            m_position_ms = expected_ms;
            directive.seek_audio_ms = static_cast<std::uint64_t>(std::llround(m_position_ms));
            m_waiting_audio_seek = true;
        }
    } else {
        m_master_clock = CinematicMasterClock::Gameplay;
        m_position_ms =
            std::clamp(previous_ms + dt_ms * m_speed, 0.0, static_cast<double>(m_duration_ms));
    }

    collect_crossed_markers(previous_ms, m_position_ms, directive.crossed_markers);

    if (m_position_ms >= static_cast<double>(m_duration_ms)) {
        m_position_ms = static_cast<double>(m_duration_ms);
        m_completed = true;
        directive.completed = true;
        directive.stop_audio = true;
        directive.audio_should_pause = true;
    }

    directive.position_ms = m_position_ms;
    directive.master_clock = m_master_clock;
    return directive;
}

} // namespace noveltea::core
