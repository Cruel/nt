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
    while (!next.inline_wait) {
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
                if (!snap && !fast_prefix)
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
