#include "host/stage_controller_clock.hpp"
#include "noveltea/script/stage_controller_context.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

namespace noveltea::host {
namespace {

using namespace std::chrono_literals;
using core::LayoutClockDomain;

TEST_CASE("Controller Model channel arbitration follows owner merge order", "[model-controller]")
{
    const auto occurrence = core::StageOccurrenceId::from_number(1);
    script::ControllerSamples parent, child, merged;
    parent[occurrence].model_nodes[0].position = Vec3{1, 0, 0};
    parent[occurrence].model_nodes[0].scale = Vec3{2, 2, 2};
    child[occurrence].model_clip_nodes[0].position = Vec3{3, 0, 0};
    parent[occurrence].model_clip_morphs = {{{0, 0}, .5f}, {{1, 0}, .5f}};
    child[occurrence].model_clip_morphs = {{{1, 0}, -.25f}};
    parent[occurrence].model_node_visibility = {{0, false}, {1, false}};
    child[occurrence].model_node_visibility = {{1, true}};
    script::merge_controller_samples(merged, parent);
    script::merge_controller_samples(merged, child);
    CHECK(merged.at(occurrence).model_nodes.at(0).position == Vec3{3, 0, 0});
    CHECK(merged.at(occurrence).model_nodes.at(0).scale == Vec3{2, 2, 2});
    CHECK(merged.at(occurrence).model_clip_morphs ==
          core::ModelMorphPose{{{0, 0}, .5f}, {{1, 0}, -.25f}});
    CHECK_FALSE(merged.at(occurrence).model_node_visibility.at(0));
    CHECK(merged.at(occurrence).model_node_visibility.at(1));
    child[occurrence].model_nodes[0].position = Vec3{4, 0, 0};
    merged.clear();
    script::merge_controller_samples(merged, parent);
    script::merge_controller_samples(merged, child);
    CHECK(merged.at(occurrence).model_nodes.at(0).position == Vec3{4, 0, 0});
    CHECK(child.at(occurrence).model_clip_nodes.at(0).position == Vec3{3, 0, 0});
}

TEST_CASE("Controller Light samples merge sparsely in owner order", "[lighting]")
{
    const auto occurrence = core::StageOccurrenceId::from_number(1);
    script::ControllerSamples parent, child, merged;
    parent[occurrence].light.intensity = 3.f;
    parent[occurrence].light.range = 7.f;
    child[occurrence].light.enabled = false;
    child[occurrence].light.intensity = 0.f;
    script::merge_controller_samples(merged, parent);
    script::merge_controller_samples(merged, child);
    CHECK(merged.at(occurrence).light.intensity == 0.f);
    CHECK(merged.at(occurrence).light.range == 7.f);
    CHECK(merged.at(occurrence).light.enabled == false);
    CHECK_FALSE(parent.at(occurrence).light.enabled);
}

TEST_CASE("Controller Stage Parameter samples merge sparsely with innermost controller winning",
          "[stage-parameter][stage-controller]")
{
    const auto occurrence = core::StageOccurrenceId::from_number(1);
    script::ControllerSamples outer, inner, merged;
    outer[occurrence].stage_parameters["compositing.blurRadius"] = 8.0;
    outer[occurrence].stage_parameters["compositing.mask.cutoff"] = 0.25;
    inner[occurrence].stage_parameters["compositing.blurRadius"] = 16.0;
    inner[occurrence].stage_parameters["deformation.weightedTransform.r.translation"] =
        std::array<double, 2>{4.0, -2.0};
    script::merge_controller_samples(merged, outer);
    script::merge_controller_samples(merged, inner);
    CHECK(std::get<double>(merged.at(occurrence).stage_parameters.at("compositing.blurRadius")) ==
          16.0);
    CHECK(std::get<double>(merged.at(occurrence).stage_parameters.at("compositing.mask.cutoff")) ==
          0.25);
    CHECK(std::get<std::array<double, 2>>(
              merged.at(occurrence)
                  .stage_parameters.at("deformation.weightedTransform.r.translation")) ==
          std::array<double, 2>{4.0, -2.0});
}

TEST_CASE("StageControllerContext enforces parameter domains, privacy, transients, activity "
          "authority, and atomic rejection on unisolated clips",
          "[stage-parameter][stage-controller]")
{
    const auto make_id = [](const char* text) { return core::StageNodeId::create(text).value(); };
    core::SpatialDefinitions defs;
    auto camera = core::StageNode{.id = make_id("cam")};
    camera.attachments.emplace_back(core::Camera{core::Canvas2D{{200, 200}, 1}});

    auto ctrl_root = core::StageNode{.id = make_id("ctrl")};
    ctrl_root.attachments.emplace_back(
        core::StageControllerAttachment{core::ScriptId::create("ctrl").value()});

    auto target = core::StageNode{.id = make_id("target")};
    target.flatten = true;
    target.flatten_bounds = Rect{0, 0, 100, 100};
    target.grid_mesh = core::GridMesh{2, 2};
    target.attachments.emplace_back(core::Compositing{
        .mask = core::VisualMask{.source = core::AssetId::create("mask").value(), .cutoff = 0.4f},
        .emission = core::Emission{.strength = 0}});
    core::WeightedTransformDeformation weighted;
    weighted.slots[0] = core::WeightedTransformSlot{.rotation = 10.0f};
    target.attachments.emplace_back(core::Deformation{
        .behavior = weighted,
        .influence = core::DeformationInfluence{core::AssetId::create("weights").value()}});
    target.reactive_drivers.push_back({core::ReactiveProperty::Position,
                                       {},
                                       core::LayoutClockDomain::Gameplay,
                                       core::ReactiveSpring{100, 1, 10}});
    target.attachments.emplace_back(core::ParticleEmitter{
        .process_material = {.material = core::MaterialId::create("move").value()},
        .draw_material = {.material = core::MaterialId::create("spark").value()},
        .max_particles = 16});
    ctrl_root.children.push_back(target);

    auto clip_only = core::StageNode{.id = make_id("clip-only")};
    clip_only.attachments.emplace_back(core::Visual{
        .source = std::nullopt, .color = Color{1, 1, 1, 1}, .bounds = Rect{0, 0, 50, 50}});
    clip_only.attachments.emplace_back(core::Compositing{
        .clip = Rect{0, 0, 50, 50},
        .mask = core::VisualMask{.source = core::AssetId::create("mask").value(), .cutoff = 0.3f}});
    ctrl_root.children.push_back(clip_only);

    auto priv_inner = core::StageNode{.id = make_id("inner")};
    priv_inner.flatten = true;
    priv_inner.flatten_bounds = Rect{0, 0, 40, 40};
    priv_inner.attachments.emplace_back(core::Compositing{.emission = core::Emission{}});
    core::Composition comp{.id = core::CompositionId::create("priv").value(),
                           .nodes = {priv_inner}};
    comp.nodes.front().reactive_drivers = target.reactive_drivers;
    defs.compositions.emplace(comp.id, comp);

    auto comp_mount = core::StageNode{.id = make_id("comp-mount")};
    comp_mount.composition = comp.id;
    ctrl_root.children.push_back(comp_mount);

    auto outside = core::StageNode{.id = make_id("outside")};
    outside.flatten = true;
    outside.flatten_bounds = Rect{0, 0, 40, 40};

    const auto stage_id = core::StageId::create("stage").value();
    defs.stages.emplace(stage_id, core::Stage{stage_id,
                                              core::StageSpace::Canvas2D,
                                              {camera, ctrl_root, outside},
                                              {{{{}, {make_id("cam")}}, core::ViewportOutput{}}}});
    core::StageMount mount{
        {core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)},
         core::StageMountSlotId::create("main").value()},
        stage_id,
        std::nullopt};
    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(defs, {mount}));
    auto snapshot = occurrences.snapshot();
    const auto& nodes = snapshot.stages.front().nodes;
    const auto find_node = [&](const char* name) {
        const auto it = std::ranges::find_if(nodes, [&](const auto& n) {
            return !n.key.address.terminal.empty() && n.key.address.terminal.back().text() == name;
        });
        REQUIRE(it != nodes.end());
        return it->occurrence;
    };
    const auto owner_occ = find_node("ctrl");
    const auto target_occ = find_node("target");
    const auto clip_occ = find_node("clip-only");
    const auto priv_occ = find_node("inner");
    const auto outside_occ = find_node("outside");
    const auto stale_occ = core::StageOccurrenceId::from_number(999999);

    core::StageEvaluationSamples eval_samples;
    auto batch = std::make_shared<runtime::ControllerCommandBatch>(
        core::ControllerCommandBatchInput{owner_occ, nodes[1].key, {}});
    script::StageControllerContext ctx(owner_occ);
    ctx.begin(snapshot, eval_samples, batch);

    const core::ReactiveSpringKick kick{core::ReactiveProperty::Position, {}, Vec3{1, 0, 0}};
    CHECK(ctx.queue_stage_impulse(target_occ, kick));
    CHECK_FALSE(ctx.queue_stage_impulse(priv_occ, kick));
    CHECK_FALSE(ctx.queue_stage_impulse(stale_occ, kick));
    std::vector<core::StageOccurrenceId> kicked;
    ctx.flush_stage_impulses([&](auto node, const auto& impulse) {
        kicked.push_back(node);
        CHECK(std::get<core::ReactiveSpringKick>(impulse) == kick);
    });
    CHECK(kicked == std::vector{target_occ});

    CHECK(ctx.queue_particle_burst(target_occ, 5));
    CHECK_FALSE(ctx.queue_particle_burst(target_occ, 0));
    CHECK_FALSE(ctx.queue_particle_burst(target_occ, 17));
    CHECK_FALSE(ctx.queue_particle_burst(clip_occ, 1));
    CHECK_FALSE(ctx.queue_particle_burst(priv_occ, 1));
    CHECK_FALSE(ctx.queue_particle_burst(stale_occ, 1));
    std::vector<std::pair<core::StageOccurrenceId, std::uint32_t>> bursts;
    ctx.flush_particle_bursts(
        [&](auto node, std::uint32_t count) { bursts.emplace_back(node, count); });
    CHECK(bursts == std::vector{std::pair{target_occ, std::uint32_t{5}}});

    // Valid read/write on owned node across mask, blur, and active weighted slot 'r'.
    CHECK(std::get<double>(*ctx.stage_parameter(target_occ, "compositing.mask.cutoff")) ==
          Catch::Approx(0.4));
    CHECK(
        ctx.set_stage_parameters(target_occ, {{"compositing.blurRadius", 12.0},
                                              {"compositing.mask.cutoff", 0.75},
                                              {"deformation.weightedTransform.r.rotation", 45.0}}));
    CHECK(std::get<double>(*ctx.stage_parameter(target_occ, "compositing.blurRadius")) ==
          Catch::Approx(12.0));
    CHECK(std::get<double>(*ctx.stage_parameter(target_occ, "compositing.mask.cutoff")) ==
          Catch::Approx(0.75));
    CHECK(std::get<double>(*ctx.stage_parameter(
              target_occ, "deformation.weightedTransform.r.rotation")) == Catch::Approx(45.0));

    // Inactive weighted slot 'g' is rejected; stale handle, outside node, and private Composition
    // interior are all rejected.
    CHECK_FALSE(
        ctx.set_stage_parameters(target_occ, {{"deformation.weightedTransform.g.rotation", 10.0}}));
    CHECK_FALSE(ctx.set_stage_parameters(stale_occ, {{"compositing.blurRadius", 4.0}}));
    CHECK_FALSE(ctx.set_stage_parameters(outside_occ, {{"compositing.blurRadius", 4.0}}));
    CHECK_FALSE(ctx.set_stage_parameters(priv_occ, {{"compositing.blurRadius", 4.0}}));
    CHECK_FALSE(ctx.stage_parameter(priv_occ, "compositing.blurRadius").has_value());

    // Emission needs its own block on an owned node, with a full in-range color.
    constexpr auto tint = "compositing.emission.tint";
    constexpr auto strength = "compositing.emission.strength";
    const core::StageRgb amber{1, .5, 0};
    CHECK(ctx.set_stage_parameters(target_occ, {{strength, 5.0}, {tint, amber}}));
    CHECK(std::get<core::StageRgb>(*ctx.stage_parameter(target_occ, tint)) == amber);
    CHECK_FALSE(ctx.set_stage_parameters(target_occ, {{strength, 9.0}, {tint, 1.0}}));
    CHECK_FALSE(
        ctx.set_stage_parameters(target_occ, {{strength, 9.0}, {tint, core::StageRgb{2, 0, 0}}}));
    CHECK(std::get<double>(*ctx.stage_parameter(target_occ, strength)) == 5.0);
    CHECK_FALSE(ctx.set_stage_parameters(clip_occ, {{strength, 1.0}}));
    CHECK_FALSE(ctx.set_stage_parameters(priv_occ, {{tint, amber}}));
    CHECK_FALSE(ctx.commit_stage_parameters(priv_occ, {{tint, amber}}));
    CHECK_FALSE(ctx.set_stage_parameters(stale_occ, {{tint, amber}}));

    // Atomic rejection on unisolated clip: blurRadius fails and mask.cutoff is NOT committed.
    CHECK_FALSE(ctx.set_stage_parameters(
        clip_occ, {{"compositing.mask.cutoff", 0.9}, {"compositing.blurRadius", 4.0}}));
    CHECK(std::get<double>(*ctx.stage_parameter(clip_occ, "compositing.mask.cutoff")) ==
          Catch::Approx(0.3));

    // Permitted durable commit in Ambient batch, and empty patch clears overrides.
    CHECK(ctx.commit_stage_parameters(target_occ, {{"compositing.mask.cutoff", 0.6}}));
    CHECK(ctx.commit_stage_parameters(target_occ, {}));
    CHECK_FALSE(ctx.commit_stage_parameters(priv_occ, {{"compositing.blurRadius", 2.0}}));
    ctx.end();

    // Preview / Activity authority rejects durable commits while still permitting disposable
    // writes.
    auto preview_batch = std::make_shared<runtime::ControllerCommandBatch>(
        core::ControllerCommandBatchInput{owner_occ, nodes[1].key, {}});
    script::StageControllerContext activity_ctx(owner_occ);
    activity_ctx.set_preview_activity_inputs({});
    activity_ctx.begin(snapshot, eval_samples, preview_batch);
    CHECK(activity_ctx.set_stage_parameters(target_occ, {{"compositing.blurRadius", 6.0}}));
    CHECK_FALSE(
        activity_ctx.commit_stage_parameters(target_occ, {{"compositing.blurRadius", 6.0}}));
    activity_ctx.end();
}

TEST_CASE("Stage Controller clock clamps variable updates and bounds fixed-step catch-up")
{
    StageControllerClock controller;
    core::RuntimeClock clock;
    const auto frame = [&](double seconds, bool paused = false, bool suspended = false) {
        auto update = clock.advance(seconds, paused, suspended);
        REQUIRE(update);
        return update.value();
    };
    auto first = controller.advance(frame(0.025), LayoutClockDomain::Gameplay, 10);
    CHECK(first.frame_delta == 25ms);
    CHECK(first.fixed_delta == 10ms);
    CHECK(first.fixed_steps == 2);
    auto second = controller.advance(frame(0.005), LayoutClockDomain::Gameplay, 10);
    CHECK(second.fixed_steps == 1);
    auto overload = controller.advance(frame(0.087), LayoutClockDomain::Gameplay, 10);
    CHECK(overload.frame_delta == 50ms);
    CHECK(overload.fixed_steps == 8);
    CHECK(overload.overloaded);
    // The 7 ms remainder from the overloaded frame must not survive.
    CHECK(controller.advance(frame(0.003), LayoutClockDomain::Gameplay, 10).fixed_steps == 0);
    CHECK(controller.advance(frame(0.007), LayoutClockDomain::Gameplay, 10).fixed_steps == 1);

    StageControllerClock gameplay;
    StageControllerClock unscaled;
    const auto paused = frame(0.030, true);
    auto paused_gameplay = gameplay.advance(paused, LayoutClockDomain::Gameplay, 10);
    auto paused_unscaled = unscaled.advance(paused, LayoutClockDomain::UnscaledPresentation, 10);
    CHECK(paused_gameplay.frame_delta == 0ms);
    CHECK(paused_gameplay.fixed_steps == 0);
    CHECK(paused_unscaled.frame_delta == 30ms);
    CHECK(paused_unscaled.fixed_steps == 3);
    const auto resumed = frame(0.020);
    CHECK(gameplay.advance(resumed, LayoutClockDomain::Gameplay, 10).fixed_steps == 2);
    CHECK(unscaled.advance(resumed, LayoutClockDomain::UnscaledPresentation, 10).fixed_steps == 2);
    const auto suspended = frame(0.200, false, true);
    CHECK(unscaled.advance(suspended, LayoutClockDomain::UnscaledPresentation, 10).frame_delta ==
          0ms);
    CHECK(gameplay.advance(frame(0.250), LayoutClockDomain::Gameplay, 250).fixed_steps == 1);
    CHECK(gameplay.advance(frame(0.250), LayoutClockDomain::Gameplay, std::nullopt).fixed_steps ==
          0);
}

} // namespace
} // namespace noveltea::host
