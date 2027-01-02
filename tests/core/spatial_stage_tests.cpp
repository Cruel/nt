#include "noveltea/core/stage_node_attachment_registry.generated.hpp"
#include "../support/json_catch_string_makers.hpp"
#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/feature_contract_graph.hpp"
#include "noveltea/core/flow_executor.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"
#include "noveltea/core/save_state_codec.hpp"
#include "noveltea/core/spatial_region_coverage.hpp"
#include "noveltea/core/spatial_stage_persistence.hpp"
#include "noveltea/core/stage_motion.hpp"
#include "noveltea/core/stage_acoustics.hpp"
#include "noveltea/vrm/spring_bones.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <numbers>

using namespace noveltea;
using namespace noveltea::core;
using Catch::Approx;

TEST_CASE("Model spawn selection preserves scene-scoped binding identity",
          "[model][model-controller]")
{
    Model model{AssetId::create("model-prop").value()};
    model.active_node_count = 3;
    model.playback_catalog = ModelPlaybackCatalog{
        {},
        {},
        {true, true, true},
        std::vector<std::optional<std::uint32_t>>{std::nullopt, 0, std::nullopt}};
    // Door is ambiguous in the full scene; knob is a binding to the omitted root.
    model.node_keys = {{"left", 0}, {"child", 1}, {"knob", 2}};
    ModelSpawnScene scene{"duplicate",
                          model,
                          {0, 2},
                          {{0, {}}, {1, {}}, {2, {}}},
                          {},
                          model.node_keys,
                          {{0, "Door"}, {1, "knob"}, {2, "Door"}},
                          {{"knob", 2}}};
    const std::string revision = "sha256:" + std::string(64, 'a');
    ModelSpawnCatalog catalog{std::nullopt, {scene, scene}, revision};
    catalog.scenes[1].model.occurrence.scene = 1;
    const std::optional<std::vector<std::string>> roots{{"left"}};
    REQUIRE_FALSE(select_spawn_model(catalog, "duplicate", roots, {}));
    REQUIRE_FALSE(select_spawn_model(catalog, std::nullopt, roots, {}));
    const ModelSceneOrdinal ordinal{1, revision};
    const auto spawned = select_spawn_model(catalog, std::nullopt, roots, {}, ordinal);
    REQUIRE(spawned);
    CHECK(spawned.value().occurrence.scene == 1);
    CHECK(spawned.value().resolve_node("left") == 0);
    CHECK(spawned.value().resolve_node("child") == 1);
    CHECK_FALSE(spawned.value().resolve_node("Door"));
    CHECK_FALSE(spawned.value().resolve_node("knob"));
    CHECK_FALSE(select_spawn_model(catalog, "duplicate", roots, {}, ordinal));
    const auto stale =
        select_spawn_model(catalog, std::nullopt, roots, {}, ModelSceneOrdinal{1, "stale"});
    REQUIRE_FALSE(stale);
    CHECK(stale.error().front().code == "model.scene_stale");
    CHECK_FALSE(
        select_spawn_model(catalog, std::nullopt, roots, {}, ModelSceneOrdinal{2, revision}));
}

TEST_CASE("Model spawn morph keys follow selected nodes, including shared mesh instances",
          "[model][model-controller]")
{
    Model model{AssetId::create("model-prop").value()};
    model.active_node_count = 4;
    model.playback_catalog = ModelPlaybackCatalog{
        {},
        {},
        {true, true, true, true},
        std::vector<std::optional<std::uint32_t>>{std::nullopt, 0, std::nullopt, std::nullopt}};
    const ModelMorphChannel head{1, 0}, lashes{2, 0}, other{2, 1}, shared{3, 0};
    model.playback_catalog->morph_channels = {head, lashes, other, shared};
    model.playback_catalog->morph_keys = {{"blink", {head, lashes, shared}}, {"other", {other}}};
    ModelSpawnScene scene{"main",    model,
                          {0, 2, 3}, {{0, {}}, {1, {}}, {2, {}}, {3, {}}},
                          {},        {{"head", 0}, {"lashes", 2}, {"instance", 3}}};
    scene.node_meshes = {{1, 0}, {2, 1}, {3, 0}};
    ModelSpawnCatalog catalog{0, {scene}, {}};
    const auto select = [&](std::vector<std::string> roots) {
        return select_spawn_model(catalog, std::nullopt, roots, {});
    };
    const auto full = select_spawn_model(catalog, std::nullopt, std::nullopt, {});
    REQUIRE(full);
    CHECK(full.value().playback_catalog == model.playback_catalog);
    const auto only_head = select({"head"});
    REQUIRE(only_head);
    const auto& playback = *only_head.value().playback_catalog;
    CHECK(playback.morph_channels == std::set<ModelMorphChannel>{head});
    CHECK(playback.morph_keys.at("blink") == std::set<ModelMorphChannel>{head});
    CHECK_FALSE(playback.morph_keys.contains("other"));
    ModelPlayback desired;
    CHECK(desired.set_morph_weight(playback, "blink", 1));
    CHECK_FALSE(desired.set_morph_weight(playback, "other", 1));
    const auto both = select({"head", "lashes"});
    REQUIRE(both);
    CHECK(both.value().playback_catalog->morph_keys.at("blink") ==
          std::set<ModelMorphChannel>{head, lashes});
    const auto instance = select({"instance"});
    REQUIRE(instance);
    CHECK(instance.value().playback_catalog->morph_channels == std::set<ModelMorphChannel>{shared});
    CHECK(instance.value().playback_catalog->morph_keys.at("blink") ==
          std::set<ModelMorphChannel>{shared});
}

namespace {

template<class T> T id(const char* text) { return T::create(text).value(); }

StageNode node(const char* name) { return StageNode{.id = id<StageNodeId>(name)}; }

StageNodeAddress address(std::initializer_list<const char*> terminal,
                         std::initializer_list<std::initializer_list<const char*>> instances = {})
{
    StageNodeAddress result;
    for (const auto& instance : instances) {
        StageNodePath path;
        for (const auto* segment : instance)
            path.push_back(id<StageNodeId>(segment));
        result.composition_instances.push_back(std::move(path));
    }
    for (const auto* segment : terminal)
        result.terminal.push_back(id<StageNodeId>(segment));
    return result;
}

StageMount mount(PresentationOwner owner, const char* slot, const char* stage)
{
    return {{std::move(owner), id<StageMountSlotId>(slot)}, id<StageId>(stage)};
}

PresentationOwner shell()
{
    return ShellPresentationOwner{ShellPresentationScopeId::from_number(1)};
}

SpatialDefinitions definitions()
{
    SpatialDefinitions result;
    auto leaf_a = node("leaf-a");
    auto leaf_b = node("leaf-b");
    auto inner = id<CompositionId>("inner");
    result.compositions.emplace(inner, Composition{inner, {leaf_a, leaf_b}});
    auto nested = node("nested");
    nested.composition = inner;
    auto outer = id<CompositionId>("outer");
    result.compositions.emplace(outer, Composition{outer, {nested}});
    auto instance_a = node("instance-a");
    instance_a.composition = outer;
    auto instance_b = node("instance-b");
    instance_b.composition = outer;
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Canvas2D{}});
    const auto stage = id<StageId>("canvas");
    result.stages.emplace(
        stage, Stage{stage,
                     StageSpace::Canvas2D,
                     {node("direct-a"), node("direct-b"), instance_a, instance_b, camera},
                     {{address({"camera"}), ViewportOutput{}}}});
    return result;
}

CompiledProject scene_project(bool composition_mounts = false, bool composition_cue = false)
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json");
    REQUIRE(input.good());
    const std::string text((std::istreambuf_iterator<char>(input)),
                           std::istreambuf_iterator<char>());
    auto document = noveltea::core::json_access::parse(text).value();
    if (composition_mounts) {
        document["typography"] = noveltea::core::json_access::parse(R"json({
            "fontFamilies": {}, "fallbackFontStack": [],
            "styles": {"normal": {}, "accent": {"size": 32}, "unrelated": {}}
        })json")
                                     .value();
        for (auto& scene : (document["definitions"]["scenes"]).array_range())
            if (scene["id"] == "opening") {
                scene["stage"] = jsoncons::json::object(
                    {{"kind", "staged-room"},
                     {"room", jsoncons::json::object({{"kind", "room"}, {"id", "hall"}})}});
                if (composition_cue) {
                    scene["program"]["events"] = noveltea::core::json_access::parse(R"json([
                      {"id":"cue","timeline":{"trackId":"main","startMs":0,"durationMs":0},"completionDependencies":[],
                       "instruction":{"kind":"set-composition-inputs","id":"cue","owner":"invocation",
                       "target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["instance-a"]}},
                       "set":{"image":{"kind":"asset","id":"data-config"}},"clear":[],"resetAll":false,
         "durationMs":0,"easing":"linear","clock":"gameplay","skippable":true,"await":false}}
                    ])json")
                                                     .value();
                }
            }
        document["stages"] = noveltea::core::json_access::parse(R"json([
            {"id":"canvas","space":"canvas-2d","nodes":[
                {"id":"instance-a","composition":{"kind":"composition","id":"badge"}},
                {"id":"instance-b","composition":{"kind":"composition","id":"badge"},
                 "inputs":{"image":{"kind":"asset","id":"image-arrival-dialogue"}}},
                {"id":"camera","camera":{"projection":"canvas-2d"}}
            ]}
        ])json")
                                 .value();
        document["compositions"] = noveltea::core::json_access::parse(R"json([
            {"id":"badge","inputs":{
                "visible":{"type":"boolean","default":true},
                "offset":{"type":"vec2","default":[0,0]},
                "image":{"type":"asset","allowedKinds":["image","data"],
                         "default":{"kind":"asset","id":"image-main"}},
                "tint":{"type":"color","default":"#ffffff"},
                "style":{"type":"text-style","allowedStyles":["normal","accent"],
                         "default":{"kind":"text-style","id":"normal"}}
            },"nodes":[{"id":"child","bindings":{"visible":"visible"}}]}
        ])json")
                                       .value();
        document["roomStageMounts"] = noveltea::core::json_access::parse(R"json(
            {"start":[],"tower":[],"hall":[{"slotId":"main","stage":{"kind":"stage","id":"canvas"}}]}
        )json")
                                          .value();
    }
    auto decoded = decode_compiled_project(document, "scene-program.json");
    REQUIRE(decoded);
    return std::move(decoded).value();
}

} // namespace

TEST_CASE("World lights arbitrate shadow and direct caps in authored order", "[spatial][lighting]")
{
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Perspective3D{}});
    Stage stage{stage_id, StageSpace::World3D, {camera}, {{address({"camera"}), ViewportOutput{}}}};
    const auto append = [&](const char* name, Light light) {
        auto light_node = node(name);
        light_node.attachments.emplace_back(light);
        stage.nodes.push_back(std::move(light_node));
    };
    append("ambient-a",
           Light{.kind = LightKind::Hemisphere, .color = Color{.5f, 0, 0}, .intensity = 2});
    append("ambient-b", Light{.kind = LightKind::Hemisphere,
                              .color = Color{0, 1, 0},
                              .ground_color = Color{0, 0, 1}});
    append("point-a", Light{.kind = LightKind::Point});
    append("directional-a", Light{.kind = LightKind::Directional, .cast_shadows = true});
    append("spot-a", Light{.kind = LightKind::Spot, .cast_shadows = true});
    append("directional-b", Light{.kind = LightKind::Directional, .cast_shadows = true});
    append("spot-b", Light{.kind = LightKind::Spot, .cast_shadows = true});
    append("spot-c", Light{.kind = LightKind::Spot, .cast_shadows = true});
    append("point-b", Light{.kind = LightKind::Point});
    append("point-c", Light{.kind = LightKind::Point});
    append("point-d", Light{.kind = LightKind::Point});
    append("disabled", Light{.kind = LightKind::Point, .enabled = false});
    stage.nodes[3].transform.position = {2, 3, 4};
    source.stages.emplace(stage_id, stage);
    StageOccurrences occurrences;
    const auto mounting = mount(shell(), "main", "world");
    REQUIRE(occurrences.recompose(source, {mounting}));
    const auto& mounted = occurrences.snapshot().stages.front();
    auto transforms = evaluate_stage(mounted, {}, {}, {});
    REQUIRE(transforms);
    const auto lighting = evaluate_stage_lighting(mounted, transforms.value());
    CHECK(lighting.sky.x == Approx(0.4280823f));
    CHECK(lighting.sky.y == Approx(1));
    CHECK(lighting.ground.z == Approx(1));
    CHECK(lighting.cap_exceeded);
    REQUIRE(lighting.direct.size() == 8);
    const auto occurrence = [&](const char* name) {
        return occurrences.resolve({mounting.key, address({name})})->occurrence;
    };
    CHECK(lighting.direct[0].occurrence == occurrence("directional-a"));
    CHECK(lighting.direct[1].occurrence == occurrence("spot-a"));
    CHECK(lighting.direct[2].occurrence == occurrence("spot-b"));
    CHECK(lighting.direct[3].occurrence == occurrence("directional-b"));
    CHECK_FALSE(lighting.direct[3].light.cast_shadows);
    CHECK(lighting.direct[4].occurrence == occurrence("point-a"));
    CHECK(lighting.direct[4].position == Vec3{2, 3, 4});
    CHECK(lighting.direct[5].occurrence == occurrence("spot-c"));
    CHECK_FALSE(lighting.direct[5].light.cast_shadows);
    CHECK(lighting.direct[7].occurrence == occurrence("point-c"));
    CHECK(lighting.direct[0].direction == Vec3{0, 0, -1});
    CHECK(light_range_attenuation(10, 10) == 0);
    CHECK(light_range_attenuation(5, 10) == Approx(.03515625f));
    CHECK(light_spot_attenuation(1, 20, 20) == 1);
    CHECK(light_spot_attenuation(0, 20, 20) == 0);
}

TEST_CASE("Light validation rejects Canvas, duplicates, and degenerate shadow frusta",
          "[spatial][lighting]")
{
    auto lamp = node("lamp");
    lamp.attachments.emplace_back(Light{.kind = LightKind::Spot});
    REQUIRE(validate_stage_node(lamp, StageSpace::World3D));
    CHECK_FALSE(validate_stage_node(lamp, StageSpace::Canvas2D));
    auto& spot = std::get<Light>(lamp.attachments.front());
    spot.cast_shadows = true;
    spot.outer_cone_angle_deg = 0;
    CHECK_FALSE(validate_stage_node(lamp, StageSpace::World3D));
    spot.outer_cone_angle_deg = 45;
    spot.range = spot.shadow_near;
    CHECK_FALSE(validate_stage_node(lamp, StageSpace::World3D));
    spot.range = 10;
    REQUIRE(validate_stage_node(lamp, StageSpace::World3D));
    lamp.attachments.emplace_back(Light{.kind = LightKind::Point});
    CHECK_FALSE(validate_stage_node(lamp, StageSpace::World3D));
}

TEST_CASE("Mounted Light patches are sparse, atomic and independently cleared",
          "[spatial][lighting]")
{
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    auto lamp = node("lamp");
    lamp.attachments.emplace_back(Light{.kind = LightKind::Point, .intensity = 2});
    source.stages.emplace(stage_id, Stage{stage_id, StageSpace::World3D, {lamp}, {}});
    StageOccurrences occurrences;
    const auto mounting = mount(shell(), "main", "world");
    REQUIRE(occurrences.recompose(source, {mounting}));
    const StageNodeKey key{mounting.key, address({"lamp"})};
    REQUIRE(occurrences.bind_desired_lights({{key, {.intensity = 4}}}));
    auto evaluate = [&] {
        const auto& stage = occurrences.snapshot().stages.front();
        auto transforms = evaluate_stage(stage, {}, {}, {});
        REQUIRE(transforms);
        return evaluate_stage_lighting(stage, transforms.value());
    };
    REQUIRE(evaluate().direct.size() == 1);
    CHECK(evaluate().direct[0].linear_rgb.x == Approx(4));
    CHECK_FALSE(occurrences.bind_desired_lights({{key, {.range = -1}}}));
    CHECK(evaluate().direct[0].linear_rgb.x == Approx(4));
    REQUIRE(occurrences.bind_desired_lights({{key, {.enabled = false}}}));
    CHECK(evaluate().direct.empty());
    REQUIRE(occurrences.bind_desired_lights({}));
    CHECK(evaluate().direct[0].linear_rgb.x == Approx(2));
}

TEST_CASE("Compiled Light color keyframes decode hexadecimal sRGB into linear RGB",
          "[spatial][lighting][motion-track]")
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json");
    REQUIRE(input.good());
    auto document = noveltea::core::json_access::parse(input).value();
    document["motionTracks"] = noveltea::core::json_access::parse(R"([
      {"id":"tint","durationMs":1000,"loop":"once",
       "root":{"type":"keyframes","durationMs":1000,"target":"self","property":"lightColor",
               "frames":[{"timeMs":0,"value":"#808080"},{"timeMs":1000,"value":"#ffffff"}]}}
    ])")
                                   .value();
    auto decoded = decode_compiled_project(document, "light-motion.json");
    REQUIRE(decoded);
    REQUIRE(decoded.value().spatial());
    const auto& track = decoded.value().spatial()->motion_tracks.at(id<MotionTrackId>("tint"));
    const auto middle = evaluate_motion_track(track, 500);
    REQUIRE(middle);
    const auto rgb = std::get<std::array<double, 3>>(
        middle.value().channels.at({{}, MotionProperty::LightColor, {}}).value);
    CHECK(rgb[0] == Approx((0.2158605 + 1) / 2));
    CHECK(rgb[0] == rgb[1]);
    CHECK(rgb[1] == rgb[2]);
    auto& frames = document["motionTracks"][0]["root"]["frames"];
    frames[0]["value"] = "#fff";
    CHECK_FALSE(decode_compiled_project(document, "light-motion-invalid.json"));
    frames[0]["value"] = jsoncons::json::array({0., 0., 0.});
    CHECK_FALSE(decode_compiled_project(document, "light-motion-invalid.json"));
}

TEST_CASE("Light Motion binding rejects non-Light and incompatible Light kinds",
          "[spatial][lighting][motion-track]")
{
    const auto track_id = id<MotionTrackId>("range");
    const auto stage_id = id<StageId>("world");
    auto lamp = node("lamp");
    lamp.attachments.emplace_back(Light{.kind = LightKind::Point});
    lamp.motion = {
        AmbientMotionEntry{.id = id<AmbientMotionEntryId>("sway"),
                           .track = MotionTrackRef{MotionTrackRefKind::Record, track_id}}};
    auto sun = node("sun");
    sun.attachments.emplace_back(Light{.kind = LightKind::Directional});
    auto empty = node("empty");
    SpatialDefinitions source;
    source.motion_tracks.emplace(
        track_id, MotionTrack{track_id,
                              100,
                              {100, MotionKeyframes{{{}, MotionProperty::LightRange, {}},
                                                    {{0, 5.}, {100, 10.}}}}});
    source.stages.emplace(stage_id, Stage{stage_id, StageSpace::World3D, {lamp, sun, empty}, {}});
    REQUIRE(FeatureContractGraph::compile(source, {}));
    const auto mounting = mount(shell(), "main", "world");
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mounting}));
    const auto& stage = occurrences.snapshot().stages.front();
    const auto& track = source.motion_tracks.at(track_id);
    const auto& good = *occurrences.resolve({mounting.key, address({"lamp"})});
    const auto& bad = *occurrences.resolve({mounting.key, address({"sun"})});
    REQUIRE(
        prepare_mounted_motion_track(stage, good.occurrence, MotionTrackRefKind::Record, track));
    CHECK_FALSE(
        prepare_mounted_motion_track(stage, bad.occurrence, MotionTrackRefKind::Record, track));
    CHECK_FALSE(occurrences.bind_desired_motion(
        {{bad.key,
          {{id<AmbientMotionEntryId>("sway"),
            BoundStageNodeMotion{{MotionTrackRefKind::Record, track_id}, true, 1.}}}}}));
    source.stages.at(stage_id).nodes[1].motion = {
        AmbientMotionEntry{.id = id<AmbientMotionEntryId>("sway"),
                           .track = MotionTrackRef{MotionTrackRefKind::Record, track_id}}};
    auto invalid = FeatureContractGraph::compile(source, {});
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error().front().code == "motion.light_target");
    source.stages.at(stage_id).nodes[1].motion.clear();
    source.stages.at(stage_id).nodes[2].motion = {
        AmbientMotionEntry{.id = id<AmbientMotionEntryId>("sway"),
                           .track = MotionTrackRef{MotionTrackRefKind::Record, track_id}}};
    invalid = FeatureContractGraph::compile(source, {});
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error().front().code == "motion.light_target");
}

TEST_CASE("Light presentation layers clamp final samples without changing durable state",
          "[spatial][lighting]")
{
    using P = MotionProperty;
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    auto lamp = node("lamp");
    lamp.attachments.emplace_back(
        Light{.kind = LightKind::Spot, .intensity = 2, .cast_shadows = true});
    source.stages.emplace(stage_id, Stage{stage_id, StageSpace::World3D, {lamp}, {}});
    StageOccurrences occurrences;
    const auto mounting = mount(shell(), "main", "world");
    REQUIRE(occurrences.recompose(source, {mounting}));
    const StageNodeKey key{mounting.key, address({"lamp"})};
    REQUIRE(occurrences.bind_desired_lights({{key, {.intensity = 4}}}));
    const auto occurrence = occurrences.resolve(key)->occurrence;
    const auto& stage = occurrences.snapshot().stages.front();
    auto transforms = evaluate_stage(stage, {}, {}, {});
    REQUIRE(transforms);
    StageEvaluationSamples samples;
    samples.light_motion_replace[occurrence][P::LightIntensity] = 6.;
    samples.light_motion_finite[occurrence][P::LightIntensity] = 8.;
    samples.light_motion_additive[occurrence][P::LightIntensity] = -3.;
    samples.light_motion_replace[occurrence][P::LightColor] = std::array<double, 3>{.5, .5, .5};
    samples.light_motion_additive[occurrence][P::LightRange] = -20.;
    samples.light_motion_replace[occurrence][P::LightOuterConeAngle] = 100.;
    samples.light_motion_replace[occurrence][P::LightInnerConeAngle] = 120.;
    auto frame = evaluate_stage_lighting(stage, transforms.value(), {}, &samples);
    REQUIRE(frame.direct.size() == 1);
    CHECK(frame.direct[0].light.intensity == Approx(5));
    CHECK(frame.direct[0].linear_rgb.x == Approx(2.5));
    CHECK(frame.direct[0].light.range == Approx(.001));
    CHECK_FALSE(frame.direct[0].light.cast_shadows);
    CHECK(frame.direct[0].light.outer_cone_angle_deg < 90);
    CHECK(frame.direct[0].light.inner_cone_angle_deg == frame.direct[0].light.outer_cone_angle_deg);
    samples.controllers[occurrence].light.intensity = -2.f;
    frame = evaluate_stage_lighting(stage, transforms.value(), {}, &samples);
    REQUIRE(frame.direct.size() == 1);
    CHECK(frame.direct[0].light.intensity == 0);
    samples.controllers[occurrence].light.enabled = false;
    CHECK(evaluate_stage_lighting(stage, transforms.value(), {}, &samples).direct.empty());
    samples = {};
    frame = evaluate_stage_lighting(stage, transforms.value(), {}, &samples);
    REQUIRE(frame.direct.size() == 1);
    CHECK(frame.direct[0].light.intensity == 4);
    CHECK(frame.direct[0].light.range == 10);
    CHECK(frame.direct[0].light.cast_shadows);
    REQUIRE(occurrences.bind_desired_lights({{key, {.intensity = 4, .range = .001f}}}));
    frame = evaluate_stage_lighting(occurrences.snapshot().stages.front(), transforms.value());
    REQUIRE(frame.direct.size() == 1);
    CHECK_FALSE(frame.direct[0].light.cast_shadows);
    samples.light_motion_replace[occurrence][P::LightRange] = 10.;
    frame = evaluate_stage_lighting(occurrences.snapshot().stages.front(), transforms.value(), {},
                                    &samples);
    REQUIRE(frame.direct.size() == 1);
    CHECK(frame.direct[0].light.cast_shadows);
}

TEST_CASE("Light scrubbing and logical gameplay clocks share a pure sampled output",
          "[spatial][lighting][motion-track]")
{
    const auto stage_id = id<StageId>("world");
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Perspective3D{}});
    auto lamp = node("lamp");
    lamp.attachments.emplace_back(Light{.kind = LightKind::Point});
    using RGB = std::array<double, 3>;
    lamp.ambient_motion = MotionTrack{
        id<MotionTrackId>("fade"),
        1000,
        {1000, MotionParallel{{{1000, MotionKeyframes{{{}, MotionProperty::LightColor, {}},
                                                      {{0, RGB{0, 0, 0}}, {1000, RGB{1, 1, 1}}}}},
                               {1000, MotionKeyframes{{{}, MotionProperty::LightIntensity, {}},
                                                      {{0, 0.}, {1000, 4.}}}}}}}};
    SpatialDefinitions source;
    source.stages.emplace(stage_id, Stage{stage_id,
                                          StageSpace::World3D,
                                          {camera, lamp},
                                          {{address({"camera"}), ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mount(shell(), "main", "world")}));
    const auto& snapshot = occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const auto lighting = [&](const StageEvaluationSamples& samples) {
        auto frame = evaluate_world_output(stage, snapshot.outputs.front(), {0, 0, 100, 100},
                                           snapshot.desired, samples);
        REQUIRE(frame);
        REQUIRE(frame.value().lighting.direct.size() == 1);
        return frame.value().lighting.direct.front();
    };
    const auto scrub = [&](double elapsed) {
        const auto sampled = sample_static_stage_motion(snapshot, stage, elapsed);
        REQUIRE(sampled);
        return lighting(sampled.value().eval);
    };
    const auto midpoint = scrub(500);
    CHECK(midpoint.light.intensity == Approx(2));
    CHECK(midpoint.linear_rgb.x == Approx(1));
    CHECK(scrub(1000).light.intensity == Approx(4));
    CHECK(scrub(0).light.intensity == Approx(0));
    CHECK(scrub(500).light == midpoint.light);

    LogicalStageMotionTimeline timeline;
    const LogicalStageMotionClock start{};
    timeline.reconcile(&snapshot, start);
    const auto logical = [&](std::chrono::microseconds gameplay,
                             std::chrono::microseconds unscaled) {
        auto sampled = timeline.sample(snapshot, {gameplay, unscaled});
        REQUIRE(sampled);
        return lighting(sampled.value());
    };
    using namespace std::chrono_literals;
    CHECK(logical(500ms, 500ms).light == midpoint.light);
    // Pause advances unscaled presentation but freezes gameplay time.
    CHECK(logical(500ms, 1500ms).light == midpoint.light);
    CHECK(logical(1000ms, 2000ms).light == scrub(1000).light);
}

TEST_CASE("Ambient entries on one Node keep their own periods, clocks and epochs",
          "[spatial][motion-track]")
{
    using namespace std::chrono_literals;
    const auto stage_id = id<StageId>("world");
    const auto track = [](const char* name, std::int64_t period, MotionProperty property, Vec3 from,
                          Vec3 to, LayoutClockDomain clock) {
        return MotionTrack{
            .id = id<MotionTrackId>(name),
            .duration_ms = period,
            .root = {period, MotionKeyframes{{{}, property, {}}, {{0, from}, {period, to}}}},
            .loop = MotionTrackLoop::Loop,
            .clock = clock};
    };
    const auto slide =
        track("slide", 1000, MotionProperty::Position, {}, {10, 0, 0}, LayoutClockDomain::Gameplay);
    const auto swell = track("swell", 400, MotionProperty::Scale, {1, 1, 1}, {3, 1, 1},
                             LayoutClockDomain::UnscaledPresentation);
    auto actor = node("actor");
    actor.motion = {{.id = id<AmbientMotionEntryId>("first"),
                     .track = MotionTrackRef{MotionTrackRefKind::Record, slide.id}},
                    {.id = id<AmbientMotionEntryId>("second"),
                     .track = MotionTrackRef{MotionTrackRefKind::Record, swell.id}}};
    // The generated idle stays silent beside authored entries.
    actor.ambient_motion = track("idle", 1000, MotionProperty::Pivot, {5, 5, 5}, {5, 5, 5},
                                 LayoutClockDomain::Gameplay);
    SpatialDefinitions source;
    source.motion_tracks = {{slide.id, slide}, {swell.id, swell}};
    source.stages.emplace(stage_id, Stage{stage_id, StageSpace::World3D, {actor}, {}});
    const auto mounted = mount(shell(), "main", "world");
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mounted}));
    const auto occurrence = occurrences.resolve({mounted.key, address({"actor"})})->occurrence;

    const auto still =
        sample_static_stage_motion(occurrences.snapshot(), occurrences.snapshot().stages[0], 500);
    REQUIRE(still);
    const auto& scrubbed = still.value().eval.motion_replace.at(occurrence);
    CHECK(scrubbed.position->x == Approx(5));
    CHECK(scrubbed.scale->x == Approx(1.5));
    CHECK_FALSE(scrubbed.pivot);

    LogicalStageMotionTimeline timeline;
    timeline.reconcile(&occurrences.snapshot(), {});
    const auto check = [&](LogicalStageMotionClock clock, double position, double scale) {
        const auto sample = timeline.sample(occurrences.snapshot(), clock);
        REQUIRE(sample);
        const auto& pose = sample.value().motion_replace.at(occurrence);
        CHECK(pose.position->x == Approx(position));
        CHECK(pose.scale->x == Approx(scale));
    };
    check({250ms, 500ms}, 2.5, 1.5);

    // Editing and moving the second entry restarts only that entry.
    auto& entries = source.stages.at(stage_id).nodes[0].motion;
    entries[1].playback_rate = 2;
    std::ranges::reverse(entries);
    REQUIRE(occurrences.recompose(source, {mounted}));
    REQUIRE(occurrences.resolve({mounted.key, address({"actor"})})->occurrence == occurrence);
    timeline.reconcile(&occurrences.snapshot(), {250ms, 500ms});
    check({350ms, 550ms}, 3.5, 1.5);

    entries[1].id = entries[0].id;
    CHECK_FALSE(occurrences.recompose(source, {mounted}));

    // Without entries the idle returns.
    entries.clear();
    REQUIRE(occurrences.recompose(source, {mounted}));
    const auto idle =
        sample_static_stage_motion(occurrences.snapshot(), occurrences.snapshot().stages[0], 0);
    REQUIRE(idle);
    CHECK(idle.value().eval.motion_replace.at(occurrence).pivot == Vec3{5, 5, 5});
}

TEST_CASE("Ambient replace layers apply before additive layers in any order",
          "[spatial][motion-track]")
{
    const auto stage_id = id<StageId>("canvas");
    const auto make = [](const char* name, MotionBlend blend, double opacity, double parameter,
                         Vec3 position) {
        const auto leaf = [](MotionChannel channel, MotionValue value) {
            return MotionSegment{1000, MotionKeyframes{std::move(channel), {{0, value}}}};
        };
        return MotionTrack{
            .id = id<MotionTrackId>(name),
            .duration_ms = 1000,
            .root = {1000, MotionParallel{{leaf({{}, MotionProperty::Opacity, {}}, opacity),
                                           leaf({{}, MotionProperty::MaterialParameter, "u_glow"},
                                                parameter),
                                           leaf({{}, MotionProperty::Position, {}}, position)}}},
            .blend = blend};
    };
    const auto add = make("add", MotionBlend::Additive, .25, .5, {1, 0, 0});
    const auto set = make("set", MotionBlend::Replace, .5, 2., {10, 0, 0});
    SpatialDefinitions source;
    source.motion_tracks = {{add.id, add}, {set.id, set}};
    auto actor = node("actor");
    actor.motion = {{.id = id<AmbientMotionEntryId>("add"),
                     .track = MotionTrackRef{MotionTrackRefKind::Record, add.id}},
                    {.id = id<AmbientMotionEntryId>("set"),
                     .track = MotionTrackRef{MotionTrackRefKind::Record, set.id}}};
    source.stages.emplace(stage_id, Stage{stage_id, StageSpace::Canvas2D, {actor}, {}});
    const auto mounted = mount(shell(), "main", "canvas");
    StageOccurrences occurrences;
    for (int order = 0; order < 2; ++order) {
        CAPTURE(order);
        REQUIRE(occurrences.recompose(source, {mounted}));
        const auto sampled =
            sample_static_stage_motion(occurrences.snapshot(), occurrences.snapshot().stages[0], 0);
        REQUIRE(sampled);
        const auto& samples = sampled.value();
        const auto key = occurrences.resolve({mounted.key, address({"actor"})})->occurrence;
        CHECK(samples.opacity.at(key).apply(1) == Approx(.75));
        const auto& parameters = samples.material_parameters.at(key);
        REQUIRE(parameters.size() == 2);
        CHECK(parameters[0].blend == MotionBlend::Replace);
        CHECK(parameters[1].blend == MotionBlend::Additive);
        CHECK(samples.eval.motion_replace.at(key).position == Vec3{10, 0, 0});
        CHECK(samples.eval.motion_additive.at(key).position == Vec3{1, 0, 0});
        std::ranges::reverse(source.stages.at(stage_id).nodes[0].motion);
    }
}

TEST_CASE("Stage tone mapping defaults follow the coordinate space", "[spatial][lighting]")
{
    SpatialDefinitions source;
    const auto canvas_id = id<StageId>("canvas");
    const auto world_id = id<StageId>("world");
    Stage canvas{canvas_id, StageSpace::Canvas2D, {}, {}};
    Stage world{world_id, StageSpace::World3D, {}, {}};
    CHECK(canvas.tone_mapping == ToneMapping::None);
    CHECK(world.tone_mapping == ToneMapping::Aces);
    source.stages.emplace(canvas_id, canvas);
    source.stages.emplace(world_id, world);

    const auto canvas_mount = mount(shell(), "canvas", "canvas");
    const auto world_mount = mount(shell(), "world", "world");
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {canvas_mount, world_mount}));
    const auto& mounted = occurrences.snapshot().stages;
    REQUIRE(mounted.size() == 2);
    CHECK(mounted[0].tone_mapping == ToneMapping::None);
    CHECK(mounted[1].tone_mapping == ToneMapping::Aces);

    for (const auto curve : {ToneMapping::Aces, ToneMapping::Reinhard}) {
        canvas.tone_mapping = curve;
        CHECK_FALSE(validate_stage_definition(source, canvas));
        source.stages.at(canvas_id) = canvas;
        CHECK_FALSE(occurrences.recompose(source, {canvas_mount, world_mount}));
        CHECK(occurrences.snapshot().stages[0].tone_mapping == ToneMapping::None);
    }
}

TEST_CASE("World lighting never leaks across Stage mounts or hidden ancestors", "[lighting]")
{
    SpatialDefinitions source;
    const auto lit_id = id<StageId>("lit");
    const auto dark_id = id<StageId>("dark");
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Perspective3D{}});
    auto parent = node("group");
    auto light = node("lamp");
    light.attachments.emplace_back(Light{.kind = LightKind::Hemisphere, .intensity = 2.f});
    parent.children.push_back(light);
    Stage lit{
        lit_id, StageSpace::World3D, {camera, parent}, {{address({"camera"}), ViewportOutput{}}}};
    lit.tone_mapping = ToneMapping::Reinhard;
    Stage dark{dark_id, StageSpace::World3D, {camera}, {{address({"camera"}), ViewportOutput{}}}};
    dark.tone_mapping = ToneMapping::None;
    source.stages.emplace(lit_id, lit);
    source.stages.emplace(dark_id, dark);
    const auto lit_mount = mount(shell(), "lit", "lit");
    const auto dark_mount = mount(shell(), "dark", "dark");
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {lit_mount, dark_mount}));
    const auto& snapshot = occurrences.snapshot();
    const auto frame = [&](const StageMountKey& key, const StageEvaluationSamples& samples) {
        const auto stage = std::ranges::find(snapshot.stages, key, &MountedStage::key);
        REQUIRE(stage != snapshot.stages.end());
        const auto output = std::ranges::find(snapshot.outputs, key, &StageOutputSnapshot::stage);
        REQUIRE(output != snapshot.outputs.end());
        auto result = evaluate_world_output(*stage, *output, {0, 0, 100, 100}, {}, samples);
        REQUIRE(result);
        return std::move(result).value();
    };
    const auto illuminated = frame(lit_mount.key, {});
    CHECK(illuminated.lighting.sky == Vec3{2, 2, 2});
    CHECK(illuminated.lighting.ground == Vec3{2, 2, 2});
    CHECK(illuminated.tone_mapping == ToneMapping::Reinhard);
    const auto no_lights = frame(dark_mount.key, {});
    CHECK(no_lights.lighting.sky == Vec3{});
    CHECK(no_lights.lighting.ground == Vec3{});
    CHECK(no_lights.lighting.direct.empty());
    CHECK(no_lights.tone_mapping == ToneMapping::None);
    StageEvaluationSamples samples;
    const auto* ancestor = occurrences.resolve({lit_mount.key, address({"group"})});
    REQUIRE(ancestor);
    samples.visibility[ancestor->occurrence] = false;
    const auto hidden = frame(lit_mount.key, samples);
    CHECK(hidden.lighting.sky == Vec3{});
    CHECK(hidden.lighting.ground == Vec3{});
    CHECK(hidden.lighting.direct.empty());
}

TEST_CASE("Inline Stage lowering reserves Room-qualified identities", "[spatial]")
{
    auto spatial = definitions();
    const auto standalone = id<StageId>("canvas");
    auto source = spatial.stages.find(standalone)->second;
    source.continuity = StageContinuity::Continuous;
    const auto slot = id<StageMountSlotId>("canvas");
    const CurrentRoomPresentationOwner a{RoomVisitInstanceId::from_number(1), id<RoomId>("hall")};
    const CurrentRoomPresentationOwner b{RoomVisitInstanceId::from_number(2), id<RoomId>("lobby")};
    const auto first = lower_inline_room_stage(spatial, a, slot, source);
    const auto second = lower_inline_room_stage(spatial, b, slot, source);
    REQUIRE(first);
    REQUIRE(second);
    CHECK(first.value().stage.text() == "room:hall:canvas");
    CHECK(second.value().stage.text() == "room:lobby:canvas");
    CHECK(first.value().key == StageMountKey{a, slot});
    CHECK(second.value().key == StageMountKey{b, slot});
    const auto* inline_stage = resolve_focused_stage_identity(spatial, "room:hall:canvas");
    REQUIRE(inline_stage);
    CHECK(inline_stage->continuity == StageContinuity::RoomLocal);
    CHECK(inline_stage->nodes.size() == source.nodes.size());
    CHECK(resolve_focused_stage_identity(spatial, "canvas") ==
          &spatial.stages.find(standalone)->second);
    CHECK_FALSE(StageId::create("room:hall:canvas"));
    CHECK_FALSE(resolve_focused_stage_identity(spatial, "room:hall:canvas:extra"));
    CHECK_FALSE(resolve_focused_stage_identity(spatial, "room:other:canvas"));
    CHECK_FALSE(lower_inline_room_stage(spatial, a, slot, source));
    CHECK(spatial.room_mounts.find(a.room)->second.size() == 1);
    const CurrentRoomPresentationOwner revisit{RoomVisitInstanceId::from_number(3), a.room};
    CHECK(normalize_room_stage_mount(spatial, revisit, slot) == StageMountKey{revisit, slot});
}

TEST_CASE("Mounted Stage identity survives recomposition but never remount", "[spatial]")
{
    auto source = definitions();
    StageOccurrences occurrences;
    const auto first = mount(shell(), "main", "canvas");
    const auto second = mount(shell(), "overlay", "canvas");
    REQUIRE(occurrences.recompose(source, {first, second}));
    const StageNodeKey a{first.key, address({"leaf-a"}, {{"instance-a"}, {"nested"}})};
    const StageNodeKey b{first.key, address({"leaf-a"}, {{"instance-b"}, {"nested"}})};
    const StageNodeKey sibling{first.key, address({"leaf-b"}, {{"instance-a"}, {"nested"}})};
    const StageNodeKey another_stage{second.key, a.address};
    REQUIRE(occurrences.resolve(a));
    REQUIRE(occurrences.resolve(b));
    REQUIRE(occurrences.resolve(sibling));
    REQUIRE(occurrences.resolve(another_stage));
    const auto old = occurrences.resolve(a)->occurrence;
    CHECK(occurrences.resolve(a)->authored == occurrences.resolve(b)->authored);
    CHECK(old != occurrences.resolve(b)->occurrence);
    CHECK(old != occurrences.resolve(sibling)->occurrence);
    CHECK(old != occurrences.resolve(another_stage)->occurrence);

    StageDesiredState desired{{a, {.position = Vec3{10, 0, 0}}}, {b, {.position = Vec3{20, 0, 0}}}};
    auto evaluated = evaluate_stage(occurrences.snapshot().stages.front(), desired, {}, {});
    REQUIRE(evaluated);
    auto x = [&](const StageNodeKey& key) {
        const auto occurrence = occurrences.resolve(key)->occurrence;
        auto it = std::find_if(evaluated.value().begin(), evaluated.value().end(),
                               [&](const auto& e) { return e.occurrence == occurrence; });
        REQUIRE(it != evaluated.value().end());
        return transform_point(it->transform.world, {}).x;
    };
    CHECK(x(a) == Approx(10));
    CHECK(x(b) == Approx(20));
    CHECK(x(sibling) == Approx(0));

    REQUIRE(occurrences.recompose(source, {second, first}));
    CHECK(occurrences.resolve(a)->occurrence == old);
    REQUIRE(occurrences.recompose(source, {second}));
    CHECK_FALSE(occurrences.resolve(old));
    REQUIRE(occurrences.recompose(source, {second, first}));
    REQUIRE(occurrences.resolve(a));
    CHECK(occurrences.resolve(a)->occurrence.number() > old.number());
    CHECK_FALSE(occurrences.resolve(old));

    StageOccurrences fresh_registry;
    REQUIRE(fresh_registry.recompose(source, {first}));
    CHECK_FALSE(fresh_registry.resolve(old));
    CHECK(fresh_registry.resolve(a)->occurrence.number() > old.number());

    const auto live = occurrences.resolve(a)->occurrence;
    CHECK_FALSE(occurrences.recompose(source, {first, first}));
    CHECK(occurrences.resolve(live));
}

TEST_CASE("Room region targets bind exact mounted Composition occurrences", "[spatial]")
{
    auto source = definitions();
    auto& leaf = source.compositions.find(id<CompositionId>("inner"))->second.nodes.front();
    const auto region = id<InputRegionId>("zone");
    leaf.attachments.emplace_back(
        InputRegion{.id = region, .shape = Rect{0, 0, 1, 1}, .admits_input = false});
    auto& stage = source.stages.find(id<StageId>("canvas"))->second;
    stage.continuity = StageContinuity::Continuous;
    const auto first = mount(ContinuousStagePresentationOwner{stage.id}, "continuous", "canvas");
    const StageNodeKey a{first.key, address({"leaf-a"}, {{"instance-a"}, {"nested"}})};
    const StageNodeKey b{first.key, address({"leaf-a"}, {{"instance-b"}, {"nested"}})};
    const compiled::ResolvedHotspotTarget hall =
        compiled::RoomExitRef{id<RoomId>("hall"), id<RoomExitId>("door")};
    const compiled::ResolvedHotspotTarget lobby =
        compiled::RoomExitRef{id<RoomId>("lobby"), id<RoomExitId>("door")};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {first}));
    const auto old = occurrences.resolve(a)->occurrence;
    REQUIRE(occurrences.bind_region_target(a, region, hall, true));
    const auto input = [&](const StageNodeKey& key) -> const InputRegion& {
        return std::get<InputRegion>(occurrences.resolve(key)->attachments.front());
    };
    CHECK(input(a).target == hall);
    CHECK(input(a).admits_input);
    CHECK_FALSE(input(b).target);
    CHECK_FALSE(std::get<InputRegion>(leaf.attachments.front()).target);
    REQUIRE(occurrences.recompose(source, {first}));
    CHECK(occurrences.resolve(a)->occurrence == old);
    CHECK_FALSE(input(a).target);
    REQUIRE(occurrences.bind_region_target(a, region, lobby, true));
    CHECK(input(a).target == lobby);
    CHECK_FALSE(input(b).target);
    CHECK_FALSE(occurrences.bind_region_target(a, id<InputRegionId>("missing"), hall, true));
}

TEST_CASE("Authored Canvas containment clamps gameplay cameras but not workspace cameras",
          "[spatial]")
{
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("canvas");
    auto camera = node("camera");
    camera.transform.position = {100, -100, 0};
    camera.attachments.emplace_back(
        Camera{Canvas2D{{100, 100}, 2}, compiled::WorldPresentationRect{0, 0, 100, 100}});
    source.stages.emplace(
        stage_id,
        Stage{stage_id, StageSpace::Canvas2D, {camera}, {{address({"camera"}), ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mount(shell(), "main", "canvas")}));
    const auto& snapshot = occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const auto& output = snapshot.outputs.front();
    const auto contained =
        evaluate_canvas_output(stage, output, {0, 0, 100, 100}, snapshot.desired);
    REQUIRE(contained);
    CHECK(contained.value().camera_world[12] == Approx(25));
    CHECK(contained.value().camera_world[13] == Approx(-25));
    const StageViewOverride workspace{Canvas2D{{100, 100}, 2}, *local_matrix(camera.transform)};
    const auto unconstrained = evaluate_canvas_output(
        stage, output, {0, 0, 100, 100}, snapshot.desired, StageEvaluationSamples{}, &workspace);
    REQUIRE(unconstrained);
    CHECK(unconstrained.value().camera_world[12] == Approx(100));
    CHECK(unconstrained.value().camera_world[13] == Approx(-100));
}

TEST_CASE("Canvas output uses the same affine projection for sprites and alpha picking",
          "[spatial]")
{
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("canvas");
    auto camera = node("camera");
    camera.transform.position = {20, 0, 0};
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    auto parent = node("parent");
    parent.transform.position = {20, 10, 0};
    auto sprite = node("sprite");
    sprite.canvas.zpos = 100;
    sprite.canvas.zzoom = false;
    sprite.attachments.emplace_back(Visual{.source = std::nullopt,
                                           .material = std::nullopt,
                                           .color = Color{1, 1, 1, 1},
                                           .bounds = {0, 0, 20, 20}});
    auto label = node("label");
    label.canvas = sprite.canvas;
    label.attachments.emplace_back(
        StageText{.content = {InlineText{"label"}, TextMarkup::Plain}, .bounds = {0, 0, 20, 20}});
    sprite.children.push_back(label);
    sprite.attachments.emplace_back(InputRegion{.id = id<InputRegionId>("region"),
                                                .shape = Rect{0, 0, 20, 20},
                                                .alpha_mask = std::nullopt,
                                                .sample_visual_alpha = true});
    parent.children.push_back(sprite);
    auto hidden = node("hidden");
    hidden.visible = false;
    hidden.children.push_back(sprite);
    source.stages.emplace(stage_id, Stage{stage_id,
                                          StageSpace::Canvas2D,
                                          {camera, parent, hidden},
                                          {{address({"camera"}), ViewportOutput{}}}});
    StageOccurrences occurrences;
    const auto mounted = mount(shell(), "main", "canvas");
    REQUIRE(occurrences.recompose(source, {mounted}));
    const StageNodeKey key{mounted.key, address({"parent", "sprite"})};
    REQUIRE(occurrences.bind_desired({{key, {.position = Vec3{10, 0, 0}}}}));
    const auto& snapshot = occurrences.snapshot();
    REQUIRE(snapshot.outputs.size() == 1);
    const auto frame = evaluate_canvas_output(snapshot.stages.front(), snapshot.outputs.front(),
                                              {0, 0, 100, 100}, snapshot.desired);
    REQUIRE(frame);
    REQUIRE(frame.value().sprites.size() == 2);
    REQUIRE(frame.value().regions.size() == 1);
    const auto& draw = frame.value().sprites.front();
    // At z=100, d=100: pan=10, zoom=0.5. World (30,10) maps to (35,30).
    CHECK(draw.corners[0].x == Approx(35));
    CHECK(draw.corners[0].y == Approx(30));
    CHECK(draw.corners[2].x == Approx(45));
    CHECK(draw.corners[2].y == Approx(40));
    StageEvaluationSamples padded;
    padded.text_effect_padding.emplace(frame.value().sprites[1].node, 4.0f);
    const auto padded_canvas =
        evaluate_canvas_output(snapshot.stages.front(), snapshot.outputs.front(), {0, 0, 100, 100},
                               snapshot.desired, padded);
    REQUIRE(padded_canvas);
    REQUIRE(padded_canvas.value().sprites.size() == 2);
    CHECK(padded_canvas.value().sprites.front().visual.bounds == Rect{0, 0, 20, 20});
    const auto& padded_draw = padded_canvas.value().sprites[1];
    CHECK(padded_draw.visual.bounds == Rect{-4, -4, 28, 28});
    CHECK(padded_draw.corners[0].x == Approx(33));
    CHECK(padded_draw.corners[2].y == Approx(42));
    CHECK_FALSE(padded_draw.text_culled);
    padded.disposable[draw.node].position = Vec3{1000, 0, 0};
    const auto offscreen = evaluate_canvas_output(snapshot.stages.front(), snapshot.outputs.front(),
                                                  {0, 0, 100, 100}, snapshot.desired, padded);
    REQUIRE(offscreen);
    REQUIRE(offscreen.value().sprites.size() == 2);
    CHECK_FALSE(offscreen.value().sprites.front().text_culled);
    CHECK(offscreen.value().sprites[1].text_culled);
    // A blurred group can spread the same text back into view.
    auto blurred = snapshot.stages.front();
    for (auto& mounted : blurred.nodes)
        if (mounted.occurrence == offscreen.value().sprites[1].node) {
            mounted.flatten = true;
            mounted.attachments.emplace_back(Compositing{.blur_radius = 8});
        }
    const auto spread = evaluate_canvas_output(blurred, snapshot.outputs.front(), {0, 0, 100, 100},
                                               snapshot.desired, padded);
    REQUIRE(spread);
    CHECK_FALSE(spread.value().sprites[1].text_culled);
    auto displaced = snapshot.stages.front();
    for (auto& mounted : displaced.nodes)
        if (mounted.key.address == address({"parent"})) {
            mounted.flatten = true;
            mounted.flatten_bounds = Rect{0, 0, 1100, 100};
            mounted.grid_mesh = GridMesh{8, 8};
            mounted.attachments.emplace_back(Deformation{
                .behavior = SwayDeformation{
                    .direction = {-1, 0}, .amplitude = 1000, .frequency = 0, .phase = 90}});
        }
    const auto captured = evaluate_canvas_output(displaced, snapshot.outputs.front(),
                                                 {0, 0, 100, 100}, snapshot.desired, padded);
    REQUIRE(captured);
    REQUIRE(captured.value().sprites.size() == 2);
    CHECK_FALSE(captured.value().sprites[1].text_culled);
    CHECK_FALSE(pick_canvas_output(frame.value(), {40, 35}));
    CHECK_FALSE(
        pick_canvas_output(frame.value(), {40, 35}, [](auto, const auto&, auto) { return 0.f; }));
    const auto hit =
        pick_canvas_output(frame.value(), {40, 35}, [&](auto occurrence, const auto&, Vec2 uv) {
            CHECK(occurrence == draw.node);
            CHECK(uv.x == Approx(0.5f));
            CHECK(uv.y == Approx(0.5f));
            return 1.f;
        });
    REQUIRE(hit);
    CHECK(hit->node == draw.node);
    CHECK(hit->local_position == Vec3{10, 10, 0});
    CHECK(hit->world_position == Vec3{40, 20, 0});
    CHECK_FALSE(
        pick_canvas_output(frame.value(), {25, 35}, [](auto, const auto&, auto) { return 1.f; }));
}

TEST_CASE("Model primitives follow the Stage transform without occluding input",
          "[model][spatial][lighting]")
{
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    auto target = node("target");
    target.transform.position = {0, 0, -6};
    target.attachments.emplace_back(InputRegion{.id = id<InputRegionId>("click"),
                                                .shape = Rect{-1, -1, 2, 2},
                                                .sample_visual_alpha = true});
    auto prop = node("prop");
    prop.transform.position = {0, 0, -4};
    prop.attachments.emplace_back(Model{id<AssetId>("prop"), {.scene = 0}, {}, {}});
    source.stages.emplace(stage_id, Stage{stage_id,
                                          StageSpace::World3D,
                                          {camera, target, prop},
                                          {{address({"camera"}), ViewportOutput{}}}});
    StageOccurrences occurrences;
    const auto mounted = mount(shell(), "main", "world");
    REQUIRE(occurrences.recompose(source, {mounted}));
    const auto& snapshot = occurrences.snapshot();
    StageEvaluationSamples samples;
    const auto key = occurrences.resolve({mounted.key, address({"prop"})})->occurrence;
    auto local = identity_matrix;
    local[14] = 1;
    samples.models[key] = std::make_shared<std::vector<WorldModelPrimitive>>(
        std::vector<WorldModelPrimitive>{{0, 0, 0, local, {{-1, -1, -1}, {1, 1, 1}}, false}});
    auto frame = evaluate_world_output(snapshot.stages.front(), snapshot.outputs.front(),
                                       {0, 0, 100, 100}, {}, samples);
    REQUIRE(frame);
    REQUIRE(frame.value().draws.size() == 1);
    CHECK(frame.value().draws.front().world[14] == Approx(-3));
    CHECK_FALSE(frame.value().draws.front().transparent);
    CHECK(frame.value().draws.front().shadows == WorldShadowParticipation{true, true});
    CHECK(pick_world_output(frame.value(), {50, 50}, [](auto, const auto&, auto) { return 1.f; }));

    // The same attachment can contain both opaque and blend slots. Filtering
    // operates on the effective primitive, not the whole Model.
    samples.models[key] = std::make_shared<std::vector<WorldModelPrimitive>>(
        std::vector<WorldModelPrimitive>{{0, 0, 0, local, {{-1, -1, -1}, {1, 1, 1}}, false},
                                         {0, 0, 1, local, {{-1, -1, -1}, {1, 1, 1}}, true},
                                         {0, 0, 2, local, {{-1, -1, -1}, {1, 1, 1}}, false, true}});
    frame = evaluate_world_output(snapshot.stages.front(), snapshot.outputs.front(),
                                  {0, 0, 100, 100}, {}, samples);
    REQUIRE(frame);
    REQUIRE(frame.value().draws.size() == 3);
    for (const auto& draw : frame.value().draws) {
        const auto& part = std::get<WorldModelPrimitive>(draw.attachment);
        CHECK(draw.shadows.cast == (!part.blended && !part.unlit));
        CHECK(draw.shadows.receive == !part.unlit);
    }
    auto disabled = std::get<Model>(prop.attachments.front());
    disabled.cast_shadows = false;
    disabled.receive_shadows = false;
    CHECK(model_shadow_participation(disabled, false, false) == WorldShadowParticipation{});
    CHECK(mesh_shadow_participation(Mesh{MeshPrimitive::Box}, false, true) ==
          WorldShadowParticipation{true, false});
    CHECK(mesh_shadow_participation(Mesh{MeshPrimitive::Box}, true, false) ==
          WorldShadowParticipation{false, true});
}

TEST_CASE("Initial Model clips seed each mount independently and never reseed stopped entries",
          "[model-ozz][spatial]")
{
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    auto prop = node("prop");
    Model model{id<AssetId>("prop"), {.scene = 0}, {}, {}};
    model.ozz_clip_count = 1;
    model.playback_catalog =
        ModelPlaybackCatalog{{{2, {{0, ModelProperty::Translation}}}}, {}, {true}};
    model.initial_clips = {{0, MotionTrackLoop::PingPong}};
    prop.attachments.emplace_back(model);
    source.stages.emplace(stage_id, Stage{stage_id,
                                          StageSpace::World3D,
                                          {camera, prop},
                                          {{address({"camera"}), ViewportOutput{}}}});
    StageOccurrences occurrences;
    const auto first = mount(shell(), "left", "world");
    const auto second = mount(shell(), "right", "world");
    const StageNodeKey left{first.key, address({"prop"})};
    const StageNodeKey right{second.key, address({"prop"})};
    REQUIRE(occurrences.recompose(source, {first, second}));
    REQUIRE(occurrences.bind_model_playback({}));
    auto playback = occurrences.snapshot().model_playback;
    REQUIRE(playback.size() == 2);
    const auto entry = playback.at(left).find_clip(0);
    REQUIRE(entry);
    REQUIRE(playback.at(left).advance(3, 0));
    CHECK(playback.at(left).time(*entry) == 1);
    CHECK(playback.at(right).time(*entry) == 0);
    REQUIRE(playback.at(left).stop(*entry));
    REQUIRE(occurrences.bind_model_playback(playback));
    CHECK(occurrences.snapshot().model_playback.at(left).empty());
    CHECK(occurrences.snapshot().model_playback.at(left).last_id() == entry->number());
    CHECK(occurrences.snapshot().model_playback.at(right).find_clip(0));
}

TEST_CASE("Model Node channels compose before hierarchy and bounds", "[model-motion]")
{
    PreparedModel model;
    model.scenes = {{"world", {0}}};
    model.nodes.resize(2);
    model.nodes[0].children = {1};
    model.nodes[0].local[12] = 10;
    model.nodes[1].mesh = 0;
    model.nodes[1].rest_trs = Transform{.position = {1, 2, 3}, .scale = {2, -3, 4}};
    model.nodes[1].local = *local_matrix(*model.nodes[1].rest_trs);
    model.meshes.resize(1);
    const std::vector<std::optional<PreparedModelBounds>> bounds{
        PreparedModelBounds{{0, 0, 0}, {1, 1, 1}}};
    PreparedModelStaticOccurrence occurrence{.scene = 0};
    occurrence.local_overrides = {{1, {.position = Vec3{5, 6, 7}}}};
    std::vector<TransformOverride> clip(2);
    clip[1].position = Vec3{99, 99, 99};
    clip[1].scale = Vec3{3, -4, 5};
    const std::map<std::uint32_t, ModelNodeOverride> desired{
        {1, {{.position = Vec3{1, 2, 3}}, true}}};
    const std::map<std::uint32_t, TransformOverride> replace{{1, {.position = Vec3{8, 9, 10}}}};
    const std::map<std::uint32_t, TransformOverride> additive{
        {1, {.position = Vec3{2, 0, 0}, .scale = Vec3{2, 1, 1}}}};
    const auto stage = *local_matrix(Transform{.position = {100, 0, 0}});
    auto pose = evaluate_model_pose(model, bounds, occurrence, stage, clip, desired);
    REQUIRE(pose);
    CHECK(transform_point(pose.value().nodes[1].world, {}) == Vec3{116, 8, 10});
    pose = evaluate_model_pose(model, bounds, occurrence, stage, clip, desired, replace, additive);
    REQUIRE(pose);
    CHECK(transform_point(pose.value().nodes[1].world, {}) == Vec3{120, 9, 10});
    CHECK(pose.value().world_bounds == PreparedModelBounds{{120, 5, 10}, {126, 9, 15}});
    CHECK(pose.value().nodes[1].mirrored);
    const std::map<std::uint32_t, TransformOverride> disposable{{1, {.position = Vec3{30, 9, 10}}}};
    const auto visual = evaluate_model_pose(model, bounds, occurrence, stage, clip, desired,
                                            replace, additive, disposable);
    REQUIRE(visual);
    CHECK(transform_point(visual.value().nodes[1].world, {}) == Vec3{140, 9, 10});
    CHECK(visual.value().world_bounds == PreparedModelBounds{{140, 5, 10}, {146, 9, 15}});
    CHECK(transform_point(pose.value().nodes[1].world, {}) == Vec3{120, 9, 10});

    occurrence.stage_owned_root = true;
    CHECK(evaluate_model_pose(model, bounds, occurrence, stage, {}, {}, {}, {},
                              {{0, {.position = Vec3{1, 0, 0}}}})
              .error()
              .code == "model.stage_owned_root_override");
    CHECK(evaluate_model_pose(model, bounds, occurrence, stage, {}, {},
                              {{0, {.position = Vec3{1, 0, 0}}}})
              .error()
              .code == "model.stage_owned_root_override");
    occurrence.stage_owned_root = false;
    occurrence.local_overrides.clear();
    model.nodes[1].rest_trs.reset();
    model.nodes[1].local = identity_matrix;
    model.nodes[1].local[4] = .5f;
    CHECK(evaluate_model_pose(model, bounds, occurrence, stage, {}, {}, replace).error().code ==
          "model.locked_node");
    CHECK(evaluate_model_pose(model, bounds, occurrence, stage, {}, {}, {}, {}, disposable)
              .error()
              .code == "model.locked_node");
}

TEST_CASE("Mounted Model Motion Track scrubs mesh and bounds without moving the Stage Node",
          "[model-motion]")
{
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    auto prop = node("prop");
    prop.transform.position = {0, 0, -6};
    Model model{id<AssetId>("prop"), {.scene = 0}, {}, {}};
    model.playback_catalog = ModelPlaybackCatalog{{}, {}, {false, true}};
    model.node_keys = {{"Door", 1}, {"door-binding", 1}, {"Root", 0}};
    model.playback_catalog->parents = std::vector<std::optional<std::uint32_t>>{std::nullopt, 0};
    model.playback_catalog->gameplay_tracked_ancestors = {0, 1};
    // Deliberately place the region before the model to exercise order independence.
    InputRegion region{id<InputRegionId>("handle"), Rect{-.25f, -.25f, .5f, .5f}};
    region.model_node = 1;
    prop.attachments.emplace_back(region);
    prop.attachments.emplace_back(model);
    const MotionChannel channel{{}, MotionProperty::Position, {}, "door-binding"};
    MotionTrack track{id<MotionTrackId>("open"),
                      1000,
                      {1000, MotionKeyframes{channel, {{0, Vec3{}}, {1000, Vec3{4, 0, 0}}}}}};
    prop.ambient_motion = track;
    source.stages.emplace(stage_id, Stage{stage_id,
                                          StageSpace::World3D,
                                          {camera, prop},
                                          {{address({"camera"}), ViewportOutput{}}}});
    StageOccurrences occurrences;
    const auto mounted = mount(shell(), "main", "world");
    REQUIRE(occurrences.recompose(source, {mounted}));
    const auto& snapshot = occurrences.snapshot();
    const auto key = occurrences.resolve({mounted.key, address({"prop"})})->occurrence;
    auto prepared = std::make_shared<PreparedModel>();
    prepared->scenes = {{"world", {0}}};
    prepared->nodes.resize(2);
    prepared->nodes[0].children = {1};
    prepared->nodes[1].mesh = 0;
    prepared->meshes.resize(1);
    const PreparedModelBounds bounds{{-1, -1, -1}, {1, 1, 1}};
    auto mesh_bounds = std::make_shared<std::vector<std::optional<PreparedModelBounds>>>(1, bounds);
    auto parts = std::make_shared<std::vector<WorldModelPrimitive>>(
        std::vector<WorldModelPrimitive>{{1, 0, 0, identity_matrix, bounds, false}});
    const auto sample_at = [&](double time, bool articulated = false, bool editor = false,
                               bool hidden = false, bool controller_visible = false,
                               bool hidden_parent = false, bool crossfade = false) {
        auto samples = sample_static_stage_motion(snapshot, snapshot.stages.front(), time);
        REQUIRE(samples);
        auto& eval = samples.value().eval;
        eval.models[key] = parts;
        auto pose_inputs =
            std::make_shared<ModelPoseInputs>(ModelPoseInputs{prepared, mesh_bounds, {}, {}});
        if (hidden)
            pose_inputs->node_visibility[1] = false;
        if (crossfade) {
            pose_inputs->visual_clips = ModelClipPose(2);
            (*pose_inputs->visual_clips)[1].rotation = euler_yxz_degrees({0, 90, 0});
        }
        eval.model_pose_inputs[key] = pose_inputs;
        if (controller_visible)
            eval.controllers[key].model_node_visibility[1] = true;
        if (hidden_parent)
            eval.controllers[key].model_node_visibility[0] = false;
        if (articulated)
            eval.controllers[key].model_nodes[1].position = Vec3{0, 0, 0};
        if (articulated)
            eval.controllers[key].model_activity_local = true;
        if (editor)
            eval.model_disposable[key][1].position = Vec3{-2, 0, 0};
        auto frame = evaluate_world_output(snapshot.stages.front(), snapshot.outputs.front(),
                                           {0, 0, 100, 100}, {}, eval);
        REQUIRE(frame);
        return frame.value();
    };
    auto frame = sample_at(500);
    REQUIRE(frame.draws.size() == 1);
    CHECK(frame.draws[0].world[12] == Approx(2));
    CHECK(frame.draws[0].world[14] == Approx(-6));
    CHECK(frame.model_poses.at(key).world_bounds == PreparedModelBounds{{1, -1, -7}, {3, 1, -5}});
    REQUIRE(frame.regions.size() == 1);
    CHECK(frame.regions.front().world == frame.draws.front().world);
    CHECK_FALSE(pick_world_output(frame, {50, 50}));
    // At x=2, z=-6 the 60-degree perspective projects the handle near x=79.
    const auto hit = pick_world_output(frame, {79, 50});
    REQUIRE(hit);
    CHECK(hit->region == region.id);
    // Imported bounds extend beyond the explicit region, but cannot be picked.
    CHECK_FALSE(pick_world_output(frame, {88, 50}));
    CHECK(pick_world_output(sample_at(0), {50, 50}));
    CHECK(sample_at(500).regions.front().world == frame.regions.front().world);
    CHECK(sample_at(1000).draws[0].world[12] == Approx(4));
    CHECK(sample_at(500).draws[0].world == frame.draws[0].world);
    const auto articulated = sample_at(500, true);
    CHECK(articulated.draws.front().world[12] == Approx(0));
    CHECK(articulated.regions.front().world == frame.regions.front().world);
    CHECK_FALSE(pick_world_output(articulated, {50, 50}));
    CHECK(pick_world_output(articulated, {79, 50}));
    const auto edited = sample_at(500, true, true);
    CHECK(edited.draws.front().world[12] == Approx(-2));
    CHECK(edited.regions.front().world == frame.regions.front().world);
    CHECK(edited.model_poses.at(key).world_bounds == frame.model_poses.at(key).world_bounds);
    CHECK(pick_world_output(edited, {79, 50}));
    const auto faded = sample_at(500, false, false, false, false, false, true);
    REQUIRE(faded.draws.size() == 1);
    CHECK(faded.draws.front().world != frame.draws.front().world);
    CHECK(faded.regions.front().world == frame.regions.front().world);
    CHECK(faded.model_poses.at(key).world_bounds == frame.model_poses.at(key).world_bounds);
    CHECK(pick_world_output(faded, {79, 50}));
    const auto hidden = sample_at(500, false, false, true);
    CHECK(hidden.draws.empty());
    CHECK(hidden.regions.front().world == frame.regions.front().world);
    const auto& hidden_nodes = hidden.model_poses.at(key).nodes;
    const auto& original_nodes = frame.model_poses.at(key).nodes;
    REQUIRE(hidden_nodes.size() == original_nodes.size());
    for (std::size_t index = 0; index < hidden_nodes.size(); ++index) {
        CHECK(hidden_nodes[index].node == original_nodes[index].node);
        CHECK(hidden_nodes[index].world == original_nodes[index].world);
    }
    CHECK(sample_at(500, false, false, true, true).draws.size() == 1);
    CHECK(sample_at(500, false, false, true, true, true).draws.empty());
    const auto& stage = snapshot.stages.front();
    const auto missing_pose =
        evaluate_world_output(stage, snapshot.outputs.front(), {0, 0, 100, 100}, {});
    REQUIRE_FALSE(missing_pose);
    CHECK(missing_pose.error().front().code == "model.tracked_pose_missing");
    std::get<MotionKeyframes>(track.root.body).channel.model_node = "Root";
    CHECK_FALSE(prepare_mounted_motion_track(stage, key, MotionTrackRefKind::Record, track));
    std::get<MotionKeyframes>(track.root.body).channel.model_node = "Missing";
    CHECK_FALSE(prepare_mounted_motion_track(stage, key, MotionTrackRefKind::Record, track));

    // A durable binding uses the published phase, not either sampler's local
    // epoch. Restore into a new occurrence registry with unrelated clock time.
    const StageMount durable{{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                              id<StageMountSlotId>("main")},
                             stage_id};
    StageOccurrences restored;
    REQUIRE(restored.recompose(source, {durable}));
    const StageNodeKey binding{durable.key, address({"prop"})};
    REQUIRE(restored.bind_model_motion_phases({}));
    const auto entry = id<AmbientMotionEntryId>("idle");
    const auto zero = restored.snapshot().model_motion_phases.at(binding).at(entry);
    CHECK(zero.elapsed_us == 0);
    auto phase = zero;
    phase.elapsed_us = 500000;
    REQUIRE(restored.bind_model_motion_phases({{binding, {{entry, phase}}}}));
    LogicalStageMotionTimeline timeline;
    const LogicalStageMotionClock clock{std::chrono::seconds{120}, std::chrono::seconds{300}};
    timeline.reconcile(&restored.snapshot(), clock);
    auto sampled = timeline.sample(restored.snapshot(), clock);
    REQUIRE(sampled);
    auto& eval = sampled.value();
    const auto occurrence = restored.resolve(binding)->occurrence;
    eval.models[occurrence] = parts;
    eval.model_pose_inputs[occurrence] =
        std::make_shared<ModelPoseInputs>(ModelPoseInputs{prepared, mesh_bounds, {}, {}});
    const auto restored_frame =
        evaluate_world_output(restored.snapshot().stages.front(),
                              restored.snapshot().outputs.front(), {0, 0, 100, 100}, {}, eval);
    REQUIRE(restored_frame);
    CHECK(restored_frame.value().regions.front().world == frame.regions.front().world);
    CHECK(restored_frame.value().model_poses.at(occurrence).world_bounds ==
          frame.model_poses.at(key).world_bounds);
    phase.track.id = id<MotionTrackId>("stale");
    CHECK_FALSE(restored.bind_model_motion_phases({{binding, {{entry, phase}}}}));
    CHECK(restored.snapshot().model_motion_phases.at(binding).at(entry).elapsed_us == 500000);

    // Two gameplay-clock entries on one Model keep separate saved phases.
    {
        auto several = source;
        auto lift = *several.stages.at(stage_id).nodes[1].ambient_motion;
        lift.id = id<MotionTrackId>("lift");
        lift.blend = MotionBlend::Additive;
        lift.root = {1000, MotionKeyframes{channel, {{0, Vec3{}}, {1000, Vec3{0, 8, 0}}}}};
        const auto open = *several.stages.at(stage_id).nodes[1].ambient_motion;
        several.motion_tracks = {{open.id, open}, {lift.id, lift}};
        const auto open_entry = id<AmbientMotionEntryId>("open");
        const auto lift_entry = id<AmbientMotionEntryId>("lift");
        several.stages.at(stage_id).nodes[1].motion = {
            {.id = lift_entry, .track = MotionTrackRef{MotionTrackRefKind::Record, lift.id}},
            {.id = open_entry, .track = MotionTrackRef{MotionTrackRefKind::Record, open.id}}};
        auto aliases = several;
        auto& alias = aliases.motion_tracks.at(lift.id);
        alias.blend = MotionBlend::Replace;
        std::get<MotionKeyframes>(alias.root.body).channel.model_node = "Door";
        const auto conflict = FeatureContractGraph::compile(aliases, {{model.asset, {}}});
        REQUIRE_FALSE(conflict);
        CHECK(conflict.error().front().code == "motion.ambient_conflict");
        StageOccurrences mounted_several;
        REQUIRE(mounted_several.recompose(several, {durable}));
        std::map<AmbientMotionEntryId, ModelMotionPhase> phases{
            {open_entry, {{MotionTrackRefKind::Record, open.id}, 1, 500000}},
            {lift_entry, {{MotionTrackRefKind::Record, lift.id}, 1, 250000}}};
        REQUIRE(mounted_several.bind_model_motion_phases({{binding, phases}}));
        CHECK(mounted_several.snapshot().model_motion_phases.at(binding) == phases);
        LogicalStageMotionTimeline both;
        both.reconcile(&mounted_several.snapshot(), clock);
        const auto sample = both.sample(mounted_several.snapshot(), clock);
        REQUIRE(sample);
        const auto node_id = mounted_several.resolve(binding)->occurrence;
        CHECK(sample.value().model_motion_replace.at(node_id).at(1).position == Vec3{2, 0, 0});
        CHECK(sample.value().model_motion_additive.at(node_id).at(1).position == Vec3{0, 2, 0});
        phases.at(lift_entry).track.id = open.id;
        CHECK_FALSE(mounted_several.bind_model_motion_phases({{binding, phases}}));
    }
    auto& authored = source.stages.at(stage_id).nodes[1];
    auto& authored_model = std::get<Model>(authored.attachments[1]);
    authored_model.playback_catalog->blocked_tracking_nodes.insert(0);
    StageOccurrences blocked;
    const auto blocked_result = blocked.recompose(source, {durable});
    REQUIRE_FALSE(blocked_result);
    CHECK(blocked_result.error().front().code == "model.tracked_region_target");
    authored_model.playback_catalog->blocked_tracking_nodes.clear();
    authored.ambient_motion->clock = LayoutClockDomain::UnscaledPresentation;
    StageOccurrences rejected;
    const auto invalid = rejected.recompose(source, {durable});
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error().front().code == "motion.model_ambient_tracked_region");
}

TEST_CASE("Stage 4.5 IK targets settle before mutually targeting Models are evaluated",
          "[vrm][model-ozz]")
{
    SpatialDefinitions definitions;
    const auto stage_id = id<StageId>("world");
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    auto a = node("a");
    auto b = node("b");
    a.transform.position = {-2, 0, -6};
    b.transform.position = {2, 0, -6};
    const auto attachment = [&](const char* target) {
        Model model{id<AssetId>("rig"), {.scene = 0}, {}, {}};
        model.playback_catalog = ModelPlaybackCatalog{{}, {}, {true, true, true}};
        model.playback_catalog->parents =
            std::vector<std::optional<std::uint32_t>>{std::nullopt, 0, 1};
        model.ik = {{{ModelIkNodes{0, 1, 2}, ModelStageNodeTarget{address({target})}}}};
        return model;
    };
    a.attachments.emplace_back(attachment("b"));
    b.attachments.emplace_back(attachment("a"));
    auto prepared = std::make_shared<PreparedModel>();
    prepared->scenes = {{"rig", {0}}};
    prepared->nodes.resize(3);
    prepared->nodes[0].children = {1};
    prepared->nodes[1].children = {2};
    for (auto& joint : prepared->nodes)
        joint.rest_trs = Transform{};
    for (auto index : {1u, 2u}) {
        prepared->nodes[index].rest_trs->position = {0, 1, 0};
        prepared->nodes[index].local = *local_matrix(*prepared->nodes[index].rest_trs);
    }
    auto bounds = std::make_shared<std::vector<std::optional<PreparedModelBounds>>>();
    const auto mounted = mount(shell(), "main", "world");
    const auto run = [&](std::vector<StageNode> nodes, bool missing = false) {
        definitions.stages.insert_or_assign(stage_id,
                                            Stage{stage_id,
                                                  StageSpace::World3D,
                                                  std::move(nodes),
                                                  {{address({"camera"}), ViewportOutput{}}}});
        StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(definitions, {mounted}));
        const auto& snapshot = occurrences.snapshot();
        StageEvaluationSamples samples;
        std::map<std::string, Vec3> observed;
        for (const auto& n : snapshot.stages.front().nodes) {
            const auto name = n.key.address.terminal.back().text();
            if (name == "camera")
                continue;
            auto inputs =
                std::make_shared<ModelPoseInputs>(ModelPoseInputs{prepared, bounds, {}, {}});
            inputs->ik_evaluator.two_bone = [&, name](const ModelTwoBoneIkInput& request) {
                observed.insert_or_assign(name, request.target);
                return std::optional{ModelTwoBoneIkResult{
                    euler_yxz_degrees({0, 0, request.target.x > 0 ? -45.f : 45.f}), {}, true}};
            };
            samples.model_pose_inputs[n.occurrence] = inputs;
        }
        const auto frame = evaluate_world_output(snapshot.stages.front(), snapshot.outputs.front(),
                                                 {0, 0, 100, 100}, {}, samples);
        REQUIRE(frame);
        std::map<std::string, Mat4> matrices;
        for (const auto& n : snapshot.stages.front().nodes)
            if (const auto found = frame.value().model_poses.find(n.occurrence);
                found != frame.value().model_poses.end())
                matrices.emplace(n.key.address.terminal.back().text(),
                                 found->second.nodes.back().world);
        if (missing) {
            CHECK(observed.empty());
        } else {
            CHECK(observed.at("a") == Vec3{4, 0, 0});
            CHECK(observed.at("b") == Vec3{-4, 0, 0});
        }
        return matrices;
    };
    const auto first = run({camera, a, b});
    CHECK(first == run({camera, b, a}));
    const auto absent = run({camera, a}, true);
    CHECK(absent.at("a")[13] == Approx(2));
    a.attachments[0] = attachment("a");
    CHECK(absent == run({camera, a}, true));
}

TEST_CASE("Stage 4.5 gaze overrides VRMA baseline while pointer gaze is visual only",
          "[vrm][model-ozz]")
{
    Model model{id<AssetId>("avatar"), {.scene = 0}, {}, {}};
    model.playback_catalog = ModelPlaybackCatalog{{}, {}, {true, true, true}};
    auto prepared = std::make_shared<PreparedModel>();
    prepared->scenes = {{"avatar", {0, 1, 2}}};
    prepared->nodes.resize(3);
    for (auto& node : prepared->nodes)
        node.rest_trs = Transform{};
    prepared->constraints.push_back(
        {2, 1, ModelConstraintType::Rotation, ModelConstraintAxis::PositiveY, .5f});
    auto& avatar = prepared->vrm.emplace();
    avatar.humanoid.bones.emplace("head", PreparedHumanoidBone{0, {}, {}});
    auto& look_at = avatar.look_at.emplace();
    look_at.type = ModelLookAtType::Expression;
    look_at.horizontal_outer = {90, 1};
    avatar.expressions.emplace("lookLeft", PreparedVrmExpression{});
    avatar.expressions.emplace("lookRight", PreparedVrmExpression{});
    auto bounds = std::make_shared<std::vector<std::optional<PreparedModelBounds>>>();
    auto inputs = std::make_shared<ModelPoseInputs>(ModelPoseInputs{prepared, bounds, {}, {}});
    inputs->ik_evaluator.aim = [](const ModelAimInput&) {
        return std::optional{ModelAimResult{std::nullopt, std::nullopt, Quaternion{}}};
    };
    inputs->humanoid.look_at = euler_yxz_degrees({0, 45, 0});
    const auto occurrence = StageOccurrenceId::from_number(1);
    StageEvaluationSamples samples;
    samples.model_pose_inputs[occurrence] = inputs;
    ModelPoseTargetContext context;
    context.active_camera = Vec3{-1, 0, 1};
    context.pointer = Vec3{1, 0, 1};
    const auto evaluate = [&](bool visual = false) {
        ModelHumanoidChannels channels;
        REQUIRE(evaluate_sampled_model_pose(model, occurrence, samples, identity_matrix, {}, visual,
                                            &context, &channels));
        return channels.expressions;
    };
    CHECK(evaluate().at("lookLeft") == Approx(.5));
    model.gaze = ModelGazeIntent{ModelGazeNone{}};
    CHECK(evaluate().empty());
    inputs->gaze = ModelGazeActiveCamera{};
    CHECK(evaluate().at("lookRight") == Approx(.5));
    inputs->pointer_gaze = ModelGazeIntent{ModelGazePointer{}};
    CHECK(evaluate().at("lookRight") == Approx(.5));
    CHECK(evaluate(true).at("lookLeft") == Approx(.5));
    context.pointer.reset();
    CHECK(evaluate(true).at("lookRight") == Approx(.5));
    inputs->gaze = ModelGazeNone{};
    CHECK(evaluate().empty());
    context.pointer = Vec3{1, 0, 1};
    CHECK(evaluate(true).at("lookLeft") == Approx(.5));
    inputs->pointer_gaze.reset();
    samples.controllers[occurrence].model_pointer_gaze = ModelGazeIntent{ModelGazePointer{}};
    CHECK(evaluate().empty());
    CHECK(evaluate(true).at("lookLeft") == Approx(.5));

    // A visual Stage transform and Model Node override must both affect the
    // pointer ray without changing the authoritative gaze.
    context.visual_model_to_world = *local_matrix(Transform{.position = {1, 0, 0}});
    std::map<std::uint32_t, TransformOverride> overrides;
    overrides[0].position = Vec3{1, 0, 0};
    overrides[2].rotation = euler_yxz_degrees({0, 60, 0});
    ModelHumanoidChannels displayed;
    const auto displayed_pose = evaluate_sampled_model_pose(
        model, occurrence, samples, identity_matrix, overrides, true, &context, &displayed);
    REQUIRE(displayed_pose);
    CHECK(displayed.expressions.at("lookRight") == Approx(.5));
    CHECK(displayed.expressions.at("lookLeft") == Approx(0));
    CHECK(evaluate().empty());
    // Unrelated constrained targets retain their direct visual overrides.
    CHECK(displayed_pose.value().nodes[2].world[0] == Approx(.5));
    // A changed source still triggers exactly one weighted re-evaluation.
    overrides[1].rotation = euler_yxz_degrees({0, 100, 0});
    const auto affected = evaluate_sampled_model_pose(model, occurrence, samples, identity_matrix,
                                                      overrides, true, &context);
    REQUIRE(affected);
    CHECK(affected.value().nodes[2].world[0] == Approx(std::cos(50.f * 3.14159265f / 180.f)));

    // Zero bone weights produce eye-only tracking; target: none + eyeOffsetDeg
    // composes additively over VRMA lookAt when present, or neutral when absent.
    inputs->ik_evaluator.aim = [](const ModelAimInput& aim) {
        for (const auto& joint : aim.joints)
            if (joint)
                CHECK(joint->weight == 0.0f);
        return std::optional{ModelAimResult{std::nullopt, std::nullopt, Quaternion{}}};
    };
    inputs->gaze = ModelGazeActiveCamera{};
    inputs->gaze_settings = ModelGazeSettings{0.0f, 0.0f, 0.0f, ModelGazeEyeOffset{15.f, 0.f}};
    std::optional<Vec3> auth_dir;
    ModelHumanoidChannels eye_only_channels;
    const auto eye_only_pose =
        evaluate_sampled_model_pose(model, occurrence, samples, identity_matrix, {}, false,
                                    &context, &eye_only_channels, &auth_dir);
    REQUIRE(eye_only_pose);
    CHECK(auth_dir.has_value());
    // activeCamera is at {-1, 0, 1} (-45 deg yaw) + 15 deg eyeOffset -> -30 deg;
    // with horizontal_outer = {90, 1}, lookRight = 30/90 = 1/3.
    CHECK(eye_only_channels.expressions.at("lookRight") == Approx(30.f / 90.f));
    CHECK(eye_only_pose.value().nodes[0].world[0] == Approx(1.0f));

    // target: none with eyeOffsetDeg over neutral (no VRMA lookAt): 15/90 = 1/6.
    inputs->gaze = ModelGazeNone{};
    inputs->gaze_settings =
        ModelGazeSettings{std::nullopt, std::nullopt, std::nullopt, ModelGazeEyeOffset{15.f, 0.f}};
    inputs->humanoid.look_at.reset();
    ModelHumanoidChannels neutral_offset;
    REQUIRE(evaluate_sampled_model_pose(model, occurrence, samples, identity_matrix, {}, false,
                                        &context, &neutral_offset));
    CHECK(neutral_offset.expressions.at("lookLeft") == Approx(15.f / 90.f));

    // target: none with eyeOffsetDeg over VRMA lookAt (15 deg + 15 deg = 30 deg -> 30/90).
    inputs->humanoid.look_at = euler_yxz_degrees({0, 15, 0});
    ModelHumanoidChannels vrma_offset;
    REQUIRE(evaluate_sampled_model_pose(model, occurrence, samples, identity_matrix, {}, false,
                                        &context, &vrma_offset));
    CHECK(vrma_offset.expressions.at("lookLeft") == Approx(30.f / 90.f));
}

TEST_CASE("Explicit non-VRM gaze bindings use settled targets and disposable correction state",
          "[vrm][model-ozz]")
{
    Model model{id<AssetId>("prop"), {.scene = 0}, {}, {}};
    model.playback_catalog = ModelPlaybackCatalog{{}, {}, {true, true, true}};
    model.playback_catalog->parents = std::vector<std::optional<std::uint32_t>>{std::nullopt, 0, 1};
    model.gaze_binding = ModelGazeBinding{2, 1, 0};
    model.gaze = ModelGazeIntent{ModelWorldPointTarget{{1, 0, 1}}, 100};
    auto prepared = std::make_shared<PreparedModel>();
    prepared->scenes = {{"rig", {0}}};
    prepared->nodes.resize(3);
    prepared->nodes[0].children = {1};
    prepared->nodes[1].children = {2};
    for (auto& node : prepared->nodes)
        node.rest_trs = Transform{};
    auto bounds = std::make_shared<std::vector<std::optional<PreparedModelBounds>>>();
    auto input = std::make_shared<ModelPoseInputs>(ModelPoseInputs{prepared, bounds, {}, {}});
    input->ik_evaluator.aim = [](const ModelAimInput& aim) {
        CHECK(aim.target == Vec3{1, 0, 1});
        for (const auto& joint : aim.joints)
            CHECK(joint.has_value());
        return std::optional{
            ModelAimResult{Quaternion{}, Quaternion{}, euler_yxz_degrees({0, 45, 0})}};
    };
    const auto occurrence = StageOccurrenceId::from_number(1);
    StageEvaluationSamples samples;
    samples.model_pose_inputs[occurrence] = input;
    ModelPoseTargetContext targets;
    const ModelDampingSampler damp = [](auto, const auto&, auto value, auto smooth) {
        CHECK(smooth == 100);
        if (std::holds_alternative<Quaternion>(value))
            return ModelDampingValue{Quaternion{}};
        return value;
    };
    targets.damping = &damp;
    const auto authoritative = evaluate_sampled_model_pose(model, occurrence, samples,
                                                           identity_matrix, {}, false, &targets);
    REQUIRE(authoritative);
    CHECK(authoritative.value().nodes.back().world[0] == Approx(std::sqrt(.5f)));
    const auto visual = evaluate_sampled_model_pose(model, occurrence, samples, identity_matrix, {},
                                                    true, &targets);
    REQUIRE(visual);
    CHECK(visual.value().nodes.back().world == identity_matrix);
    model.gaze_binding.reset();
    CHECK_FALSE(evaluate_sampled_model_pose(model, occurrence, samples, identity_matrix, {}, false,
                                            &targets));
}

TEST_CASE(
    "Weighted VRM constraints re-evaluate disposable sources without changing tracked picking",
    "[vrm][model-ozz]")
{
    SpatialDefinitions definitions;
    const auto stage_id = id<StageId>("world");
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    auto prop = node("prop");
    prop.transform.position = {0, 0, -6};
    Model model{id<AssetId>("rig"), {.scene = 0}, {}, {}};
    model.playback_catalog = ModelPlaybackCatalog{{}, {}, {true, true, true}};
    model.playback_catalog->parents = std::vector<std::optional<std::uint32_t>>{std::nullopt, 0, 0};
    model.playback_catalog->gameplay_tracked_ancestors = {0, 2};
    model.node_keys = {{"tracked", 2}};
    InputRegion region{id<InputRegionId>("tracked"), Rect{-.5f, -.5f, 1, 1}};
    region.model_node = 2;
    prop.attachments.emplace_back(region);
    prop.attachments.emplace_back(model);
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::World3D,
                                               {camera, prop},
                                               {{address({"camera"}), ViewportOutput{}}}});
    StageOccurrences occurrences;
    const auto mounted = mount(shell(), "main", "world");
    REQUIRE(occurrences.recompose(definitions, {mounted}));
    const auto& snapshot = occurrences.snapshot();
    const auto occurrence = occurrences.resolve({mounted.key, address({"prop"})})->occurrence;
    auto prepared = std::make_shared<PreparedModel>();
    prepared->scenes = {{"rig", {0}}};
    prepared->nodes.resize(3);
    prepared->nodes[0].children = {1, 2};
    for (auto& n : prepared->nodes)
        n.rest_trs = Transform{};
    prepared->nodes[2].mesh = 0;
    prepared->meshes.resize(1);
    prepared->constraints.push_back(
        {2, 1, ModelConstraintType::Rotation, ModelConstraintAxis::PositiveY, .5f});
    const PreparedModelBounds bounds{{-1, -1, -1}, {1, 1, 1}};
    auto mesh_bounds = std::make_shared<std::vector<std::optional<PreparedModelBounds>>>(1, bounds);
    auto inputs = std::make_shared<ModelPoseInputs>(ModelPoseInputs{prepared, mesh_bounds, {}, {}});
    StageEvaluationSamples samples;
    samples.model_pose_inputs[occurrence] = inputs;
    samples.models[occurrence] = std::make_shared<std::vector<WorldModelPrimitive>>(
        std::vector<WorldModelPrimitive>{{2, 0, 0, identity_matrix, bounds, false}});
    samples.model_motion_replace[occurrence][1].rotation = euler_yxz_degrees({0, 60, 0});
    const auto eval = [&] {
        return evaluate_world_output(snapshot.stages.front(), snapshot.outputs.front(),
                                     {0, 0, 100, 100}, {}, samples);
    };
    const auto baseline = eval();
    REQUIRE(baseline);
    REQUIRE(baseline.value().regions.size() == 1);
    REQUIRE(baseline.value().draws.size() == 1);
    CHECK(baseline.value().regions.front().world[0] ==
          Approx(std::cos(30.f * 3.14159265f / 180.f)));
    samples.controllers[occurrence].model_nodes[1].rotation = euler_yxz_degrees({0, 100, 0});
    const auto visual = eval();
    REQUIRE(visual);
    CHECK(visual.value().regions.front().world == baseline.value().regions.front().world);
    CHECK(visual.value().draws.front().world[0] == Approx(std::cos(50.f * 3.14159265f / 180.f)));
    CHECK(visual.value().draws.front().world != baseline.value().draws.front().world);
    CHECK(eval().value().draws.front().world == visual.value().draws.front().world);
}

TEST_CASE("Model Sockets place a pickable subtree in the authoritative Model pose",
          "[spatial-stage][model-socket]")
{
    const PreparedModelBounds bounds{{-1, -1, -1}, {1, 1, 1}};
    const auto mesh_bounds =
        std::make_shared<std::vector<std::optional<PreparedModelBounds>>>(1, bounds);
    auto prepared = std::make_shared<PreparedModel>();
    prepared->scenes = {{"rig", {0}}};
    prepared->nodes.resize(2);
    prepared->nodes[0].children = {1};
    prepared->nodes[0].rest_trs = Transform{};
    prepared->nodes[0].mesh = 0;
    prepared->meshes.resize(1);
    Transform joint;
    joint.position = {1, 2, 0};
    joint.rotation = euler_yxz_degrees({0, 0, 90});
    prepared->nodes[1].rest_trs = joint;
    prepared->nodes[1].local = *local_matrix(joint);

    const auto rig = [] {
        Model model{id<AssetId>("rig"), {.scene = 0}, {}, {}};
        model.playback_catalog = ModelPlaybackCatalog{{}, {}, {true, true}};
        model.playback_catalog->parents =
            std::vector<std::optional<std::uint32_t>>{std::nullopt, 0};
        model.playback_catalog->socket_nodes = {1};
        model.playback_catalog->gameplay_tracked_ancestors = {0, 1};
        model.node_keys = {{"root", 0}, {"hand", 1}};
        return model;
    };
    const auto socketed = [](std::string name) {
        auto result = node(name.c_str());
        result.model_socket = ModelSocket{ModelSocket::Target::Binding, "hand", 1};
        return result;
    };
    const auto stage_of = [&](std::vector<StageNode> nodes) {
        auto camera = node("camera");
        camera.attachments.emplace_back(Camera{Perspective3D{60, .1f, 100}});
        nodes.insert(nodes.begin(), std::move(camera));
        const auto stage_id = id<StageId>("world");
        SpatialDefinitions result;
        result.stages.emplace(stage_id, Stage{stage_id,
                                              StageSpace::World3D,
                                              std::move(nodes),
                                              {{address({"camera"}), ViewportOutput{}}}});
        return result;
    };
    const auto mounted = mount(shell(), "main", "world");
    const auto recompose_error = [&](const SpatialDefinitions& definitions) {
        StageOccurrences occurrences;
        const auto result = occurrences.recompose(definitions, {mounted});
        return result ? std::string{} : result.error().front().code;
    };

    auto lantern = socketed("lantern");
    lantern.transform.position = {.5f, 0, 0};
    lantern.transform.pivot = {.25f, .25f, 0};
    lantern.transform.scale = {2, 2, 2};
    auto glass = node("glass");
    glass.transform.position = {0, .25f, 0};
    glass.attachments.emplace_back(
        InputRegion{id<InputRegionId>("glass"), Rect{-.25f, -.25f, .5f, .5f}});
    auto owner = node("owner");
    owner.attachments.emplace_back(rig());

    SECTION("placement, picking and a Controller's disposable pose")
    {
        // A mirrored, sheared owner: a nonuniform parent above a turned child.
        auto root = node("root");
        root.transform.scale = {-1, 2, 1};
        owner.transform.position = {0, 0, -8};
        owner.transform.rotation = euler_yxz_degrees({0, 0, 30});
        lantern.children.push_back(glass);
        owner.children.push_back(lantern);
        root.children.push_back(owner);
        StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(stage_of({root}), {mounted}));
        const auto& snapshot = occurrences.snapshot();
        const auto& stage = snapshot.stages.front();
        const auto at = [&](std::initializer_list<const char*> path) {
            return occurrences.resolve({mounted.key, address(path)})->occurrence;
        };
        const auto owner_id = at({"root", "owner"});
        const auto lantern_id = at({"root", "owner", "lantern"});
        const auto glass_id = at({"root", "owner", "lantern", "glass"});
        StageEvaluationSamples samples;
        const auto world_of = [&](const auto& nodes, StageOccurrenceId occurrence) {
            return std::ranges::find(nodes, occurrence, &EvaluatedStageNode::occurrence)
                ->transform.world;
        };
        const auto output = [&] {
            auto result = evaluate_world_output(stage, snapshot.outputs.front(), {0, 0, 100, 100},
                                                {}, samples);
            REQUIRE(result);
            return std::move(result).value();
        };
        // Without pose inputs, resources stay discoverable and nothing takes input.
        CHECK(output().regions.empty());

        samples.model_pose_inputs[owner_id] =
            std::make_shared<ModelPoseInputs>(ModelPoseInputs{prepared, mesh_bounds, {}, {}});
        const auto expected = [&](const Transform& hand) {
            auto world = multiply(*local_matrix(root.transform), *local_matrix(owner.transform));
            world = multiply(world, *local_matrix(hand));
            return multiply(world, *local_matrix(lantern.transform));
        };
        const auto matches = [](const Mat4& a, const Mat4& b) {
            for (std::size_t i = 0; i < a.size(); ++i)
                if (std::abs(a[i] - b[i]) > 1e-4f)
                    return false;
            return true;
        };
        const auto rest = output();
        REQUIRE(rest.regions.size() == 1);
        CHECK(matches(world_of(rest.evaluated_nodes, lantern_id), expected(joint)));
        const auto glass_world = multiply(expected(joint), *local_matrix(glass.transform));
        CHECK(matches(rest.regions.front().world, glass_world));
        CHECK(matches(world_of(rest.evaluated_nodes, glass_id), glass_world));
        const auto settled = evaluate_settled_stage(stage, {}, samples);
        REQUIRE(settled);
        CHECK(world_of(settled.value(), glass_id) == rest.regions.front().world);

        // Motion Tracks move the attachment. Controller bones, easing and springs do not.
        auto moved = joint;
        moved.position = {3, 0, 1};
        samples.model_motion_replace[owner_id][1].position = moved.position;
        const auto animated = output();
        CHECK(matches(world_of(animated.evaluated_nodes, lantern_id), expected(moved)));
        samples.controllers[owner_id].model_nodes[1].position = Vec3{9, 9, 9};
        samples.model_spring_rotations[owner_id][1] = euler_yxz_degrees({0, 45, 0});
        const auto disposable = output();
        CHECK(disposable.regions.front().world == animated.regions.front().world);
        samples.controllers[lantern_id].transform.position = Vec3{5, 0, 0};
        CHECK(output().regions.front().world != animated.regions.front().world);
        const auto logical = evaluate_settled_stage(stage, {}, samples);
        REQUIRE(logical);
        CHECK(world_of(logical.value(), glass_id) == animated.regions.front().world);

        samples.model_motion_replace[owner_id][1].scale = Vec3{0, 1, 1};
        CHECK_FALSE(evaluate_stage(stage, {}, samples));
    }

    SECTION("repeated Compositions stay isolated")
    {
        owner.children.push_back(lantern);
        const auto composition = id<CompositionId>("held");
        auto left = node("left"), right = node("right");
        left.composition = right.composition = composition;
        auto definitions = stage_of({left, right});
        definitions.compositions.emplace(composition, Composition{composition, {owner}});
        StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(definitions, {mounted}));
        StageEvaluationSamples samples;
        std::vector<std::size_t> held;
        const auto& nodes = occurrences.snapshot().stages.front().nodes;
        float offset = 0;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (nodes[i].model_socket)
                held.push_back(i);
            if (nodes[i].key.address.terminal.back().text() != "owner")
                continue;
            samples.model_pose_inputs[nodes[i].occurrence] =
                std::make_shared<ModelPoseInputs>(ModelPoseInputs{prepared, mesh_bounds, {}, {}});
            samples.model_motion_replace[nodes[i].occurrence][1].position = Vec3{offset, 0, 0};
            offset += 10;
        }
        const auto evaluated = evaluate_stage(occurrences.snapshot().stages.front(), {}, samples);
        REQUIRE(evaluated);
        REQUIRE(held.size() == 2);
        CHECK(evaluated.value()[held[1]].transform.world[12] -
                  evaluated.value()[held[0]].transform.world[12] ==
              Approx(10));
    }

    SECTION("chains resolve parent first and stop at eight links")
    {
        const auto chain = [&](std::size_t links) {
            auto result = socketed("link-" + std::to_string(links));
            for (std::size_t i = links; i-- > 0;) {
                auto next = i == 0 ? node("link-0") : socketed("link-" + std::to_string(i));
                next.attachments.emplace_back(rig());
                next.children.push_back(std::move(result));
                result = std::move(next);
            }
            return result;
        };
        StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(stage_of({chain(8)}), {mounted}));
        const auto& stage = occurrences.snapshot().stages.front();
        StageEvaluationSamples samples;
        for (const auto& item : stage.nodes)
            samples.model_pose_inputs[item.occurrence] =
                std::make_shared<ModelPoseInputs>(ModelPoseInputs{prepared, mesh_bounds, {}, {}});
        const auto evaluated = evaluate_stage(stage, {}, samples);
        REQUIRE(evaluated);
        // Eight quarter turns close the loop.
        CHECK(evaluated.value().back().transform.world[0] == Approx(1).margin(1e-4));
        CHECK(evaluated.value().back().transform.world[12] == Approx(0).margin(1e-4));
        CHECK(recompose_error(stage_of({chain(9)})) == "model.socket_depth");
    }

    SECTION("invalid parents and dependencies")
    {
        CHECK(recompose_error(stage_of({lantern})) == "model.socket_parent");
        auto spring = owner;
        std::get<Model>(spring.attachments[0]).playback_catalog->blocked_tracking_nodes = {1};
        spring.children.push_back(lantern);
        CHECK(recompose_error(stage_of({spring})) == "model.socket_target");

        // A Model cannot aim at the Node its own pose carries, nor at any other socket result.
        lantern.children.push_back(glass);
        owner.children.push_back(lantern);
        auto watcher = node("watcher");
        watcher.attachments.emplace_back(rig());
        auto& eyes = std::get<Model>(watcher.attachments[0]);
        eyes.playback_catalog->socket_nodes.clear();
        eyes.playback_catalog->gameplay_tracked_ancestors.clear();
        ModelPlayback gaze;
        REQUIRE(gaze.set_gaze(ModelGazeIntent{
            ModelStageNodeTarget{address({"owner", "lantern", "glass"}), std::nullopt}}));
        StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(stage_of({owner, watcher}), {mounted}));
        const auto rejected =
            occurrences.bind_model_playback({{{mounted.key, address({"watcher"})}, gaze}});
        REQUIRE_FALSE(rejected);
        CHECK(rejected.error().front().code == "model.socket_target");
        const auto aimed = solve_stage_look_at(
            stage_of({owner, watcher}), occurrences.snapshot(), {mounted.key, address({"watcher"})},
            StageTransformChange{.look_at =
                                     StageLookAt{.node = address({"owner", "lantern", "glass"})}});
        REQUIRE_FALSE(aimed);
        CHECK(aimed.error().front().code == "model.socket_target");
    }

    SECTION("cast sockets bind to exact cast identity, apply offset once and suppress cleanly")
    {
        const auto stage_id = id<StageId>("world");
        const auto alice_id = id<StageCastEntryId>("alice");
        const auto bob_id = id<StageCastEntryId>("bob");
        const auto hero_id = id<CharacterId>("hero");
        auto anchor = node("anchor");
        anchor.transform.position = {1, 2, 0};
        auto prop = node("prop");
        prop.model_socket = ModelSocket{ModelSocket::Target::Binding, "hand", 0, alice_id};
        prop.transform.position = {.5f, 0, 0};
        auto hit = node("hit");
        hit.attachments.emplace_back(
            InputRegion{id<InputRegionId>("grip"), Rect{-.25f, -.25f, .5f, .5f}});
        hit.attachments.emplace_back(
            Light{.kind = LightKind::Point, .enabled = true, .color = {1, 1, 1}, .intensity = 2});
        hit.attachments.emplace_back(
            Mesh{.primitive = MeshPrimitive::Box, .size = {.2f, .2f, .2f}});
        prop.children.push_back(hit);
        anchor.children.push_back(prop);

        auto camera = node("camera");
        camera.attachments.emplace_back(Camera{Perspective3D{60, .1f, 100}});

        SpatialDefinitions defs;
        Stage stage{stage_id,
                    StageSpace::World3D,
                    {camera, anchor},
                    {{address({"camera"}), ViewportOutput{}}}};
        stage.cast.push_back(StageCastEntry{alice_id, {id<StageNodeId>("anchor")}, hero_id, {}});
        stage.cast.push_back(StageCastEntry{bob_id, {id<StageNodeId>("anchor")}, hero_id, {}});
        defs.stages.emplace(stage_id, stage);

        // Wrong anchor, omitted cast on shared anchor, and Composition scope are rejected.
        auto wrong_anchor = defs;
        wrong_anchor.stages.at(stage_id).cast[0].node = {id<StageNodeId>("camera")};
        CHECK(recompose_error(wrong_anchor) == "model.socket_cast");
        auto omitted_cast = defs;
        omitted_cast.stages.at(stage_id).nodes[1].children[0].model_socket->cast.reset();
        CHECK(recompose_error(omitted_cast) == "model.socket_parent");

        // Now project Alice and Bob as runtime siblings appended under anchor (after `prop`).
        auto build_projected = [&](bool include_alice, bool alice_visible, bool alice_3d,
                                   const Transform& alice_align, bool include_bob) {
            SpatialDefinitions projected = defs;
            auto& children = projected.stages.at(stage_id).nodes[1].children;
            if (include_alice) {
                auto alice_node = node(stage_cast_model_address(stage_id, stage.cast[0])
                                           .terminal.back()
                                           .text()
                                           .c_str());
                alice_node.transform = alice_align;
                alice_node.visible = alice_visible;
                if (alice_3d)
                    alice_node.attachments.emplace_back(rig());
                children.push_back(std::move(alice_node));
            }
            if (include_bob) {
                auto bob_node = node(stage_cast_model_address(stage_id, stage.cast[1])
                                         .terminal.back()
                                         .text()
                                         .c_str());
                bob_node.transform.position = {10, 0, 0};
                bob_node.attachments.emplace_back(rig());
                children.push_back(std::move(bob_node));
            }
            return projected;
        };

        Transform alice_align;
        alice_align.position = {2, 0, -5};
        alice_align.scale = {2, 2, 2};
        const auto alice_addr = stage_cast_model_address(stage_id, stage.cast[0]);
        const auto bob_addr = stage_cast_model_address(stage_id, stage.cast[1]);

        StageOccurrences occurrences;
        REQUIRE(
            occurrences.recompose(build_projected(true, true, true, alice_align, true), {mounted}));
        const auto alice_occ_1 = occurrences.resolve({mounted.key, alice_addr})->occurrence;
        const auto bob_occ = occurrences.resolve({mounted.key, bob_addr})->occurrence;
        const auto prop_key = StageNodeKey{mounted.key, address({"anchor", "prop"})};
        const auto prop_occ = occurrences.resolve(prop_key)->occurrence;

        // Retain a desired transform override on the child across suppression/return.
        StageDesiredState desired;
        desired[prop_key].position = Vec3{1, 0, 0};

        StageEvaluationSamples samples;
        samples.model_pose_inputs[alice_occ_1] =
            std::make_shared<ModelPoseInputs>(ModelPoseInputs{prepared, mesh_bounds, {}, {}});
        samples.model_pose_inputs[bob_occ] =
            std::make_shared<ModelPoseInputs>(ModelPoseInputs{prepared, mesh_bounds, {}, {}});
        // Move Bob's hand far away so attaching to Bob by mistake is obvious.
        samples.model_motion_replace[bob_occ][1].position = Vec3{99, 0, 0};

        const auto matches = [](const Mat4& a, const Mat4& b) {
            for (std::size_t i = 0; i < a.size(); ++i)
                if (std::abs(a[i] - b[i]) > 1e-4f)
                    return false;
            return true;
        };

        auto eval_frame = [&](const StageOccurrences& occ, const StageEvaluationSamples& s) {
            auto result =
                evaluate_world_output(occ.snapshot().stages.front(), occ.snapshot().outputs.front(),
                                      {0, 0, 100, 100}, desired, s);
            REQUIRE(result);
            return std::move(result).value();
        };

        const auto live = eval_frame(occurrences, samples);
        REQUIRE(live.regions.size() == 1);
        CHECK(live.regions.front().socket_owner == alice_occ_1);
        CHECK_FALSE(live.draws.empty());
        CHECK_FALSE(live.lighting.direct.empty());

        // Profile alignment offset + placement scale must be included exactly once.
        auto expected_prop = multiply(*local_matrix(anchor.transform), *local_matrix(alice_align));
        expected_prop = multiply(expected_prop, *local_matrix(joint));
        Transform prop_local = prop.transform;
        prop_local.position = Vec3{1, 0, 0}; // desired override
        expected_prop = multiply(expected_prop, *local_matrix(prop_local));
        const auto prop_eval =
            std::ranges::find(live.evaluated_nodes, prop_occ, &EvaluatedStageNode::occurrence);
        REQUIRE(prop_eval != live.evaluated_nodes.end());
        CHECK_FALSE(prop_eval->socket_unresolved);
        CHECK(prop_eval->socket_owner == alice_occ_1);
        CHECK(matches(prop_eval->transform.world, expected_prop));

        // Absent Alice (even while Bob shares the anchor): suppressed!
        StageOccurrences absent;
        REQUIRE(
            absent.recompose(build_projected(false, false, false, alice_align, true), {mounted}));
        const auto absent_frame = eval_frame(absent, {});
        CHECK(absent_frame.regions.empty());
        CHECK(absent_frame.draws.empty());
        CHECK(absent_frame.lighting.direct.empty());
        const auto absent_hit = std::ranges::find(
            absent_frame.evaluated_nodes,
            absent.resolve({mounted.key, address({"anchor", "prop", "hit"})})->occurrence,
            &EvaluatedStageNode::occurrence);
        REQUIRE(absent_hit != absent_frame.evaluated_nodes.end());
        CHECK(absent_hit->socket_unresolved);

        // Hidden Alice: suppressed!
        StageOccurrences hidden;
        REQUIRE(hidden.recompose(build_projected(true, false, true, alice_align, true), {mounted}));
        StageEvaluationSamples hidden_samples;
        const auto hidden_alice = hidden.resolve({mounted.key, alice_addr})->occurrence;
        hidden_samples.model_pose_inputs[hidden_alice] =
            std::make_shared<ModelPoseInputs>(ModelPoseInputs{prepared, mesh_bounds, {}, {}});
        const auto hidden_frame = eval_frame(hidden, hidden_samples);
        CHECK(hidden_frame.regions.empty());
        CHECK(hidden_frame.draws.empty());
        CHECK(hidden_frame.lighting.direct.empty());

        // 2D Alice (no Model attachment): suppressed!
        StageOccurrences two_d;
        REQUIRE(two_d.recompose(build_projected(true, true, false, alice_align, true), {mounted}));
        const auto two_d_frame = eval_frame(two_d, {});
        CHECK(two_d_frame.regions.empty());
        CHECK(two_d_frame.draws.empty());
        CHECK(two_d_frame.lighting.direct.empty());

        // Return after suppression: new Alice occurrence ID, desired state retained!
        StageOccurrences returned;
        REQUIRE(
            returned.recompose(build_projected(false, false, false, alice_align, true), {mounted}));
        REQUIRE(
            returned.recompose(build_projected(true, true, true, alice_align, true), {mounted}));
        const auto alice_occ_2 = returned.resolve({mounted.key, alice_addr})->occurrence;
        CHECK(alice_occ_2 != alice_occ_1);
        StageEvaluationSamples return_samples;
        return_samples.model_pose_inputs[alice_occ_2] =
            std::make_shared<ModelPoseInputs>(ModelPoseInputs{prepared, mesh_bounds, {}, {}});
        const auto return_frame = eval_frame(returned, return_samples);
        REQUIRE(return_frame.regions.size() == 1);
        CHECK(return_frame.regions.front().socket_owner == alice_occ_2);
        const auto returned_prop =
            std::ranges::find(return_frame.evaluated_nodes, returned.resolve(prop_key)->occurrence,
                              &EvaluatedStageNode::occurrence);
        REQUIRE(returned_prop != return_frame.evaluated_nodes.end());
        CHECK(matches(returned_prop->transform.world, expected_prop));
    }
}

TEST_CASE("Stage 5 spring sampling modifies draws but never tracked picking", "[vrm][model-ozz]")
{
    SpatialDefinitions definitions;
    const auto stage_id = id<StageId>("world");
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    auto prop = node("prop");
    prop.transform.position = {0, 0, -6};
    Model model{id<AssetId>("spring"), {.scene = 0}, {}, {}};
    model.playback_catalog = ModelPlaybackCatalog{{}, {}, {true, true, true}};
    model.playback_catalog->parents = std::vector<std::optional<std::uint32_t>>{std::nullopt, 0, 1};
    model.playback_catalog->gameplay_tracked_ancestors = {0};
    model.playback_catalog->blocked_tracking_nodes = {1, 2};
    model.node_keys = {{"root", 0}, {"spring", 1}, {"tail", 2}};
    InputRegion region{id<InputRegionId>("tracked"), Rect{-.5f, -.5f, 1, 1}};
    region.model_node = 0;
    prop.attachments.emplace_back(region);
    prop.attachments.emplace_back(model);
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::World3D,
                                               {camera, prop},
                                               {{address({"camera"}), ViewportOutput{}}}});
    StageOccurrences occurrences;
    const auto mounted = mount(shell(), "main", "world");
    REQUIRE(occurrences.recompose(definitions, {mounted}));
    const auto& snapshot = occurrences.snapshot();
    const auto occurrence = occurrences.resolve({mounted.key, address({"prop"})})->occurrence;
    auto prepared = std::make_shared<PreparedModel>();
    prepared->scenes = {{"spring", {0}}};
    prepared->nodes.resize(3);
    prepared->nodes[0].children = {1};
    prepared->nodes[1].children = {2};
    for (auto& n : prepared->nodes)
        n.rest_trs = Transform{};
    prepared->nodes[2].rest_trs->position = {0, -1, 0};
    prepared->nodes[2].local = *local_matrix(*prepared->nodes[2].rest_trs);
    prepared->nodes[2].mesh = 0;
    prepared->meshes.resize(1);
    auto& spring = prepared->spring_bones.emplace().springs.emplace_back();
    spring.joints = {{.node = 1, .stiffness = 0, .drag_force = .5f}, {.node = 2}};
    const PreparedModelBounds bounds{{-.1f, -.1f, -.1f}, {.1f, .1f, .1f}};
    auto mesh_bounds = std::make_shared<std::vector<std::optional<PreparedModelBounds>>>(1, bounds);
    StageEvaluationSamples samples;
    samples.model_pose_inputs[occurrence] =
        std::make_shared<ModelPoseInputs>(ModelPoseInputs{prepared, mesh_bounds, {}, {}});
    samples.models[occurrence] = std::make_shared<std::vector<WorldModelPrimitive>>(
        std::vector<WorldModelPrimitive>{{2, 0, 0, identity_matrix, bounds, false}});
    // A real simulator sees the visual upstream transform, including motion and
    // overrides, but its sampled rotation never enters authoritative picking.
    vrm::SpringSimulation simulation;
    double dt = 0.;
    std::size_t calls = 0;
    ModelSpringSampler sampler = [&](auto id, const PreparedModel& input,
                                     const PreparedModelStaticPose& pose, const Mat4& root) {
        using R = DiagnosticResult<ModelSpringRotations>;
        ++calls;
        CHECK(id == occurrence);
        CHECK(&input == prepared.get());
        CHECK(root[14] == Approx(-6.f));
        std::vector<Transform> dense(3);
        for (const auto& n : pose.nodes) {
            REQUIRE(n.local_trs);
            dense[n.node] = *n.local_trs;
        }
        const auto root_trs = decompose_model_rest_matrix(root);
        REQUIRE(root_trs);
        auto result = simulation.advance(input, dense, dt, {3, 0, 0}, *root_trs);
        REQUIRE(result);
        return R::success({{1, result->local_pose[1].rotation}});
    };
    const auto eval = [&](const ModelSpringSampler* pass) {
        return evaluate_world_output(snapshot.stages.front(), snapshot.outputs.front(),
                                     {0, 0, 100, 100}, {}, samples, nullptr, pass);
    };
    const auto baseline = eval(nullptr);
    REQUIRE(baseline);
    REQUIRE(baseline.value().draws.size() == 1);
    REQUIRE(baseline.value().regions.size() == 1);
    const auto reset = eval(&sampler);
    REQUIRE(reset);
    CHECK(reset.value().draws.front().world == baseline.value().draws.front().world);
    dt = 1. / 60.;
    const auto moved = eval(&sampler);
    REQUIRE(moved);
    CHECK(calls == 2);
    CHECK(moved.value().draws.front().world != baseline.value().draws.front().world);
    CHECK(moved.value().regions.front().world == baseline.value().regions.front().world);
    CHECK(moved.value().model_poses.at(occurrence).nodes.back().world ==
          baseline.value().model_poses.at(occurrence).nodes.back().world);
    dt = 0;
    const auto paused = eval(&sampler);
    REQUIRE(paused);
    CHECK(paused.value().draws.front().world == moved.value().draws.front().world);
    simulation = {};
    const auto restored = eval(&sampler);
    REQUIRE(restored);
    CHECK(restored.value().draws.front().world == baseline.value().draws.front().world);
}

TEST_CASE("Model morph pose composes defaults, clips, overrides, motion and visual-only writes",
          "[model-ozz][spatial-stage]")
{
    const ModelMorphChannel a{0, 0}, b{1, 0};
    Model model{id<AssetId>("prop"), {.scene = 0}, {}, {}};
    model.playback_catalog = ModelPlaybackCatalog{{}, {}, {true, true}};
    model.playback_catalog->morph_channels = {a, b};
    model.playback_catalog->morph_keys = {{"smile", {a, b}}};
    model.morph_weights = {{"smile", .5}};
    const auto occurrence = StageOccurrenceId::from_number(1);
    StageEvaluationSamples samples;
    auto input = std::make_shared<ModelPoseInputs>();
    input->morph_defaults = {{a, 0}, {b, .25f}};
    input->clip_morphs = {{a, .75f}};
    input->visual_clip_morphs = ModelMorphPose{{a, .25f}, {b, .5f}};
    samples.model_pose_inputs[occurrence] = input;
    auto settled = evaluate_sampled_model_morphs(model, occurrence, samples);
    REQUIRE(settled);
    CHECK(settled.value() == ModelMorphPose{{a, .5f}, {b, .5f}});
    input->morph_weights = {{"smile", 1.0}};
    model.playback_catalog->morph_keys.emplace("alias", std::set{a, b});
    MountedStage stage{continuous_stage_mount_key(id<StageId>("stage")), id<StageId>("stage"),
                       StageSpace::World3D};
    stage.nodes.push_back({.key = {stage.key, address({"face"})},
                           .authored = {id<StageId>("stage"), {}},
                           .occurrence = occurrence});
    stage.nodes.front().attachments.push_back(model);
    StageMotionNodeSamples aliased_motion;
    aliased_motion.eval.model_pose_inputs = samples.model_pose_inputs;
    for (const auto& [key, weight] : {std::pair{"smile", 1.}, std::pair{"alias", 2.}}) {
        const MotionChannel channel{{}, MotionProperty::ModelMorphWeight, {}, key};
        const MotionTrackContribution write{&channel, {weight}};
        accumulate_motion_track_sample(stage, occurrence, MotionTrackRefKind::Record,
                                       {MotionBlend::Replace, {&write, 1}}, false, aliased_motion);
    }
    auto aliased = evaluate_sampled_model_morphs(model, occurrence, aliased_motion.eval);
    REQUIRE(aliased);
    CHECK(aliased.value() == ModelMorphPose{{a, 2}, {b, 2}});
    samples.model_morph_motion_replace[occurrence]["smile"] = 2;
    samples.model_morph_motion_additive[occurrence]["smile"] = 3;
    settled = evaluate_sampled_model_morphs(model, occurrence, samples);
    REQUIRE(settled);
    CHECK(settled.value() == ModelMorphPose{{a, 4}, {b, 4}});
    samples.controllers[occurrence].model_clip_morphs = {{a, .1f}};
    auto visual = evaluate_sampled_model_morphs(model, occurrence, samples, true);
    REQUIRE(visual);
    CHECK(visual.value() == ModelMorphPose{{a, .1f}, {b, 4}});
    samples.controllers[occurrence].model_morph_weights["smile"] = -2;
    visual = evaluate_sampled_model_morphs(model, occurrence, samples, true);
    REQUIRE(visual);
    CHECK(visual.value() == ModelMorphPose{{a, -2}, {b, -2}});
    CHECK(evaluate_sampled_model_morphs(model, occurrence, samples).value() == settled.value());
    samples.controllers[occurrence].model_morph_weights["missing"] = 0;
    CHECK_FALSE(evaluate_sampled_model_morphs(model, occurrence, samples, true));

    // Exercise the actual mounted lane resolver and stage-4 accumulator, not
    // only the pose compositor's input maps.
    SpatialDefinitions definitions;
    const auto stage_id = id<StageId>("world");
    auto face = node("face");
    face.attachments.emplace_back(model);
    const MotionChannel channel{{}, MotionProperty::ModelMorphWeight, {}, "smile"};
    MotionTrack motion{id<MotionTrackId>("expression"),
                       1000,
                       {1000, MotionKeyframes{channel, {{0, 0.}, {1000, 8.}}}}};
    face.ambient_motion = motion;
    definitions.stages.emplace(stage_id, Stage{stage_id, StageSpace::World3D, {face}, {}});
    const auto mounted = mount(shell(), "main", "world");
    StageOccurrences occurrences;
    for (const auto blend : {MotionBlend::Replace, MotionBlend::Additive}) {
        definitions.stages.at(stage_id).nodes.front().ambient_motion->blend = blend;
        REQUIRE(occurrences.recompose(definitions, {mounted}));
        const auto& snapshot = occurrences.snapshot();
        const auto& stage = snapshot.stages.front();
        const auto key = occurrences.resolve({mounted.key, address({"face"})})->occurrence;
        for (const auto time : {250, 1000, 125, 250}) {
            auto sampled = sample_static_stage_motion(snapshot, stage, time);
            REQUIRE(sampled);
            auto& eval = sampled.value().eval;
            eval.model_pose_inputs[key] = input;
            const auto pose = evaluate_sampled_model_morphs(model, key, eval);
            REQUIRE(pose);
            const auto expected = static_cast<float>(
                std::min(4., time * .008 + (blend == MotionBlend::Additive ? 1. : 0.)));
            CHECK(pose.value() == ModelMorphPose{{a, expected}, {b, expected}});
        }
    }
}

TEST_CASE("Mounted Model publishes deformed bounds instead of rigid mesh bounds", "[model]")
{
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    auto prop = node("prop");
    prop.transform.position = {1, 0, -6};
    Model model{id<AssetId>("prop"), {.scene = 0}, {}, {}};
    model.playback_catalog = ModelPlaybackCatalog{{}, {}, {true, true}};
    model.playback_catalog->morph_channels = {{0, 0}};
    model.playback_catalog->morph_keys = {{"blink", {{0, 0}}}};
    model.morph_weights = {{"blink", 1}};
    prop.attachments.emplace_back(model);
    source.stages.emplace(stage_id, Stage{stage_id,
                                          StageSpace::World3D,
                                          {camera, prop},
                                          {{address({"camera"}), ViewportOutput{}}}});
    StageOccurrences occurrences;
    const auto mounted = mount(shell(), "main", "world");
    REQUIRE(occurrences.recompose(source, {mounted}));
    const auto& snapshot = occurrences.snapshot();
    const auto key = occurrences.resolve({mounted.key, address({"prop"})})->occurrence;
    auto prepared = std::make_shared<PreparedModel>();
    prepared->scenes = {{"world", {0}}};
    prepared->nodes.resize(2);
    prepared->nodes[0].mesh = 0;
    prepared->nodes[0].skin = 0;
    prepared->nodes[0].children = {1};
    prepared->nodes[1].local = *local_matrix(Transform{.position = {2, 0, 0}});
    prepared->skins = {{"rig", {{1, identity_matrix}}}};
    const PreparedModelBounds rest{{0, 0, 0}, {1, 1, 0}};
    const PreparedModelBounds delta{{0, 0, 0}, {2, 0, 0}};
    prepared->nodes[0].joint_envelopes = {{0, rest, {{0, delta}}}};
    prepared->meshes.resize(1);
    prepared->meshes[0].morph_targets = {{"blink", 0, delta}};
    prepared->meshes[0].primitives.resize(1);
    prepared->meshes[0].primitives[0].has_skin_weights = true;
    auto mesh_bounds = std::make_shared<std::vector<std::optional<PreparedModelBounds>>>(1, rest);
    StageEvaluationSamples samples;
    samples.models[key] = std::make_shared<std::vector<WorldModelPrimitive>>(
        std::vector<WorldModelPrimitive>{{0, 0, 0, identity_matrix, rest, false}});
    auto inputs = std::make_shared<ModelPoseInputs>(ModelPoseInputs{prepared, mesh_bounds, {}, {}});
    inputs->morph_defaults = {{{0, 0}, 0}};
    samples.model_pose_inputs[key] = inputs;
    auto frame = evaluate_world_output(snapshot.stages.front(), snapshot.outputs.front(),
                                       {0, 0, 100, 100}, {}, samples);
    REQUIRE(frame);
    CHECK(frame.value().model_poses.at(key).world_bounds ==
          PreparedModelBounds{{3, 0, -6}, {6, 1, -6}});
    REQUIRE(frame.value().draws.size() == 1);
    const auto& draw = frame.value().draws.front();
    const auto& part = std::get<WorldModelPrimitive>(draw.attachment);
    REQUIRE(part.skin == 0);
    REQUIRE(part.skin_matrices);
    REQUIRE(part.skin_matrices->size() == 1);
    CHECK(part.skin_matrices->front()[12] == 2.f);
    CHECK(draw.world[12] == 1.f);
    CHECK(part.morph_weights.at(0) == 1.f);
    inputs->node_visibility[1] = false;
    const auto hidden_joint = evaluate_world_output(
        snapshot.stages.front(), snapshot.outputs.front(), {0, 0, 100, 100}, {}, samples);
    REQUIRE(hidden_joint);
    REQUIRE(hidden_joint.value().draws.size() == 1);
    const auto& hidden_part =
        std::get<WorldModelPrimitive>(hidden_joint.value().draws.front().attachment);
    REQUIRE(hidden_part.skin_matrices);
    CHECK(*hidden_part.skin_matrices == *part.skin_matrices);
    inputs->node_visibility.clear();
    inputs->visual_clip_morphs = ModelMorphPose{{{0, 0}, 4}};
    samples.controllers[key].model_morph_weights["blink"] = -2;
    auto visual = evaluate_world_output(snapshot.stages.front(), snapshot.outputs.front(),
                                        {0, 0, 100, 100}, {}, samples);
    REQUIRE(visual);
    CHECK(visual.value().model_poses.at(key).world_bounds ==
          frame.value().model_poses.at(key).world_bounds);
    prepared->nodes[0].skin.reset();
    prepared->nodes[0].joint_envelopes.clear();
    prepared->meshes[0].primitives[0].has_skin_weights = false;
    const auto morph_only = evaluate_world_output(snapshot.stages.front(), snapshot.outputs.front(),
                                                  {0, 0, 100, 100}, {}, samples);
    REQUIRE(morph_only);
    const auto& unskinned =
        std::get<WorldModelPrimitive>(morph_only.value().draws.front().attachment);
    CHECK_FALSE(unskinned.skin);
    CHECK(unskinned.bounds == PreparedModelBounds{{-4, 0, 0}, {1, 1, 0}});
}

TEST_CASE("World output evaluates camera, billboards, draw order and occluded ray hits",
          "[spatial]")
{
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    auto target = node("target");
    target.transform.position = {0, 0, -6};
    target.attachments.emplace_back(InputRegion{.id = id<InputRegionId>("click"),
                                                .shape = Rect{-1, -1, 2, 2},
                                                .sample_visual_alpha = true});
    auto wall = node("wall");
    wall.transform.position = {0, 0, -4};
    wall.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Box, .size = {2, 2, 2}});
    auto billboard = node("billboard");
    billboard.transform.position = {0, 0, -8};
    billboard.transform.billboard = Billboard::Full;
    billboard.attachments.emplace_back(
        Visual{.color = Color{1, 1, 1, 1}, .bounds = {-1, -1, 2, 2}});
    source.stages.emplace(stage_id, Stage{stage_id,
                                          StageSpace::World3D,
                                          {camera, target, billboard, wall},
                                          {{address({"camera"}), ViewportOutput{}}}});
    StageOccurrences occurrences;
    const auto mounted = mount(shell(), "main", "world");
    REQUIRE(occurrences.recompose(source, {mounted}));
    const auto evaluate = [&](const StageDesiredState& desired = {}) {
        const auto& snapshot = occurrences.snapshot();
        return evaluate_world_output(snapshot.stages.front(), snapshot.outputs.front(),
                                     {0, 0, 100, 100}, desired);
    };
    auto frame = evaluate();
    REQUIRE(frame);
    REQUIRE(frame.value().draws.size() == 2);
    CHECK(frame.value().draws[0].node ==
          occurrences.resolve({mounted.key, address({"wall"})})->occurrence);
    CHECK(frame.value().draws[1].transparent);
    CHECK_FALSE(
        pick_world_output(frame.value(), {50, 50}, [](auto, const auto&, auto) { return 1.f; }));
    frame = evaluate({{{mounted.key, address({"wall"})}, {.position = Vec3{4, 0, -4}}}});
    REQUIRE(frame);
    CHECK_FALSE(pick_world_output(frame.value(), {50, 50}));
    CHECK_FALSE(
        pick_world_output(frame.value(), {50, 50}, [](auto, const auto&, auto) { return 0.49f; }));
    const auto hit =
        pick_world_output(frame.value(), {50, 50}, [](auto, const auto&, auto) { return 0.5f; });
    REQUIRE(hit);
    CHECK(hit->node == occurrences.resolve({mounted.key, address({"target"})})->occurrence);
    CHECK(hit->world_position == Vec3{0, 0, -6});
    REQUIRE(hit->ray_distance);
    CHECK(*hit->ray_distance == Approx(6));
    REQUIRE(hit->uv);
    CHECK(hit->uv->x == Approx(0.5f));
    CHECK(hit->uv->y == Approx(0.5f));
    frame = evaluate({{{mounted.key, address({"target"})}, {.position = Vec3{0, 0, -21}}},
                      {{mounted.key, address({"wall"})}, {.position = Vec3{4, 0, -4}}}});
    REQUIRE(frame);
    CHECK_FALSE(
        pick_world_output(frame.value(), {50, 50}, [](auto, const auto&, auto) { return 1.f; }));
}

TEST_CASE("Controller samples resolve after motion and feed Canvas and World picking",
          "[stage][controller][spatial]")
{
    for (const auto space : {StageSpace::Canvas2D, StageSpace::World3D}) {
        CAPTURE(static_cast<int>(space));
        const bool canvas = space == StageSpace::Canvas2D;
        SpatialDefinitions source;
        const auto stage_id = id<StageId>("stage");
        auto camera = node("camera");
        if (canvas)
            camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
        else
            camera.attachments.emplace_back(Camera{Orthographic3D{100, 1, 100}});
        auto parent = node("parent");
        parent.transform.position = {4, 0, 0};
        auto child = node("child");
        child.transform.position = {20, 0, canvas ? 0.f : -10.f};
        child.attachments.emplace_back(
            Visual{.color = Color{1, 1, 1, 1}, .bounds = {-2, -2, 4, 4}});
        const auto region = id<InputRegionId>("hit");
        child.attachments.emplace_back(
            InputRegion{.id = region, .shape = Rect{-2, -2, 4, 4}, .admits_input = false});
        parent.children.push_back(child);
        source.stages.emplace(
            stage_id,
            Stage{stage_id, space, {camera, parent}, {{address({"camera"}), ViewportOutput{}}}});
        StageOccurrences occurrences;
        const auto mounted = mount(shell(), "main", "stage");
        REQUIRE(occurrences.recompose(source, {mounted}));
        const StageNodeKey key{mounted.key, address({"parent", "child"})};
        const auto child_occ = occurrences.resolve(key)->occurrence;
        const auto parent_occ = occurrences.resolve({mounted.key, address({"parent"})})->occurrence;
        const auto& snapshot = occurrences.snapshot();
        const auto& stage = snapshot.stages.front();
        const auto& output = snapshot.outputs.front();
        const auto z = canvas ? 0.f : -10.f;
        const StageDesiredState desired{{key, {.position = Vec3{30, 0, z}}}};
        StageEvaluationSamples samples;
        samples.motion_replace[child_occ].position = Vec3{40, 0, z};
        samples.finite[child_occ].position = Vec3{50, 0, z};
        samples.motion_additive[child_occ].position = Vec3{10, 0, 0};
        samples.motion_additive[child_occ].scale = Vec3{2, 2, 1};
        const Vec3 controlled = canvas ? Vec3{46, 50, 0} : Vec3{-4, 0, z};
        samples.controllers[child_occ].transform.position = controlled;
        samples.controllers[child_occ].region_admission[region] = true;
        const auto pose = evaluate_stage(stage, desired, samples);
        REQUIRE(pose);
        const auto& evaluated = pose.value().back().transform;
        CHECK(evaluated.local.position == controlled);
        CHECK(evaluated.local.scale == Vec3{2, 2, 1});
        CHECK(transform_point(evaluated.world, {}) == (canvas ? Vec3{50, 50, 0} : Vec3{0, 0, z}));
        const auto check_output = [&](bool shown, bool admits_input) {
            if (canvas) {
                const auto frame =
                    evaluate_canvas_output(stage, output, {0, 0, 100, 100}, desired, samples);
                REQUIRE(frame);
                CHECK(frame.value().sprites.size() == (shown ? 1 : 0));
                if (shown)
                    CHECK(frame.value().sprites.front().corners[0].x == Approx(46));
                CHECK(pick_canvas_output(frame.value(), {50, 50}).has_value() == admits_input);
                CHECK_FALSE(pick_canvas_output(frame.value(), {60, 50}));
            } else {
                const auto frame =
                    evaluate_world_output(stage, output, {0, 0, 100, 100}, desired, samples);
                REQUIRE(frame);
                CHECK(frame.value().draws.size() == (shown ? 1 : 0));
                if (shown)
                    CHECK(frame.value().draws.front().world[12] == Approx(0));
                CHECK(pick_world_output(frame.value(), {50, 50}).has_value() == admits_input);
                CHECK_FALSE(pick_world_output(frame.value(), {60, 50}));
            }
        };
        check_output(true, true);
        samples.controllers[child_occ].region_admission[region] = false;
        check_output(true, false);
        samples.controllers[child_occ].region_admission[region] = true;
        samples.controllers[parent_occ].visible = false;
        samples.controllers[child_occ].visible = true;
        check_output(false, false);
        samples.controllers[parent_occ].visible = true;
        check_output(true, true);
        CHECK_FALSE(
            std::get<InputRegion>(occurrences.resolve(key)->attachments.back()).admits_input);
    }
}

TEST_CASE("Canonical Interactable visibility includes all committed logical Cameras",
          "[spatial][reachability]")
{
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    auto alternate = node("alternate");
    alternate.transform.position = {100, 0, 0};
    alternate.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    auto target = node("target");
    target.transform.position = {100, 0, -6};
    target.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Box, .size = {2, 2, 2}});
    source.stages.emplace(stage_id,
                          Stage{stage_id,
                                StageSpace::World3D,
                                {camera, alternate, target},
                                {{address({"camera"}), ViewportOutput{{0, 0, .5f, 1}}},
                                 {address({"alternate"}), ViewportOutput{{.5f, 0, .5f, 1}}}}});
    StageOccurrences occurrences;
    const auto mounted = mount(shell(), "main", "world");
    REQUIRE(occurrences.recompose(source, {mounted}));
    const auto instance = id<InteractableInstanceId>("target");
    const StageNodeKey target_key{mounted.key, address({"target"})};
    const StageNodeKey alternate_key{mounted.key, address({"alternate"})};
    occurrences.bind_semantic_bindings(
        {{target_key,
          StageInteractableBinding{
              instance, compiled::RoomPlacementRef{id<RoomId>("room"), id<RoomPlacementId>("slot")},
              std::nullopt}}});
    const auto visible = [&] {
        const auto result =
            canonical_interactable_visible(occurrences.snapshot(), instance, {1920, 1080});
        REQUIRE(result);
        return result.value();
    };
    CHECK(visible());
    REQUIRE(occurrences.bind_desired({{alternate_key, {.position = Vec3{0, 0, 0}}}}));
    CHECK_FALSE(visible());
    StageEvaluationSamples samples;
    samples.motion_replace.emplace(occurrences.resolve(alternate_key)->occurrence,
                                   TransformOverride{.position = Vec3{100, 0, 0}});
    const auto animated =
        canonical_interactable_visible(occurrences.snapshot(), instance, {1920, 1080}, samples);
    REQUIRE(animated);
    CHECK(animated.value());
    REQUIRE(occurrences.bind_desired({{target_key, {.position = Vec3{0, 0, -6}}}}));
    CHECK(visible());
    REQUIRE(occurrences.bind_desired({{target_key, {.position = Vec3{0, 0, -100}}}}));
    CHECK_FALSE(visible());
}

TEST_CASE("Continuous Camera inheritance hands one baseline from Room to Room", "[spatial][camera]")
{
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    auto rig = node("rig");
    rig.transform.rotation = euler_yxz_degrees({0, 90, 0});
    rig.transform.scale = {2, 2, 2};
    auto wide = node("wide");
    wide.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    auto close = wide;
    close.id = id<StageNodeId>("close");
    close.transform.position = {0, 1, 0};
    rig.children = {wide, close};
    Stage authored{
        stage_id, StageSpace::World3D, {rig}, {{address({"rig", "wide"}), ViewportOutput{}}}};
    authored.continuity = StageContinuity::Continuous;
    source.stages.emplace(stage_id, authored);
    const auto key = continuous_stage_mount_key(stage_id);
    const StageNodeKey wide_key{key, address({"rig", "wide"})};
    const StageNodeKey close_key{key, address({"rig", "close"})};
    // Several moved Cameras must not affect which one is the baseline.
    StageDesiredState desired{{wide_key, {.position = Vec3{1, 0, 0}}},
                              {close_key, {.position = Vec3{0, 3, 0}}}};

    StageOccurrences committed;
    InheritedStageCameraState records;
    const PresentationLoweringDraft draft;
    const auto enter = [&](std::uint64_t visit, Vec3 rig_position,
                           std::optional<StageNodeId> camera = std::nullopt, Vec3 scale = {2, 2, 2},
                           std::optional<RoomVisitInstanceId> reset = std::nullopt) {
        const CurrentRoomPresentationOwner owner{RoomVisitInstanceId::from_number(visit),
                                                 id<RoomId>("room")};
        compiled::RoomDefinition room{.identity = {.id = owner.room}};
        RoomStageCatalog catalog{.reference_size = {100, 100}};
        catalog.bind_inputs = [&](Stage& stage) {
            stage.nodes.front().transform.position = rig_position;
            stage.nodes.front().transform.scale = scale;
        };
        RoomStageSource input{.owner = owner,
                              .room = owner.room,
                              .definition = &room,
                              .presentation = draft,
                              .overlays = {},
                              .mounts = {{id<StageMountSlotId>("view"), stage_id, {}, camera}},
                              .continuous_reset = reset,
                              .desired_transforms = &desired,
                              .inherited_cameras = &records,
                              .visit = owner.visit};
        auto next = RoomStageProjection::prepare(committed, catalog, {input}, source);
        if (!next)
            return false;
        committed = std::move(next).value();
        records.insert_or_assign(
            stage_id, InheritedStageCameraRecord{
                          *committed.snapshot().stages.front().inherited_camera, owner.visit});
        return true;
    };
    const auto origin = [&](const StageNodeKey& camera) {
        const auto evaluated = evaluate_stage(committed.snapshot().stages.front(), desired, {}, {});
        REQUIRE(evaluated);
        const auto pose =
            std::ranges::find(evaluated.value(), committed.resolve(camera)->occurrence,
                              &EvaluatedStageNode::occurrence);
        return transform_point(pose->transform.world, {});
    };
    const auto check = [](Vec3 actual, Vec3 expected) {
        CHECK(actual.x == Approx(expected.x).margin(1e-4));
        CHECK(actual.y == Approx(expected.y).margin(1e-4));
        CHECK(actual.z == Approx(expected.z).margin(1e-4));
    };
    const auto offset = [&] { return records.at(stage_id).value.position_offset; };

    REQUIRE(enter(1, {10, 0, 0}));
    CHECK(records.at(stage_id).value == InheritedStageCamera{wide_key.address});
    const auto held = origin(wide_key);

    // A → B → C → A keeps the picture still and returns to no offset.
    REQUIRE(enter(2, {0, 4, 0}));
    check(origin(wide_key), held);
    const auto first_offset = offset();
    REQUIRE(first_offset);
    // Ordinary recomposition in one visit keeps the offset and lets the parent move the Camera.
    REQUIRE(enter(2, {1, 4, 0}));
    CHECK(offset() == first_offset);
    check(origin(wide_key), {held.x + 1, held.y, held.z});
    REQUIRE(enter(2, {0, 4, 0}));
    REQUIRE(enter(3, {-7, 0, 3}, std::nullopt, {1, 3, 1}));
    check(origin(wide_key), held);

    // A singular parent fails without touching the published source.
    const auto before = committed.snapshot();
    CHECK_FALSE(enter(4, {0, 0, 0}, std::nullopt, {0, 1, 1}));
    CHECK(committed.snapshot() == before);
    check(origin(wide_key), held);

    REQUIRE(enter(4, {10, 0, 0}));
    check(origin(wide_key), held);
    if (offset())
        check(*offset(), {});

    // Naming a Camera replaces the baseline and drops the offset. The next Room inherits it.
    REQUIRE(enter(5, {0, 4, 0}));
    REQUIRE(offset());
    REQUIRE(enter(6, {0, 4, 0}, id<StageNodeId>("close")));
    CHECK(records.at(stage_id).value == InheritedStageCamera{close_key.address});
    const auto named = origin(close_key);
    REQUIRE(enter(7, {5, 5, 5}));
    CHECK(records.at(stage_id).value.camera == close_key.address);
    CHECK(committed.snapshot().outputs.front().camera == committed.resolve(close_key)->occurrence);
    check(origin(close_key), named);

    // A reconstructed mount has no predecessor and must restore from the record alone.
    committed = {};
    REQUIRE(enter(7, {5, 5, 5}));
    CHECK(records.at(stage_id).value.camera == close_key.address);
    check(origin(close_key), named);

    // Reset removes the record, so the authored primary Camera is used again.
    records.clear();
    REQUIRE(enter(8, {0, 0, 0}, std::nullopt, {2, 2, 2}, RoomVisitInstanceId::from_number(8)));
    CHECK(records.at(stage_id).value == InheritedStageCamera{wide_key.address});
}

TEST_CASE("An eased lens replaces the native value under the disposable Controller lens",
          "[spatial][camera]")
{
    struct Case {
        CameraProjection projection;
        CameraLens eased;
        StageControllerSample controller;
        float controlled;
    };
    // The Controller zoom of an orthographic Camera multiplies the eased size.
    const std::array cases{
        Case{Canvas2D{}, {CameraLensKind::Zoom, 3}, {.camera_zoom = 2.f}, 2},
        Case{Perspective3D{}, {CameraLensKind::FovDeg, 30}, {.camera_fov = 20.f}, 20},
        Case{Orthographic3D{}, {CameraLensKind::VerticalSize, 6}, {.camera_zoom = 2.f}, 3}};
    for (const auto& item : cases) {
        const bool canvas = std::holds_alternative<Canvas2D>(item.projection);
        SpatialDefinitions source;
        const auto stage_id = id<StageId>("world");
        auto camera = node("camera");
        camera.attachments.emplace_back(Camera{item.projection});
        source.stages.emplace(stage_id, Stage{stage_id,
                                              canvas ? StageSpace::Canvas2D : StageSpace::World3D,
                                              {camera},
                                              {{address({"camera"}), ViewportOutput{}}}});
        StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(source, {mount(shell(), "main", "world")}));
        const auto& stage = occurrences.snapshot().stages.front();
        const auto& output = occurrences.snapshot().outputs.front();
        StageEvaluationSamples samples;
        const auto lens = [&] {
            const auto sampled = sample_camera_lens(stage, output, samples, identity_matrix);
            REQUIRE(sampled);
            return camera_lens(sampled->projection);
        };
        CHECK(lens() == camera_lens(item.projection));
        samples.lens_finite[output.camera] = item.eased;
        CHECK(lens() == item.eased);
        CHECK(stage_acoustic_inputs(samples).lens_finite == samples.lens_finite);
        samples.controllers[output.camera] = item.controller;
        CHECK(lens() == CameraLens{item.eased.kind, item.controlled});
    }
}

TEST_CASE("Inherited Camera offset sits between the desired pose and motion", "[spatial][camera]")
{
    SpatialDefinitions source;
    const auto stage_id = id<StageId>("world");
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Perspective3D{60, 1, 20}});
    source.stages.emplace(
        stage_id,
        Stage{stage_id, StageSpace::World3D, {camera}, {{address({"camera"}), ViewportOutput{}}}});
    const auto mounted = mount(shell(), "main", "world");
    const StageNodeKey key{mounted.key, address({"camera"})};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mounted}));
    REQUIRE(occurrences.bind_inherited_camera(mounted.key, {key.address, Vec3{100, 0, 0}}));
    const auto occurrence = occurrences.resolve(key)->occurrence;
    const StageDesiredState desired{{key, {.position = Vec3{1, 0, 0}}}};
    const auto local_x = [&](const StageEvaluationSamples& samples) {
        const auto evaluated =
            evaluate_stage(occurrences.snapshot().stages.front(), desired, samples);
        REQUIRE(evaluated);
        return evaluated.value().front().transform.local.position.x;
    };
    CHECK(local_x({}) == 101);
    const TransformOverride at_five{.position = Vec3{5, 0, 0}};
    StageEvaluationSamples samples;
    samples.motion_additive[occurrence] = at_five;
    CHECK(local_x(samples) == 106);
    samples.motion_replace[occurrence] = at_five;
    CHECK(local_x(samples) == 10);
    for (const auto layer :
         {&StageEvaluationSamples::finite, &StageEvaluationSamples::disposable}) {
        StageEvaluationSamples replaced;
        (replaced.*layer)[occurrence] = at_five;
        CHECK(local_x(replaced) == 5);
    }
    StageEvaluationSamples controlled;
    controlled.controllers[occurrence].transform = at_five;
    CHECK(local_x(controlled) == 5);
    // An admitted commit consumed the offset; its operation still eases from the source pose.
    StageEvaluationSamples committing;
    committing.inherited_offset_source[occurrence] = {};
    CHECK(local_x(committing) == 1);
}

TEST_CASE("Stage Text uses Canvas projection and World billboard depth order",
          "[spatial][stage-text]")
{
    const StageText text{.content = {InlineText{"Label"}, TextMarkup::Plain},
                         .bounds = {0, 0, 20, 20},
                         .pixels_per_meter = 20};
    SpatialDefinitions source;
    const auto canvas_id = id<StageId>("canvas");
    auto camera = node("camera");
    camera.transform.position = {20, 0, 0};
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    auto parent = node("parent");
    parent.transform.position = {30, 10, 0};
    auto label = node("label");
    label.canvas.zpos = 100;
    label.canvas.zzoom = false;
    label.attachments.emplace_back(text);
    parent.children.push_back(label);
    source.stages.emplace(canvas_id, Stage{canvas_id,
                                           StageSpace::Canvas2D,
                                           {camera, parent},
                                           {{address({"camera"}), ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mount(shell(), "main", "canvas")}));
    const auto& snapshot = occurrences.snapshot();
    const auto canvas = evaluate_canvas_output(snapshot.stages.front(), snapshot.outputs.front(),
                                               {0, 0, 100, 100}, {});
    REQUIRE(canvas);
    REQUIRE(canvas.value().sprites.size() == 1);
    const auto& draw = canvas.value().sprites.front();
    REQUIRE(draw.text == text);
    CHECK(draw.corners[0].x == Approx(35));
    CHECK(draw.corners[0].y == Approx(30));
    CHECK(draw.corners[2].x == Approx(45));
    CHECK(draw.corners[2].y == Approx(40));

    const auto world_id = id<StageId>("world");
    camera.transform.position = {};
    camera.attachments = {Camera{Perspective3D{60, 1, 20}}};
    auto near = label;
    near.transform.position = {0, 0, -4};
    near.transform.billboard = Billboard::Full;
    auto far = node("far");
    far.transform.position = {0, 0, -8};
    far.transform.billboard = Billboard::YAxis;
    far.attachments.emplace_back(text);
    near.canvas = {};
    source.stages.emplace(world_id, Stage{world_id,
                                          StageSpace::World3D,
                                          {camera, near, far},
                                          {{address({"camera"}), ViewportOutput{}}}});
    const auto mounted = mount(shell(), "world", "world");
    REQUIRE(occurrences.recompose(source, {mounted}));
    const auto& world_snapshot = occurrences.snapshot();
    const auto world = evaluate_world_output(world_snapshot.stages.front(),
                                             world_snapshot.outputs.front(), {0, 0, 100, 100}, {});
    REQUIRE(world);
    REQUIRE(world.value().draws.size() == 2);
    CHECK(world.value().draws[0].node ==
          occurrences.resolve({mounted.key, address({"far"})})->occurrence);
    CHECK(world.value().draws[1].node ==
          occurrences.resolve({mounted.key, address({"label"})})->occurrence);
    for (const auto& item : world.value().draws) {
        CHECK(item.transparent);
        CHECK(std::get<StageText>(item.attachment) == text);
        CHECK(std::get<Rect>(item.shape) == Rect{0, -1, 1, 1});
    }
    StageEvaluationSamples world_padding;
    for (const auto& item : world.value().draws)
        world_padding.text_effect_padding.emplace(item.node, 4.0f);
    world_padding.disposable[world.value().draws.front().node].position = Vec3{100, 0, -8};
    const auto padded_world =
        evaluate_world_output(world_snapshot.stages.front(), world_snapshot.outputs.front(),
                              {0, 0, 100, 100}, {}, world_padding);
    REQUIRE(padded_world);
    REQUIRE(padded_world.value().draws.size() == 2);
    for (const auto& item : padded_world.value().draws) {
        const auto shape = std::get<Rect>(item.shape);
        CHECK(shape.x == Approx(-0.2f));
        CHECK(shape.y == Approx(-1.2f));
        CHECK(shape.width == Approx(1.4f));
        CHECK(shape.height == Approx(1.4f));
        CHECK(item.text_culled == (item.node == world.value().draws.front().node));
    }

    // A standalone track's self target must actually own Text; the same
    // preset can be valid on a different occurrence. Inline tracks resolve
    // absolute authored paths within their owning record.
    const auto reveal_id = id<MotionTrackId>("reveal");
    const auto reveal_track = [&](StageNodePath target) {
        return MotionTrack{
            .id = reveal_id,
            .duration_ms = 1000,
            .root =
                MotionSegment{1000,
                              MotionKeyframes{{std::move(target), MotionProperty::TextReveal, {}},
                                              {{0, 0.0}, {1000, 1.0}}}},
            .loop = MotionTrackLoop::Once,
            .blend = MotionBlend::Replace};
    };
    source.motion_tracks.emplace(reveal_id, reveal_track({}));
    auto& world_stage = source.stages.at(world_id);
    world_stage.nodes[1].motion = {
        AmbientMotionEntry{.id = id<AmbientMotionEntryId>("sway"),
                           .track = MotionTrackRef{MotionTrackRefKind::Record, reveal_id}}};
    REQUIRE(FeatureContractGraph::compile(source, {}));
    world_stage.nodes[0].motion = {
        AmbientMotionEntry{.id = id<AmbientMotionEntryId>("sway"),
                           .track = MotionTrackRef{MotionTrackRefKind::Record, reveal_id}}};
    auto invalid = FeatureContractGraph::compile(source, {});
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error().front().code == "motion.text_reveal_target");
    world_stage.nodes[0].motion.clear();
    world_stage.motion_tracks.push_back(reveal_track({id<StageNodeId>("label")}));
    REQUIRE(FeatureContractGraph::compile(source, {}));
    world_stage.motion_tracks.front() = reveal_track({id<StageNodeId>("camera")});
    invalid = FeatureContractGraph::compile(source, {});
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error().front().code == "motion.text_reveal_target");
}

TEST_CASE("Stage output surfaces form an ordered graph after per-output exclusions", "[spatial]")
{
    const auto surface = [](const char* name) { return id<RenderSurfaceId>(name); };
    const auto screen = [&](const char* name, const char* shown) {
        auto result = node(name);
        result.attachments.emplace_back(Visual{.source = std::nullopt,
                                               .material = std::nullopt,
                                               .color = std::nullopt,
                                               .surface = StageSurfaceSource{surface(shown)}});
        return result;
    };
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}}});
    auto wall = node("wall");
    wall.children = {screen("a-screen", "a")};
    const auto stage_id = id<StageId>("room");
    const auto output = [&](const char* name, std::vector<StageNodeAddress> exclude) {
        return StageOutput{address({"camera"}),
                           SurfaceOutput{surface(name), StageSurfaceScale{}, std::move(exclude)}};
    };
    Stage stage{stage_id,
                StageSpace::Canvas2D,
                {camera, wall, screen("b-screen", "b")},
                {{address({"camera"}), ViewportOutput{}},
                 output("b", {address({"b-screen"})}),
                 output("a", {address({"wall"}), address({"b-screen"})})}};
    const auto rejected = [&](const Stage& value) {
        SpatialDefinitions definitions;
        definitions.stages.emplace(stage_id, value);
        const auto result = validate_stage_definition(definitions, value);
        return result ? std::string{} : result.error().front().code;
    };
    REQUIRE(rejected(stage).empty());

    SECTION("producers precede consumers and exclusions only change their own image")
    {
        SpatialDefinitions definitions;
        definitions.stages.emplace(stage_id, stage);
        StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(definitions, {mount(shell(), "main", "room")}));
        const auto& snapshot = occurrences.snapshot();
        REQUIRE(snapshot.outputs.size() == 3);
        CHECK(std::get<SurfaceOutput>(snapshot.outputs[0].target).surface == surface("a"));
        CHECK(std::get<SurfaceOutput>(snapshot.outputs[1].target).surface == surface("b"));
        CHECK(std::holds_alternative<ViewportOutput>(snapshot.outputs[2].target));
        const std::array<std::size_t, 3> draws{0, 1, 2};
        for (std::size_t i = 0; i < draws.size(); ++i) {
            const auto frame = evaluate_canvas_output(snapshot.stages.front(), snapshot.outputs[i],
                                                      {0, 0, 100, 100}, {});
            REQUIRE(frame);
            CHECK(frame.value().sprites.size() == draws[i]);
        }
    }
    SECTION("a missing producer is rejected")
    {
        stage.outputs.pop_back();
        CHECK(rejected(stage) == "spatial.missing_surface_producer");
    }
    SECTION("a duplicate producer is rejected")
    {
        stage.outputs.push_back(stage.outputs.back());
        CHECK(rejected(stage) == "spatial.duplicate_surface_producer");
    }
    SECTION("viewport IDs and surface names share one namespace")
    {
        const auto output_id = [](const char* name) { return id<StageOutputId>(name); };
        const auto key = [&](const std::optional<StageOutputId>& selector) {
            const auto resolved = resolve_stage_output(stage.outputs, selector);
            REQUIRE(resolved);
            return resolved->key;
        };
        stage.outputs[0].id = output_id("view");
        std::get<ViewportOutput>(stage.outputs[0].target).visible = false;
        stage.outputs.push_back({address({"camera"}), ViewportOutput{}});
        stage.outputs.back().id = output_id("inset");
        REQUIRE(rejected(stage).empty());
        // The hidden first viewport has one identity, with or without its ID.
        CHECK(key(std::nullopt) == StageOutputKey{});
        CHECK(key(output_id("view")) == StageOutputKey{});
        CHECK(key(output_id("inset")) == StageOutputKey{output_id("inset")});
        CHECK(key(output_id("a")) == StageOutputKey{output_id("a")});
        CHECK_FALSE(resolve_stage_output(stage.outputs, output_id("missing")));

        auto invalid = stage;
        for (auto& value : invalid.outputs)
            if (value.id)
                value.id = output_id("same");
        CHECK(rejected(invalid) == "spatial.duplicate_output_id");
        invalid = stage;
        for (auto& value : invalid.outputs)
            if (value.id == output_id("inset"))
                value.id = output_id("a");
        CHECK(rejected(invalid) == "spatial.duplicate_output_id");
        invalid = stage;
        for (auto& value : invalid.outputs)
            if (std::holds_alternative<SurfaceOutput>(value.target))
                value.id = output_id("other");
        CHECK(rejected(invalid) == "spatial.surface_output_id");

        std::erase_if(stage.outputs, [](const auto& value) {
            return std::holds_alternative<ViewportOutput>(value.target);
        });
        CHECK_FALSE(resolve_stage_output(stage.outputs, std::nullopt));
    }
    SECTION("a camera that sees its own monitor is rejected, even while the monitor is hidden")
    {
        stage.nodes[1].visible = false;
        std::get<SurfaceOutput>(stage.outputs[2].target).exclude = {address({"b-screen"})};
        CHECK(rejected(stage) == "spatial.surface_feedback");
    }
    SECTION("an indirect cycle is rejected")
    {
        std::get<SurfaceOutput>(stage.outputs[2].target).exclude = {address({"wall"})};
        CHECK(rejected(stage) == "spatial.surface_cycle");
    }
    SECTION("an unknown exclusion is rejected")
    {
        std::get<SurfaceOutput>(stage.outputs[2].target).exclude.push_back(address({"gone"}));
        CHECK(rejected(stage) == "spatial.missing_surface_exclusion");
    }
    SECTION("an invalid size is rejected")
    {
        std::get<SurfaceOutput>(stage.outputs[2].target).size = StageSurfaceScale{2.5};
        CHECK(rejected(stage) == "spatial.invalid_surface_size");
    }
}

TEST_CASE("Sibling Stage surfaces resolve per presentation context", "[spatial]")
{
    const auto show = [](const char* surface, std::optional<const char*> slot, bool mask = false) {
        auto result = node(mask ? "masked" : "screen");
        StageSurfaceSource source{id<RenderSurfaceId>(surface)};
        if (slot)
            source.mount = id<StageMountSlotId>(*slot);
        if (mask) {
            result.attachments.emplace_back(Visual{
                .source = std::nullopt, .material = std::nullopt, .color = Color{1, 1, 1, 1}});
            result.attachments.emplace_back(Compositing{.mask = VisualMask{.source = source}});
        } else
            result.attachments.emplace_back(Visual{.source = std::nullopt,
                                                   .material = std::nullopt,
                                                   .color = std::nullopt,
                                                   .surface = source});
        return result;
    };
    const auto stage = [](const char* name, std::vector<StageNode> nodes, const char* produces) {
        auto camera = node("camera");
        camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}}});
        nodes.insert(nodes.begin(), camera);
        Stage result{id<StageId>(name),
                     StageSpace::Canvas2D,
                     std::move(nodes),
                     {{address({"camera"}), ViewportOutput{}}}};
        if (produces)
            result.outputs.push_back(
                {address({"camera"}), SurfaceOutput{id<RenderSurfaceId>(produces)}});
        return result;
    };
    SpatialDefinitions definitions;
    const auto add = [&](Stage value) {
        const auto key = value.id;
        definitions.stages.insert_or_assign(key, std::move(value));
    };
    add(stage("feed", {}, "image"));
    add(stage("wall", {show("image", "b")}, nullptr));
    const auto producer = [](const StageSnapshot& snapshot, const StageMountKey& consumer,
                             const char* slot) {
        const auto* found =
            stage_surface_mount(snapshot, consumer,
                                StageSurfaceSource{id<RenderSurfaceId>("image"), false, false,
                                                   id<StageMountSlotId>(slot)});
        return found ? std::optional{*found} : std::nullopt;
    };
    const PresentationOwner session =
        SessionPresentationOwner{PresentationSessionId::from_number(1)};

    SECTION("a slot picks one of several mounts of the same Stage")
    {
        const std::vector mounts{mount(shell(), "wall", "wall"), mount(shell(), "a", "feed"),
                                 mount(shell(), "b", "feed")};
        const auto prepared = StageOccurrences{}.prepare(definitions, mounts);
        REQUIRE(prepared);
        const auto& snapshot = prepared.value().snapshot();
        CHECK(snapshot.missing_surfaces.empty());
        CHECK(producer(snapshot, mounts[0].key, "b") == mounts[2].key);
        // Both producers run before the first viewport, which keeps its place in the stack.
        REQUIRE(snapshot.outputs.size() == 5);
        CHECK(std::holds_alternative<SurfaceOutput>(snapshot.outputs[0].target));
        CHECK(std::holds_alternative<SurfaceOutput>(snapshot.outputs[1].target));
        CHECK(snapshot.outputs[2].stage == mounts[0].key);
    }
    SECTION("another owner's slot is not a sibling")
    {
        const std::vector mounts{mount(session, "wall", "wall"), mount(shell(), "b", "feed")};
        const auto prepared = StageOccurrences{}.prepare(definitions, mounts);
        REQUIRE(prepared);
        const auto& snapshot = prepared.value().snapshot();
        REQUIRE(snapshot.missing_surfaces.size() == 1);
        CHECK_FALSE(snapshot.missing_surfaces.front().mask);
        CHECK(missing_surface_diagnostics(snapshot).front().code ==
              "spatial.missing_surface_producer");
        CHECK(
            StageOccurrences{}
                .prepare(definitions, {mount(session, "wall", "wall"), mount(session, "b", "feed")})
                .value()
                .snapshot()
                .missing_surfaces.empty());
    }
    SECTION("a hidden producer is displayed only while a sibling shows it")
    {
        const std::vector mounts{mount(shell(), "wall", "wall"), mount(shell(), "b", "feed"),
                                 mount(shell(), "a", "feed")};
        auto hidden = definitions.stages.at(id<StageId>("feed"));
        std::get<ViewportOutput>(hidden.outputs.front().target).visible = false;
        const auto prepared = StageOccurrences{}.prepare(
            definitions, mounts, {{mounts[1].key, hidden}, {mounts[2].key, hidden}});
        REQUIRE(prepared);
        CHECK(displayed_stage_mounts(prepared.value().snapshot()) ==
              std::set{mounts[0].key, mounts[1].key});
    }
    SECTION("cycles through artwork and masks cross mounts, and exclusions break them")
    {
        add(stage("left", {show("image", "right")}, "image"));
        add(stage("right", {show("image", "left", true)}, "image"));
        const std::vector mounts{mount(shell(), "left", "left"), mount(shell(), "right", "right")};
        // Each Stage is valid alone.
        for (const char* name : {"left", "right"})
            CHECK(validate_stage_definition(definitions, definitions.stages.at(id<StageId>(name))));
        const auto cyclic = StageOccurrences{}.prepare(definitions, mounts);
        REQUIRE_FALSE(cyclic);
        CHECK(cyclic.error().front().code == "spatial.surface_cycle");
        std::get<SurfaceOutput>(definitions.stages.at(id<StageId>("right")).outputs[1].target)
            .exclude = {address({"masked"})};
        const auto broken = StageOccurrences{}.prepare(definitions, mounts);
        REQUIRE(broken);
        CHECK(broken.value().snapshot().outputs.front().stage == mounts[1].key);
    }
    SECTION("a continuous Stage follows the slots of the Room that mounts it")
    {
        definitions.stages.at(id<StageId>("wall")).continuity = StageContinuity::Continuous;
        add(stage("other", {}, "image"));
        const PresentationLoweringDraft draft;
        const auto project = [&](const StageOccurrences& previous, std::uint64_t visit,
                                 const char* feed) {
            const CurrentRoomPresentationOwner owner{RoomVisitInstanceId::from_number(visit),
                                                     id<RoomId>("room")};
            compiled::RoomDefinition room{.identity = {.id = owner.room}};
            const RoomStageCatalog catalog{.reference_size = {100, 100}};
            RoomStageSource source{.owner = owner,
                                   .room = owner.room,
                                   .definition = &room,
                                   .presentation = draft,
                                   .overlays = {},
                                   .mounts = {{id<StageMountSlotId>("view"), id<StageId>("wall")},
                                              {id<StageMountSlotId>("b"), id<StageId>(feed)}}};
            return std::pair{RoomStageProjection::prepare(previous, catalog, {source}, definitions),
                             StageMountKey{owner, id<StageMountSlotId>("b")}};
        };
        const auto wall = continuous_stage_mount_key(id<StageId>("wall"));
        const auto [first, first_feed] = project({}, 1, "feed");
        REQUIRE(first);
        CHECK(producer(first.value().snapshot(), wall, "b") == first_feed);
        const auto [second, second_feed] = project(first.value(), 2, "other");
        REQUIRE(second);
        CHECK(producer(second.value().snapshot(), wall, "b") == second_feed);
        CHECK(producer(first.value().snapshot(), wall, "b") == first_feed);
        const StageNodeKey screen{wall, address({"screen"})};
        CHECK(first.value().resolve(screen)->occurrence ==
              second.value().resolve(screen)->occurrence);
        definitions.stages.at(id<StageId>("other")).outputs.pop_back();
        CHECK_FALSE(project(second.value(), 3, "other").first);
    }
}

TEST_CASE("Stage output surface sizes resolve to bounded physical pixels", "[spatial]")
{
    const auto resolve = [](StageSurfaceSize size, double width, double height,
                            std::uint32_t device = 16384) {
        return resolve_stage_surface_extent(size, width, height, device);
    };
    CHECK(resolve(StageSurfaceScale{}, 1280, 720).value() == StageSurfaceExtent{1280, 720});
    CHECK(resolve(StageSurfaceScale{0.5}, 1281, 721).value() == StageSurfaceExtent{641, 361});
    CHECK(resolve(StageSurfaceScale{0.07}, 100, 100).value() == StageSurfaceExtent{7, 7});
    CHECK(resolve(StageSurfaceScale{0.0001}, 100, 100).value() == StageSurfaceExtent{1, 1});
    // Fixed dimensions ignore the viewport.
    CHECK(resolve(StageSurfaceExtent{8192, 2048}, 10, 10).value() ==
          StageSurfaceExtent{8192, 2048});
    CHECK(resolve(StageSurfaceScale{2}, 4097, 100).error().code == "stage.surface_axis_limit");
    CHECK(resolve(StageSurfaceExtent{2048, 64}, 10, 10, 1024).error().code ==
          "stage.surface_axis_limit");
    CHECK(resolve(StageSurfaceScale{2}, 2049, 2048).error().code == "stage.surface_pixel_limit");
    CHECK(valid_stage_surface_size(StageSurfaceExtent{4096, 4096}));
    CHECK_FALSE(valid_stage_surface_size(StageSurfaceExtent{4097, 4096}));
    CHECK_FALSE(valid_stage_surface_size(StageSurfaceExtent{8193, 1}));
    CHECK_FALSE(valid_stage_surface_size(StageSurfaceExtent{0, 1}));
    CHECK_FALSE(valid_stage_surface_size(StageSurfaceExtent{UINT32_MAX, UINT32_MAX}));
    CHECK_FALSE(valid_stage_surface_size(StageSurfaceScale{0}));
    CHECK_FALSE(
        valid_stage_surface_size(StageSurfaceScale{std::numeric_limits<double>::quiet_NaN()}));
}

TEST_CASE("LayoutSurface panels use same-node plane geometry and mesh UVs", "[spatial]")
{
    auto panel = node("monitor");
    panel.transform.position = {0, 0, -4};
    panel.attachments.emplace_back(LayoutSurface{
        id<LayoutId>("monitor"), id<RenderSurfaceId>("screen"), 512, 256, std::nullopt});
    CHECK_FALSE(validate_stage_node(panel, StageSpace::World3D));
    panel.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Box, .size = {2, 2, 1}});
    CHECK_FALSE(validate_stage_node(panel, StageSpace::World3D));
    std::get<Mesh>(panel.attachments.back()).primitive = MeshPrimitive::Plane;
    CHECK(validate_stage_node(panel, StageSpace::World3D));
    CHECK_FALSE(validate_stage_node(panel, StageSpace::Canvas2D));
    panel.attachments.emplace_back(
        InputRegion{.id = id<InputRegionId>("buttons"), .shape = Rect{0, -1, 1, 2}});

    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Orthographic3D{4, 1, 20}});
    const auto stage_id = id<StageId>("world");
    SpatialDefinitions definitions;
    definitions.stages.emplace(stage_id, Stage{stage_id,
                                               StageSpace::World3D,
                                               {camera, panel},
                                               {{address({"camera"}), ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {mount(shell(), "main", "world")}));
    const auto& snapshot = occurrences.snapshot();
    const auto output = evaluate_world_output(snapshot.stages.front(), snapshot.outputs.front(),
                                              {0, 0, 100, 100}, {});
    REQUIRE(output);
    REQUIRE(output.value().draws.size() == 1);
    REQUIRE(output.value().draws.front().layout_surface);
    CHECK(output.value().draws.front().layout_surface->surface == id<RenderSurfaceId>("screen"));
    CHECK_FALSE(pick_world_output(output.value(), {37.5f, 50}));
    const auto hit = pick_world_output(output.value(), {62.5f, 50});
    REQUIRE(hit);
    REQUIRE(hit->uv);
    CHECK(hit->uv->x == Approx(0.75f));
    CHECK(hit->uv->y == Approx(0.5f));

    // Exact axis and area limits succeed; zero, over-axis and over-area fail.
    auto check_size = [&](std::uint32_t width, std::uint32_t height) {
        auto candidate = panel;
        auto& ls = std::get<LayoutSurface>(candidate.attachments.front());
        ls.width = width;
        ls.height = height;
        return bool(validate_stage_node(candidate, StageSpace::World3D));
    };
    CHECK(check_size(1, 1));
    CHECK(check_size(8192, 2048));
    CHECK(check_size(2048, 8192));
    CHECK_FALSE(check_size(0, 64));
    CHECK_FALSE(check_size(64, 0));
    CHECK_FALSE(check_size(8193, 1));
    CHECK_FALSE(check_size(1, 8193));
    CHECK_FALSE(check_size(8192, 2049));
}

TEST_CASE("Saved Stage keys remap owners and distinguish direct and nested siblings", "[spatial]")
{
    const auto project = scene_project();
    auto state = SessionState::create(project);
    REQUIRE(state);
    const auto& scene = std::get<SceneFrame>(state.value().flow_stack().back());
    const PresentationOwner owner = ScenePresentationOwner{scene.frame_id, scene.scene};
    const auto first = mount(owner, "main", "canvas");
    const auto second = mount(owner, "overlay", "canvas");
    const auto ephemeral = mount(shell(), "shell", "canvas");
    auto source = definitions();
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {first, second, ephemeral}));
    const auto a = address({"direct-a"});
    const auto b = address({"direct-b"});
    const auto c = address({"leaf-a"}, {{"instance-a"}, {"nested"}});
    const auto d = address({"leaf-b"}, {{"instance-a"}, {"nested"}});
    StageDesiredState desired{
        {{first.key, a}, {.position = Vec3{1, 0, 0}}},
        {{first.key, b}, {.position = Vec3{2, 0, 0}}},
        {{first.key, c}, {.position = Vec3{3, 0, 0}}},
        {{first.key, d}, {.position = Vec3{4, 0, 0}}},
        {{second.key, a}, {.position = Vec3{5, 0, 0}}},
        {{ephemeral.key, a}, {.position = Vec3{6, 0, 0}}},
    };
    for (const auto& [key, value] : desired) {
        auto actual_key = key;
        if (std::holds_alternative<ShellPresentationOwner>(key.mount.owner))
            actual_key.mount.owner = state.value().shell_presentation_owner();
        REQUIRE(state.value().set_stage_node_transform(project, actual_key, value));
    }
    const auto old = occurrences.resolve(StageNodeKey{first.key, c})->occurrence;
    auto snapshot = make_save_state(project, state.value());
    REQUIRE(snapshot);
    const auto saved_frame =
        std::get<SavedSceneFrame>(snapshot.value().flow_stack.back()).snapshot_id;
    auto saved =
        save_stage_desired_state(desired, state.value(), {{scene.frame_id.number(), saved_frame}});
    REQUIRE(saved);
    REQUIRE(saved.value().size() == 5);
    CHECK(snapshot.value().stage_desired == saved.value());
    CHECK(saved.value().contains(
        {SavedScenePresentationOwner{saved_frame, scene.scene}, first.key.slot, c}));
    CHECK(saved.value().contains(
        {SavedScenePresentationOwner{saved_frame, scene.scene}, first.key.slot, d}));
    auto encoded = encode_save_state(project, snapshot.value());
    REQUIRE(encoded);
    const auto& records = encoded.value()["presentation"]["stageNodes"];
    REQUIRE(records.size() == 5);
    for (const auto& record : (records).array_range()) {
        CHECK(record.size() == 7);
        CHECK(record["feature"].is_null());
        CHECK(record["motion"].is_null());
        CHECK(record["compositionInputs"].is_null());
        CHECK_FALSE(record.contains("modelPlayback"));
        CHECK_FALSE(record.contains("occurrence"));
        CHECK_FALSE(record.contains("worldMatrix"));
    }
    auto decoded = decode_save_state(project, encoded.value(), "stage-save.json");
    REQUIRE(decoded);
    CHECK(decoded.value().stage_desired == saved.value());

    auto invalid = encoded.value();
    invalid["presentation"]["stageNodes"].push_back(records[0]);
    CHECK_FALSE(decode_save_state_wire(invalid, "duplicate-stage-save.json"));
    invalid = encoded.value();
    invalid["presentation"]["stageNodes"][0]["address"]["terminal"] = jsoncons::json::array();
    CHECK_FALSE(decode_save_state_wire(invalid, "missing-terminal-save.json"));
    invalid = encoded.value();
    invalid["presentation"]["stageNodes"][0]["transform"]["scale"] =
        jsoncons::json::array({0, 1, 1});
    CHECK_FALSE(decode_save_state_wire(invalid, "invalid-transform-save.json"));
    // Generated by the pre-cutover native save codec using scene-program.json.
    std::ifstream old_save(std::string(NOVELTEA_SOURCE_DIR) +
                           "/tests/fixtures/pre-spatial-save.json");
    REQUIRE(old_save.good());
    auto retired = noveltea::core::json_access::parse(old_save).value();

    CHECK_FALSE(decode_save_state_wire(retired, "pre-spatial-save.json"));
    auto incompatible = decode_save_state(project, retired, "pre-spatial-save.json");
    REQUIRE_FALSE(incompatible);
    CHECK(incompatible.error().front().code == "save_codec.contract_mismatch");
    retired["metadata"]["saveContract"] = project.save_contract();
    CHECK_FALSE(decode_save_state(project, retired, "pre-spatial-save.json"));

    auto restored = FlowExecutor::restore_session(project, decoded.value());
    REQUIRE(restored);
    const auto& fresh = std::get<SceneFrame>(restored.value().flow_stack().back());
    const PresentationOwner fresh_owner = ScenePresentationOwner{fresh.frame_id, fresh.scene};
    const auto fresh_first = mount(fresh_owner, "main", "canvas");
    const auto fresh_second = mount(fresh_owner, "overlay", "canvas");
    CHECK(restored.value().stage_desired_state().size() == 5);
    CHECK(restored.value().stage_desired_state().at({fresh_first.key, a}).position->x == 1);
    CHECK(restored.value().stage_desired_state().at({fresh_first.key, b}).position->x == 2);
    CHECK(restored.value().stage_desired_state().at({fresh_first.key, c}).position->x == 3);
    CHECK(restored.value().stage_desired_state().at({fresh_first.key, d}).position->x == 4);
    REQUIRE(occurrences.recompose(source, {}));
    auto& leaves = source.compositions.find(id<CompositionId>("inner"))->second.nodes;
    leaves.erase(leaves.begin());
    REQUIRE(occurrences.recompose(source, {fresh_first, fresh_second}));
    CHECK_FALSE(occurrences.resolve(old));
    const auto rebound = restore_stage_desired_state(saved.value(), occurrences, restored.value(),
                                                     {{saved_frame.value, fresh.frame_id}});
    CHECK(rebound.diagnostics.size() == 1);
    CHECK(rebound.diagnostics.front().code == "spatial.saved_node_missing");
    CHECK(rebound.desired.size() == 4);
    CHECK(rebound.desired.find({fresh_first.key, d})->second.position->x == 4);
    CHECK(rebound.desired.find({fresh_first.key, a})->second.position->x == 1);
    CHECK(rebound.desired.find({fresh_first.key, b})->second.position->x == 2);
    const auto missing = occurrences.bind_desired(restored.value().stage_desired_state());
    REQUIRE(missing);
    REQUIRE(missing.value().size() == 1);
    CHECK(missing.value().front() == StageNodeKey{fresh_first.key, c});
    CHECK(occurrences.snapshot().desired == rebound.desired);
    const auto evaluated = evaluate_stage(occurrences.snapshot().stages.front(),
                                          occurrences.snapshot().desired, {}, {});
    REQUIRE(evaluated);
    const auto* retained = occurrences.resolve(StageNodeKey{fresh_first.key, d});
    REQUIRE(retained);
    const auto node = std::ranges::find_if(evaluated.value(), [&](const auto& value) {
        return value.occurrence == retained->occurrence;
    });
    REQUIRE(node != evaluated.value().end());
    CHECK(transform_point(node->transform.world, {}).x == Approx(4));
    CHECK(rebound.desired.find({fresh_second.key, a})->second.position->x == 5);
}

TEST_CASE("Feature Contract consumers use declared, mounted, predicted and retained roots",
          "[spatial]")
{
    auto source = definitions();
    const auto picture = id<AssetId>("picture");
    const auto mask = id<AssetId>("mask");
    const auto shader_texture = id<AssetId>("shader-texture");
    const auto material = id<MaterialId>("sprite");
    const auto mesh_texture = id<AssetId>("mesh-texture");
    auto& leaf = source.compositions.find(id<CompositionId>("inner"))->second.nodes.front();
    leaf.attachments.emplace_back(
        Visual{compiled::ImageVisual{picture}, compiled::MaterialApplication{material}});
    leaf.attachments.emplace_back(InputRegion{id<InputRegionId>("hit"), Rect{0, 0, 10, 10}, mask});
    FeatureResources resources{{picture, {}},
                               {mask, {}},
                               {material, {shader_texture}},
                               {shader_texture, {}},
                               {mesh_texture, {}}};
    auto graph = FeatureContractGraph::compile(source, resources);
    REQUIRE(graph);
    CHECK(graph.value().required_features().empty());
    auto mesh = node("mesh");
    mesh.attachments.emplace_back(Mesh{MeshPrimitive::Box, mesh_texture});
    const auto world = id<StageId>("world");
    source.stages.emplace(world, Stage{world, StageSpace::World3D, {mesh}, {}});
    graph = FeatureContractGraph::compile(source, resources);
    REQUIRE(graph);
    CHECK(graph.value().required_features() == std::set<std::string>{"spatial-3d"});
    CHECK(graph.value().missing_compiled_features({}) == std::set<std::string>{"spatial-3d"});
    CHECK(graph.value().missing_compiled_features({"spatial-3d", "lua"}).empty());
    CHECK(graph.value().validation().resources.size() == 5);
    CHECK(graph.value().package_inclusion().resources.contains(mesh_texture));
    const std::vector current{mount(shell(), "main", "canvas")};
    const std::vector candidate{mount(shell(), "main", "world")};
    auto mandatory = graph.value().mandatory_readiness(current);
    REQUIRE(mandatory);
    CHECK(mandatory.value().resources.size() == 4);
    CHECK(mandatory.value().resources.contains(shader_texture));
    CHECK(mandatory.value().required_features.empty());
    CHECK_FALSE(mandatory.value().resources.contains(mesh_texture));
    const std::vector predicted{world};
    auto prefetch = graph.value().speculative_prefetch(predicted);
    REQUIRE(prefetch);
    CHECK(prefetch.value().resources == std::set<FeatureResource>{mesh_texture});
    const std::vector<FeatureDependency> demand{material};
    auto demanded = graph.value().runtime_demand(demand);
    REQUIRE(demanded);
    CHECK(demanded.value().resources == std::set<FeatureResource>{material, shader_texture});
    auto resident = graph.value().residency(current, candidate, {});
    REQUIRE(resident);
    CHECK(resident.value().resources.size() == 5);
    auto predecessor = graph.value().residency(candidate, {}, current);
    REQUIRE(predecessor);
    CHECK(predecessor.value().resources == resident.value().resources);

    resources.erase(shader_texture);
    CHECK_FALSE(FeatureContractGraph::compile(source, resources));
}

TEST_CASE("Controller declarations and exact mount allowlists are validated", "[stage][controller]")
{
    auto source = definitions();
    const auto canvas = id<StageId>("canvas");
    auto& stage = source.stages.at(canvas);
    auto& root = stage.nodes.front();
    const auto image = id<AssetId>("image");
    const auto other = id<AssetId>("other");
    const auto texture = id<AssetId>("texture");
    const auto material = id<MaterialId>("mat");
    StageControllerAttachment controller{id<ScriptId>("controller")};
    controller.dependencies.materials.insert(material);
    controller.inferred_dependencies.assets.insert(image);
    controller.requires_spatial_3d = true;
    controller.fixed_step_ms = 16;
    controller.activity_contract = StageActivityContract{
        .outcomes = {{"done", CompositionInputType{CompositionInputKind::Boolean}}}};
    root.attachments.emplace_back(controller);
    stage.nodes[1].attachments.emplace_back(Visual{compiled::ImageVisual{other}});
    FeatureResources resources{{image, {}}, {other, {}}, {material, {texture}}, {texture, {}}};
    auto graph = FeatureContractGraph::compile(source, resources);
    REQUIRE(graph);
    CHECK(graph.value().required_features().contains("spatial-3d"));
    CHECK(graph.value().package_inclusion().resources.contains(other));
    StageOccurrences occurrences;
    const auto mounted = mount(shell(), "main", "canvas");
    REQUIRE(occurrences.recompose(source, {mounted}));
    const auto occurrence = occurrences.resolve({mounted.key, address({"direct-a"})})->occurrence;
    const auto admitted = graph.value().controller_allowlist(occurrences.snapshot(), occurrence);
    REQUIRE(admitted);
    CHECK(admitted.value().admitted == std::set<FeatureDependency>{image, material});
    CHECK(admitted.value().readiness.resources ==
          std::set<FeatureResource>{image, material, texture});
    CHECK(admitted.value().readiness.required_features.contains("spatial-3d"));
    auto& declaration = std::get<StageControllerAttachment>(root.attachments.front());
    declaration.fixed_step_ms = 7;
    CHECK_FALSE(validate_stage_node(root));
    declaration.fixed_step_ms = 250;
    declaration.max_transient_nodes = 2049;
    CHECK_FALSE(validate_stage_node(root));
    declaration.max_transient_nodes = 2048;
    declaration.escape_behavior = StageControllerEscapeBehavior::CancelActivity;
    CHECK_FALSE(validate_stage_node(root));
    declaration.activity_contract->allow_cancel = true;
    CHECK(validate_stage_node(root));
    stage.nodes[1].attachments.emplace_back(declaration);
    CHECK_FALSE(validate_stage_definition(source, stage));
    stage.nodes[1].attachments.pop_back();
    auto& nested = source.compositions.at(id<CompositionId>("inner")).nodes.front();
    nested.attachments.emplace_back(declaration);
    CHECK_FALSE(FeatureContractGraph::compile(source, resources));
    std::get<StageControllerAttachment>(nested.attachments.back()).activity_contract.reset();
    std::get<StageControllerAttachment>(nested.attachments.back()).escape_behavior =
        StageControllerEscapeBehavior::ShellPause;
    CHECK(FeatureContractGraph::compile(source, resources));
    declaration.dependencies.compositions.insert(id<CompositionId>("outer"));
    CHECK_FALSE(FeatureContractGraph::compile(source, resources));
}

TEST_CASE("Reachable explicit Model IK derives both humanoid and Ozz features", "[model][spatial]")
{
    SpatialDefinitions source;
    const auto asset = id<AssetId>("prop");
    const auto external = id<AssetId>("motion");
    const auto stage_id = id<StageId>("world");
    Model model{asset, {.scene = 0}, {}, {}};
    model.playback_catalog = ModelPlaybackCatalog{
        {}, {}, {true, true, true}, std::vector<std::optional<std::uint32_t>>{std::nullopt, 0, 1}};
    auto prop = node("prop");
    prop.attachments.emplace_back(model);
    source.stages.emplace(stage_id, Stage{stage_id, StageSpace::World3D, {prop}, {}});
    const FeatureResources resources{{asset, {}}, {external, {}}};
    const CompositionAssetKinds kinds{{asset, compiled::AssetKind::Model},
                                      {external, compiled::AssetKind::Model}};
    auto compile = [&] { return FeatureContractGraph::compile(source, resources, {}, {}, &kinds); };
    auto graph = compile();
    REQUIRE(graph);
    CHECK_FALSE(graph.value().required_features().contains("model-3d-ozz"));
    CHECK_FALSE(graph.value().required_features().contains("model-3d-vrm"));
    auto& attached = std::get<Model>(source.stages.at(stage_id).nodes[0].attachments[0]);
    attached.ik = {{ModelIkChain{ModelIkNodes{0, 1, 2}, ModelWorldPointTarget{{1, 2, 3}}}}};
    graph = compile();
    REQUIRE(graph);
    CHECK(graph.value().required_features().contains("model-3d-ozz"));
    CHECK(graph.value().required_features().contains("model-3d-vrm"));
    attached.ik.clear();
    // Raw VRM expressions require an admitted rig expression catalogue.
    attached.playback_catalog->vrm_expression_keys = std::set<std::string>{"happy"};
    attached.expression_weights["happy"] = .5;
    graph = compile();
    REQUIRE(graph);
    CHECK_FALSE(graph.value().required_features().contains("model-3d-ozz"));
    CHECK(graph.value().required_features().contains("model-3d-vrm"));
    attached.expression_weights.clear();
    attached.playback_catalog->external_clips[external] = {{1.0, {{0, ModelProperty::Rotation}}}};
    attached.initial_clips = {ModelClipRequest{.clip = 0, .clip_asset = external}};
    graph = compile();
    REQUIRE(graph);
    CHECK(graph.value().required_features().contains("model-3d-ozz"));
    CHECK(graph.value().required_features().contains("model-3d-vrm"));
    CHECK(graph.value().package_inclusion().resources.contains(external));
}

TEST_CASE("Controller Model dependencies remain scoped to their declaring occurrence",
          "[stage][controller][model-controller]")
{
    auto source = definitions();
    auto& stage = source.stages.at(id<StageId>("canvas"));
    const auto model = id<AssetId>("model");
    const auto other = id<AssetId>("other-model");
    const auto image = id<AssetId>("image");
    const auto embedded = id<AssetId>("embedded");
    StageControllerAttachment first{id<ScriptId>("first")};
    first.inferred_dependencies.models.insert(model);
    first.dependencies.assets.insert(image);
    StageControllerAttachment second{id<ScriptId>("second")};
    second.dependencies.models.insert(other);
    stage.nodes[0].attachments.emplace_back(first);
    stage.nodes[1].attachments.emplace_back(second);
    const FeatureResources resources{{model, {embedded}}, {other, {}}, {image, {}}, {embedded, {}}};
    const std::map<AssetId, compiled::AssetKind> kinds{{model, compiled::AssetKind::Model},
                                                       {other, compiled::AssetKind::Model},
                                                       {image, compiled::AssetKind::Image},
                                                       {embedded, compiled::AssetKind::Image}};
    const auto graph = FeatureContractGraph::compile(source, resources, {}, {}, &kinds);
    REQUIRE(graph);
    CHECK(graph.value().required_features().contains("model-3d"));
    CHECK(graph.value().package_inclusion().resources.contains(embedded));
    StageOccurrences occurrences;
    const auto mounted = mount(shell(), "main", "canvas");
    REQUIRE(occurrences.recompose(source, {mounted}));
    const auto a = occurrences.resolve({mounted.key, address({"direct-a"})})->occurrence;
    const auto b = occurrences.resolve({mounted.key, address({"direct-b"})})->occurrence;
    const auto admitted_a = graph.value().controller_allowlist(occurrences.snapshot(), a);
    const auto admitted_b = graph.value().controller_allowlist(occurrences.snapshot(), b);
    REQUIRE(admitted_a);
    REQUIRE(admitted_b);
    CHECK(admitted_a.value().admitted == std::set<FeatureDependency>{model, image});
    CHECK(admitted_a.value().readiness.resources.contains(embedded));
    CHECK(admitted_a.value().readiness.required_features.contains("model-3d"));
    CHECK(admitted_b.value().admitted == std::set<FeatureDependency>{other});
    CHECK_FALSE(admitted_b.value().readiness.resources.contains(embedded));
}

TEST_CASE("Spawned World containment Colliders stay upright", "[stage][controller][collider]")
{
    const auto source = definitions();
    const auto mounted = mount(shell(), "main", "canvas");
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mounted}));
    auto stage = occurrences.snapshot().stages.front();
    stage.space = StageSpace::World3D;
    const auto parent = stage.nodes.front().occurrence;
    auto& tilt = stage.nodes.front().authored_transform.rotation;
    const auto spawn = [&](ColliderRole role) -> std::string {
        auto root = node("spawn");
        root.attachments.emplace_back(
            Collider{id<ColliderId>("area"),
                     {.kind = ColliderShapeKind::Polygon, .points = {{0, 0}, {1, 0}, {0, 1}}},
                     role});
        const auto result = prepare_stage_transient_subtree(source, stage, parent, root, 4);
        return result ? "" : result.error().front().code;
    };
    tilt = {0, 0.6f, 0, 0.8f};
    CHECK(spawn(ColliderRole::Containment) == "");
    tilt = {0.6f, 0, 0, 0.8f};
    CHECK(spawn(ColliderRole::Containment) == "spatial.tilted_containment");
    CHECK(spawn(ColliderRole::Solid) == "");
}

TEST_CASE("Stage Controller transient expansion is bounded and preserves the mounted tree",
          "[stage][controller]")
{
    auto source = definitions();
    const auto mounted = mount(shell(), "main", "canvas");
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mounted}));
    const auto before = occurrences.snapshot();
    const auto& stage = occurrences.snapshot().stages.front();
    const auto parent = stage.nodes.front().occurrence;
    auto composition = node("spawn");
    composition.composition = id<CompositionId>("outer");

    // Instance + nested instance + two expanded leaves, not just one authored root.
    const auto rejected = prepare_stage_transient_subtree(source, stage, parent, composition, 3);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "spatial.node_limit");
    CHECK(occurrences.snapshot() == before);

    const auto accepted = prepare_stage_transient_subtree(source, stage, parent, composition, 4);
    REQUIRE(accepted);
    const auto& nodes = accepted.value().nodes;
    REQUIRE(nodes.size() == 4);
    CHECK(nodes[0].parent == parent);
    CHECK(nodes[1].parent == nodes[0].occurrence);
    CHECK(nodes[2].parent == nodes[1].occurrence);
    CHECK(nodes[3].parent == nodes[1].occurrence);
    for (const auto& transient : nodes) {
        CHECK(transient.transient);
        CHECK_FALSE(occurrences.resolve(transient.occurrence));
        CHECK_FALSE(occurrences.resolve(transient.key));
    }
    const auto again = prepare_stage_transient_subtree(source, stage, parent, composition, 4);
    REQUIRE(again);
    CHECK(again.value().nodes.front().occurrence != nodes.front().occurrence);
    CHECK(again.value().nodes.front().key != nodes.front().key);

    source.compositions.at(id<CompositionId>("inner"))
        .nodes.front()
        .attachments.emplace_back(StageControllerAttachment{id<ScriptId>("nested-controller")});
    const auto nested = prepare_stage_transient_subtree(source, stage, parent, composition, 4);
    REQUIRE_FALSE(nested);
    CHECK(nested.error().front().code == "spatial.transient_controller");
    CHECK(occurrences.snapshot() == before);

    const auto stale =
        prepare_stage_transient_subtree(source, stage, nodes.front().occurrence, node("spawn"), 1);
    REQUIRE_FALSE(stale);
    CHECK(stale.error().front().code == "spatial.stale_node");
}

TEST_CASE("Controller allowlists resolve resource inputs per Composition occurrence",
          "[stage][controller]")
{
    auto source = definitions();
    const auto first = id<AssetId>("first");
    const auto second = id<AssetId>("second");
    const auto unused = id<AssetId>("unused");
    auto& outer = source.compositions.at(id<CompositionId>("outer"));
    outer.contract.inputs.emplace(
        "image",
        CompositionInput{.type = {CompositionInputKind::Asset, {}, {compiled::AssetKind::Image}},
                         .default_value = first});
    outer.nodes.front().attachments.emplace_back(
        StageControllerAttachment{id<ScriptId>("controller")});
    auto& stage = source.stages.at(id<StageId>("canvas"));
    stage.nodes[3].inputs.emplace("image", second);
    const FeatureResources resources{{first, {}}, {second, {}}, {unused, {}}};
    const CompositionAssetKinds kinds{{first, compiled::AssetKind::Image},
                                      {second, compiled::AssetKind::Image},
                                      {unused, compiled::AssetKind::Image}};
    auto graph = FeatureContractGraph::compile(source, resources, {}, {}, &kinds);
    REQUIRE(graph);
    const auto mounted = mount(shell(), "main", "canvas");
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mounted}));
    const auto* a = occurrences.resolve({mounted.key, address({"nested"}, {{"instance-a"}})});
    const auto* b = occurrences.resolve({mounted.key, address({"nested"}, {{"instance-b"}})});
    REQUIRE(a);
    REQUIRE(b);
    const auto a_list = graph.value().controller_allowlist(occurrences.snapshot(), a->occurrence);
    const auto b_list = graph.value().controller_allowlist(occurrences.snapshot(), b->occurrence);
    REQUIRE(a_list);
    REQUIRE(b_list);
    CHECK(a_list.value().admitted == std::set<FeatureDependency>{first});
    CHECK(b_list.value().admitted == std::set<FeatureDependency>{second});
    CHECK(a_list.value().readiness.resources == std::set<FeatureResource>{first});
    CHECK(b_list.value().readiness.resources == std::set<FeatureResource>{second});
}

TEST_CASE("Unreachable Composition cycles and excessive nesting fail static validation",
          "[spatial]")
{
    auto source = definitions();
    const auto unused = id<CompositionId>("unused");
    auto self = node("self");
    self.composition = unused;
    source.compositions.emplace(unused, Composition{unused, {self}});
    auto graph = FeatureContractGraph::compile(source, {});
    REQUIRE_FALSE(graph);
    CHECK(graph.error().front().code == "spatial.composition_cycle");
    source.compositions.erase(unused);
    for (std::size_t i = 0; i < max_composition_depth + 2; ++i) {
        auto key = CompositionId::create("chain-" + std::to_string(i)).value();
        auto next = node("next");
        if (i < max_composition_depth + 1)
            next.composition = CompositionId::create("chain-" + std::to_string(i + 1)).value();
        source.compositions.emplace(key, Composition{key, {next}});
    }
    graph = FeatureContractGraph::compile(source, {});
    REQUIRE_FALSE(graph);
    CHECK(graph.error().front().code == "spatial.composition_depth");
}

TEST_CASE("Feature Contract declared roots admit reusable Motion Track references", "[spatial]")
{
    auto source = definitions();
    const auto track_id = id<MotionTrackId>("bob");
    MotionTrack track{
        track_id, 1000, {1000, MotionOscillate{{}, MotionOscillationKind::Vertical, 2, 1000}}};
    source.motion_tracks.emplace(track_id, track);
    auto graph = FeatureContractGraph::compile(source, {});
    REQUIRE(graph);
    CHECK_FALSE(graph.value().validation().reachable.contains(track_id));
    const std::array roots{track_id};
    graph = FeatureContractGraph::compile(source, {}, roots);
    REQUIRE(graph);
    CHECK(graph.value().validation().reachable.contains(track_id));
    CHECK(graph.value().package_inclusion().reachable.contains(track_id));
    const std::array missing{id<MotionTrackId>("missing")};
    const auto rejected = FeatureContractGraph::compile(source, {}, missing);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "spatial.missing_dependency");

    auto& stage = source.stages.begin()->second;
    std::get<MotionOscillate>(track.root.body).target = address({"direct-a"}).terminal;
    stage.motion_tracks.push_back(track);
    REQUIRE(FeatureContractGraph::compile(source, {}, roots));
    track.id = id<MotionTrackId>("another");
    stage.motion_tracks.push_back(track);
    CHECK(FeatureContractGraph::compile(source, {}));
    stage.motion_tracks.back().id = stage.motion_tracks.front().id;
    CHECK_FALSE(FeatureContractGraph::compile(source, {}));
    stage.motion_tracks.back().id = track.id;
    stage.motion_tracks.back().blend = MotionBlend::Additive;
    CHECK(FeatureContractGraph::compile(source, {}));
    std::get<MotionOscillate>(stage.motion_tracks.back().root.body).target =
        address({"missing"}).terminal;
    CHECK_FALSE(FeatureContractGraph::compile(source, {}));
}

TEST_CASE("Stage output order and Screen UI input policy precede region picking", "[spatial]")
{
    auto source = definitions();
    StageOccurrences occurrences;
    const auto first = mount(shell(), "main", "canvas");
    const auto second = mount(shell(), "overlay", "canvas");
    REQUIRE(occurrences.recompose(source, {first, second}));
    CHECK(pick_stage_output(occurrences.snapshot(), {.5f, .5f}, LayoutInputMode::Normal, false) ==
          1);
    CHECK_FALSE(
        pick_stage_output(occurrences.snapshot(), {.5f, .5f}, LayoutInputMode::Normal, true));
    CHECK_FALSE(pick_stage_output(occurrences.snapshot(), {.5f, .5f},
                                  LayoutInputMode::BlockGameplay, false));
    CHECK_FALSE(
        pick_stage_output(occurrences.snapshot(), {.5f, .5f}, LayoutInputMode::Modal, false));

    const auto handle = occurrences.snapshot().outputs.back().camera;
    const auto region =
        InputRegion{id<InputRegionId>("hit"), Rect{-1, -1, 2, 2}, id<AssetId>("mask"), .5f};
    const SpatialRay ray{{0, 0, 5}, {0, 0, -1}, .1f, 10};
    CHECK_FALSE(pick_input_region(handle, region, ray, identity_matrix, .49f));
    auto hit = pick_input_region(handle, region, ray, identity_matrix, .5f);
    REQUIRE(hit);
    CHECK(hit->ray_distance == 5);
    CHECK_FALSE(pick_world_hit({{hit, 5}, {std::nullopt, 4, true}}));
    CHECK(pick_world_hit({{hit, 5}, {std::nullopt, 6, true}})->node == handle);
    const auto canvas_hit = pick_canvas_region(handle, region, {0, 0}, identity_matrix, 1.0f);
    REQUIRE(canvas_hit);
    CHECK_FALSE(canvas_hit->ray_distance);
    CHECK(canvas_hit->uv->x == Approx(.5));
}

TEST_CASE("Canvas raster crops retain source UV and exclude authored interior edges", "[spatial]")
{
    const auto fit = fit_canvas_raster({100, 100}, {200, 100}, compiled::BackgroundFit::Cover);
    CHECK(fit.bounds == Rect{0, 0, 100, 100});
    CHECK(fit.source_uv == Rect{.25f, 0, .5f, 1});
    const auto contain =
        fit_canvas_raster({100, 100}, {200, 100}, compiled::BackgroundFit::Contain);
    CHECK(contain.bounds == Rect{0, 25, 100, 50});
    CHECK(contain.source_uv == Rect{0, 0, 1, 1});
    const auto occurrence = StageOccurrenceId::from_number(1);
    const InputRegion region{.id = id<InputRegionId>("hit"),
                             .shape = Rect{0, 0, 50, 100},
                             .alpha_mask = std::nullopt,
                             .source_uv = Rect{.25f, 0, .25f, 1},
                             .include_max_x = false};
    const auto hit = pick_canvas_region(occurrence, region, {25, 50}, identity_matrix);
    REQUIRE(hit);
    REQUIRE(hit->uv);
    CHECK(hit->uv->x == Approx(.375));
    CHECK(hit->uv->y == Approx(.5));
    CHECK_FALSE(pick_canvas_region(occurrence, region, {50, 50}, identity_matrix));

    compiled::WorldPresentationSpace space;
    const auto clamped = resolve_canvas_camera_view(space, {{0, 0}, 1, 0});
    CHECK(clamped.center == space.default_view.center);
    const Canvas2D camera{{1920, 1080}, 1};
    const auto center =
        canvas_point(camera, identity_matrix, {0, 0, 1920, 1080}, {960, 540}, 0, true);
    REQUIRE(center);
    CHECK(*center == Vec2{960, 540});
}

TEST_CASE("Headless clickability distinguishes effective coverage from exhausted search",
          "[spatial][clickability]")
{
    const auto node = StageOccurrenceId::from_number(1);
    const auto other = StageOccurrenceId::from_number(2);
    const auto mount_key = mount(shell(), "main", "canvas").key;
    const compiled::ResolvedHotspotTarget target = compiled::InteractionSubject{
        compiled::InteractableInteractionSubject{id<InteractableInstanceId>("target")}};
    CanvasStageOutputFrame frame{mount_key, node, {0, 0, 100, 100}, true, {}, {}};
    InputRegion region{.id = id<InputRegionId>("target"),
                       .shape = Rect{102, 40, 10, 20},
                       .target = target,
                       .hit_tolerance_px = 5};
    frame.regions.push_back({node, region, identity_matrix, identity_matrix});
    StageSnapshot snapshot;
    const auto evaluate = [&](std::size_t budget = 256, bool controller = false) {
        const std::array<SpatialClickabilityFrame, 1> frames{frame};
        return evaluate_spatial_clickability(snapshot, frames, target, controller, budget);
    };
    auto result = evaluate();
    REQUIRE(result.verdict == SpatialClickabilityVerdict::Verified);
    REQUIRE(result.witness);
    CHECK(frame.viewport.contains(*result.witness));
    REQUIRE(pick_canvas_output(frame, *result.witness));
    CHECK(pick_canvas_output(frame, *result.witness)->node == node);

    frame.regions.front().region.shape = Rect{106, 40, 10, 20};
    CHECK(evaluate().verdict == SpatialClickabilityVerdict::ProvenUnreachable);
    frame.regions.front().region.shape = Rect{102, 40, 10, 20};
    InputRegion blocker{.id = id<InputRegionId>("blocker"), .shape = Rect{95, 30, 10, 40}};
    frame.regions.push_back({other, blocker, identity_matrix, identity_matrix});
    CHECK(evaluate().verdict == SpatialClickabilityVerdict::ProvenUnreachable);
    // Exact hits outrank tolerance-only hits even when the latter have priority.
    frame.regions.front().region.input_order = 100;
    CHECK(evaluate().verdict == SpatialClickabilityVerdict::ProvenUnreachable);

    frame.regions.front().region.shape = Rect{10, 10, 80, 80};
    frame.regions.front().region.hit_tolerance_px = 0;
    frame.regions.front().region.input_order = 0;
    frame.regions.back().region.shape = Rect{9, 9, 82, 82};
    frame.regions.back().region.input_order = 1;
    CHECK(evaluate().verdict == SpatialClickabilityVerdict::ProvenUnreachable);
    frame.regions.back().region.shape = Rect{9, 9, 80.99f, 82};
    CHECK(evaluate(1).verdict == SpatialClickabilityVerdict::Inconclusive);
    CHECK(evaluate().verdict == SpatialClickabilityVerdict::Verified);
    // Two overlapping exact blockers form an exhaustive proof even when
    // neither contains the target independently.
    frame.regions.back().region.shape = Rect{9, 9, 42, 82};
    auto second = frame.regions.back();
    second.region.id = id<InputRegionId>("second");
    second.region.shape = Rect{49, 9, 42, 82};
    frame.regions.push_back(second);
    CHECK(evaluate().verdict == SpatialClickabilityVerdict::ProvenUnreachable);
    frame.regions.pop_back();

    frame.regions.back().region.shape = Rect{9, 9, 82, 82};
    frame.regions.back().region.sample_visual_alpha = true;
    CHECK(evaluate().verdict == SpatialClickabilityVerdict::Inconclusive);
    frame.regions.pop_back();
    frame.regions.front().region.sample_visual_alpha = true;
    result = evaluate();
    CHECK(result.verdict == SpatialClickabilityVerdict::Verified);
    CHECK(result.provisional);
    frame.regions.clear();
    CHECK(evaluate().verdict == SpatialClickabilityVerdict::ProvenUnreachable);
    CHECK(evaluate(256, true).verdict == SpatialClickabilityVerdict::Inconclusive);
}

TEST_CASE("Headless clickability respects Session overlay misses and solid coverage",
          "[spatial][clickability]")
{
    const auto node = StageOccurrenceId::from_number(1);
    const auto other = StageOccurrenceId::from_number(2);
    const auto lower = mount(shell(), "room", "canvas").key;
    const auto upper =
        mount(SessionPresentationOwner{PresentationSessionId::from_number(1)}, "overlay", "overlay")
            .key;
    const compiled::ResolvedHotspotTarget target =
        compiled::RoomExitRef{id<RoomId>("room"), id<RoomExitId>("exit")};
    CanvasStageOutputFrame base{lower, node, {0, 0, 100, 100}, true, {}, {}};
    CanvasStageOutputFrame overlay{upper, other, {0, 0, 100, 100}, true, {}, {}};
    base.regions.push_back({node,
                            InputRegion{.id = id<InputRegionId>("exit"),
                                        .shape = Rect{30, 30, 40, 40},
                                        .target = target},
                            identity_matrix, identity_matrix});
    StageSnapshot snapshot;
    snapshot.outputs.push_back({lower, node, ViewportOutput{}});
    snapshot.outputs.push_back({upper, other, ViewportOutput{.miss_pass_through = true}});
    const auto evaluate = [&] {
        const std::array<SpatialClickabilityFrame, 2> frames{base, overlay};
        return evaluate_spatial_clickability(snapshot, frames, target);
    };
    CHECK(evaluate().verdict == SpatialClickabilityVerdict::Verified);
    auto& viewport = std::get<ViewportOutput>(snapshot.outputs.back().target);
    viewport.miss_pass_through = false;
    CHECK(evaluate().verdict == SpatialClickabilityVerdict::ProvenUnreachable);
    viewport.miss_pass_through = true;
    overlay.regions.push_back(
        {other, InputRegion{.id = id<InputRegionId>("cover"), .shape = Rect{20, 20, 60, 60}},
         identity_matrix, identity_matrix});
    CHECK(evaluate().verdict == SpatialClickabilityVerdict::ProvenUnreachable);
    overlay.regions.front().region.sample_visual_alpha = true;
    CHECK(evaluate().verdict == SpatialClickabilityVerdict::Inconclusive);
    overlay.admits_input = false;
    CHECK(evaluate().verdict == SpatialClickabilityVerdict::Verified);
}

TEST_CASE("Headless World clickability proves nearer opaque coverage but not unknown masks",
          "[spatial][clickability]")
{
    const auto node = StageOccurrenceId::from_number(1);
    const auto other = StageOccurrenceId::from_number(2);
    const Rect viewport{0, 0, 100, 100};
    const CameraProjection projection = Perspective3D{60, .1f, 20};
    const auto matrices = camera_matrices(projection, identity_matrix, viewport);
    REQUIRE(matrices);
    WorldStageOutputFrame frame{mount(shell(), "main", "world").key,
                                node,
                                viewport,
                                true,
                                projection,
                                identity_matrix,
                                *matrices,
                                {},
                                {}};
    const compiled::ResolvedHotspotTarget target =
        compiled::InteractionSubject{compiled::FeatureInteractionSubject{
            RoomFeatureRef{id<RoomId>("room"), id<FeatureId>("feature")}}};
    auto world = identity_matrix;
    world[14] = -6;
    frame.regions.push_back({node,
                             InputRegion{.id = id<InputRegionId>("target"),
                                         .shape = InputBox{{-1, -1, -1}, {1, 1, 1}},
                                         .target = target},
                             world});
    StageSnapshot snapshot;
    const auto evaluate = [&] {
        const std::array<SpatialClickabilityFrame, 1> frames{frame};
        return evaluate_spatial_clickability(snapshot, frames, target);
    };
    auto result = evaluate();
    REQUIRE(result.verdict == SpatialClickabilityVerdict::Verified);
    REQUIRE(result.witness);
    REQUIRE(pick_world_output(frame, *result.witness));
    CHECK(pick_world_output(frame, *result.witness)->node == node);
    auto closer = identity_matrix;
    closer[14] = -3;
    frame.draws.push_back({other, 0, Mesh{.primitive = MeshPrimitive::Box}, closer,
                           InputBox{{-2, -2, -.25f}, {2, 2, .25f}}, false});
    CHECK(evaluate().verdict == SpatialClickabilityVerdict::ProvenUnreachable);
    frame.draws.front().transparent = true;
    CHECK(evaluate().verdict == SpatialClickabilityVerdict::Verified);
    frame.draws.clear();
    frame.regions.push_back({other,
                             InputRegion{.id = id<InputRegionId>("mask"),
                                         .shape = Rect{-2, -2, 4, 4},
                                         .sample_visual_alpha = true},
                             closer});
    CHECK(evaluate().verdict == SpatialClickabilityVerdict::Inconclusive);
    frame.regions.pop_back();
    frame.regions.front().world[12] = 100;
    CHECK(evaluate().verdict == SpatialClickabilityVerdict::ProvenUnreachable);
    frame.regions.front().world = world;
    frame.draws.push_back(
        {node, 0,
         Mesh{.primitive = MeshPrimitive::Box,
              .material = compiled::MaterialApplication{id<MaterialId>("custom"), {}, {}}},
         world, InputBox{{-1, -1, -1}, {1, 1, 1}}, true});
    result = evaluate();
    CHECK(result.verdict == SpatialClickabilityVerdict::Verified);
    CHECK(result.provisional);
}

TEST_CASE("Canonical clickability scopes missing-region uncertainty to Controller ancestry",
          "[spatial][clickability]")
{
    SpatialDefinitions source;
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1}});
    auto controller = node("controller");
    controller.attachments.emplace_back(StageControllerAttachment{id<ScriptId>("controller")});
    controller.children.push_back(node("controlled"));
    const auto stage_id = id<StageId>("canvas");
    source.stages.emplace(stage_id, Stage{stage_id,
                                          StageSpace::Canvas2D,
                                          {camera, controller, node("ordinary")},
                                          {{address({"camera"}), ViewportOutput{}}}});
    const auto mounted = mount(shell(), "main", "canvas");
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mounted}));
    const auto controlled = id<InteractableInstanceId>("controlled");
    const auto ordinary = id<InteractableInstanceId>("ordinary");
    occurrences.bind_semantic_bindings(
        {{{mounted.key, address({"controller", "controlled"})},
          StageInteractableBinding{controlled, std::nullopt, std::nullopt}},
         {{mounted.key, address({"ordinary"})},
          StageInteractableBinding{ordinary, std::nullopt, std::nullopt}}});
    const auto evaluate = [&](InteractableInstanceId instance) {
        return canonical_spatial_clickability(
            occurrences.snapshot(),
            compiled::InteractionSubject{compiled::InteractableInteractionSubject{instance}},
            {100, 100});
    };
    REQUIRE(evaluate(controlled));
    CHECK(evaluate(controlled).value().verdict == SpatialClickabilityVerdict::Inconclusive);
    REQUIRE(evaluate(ordinary));
    CHECK(evaluate(ordinary).value().verdict == SpatialClickabilityVerdict::ProvenUnreachable);
}

TEST_CASE("Canvas polygon coverage and logical hit tolerance preserve exact priority",
          "[spatial][input-region]")
{
    const auto occurrence = StageOccurrenceId::from_number(1);
    const auto other = StageOccurrenceId::from_number(2);
    const auto mount_key = mount(shell(), "main", "canvas").key;
    InputRegion triangle{.id = id<InputRegionId>("triangle"),
                         .shape = Rect{0, 0, 100, 100},
                         .polygon = {{0, 0}, {1, 0}, {0, 1}},
                         .hit_tolerance_px = 5};
    CHECK(pick_canvas_region(occurrence, triangle, {20, 20}, identity_matrix));
    CHECK_FALSE(pick_canvas_region(occurrence, triangle, {80, 80}, identity_matrix));

    CanvasStageOutputFrame frame{mount_key, occurrence, {0, 0, 200, 200}, true, {}, {}};
    frame.projection.reference_size = {100, 100};
    auto view = identity_matrix;
    view[0] = view[5] = 2;
    frame.regions.push_back({occurrence, triangle, identity_matrix, view});
    // Camera zoom does not magnify the tolerance measured in project reference pixels.
    CHECK_FALSE(pick_canvas_output(frame, {108, 104}));
    const auto forgiven = pick_canvas_output(frame, {104, 102});
    REQUIRE(forgiven);
    CHECK(forgiven->node == occurrence);
    InputRegion exact{.id = id<InputRegionId>("exact"), .shape = Rect{50, 50, 20, 20}};
    frame.regions.push_back({other, exact, identity_matrix, view});
    const auto winner = pick_canvas_output(frame, {104, 102});
    REQUIRE(winner);
    CHECK(winner->node == other);
    frame.regions.front().region.input_order = 100;
    CHECK(pick_canvas_output(frame, {104, 102})->node == other);
    frame.regions.back().region.shape = Rect{0, 0, 100, 100};
    CHECK(pick_canvas_output(frame, {40, 40})->node == occurrence);
    // Legacy cross-owner precedence remains painter order, not local hotspot priority.
    frame.regions.front().region.legacy_owner_order = true;
    frame.regions.back().region.legacy_owner_order = true;
    frame.regions.back().region.input_order = 200;
    CHECK(pick_canvas_output(frame, {40, 40})->node == occurrence);

    const SpatialRay ray{{0, 0, 5}, {0, 0, -1}, .1f, 20};
    triangle.hit_tolerance_px = 0;
    const auto near_hit = pick_input_region(occurrence, triangle, ray, identity_matrix);
    REQUIRE(near_hit);
    auto far_world = identity_matrix;
    far_world[14] = -2;
    const auto far_hit = pick_input_region(other, frame.regions.back().region, ray, far_world);
    REQUIRE(far_hit);
    CHECK(pick_world_hit({{near_hit, 5}, {far_hit, 7, false, 1}})->node == other);
    CHECK(pick_world_hit({{near_hit, 5}, {far_hit, 7, false, 1}, {std::nullopt, 6, true}})->node ==
          occurrence);

    auto invalid = node("invalid");
    triangle.hit_tolerance_px = -1;
    invalid.attachments.emplace_back(triangle);
    CHECK_FALSE(validate_stage_node(invalid, StageSpace::Canvas2D));
    triangle.hit_tolerance_px = 0;
    triangle.polygon = {{0, 0}, {1, 0}, {2, 1}};
    invalid.attachments.front() = triangle;
    CHECK_FALSE(validate_stage_node(invalid, StageSpace::Canvas2D));
    triangle.polygon = {{0, 0}, {1, 1}, {0, 1}, {1, 0}};
    invalid.attachments.front() = triangle;
    CHECK_FALSE(validate_stage_node(invalid, StageSpace::Canvas2D));
    triangle.polygon = {{0, 0}, {1, 0}, {0, 1}};
    triangle.hit_tolerance_px = max_input_region_hit_tolerance_px + 1;
    invalid.attachments.front() = triangle;
    CHECK_FALSE(validate_stage_node(invalid, StageSpace::Canvas2D));
    triangle.hit_tolerance_px = 5;
    invalid.attachments.front() = triangle;
    CHECK(validate_stage_node(invalid, StageSpace::World3D));
    triangle.sample_visual_alpha = true;
    invalid.attachments.front() = triangle;
    CHECK(validate_stage_node(invalid, StageSpace::Canvas2D));
}

TEST_CASE("Raster tolerance measures covered cropped UV cells rather than whole bounds",
          "[spatial][input-region]")
{
    const auto node = StageOccurrenceId::from_number(1);
    const auto other = StageOccurrenceId::from_number(2);
    const Rect viewport{0, 0, 100, 100};
    InputRegion region{.id = id<InputRegionId>("mask"),
                       .shape = viewport,
                       .alpha_mask = id<AssetId>("mask"),
                       .input_order = 10,
                       .source_uv = {.25f, 0, .5f, 1},
                       .hit_tolerance_px = 4,
                       .mask_mode = InputMaskMode::Indexed,
                       .mask_index = 2};
    const InputRegionRasterSampler raster =
        [](auto, const auto&) -> std::optional<InputRegionRasterCoverage> {
        return InputRegionRasterCoverage{4, 1, [](Vec2 uv) -> std::optional<float> {
                                             return uv.x >= .25f && uv.x < .5f ? std::optional{1.f}
                                                                               : std::nullopt;
                                         }};
    };
    CanvasStageOutputFrame canvas{
        mount(shell(), "main", "canvas").key, node, viewport, true, {}, {}};
    canvas.regions.push_back({node, region, identity_matrix, identity_matrix});
    REQUIRE(pick_canvas_output(canvas, {49, 50}, raster));
    const auto near = pick_canvas_output(canvas, {53, 50}, raster);
    REQUIRE(near);
    CHECK(near->local_position.x == Approx(50));
    CHECK_FALSE(pick_canvas_output(canvas, {55, 50}, raster));
    CHECK_FALSE(pick_canvas_output(canvas, {53, 50}));
    InputRegion exact{.id = id<InputRegionId>("exact"), .shape = Rect{52, 45, 5, 10}};
    canvas.regions.push_back({other, exact, identity_matrix, identity_matrix});
    REQUIRE(pick_canvas_output(canvas, {53, 50}, raster));
    CHECK(pick_canvas_output(canvas, {53, 50}, raster)->node == other);
    canvas.regions.pop_back();
    canvas.regions[0].region.polygon = {{0, 0}, {1, 0}, {0, 1}};
    CHECK_FALSE(pick_canvas_output(canvas, {53, 90}, raster));
    CHECK(pick_canvas_output(canvas, {12, 90}, raster));
    canvas.regions[0].region.polygon = {{0, 0}, {.25f, 0}, {.25f, .75f}, {1, .75f}, {1, 1}, {0, 1}};
    CHECK_FALSE(pick_canvas_output(canvas, {40, 40}, raster));
    CHECK(pick_canvas_output(canvas, {28, 40}, raster));

    // Cropping the authored triangle to its right half must not stretch it
    // back across the visible rectangle. The raster still samples source UV.
    auto& cropped = canvas.regions[0].region;
    cropped.polygon = {{0, 0}, {1, 0}, {0, 1}};
    cropped.polygon_uv = {.5f, 0, .5f, 1};
    CHECK(pick_canvas_output(canvas, {10, 20}, raster));
    CHECK_FALSE(pick_canvas_output(canvas, {10, 75}, raster));
    CHECK(pick_canvas_output(canvas, {10, 47}, raster));
    CHECK_FALSE(pick_canvas_output(canvas, {10, 52}, raster));
    cropped.alpha_mask.reset();
    cropped.mask_mode = InputMaskMode::Alpha;
    cropped.mask_index.reset();
    CHECK(pick_canvas_output(canvas, {10, 47}));
    CHECK_FALSE(pick_canvas_output(canvas, {10, 52}));
    // A concave U cropped above its bridge has two disconnected islands.
    cropped.polygon = {{0, 0},    {.25f, 0}, {.25f, .75f}, {.75f, .75f},
                       {.75f, 0}, {1, 0},    {1, 1},       {0, 1}};
    cropped.polygon_uv = {0, 0, 1, .5f};
    CHECK(pick_canvas_output(canvas, {10, 50}));
    CHECK(pick_canvas_output(canvas, {90, 50}));
    CHECK(pick_canvas_output(canvas, {28, 50}));
    CHECK(pick_canvas_output(canvas, {72, 50}));
    CHECK_FALSE(pick_canvas_output(canvas, {50, 50}));
    // Renderer triangles cover exactly the two islands, including reverse
    // authored winding. Compare interior samples against neutral CPU picking.
    for (bool reverse : {false, true}) {
        if (reverse)
            std::reverse(cropped.polygon.begin(), cropped.polygon.end());
        const auto triangles = input_region_highlight_triangles(cropped);
        REQUIRE(triangles);
        REQUIRE_FALSE(triangles->empty());
        double area = 0;
        for (const auto& t : *triangles)
            area += std::abs(double(t[1].x - t[0].x) * (t[2].y - t[0].y) -
                             double(t[1].y - t[0].y) * (t[2].x - t[0].x)) /
                    2;
        CHECK(area == Approx(.5).margin(1e-6));
        const auto original = cropped.hit_tolerance_px;
        cropped.hit_tolerance_px = 0;
        const auto inside_triangle = [](const std::array<Vec2, 3>& triangle, Vec2 p) {
            const auto cross = [](Vec2 a, Vec2 b, Vec2 c) {
                return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            };
            const auto a = cross(triangle[0], triangle[1], p);
            const auto b = cross(triangle[1], triangle[2], p);
            const auto c = cross(triangle[2], triangle[0], p);
            return (a >= 0 && b >= 0 && c >= 0) || (a <= 0 && b <= 0 && c <= 0);
        };
        for (float y : {.1f, .4f, .9f})
            for (float x : {.1f, .3f, .5f, .7f, .9f})
                CHECK(std::ranges::any_of(*triangles, [&](const auto& t) {
                          return inside_triangle(t, {x, y});
                      }) == pick_canvas_output(canvas, {x * 100, y * 100}).has_value());
        cropped.hit_tolerance_px = original;
    }

    const CameraProjection projection = Orthographic3D{10, .1f, 20};
    const auto matrices = camera_matrices(projection, identity_matrix, viewport);
    REQUIRE(matrices);
    WorldStageOutputFrame world{mount(shell(), "main", "world").key,
                                node,
                                viewport,
                                true,
                                projection,
                                identity_matrix,
                                *matrices,
                                {},
                                {}};
    auto transform = identity_matrix;
    transform[14] = -6;
    region.shape = Rect{-1, -1, 2, 2};
    world.regions.push_back({node, region, transform});
    const auto world_near = pick_world_output(world, {53, 50}, raster);
    REQUIRE(world_near);
    CHECK(world_near->local_position.x == Approx(0).margin(1e-5));
    CHECK_FALSE(pick_world_output(world, {55, 50}, raster));
    auto blocker = transform;
    blocker[14] = -3;
    world.draws.push_back(
        {other, 0, Mesh{.primitive = MeshPrimitive::Plane}, blocker, Rect{.2f, -.5f, 1, 1}, false});
    CHECK_FALSE(pick_world_output(world, {53, 50}, raster));
}

TEST_CASE("Minified Input Region raster lookup prunes exact empty and distant blocks",
          "[spatial][input-region]")
{
    constexpr std::uint32_t size = 4096;
    const auto node = StageOccurrenceId::from_number(1);
    const Rect viewport{0, 0, 100, 100};
    InputRegion region{.id = id<InputRegionId>("mask"),
                       .shape = Rect{46, 46, 8, 8},
                       .alpha_mask = id<AssetId>("mask"),
                       .hit_tolerance_px = 4,
                       .mask_mode = InputMaskMode::Indexed,
                       .mask_index = 2};
    CanvasStageOutputFrame canvas{
        mount(shell(), "main", "canvas").key, node, viewport, true, {}, {}};
    canvas.regions.push_back({node, region, identity_matrix, identity_matrix});
    std::size_t samples = 0, blocks = 0;
    bool checkerboard = false, empty = false, sparse = false;
    const InputRegionRasterSampler raster =
        [&](auto, const auto&) -> std::optional<InputRegionRasterCoverage> {
        return InputRegionRasterCoverage{
            size, size,
            [&](Vec2 uv) -> std::optional<float> {
                ++samples;
                const auto x = std::min(size - 1, static_cast<std::uint32_t>(uv.x * size));
                const auto y = std::min(size - 1, static_cast<std::uint32_t>(uv.y * size));
                if (sparse)
                    return x == size / 2 - 1 && y == size / 2 ? std::optional{1.f} : std::nullopt;
                return !empty && x < size / 2 && (!checkerboard || (x + y) % 2 == 0)
                           ? std::optional{1.f}
                           : std::nullopt;
            },
            [&](auto x, auto y, auto side) -> std::optional<bool> {
                ++blocks;
                if (sparse) {
                    const bool contains = x <= size / 2 - 1 && x + side > size / 2 - 1 &&
                                          y <= size / 2 && y + side > size / 2;
                    return contains ? std::nullopt : std::optional{false};
                }
                if (empty || x >= size / 2)
                    return false;
                if (!checkerboard && x + side <= size / 2)
                    return true;
                return std::nullopt;
            }};
    };
    for (const bool mixed : {false, true}) {
        checkerboard = mixed;
        samples = blocks = 0;
        const auto hit = pick_canvas_output(canvas, {53, 50}, raster);
        REQUIRE(hit);
        CHECK(hit->local_position.x == Approx(50).margin(.003));
        CHECK(samples < 4096);
        CHECK(blocks < 4096);
        CHECK_FALSE(pick_canvas_output(canvas, {55, 50}, raster));
    }
    empty = true;
    samples = blocks = 0;
    CHECK_FALSE(pick_canvas_output(canvas, {50, 50}, raster));
    CHECK(samples == 1);
    CHECK(blocks == 1);
    empty = checkerboard = false;
    sparse = true;
    samples = blocks = 0;
    const auto sparse_hit = pick_canvas_output(canvas, {53, 50}, raster);
    REQUIRE(sparse_hit);
    CHECK(sparse_hit->local_position.x == Approx(50).margin(.003));
    CHECK(samples <= 257);
    CHECK(blocks < 64);
    sparse = false;
    const CameraProjection projection = Orthographic3D{10, .1f, 20};
    const auto matrices = camera_matrices(projection, identity_matrix, viewport);
    REQUIRE(matrices);
    WorldStageOutputFrame world{mount(shell(), "main", "world").key,
                                node,
                                viewport,
                                true,
                                projection,
                                identity_matrix,
                                *matrices,
                                {},
                                {}};
    auto transform = identity_matrix;
    transform[14] = -6;
    region.shape = Rect{-.4f, -.4f, .8f, .8f};
    world.regions.push_back({node, region, transform});
    samples = blocks = 0;
    const auto hit = pick_world_output(world, {53, 50}, raster);
    REQUIRE(hit);
    CHECK(hit->local_position.x == Approx(0).margin(1e-5));
    CHECK(samples < 4096);
    CHECK(blocks < 4096);
    CHECK_FALSE(pick_world_output(world, {55, 50}, raster));
    auto blocker = transform;
    blocker[14] = -3;
    world.draws.push_back({StageOccurrenceId::from_number(2), 0,
                           Mesh{.primitive = MeshPrimitive::Plane}, blocker,
                           Rect{.2f, -.5f, .4f, 1}, false});
    CHECK_FALSE(pick_world_output(world, {53, 50}, raster));
}

TEST_CASE("World planar hit tolerance respects projected edges and opaque occlusion",
          "[spatial][input-region]")
{
    const auto occurrence = StageOccurrenceId::from_number(1);
    const auto other = StageOccurrenceId::from_number(2);
    const Rect viewport{0, 0, 100, 100};
    const CameraProjection projection = Orthographic3D{10, .1f, 20};
    const auto matrices = camera_matrices(projection, identity_matrix, viewport);
    REQUIRE(matrices);
    WorldStageOutputFrame frame{mount(shell(), "main", "world").key,
                                occurrence,
                                viewport,
                                true,
                                projection,
                                identity_matrix,
                                *matrices,
                                {},
                                {}};
    auto world = identity_matrix;
    world[14] = -6;
    const InputRegion region{.id = id<InputRegionId>("plane"),
                             .shape = Rect{-1, -1, 2, 2},
                             .input_order = 100,
                             .hit_tolerance_px = 4};
    frame.regions.push_back({occurrence, region, world});
    CHECK_FALSE(pick_world_output(frame, {65, 50}));
    const auto forgiven = pick_world_output(frame, {63, 50});
    REQUIRE(forgiven);
    CHECK(forgiven->node == occurrence);
    CHECK(forgiven->local_position.x == Approx(1));
    REQUIRE(forgiven->uv);
    CHECK(forgiven->uv->x == Approx(1));
    REQUIRE(forgiven->ray_distance);
    CHECK(*forgiven->ray_distance == Approx(6));
    REQUIRE(forgiven->surface_normal);
    CHECK(*forgiven->surface_normal == Vec3{0, 0, 1});

    auto far = world;
    far[14] = -7;
    const InputRegion exact{.id = id<InputRegionId>("exact"), .shape = Rect{1, -1, 2, 2}};
    frame.regions.push_back({other, exact, far});
    const auto winner = pick_world_output(frame, {63, 50});
    REQUIRE(winner);
    CHECK(winner->node == other);
    frame.regions.pop_back();
    auto wall = world;
    wall[14] = -3;
    // An opaque mesh covering the pointer but not the original region edge still blocks.
    frame.draws.push_back(
        {other, 0, Mesh{.primitive = MeshPrimitive::Plane}, wall, Rect{1.2f, -1, 1, 2}, false});
    CHECK_FALSE(pick_world_output(frame, {63, 50}));
    // An opaque mesh covering the nearest exact point blocks the fallback as well.
    frame.draws.back().shape = Rect{.9f, -.5f, .2f, 1};
    CHECK_FALSE(pick_world_output(frame, {63, 50}));
    frame.draws.back().transparent = true;
    CHECK(pick_world_output(frame, {63, 50}));
}

TEST_CASE("Canvas painter and World depth order are explicit and deterministic", "[spatial]")
{
    const std::vector<StageDrawItem> draws{
        {{PresentationPlane::WorldContent, 5}, 12, true},
        {{PresentationPlane::WorldBackground, 9}, 3, false},
        {{PresentationPlane::WorldContent, 1}, 8, false, Billboard::YAxis},
        {{PresentationPlane::WorldContent, 1}, 8, true},
    };
    auto canvas = stage_draw_order(StageSpace::Canvas2D, draws);
    REQUIRE(canvas);
    CHECK(canvas.value() == std::vector<std::size_t>{1, 2, 3, 0});
    auto world = stage_draw_order(StageSpace::World3D, draws);
    REQUIRE(world);
    CHECK(world.value() == std::vector<std::size_t>{1, 0, 2, 3});
}

TEST_CASE("Canvas drops sample coverage and depth in Stage-root coordinates", "[spatial][drop]")
{
    const auto coverage = id<AssetId>("coverage");
    const auto depth = id<AssetId>("depth");
    const std::array<std::uint8_t, 2> coverage_texels{0, 255};
    const std::array<std::uint8_t, 2> depth_texels{0, 128};
    const DropMaskLookup masks = [&](const AssetId& asset,
                                     bool luminance) -> std::optional<DropMaskView> {
        if (asset == coverage && !luminance)
            return DropMaskView{2, 1, coverage_texels};
        if (asset == depth && luminance)
            return DropMaskView{2, 1, depth_texels};
        return std::nullopt;
    };
    const DropSurface surface{
        CanvasDropRegion{{{0, 0, 100, 50}, {}, coverage},
                         DropDepthMask{depth, .5f, 1.5f, std::array<std::int32_t, 2>{10, 20},
                                       std::array<float, 2>{0, 100}}}};
    auto parent = local_matrix(
        Transform{.position = {100, 200, 0}, .rotation = euler_yxz_degrees({0, 0, 90})});
    auto child = local_matrix(Transform{.position = {5, 10, 0}, .scale = {2, 3, 1}});
    REQUIRE(parent);
    REQUIRE(child);
    const auto matrix = multiply(*parent, *child);
    constexpr std::uint64_t seed = 421;
    const auto rejected =
        sample_drop_surface(surface, matrix, {}, seed, masks, {}, DropTarget{Vec2{.25f, .5f}});
    CHECK_FALSE(rejected);
    const auto accepted =
        sample_drop_surface(surface, matrix, {}, seed, masks, {}, DropTarget{Vec2{.75f, .5f}});
    REQUIRE(accepted);
    CHECK(accepted.value().position.x == Approx(15));
    CHECK(accepted.value().position.y == Approx(355));
    CHECK(accepted.value().scale == Approx(.5 + 128.0 / 255));
    CHECK(accepted.value().painter_order == 15);
    CHECK(accepted.value().zpos == Approx(100 * 128.0 / 255));
    CHECK(accepted.value().random_state == seed);
    CHECK(accepted.value().rotation.z == Approx(std::sqrt(.5)));
    const auto random = sample_drop_surface(surface, matrix, {}, seed, masks, {});
    REQUIRE(random);
    const auto replay = sample_drop_surface(surface, matrix, {}, seed, masks, {});
    REQUIRE(replay);
    CHECK(random.value().position == replay.value().position);
    CHECK(random.value().random_state == replay.value().random_state);
    CHECK(random.value().random_state != seed);

    const std::array<std::uint8_t, 2> empty{0, 0};
    CHECK_FALSE(sample_drop_surface(surface, matrix, {}, seed,
                                    [&](const AssetId&, bool) -> std::optional<DropMaskView> {
                                        return DropMaskView{2, 1, empty};
                                    },
                                    {}));
}

TEST_CASE("World drops resolve a masked plane and an explicit Stage anchor", "[spatial][drop]")
{
    const auto image = id<AssetId>("mask");
    const std::array<std::uint8_t, 2> texels{255, 0};
    const DropMaskLookup masks = [&](const AssetId&, bool) -> std::optional<DropMaskView> {
        return DropMaskView{2, 1, texels};
    };
    const auto plane = DropSurface{WorldDropPlane{{{0, 0, 4, 2}, {}, image}}};
    const auto matrix =
        local_matrix(Transform{.position = {2, 3, 4}, .rotation = euler_yxz_degrees({90, 0, 0})});
    REQUIRE(matrix);
    const auto drop =
        sample_drop_surface(plane, *matrix, {}, 7, masks, {}, DropTarget{Vec2{.25f, .5f}});
    REQUIRE(drop);
    CHECK(drop.value().position.x == Approx(3));
    CHECK(drop.value().position.y == Approx(3).margin(.0001));
    CHECK(drop.value().position.z == Approx(5));
    REQUIRE(drop.value().normal);
    CHECK(drop.value().normal->y == Approx(-1));
    CHECK_FALSE(sample_drop_surface(plane, *matrix, {}, 7, masks, {}, DropTarget{Vec2{.75f, .5f}}));

    const auto anchor = address({"slot"});
    const DropSurface pool{WorldDropSlots{{{anchor, 2}}}};
    const DropAnchorLookup anchors = [&](const StageNodeAddress& node) -> std::optional<Mat4> {
        return node == anchor ? matrix : std::nullopt;
    };
    const auto slot = sample_drop_surface(pool, identity_matrix, {}, 7, {}, anchors,
                                          DropTarget{DropSlotTarget{0, {1, 0}}});
    REQUIRE(slot);
    CHECK(slot.value().position.x == Approx(3));
    CHECK(slot.value().random_state == 7);
    CHECK_FALSE(sample_drop_surface(pool, identity_matrix, {}, 7, {}, anchors,
                                    DropTarget{DropSlotTarget{0, {3, 0}}}));
    CHECK_FALSE(sample_drop_surface(pool, identity_matrix, {}, 7, {}, anchors,
                                    DropTarget{DropSlotTarget{1, {0, 0}}}));
}

TEST_CASE("Claimed Drop Surface masks close the Stage dependency graph", "[spatial][drop]")
{
    auto source = definitions();
    const auto room = id<RoomId>("room");
    const auto slot = id<StageMountSlotId>("main");
    const auto stage = id<StageId>("canvas");
    const auto coverage = id<AssetId>("coverage");
    const auto depth = id<AssetId>("depth");
    auto& target = source.stages.find(stage)->second.nodes.front();
    target.attachments.emplace_back(
        DropSurface{CanvasDropRegion{{{0, 0, 1, 1}, {}, coverage}, DropDepthMask{depth, 1, 2}}});
    source.room_mounts[room] = {{slot, stage}};
    source.room_drop_surfaces[room] = {{slot, address({"direct-a"})}};
    const FeatureResources resources{{coverage, {}}, {depth, {}}};
    const auto graph = FeatureContractGraph::compile(source, resources);
    REQUIRE(graph);
    CHECK(graph.value().package_inclusion().resources.contains(coverage));
    CHECK(graph.value().package_inclusion().resources.contains(depth));
    StageOccurrences mounted;
    REQUIRE(mounted.recompose(source, {mount(shell(), "main", "canvas")}));
    const auto ready = graph.value().mounted_readiness(mounted.snapshot());
    REQUIRE(ready);
    CHECK(ready.value().resources.contains(coverage));
    CHECK(ready.value().resources.contains(depth));
    source.room_drop_surfaces[room].front().node = address({"direct-b"});
    CHECK_FALSE(FeatureContractGraph::compile(source, resources));
    source.room_drop_surfaces[room].front().node = address({"direct-a"});
    auto& geometry =
        std::get<CanvasDropRegion>(std::get<DropSurface>(target.attachments.front()).geometry);
    geometry.depth->min_scale = 3;
    const auto invalid = FeatureContractGraph::compile(source, resources);
    REQUIRE_FALSE(invalid);
    REQUIRE(invalid.error().size() == 1);
    CHECK(invalid.error().front().code == "spatial.invalid_drop_surface");
    CHECK(invalid.error().front().message.find("Stage canvas, node direct-a") != std::string::npos);
}

TEST_CASE("Animation and Material application dependencies share the spatial graph", "[spatial]")
{
    auto source = definitions();
    const auto animation = id<AnimationId>("motion");
    const auto frame = id<AssetId>("frame");
    const auto texture = id<AssetId>("override");
    const auto material = id<MaterialId>("material");
    auto& leaf = source.compositions.find(id<CompositionId>("inner"))->second.nodes.front();
    leaf.attachments.emplace_back(
        Visual{compiled::AnimationVisual{animation, std::nullopt},
               compiled::MaterialApplication{material, {}, {{"sampler", texture}}}});
    const FeatureResources resources{
        {animation, {frame}}, {frame, {}}, {texture, {}}, {material, {}}};
    auto graph = FeatureContractGraph::compile(source, resources);
    REQUIRE(graph);
    CHECK(graph.value().package_inclusion().resources.size() == 4);
    CHECK(graph.value().package_inclusion().resources.contains(frame));
    CHECK(graph.value().package_inclusion().resources.contains(texture));
}

TEST_CASE("Composition Stage Text closes localized icon dependencies", "[spatial][text]")
{
    auto source = definitions();
    const auto image = id<AssetId>("icon-image");
    const auto variant = id<AssetId>("other-icon");
    auto& leaf = source.compositions.find(id<CompositionId>("inner"))->second.nodes.front();
    leaf.attachments.emplace_back(
        StageText{.content = {MessageRef{1}, TextMarkup::ActiveText}, .bounds = {0, 0, 20, 20}});
    compiled::Localization localization;
    localization.catalogs = {{"en", {{1, "[icon=icon-image]"}}},
                             {"fr", {{1, "[icon=other-icon]"}}}};
    const FeatureResources resources{{image, {}}, {variant, {}}};
    const auto graph = FeatureContractGraph::compile(source, resources, {}, {}, nullptr, {}, {}, {},
                                                     {}, {}, &localization);
    REQUIRE(graph);
    CHECK(graph.value().package_inclusion().resources.contains(image));
    CHECK(graph.value().package_inclusion().resources.contains(variant));
}

TEST_CASE("Highlight sub-envelopes follow the owning Stage's UV orientation",
          "[spatial][input-region]")
{
    StageNode node{.id = id<StageNodeId>("raster")};
    node.attachments.emplace_back(Visual{.source = compiled::ImageVisual{id<AssetId>("image")},
                                         .material = std::nullopt,
                                         .color = std::nullopt,
                                         .bounds = {0, 0, 100, 100}});
    node.attachments.emplace_back(InputRegion{.id = id<InputRegionId>("region"),
                                              .shape = Rect{25, 0, 50, 25},
                                              .source_uv = {.25f, 0, .5f, .25f},
                                              .highlight = compiled::DefaultHotspotHighlight{}});
    CHECK(validate_stage_node(node, StageSpace::Canvas2D));
    CHECK_FALSE(validate_stage_node(node, StageSpace::World3D));
    std::get<InputRegion>(node.attachments.back()).shape = Rect{25, 75, 50, 25};
    CHECK(validate_stage_node(node, StageSpace::World3D));
    CHECK_FALSE(validate_stage_node(node, StageSpace::Canvas2D));
}

TEST_CASE("Visual-alpha overlay closure includes every selectable sprite image",
          "[spatial][input-region]")
{
    auto source = definitions();
    const auto animation = id<AnimationId>("motion");
    const auto first = id<AssetId>("first");
    const auto second = id<AssetId>("second");
    const auto video = id<AssetId>("video");
    auto& leaf = source.compositions.at(id<CompositionId>("inner")).nodes.front();
    leaf.attachments.emplace_back(
        Visual{.source = compiled::AnimationVisual{animation, std::nullopt},
               .material = std::nullopt,
               .color = std::nullopt});
    leaf.attachments.emplace_back(InputRegion{.id = id<InputRegionId>("alpha"),
                                              .shape = Rect{0, 0, 1, 1},
                                              .alpha_threshold = .75f,
                                              .sample_visual_alpha = true,
                                              .highlight = compiled::DefaultHotspotHighlight{}});
    const FeatureResources resources{
        {animation, {first, second, video}}, {first, {}}, {second, {}}, {video, {}}};
    const CompositionAssetKinds kinds{{first, compiled::AssetKind::Image},
                                      {second, compiled::AssetKind::Image},
                                      {video, compiled::AssetKind::Video}};
    const auto graph = FeatureContractGraph::compile(source, resources, {}, {}, &kinds);
    REQUIRE(graph);
    const auto& declared = graph.value().package_inclusion().region_highlight_masks;
    REQUIRE(declared.size() == 2);
    CHECK(declared.contains({first, {InputMaskMode::Alpha, .75f, std::nullopt}}));
    CHECK(declared.contains({second, {InputMaskMode::Alpha, .75f, std::nullopt}}));
    StageOccurrences mounted;
    REQUIRE(mounted.recompose(source, {mount(shell(), "main", "canvas")}));
    auto ready = graph.value().mounted_readiness(mounted.snapshot());
    REQUIRE(ready);
    CHECK(ready.value().region_highlight_masks == declared);
}

TEST_CASE("Material applications respect effective Stage space", "[spatial]")
{
    auto source = definitions();
    const auto material = id<MaterialId>("material");
    const auto layout = id<LayoutId>("panel");
    const auto world = id<StageId>("world");
    const FeatureResources resources{{material, {}}, {layout, {}}};
    auto visual = node("visual");
    visual.attachments.emplace_back(Visual{.material = compiled::MaterialApplication{material}});
    auto mesh = node("mesh");
    mesh.attachments.emplace_back(
        Mesh{MeshPrimitive::Plane, std::nullopt, compiled::MaterialApplication{material}});
    auto& inner = source.compositions.at(id<CompositionId>("inner")).nodes;
    SECTION("Canvas Visual Material in a nested reusable Composition is valid")
    {
        inner.push_back(visual);
        CHECK(FeatureContractGraph::compile(source, resources));
    }
    SECTION("World Visual Material is invalid directly and through nested Compositions")
    {
        source.stages.emplace(world, Stage{world, StageSpace::World3D, {visual}, {}});
        CHECK_FALSE(FeatureContractGraph::compile(source, resources));
        inner.push_back(visual);
        auto instance = node("instance");
        instance.composition = id<CompositionId>("outer");
        source.stages.at(world).nodes = {instance};
        CHECK_FALSE(FeatureContractGraph::compile(source, resources));
    }
    SECTION("Mesh Material is valid in World and reusable Compositions")
    {
        source.stages.emplace(world, Stage{world, StageSpace::World3D, {mesh}, {}});
        CHECK(FeatureContractGraph::compile(source, resources));
        source.stages.erase(world);
        const auto unused = id<CompositionId>("unused");
        source.compositions.emplace(unused, Composition{unused, {mesh}});
        CHECK(FeatureContractGraph::compile(source, resources));
        std::get<Mesh>(source.compositions.at(unused).nodes.front().attachments.front())
            .transparent = true;
        CHECK_FALSE(FeatureContractGraph::compile(source, resources));
    }
    SECTION("Custom vertex casters warn once across stages and repeated attachments")
    {
        auto copy = mesh;
        copy.id = id<StageNodeId>("mesh-two");
        source.stages.emplace(world, Stage{world, StageSpace::World3D, {mesh, copy}, {}});
        const auto graph = FeatureContractGraph::compile(source, resources);
        REQUIRE(graph);
        CHECK(graph.value().shadow_caster_diagnostics({}).empty());
        const auto warnings = graph.value().shadow_caster_diagnostics({material});
        REQUIRE(warnings.size() == 1);
        CHECK(warnings.front().severity == ErrorSeverity::Warning);
        CHECK(warnings.front().code == "stage.shadow_custom_vertex");
        for (auto& caster : source.stages.at(world).nodes)
            std::get<Mesh>(caster.attachments.front()).cast_shadows = false;
        const auto no_cast = FeatureContractGraph::compile(source, resources);
        REQUIRE(no_cast);
        CHECK(no_cast.value().shadow_caster_diagnostics({material}).empty());
    }
    SECTION("LayoutSurface Material remains valid on a primitive plane")
    {
        std::get<Mesh>(mesh.attachments.front()).material.reset();
        mesh.attachments.emplace_back(LayoutSurface{layout, id<RenderSurfaceId>("surface"), 512,
                                                    512, compiled::MaterialApplication{material}});
        source.stages.emplace(world, Stage{world, StageSpace::World3D, {mesh}, {}});
        CHECK(FeatureContractGraph::compile(source, resources));
    }
}

TEST_CASE("One grid mesh subdivides a Canvas Visual, group result or World plane",
          "[spatial][grid-mesh]")
{
    auto visual = node("visual");
    visual.attachments.emplace_back(Visual{.source = std::nullopt,
                                           .material = std::nullopt,
                                           .color = Color{1, 1, 1, 1},
                                           .bounds = {0, 0, 10, 10}});
    auto group = node("group");
    group.flatten = true;
    auto plane = node("plane");
    plane.transform.position = {0, 0, -4};
    plane.attachments.emplace_back(
        Mesh{.primitive = MeshPrimitive::Plane, .material = std::nullopt, .size = {2, 2, 1}});
    for (auto* host : {&visual, &group, &plane}) {
        const auto space = host == &plane ? StageSpace::World3D : StageSpace::Canvas2D;
        const auto other = host == &plane ? StageSpace::Canvas2D : StageSpace::World3D;
        CAPTURE(host->id.text());
        for (const auto grid : {GridMesh{1, 1}, GridMesh{3, 9}, GridMesh{254, 254},
                                GridMesh{255, 254}, GridMesh{254, 255}}) {
            host->grid_mesh = grid;
            CHECK(validate_stage_node(*host, space));
            CHECK(validate_stage_node(*host));
            CHECK(bool(validate_stage_node(*host, other)) == (host == &visual));
        }
        for (const auto grid : {GridMesh{255, 255}, GridMesh{256, 1}, GridMesh{1, 256},
                                GridMesh{0, 1}, GridMesh{1, 0}}) {
            host->grid_mesh = grid;
            const auto checked = validate_stage_node(*host, space);
            REQUIRE_FALSE(checked);
            CHECK(checked.error().front().code == "spatial.invalid_grid_mesh");
        }
        host->grid_mesh = GridMesh{4, 3};
    }
    auto box = plane;
    std::get<Mesh>(box.attachments.front()).primitive = MeshPrimitive::Box;
    auto empty = node("empty");
    empty.grid_mesh = GridMesh{4, 3};
    for (const auto* ineligible : {&box, &empty}) {
        const auto checked = validate_stage_node(*ineligible);
        REQUIRE_FALSE(checked);
        CHECK(checked.error().front().code == "spatial.grid_mesh_ineligible");
    }

    // A Visual that also flattens gives its grid to the group result.
    auto both = visual;
    both.id = id<StageNodeId>("both");
    both.flatten = true;
    const auto evaluate = [](StageSpace space, StageNode camera, std::vector<StageNode> nodes) {
        SpatialDefinitions source;
        const auto stage_id = id<StageId>("grid");
        nodes.insert(nodes.begin(), std::move(camera));
        source.stages.emplace(
            stage_id,
            Stage{stage_id, space, std::move(nodes), {{address({"camera"}), ViewportOutput{}}}});
        StageOccurrences occurrences;
        REQUIRE(occurrences.recompose(source, {mount(shell(), "main", "grid")}));
        return occurrences.snapshot();
    };
    auto canvas_camera = node("camera");
    canvas_camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    const auto canvas = evaluate(StageSpace::Canvas2D, canvas_camera, {visual, both});
    const auto sprites = evaluate_canvas_output(canvas.stages.front(), canvas.outputs.front(),
                                                {0, 0, 100, 100}, canvas.desired);
    REQUIRE(sprites);
    REQUIRE(sprites.value().sprites.size() == 2);
    CHECK(sprites.value().sprites[0].grid_mesh == visual.grid_mesh);
    CHECK_FALSE(sprites.value().sprites[1].grid_mesh);

    plane.attachments.emplace_back(
        InputRegion{.id = id<InputRegionId>("click"), .shape = Rect{-1, -1, 2, 2}});
    auto world_camera = node("camera");
    world_camera.attachments.emplace_back(Camera{Perspective3D{60, .1f, 100}});
    const auto world = evaluate(StageSpace::World3D, world_camera, {plane});
    const auto draws =
        evaluate_world_output(world.stages.front(), world.outputs.front(), {0, 0, 100, 100},
                              world.desired, StageEvaluationSamples{});
    REQUIRE(draws);
    REQUIRE(draws.value().draws.size() == 1);
    CHECK(draws.value().draws.front().grid_mesh == plane.grid_mesh);
    CHECK(std::get<Rect>(draws.value().draws.front().shape) == Rect{-1, -1, 2, 2});
    CHECK(pick_world_output(draws.value(), {50, 50}, [](auto, const auto&, auto) { return 1.f; }));
}

TEST_CASE("Canvas group flatten survives Composition mounting and shares resource closure",
          "[spatial]")
{
    auto source = definitions();
    const auto material = id<MaterialId>("flatten-material");
    const auto inherited = id<AssetId>("material-texture");
    const auto overridden = id<AssetId>("override-texture");
    auto& group = source.compositions.at(id<CompositionId>("outer")).nodes.front();
    group.flatten = true;
    group.grid_mesh = GridMesh{4, 8};
    group.flatten_material = compiled::MaterialApplication{material, {}, {{"sampler", overridden}}};
    const std::vector mounts{mount(shell(), "main", "canvas")};
    const FeatureResources resources{{material, {inherited}}, {inherited, {}}, {overridden, {}}};
    const auto graph = FeatureContractGraph::compile(source, resources);
    REQUIRE(graph);
    CHECK(graph.value().required_features().empty());
    const auto closure = graph.value().mandatory_readiness(mounts);
    REQUIRE(closure);
    CHECK(closure.value().resources == std::set<FeatureResource>{material, inherited, overridden});
    CHECK(graph.value().package_inclusion().resources == closure.value().resources);
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, mounts));
    const auto* mounted = occurrences.resolve(
        StageNodeKey{mounts.front().key, address({"nested"}, {{"instance-a"}})});
    REQUIRE(mounted);
    CHECK(mounted->flatten);
    CHECK(mounted->grid_mesh == group.grid_mesh);
    CHECK(mounted->flatten_material == group.flatten_material);
    CHECK_FALSE(FeatureContractGraph::compile(source, {}));
    CHECK_FALSE(validate_stage_node(group, StageSpace::World3D));
    group.grid_mesh = GridMesh{256, 256};
    CHECK_FALSE(validate_stage_node(group, StageSpace::Canvas2D));
    group.grid_mesh = GridMesh{0, 1};
    CHECK_FALSE(validate_stage_node(group));
    group.grid_mesh.reset();
    group.flatten = false;
    CHECK_FALSE(validate_stage_node(group));
}

namespace {
Visual filled(Rect bounds)
{
    return Visual{.source = std::nullopt, .color = Color{1, 1, 1, 1}, .bounds = bounds};
}

StageNode drawn(const char* name, Rect bounds, Transform transform = {})
{
    auto result = node(name);
    result.transform = transform;
    result.attachments.emplace_back(filled(bounds));
    return result;
}

StageNode clipped(const char* name, Rect clip, std::vector<StageNode> children)
{
    auto result = node(name);
    result.attachments.emplace_back(Compositing{.clip = clip});
    result.children = std::move(children);
    return result;
}

Transform turned(float degrees, Vec3 position = {})
{
    return {.position = position, .rotation = euler_yxz_degrees({0, 0, degrees})};
}

struct CanvasFixture {
    StageOccurrences occurrences;
    StageMountKey stage = mount(shell(), "main", "canvas").key;

    std::string admit(std::vector<StageNode> nodes)
    {
        auto camera = node("camera");
        camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
        nodes.insert(nodes.begin(), std::move(camera));
        SpatialDefinitions source;
        const auto stage_id = id<StageId>("canvas");
        source.stages.emplace(stage_id, Stage{stage_id,
                                              StageSpace::Canvas2D,
                                              std::move(nodes),
                                              {{address({"camera"}), ViewportOutput{}}}});
        const auto mounted = mount(shell(), "main", "canvas");
        const auto result = occurrences.recompose(source, {mounted});
        return result ? std::string{} : result.error().front().code;
    }
    StageNodeKey key(const char* name) const { return {stage, address({name})}; }
    CanvasStageOutputFrame frame() const
    {
        const auto& snapshot = occurrences.snapshot();
        auto result = evaluate_canvas_output(snapshot.stages.front(), snapshot.outputs.front(),
                                             {0, 0, 100, 100}, snapshot.desired);
        REQUIRE(result);
        return std::move(result).value();
    }
    std::string move(const char* name, TransformOverride change)
    {
        const auto result = occurrences.bind_desired({{key(name), change}});
        return result ? std::string{} : result.error().front().code;
    }
};
} // namespace

TEST_CASE("Child clips and group bounds validate their rectangle and Color Matrix",
          "[spatial][compositing]")
{
    const auto code = [](const StageNode& value, StageSpace space = StageSpace::Canvas2D) {
        const auto result = validate_stage_node(value, space);
        return result ? std::string{} : result.error().front().code;
    };
    const float infinite = std::numeric_limits<float>::infinity();
    const auto clip = [&](Rect rect) { return code(clipped("clip", rect, {})); };
    const auto bounds = [&](Rect rect) {
        auto group = node("group");
        group.flatten = true;
        group.flatten_bounds = rect;
        return code(group);
    };
    CHECK(clip({-1048576, -1048576, 2097152, 2097152}).empty());
    CHECK(bounds({-1048576, -1048576, 2097152, 2097152}).empty());
    for (const Rect rect :
         {Rect{0, 0, 0, 10}, Rect{0, 0, 10, -1}, Rect{infinite, 0, 10, 10},
          Rect{0, 0, infinite, 10}, Rect{1048570, 0, 10, 10}, Rect{0, -1048577, 10, 10}}) {
        CAPTURE(rect.x, rect.y, rect.width, rect.height);
        CHECK(clip(rect) == "spatial.invalid_child_clip");
        CHECK(bounds(rect) == "spatial.invalid_flatten_bounds");
    }
    auto ordinary = node("ordinary");
    ordinary.flatten_bounds = Rect{0, 0, 10, 10};
    CHECK(code(ordinary) == "spatial.invalid_flatten_bounds");
    CHECK(code(clipped("clip", {0, 0, 10, 10}, {}), StageSpace::World3D) ==
          "spatial.invalid_child_clip");

    // A clip alone needs no drawable; an output effect next to it does.
    auto graded = clipped("clip", {0, 0, 10, 10}, {});
    auto& compositing = std::get<Compositing>(graded.attachments.front());
    compositing.color_matrix = identity_color_matrix;
    CHECK(code(graded).empty());
    compositing.color_matrix->at(4) = .5f;
    CHECK(code(graded) == "spatial.attachment_conflict");
    graded.attachments.emplace_back(filled({0, 0, 10, 10}));
    CHECK(code(graded).empty());
    std::get<Compositing>(graded.attachments.front()).color_matrix->at(4) = infinite;
    CHECK(code(graded) == "spatial.invalid_color_matrix");
}

TEST_CASE("Deformation needs a grid, a stable group rectangle and values inside their domain",
          "[spatial][deformation]")
{
    const auto code = [](const StageNode& value, StageSpace space = StageSpace::Canvas2D) {
        const auto result = validate_stage_node(value, space);
        return result ? std::string{} : result.error().front().code;
    };
    const auto swaying = [&](auto change) {
        auto value = node("hair");
        value.attachments.emplace_back(filled({0, 0, 10, 20}));
        value.grid_mesh = GridMesh{4, 8};
        SwayDeformation sway{.amplitude = 4};
        change(sway);
        value.attachments.emplace_back(Deformation{.behavior = sway});
        return value;
    };
    const auto unchanged = [](auto&) {};
    CHECK(code(swaying(unchanged)).empty());
    CHECK(code(swaying(unchanged), StageSpace::World3D).empty());
    auto plane = swaying(unchanged);
    plane.attachments.front() = Mesh{.primitive = MeshPrimitive::Plane};
    CHECK(code(plane, StageSpace::World3D).empty());
    auto panel = plane;
    panel.attachments.emplace_back(
        LayoutSurface{.layout = LayoutId::create("panel").value(),
                      .surface = RenderSurfaceId::create("panel").value(),
                      .width = 256,
                      .height = 256});
    CHECK(code(panel, StageSpace::World3D) == "spatial.attachment_conflict");
    plane.attachments.front() = Mesh{};
    CHECK_FALSE(code(plane, StageSpace::World3D).empty());
    auto bare = swaying(unchanged);
    bare.grid_mesh.reset();
    CHECK(code(bare) == "spatial.deformation_requires_grid");

    auto group = swaying(unchanged);
    group.flatten = true;
    CHECK(code(group) == "spatial.deformation_requires_bounds");
    group.flatten_bounds = Rect{-5, -5, 20, 20};
    CHECK(code(group).empty());

    const float infinite = std::numeric_limits<float>::infinity();
    const std::string invalid = "spatial.invalid_deformation";
    CHECK(code(swaying([](auto& sway) { sway.direction = {}; })) == invalid);
    CHECK(code(swaying([](auto& sway) { sway.amplitude = -1; })) == invalid);
    CHECK(code(swaying([](auto& sway) { sway.frequency = 61; })) == invalid);
    CHECK(code(swaying([&](auto& sway) { sway.phase = infinite; })) == invalid);
    CHECK(code(swaying([](auto& sway) { sway.anchor.y = 1.5f; })) == invalid);
}

TEST_CASE("Sway holds its anchor line still and peaks at the farthest edge",
          "[spatial][deformation]")
{
    const Deformation hair{.behavior =
                               SwayDeformation{.amplitude = 6, .frequency = 2, .anchor = {.5f, 0}}};
    const auto strength = [](const DeformationSample& sample, float u, float v) {
        const float t = sample.lever[0] * u + sample.lever[1] * v + sample.lever[2];
        return t * t;
    };
    const auto quarter = sample_deformation(hair, {30, 60}, .125);
    CHECK(quarter.offset.x == Catch::Approx(.2f)); // 6 of 30 units.
    CHECK(quarter.offset.y == Catch::Approx(0).margin(1e-6));
    CHECK(strength(quarter, 0, 0) == Catch::Approx(0).margin(1e-6));
    CHECK(strength(quarter, 1, 0) == Catch::Approx(0).margin(1e-6));
    CHECK(strength(quarter, .3f, .5f) == Catch::Approx(.25));
    CHECK(strength(quarter, .3f, 1) == Catch::Approx(1));
    CHECK(sample_deformation(hair, {30, 60}, .375).offset.x == Catch::Approx(-.2f));

    // The reach bounds every moment, also where the wave is momentarily zero.
    const auto rest = sample_deformation(hair, {30, 60}, 0);
    CHECK(rest.offset.x == Catch::Approx(0).margin(1e-6));
    CHECK(rest.reach.x == Catch::Approx(.2f));

    // Direction is an angle in local units, and phase shifts by degrees.
    const Deformation leaf{
        .behavior = SwayDeformation{
            .direction = {3, 4}, .amplitude = 5, .frequency = 0, .phase = 90, .anchor = {1, 1}}};
    const auto held = sample_deformation(leaf, {10, 20}, 1000);
    CHECK(held.offset.x == Catch::Approx(.3f));
    CHECK(held.offset.y == Catch::Approx(.2f));
    CHECK(strength(held, 1, 1) == Catch::Approx(0).margin(1e-6));
    for (const float u : {0.f, 1.f})
        for (const float v : {0.f, 1.f})
            CHECK(strength(held, u, v) <= 1.0001f);

    // On a World plane the same angle points up instead of down the artwork.
    const auto raised = sample_deformation(leaf, {10, 20}, 1000, true);
    CHECK(raised.offset.x == Catch::Approx(.3f));
    CHECK(raised.offset.y == Catch::Approx(-.2f));
    CHECK(strength(raised, 1, 1) == Catch::Approx(0).margin(1e-6));
    CHECK(strength(raised, 0, 0) == Catch::Approx(1));
    CHECK(strength(held, 0, 0) < .5f);
}

namespace {
// The published blend, evaluated on one artwork point. Returns the displacement in artwork UV.
Vec2 weighted_displacement(const DeformationSample& sample, float u, float v,
                           std::array<float, 4> weights)
{
    const auto& transform = *sample.transform;
    float total = 0;
    for (std::size_t i = 0; i < 4; ++i)
        total += weights[i] *= transform.slots[i];
    Vec2 result{};
    for (std::size_t i = 0; i < 4; ++i) {
        const float weight = weights[i] / std::max(total, 1.f);
        result.x += weight * (transform.x[0][i] * u + transform.x[1][i] * v + transform.x[2][i]);
        result.y += weight * (transform.y[0][i] * u + transform.y[1][i] * v + transform.y[2][i]);
    }
    return result;
}
} // namespace

TEST_CASE("Weighted transforms blend independent displacements of one rest point",
          "[spatial][deformation]")
{
    const Vec2 size{40, 20};
    WeightedTransformDeformation slots;
    slots.slots[0] = WeightedTransformSlot{.translation = {8, -4}};
    slots.slots[1] = WeightedTransformSlot{.pivot = {0, 1}, .rotation = 90};
    slots.slots[2] = WeightedTransformSlot{.pivot = {.25f, .5f}, .scale = {-1, 2}};
    const auto sample = sample_deformation(Deformation{.behavior = slots}, size, 0);
    REQUIRE(sample.transform);
    CHECK(sample.transform->mirrored);
    const auto check = [&](Vec2 point, std::array<float, 4> weights, Vec2 local) {
        const auto moved = weighted_displacement(sample, point.x, point.y, weights);
        CAPTURE(point.x, point.y, weights);
        CHECK(moved.x * size.x == Catch::Approx(local.x).margin(1e-4));
        CHECK(moved.y * size.y == Catch::Approx(local.y).margin(1e-4));
    };
    // Each channel alone is its own full transform about its own pivot.
    check({1, 0}, {1, 0, 0, 0}, {8, -4});
    // (40, -20) from the bottom left corner turns clockwise on Canvas to (20, 40).
    check({1, 0}, {0, 1, 0, 0}, {-20, 60});
    check({0, 1}, {0, 1, 0, 0}, {0, 0});
    // The mirror about x = 10 sends 40 to -20, and doubles the 10 units above the pivot.
    check({1, 0}, {0, 0, 1, 0}, {-60, -10});
    check({.25f, .5f}, {0, 0, 1, 0}, {0, 0});
    // No weight rests. An absent slot counts for nothing, even at full weight.
    check({1, 0}, {}, {0, 0});
    check({1, 0}, {0, 0, 0, 1}, {0, 0});
    check({1, 0}, {1, 0, 0, 1}, {8, -4});
    // Below and at one the rest keeps the remainder; above one the sum is normalized.
    check({1, 0}, {.25f, .25f, 0, 0}, {-3, 14});
    check({1, 0}, {.5f, .25f, 0, 0}, {-1, 13});
    check({1, 0}, {.5f, .5f, 0, 0}, {-6, 28});
    check({1, 0}, {.75f, .25f, 0, 0}, {1, 12});
    check({1, 0}, {1, 1, 0, 0}, {-6, 28});
    check({1, 0}, {1, .25f, 0, 0}, {2.4f, 8.8f});
    check({1, 0}, {1, 1, 1, 1}, {-24, 46.f / 3});
    for (const float u : {0.f, .3f, 1.f})
        for (const float v : {0.f, .7f, 1.f})
            for (const auto weights :
                 {std::array{1.f, 0.f, 0.f, 0.f}, std::array{0.f, 1.f, 0.f, 0.f},
                  std::array{.2f, .1f, .9f, 1.f}, std::array{1.f, 1.f, 1.f, 1.f}}) {
                const auto moved = weighted_displacement(sample, u, v, weights);
                CHECK(std::abs(moved.x) <= sample.reach.x + 1e-5f);
                CHECK(std::abs(moved.y) <= sample.reach.y + 1e-5f);
            }

    // A World plane in metres shows the same picture once its y axis points up.
    auto world = slots;
    world.slots[0]->translation = {.8f, .4f};
    world.slots[1]->rotation = -90;
    const auto raised = sample_deformation(Deformation{.behavior = world}, {4, 2}, 0, true);
    for (const float u : {0.f, .4f, 1.f})
        for (const float v : {0.f, 1.f}) {
            const std::array weights{.3f, .8f, .2f, 0.f};
            const auto a = weighted_displacement(sample, u, v, weights);
            const auto b = weighted_displacement(raised, u, v, weights);
            CHECK(a.x == Catch::Approx(b.x).margin(1e-5));
            CHECK(a.y == Catch::Approx(b.y).margin(1e-5));
        }
}

namespace {
// The published meaning of a curve sample at one artwork point, at full weight. `color` is what a
// map reads there. Returns the displacement in y-down local units, and z toward the front.
Vec3 curve_displacement(const DeformationSample& sample, Vec2 size, float u, float v,
                        std::array<float, 4> color = {})
{
    const auto& curve = *sample.curve;
    const auto row = [&](std::size_t i) {
        return double{curve.rows[i][0]} * u + double{curve.rows[i][1]} * v + curve.rows[i][2];
    };
    std::array<double, 3> amounts{};
    if (curve.kind == CurveSample::Kind::Wave) {
        amounts[0] = std::sin(row(0));
    } else if (curve.kind == CurveSample::Kind::Bend) {
        const double angle = std::copysign(curve.angle * std::pow(std::abs(row(0)), curve.falloff),
                                           row(0) * curve.angle);
        amounts = {row(0) * (std::cos(angle) - 1) - row(1) * std::sin(angle),
                   row(0) * std::sin(angle) + row(1) * (std::cos(angle) - 1)};
    } else if (curve.kind == CurveSample::Kind::Ripple) {
        const double dx = row(0), dy = row(1);
        const double dist = std::hypot(dx, dy);
        const double t = std::clamp(1.0 - dist * curve.angle, 0.0, 1.0);
        const double env = t * t * (3.0 - 2.0 * t);
        const double w = std::sin(dist * curve.falloff + curve.phase) * env;
        const double rx = dist > 1e-5 ? dx / dist : 0.0;
        const double ry = dist > 1e-5 ? dy / dist : 0.0;
        amounts = {rx * w, ry * w, w};
    } else {
        for (std::size_t i = 0; i < 3; ++i)
            amounts[i] = (2 * color[i] - 1) * (curve.alpha_influence ? color[3] : 1);
    }
    std::array<double, 3> result{};
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t axis = 0; axis < 3; ++axis)
            result[axis] += amounts[i] * curve.axes[i][axis];
    return {static_cast<float>(result[0] * size.x), static_cast<float>(result[1] * size.y),
            static_cast<float>(result[2])};
}

void check_curve(const DeformationSample& sample, Vec2 size, Vec2 point, Vec3 local,
                 std::array<float, 4> color = {})
{
    const auto moved = curve_displacement(sample, size, point.x, point.y, color);
    CAPTURE(point.x, point.y);
    CHECK(moved.x == Catch::Approx(local.x).margin(1e-4));
    CHECK(moved.y == Catch::Approx(local.y).margin(1e-4));
    CHECK(moved.z == Catch::Approx(local.z).margin(1e-4));
}

void check_reach(const DeformationSample& sample, Vec2 size, std::array<float, 4> color = {})
{
    for (int i = 0; i <= 16; ++i)
        for (int j = 0; j <= 16; ++j) {
            const auto moved = curve_displacement(sample, size, static_cast<float>(i) / 16.f,
                                                  static_cast<float>(j) / 16.f, color);
            CHECK(std::abs(moved.x) <= sample.reach.x * size.x + 1e-4f);
            CHECK(std::abs(moved.y) <= sample.reach.y * size.y + 1e-4f);
        }
}
} // namespace

TEST_CASE("Bend turns both sides of its pivot line the same way", "[spatial][deformation]")
{
    const Vec2 size{20, 40};
    const auto bend = [&](BendDeformation value, bool y_up = false) {
        return sample_deformation(Deformation{.behavior = value}, size, 1000, y_up);
    };
    // Hangs from the top middle. The tip turns clockwise on Canvas, from straight down to the left.
    const auto stem = bend({.angle = 90});
    check_curve(stem, size, {.5f, 0}, {});
    check_curve(stem, size, {0, 0}, {});
    check_curve(stem, size, {.5f, 1}, {-40, -40, 0});
    // Ten units to the side of the tip turns with it: (10, 40) lands on (-40, 10).
    check_curve(stem, size, {1, 1}, {-50, -30, 0});
    // Halfway along it has turned by half the angle.
    const float half = 20 * std::numbers::sqrt2_v<float> / 2;
    check_curve(stem, size, {.5f, .5f}, {-half, half - 20, 0});
    // A higher falloff leaves more of the length straight: 90 * (1/2)^2 degrees.
    const double eighth = std::numbers::pi / 8;
    check_curve(bend({.angle = 90, .falloff = 2}), size, {.5f, .5f},
                {static_cast<float>(-20 * std::sin(eighth)),
                 static_cast<float>(20 * std::cos(eighth) - 20), 0});
    // On a World plane the same direction runs up the artwork, and turns counter-clockwise.
    check_curve(bend({.pivot = {.5f, 1}, .angle = 90}, true), size, {.5f, 0}, {-40, 40, 0});

    // Tilted fully, a middle pivot lifts both ends toward the front and never moves sideways.
    const auto page = bend({.axis = {5, 0}, .pivot = {.5f, .5f}, .angle = 90, .tilt = 90});
    check_curve(page, size, {.5f, .3f}, {});
    check_curve(page, size, {1, .3f}, {-10, 0, 10});
    check_curve(page, size, {0, .9f}, {10, 0, 10});
    check_curve(bend({.axis = {5, 0}, .pivot = {.5f, .5f}, .angle = -90, .tilt = 90}), size,
                {0, .9f}, {10, 0, -10});

    // Neutral, and bounded at every pivot, angle and tilt.
    check_curve(bend({}), size, {1, 1}, {});
    CHECK(bend({}).reach == Vec2{});
    for (const Vec2 pivot : {Vec2{-16, 16}, Vec2{0, 0}, Vec2{.4f, .6f}, Vec2{16, 16}})
        for (const float angle : {-360.f, -70.f, 200.f, 360.f})
            for (const float tilt : {0.f, 35.f, 90.f, 180.f}) {
                CAPTURE(pivot.x, pivot.y, angle, tilt);
                check_reach(bend({.axis = {1, 2}, .pivot = pivot, .angle = angle, .tilt = tilt}),
                            size);
            }
}

TEST_CASE("Wave travels along its direction and moves across it", "[spatial][deformation]")
{
    const Vec2 size{40, 20};
    const auto wave = [&](WaveDeformation value, double seconds = 0, bool y_up = false) {
        return sample_deformation(Deformation{.behavior = value}, size, seconds, y_up);
    };
    const WaveDeformation flag{.amplitude = 3, .wavelength = 40, .speed = 10};
    // Phase starts in the middle. A quarter wavelength ahead is at its peak, on every row.
    check_curve(wave(flag), size, {.5f, 0}, {});
    check_curve(wave(flag), size, {.75f, .2f}, {0, 3, 0});
    check_curve(wave(flag), size, {.25f, .9f}, {0, -3, 0});
    // One second carries the crest ten units along the direction, and four return it.
    check_curve(wave(flag, 1), size, {1, .2f}, {0, 3, 0});
    check_curve(wave(flag, 4000004), size, {.75f, .2f}, {0, 3, 0});
    auto held = flag;
    held.speed = 0;
    CHECK(wave(held, 0) == wave(held, 7.3));
    // Phase alone reaches both extrema at any point, and the reach never depends on it.
    for (const auto& [phase, peak] : {std::pair{90.f, 3.f}, {270.f, -3.f}, {-90.f, -3.f}}) {
        held.phase = phase;
        check_curve(wave(held), size, {.5f, .5f}, {0, peak, 0});
        CHECK(wave(held).reach.y == Catch::Approx(3.f / 20));
        CHECK(wave(held).reach.x == Catch::Approx(0).margin(1e-6));
    }
    // Direction is an angle in local units. In World3D a quarter turn from +x points up.
    held = {.direction = {3, 4}, .amplitude = 5, .wavelength = 40, .phase = 90};
    check_curve(wave(held), size, {.5f, .5f}, {-4, 3, 0});
    check_curve(wave(held, 0, true), size, {.5f, .5f}, {-4, -3, 0});
    held.tilt = 90;
    check_curve(wave(held, 0, true), size, {.5f, .5f}, {0, 0, 5});
    CHECK(wave(held).reach.x == Catch::Approx(0).margin(1e-6));
    for (float phase = 0; phase < 360; phase += 30)
        check_reach(
            wave(
                {.direction = {1, 2}, .amplitude = 5, .wavelength = 7, .phase = phase, .tilt = 20}),
            size);
    check_curve(wave({}), size, {.1f, .8f}, {});
    CHECK(deformation_moves(Deformation{.behavior = flag}));
}

TEST_CASE("Expand scales about its pivot by its strength", "[spatial][deformation]")
{
    const Vec2 size{40, 20};
    const auto expand = [&](ExpandDeformation value,
                            std::optional<DeformationInfluence> influence = std::nullopt) {
        return sample_deformation(Deformation{.behavior = value, .influence = influence}, size, 0);
    };
    const auto check = [&](const DeformationSample& sample, Vec2 point,
                           std::array<float, 4> weights, Vec2 local) {
        const auto moved = weighted_displacement(sample, point.x, point.y, weights);
        CHECK(moved.x * size.x == Catch::Approx(local.x).margin(1e-4));
        CHECK(moved.y * size.y == Catch::Approx(local.y).margin(1e-4));
        CHECK(std::abs(moved.x) <= sample.reach.x + 1e-5f);
        CHECK(std::abs(moved.y) <= sample.reach.y + 1e-5f);
    };
    const std::array full{1.f, 1.f, 1.f, 1.f};
    // Breathing from the bottom left corner: half as wide again, twice as tall.
    ExpandDeformation chest{.pivot = {0, 1}, .scale = {1.5f, 2}};
    check(expand(chest), {0, 1}, full, {});
    check(expand(chest), {1, 0}, full, {20, -20});
    chest.strength = .5f;
    check(expand(chest), {1, 0}, full, {10, -10});
    chest.strength = 0;
    CHECK(expand(chest).reach == Vec2{});
    // Only the chosen channel counts, and a pivot may lie outside the artwork.
    const auto weighted =
        expand({.pivot = {-16, .5f}, .scale = {0, 1}},
               DeformationInfluence{.image = AssetId::create("weights").value(),
                                    .channel = stage_node_registry::InfluenceChannel::b});
    check(weighted, {0, .5f}, {1, 1, .25f, 1}, {-160, 0});
    check(weighted, {1, 0}, {1, 1, 1, 1}, {-680, 0});
    CHECK_FALSE(weighted.transform->mirrored);
    CHECK(expand({}).reach == Vec2{});
    CHECK_FALSE(deformation_moves(Deformation{.behavior = chest}));
}

TEST_CASE("Displacement Map maps signed colors to axes and places its image",
          "[spatial][deformation]")
{
    const Vec2 size{40, 20};
    const auto map = [&](DisplacementMapDeformation value, bool y_up = false) {
        return sample_deformation(Deformation{.behavior = value}, size, 0, y_up);
    };
    DisplacementMapDeformation field{.amplitude = {8, -4}, .depth = 2};
    check_curve(map(field), size, {.5f, .5f}, {8, -4, 2}, {1, 1, 1, 0});
    check_curve(map(field), size, {.5f, .5f}, {-8, 4, -2}, {0, 0, 0, 1});
    check_curve(map(field, true), size, {.5f, .5f}, {8, 4, 2}, {1, 1, 1, 0});
    // No stored byte is neutral. The two around the middle move one 255th either way.
    check_curve(map(field), size, {0, 0}, {-8 / 255.f, -4 / 255.f, 2},
                {127 / 255.f, 128 / 255.f, 1, 1});
    check_curve(map({}), size, {.5f, .5f}, {}, {1, 0, 1, 1});
    // Channels may be reordered or shared, and alpha scales the decoded value.
    field.channels = {2, 0, 2};
    check_curve(map(field), size, {0, 0}, {-8, -4, -2}, {1, .7f, 0, .25f});
    field.alpha_influence = true;
    check_curve(map(field), size, {0, 0}, {-2, -1, -.5f}, {1, .7f, 0, .25f});
    check_curve(map(field), size, {0, 0}, {}, {1, 0, 1, 0});
    check_reach(map(field), size, {1, 1, 1, 1});

    const auto uv = [&](const DisplacementMapDeformation& value, float u, float v,
                        bool y_up = false) {
        const auto sample = map(value, y_up);
        const auto& rows = sample.curve->rows;
        return Vec2{rows[0][0] * u + rows[0][1] * v + rows[0][2],
                    rows[1][0] * u + rows[1][1] * v + rows[1][2]};
    };
    const auto check_uv = [](Vec2 actual, Vec2 expected) {
        CHECK(actual.x == Catch::Approx(expected.x).margin(1e-5));
        CHECK(actual.y == Catch::Approx(expected.y).margin(1e-5));
    };
    check_uv(uv({}, .3f, .8f), {.3f, .8f});
    // A half-size map moved a quarter to the right and an eighth down.
    const DisplacementMapDeformation placed{.uv_offset = {.25f, .125f}, .uv_scale = {.5f, .5f}};
    for (const bool y_up : {false, true}) {
        check_uv(uv(placed, .75f, .625f, y_up), {.5f, .5f});
        check_uv(uv(placed, .5f, .375f, y_up), {0, 0});
    }
    // It turns in local units: clockwise on Canvas, counter-clockwise in World3D.
    const DisplacementMapDeformation turned{.uv_rotation = 90};
    // Ten units down is a quarter of the width.
    check_uv(uv(turned, .5f, 1), {.75f, .5f});
    check_uv(uv(turned, .5f, 1, true), {.25f, .5f});
}

TEST_CASE("Every deformation parameter is addressable and checked against its contract",
          "[spatial][deformation]")
{
    namespace registry = stage_node_registry;
    const std::array<Deformation, 5> behaviors{
        Deformation{.behavior = BendDeformation{}}, Deformation{.behavior = WaveDeformation{}},
        Deformation{.behavior = ExpandDeformation{}},
        Deformation{.behavior = DisplacementMapDeformation{},
                    .influence = DeformationInfluence{AssetId::create("field").value()}},
        Deformation{.behavior = InteractiveRippleDeformation{}}};
    for (const auto& deformation : behaviors) {
        const auto kind = registry::deformation_behavior[deformation.behavior.index()];
        auto value = node("shape");
        value.attachments = {Mesh{.primitive = MeshPrimitive::Plane}, deformation};
        value.grid_mesh = GridMesh{4, 4};
        REQUIRE(validate_stage_node(value, StageSpace::World3D));
        std::size_t count = 0;
        for (const auto& item : registry::parameters) {
            if (item.behavior != kind)
                continue;
            ++count;
            const auto path =
                "deformation." + std::string(kind) + "." + std::string(item.parameter);
            CAPTURE(path);
            const bool number = item.type == registry::ParameterType::number;
            const auto same = [&](double x) -> StageParameterValue {
                return number ? StageParameterValue{x} : StageParameterValue{std::array{x, x}};
            };
            // The C++ default is the contract default.
            const auto initial = stage_parameter(value.attachments, false, path);
            REQUIRE(initial);
            if (number)
                CHECK(std::get<double>(*initial) == item.default_value[0]);
            else
                CHECK(std::get<std::array<double, 2>>(*initial) ==
                      std::array{item.default_value[0], item.default_value[1]});
            // Each end of the domain survives storage as a float, and nothing beyond it is taken.
            for (const double edge :
                 {std::max(item.minimum, -1000000.), std::min(item.maximum, 1000000.)}) {
                auto changed = value.attachments;
                REQUIRE(set_stage_parameter(changed, false, path, same(edge)));
                auto edited = value;
                edited.attachments = changed;
                CHECK(validate_stage_node(edited, StageSpace::World3D));
            }
            auto changed = value.attachments;
            if (std::isfinite(item.maximum) && item.maximum < 1e30)
                CHECK_FALSE(set_stage_parameter(changed, false, path, same(item.maximum * 2)));
            CHECK_FALSE(set_stage_parameter(changed, false, path,
                                            same(std::numeric_limits<double>::infinity())));
        }
        CHECK(count >= 3);
        CHECK_FALSE(stage_parameter(value.attachments, false, "deformation.sway.amplitude"));
    }
    auto map = node("map");
    map.attachments = {Mesh{.primitive = MeshPrimitive::Plane},
                       Deformation{.behavior = DisplacementMapDeformation{}}};
    map.grid_mesh = GridMesh{4, 4};
    const auto missing = validate_stage_node(map, StageSpace::World3D);
    REQUIRE_FALSE(missing);
    CHECK(missing.error().front().code == "spatial.deformation_requires_influence");
}

TEST_CASE("Interactive Ripple evaluates radial Canvas and out-of-plane World curves and honors "
          "center modes",
          "[spatial][deformation]")
{
    const Vec2 size{40, 20};
    const auto ripple = [&](InteractiveRippleDeformation value, double seconds = 0,
                            bool y_up = false, std::optional<Vec2> pointer_uv = std::nullopt) {
        return sample_deformation(Deformation{.behavior = value}, size, seconds, y_up, pointer_uv);
    };

    // Parameter mode: Canvas moves radially within radius and stops outside it.
    const InteractiveRippleDeformation authored{
        .center_mode = RippleCenterMode::parameter,
        .center = {.5f, .5f},
        .radius = 20,
        .amplitude = 4,
        .wavelength = 40,
        .speed = 10,
        .phase = 0,
    };
    const auto canvas_sample = ripple(authored, 0, false);
    REQUIRE(canvas_sample.curve);
    CHECK(canvas_sample.curve->kind == CurveSample::Kind::Ripple);
    CHECK(canvas_sample.reach.x == Catch::Approx(4.f / 40.f));
    CHECK(canvas_sample.reach.y == Catch::Approx(4.f / 20.f));
    check_reach(canvas_sample, size);
    // At center (dist=0) -> 0; at 10 units right (u=0.75, v=0.5): t=0.5, env=0.5, sin(pi/2)=1 -> +2
    check_curve(canvas_sample, size, {.5f, .5f}, {});
    check_curve(canvas_sample, size, {.75f, .5f}, {2, 0, 0});
    check_curve(canvas_sample, size, {.25f, .5f}, {-2, 0, 0});
    check_curve(canvas_sample, size, {.5f, 1.f}, {0, 2, 0});
    // Outside radius (dist=20 at u=1, v=0.5) -> 0.
    check_curve(canvas_sample, size, {1.f, .5f}, {});

    // World3D moves out of the plane (+Z) and preserves smooth peak at center when phase=90.
    auto world_authored = authored;
    world_authored.phase = 90;
    const auto world_sample = ripple(world_authored, 0, true);
    REQUIRE(world_sample.curve);
    CHECK(world_sample.reach == Vec2{});
    check_curve(world_sample, size, {.5f, .5f}, {0, 0, 4});
    check_curve(world_sample, size, {1.f, .5f}, {});

    // Clock advances phase radially; 4 seconds at speed 10 / wavelength 40 repeats identically.
    const auto advanced = ripple(authored, 1.0, false);
    const auto repeated = ripple(authored, 4.0, false);
    CHECK(advanced.curve->phase != Catch::Approx(canvas_sample.curve->phase));
    CHECK(repeated.curve->phase == Catch::Approx(canvas_sample.curve->phase).margin(1e-5));

    // Zero amplitude or zero radius draws flat.
    auto zero_radius = authored;
    zero_radius.radius = 0;
    CHECK_FALSE(ripple(zero_radius).curve.has_value());
    CHECK(ripple(zero_radius).reach == Vec2{});

    // Pointer mode: neutral without pointer or outside [0, 1]^2, active inside, preserving reach.
    auto pointer_mode = authored;
    pointer_mode.center_mode = RippleCenterMode::pointer;
    const auto absent = ripple(pointer_mode, 0, false, std::nullopt);
    CHECK_FALSE(absent.curve.has_value());
    CHECK(absent.reach == canvas_sample.reach);
    CHECK_FALSE(ripple(pointer_mode, 0, false, Vec2{-0.01f, 0.5f}).curve.has_value());
    CHECK_FALSE(ripple(pointer_mode, 0, false, Vec2{0.5f, 1.01f}).curve.has_value());
    const auto hovered = ripple(pointer_mode, 0, false, Vec2{0.25f, 0.5f});
    REQUIRE(hovered.curve);
    check_curve(hovered, size, {.25f, .5f}, {});
    check_curve(hovered, size, {.5f, .5f}, {2, 0, 0});
    // Parameter mode ignores pointer_uv independently.
    const auto param_with_pointer = ripple(authored, 0, false, Vec2{0.25f, 0.5f});
    CHECK(param_with_pointer.curve == canvas_sample.curve);
}

TEST_CASE("Interactive Ripple pointer resolution respects topmost admitting viewport, transforms, "
          "blocking UI and capture",
          "[spatial][deformation]")
{
    const auto make_ripple = [](RippleCenterMode mode) {
        return Deformation{.behavior = InteractiveRippleDeformation{
                               .center_mode = mode, .radius = 20, .amplitude = 4}};
    };

    // Transformed Canvas sprite: translated (20, 10), rotated 90 deg clockwise, scaled (2, 1),
    // bounds {0, 0, 20, 20}. Local (u, v) -> (20 - 20*v, 10 + 40*u).
    const StageMountKey mount{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                              id<StageMountSlotId>("c")};
    const StageOccurrenceId cam_occ = StageOccurrenceId::from_number(1);
    const StageOccurrenceId canvas_occ = StageOccurrenceId::from_number(10);
    const StageOccurrenceId group_occ = StageOccurrenceId::from_number(11);
    const StageOccurrenceId param_occ = StageOccurrenceId::from_number(12);
    Transform xform{};
    xform.position = {70, 20, 0};
    xform.rotation = {0, 0, 90};
    xform.scale = {2, 1, 1};
    const auto projected = local_matrix(xform).value();
    CanvasSpriteDraw sprite{.node = canvas_occ,
                            .attachment_index = 0,
                            .visual = Visual{.bounds = {0, 0, 20, 20}},
                            .corners = {},
                            .canvas = {},
                            .projected = projected,
                            .deformation = make_ripple(RippleCenterMode::pointer)};
    // Parameter-mode sprite must not be included in pointer resolution.
    CanvasSpriteDraw param_sprite = sprite;
    param_sprite.node = param_occ;
    param_sprite.deformation = make_ripple(RippleCenterMode::parameter);

    // Flattened group with flattenBounds.
    CanvasGroupFrame group;
    group.frame = identity_matrix;
    group.frame_inverse = identity_matrix;
    group.bounds = Rect{60, 60, 20, 20};
    group.deformation = make_ripple(RippleCenterMode::pointer);

    CanvasStageOutputFrame canvas_top{
        .stage = mount,
        .camera = cam_occ,
        .viewport = {0, 0, 100, 100},
        .admits_input = true,
        .sprites = {sprite, param_sprite},
        .regions = {},
    };
    canvas_top.groups.emplace(group_occ, group);

    // Lower overlapping Canvas viewport containing a sprite at (5, 5) to (15, 15) where top misses.
    CanvasSpriteDraw low_sprite{.node = canvas_occ,
                                .attachment_index = 0,
                                .visual = Visual{.bounds = {5, 5, 10, 10}},
                                .corners = {},
                                .canvas = {},
                                .projected = identity_matrix,
                                .deformation = make_ripple(RippleCenterMode::pointer)};
    CanvasStageOutputFrame canvas_low{
        .stage = mount,
        .camera = cam_occ,
        .viewport = {0, 0, 100, 100},
        .admits_input = true,
        .sprites = {low_sprite},
        .regions = {},
    };

    // Display-only output on top must never acquire authority or block lower admitting viewport.
    CanvasStageOutputFrame display_only = canvas_low;
    display_only.admits_input = false;

    const std::array stack{
        RipplePointerOutput{canvas_low.stage, canvas_low.viewport, true, &canvas_low, nullptr},
        RipplePointerOutput{canvas_top.stage, canvas_top.viewport, true, &canvas_top, nullptr},
        RipplePointerOutput{display_only.stage, display_only.viewport, false, &display_only,
                            nullptr}};

    // Pointer hits transformed sprite at local (10, 5) -> UV (0.5, 0.25).
    const auto transformed_point = transform_point(projected, {10, 5, 0});
    const auto hit_top =
        resolve_ripple_pointer_uvs(stack, Vec2{transformed_point.x, transformed_point.y});
    REQUIRE(hit_top.size() == 1);
    REQUIRE(hit_top.contains(canvas_occ));
    CHECK(hit_top.at(canvas_occ).x == Catch::Approx(0.5f).margin(1e-4));
    CHECK(hit_top.at(canvas_occ).y == Catch::Approx(0.25f).margin(1e-4));
    CHECK_FALSE(hit_top.contains(param_occ));

    const auto local =
        resolve_local_pointer_uvs(stack, Vec2{transformed_point.x, transformed_point.y});
    REQUIRE(local.contains(param_occ));
    CHECK(local.at(param_occ) == hit_top.at(canvas_occ));
    CHECK(resolve_local_pointer_uvs(stack, Vec2{65, 75}).at(group_occ) == Vec2{.25f, .75f});

    auto fitted = stack;
    fitted[1].content_rect = [](const auto&) { return Rect{0, .2f, 1, .5f}; };
    const auto fitted_hit =
        resolve_ripple_pointer_uvs(fitted, Vec2{transformed_point.x, transformed_point.y});
    REQUIRE(fitted_hit.contains(canvas_occ));
    CHECK(fitted_hit.at(canvas_occ).y == Catch::Approx(.1f).margin(1e-4));
    const auto margin = transform_point(projected, {10, 2, 0});
    CHECK(resolve_ripple_pointer_uvs(fitted, Vec2{margin.x, margin.y}).empty());

    // Flattened group hit at (65, 75) -> local UV (0.25, 0.75).
    const auto hit_group = resolve_ripple_pointer_uvs(stack, Vec2{65, 75});
    REQUIRE(hit_group.contains(group_occ));
    CHECK(hit_group.at(group_occ).x == Catch::Approx(0.25f).margin(1e-4));
    CHECK(hit_group.at(group_occ).y == Catch::Approx(0.75f).margin(1e-4));

    // Pointer at (10, 10) misses in canvas_top; MUST NOT fall through to canvas_low!
    CHECK(resolve_ripple_pointer_uvs(stack, Vec2{10, 10}).empty());

    // Display-only output alone never acquires authority.
    const std::array display_only_stack{RipplePointerOutput{
        display_only.stage, display_only.viewport, false, &display_only, nullptr}};
    CHECK(resolve_ripple_pointer_uvs(display_only_stack, Vec2{10, 10}).empty());

    // Blocking UI (admitted=false), active capture, and absent pointer all yield neutral.
    CHECK(resolve_ripple_pointer_uvs(stack, Vec2{transformed_point.x, transformed_point.y}, false,
                                     false)
              .empty());
    CHECK(resolve_ripple_pointer_uvs(stack, Vec2{transformed_point.x, transformed_point.y}, true,
                                     true)
              .empty());
    CHECK(resolve_ripple_pointer_uvs(stack, std::nullopt, true, false).empty());

    // World3D undeformed plane ray intersection.
    const StageOccurrenceId world_occ = StageOccurrenceId::from_number(20);
    Transform cam_xform{};
    cam_xform.position = {0, 0, 5};
    WorldDraw plane_draw{.node = world_occ,
                         .attachment_index = 0,
                         .attachment = Mesh{.primitive = MeshPrimitive::Plane},
                         .world = identity_matrix,
                         .shape = Rect{-0.5f, -0.5f, 1.f, 1.f},
                         .transparent = false,
                         .deformation = make_ripple(RippleCenterMode::pointer)};
    WorldStageOutputFrame world_out{
        .stage = mount,
        .camera = cam_occ,
        .viewport = {0, 0, 100, 100},
        .admits_input = true,
        .projection = Orthographic3D{2, 0.1f, 100.f},
        .camera_world = local_matrix(cam_xform).value(),
        .matrices = {},
        .draws = {plane_draw},
        .regions = {},
    };

    const std::array world_stack{
        RipplePointerOutput{world_out.stage, world_out.viewport, true, nullptr, &world_out}};
    // Viewport center (50, 50) hits plane center (u=0.5, v=0.5).
    const auto world_center = resolve_ripple_pointer_uvs(world_stack, Vec2{50, 50});
    REQUIRE(world_center.contains(world_occ));
    CHECK(world_center.at(world_occ).x == Catch::Approx(0.5f).margin(1e-4));
    CHECK(world_center.at(world_occ).y == Catch::Approx(0.5f).margin(1e-4));
    // Quarter right & up: x=62.5 (world x=+0.25 -> u=0.75), y=37.5 (world y=+0.25 -> v=0.25).
    const auto world_q = resolve_ripple_pointer_uvs(world_stack, Vec2{62.5f, 37.5f});
    REQUIRE(world_q.contains(world_occ));
    CHECK(world_q.at(world_occ).x == Catch::Approx(0.75f).margin(1e-4));
    CHECK(world_q.at(world_occ).y == Catch::Approx(0.25f).margin(1e-4));
    // Outside plane (x=90 -> world x=+0.8 > 0.5) -> neutral.
    CHECK(resolve_ripple_pointer_uvs(world_stack, Vec2{90, 50}).empty());
}

TEST_CASE("Weighted transform slots own separate, checked addresses",
          "[spatial][deformation][parameters]")
{
    using Writer = stage_node_registry::ParameterWriter;
    WeightedTransformDeformation slots;
    slots.slots[0].emplace();
    slots.slots[1].emplace();
    slots.slots[3].emplace();
    auto jaw = node("face");
    jaw.attachments.emplace_back(filled({0, 0, 10, 20}));
    jaw.attachments.emplace_back(Deformation{.behavior = slots});
    jaw.grid_mesh = GridMesh{4, 8};
    const auto code = [](const StageNode& value) {
        const auto result = validate_stage_node(value, StageSpace::Canvas2D);
        return result ? std::string{} : result.error().front().code;
    };
    CHECK(code(jaw) == "spatial.deformation_requires_influence");
    std::get<Deformation>(jaw.attachments.back()).influence =
        DeformationInfluence{.image = AssetId::create("weights").value()};
    CHECK(code(jaw).empty());
    auto wrong = jaw;
    std::get<WeightedTransformDeformation>(std::get<Deformation>(wrong.attachments.back()).behavior)
        .slots[3]
        ->pivot.x = 17;
    CHECK(code(wrong) == "spatial.invalid_deformation");

    const std::string prefix = "deformation.weightedTransform.";
    std::map<std::string, StageParameterValue> written;
    double next = 2;
    for (const auto* slot : {"r", "g", "a"})
        for (const auto* parameter : {"pivot", "translation", "scale", "rotation"}) {
            const auto path = prefix + slot + "." + parameter;
            const StageParameterValue value =
                parameter == std::string_view("rotation")
                    ? StageParameterValue{next}
                    : StageParameterValue{std::array{next, next + .5}};
            next += 1;
            CAPTURE(path);
            for (const auto writer :
                 {Writer::compositionInput, Writer::motionTrack, Writer::scene, Writer::lua})
                CHECK(valid_stage_parameter(path, value, writer));
            REQUIRE(set_stage_parameter(jaw.attachments, false, path, value));
            written.emplace(path, value);
        }
    for (const auto& [path, value] : written) {
        CAPTURE(path);
        CHECK(stage_parameter(jaw.attachments, false, path) == value);
    }
    // An absent slot, a wrong selector and a missing one name nothing on this Node.
    for (const auto* path : {"b.rotation", "x.rotation", "rotation", "r", "r.", "rg.rotation",
                             "r.speed", ".rotation"}) {
        CAPTURE(path);
        CHECK_FALSE(stage_parameter(jaw.attachments, false, prefix + path));
        CHECK_FALSE(set_stage_parameter(jaw.attachments, false, prefix + path, 1.));
    }
    CHECK_FALSE(stage_parameter(jaw.attachments, false, "deformation.sway.amplitude"));
    CHECK_FALSE(set_stage_parameter(jaw.attachments, false, prefix + "r.scale",
                                    std::array<double, 2>{1, 1025}));

    using Error = stage_node_registry::ParameterError;
    const auto error = [](std::string_view influence) {
        return stage_node_registry::resolve_parameter(
                   {"deformation", "weightedTransform", influence, "scale"}, Writer::authored)
            .error;
    };
    CHECK(error("a") == Error::none);
    CHECK(error("") == Error::invalid_influence);
    CHECK(error("x") == Error::invalid_influence);
    const WeightedTransformSlot rest;
    const auto fallback = [](std::string_view parameter) {
        return stage_node_registry::resolve_parameter(
                   {"deformation", "weightedTransform", "r", parameter}, Writer::authored)
            .descriptor->default_value;
    };
    using Default = std::array<double, 3>;
    CHECK(fallback("pivot") == Default{rest.pivot.x, rest.pivot.y});
    CHECK(fallback("translation") == Default{rest.translation.x, rest.translation.y});
    CHECK(fallback("scale") == Default{rest.scale.x, rest.scale.y});
    CHECK(fallback("rotation") == Default{rest.rotation});
}

TEST_CASE("Stage parameters resolve one address each and refuse the rest", "[spatial][parameters]")
{
    namespace registry = stage_node_registry;
    using Error = registry::ParameterError;
    using Writer = registry::ParameterWriter;
    const auto error = [](registry::ParameterAddress address, Writer writer = Writer::authored) {
        return registry::resolve_parameter(address, writer).error;
    };
    CHECK(error({"deformation", "sway", {}, "amplitude"}) == Error::none);
    CHECK(error({"compositing", {}, {}, "mask.cutoff"}) == Error::none);
    CHECK(error({"deformation", {}, {}, "amplitude"}) == Error::unknown_address);
    CHECK(error({"deformation", "bend", {}, "amplitude"}) == Error::unknown_address);
    CHECK(error({"compositing", {}, {}, "blendMode"}) == Error::unknown_address);
    CHECK(error({"deformation", "sway", "r", "amplitude"}) == Error::invalid_influence);
    CHECK(error({"deformation", "sway", {}, "amplitude"}, Writer::reactiveDriver) == Error::none);
    CHECK(error({"deformation", "sway", {}, "amplitude"}, Writer::stageController) == Error::none);
    CHECK(error({"deformation", "sway", {}, "amplitude"}, static_cast<Writer>(7)) ==
          Error::unsupported_writer);

    // The struct defaults repeat the contract's, which the Save Contract omits.
    const auto expected = [](std::string_view attachment, std::string_view behavior,
                             std::string_view parameter) {
        return registry::resolve_parameter({attachment, behavior, {}, parameter}, Writer::authored)
            .descriptor->default_value;
    };
    const SwayDeformation sway;
    const VisualMask mask{.source = AssetId::create("mask").value()};
    using Default = std::array<double, 3>;
    CHECK(expected("deformation", "sway", "direction") ==
          Default{sway.direction.x, sway.direction.y});
    CHECK(expected("deformation", "sway", "amplitude") == Default{sway.amplitude});
    CHECK(expected("deformation", "sway", "frequency") == Default{sway.frequency});
    CHECK(expected("deformation", "sway", "tilt") == Default{sway.tilt});
    CHECK(expected("deformation", "sway", "phase") == Default{sway.phase});
    CHECK(expected("deformation", "sway", "anchor") == Default{sway.anchor.x, sway.anchor.y});
    CHECK(expected("compositing", {}, "mask.offset") == Default{mask.offset.x, mask.offset.y});
    CHECK(expected("compositing", {}, "mask.scale") == Default{mask.scale.x, mask.scale.y});
    CHECK(expected("compositing", {}, "mask.rotation") == Default{mask.rotation});
    CHECK(expected("compositing", {}, "mask.cutoff") == Default{mask.cutoff});
    CHECK(expected("compositing", {}, "mask.feather") == Default{mask.feather});
    const Emission emission;
    CHECK(expected("compositing", {}, "emission.strength") == Default{emission.strength});
    CHECK(expected("compositing", {}, "emission.tint") ==
          Default{emission.tint.r, emission.tint.g, emission.tint.b});
    const AudioSource audio{.asset = AssetId::create("loop").value()};
    CHECK(expected("audioSource", {}, "gain") == Default{audio.gain});
    CHECK(expected("audioSource", {}, "pitch") == Default{audio.pitch});
    CHECK(error({"audioSource", {}, {}, "playing"}) == Error::unknown_address);
    CHECK(error({"compositing", {}, {}, "emission.tint"}, Writer::reactiveDriver) ==
          Error::unsupported_writer);
    CHECK_FALSE(valid_reactive_driver(
        ReactiveDriver{ReactiveProperty::StageParameter, "compositing.emission.tint",
                       LayoutClockDomain::Gameplay, PointerParallax{Vec2{1, 1}, 1, 0}}));
    CHECK(valid_reactive_driver(
        ReactiveDriver{ReactiveProperty::StageParameter, "compositing.emission.strength",
                       LayoutClockDomain::Gameplay, PointerParallax{1.0, 1, 0}}));
}

TEST_CASE("Visual Masks validate their target, transform and thresholds",
          "[spatial][compositing][visual-mask]")
{
    const auto code = [](const StageNode& value, StageSpace space = StageSpace::Canvas2D) {
        const auto result = validate_stage_node(value, space);
        return result ? std::string{} : result.error().front().code;
    };
    const VisualMask base{.source = AssetId::create("mask").value()};
    const auto drawable = [&](const VisualMask& mask) {
        auto value = node("masked");
        value.attachments.emplace_back(filled({0, 0, 10, 10}));
        value.attachments.emplace_back(Compositing{.mask = mask});
        return value;
    };
    CHECK(code(drawable(base)).empty());
    CHECK(code(drawable(base), StageSpace::World3D).empty());
    const float infinite = std::numeric_limits<float>::infinity();
    const auto invalid = [&](auto change) {
        auto mask = base;
        change(mask);
        return code(drawable(mask)) == "spatial.invalid_visual_mask";
    };
    CHECK(invalid([&](auto& mask) { mask.offset.x = infinite; }));
    CHECK(invalid([](auto& mask) { mask.scale.y = 0; }));
    CHECK(invalid([&](auto& mask) { mask.rotation = infinite; }));
    CHECK(invalid([](auto& mask) { mask.cutoff = 1.5f; }));
    CHECK(invalid([](auto& mask) { mask.feather = -.1f; }));

    // A mask needs artwork, even next to a clip that does not.
    auto empty = clipped("clip", {0, 0, 10, 10}, {});
    std::get<Compositing>(empty.attachments.front()).mask = base;
    CHECK(code(empty) == "spatial.attachment_conflict");

    auto local = base;
    local.coordinates = stage_node_registry::VisualMaskCoordinates::local;
    auto group = node("group");
    group.flatten = true;
    group.attachments.emplace_back(Compositing{.mask = local});
    CHECK(code(group) == "spatial.visual_mask_requires_bounds");
    group.flatten_bounds = Rect{0, 0, 10, 10};
    CHECK(code(group).empty());
}

TEST_CASE("Blur requires a flattened group and a bounded radius", "[spatial][compositing][blur]")
{
    const auto code = [](float radius, bool flatten) {
        auto value = node("group");
        value.flatten = flatten;
        value.attachments.emplace_back(filled({0, 0, 10, 10}));
        value.attachments.emplace_back(Compositing{.blur_radius = radius});
        const auto result = validate_stage_node(value, StageSpace::Canvas2D);
        return result ? std::string{} : result.error().front().code;
    };
    CHECK(code(64, true).empty());
    CHECK(code(0, false).empty());
    for (const float radius : {-1.f, 64.5f, std::numeric_limits<float>::quiet_NaN()})
        CHECK(code(radius, true) == "spatial.invalid_blur");
    CHECK(code(1, false) == "spatial.invalid_blur");
}

TEST_CASE("Stage parameters layer desired, replace, finite and additive values in order",
          "[spatial][compositing][motion-track]")
{
    const std::string blur{stage_blur_parameter}, cutoff = "compositing.mask.cutoff",
                                                  amplitude = "deformation.sway.amplitude",
                                                  direction = "deformation.sway.direction";
    auto group = node("group");
    group.flatten = true;
    group.flatten_bounds = Rect{0, 0, 10, 10};
    group.grid_mesh = GridMesh{.columns = 4, .rows = 4};
    group.attachments.emplace_back(Compositing{
        .mask = VisualMask{.source = AssetId::create("mask").value(),
                           .coordinates = stage_node_registry::VisualMaskCoordinates::local},
        .blur_radius = 3});
    group.attachments.emplace_back(Deformation{.behavior = SwayDeformation{.amplitude = 2}});
    auto plain = node("plain");
    plain.attachments.emplace_back(filled({0, 0, 10, 10}));
    CanvasFixture fixture;
    REQUIRE(fixture.admit({group, plain}).empty());
    const auto key = fixture.key("group");
    const auto bind = [&](StageNodeKey target, StageParameterOverride patch) {
        const auto result = fixture.occurrences.bind_desired_parameters({{target, patch}});
        return result ? std::string{} : result.error().front().code;
    };
    const auto occurrence = fixture.occurrences.resolve(key)->occurrence;
    StageEvaluationSamples samples;
    const auto frame = [&] {
        const auto& snapshot = fixture.occurrences.snapshot();
        auto result = evaluate_canvas_output(snapshot.stages.front(), snapshot.outputs.front(),
                                             {0, 0, 100, 100}, snapshot.desired, samples);
        REQUIRE(result);
        return result.value().groups.at(occurrence);
    };
    CHECK(frame().blur_radius == 3);
    // Zero is a value of its own, not the absence of one.
    REQUIRE(bind(key, {{blur, 0.}, {cutoff, 0.}}).empty());
    CHECK(frame().blur_radius == 0);
    CHECK(frame().visual_mask->cutoff == 0);

    samples.parameter_motion_replace[occurrence][blur] = 20.;
    CHECK(frame().blur_radius == 20);
    samples.parameter_motion_finite[occurrence][blur] = 10.;
    CHECK(frame().blur_radius == 10);
    samples.parameter_motion_additive[occurrence][blur] = 4.;
    samples.parameter_motion_additive[occurrence][amplitude] = 5.;
    CHECK(frame().blur_radius == 14);
    CHECK(std::get<SwayDeformation>(frame().deformation->behavior).amplitude == 7);
    // Blended results return to their domain. A canceled direction keeps the value below it.
    samples.parameter_motion_additive[occurrence][blur] = 100.;
    samples.parameter_motion_additive[occurrence][cutoff] = -1.;
    samples.parameter_motion_additive[occurrence][direction] = std::array<double, 2>{-1, 0};
    CHECK(frame().blur_radius == 64);
    CHECK(frame().visual_mask->cutoff == 0);
    CHECK(std::get<SwayDeformation>(frame().deformation->behavior).direction == Vec2{1, 0});
    samples = {};
    CHECK(frame().blur_radius == 0);
    REQUIRE(bind(key, {}).empty());
    CHECK(frame().blur_radius == 3);

    CHECK_FALSE(bind(key, {{blur, 65.}}).empty());
    CHECK_FALSE(bind(key, {{"compositing.mask.scale", std::array<double, 2>{1, 0}}}).empty());
    CHECK_FALSE(bind(key, {{cutoff, std::array<double, 2>{0, 0}}}).empty());
    CHECK_FALSE(bind(key, {{"compositing.blendMode", 1.}}).empty());
    CHECK_FALSE(bind(fixture.key("plain"), {{blur, 1.}}).empty());
    CHECK_FALSE(bind(fixture.key("plain"), {{amplitude, 1.}}).empty());
    CHECK(frame().blur_radius == 3);
}

TEST_CASE("World plane Sway follows saved and animated parameters",
          "[spatial][world][deformation][motion-track]")
{
    const std::string amplitude = "deformation.sway.amplitude";
    const auto stage_id = id<StageId>("world");
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Perspective3D{}});
    auto banner = node("banner");
    banner.transform.position.z = -5;
    SECTION("plane") { banner.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Plane}); }
    SECTION("emitting billboard")
    {
        banner.transform.billboard = Billboard::Full;
        banner.attachments.emplace_back(filled({0, 0, 1, 1}));
        banner.attachments.emplace_back(Compositing{.emission = Emission{}});
    }
    banner.attachments.emplace_back(Deformation{.behavior = SwayDeformation{.amplitude = 2}});
    banner.grid_mesh = GridMesh{.columns = 4, .rows = 4};
    SpatialDefinitions source;
    source.stages.emplace(stage_id, Stage{stage_id,
                                          StageSpace::World3D,
                                          {camera, banner},
                                          {{address({"camera"}), ViewportOutput{}}}});
    StageOccurrences occurrences;
    const auto mounted = mount(shell(), "main", "world");
    REQUIRE(occurrences.recompose(source, {mounted}));
    const StageNodeKey key{mounted.key, address({"banner"})};
    const auto occurrence = occurrences.resolve(key)->occurrence;
    StageEvaluationSamples samples;
    const auto sway = [&] {
        const auto& snapshot = occurrences.snapshot();
        auto frame = evaluate_world_output(snapshot.stages.front(), snapshot.outputs.front(),
                                           {0, 0, 100, 100}, snapshot.desired, samples);
        REQUIRE(frame);
        REQUIRE(frame.value().draws.size() == 1);
        REQUIRE(frame.value().draws.front().deformation);
        CHECK(frame.value().draws.front().grid_mesh == banner.grid_mesh);
        CHECK(frame.value().draws.front().emission.has_value() ==
              (banner.transform.billboard == Billboard::Full));
        return std::get<SwayDeformation>(frame.value().draws.front().deformation->behavior)
            .amplitude;
    };
    CHECK(sway() == 2);
    REQUIRE(occurrences.bind_desired_parameters({{key, {{amplitude, 0.}}}}));
    CHECK(sway() == 0);
    samples.parameter_motion_replace[occurrence][amplitude] = 3.;
    samples.parameter_motion_additive[occurrence][amplitude] = 1.;
    CHECK(sway() == 4);
}

TEST_CASE("Every live blur writer is known before the revision is realized",
          "[spatial][compositing][blur][motion-track]")
{
    auto group = node("group");
    group.flatten = true;
    auto still = group;
    still.id = id<StageNodeId>("still");
    CanvasFixture fixture;
    const auto writers = [&] {
        const auto& snapshot = fixture.occurrences.snapshot();
        auto result = stage_blur_writers(snapshot, snapshot.stages.front());
        REQUIRE(result);
        return result.value().size();
    };
    REQUIRE(fixture.admit({group, still}).empty());
    CHECK(writers() == 0);
    fixture.occurrences.bind_blur_reservations({fixture.key("group")});
    CHECK(writers() == 1);
    // The next projection starts without the reservation.
    REQUIRE(fixture.admit({group, still}).empty());
    CHECK(writers() == 0);

    MotionOscillate wave{{}, MotionOscillationKind::Parameter, 8, 1000};
    wave.parameter = stage_blur_parameter;
    still.ambient_motion = MotionTrack{.id = id<MotionTrackId>("pulse"),
                                       .duration_ms = 1000,
                                       .root = {1000, wave},
                                       .loop = MotionTrackLoop::Loop,
                                       .blend = MotionBlend::Additive};
    CanvasFixture pulsing;
    REQUIRE(pulsing.admit({group, still}).empty());
    const auto& snapshot = pulsing.occurrences.snapshot();
    const auto& stage = snapshot.stages.front();
    const auto occurrence = pulsing.occurrences.resolve(pulsing.key("still"))->occurrence;
    const auto reserved = stage_blur_writers(snapshot, stage);
    REQUIRE(reserved);
    CHECK(reserved.value() == std::set{occurrence});
    const auto scrub = [&](double elapsed) {
        const auto sampled = sample_static_stage_motion(snapshot, stage, elapsed);
        REQUIRE(sampled);
        auto frame = evaluate_canvas_output(stage, snapshot.outputs.front(), {0, 0, 100, 100},
                                            snapshot.desired, sampled.value().eval);
        REQUIRE(frame);
        return frame.value().groups.at(occurrence).blur_radius;
    };
    CHECK(scrub(250) == Approx(8));
    CHECK(scrub(750) == 0);
    CHECK(scrub(250) == Approx(8));
}

TEST_CASE("Child clips intersect along ancestors and never touch the owner or its input",
          "[spatial][compositing]")
{
    auto inner = clipped("inner", {20, 20, 60, 60}, {drawn("leaf", {0, 0, 100, 100})});
    inner.transform.position = {10, 0, 0};
    inner.attachments.emplace_back(filled({0, 0, 100, 100}));
    inner.children.front().attachments.emplace_back(
        InputRegion{.id = id<InputRegionId>("region"), .shape = Rect{0, 0, 100, 100}});
    auto outer = clipped("outer", {0, 0, 50, 90}, {inner});
    outer.attachments.emplace_back(filled({0, 0, 100, 100}));
    CanvasFixture fixture;
    REQUIRE(fixture.admit({outer}).empty());
    const auto frame = fixture.frame();
    REQUIRE(frame.sprites.size() == 3);
    CHECK_FALSE(frame.sprites[0].clip);
    CHECK(frame.sprites[1].clip == Rect{0, 0, 50, 90});
    CHECK(frame.sprites[2].clip == Rect{30, 20, 20, 60});
    // Clipping is visual only: input keeps the authored region.
    REQUIRE(frame.regions.size() == 1);
    CHECK(std::get<Rect>(frame.regions.front().region.shape) == Rect{0, 0, 100, 100});
    const auto pick = [&](Vec2 point) {
        return pick_canvas_output(frame, point, [](auto, const auto&, auto) { return 1.f; })
            .has_value();
    };
    CHECK(pick({40, 40}));
    CHECK(pick({95, 95}));

    // Disjoint ancestors leave an empty clip rather than an unclipped draw.
    CanvasFixture disjoint;
    REQUIRE(disjoint
                .admit({clipped(
                    "outer", {0, 0, 10, 10},
                    {clipped("inner", {50, 50, 10, 10}, {drawn("leaf", {0, 0, 100, 100})})})})
                .empty());
    const auto empty = disjoint.frame();
    REQUIRE(empty.sprites.size() == 1);
    REQUIRE(empty.sprites.front().clip);
    CHECK((empty.sprites.front().clip->width == 0 || empty.sprites.front().clip->height == 0));
}

TEST_CASE("A turned child clip needs an isolated group and never widens", "[spatial][compositing]")
{
    const std::vector leaf{drawn("leaf", {0, 0, 100, 100})};
    const auto clip = [&](Transform transform) {
        auto result = clipped("clip", {0, 0, 40, 20}, leaf);
        result.transform = transform;
        return result;
    };
    const auto isolated = [](StageNode value) {
        value.flatten = true;
        value.flatten_bounds = Rect{0, 0, 100, 100};
        return value;
    };
    CanvasFixture fixture;
    CHECK(fixture.admit({clip(turned(30))}) == "spatial.clip_requires_isolation");
    CHECK(fixture.admit({isolated(clip(turned(30)))}).empty());
    CHECK(fixture.frame().sprites.front().clip == Rect{0, 0, 40, 20});

    auto turned_parent = node("parent");
    turned_parent.transform = turned(30);
    turned_parent.children = {clip({})};
    CHECK(fixture.admit({turned_parent}) == "spatial.clip_requires_isolation");
    CHECK(fixture.admit({isolated(turned_parent)}).empty());
    // A flattened group without bounds draws in target coordinates and cannot isolate.
    auto plain = turned_parent;
    plain.flatten = true;
    CHECK(fixture.admit({plain}) == "spatial.clip_requires_isolation");

    // Shear: a quarter-unequal scale above a turned node.
    auto sheared = node("parent");
    sheared.transform.scale = {3, 1, 1};
    sheared.children = {clip(turned(45))};
    CHECK(fixture.admit({sheared}) == "spatial.clip_requires_isolation");

    CHECK(fixture.admit({clip(turned(90, {50, 0, 0}))}).empty());
    const auto quarter = fixture.frame().sprites.front().clip;
    REQUIRE(quarter);
    CHECK(quarter->x == Approx(30));
    CHECK(quarter->y == Approx(0).margin(.001));
    CHECK(quarter->width == Approx(20));
    CHECK(quarter->height == Approx(40));

    // Motion that would turn an unisolated clip is refused before it can play.
    const auto animated = [&](StageNode value, MotionProperty property, MotionValue from,
                              MotionValue to) {
        value.ambient_motion =
            MotionTrack{id<MotionTrackId>("sway"),
                        1000,
                        {1000, MotionKeyframes{{{}, property, {}}, {{0, from}, {1000, to}}}}};
        return value;
    };
    const auto swaying =
        animated(clip({}), MotionProperty::Rotation, Quaternion{}, euler_yxz_degrees({0, 0, 20}));
    CHECK(fixture.admit({swaying}) == "spatial.clip_requires_isolation");
    CHECK(fixture.admit({isolated(swaying)}).empty());
    CHECK(fixture.admit({animated(clip({}), MotionProperty::Position, Vec3{}, Vec3{9, 0, 0})})
              .empty());

    // A later incompatible write is refused as a whole and leaves the stage as it was.
    REQUIRE(fixture.admit({clip({})}).empty());
    REQUIRE(fixture.move("clip", {.position = Vec3{5, 0, 0}}).empty());
    const auto before = fixture.occurrences.snapshot().desired;
    for (const char* name : {"clip", "camera"})
        CHECK(fixture.move(name, {.rotation = euler_yxz_degrees({0, 0, 10})}) ==
              "spatial.clip_requires_isolation");
    CHECK(fixture.occurrences.snapshot().desired == before);
    CHECK(fixture.frame().sprites.front().clip == Rect{5, 0, 40, 20});
    CHECK(fixture.occurrences.snapshot().stages.size() == 1);
    REQUIRE(fixture.admit({isolated(clip({}))}).empty());
    CHECK(fixture.move("camera", {.rotation = euler_yxz_degrees({0, 0, 10})}).empty());
}

TEST_CASE("Transform eases refuse unsafe poses between two valid endpoints",
          "[spatial][compositing]")
{
    using enum StageNodeChannel;
    const std::vector leaf{drawn("leaf", {0, 0, 100, 100})};
    const auto parent = [&](bool isolated) {
        auto result = node("parent");
        result.flatten = isolated;
        if (isolated)
            result.flatten_bounds = Rect{0, 0, 100, 100};
        result.children = {clipped("clip", {0, 0, 40, 20}, leaf)};
        return result;
    };
    CanvasFixture fixture;
    const auto check = [&](const char* name, Transform from, Transform to,
                           StageNodeChannel channel) {
        const auto& stage = fixture.occurrences.snapshot().stages.front();
        const auto found = std::ranges::find_if(stage.nodes, [&](const auto& item) {
            return item.key.address.terminal.back().text() == name;
        });
        REQUIRE(found != stage.nodes.end());
        const auto result =
            validate_stage_transform_ease(stage, found->occurrence, from, to, {1, {channel}});
        return result ? std::string{} : result.error().front().code;
    };
    REQUIRE(fixture.admit({parent(false)}).empty());
    // Both ends of a quarter turn keep the clip aligned. The angles between them do not.
    for (const char* name : {"clip", "parent", "camera"})
        CHECK(check(name, {}, turned(90), Rotation) == "spatial.clip_requires_isolation");
    CHECK(check("leaf", {}, turned(90), Rotation).empty());
    CHECK(check("clip", {}, turned(90), Position).empty());
    auto same = turned(90);
    same.rotation = {-same.rotation.x, -same.rotation.y, -same.rotation.z, -same.rotation.w};
    CHECK(check("clip", turned(90), same, Rotation).empty());

    const auto scaled = [](float x) { return Transform{.scale = {x, 1, 1}}; };
    for (const char* name : {"clip", "parent", "camera"})
        CHECK(check(name, scaled(1), scaled(-1), Scale) == "spatial.scale_crosses_zero");
    CHECK(check("clip", scaled(-1), scaled(-2), Scale).empty());
    CHECK(check("clip", scaled(1), scaled(-1), Position).empty());

    REQUIRE(fixture.admit({parent(true)}).empty());
    for (const char* name : {"parent", "camera"})
        CHECK(check(name, {}, turned(90), Rotation).empty());
    // The clip still turns against the group that holds it.
    CHECK(check("clip", {}, turned(90), Rotation) == "spatial.clip_requires_isolation");
}

TEST_CASE("Explicit group bounds keep one local frame under camera and node motion",
          "[spatial][compositing]")
{
    auto group = node("group");
    group.transform = turned(30, {40, 40, 0});
    group.flatten = true;
    group.flatten_bounds = Rect{-20, -10, 40, 20};
    group.children = {drawn("leaf", {-60, -60, 120, 120})};
    CanvasFixture fixture;
    REQUIRE(fixture.admit({group}).empty());
    const auto local = [&] {
        const auto frame = fixture.frame();
        const auto& state = frame.groups.at(
            frame.sprites.front().node ==
                    fixture.occurrences.snapshot().stages.front().nodes.back().occurrence
                ? *fixture.occurrences.snapshot().stages.front().nodes.back().parent
                : frame.sprites.front().node);
        REQUIRE(state.bounds == Rect{-20, -10, 40, 20});
        REQUIRE(state.frame_inverse);
        const auto& corner = frame.sprites.front().corners[0];
        return transform_point(*state.frame_inverse, {corner.x, corner.y, 0});
    };
    const auto check = [&] {
        const auto point = local();
        CHECK(point.x == Approx(-60).margin(.01));
        CHECK(point.y == Approx(-60).margin(.01));
    };
    check();
    REQUIRE(fixture.move("camera", {.position = Vec3{500, -30, 0}}).empty());
    check();
    REQUIRE(fixture.occurrences.bind_desired({{fixture.key("camera"), {.position = Vec3{7, 3, 0}}},
                                              {fixture.key("group"), {.scale = Vec3{3, .5f, 1}}}}));
    check();

    // Finite numbers can still overflow once projected.
    auto huge = group;
    huge.transform = {.scale = {1e38f, 1e38f, 1}};
    huge.flatten_bounds = Rect{0, 0, 1000000, 1000000};
    const auto admitted = fixture.admit({huge});
    if (admitted.empty()) {
        const auto& snapshot = fixture.occurrences.snapshot();
        const auto result = evaluate_canvas_output(
            snapshot.stages.front(), snapshot.outputs.front(), {0, 0, 100, 100}, snapshot.desired);
        CHECK_FALSE(result);
    } else {
        CHECK_FALSE(admitted.empty());
    }
}

TEST_CASE("Compositing targets drawables and completed groups with a sparse Blend Mode",
          "[spatial][blend-mode]")
{
    const auto authored = [](std::vector<StageAttachment> attachments, StageBlendMode mode) {
        auto result = node("target");
        result.attachments = std::move(attachments);
        result.attachments.emplace_back(Compositing{mode});
        return result;
    };
    const Visual visual{
        .source = std::nullopt, .color = Color{1, 1, 1, 1}, .bounds = {0, 0, 10, 10}};
    const Mesh opaque{.primitive = MeshPrimitive::Box};
    const Mesh transparent{.primitive = MeshPrimitive::Box, .transparent = true};
    const StageText text{.content = {InlineText{"hi"}, TextMarkup::Plain},
                         .bounds = {0, 0, 10, 10}};
    const auto code = [](const StageNode& value, StageSpace space) {
        const auto result = validate_stage_node(value, space);
        return result ? std::string{} : result.error().front().code;
    };
    using enum StageBlendMode;
    for (const auto mode : {normal, add, screen, multiply}) {
        CHECK(code(authored({visual}, mode), StageSpace::Canvas2D).empty());
        CHECK(code(authored({visual}, mode), StageSpace::World3D).empty());
        CHECK(code(authored({transparent}, mode), StageSpace::World3D).empty());
        CHECK(code(authored({opaque}, mode), StageSpace::World3D) ==
              (mode == normal ? "" : "spatial.blend_mode_requires_transparency"));
        CHECK(code(authored({}, mode), StageSpace::Canvas2D) == "spatial.attachment_conflict");
        CHECK(code(authored({text}, mode), StageSpace::Canvas2D) == "spatial.attachment_conflict");
        CHECK(code(authored({Model{.asset = id<AssetId>("hero")}}, mode), StageSpace::World3D) ==
              "spatial.attachment_conflict");
    }
    auto grouped_text = authored({text}, multiply);
    grouped_text.flatten = true;
    CHECK(code(grouped_text, StageSpace::Canvas2D).empty());
    auto duplicate = authored({visual}, add);
    duplicate.attachments.emplace_back(Compositing{});
    CHECK(code(duplicate, StageSpace::Canvas2D) == "spatial.attachment_conflict");
    auto panel = authored({Mesh{.primitive = MeshPrimitive::Plane, .transparent = true},
                           LayoutSurface{.layout = id<LayoutId>("panel"),
                                         .surface = id<RenderSurfaceId>("panel"),
                                         .width = 256,
                                         .height = 256}},
                          normal);
    CHECK(code(panel, StageSpace::World3D) == "spatial.attachment_conflict");

    // The group is the only target: its own drawable must not be blended twice.
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Canvas2D{{100, 100}, 1, 100}});
    auto direct = authored({visual}, add);
    auto group = authored({visual}, multiply);
    group.id = id<StageNodeId>("group");
    group.flatten = true;
    SpatialDefinitions source;
    const auto stage = id<StageId>("blend");
    source.stages.emplace(stage, Stage{stage,
                                       StageSpace::Canvas2D,
                                       {camera, direct, group},
                                       {{{{}, {camera.id}}, ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mount(shell(), "main", "blend")}));
    const auto snapshot = occurrences.snapshot();
    const auto frame = evaluate_canvas_output(snapshot.stages.front(), snapshot.outputs.front(),
                                              {0, 0, 100, 100}, snapshot.desired);
    REQUIRE(frame);
    REQUIRE(frame.value().sprites.size() == 2);
    CHECK(frame.value().sprites[0].blend_mode == add);
    CHECK(frame.value().sprites[1].blend_mode == normal);
}

TEST_CASE("Raw Model humanoid Save V1 round-trips external clip identity and spatial intents",
          "[model-ozz][save-contract]")
{
    std::ifstream input(std::string(NOVELTEA_SOURCE_DIR) +
                        "/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json");
    REQUIRE(input.good());
    auto document = noveltea::core::json_access::parse(input).value();
    document["resources"]["assets"] = noveltea::core::json_access::parse(R"([
        {"id":"prop","kind":"model","aliases":[],"path":"assets/.prepared-models/prop/model.ntpm"},
        {"id":"motion","kind":"model","aliases":[],"path":"assets/.prepared-models/motion/model.ntpm"}
    ])")
                                          .value();
    document["stages"].push_back(noveltea::core::json_access::parse(R"({
        "id":"world","space":"world-3d","nodes":[{"id":"prop","model":{
          "asset":{"kind":"asset","id":"prop"},"scene":0,"ozzClipCount":0,
          "structureHash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
          "playbackCatalog":{"nodeCount":3,"writableNodes":[0,1,2],"nodeParents":[null,0,1],"clips":[],
            "vrmExpressionKeys":["happy"],"externalClips":{"motion":[{"duration":2,"channels":[{"node":0,"property":"rotation"}],
              "expressionChannels":["happy"],"lookAt":true}]}},
          "clips":[{"clip":0,"clipAsset":{"kind":"asset","id":"motion"}}],
          "expressionWeights":{"happy":0.5},"gaze":{"kind":"activeCamera","smoothMs":50},
          "ik":[{"binding":{"start":0,"mid":1,"end":2},"target":{"kind":"worldPoint","position":[1,2,3]}}]
        }}]
    })")
                                     .value());
    document["roomStageMounts"]["start"].push_back(jsoncons::json::object(
        {{"slotId", "main"},
         {"stage", jsoncons::json::object({{"kind", "stage"}, {"id", "world"}})}}));
    auto project = decode_compiled_project(document, "humanoid-model.json");
    REQUIRE(project);
    const auto& model = std::get<Model>(project.value()
                                            .spatial()
                                            ->stages.at(id<StageId>("world"))
                                            .nodes.front()
                                            .attachments.front());
    REQUIRE(model.gaze);
    REQUIRE(model.ik.size() == 1);
    CHECK(model.expression_weights.at("happy") == .5);
    auto state = SessionState::create(project.value());
    REQUIRE(state);
    REQUIRE(state.value().commit_room_entry(project.value(), id<RoomId>("start")));
    const auto owner = state.value().current_room_presentation_owner();
    REQUIRE(owner);
    const StageNodeKey key{{*owner, id<StageMountSlotId>("main")}, address({"prop"})};
    ModelPlayback playback;
    REQUIRE(playback.play(model.effective_playback_catalog(), model.initial_clips.front()));
    REQUIRE(playback.set_expression_weight("happy", .5));
    REQUIRE(playback.set_gaze(
        ModelGazeIntent{ModelAnchorTarget{id<RoomAnchorId>("target"), Vec3{0, 1, 0}}, 100}));
    REQUIRE(playback.set_gaze(ModelGazeIntent{ModelGazePointer{}, 150}));
    REQUIRE(playback.set_ik({{ModelIkChain{ModelIkNodes{0, 1, 2},
                                           ModelStageNodeTarget{address({"prop"}), Vec3{0, 0, 1}}},
                              200}}));
    const auto expected = playback.save_snapshot();
    REQUIRE(state.value().set_model_playback(project.value(), key, playback));
    const auto snapshot = make_save_state(project.value(), state.value());
    REQUIRE(snapshot);
    const auto encoded = encode_save_state(project.value(), snapshot.value());
    REQUIRE(encoded);
    const auto& wire = encoded.value()["presentation"]["stageNodes"][0]["modelPlayback"];
    CHECK(wire["entries"][0]["clipAsset"] == "motion");
    CHECK(wire["entries"][0]["expressionChannels"] == jsoncons::json::array({"happy"}));
    CHECK(wire["entries"][0]["lookAt"] == true);
    CHECK(wire["gaze"]["kind"] == "anchor");
    CHECK_FALSE(wire["gaze"].contains("smoothMs"));
    CHECK_FALSE(wire["ik"][0].contains("smoothMs"));
    CHECK_FALSE(wire["ik"][0].contains("weight"));
    CHECK_FALSE(wire["ik"][0].contains("soften"));
    CHECK_FALSE(wire["ik"][0].contains("twistAngleDeg"));
    const auto decoded = decode_save_state(project.value(), encoded.value(), "humanoid-save.json");
    REQUIRE(decoded);
    REQUIRE(decoded.value().model_playback.size() == 1);
    CHECK(decoded.value().model_playback.begin()->second == expected);
}

TEST_CASE("V1 stageNodes 7-key contract round-trips motion overrides and rejects 5-key or "
          "malformed rows fail-closed",
          "[spatial][save]")
{
    auto project = scene_project();
    const auto track_id = id<MotionTrackId>("ambient-hover");
    auto state = SessionState::create(project);
    REQUIRE(state);
    const auto owner = state.value().session_presentation_owner();
    const StageNodeKey disabled_key{{owner, id<StageMountSlotId>("main")},
                                    address({"actor-disabled"})};
    const StageNodeKey inline_key{{owner, id<StageMountSlotId>("main")}, address({"actor-inline"})};
    const auto sway = id<AmbientMotionEntryId>("sway");
    REQUIRE(state.value().set_stage_node_motion(project, disabled_key, sway,
                                                DisabledStageNodeMotion{}));
    REQUIRE(state.value().set_stage_node_motion(
        project, inline_key, sway,
        BoundStageNodeMotion{MotionTrackRef{MotionTrackRefKind::Inline, id<MotionTrackId>("idle")},
                             true, 1.5}));
    // Missing record motion track is rejected by SessionState.
    const StageNodeKey bad_record_key{{owner, id<StageMountSlotId>("main")},
                                      address({"actor-bad"})};
    CHECK_FALSE(state.value().set_stage_node_motion(
        project, bad_record_key, sway,
        BoundStageNodeMotion{MotionTrackRef{MotionTrackRefKind::Record, track_id}, true, 1.0}));

    auto snapshot = make_save_state(project, state.value());
    REQUIRE(snapshot);
    REQUIRE(snapshot.value().stage_motion.size() == 2);
    auto encoded = encode_save_state(project, snapshot.value());
    REQUIRE(encoded);
    const std::string contract = encoded.value()["metadata"]["saveContract"].as<std::string>();
    CHECK(contract.starts_with("sc2:"));
    const auto& rows = encoded.value()["presentation"]["stageNodes"];
    REQUIRE(rows.size() == 2);
    for (const auto& row : (rows).array_range()) {
        CHECK(row.size() == 7);
        CHECK(row.contains("owner"));
        CHECK(row.contains("slot"));
        CHECK(row.contains("address"));
        CHECK(row["transform"].is_null());
        CHECK(row["feature"].is_null());
        CHECK_FALSE(row["motion"].is_null());
        CHECK(row["compositionInputs"].is_null());
        CHECK_FALSE(row.contains("modelPlayback"));
    }

    // Round-trip decode & restore.
    auto decoded = decode_save_state(project, encoded.value(), "motion-only-stage-nodes.json");
    REQUIRE(decoded);
    CHECK(decoded.value().stage_motion == snapshot.value().stage_motion);
    auto restored = FlowExecutor::restore_session(project, decoded.value());
    REQUIRE(restored);
    auto re_saved = make_save_state(project, restored.value());
    REQUIRE(re_saved);
    CHECK(re_saved.value().stage_motion == snapshot.value().stage_motion);

    // Reject 5-key legacy row (missing motion & compositionInputs).
    auto five_key = encoded.value();
    five_key["presentation"]["stageNodes"][0].erase("motion");
    five_key["presentation"]["stageNodes"][0].erase("compositionInputs");
    five_key["presentation"]["stageNodes"][0]["transform"] =
        jsoncons::json::object({{"position", jsoncons::json::array({1, 2, 0})},
                                {"rotation", jsoncons::json::array({0, 0, 0, 1})},
                                {"scale", jsoncons::json::array({1, 1, 1})}});
    CHECK_FALSE(decode_save_state_wire(five_key, "five-key-stage-node.json"));

    // Reject unknown extra key.
    auto extra_key = encoded.value();
    extra_key["presentation"]["stageNodes"][0]["unexpected"] = true;
    CHECK_FALSE(decode_save_state_wire(extra_key, "extra-key-stage-node.json"));

    // Reject empty compositionInputs, which must instead be null.
    auto non_null_inputs = encoded.value();
    non_null_inputs["presentation"]["stageNodes"][0]["compositionInputs"] =
        jsoncons::json::object();
    CHECK_FALSE(decode_save_state_wire(non_null_inputs, "non-null-composition-inputs.json"));

    // A composition-inputs-only row has the same seven keys. Resource references
    // use their distinct typed wire representation rather than a bare string ID.
    auto inputs_only = encoded.value();
    auto& inputs_row = inputs_only["presentation"]["stageNodes"][0];
    inputs_row["motion"] = nullptr;
    inputs_row["compositionInputs"] = jsoncons::json::object(
        {{"visible", false},
         {"offset", jsoncons::json::array({1.0, 2.0})},
         {"image",
          jsoncons::json::object({{"kind", "resource"}, {"type", "asset"}, {"id", "image-main"}})},
         {"style", jsoncons::json::object(
                       {{"kind", "resource"}, {"type", "text-style"}, {"id", "caption"}})}});
    auto inputs_decoded = decode_save_state_wire(inputs_only, "composition-inputs-only.json");
    REQUIRE(inputs_decoded);
    REQUIRE(inputs_decoded.value().stage_composition_inputs.size() == 1);
    const auto& inputs = inputs_decoded.value().stage_composition_inputs.begin()->second;
    CHECK(std::get<bool>(inputs.at("visible")) == false);
    CHECK(std::get<Vec2>(inputs.at("offset")) == Vec2{1, 2});
    CHECK(std::get<AssetId>(inputs.at("image")) == id<AssetId>("image-main"));
    CHECK(std::get<TextStyleId>(inputs.at("style")) == id<TextStyleId>("caption"));
    // This fixture has no mounted Composition contract, so project-aware decoding rejects it.
    CHECK_FALSE(decode_save_state(project, inputs_only, "composition-inputs-only.json"));
    inputs_row["compositionInputs"]["image"]["type"] = "layout";
    CHECK_FALSE(decode_save_state_wire(inputs_only, "invalid-composition-resource.json"));

    // Reject all-null payload row.
    auto all_null = encoded.value();
    all_null["presentation"]["stageNodes"][0]["motion"] = nullptr;
    CHECK_FALSE(decode_save_state_wire(all_null, "all-null-stage-node.json"));

    // Model playback is sparse: model-free saves retain the original seven-key shape.
    // Exercise the wire independently of the authored catalog, then require the
    // project-aware decoder to reject this deliberately non-Model target.
    auto model_wire = encoded.value();
    auto& model_row = model_wire["presentation"]["stageNodes"][0];
    model_row["motion"] = nullptr;
    model_row["modelPlayback"] = jsoncons::json::object(
        {{"lastId", 4},
         {"entries", jsoncons::json::array({jsoncons::json::object(
                         {{"id", 4},
                          {"clip", 0},
                          {"loopMode", 0},
                          {"clock", 0},
                          {"rate", 1.0},
                          {"paused", true},
                          {"elapsed", 0.75},
                          {"duration", 1.0},
                          {"channels", jsoncons::json::array({jsoncons::json::object(
                                           {{"node", 0}, {"property", 0}})})}})})},
         {"overrides",
          jsoncons::json::array({jsoncons::json::object(
              {{"node", 0},
               {"additive", false},
               {"transform", jsoncons::json::object({{"position", jsoncons::json::array({1, 2, 3})},
                                                     {"rotation", nullptr},
                                                     {"scale", nullptr},
                                                     {"pivot", nullptr},
                                                     {"billboard", nullptr}})},
               {"additiveDelta",
                jsoncons::json::object({{"position", nullptr},
                                        {"rotation", nullptr},
                                        {"scale", jsoncons::json::array({2, 1, 1})},
                                        {"pivot", nullptr},
                                        {"billboard", nullptr}})}})})}});
    auto model_decoded = decode_save_state_wire(model_wire, "model-playback.json");
    REQUIRE(model_decoded);
    REQUIRE(model_decoded.value().model_playback.size() == 1);
    const auto& saved_playback = model_decoded.value().model_playback.begin()->second;
    CHECK(saved_playback.last_id == 4);
    REQUIRE(saved_playback.entries.size() == 1);
    CHECK(saved_playback.entries.front().elapsed == 0.75);
    CHECK(saved_playback.entries.front().request.paused);
    REQUIRE(saved_playback.overrides.size() == 1);
    CHECK(saved_playback.overrides.at(0).transform.position == Vec3{1, 2, 3});
    CHECK(saved_playback.overrides.at(0).additive_delta.scale == Vec3{2, 1, 1});
    CHECK(saved_playback.layers.empty());
    CHECK(saved_playback.entries.front().request.layer == 0);
    auto layered_wire = model_wire;
    auto& layered_playback = layered_wire["presentation"]["stageNodes"][0]["modelPlayback"];
    layered_playback["layers"] = jsoncons::json::array(
        {jsoncons::json::object({{"layer", 3},
                                 {"mode", "additive"},
                                 {"weight", 0.5},
                                 {"mask", jsoncons::json::array({jsoncons::json(0)})}})});
    auto second_clip = jsoncons::json(layered_playback["entries"][0]);
    second_clip["id"] = 5;
    second_clip["layer"] = 3;
    second_clip["channels"] = jsoncons::json::array();
    second_clip["morphChannels"] =
        jsoncons::json::array({jsoncons::json::object({{"node", 0}, {"target", 1}})});
    layered_playback["morphWeights"] =
        jsoncons::json::array({jsoncons::json::object({{"target", "smile"}, {"weight", .5}})});
    layered_playback["nodeVisibility"] =
        jsoncons::json::array({jsoncons::json::object({{"node", 0}, {"visible", false}})});
    layered_playback["lastId"] = 5;
    layered_playback["entries"].push_back(second_clip);
    auto layered_decoded = decode_save_state_wire(layered_wire, "layered-model-playback.json");
    REQUIRE(layered_decoded);
    const auto& layered = layered_decoded.value().model_playback.begin()->second;
    CHECK(layered.entries.back().request.layer == 3);
    CHECK(layered.layers.at(3) == ModelLayerSettings{ModelLayerMode::Additive, 0.5, {0}});
    CHECK(layered.entries.back().definition.morph_channels.contains({0, 1}));
    CHECK(layered.morph_weights.at("smile") == .5);
    CHECK_FALSE(layered.node_visibility.at(0));
    auto humanoid_wire = layered_wire;
    auto& humanoid = humanoid_wire["presentation"]["stageNodes"][0]["modelPlayback"];
    humanoid["entries"][1]["clipAsset"] = "external-motion";
    // VRMA targets expressions, never embedded Model morph indices.
    CHECK_FALSE(decode_save_state_wire(humanoid_wire, "invalid-vrma-morph-channel.json"));
    humanoid["entries"][1].erase("morphChannels");
    humanoid["entries"][1]["expressionChannels"] = jsoncons::json::array({"happy"});
    humanoid["entries"][1]["lookAt"] = true;
    humanoid["expressionWeights"] =
        jsoncons::json::array({jsoncons::json::object({{"expression", "happy"}, {"weight", .75}})});
    humanoid["gaze"] = jsoncons::json::object({{"kind", "none"}});
    humanoid["ik"] = jsoncons::json::array({jsoncons::json::object(
        {{"binding", jsoncons::json::object({{"limb", "leftArm"}})},
         {"target", jsoncons::json::object(
                        {{"kind", "worldPoint"}, {"position", jsoncons::json::array({1, 2, 3})}})},
         {"poleVector", jsoncons::json::array({0, 1, 0})},
         {"weight", .5}})});
    auto humanoid_decoded = decode_save_state_wire(humanoid_wire, "humanoid-model-playback.json");
    REQUIRE(humanoid_decoded);
    const auto& humanoid_saved = humanoid_decoded.value().model_playback.begin()->second;
    CHECK(humanoid_saved.entries.back().request.clip_asset == id<AssetId>("external-motion"));
    CHECK(humanoid_saved.expression_weights.at("happy") == .75);
    REQUIRE(humanoid_saved.gaze);
    CHECK(std::holds_alternative<ModelGazeNone>(*humanoid_saved.gaze));
    REQUIRE(humanoid_saved.ik.size() == 1);
    CHECK(humanoid_saved.ik.front().binding == ModelIkBinding{ModelHumanoidLimb::LeftArm});
    auto invalid_pointer = humanoid_wire;
    invalid_pointer["presentation"]["stageNodes"][0]["modelPlayback"]["gaze"] =
        jsoncons::json::object({{"kind", "pointer"}});
    CHECK_FALSE(decode_save_state_wire(invalid_pointer, "disposable-model-gaze.json"));
    humanoid["ik"][0]["smoothMs"] = 100;
    CHECK_FALSE(decode_save_state_wire(humanoid_wire, "disposable-model-ik.json"));
    auto invalid_morph = layered_wire;
    invalid_morph["presentation"]["stageNodes"][0]["modelPlayback"]["morphWeights"][0]["weight"] =
        5;
    CHECK_FALSE(decode_save_state_wire(invalid_morph, "invalid-model-morph-weight.json"));
    auto duplicate_layer = layered_wire;
    duplicate_layer["presentation"]["stageNodes"][0]["modelPlayback"]["layers"].push_back(
        layered_playback["layers"][0]);
    CHECK_FALSE(decode_save_state_wire(duplicate_layer, "duplicate-model-layer.json"));
    layered_playback["layers"][0]["weight"] = 1.01;
    CHECK_FALSE(decode_save_state_wire(layered_wire, "invalid-model-layer-weight.json"));
    auto conflicting = model_wire;
    conflicting["presentation"]["stageNodes"][0]["modelPlayback"]["overrides"][0]["additiveDelta"]
               ["position"] = jsoncons::json::array({0, 0, 0});
    CHECK_FALSE(decode_save_state_wire(conflicting, "overlapping-model-override.json"));
    CHECK_FALSE(decode_save_state(project, model_wire, "non-model-target.json"));
    model_row["modelPlayback"]["entries"][0]["elapsed"] = 2.0;
    CHECK_FALSE(decode_save_state_wire(model_wire, "invalid-model-phase.json"));
    model_row["modelPlayback"] = nullptr;
    CHECK_FALSE(decode_save_state_wire(model_wire, "null-model-playback.json"));

    auto phase_wire = encoded.value();
    auto& phase_row = phase_wire["presentation"]["stageNodes"][0];
    phase_row["motion"] = nullptr;
    auto& saved_phases = phase_row["modelMotionPhases"];
    saved_phases = jsoncons::json::object();
    saved_phases["sway"] = jsoncons::json::object(
        {{"mode", "track"},
         {"track", jsoncons::json::object({{"kind", "record"}, {"id", "missing-model-motion"}})},
         {"enabled", true},
         {"playbackRate", 1.0},
         {"elapsedUs", 1234567}});
    auto phase_decoded = decode_save_state_wire(phase_wire, "model-phase.json");
    REQUIRE(phase_decoded);
    REQUIRE(phase_decoded.value().model_motion_phases.size() == 1);
    CHECK(phase_decoded.value().model_motion_phases.begin()->second.at(sway).elapsed_us == 1234567);
    CHECK_FALSE(decode_save_state(project, phase_wire, "stale-model-phase.json"));
    saved_phases["sway"]["elapsedUs"] = -1;
    CHECK_FALSE(decode_save_state_wire(phase_wire, "negative-model-phase.json"));
    saved_phases["sway"]["elapsedUs"] = 1;
    saved_phases["sway"]["enabled"] = false;
    CHECK_FALSE(decode_save_state_wire(phase_wire, "disabled-model-phase.json"));

    // Reject invalid playbackRate (<= 0 or > 64) and unknown motion mode.
    auto bad_rate = encoded.value();
    for (auto& row : (bad_rate["presentation"]["stageNodes"]).array_range()) {
        if (row["motion"]["sway"]["mode"] == "track")
            row["motion"]["sway"]["playbackRate"] = 65.0;
    }
    CHECK_FALSE(decode_save_state_wire(bad_rate, "bad-motion-rate.json"));

    auto bad_mode = encoded.value();
    bad_mode["presentation"]["stageNodes"][0]["motion"]["sway"] =
        jsoncons::json::object({{"mode", "paused"}});
    CHECK_FALSE(decode_save_state_wire(bad_mode, "bad-motion-mode.json"));

    // The former single-override shape, an empty map and the former phase member are all rejected.
    auto old_shape = encoded.value();
    old_shape["presentation"]["stageNodes"][0]["motion"] =
        jsoncons::json::object({{"mode", "disabled"}});
    const auto old_decoded = decode_save_state_wire(old_shape, "old-motion.json");
    REQUIRE_FALSE(old_decoded);
    CHECK(old_decoded.error().front().json_pointer == "/presentation/stageNodes/0/motion/mode");
    old_shape["presentation"]["stageNodes"][0]["motion"] = jsoncons::json::object();
    CHECK_FALSE(decode_save_state_wire(old_shape, "empty-motion.json"));
    auto old_phase = phase_wire;
    old_phase["presentation"]["stageNodes"][0]["modelMotionPhase"] = saved_phases["sway"];
    CHECK_FALSE(decode_save_state_wire(old_phase, "old-model-phase.json"));
}

TEST_CASE("Desired Composition inputs survive a save independently per public mount",
          "[spatial][save][composition]")
{
    const auto project = scene_project(true);
    auto state = SessionState::create(project);
    REQUIRE(state);
    const auto& frame = std::get<SceneFrame>(state.value().flow_stack().back());
    const auto stage = mount(ScenePresentationOwner{frame.frame_id, frame.scene}, "main", "canvas");
    const StageNodeKey a{stage.key, address({"instance-a"})};
    const StageNodeKey b{stage.key, address({"instance-b"})};
    const CompositionInputs overrides{{"visible", false},
                                      {"offset", Vec2{1, 2}},
                                      {"tint", std::string("#123456")},
                                      {"image", id<AssetId>("image-arrival-dialogue")},
                                      {"style", id<TextStyleId>("accent")}};
    REQUIRE(state.value().set_stage_composition_inputs(project, a, overrides));
    CHECK_FALSE(state.value().set_stage_composition_inputs(project, a, {{"visible", 2.0}}));
    CHECK_FALSE(state.value().set_stage_composition_inputs(project, a, {{"private", true}}));
    CHECK_FALSE(state.value().set_stage_composition_inputs(
        project, a, {{"style", id<TextStyleId>("unrelated")}}));
    CHECK_FALSE(state.value().set_stage_composition_inputs(
        project, a, {{"image", id<AssetId>("data-config")}}));
    CHECK_FALSE(state.value().set_stage_composition_inputs(
        project, a, {{"image", id<AssetId>("audio-voice")}}));
    CHECK(state.value().stage_composition_inputs().at(a) == overrides);
    REQUIRE(state.value().set_stage_composition_inputs(project, b, {{"offset", Vec2{4, 5}}}));
    REQUIRE(
        state.value().set_stage_node_motion(project, a, std::nullopt, DisabledStageNodeMotion{}));

    StageOccurrences previous;
    auto candidate = previous.prepare_with_composition_inputs(
        *project.spatial(), {stage}, {}, state.value().stage_composition_inputs());
    REQUIRE(candidate);
    CHECK_FALSE(candidate.value().resolve(a)->composition_inputs.at("visible") ==
                CompositionValue{true});
    CHECK(candidate.value().resolve(b)->composition_inputs.at("visible") == CompositionValue{true});
    CHECK(candidate.value().resolve(a)->composition_inputs.at("style") ==
          CompositionValue{id<TextStyleId>("accent")});

    auto saved = make_save_state(project, state.value());
    REQUIRE(saved);
    auto encoded = encode_save_state(project, saved.value());
    REQUIRE(encoded);
    const auto& rows = encoded.value()["presentation"]["stageNodes"];
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].size() == 7);
    CHECK(rows[0]["motion"]["idle"]["mode"] == "disabled");
    CHECK(rows[0]["compositionInputs"]["image"] ==
          jsoncons::json(jsoncons::json::object(
              {{"kind", "resource"}, {"type", "asset"}, {"id", "image-arrival-dialogue"}})));
    CHECK(rows[1]["motion"].is_null());
    CHECK(rows[0]["compositionInputs"]["style"] ==
          jsoncons::json(jsoncons::json::object(
              {{"kind", "resource"}, {"type", "text-style"}, {"id", "accent"}})));
    CHECK(rows[1]["compositionInputs"]["offset"] == jsoncons::json::array({4.0, 5.0}));
    auto decoded = decode_save_state(project, encoded.value(), "composition-save.json");
    REQUIRE(decoded);
    auto restored = FlowExecutor::restore_session(project, decoded.value());
    REQUIRE(restored);
    auto resaved = make_save_state(project, restored.value());
    REQUIRE(resaved);
    CHECK(resaved.value().stage_composition_inputs == saved.value().stage_composition_inputs);

    auto invalid = encoded.value();
    invalid["presentation"]["stageNodes"][0]["compositionInputs"]["image"]["type"] = "material";
    CHECK_FALSE(decode_save_state(project, invalid, "wrong-resource-type.json"));
    invalid = encoded.value();
    invalid["presentation"]["stageNodes"][0]["compositionInputs"]["image"]["id"] = "data-config";
    CHECK_FALSE(decode_save_state(project, invalid, "outside-closure.json"));
    invalid = encoded.value();
    invalid["presentation"]["stageNodes"][0]["compositionInputs"]["style"]["id"] = "unrelated";
    CHECK_FALSE(decode_save_state(project, invalid, "outside-style-domain.json"));
    REQUIRE(state.value().set_stage_composition_inputs(project, a, {}));
    CHECK_FALSE(state.value().stage_composition_inputs().contains(a));
    CHECK(state.value().stage_composition_inputs().contains(b));
}

TEST_CASE("Scene-only Composition cue operands extend the declared resource closure",
          "[spatial][composition]")
{
    const auto project = scene_project(true, true);
    REQUIRE(project.feature_contract());
    const auto asset = id<AssetId>("data-config");
    CHECK(
        project.feature_contract()->package_inclusion().resources.contains(FeatureResource{asset}));
    auto state = SessionState::create(project);
    REQUIRE(state);
    const auto& frame = std::get<SceneFrame>(state.value().flow_stack().back());
    const auto stage = mount(ScenePresentationOwner{frame.frame_id, frame.scene}, "main", "canvas");
    const StageNodeKey key{stage.key, address({"instance-a"})};
    REQUIRE(state.value().set_stage_composition_inputs(project, key, {{"image", asset}}));
    auto saved = make_save_state(project, state.value());
    REQUIRE(saved);
    auto encoded = encode_save_state(project, saved.value());
    REQUIRE(encoded);
    auto decoded = decode_save_state(project, encoded.value(), "scene-only-resource.json");
    REQUIRE(decoded);
    CHECK(decoded.value().stage_composition_inputs == saved.value().stage_composition_inputs);
}

TEST_CASE("FeatureContractGraph wires Scene stage-motion standalone track roots and rejects "
          "missing tracks",
          "[spatial][motion-track]")
{
    auto source = definitions();
    const auto scene_only_id = id<MotionTrackId>("scene-only-cue");
    source.motion_tracks.emplace(
        scene_only_id,
        MotionTrack{
            .id = scene_only_id,
            .duration_ms = 250,
            .root =
                MotionSegment{250, MotionKeyframes{{{}, MotionProperty::Position, {}},
                                                   {{0, Vec3{0, 0, 0}}, {250, Vec3{10, 0, 0}}}}},
            .loop = MotionTrackLoop::Once,
            .blend = MotionBlend::Replace,
        });

    compiled::SceneDefinition scene{
        .identity = {id<SceneId>("cue-scene")},
        .display_name = "Cue Scene",
        .stage = compiled::InheritedSceneStage{},
        .inputs = {},
        .outcomes = {},
        .program = {{compiled::StageMotionInstruction{
            .id = id<SceneStepId>("step-motion"),
            .condition = std::nullopt,
            .owner = compiled::ScenePresentationOwner::ActiveRoom,
            .target = {id<StageMountSlotId>("main"), address({"actor"})},
            .mode = compiled::StageMotionMode::Once,
            .action = compiled::StageMotionAmbientAction::Clear,
            .track = MotionTrackRef{MotionTrackRefKind::Record, scene_only_id},
            .enabled = true,
            .playback_rate = 1.0,
            .persistence = compiled::StageMotionPersistence::Commit,
            .wait = ImmediateWait{},
            .skippable = true,
            .clock = LayoutClockDomain::Gameplay,
        }}},
        .terminal = compiled::ReturnSceneTerminal{std::nullopt},
    };

    const std::vector<compiled::SceneDefinition> scenes{scene};
    const auto scene_roots = collect_scene_motion_track_roots(scenes);
    REQUIRE(scene_roots.size() == 1);
    CHECK(scene_roots.front() == scene_only_id);

    const auto graph = FeatureContractGraph::compile(source, {}, scene_roots);
    REQUIRE(graph);

    // Referencing a missing standalone track fails FeatureContractGraph::compile cleanly.
    const std::vector<MotionTrackId> missing_roots{id<MotionTrackId>("does-not-exist")};
    const auto invalid = FeatureContractGraph::compile(source, {}, missing_roots);
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error().front().code == "spatial.missing_dependency");
}

TEST_CASE("Stage attachment registry enforces exclusivity, pairings, and billboard parity",
          "[spatial]")
{
    namespace registry = noveltea::stage_node_registry;
    using A = registry::Attachment;
    const std::array primary{A::visual, A::mesh, A::model, A::text};
    for (const auto first : primary) {
        for (const auto second : primary) {
            registry::Counts counts{};
            ++counts[static_cast<unsigned>(first)];
            ++counts[static_cast<unsigned>(second)];
            CHECK_FALSE(registry::validate(counts, false, true, false).empty());
        }
    }

    // Composition mounts reject drawables, camera, light, layoutSurface, canvasLayout,
    // while allowing controller, motion, reactiveDrivers, inputRegions, dropSurface.
    const std::array comp_rejected{A::visual, A::mesh,  A::model,         A::text,
                                   A::camera, A::light, A::layoutSurface, A::canvasLayout};
    for (const auto candidate : comp_rejected) {
        registry::Counts counts{};
        counts[static_cast<unsigned>(A::composition)] = 1;
        counts[static_cast<unsigned>(candidate)] = 1;
        CHECK_FALSE(registry::validate(counts, false, true, false).empty());
    }
    const std::array comp_allowed{A::controller, A::motion, A::reactiveDrivers, A::inputRegions,
                                  A::dropSurface};
    for (const auto candidate : comp_allowed) {
        registry::Counts counts{};
        counts[static_cast<unsigned>(A::composition)] = 1;
        counts[static_cast<unsigned>(candidate)] = 1;
        CHECK(registry::validate(counts, false, true, false).empty());
        CHECK(registry::validate(counts, true, false, false).empty());
    }

    // Billboard parity by space and attachment.
    CHECK_FALSE(registry::valid_billboard(true, false, true));
    CHECK(registry::valid_billboard(false, true, true));
    CHECK(registry::valid_billboard(true, false, false));
    {
        registry::Counts camera_counts{};
        camera_counts[static_cast<unsigned>(A::camera)] = 1;
        CHECK_FALSE(registry::validate(camera_counts, false, true, true).empty());
        registry::Counts drop_counts{};
        drop_counts[static_cast<unsigned>(A::dropSurface)] = 1;
        CHECK_FALSE(registry::validate(drop_counts, false, true, true).empty());
    }

    // LayoutSurface pairing helper parity.
    CHECK(registry::valid_layout_panel_pairing("plane", false, 0, true));
    CHECK(registry::valid_layout_panel_pairing("plane", false, 1, true));
    CHECK_FALSE(registry::valid_layout_panel_pairing("box", false, 0, true));
    CHECK_FALSE(registry::valid_layout_panel_pairing("plane", true, 0, true));
    CHECK_FALSE(registry::valid_layout_panel_pairing("plane", false, 2, true));
    CHECK_FALSE(registry::valid_layout_panel_pairing("plane", false, 1, false));

    // End-to-end validate_stage_node checks:
    // 1) Visual + Text rejected as spatial.attachment_conflict.
    {
        auto conflict = node("visual-text");
        conflict.attachments.emplace_back(
            Visual{.source = std::nullopt, .color = Color{1, 1, 1, 1}, .bounds = {0, 0, 10, 10}});
        conflict.attachments.emplace_back(
            StageText{.content = {InlineText{"hi"}, TextMarkup::Plain}, .bounds = {0, 0, 10, 10}});
        const auto result = validate_stage_node(conflict, StageSpace::Canvas2D);
        REQUIRE_FALSE(result);
        CHECK(result.error().front().code == "spatial.attachment_conflict");
        CHECK(result.error().front().message ==
              "Conflicting Stage Node attachments: visual and text.");
    }
    // 2) Model + Mesh preserves model.drawable_conflict.
    {
        auto model_mesh = node("model-mesh");
        model_mesh.attachments.emplace_back(Model{.asset = id<AssetId>("hero")});
        model_mesh.attachments.emplace_back(
            Mesh{.primitive = MeshPrimitive::Box, .size = {1, 1, 1}});
        const auto result = validate_stage_node(model_mesh, StageSpace::World3D);
        REQUIRE_FALSE(result);
        CHECK(result.error().front().code == "model.drawable_conflict");
    }
    // 3) Canvas2D Visual + CanvasLayout overlay remains valid.
    {
        auto overlay = node("canvas-overlay");
        overlay.canvas_bounds = Rect{0, 0, 100, 100};
        overlay.attachments.emplace_back(
            Visual{.source = std::nullopt, .color = Color{1, 1, 1, 1}, .bounds = {0, 0, 100, 100}});
        overlay.canvas_layout = StageNode::CanvasLayout{
            .layout = id<LayoutId>("hud"), .screen = false, .condition = {}, .order = 0};
        CHECK(validate_stage_node(overlay, StageSpace::Canvas2D));
    }
    // 4) Composition + Mesh rejected; Composition + Controller accepted.
    {
        auto bad_comp = node("comp-mesh");
        bad_comp.composition = id<CompositionId>("card");
        bad_comp.attachments.emplace_back(
            Mesh{.primitive = MeshPrimitive::Plane, .size = {1, 1, 1}});
        const auto rejected = validate_stage_node(bad_comp, StageSpace::World3D);
        REQUIRE_FALSE(rejected);
        CHECK(rejected.error().front().code == "spatial.attachment_conflict");
    }
}

TEST_CASE("Stage parameter evaluation honors controller precedence, blur reservation, and "
          "unisolated clip atomicity",
          "[spatial][stage-parameter]")
{
    SpatialDefinitions source;
    auto camera = node("camera");
    camera.attachments.emplace_back(Camera{Canvas2D{{200, 200}, 1}});

    auto controller_root = node("ctrl");
    controller_root.attachments.emplace_back(StageControllerAttachment{id<ScriptId>("ctrl")});

    auto group = node("group");
    group.flatten = true;
    group.flatten_bounds = Rect{0, 0, 100, 100};
    group.grid_mesh = GridMesh{2, 2};
    group.attachments.emplace_back(
        Compositing{.mask = VisualMask{.source = id<AssetId>("mask"), .cutoff = 0.2f},
                    .emission = Emission{.strength = 0}});
    group.attachments.emplace_back(
        Deformation{.behavior = SwayDeformation{.direction = {1, 0}, .amplitude = 4.0f}});
    controller_root.children.push_back(group);

    auto reactive_group = node("reactive-group");
    reactive_group.flatten = true;
    reactive_group.flatten_bounds = Rect{0, 0, 100, 100};
    reactive_group.reactive_drivers.push_back(
        ReactiveDriver{ReactiveProperty::StageParameter, std::string{stage_blur_parameter},
                       LayoutClockDomain::Gameplay, PointerParallax{8.0, 64.0, 0.0}});

    auto unisolated_clip = node("clip-only");
    unisolated_clip.attachments.emplace_back(
        Visual{.source = std::nullopt, .color = Color{1, 1, 1, 1}, .bounds = Rect{0, 0, 50, 50}});
    unisolated_clip.attachments.emplace_back(
        Compositing{.clip = Rect{0, 0, 50, 50},
                    .mask = VisualMask{.source = id<AssetId>("mask"), .cutoff = 0.3f}});

    // Private composition child with flatten should NOT be reserved by an outer StageController.
    auto comp_inner = node("inner");
    comp_inner.flatten = true;
    comp_inner.flatten_bounds = Rect{0, 0, 50, 50};
    Composition comp{.id = id<CompositionId>("priv"), .nodes = {comp_inner}};
    source.compositions.emplace(comp.id, comp);

    auto comp_mount = node("comp-mount");
    comp_mount.composition = comp.id;
    controller_root.children.push_back(comp_mount);

    const auto stage_id = id<StageId>("canvas");
    source.stages.emplace(stage_id,
                          Stage{stage_id,
                                StageSpace::Canvas2D,
                                {camera, controller_root, reactive_group, unisolated_clip},
                                {{address({"camera"}), ViewportOutput{}}}});
    const auto mounted = mount(shell(), "main", "canvas");
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mounted}));

    const auto& stage = occurrences.snapshot().stages.front();
    const auto find_occ = [&](const std::string& name) {
        const auto it = std::ranges::find_if(stage.nodes, [&](const auto& n) {
            return !n.key.address.terminal.empty() && n.key.address.terminal.back().text() == name;
        });
        REQUIRE(it != stage.nodes.end());
        return it;
    };
    const auto group_it = find_occ("group");
    const auto reactive_it = find_occ("reactive-group");
    const auto clip_it = find_occ("clip-only");
    const auto inner_it = find_occ("inner");

    // Evaluation layer precedence: authored < desired < replace < finite < additive < controller.
    StageEvaluationSamples samples;
    samples.parameter_motion_replace[group_it->occurrence]["deformation.sway.amplitude"] = 10.0;
    samples.parameter_motion_finite[group_it->occurrence]["deformation.sway.amplitude"] = 12.0;
    samples.parameter_motion_additive[group_it->occurrence]["deformation.sway.amplitude"] = 3.0;
    auto pre_ctrl = evaluate_stage_parameters(*group_it, samples);
    CHECK(std::get<double>(pre_ctrl.at("deformation.sway.amplitude")) == Catch::Approx(15.0));

    samples.controllers[group_it->occurrence].stage_parameters["deformation.sway.amplitude"] = 22.0;
    samples.controllers[group_it->occurrence].stage_parameters["compositing.blurRadius"] = 12.0;
    // Zero direction falls back to base direction (1, 0).
    samples.controllers[group_it->occurrence].stage_parameters["deformation.sway.direction"] =
        std::array<double, 2>{0.0, 0.0};
    auto post_ctrl = evaluate_stage_parameters(*group_it, samples);
    CHECK(std::get<double>(post_ctrl.at("deformation.sway.amplitude")) == Catch::Approx(22.0));
    CHECK(std::get<double>(post_ctrl.at("compositing.blurRadius")) == Catch::Approx(12.0));
    CHECK(std::get<std::array<double, 2>>(post_ctrl.at("deformation.sway.direction")) ==
          std::array<double, 2>{1.0, 0.0});

    // Tint follows the same order, and a deformation channel does not disturb it.
    constexpr auto tint = "compositing.emission.tint";
    const StageRgb red{1, 0, 0}, green{0, 1, 0}, blue{0, 0, 1};
    CHECK_FALSE(post_ctrl.contains(tint));
    samples.parameter_motion_replace[group_it->occurrence][tint] = red;
    samples.parameter_motion_finite[group_it->occurrence][tint] = green;
    CHECK(std::get<StageRgb>(evaluate_stage_parameters(*group_it, samples).at(tint)) == green);
    samples.controllers[group_it->occurrence].stage_parameters[tint] = blue;
    CHECK(std::get<StageRgb>(evaluate_stage_parameters(*group_it, samples).at(tint)) == blue);

    // Blur reservation: reserved for controller-scoped flattened group and reactive-driver group,
    // NOT for private composition interior or unisolated clip.
    const auto writers = stage_blur_writers(occurrences.snapshot(), stage);
    REQUIRE(writers);
    CHECK(writers.value().contains(group_it->occurrence));
    CHECK(writers.value().contains(reactive_it->occurrence));
    CHECK_FALSE(writers.value().contains(clip_it->occurrence));
    CHECK_FALSE(writers.value().contains(inner_it->occurrence));

    // Unisolated clip rejects blurRadius atomically without mutating mask.cutoff.
    auto clip_attachments = clip_it->attachments;
    CHECK_FALSE(apply_stage_parameters(
        clip_attachments, clip_it->flatten,
        {{"compositing.mask.cutoff", 0.8}, {std::string{stage_blur_parameter}, 4.0}}));
    // Verify copy semantics: original unisolated_clip attachments remain untouched.
    CHECK(std::get<double>(*stage_parameter(clip_it->attachments, clip_it->flatten,
                                            "compositing.mask.cutoff")) == Catch::Approx(0.3));
}

TEST_CASE("Simulation Surface attachment registry, bounds, local bindings and "
          "FeatureContractGraph closure",
          "[spatial][simulation]")
{
    namespace registry = noveltea::stage_node_registry;
    using A = registry::Attachment;

    // Registered on both spaces, singleton, conflicts with composition, allowed with billboard.
    {
        registry::Counts counts{};
        counts[static_cast<unsigned>(A::simulationSurface)] = 1;
        CHECK(registry::validate(counts, true, false, false).empty());
        CHECK(registry::validate(counts, false, true, false).empty());
        CHECK(registry::validate(counts, false, true, true).empty());
        counts[static_cast<unsigned>(A::simulationSurface)] = 2;
        CHECK_FALSE(registry::validate(counts, true, false, false).empty());
        counts[static_cast<unsigned>(A::simulationSurface)] = 1;
        counts[static_cast<unsigned>(A::composition)] = 1;
        CHECK_FALSE(registry::validate(counts, true, false, false).empty());
        CHECK_FALSE(registry::validate(counts, false, true, false).empty());
    }

    auto make_sim = [] {
        return SimulationAttachment{
            .material = compiled::MaterialApplication{.material = id<MaterialId>("sim-water")},
            .width = 128,
            .height = 128,
            .attachment_count = 2,
            .fixed_fps = 60,
            .max_substeps = 4,
            .seed = 42,
            .prewarm_steps = 12,
            .pause_policy = LayoutClockDomain::Gameplay,
            .time_scale = 1.0f,
        };
    };
    CHECK(valid_simulation(make_sim()));
    {
        auto bad = make_sim();
        bad.width = 15;
        CHECK_FALSE(valid_simulation(bad));
        bad = make_sim();
        bad.width = 1025;
        CHECK_FALSE(valid_simulation(bad));
        bad = make_sim();
        bad.attachment_count = 5;
        CHECK_FALSE(valid_simulation(bad));
        bad = make_sim();
        bad.fixed_fps = 14;
        CHECK_FALSE(valid_simulation(bad));
        bad = make_sim();
        bad.fixed_fps = 121;
        CHECK_FALSE(valid_simulation(bad));
        bad = make_sim();
        bad.max_substeps = 9;
        CHECK_FALSE(valid_simulation(bad));
        bad = make_sim();
        bad.prewarm_steps = 241;
        CHECK_FALSE(valid_simulation(bad));
        bad = make_sim();
        bad.time_scale = -0.1f;
        CHECK_FALSE(valid_simulation(bad));
        bad = make_sim();
        bad.time_scale = 4.1f;
        CHECK_FALSE(valid_simulation(bad));
        bad = make_sim();
        bad.material.simulations.push_back(compiled::MaterialApplicationSimulationOverride{
            .name = "s_other", .node = {id<StageNodeId>("other")}});
        CHECK(valid_simulation(bad));
    }

    auto brushed = make_sim();
    brushed.pointer_brush.emplace();
    auto container = node("brushed");
    container.attachments.emplace_back(brushed);
    CHECK_FALSE(validate_stage_node(container, StageSpace::Canvas2D));
    CHECK_FALSE(validate_stage_node(container, StageSpace::World3D));
    CHECK_FALSE(validate_stage_node(container));

    auto visual = container;
    visual.attachments.emplace_back(Visual{.color = Color{1, 1, 1, 1}, .bounds = {0, 0, 16, 16}});
    CHECK(validate_stage_node(visual, StageSpace::Canvas2D));
    CHECK_FALSE(validate_stage_node(visual, StageSpace::World3D));
    // Compositions validate without a space.
    CHECK(validate_stage_node(visual));

    auto group = container;
    group.flatten = true;
    group.flatten_bounds = Rect{0, 0, 16, 16};
    CHECK(validate_stage_node(group, StageSpace::Canvas2D));

    auto plane = container;
    plane.attachments.emplace_back(Mesh{.primitive = MeshPrimitive::Plane});
    CHECK(validate_stage_node(plane, StageSpace::World3D));
    CHECK(validate_stage_node(plane));

    std::get<SimulationAttachment>(container.attachments.front())
        .pointer_brush->interaction_bounds = Rect{-1, -1, 2, 2};
    CHECK(validate_stage_node(container, StageSpace::Canvas2D));
    CHECK(validate_stage_node(container, StageSpace::World3D));

    // Valid local binding passes StageOccurrences; missing node or out-of-range attachment fails.
    auto build_stage = [&](const StageNodePath& target_node, std::uint8_t attachment_index) {
        SpatialDefinitions source;
        auto cam = node("cam");
        cam.attachments.emplace_back(Camera{Canvas2D{{200, 200}, 1}});
        auto sim_node = node("water-sim");
        auto sim = make_sim();
        sim.material.textures.push_back(compiled::MaterialApplicationTextureOverride{
            .name = "s_boundaryMask", .source = id<AssetId>("shore-mask")});
        sim_node.attachments.emplace_back(sim);
        auto draw = node("water-quad");
        draw.canvas_bounds = Rect{0, 0, 100, 100};
        Visual vis{.source = std::nullopt, .color = Color{1, 1, 1, 1}, .bounds = {0, 0, 100, 100}};
        vis.material = compiled::MaterialApplication{
            .material = id<MaterialId>("engine2d-water"),
            .simulations = {
                compiled::MaterialApplicationSimulationOverride{.name = "s_water",
                                                                .node = target_node,
                                                                .attachment = attachment_index,
                                                                .linear = true}}};
        draw.attachments.emplace_back(std::move(vis));
        const auto stage_id = id<StageId>("sim-canvas");
        source.stages.emplace(
            stage_id, Stage{stage_id,
                            StageSpace::Canvas2D,
                            {cam, sim_node, draw},
                            {StageOutput{.camera = address({"cam"}), .target = ViewportOutput{}}}});
        return source;
    };

    {
        auto valid_defs = build_stage({id<StageNodeId>("water-sim")}, 1);
        StageOccurrences occurrences;
        const auto mounted = mount(shell(), "main", "sim-canvas");
        REQUIRE(occurrences.recompose(valid_defs, {mounted}));

        // FeatureContractGraph includes both simulation Material and its override texture on a
        // pure 2D Canvas Stage without deriving spatial-3d.
        const FeatureResources resources{
            {id<MaterialId>("sim-water"), {}},
            {id<MaterialId>("engine2d-water"), {}},
            {id<AssetId>("shore-mask"), {}},
        };
        const auto graph = FeatureContractGraph::compile(valid_defs, resources);
        REQUIRE(graph);
        const auto& closure = graph.value().validation();
        CHECK(closure.resources.contains(id<MaterialId>("sim-water")));
        CHECK(closure.resources.contains(id<AssetId>("shore-mask")));
        CHECK_FALSE(closure.required_features.contains(std::string{spatial_3d_feature}));
    }
    {
        auto missing = build_stage({id<StageNodeId>("missing-sim")}, 0);
        StageOccurrences occurrences;
        const auto mounted = mount(shell(), "main", "sim-canvas");
        const auto result = occurrences.recompose(missing, {mounted});
        REQUIRE_FALSE(result);
        CHECK(result.error().front().code == "spatial.missing_simulation_surface");
    }
    {
        auto oob = build_stage({id<StageNodeId>("water-sim")}, 2);
        StageOccurrences occurrences;
        const auto mounted = mount(shell(), "main", "sim-canvas");
        const auto result = occurrences.recompose(oob, {mounted});
        REQUIRE_FALSE(result);
        CHECK(result.error().front().code == "spatial.simulation_attachment_range");
    }
}

TEST_CASE("Particle Emitter registry, bounds, compositing and FeatureContractGraph closure",
          "[spatial][particles]")
{
    namespace registry = noveltea::stage_node_registry;
    using A = registry::Attachment;
    const auto violates = [](std::initializer_list<A> attachments, bool world) {
        registry::Counts counts{};
        for (const auto attachment : attachments)
            ++counts[static_cast<unsigned>(attachment)];
        return !registry::validate(counts, world, !world, false).empty();
    };
    for (const bool world : {false, true}) {
        CAPTURE(world);
        CHECK_FALSE(violates({A::particleEmitter}, world));
        CHECK_FALSE(violates({A::particleEmitter, A::compositing}, world));
        CHECK(violates({A::particleEmitter, A::particleEmitter}, world));
        CHECK(violates({A::particleEmitter, A::simulationSurface}, world));
        CHECK(violates({A::particleEmitter, A::composition}, world));
    }

    const ParticleEmitter valid{.process_material = {.material = id<MaterialId>("move")},
                                .draw_material = {.material = id<MaterialId>("spark")}};
    CHECK(valid_particle_emitter(valid));
    using Change = void (*)(ParticleEmitter&);
    constexpr Change accepted[]{
        [](auto& value) { value.max_particles = value.burst_count.emplace(65'536); },
        [](auto& value) { value.max_particles = value.burst_count.emplace(1); },
        [](auto& value) { value.rate = 0; },
        [](auto& value) {
            value.fixed_fps = 15, value.max_substeps = 8, value.prewarm_steps = 240;
        },
    };
    constexpr Change rejected[]{
        [](auto& value) { value.max_particles = 0; },
        [](auto& value) { value.max_particles = 65'537; },
        [](auto& value) { value.burst_count = 0; },
        [](auto& value) { value.burst_count = value.max_particles + 1; },
        [](auto& value) { value.rate = -1; },
        [](auto& value) { value.rate = std::numeric_limits<float>::quiet_NaN(); },
        [](auto& value) { value.fixed_fps = 14; },
        [](auto& value) { value.fixed_fps = 121; },
        [](auto& value) { value.max_substeps = 0; },
        [](auto& value) { value.max_substeps = 9; },
        [](auto& value) { value.prewarm_steps = 241; },
    };
    const auto code = [&](const ParticleEmitter& value, StageSpace space,
                          std::optional<Compositing> compositing = std::nullopt) {
        auto emitter = node("emitter");
        emitter.attachments.emplace_back(value);
        if (compositing)
            emitter.attachments.emplace_back(*compositing);
        const auto result = validate_stage_node(emitter, space);
        return result ? std::string{} : result.error().front().code;
    };
    for (const auto change : accepted) {
        auto value = valid;
        change(value);
        CHECK(code(value, StageSpace::Canvas2D).empty());
    }
    for (std::size_t i = 0; i < std::size(rejected); ++i) {
        CAPTURE(i);
        auto value = valid;
        rejected[i](value);
        CHECK(code(value, StageSpace::World3D) == "spatial.invalid_particle_emitter");
    }
    // A pool has no artwork to take interaction bounds from.
    auto brushed = valid;
    brushed.pointer_brush.emplace();
    for (const auto space : {StageSpace::Canvas2D, StageSpace::World3D}) {
        CHECK_FALSE(code(brushed, space).empty());
        auto bounded = brushed;
        bounded.pointer_brush->interaction_bounds = Rect{-1, -1, 2, 2};
        CHECK(code(bounded, space).empty());
    }
    CHECK(
        code(valid, StageSpace::Canvas2D, Compositing{.blend_mode = StageBlendMode::add}).empty());
    ColorMatrix grayscale{};
    grayscale[0] = grayscale[6] = grayscale[12] = .5f;
    grayscale[18] = 1;
    CHECK(code(valid, StageSpace::Canvas2D, Compositing{.color_matrix = grayscale}) ==
          "spatial.particle_compositing");

    // Both Materials and all their images are closed over, and a Canvas needs no 3D runtime.
    SpatialDefinitions definitions;
    auto camera = node("cam");
    camera.attachments.emplace_back(Camera{Canvas2D{{200, 200}, 1}});
    auto emitter = node("emitter");
    auto masked = valid;
    masked.process_material.textures.push_back(
        {.name = "s_emissionMask", .source = id<AssetId>("emission")});
    masked.process_material.textures.push_back(
        {.name = "s_collisionMask", .source = id<AssetId>("walls")});
    masked.draw_material.textures.push_back({.name = "s_texColor", .source = id<AssetId>("sheet")});
    emitter.attachments.emplace_back(masked);
    const auto stage_id = id<StageId>("sparks");
    definitions.stages.emplace(
        stage_id, Stage{stage_id,
                        StageSpace::Canvas2D,
                        {camera, emitter},
                        {StageOutput{.camera = address({"cam"}), .target = ViewportOutput{}}}});
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {mount(shell(), "main", "sparks")}));
    const auto graph = FeatureContractGraph::compile(definitions, {{id<MaterialId>("move"), {}},
                                                                   {id<MaterialId>("spark"), {}},
                                                                   {id<AssetId>("emission"), {}},
                                                                   {id<AssetId>("walls"), {}},
                                                                   {id<AssetId>("sheet"), {}}});
    REQUIRE(graph);
    const auto& closure = graph.value().validation();
    for (const char* material : {"move", "spark"})
        CHECK(closure.resources.contains(id<MaterialId>(material)));
    for (const char* image : {"emission", "walls", "sheet"})
        CHECK(closure.resources.contains(id<AssetId>(image)));
    CHECK(closure.required_features.empty());
}

TEST_CASE("Particle Emitter wire fields decode, default and check both Material roles",
          "[spatial][particles][codec]")
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json");
    REQUIRE(input.good());
    const std::string text((std::istreambuf_iterator<char>(input)),
                           std::istreambuf_iterator<char>());
    const auto parse = [](std::string_view json) {
        return noveltea::core::json_access::parse(json).value();
    };
    const auto base = parse(text);
    const auto decode = [&](std::string_view fields, const char* draw_role = "particle-draw") {
        auto document = base;
        auto& interfaces = document["resources"]["materialInterfaces"];
        interfaces.push_back(parse(R"({"id":"move","parameters":[],"role":"particle-process"})"));
        interfaces.push_back(
            parse(std::string(R"({"id":"spark","parameters":[],"role":")") + draw_role + "\"}"));
        document["stages"][0]["nodes"].push_back(parse(
            std::string(
                R"({"id":"emitter","particleEmitter":{"processMaterial":{"material":{"kind":"material","id":"move"},"parameters":[],"textures":[]},"drawMaterial":{"material":{"kind":"material","id":"spark"},"parameters":[],"textures":[]})") +
            std::string(fields) + "}}"));
        return decode_compiled_project(document, "particles.json");
    };
    const auto emitter = [](const CompiledProject& project) -> std::optional<ParticleEmitter> {
        for (const auto& [_, stage] : project.spatial()->stages)
            for (const auto& candidate : stage.nodes)
                if (const auto* found = stage_particle_emitter(candidate.attachments))
                    return *found;
        return std::nullopt;
    };

    const auto defaults = decode("");
    if (!defaults)
        UNSCOPED_INFO(defaults.error().front().code << ": " << defaults.error().front().message);
    REQUIRE(defaults);
    CHECK(emitter(defaults.value()) ==
          ParticleEmitter{.process_material = {.material = id<MaterialId>("move")},
                          .draw_material = {.material = id<MaterialId>("spark")}});
    const auto full = decode(
        R"(,"maxParticles":300,"emitting":false,"oneShot":true,"burstCount":20,"rate":12.5,"localSpace":false,"fixedFps":30,"maxSubsteps":2,"seed":4294967295,"prewarmSteps":9,"pausePolicy":"unscaled","pointerBrush":{"interactionBounds":{"x":-1,"y":-2,"width":3,"height":4}})");
    REQUIRE(full);
    CHECK(emitter(full.value()) ==
          ParticleEmitter{.process_material = {.material = id<MaterialId>("move")},
                          .draw_material = {.material = id<MaterialId>("spark")},
                          .max_particles = 300,
                          .emitting = false,
                          .one_shot = true,
                          .burst_count = 20,
                          .rate = 12.5f,
                          .local_space = false,
                          .fixed_fps = 30,
                          .max_substeps = 2,
                          .seed = 4'294'967'295u,
                          .prewarm_steps = 9,
                          .pause_policy = LayoutClockDomain::UnscaledPresentation,
                          .pointer_brush = PointerBrush{.interaction_bounds = Rect{-1, -2, 3, 4}}});
    CHECK_FALSE(decode(R"(,"maxParticles":8,"burstCount":9)"));
    CHECK_FALSE(decode(R"(,"timeScale":1)"));
    const auto wrong_role = decode("", "engine-2d");
    REQUIRE_FALSE(wrong_role);
    CHECK(wrong_role.error().front().code == "compiled_project.particle_material_role_mismatch");
}

TEST_CASE("Simulation Surface timeScale evaluates cleanly and round-trips through save-state codec",
          "[spatial][simulation][save]")
{
    auto project = scene_project();
    const StageNodeAddress sim_address = address({"sim"});
    auto sim = SimulationAttachment{
        .material = compiled::MaterialApplication{.material = id<MaterialId>("sim-water")},
        .width = 64,
        .height = 64,
        .attachment_count = 1,
        .fixed_fps = 60,
        .max_substeps = 4,
        .seed = 7,
        .prewarm_steps = 0,
        .pause_policy = LayoutClockDomain::Gameplay,
        .time_scale = 1.0f,
    };
    std::vector<StageAttachment> attachments{sim};
    REQUIRE(stage_parameter(attachments, false, simulation_time_scale_parameter));
    CHECK(std::get<double>(*stage_parameter(attachments, false, simulation_time_scale_parameter)) ==
          Approx(1.0));
    CHECK(set_stage_parameter(attachments, false, simulation_time_scale_parameter, 0.0));
    CHECK(std::get<double>(*stage_parameter(attachments, false, simulation_time_scale_parameter)) ==
          Approx(0.0));
    CHECK_FALSE(set_stage_parameter(attachments, false, simulation_time_scale_parameter, 5.0));

    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json");
    REQUIRE(input.good());
    const std::string text((std::istreambuf_iterator<char>(input)),
                           std::istreambuf_iterator<char>());
    auto document = noveltea::core::json_access::parse(text).value();
    document["resources"]["materialInterfaces"].push_back(
        noveltea::core::json_access::parse(R"json({
        "id": "sim-water",
        "parameters": [],
        "role": "simulation"
    })json")
            .value());
    document["stages"][0]["nodes"].push_back(noveltea::core::json_access::parse(R"json({
        "id": "sim",
        "simulationSurface": {
            "material": {
                "material": {"kind": "material", "id": "sim-water"},
                "parameters": [],
                "textures": []
            },
            "resolution": {"width": 64, "height": 64},
            "attachmentCount": 1,
            "fixedFps": 60,
            "maxSubsteps": 4,
            "seed": 7,
            "prewarmSteps": 0,
            "pausePolicy": "gameplay"
        }
    })json")
                                                 .value());
    auto decoded_project = decode_compiled_project(document, "sim-scene-program.json");
    if (!decoded_project)
        UNSCOPED_INFO(decoded_project.error().front().message);
    REQUIRE(decoded_project);
    auto project_with_sim = std::move(decoded_project).value();
    auto state = SessionState::create(project_with_sim);
    REQUIRE(state);
    const SavedStageNodeKey sim_key{SavedRoomPresentationOwner{id<RoomId>("hall")},
                                    id<StageMountSlotId>("default"), sim_address};
    auto snapshot = make_save_state(project_with_sim, state.value());
    REQUIRE(snapshot);
    snapshot.value().stage_parameters.emplace(
        sim_key, StageParameterOverride{{std::string{simulation_time_scale_parameter}, 0.5}});
    auto encoded = encode_save_state(project_with_sim, snapshot.value());
    if (!encoded)
        UNSCOPED_INFO(encoded.error().front().message);
    REQUIRE(encoded);
    const auto& rows = encoded.value()["presentation"]["stageNodes"];
    REQUIRE(rows.size() == 1);
    REQUIRE(rows[0].contains("simulationSurface"));
    CHECK(rows[0]["simulationSurface"]["timeScale"].as<double>() == Approx(0.5));

    auto decoded = decode_save_state(project_with_sim, encoded.value(), "sim-param-save.json");
    REQUIRE(decoded);
    const auto found = decoded.value().stage_parameters.find(sim_key);
    REQUIRE(found != decoded.value().stage_parameters.end());
    CHECK(std::get<double>(found->second.at(std::string{simulation_time_scale_parameter})) ==
          Approx(0.5));

    // Reject empty simulationSurface override object.
    auto bad_encoded = encoded.value();
    bad_encoded["presentation"]["stageNodes"][0]["simulationSurface"] = jsoncons::json::object();
    CHECK_FALSE(decode_save_state(project_with_sim, bad_encoded, "sim-param-empty.json"));
}

TEST_CASE("Composition surface exports, grandchild re-exports, isolation and simulation DAG "
          "acyclicity",
          "[spatial]")
{
    auto make_sim = [](std::uint8_t attachments = 2) {
        return SimulationAttachment{
            .material = compiled::MaterialApplication{.material = id<MaterialId>("sim-water")},
            .width = 64,
            .height = 64,
            .attachment_count = attachments,
            .fixed_fps = 60,
            .max_substeps = 4,
        };
    };
    auto recompose_stage = [&](const SpatialDefinitions& d,
                               const StageId& sid) -> Result<StageSnapshot, Diagnostics> {
        StageOccurrences occ;
        if (auto res = occ.recompose(d, {mount(shell(), "main", sid.text().c_str())}); !res)
            return Result<StageSnapshot, Diagnostics>::failure(std::move(res).error());
        return Result<StageSnapshot, Diagnostics>::success(occ.snapshot());
    };
    auto make_visual = [](StageNodePath target, std::optional<std::string> exp = std::nullopt,
                          std::uint8_t attachment = 0, bool linear = false) {
        Visual visual;
        visual.bounds = {0, 0, 100, 100};
        visual.material = compiled::MaterialApplication{.material = id<MaterialId>("water-2d")};
        visual.material->simulations.push_back(
            compiled::MaterialApplicationSimulationOverride{.name = "s_state0",
                                                            .node = std::move(target),
                                                            .export_name = std::move(exp),
                                                            .attachment = attachment,
                                                            .linear = linear});
        return visual;
    };

    // Grandchild -> Child (re-export) -> Parent Stage (two isolated instances + consumer).
    SpatialDefinitions defs;
    {
        Composition grandchild{id<CompositionId>("puddle-core"), {}};
        auto sim_node = node("sim");
        sim_node.attachments.emplace_back(make_sim(2));
        grandchild.nodes.push_back(std::move(sim_node));
        grandchild.contract.surfaces.emplace(
            "height", CompositionSurfaceExport{.node = {id<StageNodeId>("sim")}});
        defs.compositions.emplace(grandchild.id, std::move(grandchild));
    }
    {
        Composition child{id<CompositionId>("puddle-wrapper"), {}};
        auto mount = node("inner");
        mount.composition = id<CompositionId>("puddle-core");
        child.nodes.push_back(std::move(mount));
        child.contract.surfaces.emplace(
            "surface",
            CompositionSurfaceExport{.node = {id<StageNodeId>("inner")}, .export_name = "height"});
        defs.compositions.emplace(child.id, std::move(child));
    }

    Stage stage{id<StageId>("pond-stage"), StageSpace::Canvas2D, {}, {}};
    auto cam = node("cam");
    cam.attachments.emplace_back(Camera{Canvas2D{{200, 200}, 1}});
    stage.nodes.push_back(std::move(cam));
    auto mount_a = node("puddle-a");
    mount_a.composition = id<CompositionId>("puddle-wrapper");
    stage.nodes.push_back(std::move(mount_a));
    auto mount_b = node("puddle-b");
    mount_b.composition = id<CompositionId>("puddle-wrapper");
    stage.nodes.push_back(std::move(mount_b));
    auto draw_a = node("draw-a");
    draw_a.attachments.emplace_back(make_visual({id<StageNodeId>("puddle-a")}, "surface", 1, true));
    stage.nodes.push_back(std::move(draw_a));
    auto draw_b = node("draw-b");
    draw_b.attachments.emplace_back(
        make_visual({id<StageNodeId>("puddle-b")}, "surface", 0, false));
    stage.nodes.push_back(std::move(draw_b));
    defs.stages.emplace(stage.id, stage);

    const auto mounted_res = recompose_stage(defs, stage.id);
    REQUIRE(mounted_res);
    const auto& mounted = mounted_res.value().stages.front();

    // Exactly two live Simulation Surface occurrences (no extra slot for re-exports).
    std::vector<StageOccurrenceId> sim_occs;
    const MountedStageNode* draw_a_node = nullptr;
    const MountedStageNode* draw_b_node = nullptr;
    for (const auto& n : mounted.nodes) {
        if (stage_simulation(n.attachments))
            sim_occs.push_back(n.occurrence);
        if (n.key.address.composition_instances.empty() &&
            n.key.address.terminal == StageNodePath{id<StageNodeId>("draw-a")})
            draw_a_node = &n;
        if (n.key.address.composition_instances.empty() &&
            n.key.address.terminal == StageNodePath{id<StageNodeId>("draw-b")})
            draw_b_node = &n;
    }
    REQUIRE(sim_occs.size() == 2);
    CHECK(sim_occs[0] != sim_occs[1]);
    REQUIRE(draw_a_node != nullptr);
    REQUIRE(draw_b_node != nullptr);
    const auto resolved_a = resolve_mounted_simulation_surface(
        mounted, *draw_a_node,
        std::get<Visual>(draw_a_node->attachments.front()).material->simulations.front());
    const auto resolved_b = resolve_mounted_simulation_surface(
        mounted, *draw_b_node,
        std::get<Visual>(draw_b_node->attachments.front()).material->simulations.front());
    REQUIRE(resolved_a.has_value());
    REQUIRE(resolved_b.has_value());
    CHECK(*resolved_a != *resolved_b);
    CHECK(*resolved_a == sim_occs[0]);
    CHECK(*resolved_b == sim_occs[1]);

    // Reject missing intermediate export.
    {
        auto bad_defs = defs;
        bad_defs.compositions.at(id<CompositionId>("puddle-wrapper")).contract.surfaces.clear();
        const auto bad = recompose_stage(bad_defs, stage.id);
        REQUIRE_FALSE(bad);
        CHECK(bad.error().front().code == "spatial.missing_simulation_surface_export");
    }

    // Reject private descendant path without export.
    {
        auto bad_defs = defs;
        auto& bad_stage = bad_defs.stages.at(stage.id);
        bad_stage.nodes.back().attachments = {make_visual(
            {id<StageNodeId>("puddle-b"), id<StageNodeId>("inner"), id<StageNodeId>("sim")},
            std::nullopt, 0)};
        const auto bad = recompose_stage(bad_defs, stage.id);
        REQUIRE_FALSE(bad);
        CHECK(bad.error().front().code == "spatial.missing_simulation_surface");
    }

    // Reject out-of-range attachment on exported surface (terminal has 2 attachments: 0..1).
    {
        auto bad_defs = defs;
        auto& bad_stage = bad_defs.stages.at(stage.id);
        bad_stage.nodes.back().attachments = {
            make_visual({id<StageNodeId>("puddle-b")}, "surface", 2)};
        const auto bad = recompose_stage(bad_defs, stage.id);
        REQUIRE_FALSE(bad);
        CHECK(bad.error().front().code == "spatial.simulation_attachment_range");
    }

    // Reject direct self-loop.
    {
        SpatialDefinitions cycle_defs;
        Stage s{id<StageId>("cycle"), StageSpace::Canvas2D, {}, {}};
        auto sim_node = node("a");
        auto sim = make_sim(1);
        sim.material.simulations.push_back(compiled::MaterialApplicationSimulationOverride{
            .name = "s_in", .node = {id<StageNodeId>("a")}});
        sim_node.attachments.emplace_back(sim);
        s.nodes.push_back(std::move(sim_node));
        cycle_defs.stages.emplace(s.id, s);
        const auto bad = recompose_stage(cycle_defs, s.id);
        REQUIRE_FALSE(bad);
        CHECK(bad.error().front().code == "spatial.simulation_cycle");
    }

    // Reject 2-node cycle.
    {
        SpatialDefinitions cycle_defs;
        Stage s{id<StageId>("cycle-2"), StageSpace::Canvas2D, {}, {}};
        auto node_a = node("a");
        auto sim_a = make_sim(1);
        sim_a.material.simulations.push_back(compiled::MaterialApplicationSimulationOverride{
            .name = "s_in", .node = {id<StageNodeId>("b")}});
        node_a.attachments.emplace_back(sim_a);
        auto node_b = node("b");
        auto sim_b = make_sim(1);
        sim_b.material.simulations.push_back(compiled::MaterialApplicationSimulationOverride{
            .name = "s_in", .node = {id<StageNodeId>("a")}});
        node_b.attachments.emplace_back(sim_b);
        s.nodes.push_back(std::move(node_a));
        s.nodes.push_back(std::move(node_b));
        cycle_defs.stages.emplace(s.id, s);
        const auto bad = recompose_stage(cycle_defs, s.id);
        REQUIRE_FALSE(bad);
        CHECK(bad.error().front().code == "spatial.simulation_cycle");
    }

    // Acyclic chaining across Composition exports succeeds; cycles inside exported Compositions
    // are rejected deterministically.
    {
        auto chain_defs = defs;
        auto& chain_stage = chain_defs.stages.at(stage.id);
        auto downstream = node("downstream-sim");
        auto sim = make_sim(1);
        sim.material.simulations.push_back(
            compiled::MaterialApplicationSimulationOverride{.name = "s_in",
                                                            .node = {id<StageNodeId>("puddle-a")},
                                                            .export_name = "surface",
                                                            .attachment = 0});
        downstream.attachments.emplace_back(sim);
        chain_stage.nodes.push_back(std::move(downstream));
        CHECK(recompose_stage(chain_defs, stage.id));

        // Now add a cycle inside the exported Composition (two mutually dependent sims).
        auto& core = chain_defs.compositions.at(id<CompositionId>("puddle-core"));
        auto& sim_a = std::get<SimulationAttachment>(core.nodes[0].attachments[0]);
        sim_a.material.simulations.push_back(compiled::MaterialApplicationSimulationOverride{
            .name = "s_back", .node = {id<StageNodeId>("sim2")}});
        auto sim2_node = node("sim2");
        auto sim2 = make_sim(1);
        sim2.material.simulations.push_back(compiled::MaterialApplicationSimulationOverride{
            .name = "s_fwd", .node = {id<StageNodeId>("sim")}});
        sim2_node.attachments.emplace_back(sim2);
        core.nodes.push_back(std::move(sim2_node));
        const auto bad = recompose_stage(chain_defs, stage.id);
        REQUIRE_FALSE(bad);
        CHECK(bad.error().front().code == "spatial.simulation_cycle");
    }
}

TEST_CASE("Ambient Motion Entries resolve inline tracks and reject two enabled replace writers",
          "[spatial][motion-track][ambient-entries]")
{
    const auto stage_id = id<StageId>("room");
    const auto fade = [](const char* name, StageNodePath target, double value) {
        return MotionTrack{
            id<MotionTrackId>(name),
            100,
            {100, MotionKeyframes{{std::move(target), MotionProperty::Opacity, {}}, {{0, value}}}}};
    };
    const auto entry = [](const char* name, MotionTrackRefKind kind, const char* track,
                          bool enabled = true) {
        return AmbientMotionEntry{id<AmbientMotionEntryId>(name),
                                  MotionTrackRef{kind, id<MotionTrackId>(track)}, enabled};
    };
    using Kind = MotionTrackRefKind;
    SpatialDefinitions source;
    source.motion_tracks.emplace(id<MotionTrackId>("own"), fade("own", {}, 0.25));
    auto lamp = node("lamp");
    auto shade = node("shade");
    lamp.children.push_back(shade);
    auto other = node("other");
    lamp.motion = {entry("own", Kind::Record, "own")};
    other.motion = {entry("remote", Kind::Inline, "remote", false)};
    Stage stage{stage_id, StageSpace::Canvas2D, {lamp, other}, {}};
    // Inline targets are paths from the root of the owning record.
    stage.motion_tracks = {fade("remote", {lamp.id}, 0.75),
                           fade("child", {lamp.id, shade.id}, 0.5)};
    source.stages.emplace(stage_id, stage);
    REQUIRE(FeatureContractGraph::compile(source, {}));

    // A different target is not a conflict, whichever Node holds the entry.
    auto& nodes = source.stages.at(stage_id).nodes;
    nodes[1].motion.push_back(entry("child", Kind::Inline, "child"));
    REQUIRE(FeatureContractGraph::compile(source, {}));
    nodes[1].motion[0].enabled = true;
    const auto conflict = FeatureContractGraph::compile(source, {});
    REQUIRE_FALSE(conflict);
    CHECK(conflict.error().front().code == "motion.ambient_conflict");
    CHECK(conflict.error().front().json_pointer == "/stages/0/nodes/1/motion/0");
    nodes[1].motion[0].enabled = false;

    nodes[1].motion[1].track->id = id<MotionTrackId>("own");
    const auto missing = FeatureContractGraph::compile(source, {});
    REQUIRE_FALSE(missing);
    CHECK(missing.error().front().code == "motion.missing_track");
    CHECK(missing.error().front().json_pointer == "/stages/0/nodes/1/motion/1/track");
    nodes[1].motion[1].track->id = id<MotionTrackId>("child");

    // Enabled at run time, the entry of the later Node wins and is reported.
    const auto mounting = mount(shell(), "main", "room");
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(source, {mounting}));
    const StageNodeKey lamp_key{mounting.key, address({"lamp"})};
    const StageNodeKey other_key{mounting.key, address({"other"})};
    const auto& mounted = occurrences.snapshot().stages.front();
    CHECK(ambient_motion_conflicts(occurrences.snapshot(), mounted).empty());
    const auto bound = [](Kind kind, const char* track) {
        return BoundStageNodeMotion{{kind, id<MotionTrackId>(track)}, true, 1.};
    };
    REQUIRE(occurrences.bind_desired_motion(
        {{other_key, {{id<AmbientMotionEntryId>("remote"), bound(Kind::Inline, "remote")}}}}));
    const auto conflicts = ambient_motion_conflicts(occurrences.snapshot(), mounted);
    REQUIRE(conflicts.size() == 1);
    CHECK(conflicts.front().node == other_key);
    CHECK(conflicts.front().entry.text() == "remote");
    CHECK(conflicts.front().overridden_node == lamp_key);
    const auto lamp_occurrence = occurrences.resolve(lamp_key)->occurrence;
    auto sampled = sample_static_stage_motion(occurrences.snapshot(), mounted, 0);
    REQUIRE(sampled);
    CHECK(sampled.value().opacity.at(lamp_occurrence).replace == 0.75);

    // Overriding one entry leaves the others playing. Added entries follow the authored ones.
    REQUIRE(occurrences.bind_desired_motion(
        {{other_key,
          {{id<AmbientMotionEntryId>("child"), DisabledStageNodeMotion{}},
           {id<AmbientMotionEntryId>("added"), bound(Kind::Record, "own")},
           {id<AmbientMotionEntryId>("remote"), bound(Kind::Inline, "remote")}}}}));
    const auto resolved = resolve_node_ambient_motions(occurrences.snapshot(), mounted,
                                                       *occurrences.resolve(other_key));
    REQUIRE(resolved);
    REQUIRE(resolved.value().size() == 2);
    CHECK(resolved.value()[0].entry.text() == "remote");
    CHECK(resolved.value()[1].entry.text() == "added");

    DesiredAmbientMotion too_many;
    for (int i = 0; i < 7; ++i)
        too_many.emplace(id<AmbientMotionEntryId>(("extra-" + std::to_string(i)).c_str()),
                         bound(Kind::Record, "own"));
    const auto limited = occurrences.bind_desired_motion({{other_key, too_many}});
    REQUIRE_FALSE(limited);
    CHECK(limited.error().front().code == "motion.entry_limit");
}

TEST_CASE("Desired motion addresses one Ambient Motion Entry or every entry",
          "[spatial][motion-track][ambient-entries]")
{
    const auto project = scene_project(true);
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto& state = created.value();
    const auto& frame = std::get<SceneFrame>(state.flow_stack().back());
    const StageNodeKey key{
        {ScenePresentationOwner{frame.frame_id, frame.scene}, id<StageMountSlotId>("main")},
        address({"actor"})};
    const auto first = id<AmbientMotionEntryId>("first");
    const auto second = id<AmbientMotionEntryId>("second");
    const BoundStageNodeMotion bound{
        {MotionTrackRefKind::Inline, id<MotionTrackId>("idle")}, true, 1.};
    // Only clearing and disabling can address every entry.
    CHECK_FALSE(state.set_stage_node_motion(project, key, std::nullopt, bound));
    REQUIRE(state.set_stage_node_motion(project, key, first, bound));
    REQUIRE(state.set_stage_node_motion(project, key, second, bound));
    REQUIRE(state.set_stage_node_motion(project, key, first, std::nullopt));
    CHECK(state.stage_motion_state().at(key) == DesiredAmbientMotion{{second, bound}});
    REQUIRE(state.set_stage_node_motion(project, key, std::nullopt, DisabledStageNodeMotion{}));
    CHECK(state.stage_motion_state().at(key) ==
          DesiredAmbientMotion{{second, DisabledStageNodeMotion{}}});
    for (int i = 0; i < 7; ++i)
        REQUIRE(state.set_stage_node_motion(
            project, key, id<AmbientMotionEntryId>(("extra-" + std::to_string(i)).c_str()), bound));
    const auto limited = state.set_stage_node_motion(project, key, first, bound);
    REQUIRE_FALSE(limited);
    CHECK(limited.error().front().code == "motion.entry_limit");
    REQUIRE(state.set_stage_node_motion(project, key, std::nullopt, std::nullopt));
    CHECK_FALSE(state.stage_motion_state().contains(key));
}

TEST_CASE("Aiming finds a proper rotation under scaled and mirrored parents", "[spatial][math]")
{
    const auto unit = [](Vec3 v) {
        const auto length = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        return Vec3{v.x / length, v.y / length, v.z / length};
    };
    const auto near = [](Vec3 a, Vec3 b) {
        CHECK(std::abs(a.x - b.x) < 1e-3f);
        CHECK(std::abs(a.y - b.y) < 1e-3f);
        CHECK(std::abs(a.z - b.z) < 1e-3f);
    };
    const auto parent_scale = GENERATE(Vec3{1, 1, 1}, Vec3{-1, 1, 1}, Vec3{3, 0.5f, 2},
                                       Vec3{-3, 0.5f, 2}, Vec3{2, -1, -4});
    const auto scale = GENERATE(Vec3{1, 1, 1}, Vec3{2, 3, 4}, Vec3{1, -1, 1}, Vec3{1, 1, -1});
    const auto up = GENERATE(Vec3{0, 1, 0}, Vec3{1, 0, 0}, Vec3{0, 2e-20f, 1e-20f});
    CAPTURE(parent_scale.x, parent_scale.y, parent_scale.z, scale.y, scale.z, up.x, up.y);
    const auto parent = local_matrix({.position = {4, -2, 7},
                                      .rotation = euler_yxz_degrees({20, 50, -35}),
                                      .scale = parent_scale});
    REQUIRE(parent);
    const auto pivot = GENERATE(Vec3{}, Vec3{0.5f, -1, 2});
    Transform local{.position = {1, 2, 3}, .scale = scale, .pivot = pivot};
    const Vec3 target{-6, 5, 11};
    const auto solved = solve_aim(local, *parent, target, up);
    REQUIRE_FALSE(solved.failure);
    local.rotation = solved.rotation;
    const auto matrix = local_matrix(local);
    REQUIRE(matrix);
    const auto pose = camera_world_pose(multiply(*parent, *matrix));
    REQUIRE(pose);
    const auto axes = local_matrix({.rotation = pose->rotation});
    REQUIRE(axes);
    const auto forward = transform_vector(*axes, {0, 0, -1});
    // The aim starts at the pivot, which a rotation leaves in place. The eye is the local origin.
    const auto world = multiply(*parent, *matrix);
    const auto origin = transform_point(*parent, local.position);
    near(transform_point(world, pivot), origin);
    near(pose->position, transform_point(world, {}));
    near(forward, unit({target.x - origin.x, target.y - origin.y, target.z - origin.z}));
    const auto right = transform_vector(*axes, {1, 0, 0});
    const auto wanted = unit({up.x * 1e10f, up.y * 1e10f, up.z * 1e10f});
    CHECK(std::abs(right.x * wanted.x + right.y * wanted.y + right.z * wanted.z) < 1e-3f);
    const auto raised = transform_vector(*axes, {0, 1, 0});
    CHECK(raised.x * wanted.x + raised.y * wanted.y + raised.z * wanted.z > 0);
}

TEST_CASE("Aiming refuses input without one answer", "[spatial][math]")
{
    constexpr auto nan = std::numeric_limits<float>::quiet_NaN();
    const auto failure = [](Transform local, const Mat4& parent, Vec3 target, Vec3 up) {
        return solve_aim(local, parent, target, up).failure;
    };
    const Vec3 y{0, 1, 0};
    Mat4 flat = identity_matrix;
    flat[10] = 0;
    CHECK(failure({}, identity_matrix, {}, y) == AimFailure::CoincidentTarget);
    CHECK(failure({}, identity_matrix, {0, 0, nan}, y) == AimFailure::InvalidInput);
    CHECK(failure({}, identity_matrix, {0, 0, -1}, {}) == AimFailure::InvalidUp);
    CHECK(failure({}, identity_matrix, {0, 0, -1}, {0, nan, 0}) == AimFailure::InvalidUp);
    CHECK(failure({}, identity_matrix, {0, -4, 0}, y) == AimFailure::CollinearUp);
    CHECK(failure({}, identity_matrix, {1e-6f, 4, 0}, y) == AimFailure::CollinearUp);
    CHECK(failure({}, flat, {0, 0, -1}, y) == AimFailure::SingularParent);
    CHECK_FALSE(failure({.pivot = {0, 1, 0}}, identity_matrix, {0, 0, -1}, y));
    CHECK(failure({.position = {0, 0, -1}, .pivot = {0, 1, 0}}, identity_matrix, {0, 0, -1}, y) ==
          AimFailure::CoincidentTarget);
}

TEST_CASE("Euler angles have one canonical YXZ form", "[spatial][math]")
{
    const auto same = [](Vec3 actual, Vec3 expected) {
        CAPTURE(actual.x, actual.y, actual.z, expected.x, expected.y, expected.z);
        CHECK(std::abs(actual.x - expected.x) < 1e-4f);
        CHECK(std::abs(actual.y - expected.y) < 1e-4f);
        CHECK(std::abs(actual.z - expected.z) < 1e-4f);
    };
    const auto angles = [](Quaternion q) {
        const auto result = canonical_euler_yxz_degrees(q);
        // The sign and the length of a quaternion do not change its rotation.
        CHECK(canonical_euler_yxz_degrees({-q.x, -q.y, -q.z, -q.w}) == result);
        CHECK(canonical_euler_yxz_degrees({2 * q.x, 2 * q.y, 2 * q.z, 2 * q.w}) == result);
        for (const float value : {result.x, result.y, result.z})
            CHECK((value != 0 || !std::signbit(value)));
        CHECK(std::abs(result.x) <= 90);
        CHECK((result.y >= -180 && result.y < 180));
        CHECK((result.z >= -180 && result.z < 180));
        return result;
    };

    // Regular orientations keep their angles, and any others return to the same orientation.
    for (float x = -80; x <= 80; x += 20)
        for (float y = -170; y <= 170; y += 34)
            for (float z = -170; z <= 170; z += 34)
                same(angles(euler_yxz_degrees({x, y, z})), {x, y, z});
    for (const Vec3 input : {Vec3{100, 20, 30}, Vec3{-135, 200, -300}, Vec3{89.9f, 45, 10},
                             Vec3{90, 70, 25}, Vec3{-90, -70, 25}}) {
        const auto q = euler_yxz_degrees(input);
        const auto back = euler_yxz_degrees(angles(q));
        CHECK(std::abs(q.x * back.x + q.y * back.y + q.z * back.z + q.w * back.w) > 1 - 1e-5f);
    }

    // At a pole only one turn is left, and it goes to Y.
    same(angles(euler_yxz_degrees({90, 70, 25})), {90, 45, 0});
    same(angles(euler_yxz_degrees({-90, 70, 25})), {-90, 95, 0});
    CHECK(angles(euler_yxz_degrees({90, 0, 0})) == Vec3{90, 0, 0});
    CHECK(angles(euler_yxz_degrees({-90, 0, 0})) == Vec3{-90, 0, 0});

    // cos(X) is 1e-5 at the threshold. Z survives above it and moves into Y below it.
    const auto near_pole = [&](double cosine, double sign) {
        const double half = sign * (std::numbers::pi / 2 - cosine) / 2;
        const double turn = std::numbers::pi / 12; // Z = 30
        return angles({static_cast<float>(std::sin(half) * std::cos(turn)),
                       static_cast<float>(-std::sin(half) * std::sin(turn)),
                       static_cast<float>(std::cos(half) * std::sin(turn)),
                       static_cast<float>(std::cos(half) * std::cos(turn))});
    };
    for (const double sign : {1., -1.}) {
        const auto above = near_pole(1e-3, sign);
        CHECK(std::abs(above.x) < 90);
        CHECK(std::abs(above.z - 30) < 0.1f);
        const auto below = near_pole(1e-6, sign);
        CHECK(below.x == sign * 90);
        CHECK(below.z == 0);
        CHECK(std::abs(below.y + sign * 30) < 0.01f);
    }
    // Here cos(X) is the excess of w over x, so these sit just below and just above 1e-10.
    CHECK(angles({1, 0, 0, 1 + 9.5e-6f}).x == 90);
    CHECK(angles({1, 0, 0, 1 + 1.05e-5f}).x < 90);
    CHECK(angles({-1, 0, 0, 1 + 9.5e-6f}).x == -90);
    CHECK(angles({-1, 0, 0, 1 + 1.05e-5f}).x > -90);

    // Half turns land on -180, and both zeros on +0.
    CHECK(angles({0, 1, 0, 0}) == Vec3{0, -180, 0});
    CHECK(angles({0, 0, 1, 0}) == Vec3{0, 0, -180});
    CHECK(angles({1, 0, 0, 0}) == Vec3{0, -180, -180});
    CHECK(angles({-0.0f, -0.0f, -0.0f, 1}) == Vec3{});
    CHECK(angles({0, 1, 0, 1e-9f}).y == -180); // Just below 180 before rounding.
    CHECK(canonical_euler_yxz_degrees({0, 0, 0, 0}) == Vec3{});

    // Scripts write angles and read them back, so these bits must match on every target. Close to a
    // pole one rounding step in the quaternion moves Y and Z by hundredths of a degree.
    CHECK(angles(euler_yxz_degrees({30, 45, 60})) == Vec3{30, 45, 60});
    CHECK(angles(euler_yxz_degrees({89.999f, 20, 30})) ==
          Vec3{0x1.67fefap+6f, 0x1.3f55e6p+4f, 0x1.df55e6p+4f});
    CHECK(angles(euler_yxz_degrees({-89.999f, 20, 30})) ==
          Vec3{-0x1.67fefap+6f, 0x1.4019ap+4f, 0x1.dfe66p+4f});

    // Exact results. Any target that differs here breaks Replay.
    CHECK(angles({0, 1, 0, 1}) == Vec3{0, 90, 0});
    CHECK(angles({1, 2, 3, 4}) == Vec3{-7.66225576f, 47.7263107f, 70.3461761f});
}
