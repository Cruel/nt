#include "noveltea/core/composition_contract.hpp"
#include "noveltea/core/feature_contract_graph.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/stage_motion.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace noveltea;
using namespace noveltea::core;

namespace {
template<class T> T id(const char* value) { return T::create(value).value(); }
} // namespace

TEST_CASE("Composition inputs resolve sparse overrides without changing defaults", "[composition]")
{
    CompositionContract contract;
    contract.inputs.emplace("position", CompositionInput{.type = {CompositionInputKind::Vec3},
                                                         .default_value = Vec3{1, 2, 3}});
    contract.inputs.emplace("visible", CompositionInput{.type = {CompositionInputKind::Boolean},
                                                        .default_value = true});
    const auto effective =
        resolve_composition_inputs(contract, {{"visible", false}}, {{"position", Vec3{4, 5, 6}}});
    REQUIRE(effective);
    CHECK(std::get<bool>(effective.value().at("visible")) == false);
    CHECK(std::get<Vec3>(effective.value().at("position")) == Vec3{4, 5, 6});
    CHECK(std::get<Vec3>(contract.inputs.at("position").default_value) == Vec3{1, 2, 3});
    const auto rejected = resolve_composition_inputs(contract, {{"private", false}});
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().json_pointer == "/inputs/private");
}

TEST_CASE("Composition types reject invalid enum, color and asset kind", "[composition]")
{
    CompositionInputType mode{.kind = CompositionInputKind::Enum, .enum_values = {"day", "night"}};
    CHECK(validate_composition_value(mode, std::string("day")));
    CHECK_FALSE(validate_composition_value(mode, std::string("dusk")));
    mode.enum_values.push_back("day");
    CHECK_FALSE(validate_composition_value(mode, std::string("day")));
    CHECK_FALSE(validate_composition_value({CompositionInputKind::Color}, Color{2, 0, 0, 1}));
    CompositionInputType image{.kind = CompositionInputKind::Asset,
                               .allowed_kinds = {compiled::AssetKind::Image}};
    CompositionAssetKinds assets{{id<AssetId>("music"), compiled::AssetKind::Audio}};
    CHECK_FALSE(validate_composition_value(image, id<AssetId>("music"), "", &assets));
}

TEST_CASE("Composition Text Style domains are closed and retain all transitive alternatives",
          "[composition]")
{
    const auto normal = id<TextStyleId>("normal");
    const auto accent = id<TextStyleId>("accent");
    const auto unrelated = id<TextStyleId>("unrelated");
    const auto font = id<FontFamilyId>("accent-family");
    const auto face = id<AssetId>("accent-face");
    const auto material = id<MaterialId>("accent-material");
    CompositionInputType domain{.kind = CompositionInputKind::TextStyle,
                                .allowed_styles = {normal, accent}};
    CHECK(validate_composition_value(domain, normal));
    CHECK(validate_composition_value(domain, accent));
    CHECK_FALSE(validate_composition_value(domain, unrelated));
    CHECK_FALSE(validate_composition_value(domain, std::string("normal")));
    CHECK_FALSE(validate_composition_type({CompositionInputKind::TextStyle}));
    auto duplicate = domain;
    duplicate.allowed_styles.push_back(normal);
    CHECK_FALSE(validate_composition_type(duplicate));
    auto narrower = domain;
    narrower.allowed_styles = {normal};
    CHECK(composition_type_assignable(narrower, domain));
    CHECK_FALSE(composition_type_assignable(domain, narrower));

    const auto component = id<CompositionId>("caption");
    Composition composition{component, {}};
    composition.contract.inputs.emplace("style", CompositionInput{domain, normal});
    CHECK(resolve_composition_inputs(composition.contract, {}, {{"style", accent}}));
    CHECK_FALSE(resolve_composition_inputs(composition.contract, {}, {{"style", unrelated}}));
    SpatialDefinitions definitions;
    definitions.compositions.emplace(component, composition);
    FeatureResources catalog{{normal, {}},   {accent, {font, material}},
                             {font, {face}}, {face, {}},
                             {material, {}}, {unrelated, {}}};
    const std::array<FeatureDependency, 1> declaration_only{unrelated};
    const auto graph =
        FeatureContractGraph::compile(definitions, catalog, {}, {}, nullptr, {}, declaration_only);
    REQUIRE(graph);
    CHECK(graph.value().validation().resources.contains(unrelated));
    const auto included = graph.value().projected_package_inclusion({});
    REQUIRE(included);
    CHECK(included.value().resources ==
          std::set<FeatureResource>{normal, accent, font, face, material});
    catalog.erase(accent);
    CHECK_FALSE(FeatureContractGraph::compile(definitions, catalog));
}

TEST_CASE("Composition icon projection excludes only Message-owned dependencies",
          "[composition][stage-text]")
{
    const auto component = id<CompositionId>("caption");
    const auto source = id<AssetId>("source-icon");
    const auto translated = id<AssetId>("translated-icon");
    const auto independent = id<AssetId>("independent-image");
    StageNode label{.id = id<StageNodeId>("label")};
    label.attachments.emplace_back(
        StageText{.content = {MessageRef{1}, TextMarkup::ActiveText}, .bounds = {0, 0, 20, 20}});
    SpatialDefinitions definitions;
    definitions.compositions.emplace(component, Composition{component, {label}});
    compiled::Localization localization;
    localization.catalogs = {{"en", {{1, "[icon=source-icon]"}}},
                             {"fr", {{1, "[icon=translated-icon]"}}}};
    const FeatureResources resources{{source, {}}, {translated, {}}, {independent, {}}};
    const std::array<FeatureDependency, 1> extra_roots{independent};
    const auto compile = [&]() {
        return FeatureContractGraph::compile(definitions, resources, {}, {}, nullptr, {},
                                             extra_roots, {}, {}, {}, &localization);
    };
    const auto graph = compile();
    REQUIRE(graph);
    CHECK(graph.value().package_inclusion().resources ==
          std::set<FeatureResource>{source, translated, independent});
    const auto projected = graph.value().package_inclusion_without_message_icons();
    REQUIRE(projected);
    CHECK(projected.value().resources == std::set<FeatureResource>{independent});

    // The same Asset may have an independent literal occurrence. Projection
    // must remove only Message edges, not subtract the Asset ID globally.
    StageNode literal{.id = id<StageNodeId>("literal")};
    literal.attachments.emplace_back(
        StageText{.content = {InlineText{"[icon=source-icon]"}, TextMarkup::ActiveText},
                  .bounds = {0, 0, 20, 20}});
    definitions.compositions.at(component).nodes.push_back(std::move(literal));
    const auto shared = compile();
    REQUIRE(shared);
    const auto retained = shared.value().package_inclusion_without_message_icons();
    REQUIRE(retained);
    CHECK(retained.value().resources == std::set<FeatureResource>{source, independent});
    const auto typography_projection = shared.value().projected_package_inclusion({}, false);
    REQUIRE(typography_projection);
    CHECK(typography_projection.value().resources == std::set<FeatureResource>{source});
}

TEST_CASE("Composition mount binds each occurrence independently", "[composition]")
{
    SpatialDefinitions definitions;
    const auto component = id<CompositionId>("component");
    StageNode leaf{.id = id<StageNodeId>("leaf")};
    leaf.bindings = {{"transform.position", "position"}, {"visible", "visible"}};
    leaf.reactive_drivers.push_back({ReactiveProperty::Position,
                                     {},
                                     LayoutClockDomain::Gameplay,
                                     NoiseDrift{2, Vec3{1, 1, 0}}});
    Composition composition{component, {leaf}};
    composition.contract.inputs.emplace(
        "position",
        CompositionInput{.type = {CompositionInputKind::Vec3}, .default_value = Vec3{1, 2, 0}});
    composition.contract.inputs.emplace(
        "visible",
        CompositionInput{.type = {CompositionInputKind::Boolean}, .default_value = true});
    definitions.compositions.emplace(component, composition);
    StageNode first{.id = id<StageNodeId>("first"), .composition = component};
    first.inputs.emplace("position", Vec3{4, 5, 0});
    StageNode second{.id = id<StageNodeId>("second"), .composition = component};
    second.inputs.emplace("visible", false);
    const auto stage = id<StageId>("stage");
    definitions.stages.emplace(stage, Stage{stage, StageSpace::Canvas2D, {first, second}, {}});
    StageOccurrences occurrences;
    StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                      id<StageMountSlotId>("main")},
                     stage};
    REQUIRE(occurrences.recompose(definitions, {mount}));
    const auto& nodes = occurrences.snapshot().stages.front().nodes;
    REQUIRE(nodes.size() == 4);
    CHECK(nodes[1].authored_transform.position == Vec3{4, 5, 0});
    CHECK(nodes[1].visible);
    CHECK(nodes[3].authored_transform.position == Vec3{1, 2, 0});
    CHECK_FALSE(nodes[3].visible);
    CHECK(nodes[1].reactive_drivers == leaf.reactive_drivers);
    CHECK(nodes[3].reactive_drivers == leaf.reactive_drivers);
    CHECK(reactive_driver_seed(nodes[1].key, 0) != reactive_driver_seed(nodes[3].key, 0));
}

TEST_CASE("Composition Light bindings are occurrence-local and kind-checked",
          "[composition][lighting]")
{
    SpatialDefinitions definitions;
    const auto component = id<CompositionId>("lamp");
    StageNode leaf{.id = id<StageNodeId>("light")};
    leaf.attachments.emplace_back(Light{.kind = LightKind::Spot});
    leaf.bindings = {{"light.enabled", "enabled"},         {"light.color", "tint"},
                     {"light.intensity", "intensity"},     {"light.range", "range"},
                     {"light.innerConeAngleDeg", "inner"}, {"light.outerConeAngleDeg", "outer"}};
    Composition composition{component, {leaf}};
    composition.contract.inputs.emplace("enabled",
                                        CompositionInput{{CompositionInputKind::Boolean}, true});
    composition.contract.inputs.emplace(
        "tint", CompositionInput{{CompositionInputKind::Color}, Color{1, 0, 0}});
    for (const auto& [name, value] :
         {std::pair{"intensity", 2.}, {"range", 10.}, {"inner", 10.}, {"outer", 30.}})
        composition.contract.inputs.emplace(
            name, CompositionInput{{CompositionInputKind::Number}, value});
    definitions.compositions.emplace(component, composition);
    StageNode first{.id = id<StageNodeId>("first"), .composition = component};
    first.inputs.emplace("intensity", 4.);
    StageNode second{.id = id<StageNodeId>("second"), .composition = component};
    second.inputs.emplace("enabled", false);
    const auto stage = id<StageId>("stage");
    definitions.stages.emplace(stage, Stage{stage, StageSpace::World3D, {first, second}, {}});
    StageOccurrences occurrences;
    const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           stage};
    REQUIRE(occurrences.recompose(definitions, {mount}));
    const auto& nodes = occurrences.snapshot().stages.front().nodes;
    REQUIRE(nodes.size() == 4);
    const auto& a = std::get<Light>(nodes[1].attachments.front());
    const auto& b = std::get<Light>(nodes[3].attachments.front());
    CHECK(a.intensity == 4);
    CHECK(b.intensity == 2);
    CHECK(a.enabled);
    CHECK_FALSE(b.enabled);
    CHECK(a.color == Color{1, 0, 0});
    CHECK(a.range == 10);
    CHECK(a.inner_cone_angle_deg == 10);
    CHECK(a.outer_cone_angle_deg == 30);
    definitions.compositions.at(component).nodes.front().bindings.emplace("light.groundColor",
                                                                          "tint");
    CHECK_FALSE(occurrences.recompose(definitions, {mount}));
}

TEST_CASE("Composition inputs articulate the slots of each occurrence on their own",
          "[composition][deformation]")
{
    SpatialDefinitions definitions;
    const auto component = id<CompositionId>("face");
    WeightedTransformDeformation slots;
    slots.slots[0].emplace();
    slots.slots[1].emplace().rotation = 4;
    StageNode leaf{.id = id<StageNodeId>("layer"), .grid_mesh = GridMesh{4, 4}};
    leaf.attachments.emplace_back(
        Visual{.source = std::nullopt, .color = Color{1, 1, 1, 1}, .bounds = Rect{0, 0, 9, 9}});
    leaf.attachments.emplace_back(
        Deformation{.behavior = slots, .influence = DeformationInfluence{id<AssetId>("weights")}});
    leaf.bindings = {{"deformation.weightedTransform.r.rotation", "brow"},
                     {"deformation.weightedTransform.g.translation", "jaw"}};
    Composition composition{component, {leaf}};
    composition.contract.inputs.emplace("brow",
                                        CompositionInput{{CompositionInputKind::Number}, 0.});
    composition.contract.inputs.emplace("jaw",
                                        CompositionInput{{CompositionInputKind::Vec2}, Vec2{1, 2}});
    definitions.compositions.emplace(component, composition);
    StageNode first{.id = id<StageNodeId>("first"), .composition = component};
    first.inputs.emplace("brow", 12.);
    StageNode second{.id = id<StageNodeId>("second"), .composition = component};
    second.inputs.emplace("jaw", Vec2{0, 7});
    const auto stage = id<StageId>("stage");
    definitions.stages.emplace(stage, Stage{stage, StageSpace::Canvas2D, {first, second}, {}});
    const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           stage};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {mount}));
    const auto& nodes = occurrences.snapshot().stages.front().nodes;
    REQUIRE(nodes.size() == 4);
    const auto slot = [&](std::size_t node, std::size_t index) {
        return *std::get<WeightedTransformDeformation>(
                    stage_deformation(nodes[node].attachments)->behavior)
                    .slots[index];
    };
    CHECK(slot(1, 0) == WeightedTransformSlot{.rotation = 12});
    CHECK(slot(1, 1) == WeightedTransformSlot{.translation = {1, 2}, .rotation = 4});
    CHECK(slot(3, 0) == WeightedTransformSlot{});
    CHECK(slot(3, 1) == WeightedTransformSlot{.translation = {0, 7}, .rotation = 4});

    definitions.compositions.at(component).nodes.front().bindings = {
        {"deformation.weightedTransform.b.rotation", "brow"}};
    CHECK_FALSE(occurrences.recompose(definitions, {mount}));
}

TEST_CASE("Audio Source bindings are occurrence-local and mounted voices are capped atomically",
          "[composition][spatial-audio]")
{
    SpatialDefinitions definitions;
    const auto component = id<CompositionId>("machine");
    StageNode hum{.id = id<StageNodeId>("hum")};
    hum.attachments.emplace_back(AudioSource{.asset = id<AssetId>("loop")});
    hum.bindings = {{"audioSource.gain", "level"},
                    {"audioSource.pitch", "speed"},
                    {"audioSource.playing", "on"}};
    Composition composition{component, {hum}};
    composition.contract.inputs.emplace("level",
                                        CompositionInput{{CompositionInputKind::Number}, .5});
    composition.contract.inputs.emplace("speed",
                                        CompositionInput{{CompositionInputKind::Number}, 1.});
    composition.contract.inputs.emplace("on",
                                        CompositionInput{{CompositionInputKind::Boolean}, true});
    definitions.compositions.emplace(component, composition);
    const auto mounted = [&](std::size_t count, const char* slot) {
        std::vector<StageNode> nodes;
        for (std::size_t i = 0; i < count; ++i)
            nodes.push_back({.id = StageNodeId::create("m" + std::to_string(i)).value(),
                             .composition = component});
        nodes.front().inputs = {{"level", 0.}, {"speed", 2.}};
        const auto stage = id<StageId>(slot);
        definitions.stages.insert_or_assign(stage, Stage{stage, StageSpace::Canvas2D, nodes, {}});
        return StageMount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                           id<StageMountSlotId>(slot)},
                          stage};
    };
    // The cap counts every mount, and a muted loop still takes a voice.
    const auto first = mounted(16, "first"), second = mounted(16, "second"),
               third = mounted(1, "third");
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {first, second}));
    const auto before = occurrences.snapshot();
    const auto& nodes = before.stages.front().nodes;
    REQUIRE(nodes.size() == 32);
    CHECK(stage_audio_source(nodes[1].attachments)->gain == 0);
    CHECK(stage_audio_source(nodes[1].attachments)->pitch == 2);
    CHECK(stage_audio_source(nodes[3].attachments)->gain == .5f);
    CHECK(stage_audio_source(nodes[3].attachments)->playing);

    // The bound input is the base. A saved override wins until it is cleared.
    {
        auto silent = definitions;
        silent.stages.at(id<StageId>("third")).nodes.front().inputs = {{"on", false}};
        StageOccurrences live;
        const auto bind = [&](const StageAudioOverride& value) {
            REQUIRE(live.recompose(silent, {third}));
            const auto key = live.snapshot().stages.front().nodes[1].key;
            const auto bound = live.bind_desired_audio(
                value.empty() ? StageAudioState{} : StageAudioState{{key, value}});
            return std::pair{bool(bound), *stage_audio_source(
                                              live.snapshot().stages.front().nodes[1].attachments)};
        };
        CHECK_FALSE(bind({}).second.playing);
        const auto occurrence = live.snapshot().stages.front().nodes[1].occurrence;
        const auto overridden =
            bind({.playing = true, .loop_range = compiled::AudioLoopRange{10, 20}});
        CHECK(overridden.first);
        CHECK(overridden.second.playing);
        CHECK(overridden.second.loop_range ==
              compiled::AudioLoopOverride{compiled::AudioLoopRange{10, 20}});
        CHECK_FALSE(bind({.loop_range = compiled::AudioLoopRange{20, 10}}).first);
        CHECK(bind({}).second.loop_range == compiled::AudioLoopOverride{});
        CHECK_FALSE(bind({}).second.playing);
        CHECK(live.snapshot().stages.front().nodes[1].occurrence == occurrence);
    }
    const auto excess = occurrences.recompose(definitions, {first, second, third});
    REQUIRE_FALSE(excess);
    CHECK(excess.error().front().code == "spatial.audio_source_limit");
    CHECK(occurrences.snapshot().stages.size() == 2);
    CHECK(occurrences.snapshot().stages.front().nodes[1].occurrence == nodes[1].occurrence);

    // An audible video takes a voice too. A silent one does not.
    {
        auto videos = definitions;
        StageNode movie{.id = id<StageNodeId>("m0")};
        Visual picture{.source = compiled::VideoVisual{.video = id<AssetId>("movie")}};
        movie.attachments.emplace_back(picture);
        videos.stages.at(id<StageId>("third")).nodes = {movie};
        CHECK(StageOccurrences{}.recompose(videos, {first, second, third}));
        picture.video_audio = VideoAudio{.volume = 0};
        movie.attachments = {picture};
        videos.stages.at(id<StageId>("third")).nodes = {movie};
        CHECK_FALSE(StageOccurrences{}.recompose(videos, {first, second, third}));
    }

    const auto rejected = [&](auto change) {
        auto changed = definitions;
        change(changed.compositions.at(component).nodes.front());
        StageOccurrences fresh;
        return !fresh.recompose(changed, {third});
    };
    CHECK_FALSE(rejected([](StageNode&) {}));
    CHECK(rejected([](StageNode& node) { node.bindings = {{"audioSource.playing", "level"}}; }));
    CHECK(rejected([](StageNode& node) {
        node.attachments.emplace_back(AudioSource{.asset = AssetId::create("loop").value()});
    }));
    CHECK(rejected([](StageNode& node) {
        node.bindings.clear();
        std::get<AudioSource>(node.attachments.front()).pitch = 5;
    }));
    CHECK(rejected([](StageNode& node) {
        node.bindings.clear();
        std::get<AudioSource>(node.attachments.front()).purpose = compiled::AudioPurpose::Music;
    }));
    // Neither mode takes a loop range, and a one-shot takes no playing value.
    const auto mode = [&](AudioSource source, CompositionBindings bindings) {
        return !rejected([&](StageNode& node) {
            node.bindings = std::move(bindings);
            node.attachments = {std::move(source)};
        });
    };
    const AudioSource shot{.asset = id<AssetId>("loop"), .playback = AudioSourcePlayback::OneShot};
    AudioSource drip{.asset = id<AssetId>("loop"),
                     .playback = AudioSourcePlayback::Interval,
                     .pitch_jitter = 12,
                     .min_interval_ms = 1,
                     .max_interval_ms = max_audio_interval_ms};
    CHECK(mode(shot, {}));
    CHECK_FALSE(mode(shot, {{"audioSource.playing", "on"}}));
    CHECK(mode(drip, {{"audioSource.playing", "on"}}));
    drip.loop_range = compiled::FullAudioLoop{};
    CHECK_FALSE(mode(drip, {}));
    drip.loop_range = {};
    drip.max_interval_ms = 0;
    CHECK_FALSE(mode(drip, {}));
    CHECK_FALSE(mode({.asset = id<AssetId>("loop"), .pitch_jitter = 1}, {}));
}

TEST_CASE("Audio Source clip inputs are packaged as choices and mounted one at a time",
          "[composition][spatial-audio]")
{
    const auto component = id<CompositionId>("prop");
    const auto stage = id<StageId>("room");
    const auto first = id<AssetId>("creak"), second = id<AssetId>("bell"),
               outside = id<AssetId>("outside"), picture = id<AssetId>("picture");
    const CompositionAssetKinds kinds{{first, compiled::AssetKind::Audio},
                                      {second, compiled::AssetKind::Audio},
                                      {outside, compiled::AssetKind::Audio},
                                      {picture, compiled::AssetKind::Image}};
    StageNode prop{.id = id<StageNodeId>("prop")};
    // Distance settings of a reusable Composition stay unused on a Canvas.
    prop.attachments.emplace_back(AudioSource{.asset = first,
                                              .playback = AudioSourcePlayback::OneShot,
                                              .attenuation = AcousticAttenuation{},
                                              .cone = AcousticCone{}});
    prop.bindings = {{"audioSource.asset", "clip"}};
    Composition composition{component, {prop}};
    composition.contract.inputs.emplace(
        "clip", CompositionInput{{.kind = CompositionInputKind::Asset,
                                  .allowed_kinds = {compiled::AssetKind::Audio}},
                                 first});
    SpatialDefinitions definitions;
    definitions.compositions.emplace(component, composition);
    definitions.stages.emplace(stage, Stage{stage,
                                            StageSpace::Canvas2D,
                                            {{.id = id<StageNodeId>("a"),
                                              .composition = component,
                                              .inputs = {{"clip", second}}}},
                                            {}});
    const StageMount mount{{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           stage};
    FeatureResources catalog;
    for (const auto& [asset, kind] : kinds)
        catalog.emplace(asset, std::vector<FeatureResource>{});
    const auto graph = FeatureContractGraph::compile(definitions, catalog, {}, {}, &kinds);
    REQUIRE(graph);
    CHECK(graph.value().package_inclusion().resources == std::set<FeatureResource>{first, second});
    CHECK(graph.value().required_features().empty());
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {mount}));
    const auto& nodes = occurrences.snapshot().stages.front().nodes;
    const auto ready = graph.value().mounted_readiness(occurrences.snapshot());
    REQUIRE(ready);
    CHECK(ready.value().resources == std::set<FeatureResource>{second});
    for (const auto& refused : {outside, picture}) {
        const auto swapped = occurrences.prepare_with_composition_inputs(
            definitions, {mount}, {}, {{nodes.front().key, {{"clip", refused}}}});
        REQUIRE(swapped);
        CHECK_FALSE(graph.value().mounted_readiness(swapped.value().snapshot()));
    }
    CHECK(stage_audio_source(nodes[1].attachments)->asset == second);
    CHECK(stage_audio_source(nodes[1].attachments)->playback == AudioSourcePlayback::OneShot);

    auto wrong = definitions;
    wrong.compositions.at(component).contract.inputs.at("clip").type.allowed_kinds.push_back(
        compiled::AssetKind::Image);
    StageOccurrences fresh;
    CHECK_FALSE(fresh.recompose(wrong, {mount}));
}

TEST_CASE("Composition Stage parameter bindings are occurrence-local and descriptor-checked",
          "[composition][compositing]")
{
    SpatialDefinitions definitions;
    const auto component = id<CompositionId>("card");
    StageNode leaf{
        .id = id<StageNodeId>("group"), .flatten = true, .flatten_bounds = Rect{0, 0, 10, 10}};
    leaf.attachments.emplace_back(Compositing{
        .mask = VisualMask{.source = AssetId::create("mask").value(),
                           .coordinates = stage_node_registry::VisualMaskCoordinates::local},
        .emission = Emission{.strength = 3}});
    leaf.bindings = {{"compositing.blurRadius", "blur"},
                     {"compositing.emission.strength", "glow"},
                     {"compositing.emission.tint", "tint"},
                     {"compositing.mask.cutoff", "cut"},
                     {"compositing.mask.offset", "shift"}};
    Composition composition{component, {leaf}};
    composition.contract.inputs.emplace("blur",
                                        CompositionInput{{CompositionInputKind::Number}, 0.});
    composition.contract.inputs.emplace("glow",
                                        CompositionInput{{CompositionInputKind::Number}, 2.});
    composition.contract.inputs.emplace(
        "tint", CompositionInput{{CompositionInputKind::Color}, Color{0, .5f, .25f, 1}});
    composition.contract.inputs.emplace("cut",
                                        CompositionInput{{CompositionInputKind::Number}, .25});
    composition.contract.inputs.emplace("shift",
                                        CompositionInput{{CompositionInputKind::Vec2}, Vec2{1, 2}});
    definitions.compositions.emplace(component, composition);
    StageNode first{.id = id<StageNodeId>("first"), .composition = component};
    first.inputs.emplace("blur", 12.);
    first.inputs.emplace("cut", 0.);
    first.inputs.emplace("glow", 0.);
    first.inputs.emplace("tint", Color{.125f, .25f, .875f, 1});
    StageNode second{.id = id<StageNodeId>("second"), .composition = component};
    const auto stage = id<StageId>("stage");
    definitions.stages.emplace(stage, Stage{stage, StageSpace::Canvas2D, {first, second}, {}});
    StageOccurrences occurrences;
    const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           stage};
    REQUIRE(occurrences.recompose(definitions, {mount}));
    const auto& nodes = occurrences.snapshot().stages.front().nodes;
    REQUIRE(nodes.size() == 4);
    CHECK(stage_blur_radius(nodes[1].attachments) == 12);
    CHECK(stage_blur_radius(nodes[3].attachments) == 0);
    CHECK(stage_visual_mask(nodes[1].attachments)->cutoff == 0);
    CHECK(stage_visual_mask(nodes[3].attachments)->cutoff == .25f);
    CHECK(stage_visual_mask(nodes[3].attachments)->offset == Vec2{1, 2});
    CHECK(stage_compositing(nodes[1].attachments)->emission ==
          Emission{.tint = {.125f, .25f, .875f, 1}, .strength = 0});
    CHECK(stage_compositing(nodes[3].attachments)->emission ==
          Emission{.tint = {0, .5f, .25f, 1}, .strength = 2});
    // An input can change at run time, so even the zero occurrence keeps the capacity.
    CHECK(nodes[1].reserve_blur);
    CHECK(nodes[3].reserve_blur);

    const auto rejected = [&](auto change) {
        auto changed = definitions;
        change(changed);
        StageOccurrences fresh;
        return !fresh.recompose(changed, {mount});
    };
    const auto bind = [&](const char* target, const char* input) {
        return rejected([&](auto& changed) {
            changed.compositions.at(component).nodes.front().bindings.insert_or_assign(target,
                                                                                       input);
        });
    };
    CHECK(bind("compositing.mask.scale", "cut"));
    CHECK(bind("compositing.blendMode", "cut"));
    CHECK(bind("deformation.sway.amplitude", "cut"));
    CHECK(bind("compositing.emission.tint", "glow"));
    CHECK(bind("compositing.emission.strength", "tint"));
    CHECK(rejected([](auto& changed) {
        changed.stages.begin()->second.nodes.front().inputs.insert_or_assign("tint",
                                                                             Color{1, 1, 1, .5f});
    }));
    CHECK(rejected([&](auto& changed) {
        std::get<Compositing>(changed.compositions.at(component).nodes.front().attachments.front())
            .emission.reset();
    }));
    CHECK(rejected([](auto& changed) {
        auto& root = changed.stages.begin()->second.nodes.front();
        root.inputs.insert_or_assign("blur", 65.);
    }));
}

TEST_CASE("Composition morph bindings resolve logical multi-mesh keys per occurrence",
          "[composition][spatial-stage]")
{
    SpatialDefinitions definitions;
    const auto component = id<CompositionId>("face");
    Model model{id<AssetId>("face"), {.scene = 0}, {}, {}};
    model.playback_catalog = ModelPlaybackCatalog{{}, {}, {true, true}};
    model.playback_catalog->morph_channels = {{0, 0}, {1, 0}};
    model.playback_catalog->morph_keys = {{"smile", {{0, 0}, {1, 0}}}};
    StageNode leaf{.id = id<StageNodeId>("model")};
    leaf.attachments.emplace_back(model);
    leaf.bindings = {{"model.morphWeight.smile", "expression"}};
    Composition composition{component, {leaf}};
    composition.contract.inputs.emplace("expression",
                                        CompositionInput{{CompositionInputKind::Number}, .25});
    definitions.compositions.emplace(component, composition);
    StageNode first{.id = id<StageNodeId>("first"), .composition = component};
    first.inputs.emplace("expression", .75);
    StageNode second{.id = id<StageNodeId>("second"), .composition = component};
    const auto stage = id<StageId>("stage");
    definitions.stages.emplace(stage, Stage{stage, StageSpace::World3D, {first, second}, {}});
    const FeatureResources resources{{model.asset, {}}};
    REQUIRE(FeatureContractGraph::compile(definitions, resources));
    const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           stage};
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {mount}));
    const auto& nodes = occurrences.snapshot().stages.front().nodes;
    REQUIRE(nodes.size() == 4);
    CHECK(std::get<Model>(nodes[1].attachments.front()).morph_weights.at("smile") == .75);
    CHECK(std::get<Model>(nodes[3].attachments.front()).morph_weights.at("smile") == .25);
    definitions.compositions.at(component).nodes.front().bindings = {
        {"model.morphWeight.missing", "expression"}};
    CHECK_FALSE(occurrences.recompose(definitions, {mount}));
    CHECK_FALSE(FeatureContractGraph::compile(definitions, resources));
    auto& authored = definitions.compositions.at(component);
    authored.nodes.front().bindings = {{"model.morphWeight.smile", "expression"}};
    authored.contract.inputs.at("expression") = {{CompositionInputKind::Boolean}, true};
    definitions.stages.at(stage).nodes.front().inputs.clear();
    CHECK_FALSE(FeatureContractGraph::compile(definitions, resources));
}

TEST_CASE("Stage Text Composition bindings replace content literally and clamp reveal",
          "[composition][stage-text]")
{
    const auto caption = id<CompositionId>("caption");
    const auto stage_id = id<StageId>("stage");
    const auto normal = id<TextStyleId>("normal");
    const auto accent = id<TextStyleId>("accent");
    StageNode leaf{.id = id<StageNodeId>("label")};
    leaf.attachments.emplace_back(
        StageText{.content = {InlineText{"[b]Authored[/b]"}, TextMarkup::ActiveText},
                  .style = normal,
                  .bounds = {0, 0, 320, 100}});
    leaf.bindings = {
        {"text.style", "style"}, {"text.content", "content"}, {"text.reveal", "reveal"}};
    Composition composition{caption, {leaf}};
    composition.contract.inputs.emplace(
        "style",
        CompositionInput{{CompositionInputKind::TextStyle, {}, {}, {normal, accent}}, normal});
    composition.contract.inputs.emplace(
        "content", CompositionInput{{CompositionInputKind::String},
                                    std::string("[fx=unbundled]Literal[/fx]")});
    composition.contract.inputs.emplace("reveal",
                                        CompositionInput{{CompositionInputKind::Number}, 1.0});
    SpatialDefinitions definitions;
    definitions.compositions.emplace(caption, composition);
    StageNode root{.id = id<StageNodeId>("instance"), .composition = caption};
    root.inputs = {{"style", accent}, {"reveal", -0.5}};
    definitions.stages.emplace(stage_id, Stage{stage_id, StageSpace::Canvas2D, {root}, {}});
    StageOccurrences occurrences;
    const StageMount mount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                            id<StageMountSlotId>("main")},
                           stage_id};
    REQUIRE(occurrences.recompose(definitions, {mount}));
    const auto& nodes = occurrences.snapshot().stages.front().nodes;
    REQUIRE(nodes.size() == 2);
    const auto& text = std::get<StageText>(nodes[1].attachments.front());
    CHECK(text.style == accent);
    CHECK(text.content.markup == TextMarkup::Plain);
    CHECK(std::get<InlineText>(text.content.source).value == "[fx=unbundled]Literal[/fx]");
    CHECK(text.reveal == 0.0);
    CHECK(validate_stage_node(leaf, StageSpace::Canvas2D));
    CHECK(validate_stage_node(leaf, StageSpace::World3D));
    std::get<StageText>(leaf.attachments.front()).pixels_per_meter = 0;
    CHECK_FALSE(validate_stage_node(leaf));
}

TEST_CASE("Composition graph includes declared alternatives but mounts use effective inputs",
          "[composition]")
{
    SpatialDefinitions definitions;
    const auto leaf_id = id<CompositionId>("leaf");
    const auto outer_id = id<CompositionId>("outer");
    const auto stage_id = id<StageId>("stage");
    const auto fallback = id<AssetId>("fallback");
    const auto selected = id<AssetId>("selected");
    const auto alternate = id<AssetId>("alternate");
    const auto unadmitted = id<AssetId>("unadmitted");
    const auto audio = id<AssetId>("audio");
    const CompositionInputType image{.kind = CompositionInputKind::Asset,
                                     .allowed_kinds = {compiled::AssetKind::Image}};
    StageNode leaf{.id = id<StageNodeId>("visual")};
    leaf.attachments.emplace_back(Visual{});
    leaf.bindings.emplace("visual.source", "image");
    Composition inner{leaf_id, {leaf}};
    inner.contract.inputs.emplace("image", CompositionInput{image, fallback});
    definitions.compositions.emplace(leaf_id, inner);
    StageNode nested{.id = id<StageNodeId>("nested"), .composition = leaf_id};
    nested.bindings.emplace("inputs.image", "image");
    Composition outer{outer_id, {nested}};
    outer.contract.inputs.emplace("image", CompositionInput{image, fallback});
    definitions.compositions.emplace(outer_id, outer);
    const auto audio_component = id<CompositionId>("audio-component");
    Composition audio_contract{audio_component, {}};
    audio_contract.contract.inputs.emplace(
        "audio",
        CompositionInput{{CompositionInputKind::Asset, {}, {compiled::AssetKind::Audio}}, audio});
    definitions.compositions.emplace(audio_component, std::move(audio_contract));
    StageNode root{.id = id<StageNodeId>("root"), .composition = outer_id};
    root.inputs.emplace("image", selected);
    definitions.stages.emplace(stage_id, Stage{stage_id, StageSpace::Canvas2D, {root}, {}});
    const FeatureResources catalog{
        {fallback, {}}, {selected, {}}, {alternate, {}}, {unadmitted, {}}, {audio, {}}};
    const CompositionAssetKinds kinds{{fallback, compiled::AssetKind::Image},
                                      {selected, compiled::AssetKind::Image},
                                      {alternate, compiled::AssetKind::Image},
                                      {unadmitted, compiled::AssetKind::Image},
                                      {audio, compiled::AssetKind::Audio}};
    const std::array roots{CompositionOverrideRoot{outer_id, "image", alternate}};
    auto graph =
        FeatureContractGraph::compile(definitions, catalog, {}, roots, &kinds, {alternate});
    REQUIRE(graph);
    CHECK(graph.value().validation().resources.size() == 4);
    CHECK(graph.value().package_inclusion().resources.contains(alternate));
    CHECK(graph.value().required_features().contains("spatial-3d"));
    const std::array predicted{stage_id};
    const auto prefetch = graph.value().speculative_prefetch(predicted);
    REQUIRE(prefetch);
    CHECK(prefetch.value().resources.contains(alternate));
    CHECK(prefetch.value().required_features.contains("spatial-3d"));
    const std::array mounts{
        StageMount{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                    id<StageMountSlotId>("main")},
                   stage_id}};
    const auto mandatory = graph.value().mandatory_readiness(mounts);
    REQUIRE(mandatory);
    CHECK(mandatory.value().resources == std::set<FeatureResource>{selected});
    CHECK(mandatory.value().required_features.empty());
    const auto residency = graph.value().residency(mounts, mounts, {});
    REQUIRE(residency);
    CHECK(residency.value().resources == mandatory.value().resources);
    const std::array<FeatureDependency, 1> demand{stage_id};
    const auto runtime = graph.value().runtime_demand(demand);
    REQUIRE(runtime);
    CHECK(runtime.value().resources == mandatory.value().resources);
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {mounts.front()}));
    const auto previous = occurrences.snapshot();
    auto mounted = graph.value().mounted_readiness(previous);
    REQUIRE(mounted);
    CHECK(mounted.value().resources == std::set<FeatureResource>{selected});
    const auto key = previous.stages.front().nodes.front().key;
    auto candidate = occurrences.prepare_with_composition_inputs(definitions, {mounts.front()}, {},
                                                                 {{key, {{"image", alternate}}}});
    REQUIRE(candidate);
    mounted = graph.value().mounted_readiness(candidate.value().snapshot());
    REQUIRE(mounted);
    CHECK(mounted.value().resources == std::set<FeatureResource>{alternate});
    CHECK(mounted.value().required_features.contains("spatial-3d"));
    CHECK(candidate.value().snapshot().stages.front().nodes.front().occurrence ==
          previous.stages.front().nodes.front().occurrence);
    CHECK(occurrences.snapshot().stages.front().nodes.front().composition_inputs ==
          previous.stages.front().nodes.front().composition_inputs);
    const auto retained = graph.value().mounted_residency(&candidate.value().snapshot(), &previous);
    REQUIRE(retained);
    CHECK(retained.value().resources == std::set<FeatureResource>{selected, alternate});
    const std::array<FeatureDependency, 1> inadmissible{unadmitted};
    CHECK_FALSE(graph.value().runtime_demand(inadmissible));
    candidate = occurrences.prepare_with_composition_inputs(definitions, {mounts.front()}, {},
                                                            {{key, {{"image", unadmitted}}}});
    REQUIRE(candidate);
    const auto rejected = graph.value().mounted_readiness(candidate.value().snapshot());
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "spatial.unadmitted_dependency");
    candidate = occurrences.prepare_with_composition_inputs(definitions, {mounts.front()}, {},
                                                            {{key, {{"image", audio}}}});
    REQUIRE(candidate);
    // A resource declared elsewhere still cannot satisfy the wrong AssetKind.
    CHECK_FALSE(graph.value().mounted_readiness(candidate.value().snapshot()));
    const auto private_key = previous.stages.front().nodes[1].key;
    CHECK_FALSE(occurrences.prepare_with_composition_inputs(
        definitions, {mounts.front()}, {}, {{private_key, {{"image", alternate}}}}));
    CHECK_FALSE(occurrences.prepare_with_composition_inputs(definitions, {mounts.front()}, {},
                                                            {{key, {{"unknown", alternate}}}}));
}

TEST_CASE("Composition binds typed local Visual, Material, transform and Motion fields",
          "[composition]")
{
    using K = CompositionInputKind;
    using M = compiled::MaterialParameterType;
    SpatialDefinitions definitions;
    const auto component = id<CompositionId>("component");
    const auto animation = id<AnimationId>("animation");
    const auto material = id<MaterialId>("material");
    const auto texture = id<AssetId>("texture");
    const auto alternate = id<AssetId>("alternate");
    const auto track_id = id<MotionTrackId>("track");
    definitions.motion_tracks.emplace(
        track_id,
        MotionTrack{
            track_id, 1000, {1000, MotionOscillate{{}, MotionOscillationKind::Vertical, 2, 1000}}});
    StageNode leaf{.id = id<StageNodeId>("leaf")};
    leaf.attachments.emplace_back(Visual{
        std::nullopt, compiled::MaterialApplication{
                          material,
                          {{"strength", M::Float, compiled::MaterialApplicationLiteralSource{0.0}}},
                          {{"overlay", texture}}}});
    leaf.attachments.emplace_back(InputRegion{
        .id = id<InputRegionId>("hit"),
        .shape = Rect{0, 0, 1, 1},
        .signal = CompositionSignalEmission{"clicked",
                                            {{"texture", CompositionInputReference{"texture"}},
                                             {"active", CompositionValue{true}}}}});
    leaf.bindings = {{"transform.position", "position"},
                     {"transform.rotationDeg", "rotation"},
                     {"transform.scale", "scale"},
                     {"transform.pivot", "pivot"},
                     {"visual.source", "animation"},
                     {"visual.tint", "tint"},
                     {"materialApplication.parameters.strength", "strength"},
                     {"materialApplication.textures.overlay", "texture"},
                     {"motion.sway.track", "track"},
                     {"motion.sway.enabled", "enabled"},
                     {"motion.sway.playbackRate", "rate"}};
    // The binding supplies the track, so the entry may omit it.
    leaf.motion = {{.id = id<AmbientMotionEntryId>("sway")}};
    Composition composition{component, {leaf}};
    auto& inputs = composition.contract.inputs;
    inputs.emplace("position", CompositionInput{.type = {K::Vec2},
                                                .default_value = Vec2{1, 2},
                                                .label = "Position",
                                                .group = "Transform",
                                                .min = -10,
                                                .max = 10,
                                                .step = 0.5,
                                                .viewport_handle = true});
    inputs.emplace("rotation", CompositionInput{{K::Vec3}, Vec3{0, 0, 90}});
    inputs.emplace("scale", CompositionInput{{K::Vec2}, Vec2{2, 3}});
    inputs.emplace("pivot", CompositionInput{{K::Vec3}, Vec3{4, 5, 0}});
    inputs.emplace("animation", CompositionInput{{K::Animation}, animation});
    inputs.emplace("material", CompositionInput{{K::Material}, material});
    inputs.emplace("tint", CompositionInput{{K::Color}, std::string("#FF000080")});
    inputs.emplace("strength", CompositionInput{{K::Number}, 0.25});
    inputs.emplace("texture",
                   CompositionInput{{K::Asset, {}, {compiled::AssetKind::Image}}, texture});
    inputs.emplace("track", CompositionInput{{K::MotionTrack}, track_id});
    inputs.emplace("enabled", CompositionInput{{K::Boolean}, true});
    inputs.emplace("rate", CompositionInput{{K::Integer}, std::int64_t{2}});
    inputs.emplace("mode", CompositionInput{{K::Enum, {"day", "night"}}, std::string("day")});
    inputs.emplace("title", CompositionInput{{K::String}, std::string("title")});
    composition.contract.signals.emplace(
        "clicked", CompositionSignal{{"texture", {K::Asset, {}, {compiled::AssetKind::Image}}},
                                     {"active", {K::Boolean}}});
    definitions.compositions.emplace(component, composition);
    StageNode mount{.id = id<StageNodeId>("mount"), .composition = component};
    mount.inputs = {{"position", Vec2{7, 8}}, {"texture", alternate}, {"enabled", false}};
    const auto stage = id<StageId>("stage");
    definitions.stages.emplace(stage, Stage{stage, StageSpace::Canvas2D, {mount}, {}});
    StageMount root{{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                     id<StageMountSlotId>("main")},
                    stage};
    const FeatureResources resources{
        {animation, {}}, {material, {}}, {texture, {}}, {alternate, {}}};
    REQUIRE(FeatureContractGraph::compile(definitions, resources));
    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {root}));
    const auto& mounted = occurrences.snapshot().stages.front().nodes[1];
    CHECK(mounted.authored_transform.position == Vec3{7, 8, 0});
    CHECK(mounted.authored_transform.scale == Vec3{2, 3, 1});
    CHECK(mounted.authored_transform.pivot == Vec3{4, 5, 0});
    CHECK(mounted.authored_transform.rotation == euler_yxz_degrees({0, 0, 90}));
    const auto& visual = std::get<Visual>(mounted.attachments.front());
    REQUIRE(visual.source);
    CHECK(std::get<compiled::AnimationVisual>(*visual.source).animation == animation);
    REQUIRE(visual.color);
    CHECK(*visual.color == Color::from_rgba8(255, 0, 0, 128));
    REQUIRE(visual.material);
    CHECK(std::get<double>(std::get<compiled::MaterialApplicationLiteralSource>(
                               visual.material->parameters.front().source)
                               .value) == 0.25);
    CHECK(visual.material->textures.front().source == alternate);
    REQUIRE(mounted.motion.size() == 1);
    CHECK(mounted.motion.front().id.text() == "sway");
    CHECK(mounted.motion.front().track == MotionTrackRef{MotionTrackRefKind::Record, track_id});
    CHECK_FALSE(mounted.motion.front().enabled);
    CHECK(mounted.motion.front().playback_rate == 2);
    const auto& region = std::get<InputRegion>(mounted.attachments[1]);
    REQUIRE(region.signal);
    CHECK(std::get<AssetId>(std::get<CompositionValue>(region.signal->payload.at("texture"))) ==
          alternate);
    auto& authored = definitions.compositions.at(component);
    for (const auto rate : {0., 64., 65.}) {
        CAPTURE(rate);
        auto mapped = definitions;
        mapped.compositions.at(component).nodes.front().bindings.at("motion.sway.playbackRate") =
            CompositionResponseMapping{"rate", {0, 4}, {1., rate}};
        CHECK(FeatureContractGraph::compile(mapped, resources).has_value() == (rate == 64.));
    }
    // A binding must name an entry of its Node and one of the three fields.
    for (const auto* target : {"motion.track", "motion.enabled", "motion.other.enabled",
                               "motion.sway.phase", "motion..enabled"}) {
        CAPTURE(target);
        const auto bindings = authored.nodes.front().bindings;
        authored.nodes.front().bindings.emplace(target, "enabled");
        const auto unknown = FeatureContractGraph::compile(definitions, resources);
        REQUIRE_FALSE(unknown);
        CHECK(unknown.error().front().code == "composition.binding");
        CHECK(unknown.error().front().json_pointer ==
              "/compositions/0/nodes/0/bindings/" + std::string(target));
        authored.nodes.front().bindings = bindings;
    }
    // A public viewport handle cannot be shared between two properties.
    authored.nodes.front().bindings.insert_or_assign("transform.pivot", "position");
    auto invalid = FeatureContractGraph::compile(definitions, resources);
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error().front().json_pointer == "/compositions/0/inputs/position/viewportHandle");
}

TEST_CASE("Selected standalone Motion Track signals require their Composition contract",
          "[composition]")
{
    SpatialDefinitions definitions;
    const auto component = id<CompositionId>("component");
    const auto regular = id<MotionTrackId>("regular");
    const auto invalid = id<MotionTrackId>("invalid");
    MotionTrack track{
        regular, 1000, {1000, MotionOscillate{{}, MotionOscillationKind::Vertical, 2, 1000}}};
    track.markers.push_back(
        {500,
         "halfway",
         {},
         {},
         CompositionSignalEmission{"finished", {{"value", CompositionInputReference{"value"}}}}});
    CHECK(motion_track_has_routable_markers(track));
    const auto crossings = collect_motion_marker_crossings(track, 0, 500, false);
    REQUIRE(crossings.size() == 1);
    CHECK(crossings.front().marker.composition_signal == track.markers.front().composition_signal);
    definitions.motion_tracks.emplace(regular, track);
    track.id = invalid;
    track.markers.front().composition_signal->name = "unknown";
    definitions.motion_tracks.emplace(invalid, track);
    StageNode node{.id = id<StageNodeId>("body")};
    node.motion = {{.id = id<AmbientMotionEntryId>("sway")}};
    node.bindings.emplace("motion.sway.track", "motion");
    Composition composition{component, {node}};
    composition.contract.inputs.emplace(
        "motion", CompositionInput{{CompositionInputKind::MotionTrack}, regular});
    composition.contract.inputs.emplace("value",
                                        CompositionInput{{CompositionInputKind::Boolean}, true});
    composition.contract.signals.emplace(
        "finished", CompositionSignal{{"value", {CompositionInputKind::Boolean}}});
    definitions.compositions.emplace(component, composition);
    REQUIRE(FeatureContractGraph::compile(definitions, {}));
    const std::array roots{CompositionOverrideRoot{component, "motion", invalid}};
    auto rejected = FeatureContractGraph::compile(definitions, {}, {}, roots);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().json_pointer == "/motionTracks/0/markers/0/signal/name");
    const auto stage_id = id<StageId>("stage");
    StageNode outside{.id = id<StageNodeId>("outside")};
    outside.motion = {{.id = id<AmbientMotionEntryId>("sway"),
                       .track = MotionTrackRef{MotionTrackRefKind::Record, regular}}};
    definitions.stages.emplace(stage_id, Stage{stage_id, StageSpace::Canvas2D, {outside}, {}});
    rejected = FeatureContractGraph::compile(definitions, {});
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "composition.signal_owner");
}

TEST_CASE("Composition signal payloads resolve public inputs and reject missing fields",
          "[composition]")
{
    CompositionContract contract;
    contract.inputs.emplace(
        "name", CompositionInput{{CompositionInputKind::String}, std::string("default")});
    contract.signals.emplace("selected",
                             CompositionSignal{{"name", {CompositionInputKind::String}}});
    auto inputs = resolve_composition_inputs(contract, {{"name", std::string("selected")}});
    REQUIRE(inputs);
    CompositionSignalEmission signal{"selected", {{"name", CompositionInputReference{"name"}}}};
    const auto payload = resolve_composition_signal(contract, inputs.value(), signal, "/signal");
    REQUIRE(payload);
    CHECK(std::get<std::string>(payload.value().at("name")) == "selected");
    signal.payload.clear();
    auto invalid = resolve_composition_signal(contract, inputs.value(), signal, "/signal");
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error().front().json_pointer == "/signal/payload/name");
}

TEST_CASE("Composition forwarding respects the exact spatial expansion limits", "[composition]")
{
    SpatialDefinitions definitions;
    const auto stage_id = id<StageId>("limits");
    const auto root_id = id<StageNodeId>("root");
    Stage stage{stage_id, StageSpace::Canvas2D, {}, {}};
    SECTION("Sixteen nested instances are valid; seventeen are not")
    {
        const auto build = [&](std::size_t count) {
            definitions.compositions.clear();
            for (std::size_t i = 0; i < count; ++i) {
                const auto key = CompositionId::create("component-" + std::to_string(i)).value();
                StageNode node{.id = root_id};
                if (i + 1 < count) {
                    node.composition =
                        CompositionId::create("component-" + std::to_string(i + 1)).value();
                    node.bindings.emplace("inputs.shown", "shown");
                } else {
                    node.bindings.emplace("visible", "shown");
                }
                Composition composition{key, {std::move(node)}};
                composition.contract.inputs.emplace(
                    "shown", CompositionInput{{CompositionInputKind::Boolean}, true});
                definitions.compositions.emplace(key, std::move(composition));
            }
            StageNode root{.id = root_id, .composition = id<CompositionId>("component-0")};
            root.inputs.emplace("shown", false);
            stage.nodes = {std::move(root)};
        };
        build(max_composition_depth);
        CHECK(validate_stage_definition(definitions, stage));
        build(max_composition_depth + 1);
        const auto rejected = validate_stage_definition(definitions, stage);
        REQUIRE_FALSE(rejected);
        CHECK(rejected.error().front().code == "spatial.composition_depth");
    }
    SECTION("Root counts as level one")
    {
        StageNode node{.id = root_id};
        for (std::size_t i = 1; i < max_stage_node_depth; ++i) {
            StageNode parent{.id = root_id};
            parent.children.push_back(std::move(node));
            node = std::move(parent);
        }
        stage.nodes.push_back(std::move(node));
        CHECK(validate_stage_definition(definitions, stage));
        StageNode parent{.id = root_id};
        parent.children = std::move(stage.nodes);
        stage.nodes.push_back(std::move(parent));
        const auto rejected = validate_stage_definition(definitions, stage);
        REQUIRE_FALSE(rejected);
        CHECK(rejected.error().front().code == "spatial.node_depth");
    }
    SECTION("Mount nodes count toward the expanded node budget")
    {
        const auto component = id<CompositionId>("component");
        Composition leaf{component, {}};
        for (std::size_t i = 0; i < 255; ++i)
            leaf.nodes.push_back(
                StageNode{.id = StageNodeId::create("leaf-" + std::to_string(i)).value()});
        definitions.compositions.emplace(component, std::move(leaf));
        for (std::size_t i = 0; i < max_expanded_stage_nodes / 256; ++i)
            stage.nodes.push_back(
                StageNode{.id = StageNodeId::create("mount-" + std::to_string(i)).value(),
                          .composition = component});
        CHECK(validate_stage_definition(definitions, stage));
        stage.nodes.push_back(StageNode{.id = root_id});
        const auto rejected = validate_stage_definition(definitions, stage);
        REQUIRE_FALSE(rejected);
        CHECK(rejected.error().front().code == "spatial.node_limit");
    }
}

TEST_CASE("CompositionContract validates surface export declarations", "[composition]")
{
    CompositionContract contract;
    contract.surfaces.emplace("water", CompositionSurfaceExport{.node = {id<StageNodeId>("sim")}});
    contract.surfaces.emplace("nested", CompositionSurfaceExport{.node = {id<StageNodeId>("child")},
                                                                 .export_name = "water"});
    CHECK(validate_composition_contract(contract));

    {
        auto bad = contract;
        bad.surfaces.emplace("bad/name",
                             CompositionSurfaceExport{.node = {id<StageNodeId>("sim")}});
        const auto res = validate_composition_contract(bad);
        REQUIRE_FALSE(res);
        CHECK(res.error().front().code == "composition.contract");
    }
    {
        auto bad = contract;
        bad.surfaces.emplace("empty", CompositionSurfaceExport{.node = {}});
        const auto res = validate_composition_contract(bad);
        REQUIRE_FALSE(res);
        CHECK(res.error().front().code == "composition.contract");
    }
    {
        auto bad = contract;
        bad.surfaces.emplace(
            "bad-child",
            CompositionSurfaceExport{.node = {id<StageNodeId>("child")}, .export_name = "a.b"});
        const auto res = validate_composition_contract(bad);
        REQUIRE_FALSE(res);
        CHECK(res.error().front().code == "composition.contract");
    }
}

TEST_CASE("Response Mapping evaluates clamping, inversion, curves and linear-light color",
          "[composition]")
{
    CompositionInputType number_type{.kind = CompositionInputKind::Number};
    CompositionInputType int_type{.kind = CompositionInputKind::Integer};
    CompositionInputType bool_type{.kind = CompositionInputKind::Boolean};

    CompositionResponseMapping numeric{.input = "wind", .from = {0.0, 10.0}, .to = {2.0, 14.0}};
    REQUIRE(validate_response_mapping(numeric, number_type));
    REQUIRE(validate_response_mapping(numeric, int_type));
    CHECK_FALSE(validate_response_mapping(numeric, bool_type));
    CHECK(std::get<double>(*evaluate_response_mapping(numeric, -5.0)) == 2.0);
    CHECK(std::get<double>(*evaluate_response_mapping(numeric, 5.0)) == 8.0);
    CHECK(std::get<double>(*evaluate_response_mapping(numeric, 20.0)) == 14.0);
    CHECK(std::get<double>(*evaluate_response_mapping(numeric, std::int64_t{5})) == 8.0);

    // Inverted output range is valid; inverted input range is rejected.
    CompositionResponseMapping inverted{.input = "rain", .from = {0.0, 1.0}, .to = {1.0, 0.0}};
    REQUIRE(validate_response_mapping(inverted, number_type));
    CHECK(std::get<double>(*evaluate_response_mapping(inverted, 0.25)) == 0.75);
    CompositionResponseMapping bad_from{.input = "rain", .from = {1.0, 0.0}, .to = {0.0, 1.0}};
    CHECK_FALSE(validate_response_mapping(bad_from, number_type));
    bad_from.from = {1.0, 1.0};
    CHECK_FALSE(validate_response_mapping(bad_from, number_type));

    // Curve output is clamped to [0, 1].
    CompositionResponseMapping curved{
        .input = "gust",
        .from = {0.0, 1.0},
        .to = {0.0, 10.0},
        .curve = MaterialCurveValue{.stops = {{0.0, -0.5, MaterialCurveMode::Linear},
                                              {0.5, 1.5, MaterialCurveMode::Linear},
                                              {1.0, 0.5, MaterialCurveMode::Linear}}}};
    REQUIRE(validate_response_mapping(curved, number_type));
    CHECK(std::get<double>(*evaluate_response_mapping(curved, 0.0)) == 0.0);
    CHECK(std::get<double>(*evaluate_response_mapping(curved, 0.5)) == 10.0);
    CHECK(std::get<double>(*evaluate_response_mapping(curved, 1.0)) == 5.0);

    // Colors blend in linear light (midpoint of #000000 and #ffffff is ~0.735357 sRGB).
    CompositionResponseMapping color_map{
        .input = "time",
        .from = {0.0, 1.0},
        .to = {Color{0.0f, 0.0f, 0.0f, 1.0f}, Color{1.0f, 1.0f, 1.0f, 1.0f}}};
    REQUIRE(validate_response_mapping(color_map, number_type));
    const auto mid = std::get<Color>(*evaluate_response_mapping(color_map, 0.5));
    CHECK(mid.r > 0.73f);
    CHECK(mid.r < 0.74f);
    CHECK(mid.a == 1.0f);
}

TEST_CASE("Response Mapping rejects zero-crossing scale, bad target ranges and translucent lights",
          "[composition]")
{
    const auto comp_id = id<CompositionId>("rig");
    const auto inner_id = id<CompositionId>("inner");
    const auto node_id = id<StageNodeId>("item");

    SECTION("Scale mapping cannot cross or touch zero")
    {
        Composition comp{comp_id, {}};
        comp.contract.inputs.emplace(
            "s", CompositionInput{.type = {CompositionInputKind::Number}, .default_value = 0.5});
        StageNode node{.id = node_id};
        node.bindings.emplace(
            "transform.scale",
            CompositionResponseMapping{
                .input = "s", .from = {0.0, 1.0}, .to = {Vec2{-1.0f, 1.0f}, Vec2{1.0f, 1.0f}}});
        comp.nodes.push_back(std::move(node));
        SpatialDefinitions defs;
        defs.compositions.emplace(comp_id, comp);
        CHECK_FALSE(validate_composition_definition(defs, comp));

        // Same positive sign succeeds.
        defs.compositions.at(comp_id).nodes.front().bindings.at("transform.scale") =
            CompositionResponseMapping{
                .input = "s", .from = {0.0, 1.0}, .to = {Vec2{0.5f, 0.5f}, Vec2{2.0f, 2.0f}}};
        CHECK(validate_composition_definition(defs, defs.compositions.at(comp_id)));
    }

    SECTION("Translucent color is rejected for Light directly and through nesting")
    {
        Composition inner{inner_id, {}};
        inner.contract.inputs.emplace("tint",
                                      CompositionInput{.type = {CompositionInputKind::Color},
                                                       .default_value = Color{1, 1, 1, 1}});
        StageNode lamp{.id = id<StageNodeId>("lamp")};
        lamp.attachments.push_back(Light{.kind = LightKind::Point});
        lamp.bindings.emplace("light.color", "tint");
        inner.nodes.push_back(std::move(lamp));

        Composition outer{comp_id, {}};
        outer.contract.inputs.emplace(
            "mood", CompositionInput{.type = {CompositionInputKind::Number}, .default_value = 0.0});
        StageNode mount{.id = id<StageNodeId>("mount"), .composition = inner_id};
        // Even though mood=0.0 evaluates to opaque white, endpoint 1 has alpha 0.5.
        mount.bindings.emplace("inputs.tint",
                               CompositionResponseMapping{.input = "mood",
                                                          .from = {0.0, 1.0},
                                                          .to = {Color{1.0f, 1.0f, 1.0f, 1.0f},
                                                                 Color{1.0f, 0.5f, 0.0f, 0.5f}}});
        outer.nodes.push_back(std::move(mount));

        SpatialDefinitions defs;
        defs.compositions.emplace(inner_id, inner);
        defs.compositions.emplace(comp_id, outer);
        const auto rejected = validate_composition_definition(defs, outer);
        REQUIRE_FALSE(rejected);
        CHECK(rejected.error().front().code == "composition.binding");

        // Opaque endpoints succeed through nesting.
        defs.compositions.at(comp_id).nodes.front().bindings.at("inputs.tint") =
            CompositionResponseMapping{
                .input = "mood",
                .from = {0.0, 1.0},
                .to = {Color{1.0f, 1.0f, 1.0f, 1.0f}, Color{1.0f, 0.5f, 0.0f, 1.0f}}};
        CHECK(validate_composition_definition(defs, defs.compositions.at(comp_id)));
    }

    SECTION("Both endpoints are checked against target legal range")
    {
        Composition comp{comp_id, {}};
        comp.contract.inputs.emplace(
            "k", CompositionInput{.type = {CompositionInputKind::Number}, .default_value = 0.0});
        StageNode text_node{.id = id<StageNodeId>("label")};
        text_node.attachments.push_back(
            StageText{.content = TextContent{InlineText{"Hi"}, TextMarkup::Plain},
                      .style = id<TextStyleId>("body")});
        text_node.bindings.emplace(
            "text.reveal",
            CompositionResponseMapping{.input = "k", .from = {0.0, 1.0}, .to = {0.0, 1.5}});
        comp.nodes.push_back(std::move(text_node));
        SpatialDefinitions defs;
        defs.compositions.emplace(comp_id, comp);
        CHECK_FALSE(validate_composition_definition(defs, comp));
    }

    SECTION("Integer and boolean targets reject Response Mapping")
    {
        Composition comp{comp_id, {}};
        comp.contract.inputs.emplace(
            "k", CompositionInput{.type = {CompositionInputKind::Number}, .default_value = 0.0});
        StageNode node{.id = id<StageNodeId>("n")};
        node.bindings.emplace("visible", CompositionResponseMapping{
                                             .input = "k", .from = {0.0, 1.0}, .to = {0.0, 1.0}});
        comp.nodes.push_back(std::move(node));
        SpatialDefinitions defs;
        defs.compositions.emplace(comp_id, comp);
        CHECK_FALSE(validate_composition_definition(defs, comp));
    }
}

namespace {
MotionTrack input_track(const char* name, const char* input, MotionValue from, MotionValue to,
                        MotionBlend blend = MotionBlend::Replace, StageNodePath target = {})
{
    return {
        .id = id<MotionTrackId>(name),
        .duration_ms = 1000,
        .root = {1000, MotionKeyframes{{std::move(target), MotionProperty::CompositionInput, input},
                                       {{0, std::move(from)}, {1000, std::move(to)}}}},
        .loop = MotionTrackLoop::Loop,
        .blend = blend};
}

CompositionInput input(CompositionInputKind kind, CompositionValue value)
{
    return {.type = {kind}, .default_value = std::move(value)};
}

// Stage mounts `a` and `b` show `outer`, whose `child` mount shows `inner`.
SpatialDefinitions nested_input_definitions()
{
    SpatialDefinitions definitions;
    const auto inner = id<CompositionId>("inner");
    const auto outer = id<CompositionId>("outer");
    StageNode group{
        .id = id<StageNodeId>("group"), .flatten = true, .flatten_bounds = Rect{0, 0, 10, 10}};
    group.attachments.emplace_back(Compositing{.emission = Emission{.strength = 1}});
    group.bindings = {{"compositing.blurRadius", "level"}, {"compositing.emission.tint", "glow"}};
    Composition leaf{inner, {group}};
    leaf.contract.inputs.emplace("level", input(CompositionInputKind::Number, 0.));
    leaf.contract.inputs.emplace("glow", input(CompositionInputKind::Color, Color{1, 1, 1, 1}));
    definitions.compositions.emplace(inner, leaf);

    StageNode child{.id = id<StageNodeId>("child"), .composition = inner};
    child.bindings = {{"inputs.level", CompositionResponseMapping{"amount", {0, 1}, {0., 100.}}},
                      {"inputs.glow", "glow"},
                      {"transform.position", "offset"}};
    Composition parent{outer, {child}};
    parent.contract.inputs.emplace("amount", input(CompositionInputKind::Number, 0.));
    parent.contract.inputs.emplace("glow", input(CompositionInputKind::Color, Color{1, 1, 1, 1}));
    parent.contract.inputs.emplace("offset", input(CompositionInputKind::Vec2, Vec2{}));
    definitions.compositions.emplace(outer, parent);

    StageNode a{.id = id<StageNodeId>("a"), .composition = outer};
    StageNode b{.id = id<StageNodeId>("b"), .composition = outer};
    const auto stage = id<StageId>("stage");
    definitions.stages.emplace(stage, Stage{stage, StageSpace::Canvas2D, {a, b}, {}});
    return definitions;
}

AmbientMotionEntry entry(const char* name, MotionTrackRefKind kind = MotionTrackRefKind::Inline)
{
    return {.id = id<AmbientMotionEntryId>(name),
            .track = MotionTrackRef{kind, id<MotionTrackId>(name)}};
}

StageMount shell_mount()
{
    return {{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
             id<StageMountSlotId>("main")},
            id<StageId>("stage")};
}

std::string first_code(const Result<void, Diagnostics>& result)
{
    return result ? "" : result.error().front().code;
}
} // namespace

TEST_CASE("Animated inputs follow the layer order through nested mounts and leave siblings alone",
          "[composition][motion]")
{
    auto definitions = nested_input_definitions();
    auto& stage = definitions.stages.begin()->second;
    stage.motion_tracks = {
        input_track("replace", "amount", 0., 1.),
        input_track("extra", "amount", .1, .1, MotionBlend::Additive),
        input_track("move", "offset", std::array<double, 2>{0, 0}, std::array<double, 2>{10, 20})};
    stage.nodes[0].motion = {entry("extra"), entry("replace"), entry("move")};
    REQUIRE(validate_stage_definition(definitions, stage));

    StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {shell_mount()}));
    const auto& snapshot = occurrences.snapshot();
    const auto& mounted = snapshot.stages.front();
    REQUIRE(mounted.nodes.size() == 6);
    const auto blur = [&](std::size_t node, const StageEvaluationSamples& samples) {
        const auto values = evaluate_stage_parameters(mounted.nodes[node], samples);
        const auto found = values.find(stage_blur_parameter);
        return found == values.end() ? -1. : std::get<double>(found->second);
    };
    // The mapping reaches 100, but the parameter stops at its maximum of 64.
    for (const auto& [time, expected] : {std::pair{250., 35.}, {250., 35.}, {900., 64.}}) {
        auto sampled = sample_static_stage_motion(snapshot, mounted, time);
        REQUIRE(sampled);
        CHECK(std::abs(blur(2, sampled.value().eval) - expected) < 1e-3);
        CHECK(blur(5, sampled.value().eval) == -1.);
        // A finite cue sits between the replace and additive tracks.
        const auto finite = prepare_motion_track(input_track("finite", "amount", .2, .2));
        REQUIRE(finite);
        const auto value = finite.value().sample_at(0);
        REQUIRE(value);
        accumulate_motion_track_sample(mounted, mounted.nodes[0].occurrence,
                                       MotionTrackRefKind::Record, value.value(), true,
                                       sampled.value());
        resolve_stage_input_motion(mounted, sampled.value());
        CHECK(std::abs(blur(2, sampled.value().eval) - 30.) < 1e-3);
    }

    // Picking samples the same transforms as the picture.
    LogicalStageMotionTimeline timeline;
    timeline.reconcile(&snapshot, {});
    const auto logical =
        timeline.sample(snapshot, {.gameplay_time = std::chrono::milliseconds{500}});
    REQUIRE(logical);
    const auto evaluated = evaluate_stage(mounted, {}, logical.value());
    REQUIRE(evaluated);
    CHECK(evaluated.value()[1].transform.local.position == Vec3{5, 10, 0});
    CHECK(evaluated.value()[4].transform.local.position == Vec3{});
    // A saved Node transform still hides the bound value.
    const auto saved = evaluate_stage(
        mounted, {{mounted.nodes[1].key, TransformOverride{.position = Vec3{7, 7, 0}}}},
        logical.value());
    REQUIRE(saved);
    CHECK(saved.value()[1].transform.local.position == Vec3{7, 7, 0});
    // Any binding to the blur reserves its whole range.
    const auto writers = stage_blur_writers(snapshot, mounted);
    REQUIRE(writers);
    CHECK(writers.value().contains(mounted.nodes[2].occurrence));
}

TEST_CASE("Input tracks reject bad targets, playback rates and translucent opaque colors",
          "[composition][motion]")
{
    using Rgba = compiled::MaterialColorValue;
    auto definitions = nested_input_definitions();
    auto& stage = definitions.stages.begin()->second;
    const auto validate = [&](MotionTrack track) {
        stage.motion_tracks = {std::move(track)};
        stage.nodes[0].motion = {entry("track")};
        return validate_stage_definition(definitions, stage);
    };
    CHECK(validate(input_track("track", "glow", Rgba{1, 0, 0, 1}, Rgba{0, 1, 0, 1})));
    CHECK(first_code(validate(input_track("track", "glow", Rgba{1, 0, 0, 1}, Rgba{0, 1, 0, .5}))) ==
          "motion.input_translucent");
    CHECK(first_code(validate(input_track("track", "missing", 0., 1.))) == "motion.input_target");
    CHECK(first_code(validate(input_track("track", "glow", 0., 1.))) == "motion.input_target");

    // Inside `outer`, a track can reach the input of `child` but not one of `outer` itself.
    auto& outer = definitions.compositions.at(id<CompositionId>("outer"));
    outer.motion_tracks = {input_track("own", "amount", 0., 1.)};
    outer.nodes[0].motion = {entry("own")};
    CHECK(first_code(validate_composition_definition(definitions, outer)) == "motion.input_target");
    outer.motion_tracks = {input_track("own", "level", 0., 1.)};
    CHECK(validate_composition_definition(definitions, outer));
    const auto warnings = hidden_binding_diagnostics(definitions);
    REQUIRE(warnings.size() == 1);
    CHECK(warnings[0].code == "motion.binding_hidden");
    CHECK(warnings[0].severity == ErrorSeverity::Warning);
    CHECK(warnings[0].json_pointer.ends_with("/nodes/0/bindings/inputs.level"));
    outer.nodes[0].motion.clear();
    CHECK(hidden_binding_diagnostics(definitions).empty());

    // The rate is reached through the nested mount.
    auto& inner = definitions.compositions.at(id<CompositionId>("inner"));
    inner.motion_tracks = {input_track("spin", "x", 0., 1.)};
    inner.motion_tracks[0].root.body =
        MotionKeyframes{{{}, MotionProperty::Opacity, {}}, {{0, 1.}}};
    inner.nodes[0].motion = {entry("spin")};
    inner.nodes[0].bindings.emplace("motion.spin.playbackRate", "level");
    outer.nodes[0].bindings.insert_or_assign("inputs.level", "amount");
    outer.contract.inputs.at("amount").default_value = 1.;
    inner.contract.inputs.at("level").default_value = 1.;
    stage.motion_tracks.clear();
    stage.nodes[0].motion.clear();
    REQUIRE(validate_stage_definition(definitions, stage));
    // A Scene cue may play an inline track that no entry binds.
    stage.motion_tracks = {
        input_track("cue", "amount", 1., 2., MotionBlend::Replace, {id<StageNodeId>("a")})};
    CHECK(first_code(validate_stage_definition(definitions, stage)) ==
          "motion.input_playback_rate");
    const auto rejected = validate(input_track("track", "amount", 1., 2.));
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "motion.input_playback_rate");
    CHECK(rejected.error().front().json_pointer.ends_with(
        "/nodes/0/bindings/motion.spin.playbackRate"));
}
