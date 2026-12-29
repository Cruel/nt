#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/flow_executor.hpp"
#include "noveltea/core/json_access.hpp"
#include "noveltea/core/save_state.hpp"
#include "noveltea/core/session_state.hpp"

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

TEST_CASE("Resolve hooks set inputs between the mount value and the saved override",
          "[composition][runtime][lua]")
{
    jsoncons::json steps = jsoncons::json::array();
    wait_step(steps, "ready");
    Fixture fixture("minimal.json", {}, [&](auto& document) {
        mount_badges(document, steps);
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
}

} // namespace noveltea::script::test
