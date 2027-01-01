#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/flow_executor.hpp"
#include "noveltea/core/json_access.hpp"
#include "noveltea/core/save_state.hpp"
#include "noveltea/core/save_state_codec.hpp"
#include "noveltea/core/session_state.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/stage_acoustics.hpp"

#include <catch2/generators/catch_generators.hpp>

namespace noveltea::script::test {
using namespace runtime_session_fixture;
namespace stage_camera_tests {

static jsoncons::json parse(const std::string& text)
{
    return core::json_access::parse(text).value();
}

static jsoncons::json address(const char* camera)
{
    auto result = parse(R"json({"compositionInstances":[],"terminal":["rig"]})json");
    result["terminal"].push_back(camera);
    return result;
}

// Without a camera the cue clears. The fields replace the defaults.
static jsoncons::json cue(const char* id, const char* camera, const char* fields = "{}")
{
    auto result = parse(R"json({"kind":"set-stage-camera","owner":"active-room",
        "target":{"slotId":"shared"},"selectionOwner":"invocation","durationMs":0,
        "easing":"linear","clock":"gameplay","skippable":true,"await":false})json");
    result["id"] = id;
    if (camera)
        result["camera"] = address(camera);
    else
        result["clear"] = true;
    const auto replaced = parse(fields);
    for (const auto& field : replaced.object_range())
        result[field.key()] = field.value();
    return result;
}

static jsoncons::json pause(const char* id)
{
    return jsoncons::json::object({{"id", id}, {"kind", "wait-input"}, {"skippable", true}});
}

static jsoncons::json steps(std::initializer_list<jsoncons::json> items)
{
    auto result = jsoncons::json::array();
    for (const auto& item : items)
        result.push_back(item);
    return result;
}

static void add_scene(jsoncons::json& document, const char* id, jsoncons::json events,
                      const char* stage = R"json({"kind":"inherited"})json")
{
    auto scene = document["definitions"]["scenes"][0];
    scene["id"] = id;
    scene["stage"] = parse(stage);
    scene["program"]["events"] = scene_events(std::move(events));
    scene["terminal"] = parse(R"json({"kind":"return","outcome":null})json");
    document["definitions"]["scenes"].push_back(std::move(scene));
}

// `shared` is continuous and mounted in every Room, `local` belongs to the Room visit and `hud` to
// the Session. The Hall mount of `shared` names its own Camera.
static void stages(jsoncons::json& document)
{
    const auto stage = [&](const char* id, const char* continuity) {
        auto result = parse(R"json({"space":"world-3d","nodes":[
            {"id":"rig","children":[
              {"id":"wide","camera":{"projection":"perspective-3d","fovDeg":60,"near":1,"far":20}},
              {"id":"close","transform":{"position":[5,0,0]},
               "camera":{"projection":"perspective-3d","fovDeg":30,"near":1,"far":20}},
              {"id":"side","transform":{"position":[0,7,0]},
               "camera":{"projection":"perspective-3d","fovDeg":40,"near":1,"far":20}},
              {"id":"prop"}]}],
          "outputs":[
            {"camera":{"compositionInstances":[],"terminal":["rig","wide"]},
             "target":{"kind":"surface","surface":"feed"}},
            {"id":"view","camera":{"compositionInstances":[],"terminal":["rig","wide"]},
             "target":{"kind":"viewport"}},
            {"id":"inset","camera":{"compositionInstances":[],"terminal":["rig","wide"]},
             "target":{"kind":"viewport"}}]})json");
        result["id"] = id;
        result["outputs"][0]["target"]["surface"] = std::string(id) + "-feed";
        if (continuity)
            result["continuity"] = continuity;
        document["stages"].push_back(std::move(result));
    };
    stage("shared", "continuous");
    stage("local", nullptr);
    stage("hud", nullptr);
    document["sessionStages"] =
        parse(R"json([{"slotId":"hud","stage":{"kind":"stage","id":"hud"}}])json");
    for (auto& mounts : document["roomStageMounts"].object_range())
        for (const char* id : {"shared", "local"}) {
            auto mount = parse(R"json({"stage":{"kind":"stage"}})json");
            mount["slotId"] = id;
            mount["stage"]["id"] = id;
            if (mounts.key() == "hall" && std::string_view(id) == "shared")
                mount["camera"] = "side";
            mounts.value().push_back(std::move(mount));
        }
    document["flowPrediction"] = nullptr;
}

// A session that keeps its latest published Stages.
struct Player {
    explicit Player(const std::function<void(jsoncons::json&)>& amend)
        : fixture("comprehensive.json", {}, amend)
    {
    }
    void send(core::RuntimeInputMessage input)
    {
        const auto result = dispatch_settled(*fixture.session, std::move(input));
        for (const auto& item : result.diagnostics)
            UNSCOPED_INFO(item.code << ": " << item.message);
        REQUIRE(result.diagnostics.empty());
        if (result.publication && result.publication->stages)
            published = result.publication->stages;
    }
    void start()
    {
        send(core::StartRuntimeInput{});
        send(core::BeginPlaybackInput{});
    }
    void play(const char* scene);
    [[nodiscard]] const core::SessionState& state() const
    {
        return fixture.session->presentation_state();
    }

    Fixture fixture;
    std::shared_ptr<const core::StageSnapshot> published;
};

static core::StageNodeAddress camera(const char* name)
{
    return {{}, {make_id<core::StageNodeIdTag>("rig"), make_id<core::StageNodeIdTag>(name)}};
}

static std::optional<core::StageOutputId> output(const char* name)
{
    return make_id<core::StageOutputIdTag>(name);
}

static core::StageMountKey shared_mount()
{
    return core::continuous_stage_mount_key(make_id<core::StageIdTag>("shared"));
}

static const core::MountedStage& mounted(const core::StageSnapshot& snapshot, const char* stage)
{
    const auto found = std::ranges::find(snapshot.stages, make_id<core::StageIdTag>(stage),
                                         &core::MountedStage::stage);
    REQUIRE(found != snapshot.stages.end());
    return *found;
}

// Cameras of the feed, the primary viewport and the inset.
static std::string shown(const core::StageSnapshot& snapshot, const char* stage = "shared")
{
    std::string result;
    for (const auto& item : mounted(snapshot, stage).outputs)
        result += (result.empty() ? "" : " ") + item.camera.terminal.back().text();
    return result;
}

// What the winning selection of one output is, or "" when the mount decides.
static std::string winner(const core::SessionState& state,
                          const core::StageMountKey& mount = shared_mount(),
                          const core::StageOutputKey& key = {})
{
    const auto* selected = state.selected_stage_camera(mount, key);
    return selected ? selected->terminal.back().text() : "";
}

// Runs a Scene from the Room until its first pause or its end.
void Player::play(const char* scene)
{
    const core::StageNodeKey rig{shared_mount(), {{}, {make_id<core::StageNodeIdTag>("rig")}}};
    const auto& nodes = mounted(*published, "shared").nodes;
    const auto node = std::ranges::find(nodes, rig, &core::MountedStageNode::key);
    REQUIRE(node != nodes.end());
    send(core::ControllerCommandBatchInput{
        node->occurrence,
        rig,
        {core::ControllerTransition{
            core::ControllerStartTransient{make_id<core::SceneIdTag>(scene)}}}});
    for (int i = 0; i < 4; ++i)
        send(core::AdvanceTimeInput{std::chrono::milliseconds{1}});
}

} // namespace stage_camera_tests
using namespace stage_camera_tests;

TEST_CASE("Camera Selection layers resolve per output from the innermost owner outwards",
          "[spatial][camera]")
{
    Player player([](auto& document) {
        stages(document);
        for (const char* id : {"outer", "inner"})
            add_scene(document, id, steps({pause("hold")}));
    });
    player.start();
    auto state = player.state();
    core::FlowExecutor executor(player.fixture.project, state);
    const auto mount = shared_mount();
    const core::PresentationOwner visit = *state.current_room_presentation_owner();
    const core::PresentationOwner session =
        core::SessionPresentationOwner{state.presentation_session_id()};
    const auto select = [&](const core::PresentationOwner& owner, const char* name,
                            std::optional<core::StageOutputId> to = std::nullopt) {
        const auto changed =
            state.set_stage_camera(player.fixture.project, owner, mount, to,
                                   name ? std::optional{camera(name)} : std::nullopt);
        REQUIRE(changed);
        return *changed.value_if();
    };
    const auto position = [&] {
        return std::get<core::SceneFrame>(state.flow_stack().back()).position;
    };
    const auto scene_owner = [&]() -> core::PresentationOwner {
        const auto& frame = std::get<core::SceneFrame>(state.flow_stack().back());
        return core::ScenePresentationOwner{frame.frame_id, frame.scene};
    };

    // An equal choice is a pin. Repeating it or clearing nothing is idle.
    CHECK(winner(state).empty());
    CHECK_FALSE(select(mount.owner, nullptr));
    CHECK(select(mount.owner, "wide"));
    CHECK_FALSE(select(mount.owner, "wide"));
    CHECK(select(visit, "close"));
    // A hidden write lands in its own layer.
    CHECK_FALSE(select(mount.owner, "side"));
    CHECK(winner(state) == "close");
    // The ID of the primary viewport is the same entry. Other outputs have their own.
    CHECK(select(visit, "side", output("view")));
    CHECK(select(visit, "close", output("shared-feed")));
    CHECK(winner(state, mount, {output("inset")}).empty());
    CHECK(winner(state, mount, {output("shared-feed")}) == "close");
    CHECK(state.stage_cameras().size() == 3);

    REQUIRE(executor.start_transient(make_id<core::SceneIdTag>("outer")));
    const auto outer = scene_owner();
    CHECK(select(outer, "wide"));
    REQUIRE(executor.call_child(make_id<core::SceneIdTag>("inner"), position()));
    CHECK(winner(state) == "wide"); // A child inherits until it writes.
    const auto inner = scene_owner();
    CHECK(select(inner, "close"));
    CHECK_FALSE(select(outer, "side"));
    CHECK(winner(state) == "close");
    REQUIRE(executor.return_from_flow());
    CHECK(winner(state) == "side");

    const auto resume_at = position();
    REQUIRE(executor.call_child(make_id<core::DialogueIdTag>("intro"), std::nullopt, resume_at));
    const auto talk = std::get<core::DialogueFrame>(state.flow_stack().back());
    const core::PresentationOwner dialogue =
        core::DialoguePresentationOwner{talk.frame_id, talk.dialogue};
    CHECK(select(dialogue, "close"));
    REQUIRE(executor.handoff_dialogue(talk.position, std::nullopt));
    CHECK(winner(state) == "side");
    CHECK_FALSE(select(dialogue, "wide")); // A suspended layer keeps its owner's writes.
    // A saved Handoff restores suspended.
    const auto save = core::make_save_state(player.fixture.project, state);
    REQUIRE(save);
    auto restored = core::FlowExecutor::restore_session(player.fixture.project, save.value());
    REQUIRE(restored);
    CHECK(winner(restored.value()) == "side");
    REQUIRE(core::FlowExecutor(player.fixture.project, restored.value())
                .resume_handed_off_dialogue(resume_at));
    CHECK(winner(restored.value()) == "wide");

    SECTION("Resume reinstates the Dialogue")
    {
        REQUIRE(executor.resume_handed_off_dialogue(resume_at));
        CHECK(winner(state) == "wide");
        REQUIRE(executor.return_from_flow());
        CHECK(winner(state) == "side");
    }
    SECTION("ending the caller discards the suspended Dialogue")
    {
        const auto layers = state.stage_cameras().size();
        REQUIRE(executor.return_from_scene(std::nullopt));
        CHECK(state.stage_cameras().size() == layers - 2);
        CHECK(winner(state) == "side"); // The visit.
        CHECK_FALSE(select(visit, nullptr));
        CHECK(winner(state) == "side"); // The continuous layer.
        CHECK(select(mount.owner, nullptr));
        CHECK(winner(state).empty());
    }
    SECTION("an owner must live as long as its layer needs")
    {
        const auto before = state.stage_cameras();
        const core::StageMountKey local{visit, make_id<core::StageMountSlotIdTag>("local")};
        const core::StageMountKey hud{session, make_id<core::StageMountSlotIdTag>("hud")};
        const core::StageMountKey alias{visit, make_id<core::StageMountSlotIdTag>("shared")};
        const auto rejects = [&](const core::PresentationOwner& owner,
                                 const core::StageMountKey& target, const char* name,
                                 std::string_view code,
                                 std::optional<core::StageOutputId> to = std::nullopt) {
            CAPTURE(code, name);
            const auto result =
                state.set_stage_camera(player.fixture.project, owner, target, to, camera(name));
            REQUIRE_FALSE(result);
            CHECK(result.error().front().code == code);
            CHECK(state.stage_cameras() == before);
        };
        rejects(session, mount, "wide", "spatial.invalid_camera_selection_owner");
        rejects(session, local, "wide", "spatial.invalid_camera_selection_owner");
        rejects(visit, hud, "wide", "spatial.invalid_camera_selection_owner");
        rejects(mount.owner, local, "wide", "spatial.invalid_camera_selection_owner");
        rejects(inner, mount, "wide", "spatial.invalid_camera_selection_owner");
        rejects(visit, alias, "wide", "spatial.invalid_camera_selection_target");
        rejects(visit, mount, "prop", "spatial.invalid_camera_selection");
        rejects(visit, mount, "gone", "spatial.invalid_camera_selection");
        rejects(visit, mount, "wide", "spatial.invalid_camera_selection_output", output("gone"));
        CHECK(state.set_stage_camera(player.fixture.project, visit, local, {}, camera("close")));
        CHECK(state.set_stage_camera(player.fixture.project, session, hud, {}, camera("side")));
        CHECK(winner(state, local) == "close");
        CHECK(winner(state, hud) == "side");
    }
}

TEST_CASE("Unmounting a Stage ends its Camera Selections and a reused slot starts clean",
          "[spatial][camera]")
{
    Player player([](auto& document) { stages(document); });
    player.start();
    auto state = player.state();
    const core::PresentationOwner session =
        core::SessionPresentationOwner{state.presentation_session_id()};
    const core::StageMountKey hud{session, make_id<core::StageMountSlotIdTag>("hud")};
    REQUIRE(state.set_stage_camera(player.fixture.project, session, hud, {}, camera("side")));
    const auto mount = *state.mounted_stage(hud);
    REQUIRE(state.upsert_mounted_stage(player.fixture.project, mount));
    CHECK(winner(state, hud) == "side");
    auto other = mount;
    other.stage = make_id<core::StageIdTag>("local");
    REQUIRE(state.upsert_mounted_stage(player.fixture.project, other));
    CHECK(state.stage_cameras().empty());
    REQUIRE(state.set_stage_camera(player.fixture.project, session, hud, {}, camera("side")));
    REQUIRE(state.remove_mounted_stage(hud));
    CHECK(state.stage_cameras().empty());
    REQUIRE(state.upsert_mounted_stage(player.fixture.project, other));
    CHECK(winner(state, hud).empty());
}

TEST_CASE("Saved Camera Selections use canonical outputs and fail closed",
          "[spatial][camera][save]")
{
    Player player([](auto& document) { stages(document); });
    player.start();
    auto state = player.state();
    const auto encode = [&] {
        const auto save = core::make_save_state(player.fixture.project, state);
        REQUIRE(save);
        auto encoded = core::encode_save_state(player.fixture.project, save.value());
        REQUIRE(encoded);
        return std::move(encoded).value();
    };
    const auto load = [&](const jsoncons::json& document) -> std::optional<core::SessionState> {
        const auto save = core::decode_save_state(player.fixture.project, document, "camera.json");
        if (!save)
            return std::nullopt;
        auto restored = core::FlowExecutor::restore_session(player.fixture.project, save.value());
        return restored ? std::optional{std::move(restored).value()} : std::nullopt;
    };
    CHECK_FALSE(encode()["presentation"].contains("stageCameras"));

    const auto mount = shared_mount();
    const core::PresentationOwner visit = *state.current_room_presentation_owner();
    REQUIRE(state.set_stage_camera(player.fixture.project, mount.owner, mount, output("view"),
                                   camera("wide")));
    REQUIRE(state.set_stage_camera(player.fixture.project, visit, mount, output("inset"),
                                   camera("close")));
    const auto valid = encode();
    const auto& records = valid["presentation"]["stageCameras"];
    REQUIRE(records.size() == 2);
    const auto primary = records[0].contains("output") ? 1 : 0;
    CHECK_FALSE(records[primary].contains("output"));
    CHECK(records[1 - primary]["output"] == "inset");
    const auto restored = load(valid);
    REQUIRE(restored);
    CHECK(restored->stage_cameras().size() == 2);
    CHECK(winner(*restored) == "wide");
    CHECK(winner(*restored, mount, {output("inset")}) == "close");

    const auto rejects = [&](const char* field, jsoncons::json value) {
        CAPTURE(field, value.to_string());
        auto document = valid;
        document["presentation"]["stageCameras"][primary][field] = std::move(value);
        CHECK_FALSE(load(document));
    };
    rejects("output", "view"); // The primary viewport has one key.
    rejects("output", "gone");
    rejects("output", 1);
    rejects("camera", address("gone"));
    rejects("camera", address("prop"));
    rejects("slot", "gone");
    rejects("selectionOwner", parse(R"json({"kind":"session"})json"));
    rejects("index", 0);
    auto document = valid;
    document["presentation"]["stageCameras"].push_back(records[primary]);
    CHECK_FALSE(load(document));
    document["presentation"]["stageCameras"] = jsoncons::json::array();
    CHECK_FALSE(load(document));
}

TEST_CASE("Scene Camera cues cut, pin and clear without changing the inherited baseline",
          "[spatial][camera][runtime]")
{
    Player player([](auto& document) {
        stages(document);
        document["stages"][document["stages"].size() - 3]["nodes"][0]["controller"] =
            parse(R"json({"script":{"kind":"script","id":"rig-controller"}})json");
        document["resources"]["scripts"].push_back(parse(
            R"json({"id":"rig-controller","source":{"kind":"inline-lua","source":"return {}"}})json"));
        add_scene(document, "shot",
                  steps({cue("frame", "close"),
                         cue("feed", "side",
                             R"json({"target":{"slotId":"shared","output":"shared-feed"}})json"),
                         pause("hold"), cue("release", nullptr), pause("after")}));
        add_scene(document, "linger",
                  steps({cue("stay", "close", R"json({"selectionOwner":"continuous"})json"),
                         cue("visit", "wide", R"json({"selectionOwner":"active-room"})json")}));
        add_scene(document, "forget",
                  steps({cue("drop", nullptr, R"json({"selectionOwner":"continuous"})json")}));
        add_scene(document, "hud-shot",
                  steps({cue("hud", "side", R"json({"owner":"runtime-session",
                      "selectionOwner":"runtime-session","target":{"slotId":"hud"}})json"),
                         cue("local", "close", R"json({"selectionOwner":"active-room",
                      "target":{"slotId":"local"}})json")}));
        auto& exits = document["definitions"]["rooms"][1]["exits"];
        exits[0]["condition"] = parse(R"json({"kind":"always"})json");
    });
    player.start();
    const auto picture = [&](const char* stage = "shared") {
        return shown(*player.published, stage);
    };
    const auto navigate = [&](const char* exit) {
        player.send(core::NavigateRoomInput{make_id<core::RoomExitIdTag>(exit)});
    };
    const auto baseline = [&] {
        return player.state()
            .inherited_stage_cameras()
            .at(make_id<core::StageIdTag>("shared"))
            .value.camera.terminal.back()
            .text();
    };
    CHECK(picture() == "wide wide wide");

    player.play("shot");
    CHECK(picture() == "side close wide");
    CHECK(baseline() == "wide");
    const auto snapshot = player.published;
    const auto& stage = mounted(*snapshot, "shared");
    const auto* listening = core::default_listening_output(*snapshot, stage.key);
    REQUIRE(listening);
    CHECK(std::ranges::find(stage.nodes, listening->camera, &core::MountedStageNode::occurrence)
              ->key.address == camera("close"));
    // Every view shares the gaze target of the elected viewport, whatever Camera draws it.
    auto evaluated = core::evaluate_stage(stage, snapshot->desired, {}, {});
    REQUIRE(evaluated);
    const auto gaze = [&](const core::MountedStage& shown_stage, const char* drawn_by) {
        const auto node = std::ranges::find_if(
            stage.nodes, [&](const auto& item) { return item.key.address == camera(drawn_by); });
        return core::model_pose_target_context(shown_stage, evaluated.value(),
                                               stage.nodes.front().occurrence, node->occurrence)
            .active_camera;
    };
    CHECK(gaze(stage, "side") == std::optional{Vec3{5, 0, 0}});
    CHECK(gaze(stage, "wide") == std::optional{Vec3{5, 0, 0}});
    // With the primary viewport hidden, the inset decides.
    auto hidden = stage;
    std::get<core::ViewportOutput>(hidden.outputs[1].target).visible = false;
    CHECK(gaze(hidden, "side") == std::optional{Vec3{0, 0, 0}});

    player.send(core::ContinueInput{});
    player.send(core::AdvanceTimeInput{std::chrono::milliseconds{1}});
    CHECK(picture() == "side wide wide");
    player.send(core::ContinueInput{});
    player.send(core::AdvanceTimeInput{std::chrono::milliseconds{1}});
    CHECK(picture() == "wide wide wide");
    CHECK(player.state().stage_cameras().empty());

    player.play("hud-shot");
    CHECK(picture("hud") == "wide side wide");
    CHECK(picture("local") == "wide close wide");

    // The visit layer yields on departure. The continuous one outranks the Hall mount Camera, which
    // still becomes the baseline.
    player.play("linger");
    CHECK(picture() == "wide wide wide");
    navigate("north-exit");
    CHECK(picture() == "wide close wide");
    CHECK(baseline() == "side");
    CHECK(picture("local") == "wide wide wide");
    CHECK(picture("hud") == "wide side wide");
    player.play("forget");
    CHECK(picture() == "wide side wide");
}

TEST_CASE("Resetting continuity ends a continuous Camera Selection", "[spatial][camera]")
{
    const bool reset = GENERATE(false, true);
    Player player([&](auto& document) {
        stages(document);
        document["stages"][document["stages"].size() - 3]["nodes"][0]["controller"] =
            parse(R"json({"script":{"kind":"script","id":"rig-controller"}})json");
        document["resources"]["scripts"].push_back(parse(
            R"json({"id":"rig-controller","source":{"kind":"inline-lua","source":"return {}"}})json"));
        add_scene(document, "linger",
                  steps({cue("stay", "close", R"json({"selectionOwner":"continuous"})json")}));
        auto& exit = document["definitions"]["rooms"][1]["exits"][0];
        exit["condition"] = parse(R"json({"kind":"always"})json");
        exit["transition"] = parse(R"json({"kind":"cut","durationMs":0,"color":null,
            "skippable":true})json");
        exit["transition"]["resetContinuous"] = reset;
    });
    player.start();
    player.play("linger");
    player.send(core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit")});
    CHECK(winner(player.state()) == (reset ? "" : "close"));
}

TEST_CASE("An isolated Scene selects Cameras on its own mount of a continuous Stage",
          "[spatial][camera][runtime]")
{
    Player player([](auto& document) {
        stages(document);
        document["entrypoint"] =
            parse(R"json({"kind":"scene","scene":{"kind":"scene","id":"away"}})json");
        add_scene(document, "away",
                  steps({cue("own", "close", R"json({"owner":"invocation"})json"), pause("hold")}),
                  R"json({"kind":"staged-room","room":{"kind":"room","id":"start"}})json");
        document["definitions"]["scenes"][1]["terminal"] =
            parse(R"json({"kind":"complete-game"})json");
    });
    player.send(core::StartRuntimeInput{});
    player.send(core::AdvanceTimeInput{std::chrono::milliseconds{1}});
    // The staged Room is a private mount, not the continuous one.
    const auto& state = player.state();
    REQUIRE(state.stage_cameras().size() == 1);
    CHECK(std::holds_alternative<core::ScenePresentationOwner>(
        state.stage_cameras().begin()->first.mount.owner));
    CHECK(winner(state).empty());
}

TEST_CASE("An inherited child of an isolated Scene cannot reach the Room's continuous Stage",
          "[spatial][camera][runtime]")
{
    Player player([](auto& document) {
        stages(document);
        document["stages"][document["stages"].size() - 3]["nodes"][0]["controller"] =
            parse(R"json({"script":{"kind":"script","id":"rig-controller"}})json");
        document["resources"]["scripts"].push_back(parse(
            R"json({"id":"rig-controller","source":{"kind":"inline-lua","source":"return {}"}})json"));
        add_scene(document, "away",
                  steps({pause("hold"), parse(R"json({"id":"call","kind":"call-scene",
                      "autosaveSafePoint":false,"inputs":[],
                      "scene":{"kind":"scene","id":"escape"}})json")}),
                  R"json({"kind":"staged-room","room":{"kind":"room","id":"start"}})json");
        add_scene(document, "escape", steps({cue("reach", "close")}));
    });
    player.start();
    player.play("away");
    core::Diagnostics reported;
    for (core::RuntimeInputMessage input :
         {core::RuntimeInputMessage{core::ContinueInput{}},
          core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{1}}}}) {
        const auto result = player.fixture.session->dispatch(input);
        reported.insert(reported.end(), result.diagnostics.begin(), result.diagnostics.end());
    }
    REQUIRE_FALSE(reported.empty());
    CHECK(reported.front().code == "execution.scene_continuous_stage_isolated");
    CHECK(player.state().stage_cameras().empty());
}

TEST_CASE("Loading rejects a Camera cue that can never run", "[spatial][camera][compiled-project]")
{
    const char* inherited = R"json({"kind":"inherited"})json";
    const char* staged = R"json({"kind":"staged-room","room":{"kind":"room","id":"start"}})json";
    const char* owner = "spatial.invalid_camera_selection_owner";
    struct Row {
        const char* fields;
        const char* code; // Empty when any code will do, null when the cue is valid.
        const char* stage;
    };
    const auto row = GENERATE_COPY(values<Row>({
        {"{}", nullptr, inherited},
        {R"json({"selectionOwner":"continuous"})json", nullptr, inherited},
        {R"json({"owner":"invocation","selectionOwner":"active-room"})json", nullptr, inherited},
        {R"json({"target":{"slotId":"shared","output":"shared-feed"}})json", nullptr, inherited},
        {R"json({"target":{"slotId":"lua-mounted"}})json", nullptr, inherited},
        {R"json({"selectionOwner":"runtime-session"})json", owner, inherited},
        {R"json({"owner":"runtime-session","selectionOwner":"active-room",
                 "target":{"slotId":"hud"}})json",
         owner, inherited},
        {R"json({"owner":"runtime-session","selectionOwner":"continuous",
                 "target":{"slotId":"hud"}})json",
         owner, inherited},
        {R"json({"selectionOwner":"continuous","target":{"slotId":"local"}})json", owner,
         inherited},
        {R"json({"selectionOwner":"continuous"})json", owner, staged},
        {R"json({"owner":"invocation","selectionOwner":"active-room"})json", owner, staged},
        {"{}", "execution.scene_continuous_stage_isolated", staged},
        {R"json({"target":{"slotId":"shared","output":"gone"}})json",
         "spatial.invalid_camera_selection_output", inherited},
        {R"json({"camera":{"compositionInstances":[],"terminal":["rig","prop"]}})json",
         "spatial.invalid_camera_selection", inherited},
        {R"json({"camera":{"compositionInstances":[["rig"]],"terminal":["wide"]}})json", "",
         inherited},
        {R"json({"clear":true})json", "", inherited},
        {R"json({"durationMs":100,"easing":"ease-in","await":true})json", nullptr, inherited},
        {R"json({"durationMs":-1})json", "", inherited},
        {R"json({"easing":"bounce"})json", "", inherited},
    }));
    CAPTURE(row.fields);
    auto document = load_document("comprehensive.json");
    stages(document);
    add_scene(document, "cue", steps({cue("select", "wide", row.fields)}), row.stage);
    const auto decoded = core::decode_compiled_project(document, "stage-camera.json");
    if (!row.code) {
        for (const auto& item : decoded ? core::Diagnostics{} : decoded.error())
            UNSCOPED_INFO(item.code << ": " << item.message);
        CHECK(decoded);
        return;
    }
    REQUIRE_FALSE(decoded);
    CHECK(std::ranges::any_of(decoded.error(), [&](const auto& item) {
        return std::string_view{row.code}.empty() || item.code == row.code;
    }));
}

TEST_CASE("A Scene Camera cue commits at the start and blends only a picture that changes",
          "[spatial][camera][runtime]")
{
    Player player([](auto& document) {
        stages(document);
        auto& shared = document["stages"][document["stages"].size() - 3];
        shared["outputs"][2]["target"]["visible"] = false;
        shared["nodes"][0]["controller"] =
            parse(R"json({"script":{"kind":"script","id":"rig-controller"}})json");
        document["resources"]["scripts"].push_back(parse(
            R"json({"id":"rig-controller","source":{"kind":"inline-lua","source":"return {}"}})json"));
        add_scene(
            document, "shot",
            steps({pause("ready"),
                   cue("hidden", "close", R"json({"target":{"slotId":"shared","output":"inset"},
                       "durationMs":500,"await":true})json"),
                   pause("covered"), cue("frame", "close", R"json({"durationMs":500})json"),
                   cue("same", "close", R"json({"durationMs":500,"await":true})json"),
                   pause("framed"),
                   cue("feed", "side", R"json({"target":{"slotId":"shared","output":"shared-feed"},
                       "durationMs":300,"clock":"unscaled","easing":"ease-out"})json"),
                   pause("fed"), cue("release", nullptr, R"json({"durationMs":800,"await":true,
                       "skippable":false})json"),
                   pause("last")}));
    });
    player.start();
    const auto blends = [&] {
        std::vector<core::CameraSelectionOperation> result;
        for (const auto& operation : player.fixture.presentation.presentation_operations)
            if (const auto* blend = operation.template get_if<core::CameraSelectionOperation>())
                result.push_back(*blend);
        return result;
    };
    const auto proceed = [&] {
        player.send(core::ContinueInput{});
        player.send(core::AdvanceTimeInput{std::chrono::milliseconds{1}});
    };
    const auto can_save = [&] {
        return player.fixture.session->checkpoint_service().readiness().can_capture();
    };
    player.play("shot");
    // Nothing shows the inset, so its new Camera neither blends nor waits.
    proceed();
    CHECK(shown(*player.published) == "wide wide close");
    CHECK(blends().empty());
    REQUIRE(player.state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(*player.state().blocker()));

    proceed();
    CHECK(shown(*player.published) == "wide close close");
    REQUIRE(blends().size() == 1); // The repeated selection is idle.
    CHECK(blends()[0].target == core::StageOutputOperationTarget{shared_mount(), 1});
    CHECK_FALSE(blends()[0].completion);
    CHECK(can_save());

    proceed();
    REQUIRE(blends().size() == 2);
    CHECK(blends()[1].target.output == 0);
    CHECK(blends()[1].common.clock == core::LayoutClockDomain::UnscaledPresentation);
    CHECK(blends()[1].common.easing == core::PresentationEasing::EaseOut);
    CHECK(can_save());

    // An awaited clear commits the Camera underneath and holds the Scene.
    proceed();
    REQUIRE(blends().size() == 3);
    const auto release = blends()[2];
    CHECK(shown(*player.published) == "side wide close");
    CHECK_FALSE(release.common.skippable);
    CHECK_FALSE(can_save());
    REQUIRE(release.completion);
    player.send(core::CompletePresentationInput{release.common.id, release.completion->owner,
                                                release.completion->blocker});
    CHECK(can_save());
}

namespace stage_camera_tests {
static constexpr const char* query_helpers = R"lua(
    local stages = noveltea.stages
    local room = {owner='active-room', slot_id='shared'}
    local direct = {owner='continuous', stage_id='shared'}
    local calling = {owner='invocation', slot_id='shared'}
    local hud = {owner='runtime-session', slot_id='hud'}
    local function eq(actual, expected)
        assert(actual == expected, tostring(actual) .. ' is not ' .. tostring(expected))
    end
    local function near(v, x, y, z)
        assert(math.abs(v.x - x) < 1e-3 and math.abs(v.y - y) < 1e-3 and math.abs(v.z - z) < 1e-3,
            v.x .. ' ' .. v.y .. ' ' .. v.z)
    end
    local function refused(value, err)
        assert(value == nil and type(err) == 'string' and #err > 0, tostring(value))
    end
)lua";

static void query(Player& player, const std::string& source)
{
    const auto run = execute_session_lua(player.fixture, query_helpers + source, "stage-query");
    if (!run)
        FAIL(run.error().message);
}

// Lets a test drive `rig` and its Cameras through the Controller of `shared`.
static void controlled(jsoncons::json& document)
{
    document["stages"][document["stages"].size() - 3]["nodes"][0]["controller"] =
        parse(R"json({"script":{"kind":"script","id":"rig-controller"}})json");
    document["resources"]["scripts"].push_back(parse(
        R"json({"id":"rig-controller","source":{"kind":"inline-lua","source":"return {}"}})json"));
}
} // namespace stage_camera_tests

TEST_CASE("The Lua Stage mount selector is a closed union", "[spatial][runtime][lua]")
{
    Player player([](auto& document) {
        stages(document);
        document["compositions"] =
            parse(R"json([{"id":"badge","inputs":{},"nodes":[{"id":"inner"}]}])json");
        document["stages"][document["stages"].size() - 3]["nodes"].push_back(
            parse(R"json({"id":"badge","composition":{"kind":"composition","id":"badge"}})json"));
    });
    player.start();
    query(player, R"lua(
        -- A Room alias and its continuous Stage are one mount.
        eq(stages.get_camera(room), 'rig/wide')
        eq(stages.get_camera(direct), 'rig/wide')
        eq(stages.get_camera(hud), 'rig/wide')
        eq(stages.get_camera({owner='active-room', slot_id='local'}), 'rig/wide')

        for _, mount in ipairs({
            {}, {slot_id='shared'}, {owner='active-room'}, {owner='continuous'},
            {owner='active-room', stage_id='shared'}, {owner='continuous', slot_id='shared'},
            {owner='active-room', slot_id='shared', stage_id='shared'},
            {owner='continuous', slot_id='shared', stage_id='shared'},
            {owner='active-room', slot_id='shared', room='start'},
            {owner='active-room', slot_id='shared', 1},
            {owner='current-room', slot_id='shared'}, {owner='room', slot_id='shared'},
            {owner=1, slot_id='shared'}, {owner='active-room', slot_id=1},
            {owner='continuous', stage_id=true}, {owner='active-room', slot_id=''},
            -- Well formed, but nothing is mounted there.
            {owner='active-room', slot_id='absent'}, {owner='runtime-session', slot_id='shared'},
            {owner='continuous', stage_id='local'}, {owner='continuous', stage_id='absent'},
            calling,
        }) do
            refused(stages.get_camera(mount))
            refused(stages.get_transform(mount, 'rig/wide'))
            refused(stages.get_camera_lens(mount, 'rig/wide'))
        end
        for _, mount in ipairs({'shared', 5, true}) do
            refused(stages.get_camera(mount))
        end
        refused(stages.get_camera())

        for _, output in ipairs({'absent', '', 5, {}}) do
            refused(stages.get_camera(room, output))
        end
        for _, path in ipairs({'', 'rig/', 'absent', 'wide', 'badge/inner', 5, {}}) do
            refused(stages.get_transform(room, path))
            refused(stages.get_camera_lens(room, path))
        end
        assert(stages.get_transform(room, 'badge'))
        refused(stages.get_transform(room))
        refused(stages.get_camera_lens(room, 'rig/prop'))
    )lua");
}

TEST_CASE("Lua Stage queries read the committed publication", "[spatial][runtime][lua]")
{
    const auto run = [] {
        Player player([](auto& document) {
            stages(document);
            controlled(document);
            auto turn = parse(R"json({"kind":"set-stage-transform","id":"turn",
                "owner":"active-room","target":{"slotId":"shared",
                "address":{"compositionInstances":[],"terminal":["rig","prop"]}},
                "set":{"position":[1,2,3],"rotationDeg":[10,200,-30],"scale":[2,2,2]},
                "clear":[],"resetAll":false,"durationMs":500,"easing":"linear","clock":"gameplay",
                "skippable":true,"await":false})json");
            auto zoom = turn;
            zoom["id"] = "zoom";
            zoom["kind"] = "set-camera-lens";
            zoom["target"]["address"]["terminal"][1] = "close";
            zoom["set"] = parse(R"json({"fovDeg":28})json");
            zoom["clear"] = false;
            zoom.erase("resetAll");
            add_scene(document, "shot",
                      steps({cue("frame", "close", R"json({"durationMs":500})json"),
                             cue("feed", "side", R"json({"selectionOwner":"active-room",
                                 "target":{"slotId":"shared","output":"shared-feed"}})json"),
                             turn, zoom, pause("hold")}));
        });
        player.start();
        query(player, R"lua(
            local first = stages.get_transform(room, 'rig/close')
            near(first.position, 5, 0, 0)
            near(first.rotation_deg, 0, 0, 0)
            near(first.scale, 1, 1, 1)
            -- The table is a copy.
            first.position.x, first.scale = 99, nil
            near(stages.get_transform(room, 'rig/close').position, 5, 0, 0)
            local lens = stages.get_camera_lens(room, 'rig/close')
            eq(lens.fov_deg, 30)
            lens.fov_deg = 1
            eq(stages.get_camera_lens(direct, 'rig/close').fov_deg, 30)
            -- A queued mount is not published yet.
            assert(stages.mount('fresh', 'hud', {owner='session'}))
            refused(stages.get_camera({owner='runtime-session', slot_id='fresh'}))
        )lua");
        player.send(core::AdvanceTimeInput{std::chrono::milliseconds{1}});
        query(player,
              "eq(stages.get_camera({owner='runtime-session', slot_id='fresh'}), 'rig/wide')");

        // The easings are still running, and the queries already see where they land.
        player.play("shot");
        query(player, R"lua(
            for _, mount in ipairs({room, direct, calling}) do
                eq(stages.get_camera(mount), 'rig/close')
                eq(stages.get_camera(mount, 'view'), 'rig/close')
                eq(stages.get_camera(mount, 'inset'), 'rig/wide')
                eq(stages.get_camera(mount, 'shared-feed'), 'rig/side')
                local moved = stages.get_transform(mount, 'rig/prop')
                near(moved.position, 1, 2, 3)
                near(moved.rotation_deg, 10, -160, -30)
                near(moved.scale, 2, 2, 2)
                local lens = stages.get_camera_lens(mount, 'rig/close')
                eq(lens.fov_deg, 28)
                eq(next(lens, next(lens)), nil)
            end
        )lua");
        query(player, "eq(stages.get_camera(hud), 'rig/wide')");
        // Every bit of the angles that Lua sees.
        const auto angles = execute_session_lua(player.fixture, R"lua(
            local r = noveltea.stages.get_transform(
                {owner='continuous', stage_id='shared'}, 'rig/prop').rotation_deg
            error(string.format('%a %a %a', r.x, r.y, r.z), 0))lua",
                                                "angles");
        REQUIRE_FALSE(angles);
        CHECK(angles.error().message.find("0x1.4") != std::string::npos);
        return angles.error().message;
    };
    // Repeating the session gives the same bits.
    CHECK(run() == run());
}

TEST_CASE("Lua Stage queries never leave an isolated Scene", "[spatial][runtime][lua]")
{
    Player player([](auto& document) {
        stages(document);
        controlled(document);
        const auto* staged =
            R"json({"kind":"staged-room","room":{"kind":"room","id":"start"}})json";
        add_scene(document, "away",
                  steps({cue("own", "close", R"json({"owner":"invocation"})json"), pause("hold")}),
                  staged);
        add_scene(document, "void", steps({pause("hold")}), R"json({"kind":"blank","layout":null,
            "background":{"asset":null,"color":null,"fit":"cover","material":null}})json");
    });
    player.start();
    SECTION("a staged Room has its own mount")
    {
        player.play("away");
        query(player, R"lua(
            eq(stages.get_camera(calling), 'rig/close')
            refused(stages.get_camera(direct))
            refused(stages.get_camera(room))
            eq(stages.get_camera(hud), 'rig/wide')
        )lua");
    }
    SECTION("a blank Scene has none")
    {
        player.play("void");
        query(player, R"lua(
            refused(stages.get_camera(calling))
            refused(stages.get_transform(direct, 'rig'))
            refused(stages.get_transform(room, 'rig'))
        )lua");
    }
}

namespace stage_camera_tests {
static jsoncons::json lua_step(const char* id, const std::string& source)
{
    return jsoncons::json::object({{"id", id},
                                   {"kind", "run-lua"},
                                   {"autosaveSafePoint", false},
                                   {"mayYield", true},
                                   {"source", query_helpers + source}});
}

template<class T> static std::vector<T> started(const Player& player)
{
    std::vector<T> result;
    for (const auto& operation : player.fixture.presentation.presentation_operations)
        if (const auto* value = operation.template get_if<T>())
            result.push_back(*value);
    return result;
}

static void run_as(Player& player, runtime::RuntimeCapabilityProfile profile,
                   const std::string& source)
{
    const auto run = execute_session_lua_with_profile(player.fixture, query_helpers + source,
                                                      "stage-command", profile);
    if (!run)
        FAIL(run.error().message);
}

static void ticks(Player& player, int count = 4)
{
    for (int i = 0; i < count; ++i)
        player.send(core::AdvanceTimeInput{std::chrono::milliseconds{1}});
}

// Adds the Session Stage `flat`, a Canvas with a clipped `panel`.
static void canvas(jsoncons::json& document)
{
    document["stages"].insert(document["stages"].array_range().begin(), parse(R"json(
        {"id":"flat","space":"canvas-2d","nodes":[
          {"id":"eye","camera":{"projection":"canvas-2d"}},
          {"id":"panel","compositing":{"clip":{"x":0,"y":0,"width":10,"height":10}},
           "children":[{"id":"item"}]},
          {"id":"free"}]})json"));
    document["sessionStages"].push_back(
        parse(R"json({"slotId":"flat","stage":{"kind":"stage","id":"flat"}})json"));
}
} // namespace stage_camera_tests

TEST_CASE("Lua Stage setters reject every malformed or unreachable change",
          "[spatial][runtime][lua]")
{
    Player player([](auto& document) {
        stages(document);
        canvas(document);
    });
    player.start();
    query(player, R"lua(
        local function rejects(ok, err)
            assert(ok == false and type(err) == 'string' and #err > 0, tostring(ok))
        end
        local session = {selection_owner='runtime-session'}
        local flat = {owner='runtime-session', slot_id='flat'}

        rejects(stages.set_camera({owner='continuous', slot_id='shared'}, 'rig/close'))
        rejects(stages.set_camera(room, 'rig/close')) -- No Scene or Dialogue holds it.
        for _, options in ipairs({
            {selection_owner='invocation'}, {selection_owner='runtime-session'},
            {selection_owner='session'}, {selection_owner=1},
            {selection_owner='active-room', clear=true}, {selection_owner='active-room', reset=true},
            {selection_owner='active-room', output='absent'}, {selection_owner='active-room', output=1},
            {selection_owner='active-room', duration_ms=-1},
            {selection_owner='active-room', duration_ms=1.5},
            {selection_owner='active-room', easing='bounce'},
            {selection_owner='active-room', clock='wall'},
            {selection_owner='active-room', skippable=1}, {selection_owner='active-room', 'view'}, 5,
        }) do
            rejects(stages.set_camera(room, 'rig/close', options))
        end
        rejects(stages.set_camera({owner='active-room', slot_id='local'}, 'rig/close',
            {selection_owner='continuous'}))
        rejects(stages.set_camera(hud, 'rig/close', {selection_owner='active-room'}))
        rejects(stages.set_camera(hud, nil, session))
        rejects(stages.set_camera(hud, nil, {selection_owner='runtime-session', clear=false}))
        for _, path in ipairs({'', 'rig/', 'rig', 'rig/prop', 'absent', 5}) do
            rejects(stages.set_camera(hud, path, session))
        end

        local at = {x=1, y=2, z=3}
        for _, case in ipairs({
            {nil}, {{}}, {nil, {clear={}}}, {nil, {reset=false}}, {5}, {{position={x=1, y=2}}},
            {{pivot=at}}, {{position=at}, {reset_all=true}}, {{position=at}, {reset=1}},
            {{position=at}, {clear='scale'}}, {{position=at}, {clear={'position'}}},
            {{position=at}, {clear={'scale', 'scale'}}}, {{position=at}, {clear={[2]='scale'}}},
            {{position=at}, {clear={'pivot'}}}, {{position=at}, {clear={scale=true}}},
            {{position=at}, {duration=5}}, {{lens={fov_deg=20}}}, {{lens=20}},
            {nil, {clear={'lens'}}}, {{rotation_deg=at, look_at={world_point=at}}},
            {{look_at={}}}, {{look_at={world_point=at, offset=at}}}, {{look_at={node='rig/prop'}}},
            {{look_at={world_point=at, up={x=0, y=0, z=0}}}},
            {{scale={x=-1, y=1, z=1}}, {duration_ms=100}},
        }) do
            rejects(stages.set_transform(room, 'rig/prop', case[1], case[2]))
        end
        for _, path in ipairs({'', 'absent', 5}) do
            rejects(stages.set_transform(room, path, {position=at}))
        end
        for _, case in ipairs({
            {nil}, {nil, {clear=false}}, {{fov_deg=20}, {clear=true}}, {{fov_deg=20}, {reset=true}},
            {{}}, {{zoom=2}}, {{fov_deg=180}}, {{fov_deg=20, zoom=2}}, {nil, {clear={'lens'}}},
        }) do
            rejects(stages.set_camera_lens(room, 'rig/close', case[1], case[2]))
        end
        rejects(stages.set_camera_lens(room, 'rig/prop', {fov_deg=20}))
        rejects(stages.set_camera_lens(room, 'rig/prop', nil, {clear=true}))

        rejects(stages.set_transform(flat, 'free', {rotation_deg={x=1, y=0, z=0}}))
        rejects(stages.set_transform(flat, 'free', {look_at={world_point=at}}))
        rejects(stages.set_transform(flat, 'panel', {rotation_deg={x=0, y=0, z=90}},
            {duration_ms=100}))
        rejects(stages.set_camera_lens(flat, 'eye', {fov_deg=20}))

        -- This script cannot yield.
        rejects(stages.set_camera_and_wait(hud, 'rig/close', session))
        rejects(stages.set_transform_and_wait(room, 'rig/prop', {position=at}))
        rejects(stages.set_camera_lens_and_wait(room, 'rig/close', {fov_deg=20}))
    )lua");
    ticks(player);
    CHECK(player.state().stage_desired_state().empty());
    CHECK(player.state().stage_camera_lens_state().empty());
    CHECK(shown(*player.published) == "wide wide wide");
    CHECK(shown(*player.published, "hud") == "wide wide wide");
}

TEST_CASE("Only profiles with Presentation commands set Cameras, transforms and lenses",
          "[spatial][runtime][lua]")
{
    using Profile = runtime::RuntimeCapabilityProfile;
    Player player([](auto& document) {
        stages(document);
        // A suspended Scene script, which another profile must not wait for.
        add_scene(document, "busy", steps({lua_step("wait", R"lua(
            assert(stages.set_camera_lens_and_wait(room, 'rig/side', {fov_deg=20},
                {duration_ms=900})))lua")}));
        controlled(document);
    });
    player.start();
    player.play("busy");
    REQUIRE(player.state().blocker());
    REQUIRE(std::holds_alternative<core::ScriptFlowBlocker>(*player.state().blocker()));
    const auto profile =
        GENERATE(Profile::GameplayLayoutEvent, Profile::Tooling, Profile::OnGameReady,
                 Profile::StageControllerActivity, Profile::ShellLayoutEvent);
    const bool writes = profile == Profile::GameplayLayoutEvent || profile == Profile::Tooling;
    CAPTURE(static_cast<int>(profile));
    run_as(player, profile, std::string("local writes = ") + (writes ? "true" : "false") + R"lua(
        local at = {position={x=1, y=0, z=0}}
        eq(stages.set_transform(room, 'rig/prop', at), writes)
        eq(stages.set_camera(room, 'rig/close', {selection_owner='active-room'}), writes)
        eq(stages.set_camera_lens(room, 'rig/close', {fov_deg=20}), writes)
        -- Not even inside a coroutine of its own.
        coroutine.wrap(function()
            local ok, err = stages.set_transform_and_wait(room, 'rig/prop', at, {duration_ms=50})
            assert(ok == false and type(err) == 'string')
        end)()
    )lua");
}

TEST_CASE("Lua Stage changes queue in order, ease and wait like Scene steps",
          "[spatial][runtime][lua]")
{
    Player player([](auto& document) {
        stages(document);
        controlled(document);
        add_scene(document, "shot",
                  steps({pause("ready"), lua_step("change", R"lua(
            local ease = {duration_ms=500, easing='ease-out', clock='unscaled'}
            -- The aim must see the position that is still queued. It turns to -X.
            assert(stages.set_transform(direct, 'rig/prop', {position={x=0, y=0, z=5}}))
            assert(stages.set_transform(room, 'rig/close', {position={x=9, y=0, z=0}},
                {clear={'scale'}}))
            assert(stages.set_transform(room, 'rig/close',
                {look_at={node='rig/prop', offset={x=0, y=0, z=-5}}, lens={fov_deg=28}}, ease))
            -- The queue already lands here, so an equal change does not wait.
            assert(stages.set_transform_and_wait(room, 'rig/prop', {position={x=0, y=0, z=5}},
                ease))
            -- Hidden and repeated selections do not wait either.
            assert(stages.set_camera_and_wait(room, 'rig/side',
                {output='inset', selection_owner='active-room', duration_ms=500}))
            assert(stages.set_camera_and_wait(room, 'rig/close', {duration_ms=700}))
            near(stages.get_transform(room, 'rig/close').rotation_deg, 0, 90, 0)
            eq(stages.get_camera(calling), 'rig/close')
            assert(stages.set_camera_and_wait(calling, 'rig/close', {duration_ms=700}))
            -- Reset leaves the lens alone.
            assert(stages.set_transform(room, 'rig/close', nil, {reset=true}))
            assert(stages.set_camera_and_wait(room, nil, {clear=true, duration_ms=800}))
        )lua"),
                         pause("last")}));
        document["stages"][document["stages"].size() - 3]["outputs"][2]["target"]["visible"] =
            false;
    });
    player.start();
    player.play("shot");
    player.send(core::ContinueInput{});
    ticks(player, 8);

    const auto moves = started<core::DirectTransformOperation>(player);
    REQUIRE(moves.size() == 1);
    CHECK(moves[0].write.set ==
          std::set{core::StageNodeChannel::Rotation, core::StageNodeChannel::Lens});
    CHECK(moves[0].common.clock == core::LayoutClockDomain::UnscaledPresentation);
    CHECK(moves[0].common.easing == core::PresentationEasing::EaseOut);
    CHECK_FALSE(moves[0].completion);
    auto blends = started<core::CameraSelectionOperation>(player);
    REQUIRE(blends.size() == 1);
    REQUIRE(blends[0].completion);
    CHECK(shown(*player.published) == "wide close side");
    CHECK_FALSE(player.fixture.session->checkpoint_service().readiness().can_capture());
    player.send(core::CompletePresentationInput{blends[0].common.id, blends[0].completion->owner,
                                                blends[0].completion->blocker});
    ticks(player);

    blends = started<core::CameraSelectionOperation>(player);
    REQUIRE(blends.size() == 2);
    REQUIRE(blends[1].completion);
    CHECK(shown(*player.published) == "wide wide side");
    query(player, R"lua(
        near(stages.get_transform(room, 'rig/close').position, 5, 0, 0)
        eq(stages.get_camera_lens(room, 'rig/close').fov_deg, 28)
    )lua");
    player.send(core::CompletePresentationInput{blends[1].common.id, blends[1].completion->owner,
                                                blends[1].completion->blocker});
    REQUIRE(player.state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(*player.state().blocker()));
}

TEST_CASE("A Lua Stage wait is released exactly once", "[spatial][runtime][lua]")
{
    const std::string change = GENERATE(
        as<std::string>{}, "stages.set_camera_and_wait(room, 'rig/close', {duration_ms=700})",
        "stages.set_transform_and_wait(room, 'rig/prop', {position={x=1, y=0, z=0}}, "
        "{duration_ms=700})",
        "stages.set_camera_lens_and_wait(room, 'rig/close', {fov_deg=20}, {duration_ms=700})");
    CAPTURE(change);
    Player player([&](auto& document) {
        stages(document);
        controlled(document);
        // Every release moves the hud once more.
        add_scene(document, "shot",
                  steps({pause("ready"), lua_step("change", "assert(" + change + R"lua()
            local count = stages.get_transform(hud, 'rig/prop').position
            count.x = count.x + 1
            assert(stages.set_transform(hud, 'rig/prop', {position=count}))
        )lua"),
                         pause("last")}));
    });
    player.start();
    player.play("shot");
    const auto finish = [&] {
        const auto& operation = player.fixture.presentation.presentation_operations.back();
        return std::visit(
            [&](const auto& value) -> std::optional<core::CompletePresentationInput> {
                if constexpr (requires { value.completion->owner; })
                    if (value.completion)
                        return core::CompletePresentationInput{
                            value.common.id, value.completion->owner, value.completion->blocker};
                return std::nullopt;
            },
            operation.value);
    };
    const auto released = [&](int count) {
        ticks(player);
        query(player, "eq(stages.get_transform(hud, 'rig/prop').position.x, " +
                          std::to_string(count) + ")");
    };
    SECTION("completion or replacement")
    {
        player.send(core::ContinueInput{});
        released(0);
        const auto input = finish();
        REQUIRE(input);
        player.send(*input);
        released(1);
        // A second fact for the same operation is stale.
        (void)dispatch_settled(*player.fixture.session, *input);
        released(1);
    }
    SECTION("Skip")
    {
        player.send(core::FastForwardInput{});
        CHECK(player.fixture.presentation.presentation_operations.empty());
        released(1);
    }
    SECTION("a refused picture")
    {
        player.fixture.presentation.defer_operation_publication = true;
        player.send(core::ContinueInput{});
        const auto input = finish();
        REQUIRE(input);
        REQUIRE(player.fixture.session->settle_presentation_publication(input->operation, false));
        player.fixture.presentation.defer_operation_publication = false;
        released(0); // Cancelled, like every other wait on a refused picture.
        CHECK(player.state().stage_desired_state().empty());
    }
    SECTION("the owner ends")
    {
        player.send(core::ContinueInput{});
        const auto input = finish();
        REQUIRE(input);
        player.send(core::StopRuntimeInput{});
        (void)dispatch_settled(*player.fixture.session, *input);
        CHECK_FALSE(player.state().blocker());
    }
}

TEST_CASE("A Lua read-modify-write of a mounted Stage replays with the same bits",
          "[spatial][runtime][lua]")
{
    const auto run = [] {
        Player player([](auto& document) {
            stages(document);
            controlled(document);
            add_scene(document, "shot",
                      steps({lua_step("turn", R"lua(
                for _ = 1, 5 do
                    local pose = stages.get_transform(room, 'rig/close')
                    local lens = stages.get_camera_lens(room, 'rig/close')
                    pose.rotation_deg.x = pose.rotation_deg.x + 23
                    pose.rotation_deg.y = pose.rotation_deg.y + 71
                    pose.position.z = pose.position.z / 3 + 1
                    lens.fov_deg = lens.fov_deg * 1.1
                    pose.lens = lens
                    assert(stages.set_transform_and_wait(room, 'rig/close', pose, {duration_ms=50}))
                end
            )lua"),
                             pause("last")}));
        });
        player.start();
        player.play("shot");
        for (std::size_t i = 0; i < 5; ++i) {
            const auto moves = started<core::DirectTransformOperation>(player);
            REQUIRE(moves.size() == i + 1);
            REQUIRE(moves[i].completion);
            player.send(core::CompletePresentationInput{
                moves[i].common.id, moves[i].completion->owner, moves[i].completion->blocker});
            ticks(player);
        }
        const auto pose = execute_session_lua(player.fixture, R"lua(
            local mount = {owner='continuous', stage_id='shared'}
            local p = noveltea.stages.get_transform(mount, 'rig/close')
            local r = p.rotation_deg
            error(string.format('%a %a %a %a %a', r.x, r.y, r.z, p.position.z,
                noveltea.stages.get_camera_lens(mount, 'rig/close').fov_deg), 0))lua",
                                              "pose");
        REQUIRE_FALSE(pose);
        return pose.error().message;
    };
    CHECK(run() == run());
}

TEST_CASE("A directly started Dialogue holds the Camera that its scripts select",
          "[spatial][runtime][lua]")
{
    Player player([](auto& document) {
        stages(document);
        controlled(document);
    });
    player.start();
    const auto dialogue = make_id<core::DialogueIdTag>("intro");
    const auto& rig = mounted(*player.published, "shared").nodes.front();
    player.send(core::ControllerCommandBatchInput{
        rig.occurrence,
        rig.key,
        {core::ControllerTransition{core::ControllerStartTransient{dialogue}}}});
    ticks(player);
    REQUIRE_FALSE(player.state().flow_stack().empty());
    REQUIRE(std::holds_alternative<core::DialogueFrame>(player.state().flow_stack().back()));
    query(player, "assert(stages.set_camera(calling, 'rig/close'))");
    ticks(player);
    CHECK(shown(*player.published) == "wide close wide");
    const auto& selections = player.state().stage_cameras();
    REQUIRE(selections.size() == 1);
    CHECK(std::holds_alternative<core::DialoguePresentationOwner>(
        selections.begin()->first.selection_owner));
}

TEST_CASE("A running Camera blend survives Save and is never restored half done",
          "[spatial][camera][runtime][rollback]")
{
    const auto line = [](const char* id) {
        auto result = parse(R"json({"kind":"show-text","text":{"markup":"plain",
            "source":{"kind":"inline","text":"Line"}},"speaker":null,"autosaveSafePoint":false,
            "wait":"input"})json");
        result["id"] = id;
        return result;
    };
    Player player([&](auto& document) {
        stages(document);
        controlled(document);
        add_scene(document, "shot",
                  steps({line("first"), cue("frame", "close", R"json({"durationMs":500})json"),
                         lua_step("ease", R"lua(
                assert(stages.set_transform(room, 'rig/prop', {position={x=1, y=2, z=3}},
                    {duration_ms=500}))
                assert(stages.set_camera_lens(room, 'rig/close', {fov_deg=20}, {duration_ms=500}))
            )lua"),
                         line("second"), cue("hold", "side", R"json({"durationMs":500,"await":true,
                             "skippable":false})json"),
                         line("third")}));
    });
    using Blend = core::CameraSelectionOperation;
    using Move = core::DirectTransformOperation;
    const auto saved = [&](const core::SessionState& state) {
        const auto save = core::make_save_state(player.fixture.project, state);
        REQUIRE(save);
        const auto text = core::encode_save_state_text(player.fixture.project, save.value());
        REQUIRE(text);
        return text.value();
    };
    const auto settle = [&](std::size_t entries) {
        const auto depth = [&] {
            return player.fixture.session->checkpoint_service().rollback_history().backward_depth();
        };
        for (int i = 0; i < 16 && depth() < entries; ++i)
            ticks(player, 1);
        REQUIRE(depth() >= entries);
    };
    player.start();
    player.play("shot");
    const auto before =
        player.fixture.session->checkpoint_service().rollback_history().backward_depth();
    player.send(core::ContinueInput{});
    settle(before + 1);
    ticks(player); // The script easings start once the blend is published.

    // Everything still runs. Saving changes neither the operations nor the state.
    REQUIRE(started<Blend>(player).size() == 1);
    REQUIRE(started<Move>(player).size() == 2); // The move and the lens.
    const auto live = saved(player.state());
    const auto operations = player.fixture.presentation.presentation_operations.size();
    const auto slot = core::TypedSaveSlotId::manual(1);
    player.send(core::SaveRuntimeInput{slot});
    CHECK(player.fixture.presentation.presentation_operations.size() == operations);
    CHECK(saved(player.state()) == live);

    // A required blend holds the Scene through a Skip until it completes.
    player.send(core::ContinueInput{});
    ticks(player);
    REQUIRE(started<Blend>(player).size() == 2);
    const auto hold = started<Blend>(player).back();
    REQUIRE(hold.completion);
    player.send(core::FastForwardInput{});
    CHECK(started<Blend>(player).size() == 2);
    CHECK_FALSE(player.fixture.session->checkpoint_service().readiness().can_capture());
    player.send(core::CompletePresentationInput{hold.common.id, hold.completion->owner,
                                                hold.completion->blocker});
    ticks(player);
    CHECK(winner(player.state()) == "side");
    const auto end = player.state();

    const auto* target = player.fixture.session->rollback_target(core::RollbackInput{1});
    REQUIRE(target);
    {
        ScriptRuntime runtime;
        REQUIRE(runtime.initialize({&player.fixture.sources}));
        REQUIRE(runtime.execute("function key_label() return 'Key' end", "camera-rollback"));
        prepare_project_scripts(runtime, player.fixture.project);
        RecordingScriptPort scripts{runtime};
        FakePresentationRuntime presentation;
        auto rewound = player.fixture.session->prepare_rollback_candidate(
            target->id, scripts, presentation, player.fixture.saves);
        REQUIRE(rewound);
        const auto initial = rewound.value()->publish_initial_state();
        for (const auto& item : initial.diagnostics)
            UNSCOPED_INFO(item.code << ": " << item.message);
        REQUIRE(initial.diagnostics.empty());
        CHECK(winner(rewound.value()->presentation_state()) == "close");
        CHECK(presentation.presentation_operations.empty());

        // Replay runs the same inputs at another frame rate and ends in the same state.
        const auto send = [&](core::RuntimeInputMessage input) {
            const auto result = dispatch_settled(*rewound.value(), std::move(input));
            for (const auto& item : result.diagnostics)
                UNSCOPED_INFO(item.code << ": " << item.message);
            REQUIRE(result.diagnostics.empty());
        };
        send(core::ReplayPlaybackInput{});
        send(core::ContinueInput{});
        send(core::AdvanceTimeInput{std::chrono::milliseconds{33}});
        REQUIRE(presentation.presentation_operations.size() == 1);
        const auto* again = presentation.presentation_operations.front().get_if<Blend>();
        REQUIRE(again);
        REQUIRE(again->completion);
        send(core::CompletePresentationInput{again->common.id, again->completion->owner,
                                             again->completion->blocker});
        send(core::AdvanceTimeInput{std::chrono::milliseconds{33}});
        send(core::EndPlaybackInput{});
        const auto& replayed = rewound.value()->presentation_state();
        CHECK(winner(replayed) == winner(end));
        CHECK(replayed.stage_desired_state() == end.stage_desired_state());
        CHECK(replayed.stage_camera_lens_state() == end.stage_camera_lens_state());
    }

    // The Scene ends and takes its selection along. The transform and lens stay on the mount.
    player.send(core::ContinueInput{});
    ticks(player);
    CHECK(winner(player.state()).empty());
    CHECK(shown(*player.published) == "wide wide wide");
    CHECK(player.state().stage_desired_state().size() == 1);
    CHECK(player.state().stage_camera_lens_state().size() == 1);

    // Load shows the chosen Camera at once.
    player.fixture.presentation.presentation_operations.clear();
    commit_load_candidate(player.fixture, slot);
    CHECK(winner(player.state()) == "close");
    CHECK(player.fixture.presentation.presentation_operations.empty());
}

} // namespace noveltea::script::test
