#include "../support/json_catch_string_makers.hpp"
#include <noveltea/core/compiled_project_codec.hpp>
#include <noveltea/core/flow_executor.hpp>
#include <noveltea/core/layout_policies.hpp>
#include <noveltea/core/message_realization.hpp>
#include <noveltea/core/property_resolver.hpp>
#include <noveltea/presentation/room_presentation.hpp>
#include <noveltea/presentation/runtime_presentation.hpp>
#include <noveltea/presentation/room_stage_projection.hpp>
#include <noveltea/core/spatial_stage.hpp>
#include <noveltea/core/save_state.hpp>
#include <noveltea/core/save_state_codec.hpp>
#include <noveltea/runtime/runtime_world.hpp>
#include "runtime_test_services.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>

#include <chrono>
#include <algorithm>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

using namespace noveltea::core;
namespace compiled = noveltea::core::compiled;
namespace test_support = noveltea::test_support;
using noveltea::runtime::RuntimeWorld;
using namespace std::chrono_literals;

namespace {
template<class Id> Id id(std::string value)
{
    auto result = Id::create(std::move(value));
    return std::move(result).value();
}

CompiledProject load_fixture(std::string_view filename,
                             const std::function<void(jsoncons::json&)>& amend = {})
{
    std::ifstream input(std::string(NOVELTEA_SOURCE_DIR) +
                        "/editor/src/renderer/test/fixtures/compiled-project-golden/" +
                        std::string(filename));
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)),
                             std::istreambuf_iterator<char>());
    auto document = noveltea::core::json_access::parse(source).value();

    if (amend)
        amend(document);
    auto decoded = decode_compiled_project(document, std::string(filename));
    REQUIRE(decoded);
    return std::move(decoded).value();
}

SessionState make_state(const CompiledProject& project)
{
    auto result = SessionState::create(project);
    REQUIRE(result);
    return std::move(result).value();
}

void finish_initial_room_transition(FlowExecutor& executor)
{
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::BeforeEnter));
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::CommitRoomSwitch));
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::AfterEnter));
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::Complete));
    REQUIRE(executor.complete_room_transition());
}

DesiredPresentationEnvironment environment(PresentationEnvironmentInstanceId instance,
                                           PresentationOwner owner, const char* stop_key)
{
    return {std::move(instance),
            std::move(owner),
            id<PresentationEnvironmentStopKey>(stop_key),
            std::nullopt,
            id<MaterialId>("sprite-material"),
            {0.0, 0.0, 1.0, 1.0},
            PresentationPlane::WorldOverlay,
            3,
            LayoutClockDomain::Gameplay,
            {0.1, 0.0},
            0.8,
            true};
}

ResolvedRoomPresentation resolve_room(const CompiledProject& project, SessionState& state)
{
    REQUIRE(state.room_visit());
    RuntimeWorld world(project, state);
    RoomPresentationResolver resolver;
    auto resolved = resolver.resolve(
        project, world, state, *state.room_visit(),
        [](const Condition&) { return Result<bool, Diagnostics>::success(true); },
        [&project](const TextSource& source) {
            return Result<std::string, Diagnostics>::success(std::visit(
                [&project](const auto& value) -> std::string {
                    using T = std::decay_t<decltype(value)>;
                    if constexpr (std::is_same_v<T, InlineText>)
                        return value.value;
                    else if constexpr (std::is_same_v<T, MessageRef>) {
                        const MessageRealizer realizer(project.localization());
                        const auto realized =
                            realizer.realize({value.id, project.localization().default_locale});
                        REQUIRE(realized);
                        return std::string(realized->text);
                    } else
                        return value.source;
                },
                source));
        });
    REQUIRE(resolved);
    return std::move(resolved).value().presentation;
}
} // namespace

TEST_CASE("typed session time and logical timers advance deterministically")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);

    auto once = state.start_logical_timer(250ms);
    auto repeating = state.start_logical_timer(100ms, 75ms);
    REQUIRE(once);
    REQUIRE(repeating);
    CHECK_FALSE(state.start_logical_timer(-1ms));
    CHECK_FALSE(state.start_logical_timer(1ms, 0ms));

    REQUIRE(state.advance_time(250ms));
    CHECK(state.play_time() == 250ms);
    REQUIRE(state.logical_timers().size() == 1);
    CHECK(state.logical_timers().front().id == repeating.value());
    CHECK(state.logical_timers().front().remaining == 75ms);
    REQUIRE(state.pending_timer_completions().size() == 2);
    CHECK(state.pending_timer_completions()[0].id == once.value());
    CHECK(state.pending_timer_completions()[0].occurrences == 1);
    CHECK(state.pending_timer_completions()[1].id == repeating.value());
    CHECK(state.pending_timer_completions()[1].occurrences == 3);

    const auto completed = state.take_timer_completions();
    CHECK(completed.size() == 2);
    CHECK(state.pending_timer_completions().empty());
    CHECK(state.cancel_logical_timer(repeating.value()));
    CHECK_FALSE(state.cancel_logical_timer(repeating.value()));
    CHECK_FALSE(state.advance_time(-1ms));
    CHECK(state.play_time() == 250ms);
}

TEST_CASE("save state preserves deterministic random position and excludes gameplay pause")
{
    const auto project = load_fixture("minimal.json");
    auto state = make_state(project);
    state.seed_random(424242);
    REQUIRE(state.next_random_integer(1, 100));
    REQUIRE(state.next_random_integer(1, 100));
    state.set_gameplay_paused(true);

    auto snapshot = make_save_state(project, state);
    REQUIRE(snapshot);
    CHECK(snapshot.value().random_state == state.random_state());

    const auto expected_next = state.next_random_integer(-1000, 1000);
    REQUIRE(expected_next);
    auto restored = test_support::restore_session(project, snapshot.value());
    REQUIRE(restored);
    CHECK_FALSE(restored.value().gameplay_paused());
    auto restored_next = restored.value().next_random_integer(-1000, 1000);
    REQUIRE(restored_next);
    CHECK(restored_next.value() == expected_next.value());

    auto encoded = encode_save_state(project, snapshot.value());
    REQUIRE(encoded);
    CHECK(encoded.value()["randomState"] == snapshot.value().random_state);
    auto missing_random = encoded.value();
    missing_random.erase("randomState");
    CHECK_FALSE(decode_save_state_wire(missing_random, "missing-random-state.json"));
}

TEST_CASE("SaveState persists desired Camera View but no finite interpolation progress")
{
    const auto project = load_fixture("trait-properties-localization.json");
    auto state = make_state(project);
    const auto owner = state.session_presentation_owner();
    const DesiredCameraView desired{owner, {{720.0, 420.0}, 1.75, 8.0}};
    REQUIRE(state.set_camera_view(project, desired));

    auto snapshot = make_save_state(project, state);
    REQUIRE(snapshot);
    REQUIRE(std::ranges::distance(
                stage_features<SavedCameraView>(snapshot.value().stage_features)) == 1);
    CHECK(stage_features<SavedCameraView>(snapshot.value().stage_features).front().view ==
          desired.view);

    auto encoded = encode_save_state(project, snapshot.value());
    REQUIRE(encoded);
    REQUIRE(encoded.value()["presentation"]["stageNodes"].size() == 1);
    const auto& record = encoded.value()["presentation"]["stageNodes"][0];
    CHECK(record["slot"] == "default");
    CHECK(record["address"]["terminal"] == jsoncons::json::array({"camera"}));
    CHECK(record["feature"]["kind"] == "camera");
    CHECK(record["transform"].is_null());
    CHECK_FALSE(encoded.value()["presentation"].contains("cameraViews"));
    auto wrong_address = encoded.value();
    wrong_address["presentation"]["stageNodes"][0]["address"]["terminal"] =
        jsoncons::json::array({"other"});
    CHECK_FALSE(decode_save_state_wire(wrong_address, "mismatched-camera-node.json"));
    CHECK(encoded.value()["presentation"].find("cameraInterpolation") ==
          (encoded.value()["presentation"]).object_range().end());

    auto retired_shape = encoded.value();
    retired_shape["presentation"].erase("stageNodes");
    retired_shape["presentation"]["cameraViews"] = jsoncons::json::array();
    CHECK_FALSE(decode_save_state_wire(retired_shape, "camera-view-retired-shape.json"));

    auto decoded = decode_save_state(project, encoded.value(), "camera-view-save.json");
    REQUIRE(decoded);
    REQUIRE(std::ranges::distance(
                stage_features<SavedCameraView>(decoded.value().stage_features)) == 1);
    CHECK(stage_features<SavedCameraView>(decoded.value().stage_features).front().view ==
          desired.view);

    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    REQUIRE(std::ranges::distance(restored.value().camera_views()) == 1);
    CHECK(restored.value().camera_views().front().view == desired.view);
}

TEST_CASE("Sparse desired Light overrides survive Save V1 and session restoration",
          "[lighting][save]")
{
    const auto project = load_fixture("minimal.json", [](jsoncons::json& document) {
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
            "id":"light-stage","space":"world-3d","nodes":[
                {"id":"camera","camera":{"projection":"perspective-3d"}},
                {"id":"lamp","light":{"kind":"spot","castShadows":true}}
            ]
        })")
                                         .value());
        document["sessionStages"] = noveltea::core::json_access::parse(R"([
            {"slotId":"lighting","stage":{"kind":"stage","id":"light-stage"}}
        ])")
                                        .value();
    });
    auto state = make_state(project);
    const StageNodeKey key{{state.session_presentation_owner(), id<StageMountSlotId>("lighting")},
                           {{}, {id<StageNodeId>("lamp")}}};
    REQUIRE(state.set_stage_node_light(project, key, {.enabled = false, .intensity = 2.5f}));
    REQUIRE(state.set_stage_node_light(project, key, {.range = 12.f}));
    CHECK_FALSE(state.set_stage_node_light(project, key, {.outer_cone_angle_deg = 0.f}));
    CHECK_FALSE(state.set_stage_node_light(project, key, {.ground_color = noveltea::Color{}}));
    const auto expected = state.stage_light_state().at(key);
    CHECK(expected.enabled == false);
    CHECK(expected.intensity == 2.5f);
    CHECK(expected.range == 12.f);
    auto snapshot = make_save_state(project, state);
    REQUIRE(snapshot);
    CHECK(snapshot.value().stage_desired.empty());
    REQUIRE(snapshot.value().stage_lights.size() == 1);
    auto encoded = encode_save_state(project, snapshot.value());
    if (!encoded)
        for (const auto& diagnostic : encoded.error())
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(encoded);
    const auto& records = encoded.value()["presentation"]["stageNodes"];
    const auto record = std::find_if((records).array_range().begin(), (records).array_range().end(),
                                     [](const auto& row) { return row.contains("light"); });
    REQUIRE(record != (records).array_range().end());
    CHECK((*record)["light"] == jsoncons::json(jsoncons::json::object(
                                    {{"enabled", false}, {"intensity", 2.5}, {"range", 12}})));
    CHECK((*record)["transform"].is_null());
    auto decoded = decode_save_state(project, encoded.value(), "light-save.json");
    REQUIRE(decoded);
    CHECK(decoded.value().stage_lights == snapshot.value().stage_lights);
    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    REQUIRE(restored.value().stage_light_state().size() == 1);
    CHECK(restored.value().stage_light_state().begin()->second == expected);
    auto malformed = encoded.value();
    const auto index = static_cast<std::size_t>(record - (records).array_range().begin());
    malformed["presentation"]["stageNodes"][index]["light"] = jsoncons::json::object();
    CHECK_FALSE(decode_save_state_wire(malformed, "empty-light.json"));
    malformed = encoded.value();
    malformed["presentation"]["stageNodes"][index]["light"]["range"] = 0;
    CHECK_FALSE(decode_save_state_wire(malformed, "invalid-light.json"));
    REQUIRE(state.set_stage_node_light(project, key, {}));
    CHECK(state.stage_light_state().empty());
}

TEST_CASE("Sparse desired Compositing and Deformation values survive Save V1 beside Light",
          "[compositing][deformation][save]")
{
    const auto project = load_fixture("minimal.json", [](jsoncons::json& document) {
        document["resources"]["assets"].push_back(noveltea::core::json_access::parse(R"({
            "aliases":[],"id":"weights","kind":"image","path":"assets/images/weights.png",
            "sampling":"linear","width":4,"height":4
        })")
                                                      .value());
        document["resources"]["assets"].push_back(noveltea::core::json_access::parse(R"({
            "aliases":[],"id":"hum","kind":"audio","path":"assets/audio/hum.ogg"
        })")
                                                      .value());
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
            "id":"effect-stage","space":"canvas-2d","nodes":[
                {"id":"group","flatten":true,
                 "flattenBounds":{"x":0,"y":0,"width":10,"height":10},
                 "gridMesh":{"columns":4,"rows":4},
                 "compositing":{"blurRadius":8,"emission":{"strength":3}},
                 "deformation":{"kind":"sway","amplitude":5},
                 "audioSource":{"asset":{"kind":"asset","id":"hum"},"playback":"loop","gain":0.5}},
                {"id":"jaw","flatten":true,
                 "flattenBounds":{"x":0,"y":0,"width":10,"height":10},
                 "gridMesh":{"columns":4,"rows":4},
                 "deformation":{"kind":"weightedTransform",
                                "influence":{"image":{"kind":"asset","id":"weights"}},
                                "r":{"rotation":3},"g":{"pivot":[0,1]}}},
                {"id":"plain"}
            ]
        })")
                                         .value());
        document["sessionStages"] = noveltea::core::json_access::parse(R"([
            {"slotId":"effects","stage":{"kind":"stage","id":"effect-stage"}}
        ])")
                                        .value();
    });
    auto state = make_state(project);
    const StageMountKey mount{state.session_presentation_owner(), id<StageMountSlotId>("effects")};
    const StageNodeKey key{mount, {{}, {id<StageNodeId>("group")}}};
    const StageNodeKey plain{mount, {{}, {id<StageNodeId>("plain")}}};
    const StageNodeKey jaw{mount, {{}, {id<StageNodeId>("jaw")}}};
    // Zero over a nonzero authored value is an override like any other.
    REQUIRE(state.set_stage_node_parameters(project, key, {{"compositing.blurRadius", 0.}}));
    REQUIRE(state.set_stage_node_parameters(
        project, key,
        {{"deformation.sway.amplitude", 0.},
         {"deformation.sway.anchor", std::array<double, 2>{.5, 1}}}));
    CHECK_FALSE(state.set_stage_node_parameters(project, key, {{"compositing.blurRadius", 65.}}));
    CHECK_FALSE(state.set_stage_node_parameters(project, key, {{"compositing.mask.cutoff", .5}}));
    CHECK_FALSE(state.set_stage_node_parameters(project, plain, {{"compositing.blurRadius", 1.}}));
    REQUIRE(state.set_stage_node_parameters(project, key,
                                            {{"audioSource.gain", 0.}, {"audioSource.pitch", 4.}}));
    CHECK_FALSE(state.set_stage_node_parameters(project, key, {{"audioSource.pitch", .2}}));
    CHECK_FALSE(state.set_stage_node_parameters(project, plain, {{"audioSource.gain", 1.}}));
    using Loop = compiled::AudioLoopOverride;
    REQUIRE(state.set_stage_node_audio(project, key, StageAudioPlayingWrite{false}));
    REQUIRE(state.set_stage_node_audio(project, key, StageAudioLoopRangeWrite{Loop{}}));
    CHECK_FALSE(state.set_stage_node_audio(
        project, key, StageAudioLoopRangeWrite{Loop{compiled::AudioLoopRange{5, 5}}}));
    // A Node without an Audio Source refuses even a clear.
    CHECK_FALSE(state.set_stage_node_audio(project, plain, StageAudioPlayingWrite{}));
    CHECK_FALSE(state.set_stage_node_audio(project, plain, StageAudioLoopRangeWrite{}));
    const auto expected_audio = state.stage_audio_state();
    REQUIRE(expected_audio.size() == 1);
    const std::string tint = "compositing.emission.tint",
                      strength = "compositing.emission.strength";
    REQUIRE(state.set_stage_node_parameters(project, key,
                                            {{strength, 0.}, {tint, StageRgb{.125, .25, .875}}}));
    CHECK_FALSE(state.set_stage_node_parameters(project, key, {{strength, 64.5}}));
    CHECK_FALSE(state.set_stage_node_parameters(project, jaw, {{strength, 1.}}));
    CHECK_FALSE(
        state.set_stage_node_parameters(project, key, {{strength, 1.}, {tint, StageRgb{0, 0, 2}}}));
    const auto expected = state.stage_parameter_state().at(key);
    // Two slots keep their own values. The slots that the Node lacks take none.
    REQUIRE(state.set_stage_node_parameters(
        project, jaw,
        {{"deformation.weightedTransform.r.rotation", 0.},
         {"deformation.weightedTransform.g.rotation", 20.},
         {"deformation.weightedTransform.g.scale", std::array<double, 2>{-1, 1}}}));
    CHECK_FALSE(state.set_stage_node_parameters(
        project, jaw, {{"deformation.weightedTransform.b.rotation", 1.}}));
    CHECK_FALSE(state.set_stage_node_parameters(project, jaw,
                                                {{"deformation.weightedTransform.rotation", 1.}}));
    const auto expected_jaw = state.stage_parameter_state().at(jaw);
    CHECK(expected_jaw.size() == 3);
    CHECK(expected.size() == 7);

    auto snapshot = make_save_state(project, state);
    REQUIRE(snapshot);
    auto encoded = encode_save_state(project, snapshot.value());
    REQUIRE(encoded);
    const auto& records = encoded.value()["presentation"]["stageNodes"];
    REQUIRE(records.size() == 2);
    CHECK(records[1]["deformation"] == json_access::parse(R"({"weightedTransform.g.rotation":20,)"
                                                          R"("weightedTransform.g.scale":[-1,1],)"
                                                          R"("weightedTransform.r.rotation":0})")
                                           .value());
    CHECK(records[0]["compositing"] ==
          json_access::parse(
              R"({"blurRadius":0,"emission.strength":0,"emission.tint":[0.125,0.25,0.875]})")
              .value());
    CHECK(records[0]["deformation"] ==
          json_access::parse(R"({"sway.amplitude":0,"sway.anchor":[0.5,1]})").value());
    CHECK_FALSE(records[0].contains("light"));
    CHECK(records[0]["audioSource"] == json_access::parse(R"({"gain":0,"pitch":4})").value());
    CHECK_FALSE(records[1].contains("audioSource"));
    CHECK(records[0]["audioPlayback"] ==
          json_access::parse(R"({"playing":false,"loopRange":"inherit"})").value());
    CHECK_FALSE(records[1].contains("audioPlayback"));
    CHECK(records[0]["transform"].is_null());
    // Through text, as a cold load reads it.
    auto decoded = decode_save_state(
        project, json_access::parse(encoded.value().to_string()).value(), "parameter-save.json");
    REQUIRE(decoded);
    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    REQUIRE(restored.value().stage_parameter_state().size() == 2);
    CHECK(restored.value().stage_parameter_state().begin()->second == expected);
    CHECK(restored.value().stage_parameter_state().rbegin()->second == expected_jaw);
    CHECK(restored.value().stage_audio_state().begin()->second == expected_audio.begin()->second);

    // Clearing one field keeps the other, on a row that only audio playback keeps alive.
    auto discrete = make_state(project);
    const StageNodeKey discrete_key{{discrete.session_presentation_owner(), mount.slot},
                                    key.address};
    const Loop range = compiled::AudioLoopRange{100, 200};
    REQUIRE(discrete.set_stage_node_audio(project, discrete_key, StageAudioPlayingWrite{true}));
    REQUIRE(discrete.set_stage_node_audio(project, discrete_key, StageAudioLoopRangeWrite{range}));
    const auto saved_nodes = [&] {
        auto save = make_save_state(project, discrete);
        REQUIRE(save);
        auto json = encode_save_state(project, save.value());
        REQUIRE(json);
        REQUIRE(decode_save_state(project, json.value(), "audio-save.json"));
        return json.value()["presentation"]["stageNodes"];
    };
    REQUIRE(discrete.set_stage_node_audio(project, discrete_key, StageAudioPlayingWrite{}));
    REQUIRE(saved_nodes().size() == 1);
    CHECK(saved_nodes()[0]["audioPlayback"] ==
          json_access::parse(R"({"loopRange":{"startMs":100,"endMs":200}})").value());
    REQUIRE(discrete.set_stage_node_audio(project, discrete_key, StageAudioLoopRangeWrite{}));
    CHECK(discrete.stage_audio_state().empty());
    CHECK(saved_nodes().empty());

    const auto rejected = [&](const char* member, const char* patch) {
        auto changed = encoded.value();
        changed["presentation"]["stageNodes"][0][member] = json_access::parse(patch).value();
        return !decode_save_state(project, changed, "malformed-parameters.json");
    };
    CHECK(rejected("audioSource", "{}"));
    CHECK(rejected("audioSource", R"({"gain":1.5})"));
    CHECK(rejected("audioSource", R"({"playing":1})"));
    CHECK_FALSE(rejected("audioSource", R"({"pitch":0.25})"));
    for (const auto* malformed :
         {"{}", "null", R"({"playing":null})", R"({"playing":1})", R"({"loopRange":null})",
          R"({"loopRange":"none"})", R"({"loopRange":{"startMs":2,"endMs":1}})",
          R"({"playing":true,"asset":"hum"})", R"({"playing":true,"gain":1})"})
        CHECK(rejected("audioPlayback", malformed));
    CHECK_FALSE(rejected("audioPlayback", R"({"loopRange":"full"})"));
    {
        auto changed = encoded.value();
        changed["presentation"]["stageNodes"][1]["audioPlayback"] =
            json_access::parse(R"({"playing":true})").value();
        CHECK_FALSE(decode_save_state(project, changed, "stale-audio.json"));
    }
    // Sparse Particle Emitter emitting and rateScale/speedScale round-trip and validation.
    {
        const auto particle_project = load_fixture("minimal.json", [](jsoncons::json& document) {
            auto& interfaces = document["resources"]["materialInterfaces"];
            interfaces.push_back(
                json_access::parse(R"({"id":"move","parameters":[],"role":"particle-process"})")
                    .value());
            interfaces.push_back(
                json_access::parse(R"({"id":"spark","parameters":[],"role":"particle-draw"})")
                    .value());
            document["stages"].push_back(json_access::parse(R"({
                    "id":"particle-stage","space":"canvas-2d","nodes":[
                        {"id":"sparks","particleEmitter":{
                            "processMaterial":{"material":{"kind":"material","id":"move"},
                                               "parameters":[],"textures":[]},
                            "drawMaterial":{"material":{"kind":"material","id":"spark"},
                                            "parameters":[],"textures":[]}}},
                        {"id":"plain"}
                    ]
                })")
                                             .value());
            document["sessionStages"] = json_access::parse(R"([
                    {"slotId":"fx","stage":{"kind":"stage","id":"particle-stage"}}
                ])")
                                            .value();
        });
        auto pstate = make_state(particle_project);
        const StageMountKey pmount{pstate.session_presentation_owner(), id<StageMountSlotId>("fx")};
        const StageNodeKey emitter_key{pmount, {{}, {id<StageNodeId>("sparks")}}};
        const StageNodeKey plain_key{pmount, {{}, {id<StageNodeId>("plain")}}};
        // Unchanged save omits both particleEmitting and particleEmitter.
        auto empty_save = make_save_state(particle_project, pstate);
        REQUIRE(empty_save);
        auto empty_json = encode_save_state(particle_project, empty_save.value());
        REQUIRE(empty_json);
        CHECK(empty_json.value()["presentation"]["stageNodes"].empty());

        CHECK_FALSE(pstate.set_stage_node_particle_emitting(particle_project, plain_key, false));
        CHECK_FALSE(pstate.set_stage_node_parameters(particle_project, emitter_key,
                                                     {{"particleEmitter.rateScale", 17.}}));
        CHECK_FALSE(pstate.set_stage_node_parameters(particle_project, emitter_key,
                                                     {{"particleEmitter.speedScale", -0.1}}));
        REQUIRE(pstate.set_stage_node_particle_emitting(particle_project, emitter_key, false));
        REQUIRE(pstate.set_stage_node_parameters(
            particle_project, emitter_key,
            {{"particleEmitter.rateScale", 2.5}, {"particleEmitter.speedScale", 0.5}}));

        auto psave = make_save_state(particle_project, pstate);
        REQUIRE(psave);
        auto pjson = encode_save_state(particle_project, psave.value());
        REQUIRE(pjson);
        const auto& pnode = pjson.value()["presentation"]["stageNodes"][0];
        CHECK(pnode["particleEmitting"] == false);
        CHECK(pnode["particleEmitter"] ==
              json_access::parse(R"({"rateScale":2.5,"speedScale":0.5})").value());
        auto pdecoded = decode_save_state(particle_project, pjson.value(), "particle-save.json");
        REQUIRE(pdecoded);
        auto prestored = test_support::restore_session(particle_project, pdecoded.value());
        REQUIRE(prestored);
        CHECK(prestored.value().stage_particle_emitting_state().begin()->second == false);
        CHECK(std::get<double>(prestored.value().stage_parameter_state().begin()->second.at(
                  "particleEmitter.rateScale")) == 2.5);
        CHECK(std::get<double>(prestored.value().stage_parameter_state().begin()->second.at(
                  "particleEmitter.speedScale")) == 0.5);
        for (const auto* bad : {"null", "1", R"("true")"}) {
            auto broken = pjson.value();
            broken["presentation"]["stageNodes"][0]["particleEmitting"] =
                json_access::parse(bad).value();
            CHECK_FALSE(decode_save_state(particle_project, broken, "bad-emitting.json"));
        }
        // Clearing particleEmitting omits the member again.
        REQUIRE(
            pstate.set_stage_node_particle_emitting(particle_project, emitter_key, std::nullopt));
        auto cleared_json =
            encode_save_state(particle_project, make_save_state(particle_project, pstate).value());
        REQUIRE(cleared_json);
        CHECK_FALSE(
            cleared_json.value()["presentation"]["stageNodes"][0].contains("particleEmitting"));
    }
    CHECK(rejected("compositing", "{}"));
    CHECK(rejected("compositing", "null"));
    CHECK(rejected("compositing", R"({"blurRadius":65})"));
    CHECK(rejected("compositing", R"({"blurRadius":[1,2]})"));
    CHECK(rejected("compositing", R"({"blendMode":1})"));
    CHECK(rejected("compositing", R"({"sway.amplitude":1})"));
    // Well formed, but this Node has no mask.
    CHECK(rejected("compositing", R"({"mask.cutoff":0.5})"));
    CHECK_FALSE(rejected("compositing", R"({"emission.tint":[0,0,1]})"));
    for (const char* tint_value : {"[0,1]", "[0,0,1,1]", "[]", "1", "\"#0000ff\"", "[0,0,1.1]",
                                   "[-0.1,0,0]", "[0,0,null]", "[0,0,\"1\"]"}) {
        CAPTURE(tint_value);
        CHECK(rejected("compositing",
                       (std::string(R"({"emission.tint":)") + tint_value + "}").c_str()));
    }
    CHECK(rejected("compositing", R"({"emission.strength":[0,0,1]})"));
    CHECK(rejected("compositing", R"({"emission.strength":65})"));
    CHECK(rejected("compositing", R"({"emission.mask.channel":1})"));
    CHECK(rejected("deformation", R"({"sway.anchor":1})"));
    CHECK(rejected("deformation", R"({"sway.anchor":[0,1,1]})"));
    CHECK(rejected("deformation", R"({"speed":1})"));
    CHECK(rejected("deformation", R"({"weightedTransform.r.rotation":1})"));
    CHECK(rejected("deformation", R"({"weightedTransform.x.rotation":1})"));
    auto moved = encoded.value();
    moved["presentation"]["stageNodes"][0]["address"]["terminal"] =
        jsoncons::json::array({"plain"});
    CHECK_FALSE(decode_save_state(project, moved, "ineligible-parameters.json"));
    REQUIRE(state.set_stage_node_parameters(project, key, {}));
    REQUIRE(state.set_stage_node_parameters(project, jaw, {}));
    CHECK(state.stage_parameter_state().empty());
}

TEST_CASE("native SaveState projects all typed Property overrides")
{
    const auto project = load_fixture("trait-properties-localization.json");
    auto state = make_state(project);
    PropertyResolver properties(project, state);
    REQUIRE(properties.set_global(id<PropertyId>("flag"), RuntimeValue{true}));
    REQUIRE(properties.set(PropertyOwnerRef{id<RoomId>("start")}, id<PropertyId>("mood"),
                           RuntimeValue{std::string{"tense"}}));
    REQUIRE(properties.set(PropertyOwnerRef{id<RoomId>("start")}, id<PropertyId>("enabled"),
                           RuntimeValue{false}));
    REQUIRE(state.record_room_visit(project, id<RoomId>("start")));
    REQUIRE(state.record_dialogue_line(
        project,
        DialogueLineHistoryKey{id<DialogueId>("intro"), id<DialogueSegmentId>("intro-line")}));
    REQUIRE(state.append_text_log(
        project, TextLogEntry{TextLogEntryKind::Line,
                              DialogueLineTextLogOrigin{id<DialogueId>("intro"),
                                                        id<DialogueSegmentId>("intro-line")},
                              std::nullopt, "Welcome.", TextMarkup::Plain}));
    auto timer = state.start_logical_timer(10ms);
    REQUIRE(timer);
    REQUIRE(state.advance_time(10ms));

    auto snapshot = make_save_state(project, state);
    REQUIRE(snapshot);
    const auto& save = snapshot.value();
    CHECK(save.metadata.project == project.identity().id);
    CHECK(save.metadata.project_version == project.identity().version);
    CHECK(save.metadata.save_contract == project.save_contract());
    CHECK(save.play_time == 10ms);
    CHECK(save.random_state == state.random_state());
    REQUIRE(save.property_overrides.size() == 3);
    const auto saved_override = [&save](const PropertyId& property) {
        return std::find_if(
            save.property_overrides.begin(), save.property_overrides.end(),
            [&property](const SavedPropertyOverride& item) { return item.property == property; });
    };
    const auto flag_override = saved_override(id<PropertyId>("flag"));
    REQUIRE(flag_override != save.property_overrides.end());
    CHECK(std::holds_alternative<GlobalPropertyTarget>(flag_override->target));
    CHECK(flag_override->value == RuntimeValue{true});
    const auto mood_override = saved_override(id<PropertyId>("mood"));
    REQUIRE(mood_override != save.property_overrides.end());
    CHECK(mood_override->target == property_target(PropertyOwnerRef{id<RoomId>("start")}));
    const auto enabled_override = saved_override(id<PropertyId>("enabled"));
    REQUIRE(enabled_override != save.property_overrides.end());
    CHECK(enabled_override->target == property_target(PropertyOwnerRef{id<RoomId>("start")}));
    CHECK(enabled_override->value == RuntimeValue{false});
    REQUIRE(save.interactables.size() == project.interactables().size());
    const auto find_interactable = [&save](std::string value) {
        const auto wanted = id<InteractableInstanceId>(std::move(value));
        return std::find_if(
            save.interactables.begin(), save.interactables.end(),
            [&wanted](const InteractableState& state) { return state.interactable == wanted; });
    };
    const auto key = find_interactable("key");
    REQUIRE(key != save.interactables.end());
    CHECK(std::holds_alternative<compiled::RoomLocation>(key->location));
    const auto coin = find_interactable("coin");
    REQUIRE(coin != save.interactables.end());
    CHECK(std::holds_alternative<compiled::UnplacedLocation>(coin->location));
    const auto dust = find_interactable("dust");
    REQUIRE(dust != save.interactables.end());
    CHECK(std::holds_alternative<compiled::UnplacedLocation>(dust->location));
    REQUIRE(save.room_visits.size() == 1);
    CHECK(save.room_visits.front().room == id<RoomId>("start"));
    CHECK(save.dialogue_line_history.size() == 1);
    CHECK(save.text_log.size() == 1);
    CHECK(save.logical_timers.empty());
    REQUIRE(save.pending_timer_completions.size() == 1);
    CHECK(save.pending_timer_completions.front().id.value == timer.value().number());
    CHECK(std::holds_alternative<FlowMode>(save.mode));
    REQUIRE(save.flow_stack.size() == 1);
    CHECK(std::get<SavedRoomTransitionFrame>(save.flow_stack.front()).snapshot_id.value == 1);
}

TEST_CASE("owner-local Property overrides survive save encode decode and restore")
{
    const auto project =
        load_fixture("trait-properties-localization.json", [](jsoncons::json& document) {
            document["properties"].push_back(jsoncons::json::object(
                {{"id", "local-state"},
                 {"label", "Local state"},
                 {"description", ""},
                 {"type", "boolean"},
                 {"nullable", false},
                 {"enumValues", jsoncons::json::array()},
                 {"owner",
                  jsoncons::json::object(
                      {{"kind", "room"},
                       {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}})},
                 {"scope", "identity"}}));
            auto& rooms = document["definitions"]["rooms"];
            const auto start =
                std::find_if((rooms).array_range().begin(), (rooms).array_range().end(),
                             [](const jsoncons::json& room) { return room["id"] == "start"; });
            REQUIRE(start != (rooms).array_range().end());
            (*start)["propertyAssignments"].push_back(
                jsoncons::json::object({{"propertyId", "local-state"}, {"value", true}}));
        });
    auto state = make_state(project);
    PropertyResolver properties(project, state);
    const PropertyOwnerRef owner{id<RoomId>("start")};
    const auto property = id<PropertyId>("local-state");
    REQUIRE(properties.set(owner, property, RuntimeValue{false}));

    auto snapshot = make_save_state(project, state);
    REQUIRE(snapshot);
    const auto saved = std::find_if(
        snapshot.value().property_overrides.begin(), snapshot.value().property_overrides.end(),
        [&](const SavedPropertyOverride& item) {
            return item.property == property && item.target == property_target(owner);
        });
    REQUIRE(saved != snapshot.value().property_overrides.end());
    CHECK(saved->value == RuntimeValue{false});

    auto encoded = encode_save_state(project, snapshot.value());
    REQUIRE(encoded);
    auto decoded = decode_save_state(project, encoded.value(), "owner-local-property-save.json");
    REQUIRE(decoded);
    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    PropertyResolver restored_properties(project, restored.value());
    auto value = restored_properties.get(owner, property);
    REQUIRE(value);
    const auto* restored_value = std::get_if<RuntimeValue>(&value.value());
    REQUIRE(restored_value != nullptr);
    CHECK(*restored_value == RuntimeValue{false});
}

TEST_CASE("save snapshots use distinct stable records for every live frame variant")
{
    const auto scene_project = load_fixture("scene-program.json");
    auto scene = make_save_state(scene_project, make_state(scene_project));
    REQUIRE(scene);
    REQUIRE(scene.value().flow_stack.size() == 1);
    CHECK(std::holds_alternative<SavedSceneFrame>(scene.value().flow_stack.front()));

    const auto dialogue_project = load_fixture("dialogue-program.json");
    auto dialogue = make_save_state(dialogue_project, make_state(dialogue_project));
    REQUIRE(dialogue);
    REQUIRE(dialogue.value().flow_stack.size() == 1);
    CHECK(std::holds_alternative<SavedDialogueFrame>(dialogue.value().flow_stack.front()));

    const auto room_project = load_fixture("comprehensive.json");
    auto room = make_save_state(room_project, make_state(room_project));
    REQUIRE(room);
    REQUIRE(room.value().flow_stack.size() == 1);
    CHECK(std::holds_alternative<SavedRoomTransitionFrame>(room.value().flow_stack.front()));

    const auto interaction_project = load_fixture("interaction-program.json");
    auto interaction_state = make_state(interaction_project);
    FlowExecutor flow(interaction_project, interaction_state);
    REQUIRE(flow.advance_room_transition(RoomTransitionStage::BeforeEnter));
    REQUIRE(flow.advance_room_transition(RoomTransitionStage::CommitRoomSwitch));
    REQUIRE(flow.advance_room_transition(RoomTransitionStage::AfterEnter));
    REQUIRE(flow.advance_room_transition(RoomTransitionStage::Complete));
    REQUIRE(flow.complete_room_transition());
    REQUIRE(flow.start_interaction(
        InteractionInvocationContext{
            id<VerbId>("use"),
            id<RoomId>("start"),
            {{id<VerbSlotId>("target"),
              compiled::InteractableInteractionSubject{id<InteractableInstanceId>("key")}}}},
        InteractionRuleProgramRef{id<InteractionId>("actions"),
                                  id<InteractionRuleId>("any-context")}));
    auto interaction = make_save_state(interaction_project, interaction_state);
    REQUIRE(interaction);
    REQUIRE(interaction.value().flow_stack.size() == 1);
    CHECK(std::holds_alternative<SavedInteractionFrame>(interaction.value().flow_stack.front()));
}

TEST_CASE("Scene inputs and returned Outcomes round-trip through save restore")
{
    const auto project = load_fixture("scene-program.json", [](jsoncons::json& document) {
        auto& scenes = document["definitions"]["scenes"];
        auto closing =
            std::find_if((scenes).array_range().begin(), (scenes).array_range().end(),
                         [](const jsoncons::json& scene) { return scene["id"] == "closing"; });
        auto opening =
            std::find_if((scenes).array_range().begin(), (scenes).array_range().end(),
                         [](const jsoncons::json& scene) { return scene["id"] == "opening"; });
        REQUIRE(closing != (scenes).array_range().end());
        REQUIRE(opening != (scenes).array_range().end());
        (*opening)["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        (*closing)["inputs"] = jsoncons::json::array({jsoncons::json::object(
            {{"id", "name"}, {"label", "Name"}, {"type", "string"}, {"nullable", false}})});
        (*closing)["outcomes"] =
            jsoncons::json::array({jsoncons::json::object({{"id", "done"}, {"label", "Done"}})});
        (*closing)["terminal"] = jsoncons::json::object({{"kind", "return"}, {"outcome", "done"}});
    });
    auto state = make_state(project);
    FlowExecutor flow(project, state);
    REQUIRE(state.flow_stack().size() == 1);
    const auto caller_position = flow_frame_position(state.flow_stack().back());
    REQUIRE(flow.call_child(
        id<SceneId>("closing"),
        {compiled::SceneInputBinding{id<SceneInputId>("name"), RuntimeValue{std::string("Ada")}}},
        caller_position));
    REQUIRE(state.flow_stack().size() == 2);

    auto active_snapshot = make_save_state(project, state);
    REQUIRE(active_snapshot);
    auto active_encoded = encode_save_state(project, active_snapshot.value());
    REQUIRE(active_encoded);
    auto active_decoded =
        decode_save_state(project, active_encoded.value(), "scene-input-save.json");
    REQUIRE(active_decoded);
    auto active_restored = test_support::restore_session(project, active_decoded.value());
    REQUIRE(active_restored);
    REQUIRE(active_restored.value().flow_stack().size() == 2);
    const auto& restored_child = std::get<SceneFrame>(active_restored.value().flow_stack().back());
    REQUIRE(restored_child.inputs.size() == 1);
    CHECK(restored_child.inputs.front().input_id == id<SceneInputId>("name"));
    CHECK(restored_child.inputs.front().value == RuntimeValue{std::string("Ada")});

    FlowExecutor restored_flow(project, active_restored.value());
    REQUIRE(restored_flow.return_from_scene(id<SceneOutcomeId>("done")));
    auto outcome_snapshot = make_save_state(project, active_restored.value());
    REQUIRE(outcome_snapshot);
    auto outcome_encoded = encode_save_state(project, outcome_snapshot.value());
    REQUIRE(outcome_encoded);
    auto outcome_decoded =
        decode_save_state(project, outcome_encoded.value(), "scene-outcome-save.json");
    REQUIRE(outcome_decoded);
    auto outcome_restored = test_support::restore_session(project, outcome_decoded.value());
    REQUIRE(outcome_restored);
    REQUIRE(outcome_restored.value().flow_stack().size() == 1);
    const auto& restored_caller =
        std::get<SceneFrame>(outcome_restored.value().flow_stack().back());
    REQUIRE(restored_caller.last_child_outcome);
    CHECK(*restored_caller.last_child_outcome == id<SceneOutcomeId>("done"));
}

TEST_CASE("Dialogue Stage and Media Slot state round-trips through save restore")
{
    const auto project = load_fixture("dialogue-program.json", [](jsoncons::json& document) {
        for (auto& dialogue : (document["definitions"]["dialogues"]).array_range()) {
            if (dialogue["id"] != "intro")
                continue;
            dialogue["stageSlots"] = jsoncons::json::array({
                jsoncons::json::object(
                    {{"id", "speaker"},
                     {"speakerSync", true},
                     {"initial", jsoncons::json::object(
                                     {{"character", jsoncons::json::object(
                                                        {{"kind", "character"}, {"id", "hero"}})},
                                      {"profileId", "stage"},
                                      {"poseId", "default"},
                                      {"expressionId", "neutral"},
                                      {"appearanceId", nullptr},
                                      {"position", "left"},
                                      {"offset", jsoncons::json::object({{"x", 0.0}, {"y", 0.0}})},
                                      {"scale", 1.0},
                                      {"visible", true}})}}),
            });
            dialogue["mediaSlots"] = jsoncons::json::array({
                jsoncons::json::object(
                    {{"id", "portrait"},
                     {"visible", true},
                     {"initial", jsoncons::json::object(
                                     {{"kind", "character"},
                                      {"character", jsoncons::json::object(
                                                        {{"kind", "character"}, {"id", "hero"}})},
                                      {"profileId", "stage"},
                                      {"poseId", "default"},
                                      {"expressionId", "neutral"},
                                      {"appearanceId", nullptr},
                                      {"weight", 0.25}})}}),
            });
        }
    });
    auto state = make_state(project);
    REQUIRE(state.flow_stack().size() == 1);
    const auto* frame = std::get_if<DialogueFrame>(&state.flow_stack().back());
    REQUIRE(frame != nullptr);

    FlowExecutor flow(project, state);
    const std::vector<compiled::DialogueSemanticCue> cues{
        compiled::DialogueStageCue{
            id<DialogueCueId>("stage"), compiled::DialogueCuePosition{0, 0},
            compiled::DialogueStageMutation{.slot_id = id<DialogueStageSlotId>("speaker"),
                                            .action = compiled::DialogueSlotMutationAction::Update,
                                            .position = compiled::ActorPosition::Right,
                                            .offset = compiled::Vector2{4.0, -2.0},
                                            .scale = 1.25,
                                            .expression_weight = 0.4}},
        compiled::DialogueMediaCue{
            id<DialogueCueId>("media"), compiled::DialogueCuePosition{0, 1},
            compiled::DialogueMediaMutation{.slot_id = id<DialogueMediaSlotId>("portrait"),
                                            .action = compiled::DialogueSlotMutationAction::Hide}}};
    REQUIRE(
        flow.apply_dialogue_cues(frame->dialogue, frame->position, id<CharacterId>("hero"), cues));

    auto snapshot = make_save_state(project, state);
    REQUIRE(snapshot);
    REQUIRE(snapshot.value().flow_stack.size() == 1);
    const auto& saved = std::get<SavedDialogueFrame>(snapshot.value().flow_stack.front());
    REQUIRE(saved.stage_slots.size() == 1);
    REQUIRE(saved.stage_slots.front().value);
    CHECK(saved.stage_slots.front().value->position == compiled::ActorPosition::Right);
    CHECK(saved.stage_slots.front().value->offset.x == 4.0);
    CHECK(saved.stage_slots.front().value->scale == 1.25);
    REQUIRE(saved.media_slots.size() == 1);
    CHECK_FALSE(saved.media_slots.front().visible);

    auto encoded = encode_save_state(project, snapshot.value());
    REQUIRE(encoded);
    auto decoded = decode_save_state(project, encoded.value(), "dialogue-presentation-save.json");
    REQUIRE(decoded);
    auto& saved_slot = encoded.value()["flowStack"][0]["stageSlots"][0]["value"];
    CHECK(saved_slot["weight"] == 0.4);
    CHECK(encoded.value()["flowStack"][0]["mediaSlots"][0]["content"]["weight"] == 0.25);
    for (const double weight : {-0.1, 1.1}) {
        auto invalid = encoded.value();
        invalid["flowStack"][0]["stageSlots"][0]["value"]["weight"] = weight;
        CHECK_FALSE(decode_save_state(project, invalid, "invalid-expression-weight.json"));
    }
    auto old_frame_shape = encoded.value();
    old_frame_shape["flowStack"][0].erase("window");
    CHECK_FALSE(decode_save_state(project, old_frame_shape, "missing-dialogue-window.json"));
    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    REQUIRE(restored.value().flow_stack().size() == 1);
    const auto* restored_frame = std::get_if<DialogueFrame>(&restored.value().flow_stack().back());
    REQUIRE(restored_frame != nullptr);
    REQUIRE(restored_frame->stage_slots.size() == 1);
    REQUIRE(restored_frame->stage_slots.front().value);
    CHECK(restored_frame->stage_slots.front().value->position == compiled::ActorPosition::Right);
    CHECK(restored_frame->stage_slots.front().value->offset.y == -2.0);
    CHECK(restored_frame->stage_slots.front().value->expression_weight == 0.4);
    REQUIRE(restored_frame->media_slots.size() == 1);
    CHECK_FALSE(restored_frame->media_slots.front().visible);
}

TEST_CASE("Dialogue Handoff identity and payload round-trip through save restore")
{
    const auto project = load_fixture("dialogue-program.json", [](jsoncons::json& document) {
        document["entrypoint"] = jsoncons::json::object(
            {{"kind", "room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
    });
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);
    REQUIRE(executor.start_transient(id<SceneId>("opening")));
    const SceneFramePosition after_call{std::nullopt, SceneStepReady{}};
    REQUIRE(executor.call_child(id<DialogueId>("intro"), std::nullopt, after_call));
    const DialogueFramePosition dialogue_next{id<DialogueBlockId>("start"),
                                              id<DialogueSegmentId>("inline-line"), std::nullopt,
                                              DialogueFramePosition::Stage::PresentSegment, 0};
    auto handed_off =
        executor.handoff_dialogue(dialogue_next, RuntimeValue{std::string("payload")});
    REQUIRE(handed_off);
    REQUIRE(*handed_off.value_if());
    REQUIRE(state.flow_stack().size() == 2);

    auto snapshot = make_save_state(project, state);
    REQUIRE(snapshot);
    auto encoded = encode_save_state(project, snapshot.value());
    REQUIRE(encoded);
    auto decoded = decode_save_state(project, encoded.value(), "dialogue-handoff-save.json");
    REQUIRE(decoded);
    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    REQUIRE(restored.value().flow_stack().size() == 2);

    const auto& restored_dialogue = std::get<DialogueFrame>(restored.value().flow_stack().front());
    const auto& restored_scene = std::get<SceneFrame>(restored.value().flow_stack().back());
    CHECK(restored_dialogue.position == dialogue_next);
    REQUIRE(restored_scene.dialogue_handoff);
    CHECK(restored_scene.dialogue_handoff->dialogue_frame == restored_dialogue.frame_id);
    REQUIRE(restored_scene.dialogue_handoff->payload);
    CHECK(std::get<std::string>(*restored_scene.dialogue_handoff->payload) == "payload");
}

TEST_CASE("Dialogue cue cursor round-trips independently of locale-specific cue positions")
{
    const auto project = load_fixture("dialogue-program.json", [](jsoncons::json& document) {
        for (auto& dialogue : (document["definitions"]["dialogues"]).array_range()) {
            if (dialogue["id"] != "intro")
                continue;
            auto& line = dialogue["program"]["blocks"][0]["segments"][0];
            line["cues"] = jsoncons::json::array(
                {jsoncons::json::object(
                     {{"id", "expression-1"},
                      {"kind", "speaker-expression"},
                      {"position", jsoncons::json::object({{"start", 2}, {"order", 0}})},
                      {"expressionId", "neutral"}}),
                 jsoncons::json::object(
                     {{"id", "expression-2"},
                      {"kind", "speaker-expression"},
                      {"position", jsoncons::json::object({{"start", 5}, {"order", 0}})},
                      {"expressionId", "neutral"}})});
        }
    });
    auto state = make_state(project);
    REQUIRE(state.flow_stack().size() == 1);
    auto* frame = std::get_if<DialogueFrame>(&state.flow_stack().back());
    REQUIRE(frame != nullptr);
    const auto dialogue = frame->dialogue;
    const auto initial = frame->position;

    FlowExecutor flow(project, state);
    const DialogueFramePosition presenting{id<DialogueBlockId>("start"),
                                           id<DialogueSegmentId>("inline-line"),
                                           std::nullopt,
                                           DialogueFramePosition::Stage::PresentSegment,
                                           0,
                                           false};
    REQUIRE(flow.advance_dialogue(dialogue, initial, presenting));
    auto blocker = flow.block_top(FlowBlockerKind::Input);
    REQUIRE(blocker);
    const DialogueFramePosition awaiting{id<DialogueBlockId>("start"),
                                         id<DialogueSegmentId>("inline-line"),
                                         std::nullopt,
                                         DialogueFramePosition::Stage::ApplySegmentEffects,
                                         0,
                                         false};
    REQUIRE(flow.mark_dialogue_wait(dialogue, presenting, awaiting));
    REQUIRE(flow.advance_dialogue_reveal(dialogue, awaiting, 1, 0.4));

    auto snapshot = make_save_state(project, state);
    REQUIRE(snapshot);
    auto encoded = encode_save_state(project, snapshot.value());
    REQUIRE(encoded);
    REQUIRE(encoded.value()["flowStack"].size() == 1);
    CHECK(encoded.value()["flowStack"][0]["position"]["nextCue"] == 1);
    CHECK(encoded.value()["flowStack"][0]["position"]["revealProgress"] == 0.4);
    CHECK(encoded.value()["flowStack"][0]["position"]["revealPage"] == 0);

    auto decoded = decode_save_state(project, encoded.value(), "dialogue-cue-cursor-save.json");
    REQUIRE(decoded);
    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    const auto* restored_frame = std::get_if<DialogueFrame>(&restored.value().flow_stack().back());
    REQUIRE(restored_frame != nullptr);
    CHECK(restored_frame->position.next_cue == 1);
    CHECK(restored_frame->position.reveal_progress == Catch::Approx(0.4));
    CHECK(restored_frame->position.reveal_page == 0);
    auto legacy = encoded.value();
    legacy["flowStack"][0]["position"].erase("revealPage");
    CHECK_FALSE(decode_save_state(project, legacy, "missing-dialogue-page.json"));

    auto locale_shifted_cursor = encoded.value();
    locale_shifted_cursor["flowStack"][0]["position"]["nextCue"] = 2;
    locale_shifted_cursor["flowStack"][0]["position"]["revealProgress"] = 0.4;
    CHECK(decode_save_state(project, locale_shifted_cursor, "dialogue-cue-locale-shifted.json"));

    auto pending_after_progress = encoded.value();
    pending_after_progress["flowStack"][0]["position"]["nextCue"] = 0;
    pending_after_progress["flowStack"][0]["position"]["revealProgress"] = 0.6;
    CHECK(decode_save_state(project, pending_after_progress,
                            "dialogue-cue-pending-after-progress.json"));

    auto invalid_progress = encoded.value();
    invalid_progress["flowStack"][0]["position"]["revealProgress"] = 1.1;
    CHECK_FALSE(decode_save_state(project, invalid_progress, "dialogue-cue-invalid-progress.json"));

    // Moving to the next page may leave the normalized codepoint cursor unchanged.
    // Preserve that semantic mutation through encoding and session reconstruction.
    REQUIRE(state.present_text(
        project, {.text = "AB[page][pause 1s lock]CDE", .markup = TextMarkup::ActiveText}));
    REQUIRE(flow.advance_dialogue_reveal(dialogue, frame->position, 1, 0.4, 1));
    auto page_snapshot = make_save_state(project, state);
    REQUIRE(page_snapshot);
    auto page_encoded = encode_save_state(project, page_snapshot.value());
    REQUIRE(page_encoded);
    CHECK(page_encoded.value()["flowStack"][0]["position"]["revealPage"] == 1);
    auto page_decoded = decode_save_state(project, page_encoded.value(), "dialogue-page-save.json");
    REQUIRE(page_decoded);
    auto page_restored = test_support::restore_session(project, page_decoded.value());
    REQUIRE(page_restored);
    const auto* page_frame = std::get_if<DialogueFrame>(&page_restored.value().flow_stack().back());
    REQUIRE(page_frame);
    CHECK(page_frame->position.reveal_page == 1);
    CHECK(page_frame->position.reveal_progress == Catch::Approx(0.4));
    page_encoded.value()["flowStack"][0]["position"]["revealPage"] = 2;
    CHECK_FALSE(decode_save_state(project, page_encoded.value(), "invalid-dialogue-page.json"));
}

TEST_CASE("current save-state round-trips the Project undefined Interaction fallback stage")
{
    const auto project = load_fixture("interaction-program.json", [](jsoncons::json& document) {
        document["undefinedInteractionProgram"] = jsoncons::json::object({
            {"instructions", jsoncons::json::array()},
            {"completion", jsoncons::json::object({{"kind", "return"}})},
            {"outcome", "unhandled"},
        });
    });
    auto state = make_state(project);
    FlowExecutor flow(project, state);
    finish_initial_room_transition(flow);
    REQUIRE(flow.start_interaction(
        InteractionInvocationContext{
            id<VerbId>("use"),
            id<RoomId>("start"),
            {{id<VerbSlotId>("target"),
              compiled::InteractableInteractionSubject{id<InteractableInstanceId>("key")}}}},
        ProjectUndefinedProgramRef{}));

    auto snapshot = make_save_state(project, state);
    REQUIRE(snapshot);
    auto encoded = encode_save_state(project, snapshot.value());
    REQUIRE(encoded);
    REQUIRE(encoded.value()["flowStack"].size() == 1);
    CHECK(encoded.value()["flowStack"][0]["program"] ==
          jsoncons::json(jsoncons::json::object({{"kind", "project-undefined"}})));

    auto decoded = decode_save_state(project, encoded.value(), "project-fallback-save.json");
    REQUIRE(decoded);
    const auto& frame = std::get<SavedInteractionFrame>(decoded.value().flow_stack.front());
    CHECK(std::holds_alternative<ProjectUndefinedProgramRef>(frame.program));
}

TEST_CASE("current save-state round-trips owner-qualified Feature interaction subjects")
{
    const auto project = load_fixture("interaction-program.json");
    auto state = make_state(project);
    FlowExecutor flow(project, state);
    REQUIRE(flow.advance_room_transition(RoomTransitionStage::BeforeEnter));
    REQUIRE(flow.advance_room_transition(RoomTransitionStage::CommitRoomSwitch));
    REQUIRE(flow.advance_room_transition(RoomTransitionStage::AfterEnter));
    REQUIRE(flow.advance_room_transition(RoomTransitionStage::Complete));
    REQUIRE(flow.complete_room_transition());
    const compiled::InteractionSubject feature = compiled::FeatureInteractionSubject{
        InteractableFeatureRef{id<InteractableInstanceId>("key"), id<FeatureId>("surface")}};
    REQUIRE(flow.start_interaction(
        InteractionInvocationContext{
            id<VerbId>("use"), id<RoomId>("start"), {{id<VerbSlotId>("target"), feature}}},
        InteractionRuleProgramRef{id<InteractionId>("actions"),
                                  id<InteractionRuleId>("interactable-feature")}));
    auto snapshot = make_save_state(project, state);
    REQUIRE(snapshot);
    auto encoded = encode_save_state(project, snapshot.value());
    REQUIRE(encoded);
    REQUIRE(encoded.value()["flowStack"].size() == 1);
    CHECK_FALSE(encoded.value()["flowStack"][0]["invocation"].contains("hotspot"));
    CHECK(encoded.value()["flowStack"][0]["invocation"]["bindings"][0] ==
          jsoncons::json(jsoncons::json::object(
              {{"slotId", "target"},
               {"subject", jsoncons::json::object({{"kind", "feature"},
                                                   {"ownerKind", "interactable"},
                                                   {"ownerId", "key"},
                                                   {"featureId", "surface"}})}})));

    auto decoded = decode_save_state(project, encoded.value(), "feature-save.json");
    REQUIRE(decoded);
    const auto& frame = std::get<SavedInteractionFrame>(decoded.value().flow_stack.front());
    REQUIRE(frame.invocation.bindings.size() == 1);
    CHECK(frame.invocation.bindings.front().slot_id == id<VerbSlotId>("target"));
    CHECK(frame.invocation.bindings.front().subject == feature);

    auto stale = encoded.value();
    stale["flowStack"][0]["invocation"]["bindings"][0]["subject"]["featureId"] = "missing";
    CHECK_FALSE(decode_save_state(project, stale, "feature-save.json"));

    auto missing_owner = encoded.value();
    missing_owner["flowStack"][0]["invocation"]["bindings"][0]["subject"]["ownerId"] = "missing";
    CHECK_FALSE(decode_save_state(project, missing_owner, "feature-save.json"));

    auto old_shape = encoded.value();
    old_shape["version"] = 6;
    CHECK_FALSE(decode_save_state(project, old_shape, "save-v6.json"));
}

TEST_CASE("Layout Mount bindings and signal connections survive save restore with fresh occurrence")
{
    const auto project = load_fixture("interaction-program.json", [](jsoncons::json& document) {
        auto& layouts = document["resources"]["layouts"];
        auto layout =
            std::find_if((layouts).array_range().begin(), (layouts).array_range().end(),
                         [](const jsoncons::json& value) { return value["id"] == "hud-inline"; });
        REQUIRE(layout != (layouts).array_range().end());
        auto contract_layout = *layout;
        contract_layout["id"] = "contract-layout";
        contract_layout["contract"] = jsoncons::json::object({
            {"feeds", jsoncons::json::array()},
            {"inputs",
             jsoncons::json::array({jsoncons::json::object({{"id", "count"},
                                                            {"type", "integer"},
                                                            {"nullable", false},
                                                            {"hasDefault", false},
                                                            {"defaultValue", nullptr}})})},
            {"signals", jsoncons::json::array({jsoncons::json::object(
                            {{"id", "confirm"}, {"fields", jsoncons::json::array()}})})},
            {"state", jsoncons::json::object({{"type", "integer"},
                                              {"nullable", false},
                                              {"hasDefault", true},
                                              {"defaultValue", 1}})},
            {"hud", nullptr},
        });
        layouts.push_back(std::move(contract_layout));
    });
    auto state = make_state(project);
    FlowExecutor flow(project, state);
    finish_initial_room_transition(flow);
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));

    const auto key = MountedLayoutPresentationKey{
        ScopedLayoutMountKey{id<ScopedLayoutInstanceId>("save-widget")}};
    const auto input = id<LayoutInputId>("count");
    const auto signal = id<LayoutSignalId>("confirm");
    const auto original_owner = PresentationOwner{state.session_presentation_owner()};
    auto policy = reserved_layout_policy(compiled::LayoutSlot::Custom);
    policy.during_modal_activity = LayoutDuringModalActivity::Visible;
    REQUIRE(state.upsert_mounted_layout(
        project, DesiredMountedLayout{key,
                                      original_owner,
                                      id<LayoutId>("contract-layout"),
                                      policy,
                                      {},
                                      PresentationCompositionGroup::Interface,
                                      std::nullopt,
                                      {{input, LayoutVariableBinding{id<PropertyId>("count")}}},
                                      {signal}}));
    const auto original =
        std::find_if(state.mounted_layouts().begin(), state.mounted_layouts().end(),
                     [&](const auto& value) { return value.key == key; });
    REQUIRE(original != state.mounted_layouts().end());
    REQUIRE(original->occurrence);
    const auto original_occurrence = *original->occurrence;
    REQUIRE(state.commit_layout_state(project, original_owner, key, original_occurrence,
                                      LayoutStateScope::Session,
                                      PersistableValue{std::int64_t{7}}));

    auto saved = make_save_state(project, state);
    REQUIRE(saved);
    const auto saved_mount =
        std::find_if(saved.value().mounted_layouts.begin(), saved.value().mounted_layouts.end(),
                     [&](const auto& value) { return value.key == key; });
    REQUIRE(saved_mount != saved.value().mounted_layouts.end());
    REQUIRE(saved.value().layout_state_slots.size() == 1);
    CHECK(saved_mount->inputs.size() == 1);
    CHECK(saved_mount->connected_signals == std::vector<LayoutSignalId>{signal});

    auto encoded = encode_save_state(project, saved.value());
    REQUIRE(encoded);
    const auto encoded_mount =
        std::find_if((encoded.value()["presentation"]["mountedLayouts"]).array_range().begin(),
                     (encoded.value()["presentation"]["mountedLayouts"]).array_range().end(),
                     [](const jsoncons::json& value) {
                         return value.contains("inputs") && !value["inputs"].empty();
                     });
    REQUIRE(encoded_mount !=
            (encoded.value()["presentation"]["mountedLayouts"]).array_range().end());
    CHECK((*encoded_mount)["connectedSignals"] == jsoncons::json::array({"confirm"}));
    CHECK((*encoded_mount)["policy"]["duringModalActivity"] == jsoncons::json(1));
    REQUIRE(encoded.value()["presentation"]["layoutStateSlots"].size() == 1);
    CHECK(encoded.value()["presentation"]["layoutStateSlots"][0]["value"] == 7);

    auto invalid_state = encoded.value();
    invalid_state["presentation"]["layoutStateSlots"][0]["value"] = "wrong";
    CHECK_FALSE(decode_save_state(project, invalid_state, "layout-mount-invalid-state.json"));

    auto decoded = decode_save_state(project, encoded.value(), "layout-mount-save.json");
    REQUIRE(decoded);
    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    const auto restored_mount = std::find_if(restored.value().mounted_layouts().begin(),
                                             restored.value().mounted_layouts().end(),
                                             [&](const auto& value) { return value.key == key; });
    REQUIRE(restored_mount != restored.value().mounted_layouts().end());
    REQUIRE(restored_mount->occurrence);
    CHECK(restored_mount->owner != original_owner);
    auto restored_state =
        restored.value().layout_state(project, restored_mount->owner, key,
                                      *restored_mount->occurrence, LayoutStateScope::Session);
    REQUIRE(restored_state);
    REQUIRE(restored_state.value());
    CHECK(*restored_state.value() == PersistableValue{std::int64_t{7}});
    CHECK(restored_mount->inputs.size() == 1);
    CHECK(restored_mount->connected_signals == std::vector<LayoutSignalId>{signal});
    auto stale = restored.value().validate_layout_signal(project, original_owner, key,
                                                         original_occurrence, signal, {});
    REQUIRE_FALSE(stale);
    REQUIRE_FALSE(stale.error().empty());
    CHECK(stale.error().front().code == "runtime.stale_layout_signal");
}

TEST_CASE("authored placement Layout mounts are reconstructed after save restore")
{
    const auto project = load_fixture("interaction-program.json");
    auto state = make_state(project);
    FlowExecutor flow(project, state);
    finish_initial_room_transition(flow);
    REQUIRE(std::holds_alternative<RoomMode>(state.mode()));
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));

    const auto placement_key =
        RoomPlacementLayoutMountKey{id<RoomId>("start"), id<RoomPlacementId>("key-placement")};
    const auto original = std::ranges::find_if(state.mounted_layouts(), [&](const auto& mount) {
        return mount.key == MountedLayoutPresentationKey{placement_key};
    });
    REQUIRE(original != state.mounted_layouts().end());
    CHECK(original->layout == id<LayoutId>("hud-inline"));
    CHECK(original->policy.local_order == 1024);

    auto saved = make_save_state(project, state);
    REQUIRE(saved);
    CHECK(std::ranges::none_of(saved.value().mounted_layouts, [&](const auto& mount) {
        return mount.key == MountedLayoutPresentationKey{placement_key};
    }));

    auto encoded = encode_save_state(project, saved.value());
    REQUIRE(encoded);
    auto decoded = decode_save_state(project, encoded.value(), "placement-layout-save.json");
    REQUIRE(decoded);
    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    const auto restored_mount =
        std::ranges::find_if(restored.value().mounted_layouts(), [&](const auto& mount) {
            return mount.key == MountedLayoutPresentationKey{placement_key};
        });
    REQUIRE(restored_mount != restored.value().mounted_layouts().end());
    CHECK(restored_mount->layout == id<LayoutId>("hud-inline"));
    CHECK(restored_mount->policy.plane == PresentationPlane::WorldOverlay);
    CHECK(restored_mount->policy.local_order == 1024);
    CHECK(restored_mount->composition_group == PresentationCompositionGroup::World);
}

TEST_CASE("desired presentation save restore remaps Scene and current Room owners and omits shell")
{
    SECTION("Scene invocation owners remap while shell records are omitted")
    {
        const auto project = load_fixture("scene-program.json");
        auto state = make_state(project);
        const auto frame = std::get<SceneFrame>(state.flow_stack().back());
        const ScenePresentationOwner scene_owner{frame.frame_id, frame.scene};
        const ActorPresentationKey scene_key =
            SceneActorKey{scene_owner, id<ActorSlotId>("hero-slot")};
        REQUIRE(state.set_actor(
            project, DesiredActorPresentation{scene_key,
                                              scene_owner,
                                              id<CharacterId>("hero"),
                                              id<CharacterPresentationProfileId>("stage"),
                                              id<CharacterPoseId>("default"),
                                              id<CharacterExpressionId>("neutral"),
                                              std::nullopt,
                                              std::nullopt,
                                              {},
                                              true,
                                              false}));
        const ActorPresentationKey persistent_key = CharacterActorKey{id<CharacterId>("hero")};
        REQUIRE(state.set_actor(
            project, DesiredActorPresentation{persistent_key,
                                              state.shell_presentation_owner(),
                                              id<CharacterId>("hero"),
                                              id<CharacterPresentationProfileId>("stage"),
                                              id<CharacterPoseId>("default"),
                                              id<CharacterExpressionId>("neutral"),
                                              std::nullopt,
                                              std::nullopt,
                                              {},
                                              true,
                                              true}));
        REQUIRE(
            state.present_text(project, PresentedTextState{id<CharacterId>("hero"), "Retained text",
                                                           TextMarkup::ActiveText}));

        auto saved = make_save_state(project, state);
        REQUIRE(saved);
        REQUIRE(std::ranges::distance(
                    stage_features<SavedActorPresentation>(saved.value().stage_features)) == 1);
        REQUIRE(std::holds_alternative<SavedSceneActorKey>(
            stage_features<SavedActorPresentation>(saved.value().stage_features).front().key));
        CHECK(saved.value().presented_text->text == "Retained text");
        auto duplicate = saved.value();
        auto wrong_key = duplicate.stage_features.begin()->first;
        wrong_key.address.terminal.push_back(id<StageNodeId>("wrong"));
        duplicate.stage_features.emplace(wrong_key, duplicate.stage_features.begin()->second);
        auto duplicate_valid = validate_save_state(project, duplicate, "duplicate-presentation");
        REQUIRE_FALSE(duplicate_valid);
        CHECK_FALSE(duplicate_valid.error().empty());

        auto encoded = encode_save_state_text(project, saved.value());
        REQUIRE(encoded);
        auto decoded = decode_save_state_text(project, encoded.value(), "save-state-scene");
        REQUIRE(decoded);
        auto restored = test_support::restore_session(project, decoded.value());
        REQUIRE(restored);
        CHECK(restored.value().presentation_session_id() != state.presentation_session_id());
        CHECK(restored.value().shell_presentation_owner() != state.shell_presentation_owner());
        REQUIRE(std::ranges::distance(restored.value().actors()) == 1);
        const auto* restored_key =
            std::get_if<SceneActorKey>(&restored.value().actors().front().key);
        REQUIRE(restored_key);
        const auto& restored_frame = std::get<SceneFrame>(restored.value().flow_stack().back());
        CHECK(restored_key->owner.invocation == restored_frame.frame_id);
        CHECK(restored_key->owner.scene == restored_frame.scene);
        REQUIRE(restored.value().presented_text());
        CHECK(restored.value().presented_text()->text == "Retained text");
    }

    SECTION("current Room owner rebinds to the restored visit instance")
    {
        const auto project = load_fixture("minimal.json");
        auto state = make_state(project);
        FlowExecutor flow(project, state);
        finish_initial_room_transition(flow);
        REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
        REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
        const auto original_owner = state.current_room_presentation_owner();
        REQUIRE(original_owner);
        const auto shared_environment = id<PresentationEnvironmentInstanceId>("shared-environment");
        REQUIRE(state.upsert_presentation_environment(
            project, environment(shared_environment, *original_owner, "rain-loop")));
        REQUIRE(state.upsert_presentation_environment(
            project, environment(shared_environment, RoomPresentationOwner{id<RoomId>("start")},
                                 "wind-loop")));
        REQUIRE(state.upsert_presentation_environment(
            project,
            environment(shared_environment, state.session_presentation_owner(), "stars-loop")));

        auto saved = make_save_state(project, state);
        REQUIRE(saved);
        REQUIRE(std::ranges::distance(stage_features<SavedPresentationEnvironment>(
                    saved.value().stage_features)) == 3);
        CHECK(std::holds_alternative<SavedCurrentRoomPresentationOwner>(
            stage_features<SavedPresentationEnvironment>(saved.value().stage_features)
                .front()
                .owner));
        auto encoded = encode_save_state(project, saved.value());
        REQUIRE(encoded);
        REQUIRE(encoded.value()["presentation"]["stageNodes"].size() == 3);
        const auto& encoded_environment =
            encoded.value()["presentation"]["stageNodes"][0]["feature"];
        CHECK(encoded_environment["stopKey"] == "rain-loop");
        CHECK(encoded_environment["material"] == "sprite-material");
        CHECK(encoded_environment["scrollPerSecond"]["x"] == 0.1);
        CHECK(encoded_environment["opacity"] == 0.8);
        CHECK_FALSE(encoded_environment.contains("phase"));
        CHECK_FALSE(encoded_environment.contains("operation"));
        CHECK_FALSE(encoded_environment.contains("backend"));
        auto restored = test_support::restore_session(project, saved.value());
        REQUIRE(restored);
        REQUIRE(std::ranges::distance(restored.value().presentation_environments()) == 3);
        auto records = restored.value().presentation_environments();
        const auto restored_record = std::find_if(
            records.begin(), records.end(),
            [&shared_environment](const DesiredPresentationEnvironment& value) {
                return value.instance == shared_environment &&
                       std::holds_alternative<CurrentRoomPresentationOwner>(value.owner);
            });
        REQUIRE(restored_record != records.end());
        const auto* restored_owner =
            std::get_if<CurrentRoomPresentationOwner>(&(*restored_record).owner);
        REQUIRE(restored_owner);
        CHECK(restored_owner->room == original_owner->room);
        CHECK(restored_owner->visit != original_owner->visit);
        CHECK(restored.value().presentation_owner_is_active(*restored_owner));
        CHECK((*restored_record).stop_key == id<PresentationEnvironmentStopKey>("rain-loop"));
        CHECK((*restored_record).material == id<MaterialId>("sprite-material"));
        CHECK((*restored_record).scroll_per_second.x == Catch::Approx(0.1));
        CHECK((*restored_record).opacity == Catch::Approx(0.8));
    }
}

TEST_CASE("desired audio save restore persists loop policy without backend playback progress")
{
    const auto project = load_fixture("scene-program.json");
    auto state = make_state(project);
    const auto owner = state.session_presentation_owner();
    REQUIRE(state.upsert_desired_audio(
        project,
        DesiredAudioInstance{.instance = id<DesiredAudioInstanceId>("background-music"),
                             .owner = owner,
                             .purpose = compiled::AudioPurpose::Music,
                             .pause_policy = compiled::AudioPausePolicy::Gameplay,
                             .asset = id<AssetId>("audio-voice"),
                             .gain = 0.7,
                             .fade_in = std::chrono::milliseconds{125},
                             .fade_out = std::chrono::milliseconds{250},
                             .replacement_key = id<DesiredAudioReplacementKey>("background-music"),
                             .loop_range = compiled::AudioLoopRange{125, 1500},
                             .start_ms = 200}));
    REQUIRE(state.upsert_desired_audio(
        project, DesiredAudioInstance{.instance = id<DesiredAudioInstanceId>("rain-near"),
                                      .owner = owner,
                                      .purpose = compiled::AudioPurpose::Ambience,
                                      .pause_policy = compiled::AudioPausePolicy::Gameplay,
                                      .asset = id<AssetId>("audio-voice"),
                                      .gain = 0.35,
                                      .loop_range = compiled::FullAudioLoop{}}));
    REQUIRE(state.upsert_desired_audio(
        project, DesiredAudioInstance{.instance = id<DesiredAudioInstanceId>("rain-inherit"),
                                      .owner = owner,
                                      .purpose = compiled::AudioPurpose::Ambience,
                                      .asset = id<AssetId>("audio-voice")}));

    auto saved = make_save_state(project, state);
    REQUIRE(saved);
    REQUIRE(saved.value().desired_audio.size() == 3);
    auto encoded = encode_save_state(project, saved.value());
    REQUIRE(encoded);
    const auto& records = encoded.value()["presentation"]["desiredAudio"];
    REQUIRE(records.size() == 3);
    for (const auto& record : (records).array_range()) {
        CHECK(record.contains("instance"));
        CHECK(record.contains("owner"));
        CHECK(record.contains("purpose"));
        CHECK(record.contains("pausePolicy"));
        CHECK(record.contains("asset"));
        CHECK(record.contains("gain"));
        CHECK(record.contains("pan"));
        CHECK(record.contains("spatialBinding"));
        CHECK(record.contains("fadeInMs"));
        CHECK(record.contains("fadeOutMs"));
        CHECK(record.contains("replacementKey"));
        CHECK(record.size() == 12);
        REQUIRE(record.contains("loopRange"));
        CHECK_FALSE(record.contains("startMs"));
        if (record["instance"] == "background-music")
            CHECK((record["loopRange"] ==
                   jsoncons::json(jsoncons::json::object({{"startMs", 125}, {"endMs", 1500}}))));
        else if (record["instance"] == "rain-near")
            CHECK(record["loopRange"] == "full");
        else
            CHECK(record["loopRange"].is_null());
        CHECK_FALSE(record.contains("bus"));
        CHECK_FALSE(record.contains("volume"));
        CHECK_FALSE(record.contains("playing"));
        CHECK_FALSE(record.contains("track"));
        CHECK_FALSE(record.contains("voice"));
        CHECK_FALSE(record.contains("decoder"));
        CHECK_FALSE(record.contains("samplePosition"));
        CHECK_FALSE(record.contains("playbackPosition"));
    }

    auto decoded = decode_save_state_wire(encoded.value(), "desired-audio-save.json");
    REQUIRE(decoded);
    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    REQUIRE(restored.value().desired_audio().size() == 3);
    const auto* music =
        restored.value().desired_audio(id<DesiredAudioInstanceId>("background-music"),
                                       restored.value().session_presentation_owner());
    REQUIRE(music != nullptr);
    CHECK(music->purpose == compiled::AudioPurpose::Music);
    CHECK(music->pause_policy == compiled::AudioPausePolicy::Gameplay);
    CHECK(music->gain == Catch::Approx(0.7));
    CHECK(music->pan == Catch::Approx(0.0));
    CHECK(music->fade_in == std::chrono::milliseconds{125});
    CHECK(music->fade_out == std::chrono::milliseconds{250});
    CHECK((music->loop_range == compiled::AudioLoopOverride{compiled::AudioLoopRange{125, 1500}}));
    CHECK_FALSE(music->start_ms);
    const auto* full = restored.value().desired_audio(
        id<DesiredAudioInstanceId>("rain-near"), restored.value().session_presentation_owner());
    const auto* inherit = restored.value().desired_audio(
        id<DesiredAudioInstanceId>("rain-inherit"), restored.value().session_presentation_owner());
    REQUIRE(full);
    REQUIRE(inherit);
    CHECK(std::holds_alternative<compiled::FullAudioLoop>(full->loop_range));
    CHECK(std::holds_alternative<std::monostate>(inherit->loop_range));

    auto malformed = encoded.value();
    auto& record = malformed["presentation"]["desiredAudio"][0];
    SECTION("missing required loop range") { record.erase("loopRange"); }
    SECTION("retired start offset in save") { record["startMs"] = 100; }
    SECTION("noncanonical inherit spelling") { record["loopRange"] = "inherit"; }
    SECTION("reversed range")
    {
        record["loopRange"] = jsoncons::json::object({{"startMs", 1500}, {"endMs", 125}});
    }
    SECTION("unknown range field")
    {
        record["loopRange"] =
            jsoncons::json::object({{"startMs", 125}, {"endMs", 1500}, {"extra", true}});
    }
    CHECK_FALSE(decode_save_state_wire(malformed, "invalid-audio-save.json"));
}

TEST_CASE("desired audio Spatial Bindings survive Save round trips in their current shape only")
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json");
    REQUIRE(input.good());
    auto document = noveltea::core::json_access::parse(input).value();
    for (auto& stage : document["stages"].array_range())
        if (stage["id"] == "room:start:default")
            stage["nodes"].push_back(noveltea::core::json_access::parse(R"({
                "id":"door","anchor":true,"bounds":{"x":0,"y":0,"width":384,"height":432}
            })")
                                         .value());
    auto compiled_document = decode_compiled_project(document, "spatial-binding.json");
    REQUIRE(compiled_document);
    const auto project = std::move(compiled_document).value();
    auto state = make_state(project);
    const auto scene = std::get<SceneFrame>(state.flow_stack().back());
    const PresentationOwner owner = ScenePresentationOwner{scene.frame_id, scene.scene};
    REQUIRE(state.set_actor(
        project,
        DesiredActorPresentation{.key = SceneActorKey{std::get<ScenePresentationOwner>(owner),
                                                      id<ActorSlotId>("hero-slot")},
                                 .owner = owner,
                                 .character = id<CharacterId>("hero"),
                                 .profile = id<CharacterPresentationProfileId>("stage"),
                                 .pose = id<CharacterPoseId>("default"),
                                 .expression = id<CharacterExpressionId>("neutral"),
                                 .placement = {compiled::ActorPosition::Center, {0.0, 0.0}, 1.0},
                                 .visible = true,
                                 .presentation_complete = true}));
    const std::array<std::pair<std::string, compiled::AudioSpatialBinding>, 4> bindings{
        {{"actor-loop", {compiled::SceneActorAudioSpatialBinding{id<ActorSlotId>("hero-slot")}}},
         {"anchor-loop",
          {compiled::RoomAnchorAudioSpatialBinding{id<RoomId>("start"), id<RoomAnchorId>("door")}}},
         {"node-loop",
          {.target = compiled::StageNodeAudioSpatialBinding{compiled::AudioSpatialNodeOwner::Room,
                                                            id<RoomId>("start"),
                                                            id<StageMountSlotId>("default"),
                                                            {{}, {id<StageNodeId>("door")}}},
           .mode = AcousticMode::Spatial,
           .attenuation = AcousticAttenuation{AcousticFalloff::Linear, 0.3F, 40, 45.5F, 0.7F},
           .cone = AcousticCone{60, 120.5F, 0.1F}}},
         {"presentation-loop",
          {.target = compiled::CharacterPresentationAudioSpatialBinding{CharacterActorKey{
               id<CharacterId>("hero")}},
           .mode = AcousticMode::Pan}}}};
    for (const auto& [name, binding] : bindings)
        REQUIRE(state.upsert_desired_audio(
            project, DesiredAudioInstance{.instance = id<DesiredAudioInstanceId>(name.c_str()),
                                          .owner = owner,
                                          .purpose = compiled::AudioPurpose::Ambience,
                                          .asset = id<AssetId>("audio-voice"),
                                          .spatial_binding = binding}));
    auto saved = make_save_state(project, state);
    REQUIRE(saved);
    auto encoded = encode_save_state(project, saved.value());
    REQUIRE(encoded);
    auto decoded = decode_save_state_wire(encoded.value(), "spatial-binding-save.json");
    REQUIRE(decoded);
    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    REQUIRE(restored.value().desired_audio().size() == bindings.size());
    for (const auto& [name, binding] : bindings)
        CHECK(std::ranges::any_of(restored.value().desired_audio(), [&](const auto& audio) {
            return audio.instance == id<DesiredAudioInstanceId>(name.c_str()) &&
                   audio.spatial_binding == binding;
        }));

    auto malformed = encoded.value();
    auto& record = malformed["presentation"]["desiredAudio"][0];
    SECTION("obsolete spelling")
    {
        record["panSource"] = record["spatialBinding"];
        record.erase("spatialBinding");
    }
    SECTION("obsolete spelling alongside the current field") { record["panSource"] = nullptr; }
    SECTION("unsupported selector") { record["spatialBinding"]["kind"] = "stage-node"; }
    SECTION("sampling on a loop") { record["spatialBinding"]["sampling"] = "track"; }
    CHECK_FALSE(decode_save_state_wire(malformed, "invalid-spatial-binding-save.json"));

    // A target outside the Project never restores, even dormant.
    const std::array<compiled::AudioSpatialTarget, 3> foreign{
        compiled::StageNodeAudioSpatialBinding{compiled::AudioSpatialNodeOwner::RuntimeSession,
                                               std::nullopt,
                                               id<StageMountSlotId>("default"),
                                               {{}, {id<StageNodeId>("nowhere")}}},
        compiled::RoomAnchorAudioSpatialBinding{id<RoomId>("start"), id<RoomAnchorId>("nowhere")},
        compiled::CharacterPresentationAudioSpatialBinding{
            CharacterActorKey{id<CharacterId>("nobody")}}};
    REQUIRE(validate_save_state(project, saved.value()));
    for (const auto& target : foreign) {
        auto invalid = saved.value();
        invalid.desired_audio.front().spatial_binding = compiled::AudioSpatialBinding{target};
        CHECK_FALSE(validate_save_state(project, invalid));
    }
}

TEST_CASE("Audio Filter save V1 preserves declaring and target owners and rejects retired shapes")
{
    const auto project = load_fixture("scene-program.json");
    auto state = make_state(project);
    const PresentationOwner session = state.session_presentation_owner();
    const auto scene = std::get<SceneFrame>(state.flow_stack().back());
    const PresentationOwner scene_owner = ScenePresentationOwner{scene.frame_id, scene.scene};
    const auto radio = id<DesiredAudioInstanceId>("radio");
    const AudioFilterTarget target = AudioFilterInstanceTarget{session, radio};
    const AudioFilterTarget bus = AudioFilterBusTarget{compiled::AudioPurpose::Voice};
    auto empty = make_save_state(project, state);
    REQUIRE(empty);
    auto empty_wire = encode_save_state(project, empty.value());
    REQUIRE(empty_wire);
    CHECK(empty_wire.value()["presentation"]["desiredAudioFilters"] == jsoncons::json::array());

    REQUIRE(state.upsert_desired_audio_filter(
        project, {session, target, AudioFilterKind::LowPass, AudioPassFilter{1600.0, 2, 0.8}}));
    REQUIRE(state.upsert_desired_audio_filter(
        project, {scene_owner, target, AudioFilterKind::LowPass, AudioPassFilter{240.0, 4, 0.9}}));
    REQUIRE(state.upsert_desired_audio_filter(project, {scene_owner, bus, AudioFilterKind::Reverb,
                                                        AudioReverbFilter{0.6, 0.2, 0.4, 0.7}}));
    auto saved = make_save_state(project, state);
    REQUIRE(saved);
    auto encoded = encode_save_state(project, saved.value());
    REQUIRE(encoded);
    const auto& rows = encoded.value()["presentation"]["desiredAudioFilters"];
    REQUIRE(rows.size() == 3);
    for (const auto& row : (rows).array_range()) {
        CHECK(row.size() == 4);
        CHECK(row.contains("owner"));
        CHECK(row.contains("target"));
        CHECK(row.contains("filterKind"));
        CHECK(row.contains("params"));
        CHECK_FALSE(row.contains("fadeMs"));
    }
    CHECK(encoded.value()["metadata"]["saveContract"] ==
          empty_wire.value()["metadata"]["saveContract"]);
    auto decoded = decode_save_state(project, encoded.value(), "audio-filter-save.json");
    REQUIRE(decoded);
    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    auto& restored_state = restored.value();
    const PresentationOwner restored_session = restored_state.session_presentation_owner();
    const auto restored_scene = std::get<SceneFrame>(restored_state.flow_stack().back());
    const PresentationOwner restored_owner =
        ScenePresentationOwner{restored_scene.frame_id, restored_scene.scene};
    const AudioFilterTarget restored_target = AudioFilterInstanceTarget{restored_session, radio};
    REQUIRE(restored_state.desired_audio_filters().size() == 3);
    CHECK(restored_state.effective_audio_filter(restored_target, AudioFilterKind::LowPass) ==
          nullptr);
    REQUIRE(restored_state.upsert_desired_audio(
        project,
        {.instance = radio, .owner = restored_session, .asset = id<AssetId>("audio-voice")}));
    const auto* effective =
        restored_state.effective_audio_filter(restored_target, AudioFilterKind::LowPass);
    REQUIRE(effective);
    CHECK(effective->owner == restored_owner);
    CHECK(effective->params == AudioFilterParameters{AudioPassFilter{240.0, 4, 0.9}});
    restored_state.remove_presentation_owned_by(restored_owner);
    effective = restored_state.effective_audio_filter(restored_target, AudioFilterKind::LowPass);
    REQUIRE(effective);
    CHECK(effective->params == AudioFilterParameters{AudioPassFilter{1600.0, 2, 0.8}});

    auto malformed = encoded.value();
    malformed["presentation"].erase("desiredAudioFilters");
    CHECK_FALSE(decode_save_state_wire(malformed, "missing-audio-filters.json"));
    malformed = encoded.value();
    malformed["presentation"]["desiredAudioFilters"] = nullptr;
    CHECK_FALSE(decode_save_state_wire(malformed, "null-audio-filters.json"));
    malformed = encoded.value();
    malformed["presentation"]["desiredAudioFilters"][0]["filterKind"] = "all";
    CHECK_FALSE(decode_save_state_wire(malformed, "all-audio-filters.json"));
    malformed = encoded.value();
    malformed["presentation"]["desiredAudioFilters"][0]["target"] =
        jsoncons::json::object({{"kind", "bus"}, {"purpose", "ui-sound"}});
    CHECK_FALSE(decode_save_state_wire(malformed, "ui-audio-filter.json"));
    malformed = encoded.value();
    malformed["presentation"]["desiredAudioFilters"][0]["params"]["wet"] = 2.0;
    CHECK_FALSE(decode_save_state_wire(malformed, "invalid-audio-filter-params.json"));
    malformed = encoded.value();
    malformed["presentation"]["desiredAudioFilters"][0]["fadeMs"] = 10;
    CHECK_FALSE(decode_save_state_wire(malformed, "retired-audio-filter-shape.json"));
    malformed = encoded.value();
    malformed["presentation"]["desiredAudioFilters"].push_back(rows[0]);
    CHECK_FALSE(decode_save_state(project, malformed, "duplicate-audio-filter.json"));
}

TEST_CASE("Active cinematic save V1 round-trips playback and rejects incomplete or invalid records")
{
    const auto project = load_fixture("scene-program.json", [](jsoncons::json& document) {
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "intro-video"},
                                    {"kind", "video"},
                                    {"path", "assets/video/intro.mp4"},
                                    {"aliases", jsoncons::json::array()},
                                    {"cinematic", true}}));
    });
    auto state = make_state(project);
    auto saved = make_save_state(project, state);
    REQUIRE(saved);
    auto empty_wire = encode_save_state(project, saved.value());
    REQUIRE(empty_wire);
    CHECK(empty_wire.value()["presentation"]["cinematics"] == jsoncons::json::array());

    SavedCinematic movie{.owner = SavedSessionPresentationOwner{},
                         .video = id<AssetId>("intro-video"),
                         .audio_source = compiled::CinematicAudioSource::External,
                         .audio_asset = id<AssetId>("audio-voice"),
                         .background_audio_mix = compiled::CinematicBackgroundAudioMix::Duck,
                         .volume = 0.5,
                         .muted = true};
    movie.playback.transport = {120.0, 1.5,  true,
                                false, true, noveltea::StageMotionRange{100, 900}};
    movie.playback.loop_count = 4;
    movie.presentation.order = -7;
    auto value = saved.value();
    value.cinematics.push_back(movie);
    auto encoded = encode_save_state(project, value);
    REQUIRE(encoded);
    auto decoded = decode_save_state(project, encoded.value(), "cinematic-save.json");
    REQUIRE(decoded);
    auto reencoded = encode_save_state(project, decoded.value());
    REQUIRE(reencoded);
    CHECK(reencoded.value() == encoded.value());

    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    REQUIRE(restored.value().cinematics().size() == 1);
    const auto& live = restored.value().cinematics().front();
    CHECK_FALSE(live.operation);
    CHECK(live.owner == PresentationOwner{restored.value().session_presentation_owner()});
    CHECK(live.playback == movie.playback);

    const auto& row = encoded.value()["presentation"]["cinematics"][0];
    for (const auto& member : row.object_range()) {
        INFO(member.key());
        auto malformed = encoded.value();
        malformed["presentation"]["cinematics"][0].erase(member.key());
        CHECK_FALSE(decode_save_state_wire(malformed, "missing-cinematic-field.json"));
    }
    CHECK(live.presentation == movie.presentation);
    for (const auto& member : row["presentation"].object_range()) {
        INFO(member.key());
        auto malformed = encoded.value();
        malformed["presentation"]["cinematics"][0]["presentation"].erase(member.key());
        CHECK_FALSE(decode_save_state_wire(malformed, "missing-cinematic-option.json"));
    }
    const auto rejects = [&](const std::function<void(jsoncons::json&)>& change) {
        auto malformed = encoded.value();
        change(malformed["presentation"]["cinematics"][0]);
        CHECK_FALSE(decode_save_state(project, malformed, "invalid-cinematic.json"));
    };
    auto missing = encoded.value();
    missing["presentation"].erase("cinematics");
    CHECK_FALSE(decode_save_state_wire(missing, "missing-cinematics.json"));
    rejects([](auto& record) { record["identity"] = 1; });
    rejects([](auto& record) { record["video"] = "audio-voice"; });
    rejects([](auto& record) { record["audioAsset"] = nullptr; });
    rejects([](auto& record) { record["volume"] = 1.5; });
    rejects([](auto& record) { record["playback"]["speed"] = 0.0; });
    rejects([](auto& record) { record["playback"]["timeMs"] = 801.0; });
    rejects([](auto& record) { record["playback"]["stopped"] = true; });
}

TEST_CASE("actor idle selection persists while loop phase remains backend local")
{
    const auto project = load_fixture("scene-program.json", [](jsoncons::json& document) {
        auto& character = document["definitions"]["characters"][0];
        character["idles"] =
            jsoncons::json::array({jsoncons::json::object({{"id", "breathing"},
                                                           {"kind", "bob"},
                                                           {"amplitude", 0.01},
                                                           {"periodMs", 1600},
                                                           {"clock", "gameplay"}})});
        character["defaults"]["idleId"] = "breathing";
    });
    auto state = make_state(project);
    REQUIRE(state.set_actor(project,
                            DesiredActorPresentation{CharacterActorKey{id<CharacterId>("hero")},
                                                     state.session_presentation_owner(),
                                                     id<CharacterId>("hero"),
                                                     id<CharacterPresentationProfileId>("stage"),
                                                     id<CharacterPoseId>("default"),
                                                     id<CharacterExpressionId>("neutral"),
                                                     std::nullopt,
                                                     id<CharacterIdleId>("breathing"),
                                                     {},
                                                     true,
                                                     true}));

    auto saved = make_save_state(project, state);
    REQUIRE(saved);
    REQUIRE(std::ranges::distance(
                stage_features<SavedActorPresentation>(saved.value().stage_features)) == 1);
    CHECK(stage_features<SavedActorPresentation>(saved.value().stage_features).front().idle ==
          id<CharacterIdleId>("breathing"));
    auto encoded = encode_save_state(project, saved.value());
    REQUIRE(encoded);
    CHECK(encoded.value()["presentation"]["stageNodes"][0]["feature"]["idle"] == "breathing");
    CHECK_FALSE(encoded.value()["presentation"]["stageNodes"][0]["feature"].contains("phase"));

    auto restored = test_support::restore_session(project, saved.value());
    REQUIRE(restored);
    REQUIRE(std::ranges::distance(restored.value().actors()) == 1);
    CHECK(restored.value().actors().front().idle == id<CharacterIdleId>("breathing"));

    // Full intensity keeps the record shape saves already have; other weights round-trip.
    CHECK_FALSE(encoded.value()["presentation"]["stageNodes"][0]["feature"].contains("weight"));
    stage_features<SavedActorPresentation>(saved.value().stage_features).front().expression_weight =
        0.25;
    encoded = encode_save_state(project, saved.value());
    REQUIRE(encoded);
    CHECK(encoded.value()["presentation"]["stageNodes"][0]["feature"]["weight"] == 0.25);
    const auto decoded = decode_save_state(project, encoded.value(), "weighted-actor-save.json");
    REQUIRE(decoded);
    restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    CHECK(restored.value().actors().front().expression_weight == 0.25);
}

TEST_CASE("invalid environment restoration is failure atomic")
{
    const auto project = load_fixture("comprehensive.json");
    auto state = make_state(project);
    auto desired = environment(id<PresentationEnvironmentInstanceId>("weather"),
                               state.session_presentation_owner(), "weather");
    desired.asset = id<AssetId>("image-main");
    REQUIRE(state.upsert_presentation_environment(project, desired));
    auto saved = make_save_state(project, state);
    REQUIRE(saved);

    SECTION("missing image resource")
    {
        auto invalid = saved.value();
        stage_features<SavedPresentationEnvironment>(invalid.stage_features).front().asset =
            id<AssetId>("missing-image");
        CHECK_FALSE(test_support::restore_session(project, invalid));
        REQUIRE(std::ranges::distance(state.presentation_environments()) == 1);
        CHECK(state.presentation_environments().front().asset == id<AssetId>("image-main"));
    }

    SECTION("stale Room owner")
    {
        auto invalid = saved.value();
        stage_features<SavedPresentationEnvironment>(invalid.stage_features).front().owner =
            SavedRoomPresentationOwner{id<RoomId>("missing-room")};
        CHECK_FALSE(test_support::restore_session(project, invalid));
        REQUIRE(std::ranges::distance(state.presentation_environments()) == 1);
        CHECK(state.presentation_environments().front().owner ==
              PresentationOwner{state.session_presentation_owner()});
    }
}

TEST_CASE(
    "Session Stage mounts preserve canonical equal-order sequence across save and Room visits")
{
    const auto project = load_fixture("comprehensive.json", [](jsoncons::json& document) {
        auto stage = jsoncons::json(document["stages"][0]);
        stage["id"] = "compass";
        const auto camera = std::ranges::find_if(
            stage["nodes"].array_range().begin(), stage["nodes"].array_range().end(),
            [](const auto& node) { return node["id"] == "camera"; });
        REQUIRE((camera != stage["nodes"].array_range().end()));
        const auto camera_node = *camera;
        stage["nodes"] = jsoncons::json::array({camera_node});
        stage.erase("cast");
        stage.erase("motionTracks");
        document["stages"].push_back(std::move(stage));
        document["sessionStages"] = noveltea::core::json_access::parse(R"([
            {"slotId":"z-first","stage":{"kind":"stage","id":"compass"},"order":4,
             "bounds":{"x":0.75,"y":0,"width":0.25,"height":0.25}},
            {"slotId":"a-second","stage":{"kind":"stage","id":"compass"},"order":4}
        ])")
                                        .value();
    });
    auto state = make_state(project);
    FlowExecutor flow(project, state);
    finish_initial_room_transition(flow);
    REQUIRE(state.desired_mounted_stages().size() == 2);
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start")));
    auto replacement = state.desired_mounted_stages().front();
    replacement.admits_input = false;
    REQUIRE(state.upsert_mounted_stage(project, replacement));
    CHECK(state.desired_mounted_stages().size() == 2);
    const RoomStageCatalog catalog{{1920, 1080}, {}, {}, {}};
    StageOccurrences empty;
    auto first = RoomStageProjection::prepare(empty, catalog, {}, *project.spatial(), {},
                                              state.desired_mounted_stages());
    REQUIRE(first);
    const auto& before = first.value().snapshot();
    REQUIRE(before.stages.size() == 2);
    CHECK(before.stages[0].key.slot.text() == "z-first");
    CHECK(before.stages[1].key.slot.text() == "a-second");
    CHECK_FALSE(std::get<ViewportOutput>(before.outputs[0].target).admits_input);
    CHECK(std::get<ViewportOutput>(before.outputs[0].target).bounds ==
          noveltea::Rect{0.75f, 0, 0.25f, 0.25f});
    const auto visit_owner = state.current_room_presentation_owner();
    REQUIRE(visit_owner);
    REQUIRE(state.upsert_mounted_stage(
        project, {{*visit_owner, id<StageMountSlotId>("visit-only")}, id<StageId>("compass")}));
    const compiled::RoomExitRef exit{id<RoomId>("start"), id<RoomExitId>("north-exit")};
    REQUIRE(flow.start_navigation(id<RoomId>("hall"), exit));
    REQUIRE(flow.advance_room_transition(RoomTransitionStage::ExitCondition));
    REQUIRE(flow.advance_room_transition(RoomTransitionStage::TargetCanEnter));
    REQUIRE(flow.advance_room_transition(RoomTransitionStage::BeforeLeave));
    REQUIRE(flow.advance_room_transition(RoomTransitionStage::BeforeEnter));
    REQUIRE(flow.advance_room_transition(RoomTransitionStage::CommitRoomSwitch));
    const auto hall = id<RoomId>("hall");
    const auto start = id<RoomId>("start");
    const RoomPresentationResolution destination{
        .presentation = {.visit = {hall, start, exit, RoomEntryCause::NavigationAttempt, 2, 1},
                         .background = {},
                         .actors = {},
                         .interactables = {},
                         .props = {},
                         .environments = {},
                         .overlays = {},
                         .hotspots = {}},
        .view = {hall, 1, "", TextMarkup::Plain, {}, {}, {}, {}, {}},
        .eligible_subjects = {}};
    REQUIRE(state.commit_room_navigation(project, destination));
    REQUIRE(flow.advance_room_transition(RoomTransitionStage::AfterLeave));
    REQUIRE(flow.advance_room_transition(RoomTransitionStage::AfterEnter));
    REQUIRE(flow.advance_room_transition(RoomTransitionStage::Complete));
    REQUIRE(flow.complete_room_transition());
    REQUIRE(state.desired_mounted_stages().size() == 2);
    auto next = RoomStageProjection::prepare(first.value(), catalog, {}, *project.spatial(), {},
                                             state.desired_mounted_stages());
    REQUIRE(next);
    CHECK(next.value().snapshot().stages[0].nodes[0].occurrence ==
          before.stages[0].nodes[0].occurrence);
    CHECK(next.value().snapshot().stages[1].nodes[0].occurrence ==
          before.stages[1].nodes[0].occurrence);
    auto saved = make_save_state(project, state);
    REQUIRE(saved);
    auto encoded = encode_save_state(project, saved.value());
    if (!encoded)
        for (const auto& diagnostic : encoded.error())
            WARN(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(encoded);
    auto& mounts = encoded.value()["presentation"]["desiredMountedStages"];
    REQUIRE(mounts.size() == 2);
    CHECK(mounts[0].size() == 8);
    CHECK(mounts[0]["slot"] == "z-first");
    CHECK(mounts[1]["slot"] == "a-second");
    auto missing = encoded.value();
    missing["presentation"].erase("desiredMountedStages");
    CHECK_FALSE(decode_save_state_wire(missing, "missing-mounts.json"));
    auto unknown = encoded.value();
    unknown["presentation"]["desiredMountedStages"][0]["mountSequence"] = 0;
    CHECK_FALSE(decode_save_state_wire(unknown, "unknown-mount-field.json"));
    auto duplicate = encoded.value();
    duplicate["presentation"]["desiredMountedStages"].push_back(mounts[0]);
    CHECK_FALSE(decode_save_state(project, duplicate, "duplicate-mount.json"));
    auto decoded = decode_save_state(project, encoded.value(), "stage-mounts.json");
    REQUIRE(decoded);
    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    const auto& restored_mounts = restored.value().desired_mounted_stages();
    REQUIRE(restored_mounts.size() == 2);
    CHECK(restored_mounts[0].mount_sequence == 0);
    CHECK(restored_mounts[1].mount_sequence == 1);
    auto loaded =
        RoomStageProjection::prepare(empty, catalog, {}, *project.spatial(), {}, restored_mounts);
    REQUIRE(loaded);
    CHECK(loaded.value().snapshot().stages[0].key.slot == before.stages[0].key.slot);
    CHECK(loaded.value().snapshot().stages[1].key.slot == before.stages[1].key.slot);
}

TEST_CASE("Stage cast Character humanoid intents round-trip without playback phase",
          "[model][character][save-contract]")
{
    const auto project = load_fixture("comprehensive.json", [](jsoncons::json& document) {
        document["resources"]["assets"].push_back(noveltea::core::json_access::parse(R"({
          "id":"hero-model","kind":"model","path":"assets/.prepared-models/hero-model/model.ntpm",
          "aliases":[],"modelSpawn":{
            "sourceRevision":"sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
            "defaultScene":0,"scenes":[{
              "name":"Scene","roots":[0],"nodeMaterials":[{"node":0,"slots":[],"mesh":0},{"node":1,"slots":[]},{"node":2,"slots":[]}],
              "rootKeys":{"Root":0},"textureKeys":{},"unlitMaterials":[],
              "model":{"asset":{"kind":"asset","id":"hero-model"},"scene":0,"activeNodeCount":3,
                "ozzClipCount":1,"structureHash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                "clipKeys":{"Idle":0},"nodeKeys":{"Root":0,"Mid":1,"End":2},
                "playbackCatalog":{"nodeCount":3,"writableNodes":[0,1,2],"nodeParents":[null,0,1],
                  "morphChannels":[{"node":0,"target":0}],"morphKeys":{"Smile":[{"node":0,"target":0}]},
                  "clips":[{"duration":1,"channels":[],"morphChannels":[{"node":0,"target":0}]}]}}}]
          }
        })")
                                                      .value());
        auto& hero = document.at("definitions").at("characters").at(0);
        hero["profiles"].push_back(noveltea::core::json_access::parse(R"({
          "id":"world","kind":"model-3d","asset":{"kind":"asset","id":"hero-model"},
          "scene":"Scene","defaultPoseId":"idle","poses":[{"id":"idle","clip":"Idle"}],
          "gazeBinding":{"head":"End","neck":"Mid","chest":"Root"},
          "gaze":{"kind":"activeCamera"}
        })")
                                       .value());
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"humanoid-world","space":"world-3d","nodes":[
            {"id":"camera","camera":{"projection":"perspective-3d","fovDeg":50}},
            {"id":"hero-anchor"}],"cast":[{"id":"hero-cast","node":["hero-anchor"],
              "character":{"kind":"character","id":"hero"},"profileId":"world","condition":{"kind":"always"}}]
        })")
                                         .value());
        document["roomStageMounts"]["start"].push_back(noveltea::core::json_access::parse(R"({
          "slotId":"humanoid","stage":{"kind":"stage","id":"humanoid-world"}
        })")
                                                           .value());
    });
    auto state = make_state(project);
    FlowExecutor flow(project, state);
    finish_initial_room_transition(flow);
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    const auto owner = state.current_room_presentation_owner();
    REQUIRE(owner);
    const auto stage_id = id<StageId>("humanoid-world");
    const auto& cast = project.spatial()->stages.at(stage_id).cast.front();
    const auto address = stage_cast_model_address(stage_id, cast);
    const auto slot = id<StageMountSlotId>("humanoid");
    const StageNodeKey key{{*owner, slot}, address};
    const auto model =
        select_stage_cast_model(project, *project.find_character(cast.character), cast);
    REQUIRE(model);
    const auto gaze = apply_model_playback_command(
        *model, nullptr,
        {.target = {slot, address},
         .action = compiled::ModelPlaybackAction::SetGaze,
         .gaze = ModelGazeIntent{ModelWorldPointTarget{{1, 2, 3}}, 200}});
    REQUIRE(gaze);
    const auto intents = apply_model_playback_command(
        *model, &gaze.value(),
        {.target = {slot, address},
         .action = compiled::ModelPlaybackAction::SetIk,
         .ik = std::vector<ModelIkIntent>{
             {ModelIkChain{ModelIkNodes{0, 1, 2}, ModelWorldPointTarget{{2, 1, 0}}}, 300}}});
    REQUIRE(intents);
    REQUIRE(state.set_model_playback(project, key, intents.value()));
    auto saved = make_save_state(project, state);
    REQUIRE(saved);
    REQUIRE(saved.value().model_playback.size() == 1);
    CHECK(saved.value().model_playback.begin()->second.entries.empty());
    CHECK(state.model_playback_state().at(key).gaze_smooth_ms() == 200);
    CHECK(state.model_playback_state().at(key).ik().front().smooth_ms == 300);
    auto encoded = encode_save_state(project, saved.value());
    REQUIRE(encoded);
    auto decoded = decode_save_state(project, encoded.value(), "character-humanoid-save.json");
    REQUIRE(decoded);
    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    REQUIRE(restored.value().model_playback_state().size() == 1);
    const auto& playback = restored.value().model_playback_state().begin()->second;
    CHECK(playback.save_snapshot() == intents.value().save_snapshot());
    CHECK_FALSE(playback.gaze_smooth_ms());
    CHECK_FALSE(playback.ik().front().smooth_ms);
    CHECK(playback.entries().empty());
    auto initial = initial_character_model_playback(*model);
    REQUIRE(initial);
    CHECK(initial.value().entries().empty()); // cast validator constructs intent-only attachment
    const auto room = resolve_room(project, restored.value());
    RuntimeWorld world(project, restored.value());
    StageOccurrences previous;
    StageProjectionTransaction transaction{previous};
    auto publication = PresentationProjector::prepare(project, world, restored.value(), &room,
                                                      nullptr, &transaction);
    REQUIRE(publication);
    REQUIRE(transaction.candidate);
    const auto& snapshot = transaction.candidate->snapshot();
    REQUIRE(snapshot.model_playback.size() == 1);
    const auto* mounted = transaction.candidate->resolve(snapshot.model_playback.begin()->first);
    REQUIRE(mounted);
    const auto attachment = std::ranges::find_if(
        mounted->attachments, [](const auto& item) { return std::holds_alternative<Model>(item); });
    REQUIRE(attachment != mounted->attachments.end());
    const auto character = initial_character_model_playback(std::get<Model>(*attachment));
    REQUIRE(character);
    REQUIRE(character.value().entries().size() == 1);
    CHECK(character.value().entries().begin()->second.elapsed == 0);
}

TEST_CASE("immutable Room loops and Character idles reconstruct after load without save records")
{
    const auto project = load_fixture("comprehensive.json", [](jsoncons::json& document) {
        auto& character = document["definitions"]["characters"][0];
        character["idles"] =
            jsoncons::json::array({jsoncons::json::object({{"id", "breathing"},
                                                           {"kind", "pulse"},
                                                           {"amplitude", 0.02},
                                                           {"periodMs", 1800},
                                                           {"clock", "gameplay"}})});
        character["defaults"]["idleId"] = "breathing";
        auto& rooms = document["definitions"]["rooms"];
        auto room =
            std::find_if(rooms.array_range().begin(), rooms.array_range().end(),
                         [](const jsoncons::json& value) { return value["id"] == "start"; });
        REQUIRE((room != rooms.array_range().end()));
        (*room)["scriptHooks"] = jsoncons::json::array();
        auto stage = std::ranges::find_if(
            document["stages"].array_range().begin(), document["stages"].array_range().end(),
            [](const auto& value) { return value["id"] == "room:start:default"; });
        REQUIRE((stage != document["stages"].array_range().end()));
        (*stage)["cast"] = noveltea::core::json_access::parse(R"([
            {"id":"hero-cast","node":["key-placement"],"character":{"kind":"character","id":"hero"},
                "condition":{"kind":"always"}}
        ])")
                               .value();
        (*stage)["nodes"].push_back(noveltea::core::json_access::parse(R"({
            "id":"rain","visual":{"kind":"image","image":{"kind":"asset","id":"image-main"}},
            "materialApplication":{"material":{"kind":"material","id":"sprite-material"},"parameters":[],"textures":[]},
            "bounds":{"x":0,"y":0,"width":1920,"height":1080},"plane":"world-overlay",
            "painterOrder":4,"visualClock":"gameplay","scrollPerSecond":[0,0.1],"visualOpacity":0.6
        })")
                                        .value());
    });
    auto state = make_state(project);
    FlowExecutor flow(project, state);
    finish_initial_room_transition(flow);
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    REQUIRE(state.move_character(project, id<CharacterId>("hero"),
                                 compiled::RoomLocation{id<RoomId>("start")}));
    const auto before = resolve_room(project, state);
    const auto inspect_loop = [&](SessionState& session, const ResolvedRoomPresentation& room) {
        RuntimeWorld world(project, session);
        StageOccurrences previous;
        StageProjectionTransaction transaction{previous};
        auto publication =
            PresentationProjector::prepare(project, world, session, &room, nullptr, &transaction);
        REQUIRE(publication);
        REQUIRE(transaction.candidate);
        const auto& snapshot = transaction.candidate->snapshot();
        for (const auto& stage : snapshot.stages)
            for (const auto& node : stage.nodes)
                if (node.key.address.terminal.size() == 1 &&
                    node.key.address.terminal.front().text() == "rain")
                    for (const auto& attachment : node.attachments)
                        if (const auto* visual = std::get_if<Visual>(&attachment)) {
                            CHECK(visual->scroll_per_second.y == Catch::Approx(0.1));
                            CHECK(visual->clock == LayoutClockDomain::Gameplay);
                            REQUIRE(visual->color);
                            CHECK(visual->color->a == Catch::Approx(0.6));
                            return;
                        }
        FAIL("authored Stage loop was not mounted");
    };
    const auto check_idle = [&](SessionState& session, const ResolvedRoomPresentation& resolved) {
        RuntimeWorld world(project, session);
        auto owner = session.current_room_presentation_owner();
        REQUIRE(owner);
        auto visuals =
            build_stage_cast_visuals(project, world, session, *owner, resolved.stage_drafts);
        REQUIRE(visuals);
        REQUIRE(visuals.value().size() == 1);
        REQUIRE(visuals.value().front().actor.idle);
        CHECK(visuals.value().front().actor.idle->id == id<CharacterIdleId>("breathing"));
    };
    inspect_loop(state, before);
    check_idle(state, before);

    auto saved = make_save_state(project, state);
    REQUIRE(saved);
    CHECK(stage_features<SavedPresentationEnvironment>(saved.value().stage_features).empty());
    auto restored = test_support::restore_session(project, saved.value());
    REQUIRE(restored);
    const auto after = resolve_room(project, restored.value());
    inspect_loop(restored.value(), after);
    check_idle(restored.value(), after);
}

TEST_CASE("save preflight permits logical blockers and rejects unsafe session states")
{
    const auto project = load_fixture("scene-program.json");

    SECTION("input and duration blockers retain snapshot-local ownership")
    {
        auto state = make_state(project);
        FlowExecutor flow(project, state);
        REQUIRE(flow.block_top(FlowBlockerKind::Input));
        auto input = make_save_state(project, state);
        REQUIRE(input);
        REQUIRE(input.value().blocker);
        CHECK(std::get<SavedInputBlocker>(*input.value().blocker).owner.value == 1);

        const auto blocker = *state.blocker();
        REQUIRE(flow.cancel_blocker(flow_blocker_owner(blocker), flow_blocker_handle(blocker)));
        auto duration = DurationWait::create(500ms);
        REQUIRE(duration);
        REQUIRE(flow.block_duration(duration.value()));
        const auto active = std::get<DurationFlowBlocker>(*state.blocker());
        REQUIRE(flow.advance_duration_blocker(active.owner, active.handle, 125ms));
        auto saved_duration = make_save_state(project, state);
        REQUIRE(saved_duration);
        REQUIRE(saved_duration.value().blocker);
        CHECK(std::get<SavedDurationBlocker>(*saved_duration.value().blocker).remaining == 375ms);
    }

    SECTION("presentation waits are rejected rather than reconstructed as post-operation state")
    {
        auto state = make_state(project);
        FlowExecutor flow(project, state);
        REQUIRE(flow.block_top(FlowBlockerKind::Presentation));
        auto snapshot = make_save_state(project, state);
        REQUIRE_FALSE(snapshot);
        CHECK(snapshot.error().front().code == "save.presentation_blocker_active");
    }

    SECTION("audio waits are rejected rather than reconstructed as post-operation state")
    {
        auto state = make_state(project);
        FlowExecutor flow(project, state);
        REQUIRE(flow.block_top(FlowBlockerKind::Audio));
        auto snapshot = make_save_state(project, state);
        REQUIRE_FALSE(snapshot);
        CHECK(snapshot.error().front().code == "save.audio_blocker_active");
    }

    SECTION("opaque script suspension is rejected")
    {
        auto state = make_state(project);
        FlowExecutor flow(project, state);
        REQUIRE(flow.block_top(FlowBlockerKind::Script));
        auto snapshot = make_save_state(project, state);
        REQUIRE_FALSE(snapshot);
        CHECK(snapshot.error().front().code == "save.opaque_script_suspension");
    }

    SECTION("an active Stage Activity is never persisted")
    {
        auto state = make_state(project);
        FlowExecutor flow(project, state);
        auto before = make_save_state(project, state);
        REQUIRE(before);
        auto encoded = encode_save_state(project, before.value());
        REQUIRE(encoded);
        encoded.value()["blocker"] =
            jsoncons::json::object({{"kind", "stage-activity"}, {"owner", 1}});
        CHECK_FALSE(decode_save_state_wire(encoded.value(), "illegal-activity-save.json"));
        REQUIRE(flow.block_top(FlowBlockerKind::StageActivity));
        auto snapshot = make_save_state(project, state);
        REQUIRE_FALSE(snapshot);
        CHECK(snapshot.error().front().code == "save.stage_activity_active");
        const auto active = std::get<StageActivityFlowBlocker>(*state.blocker());
        CHECK(flow_blocker_kind(*state.blocker()) == FlowBlockerKind::StageActivity);
        REQUIRE(flow.resume_blocker(active.owner, active.handle));
        REQUIRE(flow.block_top(FlowBlockerKind::StageActivity));
        CHECK_FALSE(flow.resume_blocker(active.owner, active.handle));
        CHECK(std::holds_alternative<StageActivityFlowBlocker>(*state.blocker()));
    }

    SECTION("execution faults are rejected deterministically")
    {
        auto state = make_state(project);
        FlowExecutor flow(project, state);
        REQUIRE_FALSE(flow.apply_target(FlowTarget{id<DialogueId>("missing")}));
        auto snapshot = make_save_state(project, state);
        REQUIRE_FALSE(snapshot);
        REQUIRE(snapshot.error().size() == 1);
        CHECK(snapshot.error()[0].code == "save.execution_fault");
    }
}

TEST_CASE("typed save codec strictly decodes and links a save against its CompiledProject")
{
    const auto project = load_fixture("trait-properties-localization.json");
    auto state = make_state(project);
    PropertyResolver properties(project, state);
    REQUIRE(properties.set_global(id<PropertyId>("flag"), RuntimeValue{true}));
    REQUIRE(properties.set(PropertyOwnerRef{id<RoomId>("start")}, id<PropertyId>("mood"),
                           RuntimeValue{std::string{"tense"}}));
    auto snapshot = make_save_state(project, state);
    REQUIRE(snapshot);

    auto encoded = encode_save_state(project, snapshot.value());
    REQUIRE(encoded);
    CHECK(encoded.value()["schema"] == "noveltea.save.state");
    CHECK_FALSE(encoded.value().contains("version"));
    CHECK(encoded.value()["metadata"]["saveContract"] == project.save_contract());

    auto decoded = decode_save_state(project, encoded.value(), "save-fixture.json");
    REQUIRE(decoded);
    CHECK(decoded.value().metadata.project == project.identity().id);
    CHECK(decoded.value().property_overrides.size() == 2);

    SECTION("unknown wire fields and duplicate semantic records are rejected")
    {
        auto invalid = encoded.value();
        invalid["unexpected"] = true;
        CHECK_FALSE(decode_save_state_wire(invalid, "save-fixture.json"));

        invalid = encoded.value();
        invalid["propertyOverrides"].push_back(invalid["propertyOverrides"][0]);
        CHECK_FALSE(decode_save_state(project, invalid, "save-fixture.json"));
    }

    SECTION("retired Item Stack save shapes and Property owner kinds are rejected")
    {
        auto invalid = encoded.value();
        invalid["runtimeWorld"]["nextItemStackId"] = 1;
        CHECK_FALSE(decode_save_state_wire(invalid, "save-fixture.json"));

        invalid = encoded.value();
        invalid["itemStacks"] = jsoncons::json::array();
        CHECK_FALSE(decode_save_state_wire(invalid, "save-fixture.json"));

        invalid = encoded.value();
        invalid["propertyOverrides"].push_back(jsoncons::json::object(
            {{"target", jsoncons::json::object({{"kind", "item-stack"}, {"id", "ended-stack"}})},
             {"property", "quality"},
             {"value", "ordinary"}}));
        CHECK_FALSE(decode_save_state(project, invalid, "save-fixture.json"));
    }

    SECTION("Save Contract mismatch and missing contract data reject the entire candidate")
    {
        auto mismatched = encoded.value();
        mismatched["metadata"]["saveContract"] = "sc2:00000000000000000000000000000000";
        auto rejected = decode_save_state(project, mismatched, "save-fixture.json");
        REQUIRE_FALSE(rejected);
        CHECK(std::any_of(
            rejected.error().begin(), rejected.error().end(),
            [](const Diagnostic& item) { return item.code == "save_codec.contract_mismatch"; }));

        auto missing = encoded.value();
        missing["metadata"].erase("saveContract");
        CHECK_FALSE(decode_save_state_wire(missing, "save-fixture.json"));
    }

    SECTION(
        "Project version metadata may change when Project identity and Save Contract remain exact")
    {
        const auto version_changed =
            load_fixture("trait-properties-localization.json", [](jsoncons::json& document) {
                document["project"]["version"] = "99.0.0";
            });
        CHECK(version_changed.identity().id == project.identity().id);
        CHECK(version_changed.identity().version != project.identity().version);
        CHECK(version_changed.save_contract() == project.save_contract());
        auto compatible = decode_save_state(version_changed, encoded.value(), "save-fixture.json");
        REQUIRE(compatible);
        CHECK(compatible.value().metadata.project_version == project.identity().version);
    }

    SECTION("project-aware linking rejects stale references and invalid typed values")
    {
        auto dynamic = encoded.value();
        dynamic["propertyOverrides"][0]["property"] = "missing";
        CHECK(decode_save_state(project, dynamic, "save-fixture.json"));

        auto invalid = encoded.value();
        invalid["propertyOverrides"][0]["value"] = "not-a-boolean";
        CHECK_FALSE(decode_save_state(project, invalid, "save-fixture.json"));
    }

    SECTION("zero-duration logical timers remain valid save values")
    {
        auto valid = encoded.value();
        valid["logicalTimers"].push_back(
            jsoncons::json::object({{"id", 1}, {"remainingMs", 0}, {"repeatMs", nullptr}}));
        auto timer_save = decode_save_state(project, valid, "save-fixture.json");
        REQUIRE(timer_save);
        REQUIRE(timer_save.value().logical_timers.size() == 1);
        CHECK(timer_save.value().logical_timers.front().remaining == 0ms);
    }

    SECTION("native invalid text-log discriminants are rejected before encoding")
    {
        auto invalid = snapshot.value();
        invalid.text_log.push_back(TextLogEntry{static_cast<TextLogEntryKind>(255),
                                                SystemTextLogOrigin{}, std::nullopt, "bad",
                                                TextMarkup::Plain});
        CHECK_FALSE(validate_save_state(project, invalid, "save-fixture.json"));
        CHECK_FALSE(encode_save_state(project, invalid));
    }

    SECTION("text encoding rejects invalid UTF-8 without entering a throwing JSON path")
    {
        auto invalid = snapshot.value();
        invalid.text_log.push_back(TextLogEntry{TextLogEntryKind::Notification,
                                                SystemTextLogOrigin{}, std::nullopt,
                                                std::string{"\xc3\x28", 2}, TextMarkup::Plain});
        auto text = encode_save_state_text(project, invalid);
        REQUIRE_FALSE(text);
        CHECK(text.error().front().code == "save_codec.invalid_utf8");
    }

    SECTION("stale selected-exit Room references fail without dereferencing missing data")
    {
        const auto room_project = load_fixture("comprehensive.json");
        auto room_snapshot = make_save_state(room_project, make_state(room_project));
        REQUIRE(room_snapshot);
        REQUIRE(room_snapshot.value().flow_stack.size() == 1);
        auto& frame = std::get<SavedRoomTransitionFrame>(room_snapshot.value().flow_stack.front());
        frame.source_room = id<RoomId>("missing-room");
        frame.selected_exit =
            compiled::RoomExitRef{id<RoomId>("missing-room"), id<RoomExitId>("missing-exit")};
        CHECK_FALSE(validate_save_state(room_project, room_snapshot.value(), "save-fixture.json"));
    }

    SECTION("a save from another Project is rejected")
    {
        auto invalid = encoded.value();
        invalid["metadata"]["project"] = "other-project";
        CHECK_FALSE(decode_save_state(project, invalid, "save-fixture.json"));
    }
}

TEST_CASE("typed save restoration atomically reconstructs fresh session ownership")
{
    const auto project = load_fixture("trait-properties-localization.json");
    auto state = make_state(project);
    PropertyResolver properties(project, state);
    const auto start = PropertyOwnerRef{id<RoomId>("start")};
    const auto hall = PropertyOwnerRef{id<RoomId>("hall")};
    const auto tower = PropertyOwnerRef{id<RoomId>("tower")};
    const auto visits = id<PropertyId>("visit-count");
    const auto enabled = id<PropertyId>("enabled");

    REQUIRE(properties.set(start, visits, RuntimeValue{std::int64_t{5}}));
    REQUIRE(properties.set(hall, visits, RuntimeValue{std::int64_t{9}}));
    REQUIRE(properties.set(start, enabled, RuntimeValue{false}));
    REQUIRE(state.advance_time(125ms));
    auto timer = state.start_logical_timer(500ms);
    REQUIRE(timer);
    FlowExecutor flow(project, state);
    auto duration = DurationWait::create(300ms);
    REQUIRE(duration);
    REQUIRE(flow.block_duration(duration.value()));

    auto snapshot = make_save_state(project, state);
    REQUIRE(snapshot);
    auto restored = test_support::restore_session(project, snapshot.value());
    REQUIRE(restored);
    PropertyResolver restored_properties(project, restored.value());

    CHECK(restored.value().play_time() == 125ms);
    REQUIRE(restored.value().logical_timers().size() == 1);
    CHECK(restored.value().logical_timers().front().remaining == 500ms);
    REQUIRE(restored.value().blocker());
    REQUIRE(std::holds_alternative<DurationFlowBlocker>(*restored.value().blocker()));
    CHECK(std::get<DurationFlowBlocker>(*restored.value().blocker()).remaining == 300ms);
    CHECK(flow_frame_id(restored.value().flow_stack().front()).number() !=
          flow_frame_id(state.flow_stack().front()).number());
    const auto start_visits = restored_properties.get(start, visits);
    const auto hall_visits = restored_properties.get(hall, visits);
    const auto tower_visits = restored_properties.get(tower, visits);
    const auto start_enabled = restored_properties.get(start, enabled);
    REQUIRE(start_visits);
    REQUIRE(hall_visits);
    REQUIRE(tower_visits);
    REQUIRE(start_enabled);
    CHECK(std::get<RuntimeValue>(start_visits.value()) == RuntimeValue{std::int64_t{5}});
    CHECK(std::get<RuntimeValue>(hall_visits.value()) == RuntimeValue{std::int64_t{9}});
    CHECK(std::get<RuntimeValue>(tower_visits.value()) == RuntimeValue{std::int64_t{3}});
    CHECK(std::get<RuntimeValue>(start_enabled.value()) == RuntimeValue{false});

    REQUIRE(properties.unset(hall, visits));
    auto without_child = make_save_state(project, state);
    REQUIRE(without_child);
    auto restored_without_child = test_support::restore_session(project, without_child.value());
    REQUIRE(restored_without_child);
    PropertyResolver fallback(project, restored_without_child.value());
    const auto fallback_visits = fallback.get(hall, visits);
    REQUIRE(fallback_visits);
    CHECK(std::get<RuntimeValue>(fallback_visits.value()) == RuntimeValue{std::int64_t{7}});
}

TEST_CASE("schema-less dynamic properties survive save encode decode and restore exactly")
{
    const auto project = load_fixture("trait-properties-localization.json");
    auto state = make_state(project);
    PropertyResolver properties(project, state);
    const auto global = id<PropertyId>("runtime-global");
    const auto local = id<PropertyId>("runtime-local");
    const PropertyOwnerRef start{id<RoomId>("start")};
    const PropertyOwnerRef hall{id<RoomId>("hall")};

    REQUIRE(properties.set_global(global, RuntimeValue{}));
    REQUIRE(properties.set(start, local, RuntimeValue{std::string{"created-at-runtime"}}));

    auto snapshot = make_save_state(project, state);
    REQUIRE(snapshot);
    auto encoded = encode_save_state(project, snapshot.value());
    REQUIRE(encoded);
    auto decoded = decode_save_state(project, encoded.value(), "dynamic-properties-save.json");
    REQUIRE(decoded);
    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    PropertyResolver restored_properties(project, restored.value());

    const auto restored_global = restored_properties.get_global(global);
    REQUIRE(restored_global);
    REQUIRE(std::holds_alternative<RuntimeValue>(restored_global.value()));
    CHECK(std::holds_alternative<std::monostate>(std::get<RuntimeValue>(restored_global.value())));

    const auto restored_local = restored_properties.get(start, local);
    REQUIRE(restored_local);
    CHECK(std::get<RuntimeValue>(restored_local.value()) ==
          RuntimeValue{std::string{"created-at-runtime"}});

    const auto absent_local = restored_properties.get(hall, local);
    REQUIRE(absent_local);
    CHECK(std::holds_alternative<MissingPropertyValue>(absent_local.value()));
}

TEST_CASE("typed restore supports completed Room and nested Scene to Dialogue flow")
{
    SECTION("completed Room reconstructs deterministic definition-owned presentation")
    {
        const auto project = load_fixture("trait-properties-localization.json");
        auto snapshot = make_save_state(project, make_state(project));
        REQUIRE(snapshot);
        snapshot.value().mode = RoomMode{id<RoomId>("start")};
        snapshot.value().flow_stack.clear();
        snapshot.value().blocker.reset();
        snapshot.value().execution_provenance.clear();
        snapshot.value().room_visits = {{id<RoomId>("start"), 1}};
        snapshot.value().room_entry_sequence = 1;
        snapshot.value().active_room_visit = RoomVisitContext{
            id<RoomId>("start"), std::nullopt, std::nullopt, RoomEntryCause::Entrypoint, 1, 1};
        auto restored = test_support::restore_session(project, snapshot.value());
        REQUIRE(restored);
        CHECK(std::holds_alternative<RoomMode>(restored.value().mode()));
        CHECK(restored.value().flow_stack().empty());
        REQUIRE(restored.value().mounted_layouts().size() == 2);
        const auto overlay = std::find_if(
            restored.value().mounted_layouts().begin(), restored.value().mounted_layouts().end(),
            [](const DesiredMountedLayout& layout) {
                return std::holds_alternative<RoomOverlayLayoutMountKey>(layout.key);
            });
        const auto placement = std::find_if(
            restored.value().mounted_layouts().begin(), restored.value().mounted_layouts().end(),
            [](const DesiredMountedLayout& layout) {
                return std::holds_alternative<RoomPlacementLayoutMountKey>(layout.key);
            });
        REQUIRE(overlay != restored.value().mounted_layouts().end());
        REQUIRE(placement != restored.value().mounted_layouts().end());
        CHECK(overlay->policy.visibility == LayoutVisibility::Visible);
        CHECK(placement->policy.visibility == LayoutVisibility::Visible);
        CHECK(placement->policy.local_order == 1024);
    }

    SECTION("nested Dialogue frame receives fresh ownership and restores its input wait")
    {
        const auto project = load_fixture("scene-program.json");
        auto snapshot = make_save_state(project, make_state(project));
        REQUIRE(snapshot);
        REQUIRE(snapshot.value().flow_stack.size() == 1);
        snapshot.value().flow_stack.push_back(SavedDialogueFrame{
            SavedFlowFrameId{2},
            id<DialogueId>("intro"),
            {id<DialogueBlockId>("start"), id<DialogueSegmentId>("intro-line"), std::nullopt,
             DialogueFramePosition::Stage::PresentSegment, 0, false},
            {},
            {},
            CallerDestination{}});
        REQUIRE(snapshot.value().execution_provenance.size() == 1);
        auto& root_provenance = snapshot.value().execution_provenance.front();
        root_provenance.state = ExecutionState::Suspended;
        snapshot.value().execution_provenance.push_back(SavedExecutionProvenance{
            .id = 2,
            .active_frame = SavedFlowFrameId{2},
            .parent = root_provenance.id,
            .root = root_provenance.id,
            .relationship = ExecutionRelationship::Call,
            .source = root_provenance.id,
            .state = ExecutionState::Waiting,
        });
        snapshot.value().blocker = SavedInputBlocker{SavedFlowFrameId{2}};
        auto restored = test_support::restore_session(project, snapshot.value());
        REQUIRE(restored);
        REQUIRE(restored.value().flow_stack().size() == 2);
        CHECK(std::holds_alternative<SceneFrame>(restored.value().flow_stack().front()));
        CHECK(std::holds_alternative<DialogueFrame>(restored.value().flow_stack().back()));
        REQUIRE(restored.value().blocker());
        CHECK(flow_blocker_owner(*restored.value().blocker()) ==
              flow_frame_id(restored.value().flow_stack().back()));
    }

    SECTION("transient Scene roots retain their ResumeRoom destination")
    {
        const auto project = load_fixture("scene-program.json");
        auto snapshot = make_save_state(project, make_state(project));
        REQUIRE(snapshot);
        auto& root = std::get<SavedSceneFrame>(snapshot.value().flow_stack.front());
        root.destination = ResumeRoomDestination{id<RoomId>("start")};
        auto restored = test_support::restore_session(project, snapshot.value());
        REQUIRE(restored);
        CHECK(std::holds_alternative<ResumeRoomDestination>(
            flow_return_destination(restored.value().flow_stack().front())));
    }
}

TEST_CASE("motion save records contain reconstructible intent and reject disposable playback state")
{
    const auto project = load_fixture("scene-program.json", [](jsoncons::json& document) {
        jsoncons::json motion =
            jsoncons::json::object({{"id", "idle"}, {"kind", "sprite-sequence"}});
        motion["markers"] =
            jsoncons::json::array({jsoncons::json::object({{"id", "open"}, {"timeMs", 50}})});
        motion["frames"] = jsoncons::json::array({jsoncons::json::object(
            {{"image", jsoncons::json::object({{"kind", "asset"}, {"id", "image-main"}})},
             {"durationMs", 100}})});
        document["resources"]["animations"] = jsoncons::json::array({jsoncons::json::object(
            {{"id", "key-motion"},
             {"canvas", jsoncons::json::object({{"width", 64}, {"height", 32}})},
             {"defaultMotionId", "idle"},
             {"motions", jsoncons::json::array({motion})}})});
        auto key =
            std::ranges::find_if(document["definitions"]["interactables"].array_range().begin(),
                                 document["definitions"]["interactables"].array_range().end(),
                                 [](const auto& value) { return value["id"] == "key"; });
        REQUIRE((key != document["definitions"]["interactables"].array_range().end()));
        (*key)["presentation"]["visual"] = jsoncons::json::object(
            {{"kind", "animation"},
             {"animation", jsoncons::json::object({{"kind", "animation"}, {"id", "key-motion"}})},
             {"motionId", nullptr},
             {"playback", nullptr}});
    });
    auto state = make_state(project);
    const PresentationOwner owner{state.session_presentation_owner()};
    const MotionSelectionTarget target =
        InteractableMotionTarget{id<InteractableInstanceId>("key")};
    const MotionPlaybackPolicy policy{MotionRepeat::Loop, 0.5,
                                      LayoutClockDomain::UnscaledPresentation, "open",
                                      MotionLoopRange{"open", "end"}};
    REQUIRE(state.upsert_motion_selection(project,
                                          {owner, target, id<AnimationMotionId>("idle"), policy}));
    auto save = make_save_state(project, state);
    REQUIRE(save);
    REQUIRE(save.value().motion_selections.size() == 1);
    auto encoded = encode_save_state(project, save.value());
    REQUIRE(encoded);
    auto decoded = decode_save_state(project, encoded.value(), "motion-save.json");
    REQUIRE(decoded);
    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);
    REQUIRE(restored.value().motion_selections().size() == 1);
    CHECK(restored.value().motion_selections().front().policy == policy);
    auto document = encoded.value();
    REQUIRE(document["presentation"]["motionSelections"].size() == 1);
    for (const auto* field : {"elapsedMs", "frame", "paused", "seekTime", "decoder"}) {
        auto invalid = document;
        invalid["presentation"]["motionSelections"][0][field] = 1;
        CHECK_FALSE(decode_save_state_wire(invalid, "motion-save.json"));
    }
    auto missing = document;
    missing["presentation"].erase("motionSelections");
    CHECK_FALSE(decode_save_state_wire(missing, "motion-save.json"));
    for (const auto* marker : {"missing", ""}) {
        auto invalid_range = document;
        invalid_range["presentation"]["motionSelections"][0]["policy"]["loopRange"]["start"] =
            marker;
        CHECK_FALSE(decode_save_state(project, invalid_range, "motion-save.json"));
        auto invalid = document;
        invalid["presentation"]["motionSelections"][0]["policy"]["initialMarker"] = marker;
        CHECK_FALSE(decode_save_state(project, invalid, "motion-save.json"));
    }
    auto duplicate = document;
    duplicate["presentation"]["motionSelections"].push_back(
        duplicate["presentation"]["motionSelections"][0]);
    CHECK_FALSE(decode_save_state(project, duplicate, "motion-save.json"));
    noveltea::runtime::RuntimeWorld world(project, state);
    REQUIRE(world.destroy(GameplayInstanceRef{id<InteractableInstanceId>("key")}));
    auto after_destroy = make_save_state(project, state);
    REQUIRE(after_destroy);
    CHECK(after_destroy.value().motion_selections.empty());
    CHECK(encode_save_state(project, after_destroy.value()));
}

TEST_CASE("Material Parameter and postprocess Desired State round-trips through save restore")
{
    const auto project = load_fixture("scene-program.json", [](jsoncons::json& document) {
        auto material = std::ranges::find_if(
            document["resources"]["materialInterfaces"].array_range().begin(),
            document["resources"]["materialInterfaces"].array_range().end(),
            [](const auto& value) { return value["id"] == "sprite-material"; });
        REQUIRE((material != document["resources"]["materialInterfaces"].array_range().end()));
        (*material)["parameters"].push_back(jsoncons::json::object(
            {{"name", "u_runtime"}, {"type", "float"}, {"rendererBinding", nullptr}}));
        auto alternate = *material;
        alternate["id"] = "alternate-material";
        document["resources"]["materialInterfaces"].push_back(std::move(alternate));
        for (auto& entry : document["resources"]["materialInterfaces"].array_range())
            if (entry["id"] == "scene-postprocess-material")
                for (const auto* type : {"curve", "gradient"})
                    entry["parameters"].push_back(
                        jsoncons::json::object({{"name", std::string{"u_"} + type},
                                                {"type", type},
                                                {"rendererBinding", nullptr}}));
    });
    auto state = make_state(project);
    const PresentationOwner owner{state.session_presentation_owner()};
    const auto sprite_material = id<MaterialId>("sprite-material");
    const auto alternate_material = id<MaterialId>("alternate-material");
    const auto postprocess_material = id<MaterialId>("scene-postprocess-material");

    REQUIRE(state.upsert_background_override(
        project,
        DesiredBackgroundOverride{owner, compiled::BackgroundPresentation{
                                             std::nullopt, std::string{"#ffffff"},
                                             compiled::BackgroundFit::Cover, sprite_material}}));
    const MaterialParameterTarget background = stage_background_material();
    CHECK_FALSE(state.upsert_material_parameter(
        project, DesiredMaterialParameter{owner, background, sprite_material, "u_removed", 0.2,
                                          std::nullopt, MaterialClockPolicy::Gameplay}));

    const MaterialParameterTarget material_scope = MaterialWideMaterialOccurrence{};
    const MaterialParameterTarget definition_scope =
        InteractableDefinitionMaterialOccurrence{id<InteractableDefinitionId>("key")};
    const MaterialParameterTarget interactable_scope =
        InteractableMaterialOccurrence{id<InteractableInstanceId>("key")};
    const MaterialSelectionTarget definition_selection =
        InteractableDefinitionMaterialOccurrence{id<InteractableDefinitionId>("key")};
    const MaterialSelectionTarget interactable_selection =
        InteractableMaterialOccurrence{id<InteractableInstanceId>("key")};
    REQUIRE(state.upsert_material_selection(
        project, DesiredMaterialSelection{owner, definition_selection, alternate_material}));
    REQUIRE(state.upsert_material_selection(
        project, DesiredMaterialSelection{owner, interactable_selection, sprite_material}));
    REQUIRE(state.upsert_material_parameter(
        project, DesiredMaterialParameter{owner, material_scope, sprite_material, "u_runtime", 0.2,
                                          std::nullopt, MaterialClockPolicy::Gameplay}));
    REQUIRE(state.upsert_material_parameter(
        project, DesiredMaterialParameter{owner, definition_scope, sprite_material, "u_runtime",
                                          0.4, std::nullopt, MaterialClockPolicy::Gameplay}));
    REQUIRE(state.upsert_material_parameter(
        project, DesiredMaterialParameter{owner, interactable_scope, sprite_material, "u_runtime",
                                          0.6, std::nullopt, MaterialClockPolicy::Gameplay}));
    REQUIRE(state.upsert_material_parameter(
        project,
        DesiredMaterialParameter{owner, interactable_scope, alternate_material, "u_runtime", 0.8,
                                 std::nullopt, MaterialClockPolicy::Gameplay}));

    const auto effect_id = id<PostprocessEffectInstanceId>("saved-grade");
    REQUIRE(state.upsert_postprocess_effect(
        project, DesiredPostprocessEffect{effect_id,
                                          owner,
                                          postprocess_material,
                                          compiled::MaterialPostprocessScope::World,
                                          4,
                                          MaterialClockPolicy::UnscaledPresentation,
                                          {},
                                          {},
                                          true}));
    const MaterialParameterTarget effect = PostprocessMaterialOccurrence{effect_id};
    REQUIRE(state.upsert_material_parameter(
        project,
        DesiredMaterialParameter{owner, effect, postprocess_material, "u_tint",
                                 compiled::MaterialColorValue{0.65, 0.65, 0.65, 1.0}, std::nullopt,
                                 MaterialClockPolicy::UnscaledPresentation}));
    const MaterialCurveValue curve{
        {{0.0, -1.0, MaterialCurveMode::Smooth}, {0.5, 4.0, MaterialCurveMode::Linear}}};
    const MaterialGradientValue gradient{
        {{0.0, {1.0, 0.0, 0.0, 1.0}}, {1.0, {0.0, 0.0, 1.0, 0.0}}}};
    REQUIRE(state.upsert_material_parameter(
        project, DesiredMaterialParameter{owner, effect, postprocess_material, "u_curve", curve,
                                          std::nullopt, MaterialClockPolicy::Gameplay}));
    REQUIRE(state.upsert_material_parameter(
        project, DesiredMaterialParameter{owner, effect, postprocess_material, "u_gradient",
                                          gradient, std::nullopt, MaterialClockPolicy::Gameplay}));

    auto saved = make_save_state(project, state);
    REQUIRE(saved);
    CHECK(saved.value().material_selections.size() == 2);
    CHECK(saved.value().material_parameters.size() == 7);
    CHECK(saved.value().postprocess_effects.size() == 1);

    auto encoded = encode_save_state(project, saved.value());
    REQUIRE(encoded);
    auto decoded = decode_save_state(project, encoded.value(), "material-presentation-save.json");
    REQUIRE(decoded);
    auto restored = test_support::restore_session(project, decoded.value());
    REQUIRE(restored);

    REQUIRE(restored.value().material_selections().size() == 2);
    REQUIRE(restored.value().material_parameters().size() == 7);
    REQUIRE(restored.value().postprocess_effects().size() == 1);
    const auto restored_selection = [&](const MaterialSelectionTarget& target,
                                        const MaterialId& material) {
        return std::ranges::any_of(restored.value().material_selections(), [&](const auto& value) {
            return value.target == target && value.material == material;
        });
    };
    CHECK(restored_selection(definition_selection, alternate_material));
    CHECK(restored_selection(interactable_selection, sprite_material));
    const auto& restored_effect = restored.value().postprocess_effects().front();
    CHECK(restored_effect.instance == effect_id);
    CHECK(restored_effect.material == postprocess_material);
    CHECK(restored_effect.scope == compiled::MaterialPostprocessScope::World);
    CHECK(restored_effect.order == 4);
    CHECK(restored_effect.clock == MaterialClockPolicy::UnscaledPresentation);

    for (const auto& parameter : restored.value().material_parameters()) {
        if (parameter.parameter == "u_curve")
            CHECK((parameter.value == compiled::MaterialParameterValue{curve}));
        if (parameter.parameter == "u_gradient")
            CHECK((parameter.value == compiled::MaterialParameterValue{gradient}));
    }

    const auto restored_parameter = std::find_if(
        restored.value().material_parameters().begin(),
        restored.value().material_parameters().end(), [&](const auto& parameter) {
            return parameter.material == postprocess_material && parameter.parameter == "u_tint";
        });
    REQUIRE(restored_parameter != restored.value().material_parameters().end());
    REQUIRE(restored_parameter->value.has_value());
    CHECK(std::get<compiled::MaterialColorValue>(*restored_parameter->value) ==
          compiled::MaterialColorValue{0.65, 0.65, 0.65, 1.0});
    CHECK(restored_parameter->clock == MaterialClockPolicy::UnscaledPresentation);

    const auto restored_scoped_value = [&](const MaterialParameterTarget& occurrence,
                                           double expected) {
        const auto found = std::ranges::find_if(
            restored.value().material_parameters(), [&](const auto& parameter) {
                return parameter.occurrence == occurrence &&
                       parameter.material == sprite_material && parameter.parameter == "u_runtime";
            });
        REQUIRE(found != restored.value().material_parameters().end());
        REQUIRE(found->value);
        CHECK(std::get<double>(*found->value) == expected);
    };
    restored_scoped_value(material_scope, 0.2);
    restored_scoped_value(definition_scope, 0.4);
    restored_scoped_value(interactable_scope, 0.6);
    const auto dormant =
        std::ranges::find_if(restored.value().material_parameters(), [&](const auto& parameter) {
            return parameter.occurrence == interactable_scope &&
                   parameter.material == alternate_material && parameter.parameter == "u_runtime";
        });
    REQUIRE(dormant != restored.value().material_parameters().end());
    REQUIRE(dormant->value);
    CHECK(std::get<double>(*dormant->value) == 0.8);
}

TEST_CASE("saved Material integers reject values outside the exact Shader range")
{
    const auto project = load_fixture("scene-program.json", [](jsoncons::json& document) {
        auto& interfaces = document["resources"]["materialInterfaces"];
        auto material = std::ranges::find_if(
            interfaces.array_range().begin(), interfaces.array_range().end(),
            [](const auto& value) { return value["id"] == "sprite-material"; });
        REQUIRE((material != interfaces.array_range().end()));
        (*material)["parameters"].push_back(jsoncons::json::object(
            {{"name", "u_index"}, {"type", "int"}, {"rendererBinding", nullptr}}));
    });
    auto state = make_state(project);
    const PresentationOwner owner{state.session_presentation_owner()};
    const MaterialParameterTarget occurrence = MaterialWideMaterialOccurrence{};
    const auto material = id<MaterialId>("sprite-material");
    REQUIRE(state.upsert_material_parameter(
        project, DesiredMaterialParameter{owner, occurrence, material, "u_index",
                                          compiled::material_int_exact_limit, std::nullopt,
                                          MaterialClockPolicy::Gameplay}));

    auto saved = make_save_state(project, state);
    REQUIRE(saved);
    auto encoded = encode_save_state(project, saved.value());
    REQUIRE(encoded);
    REQUIRE(decode_save_state(project, encoded.value(), "material-int-boundary.json"));

    auto overflow = encoded.value();
    REQUIRE(overflow["presentation"]["materialParameters"].size() == 1);
    overflow["presentation"]["materialParameters"][0]["value"]["value"] =
        compiled::material_int_exact_limit + 1;
    CHECK_FALSE(decode_save_state(project, overflow, "material-int-overflow.json"));

    auto underflow = encoded.value();
    underflow["presentation"]["materialParameters"][0]["value"]["value"] =
        -compiled::material_int_exact_limit - 1;
    CHECK_FALSE(decode_save_state(project, underflow, "material-int-underflow.json"));
}
