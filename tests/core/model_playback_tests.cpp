#include <noveltea/core/model_playback.hpp>
#include <noveltea/core/model_playback_catalog.hpp>
#include <noveltea/core/spatial_stage.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

namespace {
using namespace noveltea::core;

TEST_CASE("Spring joints and their descendants are excluded from gameplay tracking",
          "[model-ozz][vrm]")
{
    PreparedModel model;
    model.nodes.resize(6);
    model.nodes[0].children = {1, 5};
    model.nodes[1].children = {2, 3};
    model.nodes[3].children = {4};
    model.scenes = {{"world", {0}}};
    auto& springs = model.spring_bones.emplace().springs;
    springs.push_back({.joints = {{.node = 1}, {.node = 3}}});
    const auto catalog = model_playback_catalog(model, {.scene = 0}, {});
    REQUIRE(catalog);
    CHECK(catalog.value().blocked_tracking_nodes == std::set<std::uint32_t>{1, 2, 3, 4});
    const auto safe = model_tracking_ancestry(catalog.value(), 5);
    REQUIRE(safe);
    CHECK(*safe == std::set<std::uint32_t>{0, 5});
    model.spring_bones.reset();
    CHECK(model_spring_tracking_nodes(model).empty());
}

TEST_CASE("Humanoid intents preserve only authoritative state across reconstruction", "[model-ozz]")
{
    ModelPlayback playback;
    REQUIRE(playback.set_expression_weight("happy", 0.0));
    CHECK_FALSE(playback.set_expression_weight("happy", 1.1));
    REQUIRE(playback.set_gaze(ModelGazeIntent{ModelGazeNone{}, 100}));
    REQUIRE(playback.set_gaze(ModelGazeIntent{ModelGazePointer{}, 150}));
    const ModelIkChain chain{ModelIkNodes{0, 1, 2},
                             ModelWorldPointTarget{{1, 2, 3}},
                             noveltea::Vec3{0, 1, 0},
                             .5f,
                             10.f,
                             .8f};
    REQUIRE(playback.set_ik({{chain, 200}}));
    CHECK_FALSE(playback.set_ik({{chain}, {chain}}));
    CHECK_FALSE(playback.set_ik(std::vector<ModelIkIntent>(5, {chain})));
    const auto snapshot = playback.save_snapshot();
    REQUIRE(snapshot.gaze);
    CHECK(std::holds_alternative<ModelGazeNone>(*snapshot.gaze));
    CHECK(snapshot.expression_weights.at("happy") == 0);
    REQUIRE(snapshot.ik.size() == 1);
    CHECK(snapshot.ik.front() == chain);
    auto restored = ModelPlayback::restore(snapshot);
    REQUIRE(restored);
    CHECK(restored.value().save_snapshot() == snapshot);
    CHECK_FALSE(restored.value().pointer_gaze());
    CHECK_FALSE(restored.value().gaze_smooth_ms());
    CHECK_FALSE(restored.value().ik().front().smooth_ms);
    ModelPlaybackCatalog catalog;
    catalog.writable = {true, true, true};
    catalog.parents = std::vector<std::optional<std::uint32_t>>{std::nullopt, 0, 1};
    CHECK_FALSE(restored.value().validate(catalog));
    catalog.vrm_expression_keys = std::set<std::string>{"happy"};
    CHECK(restored.value().validate(catalog));
    catalog.writable[1] = false;
    CHECK_FALSE(restored.value().validate(catalog));
    catalog.writable[1] = true;
    (*catalog.parents)[2] = 0;
    CHECK_FALSE(restored.value().validate(catalog));
    playback.skip();
    CHECK_FALSE(playback.pointer_gaze());
    CHECK(playback.save_snapshot() == snapshot);
    ModelPlayback pointer_only;
    REQUIRE(pointer_only.set_gaze(ModelGazeIntent{ModelGazePointer{}, 100}));
    CHECK(pointer_only.save_snapshot().empty());
    REQUIRE(pointer_only.set_gaze(ModelGazeIntent{ModelGazeActiveCamera{}, 40}));
    pointer_only.clear_pointer_gaze();
    CHECK_FALSE(pointer_only.pointer_gaze());
    REQUIRE(pointer_only.gaze());
    CHECK(std::holds_alternative<ModelGazeActiveCamera>(*pointer_only.gaze()));
    REQUIRE(pointer_only.set_gaze(ModelGazeIntent{ModelGazePointer{}, 30}));
    REQUIRE(pointer_only.set_gaze(std::nullopt));
    CHECK_FALSE(pointer_only.gaze());
    CHECK(pointer_only.pointer_gaze());
    CHECK(pointer_only.save_snapshot().empty());

    // Sparse gaze bone weights and eyeOffsetDeg validate, normalize defaults, and round-trip.
    ModelPlayback weighted;
    CHECK_FALSE(weighted.set_gaze(ModelGazeIntent{ModelGazeActiveCamera{}, std::nullopt, 1.1f}));
    CHECK_FALSE(weighted.set_gaze(ModelGazeIntent{ModelGazeActiveCamera{}, std::nullopt, -0.1f}));
    CHECK_FALSE(weighted.set_gaze(ModelGazeIntent{ModelGazeActiveCamera{}, std::nullopt,
                                                  std::nullopt, std::nullopt, std::nullopt,
                                                  ModelGazeEyeOffset{61.f, 0.f}}));
    REQUIRE(weighted.set_gaze(ModelGazeIntent{ModelGazeActiveCamera{}, std::nullopt, 1.0f, 0.35f,
                                              0.35f, ModelGazeEyeOffset{0.f, 0.f}}));
    CHECK_FALSE(weighted.gaze_settings().has_value());
    CHECK_FALSE(weighted.save_snapshot().gaze_settings.has_value());
    const ModelGazeIntent eye_only{ModelGazeActiveCamera{},       50, 0.0f, 0.0f, 0.0f,
                                   ModelGazeEyeOffset{12.f, -8.f}};
    REQUIRE(weighted.set_gaze(eye_only));
    REQUIRE(weighted.gaze_settings());
    CHECK(weighted.gaze_settings()->head_weight == 0.0f);
    CHECK(weighted.gaze_settings()->neck_weight == 0.0f);
    CHECK(weighted.gaze_settings()->chest_weight == 0.0f);
    CHECK(weighted.gaze_settings()->eye_offset_deg == ModelGazeEyeOffset{12.f, -8.f});
    const auto weighted_saved = weighted.save_snapshot();
    auto weighted_restored = ModelPlayback::restore(weighted_saved);
    REQUIRE(weighted_restored);
    CHECK(weighted_restored.value().gaze_settings() == weighted.gaze_settings());
}

TEST_CASE("External Model commands use a separate asset and clip identity on all layers",
          "[model-ozz][vrm]")
{
    const auto asset = AssetId::create("avatar").value();
    const auto motion = AssetId::create("motion").value();
    const auto missing = AssetId::create("missing").value();
    Model model{asset, {.scene = 0}, {}, {}};
    model.ozz_clip_count = 1;
    model.clip_keys = {{"shared", 0}};
    model.playback_catalog =
        ModelPlaybackCatalog{{{1, {{0, ModelProperty::Translation}}}}, {}, {true, true}};
    model.playback_catalog->external_clips[motion] = {{2, {{1, ModelProperty::Rotation}}}};
    model.playback_catalog->external_clip_keys[motion] = {{"shared", 0}};
    compiled::ModelPlaybackCommand command{
        .target = {StageMountSlotId::create("main").value(),
                   {{}, {StageNodeId::create("avatar").value()}}},
        .clip = std::string("shared"),
        .loop = MotionTrackLoop::Loop};
    auto initial = apply_model_playback_command(model, nullptr, command);
    REQUIRE(initial);
    auto playback = std::move(initial).value();
    command.clip_asset = motion;
    for (std::uint8_t layer = 0; layer < model_layer_count; ++layer) {
        command.layer = layer;
        auto started = apply_model_playback_command(model, &playback, command);
        REQUIRE(started);
        playback = std::move(started).value();
        REQUIRE(playback.find_clip(0, layer, motion));
        CHECK(playback.entries().at(*playback.find_clip(0, layer, motion)).definition.duration ==
              2);
    }
    REQUIRE(playback.find_clip(0, 0));
    const auto saved = playback.save_snapshot();
    command.action = compiled::ModelPlaybackAction::Seek;
    command.layer = 7;
    command.seconds = 1.25;
    auto seek = apply_model_playback_command(model, &playback, command);
    REQUIRE(seek);
    CHECK(seek.value().entries().at(*seek.value().find_clip(0, 7, motion)).elapsed ==
          Catch::Approx(1.25));
    command.action = compiled::ModelPlaybackAction::Stop;
    auto stop = apply_model_playback_command(model, &seek.value(), command);
    REQUIRE(stop);
    CHECK_FALSE(stop.value().find_clip(0, 7, motion));
    CHECK(stop.value().find_clip(0, 0));
    CHECK(stop.value().find_clip(0, 0, motion));
    command.action = compiled::ModelPlaybackAction::Play;
    command.clip_asset = missing;
    CHECK_FALSE(apply_model_playback_command(model, &playback, command));
    CHECK(playback.save_snapshot() == saved);
    command.clip_asset = motion;
    command.clip = std::string("unknown");
    CHECK_FALSE(apply_model_playback_command(model, &playback, command));
    CHECK(playback.save_snapshot() == saved);
    auto restored = ModelPlayback::restore(saved);
    REQUIRE(restored);
    CHECK(restored.value().validate(model.effective_playback_catalog()));
    CHECK(restored.value().save_snapshot() == saved);
}

TEST_CASE("Humanoid commands preserve authoritative intents and reject invalid rig writes",
          "[vrm][model-ozz]")
{
    using Action = compiled::ModelPlaybackAction;
    Model model{AssetId::create("avatar").value(), {.scene = 0}, {}, {}};
    model.playback_catalog = ModelPlaybackCatalog{{}, {}, {true, true, true}};
    model.playback_catalog->parents = std::vector<std::optional<std::uint32_t>>{std::nullopt, 0, 1};
    model.playback_catalog->vrm_expression_keys = std::set<std::string>{"happy"};
    compiled::ModelPlaybackCommand command{
        .target = {StageMountSlotId::create("main").value(),
                   {{}, {StageNodeId::create("avatar").value()}}}};
    command.action = Action::SetExpression;
    command.expression = "happy";
    command.expression_weight = .75;
    auto expression = apply_model_playback_command(model, nullptr, command);
    REQUIRE(expression);
    CHECK(expression.value().expression_weights().at("happy") == .75);
    command.expression = "unknown";
    CHECK_FALSE(apply_model_playback_command(model, &expression.value(), command));
    command.expression.reset();
    command.expression_weight.reset();
    command.action = Action::SetGaze;
    command.gaze = ModelGazeIntent{ModelGazeActiveCamera{}, 100};
    auto gaze = apply_model_playback_command(model, &expression.value(), command);
    REQUIRE(gaze);
    CHECK(gaze.value().gaze_smooth_ms() == 100);
    command.gaze = ModelGazeIntent{ModelGazePointer{}, 50};
    CHECK_FALSE(apply_model_playback_command(model, &gaze.value(), command));
    auto visual = apply_model_playback_command(model, &gaze.value(), command, false, nullptr, true);
    REQUIRE(visual);
    CHECK(visual.value().pointer_gaze());
    CHECK(visual.value().save_snapshot() == gaze.value().save_snapshot());
    command.gaze.reset();
    command.action = Action::SetIk;
    const ModelIkIntent reach{ModelIkChain{ModelIkNodes{0, 1, 2}, ModelWorldPointTarget{{1, 2, 3}}},
                              200};
    command.ik = std::vector<ModelIkIntent>{reach};
    auto ik = apply_model_playback_command(model, &gaze.value(), command);
    REQUIRE(ik);
    CHECK(ik.value().ik() == *command.ik);
    const auto durable = ik.value().save_snapshot();
    auto restored = ModelPlayback::restore(durable);
    REQUIRE(restored);
    CHECK(restored.value().save_snapshot() == durable);
    CHECK_FALSE(restored.value().gaze_smooth_ms());
    CHECK_FALSE(restored.value().ik()[0].smooth_ms);
    command.ik->front().chain.binding = ModelIkNodes{2, 1, 0};
    CHECK_FALSE(apply_model_playback_command(model, &ik.value(), command));
    command.ik.reset();
    command.action = Action::ClearIk;
    auto cleared = apply_model_playback_command(model, &ik.value(), command);
    REQUIRE(cleared);
    CHECK(cleared.value().ik().empty());
    command.action = Action::ClearGaze;
    cleared = apply_model_playback_command(model, &cleared.value(), command);
    REQUIRE(cleared);
    CHECK_FALSE(cleared.value().gaze());
    CHECK(cleared.value().expression_weights().at("happy") == .75);
}

TEST_CASE("Model scalar morph tracks sample glTF interpolation in random access", "[model-ozz]")
{
    using Catch::Approx;
    ModelMorphTrack track{
        0, 0, ModelMorphInterpolation::Step, {{1, 0, 0, 2}, {3, 1, 0, 0}, {4, -1}}};
    REQUIRE(valid_model_morph_track(track));
    CHECK(sample_model_morph_track(track, 4) == -1);
    CHECK(sample_model_morph_track(track, 2.5f) == 0);
    CHECK(sample_model_morph_track(track, 3) == 1);
    CHECK(sample_model_morph_track(track, -1) == 0);
    track.interpolation = ModelMorphInterpolation::Linear;
    CHECK(sample_model_morph_track(track, 2) == .5f);
    CHECK(sample_model_morph_track(track, 3.5f) == 0);
    track.interpolation = ModelMorphInterpolation::CubicSpline;
    const auto value = sample_model_morph_track(track, 2);
    REQUIRE(value);
    // Tangents are derivatives per second, not already multiplied by the segment duration.
    CHECK(*value == Approx(1.0f));
    CHECK(sample_model_morph_track(track, 3) == 1);
    CHECK_FALSE(sample_model_morph_track(track, std::numeric_limits<float>::infinity()));
    track.keys[1].time = 1;
    CHECK_FALSE(valid_model_morph_track(track));
}

TEST_CASE("Character Model semantics interleave static overrides with ordered clip layers",
          "[character][model-ozz]")
{
    using namespace noveltea;
    auto model = std::make_shared<PreparedModel>();
    model->nodes.resize(1);
    model->nodes[0].rest_trs = Transform{};
    model->clips = {{std::byte{1}}, {std::byte{2}}, {std::byte{3}}, {std::byte{4}}};
    ModelPlaybackCatalog catalog{{{1, {{0, ModelProperty::Translation}}, {{0, 0}}},
                                  {1, {{0, ModelProperty::Translation}}, {{0, 0}}},
                                  {1, {{0, ModelProperty::Scale}}, {{0, 0}, {0, 1}}},
                                  {1, {{0, ModelProperty::Rotation}}, {{0, 0}}}},
                                 {},
                                 {true}};
    catalog.morph_channels = {{0, 0}, {0, 1}, {0, 2}};
    const auto turn = euler_yxz_degrees({0, 90, 0});
    const ModelClipEvaluator evaluator = [&](auto bytes, auto count, float) {
        ModelClipPose pose(count);
        switch (std::to_integer<int>(bytes.front())) {
        case 1:
            pose[0].position = Vec3{10, 0, 0};
            break;
        case 2:
            pose[0].position = Vec3{3, 0, 0};
            break;
        case 3:
            pose[0].scale = Vec3{2, 2, 2};
            break;
        case 4:
            pose[0].rotation = turn;
            break;
        }
        return pose;
    };
    using Tracks = std::vector<std::vector<ModelMorphTrack>>;
    auto tracks =
        std::make_shared<Tracks>(Tracks{{{0, 0, ModelMorphInterpolation::Linear, {{0, .1f}}}},
                                        {{0, 0, ModelMorphInterpolation::Linear, {{0, .2f}}}},
                                        {{0, 0, ModelMorphInterpolation::Linear, {{0, .6f}}},
                                         {0, 1, ModelMorphInterpolation::Linear, {{0, .8f}}}},
                                        {{0, 0, ModelMorphInterpolation::Linear, {{0, .9f}}}}});
    CharacterModelPresentation semantic{CharacterId::create("hero").value(),
                                        CharacterPresentationProfileId::create("world").value()};
    semantic.pose.nodes[0].transform.position = Vec3{2, 0, 0};
    semantic.pose.morphs[{0, 0}] = .3f;
    semantic.expression.morphs = {{{0, 0}, .4f}, {{0, 1}, .5f}};
    semantic.appearance.morphs[{0, 0}] = .7f;
    ModelPlayback playback;
    REQUIRE(playback.play(catalog, {.clip = 0, .layer = 1}));
    REQUIRE(playback.play(catalog,
                          {.clip = 1,
                           .layer = 2,
                           .layer_settings = ModelLayerSettings{ModelLayerMode::Additive, 1}}));
    REQUIRE(playback.play(catalog, {.clip = 2, .layer = 3}));
    ModelPoseInputs inputs{model, {}, {}, {}, evaluator};
    inputs.morph_tracks = tracks;
    inputs.morph_defaults = {{{0, 0}, 0}, {{0, 1}, 0}, {{0, 2}, .25f}};
    REQUIRE(sample_character_model_playback_inputs(inputs, semantic, playback));
    REQUIRE(inputs.clips.size() == 1);
    CHECK(inputs.clips[0].position == Vec3{5, 0, 0});
    CHECK(inputs.clips[0].scale == Vec3{2, 2, 2});
    CHECK(inputs.clip_morphs.at({0, 0}) == Catch::Approx(.7));
    CHECK(inputs.clip_morphs.at({0, 1}) == Catch::Approx(.8));
    CHECK_FALSE(inputs.clip_morphs.contains({0, 2}));
    REQUIRE(playback.play(catalog, {.clip = 3, .layer = 4}));
    REQUIRE(sample_character_model_playback_inputs(inputs, semantic, playback));
    CHECK(inputs.clips[0].rotation == turn);
    CHECK(inputs.clips[0].position == Vec3{5, 0, 0});
    CHECK(inputs.clip_morphs.at({0, 0}) == Catch::Approx(.9));
    CHECK(inputs.clip_morphs.at({0, 1}) == Catch::Approx(.8));

    // A blended Expression morph mixes with the lower layers, or the rest value without any.
    CharacterModelPresentation blended{semantic.character, semantic.profile};
    blended.pose.morphs[{0, 0}] = .2f;
    blended.expression.morphs = {{{0, 0}, 1.f}, {{0, 2}, .75f}};
    blended.expression.morph_blends = {{{0, 0}, .25f}, {{0, 2}, .5f}};
    REQUIRE(sample_character_model_playback_inputs(inputs, blended, ModelPlayback{}));
    CHECK(inputs.clip_morphs.at({0, 0}) == Catch::Approx(.4));
    CHECK(inputs.clip_morphs.at({0, 2}) == Catch::Approx(.5));
}

TEST_CASE("Model layers preserve sparse channels and blend in layer order", "[model-ozz]")
{
    using namespace noveltea;
    using Catch::Approx;
    const ModelChannel translation{1, ModelProperty::Translation};
    const ModelChannel rotation{1, ModelProperty::Rotation};
    const ModelChannel scale{2, ModelProperty::Scale};
    ModelPlaybackCatalog catalog{
        {{1, {translation}}, {1, {rotation, scale}}, {1, {translation}}, {1, {translation}}},
        {},
        {true, true, true}};
    catalog.parents = std::vector<std::optional<std::uint32_t>>{std::nullopt, 0, 0};
    PreparedModel model;
    model.nodes.resize(3);
    model.nodes[0].children = {1, 2};
    model.nodes[1].rest_trs = Transform{.position = {2, 0, 0}};
    model.nodes[2].rest_trs = Transform{};
    model.clips = {{std::byte{0}}, {std::byte{1}}, {std::byte{2}}, {std::byte{3}}};
    const auto turn = euler_yxz_degrees({0, 90, 0});
    const ModelClipEvaluator evaluator = [&](auto bytes, auto count, float) {
        ModelClipPose result(count);
        switch (std::to_integer<int>(bytes.front())) {
        case 0:
            result[1].position = Vec3{10, 0, 0};
            break;
        case 1:
            result[1].position = Vec3{100, 0, 0}; // Rest-filled, not a writer.
            result[1].rotation = turn;
            result[2].scale = Vec3{2, 2, 2};
            break;
        case 2:
            result[1].position = Vec3{6, 0, 0};
            break;
        case 3:
            result[1].position = Vec3{20, 0, 0};
            break;
        }
        return result;
    };
    ModelPlayback playback;
    REQUIRE(playback.play(catalog, {.clip = 2, .layer = 5}));
    REQUIRE(playback.set_layer(catalog, 5, {ModelLayerMode::Additive, .5}));
    REQUIRE(playback.play(catalog, {.clip = 0}));
    REQUIRE(playback.play(catalog, {.clip = 1, .layer = 3}));
    REQUIRE(playback.set_layer(catalog, 3, {ModelLayerMode::Override, .5, {1}}));
    const auto pose = playback.sample_clips(model, evaluator);
    REQUIRE(pose);
    CHECK((*pose)[1].position == Vec3{12, 0, 0});
    REQUIRE((*pose)[1].rotation);
    CHECK((*pose)[1].rotation->y == Approx(slerp({}, turn, .5f).y));
    CHECK_FALSE((*pose)[2].scale);
    const ModelPlaybackSampleSource sample_source{model, evaluator};
    const std::vector<ModelPoseCompositionStep> steps{
        ModelPoseLayerStep{0},
        ModelPoseOverrideStep{{{1, ModelNodeOverride{{.position = Vec3{30, 0, 0}}, false}}}, {}},
        ModelPoseLayerStep{3}, ModelPoseLayerStep{5}};
    const auto composed = playback.compose_steps(sample_source, steps);
    REQUIRE(composed);
    CHECK(composed->trs[1].position == Vec3{32, 0, 0});
    REQUIRE(composed->trs[1].rotation);
    CHECK(composed->trs[1].rotation->y == Approx(slerp({}, turn, .5f).y));
    CHECK_FALSE(playback.play(catalog, {.clip = 3, .layer = 3}));
    CHECK_FALSE(playback.play(catalog, {.clip = 3, .layer = 8}, true));
    CHECK_FALSE(playback.set_layer(catalog, 3, {ModelLayerMode::Override, 1.1}));
    CHECK_FALSE(playback.set_layer(catalog, 3, {ModelLayerMode::Override, 1, {3}}));
    const auto snapshot = playback.save_snapshot();
    const auto restored = ModelPlayback::restore(snapshot);
    REQUIRE(restored);
    CHECK(restored.value() == playback);
    CHECK(restored.value().sample_clips(model, evaluator) == pose);
    REQUIRE(playback.play(catalog, {.clip = 3, .layer = 3}, true));
    const auto replaced = playback.sample_clips(model, evaluator);
    REQUIRE(replaced);
    CHECK((*replaced)[1].position == Vec3{17, 0, 0});
    CHECK_FALSE((*replaced)[1].rotation);
    auto corrupt = snapshot;
    corrupt.entries[1].request.layer = 5;
    CHECK_FALSE(ModelPlayback::restore(corrupt));
}

TEST_CASE("Model morph layers compose sparse weights without an Ozz evaluator", "[model-ozz]")
{
    const ModelMorphChannel a{0, 0}, b{1, 0};
    ModelPlaybackCatalog catalog{{{1, {}, {a, b}}, {1, {}, {a}}}, {}, {true, true}};
    catalog.morph_channels = {a, b};
    catalog.morph_keys = {{"smile", {a, b}}};
    PreparedModel model;
    model.nodes.resize(2);
    model.nodes[0].mesh = 0;
    model.nodes[1].mesh = 0;
    const std::vector<std::vector<ModelMorphTrack>> tracks{
        {{0, 0, ModelMorphInterpolation::Linear, {{0, 0}, {1, 1}}},
         {1, 0, ModelMorphInterpolation::Step, {{0, .75f}}}},
        {{0, 0, ModelMorphInterpolation::Step, {{0, 1.5f}}}}};
    const ModelMorphPose defaults{{a, .5f}, {b, 0}};
    ModelPlayback playback;
    REQUIRE(playback.play(catalog, {.clip = 0}));
    REQUIRE(playback.play(
        catalog, {.clip = 1,
                  .layer = 2,
                  .layer_settings = ModelLayerSettings{ModelLayerMode::Additive, .5, {0}}}));
    REQUIRE(playback.advance(.5, 0));
    const auto pose = playback.sample_morphs(model, tracks, defaults);
    REQUIRE(pose);
    CHECK(pose->at(a) == 1.0f);
    CHECK(pose->at(b) == .75f);
    // A node mask must not admit a sibling merely because both share a mesh.
    REQUIRE(playback.set_layer(catalog, 0, {ModelLayerMode::Override, 1, {0}}));
    const auto masked = playback.sample_morphs(model, tracks, defaults);
    REQUIRE(masked);
    CHECK_FALSE(masked->contains(b));
    REQUIRE(playback.set_layer(catalog, 0, {}));
    REQUIRE(playback.sample_clips(model, {}));
    CHECK_FALSE(playback.play(catalog, {.clip = 1}));
    REQUIRE(playback.set_morph_weight(catalog, "smile", .25));
    const auto overridden = playback.compose_morph_overrides(catalog, *pose);
    REQUIRE(overridden);
    CHECK(overridden->at(a) == .25f);
    CHECK(overridden->at(b) == .25f);
    REQUIRE(playback.set_node_visibility(catalog, 0, false));
    CHECK_FALSE(playback.set_morph_weight(catalog, "missing", .5));
    CHECK_FALSE(playback.set_morph_weight(catalog, "smile", 5));
    const auto restored = ModelPlayback::restore(playback.save_snapshot());
    REQUIRE(restored);
    CHECK(restored.value() == playback);
    CHECK(restored.value().validate(catalog));
    CHECK(restored.value().sample_morphs(model, tracks, defaults) == pose);
}

TEST_CASE("Model crossfades are visual, sparse, bounded and interruptible", "[model-ozz]")
{
    using namespace noveltea;
    using Catch::Approx;
    const ModelChannel t{0, ModelProperty::Translation};
    const ModelChannel r{0, ModelProperty::Rotation};
    const ModelMorphChannel m{0, 0};
    ModelPlaybackCatalog catalog{{{2, {t, r}, {m}}, {2, {t}, {m}}, {2, {t}, {m}}}, {}, {true}};
    catalog.morph_channels = {m};
    PreparedModel model;
    model.nodes.resize(1);
    model.nodes[0].rest_trs = Transform{};
    model.nodes[0].mesh = 0;
    model.clips = {{std::byte{0}}, {std::byte{1}}, {std::byte{2}}};
    const auto rotation = euler_yxz_degrees({0, 90, 0});
    const ModelClipEvaluator evaluator = [&](auto bytes, auto count, float time) {
        ModelClipPose pose(count);
        const auto clip = std::to_integer<int>(bytes.front());
        pose[0].position = Vec3{10.f * clip + time, 0, 0};
        if (!clip)
            pose[0].rotation = rotation;
        return pose;
    };
    const std::vector<std::vector<ModelMorphTrack>> tracks{
        {{0, 0, ModelMorphInterpolation::Step, {{0, 0}}}},
        {{0, 0, ModelMorphInterpolation::Step, {{0, 1}}}},
        {{0, 0, ModelMorphInterpolation::Step, {{0, 2}}}}};
    const ModelMorphPose defaults{{m, 0}};
    const ModelPlaybackSampleSource source{model, evaluator, tracks, defaults};
    for (const auto layer : {std::uint8_t{0}, std::uint8_t{3}}) {
        ModelPlayback playback;
        REQUIRE(playback.play(catalog, {.clip = 0, .layer = layer}));
        REQUIRE(playback.advance(.25, 0));
        REQUIRE(playback.play(catalog, {.clip = 1, .layer = layer}, true, 1000));
        REQUIRE(playback.crossfades().size() == 1);
        REQUIRE(playback.advance(.5, 0));
        const auto visual = playback.sample_clips(model, evaluator, true);
        const auto settled = playback.sample_clips(model, evaluator);
        const auto morph = playback.sample_morphs(model, tracks, defaults, true);
        REQUIRE(visual);
        REQUIRE(settled);
        REQUIRE(morph);
        CHECK((*visual)[0].position->x == Approx(5.625f));
        CHECK((*settled)[0].position->x == Approx(10.5f));
        CHECK((*visual)[0].rotation->y == Approx(slerp(rotation, {}, .5f).y));
        CHECK_FALSE((*settled)[0].rotation);
        CHECK(morph->at(m) == Approx(.5f));
        const auto before = playback.save_snapshot();
        CHECK_FALSE(playback.play(catalog, {.clip = 2, .layer = layer}, true, 1000));
        CHECK(playback.save_snapshot() == before);
        REQUIRE(playback.play(catalog, {.clip = 2, .layer = layer}, true, 1000, &source));
        REQUIRE(playback.crossfades().size() == 1);
        CHECK(playback.crossfades().begin()->second.outgoing.empty());
        CHECK(playback.sample_clips(model, evaluator, true) == visual);
        CHECK(playback.sample_morphs(model, tracks, defaults, true) == morph);
        REQUIRE(playback.advance(.5, 0));
        const auto halfway = playback.sample_clips(model, evaluator, true);
        REQUIRE(halfway);
        CHECK((*halfway)[0].position->x == Approx((5.625f + 20.5f) / 2));
        const auto halfway_morph = playback.sample_morphs(model, tracks, defaults, true);
        REQUIRE(halfway_morph);
        CHECK(halfway_morph->at(m) == Approx(1.25f));
        auto restored = ModelPlayback::restore(playback.save_snapshot());
        REQUIRE(restored);
        CHECK(restored.value().crossfades().empty());
        CHECK(restored.value().sample_clips(model, evaluator, true) ==
              playback.sample_clips(model, evaluator));
        auto skipped = playback;
        CHECK(skipped.skip());
        CHECK(skipped.crossfades().empty());
        REQUIRE(playback.advance(.5, 0));
        CHECK(playback.crossfades().empty());
        CHECK(playback.sample_clips(model, evaluator, true) ==
              playback.sample_clips(model, evaluator));
    }
    ModelPlayback removal;
    const auto entry = removal.play(catalog, {.clip = 1, .layer = 3});
    REQUIRE(entry);
    REQUIRE(removal.fade_out(entry.value(), 1000));
    CHECK(removal.save_snapshot().entries.empty());
    REQUIRE(removal.advance(.5, 0));
    const auto fading_pose = removal.sample_clips(model, evaluator, true);
    const auto fading_morph = removal.sample_morphs(model, tracks, defaults, true);
    REQUIRE(fading_pose);
    REQUIRE(fading_morph);
    CHECK((*fading_pose)[0].position->x == Approx(5.25f));
    CHECK(fading_morph->at(m) == Approx(.5f));
    CHECK_FALSE((*removal.sample_clips(model, evaluator))[0].position);
    auto stopped = removal;
    CHECK(stopped.stop(entry.value()));
    CHECK(stopped.crossfades().empty());
    CHECK_FALSE(stopped.stop(entry.value()));
    auto cleared = removal;
    CHECK(cleared.clear_clips());
    CHECK(cleared.crossfades().empty());
    CHECK_FALSE(cleared.clear_clips());
    REQUIRE(removal.advance(.5, 0));
    CHECK(removal.crossfades().empty());
    CHECK(removal.sample_clips(model, evaluator, true) == removal.sample_clips(model, evaluator));
}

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
        {model_limits::asset_nodes, ModelProperty::Translation}};
    CHECK_FALSE(ModelPlayback::restore(corrupt));
    corrupt = saved;
    corrupt.entries.front().elapsed = 4;
    CHECK_FALSE(ModelPlayback::restore(corrupt));
    auto excluded = catalog;
    excluded.excluded.insert(0);
    CHECK_FALSE(restored.value().validate(excluded));
}

TEST_CASE("Model playback saves asset-global node indices beyond one scene", "[model-ozz]")
{
    constexpr std::uint32_t node = 600;
    ModelPlaybackCatalog catalog{{{2, {{node, ModelProperty::Translation}}}}, {}, {}};
    catalog.writable.resize(601);
    catalog.writable[node] = true;
    ModelPlayback playback;
    REQUIRE(playback.play(catalog, {0}));
    TransformOverride desired;
    desired.scale = noveltea::Vec3{2, 3, 4};
    REQUIRE(playback.override_node(catalog, node, desired, false));
    REQUIRE(playback.advance(1, 0));
    auto restored = ModelPlayback::restore(playback.save_snapshot());
    REQUIRE(restored);
    REQUIRE(restored.value().validate(catalog));
    CHECK(restored.value() == playback);
    catalog.writable[node] = false;
    CHECK_FALSE(restored.value().validate(catalog));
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
