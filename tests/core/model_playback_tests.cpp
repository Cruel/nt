#include <noveltea/core/model_playback.hpp>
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
} // namespace
