#include <noveltea/core/model_playback.hpp>
#include <noveltea/core/spatial_stage.hpp>
#include <catch2/catch_test_macros.hpp>

namespace {
using namespace noveltea::core;

TEST_CASE("Model playback replaces entire writers atomically and holds terminal poses",
          "[model-ozz]")
{
    const ModelChannel translate{0, ModelProperty::Translation}, rotate{0, ModelProperty::Rotation};
    const ModelPlaybackCatalog catalog{{{2, {translate}},
                                        {3, {rotate}},
                                        {4, {translate, rotate}},
                                        {2, {translate, rotate}},
                                        {1, {{1, ModelProperty::Scale}}}},
                                       {3},
                                       {true, false}};
    ModelPlayback playback;
    auto a = playback.play(catalog, {0});
    auto b = playback.play(catalog, {1, MotionTrackLoop::PingPong, ModelClock::Ambient});
    REQUIRE(a);
    REQUIRE(b);
    auto before = playback;
    CHECK_FALSE(playback.play(catalog, {2}));
    CHECK_FALSE(playback.play(catalog, {3}, true));
    CHECK_FALSE(playback.play(catalog, {4}, true));
    CHECK(playback == before);
    REQUIRE(playback.advance(0, 4));
    CHECK(playback.time(a.value()) == 0);
    CHECK(playback.time(b.value()) == 2);
    REQUIRE(playback.pause(b.value(), true));
    REQUIRE(playback.advance(5, 1));
    CHECK(playback.time(a.value()) == 2);
    CHECK(playback.time(b.value()) == 2);
    CHECK_FALSE(playback.play(catalog, {0}));
    REQUIRE(playback.seek(a.value(), -1));
    REQUIRE(playback.seek(b.value(), 7));
    playback.skip();
    CHECK(playback.time(a.value()) == 2);
    CHECK(playback.time(b.value()) == 1);
    auto incoming = playback.play(catalog, {2}, true);
    REQUIRE(incoming);
    CHECK_FALSE(playback.time(a.value()));
    CHECK_FALSE(playback.time(b.value()));
    CHECK(playback.stop(incoming.value()));
    CHECK_FALSE(playback.stop(incoming.value()));
    REQUIRE(playback.play(catalog, {0}));
}

TEST_CASE("Model playback is isolated by durable mount and rejects stale handles", "[model-ozz]")
{
    const ModelPlaybackCatalog catalog{{{2, {{0, ModelProperty::Translation}}}}, {}, {true}};
    auto key = [](const char* slot) {
        return StageNodeKey{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                             StageMountSlotId::create(slot).value()},
                            {{}, {StageNodeId::create("door").value()}}};
    };
    ModelPlaybackState state;
    auto& left = state[key("left")];
    auto& right = state[key("right")];
    auto a = left.play(catalog, {0, MotionTrackLoop::Loop});
    auto b = right.play(catalog, {0});
    REQUIRE(a);
    REQUIRE(b);
    REQUIRE(left.seek(a.value(), -0.5));
    CHECK(left.time(a.value()) == 1.5);
    CHECK(right.time(b.value()) == 0);
    CHECK_FALSE(left.seek(a.value(), std::numeric_limits<double>::infinity()));
    CHECK(left.time(a.value()) == 1.5);
    REQUIRE(left.stop(a.value()));
    REQUIRE(left.play(catalog, {0}));
    CHECK_FALSE(left.pause(a.value(), true));
}

TEST_CASE("Model playback reconstruction preserves phase, ownership and entry sequence",
          "[model-ozz]")
{
    const ModelPlaybackCatalog catalog{
        {{2, {{0, ModelProperty::Translation}}}, {3, {{0, ModelProperty::Scale}}}}, {}, {true}};
    ModelPlayback playback;
    auto first = playback.play(catalog, {0, MotionTrackLoop::PingPong, ModelClock::Ambient});
    auto second = playback.play(catalog, {1});
    REQUIRE(first);
    REQUIRE(second);
    REQUIRE(playback.advance(3, 3));
    REQUIRE(playback.pause(first.value(), true));
    TransformOverride desired;
    desired.scale = noveltea::Vec3{2, 3, 4};
    REQUIRE(playback.override_node(catalog, 0, desired, true));
    const auto saved = playback.save_snapshot();
    auto restored = ModelPlayback::restore(saved);
    REQUIRE(restored);
    CHECK(restored.value() == playback);
    REQUIRE(restored.value().validate(catalog));
    REQUIRE(restored.value().advance(2, 2));
    CHECK(restored.value().time(first.value()) == 1);
    CHECK(restored.value().time(second.value()) == 3);
    CHECK_FALSE(restored.value().play(catalog, {1}));
    REQUIRE(restored.value().stop(second.value()));
    auto next = restored.value().play(catalog, {1});
    REQUIRE(next);
    CHECK(next.value().number() > second.value().number());

    auto corrupt = saved;
    corrupt.entries.front().definition.channels = {
        {model_limits::scene_nodes, ModelProperty::Translation}};
    CHECK_FALSE(ModelPlayback::restore(corrupt));
    corrupt = saved;
    corrupt.entries.front().elapsed = 4;
    CHECK_FALSE(ModelPlayback::restore(corrupt));
    auto excluded = catalog;
    excluded.excluded.insert(0);
    CHECK_FALSE(restored.value().validate(excluded));
}

TEST_CASE("Reconstructed Model clips preserve the authoritative sparse channel sample",
          "[model-motion]")
{
    ModelPlaybackCatalog catalog{{{2, {{0, ModelProperty::Translation}}}}, {}, {true}};
    PreparedModel model;
    model.nodes.resize(1);
    model.nodes[0].rest_trs = Transform{.scale = {2, -3, 4}};
    model.nodes[0].local = *local_matrix(*model.nodes[0].rest_trs);
    model.scenes = {{"world", {0}}};
    model.clips.resize(1);
    PreparedModelStaticOccurrence occurrence{.scene = 0};
    occurrence.local_overrides = {{0, {.position = noveltea::Vec3{1, 0, 0}}, true}};
    const ModelClipEvaluator evaluator = [](auto, auto, float time) {
        // Rest-fill channels from the evaluator must not become clip writers.
        return ModelClipPose{
            {.position = noveltea::Vec3{time, 0, 0}, .scale = noveltea::Vec3{1, 1, 1}}};
    };
    ModelPlayback playback;
    REQUIRE(playback.play(catalog, {0}));
    REQUIRE(playback.advance(.5, 0));
    REQUIRE(playback.override_node(catalog, 0, {.scale = noveltea::Vec3{2, 1, 1}}, true));
    const auto sample = [&](const ModelPlayback& state) {
        const auto clips = state.sample_clips(model, evaluator);
        REQUIRE(clips);
        CHECK_FALSE(clips->front().scale);
        const auto pose =
            evaluate_model_pose(model, {}, occurrence, identity_matrix, *clips, state.overrides());
        REQUIRE(pose);
        return pose.value().nodes.front().world;
    };
    const auto live = sample(playback);
    auto restored = ModelPlayback::restore(playback.save_snapshot());
    REQUIRE(restored);
    CHECK(sample(restored.value()) == live);
    CHECK(live == *local_matrix(Transform{.position = {1.5f, 0, 0}, .scale = {4, -3, 4}}));
    playback.skip();
    REQUIRE(restored.value().advance(1.5, 0));
    CHECK(sample(restored.value()) == sample(playback));
}

TEST_CASE("Gameplay tracked Model ancestry rejects ambient writers before mutation and restore",
          "[model-motion]")
{
    ModelPlaybackCatalog catalog{{{2, {{0, ModelProperty::Translation}}},
                                  {2, {{1, ModelProperty::Rotation}}},
                                  {2, {{2, ModelProperty::Scale}}}},
                                 {},
                                 {true, true, true}};
    catalog.parents = std::vector<std::optional<std::uint32_t>>{std::nullopt, 0, 0};
    auto ancestry = model_tracking_ancestry(catalog, 1);
    REQUIRE(ancestry);
    CHECK(*ancestry == std::set<std::uint32_t>{0, 1});
    ModelPlayback playback;
    REQUIRE(playback.play(catalog, {0, MotionTrackLoop::Loop, ModelClock::Ambient}));
    const auto saved = playback.save_snapshot();
    catalog.gameplay_tracked_ancestors = *ancestry;
    const auto rejected = playback.play(catalog, {1, MotionTrackLoop::Loop, ModelClock::Ambient});
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().code == "model.ambient_tracked_region");
    CHECK(playback.save_snapshot() == saved);
    auto restored = ModelPlayback::restore(saved);
    REQUIRE(restored);
    const auto valid = restored.value().validate(catalog);
    REQUIRE_FALSE(valid);
    CHECK(valid.error().code == "model.ambient_tracked_region");
    ModelPlayback safe;
    REQUIRE(safe.play(catalog, {0}));
    REQUIRE(safe.play(catalog, {1}));
    REQUIRE(safe.play(catalog, {2, MotionTrackLoop::Loop, ModelClock::Ambient}));
    CHECK(safe.validate(catalog));
    (*catalog.parents)[0] = 1;
    CHECK_FALSE(model_tracking_ancestry(catalog, 1));
}

TEST_CASE("Tracked hit volumes reconstruct from durable Model phase across time cadences and Skip",
          "[model-motion]")
{
    using namespace noveltea;
    const auto stage_id = StageId::create("world").value();
    const auto camera_id = StageNodeId::create("camera").value();
    const auto prop_id = StageNodeId::create("prop").value();
    const auto handle_id = InputRegionId::create("handle").value();
    const StageMountKey key{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            StageMountSlotId::create("main").value()};
    StageNode camera{.id = camera_id};
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    StageNode prop{.id = prop_id};
    prop.transform.position = {0, 0, -6};
    ModelPlaybackCatalog catalog{{{2, {{0, ModelProperty::Translation}}}}, {}, {true}};
    catalog.parents = std::vector<std::optional<std::uint32_t>>{std::nullopt};
    catalog.gameplay_tracked_ancestors = {0};
    Model model{AssetId::create("prop").value(), {.scene = 0}, {}, {}};
    model.ozz_clip_count = 1;
    model.playback_catalog = catalog;
    model.node_keys = {{"handle", 0}};
    InputRegion region{handle_id, Rect{-.25f, -.25f, .5f, .5f}};
    region.model_node = 0;
    prop.attachments = {model, region};
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::World3D,
                                               {camera, prop},
                                               {{{{}, {camera_id}}, ViewportOutput{}}}});
    auto prepared = std::make_shared<PreparedModel>();
    prepared->scenes = {{"world", {0}}};
    prepared->nodes.resize(1);
    prepared->clips.resize(1);
    auto bounds = std::make_shared<std::vector<std::optional<PreparedModelBounds>>>();
    const ModelClipEvaluator evaluator = [](auto, auto, float time) {
        return ModelClipPose{{.position = Vec3{time, 0, 0}}};
    };
    const auto frame_for = [&](const ModelPlayback& playback) {
        StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(definitions, {{key, stage_id}}));
        REQUIRE(occurrences.bind_model_playback({{{key, {{}, {prop_id}}}, playback}}));
        const auto& snapshot = occurrences.snapshot();
        const auto* mounted = occurrences.resolve({key, {{}, {prop_id}}});
        REQUIRE(mounted);
        const auto pose = sample_model_pose_inputs(snapshot, *mounted, prepared, bounds, evaluator);
        REQUIRE(pose);
        StageEvaluationSamples samples;
        samples.model_pose_inputs.emplace(mounted->occurrence, pose.value());
        const auto frame = evaluate_world_output(snapshot.stages.front(), snapshot.outputs.front(),
                                                 {0, 0, 100, 100}, snapshot.desired, samples);
        REQUIRE(frame);
        REQUIRE(frame.value().regions.size() == 1);
        CHECK(frame.value()
                  .draws.empty()); // No imported mesh or draw required for the explicit region.
        return frame.value();
    };
    ModelPlayback live;
    REQUIRE(live.play(catalog, {0}));
    REQUIRE(live.advance(1, 0));
    const auto saved = live.save_snapshot();
    const auto frame = frame_for(live);
    const auto hit = pick_world_output(frame, {64, 50});
    REQUIRE(hit);
    CHECK(hit->region == handle_id);
    const auto same_hit_geometry = [&](const WorldStageOutputFrame& candidate) {
        const auto picked = pick_world_output(candidate, {64, 50});
        REQUIRE(picked);
        // Fresh mounts allocate different occurrence IDs. The resolved region
        // identity and geometry, not that ephemeral handle, must survive.
        CHECK(picked->region == hit->region);
        CHECK(picked->local_position == hit->local_position);
        CHECK(picked->world_position == hit->world_position);
        CHECK(picked->ray_distance == hit->ray_distance);
        CHECK(picked->uv == hit->uv);
        CHECK(picked->surface_normal == hit->surface_normal);
    };
    auto restored = ModelPlayback::restore(saved);
    REQUIRE(restored);
    auto reconstructed = frame_for(restored.value());
    CHECK(reconstructed.regions.front().world == frame.regions.front().world);
    same_hit_geometry(reconstructed);
    REQUIRE(live.advance(.25, 0));
    REQUIRE(live.advance(.75, 0));
    restored.value().skip();
    CHECK(frame_for(live).regions.front().world ==
          frame_for(restored.value()).regions.front().world);
    auto rollback = ModelPlayback::restore(saved);
    REQUIRE(rollback);
    same_hit_geometry(frame_for(rollback.value()));
}

TEST_CASE("Model Motion commits preserve sparse replacement and additive channels",
          "[model-motion]")
{
    using namespace noveltea;
    ModelPlaybackCatalog catalog{{}, {}, {true}};
    PreparedModel model;
    model.scenes = {{"world", {0}}};
    model.nodes.resize(1);
    model.nodes[0].rest_trs = Transform{.position = {4, 0, 0}, .scale = {2, 3, 4}};
    model.nodes[0].local = *local_matrix(*model.nodes[0].rest_trs);
    PreparedModelStaticOccurrence occurrence{.scene = 0};
    ModelPlayback playback;
    REQUIRE(playback.override_node(catalog, 0, {.scale = Vec3{2, 1, 1}}, true));
    const TransformOverride replacement{.position = Vec3{1, 2, 3}};
    const TransformOverride delta{.position = Vec3{2, 0, 0}, .scale = Vec3{3, 1, 1}};
    REQUIRE(playback.commit_node_motion(catalog, 0, replacement, false));
    REQUIRE(playback.commit_node_motion(catalog, 0, delta, true));
    const auto& desired = playback.overrides().at(0);
    CHECK_FALSE(desired.additive);
    CHECK(desired.transform.position == Vec3{3, 2, 3});
    CHECK(desired.additive_delta.scale == Vec3{6, 1, 1});
    const auto restored = ModelPlayback::restore(playback.save_snapshot());
    REQUIRE(restored);
    const auto pose = evaluate_model_pose(model, {}, occurrence, identity_matrix, {},
                                          restored.value().overrides());
    REQUIRE(pose);
    CHECK(pose.value().nodes.front().world ==
          *local_matrix(Transform{.position = {3, 2, 3}, .scale = {12, 3, 4}}));
    const auto before = playback.save_snapshot();
    CHECK_FALSE(playback.commit_node_motion(catalog, 1, delta, true));
    CHECK(playback.save_snapshot() == before);
    REQUIRE(playback.commit_node_motion(catalog, 0, {.scale = Vec3{1, 1, 1}}, false));
    CHECK(playback.overrides().at(0).additive_delta == TransformOverride{});
}
} // namespace
