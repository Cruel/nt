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

void CinematicPlaybackController::pause() noexcept { m_transport_paused = true; }

void CinematicPlaybackController::resume() noexcept
{
    const bool was_inactive = m_transport_paused || m_stopped;
    m_transport_paused = false;
    m_stopped = false;
    if (was_inactive && m_has_audio && !m_completed)
        m_audio_needs_seek = true;
}

void CinematicPlaybackController::play() noexcept
{
    const bool restarting = m_completed || m_stopped;
    const bool resuming = m_transport_paused;
    m_transport_paused = false;
    m_stopped = false;
    if (m_completed) {
        m_position_ms = static_cast<double>(range_start_ms());
        m_completed = false;
        m_started = false;
        std::fill(m_emitted_markers.begin(), m_emitted_markers.end(), false);
    }
    if ((restarting || resuming) && m_has_audio && !m_completed)
        m_audio_needs_seek = true;
}

void CinematicPlaybackController::restart() noexcept
{
    m_position_ms = static_cast<double>(range_start_ms());
    m_transport_paused = false;
    m_stopped = false;
    m_completed = false;
    m_started = false;
    std::fill(m_emitted_markers.begin(), m_emitted_markers.end(), false);
    if (m_has_audio)
        m_audio_needs_seek = true;
}

void CinematicPlaybackController::stop() noexcept
{
    m_position_ms = static_cast<double>(range_start_ms());
    m_stopped = true;
    m_transport_paused = true;
    m_completed = false;
    m_started = false;
    m_autoplay_blocked = false;
    std::fill(m_emitted_markers.begin(), m_emitted_markers.end(), false);
    if (m_has_audio)
        m_audio_needs_seek = true;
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

void CinematicPlaybackController::set_loop(bool loop) noexcept
{
    m_loop = loop;
    if (loop && m_completed)
        m_completed = false;
}

bool CinematicPlaybackController::set_speed(double speed) noexcept
{
    if (!std::isfinite(speed) || speed <= 0.0 || speed > 64.0)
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

bool CinematicPlaybackController::set_range(std::uint32_t start_ms, std::uint32_t end_ms) noexcept
{
    if (m_duration_ms == 0 || start_ms >= end_ms ||
        static_cast<std::uint64_t>(end_ms) > m_duration_ms)
        return false;
    m_range = StageMotionRange{start_ms, end_ms};
    m_position_ms = static_cast<double>(start_ms);
    m_completed = false;
    m_started = true;
    sync_emitted_markers_to_position(m_position_ms);
    if (m_has_audio)
        m_audio_needs_seek = true;
    return true;
}

bool valid_cinematic_playback_state(const CinematicPlaybackState& state) noexcept
{
    const auto& transport = state.transport;
    if (!std::isfinite(transport.time_ms) || transport.time_ms < 0.0 ||
        !std::isfinite(transport.speed) || transport.speed <= 0.0 || transport.speed > 64.0)
        return false;
    if (transport.stopped && (!transport.paused || transport.time_ms != 0.0))
        return false;
    return !transport.range ||
           (transport.range->start_ms < transport.range->end_ms &&
            transport.time_ms <=
                static_cast<double>(transport.range->end_ms - transport.range->start_ms));
}

bool CinematicPlaybackController::restore(const CinematicPlaybackState& state) noexcept
{
    if (m_duration_ms == 0 || !valid_cinematic_playback_state(state))
        return false;
    const auto& transport = state.transport;
    if (transport.range) {
        // A localized variant can be shorter than the picture the range was chosen on.
        const auto end_ms = static_cast<std::uint32_t>(
            std::min<std::uint64_t>(transport.range->end_ms, m_duration_ms));
        if (!set_range(transport.range->start_ms, end_ms))
            return false;
    }
    if (!set_speed(transport.speed))
        return false;
    m_loop = transport.loop;
    m_loop_count = state.loop_count;
    if (transport.stopped)
        stop();
    else {
        const double clip_ms = std::min(transport.time_ms, static_cast<double>(clip_duration_ms()));
        if (!seek_clip(clip_ms))
            return false;
        m_transport_paused = transport.paused;
    }
    return true;
}

void CinematicPlaybackController::sync_emitted_markers_to_position(double source_ms) noexcept
{
    // Seeking/trimming suppresses skipped markers while allowing markers strictly
    // ahead of the new position (including after seeking backward) to fire on
    // later normal forward progress.
    for (std::size_t index = 0; index < m_markers.size(); ++index) {
        m_emitted_markers[index] = static_cast<double>(m_markers[index].time_ms) <= source_ms;
    }
}

void CinematicPlaybackController::seek(double target_ms) noexcept
{
    if (!std::isfinite(target_ms) || m_duration_ms == 0)
        return;
    const double start = static_cast<double>(range_start_ms());
    const double end = static_cast<double>(range_end_ms());
    const double clamped = std::clamp(target_ms, start, end);
    m_position_ms = clamped;
    m_stopped = false;
    m_completed = !m_loop && clamped >= end;
    m_started = true;
    sync_emitted_markers_to_position(clamped);
    if (m_has_audio && !m_completed) {
        m_audio_needs_seek = true;
    }
}

bool CinematicPlaybackController::seek_clip(double clip_ms) noexcept
{
    const double clip_len = static_cast<double>(clip_duration_ms());
    if (!std::isfinite(clip_ms) || clip_ms < 0.0 || clip_ms > clip_len || m_duration_ms == 0)
        return false;
    const double source_ms = static_cast<double>(range_start_ms()) + clip_ms;
    m_position_ms = source_ms;
    m_stopped = false;
    m_completed = !m_loop && source_ms >= static_cast<double>(range_end_ms());
    m_started = true;
    sync_emitted_markers_to_position(source_ms);
    if (m_has_audio && !m_completed) {
        m_audio_needs_seek = true;
    }
    return true;
}

void CinematicPlaybackController::mark_audio_seek_settled() noexcept
{
    m_waiting_audio_seek = false;
}

void CinematicPlaybackController::mark_audio_seek_lost() noexcept
{
    m_waiting_audio_seek = false;
    if (audio_audible_at_normal_speed() && !m_completed)
        m_audio_needs_seek = true;
}

void CinematicPlaybackController::attach_audio(
    std::optional<std::uint64_t> audio_duration_ms) noexcept
{
    m_has_audio = true;
    m_audio_duration_ms = audio_duration_ms;
    // Seek real audio to the current visual playhead without jumping playback
    // or resetting already-emitted markers.
    if (audio_audible_at_normal_speed() && !m_completed)
        m_audio_needs_seek = true;
}

void CinematicPlaybackController::collect_crossed_markers(double previous_ms, double current_ms,
                                                          std::vector<std::size_t>& out)
{
    const bool initial_tick = !m_started;
    m_started = true;
    const double start = static_cast<double>(range_start_ms());
    const double end = static_cast<double>(range_end_ms());
    for (std::size_t index = 0; index < m_markers.size(); ++index) {
        if (m_emitted_markers[index])
            continue;
        const double marker_ms = static_cast<double>(m_markers[index].time_ms);
        if (marker_ms < start || marker_ms > end)
            continue;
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
    const double start = static_cast<double>(range_start_ms());
    const double end = static_cast<double>(range_end_ms());
    const double clip_len = end - start;
    const bool effectively_paused = m_gameplay_paused || m_transport_paused || m_stopped;

    CinematicSyncDirective directive;
    directive.position_ms = m_position_ms;
    directive.completed = m_completed;
    directive.audio_should_mute = !audio_audible_at_normal_speed();
    directive.audio_should_pause = effectively_paused || !audio_audible_at_normal_speed();

    if (m_duration_ms == 0 || clip_len <= 0.0 || m_completed) {
        m_completed = true;
        directive.completed = true;
        directive.stop_audio = true;
        directive.audio_should_pause = true;
        return directive;
    }

    const double dt_ms =
        std::isfinite(gameplay_dt_ms) && gameplay_dt_ms > 0.0 ? gameplay_dt_ms : 0.0;
    const bool audible = audio_audible_at_normal_speed();

    if (effectively_paused) {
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
        directive.seek_audio_ms =
            static_cast<std::uint64_t>(std::llround(std::clamp(m_position_ms, start, end)));
        m_audio_needs_seek = false;
        m_waiting_audio_seek = true;
    }
    // A shorter soundtrack stays silent for the rest of the picture instead of starting over.
    if (audible && !audio_within_stream)
        directive.audio_should_pause = true;

    if (!audio.seek_pending && !directive.seek_audio_ms)
        m_waiting_audio_seek = false;

    const double previous_ms = m_position_ms;
    const bool audio_clock_usable = audible && audio.active && audio.position_ms.has_value() &&
                                    std::isfinite(*audio.position_ms) && !audio.seek_pending &&
                                    !m_waiting_audio_seek && audio_within_stream;

    double candidate_ms = previous_ms;
    if (audio_clock_usable) {
        m_master_clock = CinematicMasterClock::Audio;
        const double audio_ms = std::max(start, *audio.position_ms);
        const double expected_ms = previous_ms + dt_ms;
        const double drift_ms = audio_ms - expected_ms;

        if (std::abs(drift_ms) <= kDriftDeadbandMs) {
            // Within deadband: follow audio monotonically so tiny callback jitter
            // never steps frames backward.
            candidate_ms = std::max(previous_ms, audio_ms);
        } else if (std::abs(drift_ms) <= kDriftResyncThresholdMs) {
            // Soft slew toward the audio clock without breaking monotonic forward progress.
            const double slewed = expected_ms + drift_ms * 0.5;
            candidate_ms = std::max(previous_ms, slewed);
        } else if (audio_ms >= previous_ms) {
            // Hard snap forward to the audio clock when visual rendering fell behind.
            candidate_ms = audio_ms;
        } else {
            // Audio lagged catastrophically behind the live visual position; hold
            // monotonic visual progress and request an audio resync seek.
            candidate_ms = expected_ms;
            directive.seek_audio_ms =
                static_cast<std::uint64_t>(std::llround(std::clamp(candidate_ms, start, end)));
            m_waiting_audio_seek = true;
        }
    } else {
        m_master_clock = CinematicMasterClock::Gameplay;
        candidate_ms = previous_ms + dt_ms * m_speed;
    }

    if (m_loop && candidate_ms >= end) {
        collect_crossed_markers(previous_ms, end, directive.crossed_markers);
        const double over_start = candidate_ms - start;
        const auto wraps = static_cast<std::uint64_t>(std::floor(over_start / clip_len));
        m_loop_count += std::max<std::uint64_t>(1, wraps);
        const double wrapped_offset = std::fmod(over_start, clip_len);
        m_position_ms = start + (wrapped_offset < 0.0 ? 0.0 : wrapped_offset);
        std::fill(m_emitted_markers.begin(), m_emitted_markers.end(), false);
        m_started = false;
        collect_crossed_markers(start, m_position_ms, directive.crossed_markers);
        if (m_has_audio) {
            const bool wrapped_within_stream =
                !m_audio_duration_ms || m_position_ms < static_cast<double>(*m_audio_duration_ms);
            if (audible && wrapped_within_stream) {
                directive.seek_audio_ms = static_cast<std::uint64_t>(std::llround(m_position_ms));
                directive.audio_should_pause = false;
                m_waiting_audio_seek = true;
                m_audio_needs_seek = false;
            } else {
                m_audio_needs_seek = true;
            }
        }
    } else {
        m_position_ms = std::clamp(candidate_ms, start, end);
        collect_crossed_markers(previous_ms, m_position_ms, directive.crossed_markers);
        if (!m_loop && m_position_ms >= end) {
            m_position_ms = end;
            m_completed = true;
            directive.completed = true;
            directive.stop_audio = true;
            directive.audio_should_pause = true;
        }
    }

    directive.position_ms = m_position_ms;
    directive.master_clock = m_master_clock;
    return directive;
}

} // namespace noveltea::core
