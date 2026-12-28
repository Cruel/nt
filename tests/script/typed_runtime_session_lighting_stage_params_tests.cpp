#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/json_access.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "noveltea/script/stage_controller_context.hpp"

#include <catch2/generators/catch_generators.hpp>

namespace noveltea::script::test {
using namespace runtime_session_fixture;

TEST_CASE("Scene Light cues reconstruct through semantic Rollback", "[lighting]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"light-world","space":"world-3d","nodes":[
            {"id":"lamp","light":{"kind":"point"}},
            {"id":"camera","camera":{"projection":"perspective-3d"}}
          ]
        })")
                                         .value());
        document["roomStageMounts"]["start"].push_back(noveltea::core::json_access::parse(R"(
          {"slotId":"lighting","stage":{"kind":"stage","id":"light-world"}}
        )")
                                                           .value());
        auto& opening = document["definitions"]["scenes"][1];
        opening["stage"] = jsoncons::json::object(
            {{"kind", "staged-room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
        auto cue = [](const char* id, float intensity) {
            return jsoncons::json(jsoncons::json::object(
                {{"id", id},
                 {"kind", "set-stage-light"},
                 {"owner", "invocation"},
                 {"target",
                  jsoncons::json::object(
                      {{"slotId", "lighting"},
                       {"address",
                        jsoncons::json::object({{"compositionInstances", jsoncons::json::array()},
                                                {"terminal", jsoncons::json::array({"lamp"})}})}})},
                 {"patch", jsoncons::json::object({{"intensity", intensity}})}}));
        };
        auto line = [](const char* id) {
            return jsoncons::json(jsoncons::json::object(
                {{"id", id},
                 {"kind", "show-text"},
                 {"autosaveSafePoint", true},
                 {"speaker", nullptr},
                 {"text",
                  jsoncons::json::object(
                      {{"markup", "plain"},
                       {"source", jsoncons::json::object({{"kind", "inline"}, {"text", id}})}})},
                 {"wait", "input"}}));
        };
        opening["program"]["events"] = scene_events(jsoncons::json::array(
            {cue("dim", 0.5f), line("first"), cue("bright", 4.f), line("second")}));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const auto check = [](const auto& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    const auto intensity = [](const TypedRuntimeSession& session) {
        const auto& state = session.presentation_state().stage_light_state();
        REQUIRE(state.size() == 1);
        REQUIRE(state.begin()->second.intensity);
        return *state.begin()->second.intensity;
    };
    const auto settle = [&](std::uint64_t id) {
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        for (unsigned tick = 0; tick < 16 && !history.find(id); ++tick)
            check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
        REQUIRE(history.find(id));
    };
    check(dispatch_settled(*fixture.session, core::StartRuntimeInput{}));
    settle(1);
    CHECK(intensity(*fixture.session) == 0.5f);
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(2);
    CHECK(intensity(*fixture.session) == 4.f);
    const auto* target = fixture.session->rollback_target(core::RollbackInput{1});
    REQUIRE(target);
    ScriptRuntime rollback_runtime;
    REQUIRE(rollback_runtime.initialize({&fixture.sources}));
    REQUIRE(rollback_runtime.execute("function key_label() return 'Key' end", "light-rollback"));
    prepare_project_scripts(rollback_runtime, fixture.project);
    RecordingScriptPort rollback_scripts{rollback_runtime};
    FakePresentationRuntime rollback_presentation;
    auto rewound = fixture.session->prepare_rollback_candidate(
        target->id, rollback_scripts, rollback_presentation, fixture.saves);
    REQUIRE(rewound);
    check(rewound.value()->publish_initial_state());
    CHECK(intensity(*rewound.value()) == 0.5f);
}

TEST_CASE("Stage impulse Scene cues are transient and suppressed by Semantic Skip",
          "[stage-impulse]")
{
    const bool skip = GENERATE(false, true);
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        using Json = jsoncons::json;
        document["stages"].push_back(core::json_access::parse(R"({
          "id":"tactile","space":"canvas-2d","nodes":[{"id":"spring",
            "reactiveDrivers":[{"property":"position","type":"spring","stiffness":100,
                                "dampingRatio":1,"maxDisplacement":10}]}]
        })")
                                         .value());
        document["sessionStages"] = core::json_access::parse(R"([
          {"slotId":"tactile","stage":{"kind":"stage","id":"tactile"}}
        ])")
                                        .value();
        auto cue = core::json_access::parse(R"({
          "id":"first-kick","kind":"inject-stage-impulse","owner":"runtime-session",
          "target":{"slotId":"tactile","address":{"compositionInstances":[],"terminal":["spring"]}},
          "impulse":{"kind":"spring","channel":{"property":"position"},
                     "velocity":[10,0,0],"driverIndex":1}
        })")
                       .value();
        auto wait = core::json_access::parse(R"({
          "id":"first-text","kind":"show-text","autosaveSafePoint":true,"speaker":null,"wait":"input",
          "text":{"markup":"plain","source":{"kind":"inline","text":"Kick"}}
        })")
                        .value();
        auto second_cue = cue;
        second_cue["id"] = "second-kick";
        auto second_wait = wait;
        second_wait["id"] = "second-text";
        auto& opening = document["definitions"]["scenes"][1];
        opening["program"]["events"] =
            scene_events(Json::array({cue, wait, second_cue, second_wait}));
        opening["terminal"] = Json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const auto check = [](const auto& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    check(dispatch_settled(*fixture.session, core::StartRuntimeInput{}));
    const auto& impulses = fixture.presentation.stage_impulses;
    REQUIRE(impulses.size() == 1);
    const auto& [target, impulse] = impulses.front();
    CHECK(target.mount.slot.text() == "tactile");
    CHECK(target.address.terminal.front().text() == "spring");
    CHECK(std::get<core::ReactiveSpringKick>(impulse) ==
          core::ReactiveSpringKick{core::ReactiveProperty::Position, {}, Vec3{10, 0, 0}, 0});
    if (skip)
        check(dispatch_settled(*fixture.session, core::FastForwardInput{}));
    else
        check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    CHECK(impulses.size() == (skip ? 1u : 2u));
}

TEST_CASE("Particle Emitter controls clear only on nil, survive Save Load and suppress bursts on "
          "Semantic Skip",
          "[particles][stage-parameter]")
{
    const bool skip = GENERATE(false, true);
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        using Json = jsoncons::json;
        auto& interfaces = document["resources"]["materialInterfaces"];
        interfaces.push_back(
            core::json_access::parse(R"({"id":"move","parameters":[],"role":"particle-process"})")
                .value());
        interfaces.push_back(
            core::json_access::parse(R"({"id":"spark","parameters":[],"role":"particle-draw"})")
                .value());
        document["stages"].push_back(core::json_access::parse(R"({
          "id":"fx-world","space":"canvas-2d","nodes":[
            {"id":"emitter","particleEmitter":{
              "processMaterial":{"material":{"kind":"material","id":"move"},
                                 "parameters":[],"textures":[]},
              "drawMaterial":{"material":{"kind":"material","id":"spark"},
                              "parameters":[],"textures":[]},
              "maxParticles":32,"burstCount":8}},
            {"id":"plain"}
          ]
        })")
                                         .value());
        document["sessionStages"] = core::json_access::parse(R"([
          {"slotId":"fx","stage":{"kind":"stage","id":"fx-world"}}
        ])")
                                        .value();
        auto burst = core::json_access::parse(R"({
          "id":"burst-1","kind":"trigger-particle-burst","owner":"runtime-session",
          "target":{"slotId":"fx","address":{"compositionInstances":[],"terminal":["emitter"]}},
          "count":5
        })")
                         .value();
        auto set_emitting = core::json_access::parse(R"({
          "id":"pause-emit","kind":"set-particle-emitting","owner":"runtime-session",
          "target":{"slotId":"fx","address":{"compositionInstances":[],"terminal":["emitter"]}},
          "emitting":false
        })")
                                .value();
        auto wait = core::json_access::parse(R"({
          "id":"t1","kind":"show-text","autosaveSafePoint":true,"speaker":null,"wait":"input",
          "text":{"markup":"plain","source":{"kind":"inline","text":"FX"}}
        })")
                        .value();
        auto burst2 = burst;
        burst2["id"] = "burst-2";
        burst2["count"] = 7;
        auto wait2 = wait;
        wait2["id"] = "t2";
        auto& opening = document["definitions"]["scenes"][1];
        opening["program"]["events"] =
            scene_events(Json::array({burst, wait, set_emitting, burst2, wait2}));
        opening["terminal"] = Json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const auto check = [](const auto& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    check(dispatch_settled(*fixture.session, core::StartRuntimeInput{}));
    REQUIRE(fixture.presentation.particle_bursts.size() == 1);
    CHECK(fixture.presentation.particle_bursts.front().second == 5);
    if (skip)
        check(dispatch_settled(*fixture.session, core::FastForwardInput{}));
    else {
        check(dispatch_settled(*fixture.session, core::ContinueInput{}));
        check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
    }
    CHECK(fixture.presentation.particle_bursts.size() == (skip ? 1u : 2u));
    if (!skip)
        CHECK(fixture.presentation.particle_bursts.back().second == 7);
    const auto& emitting_state =
        fixture.session->presentation_state().stage_particle_emitting_state();
    REQUIRE(emitting_state.size() == 1);
    CHECK(emitting_state.begin()->second == false);

    REQUIRE(execute_session_lua(fixture, R"(
        local stages = noveltea.stages
        assert(stages.set_parameters('fx-world', 'emitter', {
            ['particleEmitter.rateScale'] = 3,
            ['particleEmitter.speedScale'] = 0.5,
        }))
        assert(not stages.set_particle_emitting('fx-world', 'emitter'))
        assert(not stages.set_particle_emitting('fx-world', 'plain', false))
        assert(not stages.set_particle_emitting('fx-world', 'emitter', 1))
        assert(not noveltea.stage_presentation.set_particle_emitting('fx', 'emitter', true))
        assert(stages.set_particle_emitting('fx-world', 'emitter', true))
    )",
                                "particle-write"));
    check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
    CHECK(fixture.session->presentation_state().stage_particle_emitting_state().begin()->second ==
          true);
    const auto slot = core::TypedSaveSlotId::manual(2);
    check(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}));
    REQUIRE(execute_session_lua(fixture, R"(
        assert(noveltea.stages.set_particle_emitting('fx-world', 'emitter', nil))
    )",
                                "particle-clear"));
    check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
    CHECK(fixture.session->presentation_state().stage_particle_emitting_state().empty());
    commit_load_candidate(fixture, slot);
    CHECK(fixture.session->presentation_state().stage_particle_emitting_state().begin()->second ==
          true);
    CHECK(std::get<double>(
              fixture.session->presentation_state().stage_parameter_state().begin()->second.at(
                  "particleEmitter.rateScale")) == 3.0);
}

TEST_CASE("Audio Source playback commands clear only on nil and survive Rollback and Save Load",
          "[spatial-audio]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        document["resources"]["assets"].push_back(noveltea::core::json_access::parse(R"({
          "aliases":[],"id":"hum","kind":"audio","path":"assets/audio/hum.ogg"
        })")
                                                      .value());
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"sound-world","space":"canvas-2d","nodes":[
            {"id":"radio","audioSource":{"asset":{"kind":"asset","id":"hum"},"playback":"loop",
             "playing":false}},
            {"id":"bell","audioSource":{"asset":{"kind":"asset","id":"hum"},"playback":"one-shot",
             "pitchJitter":2}},
            {"id":"drip","audioSource":{"asset":{"kind":"asset","id":"hum"},"playback":"interval",
             "minIntervalMs":1000,"maxIntervalMs":2000}},
            {"id":"plain"}
          ]
        })")
                                         .value());
        document["sessionStages"] = noveltea::core::json_access::parse(R"([
          {"slotId":"sound","stage":{"kind":"stage","id":"sound-world"}}
        ])")
                                        .value();
        auto cue = [](const char* id, const char* kind, const char* field, const char* value) {
            auto result = noveltea::core::json_access::parse(R"({
              "owner":"runtime-session","target":{"slotId":"sound",
                "address":{"compositionInstances":[],"terminal":["radio"]}}})")
                              .value();
            result["id"] = id;
            result["kind"] = kind;
            result[field] = noveltea::core::json_access::parse(value).value();
            return result;
        };
        auto line = [](const char* id) {
            auto result = noveltea::core::json_access::parse(R"({
              "kind":"show-text","autosaveSafePoint":true,"speaker":null,"wait":"input",
              "text":{"markup":"plain","source":{"kind":"inline","text":"line"}}})")
                              .value();
            result["id"] = id;
            return result;
        };
        auto ring = noveltea::core::json_access::parse(R"({
          "id":"ring","kind":"trigger-stage-audio","owner":"runtime-session",
          "target":{"slotId":"sound","address":{"compositionInstances":[],"terminal":["bell"]}}})")
                        .value();
        auto& opening = document["definitions"]["scenes"][1];
        opening["program"]["events"] = scene_events(jsoncons::json::array(
            {ring, cue("on", "set-stage-audio-playing", "playing", "true"),
             cue("range", "set-stage-audio-loop-range", "loopRange",
                 R"({"startMs":100,"endMs":200})"),
             line("first"), cue("off", "set-stage-audio-playing", "playing", "null"),
             cue("markers", "set-stage-audio-loop-range", "loopRange", "\"inherit\""),
             line("second")}));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const auto check = [](const auto& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    const auto audio = [](const TypedRuntimeSession& session) {
        const auto& state = session.presentation_state().stage_audio_state();
        return state.empty() ? core::StageAudioOverride{} : state.begin()->second;
    };
    const auto settle = [&](std::uint64_t id) {
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        for (unsigned tick = 0; tick < 16 && !history.find(id); ++tick)
            check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
        REQUIRE(history.find(id));
    };
    const auto trigger = [](const TypedRuntimeSession& session) {
        const auto& triggers = session.presentation_state().stage_audio_triggers();
        return triggers.empty() ? std::uint64_t{0} : triggers.begin()->second;
    };
    const core::StageAudioOverride first{.playing = true,
                                         .loop_range = core::compiled::AudioLoopRange{100, 200}};
    const core::StageAudioOverride second{.loop_range = core::compiled::AudioLoopOverride{}};
    check(dispatch_settled(*fixture.session, core::StartRuntimeInput{}));
    settle(1);
    CHECK(audio(*fixture.session) == first);
    const auto rung = trigger(*fixture.session);
    CHECK(rung != 0);
    CHECK(stage_node_named(*fixture.presentation.reconciled_snapshots.back().stages, "bell")
              .audio_trigger == rung);
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(2);
    CHECK(audio(*fixture.session) == second);
    {
        const auto* target = fixture.session->rollback_target(core::RollbackInput{1});
        REQUIRE(target);
        ScriptRuntime rollback_runtime;
        REQUIRE(rollback_runtime.initialize({&fixture.sources}));
        REQUIRE(
            rollback_runtime.execute("function key_label() return 'Key' end", "audio-rollback"));
        prepare_project_scripts(rollback_runtime, fixture.project);
        RecordingScriptPort rollback_scripts{rollback_runtime};
        FakePresentationRuntime rollback_presentation;
        auto rewound = fixture.session->prepare_rollback_candidate(
            target->id, rollback_scripts, rollback_presentation, fixture.saves);
        REQUIRE(rewound);
        check(rewound.value()->publish_initial_state());
        CHECK(audio(*rewound.value()) == first);
        CHECK(trigger(*rewound.value()) == 0);
    }

    REQUIRE(execute_session_lua(fixture, R"(
        local stages = noveltea.stages
        assert(stages.set_audio_playing('sound-world', 'radio', false))
        assert(stages.set_audio_loop_range('sound-world', 'radio', 'full'))
        for _, set in ipairs({stages.set_audio_playing, stages.set_audio_loop_range}) do
            assert(not set('sound-world', 'radio'))
            assert(not set('radio', nil))
            assert(not set())
            assert(not set('sound-world', 'plain', nil))
            assert(not set('sound-world', 'missing', nil))
            assert(not set('sound-world', 'radio', 1))
        end
        assert(not stages.set_audio_loop_range('sound-world', 'radio', {startMs=5, endMs=5}))
        assert(not stages.set_audio_loop_range('sound-world', 'radio', {startMs=0.5, endMs=5}))
        assert(not noveltea.stage_presentation.set_audio_playing('sound', 'radio', true))
        for _, value in ipairs({true, false}) do
            assert(not stages.set_audio_playing('sound-world', 'bell', value))
        end
        assert(not stages.set_audio_playing('sound-world', 'bell', nil))
        for _, node in ipairs({'bell', 'drip'}) do
            assert(not stages.set_audio_loop_range('sound-world', node, 'full'))
            assert(not stages.set_audio_loop_range('sound-world', node, nil))
        end
        for _, node in ipairs({'radio', 'drip', 'plain', 'missing'}) do
            assert(not stages.trigger_audio('sound-world', node))
        end
        assert(stages.trigger_audio('sound-world', 'bell'))
    )",
                                "stage-audio-write"));
    check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
    const core::StageAudioOverride written{.playing = false,
                                           .loop_range = core::compiled::FullAudioLoop{}};
    CHECK(audio(*fixture.session) == written);
    CHECK(trigger(*fixture.session) > rung);
    const auto slot = core::TypedSaveSlotId::manual(1);
    check(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}));
    REQUIRE(execute_session_lua(fixture, R"(
        assert(noveltea.stages.set_audio_playing('sound-world', 'radio', nil))
        assert(noveltea.stages.set_audio_loop_range('sound-world', 'radio', nil))
    )",
                                "stage-audio-clear"));
    check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
    CHECK(fixture.session->presentation_state().stage_audio_state().empty());
    commit_load_candidate(fixture, slot);
    CHECK(audio(*fixture.session) == written);
    CHECK(trigger(*fixture.session) == 0);
}

TEST_CASE("Runtime Lua Light writes merge in order and survive Save Load", "[lighting]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"light-world","space":"world-3d","nodes":[
            {"id":"lamp","light":{"kind":"spot","castShadows":true}},
            {"id":"camera","camera":{"projection":"perspective-3d"}}
          ]
        })")
                                         .value());
        document["sessionStages"] = noveltea::core::json_access::parse(R"([
          {"slotId":"lighting","stage":{"kind":"stage","id":"light-world"}}
        ])")
                                        .value();
    });
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    REQUIRE(execute_session_lua(fixture, R"(
        assert(noveltea.stages.set_light('light-world', 'lamp', {intensity=4}))
        assert(noveltea.stages.set_light('light-world', 'lamp', {enabled=false, range=20}))
        local ok, err = noveltea.stages.set_light('light-world', 'lamp', {outerConeAngleDeg=0})
        assert(not ok and err ~= nil)
        assert(not noveltea.stages.set_light('light-world', 'camera', {enabled=false}))
    )",
                                "stage-light-write"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    const auto& lights = fixture.session->presentation_state().stage_light_state();
    REQUIRE(lights.size() == 1);
    const auto expected = lights.begin()->second;
    CHECK(expected.intensity == 4);
    CHECK(expected.range == 20);
    CHECK(expected.enabled == false);
    const auto slot = core::TypedSaveSlotId::manual(1);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    REQUIRE(execute_session_lua(fixture,
                                "assert(noveltea.stages.set_light('light-world', 'lamp', {}))",
                                "stage-light-clear"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    CHECK(fixture.session->presentation_state().stage_light_state().empty());
    commit_load_candidate(fixture, slot);
    const auto& restored = fixture.session->presentation_state().stage_light_state();
    REQUIRE(restored.size() == 1);
    CHECK(restored.begin()->second == expected);
}

TEST_CASE("Runtime Lua Stage parameter writes merge, survive Save Load and keep explicit zeros",
          "[compositing][deformation]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"effects","space":"canvas-2d","nodes":[
            {"id":"group","flatten":true,"flattenBounds":{"x":0,"y":0,"width":10,"height":10},
             "gridMesh":{"columns":4,"rows":4},"compositing":{"blurRadius":8,"emission":{"strength":3}},
             "deformation":{"kind":"sway","amplitude":5}},
            {"id":"plain"}
          ]
        })")
                                         .value());
        document["sessionStages"] = noveltea::core::json_access::parse(R"([
          {"slotId":"effects","stage":{"kind":"stage","id":"effects"}}
        ])")
                                        .value();
    });
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    REQUIRE(execute_session_lua(fixture, R"(
        local set = noveltea.stages.set_parameters
        assert(set('effects', 'group', {['compositing.blurRadius']=20}))
        assert(set('effects', 'group', {['compositing.blurRadius']=0,
                                        ['compositing.emission.strength']=0,
                                        ['compositing.emission.tint']={r=0.125, g=0.25, b=0.875},
                                        ['deformation.sway.anchor']={x=0.5, y=1}}))
        for _, patch in ipairs({
            {['compositing.blurRadius']=65},
            {['compositing.blurRadius']={x=1, y=1}},
            {['compositing.mask.cutoff']=0.5},
            {['compositing.blendMode']=1},
            {['deformation.sway.anchor']={x=1}},
            {['compositing.emission.tint']={r=1, g=1}},
            {['compositing.emission.tint']={r=1, g=1, b=1, a=1}},
            {['compositing.emission.tint']={r=1, g=1, b=1.5}},
            {['compositing.emission.tint']={x=1, y=1}},
            {['compositing.emission.tint']=1},
            {['compositing.emission.strength']={r=1, g=1, b=1}},
            {['compositing.emission.strength']=65},
        }) do
            local ok, err = set('effects', 'group', patch)
            assert(not ok and err ~= nil)
        end
        assert(not set('effects', 'plain', {['compositing.blurRadius']=1}))
    )",
                                "stage-parameter-write"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    const core::StageParameterOverride expected{
        {"compositing.blurRadius", 0.},
        {"compositing.emission.strength", 0.},
        {"compositing.emission.tint", core::StageRgb{.125, .25, .875}},
        {"deformation.sway.anchor", std::array<double, 2>{.5, 1}}};
    const auto& written = fixture.session->presentation_state().stage_parameter_state();
    REQUIRE(written.size() == 1);
    CHECK(written.begin()->second == expected);
    const auto slot = core::TypedSaveSlotId::manual(1);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    REQUIRE(execute_session_lua(fixture,
                                "assert(noveltea.stages.set_parameters('effects', 'group', {}))",
                                "stage-parameter-clear"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    CHECK(fixture.session->presentation_state().stage_parameter_state().empty());
    commit_load_candidate(fixture, slot);
    const auto& restored = fixture.session->presentation_state().stage_parameter_state();
    REQUIRE(restored.size() == 1);
    CHECK(restored.begin()->second == expected);
}

TEST_CASE("Emission tint and strength stay per occurrence through Save Load and Rollback",
          "[compositing][composition]")
{
    using jsoncons::json;
    Fixture fixture("scene-program.json", {}, [](json& document) {
        document["compositions"] = core::json_access::parse(R"([
          {"id":"sign","inputs":{"glow":{"type":"number","default":2},
                                 "hue":{"type":"color","default":"#00ff00"}},
           "nodes":[{"id":"face","flatten":true,
                     "flattenBounds":{"x":0,"y":0,"width":10,"height":10},
                     "bindings":{"compositing.emission.strength":"glow",
                                 "compositing.emission.tint":"hue"},
                     "compositing":{"emission":{}}}]}
        ])")
                                       .value();
        document["stages"].push_back(core::json_access::parse(R"({
          "id":"signs","space":"canvas-2d","nodes":[
            {"id":"view","camera":{"projection":"canvas-2d"}},
            {"id":"left","composition":{"kind":"composition","id":"sign"},"inputs":{"glow":0}},
            {"id":"right","composition":{"kind":"composition","id":"sign"}}
          ],
          "outputs":[{"camera":{"compositionInstances":[],"terminal":["view"]},
                      "target":{"kind":"viewport"}}]
        })")
                                         .value());
        document["roomStageMounts"]["start"].push_back(core::json_access::parse(R"(
          {"slotId":"signs","stage":{"kind":"stage","id":"signs"}}
        )")
                                                           .value());
        auto& opening = document["definitions"]["scenes"][1];
        opening["stage"] = json::object(
            {{"kind", "staged-room"}, {"room", json::object({{"kind", "room"}, {"id", "start"}})}});
        const auto cue = [](const char* id, const char* instance, const char* patch) {
            auto value = core::json_access::parse(R"({"kind":"set-stage-parameters",
              "owner":"invocation","target":{"slotId":"signs",
              "address":{"compositionInstances":[],"terminal":["face"]}}})")
                             .value();
            value["id"] = id;
            value["target"]["address"]["compositionInstances"].push_back(json::array({instance}));
            value["patch"] = core::json_access::parse(patch).value();
            return value;
        };
        const auto line = [](const char* id) {
            auto value = core::json_access::parse(R"({"kind":"show-text","autosaveSafePoint":true,
              "speaker":null,"wait":"input",
              "text":{"markup":"plain","source":{"kind":"inline","text":"line"}}})")
                             .value();
            value["id"] = id;
            return value;
        };
        opening["program"]["events"] = scene_events(json::array(
            {cue("light", "left",
                 R"({"compositing.emission.strength":4,
                     "compositing.emission.tint":[0.125,0.25,0.875]})"),
             line("first"), cue("dim", "left", R"({"compositing.emission.strength":1})"),
             cue("off", "right", R"({"compositing.emission.strength":0})"), line("second")}));
        opening["terminal"] = json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const auto check = [](const auto& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    // What the renderer draws for each sign.
    const auto shown = [](const FakePresentationRuntime& presentation) {
        REQUIRE_FALSE(presentation.reconciled_snapshots.empty());
        const auto stages = presentation.reconciled_snapshots.back().stages;
        REQUIRE(stages);
        std::map<std::string, core::Emission> result;
        for (std::size_t i = 0; i < stages->stages.size(); ++i) {
            const auto& stage = stages->stages[i];
            if (stage.key.slot.text() != "signs")
                continue;
            for (const auto& output : stages->outputs) {
                if (output.stage != stage.key)
                    continue;
                auto frame =
                    core::evaluate_canvas_output(stage, output, {0, 0, 100, 100}, stages->desired);
                REQUIRE(frame);
                for (const auto& node : stage.nodes)
                    if (const auto group = frame.value().groups.find(node.occurrence);
                        group != frame.value().groups.end() && group->second.emission)
                        result.emplace(
                            node.key.address.composition_instances.front().front().text(),
                            *group->second.emission);
            }
        }
        REQUIRE(result.size() == 2);
        return result;
    };
    const auto settle = [&](std::uint64_t id) {
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        for (unsigned tick = 0; tick < 16 && !history.find(id); ++tick)
            check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
        REQUIRE(history.find(id));
    };
    using Signs = std::map<std::string, core::Emission>;
    const Color blue{.125f, .25f, .875f, 1}, green{0, 1, 0, 1};
    const Signs lit{{"left", {.tint = blue, .strength = 4}},
                    {"right", {.tint = green, .strength = 2}}};
    const Signs dimmed{{"left", {.tint = blue, .strength = 1}},
                       {"right", {.tint = green, .strength = 0}}};
    check(dispatch_settled(*fixture.session, core::StartRuntimeInput{}));
    settle(1);
    CHECK(shown(fixture.presentation) == lit);
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(2);
    CHECK(shown(fixture.presentation) == dimmed);

    const auto* target = fixture.session->rollback_target(core::RollbackInput{1});
    REQUIRE(target);
    ScriptRuntime rollback_runtime;
    REQUIRE(rollback_runtime.initialize({&fixture.sources}));
    REQUIRE(rollback_runtime.execute("function key_label() return 'Key' end", "emission-rollback"));
    prepare_project_scripts(rollback_runtime, fixture.project);
    RecordingScriptPort rollback_scripts{rollback_runtime};
    FakePresentationRuntime rollback_presentation;
    auto rewound = fixture.session->prepare_rollback_candidate(
        target->id, rollback_scripts, rollback_presentation, fixture.saves);
    REQUIRE(rewound);
    check(rewound.value()->publish_initial_state());
    CHECK(shown(rollback_presentation) == lit);

    const auto slot = core::TypedSaveSlotId::manual(1);
    const auto before = fixture.session->presentation_state().stage_parameter_state();
    check(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}));
    CHECK(fixture.session->presentation_state().stage_parameter_state() == before);
    commit_load_candidate(fixture, slot);
    CHECK(shown(fixture.presentation) == dimmed);
}

TEST_CASE("Finite Stage parameter Motion commits clamp on semantic skip and replay",
          "[compositing][motion-track]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        document["resources"]["assets"].push_back(noveltea::core::json_access::parse(R"({
          "aliases":[],"id":"hum","kind":"audio","path":"assets/audio/hum.ogg"})")
                                                      .value());
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"effects","space":"canvas-2d","nodes":[
            {"id":"group","flatten":true,"flattenBounds":{"x":0,"y":0,"width":10,"height":10},
             "gridMesh":{"columns":4,"rows":4},"deformation":{"kind":"sway","amplitude":4},
             "compositing":{"emission":{"strength":0}},
             "audioSource":{"asset":{"kind":"asset","id":"hum"},"playback":"loop"}}
          ]
        })")
                                         .value());
        document["roomStageMounts"]["start"].push_back(noveltea::core::json_access::parse(R"(
          {"slotId":"effects","stage":{"kind":"stage","id":"effects"}}
        )")
                                                           .value());
        document["motionTracks"] = noveltea::core::json_access::parse(R"([
          {"id":"soften","durationMs":1000,"loop":"once","blend":"additive",
           "root":{"type":"parallel","durationMs":1000,"children":[
             {"type":"keyframes","durationMs":1000,"target":"self","property":"stageParameter",
              "parameter":"deformation.sway.amplitude",
              "frames":[{"timeMs":0,"value":0},{"timeMs":1000,"value":-5}]},
             {"type":"keyframes","durationMs":1000,"target":"self","property":"stageParameter",
              "parameter":"compositing.blurRadius",
              "frames":[{"timeMs":0,"value":0},{"timeMs":1000,"value":100}]},
             {"type":"keyframes","durationMs":1000,"target":"self","property":"stageParameter",
              "parameter":"audioSource.gain",
              "frames":[{"timeMs":0,"value":0},{"timeMs":1000,"value":-5}]},
             {"type":"keyframes","durationMs":1000,"target":"self","property":"stageParameter",
              "parameter":"audioSource.pitch",
              "frames":[{"timeMs":0,"value":0},{"timeMs":1000,"value":10}]}
           ]}},
          {"id":"ignite","durationMs":1000,"loop":"once","blend":"replace",
           "root":{"type":"parallel","durationMs":1000,"children":[
             {"type":"keyframes","durationMs":1000,"target":"self","property":"stageParameter",
              "parameter":"compositing.emission.strength",
              "frames":[{"timeMs":0,"value":0},{"timeMs":1000,"value":4}]},
             {"type":"keyframes","durationMs":1000,"target":"self","property":"stageParameter",
              "parameter":"compositing.emission.tint",
              "frames":[{"timeMs":0,"value":[1,0,0]},{"timeMs":1000,"value":[0.1,0.7,0.3]}]}
           ]}},
          {"id":"flash","durationMs":1000,"loop":"once","blend":"replace",
           "root":{"type":"keyframes","durationMs":1000,"target":"self",
             "property":"stageParameter","parameter":"compositing.emission.strength",
             "frames":[{"timeMs":0,"value":0},{"timeMs":1000,"value":9}]}}
        ])")
                                       .value();
        auto& opening = document["definitions"]["scenes"][1];
        opening["stage"] = jsoncons::json::object(
            {{"kind", "staged-room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
        const auto motion = noveltea::core::json_access::parse(R"({
            "id":"soften-group","kind":"stage-motion","mode":"once","owner":"invocation",
            "target":{"slotId":"effects","address":{"compositionInstances":[],"terminal":["group"]}},
            "track":{"kind":"record","id":"soften"},"persistence":"commit",
            "await":true,"skippable":true,"playbackRate":1,"clock":"gameplay"
        })")
                                .value();
        auto ignite = motion;
        ignite["id"] = "ignite-group";
        ignite["track"]["id"] = "ignite";
        auto flash = motion;
        flash["id"] = "flash-group";
        flash["track"]["id"] = "flash";
        flash["persistence"] = "transient";
        const auto line = [](const char* id) {
            return jsoncons::json(jsoncons::json::object(
                {{"id", id},
                 {"kind", "show-text"},
                 {"autosaveSafePoint", true},
                 {"speaker", nullptr},
                 {"text",
                  jsoncons::json::object(
                      {{"markup", "plain"},
                       {"source", jsoncons::json::object({{"kind", "inline"}, {"text", id}})}})},
                 {"wait", "input"}}));
        };
        opening["program"]["events"] = scene_events(jsoncons::json::array(
            {line("first"),
             jsoncons::json::object({{"id", "delay"},
                                     {"kind", "wait-duration"},
                                     {"durationMs", 1000},
                                     {"skippable", true}}),
             motion, ignite, flash,
             jsoncons::json::object(
                 {{"id", "barrier"}, {"kind", "wait-input"}, {"skippable", false}}),
             line("second")}));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const auto check = [](const auto& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    const auto settle = [&](std::uint64_t id) {
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        for (unsigned tick = 0; tick < 16 && !history.find(id); ++tick)
            check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
        REQUIRE(history.find(id));
    };
    const auto terminal_patch = [](const TypedRuntimeSession& session) {
        const auto& parameters = session.presentation_state().stage_parameter_state();
        REQUIRE(parameters.size() == 1);
        return parameters.begin()->second;
    };
    check(dispatch_settled(*fixture.session, core::StartRuntimeInput{}));
    settle(1);
    CHECK(fixture.session->presentation_state().stage_parameter_state().empty());
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    check(dispatch_settled(*fixture.session, core::FastForwardInput{}));
    const auto terminal = terminal_patch(*fixture.session);
    // Skip lands on the same constrained values that the last played sample would show.
    // The transient flash leaves nothing behind.
    CHECK(terminal ==
          core::StageParameterOverride{{"audioSource.gain", 0.},
                                       {"audioSource.pitch", 4.},
                                       {"compositing.blurRadius", 64.},
                                       {"compositing.emission.strength", 4.},
                                       {"compositing.emission.tint", core::StageRgb{.1, .7, .3}},
                                       {"deformation.sway.amplitude", 0.}});
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(2);
    const auto slot = core::TypedSaveSlotId::manual(1);
    check(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}));
    const auto* target = fixture.session->rollback_target(core::RollbackInput{1});
    REQUIRE(target);
    ScriptRuntime replay_runtime;
    REQUIRE(replay_runtime.initialize({&fixture.sources}));
    REQUIRE(
        replay_runtime.execute("function key_label() return 'Key' end", "parameter-motion-replay"));
    prepare_project_scripts(replay_runtime, fixture.project);
    RecordingScriptPort replay_scripts{replay_runtime};
    FakePresentationRuntime replay_presentation;
    auto rewound = fixture.session->prepare_rollback_candidate(target->id, replay_scripts,
                                                               replay_presentation, fixture.saves);
    REQUIRE(rewound);
    check(rewound.value()->publish_initial_state());
    CHECK(rewound.value()->presentation_state().stage_parameter_state().empty());
    check(dispatch_settled(*rewound.value(), core::ReplayPlaybackInput{}));
    check(dispatch_settled(*rewound.value(), core::ContinueInput{}));
    check(dispatch_settled(*rewound.value(), core::FastForwardInput{}));
    CHECK(terminal_patch(*rewound.value()) == terminal);
    check(dispatch_settled(*rewound.value(), core::EndPlaybackInput{}));
    commit_load_candidate(fixture, slot);
    CHECK(terminal_patch(*fixture.session) == terminal);
}

TEST_CASE("Finite Light Motion commits clamp on semantic skip and replay",
          "[lighting][motion-track]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"light-world","space":"world-3d","nodes":[
            {"id":"lamp","light":{"kind":"spot","intensity":4,"range":10,"castShadows":true}},
            {"id":"camera","camera":{"projection":"perspective-3d"}}
          ]
        })")
                                         .value());
        document["roomStageMounts"]["start"].push_back(noveltea::core::json_access::parse(R"(
          {"slotId":"lighting","stage":{"kind":"stage","id":"light-world"}}
        )")
                                                           .value());
        document["motionTracks"] = noveltea::core::json_access::parse(R"([
          {"id":"dim-lamp","durationMs":1000,"loop":"once","blend":"additive",
           "root":{"type":"parallel","durationMs":1000,"children":[
             {"type":"keyframes","durationMs":1000,"target":"self","property":"lightIntensity",
              "frames":[{"timeMs":0,"value":0},{"timeMs":1000,"value":-5}]},
             {"type":"keyframes","durationMs":1000,"target":"self","property":"lightRange",
              "frames":[{"timeMs":0,"value":0},{"timeMs":1000,"value":-20}]}
           ]}}
        ])")
                                       .value();
        auto& opening = document["definitions"]["scenes"][1];
        opening["stage"] = jsoncons::json::object(
            {{"kind", "staged-room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
        const auto motion = noveltea::core::json_access::parse(R"({
            "id":"dim","kind":"stage-motion","mode":"once","owner":"invocation",
            "target":{"slotId":"lighting","address":{"compositionInstances":[],"terminal":["lamp"]}},
            "track":{"kind":"record","id":"dim-lamp"},"persistence":"commit",
            "await":true,"skippable":true,"playbackRate":1,"clock":"gameplay"
        })")
                                .value();
        const auto line = [](const char* id) {
            return jsoncons::json(jsoncons::json::object(
                {{"id", id},
                 {"kind", "show-text"},
                 {"autosaveSafePoint", true},
                 {"speaker", nullptr},
                 {"text",
                  jsoncons::json::object(
                      {{"markup", "plain"},
                       {"source", jsoncons::json::object({{"kind", "inline"}, {"text", id}})}})},
                 {"wait", "input"}}));
        };
        opening["program"]["events"] = scene_events(jsoncons::json::array(
            {line("first"),
             jsoncons::json::object({{"id", "delay"},
                                     {"kind", "wait-duration"},
                                     {"durationMs", 1000},
                                     {"skippable", true}}),
             motion,
             jsoncons::json::object(
                 {{"id", "barrier"}, {"kind", "wait-input"}, {"skippable", false}}),
             line("second")}));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const auto check = [](const auto& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    const auto settle = [&](std::uint64_t id) {
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        for (unsigned tick = 0; tick < 16 && !history.find(id); ++tick)
            check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
        REQUIRE(history.find(id));
    };
    const auto terminal_patch = [](const TypedRuntimeSession& session) {
        const auto& lights = session.presentation_state().stage_light_state();
        REQUIRE(lights.size() == 1);
        return lights.begin()->second;
    };
    check(dispatch_settled(*fixture.session, core::StartRuntimeInput{}));
    settle(1);
    CHECK(fixture.session->presentation_state().stage_light_state().empty());
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    check(dispatch_settled(*fixture.session, core::FastForwardInput{}));
    const auto terminal = terminal_patch(*fixture.session);
    CHECK(terminal.intensity == 0.f);
    CHECK(terminal.range == .001f);
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(2);
    const auto slot = core::TypedSaveSlotId::manual(1);
    check(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}));
    const auto* target = fixture.session->rollback_target(core::RollbackInput{1});
    REQUIRE(target);
    ScriptRuntime replay_runtime;
    REQUIRE(replay_runtime.initialize({&fixture.sources}));
    REQUIRE(replay_runtime.execute("function key_label() return 'Key' end", "light-motion-replay"));
    prepare_project_scripts(replay_runtime, fixture.project);
    RecordingScriptPort replay_scripts{replay_runtime};
    FakePresentationRuntime replay_presentation;
    auto rewound = fixture.session->prepare_rollback_candidate(target->id, replay_scripts,
                                                               replay_presentation, fixture.saves);
    REQUIRE(rewound);
    check(rewound.value()->publish_initial_state());
    CHECK(rewound.value()->presentation_state().stage_light_state().empty());
    check(dispatch_settled(*rewound.value(), core::ReplayPlaybackInput{}));
    check(dispatch_settled(*rewound.value(), core::ContinueInput{}));
    check(dispatch_settled(*rewound.value(), core::FastForwardInput{}));
    CHECK(terminal_patch(*rewound.value()) == terminal);
    check(dispatch_settled(*rewound.value(), core::EndPlaybackInput{}));
    commit_load_candidate(fixture, slot);
    CHECK(terminal_patch(*fixture.session) == terminal);
}

TEST_CASE("Ambient Controller Light commands commit atomically and survive Save Load", "[lighting]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"light-world","space":"world-3d","nodes":[
            {"id":"lamp","light":{"kind":"spot"},
             "controller":{"script":{"kind":"script","id":"light-controller"}}},
            {"id":"camera","camera":{"projection":"perspective-3d"}}
          ]
        })")
                                         .value());
        document["sessionStages"] = noveltea::core::json_access::parse(R"([
          {"slotId":"lighting","stage":{"kind":"stage","id":"light-world"}}
        ])")
                                        .value();
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "light-controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto snapshot = started.publication->stages;
    const auto& lamp = stage_node_named(*snapshot, "lamp");
    auto context = std::make_shared<StageControllerContext>(lamp.occurrence, &fixture.project);
    core::StageEvaluationSamples samples;
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    auto invoked = controllers.invoke_controller_callback(
        environment.value(),
        {.source = R"(
            local lamp = assert(__nt_controller_ctx:root())
            assert(lamp:commit_light({intensity=3, innerConeAngleDeg=20}))
            assert(not lamp:commit_light({outerConeAngleDeg=10}))
            assert(lamp:commit_light({outerConeAngleDeg=30, range=8}))
            assert(lamp:set_light({intensity=9}))
        )",
         .chunk_name = "ambient-light-controller"},
        issuer, core::ControllerCommandBatchInput{lamp.occurrence, lamp.key, {}}, context,
        snapshot.get(), &samples);
    if (!invoked)
        UNSCOPED_INFO(invoked.error().message);
    REQUIRE(invoked);
    REQUIRE(invoked.value().batch);
    REQUIRE(invoked.value().batch->commands.size() == 2);
    CHECK(fixture.session->presentation_state().stage_light_state().empty());
    auto invalid = *invoked.value().batch;
    invalid.commands.emplace_back(
        core::ControllerLightCommand{lamp.occurrence, lamp.key, {.range = -1.f}});
    CHECK(fixture.session->dispatch(invalid).disposition ==
          runtime::RuntimeInputDisposition::Failed);
    CHECK(fixture.session->presentation_state().stage_light_state().empty());
    REQUIRE(dispatch_settled(*fixture.session, *invoked.value().batch).diagnostics.empty());
    const auto expected = fixture.session->presentation_state().stage_light_state().at(lamp.key);
    CHECK(expected.intensity == 3.f);
    CHECK(expected.range == 8.f);
    CHECK(expected.inner_cone_angle_deg == 20.f);
    CHECK(expected.outer_cone_angle_deg == 30.f);
    CHECK(context->samples().at(lamp.occurrence).light.intensity == 9.f);
    const auto slot = core::TypedSaveSlotId::manual(1);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    context->retire();
    commit_load_candidate(fixture, slot);
    const auto& restored = fixture.session->presentation_state().stage_light_state();
    REQUIRE(restored.size() == 1);
    CHECK(restored.begin()->second == expected);
}

TEST_CASE("Controller Stage Parameter emission writes stay disposable until committed",
          "[compositing][stage-controller]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        document["resources"]["assets"].push_back(noveltea::core::json_access::parse(R"({
          "aliases":[],"id":"hum","kind":"audio","path":"assets/audio/hum.ogg"})")
                                                      .value());
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"signs","space":"canvas-2d","nodes":[
            {"id":"root","controller":{"script":{"kind":"script","id":"sign-controller"}},
             "children":[
              {"id":"left","flatten":true,"flattenBounds":{"x":0,"y":0,"width":10,"height":10},
               "audioSource":{"asset":{"kind":"asset","id":"hum"},"playback":"loop","gain":0.5},
               "compositing":{"emission":{"strength":0}}},
              {"id":"bell","audioSource":{"asset":{"kind":"asset","id":"hum"},
               "playback":"one-shot"}},
              {"id":"right","flatten":true,"flattenBounds":{"x":0,"y":0,"width":10,"height":10},
               "compositing":{"emission":{"strength":0}}}]}
          ]
        })")
                                         .value());
        document["sessionStages"] = noveltea::core::json_access::parse(R"([
          {"slotId":"signs","stage":{"kind":"stage","id":"signs"}}
        ])")
                                        .value();
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "sign-controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto snapshot = started.publication->stages;
    const auto& root = stage_node_named(*snapshot, "root");
    const auto& left = stage_node_named(*snapshot, "left");
    const auto& right = stage_node_named(*snapshot, "right");
    auto context = std::make_shared<StageControllerContext>(root.occurrence, &fixture.project);
    std::vector<core::StageOccurrenceId> rung;
    context->set_audio_trigger([&](core::StageOccurrenceId source) { rung.push_back(source); });
    core::StageEvaluationSamples samples;
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    auto invoked = controllers.invoke_controller_callback(
        environment.value(),
        {.source = R"(
            local tint, strength = 'compositing.emission.tint', 'compositing.emission.strength'
            local left = assert(__nt_controller_ctx:node('left'))
            assert(left:parameter(tint).g == 1)
            assert(left:commit_parameters({[strength]=2, [tint]={r=0.25, g=0.5, b=0.75}}))
            assert(left:set_parameters({[strength]=9, [tint]={r=1, g=0, b=0.5}}))
            for _, patch in ipairs({
                {[strength]=5, [tint]={r=1, g=0}},
                {[strength]=5, [tint]={r=1, g=0, b=0, a=1}},
                {[strength]=5, [tint]={x=1, y=0}},
                {[strength]=5, [tint]={r=1, g=0, x=0}},
                {[strength]=5, [tint]={r=1, g=0, b=2}},
                {[strength]=5, [tint]=1},
                {[strength]={r=1, g=1, b=1}},
            }) do
                assert(not left:set_parameters(patch))
                assert(not left:commit_parameters(patch))
            end
            local color = left:parameter(tint)
            assert(color.r == 1 and color.g == 0 and color.b == 0.5)
            assert(left:parameter(strength) == 9)
            assert(left:parameter('audioSource.gain') == 0.5)
            assert(left:commit_parameters({['audioSource.pitch']=2}))
            assert(left:set_parameters({['audioSource.gain']=0}))
            assert(not left:set_parameters({['audioSource.pitch']=5}))
            assert(not assert(__nt_controller_ctx:node('right')):set_parameters({['audioSource.gain']=0}))
            assert(assert(__nt_controller_ctx:node('bell')):trigger_audio())
            for _, name in ipairs({'left', 'right'}) do
                local ok, why = assert(__nt_controller_ctx:node(name)):trigger_audio()
                assert(ok == nil and why == 'spatial.invalid_audio_target')
            end
        )",
         .chunk_name = "sign-controller"},
        issuer, core::ControllerCommandBatchInput{root.occurrence, root.key, {}}, context,
        snapshot.get(), &samples);
    if (!invoked)
        UNSCOPED_INFO(invoked.error().message);
    REQUIRE(invoked);
    CHECK(rung == std::vector{stage_node_named(*snapshot, "bell").occurrence});
    REQUIRE(invoked.value().batch);
    REQUIRE(invoked.value().batch->commands.size() == 2);
    REQUIRE(dispatch_settled(*fixture.session, *invoked.value().batch).diagnostics.empty());
    const core::StageParameterOverride expected{
        {"audioSource.pitch", 2.},
        {"compositing.emission.strength", 2.},
        {"compositing.emission.tint", core::StageRgb{.25, .5, .75}}};
    CHECK(fixture.session->presentation_state().stage_parameter_state().at(left.key) == expected);

    // The live frame shows the disposable value on one sign only, and a reset drops it.
    samples.controllers = context->samples();
    const auto live = core::evaluate_stage_parameters(left, samples);
    CHECK(std::get<double>(live.at("compositing.emission.strength")) == 9);
    CHECK(std::get<core::StageRgb>(live.at("compositing.emission.tint")) ==
          core::StageRgb{1, 0, .5});
    CHECK(std::get<double>(live.at("audioSource.gain")) == 0);
    CHECK(core::evaluate_stage_parameters(right, samples).empty());
    const auto slot = core::TypedSaveSlotId::manual(1);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    context->retire();
    commit_load_candidate(fixture, slot);
    const auto& restored = fixture.session->presentation_state().stage_parameter_state();
    REQUIRE(restored.size() == 1);
    CHECK(restored.begin()->second == expected);
}

TEST_CASE("Durable Light Controller batches reconstruct through Rollback and Replay", "[lighting]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"light-world","space":"world-3d","nodes":[
            {"id":"lamp","light":{"kind":"point"},
             "controller":{"script":{"kind":"script","id":"light-controller"}}},
            {"id":"camera","camera":{"projection":"perspective-3d"}}
          ]
        })")
                                         .value());
        document["sessionStages"] = noveltea::core::json_access::parse(R"([
          {"slotId":"lighting","stage":{"kind":"stage","id":"light-world"}}
        ])")
                                        .value();
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "light-controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
        auto& opening = document["definitions"]["scenes"][1];
        const auto line = [](const char* id) {
            return jsoncons::json(jsoncons::json::object(
                {{"id", id},
                 {"kind", "show-text"},
                 {"text",
                  jsoncons::json::object(
                      {{"markup", "plain"},
                       {"source", jsoncons::json::object({{"kind", "inline"}, {"text", id}})}})},
                 {"speaker", nullptr},
                 {"autosaveSafePoint", false},
                 {"wait", "input"}}));
        };
        opening["program"]["events"] =
            scene_events(jsoncons::json::array({line("first"), line("second"), line("third")}));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const auto check = [](const auto& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    const auto settle = [&](std::uint64_t id) {
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        for (unsigned tick = 0; tick < 16 && !history.find(id); ++tick)
            check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
        REQUIRE(history.find(id));
    };
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    check(started);
    settle(1);
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto& lamp = stage_node_named(*started.publication->stages, "lamp");
    const auto batch = [&](core::LightOverride patch) {
        return core::ControllerCommandBatchInput{
            lamp.occurrence,
            lamp.key,
            {core::ControllerLightCommand{lamp.occurrence, lamp.key, patch}}};
    };
    const auto light = [](const TypedRuntimeSession& session) {
        const auto& lights = session.presentation_state().stage_light_state();
        REQUIRE(lights.size() == 1);
        return lights.begin()->second;
    };
    check(dispatch_settled(*fixture.session, batch({.intensity = 3.f, .range = 8.f})));
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(2);
    const auto saved = light(*fixture.session);
    const auto changed = batch({.enabled = false, .intensity = 6.f});
    check(dispatch_settled(*fixture.session, changed));
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(3);
    const auto terminal = light(*fixture.session);
    CHECK(terminal != saved);
    CHECK(terminal.range == saved.range);
    const auto* target = fixture.session->rollback_target(core::RollbackInput{1});
    REQUIRE(target);
    ScriptRuntime rollback_runtime;
    REQUIRE(rollback_runtime.initialize({&fixture.sources}));
    prepare_project_scripts(rollback_runtime, fixture.project);
    RecordingScriptPort rollback_scripts{rollback_runtime};
    FakePresentationRuntime rollback_presentation;
    auto rewound = fixture.session->prepare_rollback_candidate(
        target->id, rollback_scripts, rollback_presentation, fixture.saves);
    REQUIRE(rewound);
    check(rewound.value()->publish_initial_state());
    CHECK(light(*rewound.value()) == saved);
    check(dispatch_settled(*rewound.value(), core::ReplayPlaybackInput{}));
    auto replay = changed;
    replay.replay_ordinal = 0;
    check(dispatch_settled(*rewound.value(), replay));
    CHECK(rewound.value()->controller_replay_position() == 1);
    CHECK(light(*rewound.value()) == terminal);
    check(dispatch_settled(*rewound.value(), core::EndPlaybackInput{}));
}

} // namespace noveltea::script::test
