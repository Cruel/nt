#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/json_access.hpp"
#include "noveltea/core/save_state_text_codec.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "runtime_test_services.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>

namespace noveltea::script::test {
using namespace runtime_session_fixture;

TEST_CASE("Stage playback Lua callbacks cover lifecycle, dropped-frame markers, seek suppression, "
          "independence, owner expiry, replacement, errors, and non-persistence",
          "[playback][lua][callbacks]")
{
    const auto make_fixture = [](jsoncons::json events) {
        return std::make_unique<Fixture>(
            "scene-program.json", runtime::RuntimeBudgetConfiguration{},
            [&](jsoncons::json& document) {
                document["resources"]["animations"] =
                    core::json_access::parse(
                        R"([{"id":"clip","canvas":{"width":64,"height":32},"defaultMotionId":"idle","motions":[{"id":"idle","kind":"sprite-sequence","markers":[{"id":"m1","timeMs":200},{"id":"m2","timeMs":500},{"id":"m3","timeMs":800}],"frames":[{"image":{"kind":"asset","id":"image-main"},"durationMs":1000}]}]}])")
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
                opening["program"]["events"] = scene_events(std::move(events));
                opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
                document["flowPrediction"] = nullptr;
            });
    };
    const auto stage_cmd = [](std::string_view id, std::string_view slot, std::string_view action) {
        return jsoncons::json::object(
            {{"id", id},
             {"kind", "stage-playback"},
             {"owner", "runtime-session"},
             {"target", jsoncons::json::object(
                            {{"slotId", slot},
                             {"address", jsoncons::json::object(
                                             {{"compositionInstances", jsoncons::json::array()},
                                              {"terminal", jsoncons::json::array({"screen"})}})}})},
             {"command", jsoncons::json::object({{"action", action}})}});
    };
    const auto lua_event = [](std::string_view id, std::string_view source, bool may_yield) {
        return jsoncons::json::object({{"id", id},
                                       {"kind", "run-lua"},
                                       {"autosaveSafePoint", false},
                                       {"mayYield", may_yield},
                                       {"source", source}});
    };
    const auto hold_event = []() {
        return jsoncons::json::object(
            {{"id", "hold"}, {"kind", "wait-input"}, {"skippable", false}});
    };

    SECTION("All 8 event kinds, payload shape, marker filter, and manual unsubscribe")
    {
        auto fixture = make_fixture(jsoncons::json::array({stage_cmd("pub", "main", "stop"),
                                                           lua_event("lua-sub", R"lua(
_G.pb_log = {}
_G.pb_m2_only = 0
_G.pb_unsub_hits = 0
local h = assert(noveltea.presentation.stage_playback('main',{terminal={'screen'}},{owner='session'}))
assert(not h:on('unknown', function() end))
assert(not h:on('pause', 'not-a-fn'))
assert(not h:on('pause', function() end, {marker='m1'}))
local function rec(ev)
  assert(type(ev.subscription_id) == 'number')
  assert(type(ev.event) == 'string')
  assert(type(ev.position_ms) == 'number')
  assert(type(ev.duration_ms) == 'number')
  assert(type(ev.speed) == 'number')
  assert(type(ev.loop) == 'boolean')
  assert(type(ev.loop_count) == 'number')
  assert(type(ev.state) == 'string')
  assert(ev.owner == 'session')
  _G.pb_log[#_G.pb_log + 1] = ev.event .. (ev.marker and (':' .. ev.marker) or '')
end
for _, name in ipairs({'start','pause','resume','marker','loop','complete','stop','fail'}) do
  assert(h:on(name, rec))
end
assert(h:on('marker', function(ev)
  assert(ev.marker == 'm2' and ev.position_ms == 500)
  _G.pb_m2_only = _G.pb_m2_only + 1
end, {marker = 'm2'}))
local drop_id = assert(h:on('pause', function() _G.pb_unsub_hits = _G.pb_unsub_hits + 1 end))
local removed, rem_err = h:off(drop_id)
assert(removed == true and rem_err == nil)
local removed2, rem_err2 = h:off(drop_id)
assert(removed2 == false and rem_err2 == nil)
assert(h:play())
assert(h:pause())
assert(h:resume())
)lua",
                                                                     false),
                                                           hold_event()}));
        auto& pos = fixture->presentation.playback["main"];
        pos.duration_ms = 1000.0;
        pos.loop = false;
        pos.frame_index = 0;
        pos.frame_count = 30;
        pos.markers = {{.id = "m1", .time_ms = 200.0},
                       {.id = "m2", .time_ms = 500.0},
                       {.id = "m3", .time_ms = 800.0}};

        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        // Pump once so lua-sub executes after the initial stage-playback command commits.
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());

        // Advance forward across all markers to completion.
        pos.time_ms = 1000.0;
        pos.completed = true;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{1000}})
                    .diagnostics.empty());

        // Restart -> loop wrap -> stop -> fail.
        const core::StageNodeKey key{
            core::StageMountKey{
                core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)},
                core::StageMountSlotId::create("main").value()},
            core::StageNodeAddress{{}, {core::StageNodeId::create("screen").value()}}};
        StageMotionControl set_loop = StageMotionLoop{true};
        StageMotionControl restart = StageMotionRestart{};
        REQUIRE(fixture->session
                    ->control_stage_playback(key, core::StageOccurrenceId::from_number(1),
                                             pos.identity.get(), &set_loop)
                    .has_value());
        REQUIRE(fixture->session
                    ->control_stage_playback(key, core::StageOccurrenceId::from_number(1),
                                             pos.identity.get(), &restart)
                    .has_value());
        pos.loop_count = 1;
        pos.time_ms = 250.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{1250}})
                    .diagnostics.empty());
        StageMotionControl stop_cmd = StageMotionStop{};
        REQUIRE(fixture->session
                    ->control_stage_playback(key, core::StageOccurrenceId::from_number(1),
                                             pos.identity.get(), &stop_cmd)
                    .has_value());

        // Inject a failure and confirm fail fires exactly once (not spammed on repeat polls).
        fixture->presentation.playback_failures["main"] =
            core::Diagnostic{.code = "video.decode_failed", .message = "Decoder error"};
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{16}})
                    .diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{16}})
                    .diagnostics.empty());

        const auto log = fixture->runtime.evaluate_string("table.concat(_G.pb_log, ',')");
        REQUIRE(log.has_value());
        CHECK(log.value() == "start,pause,resume,marker:m1,marker:m2,marker:m3,complete,start,"
                             "marker:m1,marker:m2,marker:m3,loop,marker:m1,stop,fail");
        CHECK(fixture->runtime.evaluate_bool("_G.pb_m2_only == 2").value());
        CHECK(fixture->runtime.evaluate_bool("_G.pb_unsub_hits == 0").value());
    }

    SECTION("Dropped frames across multiple loop wraps deliver crossed markers and loops in exact "
            "order")
    {
        auto fixture = make_fixture(jsoncons::json::array({stage_cmd("pub", "main", "resume"),
                                                           lua_event("lua-drop", R"lua(
_G.drop_log = {}
local h = assert(noveltea.presentation.stage_playback('main',{terminal={'screen'}},{owner='session'}))
assert(h:on('marker', function(ev)
  _G.drop_log[#_G.drop_log + 1] = ev.loop_count .. ':' .. ev.marker
end))
assert(h:on('loop', function(ev)
  _G.drop_log[#_G.drop_log + 1] = 'loop:' .. ev.loop_count
end))
)lua",
                                                                     false),
                                                           hold_event()}));
        auto& pos = fixture->presentation.playback["main"];
        pos.duration_ms = 1000.0;
        pos.loop = true;
        pos.time_ms = 300.0;
        pos.loop_count = 0;
        pos.markers = {{.id = "m1", .time_ms = 100.0},
                       {.id = "m2", .time_ms = 500.0},
                       {.id = "m3", .time_ms = 800.0}};
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());

        // Single huge dropped frame: 300 (loop 0) -> 600 (loop 2).
        pos.loop_count = 2;
        pos.time_ms = 600.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{2300}})
                    .diagnostics.empty());

        const auto log = fixture->runtime.evaluate_string("table.concat(_G.drop_log, ',')");
        REQUIRE(log.has_value());
        CHECK(log.value() == "0:m2,0:m3,loop:1,1:m1,1:m2,1:m3,loop:2,2:m1,2:m2");
    }

    SECTION("Seeking bypasses crossed marker callbacks while still satisfying reached waits")
    {
        auto fixture = make_fixture(jsoncons::json::array({stage_cmd("pub", "main", "resume"),
                                                           lua_event("lua-seek", R"lua(
_G.seek_markers = {}
_G.wait_ok = false
local h = assert(noveltea.presentation.stage_playback('main',{terminal={'screen'}},{owner='session'}))
assert(h:on('marker', function(ev)
  _G.seek_markers[#_G.seek_markers + 1] = ev.marker
end))
local ok, err, outcome = h:wait_for_marker('m2')
assert(ok and err == nil and outcome == 'completed')
_G.wait_ok = true
)lua",
                                                                     true),
                                                           hold_event()}));
        auto& pos = fixture->presentation.playback["main"];
        pos.duration_ms = 1000.0;
        pos.loop = false;
        pos.time_ms = 0.0;
        pos.markers = {{.id = "m1", .time_ms = 200.0},
                       {.id = "m2", .time_ms = 500.0},
                       {.id = "m3", .time_ms = 800.0}};
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        // Pump once so lua-seek registers its callback and yields on wait_for_marker('m2').
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());
        REQUIRE(fixture->runtime.evaluate_bool("_G.wait_ok == false").value());

        const core::StageNodeKey key{
            core::StageMountKey{
                core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)},
                core::StageMountSlotId::create("main").value()},
            core::StageNodeAddress{{}, {core::StageNodeId::create("screen").value()}}};
        // Seek from 0 to 600: skips m1 and m2 callbacks while resolving wait_for_marker('m2').
        StageMotionControl seek = StageMotionSeekTime{600.0};
        REQUIRE(fixture->session
                    ->control_stage_playback(key, core::StageOccurrenceId::from_number(1),
                                             pos.identity.get(), &seek)
                    .has_value());
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{1}})
                    .diagnostics.empty());

        CHECK(fixture->runtime.evaluate_bool("_G.wait_ok == true").value());
        CHECK(fixture->runtime.evaluate_bool("#_G.seek_markers == 0").value());

        // Normal forward progress from 600 to 900 still fires m3.
        pos.time_ms = 900.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{300}})
                    .diagnostics.empty());
        const auto log = fixture->runtime.evaluate_string("table.concat(_G.seek_markers, ',')");
        REQUIRE(log.has_value());
        CHECK(log.value() == "m3");
    }

    SECTION("Callbacks disconnect on owner expiry and ignore stale replacement; independent "
            "occurrences")
    {
        auto fixture = std::make_unique<Fixture>(
            "scene-program.json", runtime::RuntimeBudgetConfiguration{},
            [&](jsoncons::json& document) {
                document["resources"]["animations"] =
                    core::json_access::parse(
                        R"([{"id":"clip","canvas":{"width":64,"height":32},"defaultMotionId":"idle","motions":[{"id":"idle","kind":"sprite-sequence","markers":[{"id":"m1","timeMs":200},{"id":"m2","timeMs":500},{"id":"m3","timeMs":800}],"frames":[{"image":{"kind":"asset","id":"image-main"},"durationMs":1000}]}]}])")
                        .value();
                document["stages"].push_back(core::json_access::parse(R"({
 "id":"clip-stage","space":"canvas-2d","nodes":[{"id":"camera","camera":{"projection":"canvas-2d"}},
 {"id":"screen","bounds":{"x":0,"y":0,"width":64,"height":32},"visual":{"kind":"animation","animation":{"kind":"animation","id":"clip"},"motionId":null,"playback":null}}],
 "outputs":[{"camera":{"compositionInstances":[],"terminal":["camera"]},"target":{"kind":"viewport"}}]})")
                                                 .value());
                document["sessionStages"] =
                    core::json_access::parse(
                        R"([{"slotId":"main","stage":{"kind":"stage","id":"clip-stage"}},{"slotId":"alt","stage":{"kind":"stage","id":"clip-stage"}}])")
                        .value();
                auto child = document["definitions"]["scenes"][1];
                child["id"] = "sub-scene";
                child["stage"] = core::json_access::parse(R"({"kind":"inherited"})").value();
                child["program"]["events"] =
                    scene_events(jsoncons::json::array({lua_event("lua-own", R"lua(
_G.scene_hits = 0
_G.alt_hits = 0
local h_main = assert(noveltea.presentation.stage_playback('main',{terminal={'screen'}},{owner='session'}))
local h_alt = assert(noveltea.presentation.stage_playback('alt',{terminal={'screen'}},{owner='session'}))
assert(h_main:on('marker', function() _G.scene_hits = _G.scene_hits + 1 end, {owner='scene'}))
assert(h_alt:on('marker', function(ev) _G.alt_hits = _G.alt_hits + 1; _G.alt_last = ev.marker end, {owner='session'}))
)lua",
                                                                  false)}));
                child["terminal"] =
                    jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
                document["definitions"]["scenes"].push_back(std::move(child));
                auto& opening = document["definitions"]["scenes"][1];
                opening["program"]["events"] = scene_events(jsoncons::json::array(
                    {stage_cmd("pub-a", "main", "resume"), stage_cmd("pub-b", "alt", "resume"),
                     jsoncons::json::object(
                         {{"id", "call-sub"},
                          {"kind", "call-scene"},
                          {"autosaveSafePoint", false},
                          {"scene",
                           jsoncons::json::object({{"kind", "scene"}, {"id", "sub-scene"}})},
                          {"inputs", jsoncons::json::array()}}),
                     hold_event()}));
                opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
                document["flowPrediction"] = nullptr;
            });
        auto& main_pos = fixture->presentation.playback["main"];
        auto& alt_pos = fixture->presentation.playback["alt"];
        main_pos.duration_ms = alt_pos.duration_ms = 1000.0;
        main_pos.markers = alt_pos.markers = {{.id = "m1", .time_ms = 200.0}};

        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());
        // Confirm sub-scene actually ran and returned before advancing playback.
        REQUIRE(fixture->runtime.evaluate_bool("_G.scene_hits == 0").value());
        // sub-scene returned while opening is at hold_event; the scene-owned subscription on
        // 'main' is expired while the session-owned subscription on 'alt' stays live.
        main_pos.time_ms = 400.0;
        alt_pos.time_ms = 400.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{400}})
                    .diagnostics.empty());

        CHECK(fixture->runtime.evaluate_bool("_G.scene_hits == 0").value());
        CHECK(fixture->runtime.evaluate_bool("_G.alt_hits == 1").value());
        CHECK(fixture->runtime.evaluate_string("_G.alt_last").value() == "m1");

        // Replace 'alt' identity; stale subscription must NOT fire on the replacement instance.
        alt_pos.identity = std::make_shared<PlaybackIdentity>();
        alt_pos.time_ms = 0.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{16}})
                    .diagnostics.empty());
        alt_pos.time_ms = 500.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{500}})
                    .diagnostics.empty());
        CHECK(fixture->runtime.evaluate_bool("_G.alt_hits == 1").value());
    }

    SECTION("Callback errors surface Warning diagnostic without blocking remaining callbacks")
    {
        auto fixture = make_fixture(jsoncons::json::array({stage_cmd("pub", "main", "resume"),
                                                           lua_event("lua-err", R"lua(
_G.after_err = 0
local h = assert(noveltea.presentation.stage_playback('main',{terminal={'screen'}},{owner='session'}))
assert(h:on('marker', function() error('boom-cb') end))
assert(h:on('marker', function() _G.after_err = _G.after_err + 1 end))
)lua",
                                                                     false),
                                                           hold_event()}));
        auto& pos = fixture->presentation.playback["main"];
        pos.duration_ms = 1000.0;
        pos.markers = {{.id = "m1", .time_ms = 200.0}};
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());
        REQUIRE(fixture->runtime.evaluate_bool("_G.after_err == 0").value());

        pos.time_ms = 300.0;
        auto ticked = dispatch_settled(*fixture->session,
                                       core::AdvanceTimeInput{std::chrono::milliseconds{300}});
        REQUIRE_FALSE(ticked.diagnostics.empty());
        CHECK(ticked.diagnostics.front().code == "playback.callback_failed");
        CHECK(ticked.diagnostics.front().severity == core::ErrorSeverity::Warning);
        CHECK(fixture->runtime.evaluate_bool("_G.after_err == 1").value());
    }

    SECTION("Re-entrant unsubscribe and Game mutation inside a callback")
    {
        auto count = core::PropertyId::create("count").value();
        auto fixture = make_fixture(jsoncons::json::array({stage_cmd("pub", "main", "resume"),
                                                           lua_event("lua-re", R"lua(
_G.re_hits = 0
local h = assert(noveltea.presentation.stage_playback('main',{terminal={'screen'}},{owner='session'}))
local id
id = assert(h:on('marker', function(ev)
  _G.re_hits = _G.re_hits + 1
  assert(Game.set_prop('count', 88))
  assert(h:off(id))
end))
)lua",
                                                                     false),
                                                           hold_event()}));
        auto& pos = fixture->presentation.playback["main"];
        pos.duration_ms = 1000.0;
        pos.markers = {{.id = "m1", .time_ms = 200.0}, {.id = "m2", .time_ms = 400.0}};
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());
        REQUIRE(fixture->runtime.evaluate_bool("_G.re_hits == 0").value());

        pos.time_ms = 500.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{500}})
                    .diagnostics.empty());
        CHECK(fixture->runtime.evaluate_bool("_G.re_hits == 1").value());
        CHECK(fixture->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{88}});
    }
}

TEST_CASE("Control cinematics from Scenes and Lua (#890)", "[runtime][cinematic][lua]")
{
    auto make_cinematic_fixture = [](jsoncons::json instructions,
                                     jsoncons::json extra_scenes = jsoncons::json::array()) {
        auto fixture = std::make_unique<Fixture>(
            "scene-program.json", runtime::RuntimeBudgetConfiguration{},
            [&](jsoncons::json& document) {
                document["resources"]["assets"].push_back(jsoncons::json::object(
                    {{"id", "intro-video"},
                     {"kind", "video"},
                     {"path", "assets/video/intro.mp4"},
                     {"aliases", jsoncons::json::array()},
                     {"cinematic", true},
                     {"markers",
                      jsoncons::json::array(
                          {jsoncons::json::object({{"id", "beat-1"}, {"timeMs", 250}}),
                           jsoncons::json::object({{"id", "beat-2"}, {"timeMs", 600}})})}}));
                for (auto& prop : document["properties"].array_range()) {
                    if (prop["id"] == "count")
                        prop["defaultValue"] = 0;
                }
                auto& opening = document["definitions"]["scenes"][1];
                REQUIRE(opening["id"] == "opening");
                const auto scene_template = opening;
                opening["program"]["events"] = scene_events(std::move(instructions));
                for (auto& extra : extra_scenes.array_range()) {
                    auto scene = scene_template;
                    scene["id"] = extra["id"];
                    scene["stage"] = jsoncons::json::object({{"kind", "inherited"}});
                    scene["inputs"] = jsoncons::json::array();
                    scene["outcomes"] = jsoncons::json::array();
                    scene["program"]["events"] = extra["events"];
                    scene["terminal"] =
                        jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
                    document["definitions"]["scenes"].push_back(std::move(scene));
                }
                document["flowPrediction"] = nullptr;
            },
            runtime::RuntimeSession::MotionDurationLookup{},
            [](const core::AssetId& id, std::string_view) -> std::optional<std::uint64_t> {
                return id.text() == "intro-video" ? std::optional<std::uint64_t>{1000}
                                                  : std::nullopt;
            });
        fixture->presentation.track_presentation_liveness = true;
        fixture->presentation.cinematic_markers_by_video["intro-video"] = {
            {.id = "beat-1", .time_ms = 250.0},
            {.id = "beat-2", .time_ms = 600.0},
        };
        return fixture;
    };

    auto set_count = [](std::string id, std::int64_t value) {
        return jsoncons::json::object(
            {{"id", std::move(id)},
             {"kind", "run-lua"},
             {"autosaveSafePoint", false},
             {"mayYield", false},
             {"source", "assert(Game.set_prop('count', " + std::to_string(value) + "))"}});
    };

    SECTION("Scene video-playback targets earlier Play Video Event with range, seek, loop, audio, "
            "and waits")
    {
        auto instructions = jsoncons::json::array(
            {jsoncons::json::object(
                 {{"id", "movie"},
                  {"kind", "play-video"},
                  {"owner", "invocation"},
                  {"video", jsoncons::json::object({{"kind", "asset"}, {"id", "intro-video"}})},
                  {"audioSource", "embedded"},
                  {"volume", 1.0},
                  {"muted", false},
                  {"backgroundAudioMix", "pause"},
                  {"waitForCompletion", false},
                  {"fit", "fit"},
                  {"targetRect", jsoncons::json::null()},
                  {"background", "#000000"},
                  {"skipPolicy", "always"},
                  {"allowPlayerControls", true},
                  {"order", 0}}),
             jsoncons::json::object(
                 {{"id", "trim"},
                  {"kind", "video-playback"},
                  {"eventId", "movie"},
                  {"command", jsoncons::json::object(
                                  {{"action", "set-range"}, {"startMs", 200}, {"endMs", 700}})}}),
             jsoncons::json::object({{"id", "vol"},
                                     {"kind", "video-playback"},
                                     {"eventId", "movie"},
                                     {"command", jsoncons::json::object({{"action", "set-volume"},
                                                                         {"volume", 0.5}})}}),
             jsoncons::json::object(
                 {{"id", "loop-on"},
                  {"kind", "video-playback"},
                  {"eventId", "movie"},
                  {"command", jsoncons::json::object({{"action", "set-loop"}, {"loop", true}})},
                  {"wait", jsoncons::json::object({{"kind", "loop"}, {"skippable", true}})}}),
             set_count("after-loop", 1),
             jsoncons::json::object(
                 {{"id", "loop-off"},
                  {"kind", "video-playback"},
                  {"eventId", "movie"},
                  {"command", jsoncons::json::object({{"action", "set-loop"}, {"loop", false}})}}),
             jsoncons::json::object(
                 {{"id", "wait-marker"},
                  {"kind", "wait-playback"},
                  {"target",
                   jsoncons::json::object({{"kind", "video-event"}, {"eventId", "movie"}})},
                  {"wait", jsoncons::json::object(
                               {{"kind", "marker"}, {"marker", "beat-2"}, {"skippable", true}})}}),
             set_count("after-marker", 2),
             jsoncons::json::object(
                 {{"id", "hold"}, {"kind", "wait-input"}, {"skippable", false}})});

        auto fixture = make_cinematic_fixture(std::move(instructions));
        const auto count_prop = make_id<core::PropertyIdTag>("count");
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        // Pump to execute trim, vol, loop-on (which blocks on loop wait).
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());
        REQUIRE(fixture->presentation.cinematics.size() == 1);
        auto& cin = fixture->presentation.cinematics.front();
        CHECK(cin.position.duration_ms == Catch::Approx(500.0));
        CHECK(cin.volume == Catch::Approx(0.5F));
        CHECK(cin.position.loop);
        CHECK(fixture->session->gateway().global_property(count_prop).value() ==
              core::RuntimeValue{std::int64_t{0}});

        // Complete one loop iteration -> Scene resumes past loop wait, turns loop off, and waits
        // on marker beat-2 (source 600 = clip-relative 400 ms).
        cin.position.loop_count = 1;
        cin.position.time_ms = 50.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{16}})
                    .diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count_prop).value() ==
              core::RuntimeValue{std::int64_t{1}});
        CHECK_FALSE(cin.position.loop);

        // Reach clip-relative 400 ms (beat-2 at source 600 in [200, 700]) -> Scene completes marker
        // wait and sets count = 2.
        cin.position.time_ms = 400.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{16}})
                    .diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count_prop).value() ==
              core::RuntimeValue{std::int64_t{2}});
    }

    SECTION("Lua play_video handle, callbacks, seek marker suppression, and stale handle rejection")
    {
        auto instructions = jsoncons::json::array(
            {jsoncons::json::object({{"id", "lua-drive"},
                                     {"kind", "run-lua"},
                                     {"autosaveSafePoint", false},
                                     {"mayYield", true},
                                     {"source", R"lua(
_G.log = {}
local ok, err, outcome, h = noveltea.presentation.play_video('intro-video', { wait = false })
assert(ok and err == nil and outcome == 'started' and h ~= nil)
assert(h:set_range(200, 800))
local st = assert(h:status())
assert(st.duration_ms == 600 and st.position_ms == 0 and st.state == 'playing')
assert(h:on('start', function() table.insert(_G.log, 'start') end))
assert(h:on('pause', function() table.insert(_G.log, 'pause') end))
assert(h:on('resume', function() table.insert(_G.log, 'resume') end))
assert(h:on('marker', function(ev) table.insert(_G.log, 'marker:' .. ev.marker) end))
assert(h:on('complete', function() table.insert(_G.log, 'complete') end))
assert(h:pause())
assert(assert(h:status()).state == 'paused')
assert(h:resume())
-- Seek past beat-1 (source 250 = clip 50) to clip 200 without firing skipped beat-1 marker.
assert(h:seek(200))
assert(h:set_volume(0.3))
assert(h:set_muted(true))
local st2 = assert(h:status())
assert(st2.position_ms == 200 and st2.muted == true and math.abs(st2.volume - 0.3) < 0.01)
local ok_w, err_w, out_w = h:wait_for_completion()
assert(ok_w and err_w == nil and out_w == 'completed')
-- After completion the handle is stale and rejected.
local stale_st, stale_err = h:status()
assert(stale_st == nil and stale_err ~= nil)
assert(Game.set_prop('count', 42))
)lua"}}),
             jsoncons::json::object(
                 {{"id", "hold"}, {"kind", "wait-input"}, {"skippable", false}})});

        auto fixture = make_cinematic_fixture(std::move(instructions));
        const auto count_prop = make_id<core::PropertyIdTag>("count");
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        REQUIRE(fixture->presentation.cinematics.size() == 1);
        const auto op_id = fixture->presentation.cinematics.front().operation;

        // Advance forward across beat-2 (clip 400 = source 600) and then complete naturally.
        fixture->presentation.cinematics.front().position.time_ms = 450.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{250}})
                    .diagnostics.empty());

        fixture->presentation.finish_cinematic(op_id, PlaybackWaitOutcomeKind::Completed);
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{150}})
                    .diagnostics.empty());

        CHECK(fixture->session->gateway().global_property(count_prop).value() ==
              core::RuntimeValue{std::int64_t{42}});
        // beat-1 was skipped by seek(200) and never fired; beat-2 and complete fired in order.
        CHECK(
            fixture->runtime
                .evaluate_bool("table.concat(_G.log, ',') == 'pause,resume,marker:beat-2,complete'")
                .value());
    }

    SECTION("Other active owner controls blocking cinematic, enforces invalid-wait protection, and "
            "resumes waiting caller exactly once")
    {
        auto helper_scene = jsoncons::json::object(
            {{"id", "controller"},
             {"events", scene_events(jsoncons::json::array(
                            {jsoncons::json::object({{"id", "delay"},
                                                     {"kind", "wait-duration"},
                                                     {"durationMs", 100},
                                                     {"skippable", false}}),
                             jsoncons::json::object({{"id", "control-lua"},
                                                     {"kind", "run-lua"},
                                                     {"autosaveSafePoint", false},
                                                     {"mayYield", false},
                                                     {"source", R"lua(
local h = assert(noveltea.presentation.video_playback({ video = 'intro-video' }))
-- Blocking play_video holds an active completion wait: enabling loop must be rejected.
local bad_loop, loop_err = h:set_loop(true)
assert(not bad_loop and loop_err ~= nil)
assert(assert(h:status()).loop == false)
-- Compatible controls succeed while the initiating caller keeps waiting.
assert(h:pause())
assert(assert(h:status()).state == 'paused')
assert(h:resume())
assert(h:seek(300))
assert(h:set_volume(0.25))
-- Stopping releases the blocking caller exactly once with 'stopped'.
assert(h:stop())
assert(assert(h:status()).state == 'stopped')
)lua"}})}))}});

        auto main_instructions = jsoncons::json::array(
            {jsoncons::json::object(
                 {{"id", "spawn-helper"},
                  {"kind", "start-detached-scene"},
                  {"autosaveSafePoint", false},
                  {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "controller"}})},
                  {"owner", "runtime-session"},
                  {"inputs", jsoncons::json::array()}}),
             jsoncons::json::object({{"id", "blocking-play"},
                                     {"kind", "run-lua"},
                                     {"autosaveSafePoint", false},
                                     {"mayYield", true},
                                     {"source", R"lua(
local ok, err, outcome = noveltea.presentation.play_video('intro-video')
assert(ok and err == nil and outcome == 'stopped')
local prev = Game.prop('count') or 0
assert(Game.set_prop('count', prev + 1))
)lua"}}),
             jsoncons::json::object(
                 {{"id", "hold"}, {"kind", "wait-input"}, {"skippable", false}})});

        auto fixture = make_cinematic_fixture(std::move(main_instructions),
                                              jsoncons::json::array({std::move(helper_scene)}));
        const auto count_prop = make_id<core::PropertyIdTag>("count");
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        // Foreground Lua is blocked on play_video('intro-video'); detached helper is waiting 100
        // ms.
        REQUIRE(fixture->presentation.cinematics.size() == 1);
        CHECK(fixture->session->gateway().global_property(count_prop).value() ==
              core::RuntimeValue{std::int64_t{0}});

        // Advance 100 ms so detached helper runs, tests wait-conflict rejection,
        // pauses/resumes/seeks, and calls stop() -> foreground blocking caller resumes ONCE with
        // outcome 'stopped'.
        auto advanced = dispatch_settled(*fixture->session,
                                         core::AdvanceTimeInput{std::chrono::milliseconds{100}});
        INFO((advanced.diagnostics.empty() ? std::string{}
                                           : advanced.diagnostics.front().code + ": " +
                                                 advanced.diagnostics.front().message));
        REQUIRE(advanced.diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count_prop).value() ==
              core::RuntimeValue{std::int64_t{1}});
        CHECK(fixture->presentation.detached_completions.size() == 1);
        // Stopped playback must NOT mark the video as viewed in Player Profile.
        CHECK_FALSE(fixture->session->profile_state().seen().contains(
            core::SeenVideoAsset{core::AssetId::create("intro-video").value()}));
    }

    SECTION("cancel_waits unlocks set_loop on a blocking cinematic without rewinding")
    {
        auto helper_scene = jsoncons::json::object(
            {{"id", "unblocker"},
             {"events", scene_events(jsoncons::json::array(
                            {jsoncons::json::object({{"id", "delay"},
                                                     {"kind", "wait-duration"},
                                                     {"durationMs", 50},
                                                     {"skippable", false}}),
                             jsoncons::json::object({{"id", "unblock-lua"},
                                                     {"kind", "run-lua"},
                                                     {"autosaveSafePoint", false},
                                                     {"mayYield", false},
                                                     {"source", R"lua(
local h = assert(noveltea.presentation.video_playback())
assert(h:seek(400))
assert(h:cancel_waits())
-- After cancelling waits, loop can be enabled without rewinding position.
assert(h:set_loop(true))
local st = assert(h:status())
assert(st.loop == true and st.position_ms == 400 and st.state == 'playing')
)lua"}})}))}});

        auto main_instructions = jsoncons::json::array(
            {jsoncons::json::object(
                 {{"id", "spawn-helper"},
                  {"kind", "start-detached-scene"},
                  {"autosaveSafePoint", false},
                  {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "unblocker"}})},
                  {"owner", "runtime-session"},
                  {"inputs", jsoncons::json::array()}}),
             jsoncons::json::object({{"id", "blocking-play"},
                                     {"kind", "run-lua"},
                                     {"autosaveSafePoint", false},
                                     {"mayYield", true},
                                     {"source", R"lua(
local ok, err, outcome = noveltea.presentation.play_video('intro-video', { owner = 'session' })
assert(ok and err == nil and outcome == 'cancelled')
assert(Game.set_prop('count', 1))
)lua"}}),
             jsoncons::json::object(
                 {{"id", "hold"}, {"kind", "wait-input"}, {"skippable", false}})});

        auto fixture = make_cinematic_fixture(std::move(main_instructions),
                                              jsoncons::json::array({std::move(helper_scene)}));
        const auto count_prop = make_id<core::PropertyIdTag>("count");
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        auto advanced = dispatch_settled(*fixture->session,
                                         core::AdvanceTimeInput{std::chrono::milliseconds{50}});
        INFO((advanced.diagnostics.empty() ? std::string{}
                                           : advanced.diagnostics.front().code + ": " +
                                                 advanced.diagnostics.front().message));
        REQUIRE(advanced.diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count_prop).value() ==
              core::RuntimeValue{std::int64_t{1}});
        REQUIRE(fixture->presentation.cinematics.size() == 1);
        CHECK(fixture->presentation.cinematics.front().position.loop);
        CHECK(fixture->presentation.cinematics.front().position.time_ms == Catch::Approx(400.0));
    }
}

TEST_CASE("Asynchronous cinematics survive Save, Load and Rollback (#891)",
          "[runtime][cinematic][save]")
{
    using json = jsoncons::json;
    const auto movie = [](std::string id, std::string owner = "invocation") {
        return json::object(
            {{"id", std::move(id)},
             {"kind", "play-video"},
             {"owner", std::move(owner)},
             {"video", json::object({{"kind", "asset"}, {"id", "intro-video"}})},
             {"audioSource", "external"},
             {"audioAsset", json::object({{"kind", "asset"}, {"id", "intro-dub"}})},
             {"volume", 1.0},
             {"muted", false},
             {"backgroundAudioMix", "duck"},
             {"waitForCompletion", false},
             {"fit", "fill"},
             {"targetRect",
              json::object({{"x", 0.25}, {"y", 0.125}, {"width", 0.5}, {"height", 0.5}})},
             {"background", "#102030"},
             {"skipPolicy", "always"},
             {"allowPlayerControls", true},
             {"order", 0}});
    };
    const auto control = [](std::string id, json command, json wait = json::null()) {
        json result(json::object({{"id", std::move(id)},
                                  {"kind", "video-playback"},
                                  {"eventId", "movie"},
                                  {"command", std::move(command)}}));
        if (!wait.is_null())
            result["wait"] = std::move(wait);
        return result;
    };
    const auto line = [](std::string id, std::string text) {
        return json::object(
            {{"id", std::move(id)},
             {"kind", "show-text"},
             {"text", json::object({{"markup", "plain"},
                                    {"source", json::object({{"kind", "inline"},
                                                             {"text", std::move(text)}})}})},
             {"speaker", nullptr},
             {"autosaveSafePoint", false},
             {"wait", "input"}});
    };
    const auto lua = [](std::string id, std::string source) {
        return json::object({{"id", std::move(id)},
                             {"kind", "run-lua"},
                             {"autosaveSafePoint", false},
                             {"mayYield", false},
                             {"source", std::move(source)}});
    };
    const auto count = make_id<core::PropertyIdTag>("count");

    std::optional<std::uint64_t> duration = 1000;
    const auto lookup = [&duration](const core::AssetId& id,
                                    std::string_view) -> std::optional<std::uint64_t> {
        return id.text() == "intro-video" ? duration : std::nullopt;
    };
    const std::vector<StagePlaybackMarker> markers{{.id = "beat-1", .time_ms = 250.0},
                                                   {.id = "beat-2", .time_ms = 600.0}};
    const auto prepare = [&](FakePresentationRuntime& presentation) {
        presentation.track_presentation_liveness = true;
        presentation.cinematic_markers_by_video["intro-video"] = markers;
    };
    const auto make = [&](json instructions) {
        auto fixture = std::make_unique<Fixture>(
            "scene-program.json", runtime::RuntimeBudgetConfiguration{},
            [&](json& document) {
                document["resources"]["assets"].push_back(json::object(
                    {{"id", "intro-video"},
                     {"kind", "video"},
                     {"path", "assets/video/intro.mp4"},
                     {"aliases", json::array()},
                     {"cinematic", true},
                     {"markers",
                      json::array({json::object({{"id", "beat-1"}, {"timeMs", 250}}),
                                   json::object({{"id", "beat-2"}, {"timeMs", 600}})})}}));
                document["resources"]["assets"].push_back(
                    json::object({{"id", "intro-dub"},
                                  {"kind", "audio"},
                                  {"path", "assets/audio/intro-dub.flac"},
                                  {"aliases", json::array()}}));
                for (auto& prop : document["properties"].array_range()) {
                    if (prop["id"] == "count")
                        prop["defaultValue"] = 0;
                }
                auto& opening = document["definitions"]["scenes"][1];
                REQUIRE(opening["id"] == "opening");
                opening["program"]["events"] = scene_events(std::move(instructions));
                document["flowPrediction"] = nullptr;
            },
            runtime::RuntimeSession::MotionDurationLookup{}, lookup);
        prepare(fixture->presentation);
        return fixture;
    };

    // A second, independent Player: nothing from the first VM or backend can leak into it.
    struct Player {
        ScriptRuntime runtime;
        RecordingScriptPort scripts{runtime};
        FakePresentationRuntime presentation;
        std::unique_ptr<TypedRuntimeSession> session;
    };
    const auto boot = [&](Fixture& fixture) {
        auto player = std::make_unique<Player>();
        REQUIRE(player->runtime.initialize({&fixture.sources}));
        prepare_project_scripts(player->runtime, fixture.project);
        prepare(player->presentation);
        return player;
    };
    const auto load = [&](Fixture& fixture, core::TypedSaveSlotId slot) {
        auto player = boot(fixture);
        auto restored = runtime::RuntimeSession::restore(
            fixture.project, player->scripts, test_support::presentation_model(),
            player->presentation, fixture.saves, slot, "en", fixture.runtime_budget, {}, {},
            lookup);
        REQUIRE(restored);
        player->session = std::move(restored).value();
        return player;
    };
    const auto save = [](Fixture& fixture, std::uint32_t number) {
        const auto slot = core::TypedSaveSlotId::manual(number);
        REQUIRE(
            dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
        return slot;
    };
    const auto tick = [](TypedRuntimeSession& session, int ms = 0) {
        auto result =
            dispatch_settled(session, core::AdvanceTimeInput{std::chrono::milliseconds{ms}});
        INFO((result.diagnostics.empty()
                  ? std::string{}
                  : result.diagnostics.front().code + ": " + result.diagnostics.front().message));
        REQUIRE(result.diagnostics.empty());
    };

    // Position alone refreshes the retained checkpoint once per second.
    constexpr int checkpoint_refresh = 1000;

    SECTION("a movie behind dialogue restores its excerpt, mix, placement and later targets")
    {
        const bool paused = GENERATE(false, true);
        auto events = json::array(
            {movie("movie"),
             control("trim",
                     json::object({{"action", "set-range"}, {"startMs", 200}, {"endMs", 700}})),
             control("speed", json::object({{"action", "set-speed"}, {"speed", 0.5}})),
             control("volume", json::object({{"action", "set-volume"}, {"volume", 0.25}})),
             control("mute", json::object({{"action", "set-muted"}, {"muted", true}}))});
        if (paused)
            events.push_back(control("pause", json::object({{"action", "pause"}})));
        events.push_back(line("talk", "The rain has not stopped."));
        events.push_back(control("resume", json::object({{"action", "resume"}})));
        events.push_back(json::object(
            {{"id", "wait-beat"},
             {"kind", "wait-playback"},
             {"target", json::object({{"kind", "video-event"}, {"eventId", "movie"}})},
             {"wait",
              json::object({{"kind", "marker"}, {"marker", "beat-2"}, {"skippable", false}})}}));
        events.push_back(set_global_property_instruction("after-beat", "count", 7));
        events.push_back(line("end", "Done."));
        auto fixture = make(std::move(events));
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        tick(*fixture->session);
        REQUIRE(fixture->presentation.cinematics.size() == 1);
        // Unlike a blocking movie, the dialogue line is an ordinary checkpoint.
        CHECK(fixture->session->checkpoint_service().readiness().can_capture());
        fixture->presentation.cinematics.front().position.time_ms = 120.0;
        tick(*fixture->session, checkpoint_refresh);
        const auto slot = save(*fixture, 41);

        const auto encoded = fixture->saves.read_slot(slot);
        REQUIRE(encoded);
        const auto decoded =
            core::decode_save_state_text(fixture->project, encoded.value(), "async-cinematic");
        REQUIRE(decoded);
        REQUIRE(decoded.value().cinematics.size() == 1);

        auto player = load(*fixture, slot);
        REQUIRE(player->session->publish_initial_state().diagnostics.empty());
        REQUIRE(player->presentation.presentation_operations.size() == 1);
        const auto& operation =
            (player->presentation.presentation_operations.front()).get<core::PlayVideoOperation>();
        const auto& original =
            (fixture->presentation.presentation_operations.front()).get<core::PlayVideoOperation>();
        CHECK_FALSE(operation.completion);
        CHECK(operation.identity != original.identity);
        CHECK(operation.audio_source == core::compiled::CinematicAudioSource::External);
        CHECK(operation.audio_asset == original.audio_asset);
        CHECK(operation.background_audio_mix == core::compiled::CinematicBackgroundAudioMix::Duck);
        CHECK(operation.presentation == original.presentation);
        CHECK(operation.common.skippable);
        CHECK(operation.volume == Catch::Approx(0.25));
        CHECK(operation.muted);
        REQUIRE(operation.restored);
        CHECK(operation.restored->transport == ControlledStagePlayback{120.0, 0.5, paused, false,
                                                                       false,
                                                                       StageMotionRange{200, 700}});
        // The restored owner is the restored Scene invocation, not the saved frame.
        const auto& frame =
            std::get<core::SceneFrame>(player->session->presentation_state().flow_stack().back());
        CHECK(operation.owner ==
              core::PresentationOwner{core::ScenePresentationOwner{frame.frame_id, frame.scene}});

        // Later Events still reach the movie their Scene started before the save.
        REQUIRE(dispatch_settled(*player->session, core::ContinueInput{}).diagnostics.empty());
        tick(*player->session);
        REQUIRE(player->presentation.cinematics.size() == 1);
        CHECK_FALSE(player->presentation.cinematics.front().position.paused);
        CHECK(player->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{0}});
        player->presentation.cinematics.front().position.time_ms = 410.0;
        tick(*player->session, 16);
        CHECK(player->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{7}});
        // The movie was reconstructed, never started again.
        CHECK(player->presentation.presentation_operations.size() == 1);
    }

    SECTION("overlapping movies restore their own owner, order, mix and position (#892)")
    {
        json lasting(movie("lasting", "runtime-session"));
        lasting["order"] = 3;
        lasting["backgroundAudioMix"] = "pause";
        lasting["allowPlayerControls"] = false;
        auto fixture = make(json::array(
            {lasting, movie("movie"),
             control("volume", json::object({{"action", "set-volume"}, {"volume", 0.25}})),
             line("one", "First."), line("two", "Second."), line("three", "Third.")}));
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        tick(*fixture->session);
        auto& live = fixture->presentation.cinematics;
        REQUIRE(live.size() == 2);
        live[0].position.time_ms = 700.0;
        live[1].position.time_ms = 150.0;
        tick(*fixture->session, checkpoint_refresh);
        const auto slot = save(*fixture, 46);
        live[0].position.time_ms = 800.0;
        live[1].position.time_ms = 250.0;
        REQUIRE(dispatch_settled(*fixture->session, core::ContinueInput{}).diagnostics.empty());
        tick(*fixture->session, checkpoint_refresh);

        const auto check_restored = [&](Player& player, double lasting_ms, double scene_ms) {
            REQUIRE(player.session->publish_initial_state().diagnostics.empty());
            const auto& operations = player.presentation.presentation_operations;
            REQUIRE(operations.size() == 2);
            const auto& first = operations[0].get<core::PlayVideoOperation>();
            const auto& second = operations[1].get<core::PlayVideoOperation>();
            CHECK(std::holds_alternative<core::SessionPresentationOwner>(first.owner));
            CHECK(std::holds_alternative<core::ScenePresentationOwner>(second.owner));
            CHECK(first.presentation.order == 3);
            CHECK(second.presentation.order == 0);
            CHECK_FALSE(first.presentation.allow_player_controls);
            CHECK(second.presentation.allow_player_controls);
            CHECK(first.background_audio_mix == core::compiled::CinematicBackgroundAudioMix::Pause);
            CHECK(second.background_audio_mix == core::compiled::CinematicBackgroundAudioMix::Duck);
            CHECK(first.volume == Catch::Approx(1.0));
            CHECK(second.volume == Catch::Approx(0.25));
            REQUIRE(first.restored);
            REQUIRE(second.restored);
            CHECK(first.restored->transport.time_ms == Catch::Approx(lasting_ms));
            CHECK(second.restored->transport.time_ms == Catch::Approx(scene_ms));
        };
        auto loaded = load(*fixture, slot);
        check_restored(*loaded, 700.0, 150.0);

        const auto* target =
            fixture->session->checkpoint_service().rollback_history().backward_target(1);
        REQUIRE(target);
        auto player = boot(*fixture);
        auto rewound = fixture->session->prepare_rollback_candidate(
            target->id, player->scripts, player->presentation, fixture->saves);
        REQUIRE(rewound);
        player->session = std::move(rewound).value();
        check_restored(*player, 700.0, 150.0);
    }

    SECTION("a looping movie crosses checkpoints and Rollback returns to the earlier pass")
    {
        auto fixture = make(
            json::array({movie("movie"),
                         control("loop", json::object({{"action", "set-loop"}, {"loop", true}})),
                         line("one", "First."), line("two", "Second."), line("three", "Third.")}));
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        tick(*fixture->session);
        auto& position = fixture->presentation.cinematics.front().position;
        position.time_ms = 300.0;
        tick(*fixture->session, checkpoint_refresh);
        const auto first = save(*fixture, 42);
        position.time_ms = 100.0;
        position.loop_count = 1;
        REQUIRE(dispatch_settled(*fixture->session, core::ContinueInput{}).diagnostics.empty());
        position.time_ms = 450.0;
        position.loop_count = 2;
        tick(*fixture->session, checkpoint_refresh);
        const auto second = save(*fixture, 43);
        REQUIRE(dispatch_settled(*fixture->session, core::ContinueInput{}).diagnostics.empty());

        const auto restored_playback = [&](Player& player) {
            REQUIRE(player.presentation.presentation_operations.size() == 1);
            const auto& operation =
                player.presentation.presentation_operations.front().get<core::PlayVideoOperation>();
            REQUIRE(operation.restored);
            CHECK(operation.restored->transport.loop);
            return *operation.restored;
        };
        for (const auto& [slot, time, loops] :
             {std::tuple{first, 300.0, 0U}, std::tuple{second, 450.0, 2U}}) {
            auto player = load(*fixture, slot);
            REQUIRE(player->session->publish_initial_state().diagnostics.empty());
            const auto playback = restored_playback(*player);
            CHECK(playback.transport.time_ms == Catch::Approx(time));
            CHECK(playback.loop_count == loops);
        }

        const auto* target =
            fixture->session->checkpoint_service().rollback_history().backward_target(1);
        REQUIRE(target);
        auto player = boot(*fixture);
        auto rewound = fixture->session->prepare_rollback_candidate(
            target->id, player->scripts, player->presentation, fixture->saves);
        REQUIRE(rewound);
        REQUIRE(rewound.value()->publish_initial_state().diagnostics.empty());
        const auto playback = restored_playback(*player);
        CHECK(playback.loop_count == 1);
        CHECK(playback.transport.time_ms == Catch::Approx(100.0));
    }

    SECTION("Lua callbacks belong to the old VM and skipped markers do not fire after Load")
    {
        auto fixture = make(json::array({movie("movie"), lua("listen", R"lua(
_G.hits = {}
local h = assert(noveltea.presentation.video_playback({ video = 'intro-video' }))
assert(h:on('marker', function(ev) table.insert(_G.hits, ev.marker) end))
_G.old_handle = h
)lua"),
                                         line("talk", "Listen."), line("end", "Done.")}));
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        tick(*fixture->session);
        fixture->presentation.cinematics.front().position.time_ms = 300.0;
        tick(*fixture->session, checkpoint_refresh);
        CHECK(fixture->runtime.evaluate_string("table.concat(_G.hits, ',')").value() == "beat-1");
        const auto slot = save(*fixture, 44);

        auto player = load(*fixture, slot);
        REQUIRE(player->session->publish_initial_state().diagnostics.empty());
        CHECK(player->runtime.evaluate_bool("_G.hits == nil and _G.old_handle == nil").value());
        tick(*player->session, 16);
        // Re-registering after Load observes only what plays from here on.
        REQUIRE(execute_session_lua(*player->session, player->runtime, R"lua(
_G.hits = {}
local h = assert(noveltea.presentation.video_playback({ video = 'intro-video' }))
assert(assert(h:status()).position_ms == 300)
assert(h:on('marker', function(ev) table.insert(_G.hits, ev.marker) end))
)lua",
                                    "listen-again"));
        player->presentation.cinematics.front().position.time_ms = 650.0;
        tick(*player->session, 16);
        CHECK(player->runtime.evaluate_string("table.concat(_G.hits, ',')").value() == "beat-2");
    }

    SECTION("a finished movie is not restored")
    {
        auto fixture = make(json::array({movie("movie"), line("talk", "Over.")}));
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        tick(*fixture->session);
        REQUIRE(fixture->session->presentation_state().cinematics().size() == 1);
        fixture->presentation.finish_cinematic(fixture->presentation.cinematics.front().operation,
                                               PlaybackWaitOutcomeKind::Completed);
        tick(*fixture->session, 16);
        CHECK(fixture->session->presentation_state().cinematics().empty());
        auto player = load(*fixture, save(*fixture, 45));
        REQUIRE(player->session->publish_initial_state().diagnostics.empty());
        CHECK(player->presentation.presentation_operations.empty());
    }

    SECTION("unavailable media drops the movie with a warning and keeps the Load playable")
    {
        auto fixture = make(json::array({movie("movie"), line("talk", "Still here."),
                                         set_global_property_instruction("after", "count", 5),
                                         line("end", "Done.")}));
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        tick(*fixture->session);
        const auto slot = save(*fixture, 46);
        duration.reset();
        auto player = load(*fixture, slot);
        const auto initial = player->session->publish_initial_state();
        REQUIRE(initial.publication);
        REQUIRE(diagnostics_have_code(initial.diagnostics,
                                      "presentation.cinematic_restore_unavailable"));
        CHECK(std::ranges::all_of(initial.diagnostics, [](const auto& value) {
            return value.severity == core::ErrorSeverity::Warning;
        }));
        CHECK(player->session->presentation_state().cinematics().empty());
        REQUIRE(dispatch_settled(*player->session, core::ContinueInput{}).diagnostics.empty());
        CHECK(player->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{5}});
    }
}

} // namespace noveltea::script::test
