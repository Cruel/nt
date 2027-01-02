#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/json_access.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "noveltea/script/stage_controller_context.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>

namespace noveltea::script::test {
using namespace runtime_session_fixture;

namespace {
void add_model_playback_stage(jsoncons::json& document)
{
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "model-prop"},
                                {"kind", "model"},
                                {"path", "assets/.prepared-models/model-prop/model.ntpm"},
                                {"aliases", jsoncons::json::array()}}));
    document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"model-world","space":"world-3d","nodes":[
            {"id":"prop","model":{"asset":{"kind":"asset","id":"model-prop"},"scene":0,
              "ozzClipCount":2,"structureHash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
              "excludedClips":[1],"clipKeys":{"open":0,"excluded":1},"nodeKeys":{"door":0},
              "playbackCatalog":{"nodeCount":1,"writableNodes":[0],"clips":[
                {"duration":2,"channels":[{"node":0,"property":"translation"}]},
                {"duration":1,"channels":[{"node":0,"property":"scale"}]}]},
              "clips":[{"clip":0,"loopMode":"ping-pong","rate":1,"paused":false,"clock":"gameplay"}]}},
            {"id":"camera","camera":{"projection":"perspective-3d"}}
          ],"outputs":[{"camera":{"compositionInstances":[],"terminal":["camera"]},"target":{"kind":"viewport"}}]
        })")
                                     .value());
}

// Expression-only VRMA keeps these semantic tests independent of a GPU
// or Ozz archive. The prepared-pose and backend suites certify the actual
// evaluator and CPU-only asset admission separately.
void add_humanoid_playback_catalog(jsoncons::json& document)
{
    document["resources"]["assets"].push_back(jsoncons::json::object(
        {{"id", "model-motion"},
         {"kind", "model"},
         {"path", "assets/.prepared-models/model-motion/model.ntpm"},
         {"aliases", jsoncons::json::array()},
         {"modelVrm",
          jsoncons::json::object({{"animationOnly", true}, {"hasBoneTracks", false}})}}));
    auto& catalog = document.at("stages")
                        .at(document.at("stages").size() - 1)
                        .at("nodes")
                        .at(0)
                        .at("model")
                        .at("playbackCatalog");
    catalog["vrmExpressionKeys"] = jsoncons::json::array({"happy"});
    catalog["externalClips"]["model-motion"] = noveltea::core::json_access::parse(R"([
      {"duration":2,"channels":[],"expressionChannels":["happy"],"lookAt":true}
    ])")
                                                   .value();
    catalog["externalClipKeys"]["model-motion"]["Happy"] = 0;
    catalog["externalClipDependencies"] = jsoncons::json::array({"model-motion"});
}

jsoncons::json model_playback_mounts()
{
    return noveltea::core::json_access::parse(R"([
          {"slotId":"left","stage":{"kind":"stage","id":"model-world"}},
          {"slotId":"right","stage":{"kind":"stage","id":"model-world"}}
        ])")
        .value();
}

jsoncons::json model_instruction(const char* id, const char* action, const char* slot)
{
    return jsoncons::json::object(
        {{"id", id},
         {"kind", "model-playback"},
         {"owner", "invocation"},
         {"action", action},
         {"clip", "open"},
         {"target", jsoncons::json::object(
                        {{"slotId", slot},
                         {"address", jsoncons::json::object(
                                         {{"compositionInstances", jsoncons::json::array()},
                                          {"terminal", jsoncons::json::array({"prop"})}})}})}});
}

const core::ModelPlayback& playback_at(const TypedRuntimeSession& session, std::string_view slot)
{
    const auto& playback = session.presentation_state().model_playback_state();
    const auto found = std::ranges::find_if(
        playback, [&](const auto& item) { return item.first.mount.slot.text() == slot; });
    REQUIRE(found != playback.end());
    return found->second;
}

void bind_test_model_pose_source(FakePresentationRuntime& presentation,
                                 core::ModelMorphPose defaults = {})
{
    auto model = std::make_shared<core::PreparedModel>();
    model->nodes.resize(1);
    model->scenes = {{"world", {0}}};
    model->clips.resize(2);
    const auto bounds = std::make_shared<std::vector<std::optional<core::PreparedModelBounds>>>();
    presentation.model_pose_source =
        [model, bounds, defaults = std::move(defaults)](const core::StageSnapshot& snapshot) {
            core::ModelPoseInputMap result;
            for (const auto& stage : snapshot.stages)
                for (const auto& node : stage.nodes)
                    if (std::ranges::any_of(node.attachments, [](const auto& attachment) {
                            return std::holds_alternative<core::Model>(attachment);
                        })) {
                        auto pose = core::sample_model_pose_inputs(
                            snapshot, node, model, bounds,
                            [](auto, auto, float seconds) {
                                return core::ModelClipPose{{.position = Vec3{seconds, 0, 0}}};
                            },
                            {}, defaults);
                        REQUIRE(pose);
                        result.emplace(node.occurrence, std::move(pose).value());
                    }
            return result;
        };
}
} // namespace

TEST_CASE("Runtime tracked Model clickability reconstructs after Load and semantic Replay",
          "[model-motion]")
{
    bool bound_track = false;
    SECTION("Durable gameplay Model Clip") {}
    SECTION("Durable gameplay Model Motion Track") { bound_track = true; }
    const bool socketed = GENERATE(false, true);
    const auto amend = [&](jsoncons::json& document) {
        add_model_playback_stage(document);
        auto& prop = document["stages"][document["stages"].size() - 1]["nodes"][0];
        prop["transform"] =
            jsoncons::json::object({{"position", jsoncons::json::array({0, 0, -6})}});
        prop["model"]["playbackCatalog"]["nodeParents"] = jsoncons::json::array({nullptr});
        prop["model"]["clips"][0]["loopMode"] = "once";
        if (bound_track) {
            prop["model"].erase("clips");
            document["motionTracks"] = noveltea::core::json_access::parse(R"([
                {"id":"open-door","durationMs":2000,"loop":"ping-pong","clock":"gameplay",
                 "root":{"type":"keyframes","durationMs":2000,"target":"self","modelNode":"door",
                    "property":"position","frames":[{"timeMs":0,"value":[0,0,0]},
                                                   {"timeMs":2000,"value":[2,0,0]}]}},
                {"id":"rise","durationMs":3000,"loop":"ping-pong","clock":"gameplay",
                 "blend":"additive",
                 "root":{"type":"keyframes","durationMs":3000,"target":"self","modelNode":"door",
                    "property":"position","frames":[{"timeMs":0,"value":[0,0,0]},
                                                   {"timeMs":3000,"value":[0,0.5,0]}]}}
            ])")
                                           .value();
            prop["motion"] = noveltea::core::json_access::parse(R"([
                {"id":"open","track":{"kind":"record","id":"open-door"}},
                {"id":"rise","track":{"kind":"record","id":"rise"},"playbackRate":0.5}
            ])")
                                 .value();
        }
        prop["inputRegions"] = noveltea::core::json_access::parse(R"([
            {"id":"handle","modelNode":"door","shape":"rect",
             "rect":{"x":-0.25,"y":-0.25,"width":0.5,"height":0.5}}
        ])")
                                   .value();
        if (socketed) {
            prop.erase("inputRegions");
            prop["children"] = noveltea::core::json_access::parse(R"([
                {"id":"grip","modelSocket":{"binding":"door"},
                 "dropSurface":{"kind":"world-slots","slots":[
                    {"anchor":{"compositionInstances":[],"terminal":["prop","grip"]}}]},
                 "inputRegions":[{"id":"handle","shape":"rect",
                    "rect":{"x":-0.25,"y":-0.25,"width":0.5,"height":0.5}}]}
            ])")
                                   .value();
            document["roomDropSurfaces"] = noveltea::core::json_access::parse(R"({
                "start":[{"slotId":"main",
                          "node":{"compositionInstances":[],"terminal":["prop","grip"]}}]
            })")
                                               .value();
        }
        auto& mounts = document["roomStageMounts"]["start"];
        auto& bindings = mounts[0]["regionBindings"];
        bindings.erase(
            std::remove_if(bindings.array_range().begin(), bindings.array_range().end(),
                           [](const auto& entry) { return entry["regionId"] == "north-door"; }),
            bindings.array_range().end());
        mounts.push_back(noveltea::core::json_access::parse(R"(
            {"slotId":"main","stage":{"kind":"stage","id":"model-world"},
             "regionBindings":[{"node":{"compositionInstances":[],"terminal":["prop"]},
             "regionId":"handle","target":{"kind":"exit","exitId":"north-exit"}}]}
        )")
                             .value());
        if (socketed)
            mounts[mounts.size() - 1]["regionBindings"][0]["node"]["terminal"] =
                jsoncons::json::array({"prop", "grip"});
    };
    const core::compiled::ResolvedHotspotTarget target = core::compiled::RoomExitRef{
        make_id<core::RoomIdTag>("start"), make_id<core::RoomExitIdTag>("north-exit")};
    const auto check = [](const auto& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    const auto witness = [&](TypedRuntimeSession& session) {
        const auto clickable = session.spatial_clickability(target);
        REQUIRE(clickable.verdict == core::SpatialClickabilityVerdict::Verified);
        REQUIRE(clickable.witness);
        return *clickable.witness;
    };
    Fixture fixture("interaction-program.json", {}, amend);
    bind_test_model_pose_source(fixture.presentation);
    check(dispatch_settled(*fixture.session, core::StartRuntimeInput{}));
    const auto initial = witness(*fixture.session);
    check(dispatch_settled(*fixture.session,
                           core::AdvanceTimeInput{std::chrono::milliseconds{1000}}));
    const auto live = witness(*fixture.session);
    CHECK(live.x > initial.x);
    REQUIRE(execute_session_lua(fixture, "assert(Game.pause())", "model-motion-pause"));
    check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
    check(
        dispatch_settled(*fixture.session, core::AdvanceTimeInput{std::chrono::milliseconds{500}}));
    CHECK(witness(*fixture.session) == live);
    REQUIRE(execute_session_lua(fixture, "assert(Game.resume())", "model-motion-resume"));
    check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
    if (bound_track) {
        const auto& phases = fixture.session->presentation_state().model_motion_phases();
        REQUIRE(phases.size() == 1);
        CHECK(phases.begin()->second.begin()->second.elapsed_us == 1000000);
        CHECK(phases.begin()->second.begin()->second.track.id.text() == "open-door");
        CHECK(phases.begin()->second.size() == 2);
    }
    const auto slot = core::TypedSaveSlotId::manual(1);
    check(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}));
    commit_load_candidate(fixture, slot);
    if (socketed) {
        // No query has sampled the Model since Load.
        REQUIRE(execute_session_lua(fixture, "assert(noveltea.interactables.drop('coin', 'start'))",
                                    "model-socket-drop"));
        check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
        const auto coin = fixture.session->gateway().interactable_state(
            core::InteractableInstanceId::create("coin").value());
        REQUIRE(coin);
        REQUIRE(coin.value().dynamic_room_occurrence);
        const auto* dropped = std::get_if<core::StageRootDropPlacement>(
            &coin.value().dynamic_room_occurrence->placement);
        REQUIRE(dropped);
        CHECK(dropped->stage_position.x == Catch::Approx(1));
        CHECK(dropped->stage_position.z == Catch::Approx(-6));
    }
    CHECK(witness(*fixture.session) == live);
    if (bound_track)
        CHECK(fixture.session->presentation_state()
                  .model_motion_phases()
                  .begin()
                  ->second.begin()
                  ->second.elapsed_us == 1000000);
    check(dispatch_settled(
        *fixture.session,
        core::NavigateRoomInput{std::get<core::compiled::RoomExitRef>(target).exit_id}));
    REQUIRE(fixture.session->presentation_state().room_visit());
    CHECK(fixture.session->presentation_state().room_visit()->room.text() == "hall");

    Fixture replay("interaction-program.json", {}, amend);
    bind_test_model_pose_source(replay.presentation);
    check(dispatch_settled(*replay.session, core::StartRuntimeInput{}));
    check(replay.session->dispatch(core::BeginPlaybackInput{}));
    for (unsigned i = 0; i < 4; ++i)
        check(dispatch_settled(*replay.session,
                               core::AdvanceTimeInput{std::chrono::milliseconds{250}}));
    CHECK(witness(*replay.session) == live);
    if (bound_track)
        CHECK(replay.session->presentation_state()
                  .model_motion_phases()
                  .begin()
                  ->second.begin()
                  ->second.elapsed_us == 1000000);
    check(dispatch_settled(
        *replay.session,
        core::NavigateRoomInput{std::get<core::compiled::RoomExitRef>(target).exit_id}));
    REQUIRE(replay.session->presentation_state().room_visit());
    CHECK(replay.session->presentation_state().room_visit()->room.text() == "hall");
    check(replay.session->dispatch(core::EndPlaybackInput{}));
}

TEST_CASE("Stage Controller Model queries and commits preserve callback and durable boundaries",
          "[model-controller]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        document["sessionStages"] = model_playback_mounts();
        auto& prop = document["stages"][document["stages"].size() - 1]["nodes"][0];
        auto& catalog = prop["model"]["playbackCatalog"];
        catalog["morphChannels"] =
            jsoncons::json::array({jsoncons::json::object({{"node", 0}, {"target", 0}}),
                                   jsoncons::json::object({{"node", 0}, {"target", 1}})});
        catalog["morphKeys"]["smile"] = jsoncons::json(catalog.at("morphChannels"));
        prop["controller"] = jsoncons::json::object(
            {{"script", jsoncons::json::object({{"kind", "script"}, {"id", "controller"}})}});
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto snapshot = started.publication->stages;
    const core::MountedStageNode* left = nullptr;
    const core::MountedStageNode* right = nullptr;
    for (const auto& stage : snapshot->stages)
        for (const auto& node : stage.nodes)
            if (node.authored.path.back().text() == "prop") {
                if (stage.key.slot.text() == "left")
                    left = &node;
                if (stage.key.slot.text() == "right")
                    right = &node;
            }
    REQUIRE(left);
    REQUIRE(right);
    auto prepared = std::make_shared<core::PreparedModel>();
    prepared->scenes = {{"world", {0}}};
    prepared->nodes.resize(1);
    prepared->nodes[0].local[12] = 2;
    prepared->clips.resize(2);
    auto bounds = std::make_shared<std::vector<std::optional<core::PreparedModelBounds>>>();
    core::StageEvaluationSamples samples;
    for (auto* target : {left, right}) {
        auto input = std::make_shared<core::ModelPoseInputs>(
            core::ModelPoseInputs{prepared,
                                  bounds,
                                  {},
                                  {},
                                  [](std::span<const std::byte>, std::uint32_t count, float time) {
                                      core::ModelClipPose pose(count);
                                      pose[0].position = Vec3{6 + time, 0, 0};
                                      return std::optional{pose};
                                  }});
        input->morph_defaults = {{{0, 0}, .25f}, {{0, 1}, .125f}};
        samples.model_pose_inputs[target->occurrence] = std::move(input);
    }
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    auto context = std::make_shared<StageControllerContext>(left->occurrence, &fixture.project);
    const auto invoked = controllers.invoke_controller_callback(
        environment.value(),
        {.source = R"(
            local root = assert(__nt_controller_ctx:root())
            door = assert(root:model_node("door"))
            assert(not root:model_node("absent"))
            assert(root:morph_weight("smile") == 0.25)
            assert(root:node_visibility("door") == true)
            local missing, err = root:morph_weight("missing")
            assert(missing == nil and type(err) == "string")
            local ok, why = root:set_morph_weight("smile", 5)
            assert(ok == false and type(why) == "string")
            assert(root:set_morph_weight("smile", 0.5))
            assert(root:morph_weight("smile") == 0.5)
            assert(root:set_morph_weight("missing", 0) == false)
            assert(root:set_node_visibility("door", false))
            assert(root:node_visibility("door") == false)
            assert(root:set_node_visibility("door", "false") == false)
            assert(root:set_node_visibility("missing", false) == false)
            assert(root:commit_morph_weight("smile", 0.75))
            assert(root:commit_node_visibility("door", false))
            assert(door:local_matrix()[13] == 2)
            assert(root:model_clip({action="play", clip="open"}))
            assert(door:local_matrix()[13] == 6)
            assert(root:model_clip({action="seek", clip="open", seconds=1}))
            assert(door:local_matrix()[13] == 7)
            assert(not root:model_clip({action="play", clip="excluded", replace=true}))
            assert(door:local_matrix()[13] == 7)
            assert(root:model_clip({action="stop", clip="open"}))
            assert(door:local_matrix()[13] == 2)
            assert(root:set_position(10, 0, 0))
            assert(door:set_position(4, 0, 0))
            assert(door:local_matrix()[13] == 4)
            assert(door:world_matrix()[13] == 14)
            assert(not door:set_scale(0, 1, 1))
            assert(door:world_matrix()[13] == 14)
            assert(door:commit_transform())
            assert(root:commit_model_clip({action="seek", clip="open", seconds=1}))
            assert(root:commit_model_clip({action="pause", clip="open"}))
            assert(not root:commit_model_clip({action="play", clip="excluded"}))
        )",
         .chunk_name = "controller-model"},
        issuer, core::ControllerCommandBatchInput{left->occurrence, left->key, {}}, context,
        snapshot.get(), &samples);
    if (!invoked)
        UNSCOPED_INFO(invoked.error().message);
    REQUIRE(invoked);
    REQUIRE(invoked.value().batch);
    CHECK(invoked.value().batch->commands.size() == 5);
    CHECK_FALSE(context->model_pose(left->occurrence, 0)); // Outside callback.
    CHECK(context->samples().at(left->occurrence).model_clip_morphs ==
          core::ModelMorphPose{{{0, 0}, .5f}, {{0, 1}, .5f}});
    const auto before = fixture.session->presentation_state().model_playback_state();
    CHECK(before.at(left->key).overrides().empty());
    CHECK(before.at(left->key).morph_weights().empty());
    CHECK(before.at(left->key).node_visibility().empty());
    auto second = std::make_shared<StageControllerContext>(left->occurrence, &fixture.project);
    second->begin(*snapshot, samples, {});
    REQUIRE(second->model_pose(left->occurrence, 0));
    CHECK(second->model_pose(left->occurrence, 0)->world[12] == 2);
    CHECK_FALSE(second->model_pose(right->occurrence, 0));
    second->end();
    merge_controller_samples(samples.controllers, context->samples());
    second->begin(*snapshot, samples, {});
    REQUIRE(second->model_pose(left->occurrence, 0));
    CHECK(second->model_pose(left->occurrence, 0)->world[12] == 14);
    CHECK_FALSE(second->commit_model_node(left->occurrence, 0));
    second->end();
    const auto read_only = controllers.invoke_controller_callback(
        environment.value(),
        {.source = R"(
            local root = assert(__nt_controller_ctx:root())
            assert(root:commit_morph_weight("smile", 1) == false)
            assert(root:commit_node_visibility("door", true) == false)
            assert(root:set_morph_weight("smile", -0.5))
            assert(root:morph_weight("smile") == -0.5)
            assert(root:set_node_visibility("door", true))
            assert(root:node_visibility("door") == true)
        )",
         .chunk_name = "controller-model-read-only"},
        issuer, std::nullopt, second, snapshot.get(), &samples);
    if (!read_only)
        UNSCOPED_INFO(read_only.error().message);
    REQUIRE(read_only);
    CHECK_FALSE(read_only.value().batch);
    auto accepted = dispatch_settled(*fixture.session, *invoked.value().batch);
    REQUIRE(accepted.diagnostics.empty());
    const auto& committed = fixture.session->presentation_state().model_playback_state();
    REQUIRE(committed.at(left->key).overrides().contains(0));
    CHECK(committed.at(left->key).morph_weights().at("smile") == .75);
    CHECK_FALSE(committed.at(left->key).node_visibility().at(0));
    CHECK(committed.at(left->key).overrides().at(0).transform.position == Vec3{4, 0, 0});
    const auto entry = committed.at(left->key).find_clip(0);
    REQUIRE(entry);
    CHECK(committed.at(left->key).time(*entry) == 1);
    CHECK(committed.at(left->key).entries().at(*entry).request.paused);
    CHECK(committed.at(right->key) == before.at(right->key));
    const auto saved = committed.at(left->key).save_snapshot();
    const auto slot = core::TypedSaveSlotId::manual(1);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    context->retire();
    CHECK(context->samples().empty());
    commit_load_candidate(fixture, slot);
    CHECK(playback_at(*fixture.session, "left").save_snapshot() == saved);
}

TEST_CASE("Durable Model Controller batches reconstruct through semantic Rollback",
          "[model-controller]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        document["sessionStages"] = model_playback_mounts();
        auto& prop = document["stages"][document["stages"].size() - 1]["nodes"][0];
        prop["controller"] = jsoncons::json::object(
            {{"script", jsoncons::json::object({{"kind", "script"}, {"id", "controller"}})}});
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
        auto& opening = document["definitions"]["scenes"][1];
        const auto text = [](const char* id) {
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
            scene_events(jsoncons::json::array({text("first"), text("second"), text("third")}));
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
    auto start = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    check(start);
    settle(1);
    REQUIRE(start.publication);
    REQUIRE(start.publication->stages);
    const auto snapshot = start.publication->stages;
    const core::MountedStageNode* prop = nullptr;
    for (const auto& stage : snapshot->stages)
        if (stage.key.slot.text() == "left")
            for (const auto& node : stage.nodes)
                if (node.authored.path.back().text() == "prop")
                    prop = &node;
    REQUIRE(prop);
    const auto apply = [&](float x, double time) {
        using Action = core::compiled::ModelPlaybackAction;
        core::compiled::ModelPlaybackCommand move{
            .target = {prop->key.mount.slot, prop->key.address}};
        move.action = Action::OverrideNode;
        move.node = std::uint32_t{0};
        move.transform = core::TransformOverride{};
        move.transform->position = Vec3{x, 0, 0};
        core::compiled::ModelPlaybackCommand seek{.target = move.target};
        seek.action = Action::Seek;
        seek.clip = std::uint32_t{0};
        seek.seconds = time;
        auto pause = seek;
        pause.action = Action::Pause;
        pause.seconds.reset();
        check(dispatch_settled(
            *fixture.session,
            core::ControllerCommandBatchInput{
                prop->occurrence,
                prop->key,
                {core::ControllerModelCommand{prop->occurrence, prop->key, move},
                 core::ControllerModelCommand{prop->occurrence, prop->key, seek},
                 core::ControllerModelCommand{prop->occurrence, prop->key, pause}}}));
    };
    apply(4, .5);
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(2);
    const auto saved = playback_at(*fixture.session, "left").save_snapshot();
    REQUIRE(saved.overrides.contains(0));
    CHECK(saved.overrides.at(0).transform.position == Vec3{4, 0, 0});
    apply(8, 1.5);
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(3);
    CHECK(playback_at(*fixture.session, "left").save_snapshot() != saved);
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
    CHECK(playback_at(*rewound.value(), "left").save_snapshot() == saved);
}

TEST_CASE("Stage Controller Model spawning selects pinned subtrees and charges weighted budgets",
          "[model-controller]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        document["sessionStages"] = model_playback_mounts();
        auto& prop = document["stages"][document["stages"].size() - 1]["nodes"][0];
        prop["controller"] = noveltea::core::json_access::parse(R"({
            "script":{"kind":"script","id":"controller"},
            "maxTransientNodes":4,
            "dependencies":{"models":[{"kind":"asset","id":"model-prop"}]}
        })")
                                 .value();
        auto other = jsoncons::json(document["stages"][document["stages"].size() - 1]);
        other["id"] = "model-world-right";
        other["nodes"][0]["controller"].erase("dependencies");
        document["stages"].push_back(std::move(other));
        document["sessionStages"][1]["stage"]["id"] = "model-world-right";
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
        auto& asset = document["resources"]["assets"][document["resources"]["assets"].size() - 1];
        auto model = noveltea::core::json_access::parse(R"({
            "asset":{"kind":"asset","id":"model-prop"},"scene":0,"activeNodeCount":3,
            "ozzClipCount":2,"structureHash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
            "clipKeys":{"open":0,"excluded":1},"nodeKeys":{"door":0,"knob":1,"other":2},
            "textures":[{"slot":0,"channel":"baseColor","image":{"kind":"asset","id":"image-main"}}],
            "playbackCatalog":{"nodeCount":3,"writableNodes":[0,1,2],
                "nodeParents":[null,0,null],"clips":[
                {"duration":2,"channels":[{"node":0,"property":"translation"}]},
                {"duration":1,"channels":[{"node":2,"property":"scale"}]}]}
        })")
                         .value();
        asset["modelSpawn"] = jsoncons::json::object(
            {{"defaultScene", 0},
             {"sourceRevision", "sha256:" + std::string(64, 'a')},
             {"scenes",
              jsoncons::json::array({jsoncons::json::object(
                  {{"name", "world"},
                   {"model", model},
                   {"roots", jsoncons::json::array({0, 2})},
                   {"nodeMaterials", noveltea::core::json_access::parse(R"([
                 {"node":0,"slots":[0]},{"node":1,"slots":[]},{"node":2,"slots":[]}
             ])")
                                         .value()},
                   {"rootKeys", jsoncons::json::object({{"door", 0}, {"knob", 1}, {"other", 2}})},
                   {"unlitMaterials", jsoncons::json::array()},
                   {"textureKeys", jsoncons::json::object({{"paint", 0}})}})})}});
        auto second = jsoncons::json(asset["modelSpawn"]["scenes"][0]);
        second["model"]["scene"] = 1;
        asset["modelSpawn"]["scenes"].push_back(std::move(second));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto snapshot = started.publication->stages;
    const core::MountedStageNode* left = nullptr;
    const core::MountedStageNode* right = nullptr;
    for (const auto& stage : snapshot->stages)
        for (const auto& node : stage.nodes)
            if (node.authored.path.back().text() == "prop") {
                if (stage.key.slot.text() == "left")
                    left = &node;
                if (stage.key.slot.text() == "right")
                    right = &node;
            }
    REQUIRE(left);
    REQUIRE(right);
    const auto* graph = fixture.project.feature_contract();
    REQUIRE(graph);
    const auto allowlist = graph->controller_allowlist(*snapshot, left->occurrence);
    REQUIRE(allowlist);
    const auto image = core::AssetId::create("image-main").value();
    CHECK_FALSE(allowlist.value().admitted.contains(image));
    CHECK(allowlist.value().readiness.resources.contains(image));
    CHECK(allowlist.value().readiness.required_features.contains("model-3d-ozz"));
    const auto denied_scope = graph->controller_allowlist(*snapshot, right->occurrence);
    REQUIRE(denied_scope);
    CHECK_FALSE(
        denied_scope.value().admitted.contains(core::AssetId::create("model-prop").value()));
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    auto prepared = std::make_shared<core::PreparedModel>();
    prepared->scenes = {{"world", {0, 2}}, {"world", {0, 2}}};
    prepared->nodes.resize(3);
    prepared->nodes[0].children = {1};
    prepared->nodes[1].local[12] = 3;
    auto bounds = std::make_shared<std::vector<std::optional<core::PreparedModelBounds>>>();
    core::StageSnapshot published = *snapshot;
    core::ModelPoseInputMap inputs;
    bool reject = false;
    std::size_t admissions = 0;
    auto forest =
        std::make_shared<StageControllerTransientForest>([&](const core::StageSnapshot& candidate) {
            using Result = core::Result<void, core::Diagnostics>;
            if (reject)
                return Result::failure({{"test.reject", "Injected admission failure"}});
            ++admissions;
            published = candidate;
            inputs.clear();
            for (const auto& stage : candidate.stages)
                for (const auto& node : stage.nodes)
                    if (node.transient)
                        inputs.emplace(node.occurrence,
                                       std::make_shared<core::ModelPoseInputs>(
                                           core::ModelPoseInputs{prepared, bounds, {}, {}}));
            return Result::success();
        });
    forest->set_model_pose_lookup([&](core::StageOccurrenceId id) {
        const auto found = inputs.find(id);
        return found == inputs.end() ? std::shared_ptr<const core::ModelPoseInputs>{}
                                     : found->second;
    });
    auto context = std::make_shared<StageControllerContext>(left->occurrence, &fixture.project,
                                                            nullptr, forest);
    core::StageEvaluationSamples samples;
    const auto invoke = [&](std::string source) {
        const auto result = controllers.invoke_controller_callback(
            environment.value(), {.source = std::move(source), .chunk_name = "spawn-model"}, issuer,
            core::ControllerCommandBatchInput{left->occurrence, left->key, {}}, context,
            snapshot.get(), &samples);
        if (!result)
            UNSCOPED_INFO(result.error().message);
        REQUIRE(result);
        CHECK_FALSE((result.value().batch && !result.value().batch->commands.empty()));
    };
    invoke(R"(
        local ctx = __nt_controller_ctx
        local wrong, err = ctx:spawn_model({asset="image-main"})
        assert(not wrong and err == "spatial.resource_not_admitted")
        assert(not ctx:spawn_model({asset="model-prop", scene="missing"}))
        assert(not ctx:spawn_model({asset="model-prop", scene="world"}))
        local stale, reason = ctx:spawn_model({asset="model-prop",sceneOrdinal={index=1,sourceRevision="stale"}})
        assert(not stale and reason == "model.scene_stale")
        local revision = "sha256:" .. string.rep("a", 64)
        assert(not ctx:spawn_model({asset="model-prop",scene="world",sceneOrdinal={index=1,sourceRevision=revision}}))
        assert(not ctx:spawn_model({asset="model-prop",sceneOrdinal={index=1}}))
        assert(not ctx:spawn_model({asset="model-prop",sceneOrdinal={index=1,sourceRevision=revision,extra=true}}))
        assert(not ctx:spawn_model({asset="model-prop", roots={"door","knob"}}))
        assert(not ctx:spawn_model({asset="model-prop", textureOverrides={paint={baseColor="image-main"}}}))
        assert(not ctx:spawn_model({asset="model-prop", materialOverrides={paint={material="not-admitted"}}}))
        assert(not ctx:spawn_model({asset="model-prop", materialOverrides={paint={alphaCutoff=2}}}))
        first = assert(ctx:spawn_model({asset="model-prop",roots={"door"},
            materialOverrides={paint={alphaMode="mask", alphaCutoff=0.25, doubleSided=true}},
            inputRegions={{id="grab",modelNode="knob",shape="box"}}}))
        local knob = assert(first:model_node("knob"))
        assert(knob:local_matrix()[13] == 3)
        assert(not first:model_node("other"))
        assert(knob:set_position(5,0,0))
        assert(knob:local_matrix()[13] == 5)
        assert(not knob:commit_transform())
        second = assert(ctx:spawn_model({asset="model-prop",roots={"door"},sceneOrdinal={index=1,sourceRevision=revision}}))
        local full, why = ctx:spawn_model({asset="model-prop",roots={"other"}})
        assert(not full and why == "spatial.node_limit")
    )");
    CHECK(admissions == 2);
    bool found_override = false;
    for (const auto& stage : published.stages)
        for (const auto& node : stage.nodes)
            if (node.transient)
                for (const auto& attachment : node.attachments)
                    if (const auto* model = std::get_if<core::Model>(&attachment);
                        model && model->material_overrides.contains(0)) {
                        const auto& slot = model->material_overrides.at(0);
                        CHECK(slot.alpha_mode == core::ModelAlphaMode::Mask);
                        CHECK(slot.alpha_cutoff == 0.25f);
                        CHECK(slot.double_sided == true);
                        found_override = true;
                    }
    CHECK(found_override);
    {
        auto other = std::make_shared<StageControllerContext>(right->occurrence, &fixture.project,
                                                              nullptr, forest);
        const auto other_environment = controllers.create_controller_environment();
        REQUIRE(other_environment);
        auto denied = controllers.invoke_controller_callback(
            other_environment.value(),
            {.source = R"(
                local model, err = __nt_controller_ctx:spawn_model({asset="model-prop"})
                assert(not model and err == "spatial.resource_not_admitted")
            )",
             .chunk_name = "cross-controller-spawn"},
            issuer, core::ControllerCommandBatchInput{right->occurrence, right->key, {}}, other,
            snapshot.get(), &samples);
        if (!denied)
            UNSCOPED_INFO(denied.error().message);
        REQUIRE(denied);
        CHECK(admissions == 2);
    }
    {
        auto live_samples = samples;
        live_samples.controllers = context->samples();
        live_samples.model_pose_inputs = inputs;
        const auto stage =
            std::ranges::find(published.stages, left->key.mount, &core::MountedStage::key);
        const auto output = std::ranges::find(published.outputs, left->key.mount,
                                              &core::StageOutputSnapshot::stage);
        REQUIRE(stage != published.stages.end());
        REQUIRE(output != published.outputs.end());
        auto frame = core::evaluate_world_output(*stage, *output, {0, 0, 100, 100},
                                                 published.desired, live_samples);
        REQUIRE(frame);
        REQUIRE(frame.value().regions.size() == 1);
        CHECK(frame.value().regions.front().region.id.text() == "grab");
        // The Controller's disposable joint transform is visual only, even
        // on a transient Model. Explicit tracked geometry uses its rest pose.
        CHECK(frame.value().regions.front().world[12] == 3);
    }
    reject = true;
    const auto before = published;
    invoke(R"(
        assert(not first:destroy())
        assert(first:model_node("knob"))
    )");
    CHECK(published == before);
    reject = false;
    invoke(R"(
        local ctx = __nt_controller_ctx
        assert(first:destroy())
        assert(not first:model_node("knob"))
        third = assert(ctx:spawn_model({asset="model-prop",roots={"other"}}))
    )");
    CHECK(admissions == 4);
    CHECK(fixture.session->presentation_state().model_playback_state().size() == 2);
}

TEST_CASE("Model phases survive clearing absent overrides and loading bound entry rates",
          "[model-motion][composition]")
{
    Fixture fixture("minimal.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        document["sessionStages"] = model_playback_mounts();
        auto& root = document["stages"][1]["nodes"][0];
        root["model"].erase("clips");
        root["model"]["playbackCatalog"]["nodeParents"] = jsoncons::json::array({nullptr});
        root["motion"] = core::json_access::parse(R"([
            {"id":"open","track":{"kind":"record","id":"open-door"}}
        ])")
                             .value();
        root["bindings"] =
            core::json_access::parse(R"({"motion.open.playbackRate":"speed"})").value();
        document["motionTracks"] = core::json_access::parse(R"([{
            "id":"open-door","durationMs":2000,"loop":"ping-pong","clock":"gameplay",
            "root":{"type":"keyframes","durationMs":2000,"target":"self","modelNode":"door",
            "property":"position","frames":[{"timeMs":0,"value":[0,0,0]},{"timeMs":2000,"value":[2,0,0]}]}
        }])")
                                       .value();
        document["compositions"] = core::json_access::parse(R"([{
            "id":"doors","inputs":{"speed":{"type":"number","default":1}},"nodes":[]
        }])")
                                       .value();
        document["compositions"][0]["nodes"].push_back(root);
        root = core::json_access::parse(
                   R"({"id":"mount","composition":{"kind":"composition","id":"doors"},
            "inputs":{"speed":{"kind":"property","property":"speed"}}})")
                   .value();
        document["properties"].push_back(core::json_access::parse(R"({"id":"speed","label":"Speed",
            "description":"","type":"number","nullable":true,"enumValues":[],"scope":"global","defaultValue":2})")
                                             .value());
    });
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    REQUIRE(
        dispatch_settled(*fixture.session, core::AdvanceTimeInput{std::chrono::milliseconds{1000}})
            .diagnostics.empty());
    auto state = fixture.session->presentation_state();
    const auto phases = state.model_motion_phases();
    REQUIRE(phases.size() == 2);
    CHECK(phases.begin()->second.begin()->second.playback_rate == 2);
    CHECK(phases.begin()->second.begin()->second.elapsed_us == 1000000);
    REQUIRE(state.set_stage_node_motion(fixture.project, phases.begin()->first, std::nullopt,
                                        std::nullopt));
    CHECK(state.model_motion_phases() == phases);
    const auto slot = core::TypedSaveSlotId::manual(1);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    commit_load_candidate(fixture, slot);
    const auto& loaded = fixture.session->presentation_state().model_motion_phases();
    REQUIRE(loaded.size() == 2);
    CHECK(loaded.begin()->second == phases.begin()->second);
}

TEST_CASE("Looping Model phases coalesce checkpoints without losing the authoritative pose",
          "[model-ozz]")
{
    using namespace std::chrono_literals;
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        document["sessionStages"] = model_playback_mounts();
    });
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    const auto& service = fixture.session->checkpoint_service();
    REQUIRE(service.latest_checkpoint());
    const auto initial = service.latest_checkpoint()->revision;
    const auto structural = service.generations().structural_generation;
    for (int i = 1; i <= 10; ++i) {
        REQUIRE(
            dispatch_settled(*fixture.session, core::AdvanceTimeInput{100ms}).diagnostics.empty());
        const auto& playback = playback_at(*fixture.session, "left");
        REQUIRE(playback.find_clip(0));
        CHECK(playback.time(*playback.find_clip(0)).value() == Catch::Approx(i * .1));
        CHECK(service.generations().structural_generation == structural);
        if (i < 10)
            CHECK(service.latest_checkpoint()->revision == initial);
    }
    CHECK(service.latest_checkpoint()->revision.number() == initial.number() + 1);
}

TEST_CASE("runtime Lua Model playback commands share ordered durable arbitration", "[model-ozz]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        auto& catalog = document["stages"][document["stages"].size() - 1]["nodes"][0]["model"]
                                ["playbackCatalog"];
        const auto targets =
            jsoncons::json::array({jsoncons::json::object({{"node", 0}, {"target", 0}}),
                                   jsoncons::json::object({{"node", 0}, {"target", 1}})});
        catalog["morphChannels"] = targets;
        catalog["morphKeys"] = jsoncons::json::object({{"smile", targets}});
        document["sessionStages"] = model_playback_mounts();
    });
    auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    const auto& initial = fixture.session->presentation_state().model_playback_state();
    REQUIRE(initial.size() == 2);
    REQUIRE(execute_session_lua(fixture, R"(
        local target = {terminal={'prop'}}
        local function command(action, extras)
            extras.owner = 'session'; extras.action = action
            return noveltea.models.command('left', target, extras)
        end
        assert(command('seek', {clip='open', seconds=3}))
        assert(command('pause', {clip='open'}))
        local ok, err = command('play', {clip='excluded', replace=true})
        assert(not ok and err ~= nil)
        assert(command('override-node', {node='door', transform={position={1,2,3}}}))
        assert(command('play', {clip='open', layer=2, mode='additive', weight=0.5, mask={'door'}}))
        assert(noveltea.models.set_layer('left', target, 2, {owner='session', weight=0.25}))
        assert(noveltea.models.set_node_visibility('left', target, 'door', false, {owner='session'}))
        assert(noveltea.models.set_morph_weight('left', target, 'smile', 0.5, {owner='session'}))
        assert(not command('set-layer', {layer=8}))
        assert(not command('set-layer', {layer=2, mask={'missing'}}))
        assert(not command('set-morph-weight', {morph_target='missing', morph_weight=1}))
        assert(not command('set-node-visibility', {node='missing', visible=false}))
        assert(not noveltea.models.set_node_visibility('left', target, 'door', 'false', {owner='session'}))
    )",
                                "model-playback-command"));
    auto flushed =
        dispatch_settled(*fixture.session, core::AdvanceTimeInput{std::chrono::milliseconds{0}});
    REQUIRE(flushed.diagnostics.empty());
    const auto& played = fixture.session->presentation_state().model_playback_state();
    REQUIRE(played.size() == 2);
    for (const auto& [key, playback] : played) {
        const auto entry = playback.find_clip(0);
        REQUIRE(entry);
        if (key.mount.slot.text() == "left") {
            CHECK(playback.time(*entry) == 1);
            CHECK(playback.entries().at(*entry).request.paused);
            REQUIRE(playback.overrides().contains(0));
            REQUIRE(playback.find_clip(0, 2));
            CHECK(playback.layers().at(2) ==
                  core::ModelLayerSettings{core::ModelLayerMode::Additive, 0.25, {0}});
            CHECK_FALSE(playback.node_visibility().at(0));
            CHECK(playback.morph_weights().at("smile") == 0.5);
        } else {
            CHECK(playback.time(*entry) == 0);
            CHECK_FALSE(playback.entries().at(*entry).request.paused);
            CHECK(playback.overrides().empty());
            CHECK(playback.layers().empty());
            CHECK(playback.node_visibility().empty());
            CHECK(playback.morph_weights().empty());
        }
    }
    const auto slot = core::TypedSaveSlotId::manual(1);
    const auto before = played;
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    commit_load_candidate(fixture, slot);
    const auto& restored = fixture.session->presentation_state().model_playback_state();
    REQUIRE(restored.size() == before.size());
    for (const auto& [key, playback] : restored) {
        // Save/Load allocates a fresh process-local PresentationSessionId;
        // logical slot/address and the complete playback record must match.
        const auto original = std::ranges::find_if(before, [&](const auto& item) {
            return item.first.mount.slot == key.mount.slot && item.first.address == key.address;
        });
        REQUIRE(original != before.end());
        CHECK(playback.save_snapshot() == original->second.save_snapshot());
    }

    REQUIRE(execute_session_lua(fixture, R"(
        local target = {terminal={'prop'}}
        assert(noveltea.models.command('left', target, {owner='session', action='resume', clip='open'}))
        assert(noveltea.models.command('left', target, {owner='session', action='stop', layer=2}))
        assert(noveltea.models.clear_node_visibility('left', target, 'door', {owner='session'}))
        assert(noveltea.models.clear_morph_weight('left', target, 'smile', {owner='session'}))
        assert(noveltea.models.command('right', target, {owner='session', action='play', clip='open',
            replace=true, clock='ambient', loop_mode='loop'}))
    )",
                                "model-clock-setup"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    REQUIRE(execute_session_lua(fixture, "assert(Game.pause())", "model-clock-pause"));
    REQUIRE(
        dispatch_settled(*fixture.session, core::AdvanceTimeInput{std::chrono::milliseconds{500},
                                                                  std::chrono::milliseconds{500}})
            .diagnostics.empty());
    for (const auto& [key, playback] :
         fixture.session->presentation_state().model_playback_state()) {
        const auto entry = playback.find_clip(0);
        REQUIRE(entry);
        CHECK(playback.time(*entry) == (key.mount.slot.text() == "left" ? 1.0 : 0.5));
    }
    REQUIRE(execute_session_lua(fixture, "assert(Game.resume())", "model-clock-resume"));
    REQUIRE(
        dispatch_settled(*fixture.session, core::AdvanceTimeInput{std::chrono::milliseconds{250}})
            .diagnostics.empty());
    for (const auto& [key, playback] :
         fixture.session->presentation_state().model_playback_state()) {
        const auto entry = playback.find_clip(0);
        REQUIRE(entry);
        CHECK(playback.time(*entry) == 0.75);
    }
}

TEST_CASE("Gameplay Lua humanoid commands validate, save and restore raw Model intents",
          "[vrm][model-ozz]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        document["sessionStages"] = model_playback_mounts();
        add_humanoid_playback_catalog(document);
    });
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    REQUIRE(execute_session_lua(fixture, R"(
        local node = {terminal={'prop'}}
        local opts = {owner='session'}
        assert(noveltea.models.command('left', node,
            {owner='session', action='play', clip='Happy', clip_asset='model-motion', layer=7}))
        assert(noveltea.models.command('left', node,
            {owner='session', action='seek', clip='Happy', clip_asset='model-motion', layer=7, seconds=0.5}))
        assert(not noveltea.models.command('left', node,
            {owner='session', action='play', clip='Happy', clip_asset='missing', layer=6}))
        assert(noveltea.models.set_expression('left', node, 'happy', 0.75, opts))
        assert(not noveltea.models.set_expression('left', node, 'missing', 0.5, opts))
        assert(noveltea.models.set_gaze('left', node,
            {kind='worldPoint', position={1,2,3}, smooth_ms=100,
             head_weight=0, neck_weight=0, chest_weight=0,
             eye_offset_deg={yaw=15, pitch=-5}}, opts))
        assert(not noveltea.models.set_gaze('left', node,
            {kind='activeCamera', head_weight=1.1}, opts))
        assert(not noveltea.models.set_gaze('left', node,
            {kind='activeCamera', eye_offset_deg={yaw=61, pitch=0}}, opts))
        assert(not noveltea.models.set_gaze('left', node, {kind='pointer'}, opts))
        assert(not noveltea.models.set_gaze('left', node, {kind='none', extra=true}, opts))
        assert(noveltea.models.set_ik('left', node, {{
            binding={limb='leftArm'}, target={kind='worldPoint',position={4,5,6}},
            weight=0.5, smooth_ms=120}}, opts))
        assert(not noveltea.models.set_ik('left', node, {{
            binding={limb='leftArm'},target={kind='pointer'}}}, opts))
    )",
                                "humanoid-commands"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    const auto& playback = playback_at(*fixture.session, "left");
    const auto external = playback.find_clip(0, 7, core::AssetId::create("model-motion").value());
    REQUIRE(external);
    CHECK(playback.time(*external) == .5);
    CHECK(playback.expression_weights().at("happy") == .75);
    REQUIRE(playback.gaze());
    CHECK(std::get<core::ModelWorldPointTarget>(*playback.gaze()).position == Vec3{1, 2, 3});
    REQUIRE(playback.gaze_settings());
    CHECK(playback.gaze_settings()->head_weight == 0.0f);
    CHECK(playback.gaze_settings()->neck_weight == 0.0f);
    CHECK(playback.gaze_settings()->chest_weight == 0.0f);
    CHECK(playback.gaze_settings()->eye_offset_deg == core::ModelGazeEyeOffset{15.f, -5.f});
    REQUIRE(playback.ik().size() == 1);
    CHECK(playback.ik()[0].chain.binding == core::ModelIkBinding{core::ModelHumanoidLimb::LeftArm});
    CHECK(playback_at(*fixture.session, "right").expression_weights().empty());
    const auto saved = playback.save_snapshot();
    const auto slot = core::TypedSaveSlotId::manual(1);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    commit_load_candidate(fixture, slot);
    CHECK(playback_at(*fixture.session, "left").save_snapshot() == saved);
    REQUIRE(execute_session_lua(fixture, R"(
        local node = {terminal={'prop'}}
        assert(noveltea.models.clear_gaze('left', node, {owner='session'}))
        assert(noveltea.models.clear_ik('left', node, {owner='session'}))
    )",
                                "clear-humanoid"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    CHECK_FALSE(playback_at(*fixture.session, "left").gaze());
    CHECK(playback_at(*fixture.session, "left").ik().empty());
    CHECK(playback_at(*fixture.session, "left").expression_weights().at("happy") == .75);
}

TEST_CASE("Runtime Lua Model fades interrupt atomically and Save Load settles the incoming clip",
          "[model-ozz]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        document["sessionStages"] = model_playback_mounts();
    });
    bind_test_model_pose_source(fixture.presentation);
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    REQUIRE(
        dispatch_settled(*fixture.session, core::AdvanceTimeInput{std::chrono::milliseconds{500}})
            .diagnostics.empty());
    REQUIRE(execute_session_lua(fixture, R"(
        local target = {terminal={'prop'}}
        local function play(fade)
            return noveltea.models.command('left', target, {
                owner='session', action='play', clip='open', replace=true,
                loop_mode='loop', fade_ms=fade
            })
        end
        assert(not play(10001))
        assert(play(1000))
        )",
                                "model-start-fade"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    REQUIRE(playback_at(*fixture.session, "left").crossfades().size() == 1);
    CHECK(playback_at(*fixture.session, "right").crossfades().empty());
    REQUIRE(
        dispatch_settled(*fixture.session, core::AdvanceTimeInput{std::chrono::milliseconds{250}})
            .diagnostics.empty());
    REQUIRE(execute_session_lua(fixture, R"(
        assert(noveltea.models.command('left', {terminal={'prop'}}, {
            owner='session', action='play', clip='open', replace=true,
            loop_mode='loop', fade_ms=500
        }))
        )",
                                "model-interrupt-fade"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    const auto& interrupted = playback_at(*fixture.session, "left");
    REQUIRE(interrupted.crossfades().size() == 1);
    CHECK(interrupted.crossfades().begin()->second.snapshot.has_value());
    const auto settled = interrupted.save_snapshot();
    const auto slot = core::TypedSaveSlotId::manual(1);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    commit_load_candidate(fixture, slot);
    CHECK(playback_at(*fixture.session, "left").crossfades().empty());
    CHECK(playback_at(*fixture.session, "left").save_snapshot() == settled);
}

TEST_CASE(
    "Inherited Scene Model commands arbitrate on the foreground occurrence and restore checkpoints",
    "[model-ozz][model-motion]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        auto& prop = document["stages"][document["stages"].size() - 1]["nodes"][0];
        prop["transform"] =
            jsoncons::json::object({{"position", jsoncons::json::array({0, 0, -6})}});
        prop["model"]["playbackCatalog"]["nodeParents"] = jsoncons::json::array({nullptr});
        const auto targets =
            jsoncons::json::array({jsoncons::json::object({{"node", 0}, {"target", 0}}),
                                   jsoncons::json::object({{"node", 0}, {"target", 1}})});
        prop["model"]["playbackCatalog"]["morphChannels"] = targets;
        prop["model"]["playbackCatalog"]["morphKeys"]["smile"] = targets;
        prop["model"]["morphWeights"]["smile"] = .25;
        prop["inputRegions"] = noveltea::core::json_access::parse(R"([
            {"id":"handle","modelNode":"door","shape":"rect",
             "rect":{"x":-0.25,"y":-0.25,"width":0.5,"height":0.5}}
        ])")
                                   .value();
        document["motionTracks"] = noveltea::core::json_access::parse(R"([
            {"id":"nudge-door","durationMs":1000,"loop":"once","clock":"gameplay","blend":"additive",
             "root":{"type":"parallel","durationMs":1000,"children":[
                 {"type":"keyframes","durationMs":1000,"target":"self","modelNode":"door",
                  "property":"position","frames":[{"timeMs":0,"value":[0,0,0]},
                                                 {"timeMs":1000,"value":[1,0,0]}]},
                 {"type":"keyframes","durationMs":1000,"target":"self","modelMorph":"smile",
                  "property":"model-morph-weight","frames":[{"timeMs":0,"value":0},
                                                           {"timeMs":1000,"value":0.5}]}
             ]}}
        ])")
                                       .value();
        auto& mounts = document["roomStageMounts"]["start"];
        const auto playback_mounts = model_playback_mounts();
        for (const auto& mount : playback_mounts.array_range())
            mounts.push_back(mount);
        auto& opening = document["definitions"]["scenes"][1];
        auto& child = document["definitions"]["scenes"][0];
        opening["stage"] = jsoncons::json::object(
            {{"kind", "staged-room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
        child["stage"] = jsoncons::json::object({{"kind", "inherited"}});
        child["terminal"] = jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
        auto play = model_instruction("play-once", "play", "left");
        play["loopMode"] = "once";
        play["replace"] = true;
        auto seek = model_instruction("seek-left", "seek", "left");
        seek["seconds"] = 0.25;
        auto skip_play = play;
        skip_play["id"] = "skip-play";
        auto skip_replace = play;
        skip_replace["id"] = "skip-replace";
        auto nudge = noveltea::core::json_access::parse(R"({
            "id":"commit-model-motion","kind":"stage-motion","mode":"once","owner":"invocation",
            "target":{"slotId":"left","address":{"compositionInstances":[],"terminal":["prop"]}},
            "track":{"kind":"record","id":"nudge-door"},"persistence":"commit",
            "await":true,"skippable":true,"playbackRate":1,"clock":"gameplay"
        })")
                         .value();
        child["program"]["events"] = scene_events(jsoncons::json::array({seek}));
        auto text = [](const char* id) {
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
        opening["program"]["events"] = scene_events(jsoncons::json::array({
            play,
            jsoncons::json::object(
                {{"id", "child"},
                 {"kind", "call-scene"},
                 {"autosaveSafePoint", false},
                 {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})},
                 {"inputs", jsoncons::json::array()}}),
            text("first"),
            jsoncons::json::object({{"id", "delay"},
                                    {"kind", "wait-duration"},
                                    {"durationMs", 1000},
                                    {"skippable", true}}),
            skip_play,
            skip_replace,
            nudge,
            jsoncons::json::object(
                {{"id", "barrier"}, {"kind", "wait-input"}, {"skippable", false}}),
            text("second"),
        }));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const auto check = [](const runtime::RuntimeDispatchResult& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    const core::ModelMorphPose defaults{{{0, 0}, 0}, {{0, 1}, 0}};
    bind_test_model_pose_source(fixture.presentation, defaults);
    const auto hit_geometry = [](const FakePresentationRuntime& port) {
        REQUIRE_FALSE(port.reconciled_snapshots.empty());
        const auto& snapshot = *port.reconciled_snapshots.back().stages;
        const auto stage = std::ranges::find_if(
            snapshot.stages, [](const auto& mounted) { return mounted.key.slot.text() == "left"; });
        REQUIRE(stage != snapshot.stages.end());
        const auto output =
            std::ranges::find(snapshot.outputs, stage->key, &core::StageOutputSnapshot::stage);
        REQUIRE(output != snapshot.outputs.end());
        core::StageEvaluationSamples samples;
        samples.model_pose_inputs = port.model_pose_inputs(snapshot);
        // Staged Scenes intentionally disable exploration input. Inspect the same
        // geometry in a local copy without changing the admitted runtime snapshot.
        CHECK_FALSE(std::get<core::ViewportOutput>(output->target).admits_input);
        auto geometry_stage = *stage;
        auto geometry_output = *output;
        std::get<core::ViewportOutput>(geometry_output.target).admits_input = true;
        for (auto& node : geometry_stage.nodes)
            for (auto& attachment : node.attachments)
                if (auto* region = std::get_if<core::InputRegion>(&attachment))
                    region->admits_input = true;
        auto frame = core::evaluate_world_output(geometry_stage, geometry_output, {0, 0, 100, 100},
                                                 snapshot.desired, samples);
        REQUIRE(frame);
        REQUIRE(frame.value().regions.size() == 1);
        return frame.value().regions.front().world;
    };
    check(dispatch_settled(*fixture.session, core::StartRuntimeInput{}));
    const auto settle = [&](std::uint64_t id) {
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        for (unsigned tick = 0; tick < 16 && !history.find(id); ++tick)
            check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
        REQUIRE(history.find(id));
    };
    settle(1);
    REQUIRE(fixture.session->presentation_state().model_playback_state().size() == 2);
    const auto& first = playback_at(*fixture.session, "left");
    REQUIRE(first.find_clip(0));
    CHECK(first.time(*first.find_clip(0)) == 0.25);
    CHECK(first.last_id() == 2);
    const auto saved = first.save_snapshot();
    const auto saved_hit = hit_geometry(fixture.presentation);
    const auto slot = core::TypedSaveSlotId::manual(1);
    check(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}));
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    check(dispatch_settled(*fixture.session, core::FastForwardInput{}));
    const auto& finished = playback_at(*fixture.session, "left");
    REQUIRE(finished.find_clip(0));
    CHECK(finished.time(*finished.find_clip(0)) == 2.0);
    CHECK(finished.last_id() == 4);
    const auto& loop = playback_at(*fixture.session, "right");
    REQUIRE(loop.find_clip(0));
    CHECK(loop.time(*loop.find_clip(0)) == 0.0);
    const auto loop_entry = *loop.find_clip(0);
    const auto terminal = finished.save_snapshot();
    REQUIRE(terminal.overrides.contains(0));
    CHECK(terminal.overrides.at(0).additive);
    CHECK(terminal.overrides.at(0).transform.position == Vec3{1, 0, 0});
    CHECK(terminal.morph_weights.at("smile") == .75);
    const auto terminal_hit = hit_geometry(fixture.presentation);
    CHECK(terminal_hit[12] == Catch::Approx(3));
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(2);
    const auto* target = fixture.session->rollback_target(core::RollbackInput{1});
    REQUIRE(target);
    const auto prepare_staged_room_scripts = [&](ScriptRuntime& runtime) {
        REQUIRE(runtime.initialize({&fixture.sources}));
        REQUIRE(runtime.execute("function key_label() return 'Key' end", "model-rollback-fixture"));
        prepare_project_scripts(runtime, fixture.project);
    };
    ScriptRuntime rollback_runtime;
    prepare_staged_room_scripts(rollback_runtime);
    RecordingScriptPort rollback_scripts{rollback_runtime};
    FakePresentationRuntime rollback_presentation;
    bind_test_model_pose_source(rollback_presentation, defaults);
    auto rewound = fixture.session->prepare_rollback_candidate(
        target->id, rollback_scripts, rollback_presentation, fixture.saves);
    REQUIRE(rewound);
    check(rewound.value()->publish_initial_state());
    CHECK(playback_at(*rewound.value(), "left").save_snapshot() == saved);
    CHECK(hit_geometry(rollback_presentation) == saved_hit);
    const auto* future = rewound.value()->rollback_target(core::RollforwardInput{1});
    REQUIRE(future);
    ScriptRuntime forward_runtime;
    prepare_staged_room_scripts(forward_runtime);
    RecordingScriptPort forward_scripts{forward_runtime};
    FakePresentationRuntime forward_presentation;
    bind_test_model_pose_source(forward_presentation, defaults);
    auto forwarded = rewound.value()->prepare_rollback_candidate(
        future->id, forward_scripts, forward_presentation, fixture.saves);
    REQUIRE(forwarded);
    check(forwarded.value()->publish_initial_state());
    CHECK(playback_at(*forwarded.value(), "left").save_snapshot() == terminal);
    CHECK(hit_geometry(forward_presentation) == terminal_hit);
    check(dispatch_settled(*rewound.value(), core::ReplayPlaybackInput{}));
    check(dispatch_settled(*rewound.value(), core::ContinueInput{}));
    check(dispatch_settled(*rewound.value(), core::FastForwardInput{}));
    CHECK(playback_at(*rewound.value(), "left").save_snapshot() == terminal);
    CHECK(hit_geometry(rollback_presentation) == terminal_hit);
    CHECK(playback_at(*rewound.value(), "right").time(loop_entry) == 0.0);
    check(dispatch_settled(*rewound.value(), core::EndPlaybackInput{}));
    commit_load_candidate(fixture, slot);
    CHECK(playback_at(*fixture.session, "left").save_snapshot() == saved);
    CHECK(hit_geometry(fixture.presentation) == saved_hit);
}

TEST_CASE("Scene humanoid commands reconstruct external playback through rollback and replay",
          "[vrm][model-ozz]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        add_humanoid_playback_catalog(document);
        const auto mounts = model_playback_mounts();
        for (const auto& mount : mounts.array_range())
            document["roomStageMounts"]["start"].push_back(mount);
        auto& opening = document.at("definitions").at("scenes").at(1);
        opening["stage"] = jsoncons::json::object(
            {{"kind", "staged-room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
        auto play = model_instruction("vrma", "play", "left");
        play["clip"] = "Happy";
        play["clipAsset"] = jsoncons::json::object({{"kind", "asset"}, {"id", "model-motion"}});
        play["layer"] = 7;
        play["loopMode"] = "once";
        auto expression = model_instruction("expression", "set-expression", "left");
        expression.erase("clip");
        expression["expression"] = "happy";
        expression["expressionWeight"] = .25;
        auto gaze = model_instruction("gaze", "set-gaze", "left");
        gaze.erase("clip");
        gaze["gaze"] = jsoncons::json::object({{"kind", "worldPoint"},
                                               {"position", jsoncons::json::array({1, 2, 3})},
                                               {"smoothMs", 100}});
        auto ik = model_instruction("ik", "set-ik", "left");
        ik.erase("clip");
        ik["ik"] = noveltea::core::json_access::parse(R"([{"binding":{"limb":"leftArm"},
            "target":{"kind":"worldPoint","position":[4,5,6]},"smoothMs":150}])")
                       .value();
        const auto text = [](const char* id) {
            return jsoncons::json::object(
                {{"id", id},
                 {"kind", "show-text"},
                 {"autosaveSafePoint", true},
                 {"speaker", nullptr},
                 {"text",
                  jsoncons::json::object(
                      {{"markup", "plain"},
                       {"source", jsoncons::json::object({{"kind", "inline"}, {"text", id}})}})},
                 {"wait", "input"}});
        };
        auto terminal_play = play;
        terminal_play["id"] = "terminal-play";
        terminal_play["replace"] = true;
        auto terminal_expression = expression;
        terminal_expression["id"] = "terminal-expression";
        terminal_expression["expressionWeight"] = .75;
        auto terminal_gaze = gaze;
        terminal_gaze["id"] = "terminal-gaze";
        terminal_gaze["gaze"] = jsoncons::json::object({{"kind", "none"}});
        auto terminal_ik = ik;
        terminal_ik["id"] = "terminal-ik";
        terminal_ik["action"] = "clear-ik";
        terminal_ik.erase("ik");
        opening["program"]["events"] = scene_events(jsoncons::json::array(
            {play, expression, gaze, ik, text("first"),
             jsoncons::json::object({{"id", "delay"},
                                     {"kind", "wait-duration"},
                                     {"durationMs", 1000},
                                     {"skippable", true}}),
             terminal_play, terminal_expression, terminal_gaze, terminal_ik,
             jsoncons::json::object(
                 {{"id", "barrier"}, {"kind", "wait-input"}, {"skippable", false}}),
             text("second")}));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const auto check = [](const runtime::RuntimeDispatchResult& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    check(dispatch_settled(*fixture.session, core::StartRuntimeInput{}));
    const auto settle = [&](std::uint64_t id) {
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        for (unsigned tick = 0; tick < 16 && !history.find(id); ++tick)
            check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
        REQUIRE(history.find(id));
    };
    settle(1);
    const auto saved = playback_at(*fixture.session, "left").save_snapshot();
    CHECK(saved.expression_weights.at("happy") == .25);
    REQUIRE(saved.gaze);
    CHECK(std::holds_alternative<core::ModelWorldPointTarget>(*saved.gaze));
    REQUIRE(saved.ik.size() == 1);
    CHECK(saved.entries.back().request.clip_asset == core::AssetId::create("model-motion").value());
    const auto slot = core::TypedSaveSlotId::manual(1);
    check(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}));
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    check(dispatch_settled(*fixture.session, core::FastForwardInput{}));
    const auto terminal = playback_at(*fixture.session, "left").save_snapshot();
    CHECK(terminal.expression_weights.at("happy") == .75);
    REQUIRE(terminal.gaze);
    CHECK(std::holds_alternative<core::ModelGazeNone>(*terminal.gaze));
    CHECK(terminal.ik.empty());
    const auto clip = playback_at(*fixture.session, "left")
                          .find_clip(0, 7, core::AssetId::create("model-motion").value());
    REQUIRE(clip);
    CHECK(playback_at(*fixture.session, "left").time(*clip) == 2.0);
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(2);
    const auto* target = fixture.session->rollback_target(core::RollbackInput{1});
    REQUIRE(target);
    ScriptRuntime rollback_runtime;
    REQUIRE(rollback_runtime.initialize({&fixture.sources}));
    REQUIRE(rollback_runtime.execute("function key_label() return 'Key' end",
                                     "humanoid-rollback-fixture"));
    prepare_project_scripts(rollback_runtime, fixture.project);
    RecordingScriptPort rollback_scripts{rollback_runtime};
    FakePresentationRuntime rollback_presentation;
    auto rewound = fixture.session->prepare_rollback_candidate(
        target->id, rollback_scripts, rollback_presentation, fixture.saves);
    REQUIRE(rewound);
    check(rewound.value()->publish_initial_state());
    CHECK(playback_at(*rewound.value(), "left").save_snapshot() == saved);
    check(dispatch_settled(*rewound.value(), core::ReplayPlaybackInput{}));
    check(dispatch_settled(*rewound.value(), core::ContinueInput{}));
    check(dispatch_settled(*rewound.value(), core::FastForwardInput{}));
    CHECK(playback_at(*rewound.value(), "left").save_snapshot() == terminal);
    check(dispatch_settled(*rewound.value(), core::EndPlaybackInput{}));
    commit_load_candidate(fixture, slot);
    CHECK(playback_at(*fixture.session, "left").save_snapshot() == saved);
}

TEST_CASE("Dialogue Model cues share foreground arbitration and atomically cross reveal boundaries",
          "[model-ozz]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        add_humanoid_playback_catalog(document);
        const auto playback_mounts = model_playback_mounts();
        for (const auto& mount : playback_mounts.array_range())
            document["roomStageMounts"]["start"].push_back(mount);
        auto& opening = document.at("definitions").at("scenes").at(1);
        opening["stage"] = jsoncons::json::object(
            {{"kind", "staged-room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
        opening["program"]["events"] = scene_events(jsoncons::json::array({
            jsoncons::json::object(
                {{"id", "dialogue"},
                 {"kind", "call-dialogue"},
                 {"autosaveSafePoint", false},
                 {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "intro"}})},
                 {"startBlockId", nullptr}}),
            jsoncons::json::object({{"id", "after"}, {"kind", "wait-input"}, {"skippable", false}}),
        }));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        auto dialogue =
            std::ranges::find_if(document["definitions"]["dialogues"].array_range().begin(),
                                 document["definitions"]["dialogues"].array_range().end(),
                                 [](const auto& value) { return value["id"] == "intro"; });
        REQUIRE(dialogue != document["definitions"]["dialogues"].array_range().end());
        (*dialogue)["stageSlots"] = jsoncons::json::array();
        (*dialogue)["mediaSlots"] = jsoncons::json::array();
        auto seek = model_instruction("cue-seek", "seek", "left");
        seek["seconds"] = 1.25;
        seek["position"] = jsoncons::json::object({{"start", 1}, {"order", 0}});
        auto play = model_instruction("cue-play", "play", "right");
        play["replace"] = true;
        play["loopMode"] = "once";
        play["position"] = jsoncons::json::object({{"start", 3}, {"order", 0}});
        auto expression = model_instruction("cue-expression", "set-expression", "left");
        expression.erase("clip");
        expression["expression"] = "happy";
        expression["expressionWeight"] = .25;
        expression["position"] = jsoncons::json::object({{"start", 2}, {"order", 0}});
        auto gaze = model_instruction("cue-gaze", "set-gaze", "left");
        gaze.erase("clip");
        gaze["gaze"] = jsoncons::json::object({{"kind", "none"}});
        gaze["position"] = jsoncons::json::object({{"start", 3}, {"order", 1}});
        auto ik = model_instruction("cue-ik", "set-ik", "left");
        ik.erase("clip");
        ik["ik"] = noveltea::core::json_access::parse(R"([{"binding":{"limb":"leftArm"},
            "target":{"kind":"worldPoint","position":[1,2,3]}}])")
                       .value();
        ik["position"] = jsoncons::json::object({{"start", 3}, {"order", 2}});
        auto external = model_instruction("cue-vrma", "play", "left");
        external["clip"] = "Happy";
        external["clipAsset"] = jsoncons::json::object({{"kind", "asset"}, {"id", "model-motion"}});
        external["layer"] = 7;
        external["loopMode"] = "once";
        external["position"] = jsoncons::json::object({{"start", 3}, {"order", 3}});
        (*dialogue)["program"] = jsoncons::json::object(
            {{"entryBlockId", "start"},
             {"edges", jsoncons::json::array()},
             {"blocks",
              jsoncons::json::array({jsoncons::json::object(
                  {{"id", "start"},
                   {"kind", "sequence"},
                   {"defaultSpeaker", nullptr},
                   {"segments",
                    jsoncons::json::array({jsoncons::json::object(
                        {{"id", "line"},
                         {"kind", "line"},
                         {"autosaveSafePoint", false},
                         {"effects", jsoncons::json::array()},
                         {"logged", true},
                         {"showOnce", false},
                         {"speaker", nullptr},
                         {"text", jsoncons::json::object(
                                      {{"markup", "plain"},
                                       {"source", jsoncons::json::object(
                                                      {{"kind", "inline"}, {"text", "ABCDE"}})}})},
                         {"cues", jsoncons::json::array(
                                      {seek, expression, play, gaze, ik, external})}})})}})})}});
        (*dialogue)["completion"] = jsoncons::json::object({{"kind", "end"}});
        document["flowPrediction"] = nullptr;
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    for (const auto& diagnostic : started.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(started.diagnostics.empty());
    const auto& view = published_view(started);
    REQUIRE(view.dialogue);
    REQUIRE(view.dialogue->segment);
    auto reveal = core::AdvanceDialogueRevealInput{view.dialogue->frame, view.dialogue->dialogue,
                                                   *view.dialogue->segment, 0.4, false};
    REQUIRE(fixture.session->presentation_state().model_playback_state().size() == 2);
    const auto initial = playback_at(*fixture.session, "left").save_snapshot();
    fixture.presentation.reject_reconcile = true;
    auto rejected = fixture.session->dispatch(reveal);
    CHECK_FALSE(rejected.diagnostics.empty());
    CHECK(playback_at(*fixture.session, "left").save_snapshot() == initial);
    fixture.presentation.reject_reconcile = false;
    auto accepted = fixture.session->dispatch(reveal);
    for (const auto& diagnostic : accepted.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(accepted.diagnostics.empty());
    CHECK(playback_at(*fixture.session, "left")
              .time(*playback_at(*fixture.session, "left").find_clip(0)) == 1.25);
    CHECK(playback_at(*fixture.session, "left").last_id() == 1);
    CHECK(playback_at(*fixture.session, "left").expression_weights().at("happy") == .25);
    reveal.progress = 1.0;
    reveal.skipping = true;
    auto skipped = fixture.session->dispatch(reveal);
    for (const auto& diagnostic : skipped.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(skipped.diagnostics.empty());
    const auto& right = playback_at(*fixture.session, "right");
    REQUIRE(right.find_clip(0));
    CHECK(right.time(*right.find_clip(0)) == 2.0);
    CHECK(right.last_id() == 2);
    const auto& left = playback_at(*fixture.session, "left");
    REQUIRE(left.gaze());
    CHECK(std::holds_alternative<core::ModelGazeNone>(*left.gaze()));
    REQUIRE(left.ik().size() == 1);
    const auto clip = left.find_clip(0, 7, core::AssetId::create("model-motion").value());
    REQUIRE(clip);
    CHECK(left.time(*clip) == 2.0);
    const auto settled = left.save_snapshot();
    REQUIRE(fixture.session->dispatch(reveal).diagnostics.empty());
    CHECK(playback_at(*fixture.session, "left").save_snapshot() == settled);
    CHECK(playback_at(*fixture.session, "right").last_id() == 2);
    CHECK(fixture.session->presentation_state().model_playback_state().size() == 2);
}

} // namespace noveltea::script::test
