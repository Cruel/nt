#include "typed_runtime_session_fixture.hpp"
#include "runtime_test_services.hpp"

#include "noveltea/core/json_access.hpp"
#include "noveltea/core/save_state.hpp"
#include "noveltea/core/save_state_codec.hpp"
#include "noveltea/core/save_state_text_codec.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "noveltea/script/stage_controller_context.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>

namespace noveltea::script::test {
using namespace runtime_session_fixture;

TEST_CASE("Stage Controller public transient handles admit whole trees and isolate durable state",
          "[spatial][controller-transients]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        document["compositions"] = noveltea::core::json_access::parse(R"json([
          {"id":"badge","nodes":[{"id":"face","children":[{"id":"detail",
            "colliders":[{"id":"bump","shape":{"kind":"capsule","radius":1,"height":2}}]}]}]}
        ])json")
                                       .value();
        for (auto& stage : document["stages"].array_range())
            for (auto& node : stage["nodes"].array_range())
                if (node["id"] == "camera")
                    node["controller"] = noveltea::core::json_access::parse(R"json({
                      "script":{"kind":"script","id":"controller"},
                      "maxTransientNodes":5,
                      "dependencies":{"assets":[{"kind":"asset","id":"image-main"}],
                                      "audio":[{"kind":"asset","id":"audio-voice"}],
                                      "compositions":[{"kind":"composition","id":"badge"}]}
                    })json")
                                             .value();
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto base = started.publication->stages;
    const auto& camera = stage_node_named(*base, "camera");
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    auto published = *base;
    bool reject_admission = false;
    std::size_t admissions = 0;
    auto forest =
        std::make_shared<StageControllerTransientForest>([&](const core::StageSnapshot& candidate) {
            if (reject_admission)
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = "test.reject_transient", .message = "Candidate rejected"}});
            ++admissions;
            published = candidate;
            return core::Result<void, core::Diagnostics>::success();
        });
    std::size_t sfx_calls = 0;
    std::vector<core::ControllerSfxSpatial> spatial_sfx;
    auto context = std::make_shared<StageControllerContext>(
        camera.occurrence, &fixture.project, nullptr, forest,
        [&](core::StageOccurrenceId owner, const core::AssetId& asset,
            core::LayoutClockDomain clock, double gain, double pan,
            const std::optional<core::ControllerSfxSpatial>& spatial) {
            CHECK(owner == camera.occurrence);
            CHECK(asset.text() == "audio-voice");
            if (spatial) {
                spatial_sfx.push_back(*spatial);
                return core::Result<void, core::Diagnostic>::success();
            }
            CHECK(clock == core::LayoutClockDomain::UnscaledPresentation);
            CHECK(gain == 0.5);
            CHECK(pan == -0.25);
            ++sfx_calls;
            return core::Result<void, core::Diagnostic>::success();
        });
    core::StageEvaluationSamples samples;
    samples.finite[camera.occurrence].position = Vec3{20, 0, 0};
    const auto invoke = [&](std::string source, const core::StageSnapshot& snapshot) {
        auto result = controllers.invoke_controller_callback(
            environment.value(), {.source = std::move(source), .chunk_name = "controller-spawn"},
            issuer, core::ControllerCommandBatchInput{camera.occurrence, camera.key, {}}, context,
            &snapshot, &samples);
        if (!result)
            UNSCOPED_INFO(result.error().message);
        REQUIRE(result);
        return std::move(result).value();
    };
    const auto before = fixture.session->presentation_state().stage_desired_state();
    auto initial = invoke(R"(
        local ctx = __nt_controller_ctx
        root = assert(ctx:root())
        child = assert(ctx:spawn_node())
        assert(root:set_position(50, 0, 0))
        assert(child:set_position(3, 0, 0))
        assert(root:position().x == 50 and child:position().x == 3)
        assert(not child:commit_transform())
        badge = assert(ctx:spawn_composition({composition="badge", parent=child}))
        detail = assert(badge:node("face/detail"))
        local function probe()
            return __nt_controller_ctx:raycast({x=-100,y=0,z=0}, {x=1,y=0,z=0})
        end
        local first = assert(probe())
        assert(detail:set_position(7, 0, 0))
        local moved = assert(probe())
        assert(moved.collider_id == "bump" and moved.node:position().x == 7)
        assert(math.abs(moved.distance - first.distance - 7) < 1e-3)
        assert(detail:collider_identity("bump") == moved.identity)
        region = assert(ctx:spawn_input_region({parent=child, id="hit",
            bounds={x=0,y=0,width=10,height=10}}))
        local extra, err = ctx:spawn_node()
        assert(extra == nil and err == "spatial.node_limit")
        local invalid, why = ctx:spawn_sprite({asset="binary-blob"})
        assert(invalid == nil and why == "spatial.resource_not_admitted")
        local wrong_kind, kind_error = ctx:spawn_sprite({asset="audio-voice"})
        assert(wrong_kind == nil and kind_error == "spatial.resource_kind")
        assert(ctx:play_sfx("audio-voice", {clock="unscaled",gain=0.5,pan=-0.25}))
        assert(not ctx:play_sfx("image-main"))
        assert(not ctx:play_sfx("binary-blob"))
        assert(ctx:play_sfx("audio-voice", {spatial_binding={node=child, sampling="track",
            attenuation={model="linear", max_distance=20}, cone={inner_degrees=60}}}))
        assert(ctx:play_sfx({asset="audio-voice", pan=0.5, spatial_binding={node=root, mode="pan"}}))
        local function refused(binding, expected, pan)
            local ok, why = ctx:play_sfx("audio-voice", {spatial_binding=binding, pan=pan})
            assert(ok == nil and why == expected, why)
        end
        refused({}, "spatial.stale_node")
        refused({node="child"}, "spatial.stale_node")
        refused("child", "stage.sfx_options")
        refused({node=child, kind="stage-node"}, "stage.sfx_options")
        refused({node=child, sampling="follow"}, "stage.sfx_options")
        refused({node=child, mode="pan", cone={}}, "stage.sfx_options")
        refused({node=child, mode="spatial"}, "stage.sfx_options", 0.5)
        assert(not ctx:play_sfx("image-main", {spatial_binding={node=child}}))
    )",
                          *base);
    CHECK_FALSE((initial.batch && !initial.batch->commands.empty()));
    CHECK(admissions == 3);
    CHECK(sfx_calls == 1);
    REQUIRE(spatial_sfx.size() == 2);
    CHECK(spatial_sfx[0].node != camera.occurrence);
    CHECK(spatial_sfx[0].sampling == core::compiled::AudioSpatialSampling::Track);
    CHECK(spatial_sfx[0].attenuation ==
          core::AcousticAttenuation{core::AcousticFalloff::Linear, 1, 20});
    CHECK(spatial_sfx[1] ==
          core::ControllerSfxSpatial{.node = camera.occurrence, .mode = core::AcousticMode::Pan});
    REQUIRE(published.stages.size() == base->stages.size());
    const auto& stage = published.stages.front();
    CHECK(stage.nodes.size() == base->stages.front().nodes.size() + 5);
    CHECK(fixture.session->presentation_state().stage_desired_state() == before);
    samples.controllers = context->samples();
    const auto evaluated = core::evaluate_stage(stage, published.desired, samples);
    REQUIRE(evaluated);
    const auto transient_region = std::ranges::find_if(stage.nodes, [](const auto& node) {
        return node.transient && std::ranges::any_of(node.attachments, [](const auto& item) {
                   const auto* input = std::get_if<core::InputRegion>(&item);
                   return input && input->id.text() == "hit";
               });
    });
    REQUIRE(transient_region != stage.nodes.end());
    const auto transform = std::ranges::find(evaluated.value(), transient_region->occurrence,
                                             &core::EvaluatedStageNode::occurrence);
    REQUIRE(transform != evaluated.value().end());
    const auto& region = std::get<core::InputRegion>(transient_region->attachments.front());
    const auto center = core::transform_point(transform->transform.world, {5, 5, 0});
    CHECK(core::pick_canvas_region(transient_region->occurrence, region, {center.x, center.y},
                                   transform->transform.world));
    const auto previous = published;
    reject_admission = true;
    (void)invoke(R"(
        local ok, err = child:destroy()
        assert(ok == nil and err == "test.reject_transient")
        assert(child:position().x == 3 and detail:position().x == 7)
    )",
                 *base);
    CHECK(published == previous);
    reject_admission = false;
    (void)invoke(R"(
        local sight = {{x=-100,y=0,z=0}, {x=1,y=0,z=0}}
        assert(__nt_controller_ctx:raycast(sight[1], sight[2]))
        assert(child:destroy())
        local gone, problem = __nt_controller_ctx:raycast(sight[1], sight[2])
        assert(gone == nil and problem == nil)
        assert(not child:position() and not detail:position() and not region:position())
        assert(not child:destroy() and not child:commit_transform())
        local late, stale = __nt_controller_ctx:play_sfx("audio-voice",
            {spatial_binding={node=child}})
        assert(late == nil and stale == "spatial.stale_node")
        sprite = assert(__nt_controller_ctx:spawn_sprite({asset="image-main"}))
        assert(sprite:set_visible(false))
        local text = assert(__nt_controller_ctx:spawn_text({text="literal [b]",
            bounds={x=0,y=0,width=100,height=30}}))
        assert(text:set_text_content("updated"))
        assert(not text:commit_transform())
        assert(text:destroy())
        assert(not text:position())
    )",
                 *base);
    CHECK(published.stages.front().nodes.size() == base->stages.front().nodes.size() + 1);
    auto committed = invoke(R"(
        assert(root:set_position(12,0,0))
        assert(root:commit_transform())
        assert(root:set_position(50,0,0))
    )",
                            *base);
    REQUIRE(committed.batch);
    REQUIRE(committed.batch->commands.size() == 1);
    CHECK(fixture.session->presentation_state().stage_desired_state() == before);
    const auto settled = fixture.session->dispatch(*committed.batch);
    REQUIRE(settled.diagnostics.empty());
    const auto& desired = fixture.session->presentation_state().stage_desired_state();
    REQUIRE(desired.contains(camera.key));
    CHECK(desired.at(camera.key).position == Vec3{12, 0, 0});
    const auto slot = core::TypedSaveSlotId::manual(37);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    const auto encoded = fixture.saves.read_slot(slot);
    REQUIRE(encoded);
    CHECK(encoded.value().find("nt-transient-") == std::string::npos);
    const auto decoded =
        core::decode_save_state_text(fixture.project, encoded.value(), "controller");
    REQUIRE(decoded);
    REQUIRE(decoded.value().stage_desired.size() == 1);
    CHECK(decoded.value().stage_desired.begin()->second.position == Vec3{12, 0, 0});
    (void)invoke("assert(sprite:visible() == false and root:position().x == 50)", *base);
    context->retire();
    CHECK(forest->empty());
    CHECK(context->samples().empty());
    CHECK_FALSE(context->resolve(camera.occurrence));
    // Rollback can restore the same canonical occurrence, unlike Load.
    // Retirement must not allow any old handle to acquire authority again.
    context->begin(*base, samples, nullptr);
    CHECK_FALSE(context->resolve(camera.occurrence));
    context->end();
    commit_load_candidate(fixture, slot);
    REQUIRE_FALSE(fixture.presentation.reconciled_snapshots.empty());
    const auto restored = fixture.presentation.reconciled_snapshots.back().stages;
    REQUIRE(restored);
    const auto& restored_camera = stage_node_named(*restored, "camera");
    CHECK(restored_camera.occurrence != camera.occurrence);
    context->begin(*restored, samples, nullptr);
    CHECK_FALSE(context->resolve(camera.occurrence));
    CHECK_FALSE(context->resolve(restored_camera.occurrence));
    context->end();
    const auto new_context =
        std::make_shared<StageControllerContext>(restored_camera.occurrence, &fixture.project);
    core::StageEvaluationSamples restored_samples;
    new_context->begin(*restored, restored_samples, nullptr);
    REQUIRE(new_context->transform(restored_camera.occurrence));
    CHECK(new_context->transform(restored_camera.occurrence)->position == Vec3{12, 0, 0});
    new_context->end();
    // A load publishes a new live occurrence without dispatching Start.
    // Subsequent Controller gameplay writes must be admitted by that Session.
    const auto count = make_id<core::PropertyIdTag>("count");
    const auto write = dispatch_settled(
        *fixture.session, core::ControllerCommandBatchInput{
                              restored_camera.occurrence,
                              restored_camera.key,
                              {core::ControllerPropertyCommand{
                                  std::nullopt, count, core::RuntimeValue{std::int64_t{17}}}}});
    REQUIRE(write.diagnostics.empty());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{17}});
}

TEST_CASE("Stage Controller transient Colliders join queries within the spawn budget",
          "[spatial][controller-transients][collider]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        document["compositions"] = noveltea::core::json_access::parse(R"json([
          {"id":"gate","nodes":[
            {"id":"left","colliders":[{"id":"post","shape":{"kind":"capsule","radius":1,"height":2}}]},
            {"id":"right","transform":{"position":[100,0,0]},"colliders":[
              {"id":"post","shape":{"kind":"capsule","radius":1,"height":2},"role":"trigger"}]}]}
        ])json")
                                       .value();
        for (auto& stage : document["stages"].array_range())
            for (auto& node : stage["nodes"].array_range())
                if (node["id"] == "camera")
                    node["controller"] = noveltea::core::json_access::parse(R"json({
                      "script":{"kind":"script","id":"controller"},
                      "maxTransientNodes":4,
                      "dependencies":{"compositions":[{"kind":"composition","id":"gate"}]}
                    })json")
                                             .value();
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto base = started.publication->stages;
    const auto& camera = stage_node_named(*base, "camera");
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    bool reject = false;
    auto forest = std::make_shared<StageControllerTransientForest>(
        [&](const core::StageSnapshot&) -> core::Result<void, core::Diagnostics> {
            if (reject)
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = "test.reject_transient", .message = "Candidate rejected"}});
            return core::Result<void, core::Diagnostics>::success();
        });
    auto context = std::make_shared<StageControllerContext>(camera.occurrence, &fixture.project,
                                                            nullptr, forest);
    core::StageEvaluationSamples samples;
    const auto invoke = [&](const char* source) {
        const auto result = controllers.invoke_controller_callback(
            environment.value(), {.source = source, .chunk_name = "controller-colliders"}, issuer,
            core::ControllerCommandBatchInput{camera.occurrence, camera.key, {}}, context, &*base,
            &samples);
        if (!result)
            UNSCOPED_INFO(result.error().message);
        REQUIRE(result);
    };
    const auto before = fixture.session->presentation_state().stage_desired_state();
    invoke(R"(
        ctx = __nt_controller_ctx
        function at(x) return {x=x, y=0, z=0} end
        function count(x, options) return #assert(__nt_controller_ctx:overlap_point(at(x), options)) end
        function refused(expected, value, why) assert(value == nil and why == expected, why) end
        assert(ctx:root():set_position(at(0)))
        assert(count(1000) == 0)
        barrier = assert(ctx:spawn_collider({id="wall", shape="capsule", radius=2, height=4,
            position=at(1000), tag="door", layers=6}))
        local hit = ctx:overlap_point(at(1000))[1]
        assert(hit.collider_id == "wall" and hit.tag == "door" and hit.layers == 6)
        assert(hit.node:collider_identity("wall") == hit.identity)
        first = hit.identity
        seen = {[first] = true}
        assert(barrier:set_position(at(2000)) and count(1000) == 0 and count(2000) == 1)
        assert(barrier:set_collider_layers("wall", 8) and count(2000, {layers=6}) == 0)

        gate = assert(ctx:spawn_composition({composition="gate", position=at(3000)}))
        assert(count(3000) == 1 and count(3100) == 1 and count(3100, {roles="solid"}) == 0)
        assert(gate:node("left"):set_collider_enabled("post", false) and count(3000) == 0)
        assert(count(2000, {layers=8}) == 1)
        -- One Collider and the three-Node gate fill the budget.
        refused("spatial.node_limit", ctx:spawn_collider({id="x", shape="capsule", radius=1, height=2}))

        -- A replacement never equals the destroyed Collider, in the same callback or later.
        assert(barrier:destroy() and count(2000) == 0)
        refused("spatial.stale_node", barrier:collider_enabled("wall"))
        refused("spatial.stale_node", barrier:set_collider_layers("wall", 1))
        barrier = assert(ctx:spawn_collider({id="wall", shape="capsule", radius=2, height=4,
            position=at(2000), role="trigger"}))
        local again = ctx:overlap_point(at(2000), {exclude=first})[1]
        assert(again.identity ~= first and not seen[again.identity] and again.layers == 1)
        seen[again.identity] = true
        assert(gate:destroy() and count(3100) == 0)
    )");
    CHECK(context->samples().size() == 1); // Destroyed Nodes leave no overrides behind.
    invoke(R"(
        local ctx = __nt_controller_ctx
        assert(seen[ctx:overlap_point(at(2000))[1].identity])
        for _, change in ipairs({{layers=0}, {layers=0x100000000}, {role="wall"}, {enabled=1},
                                 {radius="2"}, {size={x=1,y=1,z=1}}, {layer=1}, {shape="cone"},
                                 {tag=1}, {y_min=0}}) do
            local options = {id="bad", shape="capsule", radius=1, height=2}
            for key, value in pairs(change) do options[key] = value end
            refused("spatial.invalid_spawn_options", ctx:spawn_collider(options))
        end
        refused("spatial.invalid_spawn_options", ctx:spawn_collider({shape="capsule", radius=1, height=2}))
        for _, change in ipairs({{radius=-1}, {height=1}, {role="containment"}, {tag=""}}) do
            local options = {id="bad", shape="capsule", radius=1, height=2}
            for key, value in pairs(change) do options[key] = value end
            refused("spatial.invalid_collider", ctx:spawn_collider(options))
        end
        assert(#ctx:overlap_sphere(at(2000), 1) == 1)
    )");
    reject = true;
    invoke(R"(
        refused("test.reject_transient", __nt_controller_ctx:spawn_collider(
            {id="wall", shape="capsule", radius=2, height=4, position=at(1000)}))
        refused("test.reject_transient", barrier:destroy())
        assert(count(1000) == 0 and count(2000) == 1)
    )");
    CHECK(fixture.session->presentation_state().stage_desired_state() == before);
    const auto slot = core::TypedSaveSlotId::manual(38);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    const auto encoded = fixture.saves.read_slot(slot);
    REQUIRE(encoded);
    CHECK(encoded.value().find("nt-transient-") == std::string::npos);
    CHECK(encoded.value().find("\"wall\"") == std::string::npos);
    context->retire();
    CHECK(forest->empty());
    CHECK(context->samples().empty());
}

TEST_CASE("Stage Controller transient budget is shared by all mounted owners",
          "[spatial][controller-transients]")
{
    core::SpatialDefinitions definitions;
    const auto stage_id = core::StageId::create("stage").value();
    const auto composition_id = core::CompositionId::create("large").value();
    const auto a = core::StageNodeId::create("owner-a").value();
    const auto b = core::StageNodeId::create("owner-b").value();
    core::StageNode root{.id = core::StageNodeId::create("root").value()};
    root.composition = composition_id;
    core::Composition composition{composition_id, {}};
    for (std::size_t i = 0; i < 1023; ++i)
        composition.nodes.push_back(
            {.id = core::StageNodeId::create("leaf-" + std::to_string(i)).value()});
    definitions.compositions.emplace(composition_id, std::move(composition));
    definitions.stages.emplace(
        stage_id, core::Stage{stage_id, core::StageSpace::Canvas2D, {{.id = a}, {.id = b}}, {}});
    const core::StageMount mount{
        {core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)},
         core::StageMountSlotId::create("main").value()},
        stage_id};
    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {mount}));
    const auto& base = occurrences.snapshot();
    const auto owner_a = base.stages.front().nodes[0].occurrence;
    const auto owner_b = base.stages.front().nodes[1].occurrence;
    std::size_t admissions = 0;
    StageControllerTransientForest forest([&](const core::StageSnapshot&) {
        ++admissions;
        return core::Result<void, core::Diagnostics>::success();
    });
    const auto first = forest.spawn(definitions, base, owner_a, owner_a, root, 2048);
    REQUIRE(first);
    const auto second = forest.spawn(definitions, base, owner_b, owner_b, root, 2048);
    REQUIRE(second);
    CHECK(forest.compose(base).stages.front().nodes.size() == 2050);
    CHECK_FALSE(forest.resolve(owner_b, first.value()));
    const auto exhausted = forest.spawn(definitions, base, owner_a, owner_a, root, 2048);
    REQUIRE_FALSE(exhausted);
    CHECK(exhausted.error().front().code == "spatial.node_limit");
    CHECK(admissions == 2);
    REQUIRE(forest.destroy(base, owner_a, first.value()));
    REQUIRE(forest.spawn(definitions, base, owner_a, owner_a, root, 2048));
    CHECK_FALSE(forest.resolve(owner_a, first.value()));
    forest.retire(owner_a);
    CHECK(forest.compose(base).stages.front().nodes.size() == 1026);
    forest.retire(owner_b);
    CHECK(forest.empty());
}

TEST_CASE("Stage Controller public world spawn methods construct mesh and input geometry",
          "[spatial][controller-transients]")
{
    Fixture fixture("minimal.json", {}, [](auto& project) {
        project["resources"]["scripts"][0]["source"] =
            jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}});
        project["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
        project["stages"] = noveltea::core::json_access::parse(R"JSON([
          {"id":"world","space":"world-3d","nodes":[
            {"id":"camera","camera":{"projection":"perspective-3d","fovDeg":60,"near":1,"far":20},
             "controller":{"script":{"kind":"script","id":"controller"}}}
          ]}
        ])JSON")
                                .value();
        project["roomStageMounts"] =
            noveltea::core::json_access::parse(
                R"({"start":[{"slotId":"world","stage":{"kind":"stage","id":"world"}}]})")
                .value();
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto base = started.publication->stages;
    const auto& owner = stage_node_named(*base, "camera");
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    auto published = *base;
    auto forest =
        std::make_shared<StageControllerTransientForest>([&](const core::StageSnapshot& candidate) {
            published = candidate;
            return core::Result<void, core::Diagnostics>::success();
        });
    auto context = std::make_shared<StageControllerContext>(owner.occurrence, &fixture.project,
                                                            nullptr, forest);
    core::StageEvaluationSamples samples;
    auto result = controllers.invoke_controller_callback(
        environment.value(),
        {.source = R"(
        local ctx=__nt_controller_ctx
        local box=assert(ctx:spawn_mesh({primitive="box",position={x=0,y=0,z=-4},
            size={x=2,y=3,z=4}}))
        local plane=assert(ctx:spawn_mesh({primitive="plane",parent=box}))
        local region=assert(ctx:spawn_input_region({parent=box,shape="box",id="hit",
            minimum={x=-1,y=-1,z=-1},maximum={x=1,y=1,z=1}}))
        assert(box:position().z==-4)
        assert(not box:commit_transform())
        assert(not plane:commit_transform())
        assert(not region:commit_transform())
        assert(not ctx:spawn_mesh({primitive="unknown"}))
        )",
         .chunk_name = "controller-world-spawn"},
        issuer, core::ControllerCommandBatchInput{owner.occurrence, owner.key, {}}, context,
        base.get(), &samples);
    if (!result)
        UNSCOPED_INFO(result.error().message);
    REQUIRE(result);
    CHECK_FALSE((result.value().batch && !result.value().batch->commands.empty()));
    const auto& nodes = published.stages.front().nodes;
    REQUIRE(nodes.size() == base->stages.front().nodes.size() + 3);
    const auto& box = nodes[nodes.size() - 3];
    const auto& plane = nodes[nodes.size() - 2];
    const auto& region = nodes.back();
    CHECK(std::get<core::Mesh>(box.attachments.front()).primitive == core::MeshPrimitive::Box);
    CHECK(std::get<core::Mesh>(box.attachments.front()).size == Vec3{2, 3, 4});
    CHECK(std::get<core::Mesh>(plane.attachments.front()).primitive == core::MeshPrimitive::Plane);
    CHECK(plane.parent == box.occurrence);
    CHECK(region.parent == box.occurrence);
    CHECK(std::holds_alternative<core::InputBox>(
        std::get<core::InputRegion>(region.attachments.front()).shape));
}

TEST_CASE("Stage Controller transient budgets release orphaned authored-parent subtrees",
          "[spatial][controller-transients]")
{
    core::SpatialDefinitions definitions;
    const auto stage_id = core::StageId::create("stage").value();
    core::StageNode owner{.id = core::StageNodeId::create("owner").value()};
    owner.children.push_back({.id = core::StageNodeId::create("parent").value()});
    definitions.stages.emplace(stage_id,
                               core::Stage{stage_id, core::StageSpace::Canvas2D, {owner}, {}});
    const core::StageMount mount{
        {core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)},
         core::StageMountSlotId::create("main").value()},
        stage_id};
    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {mount}));
    const auto base = occurrences.snapshot();
    const auto owner_id = base.stages.front().nodes[0].occurrence;
    const auto parent_id = base.stages.front().nodes[1].occurrence;
    StageControllerTransientForest forest([](const core::StageSnapshot&) {
        return core::Result<void, core::Diagnostics>::success();
    });
    const core::StageNode root{.id = core::StageNodeId::create("spawn").value()};
    const auto child = forest.spawn(definitions, base, owner_id, parent_id, root, 2);
    REQUIRE(child);
    const auto grandchild = forest.spawn(definitions, base, owner_id, child.value(), root, 2);
    REQUIRE(grandchild);
    auto removed = base;
    removed.stages.front().nodes.pop_back();
    CHECK(forest.compose(removed).stages.front().nodes.size() == 1);
    CHECK(forest.resolve(owner_id, child.value())); // Uncommitted candidates do not retire.
    forest.prune(removed);
    CHECK_FALSE(forest.resolve(owner_id, child.value()));
    CHECK_FALSE(forest.resolve(owner_id, grandchild.value()));
    CHECK(forest.empty());
    CHECK(forest.compose(base) == base);
    REQUIRE(forest.spawn(definitions, removed, owner_id, owner_id, root, 2));
}

TEST_CASE("Stage Controller callback property and transform batches commit atomically")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        for (auto& stage : document["stages"].array_range())
            for (auto& node : stage["nodes"].array_range())
                if (node["id"] == "camera")
                    node["controller"] = jsoncons::json::object(
                        {{"script",
                          jsoncons::json::object({{"kind", "script"}, {"id", "controller"}})}});
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    REQUIRE(fixture.session->dispatch(core::BeginPlaybackInput{}).diagnostics.empty());
    const auto& camera = stage_node_named(*started.publication->stages, "camera");
    const auto count = make_id<core::PropertyIdTag>("count");
    auto& gateway = fixture.session->gateway();
    const auto before = gateway.global_property(count);
    REQUIRE(before);
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    auto occurrence = controllers.create_controller_environment();
    REQUIRE(occurrence);
    const auto batch = [&] {
        return core::ControllerCommandBatchInput{camera.occurrence, camera.key, {}};
    };
    const auto invoke = [&](std::string source,
                            std::optional<core::ControllerCommandBatchInput> commands) {
        return controllers.invoke_controller_callback(
            occurrence.value(), {.source = std::move(source), .chunk_name = "controller-test"},
            issuer, std::move(commands));
    };
    CHECK_FALSE(issuer.issue(runtime::RuntimeCapabilityProfile::StageControllerAmbient));
    auto read_only =
        invoke("local before = Game.prop('count'); local ok, err = Game.set_prop('count', 7); "
               "assert(not ok and err and Game.prop('count') == before)",
               std::nullopt);
    REQUIRE(read_only);
    CHECK_FALSE(read_only.value().batch);
    auto clean = invoke("local before = Game.prop('count'); assert(Game.set_prop('count', 7)); "
                        "assert(Game.prop('count') == before)",
                        batch());
    REQUIRE(clean);
    REQUIRE(clean.value().batch);
    REQUIRE(clean.value().batch->commands.size() == 1);
    CHECK(gateway.global_property(count).value() == before.value());

    auto invalid = *clean.value().batch;
    core::TransformOverride transform{};
    transform.position = Vec3{3, 4, 0};
    invalid.commands.emplace_back(core::ControllerTransformCommand{
        core::StageOccurrenceId::from_number(camera.occurrence.number() + 10000), camera.key,
        transform});
    auto rejected = fixture.session->dispatch(invalid);
    CHECK(rejected.disposition == runtime::RuntimeInputDisposition::Failed);
    CHECK(gateway.global_property(count).value() == before.value());
    CHECK_FALSE(fixture.session->presentation_state().stage_desired_state().contains(camera.key));
    CHECK(fixture.session->recorded_controller_batches().empty());

    auto valid = *clean.value().batch;
    valid.commands.emplace_back(
        core::ControllerTransformCommand{camera.occurrence, camera.key, transform});
    auto accepted = fixture.session->dispatch(valid);
    REQUIRE(accepted.diagnostics.empty());
    REQUIRE(fixture.session->recorded_controller_batches().size() == 1);
    CHECK(fixture.session->recorded_controller_batches().front().input == valid);
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{7}});
    CHECK(fixture.session->presentation_state().stage_desired_state().at(camera.key) == transform);

    auto fault = invoke("assert(Game.set_prop('count', 99)); error('fault')", batch());
    REQUIRE_FALSE(fault);
    CHECK(fixture.session->recorded_controller_batches().size() == 1);
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{7}});
    CHECK_FALSE(invoke("return", batch()));
}

TEST_CASE("Resolve hooks select a Camera per output, and the Room choice wins",
          "[spatial][camera][lua]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        const auto parse = [](const char* text) {
            return noveltea::core::json_access::parse(text).value();
        };
        // `view` is the primary viewport although it is hidden and is not the first output.
        document["stages"].push_back(parse(R"json({
          "id":"shared","space":"world-3d","continuity":"continuous","nodes":[
            {"id":"wide","camera":{"projection":"perspective-3d","fovDeg":60,"near":1,"far":20}},
            {"id":"rig","children":[
              {"id":"close","camera":{"projection":"perspective-3d","fovDeg":30,"near":1,"far":20}},
              {"id":"prop"}]}],
          "outputs":[
            {"camera":{"compositionInstances":[],"terminal":["wide"]},
             "target":{"kind":"surface","surface":"feed"}},
            {"id":"view","camera":{"compositionInstances":[],"terminal":["wide"]},
             "target":{"kind":"viewport","visible":false}},
            {"id":"inset","camera":{"compositionInstances":[],"terminal":["wide"]},
             "target":{"kind":"viewport"}}]})json"));
        document["stages"].push_back(parse(R"json({
          "id":"monitor","space":"world-3d","nodes":[
            {"id":"wide","camera":{"projection":"perspective-3d","fovDeg":60,"near":1,"far":20}},
            {"id":"solo","camera":{"projection":"perspective-3d","fovDeg":30,"near":1,"far":20}}],
          "outputs":[{"camera":{"compositionInstances":[],"terminal":["wide"]},
            "target":{"kind":"surface","surface":"feed"}}]})json"));
        for (auto& mounts : document["roomStageMounts"].object_range())
            for (const char* id : {"shared", "monitor"}) {
                auto mount = parse(R"json({"stage":{"kind":"stage"}})json");
                mount["slotId"] = id;
                mount["stage"]["id"] = id;
                mounts.value().push_back(std::move(mount));
            }
        document["flowPrediction"] = nullptr;
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "view-hooks"},
             {"source", jsoncons::json::object({{"kind", "inline-lua"}, {"source", R"lua(
                hooks.register('stage', 'resolve', 'shared', 'view-hooks', 'stage')
                hooks.register('room', 'resolve', 'start', 'view-hooks', 'room')
                local select = noveltea.stage_presentation.set_camera
                local function rejects(message, ...)
                    local ok, err = select(...)
                    assert(not ok and err:find(message, 1, true), tostring(err))
                end
                return {
                    stage = function(ctx, draft)
                        assert(draft:set_camera('rig/close'))
                        assert(select('rig/close', {output='inset'}))
                        assert(select('rig/close', {output='feed'}))
                        rejects('public Camera Node', 'monitor', 'solo', {output='feed'})
                    end,
                    room = function()
                        -- The ID of the primary viewport replaces the unnamed Stage choice.
                        assert(select('shared', 'wide', {output='view'}))
                        assert(select('shared', 'wide', {output='feed'}))
                        assert(select('solo', {output='feed'}))
                        rejects('more than one Stage', 'wide')
                        rejects('no viewport output', 'monitor', 'solo')
                        rejects('no output named missing', 'shared', 'wide', {output='missing'})
                        rejects('public Camera Node', 'shared', 'rig/prop')
                        rejects('public Camera Node', 'shared', 'rig/missing')
                        rejects('public Camera Node', 'shared', nil)
                        for key, value in pairs({duration_ms=100, easing='linear', wait=true,
                                await=true, clear=true, owner='room', selection_owner='active-room'}) do
                            rejects('only the output option', 'shared', 'rig/close', {[key]=value})
                        end
                        rejects('must be an output name', 'shared', 'rig/close', {output=2})
                    end,
                }
             )lua"}})}}));
        document["bootstrapModule"] = parse(R"json({"kind":"script","id":"view-hooks"})json");
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    for (const auto& diagnostic : started.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    const auto& stages = started.publication->stages->stages;
    const auto cameras = [&](const char* id) {
        const auto stage =
            std::ranges::find(stages, make_id<core::StageIdTag>(id), &core::MountedStage::stage);
        REQUIRE(stage != stages.end());
        std::vector<std::string> result;
        for (const auto& output : stage->outputs)
            result.push_back(output.camera.terminal.back().text());
        return result;
    };
    CHECK(cameras("shared") == std::vector<std::string>{"wide", "wide", "close"});
    CHECK(cameras("monitor") == std::vector<std::string>{"solo"});
    // The drafted view is not the baseline that the next Room inherits.
    const auto shared =
        std::ranges::find(stages, make_id<core::StageIdTag>("shared"), &core::MountedStage::stage);
    REQUIRE(shared->inherited_camera);
    CHECK(shared->inherited_camera->camera.terminal.back().text() == "wide");
}

TEST_CASE("Inherited Camera offset survives Load and Rollback and one position write consumes it",
          "[spatial][camera][rollback]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        const auto parse = [](const char* text) {
            return noveltea::core::json_access::parse(text).value();
        };
        document["stages"].push_back(parse(R"json({
          "id":"shared","space":"world-3d","continuity":"continuous","nodes":[
            {"id":"rig","transform":{"rotationDeg":[0,90,0],"scale":[2,2,2]},
             "controller":{"script":{"kind":"script","id":"rig-controller"}},"children":[
              {"id":"wide","camera":{"projection":"perspective-3d","fovDeg":60,"near":1,"far":20}},
              {"id":"close","camera":{"projection":"perspective-3d","fovDeg":30,"near":1,"far":20}},
              {"id":"far"}
            ]}],
          "outputs":[{"camera":{"compositionInstances":[],"terminal":["rig","wide"]},
            "target":{"kind":"viewport"}}]})json"));
        for (auto& mounts : document["roomStageMounts"].object_range())
            mounts.value().push_back(
                parse(R"json({"slotId":"shared","stage":{"kind":"stage","id":"shared"}})json"));
        document["motionTracks"] = parse(R"json([
          {"id":"nudge","durationMs":100,"loop":"once","blend":"additive",
           "root":{"type":"keyframes","durationMs":100,"target":"self","property":"position",
             "frames":[{"timeMs":0,"value":[0,0,0]},{"timeMs":100,"value":[0,3,0]}]}},
          {"id":"turn","durationMs":100,"loop":"once","blend":"replace",
           "root":{"type":"keyframes","durationMs":100,"target":"self","property":"rotationDeg",
             "frames":[{"timeMs":0,"value":[0,0,0]},{"timeMs":100,"value":[0,45,0]}]}}])json");
        for (const char* track : {"turn", "nudge"}) {
            auto scene = document["definitions"]["scenes"][0];
            scene["id"] = track;
            scene["stage"] = parse(R"json({"kind":"inherited"})json");
            auto motion = parse(R"json({
              "id":"move","kind":"stage-motion","mode":"once","owner":"active-room",
              "target":{"slotId":"shared",
                "address":{"compositionInstances":[],"terminal":["rig","wide"]}},
              "track":{"kind":"record","id":"nudge"},"persistence":"commit","await":false,
              "skippable":true,"playbackRate":1,"clock":"gameplay"})json");
            motion["track"]["id"] = track;
            scene["program"]["events"] = scene_events(jsoncons::json::array({motion}));
            scene["terminal"] = parse(R"json({"kind":"return","outcome":null})json");
            document["definitions"]["scenes"].push_back(std::move(scene));
        }
        const auto cue_scene = [&](const char* id, const char* cues) {
            auto scene = document["definitions"]["scenes"][0];
            scene["id"] = id;
            scene["stage"] = parse(R"json({"kind":"inherited"})json");
            auto steps = parse(cues);
            for (auto& cue : steps.array_range()) {
                if (cue["kind"] == "wait-input")
                    continue;
                cue["target"] = parse(R"json({"slotId":"shared",
                    "address":{"compositionInstances":[],"terminal":["rig","wide"]}})json");
                cue["skippable"] = true;
                cue["await"] = false;
                cue["clock"] = "gameplay";
                if (cue["kind"] != "set-stage-transform")
                    continue;
                for (const auto& [name, fallback] : {std::pair{"set", "{}"},
                                                     {"clear", "[]"},
                                                     {"resetAll", "false"},
                                                     {"durationMs", "0"},
                                                     {"easing", "\"linear\""}})
                    if (!cue.contains(name))
                        cue[name] = parse(fallback);
            }
            scene["program"]["events"] = scene_events(std::move(steps));
            scene["terminal"] = parse(R"json({"kind":"return","outcome":null})json");
            document["definitions"]["scenes"].push_back(std::move(scene));
        };
        cue_scene("aim", R"json([{"id":"a","kind":"set-stage-transform","owner":"active-room",
            "set":{"rotationDeg":[0,10,0]}}])json");
        cue_scene("look", R"json([{"id":"a","kind":"set-stage-transform","owner":"active-room",
            "set":{"lookAt":{"worldPoint":[50,1,-30],"up":[0,1,0]}}}])json");
        cue_scene("land", R"json([{"id":"a","kind":"set-stage-transform","owner":"active-room",
            "set":{"position":[2,0,0]}}])json");
        cue_scene("release", R"json([{"id":"a","kind":"set-stage-transform","owner":"active-room",
            "clear":["position"]}])json");
        cue_scene("reset", R"json([{"id":"a","kind":"set-stage-transform","owner":"active-room",
            "resetAll":true}])json");
        cue_scene("cover", R"json([
            {"id":"track","kind":"stage-motion","mode":"once","owner":"invocation",
             "track":{"kind":"record","id":"turn"},"persistence":"commit","playbackRate":1},
            {"id":"a","kind":"set-stage-transform","owner":"invocation",
             "set":{"rotationDeg":[0,10,0]}},
            {"id":"hold","kind":"wait-input","skippable":true}])json");
        document["flowPrediction"] = nullptr;
        document["resources"]["scripts"].push_back(parse(
            R"json({"id":"rig-controller","source":{"kind":"inline-lua","source":"return {}"}})json"));
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "rig-hooks"},
             {"source", jsoncons::json::object({{"kind", "inline-lua"}, {"source", R"lua(
                hooks.register('room', 'resolve', 'start', 'rig-hooks', 'start')
                hooks.register('room', 'resolve', 'hall', 'rig-hooks', 'hall')
                hooks.register('room', 'resolve', 'tower', 'rig-hooks', 'tower')
                local place = noveltea.stage_presentation.set_node_position
                return {
                    start = function() assert(place('shared', 'rig', 10, 0, 0)) end,
                    hall = function() assert(place('shared', 'rig', 0, 4, 0)) end,
                    -- Finite on its own, but it overflows in world space, so admission has to fail.
                    tower = function() assert(place('shared', 'rig/far', 3e38, 3e38, 3e38)) end,
                }
             )lua"}})}}));
        document["bootstrapModule"] = parse(R"json({"kind":"script","id":"rig-hooks"})json");
    });
    const auto check = [](const auto& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    const auto stage_id = make_id<core::StageIdTag>("shared");
    const auto address = [](const char* camera) {
        return core::StageNodeAddress{
            {}, {make_id<core::StageNodeIdTag>("rig"), make_id<core::StageNodeIdTag>(camera)}};
    };
    const auto mount = core::continuous_stage_mount_key(stage_id);
    const core::StageNodeKey wide{mount, address("wide")};
    const core::StageNodeKey close{mount, address("close")};
    std::shared_ptr<const core::StageSnapshot> published;
    const auto send = [&](core::RuntimeInputMessage input) {
        auto result = dispatch_settled(*fixture.session, std::move(input));
        check(result);
        if (result.publication)
            published = result.publication->stages;
    };
    const auto pose = [](const core::StageSnapshot& stages, const core::StageNodeKey& key) {
        const auto stage = std::ranges::find(stages.stages, key.mount, &core::MountedStage::key);
        REQUIRE(stage != stages.stages.end());
        const auto node = std::ranges::find(stage->nodes, key, &core::MountedStageNode::key);
        REQUIRE(node != stage->nodes.end());
        auto evaluated = core::evaluate_stage(*stage, stages.desired, {}, {});
        REQUIRE(evaluated);
        return std::ranges::find(evaluated.value(), node->occurrence,
                                 &core::EvaluatedStageNode::occurrence)
            ->transform;
    };
    const auto near = [](Vec3 actual, Vec3 expected) {
        CHECK(std::abs(actual.x - expected.x) < 1e-3f);
        CHECK(std::abs(actual.y - expected.y) < 1e-3f);
        CHECK(std::abs(actual.z - expected.z) < 1e-3f);
    };
    const auto world = [&](const core::StageNodeKey& key) {
        return core::transform_point(pose(*published, key).world, {});
    };
    const auto offset = [&] {
        return fixture.session->presentation_state().inherited_camera_offset(wide);
    };
    const core::StageNodeKey rig{mount, {{}, {make_id<core::StageNodeIdTag>("rig")}}};
    const auto occurrence = [&](const core::StageNodeKey& key) {
        const auto stage =
            std::ranges::find(published->stages, key.mount, &core::MountedStage::key);
        return std::ranges::find(stage->nodes, key, &core::MountedStageNode::key)->occurrence;
    };
    const auto commit = [&](const core::StageNodeKey& key, core::TransformOverride value) {
        send(core::ControllerCommandBatchInput{
            occurrence(rig),
            rig,
            {core::ControllerTransformCommand{occurrence(key), key, std::move(value)}}});
    };
    const auto play = [&](const char* scene) {
        send(core::ControllerCommandBatchInput{
            occurrence(rig),
            rig,
            {core::ControllerTransition{
                core::ControllerStartTransient{make_id<core::SceneIdTag>(scene)}}}});
    };
    // Each change publishes before the Scene goes on or returns to the Room.
    const auto play_out = [&](const char* scene) {
        play(scene);
        for (int i = 0; i < 4; ++i)
            send(core::AdvanceTimeInput{std::chrono::milliseconds{1}});
    };
    const auto navigate = [](const char* exit) {
        return core::NavigateRoomInput{make_id<core::RoomExitIdTag>(exit)};
    };
    const auto saved = [&](const TypedRuntimeSession& session) {
        auto save = core::make_save_state(fixture.project, session.presentation_state());
        REQUIRE(save);
        return std::move(save).value();
    };

    send(core::StartRuntimeInput{});
    send(core::BeginPlaybackInput{});
    // An authored baseline without an offset leaves no trace in a Save File.
    CHECK(saved(*fixture.session).inherited_stage_cameras.empty());
    commit(wide, {.position = Vec3{1, 0, 0}});
    commit(close, {.position = Vec3{0, 3, 0}});
    const auto held = world(wide);
    send(navigate("north-exit"));
    near(world(wide), held);
    const auto inherited = offset();
    REQUIRE(inherited != Vec3{});

    // Load and Rollback rebuild the same pose without a previous picture.
    const auto save = saved(*fixture.session);
    REQUIRE(save.inherited_stage_cameras.size() == 1);
    CHECK(save.inherited_stage_cameras.at(stage_id) ==
          core::InheritedStageCamera{wide.address, inherited});
    const auto encoded = core::encode_save_state(fixture.project, save);
    REQUIRE(encoded);
    const auto decoded = core::decode_save_state(fixture.project, encoded.value(), "camera.json");
    REQUIRE(decoded);
    CHECK(decoded.value().inherited_stage_cameras == save.inherited_stage_cameras);
    CHECK(decoded.value().stage_desired == save.stage_desired);
    for (const char* patch :
         {R"([{"stage":"shared","camera":{"compositionInstances":[],"terminal":["rig"]}}])",
          R"([{"stage":"shared","camera":{"compositionInstances":[],"terminal":["rig","wide"]}}])",
          R"([{"stage":"gone","camera":{"compositionInstances":[],"terminal":["rig","close"]}}])",
          R"([{"stage":"shared","camera":{"compositionInstances":[],"terminal":["rig","wide"]},
               "positionOffset":[0,0,0]}])",
          "[]"}) {
        CAPTURE(patch);
        auto malformed = encoded.value();
        malformed["presentation"]["inheritedStageCameras"] =
            noveltea::core::json_access::parse(patch).value();
        CHECK_FALSE(core::decode_save_state(fixture.project, malformed, "camera.json"));
    }
    const auto slot = core::TypedSaveSlotId::manual(1);
    send(core::SaveRuntimeInput{slot});
    const auto reload = [&] {
        auto replacement = runtime::RuntimeSession::restore(
            fixture.project, fixture.script_port, test_support::presentation_model(),
            fixture.presentation, fixture.saves, slot, "en", fixture.runtime_budget, {}, {}, {});
        REQUIRE(replacement);
        const auto initial = replacement.value()->publish_initial_state();
        check(initial);
        REQUIRE(initial.publication);
        published = initial.publication->stages;
        fixture.session = std::move(replacement).value();
        near(world(wide), held);
        CHECK(offset() == inherited);
    };
    const auto& history = fixture.session->checkpoint_service().rollback_history();
    // The latest checkpoint is the one captured after the handoff.
    std::uint64_t checkpoint = 1;
    while (history.find(checkpoint + 1))
        ++checkpoint;
    REQUIRE(checkpoint > 1);
    {
        FakePresentationRuntime presentation;
        ScriptRuntime scripts;
        REQUIRE(scripts.initialize({&fixture.sources}));
        REQUIRE(scripts.execute("function initialize_fixture() end\n"
                                "function after_enter_start() end\n"
                                "function before_leave_start() end\n"
                                "function can_leave_start() return true end\n"
                                "function can_unlock() return true end\n"
                                "function combine_items() end\n"
                                "function hall_description() return 'Hall' end\n"
                                "function key_label() return 'Key' end\n"
                                "function tower_open() return true end\n"
                                "function show_hero() return true end\n"
                                "function dynamic_line() return 'Dynamic line.' end\n"
                                "function run_scene_effect() end\n"
                                "function take_layout_branch() return false end\n"
                                "function can_transition() return true end\n"
                                "function prepare_transition() end\n"
                                "function transition_label() return 'Transition' end\n",
                                "room-globals"));
        prepare_project_scripts(scripts, fixture.project);
        RecordingScriptPort port{scripts};
        auto restored = fixture.session->prepare_rollback_candidate(checkpoint, port, presentation,
                                                                    fixture.saves);
        REQUIRE(restored);
        const auto initial = restored.value()->publish_initial_state();
        check(initial);
        near(core::transform_point(pose(*initial.publication->stages, wide).world, {}), held);
    }
    reload();

    SECTION("a failed handoff leaves the source untouched")
    {
        const auto before = saved(*fixture.session);
        const auto rejected = dispatch_settled(*fixture.session, navigate("east-exit"));
        CHECK_FALSE(rejected.diagnostics.empty());
        CHECK(saved(*fixture.session).inherited_stage_cameras == before.inherited_stage_cameras);
        CHECK(saved(*fixture.session).stage_desired == before.stage_desired);
    }
    SECTION("returning to the first Room does not drift")
    {
        send(navigate("south-exit"));
        near(world(wide), held);
        near(offset(), {});
    }
    SECTION("other channels keep the offset")
    {
        commit(close, {.position = Vec3{0, 9, 0}});
        CHECK(offset() == inherited);
        play("turn");
        send(core::AdvanceTimeInput{std::chrono::milliseconds{200}});
        CHECK(fixture.session->presentation_state()
                  .stage_desired_state()
                  .at(wide)
                  .rotation.has_value());
        CHECK(offset() == inherited);
        near(world(wide), held);
        // Lua reads the offset as part of the local position, by either name of the mount.
        const auto local = pose(*published, wide).local.position;
        const auto expected = "{" + std::to_string(local.x) + "," + std::to_string(local.y) + "," +
                              std::to_string(local.z) + "}";
        const auto read = execute_session_lua(fixture, "local expected = " + expected + R"lua(
            for _, mount in ipairs({{owner='active-room', slot_id='shared'},
                                    {owner='continuous', stage_id='shared'}}) do
                local at = assert(noveltea.stages.get_transform(mount, 'rig/wide')).position
                for i, axis in ipairs({'x', 'y', 'z'}) do
                    assert(math.abs(at[axis] - expected[i]) < 1e-3, axis .. at[axis])
                end
            end)lua",
                                              "inherited-offset");
        if (!read)
            FAIL(read.error().message);
    }
    SECTION("an additive commit starts from the displayed pose once")
    {
        const auto local = pose(*published, wide).local.position;
        play("nudge");
        send(core::AdvanceTimeInput{std::chrono::milliseconds{200}});
        CHECK(offset() == Vec3{});
        near(*fixture.session->presentation_state().stage_desired_state().at(wide).position,
             {local.x, local.y + 3, local.z});
        near(pose(*published, wide).local.position, {local.x, local.y + 3, local.z});
    }
    SECTION("a Controller commit stores the pose it read")
    {
        const auto camera = occurrence(wide);
        auto batch = std::make_shared<runtime::ControllerCommandBatch>(
            core::ControllerCommandBatchInput{occurrence(rig), rig, {}});
        StageControllerContext context(occurrence(rig), &fixture.project);
        const core::StageEvaluationSamples samples;
        context.begin(*published, samples, batch);
        REQUIRE(context.transform(camera));
        CHECK(context.transform(camera)->position == pose(*published, wide).local.position);
        REQUIRE(context.commit_transform(camera));
        context.end();
        auto commands = batch->finish();
        REQUIRE(commands);
        send(*commands);
        CHECK(offset() == Vec3{});
        near(world(wide), held);
    }
    SECTION("an absolute position lands where it was written")
    {
        commit(wide, {.position = Vec3{2, 0, 0}});
        CHECK(offset() == Vec3{});
        near(pose(*published, wide).local.position, {2, 0, 0});
    }
    SECTION("a Scene transform keeps the offset unless it names the position")
    {
        play_out("aim");
        CHECK(offset() == inherited);
        near(world(wide), held);
        // An aim starts from the compensated position.
        play_out("look");
        CHECK(offset() == inherited);
        near(world(wide), held);
        const auto forward = core::transform_vector(pose(*published, wide).world, {0, 0, -1});
        const Vec3 to{50 - held.x, 1 - held.y, -30 - held.z};
        const auto length = [](Vec3 v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); };
        near(
            {forward.x / length(forward), forward.y / length(forward), forward.z / length(forward)},
            {to.x / length(to), to.y / length(to), to.z / length(to)});
        // Clearing a position that no override holds still consumes the offset.
        const auto* consumer = GENERATE("land", "release", "reset");
        CAPTURE(consumer);
        play_out(consumer);
        CHECK(offset() == Vec3{});
        near(pose(*published, wide).local.position,
             std::string_view{consumer} == "land" ? Vec3{2, 0, 0} : Vec3{});
    }
    SECTION("a Scene transform shows over the track layer that its invocation committed")
    {
        play_out("cover");
        const auto shown = pose(*published, wide).local.rotation;
        const auto wanted = core::euler_yxz_degrees({0, 10, 0});
        CHECK(shown.y == Catch::Approx(wanted.y));
        CHECK(shown.w == Catch::Approx(wanted.w));
        // The mount owns the value, so it outlives the invocation.
        CHECK(fixture.session->presentation_state().stage_desired_state().at(wide).rotation ==
              wanted);
        CHECK(offset() == inherited);
    }
    SECTION("a reset shows the authored position")
    {
        commit(wide, {});
        CHECK(offset() == Vec3{});
        near(pose(*published, wide).local.position, {});
    }
}

TEST_CASE("Stage Controller state commands validate atomically and roll back on Stage admission")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        auto stage = jsoncons::json(document["stages"][0]);
        stage["id"] = "controller-overlay";
        const auto camera = std::ranges::find_if(
            stage["nodes"].array_range().begin(), stage["nodes"].array_range().end(),
            [](const auto& node) { return node["id"] == "camera"; });
        REQUIRE(camera != stage["nodes"].array_range().end());
        const auto camera_node = *camera;
        stage["nodes"] = jsoncons::json::array({camera_node});
        stage.erase("cast");
        stage.erase("motionTracks");
        document["stages"].push_back(std::move(stage));
        auto undeclared = jsoncons::json(document["stages"][document["stages"].size() - 1]);
        undeclared["id"] = "undeclared-overlay";
        document["stages"].push_back(std::move(undeclared));
        for (auto& item : document["stages"].array_range())
            for (auto& node : item["nodes"].array_range())
                if (node["id"] == "camera")
                    node["controller"] = jsoncons::json::object(
                        {{"script",
                          jsoncons::json::object({{"kind", "script"}, {"id", "controller"}})},
                         {"dependencies",
                          jsoncons::json::object(
                              {{"stages",
                                jsoncons::json::array({jsoncons::json::object(
                                    {{"kind", "stage"}, {"id", "controller-overlay"}})})}})}});
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    REQUIRE(fixture.session->dispatch(core::BeginPlaybackInput{}).diagnostics.empty());
    const auto& camera = stage_node_named(*started.publication->stages, "camera");
    const auto count = make_id<core::PropertyIdTag>("count");
    auto& gateway = fixture.session->gateway();
    const auto before = gateway.global_property(count);
    REQUIRE(before);
    const auto character = core::CharacterId::create("hero").value();
    const auto character_before = gateway.character_location(character);
    REQUIRE(character_before);
    const auto interactable = core::InteractableInstanceId::create("coin").value();
    const auto interactable_before = gateway.interactable_location(interactable);
    REQUIRE(interactable_before);
    const auto layouts_before = fixture.session->presentation_state().mounted_layouts();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    const auto invoke = [&](std::string source, bool ambient) {
        return controllers.invoke_controller_callback(
            environment.value(),
            {.source = std::move(source), .chunk_name = "controller-state-test"}, issuer,
            ambient ? std::optional{core::ControllerCommandBatchInput{
                          camera.occurrence, camera.key, {}}}
                    : std::nullopt);
    };
    auto read_only = invoke(
        "assert(not noveltea.stages.mount('overlay', 'controller-overlay', {owner='session'}))",
        false);
    REQUIRE(read_only);
    auto buffered = invoke(R"(
        local before = Game.prop('count')
        assert(Game.set_prop('count', 123))
        assert(noveltea.characters.set_location('hero', {kind='room', room='hall'}))
        assert(noveltea.interactables.set_location('coin', {kind='unplaced'}))
        assert(noveltea.stages.mount('overlay', 'controller-overlay', {owner='session'}))
        assert(noveltea.layouts.mount('controller-hud', 'hud-assets', {owner='session'}))
        assert(audio.set_music('audio-voice', {owner='session'}))
        assert(audio.play('audio-voice', 'voice'))
        assert(not audio.set_filter({kind='bus', purpose='music'}, {kind='low-pass', cutoff_hz=200}))
        assert(not audio.clear_filter({kind='bus', purpose='music'}, nil))
        assert(Game.prop('count') == before)
        assert(not noveltea.stages.mount('invalid', 'missing-stage', {owner='session'}))
        assert(not noveltea.stages.mount('invalid', 'undeclared-overlay', {owner='session'}))
    )",
                           true);
    if (!buffered)
        UNSCOPED_INFO(buffered.error().message);
    REQUIRE(buffered);
    REQUIRE(buffered.value().batch);
    REQUIRE(buffered.value().batch->commands.size() == 7);
    CHECK(gateway.global_property(count).value() == before.value());
    CHECK(gateway.character_location(character).value() == character_before.value());
    CHECK(gateway.interactable_location(interactable).value() == interactable_before.value());
    CHECK(fixture.session->presentation_state().mounted_layouts() == layouts_before);
    CHECK(fixture.session->presentation_state().desired_mounted_stages().empty());
    const auto audio_before = fixture.session->presentation_state().desired_audio();
    const auto operations_before = fixture.presentation.audio_operations.size();
    auto invalid = *buffered.value().batch;
    auto undeclared_batch = *buffered.value().batch;
    for (auto& command : undeclared_batch.commands)
        if (auto* state = std::get_if<core::ControllerStateCommand>(&command))
            if (auto* mount = std::get_if<core::ControllerMountStage>(state))
                mount->mount.stage = core::StageId::create("undeclared-overlay").value();
    CHECK(fixture.session->dispatch(undeclared_batch).disposition ==
          runtime::RuntimeInputDisposition::Failed);
    CHECK(gateway.global_property(count).value() == before.value());
    CHECK(fixture.session->presentation_state().desired_mounted_stages().empty());
    invalid.commands.emplace_back(core::ControllerStateCommand{
        core::ControllerMoveCharacter{core::CharacterId::create("missing-character").value(),
                                      core::compiled::UnplacedLocation{}}});
    CHECK(fixture.session->dispatch(invalid).disposition ==
          runtime::RuntimeInputDisposition::Failed);
    CHECK(gateway.global_property(count).value() == before.value());
    CHECK(gateway.character_location(character).value() == character_before.value());
    CHECK(gateway.interactable_location(interactable).value() == interactable_before.value());
    CHECK(fixture.session->presentation_state().mounted_layouts() == layouts_before);
    CHECK(fixture.session->presentation_state().desired_mounted_stages().empty());
    CHECK(fixture.session->presentation_state().desired_audio() == audio_before);
    CHECK(fixture.presentation.audio_operations.size() == operations_before);
    fixture.presentation.defer_operation_publication = true;
    auto pending = fixture.session->dispatch(*buffered.value().batch);
    REQUIRE(pending.diagnostics.empty());
    REQUIRE(fixture.presentation.last_candidate_operation);
    CHECK(fixture.session->recorded_controller_batches().empty());
    CHECK(fixture.presentation.audio_operations.size() == operations_before);
    REQUIRE(fixture.session->settle_presentation_publication(
        *fixture.presentation.last_candidate_operation, false));
    CHECK(gateway.global_property(count).value() == before.value());
    CHECK(gateway.character_location(character).value() == character_before.value());
    CHECK(gateway.interactable_location(interactable).value() == interactable_before.value());
    CHECK(fixture.session->presentation_state().mounted_layouts() == layouts_before);
    CHECK(fixture.session->presentation_state().desired_mounted_stages().empty());
    CHECK(fixture.session->presentation_state().desired_audio() == audio_before);
    CHECK(fixture.presentation.audio_operations.size() == operations_before);
    auto accepted = fixture.session->dispatch(*buffered.value().batch);
    REQUIRE(accepted.diagnostics.empty());
    CHECK(fixture.session->recorded_controller_batches().empty());
    REQUIRE(fixture.presentation.last_candidate_operation);
    const auto operation = *fixture.presentation.last_candidate_operation;
    REQUIRE(fixture.session->settle_presentation_publication(operation, true));
    CHECK_FALSE(fixture.session->settle_presentation_publication(operation, true));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    CHECK(fixture.presentation.audio_operations.size() == operations_before + 1);
    REQUIRE(fixture.session->recorded_controller_batches().size() == 1);
    CHECK(fixture.session->recorded_controller_batches().front().input == *buffered.value().batch);
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{123}});
    CHECK(gateway.character_location(character).value() ==
          core::CharacterWorldLocation{
              core::compiled::RoomLocation{core::RoomId::create("hall").value()}});
    REQUIRE(fixture.session->presentation_state().desired_mounted_stages().size() == 1);
    CHECK(gateway.interactable_location(interactable).value() ==
          core::compiled::InteractableLocation{core::compiled::UnplacedLocation{}});
    CHECK(fixture.session->presentation_state().mounted_layouts() != layouts_before);
    CHECK(fixture.session->presentation_state().desired_audio() != audio_before);

    const auto mount = fixture.session->presentation_state().desired_mounted_stages().front().key;
    REQUIRE(fixture.session->dispatch(core::EndPlaybackInput{}).diagnostics.empty());
    REQUIRE(fixture.session->dispatch(core::ReplayPlaybackInput{}).diagnostics.empty());
    auto replay = core::ControllerCommandBatchInput{
        camera.occurrence,
        camera.key,
        {core::ControllerPropertyCommand{std::nullopt, count,
                                         core::RuntimeValue{std::int64_t{321}}},
         core::ControllerStateCommand{core::ControllerUnmountStage{mount}}},
        0};
    REQUIRE(fixture.session->dispatch(replay).diagnostics.empty());
    CHECK(fixture.session->controller_replay_position() == 0);
    REQUIRE(fixture.presentation.last_candidate_operation);
    CHECK(fixture.session->dispatch(replay).disposition ==
          runtime::RuntimeInputDisposition::Unhandled);
    REQUIRE(fixture.session->settle_presentation_publication(
        *fixture.presentation.last_candidate_operation, false));
    CHECK(fixture.session->controller_replay_position() == 0);
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{123}});
    REQUIRE(fixture.session->dispatch(replay).diagnostics.empty());
    REQUIRE(fixture.presentation.last_candidate_operation);
    REQUIRE(fixture.session->settle_presentation_publication(
        *fixture.presentation.last_candidate_operation, true));
    CHECK(fixture.session->controller_replay_position() == 1);
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{321}});
    CHECK(fixture.session->dispatch(replay).disposition ==
          runtime::RuntimeInputDisposition::Failed);
    CHECK(fixture.session->recorded_controller_batches().size() == 1);
}

TEST_CASE("Stage Controller world mutations predict identities and defer audio until admission")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        for (auto& stage : document["stages"].array_range())
            for (auto& node : stage["nodes"].array_range())
                if (node["id"] == "camera")
                    node["controller"] = jsoncons::json::object(
                        {{"script",
                          jsoncons::json::object({{"kind", "script"}, {"id", "controller"}})}});
        for (auto& definition : document["definitions"]["interactables"].array_range())
            if (definition["id"] == "credits") {
                definition["stackable"] = true;
                definition["stackLimit"] = 100;
            }
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    REQUIRE(fixture.session->dispatch(core::BeginPlaybackInput{}).diagnostics.empty());
    const auto& camera = stage_node_named(*started.publication->stages, "camera");
    const auto count = make_id<core::PropertyIdTag>("count");
    auto& gateway = fixture.session->gateway();
    const auto before = gateway.global_property(count).value();
    const auto interactables_before = fixture.session->presentation_state().interactables().size();
    const auto characters_before = fixture.session->presentation_state().character_world().size();
    const auto audio_before = fixture.presentation.audio_operations.size();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    const auto invoke = [&](std::string source, bool ambient) {
        return controllers.invoke_controller_callback(
            environment.value(), {.source = std::move(source), .chunk_name = "controller-world"},
            issuer,
            ambient ? std::optional{core::ControllerCommandBatchInput{
                          camera.occurrence, camera.key, {}}}
                    : std::nullopt);
    };
    REQUIRE(invoke(R"(
        assert(not noveltea.interactables.create_quantity('credits', 4, {kind='unplaced'}))
        assert(not noveltea.instances.create('character', 'compiled', 'hero'))
        assert(not audio.play('audio-voice', 'voice'))
    )",
                   false));
    const auto buffered = invoke(R"(
        local before = Game.prop('count')
        assert(Game.set_prop('count', 123))
        local result = assert(noveltea.interactables.create_quantity('credits', 4, {kind='unplaced'}))
        assert(#result.created == 1)
        local id = result.created[1]
        assert(not noveltea.interactables.quantity(id))
        local split = assert(noveltea.interactables.split(id, 1))
        assert(#split.created == 1)
        assert(noveltea.interactables.merge(id, split.created[1]))
        assert(noveltea.interactables.consume(id, 2))
        local character = assert(noveltea.instances.create('character', 'compiled', 'hero'))
        assert(noveltea.characters.set_location(character, {kind='room', room='hall'}))
        assert(audio.play('audio-voice', 'voice'))
        assert(not audio.play_and_wait('audio-voice', 'voice'))
        assert(Game.prop('count') == before)
    )",
                                 true);
    if (!buffered)
        UNSCOPED_INFO(buffered.error().message);
    REQUIRE(buffered);
    REQUIRE(buffered.value().batch);
    const auto& batch = *buffered.value().batch;
    REQUIRE(batch.commands.size() == 8);
    const auto& create = std::get<core::ControllerWorldCommand>(
        std::get<core::ControllerStateCommand>(batch.commands[1]));
    const auto id = std::get<core::InteractableQuantityMutation>(create.expected).created.front();
    const auto& create_character = std::get<core::ControllerWorldCommand>(
        std::get<core::ControllerStateCommand>(batch.commands[5]));
    const auto character = std::get<core::CharacterId>(create_character.expected);
    CHECK_FALSE(gateway.interactable_quantity(id));
    CHECK_FALSE(gateway.character_location(character));
    CHECK(gateway.global_property(count).value() == before);
    CHECK(fixture.presentation.audio_operations.size() == audio_before);
    auto forged = batch;
    auto& forged_create = std::get<core::ControllerWorldCommand>(
        std::get<core::ControllerStateCommand>(forged.commands[1]));
    std::get<core::InteractableQuantityMutation>(forged_create.expected).quantity = 999;
    CHECK(fixture.session->dispatch(forged).disposition ==
          runtime::RuntimeInputDisposition::Failed);
    CHECK(gateway.global_property(count).value() == before);
    CHECK(fixture.session->presentation_state().interactables().size() == interactables_before);
    CHECK(fixture.session->presentation_state().character_world().size() == characters_before);
    CHECK(fixture.presentation.audio_operations.size() == audio_before);
    CHECK(fixture.session->recorded_controller_batches().empty());
    auto accepted = fixture.session->dispatch(batch);
    for (const auto& diagnostic : accepted.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(accepted.diagnostics.empty());
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    CHECK(gateway.interactable_quantity(id).value() == 2);
    CHECK(gateway.character_location(character).value() ==
          core::CharacterWorldLocation{
              core::compiled::RoomLocation{make_id<core::RoomIdTag>("hall")}});
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{123}});
    CHECK(fixture.presentation.audio_operations.size() == audio_before + 1);
    REQUIRE(fixture.session->recorded_controller_batches().size() == 1);
    CHECK(fixture.session->recorded_controller_batches().front().input == batch);
}

TEST_CASE("Stage Controller trailing navigation rolls back the entire callback on rejection")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        document["settings"]["roomNavigationTransition"] = jsoncons::json::object(
            {{"kind", "cut"}, {"durationMs", 0}, {"color", nullptr}, {"skippable", true}});
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller-before-enter"},
             {"source",
              jsoncons::json::object(
                  {{"kind", "inline-lua"},
                   {"source", "return {run=function() assert(Game.set_prop('ratio', 0.875)); "
                              "assert(not audio.play('audio-voice', 'voice')) end}"}})}}));
        for (auto& room : document["definitions"]["rooms"].array_range())
            if (room["id"] == "hall")
                room["scriptHooks"].push_back(jsoncons::json::object(
                    {{"hook", "before-enter"},
                     {"handler",
                      jsoncons::json::object(
                          {{"module", jsoncons::json::object(
                                          {{"kind", "script"}, {"id", "controller-before-enter"}})},
                           {"export", "run"}})}}));
        for (auto& stage : document["stages"].array_range())
            for (auto& node : stage["nodes"].array_range())
                if (node["id"] == "camera")
                    node["controller"] = jsoncons::json::object(
                        {{"script",
                          jsoncons::json::object({{"kind", "script"}, {"id", "controller"}})}});
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    REQUIRE(fixture.session->dispatch(core::BeginPlaybackInput{}).diagnostics.empty());
    const auto& camera = stage_node_named(*started.publication->stages, "camera");
    const auto count = make_id<core::PropertyIdTag>("count");
    const auto flag = make_id<core::PropertyIdTag>("flag");
    const auto ratio = make_id<core::PropertyIdTag>("ratio");
    const auto start = make_id<core::RoomIdTag>("start");
    const auto hall = make_id<core::RoomIdTag>("hall");
    auto& gateway = fixture.session->gateway();
    const auto count_before = gateway.global_property(count).value();
    const auto flag_before = gateway.global_property(flag).value();
    const auto ratio_before = gateway.global_property(ratio).value();
    const auto audio_before = fixture.presentation.audio_operations.size();
    const auto visits_before = fixture.session->presentation_state().room_visits(hall);
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    const auto invoke = [&](std::string source) {
        return controllers.invoke_controller_callback(
            environment.value(),
            {.source = std::move(source), .chunk_name = "controller-navigation"}, issuer,
            core::ControllerCommandBatchInput{camera.occurrence, camera.key, {}});
    };
    auto blocked = invoke(R"(
        assert(Game.set_prop('count', 99))
        assert(Game.set_prop('flag', false))
        assert(noveltea.navigation.via_exit('start', 'north-exit'))
        assert(not Game.set_prop('count', 100))
        assert(not noveltea.navigation.via_exit('start', 'north-exit'))
    )");
    if (!blocked)
        UNSCOPED_INFO(blocked.error().message);
    REQUIRE(blocked);
    REQUIRE(blocked.value().batch);
    REQUIRE(blocked.value().batch->commands.size() == 3);
    auto guard_rejected = fixture.session->dispatch(*blocked.value().batch);
    CHECK(guard_rejected.disposition == runtime::RuntimeInputDisposition::Failed);
    CHECK(fixture.session->recorded_controller_batches().empty());
    CHECK(diagnostics_have_code(guard_rejected.diagnostics,
                                "runtime.controller_navigation_rejected"));
    CHECK_FALSE(guard_rejected.publication);
    CHECK(gateway.global_property(count).value() == count_before);
    CHECK(gateway.global_property(flag).value() == flag_before);
    REQUIRE(std::holds_alternative<core::RoomMode>(fixture.session->presentation_state().mode()));
    CHECK(std::get<core::RoomMode>(fixture.session->presentation_state().mode()).room == start);
    auto transient = invoke("assert(Game.set_prop('count', 456)); "
                            "assert(noveltea.flow.start_transient_scene('opening')); "
                            "assert(not noveltea.navigation.via_exit('start', 'north-exit'))");
    if (!transient)
        UNSCOPED_INFO(transient.error().message);
    REQUIRE(transient);
    REQUIRE(transient.value().batch);
    fixture.presentation.defer_operation_publication = true;
    auto scene_candidate = fixture.session->dispatch(*transient.value().batch);
    for (const auto& diagnostic : scene_candidate.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(scene_candidate.diagnostics.empty());
    REQUIRE(fixture.presentation.last_candidate_operation);
    REQUIRE_FALSE(fixture.session->presentation_state().flow_stack().empty());
    const auto* scene =
        std::get_if<core::SceneFrame>(&fixture.session->presentation_state().flow_stack().back());
    REQUIRE(scene);
    CHECK(scene->position.stage_initialized);
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{456}});
    REQUIRE(fixture.session->settle_presentation_publication(
        *fixture.presentation.last_candidate_operation, false));
    CHECK(fixture.session->recorded_controller_batches().empty());
    CHECK(fixture.session->presentation_state().flow_stack().empty());
    CHECK(gateway.global_property(count).value() == count_before);
    CHECK(std::get<core::RoomMode>(fixture.session->presentation_state().mode()).room == start);
    fixture.presentation.defer_operation_publication = false;
    auto buffered = invoke(R"(
        local before = Game.prop('count')
        assert(Game.set_prop('count', 123))
        assert(Game.set_prop('flag', true))
        assert(noveltea.layouts.mount('room-fade-a', 'hud-assets',
            {owner='session', transition='fade', duration_ms=100}))
        assert(noveltea.layouts.mount('room-fade-b', 'hud-assets',
            {owner='session', transition='fade', duration_ms=200}))
        assert(noveltea.navigation.via_exit('start', 'north-exit'))
        assert(not noveltea.flow.start_transient_scene('opening'))
        assert(not noveltea.stages.unmount('overlay', {owner='session'}))
        assert(Game.prop('count') == before)
    )");
    if (!buffered)
        UNSCOPED_INFO(buffered.error().message);
    REQUIRE(buffered);
    REQUIRE(buffered.value().batch);
    REQUIRE(buffered.value().batch->commands.size() == 5);
    auto invalid = *buffered.value().batch;
    invalid.commands.emplace_back(core::ControllerPropertyCommand{
        std::nullopt, count, core::RuntimeValue{std::int64_t{555}}});
    auto rejected = fixture.session->dispatch(invalid);
    CHECK(rejected.disposition == runtime::RuntimeInputDisposition::Failed);
    CHECK(diagnostics_have_code(rejected.diagnostics, "runtime.controller_transition_not_last"));
    CHECK(gateway.global_property(count).value() == count_before);
    CHECK(gateway.global_property(flag).value() == flag_before);
    const auto layouts_before = fixture.session->presentation_state().mounted_layouts();
    const auto operations_before = fixture.presentation.presentation_operations.size();
    fixture.presentation.defer_operation_publication = true;
    auto pending = fixture.session->dispatch(*buffered.value().batch);
    for (const auto& diagnostic : pending.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(pending.diagnostics.empty());
    REQUIRE(fixture.presentation.last_candidate_operation);
    CHECK_FALSE(fixture.session->controller_snapshot_settled());
    CHECK(fixture.session->recorded_controller_batches().empty());
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{123}});
    CHECK(gateway.global_property(ratio).value() == core::RuntimeValue{0.875});
    REQUIRE(fixture.presentation.presentation_operations.size() == operations_before + 2);
    CHECK(fixture.presentation.audio_operations.size() == audio_before);
    REQUIRE(fixture.session->settle_presentation_publication(
        *fixture.presentation.last_candidate_operation, false));
    CHECK(fixture.session->recorded_controller_batches().empty());
    CHECK(fixture.session->controller_snapshot_settled());
    CHECK(gateway.global_property(count).value() == count_before);
    CHECK(gateway.global_property(flag).value() == flag_before);
    CHECK(gateway.global_property(ratio).value() == ratio_before);
    CHECK(fixture.session->presentation_state().mounted_layouts() == layouts_before);
    CHECK(fixture.session->presentation_state().room_visits(hall) == visits_before);
    CHECK(std::get<core::RoomMode>(fixture.session->presentation_state().mode()).room == start);
    fixture.presentation.defer_operation_publication = false;
    auto accepted = fixture.session->dispatch(*buffered.value().batch);
    REQUIRE(accepted.diagnostics.empty());
    REQUIRE(fixture.session->recorded_controller_batches().size() == 1);
    CHECK(fixture.session->recorded_controller_batches().front().input == *buffered.value().batch);
    // The fixture's After Leave hook runs only after admission and writes count = 3.
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{3}});
    CHECK(gateway.global_property(flag).value() == core::RuntimeValue{true});
    CHECK(gateway.global_property(ratio).value() == core::RuntimeValue{0.875});
    CHECK(fixture.presentation.audio_operations.size() == audio_before);
    CHECK(fixture.session->presentation_state().room_visits(hall) == visits_before + 1);
    CHECK(std::get<core::RoomMode>(fixture.session->presentation_state().mode()).room == hall);
}

TEST_CASE("Stage Controller signals validate their own Composition and roll back with navigation")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        document["compositions"] = noveltea::core::json_access::parse(R"json([{
            "id":"badge", "inputs":{"count":{"type":"integer","default":1}},
            "signals":{"selected":{"count":{"type":"integer"}}},
            "nodes":[{"id":"button","controller":{"script":{"kind":"script","id":"controller"}}}]
        }])json")
                                       .value();
        for (auto& stage : document["stages"].array_range())
            if (stage["id"] == "room:start:default") {
                stage["nodes"].push_back(jsoncons::json::object(
                    {{"id", "badge-a"},
                     {"composition",
                      jsoncons::json::object({{"kind", "composition"}, {"id", "badge"}})}}));
                stage["nodes"].push_back(jsoncons::json::object(
                    {{"id", "badge-b"},
                     {"composition",
                      jsoncons::json::object({{"kind", "composition"}, {"id", "badge"}})}}));
            }
        document["roomStageMounts"]["start"][0]["signalBindings"] =
            noveltea::core::json_access::parse(R"json([
            {"instance":{"compositionInstances":[],"terminal":["badge-a"]},
             "signalId":"selected","target":{"kind":"exit","id":"north-exit"}}
        ])json")
                .value();
        for (auto& scene : document["definitions"]["scenes"].array_range())
            if (scene["id"] == "opening") {
                scene["stage"] = jsoncons::json::object({{"kind", "inherited"}});
                scene["terminal"] =
                    jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
                scene["program"]["events"] = noveltea::core::json_access::parse(R"json([
                    {"id":"wait","timeline":{"trackId":"main","startMs":0,"durationMs":0},"completionDependencies":[],
                     "instruction":{"id":"wait","kind":"wait-composition-signal","owner":"active-room",
                     "target":{"kind":"instance","slotId":"default","address":{"compositionInstances":[],"terminal":["badge-a"]}},
                     "signalId":"selected","skippable":false}},
                    {"id":"after","timeline":{"trackId":"main","startMs":0,"durationMs":0},"completionDependencies":[],
                     "instruction":{"id":"after","kind":"wait-input","skippable":false}}
                ])json")
                                                 .value();
            }
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto& snapshot = *started.publication->stages;
    const core::MountedStageNode* a = nullptr;
    const core::MountedStageNode* b = nullptr;
    for (const auto& stage : snapshot.stages)
        for (const auto& node : stage.nodes)
            if (!node.key.address.composition_instances.empty()) {
                const auto& instance = node.key.address.composition_instances.back().back().text();
                if (instance == "badge-a")
                    a = &node;
                if (instance == "badge-b")
                    b = &node;
            }
    REQUIRE(a);
    REQUIRE(b);
    auto context = std::make_shared<StageControllerContext>(a->occurrence, &fixture.project);
    core::StageEvaluationSamples samples;
    auto& gateway = fixture.session->gateway();
    const auto count = make_id<core::PropertyIdTag>("count");
    const auto before = gateway.global_property(count).value();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    const auto invoke = [&](std::string source, bool ambient) {
        return controllers.invoke_controller_callback(
            environment.value(), {.source = std::move(source), .chunk_name = "controller-signal"},
            issuer,
            ambient ? std::optional{core::ControllerCommandBatchInput{a->occurrence, a->key, {}}}
                    : std::nullopt,
            context, &snapshot, &samples);
    };
    REQUIRE(invoke("assert(not __nt_controller_ctx:emit_signal('selected', {count=2}))", false));
    auto emitted = invoke(R"(
        local ctx = __nt_controller_ctx
        assert(not ctx:emit_signal('unknown', {}))
        assert(not ctx:emit_signal('selected', {}))
        assert(not ctx:emit_signal('selected', {count='2'}))
        assert(not ctx:emit_signal('selected', {count=2, extra=true}))
        assert(Game.set_prop('count', 123))
        assert(ctx:emit_signal('selected', {count=42}))
    )",
                          true);
    if (!emitted)
        UNSCOPED_INFO(emitted.error().message);
    REQUIRE(emitted);
    REQUIRE(emitted.value().batch);
    REQUIRE(emitted.value().batch->commands.size() == 2);
    const auto& signal =
        std::get<core::MountedCompositionSignal>(emitted.value().batch->commands.back());
    CHECK(signal.payload.at("count") == core::CompositionValue{std::int64_t{42}});
    CHECK(gateway.global_property(count).value() == before);
    auto forged = *emitted.value().batch;
    auto sibling = core::resolve_mounted_composition_signal(
        snapshot, b->key,
        core::CompositionSignalEmission{"selected",
                                        {{"count", core::CompositionValue{std::int64_t{42}}}}},
        false);
    REQUIRE(sibling);
    forged.commands.back() = *sibling;
    auto rejected = fixture.session->dispatch(forged);
    CHECK(rejected.disposition == runtime::RuntimeInputDisposition::Failed);
    CHECK(diagnostics_have_code(rejected.diagnostics, "composition.controller_signal_owner"));
    CHECK(gateway.global_property(count).value() == before);
    auto invalid = *emitted.value().batch;
    invalid.commands.emplace_back(core::ControllerTransformCommand{
        core::StageOccurrenceId::from_number(a->occurrence.number() + 10000), a->key, {}});
    CHECK(fixture.session->dispatch(invalid).disposition ==
          runtime::RuntimeInputDisposition::Failed);
    CHECK(gateway.global_property(count).value() == before);
    SECTION("Scene semantic wait takes precedence over a Room exit binding")
    {
        const auto enter_scene =
            invoke("assert(noveltea.flow.start_transient_scene('opening'))", true);
        REQUIRE(enter_scene);
        REQUIRE(enter_scene.value().batch);
        const auto entered = fixture.session->dispatch(*enter_scene.value().batch);
        for (const auto& diagnostic : entered.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(entered.diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
        const auto waiting = [&] {
            return std::get<core::SceneFrame>(
                       fixture.session->presentation_state().flow_stack().back())
                .position.next_step;
        };
        CHECK(waiting() == core::SceneStepId::create("wait").value());
        CHECK(fixture.session->dispatch(invalid).disposition ==
              runtime::RuntimeInputDisposition::Failed);
        CHECK(waiting() == core::SceneStepId::create("wait").value());
        CHECK(gateway.global_property(count).value() == before);
        REQUIRE(fixture.session->dispatch(*emitted.value().batch).diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
        CHECK(waiting() == core::SceneStepId::create("after").value());
        CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{123}});
        CHECK(fixture.session->presentation_state().room_visit()->room ==
              make_id<core::RoomIdTag>("start"));
    }
    SECTION("Room exit binding uses the pre-batch rollback boundary")
    {
        fixture.presentation.defer_operation_publication = true;
        const auto pending = fixture.session->dispatch(*emitted.value().batch);
        for (const auto& diagnostic : pending.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(pending.diagnostics.empty());
        REQUIRE(fixture.presentation.last_candidate_operation);
        CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{123}});
        REQUIRE(fixture.session->settle_presentation_publication(
            *fixture.presentation.last_candidate_operation, false));
        CHECK(gateway.global_property(count).value() == before);
        CHECK(std::get<core::RoomMode>(fixture.session->presentation_state().mode()).room ==
              make_id<core::RoomIdTag>("start"));
        fixture.presentation.defer_operation_publication = false;
        REQUIRE(fixture.session->dispatch(*emitted.value().batch).diagnostics.empty());
        CHECK(std::get<core::RoomMode>(fixture.session->presentation_state().mode()).room ==
              make_id<core::RoomIdTag>("hall"));
        CHECK(fixture.session->dispatch(*emitted.value().batch).disposition ==
              runtime::RuntimeInputDisposition::Failed);
    }
}

TEST_CASE("Stage Controller Room Feature signal and Layout fade admission are transactional")
{
    Fixture fixture("interaction-program.json", {}, [](jsoncons::json& document) {
        for (auto& interaction : document["definitions"]["interactions"].array_range())
            for (auto& rule : interaction["rules"].array_range())
                if (rule.contains("offer") && !rule["offer"].is_null())
                    rule["offer"]["primary"] = false;
        document["compositions"] = noveltea::core::json_access::parse(R"json([{
            "id":"badge","inputs":{},"signals":{"selected":{}},
            "nodes":[{"id":"button","controller":{"script":{"kind":"script","id":"controller"}}}]
        }])json")
                                       .value();
        for (auto& stage : document["stages"].array_range())
            if (stage["id"] == "room:start:default")
                stage["nodes"].push_back(jsoncons::json::object(
                    {{"id", "badge"},
                     {"composition",
                      jsoncons::json::object({{"kind", "composition"}, {"id", "badge"}})}}));
        document["roomStageMounts"]["start"][0]["signalBindings"] =
            noveltea::core::json_access::parse(R"json([
            {"instance":{"compositionInstances":[],"terminal":["badge"]},
             "signalId":"selected","target":{"kind":"feature","id":"door"}}
        ])json")
                .value();
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto& snapshot = *started.publication->stages;
    const auto& node = stage_node_named(snapshot, "button");
    auto context = std::make_shared<StageControllerContext>(node.occurrence, &fixture.project);
    core::StageEvaluationSamples samples;
    auto& gateway = fixture.session->gateway();
    const auto count = make_id<core::PropertyIdTag>("count");
    const auto before = gateway.global_property(count).value();
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    REQUIRE(fixture.session->dispatch(core::BeginPlaybackInput{}).accepted());
    const auto invoke = [&](std::string source) {
        return controllers.invoke_controller_callback(
            environment.value(), {.source = std::move(source), .chunk_name = "controller-feature"},
            issuer, core::ControllerCommandBatchInput{node.occurrence, node.key, {}}, context,
            &snapshot, &samples);
    };
    SECTION("Feature activation rolls back its selection and writes")
    {
        auto emitted = invoke("assert(Game.set_prop('count', 456)); "
                              "assert(__nt_controller_ctx:emit_signal('selected', {}))");
        if (!emitted)
            UNSCOPED_INFO(emitted.error().message);
        REQUIRE(emitted);
        REQUIRE(emitted.value().batch);
        fixture.presentation.defer_operation_publication = true;
        auto pending = fixture.session->dispatch(*emitted.value().batch);
        for (const auto& diagnostic : pending.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(pending.diagnostics.empty());
        REQUIRE(fixture.presentation.last_candidate_operation);
        REQUIRE(fixture.session->settle_presentation_publication(
            *fixture.presentation.last_candidate_operation, false));
        CHECK(gateway.global_property(count).value() == before);
        CHECK(fixture.session->recorded_controller_batches().empty());
        fixture.presentation.defer_operation_publication = false;
        auto accepted = dispatch_settled(*fixture.session, *emitted.value().batch);
        REQUIRE(accepted.diagnostics.empty());
        REQUIRE(accepted.publication);
        CHECK(accepted.publication->gameplay_ui.verb_menu_open);
        CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{456}});
        CHECK(fixture.session->recorded_controller_batches().size() == 1);
    }
    SECTION("Multiple Layout fades share one admission")
    {
        const auto layouts = fixture.session->presentation_state().mounted_layouts();
        auto emitted = invoke(R"(
            assert(Game.set_prop('count', 456))
            assert(noveltea.layouts.mount('fade', 'hud-assets',
                {owner='session', transition='fade', duration_ms=100}))
            assert(noveltea.layouts.mount('second-fade', 'hud-assets',
                {owner='session', transition='fade', duration_ms=200}))
        )");
        if (!emitted)
            UNSCOPED_INFO(emitted.error().message);
        REQUIRE(emitted);
        REQUIRE(emitted.value().batch);
        REQUIRE(emitted.value().batch->commands.size() == 3);
        const auto operations_before = fixture.presentation.presentation_operations.size();
        fixture.presentation.defer_operation_publication = true;
        auto pending = fixture.session->dispatch(*emitted.value().batch);
        for (const auto& diagnostic : pending.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(pending.diagnostics.empty());
        REQUIRE(fixture.presentation.last_candidate_operation);
        REQUIRE(fixture.presentation.presentation_operations.size() == operations_before + 2);
        const auto& first = fixture.presentation.presentation_operations[operations_before]
                                .get<core::LayoutFinitePresentationOperation>();
        const auto& second = fixture.presentation.presentation_operations[operations_before + 1]
                                 .get<core::LayoutFinitePresentationOperation>();
        CHECK(first.common.id == *fixture.presentation.last_candidate_operation);
        CHECK(first.common.id != second.common.id);
        CHECK(first.common.revisions == second.common.revisions);
        CHECK(first.common.duration == std::chrono::milliseconds{100});
        CHECK(second.common.duration == std::chrono::milliseconds{200});
        REQUIRE(fixture.session->settle_presentation_publication(
            *fixture.presentation.last_candidate_operation, false));
        CHECK(gateway.global_property(count).value() == before);
        CHECK(fixture.session->presentation_state().mounted_layouts() == layouts);
        CHECK(fixture.session->recorded_controller_batches().empty());
    }
    SECTION("Command Builder capture rolls back with the Layout candidate")
    {
        auto begun = dispatch_settled(*fixture.session, core::BeginCommandBuilderInput{{}});
        REQUIRE(begun.diagnostics.empty());
        REQUIRE(begun.publication);
        REQUIRE(begun.publication->gameplay_ui.command_builder.active);
        auto emitted = invoke(R"(
            assert(Game.set_prop('count', 456))
            assert(noveltea.layouts.mount('fade', 'hud-assets',
                {owner='session', transition='fade', duration_ms=100}))
            assert(__nt_controller_ctx:emit_signal('selected', {}))
        )");
        if (!emitted)
            UNSCOPED_INFO(emitted.error().message);
        REQUIRE(emitted);
        REQUIRE(emitted.value().batch);
        fixture.presentation.defer_operation_publication = true;
        auto pending = fixture.session->dispatch(*emitted.value().batch);
        for (const auto& diagnostic : pending.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(pending.diagnostics.empty());
        REQUIRE(fixture.presentation.last_candidate_operation);
        REQUIRE(fixture.session->settle_presentation_publication(
            *fixture.presentation.last_candidate_operation, false));
        CHECK(gateway.global_property(count).value() == before);
        CHECK(fixture.session->recorded_controller_batches().empty());
        fixture.presentation.defer_operation_publication = false;
        auto accepted = dispatch_settled(*fixture.session, *emitted.value().batch);
        REQUIRE(accepted.diagnostics.empty());
        REQUIRE(accepted.publication);
        const auto& builder = accepted.publication->gameplay_ui.command_builder;
        CHECK(builder.active);
        CHECK(builder.capture_revision == 1);
        REQUIRE(builder.captured_subject);
        CHECK_FALSE(accepted.publication->gameplay_ui.verb_menu_open);
        CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{456}});
        CHECK(fixture.session->recorded_controller_batches().size() == 1);
    }
}

TEST_CASE("Stage Controller cursor images require an occurrence allowlist and live callback")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        for (auto& stage : document["stages"].array_range())
            for (auto& node : stage["nodes"].array_range())
                if (node["id"] == "camera")
                    node["controller"] = jsoncons::json::object(
                        {{"script",
                          jsoncons::json::object({{"kind", "script"}, {"id", "controller"}})},
                         {"dependencies",
                          jsoncons::json::object(
                              {{"assets", jsoncons::json::array({jsoncons::json::object(
                                              {{"kind", "asset"}, {"id", "image-main"}})})}})}});
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
        for (const auto& asset : document["resources"]["assets"].array_range())
            if (asset["id"] == "image-main") {
                auto other = asset;
                other["id"] = "other-image";
                other["path"] = "other-image.png";
                document["resources"]["assets"].push_back(std::move(other));
                break;
            }
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto& snapshot = *started.publication->stages;
    const auto& camera = stage_node_named(snapshot, "camera");
    auto context = std::make_shared<StageControllerContext>(camera.occurrence, &fixture.project);
    core::StageEvaluationSamples samples;
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    auto invoked =
        controllers.invoke_controller_callback(environment.value(),
                                               {.source = R"(
        local ctx = __nt_controller_ctx
        assert(ctx.cursor.set('crosshair'))
        assert(not ctx.cursor.set('missing'))
        assert(not ctx.cursor.set_image('other-image'))
        assert(not ctx.cursor.set_image('image-main', {hotspot_x=1920,hotspot_y=0}))
        assert(not ctx.cursor.set_image('image-main', {hotspot_x=1}))
        assert(not ctx.cursor.set_image('image-main', {hotspot_x=0.5,hotspot_y=0}))
        assert(ctx.cursor.set_image('image-main', {hotspot_x=3,hotspot_y=4}))
        saved_cursor = ctx.cursor
    )",
                                                .chunk_name = "controller-cursor"},
                                               issuer, std::nullopt, context, &snapshot, &samples);
    if (!invoked)
        UNSCOPED_INFO(invoked.error().message);
    REQUIRE(invoked);
    REQUIRE_FALSE(invoked.value().batch);
    REQUIRE(context->cursor());
    CHECK(*context->cursor() == core::StageControllerCursor{core::StageControllerCursorImage{
                                    core::AssetId::create("image-main").value(), 3, 4}});
    CHECK_FALSE(context->clear_cursor());
    CHECK_FALSE(context->set_cursor("wait"));
    context->retire();
    CHECK_FALSE(context->cursor());
}

TEST_CASE("Stage Controller Material samples validate declared types and remain disposable")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        auto& interfaces = document["resources"]["materialInterfaces"];
        const auto material = std::ranges::find_if(
            interfaces.array_range().begin(), interfaces.array_range().end(),
            [](const auto& value) { return value["id"] == "sprite-material"; });
        REQUIRE(material != interfaces.array_range().end());
        (*material)["parameters"].push_back(jsoncons::json::object(
            {{"name", "u_runtime"}, {"type", "float"}, {"rendererBinding", nullptr}}));
        (*material)["parameters"].push_back(jsoncons::json::object(
            {{"name", "u_index"}, {"type", "int"}, {"rendererBinding", nullptr}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    auto snapshot = *started.publication->stages;
    auto& node = snapshot.stages.front().nodes.front();
    core::compiled::MaterialApplication application{
        core::MaterialId::create("sprite-material").value(),
        {{"u_runtime", core::compiled::MaterialParameterType::Float,
          core::compiled::MaterialApplicationLiteralSource{0.25}}},
        {}};
    node.attachments.clear();
    node.flatten_material.reset();
    node.attachments.emplace_back(
        core::Visual{.source = std::nullopt, .material = application, .color = std::nullopt});
    auto context = std::make_shared<StageControllerContext>(node.occurrence, &fixture.project);
    core::StageEvaluationSamples samples;
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    core::StageMotionNodeSamples motion;
    motion.opacity.emplace(node.occurrence,
                           core::StageMotionNodeSamples::OpacitySample{.replace = 0.5});
    motion.material_parameters[node.occurrence].push_back(
        {core::MotionBlend::Additive, "u_runtime", core::MotionValue{0.125}});
    motion.evaluated_material_parameters[node.occurrence].emplace("u_runtime", 0.625);
    context->set_motion_sample(&motion);
    auto invoked =
        controllers.invoke_controller_callback(environment.value(),
                                               {.source = R"(
            local node = assert(__nt_controller_ctx:root())
            assert(node:material_parameter('u_runtime') == 0.625)
            assert(node:opacity() == 0.5)
            assert(node:set_opacity(0.8))
            assert(math.abs(node:opacity() - 0.8) < 1e-6)
            assert(not node:set_rotation({x=0,y=0,z=0,w='invalid'}))
            assert(node:set_material_parameter('u_runtime', 0.75))
            assert(node:material_parameter('u_runtime') == 0.75)
            assert(not node:set_material_parameter('u_runtime', true))
            assert(not node:set_material_parameter('u_runtime', '1'))
            assert(not node:set_material_parameter('missing', 1))
            assert(node:set_material_parameter('u_index', 16777216))
            assert(not node:set_material_parameter('u_index', 16777217))
            assert(not node:set_material_parameter('u_index', 1.5))
        )",
                                                .chunk_name = "controller-material-test"},
                                               issuer, std::nullopt, context, &snapshot, &samples);
    if (!invoked)
        UNSCOPED_INFO(invoked.error().message);
    REQUIRE(invoked);
    CHECK_FALSE(invoked.value().batch);
    const auto& values = context->samples().at(node.occurrence).material_parameters;
    CHECK(values.at("u_runtime") == core::compiled::MaterialParameterValue{0.75});
    CHECK(values.at("u_index") == core::compiled::MaterialParameterValue{std::int64_t{16777216}});
    CHECK_FALSE(context->material_parameter(node.occurrence, "u_runtime"));
    context->retire();
    CHECK(context->samples().empty());
}

TEST_CASE("Stage Controller Light patches are sparse and disposable", "[lighting]")
{
    Fixture fixture("comprehensive.json");
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    auto snapshot = *started.publication->stages;
    auto& node = snapshot.stages.front().nodes.front();
    node.attachments.clear();
    node.attachments.emplace_back(core::Light{.kind = core::LightKind::Spot});
    auto context = std::make_shared<StageControllerContext>(node.occurrence, &fixture.project);
    core::StageEvaluationSamples samples;
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    auto invoked =
        controllers.invoke_controller_callback(environment.value(),
                                               {.source = R"(
            local node = assert(__nt_controller_ctx:root())
            assert(node:set_light({intensity=2, range=8, color='#ff0000'}))
            assert(node:set_light({enabled=false, intensity=-2}))
            assert(not node:set_light({groundColor='#ffffff'}))
            assert(not node:set_light({range='5'}))
            assert(not node:set_light({castShadows=true}))
            assert(not node:commit_light({intensity=4}))
        )",
                                                .chunk_name = "controller-light-test"},
                                               issuer, std::nullopt, context, &snapshot, &samples);
    if (!invoked)
        UNSCOPED_INFO(invoked.error().message);
    REQUIRE(invoked);
    CHECK_FALSE(invoked.value().batch);
    const auto& light = context->samples().at(node.occurrence).light;
    CHECK(light.intensity == -2.f);
    CHECK(light.range == 8.f);
    CHECK(light.enabled == false);
    CHECK(light.color == Color{1, 0, 0});
    context->clear_light_samples();
    CHECK(context->samples().empty());
    context->retire();
    CHECK(context->samples().empty());
}

} // namespace noveltea::script::test
