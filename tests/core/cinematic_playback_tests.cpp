#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "noveltea/core/cinematic_playback.hpp"

#include <algorithm>
#include <vector>

namespace noveltea::core::test {
namespace {

CinematicPlaybackConfig make_config(std::uint64_t duration_ms, bool has_audio,
                                    std::optional<std::uint64_t> audio_duration_ms = std::nullopt)
{
    return CinematicPlaybackConfig{
        .duration_ms = duration_ms,
        .audio_duration_ms = audio_duration_ms,
        .has_audio = has_audio,
        .speed = 1.0,
        .muted = false,
        .markers =
            {
                {.name = "intro", .time_ms = 0},
                {.name = "beat-1", .time_ms = 200},
                {.name = "beat-2", .time_ms = 500},
                {.name = "beat-3", .time_ms = 800},
                {.name = "end", .time_ms = duration_ms},
            },
    };
}

} // namespace

TEST_CASE("cinematic controller synchronizes across pause, mute, speed change, and seek without "
          "playhead jumps or duplicate markers",
          "[cinematic][av-sync]")
{
    CinematicPlaybackController controller(make_config(1000, true, 1000));
    std::vector<std::size_t> emitted;
    const auto collect = [&](const CinematicSyncDirective& d) {
        emitted.insert(emitted.end(), d.crossed_markers.begin(), d.crossed_markers.end());
    };

    // Start under Audio master clock at 1.0x.
    auto d = controller.advance(50.0, {.active = true, .position_ms = 50.0});
    CHECK(d.master_clock == CinematicMasterClock::Audio);
    CHECK(d.position_ms == Catch::Approx(50.0));
    CHECK_FALSE(d.audio_should_pause);
    CHECK_FALSE(d.audio_should_mute);
    CHECK_FALSE(d.completed);
    collect(d);
    CHECK(emitted == std::vector<std::size_t>{0});

    // Advance past beat-1 (200 ms) on audio clock.
    d = controller.advance(160.0, {.active = true, .position_ms = 210.0});
    CHECK(d.master_clock == CinematicMasterClock::Audio);
    CHECK(d.position_ms == Catch::Approx(210.0));
    collect(d);
    CHECK(emitted == std::vector<std::size_t>{0, 1});

    // Gameplay pause freezes both picture and audio without playhead jump or duplicate markers.
    controller.set_gameplay_paused(true);
    d = controller.advance(100.0, {.active = true, .position_ms = 210.0});
    CHECK(d.audio_should_pause);
    CHECK(d.position_ms == Catch::Approx(210.0));
    CHECK(d.crossed_markers.empty());
    d = controller.advance(100.0, {.active = true, .position_ms = 210.0});
    CHECK(d.position_ms == Catch::Approx(210.0));
    CHECK(d.crossed_markers.empty());

    // Resume from gameplay pause continues smoothly from 210 ms.
    controller.set_gameplay_paused(false);
    d = controller.advance(40.0, {.active = true, .position_ms = 250.0});
    CHECK_FALSE(d.audio_should_pause);
    CHECK(d.master_clock == CinematicMasterClock::Audio);
    CHECK(d.position_ms == Catch::Approx(250.0));
    CHECK(d.crossed_markers.empty());

    // Mute toggles master clock to Gameplay without playhead jump.
    controller.set_muted(true);
    d = controller.advance(100.0, {.active = true, .position_ms = 250.0});
    CHECK(d.master_clock == CinematicMasterClock::Gameplay);
    CHECK(d.audio_should_mute);
    CHECK(d.position_ms == Catch::Approx(350.0));
    CHECK(d.crossed_markers.empty());

    // Unmute requests an audio resync seek to the live visual playhead and holds gameplay
    // progression until the seek settles, without jumping the playhead.
    controller.set_muted(false);
    d = controller.advance(20.0, {.active = true, .position_ms = 250.0});
    CHECK(d.seek_audio_ms == std::optional<std::uint64_t>{350});
    CHECK(d.position_ms == Catch::Approx(370.0));
    CHECK(d.master_clock == CinematicMasterClock::Gameplay);
    controller.mark_audio_seek_settled();
    d = controller.advance(30.0, {.active = true, .position_ms = 400.0});
    CHECK(d.master_clock == CinematicMasterClock::Audio);
    CHECK(d.position_ms == Catch::Approx(400.0));
    CHECK(d.crossed_markers.empty());

    // Speed change to 2.0x mutes & pauses audio, switches to Gameplay clock, crosses beat-2 (500
    // ms) once.
    REQUIRE(controller.set_speed(2.0));
    d = controller.advance(75.0, {.active = true, .position_ms = 400.0});
    CHECK(d.master_clock == CinematicMasterClock::Gameplay);
    CHECK(d.audio_should_mute);
    CHECK(d.audio_should_pause);
    CHECK(d.position_ms == Catch::Approx(550.0));
    collect(d);
    CHECK(emitted == std::vector<std::size_t>{0, 1, 2});

    // Return to 1.0x seeks audio to 550 ms and resumes Audio master without jump or duplicates.
    REQUIRE(controller.set_speed(1.0));
    d = controller.advance(25.0, {.active = true, .position_ms = 400.0});
    CHECK(d.seek_audio_ms == std::optional<std::uint64_t>{550});
    CHECK(d.position_ms == Catch::Approx(575.0));
    controller.mark_audio_seek_settled();
    d = controller.advance(25.0, {.active = true, .position_ms = 600.0});
    CHECK(d.master_clock == CinematicMasterClock::Audio);
    CHECK(d.position_ms == Catch::Approx(600.0));
    CHECK(d.crossed_markers.empty());

    // Seek forward to 850 ms skips beat-3 (800 ms) without firing it, requests audio seek, and
    // still fires end (1000 ms) on natural forward completion.
    controller.seek(850.0);
    d = controller.advance(25.0, {.active = true, .position_ms = 600.0});
    CHECK(d.seek_audio_ms == std::optional<std::uint64_t>{850});
    CHECK(d.position_ms == Catch::Approx(875.0));
    CHECK(d.crossed_markers.empty());
    controller.mark_audio_seek_settled();

    d = controller.advance(125.0, {.active = true, .position_ms = 1000.0});
    CHECK(d.completed);
    CHECK(d.stop_audio);
    CHECK(d.position_ms == Catch::Approx(1000.0));
    collect(d);
    CHECK(emitted == std::vector<std::size_t>{0, 1, 2, 4});
}

TEST_CASE("cinematic controller enforces drift deadband, soft slew, and hard resync monotonically",
          "[cinematic][av-sync]")
{
    CinematicPlaybackController controller(make_config(2000, true, 2000));

    // Seed at 500 ms.
    auto d = controller.advance(500.0, {.active = true, .position_ms = 500.0});
    CHECK(d.position_ms == Catch::Approx(500.0));

    // Small drift within 15 ms deadband (expected 510 ms, audio 498 ms -> drift -12 ms; never moves
    // backward below 500 ms).
    d = controller.advance(10.0, {.active = true, .position_ms = 498.0});
    CHECK(d.position_ms == Catch::Approx(500.0));
    CHECK_FALSE(d.seek_audio_ms.has_value());

    // Small forward drift within 15 ms deadband tracks smoothly without seek.
    d = controller.advance(10.0, {.active = true, .position_ms = 510.0});
    CHECK(d.position_ms == Catch::Approx(510.0));
    CHECK_FALSE(d.seek_audio_ms.has_value());

    // Moderate positive drift in (15 ms, 80 ms] slews partway toward audio without snapping.
    d = controller.advance(16.0, {.active = true, .position_ms = 560.0});
    CHECK(d.position_ms > 510.0);
    CHECK(d.position_ms < 560.0);
    CHECK_FALSE(d.seek_audio_ms.has_value());

    // Large forward drift (> 80 ms) snaps forward to resync immediately.
    d = controller.advance(16.0, {.active = true, .position_ms = 750.0});
    CHECK(d.position_ms == Catch::Approx(750.0));

    // Large backward audio lag (> 80 ms behind visual) never rewinds visual; advances monotonically
    // and requests audio seek to the live visual playhead (766 ms).
    d = controller.advance(16.0, {.active = true, .position_ms = 600.0});
    CHECK(d.position_ms == Catch::Approx(766.0));
    REQUIRE(d.seek_audio_ms.has_value());
    CHECK(*d.seek_audio_ms == 766);
}

TEST_CASE("cinematic controller handles silent sources, shorter audio tails, and Web autoplay "
          "unlock recovery",
          "[cinematic][av-sync]")
{
    SECTION("silent source uses gameplay clock and completes at exact duration")
    {
        CinematicPlaybackController controller(make_config(500, false));
        auto d = controller.advance(200.0, {.output_suspended = true});
        CHECK(d.master_clock == CinematicMasterClock::Gameplay);
        CHECK_FALSE(d.autoplay_blocked);
        CHECK(d.position_ms == Catch::Approx(200.0));
        CHECK_FALSE(d.completed);

        d = controller.advance(300.0, {.output_suspended = true});
        CHECK(d.completed);
        CHECK(d.position_ms == Catch::Approx(500.0));
    }

    SECTION("audio stream finishing earlier than picture falls back to gameplay clock cleanly")
    {
        CinematicPlaybackController controller(make_config(1000, true, 600));
        auto d = controller.advance(550.0, {.active = true, .position_ms = 550.0});
        CHECK(d.master_clock == CinematicMasterClock::Audio);
        CHECK(d.position_ms == Catch::Approx(550.0));

        // Audio stream finishes at 600 ms while picture continues to 1000 ms.
        d = controller.advance(100.0, {.active = false, .position_ms = std::nullopt});
        CHECK(d.master_clock == CinematicMasterClock::Gameplay);
        CHECK(d.position_ms == Catch::Approx(650.0));
        CHECK_FALSE(d.completed);

        d = controller.advance(350.0, {.active = false, .position_ms = std::nullopt});
        CHECK(d.completed);
        CHECK(d.position_ms == Catch::Approx(1000.0));
    }

    SECTION("Web autoplay block holds audible playback until audio output resumes")
    {
        CinematicPlaybackController controller(make_config(1000, true, 1000));
        auto d = controller.advance(100.0,
                                    {.active = true, .position_ms = 0.0, .output_suspended = true});
        CHECK(d.autoplay_blocked);
        CHECK(d.audio_should_pause);
        CHECK(d.position_ms == Catch::Approx(0.0));
        CHECK(d.crossed_markers.empty());

        // User gesture unlocks WebAudio output -> starts picture and audio together.
        d = controller.advance(50.0,
                               {.active = true, .position_ms = 50.0, .output_suspended = false});
        CHECK_FALSE(d.autoplay_blocked);
        CHECK_FALSE(d.audio_should_pause);
        CHECK(d.master_clock == CinematicMasterClock::Audio);
        CHECK(d.position_ms == Catch::Approx(50.0));
        CHECK(d.crossed_markers == std::vector<std::size_t>{0});
    }

    SECTION("rejects non-positive or non-finite speeds")
    {
        CinematicPlaybackController controller(make_config(1000, true, 1000));
        CHECK_FALSE(controller.set_speed(0.0));
        CHECK_FALSE(controller.set_speed(-1.0));
        CHECK_FALSE(controller.set_speed(std::numeric_limits<double>::quiet_NaN()));
        CHECK_FALSE(controller.set_speed(std::numeric_limits<double>::infinity()));
        CHECK(controller.speed() == Catch::Approx(1.0));
    }
}

TEST_CASE("cinematic framing computes Fit, Fill, Stretch, and custom screen rectangles across "
          "aspect ratios",
          "[cinematic][framing]")
{
    // 16:9 video (1920x1080) inside 4:3 canvas (1200x900) -> letterboxed top/bottom.
    const auto fit_letterbox =
        compute_cinematic_quad(1200.0f, 900.0f, 1920, 1080, CinematicFitMode::Fit);
    CHECK(fit_letterbox.rect.x == Catch::Approx(0.0f));
    CHECK(fit_letterbox.rect.width == Catch::Approx(1200.0f));
    CHECK(fit_letterbox.rect.height == Catch::Approx(675.0f));
    CHECK(fit_letterbox.rect.y == Catch::Approx(112.5f));
    CHECK(fit_letterbox.uv.x == Catch::Approx(0.0f));
    CHECK(fit_letterbox.uv.y == Catch::Approx(0.0f));
    CHECK(fit_letterbox.uv.width == Catch::Approx(1.0f));
    CHECK(fit_letterbox.uv.height == Catch::Approx(1.0f));

    // 4:3 video (1200x900) inside 16:9 canvas (1920x1080) -> pillarboxed left/right.
    const auto fit_pillarbox =
        compute_cinematic_quad(1920.0f, 1080.0f, 1200, 900, CinematicFitMode::Fit);
    CHECK(fit_pillarbox.rect.y == Catch::Approx(0.0f));
    CHECK(fit_pillarbox.rect.height == Catch::Approx(1080.0f));
    CHECK(fit_pillarbox.rect.width == Catch::Approx(1440.0f));
    CHECK(fit_pillarbox.rect.x == Catch::Approx(240.0f));

    // Fill (cover): 16:9 video in 4:3 canvas crops left/right UVs symmetrically.
    const auto fill_wide =
        compute_cinematic_quad(1200.0f, 900.0f, 1920, 1080, CinematicFitMode::Fill);
    CHECK(fill_wide.rect.x == Catch::Approx(0.0f));
    CHECK(fill_wide.rect.y == Catch::Approx(0.0f));
    CHECK(fill_wide.rect.width == Catch::Approx(1200.0f));
    CHECK(fill_wide.rect.height == Catch::Approx(900.0f));
    CHECK(fill_wide.uv.width == Catch::Approx(0.75f));
    CHECK(fill_wide.uv.x == Catch::Approx(0.125f));
    CHECK(fill_wide.uv.y == Catch::Approx(0.0f));
    CHECK(fill_wide.uv.height == Catch::Approx(1.0f));

    // Fill (cover): 9:16 portrait video in 16:9 canvas crops top/bottom UVs symmetrically.
    const auto fill_tall =
        compute_cinematic_quad(1920.0f, 1080.0f, 1080, 1920, CinematicFitMode::Fill);
    CHECK(fill_tall.rect.width == Catch::Approx(1920.0f));
    CHECK(fill_tall.rect.height == Catch::Approx(1080.0f));
    CHECK(fill_tall.uv.x == Catch::Approx(0.0f));
    CHECK(fill_tall.uv.width == Catch::Approx(1.0f));
    const double expected_v = (9.0 / 16.0) / (16.0 / 9.0);
    CHECK(fill_tall.uv.height == Catch::Approx(expected_v));
    CHECK(fill_tall.uv.y == Catch::Approx((1.0 - expected_v) * 0.5));

    // Stretch fills destination ignoring aspect ratio.
    const auto stretch =
        compute_cinematic_quad(1200.0f, 900.0f, 1920, 1080, CinematicFitMode::Stretch);
    CHECK(stretch.rect.x == Catch::Approx(0.0f));
    CHECK(stretch.rect.y == Catch::Approx(0.0f));
    CHECK(stretch.rect.width == Catch::Approx(1200.0f));
    CHECK(stretch.rect.height == Catch::Approx(900.0f));
    CHECK(stretch.uv.width == Catch::Approx(1.0f));
    CHECK(stretch.uv.height == Catch::Approx(1.0f));

    // Custom screen rectangle: 16:9 video Fit inside {0.25, 0.25, 0.5, 0.5} of 1000x1000 canvas.
    const std::optional<CinematicNormalizedRect> custom{
        CinematicNormalizedRect{0.25f, 0.25f, 0.5f, 0.5f}};
    const auto fit_custom =
        compute_cinematic_quad(1000.0f, 1000.0f, 1920, 1080, CinematicFitMode::Fit, custom);
    CHECK(fit_custom.rect.x == Catch::Approx(250.0f));
    CHECK(fit_custom.rect.width == Catch::Approx(500.0f));
    CHECK(fit_custom.rect.height == Catch::Approx(500.0f * 9.0f / 16.0f));
    CHECK(fit_custom.rect.y == Catch::Approx(250.0f + (500.0f - fit_custom.rect.height) * 0.5f));
}

TEST_CASE("cinematic options validate colors, target rects, and skip policy matrix",
          "[cinematic][skip]")
{
    CHECK(valid_cinematic_target_rect({0.0f, 0.0f, 1.0f, 1.0f}));
    CHECK(valid_cinematic_target_rect({0.1f, 0.2f, 0.5f, 0.6f}));
    CHECK_FALSE(valid_cinematic_target_rect({0.6f, 0.0f, 0.5f, 1.0f}));
    CHECK_FALSE(valid_cinematic_target_rect({-0.1f, 0.0f, 0.5f, 0.5f}));
    CHECK_FALSE(valid_cinematic_target_rect({0.0f, 0.0f, 0.0f, 0.5f}));

    const auto rgb = parse_cinematic_color("#ff8000");
    REQUIRE(rgb.has_value());
    CHECK(rgb->r == Catch::Approx(1.0f));
    CHECK(rgb->g == Catch::Approx(128.0f / 255.0f));
    CHECK(rgb->b == Catch::Approx(0.0f));
    CHECK(rgb->a == Catch::Approx(1.0f));
    const auto rgba = parse_cinematic_color("#00000080");
    REQUIRE(rgba.has_value());
    CHECK(rgba->a == Catch::Approx(128.0f / 255.0f));
    CHECK_FALSE(parse_cinematic_color("black").has_value());
    CHECK_FALSE(parse_cinematic_color("#1234").has_value());

    // Skip policy matrix with player controls allowed.
    CHECK(cinematic_skip_permitted(CinematicSkipPolicy::Always, true, false));
    CHECK(cinematic_skip_permitted(CinematicSkipPolicy::Always, true, true));
    CHECK_FALSE(cinematic_skip_permitted(CinematicSkipPolicy::AfterViewed, true, false));
    CHECK(cinematic_skip_permitted(CinematicSkipPolicy::AfterViewed, true, true));
    CHECK_FALSE(cinematic_skip_permitted(CinematicSkipPolicy::Never, true, false));
    CHECK_FALSE(cinematic_skip_permitted(CinematicSkipPolicy::Never, true, true));

    // Disabling player controls suppresses skipping under every policy.
    CHECK_FALSE(cinematic_skip_permitted(CinematicSkipPolicy::Always, false, true));
    CHECK_FALSE(cinematic_skip_permitted(CinematicSkipPolicy::AfterViewed, false, true));
    CHECK_FALSE(cinematic_skip_permitted(CinematicSkipPolicy::Never, false, true));
}

TEST_CASE("cinematic controller supports transport, clip-relative range, loop wraps, and speed "
          "bounds (#890)",
          "[cinematic][av-sync][controls]")
{
    CinematicPlaybackController controller(make_config(1000, true, 1000));

    // Reject non-positive, NaN, infinite, or > 64x speeds without changing state.
    CHECK_FALSE(controller.set_speed(0.0));
    CHECK_FALSE(controller.set_speed(-1.0));
    CHECK_FALSE(controller.set_speed(65.0));
    CHECK_FALSE(controller.set_speed(std::numeric_limits<double>::infinity()));
    CHECK(controller.speed() == Catch::Approx(1.0));

    // Trim to [200, 600] (clip duration 400 ms); position resets to source 200 (clip 0).
    CHECK_FALSE(controller.set_range(500, 500));
    CHECK_FALSE(controller.set_range(100, 1200));
    REQUIRE(controller.set_range(200, 600));
    CHECK(controller.clip_duration_ms() == 400);
    CHECK(controller.clip_position_ms() == Catch::Approx(0.0));
    CHECK(controller.position_ms() == Catch::Approx(200.0));

    // Clip-relative seek to 150 ms maps to source 350 ms; out-of-range seek is rejected.
    CHECK_FALSE(controller.seek_clip(-1.0));
    CHECK_FALSE(controller.seek_clip(401.0));
    REQUIRE(controller.seek_clip(150.0));
    CHECK(controller.clip_position_ms() == Catch::Approx(150.0));
    CHECK(controller.position_ms() == Catch::Approx(350.0));

    // Transport pause freezes picture and audio independently from gameplay pause.
    controller.pause();
    CHECK(controller.paused());
    auto d = controller.advance(100.0, {.active = true, .position_ms = 350.0});
    CHECK(d.audio_should_pause);
    CHECK(d.position_ms == Catch::Approx(350.0));

    // Gameplay pause + unpause preserves transport pause until explicit resume.
    controller.set_gameplay_paused(true);
    controller.set_gameplay_paused(false);
    CHECK(controller.paused());
    d = controller.advance(50.0, {.active = true, .position_ms = 350.0});
    CHECK(d.audio_should_pause);
    CHECK(d.position_ms == Catch::Approx(350.0));

    // Resume requests audio alignment and advances past beat-2 (source 500 = clip 300).
    controller.resume();
    CHECK_FALSE(controller.paused());
    d = controller.advance(160.0, {.active = true, .position_ms = 350.0});
    CHECK(d.seek_audio_ms == std::optional<std::uint64_t>{350});
    CHECK(d.position_ms == Catch::Approx(510.0));
    CHECK(d.crossed_markers == std::vector<std::size_t>{2});
    controller.mark_audio_seek_settled();

    // Enabling loop wraps smoothly across range end (600 ms -> 200 ms), increments loop_count,
    // and requests an audio seek back into the trimmed range.
    controller.set_loop(true);
    d = controller.advance(150.0, {.active = true, .position_ms = 660.0});
    CHECK_FALSE(d.completed);
    CHECK(controller.loop_count() == 1);
    CHECK(controller.position_ms() == Catch::Approx(260.0));
    CHECK(controller.clip_position_ms() == Catch::Approx(60.0));
    CHECK(d.seek_audio_ms == std::optional<std::uint64_t>{260});
    // beat-1 at source 200 (clip 0) fires on the new loop iteration.
    CHECK(d.crossed_markers == std::vector<std::size_t>{1});

    // Stop resets to clip 0 (source 200), holds stopped/paused, and pauses audio.
    controller.stop();
    CHECK(controller.stopped());
    CHECK(controller.paused());
    CHECK(controller.clip_position_ms() == Catch::Approx(0.0));
    CHECK(controller.position_ms() == Catch::Approx(200.0));
    d = controller.advance(100.0, {.active = true, .position_ms = 200.0});
    CHECK(d.audio_should_pause);
    CHECK(d.position_ms == Catch::Approx(200.0));

    // Restart clears stopped/paused and resumes playback from clip 0 with audio seek.
    controller.restart();
    CHECK_FALSE(controller.stopped());
    CHECK_FALSE(controller.paused());
    d = controller.advance(50.0, {.active = true, .position_ms = 200.0});
    CHECK_FALSE(d.audio_should_pause);
    CHECK(d.seek_audio_ms == std::optional<std::uint64_t>{200});
    CHECK(d.position_ms == Catch::Approx(250.0));
}

TEST_CASE("cinematic controller restores saved playback without replaying markers (#891)",
          "[cinematic][controls]")
{
    const auto saved = [](double time_ms) {
        CinematicPlaybackState state;
        state.transport.time_ms = time_ms;
        return state;
    };

    SECTION("position, range, speed, loop count and pause return together")
    {
        CinematicPlaybackController controller(make_config(1000, true, 1000));
        auto state = saved(150.0);
        state.transport.range = StageMotionRange{200, 700};
        state.transport.speed = 0.5;
        state.transport.loop = true;
        state.transport.paused = true;
        state.loop_count = 3;
        REQUIRE(controller.restore(state));
        auto d = controller.advance(100.0, {.active = true, .position_ms = 0.0});
        CHECK(d.position_ms == Catch::Approx(350.0));
        CHECK(d.audio_should_pause);
        CHECK(d.crossed_markers.empty());
        controller.resume();
        // beat-1 (200) is behind the restored position; beat-2 (500) is still ahead.
        std::vector<std::size_t> emitted;
        for (int step = 0; step < 4; ++step) {
            d = controller.advance(100.0, {.active = false});
            emitted.insert(emitted.end(), d.crossed_markers.begin(), d.crossed_markers.end());
        }
        CHECK(d.position_ms == Catch::Approx(550.0));
        CHECK(emitted == std::vector<std::size_t>{2});
        CHECK(controller.loop_count() == 3);
    }

    SECTION("restored sound is sought to the picture before it is audible")
    {
        CinematicPlaybackController controller(make_config(1000, true, 1000));
        REQUIRE(controller.restore(saved(400.0)));
        const auto d = controller.advance(0.0, {.active = true, .position_ms = 0.0});
        REQUIRE(d.seek_audio_ms);
        CHECK(*d.seek_audio_ms == 400);
        CHECK(d.position_ms == Catch::Approx(400.0));
    }

    SECTION("a shorter localized picture clamps the range and rejects one beyond it")
    {
        CinematicPlaybackController controller(make_config(500, false));
        auto state = saved(450.0);
        state.transport.range = StageMotionRange{200, 700};
        REQUIRE(controller.restore(state));
        CHECK(controller.advance(0.0, {}).position_ms == Catch::Approx(500.0));
        state.transport.range = StageMotionRange{600, 700};
        state.transport.time_ms = 10.0;
        CHECK_FALSE(controller.restore(state));
    }

    SECTION("stopped playback stays stopped and malformed state is rejected")
    {
        CinematicPlaybackController controller(make_config(1000, false));
        auto state = saved(0.0);
        state.transport.stopped = state.transport.paused = true;
        REQUIRE(controller.restore(state));
        CHECK(controller.stopped());
        CHECK(controller.advance(100.0, {}).position_ms == Catch::Approx(0.0));
        state.transport.time_ms = 5.0;
        CHECK_FALSE(controller.restore(state));
        state = saved(10.0);
        state.transport.speed = 0.0;
        CHECK_FALSE(controller.restore(state));
        CHECK_FALSE(controller.restore(saved(-1.0)));
    }
}

TEST_CASE("a soundtrack shorter than its picture stays silent until the loop wraps",
          "[cinematic][av-sync]")
{
    CinematicPlaybackController controller(make_config(1000, true, 600));
    controller.set_loop(true);
    auto d = controller.advance(550.0, {.active = true, .position_ms = 550.0});
    CHECK_FALSE(d.audio_should_pause);
    (void)controller.advance(100.0, {.active = false});
    d = controller.advance(50.0, {.active = false});
    CHECK(d.audio_should_pause);
    CHECK_FALSE(d.seek_audio_ms);
    d = controller.advance(350.0, {.active = false});
    CHECK(d.position_ms == Catch::Approx(50.0));
    CHECK_FALSE(d.audio_should_pause);
    REQUIRE(d.seek_audio_ms);
    CHECK(*d.seek_audio_ms == 50);
}

} // namespace noveltea::core::test
