#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/flow_executor.hpp"
#include "noveltea/core/json_access.hpp"
#include "noveltea/core/save_state.hpp"
#include "noveltea/core/save_state_codec.hpp"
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
    if (result["kind"] == "set-camera-lens")
        result.erase("resetAll");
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

static jsoncons::json camera_cue(const char* id, const char* kind, const char* slot,
                                 const char* node, const char* fields)
{
    auto result = cue(id, fields);
    result["kind"] = kind;
    result["target"]["slotId"] = slot;
    result["target"]["address"]["terminal"] = jsoncons::json::array({node});
    if (std::string_view{kind} == "set-camera-lens")
        result.erase("resetAll");
    return result;
}
static void add_cameras(jsoncons::json& document)
{
    document["stages"][0]["nodes"].push_back(parse(
        R"json({"id":"iso","camera":{"projection":"orthographic-3d","verticalSize":8,"near":0.1,"far":100}})json"));
    document["stages"][0]["outputs"] = parse(R"json([
        {"camera":{"compositionInstances":[],"terminal":["camera"]},"target":{"kind":"viewport"}}])json");
    document["stages"][1]["nodes"].push_back(
        parse(R"json({"id":"pan","camera":{"projection":"canvas-2d","zoom":1}})json"));
}
static const core::MountedStageNode& mounted(const Fixture& fixture, const char* name)
{
    return stage_node_named(*fixture.presentation.reconciled_snapshots.back().stages, name);
}
static core::CameraLens shown(const Fixture& fixture, const char* name)
{
    return core::camera_lens(core::stage_camera(mounted(fixture, name).attachments)->projection);
}
using Lens = core::CameraLensKind;

TEST_CASE("Scenes set, clear and ease Camera lenses alone and with a transform",
          "[spatial][camera][save][runtime]")
{
    Fixture fixture("minimal.json", {}, [](auto& document) {
        stage(document,
              steps({pause("ready"),
                     camera_cue("pin", "set-camera-lens", "main", "camera",
                                R"json({"set":{"fovDeg":50},"clear":false,"durationMs":500,
                                    "await":true})json"),
                     pause("pinned"),
                     camera_cue("dolly", "set-stage-transform", "main", "camera",
                                R"json({"set":{"position":[0,0,4],"lens":{"fovDeg":30}},
                                    "durationMs":800,"easing":"ease-in-out","await":true})json"),
                     pause("moved"),
                     camera_cue("iso", "set-camera-lens", "main", "iso",
                                R"json({"set":{"verticalSize":4},"clear":false})json"),
                     pause("iso-set"),
                     camera_cue("pan", "set-camera-lens", "paper", "pan",
                                R"json({"set":{"zoom":2},"clear":false})json"),
                     pause("pan-set"),
                     camera_cue("reset", "set-stage-transform", "main", "camera",
                                R"json({"resetAll":true})json"),
                     pause("reset-done"),
                     camera_cue("release", "set-stage-transform", "main", "camera",
                                R"json({"resetAll":true,"clear":["lens"],"durationMs":300})json"),
                     pause("released"),
                     camera_cue("free", "set-camera-lens", "main", "iso",
                                R"json({"set":{},"clear":true})json"),
                     pause("last")}));
        add_cameras(document);
    });
    send(fixture, core::StartRuntimeInput{});
    const auto& state = fixture.session->presentation_state();
    const auto rows = [&] {
        const auto save = core::make_save_state(fixture.project, state);
        REQUIRE(save);
        auto encoded = core::encode_save_state(fixture.project, save.value());
        REQUIRE(encoded);
        return std::move(encoded).value();
    };
    const auto camera = mounted(fixture, "camera").key;
    const auto iso = mounted(fixture, "iso").key;
    CHECK(rows()["presentation"]["stageNodes"].empty());

    // An equal value is saved as a pin, and nothing eases or waits.
    proceed(fixture);
    CHECK(eases(fixture).empty());
    CHECK(state.stage_camera_lens_state().at(camera) == core::CameraLens{Lens::FovDeg, 50});
    REQUIRE(rows()["presentation"]["stageNodes"].size() == 1);
    CHECK(rows()["presentation"]["stageNodes"][0]["cameraLens"] == parse(R"({"fovDeg":50.0})"));

    // One operation carries both channels.
    proceed(fixture);
    REQUIRE(eases(fixture).size() == 1);
    const auto dolly = eases(fixture)[0];
    CHECK(dolly.write.set == std::set{Channel::Position, Channel::Lens});
    REQUIRE(dolly.completion);
    CHECK(shown(fixture, "camera") == core::CameraLens{Lens::FovDeg, 30});
    CHECK(mounted(fixture, "camera").underlying_lens == core::CameraLens{Lens::FovDeg, 50});
    const auto& serials = state.stage_channel_writes().at(camera).direct;
    CHECK(serials[static_cast<std::size_t>(Channel::Lens)] ==
          serials[static_cast<std::size_t>(Channel::Position)]);
    send(fixture, core::CompletePresentationInput{dolly.common.id, dolly.completion->owner,
                                                  dolly.completion->blocker});

    // No output shows these Cameras yet.
    proceed(fixture);
    CHECK(shown(fixture, "iso") == core::CameraLens{Lens::VerticalSize, 4});
    proceed(fixture);
    CHECK(shown(fixture, "pan") == core::CameraLens{Lens::Zoom, 2});

    const auto valid = rows();
    const auto load = [&](const jsoncons::json& document) -> std::optional<core::SessionState> {
        const auto save = core::decode_save_state(fixture.project, document, "lens.json");
        if (!save)
            return std::nullopt;
        auto restored = core::FlowExecutor::restore_session(fixture.project, save.value());
        return restored ? std::optional{std::move(restored).value()} : std::nullopt;
    };
    const auto restored = load(valid);
    REQUIRE(restored);
    CHECK(restored->stage_camera_lens_state().size() == 3);
    for (const char* lens : {"{}", R"({"zoom":2})", R"({"fovDeg":180})", R"({"fovDeg":-1})",
                             R"({"fovDeg":40,"zoom":2})", R"({"near":1})"}) {
        CAPTURE(lens);
        auto broken = valid;
        for (auto& row : broken["presentation"]["stageNodes"].array_range())
            if (row["address"]["terminal"][0] == "camera")
                row["cameraLens"] = parse(lens);
        CHECK_FALSE(load(broken));
    }

    // A reset covers the transform only.
    proceed(fixture);
    CHECK_FALSE(state.stage_desired_state().contains(camera));
    CHECK(shown(fixture, "camera") == core::CameraLens{Lens::FovDeg, 30});
    proceed(fixture);
    REQUIRE(eases(fixture).size() == 2);
    CHECK(eases(fixture)[1].write.clear ==
          std::set{Channel::Position, Channel::Rotation, Channel::Scale, Channel::Lens});
    CHECK_FALSE(state.stage_camera_lens_state().contains(camera));
    CHECK(shown(fixture, "camera") == core::CameraLens{Lens::FovDeg, 50});
    CHECK_FALSE(mounted(fixture, "camera").underlying_lens);
    proceed(fixture);
    CHECK_FALSE(state.stage_camera_lens_state().contains(iso));
    CHECK(shown(fixture, "iso") == core::CameraLens{Lens::VerticalSize, 8});
}

TEST_CASE("A refused lens change leaves the transform and every channel alone", "[spatial][camera]")
{
    Fixture fixture("minimal.json", {}, [](auto& document) {
        stage(document, steps({pause("ready")}));
        add_cameras(document);
    });
    send(fixture, core::StartRuntimeInput{});
    auto state = fixture.session->presentation_state();
    const auto inf = std::numeric_limits<float>::infinity();
    const auto [node, lens, code] =
        GENERATE_COPY(table<const char*, core::CameraLens, const char*>({
            {"arm", {Lens::FovDeg, 40}, "spatial.invalid_lens_target"},
            {"camera", {Lens::Zoom, 2}, "spatial.camera_lens_projection_mismatch"},
            {"iso", {Lens::FovDeg, 40}, "spatial.camera_lens_projection_mismatch"},
            {"pan", {Lens::VerticalSize, 4}, "spatial.camera_lens_projection_mismatch"},
            {"camera", {Lens::FovDeg, 180}, "spatial.invalid_camera_lens"},
            {"iso", {Lens::VerticalSize, inf}, "spatial.invalid_camera_lens"},
            {"pan", {Lens::Zoom, 0}, "spatial.invalid_camera_lens"},
        }));
    CAPTURE(node, code);
    const auto result = state.change_stage_node_transform(
        fixture.project, mounted(fixture, node).key, {.position = Vec3{9, 9, 0}, .lens = lens});
    REQUIRE_FALSE(result);
    CHECK(result.error().front().code == code);
    CHECK(state.stage_desired_state().empty());
    CHECK(state.stage_camera_lens_state().empty());
    CHECK(state.stage_channel_writes().empty());
}

// A mirrored, nonuniform rig above the Camera, and a turned, scaled target with a pivot.
static void aim_stage(jsoncons::json& document, jsoncons::json items)
{
    for (auto& item : items.array_range())
        if (item["kind"] == "set-stage-transform" &&
            item["target"]["address"]["terminal"].size() == 2)
            item["target"]["address"]["terminal"] = parse(R"json(["rig","lens"])json");
    stage(document, std::move(items));
    document["stages"][0]["nodes"] = parse(R"json([
        {"id":"rig","transform":{"position":[1,0,0],"rotationDeg":[0,30,0],"scale":[-2,1,3]},
         "children":[{"id":"lens","transform":{"position":[0,1,4]},
            "camera":{"projection":"perspective-3d","fovDeg":50,"near":0.1,"far":100}}]},
        {"id":"judge","transform":{"position":[3,0,-2],"rotationDeg":[0,90,0],"scale":[2,2,2],
            "pivot":[0,1,0]}},
        {"id":"badge","composition":{"kind":"composition","id":"badge"}}])json");
}

static const core::MountedStage& world_stage(const Fixture& fixture)
{
    const auto& stages = fixture.presentation.reconciled_snapshots.back().stages->stages;
    return *std::ranges::find(stages, make_id<core::StageIdTag>("world"),
                              &core::MountedStage::stage);
}

static core::Mat4 committed_world(const Fixture& fixture, const char* name)
{
    const auto& stage = world_stage(fixture);
    const auto evaluated = core::evaluate_stage(
        stage, fixture.presentation.reconciled_snapshots.back().stages->desired, {}, {});
    REQUIRE(evaluated);
    for (std::size_t i = 0; i < stage.nodes.size(); ++i)
        if (stage.nodes[i].key.address.terminal.back().text() == name)
            return evaluated.value()[i].transform.world;
    FAIL("missing Node");
    return core::identity_matrix;
}

TEST_CASE("A Scene lookAt captures one rotation from the destination and the committed target",
          "[spatial][camera]")
{
    Fixture fixture("minimal.json", {}, [](auto& document) {
        const char* judge = R"json({"slotId":"main",
            "address":{"compositionInstances":[],"terminal":["judge"]}})json";
        auto move = cue("move", R"json({"set":{"position":[5,1,-2]}})json");
        move["target"] = parse(judge);
        auto leave = cue("leave", R"json({"set":{"position":[-9,1,-2]}})json");
        leave["target"] = parse(judge);
        aim_stage(document,
                  steps({pause("ready"), move,
                         cue("place", R"json({"set":{"position":[9,9,9],"scale":[4,4,4]}})json"),
                         cue("aim", R"json({"resetAll":true,"set":{"position":[1,2,3],
                             "lookAt":{"node":{"compositionInstances":[],"terminal":["judge"]},
                                       "offset":[0,1.5,1],"up":[0,1,0]}},"durationMs":500})json"),
                         pause("aimed"), leave, pause("left"),
                         cue("same", R"json({"set":{"lookAt":{"worldPoint":[7,4,-2],
                             "up":[0,1,0]}},"durationMs":500})json"),
                         pause("held")}));
    });
    send(fixture, core::StartRuntimeInput{});
    proceed(fixture);
    for (int i = 0; i < 3; ++i)
        send(fixture, core::AdvanceTimeInput{std::chrono::milliseconds{1}});

    // The offset turns and scales with the target: [5,1,-2] + turn90([0,1.5,1] * 2).
    const Vec3 face{7, 4, -2};
    const auto check_aim = [&] {
        const auto pose = core::camera_world_pose(committed_world(fixture, "lens"));
        REQUIRE(pose);
        const Vec3 to{face.x - pose->position.x, face.y - pose->position.y,
                      face.z - pose->position.z};
        const auto length = std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
        const auto turned = core::local_matrix({.rotation = pose->rotation});
        REQUIRE(turned);
        const auto forward = core::transform_vector(*turned, {0, 0, -1});
        CHECK(std::abs(forward.x - to.x / length) < 1e-3f);
        CHECK(std::abs(forward.y - to.y / length) < 1e-3f);
        CHECK(std::abs(forward.z - to.z / length) < 1e-3f);
        // The horizon stays level.
        CHECK(std::abs(core::transform_vector(*turned, {1, 0, 0}).y) < 1e-3f);
    };
    check_aim();
    REQUIRE(eases(fixture).size() == 1);
    const auto& state = fixture.session->presentation_state();
    const auto lens_transform = [](const core::SessionState& from) {
        for (const auto& [key, value] : from.stage_desired_state())
            if (key.address.terminal.back().text() == "lens")
                return value;
        return core::TransformOverride{};
    };
    const auto aimed = lens_transform(state);
    CHECK(aimed.position == Vec3{1, 2, 3});
    REQUIRE(aimed.rotation);
    CHECK_FALSE(aimed.scale);

    // Later target movement changes neither the live nor the restored shot.
    proceed(fixture);
    send(fixture, core::AdvanceTimeInput{std::chrono::milliseconds{600}});
    CHECK(lens_transform(state) == aimed);
    check_aim();
    const auto encoded = core::make_save_state(fixture.project, state);
    REQUIRE(encoded);
    const auto restored = core::FlowExecutor::restore_session(fixture.project, encoded.value());
    REQUIRE(restored);
    CHECK(lens_transform(restored.value()) == aimed);
}

TEST_CASE("A Scene aims a Node with a pivot from that pivot", "[spatial][camera]")
{
    Fixture fixture("minimal.json", {}, [&](auto& document) {
        aim_stage(document, steps({pause("ready"), cue("aim", R"json({
            "set":{"position":[2,1,0],"lookAt":{"worldPoint":[2,1,-9],"up":[0,1,0]}},
            "target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["judge"]}}
        })json"),
                                   pause("after")}));
    });
    send(fixture, core::StartRuntimeInput{});
    send(fixture, core::ContinueInput{});
    const auto pose = core::camera_world_pose(committed_world(fixture, "judge"));
    REQUIRE(pose);
    CHECK(std::abs(pose->rotation.w) > 0.9999f);
}

TEST_CASE("A lookAt that cannot be solved changes nothing", "[spatial][camera]")
{
    const auto [fields, code] = GENERATE(table<const char*, const char*>({
        // The rig puts a Camera at the local origin on world [1, 0, 0].
        {R"json({"set":{"position":[0,0,0],"lookAt":{"worldPoint":[1,0,0],"up":[0,1,0]}}})json",
         "spatial.look_at_coincident"},
        {R"json({"set":{"position":[0,0,0],"lookAt":{"worldPoint":[1,5,0],"up":[0,1,0]}}})json",
         "spatial.look_at_collinear_up"},
    }));
    CAPTURE(fields);
    Fixture fixture("minimal.json", {}, [&](auto& document) {
        aim_stage(document, steps({pause("ready"), cue("bad", fields), pause("after")}));
    });
    send(fixture, core::StartRuntimeInput{});
    const auto result = fixture.session->dispatch(core::ContinueInput{});
    CHECK(std::ranges::any_of(result.diagnostics,
                              [&](const auto& item) { return item.code == code; }));
    CHECK(fixture.session->presentation_state().stage_desired_state().empty());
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
        {R"json({"clear":["lens"]})json", "spatial.invalid_lens_target"},
        {R"json({"set":{"lens":{"fovDeg":40}}})json", "spatial.invalid_lens_target"},
        {R"json({"resetAll":true,"target":{"slotId":"main","address":
            {"compositionInstances":[["badge"]],"terminal":["inner"]}}})json",
         "spatial.invalid_transform_target"},
        {R"json({"resetAll":true,"target":{"slotId":"main","address":
            {"compositionInstances":[],"terminal":["badge","inner"]}}})json",
         "spatial.invalid_transform_target"},
        {R"json({"set":{"rotationDeg":[1,0,0]},"target":{"slotId":"paper","address":
            {"compositionInstances":[],"terminal":["card"]}}})json",
         "spatial.invalid_canvas_rotation"},
        {R"json({"set":{"lens":{"fovDeg":180}}})json", "spatial.invalid_camera_lens"},
        {R"json({"set":{"lens":{"zoom":0}}})json", "spatial.invalid_camera_lens"},
        {R"json({"set":{"lens":{"zoom":1,"fovDeg":40}}})json", ""},
        {R"json({"set":{"lens":{}}})json", ""},
        {R"json({"set":{"lens":{"fovDeg":40}},"clear":["lens"]})json",
         "spatial.conflicting_transform_change"},
        {R"json({"set":{"lookAt":{"worldPoint":[0,0,0],"up":[0,1,0]}},"target":{"slotId":"paper",
            "address":{"compositionInstances":[],"terminal":["card"]}}})json",
         "spatial.look_at_requires_world"},
        {R"json({"set":{"rotationDeg":[0,0,0],"lookAt":{"worldPoint":[0,0,0],"up":[0,1,0]}}})json",
         "spatial.conflicting_rotation_source"},
        {R"json({"set":{"lookAt":{"worldPoint":[0,0,0],"up":[0,1,0]}},"clear":["rotation"]})json",
         "spatial.conflicting_transform_change"},
        {R"json({"set":{"lookAt":{"up":[0,1,0]}}})json", "spatial.invalid_look_at_target"},
        {R"json({"set":{"lookAt":{"worldPoint":[0,0,0]}}})json", ""},
        {R"json({"set":{"lookAt":{"worldPoint":[0,0,0],"offset":[0,1,0],"up":[0,1,0]}}})json",
         "spatial.invalid_look_at_offset"},
        {R"json({"set":{"lookAt":{"worldPoint":[0,0,0],"up":[0,0,0]}}})json",
         "spatial.invalid_look_at_up"},
        {R"json({"set":{"lookAt":{"up":[0,1,0],
            "node":{"compositionInstances":[],"terminal":["gone"]}}}})json",
         "spatial.invalid_look_at_target"},
        {R"json({"set":{"lookAt":{"up":[0,1,0],
            "node":{"compositionInstances":[],"terminal":["card"]}}}})json",
         "spatial.invalid_look_at_target"},
        {R"json({"set":{"lookAt":{"up":[0,1,0],
            "node":{"compositionInstances":[["badge"]],"terminal":["inner"]}}}})json",
         ""},
        {R"json({"set":{"lookAt":{"up":[0,1,0],
            "node":{"compositionInstances":[],"terminal":["rig","arm"]}}}})json",
         "spatial.invalid_look_at_target"},
        {R"json({"kind":"set-camera-lens","set":{"zoom":2},"clear":false,"target":{"slotId":"main",
            "address":{"compositionInstances":[],"terminal":["camera"]}}})json",
         "spatial.camera_lens_projection_mismatch"},
        {R"json({"kind":"set-camera-lens","set":{"fovDeg":40},"clear":false})json",
         "spatial.invalid_lens_target"},
        {R"json({"kind":"set-camera-lens","set":{},"clear":false})json", ""},
        {R"json({"kind":"set-camera-lens","set":{"fovDeg":40},"clear":true})json",
         "spatial.conflicting_transform_change"},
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

} // namespace stage_transform_tests
} // namespace noveltea::script::test
