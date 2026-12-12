#include <noveltea/active_text_playback.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace noveltea;

TEST_CASE("Inline icons occupy one playback unit and preserve beat positions")
{
    const auto document = core::parse_rich_text("A[icon=coin][wait]B[icon=coin]");
    REQUIRE(document.diagnostics.empty());
    const auto plan = make_active_text_pacing_plan(document);
    REQUIRE(plan.rates.size() == 4);
    REQUIRE(plan.beats.size() == 1);
    CHECK(plan.beats[0].glyph_index == 2);
    CHECK(plan.beats[0].kind == core::RichTextBeat::Wait);
}

TEST_CASE("Focused text playback advances pages using native wait and lock semantics",
          "[text-preview]")
{
    const std::vector<ActiveTextPreviewPage> pages{
        {make_active_text_pacing_plan(core::parse_rich_text("A[wait]B[pause 500ms lock]C"))},
        {make_active_text_pacing_plan(core::parse_rich_text("D")), .2f},
        {make_active_text_pacing_plan(core::parse_rich_text("E"))}};
    ActiveTextPreviewPlayback preview;
    preview.seek(pages, 100);
    CHECK(preview.page == 0);
    CHECK(preview.state.inline_wait);
    preview.advance(pages, 100, true);
    CHECK_FALSE(preview.state.inline_wait);
    preview.advance(pages, 100, true);
    CHECK(preview.state.locked);
    const auto locked_progress = preview.state.reveal_progress;
    preview.advance(pages, 200, true);
    CHECK(preview.state.locked);
    CHECK(preview.state.reveal_progress == locked_progress);
    preview.advance(pages, 700);
    CHECK(preview.state.pacing_complete);
    preview.advance(pages, 700, true);
    CHECK(preview.page == 1);
    preview.advance(pages, 950, true);
    CHECK(preview.page == 2);
    CHECK(preview.state.reveal_progress < 1.0f);
    preview.seek(pages, 1000);
    CHECK(preview.page == 0);
    CHECK(preview.state.inline_wait);
    preview.seek(pages, 0);
    CHECK(preview.state.reveal_progress == 0.0f);
}

TEST_CASE("Speech cadence is bounded and only active during live glyph delivery", "[speech-signal]")
{
    ActiveTextPlaybackState state;
    state.phase = ActiveTextPlaybackPhase::Revealing;
    state.reveal_progress = .25F;
    state.elapsed_seconds = .03F;
    const auto level = active_text_speech_activity(state, false);
    CHECK(level > .3);
    CHECK(level <= 1);
    CHECK(active_text_speech_activity(state, false) == level);
    CHECK(active_text_speech_activity(state, true) == 0);
    state.pause_remaining = .1F;
    CHECK(active_text_speech_activity(state, false) == 0);
    state.locked = true;
    CHECK(active_text_speech_activity(state, false) == 0);
    state.pause_remaining = 0;
    state.locked = false;
    state.inline_wait = true;
    CHECK(active_text_speech_activity(state, false) == 0);
    state.inline_wait = false;
    state.pacing_complete = true;
    CHECK(active_text_speech_activity(state, false) == 0);
    state.pacing_complete = false;
    state.reveal_progress = 1;
    CHECK(active_text_speech_activity(state, false) == 0);
    state.reveal_progress = .5F;
    state.phase = ActiveTextPlaybackPhase::AwaitingContinue;
    CHECK(active_text_speech_activity(state, false) == 0);
}

TEST_CASE("ActiveTextPlayback starts empty for empty text")
{
    const auto state = update_active_text_playback({}, ActiveTextPlaybackInput{});

    CHECK(state.phase == ActiveTextPlaybackPhase::Empty);
    CHECK(state.reveal_progress == Catch::Approx(1.0f));
    CHECK(state.alpha == Catch::Approx(0.0f));
    CHECK_FALSE(state.prompt_visible);
    CHECK_FALSE(state.can_continue);
}

TEST_CASE("ActiveTextPlayback resets reveal and alpha for a new body")
{
    ActiveTextPlaybackConfig config;
    config.reveal_glyphs_per_second = 10.0f;
    config.show_seconds = 1.0f;

    auto state = update_active_text_playback({},
                                             ActiveTextPlaybackInput{.body_key = "dialogue:one",
                                                                     .glyph_count = 20,
                                                                     .delta_seconds = 0.25f},
                                             config);

    CHECK(state.instance_id == 1u);
    CHECK(state.body_key == "dialogue:one");
    CHECK(state.phase == ActiveTextPlaybackPhase::Appearing);
    CHECK(state.reveal_progress == Catch::Approx(0.125f));
    CHECK(state.alpha == Catch::Approx(0.25f));
    CHECK(state.can_skip_reveal);
    CHECK_FALSE(state.can_continue);
}

TEST_CASE("ActiveTextPlayback does not reset for the same body key")
{
    ActiveTextPlaybackConfig config;
    config.reveal_glyphs_per_second = 10.0f;
    config.show_seconds = 0.1f;

    auto state = update_active_text_playback(
        {}, ActiveTextPlaybackInput{.body_key = "same", .glyph_count = 10, .delta_seconds = 0.5f},
        config);
    const auto instance = state.instance_id;
    state = update_active_text_playback(
        state,
        ActiveTextPlaybackInput{.body_key = "same", .glyph_count = 10, .delta_seconds = 0.25f},
        config);

    CHECK(state.instance_id == instance);
    CHECK(state.reveal_progress == Catch::Approx(0.75f));
    CHECK(state.alpha == Catch::Approx(1.0f));
}

TEST_CASE("ActiveTextPlayback exposes prompt only after completed waiting text")
{
    ActiveTextPlaybackConfig config;
    config.reveal_glyphs_per_second = 10.0f;
    config.show_seconds = 0.0f;

    auto state = update_active_text_playback({},
                                             ActiveTextPlaybackInput{.body_key = "wait",
                                                                     .glyph_count = 10,
                                                                     .delta_seconds = 0.5f,
                                                                     .awaiting_continue = true},
                                             config);

    CHECK_FALSE(state.prompt_visible);
    CHECK_FALSE(state.can_continue);
    CHECK(state.can_skip_reveal);

    state = update_active_text_playback(state,
                                        ActiveTextPlaybackInput{.body_key = "wait",
                                                                .glyph_count = 10,
                                                                .delta_seconds = 0.5f,
                                                                .awaiting_continue = true},
                                        config);

    CHECK(state.phase == ActiveTextPlaybackPhase::AwaitingContinue);
    CHECK(state.reveal_progress == Catch::Approx(1.0f));
    CHECK(state.prompt_visible);
    CHECK(state.can_continue);
    CHECK_FALSE(state.can_skip_reveal);
    CHECK(state.prompt_alpha > 0.0f);
}

TEST_CASE("ActiveTextPlayback skip completes reveal without inventing continue")
{
    ActiveTextPlaybackConfig config;
    config.reveal_glyphs_per_second = 10.0f;
    config.show_seconds = 0.0f;

    auto state = update_active_text_playback(
        {}, ActiveTextPlaybackInput{.body_key = "skip", .glyph_count = 20, .delta_seconds = 0.25f},
        config);
    state = skip_active_text_reveal(state);

    CHECK(state.reveal_progress == Catch::Approx(1.0f));
    CHECK_FALSE(state.can_skip_reveal);
    CHECK_FALSE(state.can_continue);
    CHECK_FALSE(state.prompt_visible);
    CHECK(state.phase == ActiveTextPlaybackPhase::Complete);
}

TEST_CASE("ActiveTextPlayback fades out when text clears")
{
    ActiveTextPlaybackConfig config;
    config.show_seconds = 0.0f;
    config.hide_seconds = 0.5f;

    auto state = update_active_text_playback(
        {}, ActiveTextPlaybackInput{.body_key = "gone", .glyph_count = 4, .delta_seconds = 0.0f},
        config);
    CHECK(state.alpha == Catch::Approx(1.0f));

    state =
        update_active_text_playback(state, ActiveTextPlaybackInput{.delta_seconds = 0.25f}, config);
    CHECK(state.phase == ActiveTextPlaybackPhase::Disappearing);
    CHECK(state.alpha == Catch::Approx(0.5f));

    state =
        update_active_text_playback(state, ActiveTextPlaybackInput{.delta_seconds = 0.25f}, config);
    CHECK(state.phase == ActiveTextPlaybackPhase::Empty);
    CHECK(state.alpha == Catch::Approx(0.0f));
}

TEST_CASE("ActiveTextPlayback skip enables continue for waiting text")
{
    ActiveTextPlaybackConfig config;
    config.reveal_glyphs_per_second = 10.0f;
    config.show_seconds = 0.0f;

    auto state = update_active_text_playback(
        {},
        ActiveTextPlaybackInput{
            .body_key = "skip-wait", .glyph_count = 20, .delta_seconds = 0.25f, .page_break = true},
        config);
    state = skip_active_text_reveal(state);

    CHECK(state.reveal_progress == Catch::Approx(1.0f));
    CHECK(state.can_continue);
    CHECK(state.prompt_visible);
    CHECK(state.phase == ActiveTextPlaybackPhase::AwaitingContinue);
}

TEST_CASE("ActiveTextPlayback page timer counts only owning-clock time after reveal")
{
    ActiveTextPlaybackConfig config;
    config.reveal_glyphs_per_second = 10.0f;
    ActiveTextPlaybackInput input{.body_key = "timed",
                                  .glyph_count = 10,
                                  .delta_seconds = 0.75f,
                                  .page_break = true,
                                  .page_delay_seconds = 0.5f};
    auto state = update_active_text_playback({}, input, config);
    CHECK(state.page_delay_elapsed_seconds == 0.0f);
    CHECK_FALSE(state.page_timer_expired);

    input.delta_seconds = 0.5f;
    state = update_active_text_playback(state, input, config);
    CHECK(state.reveal_progress == Catch::Approx(1.0f));
    CHECK(state.page_delay_elapsed_seconds == Catch::Approx(0.25f));
    CHECK_FALSE(state.page_timer_expired);

    input.delta_seconds = 0.0f;
    state = update_active_text_playback(state, input, config);
    CHECK(state.page_delay_elapsed_seconds == Catch::Approx(0.25f));
    CHECK_FALSE(state.page_timer_expired);

    input.delta_seconds = 0.25f;
    state = update_active_text_playback(state, input, config);
    CHECK(state.page_timer_expired);
}

TEST_CASE("ActiveTextPlayback respects relative and absolute speed and punctuation")
{
    ActiveTextPlaybackConfig config;
    config.reveal_glyphs_per_second = 10.0f;
    config.sentence_pause_seconds = 0.2f;
    ActiveTextPlaybackInput input{
        .body_key = "paced",
        .glyph_count = 4,
        .delta_seconds = 0.2f,
        .pacing = make_active_text_pacing_plan(
            core::parse_rich_text("[speed *2]A.[/speed][speed 5]BC[/speed]"), config)};
    auto state = update_active_text_playback({}, input, config);
    CHECK(state.reveal_progress == Catch::Approx(0.5f));
    CHECK(state.pause_remaining == Catch::Approx(0.1f));
    input.delta_seconds = 0.0f;
    state = update_active_text_playback(state, input, config);
    CHECK(state.pause_remaining == Catch::Approx(0.1f));
    input.delta_seconds = 0.3f;
    state = update_active_text_playback(state, input, config);
    CHECK(state.reveal_progress == Catch::Approx(0.75f));
    input.delta_seconds = 0.2f;
    state = update_active_text_playback(state, input, config);
    CHECK(state.pacing_complete);
}

TEST_CASE("ActiveTextPlayback click stops at locked pauses and inline waits")
{
    ActiveTextPlaybackInput input{.body_key = "locked",
                                  .glyph_count = 3,
                                  .awaiting_continue = true,
                                  .pacing = make_active_text_pacing_plan(
                                      core::parse_rich_text("A[pause 1s lock]B[wait]C[nw]"))};
    auto state = update_active_text_playback({}, input);
    input.click = true;
    state = update_active_text_playback(state, input);
    REQUIRE(state.locked);
    CHECK(state.reveal_progress == Catch::Approx(1.0f / 3));
    CHECK_FALSE(state.can_continue);
    state = update_active_text_playback(state, input);
    CHECK(state.locked);
    CHECK(state.pause_remaining == Catch::Approx(1.0f));
    SECTION("Semantic skip bypasses locks and waits on seen lines")
    {
        input.semantic_skip = true;
        input.line_seen = true;
        state = update_active_text_playback(state, input);
        CHECK(state.pacing_complete);
        CHECK(state.no_wait);
    }
    SECTION("Semantic skip cannot bypass a lock on an unseen line")
    {
        input.click = false;
        input.semantic_skip = true;
        auto fresh = update_active_text_playback({}, input);
        REQUIRE(fresh.locked);
        CHECK(fresh.reveal_progress == Catch::Approx(1.0f / 3));
        CHECK_FALSE(fresh.can_continue);
        input.delta_seconds = 0.5f;
        fresh = update_active_text_playback(fresh, input);
        CHECK(fresh.locked);
        CHECK(fresh.pause_remaining == Catch::Approx(0.5f));
        CHECK_FALSE(fresh.can_continue);
        fresh = update_active_text_playback(fresh, input);
        CHECK_FALSE(fresh.locked);
        input.delta_seconds = 0.0f;
        fresh = update_active_text_playback(fresh, input);
        CHECK(fresh.pacing_complete);
        CHECK(fresh.can_continue);
    }
    SECTION("Ordinary clicks cannot bypass locks")
    {
        input.click = false;
        input.delta_seconds = 1.0f;
        state = update_active_text_playback(state, input);
        CHECK_FALSE(state.locked);
        input.delta_seconds = 0.0f;
        input.click = true;
        state = update_active_text_playback(state, input);
        REQUIRE(state.inline_wait);
        CHECK(state.reveal_progress == Catch::Approx(2.0f / 3));
        state = update_active_text_playback(state, input);
        CHECK_FALSE(state.inline_wait);
        CHECK(state.reveal_progress == Catch::Approx(2.0f / 3));
        state = update_active_text_playback(state, input);
        CHECK(state.pacing_complete);
        CHECK(state.no_wait);
    }
}

TEST_CASE("Instant ActiveText reveal preserves authored hard stops")
{
    ActiveTextPlaybackConfig config;
    config.instant_reveal = true;
    ActiveTextPlaybackInput input{.body_key = "instant",
                                  .glyph_count = 3,
                                  .awaiting_continue = true,
                                  .pacing = make_active_text_pacing_plan(core::parse_rich_text(
                                      "[speed 1]A[/speed][pause 1s lock]B[wait]C"))};
    auto state = update_active_text_playback({}, input, config);
    REQUIRE(state.locked);
    CHECK(state.reveal_progress == Catch::Approx(1.0f / 3));
    input.delta_seconds = 0.5f;
    state = update_active_text_playback(state, input, config);
    CHECK(state.locked);
    state = update_active_text_playback(state, input, config);
    REQUIRE(state.inline_wait);
    CHECK(state.reveal_progress == Catch::Approx(2.0f / 3));
    state = update_active_text_playback(state, input, config);
    CHECK(state.inline_wait);
    input.click = true;
    state = update_active_text_playback(state, input, config);
    CHECK_FALSE(state.inline_wait);
    input.click = false;
    input.delta_seconds = 0;
    state = update_active_text_playback(state, input, config);
    CHECK(state.pacing_complete);
    CHECK(state.can_continue);
}

TEST_CASE("ActiveTextPlayback fast snaps only its preceding page prefix")
{
    ActiveTextPlaybackInput input{
        .body_key = "fast",
        .glyph_count = 4,
        .pacing = make_active_text_pacing_plan(core::parse_rich_text("AB[fast]CD"))};
    auto state = update_active_text_playback({}, input);
    CHECK(state.reveal_progress == Catch::Approx(0.5f));
    input.body_key = "next";
    input.glyph_count = 2;
    input.pacing = make_active_text_pacing_plan(core::parse_rich_text("EF"));
    state = update_active_text_playback(state, input);
    CHECK(state.reveal_progress == 0.0f);
}
