#include "noveltea/core/stage_acoustics.hpp"

#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/session_state.hpp"
#include <noveltea/core/json_access.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <iterator>

using namespace noveltea;
using namespace noveltea::core;
using Catch::Approx;

namespace {

template<class T> T id(const char* text) { return T::create(text).value(); }

StageNodeAddress address(std::initializer_list<const char*> terminal)
{
    StageNodeAddress result;
    for (const auto* segment : terminal)
        result.terminal.push_back(id<StageNodeId>(segment));
    return result;
}

StageNode node(const char* name, Vec3 position = {})
{
    StageNode result{.id = id<StageNodeId>(name)};
    result.transform.position = position;
    return result;
}

StageNode camera(const char* name, Vec3 position, CameraProjection lens)
{
    auto result = node(name, position);
    result.attachments.emplace_back(Camera{std::move(lens)});
    return result;
}

// Only a session can issue a Flow frame.
PresentationOwner opening_scene_owner()
{
    std::ifstream input(std::string(NOVELTEA_SOURCE_DIR) +
                        "/editor/src/renderer/test/fixtures/compiled-project-golden/"
                        "scene-program.json");
    const std::string source{std::istreambuf_iterator<char>(input), {}};
    const auto project =
        decode_compiled_project(json_access::parse(source).value(), "scene-program.json");
    const auto state = SessionState::create(project.value());
    return ScenePresentationOwner{flow_frame_id(state.value().flow_stack().back()),
                                  id<SceneId>("opening")};
}
const PresentationOwner room_owner =
    CurrentRoomPresentationOwner{RoomVisitInstanceId::from_number(1), id<RoomId>("hall")};

struct Fixture {
    const PresentationOwner scene_owner = opening_scene_owner();
    SpatialDefinitions definitions;
    StageOccurrences occurrences;

    AudioSpatialOrigin guide() const
    {
        return ActorAudioOrigin{
            SceneActorKey{std::get<ScenePresentationOwner>(scene_owner), id<ActorSlotId>("guide")}};
    }
    Fixture(Stage stage) { definitions.stages.emplace(stage.id, std::move(stage)); }

    StageMountKey key(const char* slot = "main") const
    {
        return {room_owner, id<StageMountSlotId>(slot)};
    }
    std::shared_ptr<StageSnapshot> publish(std::vector<const char*> slots = {"main"})
    {
        std::vector<StageMount> mounts;
        for (const auto* slot : slots)
            mounts.push_back({key(slot), definitions.stages.begin()->first});
        REQUIRE(occurrences.recompose(definitions, mounts));
        std::map<StageNodeKey, StageSemanticBinding> bindings;
        for (const auto* slot : slots)
            bindings.emplace(
                StageNodeKey{key(slot), address({"guide"})},
                StageCharacterBinding{SceneActorKey{std::get<ScenePresentationOwner>(scene_owner),
                                                    id<ActorSlotId>("guide")},
                                      id<CharacterId>("guide"),
                                      id<CharacterPresentationProfileId>("default")});
        occurrences.bind_semantic_bindings(std::move(bindings));
        return std::make_shared<StageSnapshot>(occurrences.snapshot());
    }
};

Stage canvas_stage(std::vector<StageNode> nodes, std::vector<StageOutput> outputs)
{
    return {id<StageId>("street"), StageSpace::Canvas2D, std::move(nodes), std::move(outputs)};
}

StageOutput viewport(const char* name, bool visible = true)
{
    return {address({name}), ViewportOutput{.visible = visible}};
}

float pan(const StageAcousticFrame& frame, const StageAcousticTarget& target)
{
    const auto* mount = find_acoustic_mount(frame, target);
    REQUIRE(mount);
    const auto result = evaluate_acoustics(
        {.pose = target.pose, .mode = AcousticMode::Pan, .canvas = target.canvas}, mount->listener);
    REQUIRE(result);
    return result->pan;
}

bool silent(const StageAcousticFrame& frame, const StageAcousticTarget& target)
{
    const auto* mount = find_acoustic_mount(frame, target);
    REQUIRE(mount);
    const auto result = evaluate_acoustics(
        {.pose = target.pose, .mode = AcousticMode::Pan, .canvas = target.canvas}, mount->listener);
    REQUIRE(result);
    return result->gains == StereoGains{0, 0};
}

} // namespace

TEST_CASE("The first visible viewport Camera listens unless the Stage names a Node",
          "[spatial-audio]")
{
    // The guide stands at the middle of the reference canvas.
    const std::vector nodes{camera("left", {-480, 0, 0}, Canvas2D{}),
                            camera("right", {480, 0, 0}, Canvas2D{}), node("guide", {960, 540, 0}),
                            node("ear", {1440, 540, 0})};
    const StageOutput feed{address({"right"}), SurfaceOutput{.surface = id<RenderSurfaceId>("feed"),
                                                             .size = StageSurfaceScale{}}};
    struct Row {
        const char* name;
        std::vector<StageOutput> outputs;
        std::optional<StageNodeAddress> listener;
        std::optional<float> pan; // Absent when silent.
    };
    const std::vector<Row> rows{
        {"authored order decides", {viewport("left"), viewport("right")}, {}, 0.5F},
        {"hidden viewports are skipped", {viewport("left", false), viewport("right")}, {}, -0.5F},
        {"a feed never listens", {feed}, {}, {}},
        {"a feed does not outrank a viewport", {feed, viewport("left")}, {}, 0.5F},
        {"a named Node hears a feed-only Stage", {feed}, address({"ear"}), -0.5F},
        {"a named Node replaces the Camera pose", {viewport("left")}, address({"ear"}), -0.5F},
    };
    for (const auto& row : rows) {
        INFO(row.name);
        auto stage = canvas_stage(nodes, row.outputs);
        stage.audio_listener = row.listener;
        Fixture fixture(stage);
        const auto frame = refresh_stage_acoustics({}, fixture.publish());
        const auto target = resolve_stage_acoustic_target(frame, std::nullopt, fixture.guide());
        REQUIRE(target);
        CHECK_FALSE(frame.mounts.front().listener_unavailable);
        if (row.pan)
            CHECK(pan(frame, *target) == Approx(*row.pan));
        else
            CHECK(silent(frame, *target));
    }
}

TEST_CASE("A named listener borrows the first visible viewport lens", "[spatial-audio]")
{
    auto stage = canvas_stage({camera("wide", {}, Canvas2D{.zoom = 0.5F}),
                               node("guide", {1440, 540, 0}), node("ear", {960, 540, 0})},
                              {viewport("wide")});
    stage.audio_listener = address({"ear"});
    Fixture fixture(stage);
    const auto frame = refresh_stage_acoustics({}, fixture.publish());
    const auto target = resolve_stage_acoustic_target(frame, std::nullopt, fixture.guide());
    REQUIRE(target);
    CHECK(pan(frame, *target) == Approx(0.25));

    // World listeners use the Node's own facing. Turning it half around mirrors the mix.
    Stage world{
        id<StageId>("street"), StageSpace::World3D, {node("guide", {1, 0, -2}), node("ear")}, {}};
    world.nodes[1].transform.rotation = {0, 1, 0, 0};
    world.audio_listener = address({"ear"});
    Fixture turned(world);
    world.nodes[1].transform.rotation = {};
    Fixture facing(world);
    const auto mix = [](Fixture& item) {
        const auto sample = refresh_stage_acoustics({}, item.publish());
        return pan(sample, *resolve_stage_acoustic_target(sample, std::nullopt, item.guide()));
    };
    CHECK(mix(facing) > 0.1F);
    CHECK(mix(turned) < -0.1F);
}

TEST_CASE("Audio Listener definitions must name a Node owned by the Stage", "[spatial-audio]")
{
    const auto shop = id<CompositionId>("shop");
    auto instance = node("instance");
    instance.composition = shop;
    auto stage = canvas_stage({camera("camera", {}, Canvas2D{}), instance}, {viewport("camera")});
    SpatialDefinitions definitions;
    definitions.compositions.emplace(shop, Composition{shop, {node("counter")}});
    const auto valid = [&](StageNodeAddress listener) {
        stage.audio_listener = std::move(listener);
        const auto result = validate_stage_definition(definitions, stage);
        if (!result)
            UNSCOPED_INFO(result.error().front().code + ": " + result.error().front().message);
        return static_cast<bool>(result);
    };
    CHECK(valid(address({"camera"})));
    CHECK(valid(address({"instance"})));
    CHECK_FALSE(valid(address({"missing"})));
    StageOccurrences occurrences;
    stage.audio_listener = address({"instance"});
    definitions.stages.insert_or_assign(stage.id, stage);
    REQUIRE(occurrences.recompose(
        definitions,
        std::vector<StageMount>{{{room_owner, id<StageMountSlotId>("main")}, stage.id}}));
    const auto frame =
        refresh_stage_acoustics({}, std::make_shared<StageSnapshot>(occurrences.snapshot()));
    CHECK(frame.mounts.front().listener);
    auto inside = address({"counter"});
    inside.composition_instances = {{id<StageNodeId>("instance")}};
    CHECK_FALSE(valid(inside));
}

TEST_CASE("An unavailable named listener silences the mount instead of using a Camera",
          "[spatial-audio]")
{
    auto stage = canvas_stage({camera("camera", {}, Canvas2D{}), node("guide"), node("ear")},
                              {viewport("camera")});
    stage.audio_listener = address({"ear"});
    Fixture fixture(stage);
    auto snapshot = fixture.publish();
    std::erase_if(snapshot->stages.front().nodes,
                  [](const auto& value) { return value.key.address == address({"ear"}); });
    const auto frame = refresh_stage_acoustics({}, snapshot);
    CHECK(frame.mounts.front().listener_unavailable);
    CHECK(silent(frame, *resolve_stage_acoustic_target(frame, std::nullopt, fixture.guide())));
}

TEST_CASE("Every mounted Stage has its own listener", "[spatial-audio]")
{
    Fixture fixture(canvas_stage({camera("camera", {}, Canvas2D{}), node("guide")},
                                 {viewport("camera"), viewport("camera")}));
    const auto frame = refresh_stage_acoustics({}, fixture.publish({"a", "b", "c", "d", "e", "f"}));
    REQUIRE(frame.mounts.size() == 6);
    for (const auto& mount : frame.mounts)
        CHECK(mount.listener);
}

TEST_CASE("A newer revision keeps live poses and moves only what it changed", "[spatial-audio]")
{
    Fixture fixture(
        canvas_stage({camera("camera", {}, Canvas2D{}), node("guide", {960, 540, 0}), node("lamp")},
                     {viewport("camera")}));
    const auto first = fixture.publish();
    auto live = refresh_stage_acoustics({}, first);
    const auto occurrence = [&](const char* name) {
        return fixture.occurrences.resolve({fixture.key(), address({name})})->occurrence;
    };
    // A driver holds the guide 96 pixels to the right of its logical pose.
    auto& mount = live.mounts.front();
    mount.final[1].position.x += 96;
    // Live Camera motion that no revision knows about.
    mount.view->camera_world[12] = 96;
    elect_stage_listener(live.snapshot->stages.front(), live.reference_size, mount);

    const auto same = refresh_stage_acoustics(live, std::make_shared<StageSnapshot>(*first));
    auto target = resolve_stage_acoustic_target(same, std::nullopt, fixture.guide());
    REQUIRE(target);
    CHECK(target->node == occurrence("guide"));
    CHECK(pan(same, *target) == Approx(0).margin(1e-5));

    auto moved = std::make_shared<StageSnapshot>(*first);
    moved->desired[{fixture.key(), address({"guide"})}].position = Vec3{480, 540, 0};
    const auto next = refresh_stage_acoustics(live, moved);
    target = resolve_stage_acoustic_target(next, std::nullopt, fixture.guide());
    REQUIRE(target);
    CHECK(target->pose.position.x == Approx(576));
    CHECK(pan(next, *target) == Approx(-0.5));

    // A committed Camera cut replaces the live view.
    moved->desired[{fixture.key(), address({"camera"})}].position = Vec3{-384, 0, 0};
    CHECK(pan(refresh_stage_acoustics(live, moved), *target) == Approx(0).margin(1e-5));

    // Live Controller samples pose a newer revision without another Controller step.
    live.inputs.controllers[occurrence("camera")].camera_zoom = 2.0F;
    live.inputs.controllers[occurrence("guide")].transform.position = Vec3{1200, 540, 0};
    const auto controlled = refresh_stage_acoustics({.inputs = live.inputs}, first);
    target = resolve_stage_acoustic_target(controlled, std::nullopt, fixture.guide());
    REQUIRE(target);
    CHECK(pan(controlled, *target) == Approx(0.5));
}

TEST_CASE("A frozen source keeps live parallax and never follows a replacement", "[spatial-audio]")
{
    auto guide = node("guide", {1200, 540, 0});
    guide.canvas.zpos = 1000;
    guide.visible = false;
    Fixture fixture(canvas_stage({camera("camera", {}, Canvas2D{}), guide}, {viewport("camera")}));
    const auto first = fixture.publish();
    const auto start = refresh_stage_acoustics({}, first);
    auto target = *resolve_stage_acoustic_target(start, std::nullopt, fixture.guide());
    CHECK(pan(start, target) == Approx(0.25));

    auto panned = std::make_shared<StageSnapshot>(*first);
    panned->desired[{fixture.key(), address({"camera"})}].position = Vec3{480, 0, 0};
    panned->desired[{fixture.key(), address({"guide"})}].position = Vec3{480, 540, 0};
    // At twice the reference distance the source shifts by half the Camera's motion.
    const auto later = refresh_stage_acoustics(start, panned);
    CHECK(pan(later, target) == Approx(0));
    auto tracked = target;
    CHECK(track_stage_acoustic_target(later, tracked));
    CHECK(pan(later, tracked) == Approx(-0.75));

    // Another occurrence at the same address is not this source.
    auto replaced = std::make_shared<StageSnapshot>(*first);
    replaced->stages.front().nodes[1].occurrence = StageOccurrenceId::from_number(999'999);
    const auto swapped = refresh_stage_acoustics(later, replaced);
    CHECK_FALSE(track_stage_acoustic_target(swapped, tracked));
    CHECK(find_acoustic_mount(swapped, tracked));

    replaced->stages.front().reset = RoomVisitInstanceId::from_number(2);
    CHECK_FALSE(find_acoustic_mount(refresh_stage_acoustics(later, replaced), tracked));
}

TEST_CASE("Room Anchors use the transformed bounds center of the current Room", "[spatial-audio]")
{
    auto shelf = node("shelf", {960, 0, 0});
    auto door = node("door", {140, 0, 0});
    door.transform.pivot = {40, 0, 0};
    door.anchor = true;
    door.canvas_bounds = Rect{0, 500, 760, 80};
    shelf.children.push_back(door);
    Fixture fixture(canvas_stage({camera("camera", {}, Canvas2D{}), shelf}, {viewport("camera")}));
    const auto frame = refresh_stage_acoustics({}, fixture.publish());
    const AudioSpatialOrigin target =
        compiled::RoomAnchorAudioSpatialBinding{id<RoomId>("hall"), id<RoomAnchorId>("door")};
    const auto resolved = resolve_stage_acoustic_target(frame, id<RoomId>("hall"), target);
    REQUIRE(resolved);
    CHECK(resolved->pose.position.x == Approx(1440));
    CHECK(resolved->pose.position.y == Approx(540));
    CHECK(pan(frame, *resolved) == Approx(0.5));
    CHECK_FALSE(resolve_stage_acoustic_target(frame, id<RoomId>("street"), target));
    CHECK_FALSE(resolve_stage_acoustic_target(frame, std::nullopt, target));

    // A Stage Node sounds from its pivot. The same address in another slot is another Node.
    const auto twins = refresh_stage_acoustics({}, fixture.publish({"main", "side"}));
    const auto side = resolve_stage_acoustic_target(
        twins, std::nullopt, StageNodeKey{fixture.key("side"), address({"shelf", "door"})});
    REQUIRE(side);
    CHECK(side->mount == fixture.key("side"));
    CHECK(side->pose.position.x == Approx(1100));
    CHECK_FALSE(resolve_stage_acoustic_target(
        twins, std::nullopt, StageNodeKey{fixture.key("attic"), address({"shelf", "door"})}));
}

TEST_CASE("Audio Source levels follow drivers without changing their logical value",
          "[spatial-audio]")
{
    auto guide = node("guide", {960, 540, 0});
    guide.attachments.emplace_back(AudioSource{.asset = id<AssetId>("loop"), .gain = .5f});
    Fixture fixture(canvas_stage({camera("camera", {}, Canvas2D{}), guide}, {viewport("camera")}));
    const auto first = fixture.publish();
    auto live = refresh_stage_acoustics({}, first);
    auto& mount = live.mounts.front();
    REQUIRE(mount.levels.size() == 1);
    auto& levels = mount.levels.begin()->second;
    CHECK(levels.logical == StageAudioLevels{.5f, 1});
    CHECK(levels.final == levels.logical);

    // A driver offset survives a new revision and stays inside the final bounds.
    levels.final = {.75f, 1.5f};
    auto next = std::make_shared<StageSnapshot>(*first);
    next->stages.front().nodes[1].desired_parameters = {{"audioSource.gain", .9},
                                                        {"audioSource.pitch", 2.}};
    const auto refreshed = refresh_stage_acoustics(live, next);
    const auto& moved = refreshed.mounts.front().levels.begin()->second;
    CHECK(moved.logical == StageAudioLevels{.9f, 2});
    CHECK(moved.final.gain == 1);
    CHECK(moved.final.pitch == Approx(2.5f));
}
