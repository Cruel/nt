#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/json_access.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"

#include <catch2/catch_approx.hpp>

namespace noveltea::script::test {
using namespace runtime_session_fixture;

TEST_CASE("blocking Scene play-video defers saves until next checkpoint, restores to replay "
          "movie, and recovers safely from failure",
          "[cinematic]")
{
    std::optional<std::uint64_t> video_duration = 800;
    Fixture fixture(
        "scene-program.json", {},
        [](jsoncons::json& document) {
            document["resources"]["assets"].push_back(
                jsoncons::json::object({{"id", "intro-video"},
                                        {"kind", "video"},
                                        {"path", "assets/video/intro.mp4"},
                                        {"aliases", jsoncons::json::array()}}));
            auto& opening = document["definitions"]["scenes"][1];
            REQUIRE(opening["id"] == "opening");
            opening["program"]["events"] = scene_events(jsoncons::json::array(
                {set_global_property_instruction("before-movie", "count", 2),
                 jsoncons::json::object(
                     {{"id", "wait-before"}, {"kind", "wait-input"}, {"skippable", false}}),
                 jsoncons::json::object(
                     {{"id", "play-intro"},
                      {"kind", "play-video"},
                      {"owner", "invocation"},
                      {"video", jsoncons::json::object({{"kind", "asset"}, {"id", "intro-video"}})},
                      {"audioSource", "embedded"},
                      {"volume", 1.0},
                      {"muted", false},
                      {"backgroundAudioMix", "pause"},
                      {"waitForCompletion", true},
                      {"fit", "fit"},
                      {"targetRect", jsoncons::json::null()},
                      {"background", "#000000"},
                      {"skipPolicy", "always"},
                      {"allowPlayerControls", true},
                      {"order", 0}}),
                 set_global_property_instruction("after-movie", "count", 9),
                 jsoncons::json::object(
                     {{"id", "wait-after"}, {"kind", "wait-input"}, {"skippable", false}})}));
            document["flowPrediction"] = nullptr;
        },
        {},
        [&](const core::AssetId& id, std::string_view) -> std::optional<std::uint64_t> {
            return id.text() == "intro-video" ? video_duration : std::nullopt;
        });
    fixture.presentation.install_barrier_on_presentation_accept = true;

    const auto count = make_id<core::PropertyIdTag>("count");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{2}});
    REQUIRE(fixture.session->checkpoint_service().latest_checkpoint());
    const auto pre_movie_checkpoint =
        fixture.session->checkpoint_service().latest_checkpoint()->encoded_save;
    const auto pre_slot = core::TypedSaveSlotId::manual(31);
    REQUIRE(
        dispatch_settled(*fixture.session, core::SaveRuntimeInput{pre_slot}).diagnostics.empty());

    // Advance from pre-movie checkpoint into blocking play-video.
    auto played = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    REQUIRE(played.diagnostics.empty());
    REQUIRE(fixture.presentation.presentation_operations.size() == 1);
    const auto* op =
        fixture.presentation.presentation_operations.back().get_if<core::PlayVideoOperation>();
    REQUIRE(op != nullptr);
    CHECK(op->video.text() == "intro-video");
    CHECK(op->background_audio_mix == core::compiled::CinematicBackgroundAudioMix::Pause);
    CHECK(op->common.duration == std::chrono::milliseconds{800});
    CHECK(op->common.skippable);
    CHECK(op->presentation.fit == core::CinematicFitMode::Fit);
    CHECK_FALSE(op->presentation.target_rect.has_value());
    REQUIRE(op->presentation.background.has_value());
    CHECK(op->presentation.skip_policy == core::CinematicSkipPolicy::Always);
    CHECK(op->presentation.allow_player_controls);
    CHECK(std::holds_alternative<core::ScenePresentationOwner>(op->owner));
    REQUIRE(op->completion.has_value());

    // Blocking play-video holds CausalBarrier preventing checkpoint capture.
    CHECK(fixture.session->dispatch(core::FastForwardInput{}).disposition ==
          runtime::RuntimeInputDisposition::Unhandled);
    CHECK_FALSE(fixture.session->checkpoint_service().readiness().can_capture());
    CHECK(std::any_of(
        fixture.session->checkpoint_service().readiness().issues.begin(),
        fixture.session->checkpoint_service().readiness().issues.end(), [](const auto& issue) {
            return issue.reason == core::CheckpointReadinessReason::PresentationBarrierActive;
        }));

    // Save requests during blocking playback defer autosave and retain the preceding checkpoint.
    const auto mid_slot = core::TypedSaveSlotId::manual(32);
    REQUIRE(fixture.session->dispatch(core::SaveRuntimeInput{mid_slot}).diagnostics.empty());
    CHECK(fixture.saves.read_slot(mid_slot).value() == pre_movie_checkpoint);
    REQUIRE(fixture.session->dispatch(core::SaveRuntimeInput{core::TypedSaveSlotId::autosave()})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().pending_deferred_autosave());

    // Completing playback clears the barrier, executes after-movie, reaches wait-after checkpoint,
    // and flushes the deferred autosave.
    const auto op_id = op->common.id;
    const auto op_completion = *op->completion;
    fixture.presentation.status = {core::CheckpointStatusRevision::from_number(10), {}};
    auto completed = fixture.session->dispatch(core::RuntimeInputMessage{
        core::CompletePresentationInput{op_id, op_completion.owner, op_completion.blocker}});
    REQUIRE(completed.diagnostics.empty());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});
    CHECK_FALSE(fixture.session->checkpoint_service().pending_deferred_autosave());
    const auto autosaved = fixture.saves.read_slot(core::TypedSaveSlotId::autosave());
    REQUIRE(autosaved.has_value());
    CHECK(autosaved.value() != pre_movie_checkpoint);

    // Restoring the preceding checkpoint starts the movie again cleanly.
    fixture.presentation.presentation_operations.clear();
    commit_load_candidate(fixture, pre_slot);
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{2}});
    auto replayed = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    REQUIRE(replayed.diagnostics.empty());
    REQUIRE(fixture.presentation.presentation_operations.size() == 1);
    const auto* replay_op =
        fixture.presentation.presentation_operations.back().get_if<core::PlayVideoOperation>();
    REQUIRE(replay_op != nullptr);
    REQUIRE(replay_op->completion.has_value());

    // Runtime playback failure surfaces a warning diagnostic and resolves the Scene caller safely.
    const auto replay_id = replay_op->common.id;
    const auto replay_completion = *replay_op->completion;
    fixture.presentation.status = {core::CheckpointStatusRevision::from_number(20), {}};
    auto failed = fixture.session->dispatch(core::RuntimeInputMessage{core::CancelPresentationInput{
        replay_id, replay_completion.owner, replay_completion.blocker,
        core::Diagnostic{.code = "presentation.cinematic_playback_failed",
                         .message = "Simulated decode failure"}}});
    CHECK(diagnostics_have_code(failed.diagnostics, "presentation.cinematic_playback_failed"));
    CHECK_FALSE(fixture.session->presentation_state().execution_fault().has_value());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});

    // Missing prepared media surfaces failure immediately and advances safely without stranding.
    fixture.presentation.presentation_operations.clear();
    commit_load_candidate(fixture, pre_slot);
    video_duration.reset();
    auto missing = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(diagnostics_have_code(missing.diagnostics, "presentation.cinematic_playback_failed"));
    CHECK(fixture.presentation.presentation_operations.empty());
    CHECK_FALSE(fixture.session->presentation_state().execution_fault().has_value());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});
}

TEST_CASE("Lua noveltea.presentation.play_video defaults to blocking Scene Invocation and "
          "resolves completion and failure cleanly",
          "[cinematic]")
{
    const auto run_lua_case = [](bool fail_playback) {
        Fixture fixture(
            "scene-program.json", {},
            [](jsoncons::json& document) {
                document["resources"]["assets"].push_back(
                    jsoncons::json::object({{"id", "intro-video"},
                                            {"kind", "video"},
                                            {"path", "assets/video/intro.mp4"},
                                            {"aliases", jsoncons::json::array()},
                                            {"cinematic", true}}));
                auto& opening = document["definitions"]["scenes"][1];
                REQUIRE(opening["id"] == "opening");
                opening["program"]["events"] = scene_events(jsoncons::json::array(
                    {jsoncons::json::object(
                         {{"id", "lua-play"},
                          {"kind", "run-lua"},
                          {"autosaveSafePoint", false},
                          {"mayYield", true},
                          {"source", "local ok, err, outcome = "
                                     "noveltea.presentation.play_video('intro-video')\n"
                                     "if ok and err == nil and outcome == 'completed' then\n"
                                     "  assert(Game.set_prop('count', 11))\n"
                                     "elseif (not ok) and err ~= nil and outcome == 'failed' then\n"
                                     "  assert(Game.set_prop('count', 13))\n"
                                     "else\n"
                                     "  error('unexpected outcome: ' .. tostring(outcome))\n"
                                     "end\n"}}),
                     jsoncons::json::object(
                         {{"id", "wait-end"}, {"kind", "wait-input"}, {"skippable", false}})}));
                document["flowPrediction"] = nullptr;
            },
            {},
            [](const core::AssetId& id, std::string_view) -> std::optional<std::uint64_t> {
                return id.text() == "intro-video" ? std::optional<std::uint64_t>{600}
                                                  : std::nullopt;
            });
        fixture.presentation.install_barrier_on_presentation_accept = true;

        const auto count = make_id<core::PropertyIdTag>("count");
        auto started =
            fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
        REQUIRE(started.diagnostics.empty());
        REQUIRE(fixture.presentation.presentation_operations.size() == 1);
        const auto* op =
            fixture.presentation.presentation_operations.back().get_if<core::PlayVideoOperation>();
        REQUIRE(op != nullptr);
        CHECK(op->video.text() == "intro-video");
        CHECK(op->background_audio_mix == core::compiled::CinematicBackgroundAudioMix::Pause);
        CHECK(std::holds_alternative<core::ScenePresentationOwner>(op->owner));
        REQUIRE(op->completion.has_value());
        CHECK_FALSE(fixture.session->checkpoint_service().readiness().can_capture());

        const auto op_id = op->common.id;
        const auto op_completion = *op->completion;
        fixture.presentation.status = {core::CheckpointStatusRevision::from_number(10), {}};
        if (fail_playback) {
            auto failed =
                fixture.session->dispatch(core::RuntimeInputMessage{core::CancelPresentationInput{
                    op_id, op_completion.owner, op_completion.blocker,
                    core::Diagnostic{.code = "presentation.cinematic_playback_failed",
                                     .message = "Simulated Lua playback failure"}}});
            CHECK(diagnostics_have_code(failed.diagnostics,
                                        "presentation.cinematic_playback_failed"));
            CHECK_FALSE(fixture.session->presentation_state().execution_fault().has_value());
            CHECK(fixture.session->gateway().global_property(count).value() ==
                  core::RuntimeValue{std::int64_t{13}});
        } else {
            auto completed =
                fixture.session->dispatch(core::RuntimeInputMessage{core::CompletePresentationInput{
                    op_id, op_completion.owner, op_completion.blocker}});
            REQUIRE(completed.diagnostics.empty());
            CHECK(fixture.session->gateway().global_property(count).value() ==
                  core::RuntimeValue{std::int64_t{11}});
        }
    };

    run_lua_case(false);
    run_lua_case(true);
}

TEST_CASE("Lua play_video passes external audio, mix policy, volume, mute and queues runtime "
          "controls",
          "[cinematic]")
{
    Fixture fixture(
        "scene-program.json", {},
        [](jsoncons::json& document) {
            document["resources"]["assets"].push_back(
                jsoncons::json::object({{"id", "intro-video"},
                                        {"kind", "video"},
                                        {"path", "assets/video/intro.mp4"},
                                        {"aliases", jsoncons::json::array()},
                                        {"cinematic", true}}));
            document["resources"]["assets"].push_back(
                jsoncons::json::object({{"id", "intro-dub"},
                                        {"kind", "audio"},
                                        {"path", "assets/audio/intro-dub.flac"},
                                        {"aliases", jsoncons::json::array()}}));
            auto& opening = document["definitions"]["scenes"][1];
            REQUIRE(opening["id"] == "opening");
            opening["program"]["events"] = scene_events(jsoncons::json::array(
                {jsoncons::json::object(
                     {{"id", "lua-play"},
                      {"kind", "run-lua"},
                      {"autosaveSafePoint", false},
                      {"mayYield", true},
                      {"source",
                       "local ok, err, outcome = noveltea.presentation.play_video('intro-video', "
                       "{wait = false, audio_source = 'external', audio_asset = 'intro-dub', "
                       "volume = 0.5, muted = true, background_audio_mix = 'duck'})\n"
                       "assert(ok and err == nil and outcome == 'started')\n"
                       "assert(noveltea.presentation.set_video_volume(0.85, 'intro-video'))\n"
                       "assert(noveltea.presentation.set_video_muted(false, 'intro-video'))\n"}}),
                 jsoncons::json::object(
                     {{"id", "wait-end"}, {"kind", "wait-input"}, {"skippable", false}})}));
            document["flowPrediction"] = nullptr;
        },
        {},
        [](const core::AssetId& id, std::string_view) -> std::optional<std::uint64_t> {
            return id.text() == "intro-video" ? std::optional<std::uint64_t>{600} : std::nullopt;
        });

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(fixture.presentation.presentation_operations.size() == 1);
    const auto* op =
        fixture.presentation.presentation_operations.back().get_if<core::PlayVideoOperation>();
    REQUIRE(op != nullptr);
    CHECK(op->audio_source == core::compiled::CinematicAudioSource::External);
    REQUIRE(op->audio_asset.has_value());
    CHECK(op->audio_asset->text() == "intro-dub");
    CHECK(op->volume == Catch::Approx(0.5));
    CHECK(op->muted == true);
    CHECK(op->background_audio_mix == core::compiled::CinematicBackgroundAudioMix::Duck);
    const auto controls = fixture.session->take_cinematic_controls();
    REQUIRE(controls.size() == 2);
    CHECK(controls[0].kind == runtime::CinematicControlKind::SetVolume);
    CHECK(controls[0].volume == Catch::Approx(0.85f));
    CHECK(controls[0].video == core::AssetId::create("intro-video").value());
    CHECK(controls[1].kind == runtime::CinematicControlKind::SetMuted);
    CHECK(controls[1].muted == false);
}

TEST_CASE(
    "Stage playback waits handle completion, loop, position, marker, conflicts, cancellation, "
    "stop, replacement, skip, and failure")
{
    const auto count = core::PropertyId::create("count").value();
    auto make_stage_wait_fixture = [](const std::string& events_json) {
        return std::make_unique<Fixture>(
            "scene-program.json", runtime::RuntimeBudgetConfiguration{},
            [&](jsoncons::json& document) {
                document["resources"]["animations"] =
                    core::json_access::parse(
                        R"([{"id":"clip","canvas":{"width":64,"height":32},"defaultMotionId":"idle","motions":[{"id":"idle","kind":"sprite-sequence","markers":[{"id":"cue","timeMs":400}],"frames":[{"image":{"kind":"asset","id":"image-main"},"durationMs":1000}]}]}])")
                        .value();
                document["stages"].push_back(core::json_access::parse(R"({
 "id":"clip-stage","space":"canvas-2d","nodes":[{"id":"camera","camera":{"projection":"canvas-2d"}},
 {"id":"screen","bounds":{"x":0,"y":0,"width":64,"height":32},"visual":{"kind":"animation","animation":{"kind":"animation","id":"clip"},"motionId":null,"playback":null}}],
 "outputs":[{"camera":{"compositionInstances":[],"terminal":["camera"]},"target":{"kind":"viewport"}}]})")
                                                 .value());
                document["sessionStages"] =
                    core::json_access::parse(
                        R"([{"slotId":"main","stage":{"kind":"stage","id":"clip-stage"}}])")
                        .value();
                auto& opening = document["definitions"]["scenes"][1];
                opening["program"]["events"] =
                    scene_events(core::json_access::parse(events_json).value());
                opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
                document["flowPrediction"] = nullptr;
            });
    };

    SECTION(
        "Scene Wait for Completion, Wait for Loop, Wait for Position/Marker, and seek resolution")
    {
        auto fixture = make_stage_wait_fixture(R"json([
 {"id":"play-wait-marker","kind":"stage-playback","owner":"runtime-session","target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["screen"]}},"command":{"action":"play"},"wait":{"kind":"marker","marker":"cue","skippable":true}},
 {"id":"wait-complete","kind":"wait-playback","target":{"kind":"stage","owner":"runtime-session","target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["screen"]}}},"wait":{"kind":"completion","skippable":true}},
 {"id":"enable-loop","kind":"stage-playback","owner":"runtime-session","target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["screen"]}},"command":{"action":"set-loop","loop":true},"wait":{"kind":"loop","skippable":true}},
 {"id":"done","kind":"run-lua","autosaveSafePoint":false,"mayYield":false,"source":"assert(Game.set_prop('count', 42))"},
 {"id":"hold","kind":"wait-input","skippable":false}])json");
        auto& pos = fixture->presentation.playback["main"];
        pos.duration_ms = 1000.0;
        pos.loop = false;
        pos.markers = {{.id = "cue", .time_ms = 400.0}};

        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        // Blocked on play-wait-marker (position = 0 < 400).
        CHECK(fixture->session->gateway().global_property(count).value() !=
              core::RuntimeValue{std::int64_t{42}});

        // Seeking across marker resolves the position/marker wait immediately.
        pos.time_ms = 500.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{16}})
                    .diagnostics.empty());
        // Now blocked on wait-complete (position = 500 < 1000).
        CHECK(fixture->session->gateway().global_property(count).value() !=
              core::RuntimeValue{std::int64_t{42}});

        // Reach completion -> advances to enable-loop and blocks on Wait for Loop.
        pos.time_ms = 1000.0;
        pos.completed = true;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{16}})
                    .diagnostics.empty());
        CHECK(pos.loop == true);
        CHECK(fixture->session->gateway().global_property(count).value() !=
              core::RuntimeValue{std::int64_t{42}});

        // Next loop iteration boundary resolves Wait for Loop while keeping playback running.
        pos.loop_count = 1;
        pos.time_ms = 20.0;
        pos.completed = false;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{16}})
                    .diagnostics.empty());
        CHECK_FALSE(pos.paused);
        CHECK_FALSE(pos.stopped);
        CHECK(fixture->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{42}});
    }

    SECTION("Conflict rejection without mutating state, cancel_waits without rewind, stop, "
            "replacement, and skip outcomes in Lua")
    {
        auto fixture = make_stage_wait_fixture(
            R"json([{"id":"pub","kind":"stage-playback","owner":"runtime-session","target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["screen"]}},"command":{"action":"resume"}},{"id":"lua-wait","kind":"run-lua","autosaveSafePoint":false,"mayYield":true,"source":"local h = assert(noveltea.presentation.stage_playback('main',{terminal={'screen'}},{owner='session'}))\nlocal ok_bad, err_bad, out_bad = h:wait_for_loop()\nassert(not ok_bad and err_bad ~= nil and out_bad == 'failed')\nlocal ok1, err1, out1 = h:wait_for_completion()\nassert(ok1 and err1 == nil and out1 == 'cancelled')\nassert(h:set_loop(true))\nlocal ok2, err2, out2 = h:wait_for_loop()\nassert(ok2 and err2 == nil and out2 == 'stopped')\nassert(h:play())\nlocal ok3, err3, out3 = h:wait_for_position(500)\nassert(ok3 and err3 == nil and out3 == 'replaced')\nassert(Game.set_prop('count', 77))\n"},{"id":"hold","kind":"wait-input","skippable":false}])json");
        auto& pos = fixture->presentation.playback["main"];
        pos.duration_ms = 1000.0;
        pos.time_ms = 250.0;
        pos.loop = false;
        pos.markers = {{.id = "cue", .time_ms = 400.0}};

        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());
        // Lua is yielded on wait_for_completion().
        // Attempting set_loop(true) must be rejected without mutating playback!
        StageMotionControl enable_loop = StageMotionLoop{true};
        const core::StageNodeKey key{
            core::StageMountKey{
                core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)},
                core::StageMountSlotId::create("main").value()},
            core::StageNodeAddress{{}, {core::StageNodeId::create("screen").value()}}};
        auto conflict = fixture->session->control_stage_playback(
            key, core::StageOccurrenceId::from_number(1), pos.identity.get(), &enable_loop);
        CHECK_FALSE(conflict.has_value());
        CHECK(pos.loop == false);
        CHECK(pos.time_ms == 250.0);

        // Explicit cancel_waits resolves wait_for_completion with 'cancelled' WITHOUT rewinding!
        StageMotionControl cancel_waits = StageMotionCancelWaits{};
        auto cancelled = fixture->session->control_stage_playback(
            key, core::StageOccurrenceId::from_number(1), pos.identity.get(), &cancel_waits);
        REQUIRE(cancelled.has_value());
        CHECK(pos.time_ms == 250.0);
        // Pump one step so Lua resumes, sets loop=true, and yields on wait_for_loop().
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{1}})
                    .diagnostics.empty());
        CHECK(pos.loop == true);

        // Attempting set_loop(false) during active wait_for_loop must be rejected without mutating!
        StageMotionControl disable_loop = StageMotionLoop{false};
        CHECK_FALSE(fixture->session
                        ->control_stage_playback(key, core::StageOccurrenceId::from_number(1),
                                                 pos.identity.get(), &disable_loop)
                        .has_value());
        CHECK(pos.loop == true);

        // Stop resolves wait_for_loop with 'stopped' in the same step!
        StageMotionControl stop_cmd = StageMotionStop{};
        REQUIRE(fixture->session
                    ->control_stage_playback(key, core::StageOccurrenceId::from_number(1),
                                             pos.identity.get(), &stop_cmd)
                    .has_value());
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{1}})
                    .diagnostics.empty());
        // Now Lua called play() and yielded on wait_for_position(500).
        // Replacing the PlaybackIdentity must resolve the wait with 'replaced' and the new
        // instance must never acquire the old wait!
        pos.identity = std::make_shared<PlaybackIdentity>();
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{1}})
                    .diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{77}});
    }

    SECTION("Skip resolves skippable Stage playback wait with 'skipped'")
    {
        auto fixture = make_stage_wait_fixture(
            R"json([{"id":"pub","kind":"stage-playback","owner":"runtime-session","target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["screen"]}},"command":{"action":"resume"}},{"id":"lua-skip","kind":"run-lua","autosaveSafePoint":false,"mayYield":true,"source":"local h = assert(noveltea.presentation.stage_playback('main',{terminal={'screen'}},{owner='session'}))\nlocal ok, err, outcome = h:wait_for_completion({skippable = true})\nassert(ok and err == nil and outcome == 'skipped')\nassert(Game.set_prop('count', 99))\n"},{"id":"hold","kind":"wait-input","skippable":false}])json");
        auto& pos = fixture->presentation.playback["main"];
        pos.duration_ms = 1000.0;
        pos.loop = false;
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count).value() !=
              core::RuntimeValue{std::int64_t{99}});
        REQUIRE(dispatch_settled(*fixture->session, core::FastForwardInput{}).diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{99}});
    }
}

TEST_CASE("Cinematic play_video distinguishes skipped, stopped, replaced, cancelled, and failed "
          "outcomes in Lua")
{
    const auto count = core::PropertyId::create("count").value();
    const auto cases = std::array{
        std::pair{PlaybackWaitOutcomeKind::Skipped, std::string("skipped")},
        std::pair{PlaybackWaitOutcomeKind::Stopped, std::string("stopped")},
        std::pair{PlaybackWaitOutcomeKind::Replaced, std::string("replaced")},
        std::pair{PlaybackWaitOutcomeKind::Cancelled, std::string("cancelled")},
        std::pair{PlaybackWaitOutcomeKind::Failed, std::string("failed")},
    };
    for (const auto& [kind, expected_name] : cases) {
        DYNAMIC_SECTION("outcome=" << expected_name)
        {
            const bool is_fail = (kind == PlaybackWaitOutcomeKind::Failed);
            const std::string lua_source =
                "local ok, err, outcome = noveltea.presentation.play_video('intro-video')\n"
                "assert(outcome == '" +
                expected_name + "')\n" +
                (is_fail ? "assert(not ok and err ~= nil)\n" : "assert(ok and err == nil)\n") +
                "assert(Game.set_prop('count', 55))\n";
            Fixture fixture(
                "scene-program.json", {},
                [&](jsoncons::json& document) {
                    document["resources"]["assets"].push_back(
                        core::json_access::parse(
                            R"({"id":"intro-video","kind":"video","path":"assets/video/intro.webm","aliases":[]})")
                            .value());
                    auto& opening = document["definitions"]["scenes"][1];
                    opening["program"]["events"] = scene_events(jsoncons::json::array(
                        {jsoncons::json::object({{"id", "lua-play"},
                                                 {"kind", "run-lua"},
                                                 {"autosaveSafePoint", false},
                                                 {"mayYield", true},
                                                 {"source", lua_source}}),
                         jsoncons::json::object(
                             {{"id", "hold"}, {"kind", "wait-input"}, {"skippable", false}})}));
                    document["flowPrediction"] = nullptr;
                },
                {},
                [](const core::AssetId& id, std::string_view) -> std::optional<std::uint64_t> {
                    return id.text() == "intro-video" ? std::optional<std::uint64_t>{600}
                                                      : std::nullopt;
                });
            REQUIRE(fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                        .diagnostics.empty());
            REQUIRE(fixture.presentation.presentation_operations.size() == 1);
            const auto& op =
                fixture.presentation.presentation_operations.back().get<core::PlayVideoOperation>();
            REQUIRE(op.completion.has_value());
            core::RuntimeInputMessage msg =
                kind == PlaybackWaitOutcomeKind::Skipped
                    ? core::RuntimeInputMessage{core::CompletePresentationInput{
                          op.common.id, op.completion->owner, op.completion->blocker, kind}}
                    : core::RuntimeInputMessage{core::CancelPresentationInput{
                          op.common.id, op.completion->owner, op.completion->blocker,
                          is_fail ? std::optional{core::Diagnostic{.code = "video.decode_failed",
                                                                   .message = "Decode failed"}}
                                  : std::nullopt,
                          kind}};
            auto settled = fixture.session->dispatch(msg);
            if (is_fail) {
                REQUIRE_FALSE(settled.diagnostics.empty());
                CHECK(settled.diagnostics.front().severity == core::ErrorSeverity::Warning);
            } else {
                CHECK(settled.diagnostics.empty());
            }
            CHECK(fixture.session->gateway().global_property(count).value() ==
                  core::RuntimeValue{std::int64_t{55}});
        }
    }
}

TEST_CASE("cinematic skip policies respect Player Profile viewing history, isolation, and "
          "distinct skip outcome",
          "[cinematic][skip][profile]")
{
    const auto make_scene_fixture = [](std::string_view skip_policy, bool allow_controls,
                                       const core::PlayerProfileState& initial_profile) {
        auto fixture = std::make_unique<Fixture>(
            "scene-program.json", runtime::RuntimeBudgetConfiguration{},
            [&](jsoncons::json& document) {
                document["resources"]["assets"].push_back(
                    jsoncons::json::object({{"id", "intro-video"},
                                            {"kind", "video"},
                                            {"path", "assets/video/intro.mp4"},
                                            {"aliases", jsoncons::json::array()},
                                            {"cinematic", true}}));
                auto& opening = document["definitions"]["scenes"][1];
                REQUIRE(opening["id"] == "opening");
                opening["program"]["events"] = scene_events(jsoncons::json::array(
                    {jsoncons::json::object(
                         {{"id", "play-intro"},
                          {"kind", "play-video"},
                          {"owner", "invocation"},
                          {"video",
                           jsoncons::json::object({{"kind", "asset"}, {"id", "intro-video"}})},
                          {"audioSource", "embedded"},
                          {"volume", 1.0},
                          {"muted", false},
                          {"backgroundAudioMix", "pause"},
                          {"waitForCompletion", true},
                          {"fit", "fill"},
                          {"targetRect",
                           jsoncons::json::object(
                               {{"x", 0.1}, {"y", 0.1}, {"width", 0.8}, {"height", 0.8}})},
                          {"background", jsoncons::json::null()},
                          {"skipPolicy", std::string(skip_policy)},
                          {"allowPlayerControls", allow_controls},
                          {"order", 0}}),
                     set_global_property_instruction("after-movie", "count", 42),
                     jsoncons::json::object(
                         {{"id", "wait-end"}, {"kind", "wait-input"}, {"skippable", false}})}));
                document["flowPrediction"] = nullptr;
            },
            TypedRuntimeSession::MotionDurationLookup{},
            [](const core::AssetId& id, std::string_view) -> std::optional<std::uint64_t> {
                return id.text() == "intro-video" ? std::optional<std::uint64_t>{800}
                                                  : std::nullopt;
            });
        // Re-seed profile state via public seed API if video was already seen.
        if (!initial_profile.seen().empty()) {
            core::ProfileStateSeed seed;
            seed.seen.assign(initial_profile.seen().begin(), initial_profile.seen().end());
            REQUIRE(fixture->session->seed_profile_state(seed).empty());
        }
        return fixture;
    };

    const auto seen_intro =
        core::SeenContentId{core::SeenVideoAsset{core::AssetId::create("intro-video").value()}};
    const auto count = make_id<core::PropertyIdTag>("count");

    // 1. after-viewed first viewing: NOT skippable; natural completion credits Player Profile.
    auto profile_a = core::PlayerProfileState::defaults({});
    {
        auto fixture = make_scene_fixture("after-viewed", true, profile_a);
        REQUIRE(fixture->session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                    .diagnostics.empty());
        const auto* op = (fixture->presentation.presentation_operations.back())
                             .get_if<core::PlayVideoOperation>();
        REQUIRE(op != nullptr);
        CHECK_FALSE(op->common.skippable);
        CHECK(op->presentation.fit == core::CinematicFitMode::Fill);
        REQUIRE(op->presentation.target_rect.has_value());
        CHECK_FALSE(op->presentation.background.has_value());

        auto done =
            fixture->session->dispatch(core::RuntimeInputMessage{core::CompletePresentationInput{
                op->common.id, op->completion->owner, op->completion->blocker,
                PlaybackWaitOutcomeKind::Completed}});
        REQUIRE(done.diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{42}});
        CHECK(fixture->session->profile_state().seen().contains(seen_intro));
        profile_a = fixture->session->profile_state();
    }

    // 2. after-viewed replay in profile A: skippable; skip completes Event normally and preserves
    // distinct Skipped outcome.
    {
        auto fixture = make_scene_fixture("after-viewed", true, profile_a);
        REQUIRE(fixture->session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                    .diagnostics.empty());
        const auto* op = (fixture->presentation.presentation_operations.back())
                             .get_if<core::PlayVideoOperation>();
        REQUIRE(op != nullptr);
        CHECK(op->common.skippable);

        auto skipped =
            fixture->session->dispatch(core::RuntimeInputMessage{core::CompletePresentationInput{
                op->common.id, op->completion->owner, op->completion->blocker,
                PlaybackWaitOutcomeKind::Skipped}});
        REQUIRE(skipped.diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{42}});
        const auto outcome = fixture->session->gateway().take_last_play_video_outcome();
        REQUIRE(outcome.has_value());
        CHECK(outcome->kind == runtime::PlayVideoOutcomeKind::Skipped);
    }

    // 3. Profile isolation: fresh profile B does NOT inherit viewing history from profile A.
    {
        const auto profile_b = core::PlayerProfileState::defaults({});
        auto fixture = make_scene_fixture("after-viewed", true, profile_b);
        REQUIRE(fixture->session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                    .diagnostics.empty());
        const auto* op = (fixture->presentation.presentation_operations.back())
                             .get_if<core::PlayVideoOperation>();
        REQUIRE(op != nullptr);
        CHECK_FALSE(op->common.skippable);
    }

    // 4. Skipping an 'always' cinematic must NOT credit viewing history as watched.
    {
        auto fixture = make_scene_fixture("always", true, core::PlayerProfileState::defaults({}));
        REQUIRE(fixture->session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                    .diagnostics.empty());
        const auto* op = (fixture->presentation.presentation_operations.back())
                             .get_if<core::PlayVideoOperation>();
        REQUIRE(op != nullptr);
        CHECK(op->common.skippable);

        auto skipped =
            fixture->session->dispatch(core::RuntimeInputMessage{core::CompletePresentationInput{
                op->common.id, op->completion->owner, op->completion->blocker,
                PlaybackWaitOutcomeKind::Skipped}});
        REQUIRE(skipped.diagnostics.empty());
        CHECK_FALSE(fixture->session->profile_state().seen().contains(seen_intro));
    }

    // 5. never and allowPlayerControls=false are unskippable even when previously viewed.
    {
        auto never_fix = make_scene_fixture("never", true, profile_a);
        REQUIRE(never_fix->session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                    .diagnostics.empty());
        const auto* never_op = (never_fix->presentation.presentation_operations.back())
                                   .get_if<core::PlayVideoOperation>();
        REQUIRE(never_op != nullptr);
        CHECK_FALSE(never_op->common.skippable);

        auto locked_fix = make_scene_fixture("always", false, profile_a);
        REQUIRE(locked_fix->session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                    .diagnostics.empty());
        const auto* locked_op = (locked_fix->presentation.presentation_operations.back())
                                    .get_if<core::PlayVideoOperation>();
        REQUIRE(locked_op != nullptr);
        CHECK_FALSE(locked_op->common.skippable);
    }

    // 6. Lua play_video exposes presentation/skip options and returns 'skipped' distinctly.
    {
        Fixture fixture(
            "scene-program.json", {},
            [](jsoncons::json& document) {
                document["resources"]["assets"].push_back(
                    jsoncons::json::object({{"id", "intro-video"},
                                            {"kind", "video"},
                                            {"path", "assets/video/intro.mp4"},
                                            {"aliases", jsoncons::json::array()},
                                            {"cinematic", true}}));
                auto& opening = document["definitions"]["scenes"][1];
                opening["program"]["events"] = scene_events(jsoncons::json::array(
                    {jsoncons::json::object(
                         {{"id", "lua-play"},
                          {"kind", "run-lua"},
                          {"autosaveSafePoint", false},
                          {"mayYield", true},
                          {"source",
                           "for _, order in ipairs({ 1.5, 2^40, 'top' }) do\n"
                           "  local ok, err = noveltea.presentation.play_video("
                           "'intro-video', { wait = false, order = order })\n"
                           "  assert(ok == false and err:find('32%-bit integer'))\n"
                           "end\n"
                           "local ok, err, outcome = noveltea.presentation.play_video("
                           "'intro-video', { order = -2, fit = 'stretch', background = false, "
                           "target_rect = { x = 0.2, y = 0.2, width = 0.6, height = 0.6 "
                           "}, skip_policy = 'always', allow_player_controls = true })\n"
                           "assert(ok and err == nil and outcome == 'skipped')\n"
                           "assert(Game.set_prop('count', 77))\n"}}),
                     jsoncons::json::object(
                         {{"id", "wait-end"}, {"kind", "wait-input"}, {"skippable", false}})}));
                document["flowPrediction"] = nullptr;
            },
            {},
            [](const core::AssetId& id, std::string_view) -> std::optional<std::uint64_t> {
                return id.text() == "intro-video" ? std::optional<std::uint64_t>{600}
                                                  : std::nullopt;
            });
        REQUIRE(fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                    .diagnostics.empty());
        const auto* op =
            fixture.presentation.presentation_operations.back().get_if<core::PlayVideoOperation>();
        REQUIRE(op != nullptr);
        CHECK(op->presentation.order == -2);
        CHECK(op->presentation.fit == core::CinematicFitMode::Stretch);
        CHECK_FALSE(op->presentation.background.has_value());
        REQUIRE(op->presentation.target_rect.has_value());
        CHECK(op->common.skippable);
        auto skipped =
            fixture.session->dispatch(core::RuntimeInputMessage{core::CompletePresentationInput{
                op->common.id, op->completion->owner, op->completion->blocker,
                PlaybackWaitOutcomeKind::Skipped}});
        REQUIRE(skipped.diagnostics.empty());
        CHECK(fixture.session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{77}});
        CHECK_FALSE(fixture.session->profile_state().seen().contains(seen_intro));
    }
}

} // namespace noveltea::script::test
