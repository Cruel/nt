#include <noveltea/core/compiled_project.hpp>
#include <noveltea/core/character_automatic_motion.hpp>
#include <noveltea/core/feature_contract_graph.hpp>
#include <noveltea/core/presentation_contracts.hpp>
#include <noveltea/core/save_state.hpp>
#include <noveltea/core/session_state.hpp>
#include <noveltea/core/spatial_stage.hpp>

#include <algorithm>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <type_traits>
#include <utility>

using namespace noveltea::core;
namespace compiled = noveltea::core::compiled;
using Catch::Approx;

TEST_CASE("VRM features follow reachable Model and material resources", "[model][vrm]")
{
    const auto avatar = AssetId::create("avatar").value();
    const auto library = AssetId::create("animation").value();
    const auto toon = MaterialId::create("toon").value();
    std::vector<compiled::AssetResource> assets{
        {avatar, compiled::AssetKind::Model, "avatar.ntpm"},
        {library, compiled::AssetKind::Model, "animation.ntpm"}};
    assets[0].model_vrm = compiled::ModelVrmCapabilities{false, false};
    assets[1].model_vrm = compiled::ModelVrmCapabilities{true, false};
    std::vector<compiled::MaterialInterfaceResource> materials{
        {toon, compiled::MaterialRole::Engine3D, {}}};
    materials[0].requires_model_vrm = true;
    const CompositionAssetKinds kinds{{avatar, compiled::AssetKind::Model},
                                      {library, compiled::AssetKind::Model}};
    const auto compile = [&] {
        return FeatureContractGraph::compile(
            {}, compiled_feature_resources(assets, {}, {}, materials), {}, {}, &kinds, {}, {}, {},
            {}, {}, nullptr, compiled_model_ozz_resources(assets), {},
            compiled_model_vrm_resources(assets, materials));
    };
    const auto graph = compile();
    REQUIRE(graph);
    CHECK_FALSE(graph.value().validation().required_features.contains("model-3d-vrm"));
    const std::set<std::string> vrm{"model-3d", "model-3d-vrm", "spatial-3d"};
    for (const FeatureDependency root :
         {FeatureDependency{avatar}, FeatureDependency{library}, FeatureDependency{toon}}) {
        const auto closure = graph.value().projected_package_inclusion(std::span(&root, 1));
        REQUIRE(closure);
        CHECK(closure.value().required_features == vrm);
    }
    assets[1].model_vrm->has_bone_tracks = true;
    const auto animated = compile();
    REQUIRE(animated);
    const std::array<FeatureDependency, 1> root{library};
    const auto closure = animated.value().projected_package_inclusion(root);
    REQUIRE(closure);
    CHECK(closure.value().required_features ==
          std::set<std::string>{"model-3d", "model-3d-ozz", "model-3d-vrm", "spatial-3d"});
}

TEST_CASE("Character blink contract preserves legacy interval and enforces random timing",
          "[character]")
{
    const auto clip = CharacterAnimationClipId::create("blink").value();
    compiled::CharacterAutomaticBlink blink{clip, "face", 3000};
    CHECK(valid_character_blink_timing(blink.timing()));
    blink.mode = CharacterBlinkMode::RandomRange;
    CHECK_FALSE(valid_character_blink_timing(blink.timing()));
    blink.interval_ms = 0;
    blink.min_interval_ms = 100;
    blink.max_interval_ms = 60000;
    blink.double_blink_chance = 1;
    CHECK(valid_character_blink_timing(blink.timing()));
    blink.min_interval_ms = 60001;
    CHECK_FALSE(valid_character_blink_timing(blink.timing()));
}

TEST_CASE("Model slot applications enforce Engine3D channel and parameter compatibility",
          "[model][material]")
{
    const auto material = MaterialId::create("toon").value();
    const auto image = AssetId::create("paint").value();
    Model model{AssetId::create("prop").value(), {0, std::nullopt, false, {}}, {}, {}};
    model.material_overrides[1].application = compiled::MaterialApplication{material, {}, {}};
    model.textures.emplace(ModelTextureKey{1, ModelTextureChannel::BaseColor}, image);
    compiled::MaterialInterfaceResource interface{
        material,
        compiled::MaterialRole::Engine3D,
        {{"u_factor", compiled::MaterialParameterType::Float, std::nullopt}},
        {},
        std::vector{ModelTextureChannel::BaseColor, ModelTextureChannel::Emissive}};
    REQUIRE(validate_model_slot_application(model, 1, &interface));
    model.textures.emplace(ModelTextureKey{0, ModelTextureChannel::Normal}, image);
    REQUIRE(validate_model_slot_application(model, 1, &interface));
    model.textures.emplace(ModelTextureKey{1, ModelTextureChannel::Normal}, image);
    CHECK_FALSE(validate_model_slot_application(model, 1, &interface));
    model.textures.erase(ModelTextureKey{1, ModelTextureChannel::Normal});
    auto& parameters = model.material_overrides.at(1).application->parameters;
    parameters.push_back({"u_factor", compiled::MaterialParameterType::Float,
                          compiled::MaterialApplicationLiteralSource{2.0}});
    REQUIRE(validate_model_slot_application(model, 1, &interface));
    parameters.push_back(parameters.front());
    CHECK_FALSE(validate_model_slot_application(model, 1, &interface));
    parameters.pop_back();
    interface.role = compiled::MaterialRole::Engine2D;
    CHECK_FALSE(validate_model_slot_application(model, 1, &interface));
}

TEST_CASE("Light patches preserve kind, validate combined bounds and filter shadows", "[lighting]")
{
    const Light spot{.kind = LightKind::Spot, .cast_shadows = true};
    LightOverride desired{.enabled = false, .intensity = 2.f};
    merge_light_override(desired, LightOverride{.range = 12.f});
    const auto effective = apply_light_override(spot, desired);
    REQUIRE(effective);
    CHECK(effective->kind == LightKind::Spot);
    CHECK(effective->cast_shadows);
    CHECK_FALSE(effective->enabled);
    CHECK(effective->intensity == 2.f);
    CHECK(effective->range == 12.f);
    CHECK_FALSE(apply_light_override(spot, {.range = .1f}));
    CHECK_FALSE(apply_light_override(spot, {.outer_cone_angle_deg = 0.f}));
    CHECK_FALSE(apply_light_override(spot, {.ground_color = noveltea::Color{}}));
    const auto point = Light{.kind = LightKind::Point};
    CHECK_FALSE(apply_light_override(point, {.inner_cone_angle_deg = 10.f}));
    CHECK(light_range_attenuation(5, 10) == Approx(.03515625f));
    CHECK(light_spot_attenuation(1, 20, 20) == 1.f);
    CHECK(light_spot_attenuation(0, 20, 20) == 0.f);
    CHECK(parse_light_color("#abc") == noveltea::Color::from_rgba8(170, 187, 204));
    CHECK_FALSE(parse_light_color("#ab-"));
    const Mesh mesh{MeshPrimitive::Box};
    CHECK(mesh_shadow_participation(mesh, false, false) == WorldShadowParticipation{true, true});
    CHECK(mesh_shadow_participation(mesh, true, false) == WorldShadowParticipation{false, true});
    CHECK(mesh_shadow_participation(mesh, false, true) == WorldShadowParticipation{true, false});
}

namespace {
template<class Id> Id id(std::string value)
{
    auto result = Id::create(std::move(value));
    return std::move(result).value();
}

template<class T>
concept ExposesItemDefinitions = requires(const T& value) { value.item_definitions(); };

template<class T>
concept ExposesItemStacks = requires(const T& value) { value.item_stacks(); };

TextContent text(std::string value)
{
    return TextContent{InlineText{std::move(value)}, TextMarkup::Plain};
}

compiled::RoomDefinition room(RoomId room_id, std::vector<TraitId> traits = {},
                              std::vector<PropertyAssignment> assignments = {})
{
    return compiled::RoomDefinition{
        .identity = {std::move(room_id), std::move(traits), std::move(assignments)},
        .display_name = "Room",
        .description = text("Room description"),
        .background = {std::nullopt, std::nullopt, compiled::BackgroundFit::Cover, std::nullopt},
        .lifecycle = {Always{}, Always{}},
        .overlays = {},
        .placements = {},
        .exits = {},
    };
}

compiled::CompiledProjectInput project_input()
{
    auto property = make_property_definition(PropertyDefinitionInput{
        .id = id<PropertyId>("ambient-light"),
        .value_type = NumberPropertyType{},
        .nullable = false,
        .default_value = RuntimeValue{1.0},
        .scope = PropertyScope::Identity,
        .allowed_owners = {PropertyOwnerKind::Room},
        .label = "Ambient light",
        .description = "Room lighting intensity.",
    });
    const auto base_id = id<RoomId>("area");
    const auto child_id = id<RoomId>("atrium");
    const auto trait_id = id<TraitId>("dimly-lit");
    std::vector<compiled::RoomDefinition> rooms;
    rooms.push_back(room(base_id));
    rooms.push_back(room(child_id, {trait_id}));

    std::vector<PropertyDefinition> properties;
    properties.push_back(std::move(property).value());
    std::vector<compiled::TraitDefinition> traits;
    traits.push_back(compiled::TraitDefinition{
        trait_id,
        "Dimly lit",
        "Provides a dim ambient-light value.",
        {PropertyOwnerKind::Room},
        {{id<PropertyId>("ambient-light"),
          NumberPropertyType{},
          false,
          {},
          RuntimeValue{0.5},
          "Ambient light",
          "Room lighting intensity."}},
    });
    compiled::CompiledProjectInput input(
        {id<ProjectId>("sample-project"), "Sample", "1.0", "Author", "Description"},
        {{compiled::ReferenceResolution{1920, 1080}, "#000000",
          compiled::WorldRasterPolicy::Capped},
         {{true, 1.0, 2.0}, {true, 1.0, 2.0}},
         {},
         {true, true, "Start", "", std::nullopt}},
        child_id, id<ScriptId>("bootstrap"), "sc2:00000000000000000000000000000000",
        {"en", "en", {{"en", std::nullopt, true}}, {{"en", {}}}});
    input.properties = std::move(properties);
    input.traits = std::move(traits);
    input.scripts = {{id<ScriptId>("bootstrap"), compiled::InlineLuaSource{"return {}"}}};
    input.rooms = std::move(rooms);
    return input;
}
} // namespace

TEST_CASE("Model Character profiles validate prepared selectors and declare Model dependencies",
          "[character][model]")
{
    auto input = project_input();
    const auto asset_id = id<AssetId>("hero-model");
    const auto profile_id = id<CharacterPresentationProfileId>("world");
    const auto pose_id = id<CharacterPoseId>("idle");
    const auto expression_id = id<CharacterExpressionId>("neutral");
    const auto character_id = id<CharacterId>("hero");
    Model model{asset_id, {0, std::nullopt, false, {}}, {}, {}};
    model.playback_catalog =
        ModelPlaybackCatalog{{{1.0, {}, {{0, 0}}}, {1.0, {}, {{1, 0}}}},
                             {},
                             {true, true},
                             std::vector<std::optional<std::uint32_t>>{std::nullopt, std::nullopt},
                             {},
                             {{0, 0}, {1, 0}},
                             {{"smile", {{0, 0}, {1, 0}}}, {"excluded", {{1, 0}}}}};
    model.ozz_clip_count = 2;
    model.structure_hash = std::string(64, 'a');
    model.clip_keys.emplace("Idle", 0);
    model.clip_keys.emplace("ExcludedClip", 1);
    model.node_keys.emplace("Root", 0);
    model.node_keys.emplace("Other", 1);
    model.active_node_count = 2;
    auto spawn = std::make_shared<ModelSpawnCatalog>(ModelSpawnCatalog{
        0,
        {{"Scene", model, {0, 1}, {{0, {}}, {1, {}}}, {}, {{"Root", 0}, {"Other", 1}}}},
        "sha256:" + std::string(64, 'b')});
    spawn->scenes.front().node_meshes.emplace(0, 0);
    spawn->scenes.front().node_meshes.emplace(1, 1);
    const auto selected = select_spawn_model(*spawn, "Scene", std::vector<std::string>{"Root"}, {});
    REQUIRE(selected);
    REQUIRE(selected.value().playback_catalog);
    const auto& selected_catalog = *selected.value().playback_catalog;
    CHECK(selected_catalog.morph_keys.contains("smile"));
    CHECK(selected_catalog.morph_keys.find("smile")->second == std::set<ModelMorphChannel>{{0, 0}});
    CHECK_FALSE(selected_catalog.morph_keys.contains("excluded"));
    input.assets.push_back({asset_id,
                            compiled::AssetKind::Model,
                            "assets/.prepared-models/hero-model/model.ntpm",
                            {},
                            std::nullopt,
                            std::nullopt,
                            std::nullopt,
                            {},
                            std::nullopt,
                            spawn});
    compiled::CharacterModelProfile profile{asset_id};
    profile.scene = "Scene";
    profile.roots = std::vector<std::string>{"Root"};
    profile.layer_masks.emplace("face", std::vector<std::string>{"Root"});
    compiled::CharacterModelPose pose{};
    pose.clip = "Idle";
    pose.morph_weights.emplace("smile", 0.5);
    input.characters.push_back(compiled::CharacterDefinition{
        {character_id, {}, {}},
        "Hero",
        {},
        {"Hero", std::nullopt, "", std::nullopt},
        {profile_id, expression_id, std::nullopt, std::nullopt},
        {{profile_id, {}, pose_id, {{pose_id, {}, pose}}, {}, {}, profile}},
        {{expression_id, {}}},
        {},
        {},
        {},
        {},
        {compiled::UnplacedLocation{}, true, true}});
    const auto valid = CompiledProject::create(input);
    if (!valid)
        for (const auto& error : valid.error())
            WARN(error.code << ": " << error.message);
    REQUIRE(valid);
    REQUIRE(valid.value().feature_contract());
    CHECK(valid.value().feature_contract()->required_features().contains("model-3d"));
    CHECK(valid.value().feature_contract()->package_inclusion().resources.contains(asset_id));
    SECTION("Character cast saves only authoritative humanoid intents")
    {
        auto& profile = *input.characters.front().profiles.front().model;
        profile.gaze_binding = compiled::CharacterModelGazeBinding{"Root", {}, {}};
        profile.gaze = ModelGazeIntent{ModelGazeActiveCamera{}, 100};
        const auto unmounted = CompiledProject::create(input);
        REQUIRE(unmounted);
        CHECK(unmounted.value().required_features().contains("model-3d-vrm"));
        CHECK(unmounted.value().required_features().contains("model-3d-ozz"));
        const auto stage_id = id<StageId>("world");
        const auto anchor = id<StageNodeId>("anchor");
        const auto slot = id<StageMountSlotId>("main");
        const auto room = id<RoomId>("atrium");
        auto spatial = std::make_shared<SpatialDefinitions>();
        Stage stage{stage_id, StageSpace::World3D, {{.id = anchor}}, {}};
        stage.cast.push_back({id<StageCastEntryId>("hero-slot"), {anchor}, character_id, {}});
        const auto address = stage_cast_model_address(stage_id, stage.cast.front());
        spatial->stages.emplace(stage_id, stage);
        spatial->room_mounts.emplace(room, std::vector<RoomStageMount>{{slot, stage_id}});
        input.spatial = spatial;
        const auto project = CompiledProject::create(input);
        REQUIRE(project);
        REQUIRE(find_stage_cast_model_target(*spatial, stage_id, {{}, {anchor}}));
        const auto selected =
            select_stage_cast_model(project.value(), input.characters.front(), stage.cast.front());
        REQUIRE(selected);
        REQUIRE(selected->gaze_binding);
        CHECK(selected->gaze_binding->head == 0);
        const compiled::ModelPlaybackCommand gaze{
            .target = {slot, address},
            .action = compiled::ModelPlaybackAction::SetGaze,
            .gaze = ModelGazeIntent{ModelWorldPointTarget{{1, 2, 3}}, 200, 0.f, 0.f, 0.f,
                                    ModelGazeEyeOffset{10.f, -4.f}}};
        const auto intents = apply_model_playback_command(*selected, nullptr, gaze);
        REQUIRE(intents);
        CHECK(character_model_intent_only(intents.value()));
        CHECK(intents.value().entries().empty());
        auto invalid = gaze;
        invalid.action = compiled::ModelPlaybackAction::Play;
        invalid.gaze.reset();
        invalid.clip = std::uint32_t{0};
        CHECK_FALSE(apply_model_playback_command(*selected, &intents.value(), invalid));
        auto state = SessionState::create(project.value());
        REQUIRE(state);
        REQUIRE(state.value().commit_room_entry(project.value(), room));
        const auto owner = state.value().current_room_presentation_owner();
        REQUIRE(owner);
        const StageNodeKey key{{*owner, slot}, address};
        REQUIRE(state.value().set_model_playback(project.value(), key, intents.value()));
        auto snapshot = make_save_state(project.value(), state.value());
        REQUIRE(snapshot);
        REQUIRE(snapshot.value().model_playback.size() == 1);
        CHECK(snapshot.value().model_playback.begin()->second.entries.empty());
        const auto restored =
            ModelPlayback::restore(snapshot.value().model_playback.begin()->second);
        REQUIRE(restored);
        CHECK(restored.value().gaze() == intents.value().gaze());
        CHECK_FALSE(restored.value().gaze_smooth_ms());
        CHECK(state.value().model_playback_state().at(key).gaze_smooth_ms() == 200);
        return;
    }
    SECTION("Unknown morph selectors are rejected")
    {
        input.characters.front().profiles.front().poses.front().model->morph_weights.emplace(
            "missing", 1);
    }
    SECTION("Unknown clip selectors are rejected")
    {
        input.characters.front().profiles.front().poses.front().model->clip = "Missing";
    }
    SECTION("Morph selectors outside selected roots are rejected")
    {
        input.characters.front().profiles.front().poses.front().model->morph_weights.emplace(
            "excluded", 1);
    }
    SECTION("Clip targeting an excluded mesh is rejected")
    {
        input.characters.front().profiles.front().poses.front().model->clip = "ExcludedClip";
    }
    SECTION("Unknown layer-mask nodes are rejected")
    {
        input.characters.front().profiles.front().model->layer_masks["face"] = {"Missing"};
    }
    SECTION("Unknown scene is rejected")
    {
        input.characters.front().profiles.front().model->scene = "Missing";
    }
    SECTION("Canvas Stage cast is rejected")
    {
        const auto stage_id = id<StageId>("canvas");
        const auto node = id<StageNodeId>("anchor");
        auto spatial = std::make_shared<SpatialDefinitions>();
        Stage stage{stage_id, StageSpace::Canvas2D, {{.id = node}}, {}};
        stage.cast.push_back({id<StageCastEntryId>("hero-slot"), {node}, character_id, {}});
        spatial->stages.emplace(stage_id, std::move(stage));
        input.spatial = spatial;
        const auto rejected = CompiledProject::create(input);
        REQUIRE_FALSE(rejected);
        CHECK(std::ranges::any_of(rejected.error(), [](const auto& diagnostic) {
            return diagnostic.code == "character.model.canvas";
        }));
    }
    CHECK_FALSE(CompiledProject::create(input));
}

TEST_CASE("Raw Model durable snapshot preserves external clip identity and spatial intents",
          "[model][save-contract]")
{
    auto input = project_input();
    const auto asset = id<AssetId>("prop");
    const auto external = id<AssetId>("motion");
    const auto world = id<StageId>("world");
    const auto prop = id<StageNodeId>("prop");
    const auto slot = id<StageMountSlotId>("main");
    const auto room = id<RoomId>("atrium");
    const auto anchor = id<RoomAnchorId>("target");
    input.assets.push_back({.id = asset,
                            .kind = compiled::AssetKind::Model,
                            .path = "assets/.prepared-models/prop/model.ntpm"});
    input.assets.push_back({.id = external,
                            .kind = compiled::AssetKind::Model,
                            .path = "assets/.prepared-models/motion/model.ntpm"});
    Model model{asset, {.scene = 0}, {}, {}};
    model.structure_hash = std::string(64, 'a');
    model.playback_catalog =
        ModelPlaybackCatalog{{{1, {{2, ModelProperty::Scale}}}},
                             {},
                             {true, true, true},
                             std::vector<std::optional<std::uint32_t>>{std::nullopt, 0, 1}};
    model.playback_catalog->vrm_expression_keys = std::set<std::string>{"happy"};
    model.ozz_clip_count = 1;
    model.playback_catalog->external_clips[external] = {{2, {{0, ModelProperty::Rotation}}}};
    model.initial_clips = {ModelClipRequest{.clip = 0, .clip_asset = external}};
    auto spatial = std::make_shared<SpatialDefinitions>();
    spatial->stages.emplace(
        world, Stage{world, StageSpace::World3D, {{.id = prop, .attachments = {model}}}, {}});
    spatial->room_mounts.emplace(room, std::vector<RoomStageMount>{{slot, world}});
    input.spatial = spatial;
    auto project = CompiledProject::create(input);
    REQUIRE(project);
    auto state = SessionState::create(project.value());
    REQUIRE(state);
    REQUIRE(state.value().commit_room_entry(project.value(), room));
    const auto owner = state.value().current_room_presentation_owner();
    REQUIRE(owner);
    const StageNodeKey key{{*owner, slot}, {{}, {prop}}};
    const auto catalog = model.effective_playback_catalog();
    ModelPlayback playback;
    const auto played = playback.play(catalog, model.initial_clips.front());
    REQUIRE(played);
    CHECK_FALSE(playback.find_clip(0));
    CHECK(playback.find_clip(0, 0, external) == *played.value_if());
    REQUIRE(playback.set_expression_weight("happy", .5));
    REQUIRE(playback.set_gaze(
        ModelGazeIntent{ModelAnchorTarget{anchor, noveltea::Vec3{0, 1, 0}}, 100}));
    REQUIRE(playback.set_gaze(ModelGazeIntent{ModelGazePointer{}, 150}));
    REQUIRE(
        playback.set_ik({{ModelIkChain{ModelIkNodes{0, 1, 2},
                                       ModelStageNodeTarget{{{}, {prop}}, noveltea::Vec3{0, 0, 1}}},
                          200}}));
    const auto expected = playback.save_snapshot();
    REQUIRE(state.value().set_model_playback(project.value(), key, playback));
    const auto snapshot = make_save_state(project.value(), state.value());
    REQUIRE(snapshot);
    REQUIRE(snapshot.value().model_playback.size() == 1);
    CHECK(snapshot.value().model_playback.begin()->second == expected);
    const auto restored = ModelPlayback::restore(snapshot.value().model_playback.begin()->second);
    REQUIRE(restored);
    CHECK_FALSE(restored.value().pointer_gaze());
    CHECK_FALSE(restored.value().gaze_smooth_ms());
    CHECK_FALSE(restored.value().ik()[0].smooth_ms);
    CHECK(restored.value().validate(catalog));
    auto& compiled_model = std::get<Model>(spatial->stages.at(world).nodes[0].attachments[0]);
    compiled_model.initial_clips.clear();
    const auto unused_external = CompiledProject::create(input);
    REQUIRE(unused_external);
    CHECK_FALSE(unused_external.value().required_features().contains("model-3d-vrm"));
    compiled_model.playback_catalog->external_clip_dependencies.insert(external);
    const auto declared_external = CompiledProject::create(input);
    REQUIRE(declared_external);
    CHECK(declared_external.value().required_features().contains("model-3d-vrm"));
    CHECK(declared_external.value().required_features().contains("model-3d-ozz"));
    const auto* graph = declared_external.value().feature_contract();
    REQUIRE(graph);
    CHECK(graph->package_inclusion().resources.contains(external));
    StageOccurrences mounted;
    REQUIRE(mounted.recompose(*spatial, {{key.mount, world}}));
    auto cold = graph->mounted_readiness(mounted.snapshot());
    REQUIRE(cold);
    CHECK_FALSE(cold.value().resources.contains(external));
    REQUIRE(mounted.bind_model_playback({{key, playback}}));
    auto playing = graph->mounted_readiness(mounted.snapshot());
    REQUIRE(playing);
    CHECK(playing.value().resources.contains(external));
    REQUIRE(mounted.bind_model_playback({}));
    auto stopped = graph->mounted_readiness(mounted.snapshot());
    REQUIRE(stopped);
    CHECK_FALSE(stopped.value().resources.contains(external));
    compiled_model.playback_catalog->external_clip_dependencies.clear();
    auto& definitions = compiled_model.playback_catalog->external_clips.at(external);
    const auto original_definition = definitions.front();
    definitions.front().duration = -1;
    CHECK_FALSE(CompiledProject::create(input));
    definitions.clear();
    CHECK_FALSE(CompiledProject::create(input));
    definitions.push_back(original_definition);
    input.assets.back().kind = compiled::AssetKind::Data;
    CHECK_FALSE(CompiledProject::create(std::move(input)));
}

TEST_CASE("compiled wire identity families remain strongly separated")
{
    STATIC_REQUIRE(!std::is_same_v<InteractableDefinitionId, InteractableInstanceId>);
    STATIC_REQUIRE(!std::is_convertible_v<InteractableDefinitionId, InteractableInstanceId>);
    STATIC_REQUIRE(!std::is_convertible_v<InteractableInstanceId, InteractableDefinitionId>);
    STATIC_REQUIRE(!std::is_convertible_v<MaterialId, AssetId>);
    STATIC_REQUIRE(!std::is_convertible_v<CharacterPoseId, CharacterExpressionId>);
    STATIC_REQUIRE(!std::is_convertible_v<RoomOverlayId, RoomPlacementId>);
    STATIC_REQUIRE(!std::is_convertible_v<SceneBranchId, SceneChoiceOptionId>);
    STATIC_REQUIRE(!std::is_convertible_v<InteractionRuleId, InteractionInstructionId>);
    STATIC_REQUIRE(!std::is_convertible_v<VerbSlotId, InteractionRuleId>);
    STATIC_REQUIRE(!std::is_convertible_v<MapLocationId, MapConnectionId>);
}

TEST_CASE("Continuous Stage identity follows the Stage across Room mount aliases", "[spatial]")
{
    auto input = project_input();
    const auto area = id<RoomId>("area");
    const auto atrium = id<RoomId>("atrium");
    const auto absent = id<RoomId>("empty");
    const auto continuous = id<StageId>("shared");
    const auto local = id<StageId>("local");
    const auto a = id<StageMountSlotId>("a");
    const auto b = id<StageMountSlotId>("b");
    const auto local_slot = id<StageMountSlotId>("local");
    const auto leaf = id<StageNodeId>("leaf");
    const StageNodeAddress address{{}, {leaf}};
    auto spatial = std::make_shared<SpatialDefinitions>();
    spatial->stages.emplace(
        continuous,
        Stage{
            continuous, StageSpace::Canvas2D, {{.id = leaf}}, {}, {}, StageContinuity::Continuous});
    spatial->stages.emplace(local, Stage{local, StageSpace::Canvas2D, {{.id = leaf}}, {}});
    spatial->room_mounts.emplace(area,
                                 std::vector<RoomStageMount>{{a, continuous}, {local_slot, local}});
    spatial->room_mounts.emplace(atrium,
                                 std::vector<RoomStageMount>{{local_slot, local}, {b, continuous}});
    spatial->room_mounts.emplace(absent, std::vector<RoomStageMount>{});
    input.rooms.push_back(room(absent));
    input.spatial = spatial;
    auto project = CompiledProject::create(std::move(input));
    REQUIRE(project);
    auto state = SessionState::create(project.value());
    REQUIRE(state);
    REQUIRE(state.value().commit_room_entry(project.value(), area));
    const auto first = state.value().current_room_presentation_owner();
    REQUIRE(first);
    const StageNodeKey shared_key{continuous_stage_mount_key(continuous), address};
    const StageNodeKey first_local{{*first, local_slot}, address};
    CHECK(normalize_room_stage_mount(*spatial, *first, a) == shared_key.mount);
    CHECK(normalize_room_stage_mount(*spatial, *first, local_slot) == first_local.mount);
    const TransformOverride transform{.position = noveltea::Vec3{10, 0, 0}};
    REQUIRE(state.value().set_stage_node_transform(project.value(), shared_key, transform));
    REQUIRE(state.value().set_stage_node_transform(project.value(), first_local, transform));
    REQUIRE_FALSE(state.value().set_stage_node_transform(
        project.value(), {{shared_key.mount.owner, a}, address}, transform));
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(*spatial,
                                  {{shared_key.mount, continuous}, {first_local.mount, local}}));
    const auto original = occurrences.resolve(shared_key)->occurrence;
    const auto original_local = occurrences.resolve(first_local)->occurrence;

    REQUIRE(state.value().commit_room_entry(project.value(), atrium));
    const auto second = state.value().current_room_presentation_owner();
    REQUIRE(second);
    const StageNodeKey second_local{{*second, local_slot}, address};
    CHECK(normalize_room_stage_mount(*spatial, *second, b) == shared_key.mount);
    CHECK(state.value().stage_desired_state().contains(shared_key));
    CHECK_FALSE(state.value().stage_desired_state().contains(first_local));
    REQUIRE(occurrences.recompose(*spatial,
                                  {{second_local.mount, local}, {shared_key.mount, continuous}}));
    CHECK(occurrences.resolve(shared_key)->occurrence == original);
    CHECK(occurrences.resolve(second_local)->occurrence != original_local);

    REQUIRE(state.value().commit_room_entry(project.value(), atrium));
    CHECK(state.value().stage_desired_state().contains(shared_key));
    REQUIRE(occurrences.recompose(*spatial, {{shared_key.mount, continuous}}));
    CHECK(occurrences.resolve(shared_key)->occurrence == original);
    REQUIRE(state.value().commit_room_entry(project.value(), atrium, std::nullopt, true));
    CHECK_FALSE(state.value().stage_desired_state().contains(shared_key));
    const auto reset = state.value().continuous_stage_reset();
    REQUIRE(reset);
    REQUIRE(occurrences.recompose(*spatial, {{shared_key.mount, continuous, reset}}));
    const auto reset_occurrence = occurrences.resolve(shared_key)->occurrence;
    CHECK(reset_occurrence != original);
    REQUIRE(occurrences.recompose(*spatial, {{shared_key.mount, continuous, reset}}));
    CHECK(occurrences.resolve(shared_key)->occurrence == reset_occurrence);
    REQUIRE(state.value().set_stage_node_transform(project.value(), shared_key, transform));

    REQUIRE(state.value().commit_room_entry(project.value(), absent));
    CHECK_FALSE(state.value().stage_desired_state().contains(shared_key));
    CHECK_FALSE(state.value().presentation_owner_is_active(shared_key.mount.owner));
    REQUIRE(occurrences.recompose(*spatial, {}));
    REQUIRE(state.value().commit_room_entry(project.value(), area));
    REQUIRE(occurrences.recompose(*spatial, {{shared_key.mount, continuous}}));
    CHECK(occurrences.resolve(shared_key)->occurrence != original);
}

TEST_CASE("compiled project vocabulary exposes every closed wire family")
{
    STATIC_REQUIRE(std::variant_size_v<compiled::Entrypoint> == 3);
    STATIC_REQUIRE(std::variant_size_v<compiled::LayoutSource> == 2);
    STATIC_REQUIRE(std::variant_size_v<compiled::ScriptSource> == 2);
    STATIC_REQUIRE(std::variant_size_v<compiled::InteractableLocation> == 3);
    STATIC_REQUIRE(std::variant_size_v<GameplayCommand::Value> == 29);
    STATIC_REQUIRE(std::is_same_v<decltype(compiled::InteractionRule::guard), Condition>);
    STATIC_REQUIRE(std::is_same_v<decltype(compiled::InteractionRule::priority), std::int64_t>);
    STATIC_REQUIRE(std::variant_size_v<compiled::SubjectSelector> == 7);
    STATIC_REQUIRE(std::variant_size_v<compiled::SceneInstruction> == 46);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<38, compiled::SceneInstruction>,
                                  compiled::SetStageCameraInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<39, compiled::SceneInstruction>,
                                  compiled::SetStageLightInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<40, compiled::SceneInstruction>,
                                  compiled::SetStageParametersInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<41, compiled::SceneInstruction>,
                                  compiled::SetStageAudioInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<42, compiled::SceneInstruction>,
                                  compiled::SetParticleEmittingInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<43, compiled::SceneInstruction>,
                                  compiled::TriggerParticleBurstInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<44, compiled::SceneInstruction>,
                                  compiled::InjectStageImpulseInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<45, compiled::SceneInstruction>,
                                  compiled::PlayVideoInstruction>);
    STATIC_REQUIRE(std::variant_size_v<compiled::DialogueSegment> == 6);
    STATIC_REQUIRE(std::variant_size_v<compiled::DialogueBlock> == 3);
    STATIC_REQUIRE(std::variant_size_v<compiled::DialogueEdge> == 2);
    STATIC_REQUIRE(std::is_same_v<decltype(compiled::MapLocation::regions),
                                  std::vector<compiled::MapPolygon>>);

    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<0, compiled::Entrypoint>, RoomId>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<1, compiled::Entrypoint>, SceneId>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<2, compiled::Entrypoint>, DialogueId>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<0, compiled::SceneInstruction>,
                                  compiled::SetBackgroundInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<1, compiled::SceneInstruction>,
                                  compiled::ActorCueInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<2, compiled::SceneInstruction>,
                                  compiled::CallSceneSceneInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<3, compiled::SceneInstruction>,
                                  compiled::StartDetachedSceneInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<4, compiled::SceneInstruction>,
                                  compiled::CallDialogueSceneInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<5, compiled::SceneInstruction>,
                                  compiled::ResumeDialogueSceneInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<6, compiled::SceneInstruction>,
                                  compiled::ShowTextInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<7, compiled::SceneInstruction>,
                                  compiled::AudioCueInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<8, compiled::SceneInstruction>,
                                  compiled::GameplayEffectBatchSceneInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<9, compiled::SceneInstruction>,
                                  compiled::RuntimeWorldTransactionSceneInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<10, compiled::SceneInstruction>,
                                  compiled::DirectedRoomChangeSceneInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<11, compiled::SceneInstruction>,
                                  compiled::NavigationAttemptSceneInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<12, compiled::SceneInstruction>,
                                  compiled::CallInteractionSceneInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<13, compiled::SceneInstruction>,
                                  compiled::RunLuaSceneInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<14, compiled::SceneInstruction>,
                                  compiled::WaitDurationInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<15, compiled::SceneInstruction>,
                                  compiled::WaitInputInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<16, compiled::SceneInstruction>,
                                  compiled::WaitConditionInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<17, compiled::SceneInstruction>,
                                  compiled::WaitOperationInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<18, compiled::SceneInstruction>,
                                  compiled::WaitAudioInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<19, compiled::SceneInstruction>,
                                  compiled::WaitLayoutSignalInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<20, compiled::SceneInstruction>,
                                  compiled::ConditionalBranchInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<21, compiled::SceneInstruction>,
                                  compiled::ChoiceSceneInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<22, compiled::SceneInstruction>,
                                  compiled::SetLayoutInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<23, compiled::SceneInstruction>,
                                  compiled::MaterialParameterInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<24, compiled::SceneInstruction>,
                                  compiled::PostprocessEffectInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<25, compiled::SceneInstruction>,
                                  compiled::StageMotionInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<26, compiled::SceneInstruction>,
                                  compiled::TransitionGroupInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<27, compiled::SceneInstruction>,
                                  compiled::SetCompositionInputsInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<28, compiled::SceneInstruction>,
                                  compiled::WaitCompositionSignalInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<29, compiled::SceneInstruction>,
                                  compiled::MountStageInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<30, compiled::SceneInstruction>,
                                  compiled::UnmountStageInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<31, compiled::SceneInstruction>,
                                  compiled::RunStageActivityInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<32, compiled::SceneInstruction>,
                                  compiled::AudioFilterInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<33, compiled::SceneInstruction>,
                                  compiled::StagePlaybackInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<34, compiled::SceneInstruction>,
                                  compiled::VideoPlaybackInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<35, compiled::SceneInstruction>,
                                  compiled::WaitPlaybackInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<36, compiled::SceneInstruction>,
                                  compiled::ModelPlaybackInstruction>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<0, compiled::DialogueSegment>,
                                  compiled::DialogueLineSegment>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<1, compiled::DialogueSegment>,
                                  compiled::DialogueRunLuaSegment>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<2, compiled::DialogueSegment>,
                                  compiled::DialogueCallSceneSegment>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<3, compiled::DialogueSegment>,
                                  compiled::DialogueHandoffSegment>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<0, GameplayCommand::Value>,
                                  SetGlobalPropertyCommand>);
    STATIC_REQUIRE(
        std::is_same_v<std::variant_alternative_t<8, GameplayCommand::Value>, MoveInstanceCommand>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<18, GameplayCommand::Value>,
                                  PresentInventoryCommand>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<19, GameplayCommand::Value>,
                                  NavigateExitCommand>);
    STATIC_REQUIRE(
        std::is_same_v<std::variant_alternative_t<20, GameplayCommand::Value>, ChangeRoomCommand>);
    STATIC_REQUIRE(
        std::is_same_v<std::variant_alternative_t<21, GameplayCommand::Value>, CallSceneCommand>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<22, GameplayCommand::Value>,
                                  CallDialogueCommand>);
    STATIC_REQUIRE(
        std::is_same_v<std::variant_alternative_t<23, GameplayCommand::Value>, NotifyCommand>);
    STATIC_REQUIRE(
        std::is_same_v<std::variant_alternative_t<24, GameplayCommand::Value>, RunLuaCommand>);
    STATIC_REQUIRE(
        std::is_same_v<std::variant_alternative_t<25, GameplayCommand::Value>, IfGameplayCommand>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<26, GameplayCommand::Value>,
                                  UnlockProfileEntryCommand>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<27, GameplayCommand::Value>,
                                  SetProfilePropertyCommand>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<28, GameplayCommand::Value>,
                                  ClearProfilePropertyCommand>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<0, compiled::DialogueBlock>,
                                  compiled::DialogueSequenceBlock>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<1, compiled::DialogueBlock>,
                                  compiled::DialogueChoiceBlock>);
    STATIC_REQUIRE(std::is_same_v<std::variant_alternative_t<2, compiled::DialogueBlock>,
                                  compiled::DialogueRedirectBlock>);
}

TEST_CASE("motion-keyed hotspot highlight coverage contains every sampled linear position")
{
    const compiled::RectHotspotShape shape{
        {0.1, 0.2, 0.1, 0.2},
        {{id<AnimationMotionId>("sweep"),
          {{0, compiled::RectHotspotShape::Interpolation::Linear, true, {0.1, 0.2, 0.1, 0.2}},
           {1000, compiled::RectHotspotShape::Interpolation::Hold, true, {0.8, 0.4, 0.1, 0.3}}}}}};

    const auto regions = compiled::hotspot_motion_coverage_regions(shape);
    REQUIRE(regions.size() == 4);
    CHECK(regions.front() == shape.bounds);
    const auto coverage = std::ranges::find_if(regions, [](const auto& region) {
        return region.x == Approx(0.1) && region.y == Approx(0.2) && region.width == Approx(0.8) &&
               region.height == Approx(0.5);
    });
    CHECK(coverage != regions.end());
}

TEST_CASE(
    "contextual anchoring resolves immutable normalized activation geometry in receiver space")
{
    const TriggerContext trigger{
        .pointer = TriggerPoint{0.9, 0.95},
        .source_bounds = TriggerRect{0.7, 0.7, 0.2, 0.2},
    };
    const auto logical = resolve_layout_trigger_context(trigger, 1000.0, 500.0);
    REQUIRE(logical.pointer);
    REQUIRE(logical.source_bounds);
    CHECK(logical.pointer->x == Approx(900.0));
    CHECK(logical.pointer->y == Approx(475.0));
    CHECK(logical.source_bounds->x == Approx(700.0));
    CHECK(logical.source_bounds->y == Approx(350.0));
    CHECK(logical.source_bounds->width == Approx(200.0));
    CHECK(logical.source_bounds->height == Approx(100.0));

    const auto pointer_anchor = resolve_contextual_anchor(
        logical, ContextualAnchorRequest{.source = ContextualAnchorSource::Pointer,
                                         .side = ContextualAnchorSide::Bottom,
                                         .alignment = ContextualAnchorAlignment::Start,
                                         .popup_width = 200.0,
                                         .popup_height = 100.0,
                                         .gap = 8.0,
                                         .offset_x = -12.0,
                                         .offset_y = 5.0,
                                         .viewport_padding = 16.0,
                                         .viewport_safe = true});
    CHECK(pointer_anchor.x == Approx(784.0));
    CHECK(pointer_anchor.y == Approx(384.0));

    const auto source_anchor = resolve_contextual_anchor(
        logical, ContextualAnchorRequest{.source = ContextualAnchorSource::SourceBounds,
                                         .side = ContextualAnchorSide::Left,
                                         .alignment = ContextualAnchorAlignment::Center,
                                         .popup_width = 120.0,
                                         .popup_height = 60.0,
                                         .gap = 10.0,
                                         .offset_x = -7.0,
                                         .offset_y = 9.0,
                                         .viewport_padding = 0.0,
                                         .viewport_safe = false});
    CHECK(source_anchor.x == Approx(563.0));
    CHECK(source_anchor.y == Approx(379.0));

    const LayoutLogicalTriggerContext nearest_context{
        .pointer = TriggerPoint{900.0, 50.0},
        .source_bounds = TriggerRect{200.0, 100.0, 300.0, 200.0},
        .viewport = TriggerRect{0.0, 0.0, 1000.0, 500.0},
    };
    const auto nearest_anchor = resolve_contextual_anchor(
        nearest_context,
        ContextualAnchorRequest{.source = ContextualAnchorSource::NearestSourcePoint,
                                .side = ContextualAnchorSide::Bottom,
                                .alignment = ContextualAnchorAlignment::Center,
                                .popup_width = 100.0,
                                .popup_height = 40.0,
                                .gap = 6.0,
                                .offset_x = 8.0,
                                .offset_y = 4.0,
                                .viewport_padding = 0.0,
                                .viewport_safe = false});
    CHECK(nearest_anchor.x == Approx(458.0));
    CHECK(nearest_anchor.y == Approx(110.0));
}

TEST_CASE("compiled project publishes immutable collections and checked indexes")
{
    STATIC_REQUIRE(!std::is_default_constructible_v<CompiledProject>);
    STATIC_REQUIRE(!ExposesItemDefinitions<CompiledProject>);
    STATIC_REQUIRE(!ExposesItemStacks<CompiledProject>);
    STATIC_REQUIRE(std::is_same_v<decltype(std::declval<const CompiledProject&>().rooms()),
                                  const std::vector<compiled::RoomDefinition>&>);
    STATIC_REQUIRE(std::is_same_v<decltype(std::declval<const CompiledProject&>().find_property(
                                      std::declval<const PropertyId&>())),
                                  const PropertyDefinition*>);
    STATIC_REQUIRE(std::is_same_v<decltype(std::declval<const CompiledProject&>().find_trait(
                                      std::declval<const TraitId&>())),
                                  const compiled::TraitDefinition*>);
    STATIC_REQUIRE(std::is_same_v<decltype(std::declval<const CompiledProject&>().find_asset(
                                      std::declval<const AssetId&>())),
                                  const compiled::AssetResource*>);
    STATIC_REQUIRE(std::is_same_v<decltype(std::declval<const CompiledProject&>().find_layout(
                                      std::declval<const LayoutId&>())),
                                  const compiled::LayoutResource*>);
    STATIC_REQUIRE(std::is_same_v<decltype(std::declval<const CompiledProject&>().find_script(
                                      std::declval<const ScriptId&>())),
                                  const compiled::ScriptResource*>);
    STATIC_REQUIRE(std::is_same_v<decltype(std::declval<const CompiledProject&>().find_character(
                                      std::declval<const CharacterId&>())),
                                  const compiled::CharacterDefinition*>);
    STATIC_REQUIRE(std::is_same_v<decltype(std::declval<const CompiledProject&>().find_room(
                                      std::declval<const RoomId&>())),
                                  const compiled::RoomDefinition*>);
    STATIC_REQUIRE(
        std::is_same_v<decltype(std::declval<const CompiledProject&>().find_interactable_definition(
                           std::declval<const InteractableDefinitionId&>())),
                       const compiled::InteractableDefinition*>);
    STATIC_REQUIRE(
        std::is_same_v<decltype(std::declval<const CompiledProject&>().find_interactable_instance(
                           std::declval<const InteractableInstanceId&>())),
                       const compiled::InteractableInstanceDeclaration*>);
    STATIC_REQUIRE(std::is_same_v<decltype(std::declval<const CompiledProject&>().find_verb(
                                      std::declval<const VerbId&>())),
                                  const compiled::VerbDefinition*>);
    STATIC_REQUIRE(std::is_same_v<decltype(std::declval<const CompiledProject&>().find_interaction(
                                      std::declval<const InteractionId&>())),
                                  const compiled::InteractionDefinition*>);
    STATIC_REQUIRE(std::is_same_v<decltype(std::declval<const CompiledProject&>().find_scene(
                                      std::declval<const SceneId&>())),
                                  const compiled::SceneDefinition*>);
    STATIC_REQUIRE(std::is_same_v<decltype(std::declval<const CompiledProject&>().find_dialogue(
                                      std::declval<const DialogueId&>())),
                                  const compiled::DialogueDefinition*>);
    STATIC_REQUIRE(std::is_same_v<decltype(std::declval<const CompiledProject&>().find_map(
                                      std::declval<const MapId&>())),
                                  const compiled::MapDefinition*>);

    auto result = CompiledProject::create(project_input());
    REQUIRE(result);
    const CompiledProject& project = result.value();

    const auto area = id<RoomId>("area");
    const auto atrium = id<RoomId>("atrium");
    REQUIRE(project.find_room(area) != nullptr);
    REQUIRE(project.find_room(atrium) != nullptr);
    CHECK(project.find_room(id<RoomId>("missing")) == nullptr);
    REQUIRE(project.find_property(id<PropertyId>("ambient-light")) != nullptr);
    CHECK(project.find_property(id<PropertyId>("ambient-light"))->label() == "Ambient light");
    CHECK(project.find_property(id<PropertyId>("ambient-light"))->description() ==
          "Room lighting intensity.");
    CHECK(project.find_asset(id<AssetId>("missing-asset")) == nullptr);
    const auto* dimly_lit = project.find_trait(id<TraitId>("dimly-lit"));
    REQUIRE(dimly_lit != nullptr);
    REQUIRE(dimly_lit->properties.size() == 1);
    CHECK(dimly_lit->properties[0].property_id == id<PropertyId>("ambient-light"));
    REQUIRE(project.rooms()[1].identity.traits.size() == 1);
    CHECK(project.rooms()[1].identity.traits[0] == id<TraitId>("dimly-lit"));
}

TEST_CASE("compiled project resolves localized physical Assets through explicit locale inheritance")
{
    auto input = project_input();
    input.localization.locales.push_back({"fr", std::nullopt, true, {}});
    input.localization.locales.push_back({"fr-CA", std::string{"fr"}, true, {}});
    input.localization.locales.push_back({"de", std::nullopt, true, {}});
    input.localization.catalogs.push_back({"fr", {}});
    input.localization.catalogs.push_back({"fr-CA", {}});
    input.localization.catalogs.push_back({"de", {}});
    const auto base_id = id<AssetId>("title-card");
    const auto french_id = id<AssetId>("title-card-fr");
    input.assets.push_back(compiled::AssetResource{
        .id = base_id,
        .kind = compiled::AssetKind::Image,
        .path = "assets/title-card.png",
        .aliases = {},
        .sampling = compiled::ImageSampling::Linear,
        .width = 640,
        .height = 360,
        .localized = {{"en", compiled::LocalizedAssetRealizationState::Variant, french_id},
                      {"fr", compiled::LocalizedAssetRealizationState::Variant, french_id},
                      {"de", compiled::LocalizedAssetRealizationState::Source, std::nullopt}},
    });
    input.assets.push_back(compiled::AssetResource{
        .id = french_id,
        .kind = compiled::AssetKind::Image,
        .path = "assets/title-card-fr.png",
        .aliases = {},
        .sampling = compiled::ImageSampling::Linear,
        .width = 640,
        .height = 360,
    });

    auto result = CompiledProject::create(std::move(input));
    REQUIRE(result);
    const auto& project = result.value();
    REQUIRE(project.resolve_asset(base_id, "en") != nullptr);
    CHECK(project.resolve_asset(base_id, "en")->id == french_id);
    REQUIRE(project.resolve_asset(base_id, "fr") != nullptr);
    CHECK(project.resolve_asset(base_id, "fr")->id == french_id);
    REQUIRE(project.resolve_asset(base_id, "fr-CA") != nullptr);
    CHECK(project.resolve_asset(base_id, "fr-CA")->id == french_id);
    REQUIRE(project.resolve_asset(base_id, "de") != nullptr);
    CHECK(project.resolve_asset(base_id, "de")->id == base_id);
    REQUIRE(project.resolve_asset(base_id, "es") != nullptr);
    CHECK(project.resolve_asset(base_id, "es")->id == base_id);
}

TEST_CASE("compiled project resolves audio by purpose without confusing source and absence")
{
    auto input = project_input();
    for (const auto* locale : {"fr", "de", "es"}) {
        input.localization.locales.push_back({locale, std::nullopt, true, {}});
        input.localization.catalogs.push_back({locale, {}});
    }
    input.localization.audio_locales = {"ja"};
    const auto base = id<AssetId>("localized-audio");
    const auto french = id<AssetId>("localized-audio-fr");
    const auto japanese = id<AssetId>("localized-audio-ja");
    input.assets.push_back(compiled::AssetResource{
        .id = base,
        .kind = compiled::AssetKind::Audio,
        .path = "assets/localized-audio.ogg",
        .localized = {{"fr", compiled::LocalizedAssetRealizationState::Variant, french},
                      {"ja", compiled::LocalizedAssetRealizationState::Variant, japanese},
                      {"de", compiled::LocalizedAssetRealizationState::Source, std::nullopt}},
        .audio_loop = compiled::AudioLoopRange{100, 900},
    });
    input.assets.push_back(
        compiled::AssetResource{.id = french,
                                .kind = compiled::AssetKind::Audio,
                                .path = "assets/localized-audio-fr.ogg",
                                .audio_loop = compiled::AudioLoopRange{200, 1400}});
    input.assets.push_back(compiled::AssetResource{.id = japanese,
                                                   .kind = compiled::AssetKind::Audio,
                                                   .path = "assets/localized-audio-ja.ogg"});
    const auto result = CompiledProject::create(std::move(input));
    REQUIRE(result);
    const auto& project = result.value();
    using Purpose = compiled::AudioPurpose;
    REQUIRE(project.find_asset_realization(base, "de"));
    CHECK(project.find_asset_realization(base, "de")->id == base);
    CHECK_FALSE(project.find_asset_realization(base, "es"));
    CHECK(project.resolve_audio_asset(base, Purpose::Voice, "fr", "ja")->id == japanese);
    CHECK(project.resolve_audio_asset(base, Purpose::SoundEffect, "fr", "ja")->id == french);
    CHECK(project.resolve_audio_asset(base, Purpose::Voice, "fr", "es")->id == french);
    CHECK(project.resolve_audio_asset(base, Purpose::Voice, "fr", "de")->id == base);
    CHECK(project.resolve_audio_asset(base, Purpose::Voice, "fr")->id == french);
    CHECK(project.resolve_audio_asset(base, Purpose::Voice, "en", "es")->id == base);
    const auto* music = project.resolve_audio_asset(base, Purpose::Music, "fr", "ja");
    REQUIRE(music);
    CHECK(music->id == french);
    CHECK((compiled::resolve_audio_loop_range(*music, {}) == compiled::AudioLoopRange{200, 1400}));
    CHECK_FALSE(compiled::resolve_audio_loop_range(*music, compiled::FullAudioLoop{}));
    CHECK((compiled::resolve_audio_loop_range(*music, compiled::AudioLoopRange{300, 600}) ==
           compiled::AudioLoopRange{300, 600}));
    const auto* source = project.resolve_audio_asset(base, Purpose::Music, "de", "ja");
    REQUIRE(source);
    CHECK((compiled::resolve_audio_loop_range(*source, {}) == compiled::AudioLoopRange{100, 900}));
}

TEST_CASE("compiled project rejects invalid voice-only locale declarations")
{
    auto input = project_input();
    input.localization.audio_locales = {"ja"};
    CHECK_FALSE(CompiledProject::create(input));
    input.assets.push_back(compiled::AssetResource{
        .id = id<AssetId>("localized-image"),
        .kind = compiled::AssetKind::Image,
        .path = "assets/localized-image.png",
        .sampling = compiled::ImageSampling::Linear,
        .width = 64,
        .height = 64,
        .localized = {{"ja", compiled::LocalizedAssetRealizationState::Source, std::nullopt}}});
    CHECK_FALSE(CompiledProject::create(input));
    input.assets.pop_back();
    input.localization.audio_locales = {input.localization.source_locale};
    CHECK_FALSE(CompiledProject::create(input));
    input.localization.audio_locales = {"ja", "ja"};
    CHECK_FALSE(CompiledProject::create(std::move(input)));
}

TEST_CASE("compiled project rejects an invalid project default Room transition")
{
    auto input = project_input();
    input.settings.room_navigation_transition = {compiled::TransitionKind::Cut, 250, std::nullopt,
                                                 true};
    auto result = CompiledProject::create(std::move(input));
    REQUIRE_FALSE(result);
    CHECK(result.error().front().code == "compiled_project.invalid_navigation_transition");
}

TEST_CASE("Typography resource roots retain faces, inheritance, and locale families",
          "[typography]")
{
    auto input = project_input();
    const auto regular = id<AssetId>("regular");
    const auto bold = id<AssetId>("bold");
    const auto alternate = id<AssetId>("alternate");
    const auto family = id<FontFamilyId>("family");
    const auto fallback = id<FontFamilyId>("fallback");
    const auto body = id<TextStyleId>("body");
    const auto child = id<TextStyleId>("child");
    for (const auto& asset : {regular, bold, alternate})
        input.assets.push_back(
            {asset, compiled::AssetKind::Font, "fonts/" + asset.text() + ".ttf"});
    input.typography.font_families.emplace(family, compiled::FontFamilyDefinition{regular, bold});
    input.typography.font_families.emplace(fallback, compiled::FontFamilyDefinition{alternate});
    input.typography.styles[body].fields.font_family = family;
    input.typography.styles[child].extends = body;
    input.typography.styles[child].locale_overrides["en"].font_family = fallback;
    input.typography.default_style = child;

    const auto result = CompiledProject::create(input);
    REQUIRE(result);
    const auto* graph = result.value().feature_contract();
    REQUIRE(graph);
    const std::vector<FeatureDependency> roots{child};
    const auto demand = graph->runtime_demand(roots);
    REQUIRE(demand);
    for (const auto& resource :
         {FeatureResource{regular}, FeatureResource{bold}, FeatureResource{alternate},
          FeatureResource{family}, FeatureResource{fallback}, FeatureResource{body},
          FeatureResource{child}}) {
        CHECK(demand.value().resources.contains(resource));
        CHECK(graph->package_inclusion().resources.contains(resource));
    }

    SECTION("Missing face")
    {
        input.typography.font_families.at(family).bold = id<AssetId>("missing");
        CHECK_FALSE(CompiledProject::create(std::move(input)));
    }
    SECTION("Style cycle")
    {
        input.typography.styles[body].extends = child;
        CHECK_FALSE(CompiledProject::create(std::move(input)));
    }
    SECTION("Unknown locale")
    {
        input.typography.styles[child].locale_overrides["xx"].font_family = fallback;
        CHECK_FALSE(CompiledProject::create(std::move(input)));
    }
}

TEST_CASE("compiled project construction rejects structurally invalid public input")
{
    auto invalid_display = project_input();
    invalid_display.settings.display.reference_resolution.width = 0;
    auto invalid_display_result = CompiledProject::create(std::move(invalid_display));
    REQUIRE_FALSE(invalid_display_result);
    CHECK(invalid_display_result.error().front().code == "compiled.invalid_model");

    auto oversized_display = project_input();
    oversized_display.settings.display.reference_resolution.width =
        compiled::max_reference_resolution_dimension + 1;
    auto oversized_display_result = CompiledProject::create(std::move(oversized_display));
    REQUIRE_FALSE(oversized_display_result);
    CHECK(oversized_display_result.error().front().code == "compiled.invalid_model");

    auto undeclared_localized_asset_locale = project_input();
    const auto undeclared_base_id = id<AssetId>("localized-undeclared-base");
    undeclared_localized_asset_locale.assets.push_back(compiled::AssetResource{
        .id = undeclared_base_id,
        .kind = compiled::AssetKind::Image,
        .path = "assets/localized-undeclared-base.png",
        .aliases = {},
        .sampling = compiled::ImageSampling::Linear,
        .width = 64,
        .height = 64,
        .localized = {{"fr", compiled::LocalizedAssetRealizationState::Source, std::nullopt}},
    });
    auto undeclared_localized_asset_locale_result =
        CompiledProject::create(std::move(undeclared_localized_asset_locale));
    REQUIRE_FALSE(undeclared_localized_asset_locale_result);
    CHECK(undeclared_localized_asset_locale_result.error().front().code ==
          "compiled.invalid_model");

    auto self_localized_asset = project_input();
    const auto self_base_id = id<AssetId>("localized-self-base");
    self_localized_asset.localization.locales.push_back({"fr", std::nullopt, true, {}});
    self_localized_asset.assets.push_back(compiled::AssetResource{
        .id = self_base_id,
        .kind = compiled::AssetKind::Image,
        .path = "assets/localized-self-base.png",
        .aliases = {},
        .sampling = compiled::ImageSampling::Linear,
        .width = 64,
        .height = 64,
        .localized = {{"fr", compiled::LocalizedAssetRealizationState::Variant, self_base_id}},
    });
    auto self_localized_asset_result = CompiledProject::create(std::move(self_localized_asset));
    REQUIRE_FALSE(self_localized_asset_result);
    CHECK(self_localized_asset_result.error().front().code == "compiled.invalid_model");

    auto reserved_layout = project_input();
    reserved_layout.layouts.push_back(compiled::LayoutResource{
        id<LayoutId>(std::string(compiled::builtin_inventory_layout_id)),
        compiled::LayoutKind::Document,
        compiled::LayoutTarget::CustomOverlay,
        {},
        {},
        compiled::InlineLayoutSource{""},
        compiled::InlineLayoutSource{""},
        compiled::InlineLayoutSource{""},
        {},
        std::nullopt,
        true,
        false,
        std::nullopt,
    });
    auto reserved_layout_result = CompiledProject::create(std::move(reserved_layout));
    REQUIRE_FALSE(reserved_layout_result);
    CHECK(reserved_layout_result.error().front().code == "compiled.invalid_model");

    auto invalid_room = project_input();
    invalid_room.rooms[0].placements.push_back(compiled::RoomPlacement{
        .id = id<RoomPlacementId>("bad-placement"),
        .bounds = {-0.1, 0.0, 0.5, 0.5},
        .presentation = {std::nullopt, std::nullopt, std::nullopt},
    });
    auto invalid_room_result = CompiledProject::create(std::move(invalid_room));
    REQUIRE_FALSE(invalid_room_result);
    CHECK(invalid_room_result.error().front().code == "compiled.invalid_model");

    auto invalid_global = make_property_definition(PropertyDefinitionInput{
        .id = id<PropertyId>("flag"),
        .value_type = BooleanPropertyType{},
        .nullable = false,
        .default_value = std::nullopt,
        .scope = PropertyScope::Global,
        .allowed_owners = {},
        .label = "Flag",
        .description = "Global flag.",
    });
    REQUIRE_FALSE(invalid_global);
    CHECK(invalid_global.error().front().code == "domain.invalid_property_definition");
}

TEST_CASE("compiled project rejects invalid typed Audio Filter targets")
{
    auto input = project_input();
    const auto step = id<SceneStepId>("filter");
    input.scenes.push_back(compiled::SceneDefinition{
        .identity = {id<SceneId>("filter-scene")},
        .display_name = "Filter",
        .stage = compiled::InheritedSceneStage{},
        .inputs = {},
        .outcomes = {},
        .program = {{compiled::AudioFilterInstruction{
                        .id = step,
                        .condition = std::nullopt,
                        .owner = compiled::ScenePresentationOwner::Invocation,
                        .filter = {compiled::AudioFilterBusSelector{compiled::AudioPurpose::Music},
                                   AudioFilterKind::LowPass, AudioPassFilter{}, 0}}},
                    {{step, {}, {}, false}}},
        .terminal = compiled::ReturnSceneTerminal{std::nullopt}});
    REQUIRE(CompiledProject::create(input));
    auto& filter = std::get<compiled::AudioFilterInstruction>(
                       input.scenes.front().program.instructions.front())
                       .filter;
    SECTION("UI bus")
    {
        filter.target = compiled::AudioFilterBusSelector{compiled::AudioPurpose::UiSound};
    }
    SECTION("missing named Room")
    {
        filter.target = compiled::AudioFilterInstanceSelector{
            id<DesiredAudioInstanceId>("radio"), compiled::AudioFilterOwnerSelector::Room,
            std::nullopt};
    }
    SECTION("unexpected named Room")
    {
        filter.target = compiled::AudioFilterInstanceSelector{
            id<DesiredAudioInstanceId>("radio"), compiled::AudioFilterOwnerSelector::Session,
            id<RoomId>("atrium")};
    }
    auto rejected = CompiledProject::create(std::move(input));
    REQUIRE_FALSE(rejected);
    CHECK(std::ranges::any_of(rejected.error(), [](const auto& diagnostic) {
        return diagnostic.code == "compiled_project.invalid_audio_filter";
    }));
}

TEST_CASE("compiled project construction rejects duplicate and invalid Trait attachments")
{
    auto duplicate = project_input();
    duplicate.rooms.push_back(room(id<RoomId>("area")));
    auto duplicate_result = CompiledProject::create(std::move(duplicate));
    REQUIRE_FALSE(duplicate_result);
    CHECK(duplicate_result.error().front().code == "compiled.duplicate_id");

    auto missing_trait = project_input();
    missing_trait.rooms[1].identity.traits = {id<TraitId>("missing-trait")};
    auto missing_result = CompiledProject::create(std::move(missing_trait));
    REQUIRE_FALSE(missing_result);
    CHECK(missing_result.error().front().code == "compiled_project.unresolved_reference");

    auto duplicate_trait = project_input();
    duplicate_trait.rooms[1].identity.traits = {id<TraitId>("dimly-lit"), id<TraitId>("dimly-lit")};
    auto duplicate_trait_result = CompiledProject::create(std::move(duplicate_trait));
    REQUIRE_FALSE(duplicate_trait_result);
    CHECK(duplicate_trait_result.error().front().code ==
          "compiled_project.duplicate_trait_attachment");
}

TEST_CASE("compiled project scopes exact-owner Property identity by owner and key")
{
    auto input = project_input();
    const auto area = id<RoomId>("area");
    const auto atrium = id<RoomId>("atrium");

    auto area_state = make_property_definition(PropertyDefinitionInput{
        .id = id<PropertyId>("state"),
        .value_type = BooleanPropertyType{},
        .nullable = false,
        .default_value = std::nullopt,
        .scope = PropertyScope::Identity,
        .allowed_owners = {},
        .exact_owner = PropertyOwnerRef{area},
        .label = "Area state",
    });
    auto atrium_state = make_property_definition(PropertyDefinitionInput{
        .id = id<PropertyId>("state"),
        .value_type = StringPropertyType{},
        .nullable = false,
        .default_value = std::nullopt,
        .scope = PropertyScope::Identity,
        .allowed_owners = {},
        .exact_owner = PropertyOwnerRef{atrium},
        .label = "Atrium state",
    });
    REQUIRE(area_state);
    REQUIRE(atrium_state);
    input.properties.push_back(std::move(area_state).value());
    input.properties.push_back(std::move(atrium_state).value());

    auto valid = CompiledProject::create(std::move(input));
    REQUIRE(valid);
    REQUIRE(valid.value().find_property(PropertyOwnerRef{area}, id<PropertyId>("state")) !=
            nullptr);
    REQUIRE(valid.value().find_property(PropertyOwnerRef{atrium}, id<PropertyId>("state")) !=
            nullptr);
    CHECK(std::holds_alternative<BooleanPropertyType>(
        valid.value()
            .find_property(PropertyOwnerRef{area}, id<PropertyId>("state"))
            ->value_type()));
    CHECK(std::holds_alternative<StringPropertyType>(
        valid.value()
            .find_property(PropertyOwnerRef{atrium}, id<PropertyId>("state"))
            ->value_type()));

    auto duplicate = project_input();
    auto first = make_property_definition(PropertyDefinitionInput{
        .id = id<PropertyId>("state"),
        .value_type = BooleanPropertyType{},
        .nullable = false,
        .default_value = std::nullopt,
        .scope = PropertyScope::Identity,
        .allowed_owners = {},
        .exact_owner = PropertyOwnerRef{area},
        .label = "State",
    });
    auto second = make_property_definition(PropertyDefinitionInput{
        .id = id<PropertyId>("state"),
        .value_type = NumberPropertyType{},
        .nullable = false,
        .default_value = std::nullopt,
        .scope = PropertyScope::Identity,
        .allowed_owners = {},
        .exact_owner = PropertyOwnerRef{area},
        .label = "Duplicate state",
    });
    REQUIRE(first);
    REQUIRE(second);
    duplicate.properties.push_back(std::move(first).value());
    duplicate.properties.push_back(std::move(second).value());
    auto duplicate_result = CompiledProject::create(std::move(duplicate));
    REQUIRE_FALSE(duplicate_result);
    CHECK(duplicate_result.error().front().code == "compiled.invalid_model");
}

TEST_CASE("Compiled spatial attachment references are validated through nested Compositions",
          "[spatial]")
{
    using noveltea::Rect;
    auto input = project_input();
    const auto image = id<AssetId>("texture");
    const auto room_id = id<RoomId>("atrium");
    const auto exit_id = id<RoomExitId>("travel");
    input.assets.push_back({.id = image, .kind = compiled::AssetKind::Audio, .path = "music.ogg"});
    auto spatial = std::make_shared<SpatialDefinitions>();
    const auto outer_id = id<CompositionId>("outer");
    const auto inner_id = id<CompositionId>("inner");
    spatial->compositions.emplace(
        outer_id,
        Composition{outer_id, {{.id = id<StageNodeId>("nested"), .composition = inner_id}}});
    StageNode piece{
        .id = id<StageNodeId>("piece"),
        .attachments = {Mesh{.primitive = MeshPrimitive::Plane, .texture = image},
                        InputRegion{.id = id<InputRegionId>("region"),
                                    .shape = Rect{0, 0, 1, 1},
                                    .target = compiled::RoomExitRef{room_id, exit_id}}}};
    spatial->compositions.emplace(
        inner_id, Composition{inner_id, {{.id = id<StageNodeId>("group"), .children = {piece}}}});
    input.spatial = spatial;

    const auto rejected = CompiledProject::create(input);
    REQUIRE_FALSE(rejected);
    CHECK(std::ranges::any_of(rejected.error(), [](const auto& diagnostic) {
        return diagnostic.code == "compiled_project.invalid_asset_kind" &&
               diagnostic.json_pointer.ends_with("/children/0/mesh/texture");
    }));
    CHECK(std::ranges::any_of(rejected.error(), [](const auto& diagnostic) {
        return diagnostic.code == "compiled_project.unresolved_nested_reference" &&
               diagnostic.json_pointer.ends_with("/children/0/inputRegion/target/exit");
    }));

    input.assets.front().kind = compiled::AssetKind::Image;
    input.assets.front().path = "assets/texture.png";
    input.assets.front().sampling = compiled::ImageSampling::Linear;
    input.assets.front().width = 16;
    input.assets.front().height = 16;
    input.rooms.back().exits.push_back({.id = exit_id,
                                        .condition = Always{},
                                        .direction = compiled::RoomExitDirection::Custom,
                                        .label = text("Travel"),
                                        .target = id<RoomId>("area")});
    const auto admitted = CompiledProject::create(std::move(input));
    REQUIRE(admitted);
    CHECK(admitted.value().required_features().contains("spatial-3d"));
}
