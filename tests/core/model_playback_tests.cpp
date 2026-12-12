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
} // namespace
