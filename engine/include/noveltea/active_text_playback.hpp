#pragma once
#ifndef NOVELTEA_ACTIVE_TEXT_PLAYBACK_HPP
#define NOVELTEA_ACTIVE_TEXT_PLAYBACK_HPP

#include <cstdint>
#include <string>
#include <vector>
#include <noveltea/core/rich_text.hpp>

namespace noveltea {

enum class ActiveTextPlaybackPhase {
    Empty,
    Appearing,
    Revealing,
    Complete,
    AwaitingContinue,
    Disappearing,
};

struct ActiveTextPlaybackConfig {
    float reveal_glyphs_per_second = 32.0f;
    float show_seconds = 0.12f;
    float hide_seconds = 0.10f;
    float prompt_blink_period_seconds = 0.85f;
    float sentence_pause_seconds = 0.15f;
    float clause_pause_seconds = 0.07f;
    bool instant_reveal = false;
};

struct ActiveTextPacingBeat {
    std::size_t glyph_index = 0;
    core::RichTextBeat kind = core::RichTextBeat::None;
    float seconds = 0.0f;
};

struct ActiveTextPacingPlan {
    std::vector<float> rates;
    std::vector<bool> absolute_rates;
    std::vector<ActiveTextPacingBeat> beats;
};

[[nodiscard]] ActiveTextPacingPlan
make_active_text_pacing_plan(const core::RichTextDocument& page,
                             const ActiveTextPlaybackConfig& config = {});

struct ActiveTextPlaybackInput {
    std::string body_key;
    std::size_t glyph_count = 0;
    float delta_seconds = 0.0f;
    bool awaiting_continue = false;
    bool page_break = false;
    float page_delay_seconds = 0.0f;
    ActiveTextPacingPlan pacing{};
    bool click = false;
    bool semantic_skip = false;
    bool line_seen = false;
    float initial_progress = 0.0f;
};

struct ActiveTextPlaybackState {
    std::uint64_t instance_id = 0;
    std::string body_key;
    ActiveTextPlaybackPhase phase = ActiveTextPlaybackPhase::Empty;
    float reveal_progress = 1.0f;
    float alpha = 1.0f;
    float elapsed_seconds = 0.0f;
    float prompt_alpha = 0.0f;
    bool prompt_visible = false;
    bool can_skip_reveal = false;
    bool can_continue = false;
    bool page_break = false;
    bool wait_for_click = false;
    float page_delay_elapsed_seconds = 0.0f;
    bool page_timer_expired = false;
    std::size_t next_beat = 0;
    float pause_remaining = 0.0f;
    bool locked = false;
    bool inline_wait = false;
    bool no_wait = false;
    bool pacing_complete = false;
};

[[nodiscard]] ActiveTextPlaybackState
update_active_text_playback(const ActiveTextPlaybackState& previous,
                            const ActiveTextPlaybackInput& input,
                            const ActiveTextPlaybackConfig& config = {});

[[nodiscard]] ActiveTextPlaybackState skip_active_text_reveal(const ActiveTextPlaybackState& state);

// Disposable speech cadence. Pauses, inline waits and completed reveals are
// silent even when the semantic line remains the active text.
[[nodiscard]] double active_text_speech_activity(const ActiveTextPlaybackState& state,
                                                 bool gameplay_paused) noexcept;

// Disposable focused-preview page sequencing. The existing playback evaluator
// owns all reveal, wait, lock, punctuation and timed-page semantics.
struct ActiveTextPreviewPage {
    ActiveTextPacingPlan pacing;
    float delay_seconds = 0.0f;
};

struct ActiveTextPreviewPlayback {
    std::size_t page = 0;
    std::uint64_t time_ms = 0;
    ActiveTextPlaybackState state;

    void seek(const std::vector<ActiveTextPreviewPage>& pages, std::uint64_t time);
    void advance(const std::vector<ActiveTextPreviewPage>& pages, std::uint64_t time,
                 bool click = false);
};

} // namespace noveltea

#endif // NOVELTEA_ACTIVE_TEXT_PLAYBACK_HPP
