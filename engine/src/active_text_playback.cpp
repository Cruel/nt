#include <noveltea/active_text_playback.hpp>

#include <algorithm>
#include <cmath>
#include "text/text_breaks.hpp"

namespace noveltea {
namespace {

[[nodiscard]] bool has_body(const ActiveTextPlaybackInput& input)
{
    return !input.body_key.empty() &&
           (input.glyph_count > 0 || !input.pacing.beats.empty() || input.page_break);
}

[[nodiscard]] float alpha_delta(float delta_seconds, float duration_seconds)
{
    if (duration_seconds <= 0.0f) {
        return 1.0f;
    }
    return delta_seconds / duration_seconds;
}

[[nodiscard]] float prompt_alpha(float elapsed_seconds, float period_seconds)
{
    if (period_seconds <= 0.0f) {
        return 1.0f;
    }
    constexpr float pi = 3.14159265358979323846f;
    const float phase = elapsed_seconds / period_seconds * 2.0f * pi;
    return std::clamp(0.35f + 0.65f * (0.5f + 0.5f * std::sin(phase)), 0.0f, 1.0f);
}

} // namespace

double active_text_speech_activity(const ActiveTextPlaybackState& state,
                                   bool gameplay_paused) noexcept
{
    if (gameplay_paused || state.phase != ActiveTextPlaybackPhase::Revealing ||
        state.pause_remaining > 0 || state.inline_wait || state.pacing_complete ||
        state.reveal_progress >= 1 || !std::isfinite(state.elapsed_seconds))
        return 0;
    // A bounded positive cadence avoids dropping the sprite track between
    // syllables. The clock is the live playback clock, not wall time.
    return .65 +
           .35 * std::sin(static_cast<double>(state.elapsed_seconds) * 2 * 3.141592653589793 * 5);
}

namespace {

[[nodiscard]] bool is_blip_whitespace(std::string_view cluster) noexcept
{
    if (cluster.empty())
        return true;
    if (cluster.size() == 1) {
        const unsigned char c = static_cast<unsigned char>(cluster[0]);
        return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
    }
    return cluster == "\xC2\xA0" || cluster == "\xE3\x80\x80" || cluster == "\xE2\x80\x89" ||
           cluster == "\xE2\x80\x8B";
}

[[nodiscard]] bool is_blip_punctuation(std::string_view cluster) noexcept
{
    if (cluster.size() == 1) {
        const unsigned char c = static_cast<unsigned char>(cluster[0]);
        return (c >= 0x21 && c <= 0x2F) || (c >= 0x3A && c <= 0x40) || (c >= 0x5B && c <= 0x60) ||
               (c >= 0x7B && c <= 0x7E);
    }
    return cluster == "。" || cluster == "、" || cluster == "…" || cluster == "—" ||
           cluster == "–" || cluster == "！" || cluster == "？" || cluster == "：" ||
           cluster == "；" || cluster == "「" || cluster == "」" || cluster == "『" ||
           cluster == "』" || cluster == "（" || cluster == "）" || cluster == "“" ||
           cluster == "”" || cluster == "‘" || cluster == "’" || cluster == "·" ||
           cluster == "〜" || cluster == "《" || cluster == "》";
}

} // namespace

std::optional<ActiveTextBlipRequest>
step_active_text_speech_blip(ActiveTextBlipState& blip_state,
                             const ActiveTextPlaybackState& playback,
                             const ActiveTextBlipInput& input) noexcept
{
    if (!input.config)
        return std::nullopt;
    const auto& config = *input.config;
    // On a new instance, keep initial_graphemes as passed only if instance_id changed;
    // reset_playback() clears instance_id to 0 before the next line.
    if (playback.instance_id != blip_state.instance_id)
        blip_state.reset(playback.instance_id, 0, config.min_interval_ms);

    if (!input.gameplay_paused && input.delta_seconds > 0.0f &&
        std::isfinite(input.delta_seconds)) {
        const double delta_ms = static_cast<double>(input.delta_seconds) * 1000.0;
        blip_state.elapsed_since_last_blip_ms =
            std::min(blip_state.elapsed_since_last_blip_ms + delta_ms, 60000.0);
    }

    if (!input.page)
        return std::nullopt;

    std::size_t total_graphemes = 0;
    for (const auto& run : input.page->runs) {
        if (run.beat != core::RichTextBeat::None)
            continue;
        total_graphemes += text::split_utf8_graphemes(run.text).size();
    }
    float scaled = playback.reveal_progress * static_cast<float>(total_graphemes);
    if (std::abs(scaled - std::round(scaled)) < 1e-5f)
        scaled = std::round(scaled);
    const std::size_t current_graphemes =
        total_graphemes == 0
            ? 0
            : std::min<std::size_t>(static_cast<std::size_t>(std::max(scaled, 0.0f)),
                                    total_graphemes);

    if (current_graphemes < blip_state.last_grapheme_count) {
        blip_state.last_grapheme_count = current_graphemes;
        blip_state.eligible_graphemes_since_blip = 0;
        return std::nullopt;
    }
    if (current_graphemes == blip_state.last_grapheme_count)
        return std::nullopt;

    const bool suppressed = input.gameplay_paused || input.semantic_skip || input.instant_reveal ||
                            input.click_reveal || input.line_voice_active ||
                            (playback.phase != ActiveTextPlaybackPhase::Appearing &&
                             playback.phase != ActiveTextPlaybackPhase::Revealing) ||
                            playback.pause_remaining > 0.0f || playback.inline_wait ||
                            playback.pacing_complete || !std::isfinite(input.player_blip_volume) ||
                            input.player_blip_volume <= 0.0 || !std::isfinite(input.sfx_volume) ||
                            input.sfx_volume <= 0.0 || !std::isfinite(config.gain) ||
                            config.gain <= 0.0;

    if (suppressed) {
        blip_state.last_grapheme_count = current_graphemes;
        return std::nullopt;
    }

    const std::size_t start = blip_state.last_grapheme_count;
    blip_state.last_grapheme_count = current_graphemes;

    std::size_t index = 0;
    bool should_trigger = false;
    const std::uint32_t cadence = std::max<std::uint32_t>(config.cadence_graphemes, 1u);
    for (const auto& run : input.page->runs) {
        if (run.beat != core::RichTextBeat::None)
            continue;
        for (const auto& cluster : text::split_utf8_graphemes(run.text)) {
            if (index >= current_graphemes)
                break;
            if (index >= start) {
                const bool filtered = (config.skip_whitespace && is_blip_whitespace(cluster)) ||
                                      (config.skip_punctuation && is_blip_punctuation(cluster));
                if (!filtered) {
                    ++blip_state.eligible_graphemes_since_blip;
                    if (blip_state.eligible_graphemes_since_blip >= cadence) {
                        blip_state.eligible_graphemes_since_blip = 0;
                        should_trigger = true;
                    }
                }
            }
            ++index;
        }
        if (index >= current_graphemes)
            break;
    }

    if (!should_trigger)
        return std::nullopt;
    if (blip_state.elapsed_since_last_blip_ms + 1e-6 < static_cast<double>(config.min_interval_ms))
        return std::nullopt;

    blip_state.elapsed_since_last_blip_ms = 0.0;
    float pitch = 1.0f;
    if (config.pitch_jitter > 0.0) {
        std::uint64_t z = (blip_state.rng_state += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        z = z ^ (z >> 31);
        const double unit = static_cast<double>(z >> 11) * (1.0 / 9007199254740992.0);
        const double offset = (unit * 2.0 - 1.0) * config.pitch_jitter;
        pitch = static_cast<float>(std::clamp(1.0 + offset, 0.25, 4.0));
    }
    const float gain =
        static_cast<float>(std::clamp(config.gain * input.player_blip_volume, 0.0, 1.0));
    return ActiveTextBlipRequest{.asset = config.asset, .gain = gain, .pitch = pitch};
}

ActiveTextPacingPlan make_active_text_pacing_plan(const core::RichTextDocument& page,
                                                  const ActiveTextPlaybackConfig& config)
{
    ActiveTextPacingPlan plan;
    for (const auto& run : page.runs) {
        if (run.beat != core::RichTextBeat::None) {
            plan.beats.push_back({plan.rates.size(), run.beat, run.duration_ms / 1000.0f});
            continue;
        }
        for (const auto& cluster : text::split_utf8_graphemes(run.text)) {
            plan.rates.push_back(run.speed);
            plan.absolute_rates.push_back(run.absolute_speed);
            const float pause = cluster == "." || cluster == "!" || cluster == "?" ||
                                        cluster == "。" || cluster == "…"
                                    ? config.sentence_pause_seconds
                                    : (cluster == "," || cluster == "—" || cluster == "、"
                                           ? config.clause_pause_seconds
                                           : 0.0f);
            if (pause > 0.0f)
                plan.beats.push_back({plan.rates.size(), core::RichTextBeat::Pause, pause});
        }
    }
    return plan;
}

ActiveTextPlaybackState update_active_text_playback(const ActiveTextPlaybackState& previous,
                                                    const ActiveTextPlaybackInput& input,
                                                    const ActiveTextPlaybackConfig& config)
{
    ActiveTextPlaybackState next = previous;
    next.page_break = input.page_break;
    next.wait_for_click = input.awaiting_continue;

    if (!has_body(input)) {
        if (!previous.body_key.empty() && previous.alpha > 0.0f) {
            next.phase = ActiveTextPlaybackPhase::Disappearing;
            next.reveal_progress = 1.0f;
            next.alpha =
                std::clamp(previous.alpha - alpha_delta(std::max(input.delta_seconds, 0.0f),
                                                        config.hide_seconds),
                           0.0f, 1.0f);
            next.elapsed_seconds += std::max(input.delta_seconds, 0.0f);
            next.prompt_alpha = 0.0f;
            next.prompt_visible = false;
            next.can_skip_reveal = false;
            next.can_continue = false;
            next.page_break = false;
            next.wait_for_click = false;
            if (next.alpha > 0.0f) {
                return next;
            }
        }
        next.body_key.clear();
        next.phase = ActiveTextPlaybackPhase::Empty;
        next.reveal_progress = 1.0f;
        next.alpha = 0.0f;
        next.elapsed_seconds = 0.0f;
        next.prompt_alpha = 0.0f;
        next.prompt_visible = false;
        next.can_skip_reveal = false;
        next.can_continue = false;
        next.page_break = false;
        next.wait_for_click = false;
        next.page_delay_elapsed_seconds = 0.0f;
        next.page_timer_expired = false;
        return next;
    }

    const bool new_body = input.body_key != previous.body_key;
    if (new_body) {
        next = {};
        next.instance_id = previous.instance_id + 1u;
        next.body_key = input.body_key;
        next.phase = ActiveTextPlaybackPhase::Appearing;
        next.reveal_progress = std::clamp(input.initial_progress, 0.0f, 1.0f);
        next.alpha = 0.0f;
        next.elapsed_seconds = 0.0f;
        next.prompt_alpha = 0.0f;
        next.prompt_visible = false;
        next.can_skip_reveal = false;
        next.can_continue = false;
        next.page_delay_elapsed_seconds = 0.0f;
        next.page_timer_expired = false;
        next.page_break = input.page_break;
        next.wait_for_click = input.awaiting_continue;
        float restored_cursor = next.reveal_progress * static_cast<float>(input.glyph_count);
        if (std::abs(restored_cursor - std::round(restored_cursor)) < 1e-5f)
            restored_cursor = std::round(restored_cursor);
        while (next.next_beat < input.pacing.beats.size() &&
               input.pacing.beats[next.next_beat].glyph_index < restored_cursor)
            ++next.next_beat;
    }

    const float delta = std::max(input.delta_seconds, 0.0f);
    next.elapsed_seconds += delta;
    next.alpha = std::clamp(next.alpha + alpha_delta(delta, config.show_seconds), 0.0f, 1.0f);
    float remaining = delta;
    const float count = static_cast<float>(input.glyph_count);
    float cursor = next.reveal_progress * count;
    if (std::abs(cursor - std::round(cursor)) < 1e-5f)
        cursor = std::round(cursor);
    // A click at an existing hard stop is consumed by that stop, not by the following text.
    const bool bypass_lock = input.semantic_skip && input.line_seen;
    bool snap = (input.semantic_skip && (!next.locked || bypass_lock)) ||
                (config.instant_reveal && !next.locked && !next.inline_wait) ||
                (input.click && !next.locked && !next.inline_wait);
    if (next.inline_wait && (input.click || input.semantic_skip))
        next.inline_wait = false;
    if (bypass_lock || (snap && !next.locked)) {
        next.pause_remaining = 0.0f;
        next.locked = false;
    }
    const auto& beats = input.pacing.beats;
    // Both boundaries count as inside, so punctuation at the end does not delay the text after it.
    const auto voiced = [&](float position) {
        return input.voice && position >= input.voice->begin && position <= input.voice->end;
    };
    if (voiced(cursor) && !next.locked)
        next.pause_remaining = 0.0f;
    while (!next.inline_wait && !input.reveal_held) {
        if (next.pause_remaining > 0.0f) {
            const float used = std::min(remaining, next.pause_remaining);
            next.pause_remaining -= used;
            remaining -= used;
            if (next.pause_remaining > 0.0f)
                break;
            next.locked = false;
            if (config.instant_reveal || input.semantic_skip)
                snap = true;
        }
        // [fast] reveals its prefix only, without crossing a hard stop.
        bool fast_prefix = false;
        for (std::size_t i = next.next_beat; i < beats.size(); ++i) {
            if (beats[i].kind == core::RichTextBeat::Wait ||
                beats[i].kind == core::RichTextBeat::LockedPause)
                break;
            if (beats[i].kind == core::RichTextBeat::Fast) {
                fast_prefix = true;
                break;
            }
        }
        if (next.next_beat < beats.size() &&
            cursor >= static_cast<float>(beats[next.next_beat].glyph_index)) {
            const auto beat = beats[next.next_beat++];
            switch (beat.kind) {
            case core::RichTextBeat::Pause:
                if (!snap && !fast_prefix && !voiced(static_cast<float>(beat.glyph_index)))
                    next.pause_remaining = beat.seconds;
                break;
            case core::RichTextBeat::LockedPause:
                if (!bypass_lock) {
                    next.pause_remaining = beat.seconds;
                    next.locked = true;
                    snap = false;
                    // The reveal click cannot spend time in a newly encountered lock.
                    if (input.click || input.semantic_skip)
                        remaining = 0.0f;
                }
                break;
            case core::RichTextBeat::Wait:
                next.inline_wait = !input.semantic_skip;
                break;
            case core::RichTextBeat::NoWait:
                next.no_wait = true;
                break;
            default:
                break;
            }
            continue;
        }
        if (cursor >= count)
            break;
        const auto index = static_cast<std::size_t>(cursor);
        const float boundary = std::min(count, static_cast<float>(index + 1));
        if (!snap && !fast_prefix && input.voice) {
            if (input.voice->hold_from && cursor >= *input.voice->hold_from)
                break;
            if (cursor >= input.voice->begin && cursor < input.voice->end) {
                const float target = std::min(input.voice->target, input.voice->end);
                if (target <= cursor)
                    break;
                remaining = 0.0f;
                cursor = std::min(target, boundary);
                if (cursor < boundary)
                    break;
                continue;
            }
        }
        const float rate = index < input.pacing.rates.size()
                               ? (input.pacing.absolute_rates[index]
                                      ? input.pacing.rates[index]
                                      : config.reveal_glyphs_per_second * input.pacing.rates[index])
                               : config.reveal_glyphs_per_second;
        if (snap || fast_prefix || rate <= 0.0f) {
            cursor = boundary;
            continue;
        }
        const float required = (boundary - cursor) / rate;
        if (remaining + 1e-7f >= required) {
            cursor = boundary;
            remaining = std::max(0.0f, remaining - required);
        } else {
            cursor += remaining * rate;
            remaining = 0.0f;
            break;
        }
    }
    next.reveal_progress = count > 0 ? std::clamp(cursor / count, 0.0f, 1.0f) : 1.0f;
    const bool reveal_complete = cursor >= count && next.next_beat == beats.size() &&
                                 next.pause_remaining <= 0.0f && !next.inline_wait;
    next.pacing_complete = reveal_complete;
    if (input.page_break && input.page_delay_seconds > 0.0f && reveal_complete) {
        next.page_delay_elapsed_seconds += remaining;
        next.page_timer_expired = next.page_delay_elapsed_seconds >= input.page_delay_seconds;
    } else {
        next.page_delay_elapsed_seconds = 0.0f;
        next.page_timer_expired = false;
    }
    const bool waiting = input.awaiting_continue || input.page_break;
    next.can_skip_reveal = !reveal_complete && !next.locked && !next.inline_wait;
    next.can_continue = next.inline_wait || (reveal_complete && waiting);
    next.prompt_visible = next.can_continue && !(next.no_wait && reveal_complete);
    next.prompt_alpha = next.prompt_visible
                            ? prompt_alpha(next.elapsed_seconds, config.prompt_blink_period_seconds)
                            : 0.0f;

    if (next.alpha < 1.0f) {
        next.phase = ActiveTextPlaybackPhase::Appearing;
    } else if (next.inline_wait) {
        next.phase = ActiveTextPlaybackPhase::AwaitingContinue;
    } else if (!reveal_complete) {
        next.phase = ActiveTextPlaybackPhase::Revealing;
    } else if (waiting) {
        next.phase = ActiveTextPlaybackPhase::AwaitingContinue;
    } else {
        next.phase = ActiveTextPlaybackPhase::Complete;
    }

    return next;
}

void ActiveTextPreviewPlayback::seek(const std::vector<ActiveTextPreviewPage>& pages,
                                     std::uint64_t time)
{
    *this = {};
    advance(pages, time);
}

void ActiveTextPreviewPlayback::advance(const std::vector<ActiveTextPreviewPage>& pages,
                                        std::uint64_t time, bool click)
{
    if (pages.empty() || page >= pages.size())
        return;
    if (time < time_ms) {
        seek(pages, time);
        return;
    }
    const auto step = [&](float delta, bool pressed) {
        const auto& current = pages[page];
        state = update_active_text_playback(state, {.body_key = std::to_string(page),
                                                    .glyph_count = current.pacing.rates.size(),
                                                    .delta_seconds = delta,
                                                    .awaiting_continue = page + 1 < pages.size(),
                                                    .page_break = page + 1 < pages.size(),
                                                    .page_delay_seconds = current.delay_seconds,
                                                    .pacing = current.pacing,
                                                    .click = pressed});
    };
    float delta = static_cast<float>(time - time_ms) / 1000.0f;
    time_ms = time;
    const auto previous_page = page;
    for (;;) {
        step(delta, false);
        if (!state.page_timer_expired || page + 1 >= pages.size())
            break;
        delta = std::max(0.0f, state.page_delay_elapsed_seconds - pages[page].delay_seconds);
        ++page;
        state = {};
    }
    // A timer and click in the same sample must not consume two pages.
    if (!click || page != previous_page)
        return;
    if (state.pacing_complete && state.can_continue && page + 1 < pages.size()) {
        ++page;
        state = {};
        step(0.0f, false);
    } else {
        step(0.0f, true);
    }
}

ActiveTextPlaybackState skip_active_text_reveal(const ActiveTextPlaybackState& state)
{
    ActiveTextPlaybackState next = state;
    next.reveal_progress = 1.0f;
    next.can_skip_reveal = false;
    next.pacing_complete = true;
    const bool waiting = next.wait_for_click || next.page_break;
    next.can_continue = waiting;
    next.prompt_visible = waiting;
    next.prompt_alpha = waiting ? std::max(next.prompt_alpha, 1.0f) : 0.0f;
    if (next.alpha < 1.0f) {
        next.phase = ActiveTextPlaybackPhase::Appearing;
    } else if (waiting) {
        next.phase = ActiveTextPlaybackPhase::AwaitingContinue;
    } else {
        next.phase = ActiveTextPlaybackPhase::Complete;
    }
    return next;
}

} // namespace noveltea
