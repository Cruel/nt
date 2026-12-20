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

} // namespace noveltea::core::test
