#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/flow_executor.hpp"
#include "noveltea/core/json_access.hpp"
#include "noveltea/core/save_state.hpp"
#include "noveltea/core/session_state.hpp"
#include "noveltea/core/spatial_stage.hpp"

#include <catch2/generators/catch_generators.hpp>

namespace noveltea::script::test {
using namespace runtime_session_fixture;
namespace stage_transform_tests {

static jsoncons::json parse(const char* text) { return core::json_access::parse(text).value(); }

// A complete compiled cue on Node `rig/arm` with the given fields replaced.
static jsoncons::json cue(const char* id, const char* fields)
{
    auto result = parse(R"json({
        "kind":"set-stage-transform","owner":"invocation",
        "target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["rig","arm"]}},
        "set":{},"clear":[],"resetAll":false,"durationMs":0,"easing":"linear","clock":"gameplay",
        "skippable":true,"await":false})json");
    result["id"] = id;
    const auto replaced = parse(fields);
    for (const auto& field : replaced.object_range())
        result[field.key()] = field.value();
    return result;
}

static jsoncons::json pause(const char* id)
{
    return jsoncons::json::object({{"id", id}, {"kind", "wait-input"}, {"skippable", true}});
}

static void stage(jsoncons::json& document, jsoncons::json steps)
{
    document["stages"] = parse(R"json([
        {"id":"world","space":"world-3d","nodes":[
          {"id":"rig","children":[{"id":"arm","transform":{"position":[1,2,3],"pivot":[0,1,0]}}]},
          {"id":"badge","composition":{"kind":"composition","id":"badge"}},
          {"id":"camera","camera":{"projection":"perspective-3d","fovDeg":50,"near":0.1,"far":100}}]},
        {"id":"flat","space":"canvas-2d","nodes":[{"id":"card"}]}])json");
    document["compositions"] =
        parse(R"json([{"id":"badge","inputs":{},"nodes":[{"id":"inner"}]}])json");
    document["roomStageMounts"] = parse(R"json({"start":[
        {"slotId":"main","stage":{"kind":"stage","id":"world"}},
        {"slotId":"paper","stage":{"kind":"stage","id":"flat"}}]})json");
    document["entrypoint"] =
        parse(R"json({"kind":"scene","scene":{"kind":"scene","id":"opening"}})json");
    document["definitions"]["scenes"] = parse(R"json([{
        "id":"opening","displayName":{"markup":"plain","source":{"id":1,"kind":"message"}},
        "inputs":[],"outcomes":[],
        "stage":{"kind":"staged-room","room":{"kind":"room","id":"start"}},
        "program":{"events":[]},"terminal":{"kind":"complete-game"}}])json");
    document["definitions"]["scenes"][0]["program"]["events"] = scene_events(std::move(steps));
}

static jsoncons::json steps(std::initializer_list<jsoncons::json> items)
{
    auto result = jsoncons::json::array();
    for (const auto& item : items)
        result.push_back(item);
    return result;
}

static void send(Fixture& fixture, core::RuntimeInputMessage input)
{
    const auto result = fixture.session->dispatch(input);
    for (const auto& item : result.diagnostics)
        UNSCOPED_INFO(item.code << ": " << item.message);
    REQUIRE(result.diagnostics.empty());
}

// A Scene goes on once the frame with its change is published.
static void proceed(Fixture& fixture)
{
    send(fixture, core::ContinueInput{});
    send(fixture, core::AdvanceTimeInput{std::chrono::milliseconds{1}});
}

static std::vector<core::DirectTransformOperation> eases(const Fixture& fixture)
{
    std::vector<core::DirectTransformOperation> result;
    for (const auto& operation : fixture.presentation.presentation_operations)
        if (const auto* ease = operation.get_if<core::DirectTransformOperation>())
            result.push_back(*ease);
    return result;
}

static core::TransformOverride saved(const core::SessionState& state)
{
    const auto& desired = state.stage_desired_state();
    return desired.empty() ? core::TransformOverride{} : desired.begin()->second;
}
static core::TransformOverride saved(const Fixture& fixture)
{
    return saved(fixture.session->presentation_state());
}

using Channel = core::StageNodeChannel;
} // namespace stage_transform_tests
using namespace stage_transform_tests;

TEST_CASE("A Scene transform commits at the start and eases, waits and pins", "[spatial][runtime]")
{
    Fixture fixture("minimal.json", {}, [](auto& document) {
        stage(
            document,
            steps(
                {pause("ready"),
                 cue("pin",
                     R"json({"set":{"position":[1,2,3]},"durationMs":500,"await":true})json"),
                 pause("pinned"),
                 cue("turn", R"json({"set":{"rotationDeg":[0,90,0]},"durationMs":500})json"),
                 pause("turning"),
                 cue("mix", R"json({"set":{"scale":[2,2,2]},"clear":["rotation"],"resetAll":true,
                         "durationMs":800,"easing":"ease-in-out","clock":"unscaled","await":true,
                         "skippable":false})json"),
                 pause("mixed"),
                 cue("again", R"json({"set":{"scale":[2,2,2]},"durationMs":300,"await":true})json"),
                 pause("last")}));
    });
    send(fixture, core::StartRuntimeInput{});
    const auto& state = fixture.session->presentation_state();

    // The value equals the authored one: it is saved, and nothing eases or waits.
    proceed(fixture);
    CHECK(eases(fixture).empty());
    CHECK(saved(fixture) == core::TransformOverride{.position = Vec3{1, 2, 3}});
    REQUIRE(state.blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(*state.blocker()));
    auto encoded = core::make_save_state(fixture.project, state);
    REQUIRE(encoded);
    auto restored = core::FlowExecutor::restore_session(fixture.project, encoded.value());
    REQUIRE(restored);
    CHECK(saved(restored.value()) == saved(fixture));

    // Nothing waits for this ease, so it is no barrier.
    proceed(fixture);
    REQUIRE(eases(fixture).size() == 1);
    CHECK(eases(fixture)[0].write.set == std::set{Channel::Rotation});
    CHECK(eases(fixture)[0].write.clear.empty());
    CHECK_FALSE(eases(fixture)[0].completion);
    CHECK(saved(fixture).rotation == core::euler_yxz_degrees({0, 90, 0}));
    CHECK(saved(fixture).position == Vec3{1, 2, 3});
    CHECK(fixture.session->checkpoint_service().readiness().can_capture());

    proceed(fixture);
    REQUIRE(eases(fixture).size() == 2);
    const auto mixed = eases(fixture)[1];
    CHECK(mixed.write.set == std::set{Channel::Scale});
    CHECK(mixed.write.clear == std::set{Channel::Position, Channel::Rotation});
    CHECK(mixed.common.duration == std::chrono::milliseconds{800});
    CHECK(mixed.common.easing == core::PresentationEasing::EaseInOut);
    CHECK(mixed.common.clock == core::LayoutClockDomain::UnscaledPresentation);
    CHECK_FALSE(mixed.common.skippable);
    CHECK(saved(fixture) == core::TransformOverride{.scale = Vec3{2, 2, 2}});
    CHECK_FALSE(fixture.session->checkpoint_service().readiness().can_capture());
    REQUIRE(mixed.completion);
    send(fixture, core::CompletePresentationInput{mixed.common.id, mixed.completion->owner,
                                                  mixed.completion->blocker});

    // The same value eases again only while the picture still moves.
    const bool moving = GENERATE(true, false);
    CAPTURE(moving);
    if (moving)
        fixture.presentation.running_channel_writes.insert(mixed.write.serial);
    proceed(fixture);
    CHECK(eases(fixture).size() == (moving ? 3u : 2u));
    CHECK(saved(fixture) == core::TransformOverride{.scale = Vec3{2, 2, 2}});
}

TEST_CASE("Skip makes only a skippable Scene transform instant", "[spatial][runtime]")
{
    const bool skippable = GENERATE(true, false);
    CAPTURE(skippable);
    Fixture fixture("minimal.json", {}, [&](auto& document) {
        auto move =
            cue("move", R"json({"set":{"position":[9,0,0]},"durationMs":500,"await":true})json");
        move["skippable"] = skippable;
        stage(document, steps({pause("ready"), move, pause("last")}));
    });
    send(fixture, core::StartRuntimeInput{});
    send(fixture, core::FastForwardInput{});
    CHECK(eases(fixture).size() == (skippable ? 0u : 1u));
    CHECK(saved(fixture).position == Vec3{9, 0, 0});
}

TEST_CASE("A transform change keeps pivot, billboard and unnamed channels", "[spatial]")
{
    Fixture fixture("minimal.json", {},
                    [](auto& document) { stage(document, steps({pause("ready")})); });
    send(fixture, core::StartRuntimeInput{});
    auto state = fixture.session->presentation_state();
    const auto& stages = *fixture.presentation.reconciled_snapshots.back().stages;
    const auto key = stage_node_named(stages, "arm").key;
    const core::TransformOverride full{.position = Vec3{5, 5, 5},
                                       .rotation = core::euler_yxz_degrees({0, 0, 30}),
                                       .scale = Vec3{2, 2, 2},
                                       .pivot = Vec3{1, 1, 1},
                                       .billboard = core::Billboard::Full};
    REQUIRE(state.set_stage_node_transform(fixture.project, key, full));

    auto written = state.change_stage_node_transform(
        fixture.project, key, {.position = Vec3{7, 7, 7}, .reset_all = true});
    REQUIRE(written);
    CHECK(written.value().set == std::set{Channel::Position});
    CHECK(written.value().clear == std::set{Channel::Rotation, Channel::Scale});
    CHECK(saved(state) == core::TransformOverride{.position = Vec3{7, 7, 7},
                                                  .pivot = full.pivot,
                                                  .billboard = full.billboard});
    // Only the named channel gets a new serial.
    written =
        state.change_stage_node_transform(fixture.project, key, {.clear = {Channel::Rotation}});
    REQUIRE(written);
    const auto& serials = state.stage_channel_writes().at(key).direct;
    CHECK(serials[static_cast<std::size_t>(Channel::Rotation)] == written.value().serial);
    CHECK(serials[static_cast<std::size_t>(Channel::Position)] < written.value().serial);

    const auto before = saved(state);
    const auto rejects = [&](const core::StageNodeKey& target, core::StageTransformChange change,
                             std::string_view code) {
        const auto result = state.change_stage_node_transform(fixture.project, target, change);
        REQUIRE_FALSE(result);
        CHECK(result.error().front().code == code);
        CHECK(saved(state) == before);
        CHECK(state.stage_channel_writes().at(key).direct == serials);
    };
    const core::StageTransformChange move{.position = Vec3{1, 1, 1}};
    rejects(key, {}, "spatial.empty_transform_change");
    rejects(stage_node_named(stages, "inner").key, move, "spatial.invalid_transform_target");
    auto missing = key;
    missing.address.terminal.back() = make_id<core::StageNodeIdTag>("gone");
    rejects(missing, move, "spatial.invalid_transform_target");
    rejects(stage_node_named(stages, "card").key, {.rotation_deg = Vec3{0, 5, 0}},
            "spatial.invalid_canvas_rotation");
}

TEST_CASE("Loading rejects a transform cue that can never run", "[spatial][compiled-project]")
{
    const auto [fields, code] = GENERATE(table<const char*, const char*>({
        {R"json({})json", "spatial.empty_transform_change"},
        {R"json({"set":{"scale":[1,1,1]},"clear":["scale"]})json",
         "spatial.conflicting_transform_change"},
        {R"json({"clear":["scale","scale"]})json", ""},
        {R"json({"set":{"position":[1,2]}})json", ""},
        {R"json({"set":{"pivot":[1,2,3]}})json", ""},
        {R"json({"clear":["lens"]})json", ""},
        {R"json({"resetAll":true,"target":{"slotId":"main","address":
            {"compositionInstances":[["badge"]],"terminal":["inner"]}}})json",
         "spatial.invalid_transform_target"},
        {R"json({"resetAll":true,"target":{"slotId":"main","address":
            {"compositionInstances":[],"terminal":["badge","inner"]}}})json",
         "spatial.invalid_transform_target"},
        {R"json({"set":{"rotationDeg":[1,0,0]},"target":{"slotId":"paper","address":
            {"compositionInstances":[],"terminal":["card"]}}})json",
         "spatial.invalid_canvas_rotation"},
    }));
    CAPTURE(fields);
    auto document = load_document("minimal.json");
    stage(document, steps({cue("bad", fields)}));
    const auto decoded = core::decode_compiled_project(document, "stage-transform.json");
    REQUIRE_FALSE(decoded);
    CHECK(std::ranges::any_of(decoded.error(), [&](const auto& item) {
        return std::string_view{code}.empty() || item.code == code;
    }));
    CHECK(std::ranges::all_of(decoded.error(), [](const auto& item) {
        return item.json_pointer.find("/program/") != std::string::npos;
    }));
}

TEST_CASE("Loading warns when an ambient track covers an eased transform",
          "[spatial][motion-track]")
{
    auto document = load_document("minimal.json");
    stage(document, steps({cue("move", R"json({"set":{"position":[1,0,0],"scale":[2,2,2]},
                               "clear":["rotation"],"durationMs":100})json"),
                           cue("cut", R"json({"set":{"position":[2,0,0]}})json")}));
    document["motionTracks"] = parse(R"json([{
        "id":"sway","durationMs":100,"loop":"loop","blend":"replace",
        "root":{"type":"keyframes","durationMs":100,"target":"self","property":"position",
          "frames":[{"timeMs":0,"value":[0,0,0]},{"timeMs":100,"value":[1,0,0]}]}}])json");
    document["stages"][0]["nodes"][0]["children"][0]["motion"] =
        parse(R"json([{"id":"breeze","track":{"kind":"record","id":"sway"}}])json");
    const auto decoded = core::decode_compiled_project(document, "stage-transform.json");
    REQUIRE(decoded);
    const auto warnings =
        core::eased_change_diagnostics(*decoded.value().spatial(), decoded.value().scenes());
    REQUIRE(warnings.size() == 1);
    CHECK(warnings[0].code == "motion.ease_returns_to_ambient");
    CHECK(warnings[0].json_pointer == "/scenes/opening/program/move");
    for (const char* part : {"'breeze'", "'position'", "'rig/arm'"})
        CHECK(warnings[0].message.find(part) != std::string::npos);
}

} // namespace noveltea::script::test
