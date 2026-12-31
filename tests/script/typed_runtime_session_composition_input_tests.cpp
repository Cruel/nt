#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/flow_executor.hpp"
#include "noveltea/core/json_access.hpp"
#include "noveltea/core/save_state.hpp"
#include "noveltea/core/session_state.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>

namespace noveltea::script::test {
using namespace runtime_session_fixture;
namespace composition_input_tests {

static void lua_step(jsoncons::json& steps, const char* id, const char* source)
{
    steps.push_back(jsoncons::json::object({{"id", id},
                                            {"kind", "run-lua"},
                                            {"autosaveSafePoint", false},
                                            {"mayYield", true},
                                            {"source", source}}));
}

static void wait_step(jsoncons::json& steps, const char* id)
{
    steps.push_back(
        jsoncons::json::object({{"id", id}, {"kind", "wait-input"}, {"skippable", true}}));
}

// Mounts Composition `badge` twice, as `a` and as `b`, on Stage `world` in Room `start`.
static void mount_badges(jsoncons::json& document, jsoncons::json steps)
{
    const auto parse = [](const char* text) { return core::json_access::parse(text).value(); };
    document["stages"] = parse(R"json([{"id":"world","space":"world-3d","nodes":[
        {"id":"a","composition":{"kind":"composition","id":"badge"}},
        {"id":"b","composition":{"kind":"composition","id":"badge"},"inputs":{"rain":0.3}},
        {"id":"camera","camera":{"projection":"perspective-3d","fovDeg":50,"near":0.1,"far":100}}
    ]}])json");
    document["compositions"] = parse(R"json([{"id":"badge","inputs":{
        "count":{"type":"integer","default":1},
        "rain":{"type":"number","default":0.25},
        "tint":{"type":"color","default":"#ffffff"},
        "offset":{"type":"vec3","default":[0,0,0]},
        "power":{"type":"number","default":1,"max":2}},
        "nodes":[{"id":"lamp","light":{"kind":"point","color":"#ffffff","intensity":1,"range":10},
                  "bindings":{"light.intensity":"power","transform.position":"offset"}}]}])json");
    document["roomStageMounts"] =
        parse(R"json({"start":[{"slotId":"main","stage":{"kind":"stage","id":"world"}}]})json");
    document["entrypoint"] =
        parse(R"json({"kind":"scene","scene":{"kind":"scene","id":"opening"}})json");
    document["definitions"]["scenes"] = parse(R"json([{
        "id":"opening","displayName":{"markup":"plain","source":{"id":1,"kind":"message"}},
        "inputs":[],"outcomes":[],
        "stage":{"kind":"staged-room","room":{"kind":"room","id":"start"}},
        "program":{"events":[]},"terminal":{"kind":"complete-game"}}])json");
    document["definitions"]["scenes"][0]["program"]["events"] = scene_events(std::move(steps));
}

static core::CompositionInputs saved_inputs(const Fixture& fixture, const char* mount)
{
    for (const auto& [key, inputs] :
         fixture.session->presentation_state().stage_composition_inputs())
        if (key.address.terminal == core::StageNodePath{make_id<core::StageNodeIdTag>(mount)})
            return inputs;
    return {};
}

static runtime::RuntimeDispatchResult send(Fixture& fixture, core::RuntimeInputMessage input)
{
    auto result = fixture.session->dispatch(input);
    for (const auto& item : result.diagnostics)
        UNSCOPED_INFO(item.code << ": " << item.message);
    REQUIRE(result.diagnostics.empty());
    return result;
}

static std::vector<core::CompositionInputOperation> easings(const Fixture& fixture)
{
    std::vector<core::CompositionInputOperation> result;
    for (const auto& operation : fixture.presentation.presentation_operations)
        if (const auto* easing = operation.get_if<core::CompositionInputOperation>())
            result.push_back(*easing);
    return result;
}

static std::string next_step(const Fixture& fixture)
{
    const auto& stack = fixture.session->presentation_state().flow_stack();
    REQUIRE_FALSE(stack.empty());
    const auto* scene = std::get_if<core::SceneFrame>(&stack.back());
    REQUIRE(scene);
    REQUIRE(scene->position.next_step);
    return scene->position.next_step->text();
}

static const core::CompositionInputs& shown_inputs(const Fixture& fixture, const char* mount)
{
    REQUIRE_FALSE(fixture.presentation.reconciled_snapshots.empty());
    const auto& stages = fixture.presentation.reconciled_snapshots.back().stages;
    REQUIRE(stages);
    return stage_node_named(*stages, mount).composition_inputs;
}

inline const core::AdvanceTimeInput tick{std::chrono::milliseconds{1}};
} // namespace composition_input_tests
using namespace composition_input_tests;

TEST_CASE("Lua input changes keep their order, ease and wait like a Scene",
          "[composition][runtime][lua]")
{
    jsoncons::json steps = jsoncons::json::array();
    wait_step(steps, "ready");
    lua_step(steps, "change", R"lua(
        local stages = noveltea.stages
        -- Everything here publishes in this order, one easing at a time.
        assert(stages.set_inputs('world', 'a', {count=9, power=2}))
        assert(stages.set_inputs('world', 'b', {rain=0.5}, {duration_ms=1000}))
        assert(stages.set_inputs('world', 'a', {offset={1, 2, 3}}, {duration_ms=500}))
        assert(stages.set_inputs_and_wait('world', 'a', {rain=0.8, count=4},
            {duration_ms=3000, easing='ease-out', clock='unscaled', clear={'power'}}))
        -- Nothing here can ease, so it does not wait.
        assert(stages.set_inputs_and_wait('world', 'a', {count=5}, {duration_ms=100}))
        assert(stages.set_inputs('world', 'a', {count=6}, {reset=true}))
    )lua");
    wait_step(steps, "last");
    Fixture fixture("minimal.json", {}, [&](auto& document) { mount_badges(document, steps); });
    send(fixture, core::StartRuntimeInput{});
    REQUIRE(next_step(fixture) == "ready");
    send(fixture, core::ContinueInput{});

    // The instant change and the first easing publish together. The rest wait.
    REQUIRE(easings(fixture).size() == 1);
    CHECK(saved_inputs(fixture, "a") ==
          core::CompositionInputs{{"count", std::int64_t{9}}, {"power", 2.}});
    CHECK(saved_inputs(fixture, "b") == core::CompositionInputs{{"rain", .5}});
    for (int i = 0; i < 4; ++i)
        send(fixture, tick);

    const auto started = easings(fixture);
    REQUIRE(started.size() == 3);
    CHECK_FALSE(started[0].completion);
    CHECK(started[0].easing.inputs.at("rain").to == core::CompositionValue{.5});
    CHECK(started[1].easing.inputs.contains("offset"));
    const auto& awaited = started[2];
    CHECK(awaited.common.duration == std::chrono::milliseconds{3000});
    CHECK(awaited.common.easing == core::PresentationEasing::EaseOut);
    CHECK(awaited.common.clock == core::LayoutClockDomain::UnscaledPresentation);
    CHECK(awaited.easing.inputs.at("rain").to == core::CompositionValue{.8});
    CHECK_FALSE(awaited.easing.inputs.at("power").to);
    CHECK_FALSE(awaited.easing.inputs.contains("count"));
    REQUIRE(awaited.completion);
    // The final state is saved before the easing ends.
    CHECK(saved_inputs(fixture, "a") == core::CompositionInputs{{"count", std::int64_t{4}},
                                                                {"offset", Vec3{1, 2, 3}},
                                                                {"rain", .8}});
    CHECK_FALSE(fixture.session->checkpoint_service().readiness().can_capture());
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::ScriptFlowBlocker>(
        *fixture.session->presentation_state().blocker()));

    send(fixture, core::CompletePresentationInput{awaited.common.id, awaited.completion->owner,
                                                  awaited.completion->blocker});
    send(fixture, tick);
    send(fixture, tick);
    CHECK(easings(fixture).size() == 3);
    CHECK(saved_inputs(fixture, "a") == core::CompositionInputs{{"count", std::int64_t{6}}});
    CHECK(next_step(fixture) == "last");
}

TEST_CASE("Rejected Lua input changes leave the inputs alone", "[composition][runtime][lua]")
{
    jsoncons::json steps = jsoncons::json::array();
    wait_step(steps, "ready");
    Fixture fixture("minimal.json", {}, [&](auto& document) { mount_badges(document, steps); });
    send(fixture, core::StartRuntimeInput{});

    const auto run = execute_session_lua(fixture, R"lua(
        local function rejects(inputs, options, path)
            local ok, err = noveltea.stages.set_inputs('world', path or 'a', inputs, options)
            assert(ok == false and type(err) == 'string', tostring(err))
        end
        rejects({rain=0.5, nope=1})
        rejects({rain=0.5, count=1.5})
        rejects({rain='wet'})
        rejects({rain=0/0})
        rejects({tint={1, 0, 0}})
        rejects({tint='red'})
        rejects({offset={1, 2}})
        rejects({rain=0.5, power=-1})
        rejects({rain=0.5}, {clear={'rain'}})
        rejects(nil, {clear={'nope'}})
        rejects({}, {})
        rejects({rain=0.5}, {duration_ms=-1})
        rejects({rain=0.5}, {easing='bounce'})
        rejects({rain=0.5}, {duration=5})
        rejects({rain=0.5}, nil, 'camera')
        rejects({rain=0.5}, nil, 'missing')
        -- This script cannot yield.
        local ok, err = noveltea.stages.set_inputs_and_wait('world', 'a', {rain=0.5},
            {duration_ms=10})
        assert(ok == false and type(err) == 'string')
        assert(not noveltea.stage_presentation.set_inputs('a', {rain=0.5}))
    )lua",
                                         "rejected-inputs");
    if (!run)
        FAIL(run.error().message);
    send(fixture, tick);
    CHECK(fixture.session->presentation_state().stage_composition_inputs().empty());
    CHECK(easings(fixture).empty());
}

TEST_CASE("A rejected picture releases the script that waits for its easing",
          "[composition][runtime][lua]")
{
    jsoncons::json steps = jsoncons::json::array();
    wait_step(steps, "ready");
    lua_step(steps, "change", R"lua(
        assert(noveltea.stages.set_inputs_and_wait('world', 'a', {rain=0.8}, {duration_ms=3000}))
    )lua");
    wait_step(steps, "last");
    Fixture fixture("minimal.json", {}, [&](auto& document) { mount_badges(document, steps); });
    send(fixture, core::StartRuntimeInput{});
    fixture.presentation.defer_operation_publication = true;
    send(fixture, core::ContinueInput{});
    const auto started = easings(fixture);
    REQUIRE(started.size() == 1);
    REQUIRE(fixture.session->settle_presentation_publication(started[0].common.id, false));
    CHECK(saved_inputs(fixture, "a").empty());
    CHECK_FALSE(fixture.session->presentation_state().blocker());
    send(fixture, tick);
    CHECK(next_step(fixture) == "last");
}

TEST_CASE("An eased Lua change that nothing waits for can be saved at once",
          "[composition][runtime][lua]")
{
    jsoncons::json steps = jsoncons::json::array();
    wait_step(steps, "ready");
    Fixture fixture("minimal.json", {}, [&](auto& document) { mount_badges(document, steps); });
    send(fixture, core::StartRuntimeInput{});
    REQUIRE(execute_session_lua(
        fixture, "assert(noveltea.stages.set_inputs('world', 'a', {rain=0.8}, {duration_ms=3000}))",
        "eased"));
    send(fixture, tick);
    REQUIRE(easings(fixture).size() == 1);
    send(fixture, tick);
    CHECK(fixture.session->checkpoint_service().readiness().can_capture());
    auto encoded = core::make_save_state(fixture.project, fixture.session->presentation_state());
    REQUIRE(encoded);
    auto restored = core::FlowExecutor::restore_session(fixture.project, encoded.value());
    REQUIRE(restored);
    REQUIRE(restored.value().stage_composition_inputs().size() == 1);
    CHECK(restored.value().stage_composition_inputs().begin()->second ==
          core::CompositionInputs{{"rain", .8}});
}

TEST_CASE("Skip makes a skippable Lua easing instant", "[composition][runtime][lua]")
{
    const bool skippable = GENERATE(true, false);
    CAPTURE(skippable);
    jsoncons::json steps = jsoncons::json::array();
    wait_step(steps, "ready");
    lua_step(steps, "change",
             skippable ? "assert(noveltea.stages.set_inputs_and_wait('world', 'a', {rain=0.8}, "
                         "{duration_ms=3000}))"
                       : "assert(noveltea.stages.set_inputs_and_wait('world', 'a', {rain=0.8}, "
                         "{duration_ms=3000, skippable=false}))");
    wait_step(steps, "last");
    Fixture fixture("minimal.json", {}, [&](auto& document) { mount_badges(document, steps); });
    send(fixture, core::StartRuntimeInput{});
    send(fixture, core::FastForwardInput{});
    CHECK(easings(fixture).size() == (skippable ? 0u : 1u));
    CHECK(saved_inputs(fixture, "a") == core::CompositionInputs{{"rain", .8}});
    CHECK(fixture.session->presentation_state().blocker().has_value() == !skippable);
}

TEST_CASE("Tracks and direct changes write per-channel serials that no Save File keeps",
          "[motion-track][runtime]")
{
    jsoncons::json steps = jsoncons::json::array();
    wait_step(steps, "ready");
    steps.push_back(core::json_access::parse(R"({
        "id":"cue","kind":"stage-motion","mode":"once","owner":"invocation",
        "target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["a"]}},
        "track":{"kind":"record","id":"cue-track"},"persistence":"commit",
        "await":false,"skippable":true,"playbackRate":1,"clock":"gameplay"
    })")
                        .value());
    wait_step(steps, "last");
    Fixture fixture("minimal.json", {}, [&](auto& document) {
        mount_badges(document, steps);
        document["motionTracks"] = core::json_access::parse(R"([{
          "id":"cue-track","durationMs":100,"loop":"once","blend":"replace",
          "root":{"type":"keyframes","durationMs":100,"target":"self","property":"position",
            "frames":[{"timeMs":0,"value":[0,0,0]},{"timeMs":100,"value":[1,0,0]}]}
        }])")
                                       .value();
    });
    send(fixture, core::StartRuntimeInput{});
    send(fixture, core::ContinueInput{});
    const auto& operations = fixture.presentation.presentation_operations;
    const auto motion = std::ranges::find_if(operations, [](const auto& operation) {
        return operation.template get_if<core::StageMotionOperation>() != nullptr;
    });
    REQUIRE(motion != operations.end());
    const auto serial = motion->get_if<core::StageMotionOperation>()->serial;
    const auto& state = fixture.session->presentation_state();
    REQUIRE(state.stage_channel_writes().size() == 1);
    const auto key = state.stage_channel_writes().begin()->first;
    const auto writes = [&] { return state.stage_channel_writes().at(key); };
    CHECK(writes().latest == std::array<std::uint64_t, 4>{serial, 0, 0, 0});
    CHECK(writes().direct == std::array<std::uint64_t, 4>{});

    const auto mounted = [&]() -> const core::MountedStageNode& {
        return stage_node_named(*fixture.presentation.reconciled_snapshots.back().stages, "a");
    };
    CHECK(mounted().channel_writes == writes());
    // The change names the scale, and clears the position that the track committed.
    REQUIRE(fixture.session->gateway().request_stage_node_transform(mounted().occurrence, key,
                                                                    {.scale = Vec3{2, 2, 2}}));
    send(fixture, tick);
    const auto direct = writes().direct;
    CHECK(direct[0] > serial);
    CHECK(direct[2] == direct[0]);
    CHECK(direct[1] == 0);
    CHECK(mounted().channel_writes == writes());
    CHECK(mounted().channel_writes.superseded(core::StageNodeChannel::Position, serial,
                                              core::StageChannelWriter::Motion));

    auto encoded = core::make_save_state(fixture.project, state);
    REQUIRE(encoded);
    auto restored = core::FlowExecutor::restore_session(fixture.project, encoded.value());
    REQUIRE(restored);
    REQUIRE(restored.value().stage_desired_state().size() == 1);
    CHECK(restored.value().stage_desired_state().begin()->second.scale == Vec3{2, 2, 2});
    CHECK(restored.value().stage_channel_writes().empty());
}

TEST_CASE("A committed marker-only track starts in a Scene and commits no values",
          "[motion-track][runtime]")
{
    jsoncons::json steps = jsoncons::json::array();
    wait_step(steps, "ready");
    steps.push_back(core::json_access::parse(R"({
        "id":"cue","kind":"stage-motion","mode":"once","owner":"invocation",
        "target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["a"]}},
        "track":{"kind":"record","id":"cue-track"},"persistence":"commit",
        "await":false,"skippable":true,"playbackRate":1,"clock":"gameplay"
    })")
                        .value());
    wait_step(steps, "last");
    Fixture fixture("minimal.json", {}, [&](auto& document) {
        mount_badges(document, steps);
        document["motionTracks"] = core::json_access::parse(R"([{
          "id":"cue-track","durationMs":100,"loop":"once","blend":"replace",
          "markers":[{"timeMs":50,"name":"hit","signal":"cue.hit"}],
          "root":{"type":"sequence","durationMs":100,"children":[]}
        }])")
                                       .value();
    });
    send(fixture, core::StartRuntimeInput{});
    send(fixture, core::ContinueInput{});
    CHECK(std::ranges::count_if(
              fixture.presentation.presentation_operations, [](const auto& operation) {
                  return operation.template get_if<core::StageMotionOperation>() != nullptr;
              }) == 1);
    const auto& state = fixture.session->presentation_state();
    CHECK(state.stage_desired_state().empty());
    CHECK(state.stage_channel_writes().empty());
}

TEST_CASE("Resolve hooks set inputs between the mount value and the saved override",
          "[composition][runtime][lua]")
{
    jsoncons::json steps = jsoncons::json::array();
    wait_step(steps, "ready");
    steps.push_back(core::json_access::parse(R"({
        "id":"cue","kind":"stage-motion","mode":"once","owner":"invocation",
        "target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["b"]}},
        "track":{"kind":"record","id":"cue-track"},"persistence":"commit",
        "await":false,"skippable":true,"playbackRate":1,"clock":"gameplay"
    })")
                        .value());
    wait_step(steps, "last");
    Fixture fixture("minimal.json", {}, [&](auto& document) {
        mount_badges(document, steps);
        document["motionTracks"] = core::json_access::parse(R"([{
          "id":"cue-track","durationMs":100,"loop":"once","blend":"additive",
          "root":{"type":"keyframes","durationMs":100,"target":"self",
            "property":"compositionInput","parameter":"rain",
            "frames":[{"timeMs":0,"value":0},{"timeMs":100,"value":0.5}]}
        }])")
                                       .value();
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "input-hooks"},
             {"source", jsoncons::json::object({{"kind", "inline-lua"}, {"source", R"lua(
                hooks.register('stage', 'resolve', 'world', 'input-hooks', 'resolve')
                hooks.register('room', 'resolve', 'start', 'input-hooks', 'compose')
                return {
                    resolve = function(ctx, draft)
                        assert(draft:set_inputs('b', {rain=0.5, count=7}))
                        assert(draft.set_inputs(ctx.slot, 'a', {count=2}))
                        assert(not draft:set_inputs('b', {rain=0.9, power=-1}))
                        assert(not draft:set_inputs('b', {nope=1}))
                        assert(not draft:set_inputs('b', {rain=0.9}, {duration_ms=10}))
                        assert(not draft:set_inputs('camera', {rain=0.9}))
                        assert(not noveltea.stages.set_inputs('world', 'b', {rain=0.9}))
                    end,
                    compose = function(ctx, draft)
                        assert(noveltea.stage_presentation.set_inputs('a', {rain=0.6, count=3}))
                        assert(noveltea.stage_presentation.set_inputs('main', 'a', nil,
                            {clear={'count'}}))
                        assert(noveltea.stage_presentation.set_inputs('main', 'b', {rain=0.9}))
                        assert(noveltea.stage_presentation.set_inputs('b', nil, {reset=true}))
                    end
                }
             )lua"}})}}));
        document["bootstrapModule"] =
            jsoncons::json::object({{"kind", "script"}, {"id", "input-hooks"}});
    });
    send(fixture, core::StartRuntimeInput{});
    CHECK(shown_inputs(fixture, "a").at("rain") == core::CompositionValue{.6});
    // Clearing a Room value shows the Stage value.
    CHECK(shown_inputs(fixture, "a").at("count") == core::CompositionValue{std::int64_t{2}});
    CHECK(shown_inputs(fixture, "b").at("rain") == core::CompositionValue{.5});
    CHECK(shown_inputs(fixture, "b").at("count") == core::CompositionValue{std::int64_t{7}});
    CHECK(fixture.session->presentation_state().stage_composition_inputs().empty());

    REQUIRE(execute_session_lua(
        fixture, "assert(noveltea.stages.set_inputs('world', 'b', {rain=0.7}))", "override"));
    send(fixture, tick);
    CHECK(shown_inputs(fixture, "b").at("rain") == core::CompositionValue{.7});
    REQUIRE(execute_session_lua(
        fixture, "assert(noveltea.stages.set_inputs('world', 'b', nil, {clear={'rain'}}))",
        "clear-override"));
    send(fixture, tick);
    CHECK(shown_inputs(fixture, "b").at("rain") == core::CompositionValue{.5});
    send(fixture, core::ContinueInput{});
    CHECK(saved_inputs(fixture, "b") == core::CompositionInputs{{"rain", 1.0}});
}

// Global `weather` feeds input `rain` of mount `b`.
static void bind_weather(jsoncons::json& document)
{
    document["properties"].push_back(core::json_access::parse(R"json({"id":"weather",
        "label":"Weather","description":"","type":"number","nullable":true,"enumValues":[],
        "scope":"global","defaultValue":0.2})json")
                                         .value());
    document["stages"][0]["nodes"][1]["inputs"]["rain"] =
        jsoncons::json::object({{"kind", "property"}, {"property", "weather"}});
}

static void run_and_publish(Fixture& fixture, const char* source)
{
    const auto run = execute_session_lua(fixture, source, "property-input");
    if (!run)
        FAIL(run.error().message);
    send(fixture, tick);
}

TEST_CASE("A Global Property drives a mount input under every other layer",
          "[composition][runtime][lua]")
{
    jsoncons::json steps = jsoncons::json::array();
    wait_step(steps, "ready");
    const bool hooked = GENERATE(false, true);
    CAPTURE(hooked);
    Fixture fixture("minimal.json", {}, [&](auto& document) {
        mount_badges(document, steps);
        bind_weather(document);
        // `rain` reaches a Node inside the mount through a Response Mapping and a nested mount.
        auto& badge = document["compositions"][0];
        badge["nodes"].push_back(core::json_access::parse(R"json({"id":"inner",
            "composition":{"kind":"composition","id":"glow"},
            "bindings":{"inputs.level":{"input":"rain","from":[0,1],"to":[10,20]}}})json")
                                     .value());
        document["compositions"].push_back(core::json_access::parse(R"json({"id":"glow",
            "inputs":{"level":{"type":"number","default":0}},
            "nodes":[{"id":"lamp","light":{"kind":"point","color":"#ffffff","intensity":1,
                      "range":10},"bindings":{"light.intensity":"level"}}]})json")
                                               .value());
        if (!hooked)
            return;
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "input-hooks"},
             {"source", jsoncons::json::object({{"kind", "inline-lua"}, {"source", R"lua(
                hooks.register('stage', 'resolve', 'world', 'input-hooks', 'resolve')
                return { resolve = function(ctx, draft)
                    assert(draft:set_inputs('b', {rain=0.9}))
                end }
             )lua"}})}}));
        document["bootstrapModule"] =
            jsoncons::json::object({{"kind", "script"}, {"id", "input-hooks"}});
    });
    const auto rain = [&] { return shown_inputs(fixture, "b").at("rain"); };
    const auto lamp = [&] {
        const auto& stages = *fixture.presentation.reconciled_snapshots.back().stages;
        for (const auto& stage : stages.stages)
            for (const auto& node : stage.nodes)
                if (node.key.address.composition_instances.size() == 2 &&
                    node.key.address.composition_instances.front().front().text() == "b")
                    for (const auto& attachment : node.attachments)
                        if (const auto* light = std::get_if<core::Light>(&attachment))
                            return light->intensity;
        return -1.f;
    };
    send(fixture, core::StartRuntimeInput{});
    if (hooked) {
        CHECK(rain() == core::CompositionValue{.9});
        run_and_publish(fixture, "assert(Game.set_prop('weather', 0.5))");
        CHECK(rain() == core::CompositionValue{.9});
        return;
    }
    CHECK(rain() == core::CompositionValue{.2});
    CHECK(lamp() == Catch::Approx(12));
    run_and_publish(fixture, "assert(Game.set_prop('weather', 0.5))");
    CHECK(rain() == core::CompositionValue{.5});
    CHECK(lamp() == Catch::Approx(15));
    CHECK(shown_inputs(fixture, "a").at("rain") == core::CompositionValue{.25});
    CHECK(saved_inputs(fixture, "b").empty());

    run_and_publish(fixture, "assert(noveltea.stages.set_inputs('world', 'b', {rain=0.7}))");
    run_and_publish(fixture, "assert(Game.set_prop('weather', 0.6))");
    CHECK(rain() == core::CompositionValue{.7});

    auto encoded = core::make_save_state(fixture.project, fixture.session->presentation_state());
    REQUIRE(encoded);
    auto restored = core::FlowExecutor::restore_session(fixture.project, encoded.value());
    REQUIRE(restored);
    CHECK(restored.value().stage_composition_inputs().begin()->second ==
          core::CompositionInputs{{"rain", .7}});
    const auto& key = restored.value().stage_composition_inputs().begin()->first;
    const auto bound = core::property_bound_stage(fixture.project, restored.value(), key.mount,
                                                  make_id<core::StageIdTag>("world"));
    REQUIRE(bound.size() == 1);
    CHECK(bound.begin()->second.nodes[1].inputs.at("rain") == core::CompositionValue{.6});

    // An eased clear has no fixed end value, so it follows the Property.
    run_and_publish(fixture, "assert(noveltea.stages.set_inputs('world', 'b', nil, "
                             "{clear={'rain'}, duration_ms=1000}))");
    REQUIRE(easings(fixture).size() == 1);
    CHECK_FALSE(easings(fixture)[0].easing.inputs.at("rain").to);
    CHECK(rain() == core::CompositionValue{.6});
    run_and_publish(fixture, "assert(Game.set_prop('weather', 0.1))");
    CHECK(rain() == core::CompositionValue{.1});
    CHECK(saved_inputs(fixture, "b").empty());

    // Null reveals the Composition default.
    run_and_publish(fixture, "assert(Game.set_prop('weather', nil))");
    CHECK(rain() == core::CompositionValue{.25});
}

TEST_CASE("A mount input rejects Properties it cannot read", "[composition][compiled-project]")
{
    const auto rejects = [](const char* code, const std::function<void(jsoncons::json&)>& amend) {
        CAPTURE(code);
        auto document = load_document("minimal.json");
        mount_badges(document, jsoncons::json::array());
        bind_weather(document);
        amend(document);
        const auto decoded = core::decode_compiled_project(document, "minimal.json");
        REQUIRE_FALSE(decoded);
        for (const auto& item : decoded.error())
            UNSCOPED_INFO(item.code << " " << item.json_pointer << ": " << item.message);
        CHECK(std::ranges::any_of(decoded.error(),
                                  [&](const auto& item) { return item.code == code; }));
    };
    const auto weather = [](jsoncons::json& document) -> jsoncons::json& {
        return document["properties"][document["properties"].size() - 1];
    };
    rejects("composition.property_input_type", [&](auto& document) {
        weather(document)["type"] = "string";
        weather(document)["defaultValue"] = "wet";
    });
    // A Property that a Room owns has no global declaration.
    rejects("compiled_project.unresolved_reference", [&](auto& document) {
        weather(document)["scope"] = "identity";
        weather(document).erase("defaultValue");
        weather(document)["owner"] = jsoncons::json::object(
            {{"kind", "room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
    });
    rejects("compiled_project.unresolved_reference",
            [&](auto& document) { weather(document)["id"] = "climate"; });
    rejects("composition.unknown_override_input", [&](auto& document) {
        auto& inputs = document["stages"][0]["nodes"][1]["inputs"];
        const auto source = inputs["rain"];
        inputs["nope"] = source;
    });
    rejects("composition.property_input_owner", [&](auto& document) {
        document["compositions"].push_back(core::json_access::parse(R"json({"id":"outer",
            "nodes":[{"id":"inner","composition":{"kind":"composition","id":"badge"},
            "inputs":{"rain":{"kind":"property","property":"weather"}}}]})json")
                                               .value());
    });
}

} // namespace noveltea::script::test
