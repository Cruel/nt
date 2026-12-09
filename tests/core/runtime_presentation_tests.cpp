#include "../support/json_test_utils.hpp"
#include <noveltea/core/compiled_project_codec.hpp>
#include <noveltea/core/feature_contract_graph.hpp>
#include <noveltea/core/flow_executor.hpp>
#include <noveltea/core/layout_policies.hpp>
#include <noveltea/core/message_realization.hpp>
#include <noveltea/core/property_resolver.hpp>
#include <noveltea/presentation/presentation_operation_requests.hpp>
#include <noveltea/presentation/room_presentation.hpp>
#include <noveltea/presentation/room_stage_projection.hpp>
#include <noveltea/presentation/runtime_presentation.hpp>
#include <noveltea/presentation/runtime_presentation_model.hpp>
#include <noveltea/core/session_state.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include <tuple>
#include <type_traits>

using namespace noveltea::core;
namespace compiled = noveltea::core::compiled;
using noveltea::runtime::RuntimeWorld;

namespace {
template<class Id> Id id(const char* value) { return std::move(Id::create(value)).value(); }

std::string resolve_text(const CompiledProject& project, const TextSource& source)
{
    return std::visit(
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
        source);
}

CompiledProject fixture()
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json");
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)), {});
    auto document = nlohmann::json::parse(source);
    auto& rooms = document["definitions"]["rooms"];
    auto start = std::find_if(rooms.begin(), rooms.end(),
                              [](const nlohmann::json& value) { return value["id"] == "start"; });
    REQUIRE(start != rooms.end());
    (*start)["cast"] =
        nlohmann::json::array({{{"id", "hero-cast"},
                                {"character", {{"kind", "character"}, {"id", "hero"}}},
                                {"condition", {{"kind", "always"}}},
                                {"placementId", "key-placement"},
                                {"profileId", nullptr},
                                {"poseId", nullptr},
                                {"expressionId", nullptr},
                                {"appearanceId", nullptr},
                                {"idleId", nullptr},
                                {"visible", true},
                                {"order", 1024}}});
    auto decoded = decode_compiled_project(document, "scene-program.json");
    REQUIRE(decoded);
    return std::move(decoded).value();
}

CompiledProject animation_room_fixture()
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json");
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)), {});
    auto document = nlohmann::json::parse(source);
    nlohmann::json animation;
    animation["id"] = "rain";
    animation["canvas"] = {{"width", 64}, {"height", 32}};
    animation["defaultMotionId"] = "fall";
    nlohmann::json motion;
    motion["id"] = "fall";
    motion["kind"] = "sprite-sequence";
    motion["markers"] = nlohmann::json::array({{{"id", "settled"}, {"timeMs", 75}}});
    motion["frames"] = nlohmann::json::array(
        {{{"image", {{"kind", "asset"}, {"id", "image-main"}}}, {"durationMs", 75}},
         {{"image", {{"kind", "asset"}, {"id", "image-main"}}}, {"durationMs", 125}}});
    auto still = motion;
    still["id"] = "still";
    still["markers"] = nlohmann::json::array();
    still["frames"] = nlohmann::json::array(
        {{{"image", {{"kind", "asset"}, {"id", "image-main"}}}, {"durationMs", 100}}});
    animation["motions"] = nlohmann::json::array({std::move(motion), std::move(still)});
    document["resources"]["animations"] = nlohmann::json::array({std::move(animation)});
    auto& rooms = document["definitions"]["rooms"];
    auto start = std::find_if(rooms.begin(), rooms.end(),
                              [](const nlohmann::json& value) { return value["id"] == "start"; });
    REQUIRE(start != rooms.end());
    nlohmann::json environment;
    environment["id"] = "rain";
    environment["condition"] = {{"kind", "always"}};
    environment["visual"] = {{"kind", "animation"},
                             {"animation", {{"kind", "animation"}, {"id", "rain"}}},
                             {"motionId", nullptr}};
    environment["visual"]["playback"] = nullptr;
    environment["material"] = {{"kind", "material"}, {"id", "sprite-material"}};
    environment["materialParameters"] = nlohmann::json::array();
    environment["materialTextures"] = nlohmann::json::array();
    environment["bounds"] = {{"x", 0.0}, {"y", 0.0}, {"width", 1.0}, {"height", 1.0}};
    environment["plane"] = "world-overlay";
    environment["order"] = 4;
    environment["clock"] = "unscaled-presentation";
    environment["scrollPerSecond"] = {{"x", 0.0}, {"y", 0.0}};
    environment["opacity"] = 0.8;
    environment["visible"] = true;
    (*start)["environments"] = nlohmann::json::array({std::move(environment)});
    auto* key =
        noveltea::test_support::json_object_by_id(document["definitions"]["interactables"], "key");
    REQUIRE(key != nullptr);
    (*key)["presentation"]["visual"] = {{"kind", "animation"},
                                        {"animation", {{"kind", "animation"}, {"id", "rain"}}},
                                        {"motionId", nullptr}};
    (*key)["presentation"]["visual"]["playback"] = nullptr;
    (*key)["presentation"]["inputRegions"] =
        nlohmann::json::array({{{"id", "alpha"},
                                {"label", "Key"},
                                {"condition", {{"kind", "always"}}},
                                {"inputOrder", 0},
                                {"highlight", {{"kind", "none"}}},
                                {"target", {{"kind", "owner"}}},
                                {"cursor", nullptr},
                                {"sampleVisualAlpha", true},
                                {"shape",
                                 {{"kind", "rect"},
                                  {"bounds", {{"x", 0}, {"y", 0}, {"width", 1}, {"height", 1}}},
                                  {"motionTracks", nlohmann::json::array()}}}}});
    auto decoded = decode_compiled_project(document, "animation-room.json");
    REQUIRE(decoded);
    return std::move(decoded).value();
}

CompiledProject staged_scene_fixture()
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json");
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)), {});
    auto document = nlohmann::json::parse(source);
    auto& scenes = document["definitions"]["scenes"];
    auto opening = std::find_if(scenes.begin(), scenes.end(), [](const nlohmann::json& value) {
        return value["id"] == "opening";
    });
    REQUIRE(opening != scenes.end());
    (*opening)["stage"] = {
        {"kind", "staged-room"},
        {"room", {{"kind", "room"}, {"id", "hall"}}},
    };
    auto decoded = decode_compiled_project(document, "staged-scene-program.json");
    REQUIRE(decoded);
    return std::move(decoded).value();
}

CompiledProject focus_fixture()
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json");
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)), {});
    auto document = nlohmann::json::parse(source);
    auto& rooms = document["definitions"]["rooms"];
    auto start = std::find_if(rooms.begin(), rooms.end(),
                              [](const nlohmann::json& value) { return value["id"] == "start"; });
    REQUIRE(start != rooms.end());
    (*start)["anchors"] = nlohmann::json::array(
        {{{"id", "desk"}, {"bounds", {{"x", 0.5}, {"y", 0.1}, {"width", 0.2}, {"height", 0.3}}}}});
    auto decoded = decode_compiled_project(document, "scene-program-focus.json");
    REQUIRE(decoded);
    return std::move(decoded).value();
}

CompiledProject hotspot_fixture(bool inert_targets = false)
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/interaction-program.json");
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)), {});
    auto document = nlohmann::json::parse(source);
    if (inert_targets) {
        auto room = std::ranges::find_if(document["definitions"]["rooms"],
                                         [](const auto& value) { return value["id"] == "start"; });
        REQUIRE(room != document["definitions"]["rooms"].end());
        auto room_hotspot = std::ranges::find_if(
            (*room)["hotspots"], [](const auto& value) { return value["id"] == "inspect-door"; });
        REQUIRE(room_hotspot != (*room)["hotspots"].end());
        (*room_hotspot)["target"] = {{"kind", "none"}};

        auto interactable =
            std::ranges::find_if(document["definitions"]["interactables"],
                                 [](const auto& value) { return value["id"] == "key"; });
        REQUIRE(interactable != document["definitions"]["interactables"].end());
        (*interactable)["presentation"]["inputRegions"][0]["target"] = {{"kind", "none"}};
    }
    auto decoded = decode_compiled_project(document, "interaction-program.json");
    REQUIRE(decoded);
    return std::move(decoded).value();
}

CompiledProject scoped_material_fixture()
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/interaction-program.json");
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)), {});
    auto document = nlohmann::json::parse(source);

    auto material =
        std::ranges::find_if(document["resources"]["materialInterfaces"],
                             [](const auto& value) { return value["id"] == "sprite-material"; });
    REQUIRE(material != document["resources"]["materialInterfaces"].end());
    (*material)["parameters"] = nlohmann::json::array(
        {{{"name", "u_amount"}, {"type", "float"}, {"rendererBinding", nullptr}},
         {{"name", "u_definition"}, {"type", "float"}, {"rendererBinding", nullptr}},
         {{"name", "u_material"}, {"type", "float"}, {"rendererBinding", nullptr}},
         {{"name", "u_renderer"}, {"type", "float"}, {"rendererBinding", "engine.time"}}});
    auto alternate_material = *material;
    alternate_material["id"] = "alternate-material";
    document["resources"]["materialInterfaces"].push_back(std::move(alternate_material));

    auto definition = std::ranges::find_if(document["definitions"]["interactables"],
                                           [](const auto& value) { return value["id"] == "key"; });
    REQUIRE(definition != document["definitions"]["interactables"].end());
    (*definition)["presentation"]["materialParameters"] = nlohmann::json::array(
        {{{"name", "u_amount"},
          {"type", "float"},
          {"source", {{"kind", "literal"}, {"value", {{"type", "float"}, {"value", 0.25}}}}}},
         {{"name", "u_definition"},
          {"type", "float"},
          {"source", {{"kind", "literal"}, {"value", {{"type", "float"}, {"value", 0.3}}}}}}});

    auto instance = std::ranges::find_if(document["interactableInstances"],
                                         [](const auto& value) { return value["id"] == "key"; });
    REQUIRE(instance != document["interactableInstances"].end());
    (*instance)["materialParameters"] = nlohmann::json::array(
        {{{"name", "u_amount"},
          {"type", "float"},
          {"source", {{"kind", "literal"}, {"value", {{"type", "float"}, {"value", 0.5}}}}}}});

    auto room = std::ranges::find_if(document["definitions"]["rooms"],
                                     [](const auto& value) { return value["id"] == "start"; });
    REQUIRE(room != document["definitions"]["rooms"].end());
    (*room)["background"]["materialParameters"] = nlohmann::json::array(
        {{{"name", "u_amount"},
          {"type", "float"},
          {"source", {{"kind", "literal"}, {"value", {{"type", "float"}, {"value", 0.4}}}}}}});
    (*room)["background"]["materialTextures"] = nlohmann::json::array(
        {{{"name", "s_overlay"}, {"source", {{"kind", "asset"}, {"id", "image-main"}}}}});
    (*room)["cast"] = nlohmann::json::array({
        {{"id", "hero-cast"},
         {"character", {{"kind", "character"}, {"id", "hero"}}},
         {"condition", {{"kind", "always"}}},
         {"placementId", "key-placement"},
         {"profileId", "stage"},
         {"poseId", "default"},
         {"expressionId", "neutral"},
         {"appearanceId", nullptr},
         {"idleId", nullptr},
         {"visible", true},
         {"order", 1}},
    });

    auto character = std::ranges::find_if(document["definitions"]["characters"],
                                          [](const auto& value) { return value["id"] == "hero"; });
    REQUIRE(character != document["definitions"]["characters"].end());
    auto& layer = (*character)["profiles"][0]["poses"][0]["layers"][0];
    layer["materialParameters"] = nlohmann::json::array(
        {{{"name", "u_amount"},
          {"type", "float"},
          {"source", {{"kind", "literal"}, {"value", {{"type", "float"}, {"value", 0.6}}}}}}});
    layer["materialTextures"] = nlohmann::json::array(
        {{{"name", "s_overlay"}, {"source", {{"kind", "asset"}, {"id", "image-main"}}}}});
    auto& expression_layer = (*character)["expressions"][0]["profiles"][0]["layers"][0];
    expression_layer["materialParameters"] = nlohmann::json::array(
        {{{"name", "u_amount"},
          {"type", "float"},
          {"source", {{"kind", "literal"}, {"value", {{"type", "float"}, {"value", 0.6}}}}}}});
    expression_layer["materialTextures"] = nlohmann::json::array(
        {{{"name", "s_overlay"}, {"source", {{"kind", "asset"}, {"id", "image-main"}}}}});

    auto decoded = decode_compiled_project(document, "scoped-material-parameters.json");
    REQUIRE(decoded);
    return std::move(decoded).value();
}

CompiledProject dialogue_fixture()
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/dialogue-program.json");
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)), {});
    auto document = nlohmann::json::parse(source);
    auto& dialogues = document["definitions"]["dialogues"];
    auto intro = std::find_if(dialogues.begin(), dialogues.end(),
                              [](const nlohmann::json& value) { return value["id"] == "intro"; });
    REQUIRE(intro != dialogues.end());
    (*intro)["stageSlots"] = nlohmann::json::array({
        {{"id", "speaker"},
         {"speakerSync", true},
         {"initial",
          {{"character", {{"kind", "character"}, {"id", "hero"}}},
           {"profileId", "stage"},
           {"poseId", "default"},
           {"expressionId", "neutral"},
           {"appearanceId", nullptr},
           {"position", "left"},
           {"offset", {{"x", 10.0}, {"y", -5.0}}},
           {"scale", 1.1},
           {"visible", true}}}},
    });
    (*intro)["mediaSlots"] = nlohmann::json::array();
    auto decoded = decode_compiled_project(document, "dialogue-presentation.json");
    REQUIRE(decoded);
    return std::move(decoded).value();
}

CompiledProject layout_contract_fixture()
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/interaction-program.json");
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)), {});
    auto document = nlohmann::json::parse(source);
    auto& layouts = document["resources"]["layouts"];
    auto layout = std::find_if(layouts.begin(), layouts.end(), [](const nlohmann::json& value) {
        return value["id"] == "hud-inline";
    });
    REQUIRE(layout != layouts.end());
    auto contract_layout = *layout;
    contract_layout["id"] = "contract-layout";
    contract_layout["contract"] = {
        {"inputs", nlohmann::json::array({{{"id", "count"},
                                           {"type", "integer"},
                                           {"nullable", false},
                                           {"hasDefault", false},
                                           {"defaultValue", nullptr}}})},
        {"signals",
         nlohmann::json::array({{{"id", "confirmed"},
                                 {"fields", nlohmann::json::array({{{"id", "choice"},
                                                                    {"type", "integer"},
                                                                    {"nullable", false},
                                                                    {"required", true}}})}}})},
        {"state",
         {{"type", "integer"}, {"nullable", false}, {"hasDefault", true}, {"defaultValue", 1}}},
    };
    auto incompatible_layout = contract_layout;
    incompatible_layout["id"] = "contract-layout-string";
    incompatible_layout["contract"]["state"] = {
        {"type", "string"},
        {"nullable", false},
        {"hasDefault", true},
        {"defaultValue", "default"},
    };
    layouts.push_back(std::move(contract_layout));
    layouts.push_back(std::move(incompatible_layout));
    auto decoded = decode_compiled_project(document, "layout-contract.json");
    REQUIRE(decoded);
    return std::move(decoded).value();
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
            return Result<std::string, Diagnostics>::success(resolve_text(project, source));
        });
    REQUIRE(resolved);
    return std::move(resolved).value().presentation;
}

Result<PresentationLoweringDraft, Diagnostics>
project_snapshot(const CompiledProject& project, SessionState& state,
                 const ResolvedRoomPresentation* room = nullptr)
{
    RuntimeWorld world(project, state);
    return PresentationProjector::prepare(project, world, state, room);
}

RoomPresentationVisualCatalog visual_catalog(const CompiledProject& project, SessionState& state,
                                             const RoomPresentationResolution& resolution)
{
    RuntimeWorld world(project, state);
    auto catalog = build_room_presentation_visual_catalog(world, resolution);
    for (const auto& hotspot : resolution.presentation.hotspots) {
        std::optional<AssetId> source;
        if (std::holds_alternative<compiled::RoomHotspotRef>(hotspot.ref)) {
            source = resolution.presentation.background.asset;
        } else {
            const auto& ref = std::get<compiled::InteractableHotspotRef>(hotspot.ref);
            const auto visual = std::ranges::find_if(catalog.interactables, [&](const auto& value) {
                return value.interactable == ref.interactable;
            });
            if (visual != catalog.interactables.end())
                if (visual->visual &&
                    std::holds_alternative<compiled::ImageVisual>(*visual->visual))
                    source = std::get<compiled::ImageVisual>(*visual->visual).image;
        }
        const auto* asset = source ? project.find_asset(*source) : nullptr;
        if (source && asset && asset->width && asset->height && *asset->width <= UINT16_MAX &&
            *asset->height <= UINT16_MAX)
            catalog.hotspots.push_back({hotspot.ref, *source,
                                        static_cast<std::uint16_t>(*asset->width),
                                        static_cast<std::uint16_t>(*asset->height)});
    }
    return catalog;
}

SessionState representative_state(const CompiledProject& project)
{
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    REQUIRE(state.move_character(project, id<CharacterId>("hero"),
                                 compiled::RoomLocation{id<RoomId>("start")}));
    const auto& scene_frame = std::get<SceneFrame>(state.flow_stack().back());
    const ScenePresentationOwner scene_owner{scene_frame.frame_id, scene_frame.scene};
    REQUIRE(state.set_background(
        project, compiled::BackgroundPresentation{id<AssetId>("image-main"), "#112233",
                                                  compiled::BackgroundFit::Cover,
                                                  id<MaterialId>("sprite-material")}));
    REQUIRE(state.set_actor(
        project, DesiredActorPresentation{SceneActorKey{scene_owner, id<ActorSlotId>("hero-slot")},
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
    REQUIRE(
        state.set_overlay(project, id<RoomId>("start"), id<RoomOverlayId>("start-overlay"), true));
    REQUIRE(state.set_layout(project, compiled::LayoutSlot::Hud, id<LayoutId>("hud-inline")));
    REQUIRE(state.upsert_presentation_prop(
        project, DesiredPresentationProp{id<PresentationPropInstanceId>("weather-vignette"),
                                         state.session_presentation_owner(),
                                         id<AssetId>("image-main"),
                                         id<MaterialId>("sprite-material"),
                                         std::nullopt,
                                         {0.0, 0.0, 1.0, 1.0},
                                         PresentationPlane::WorldOverlay,
                                         7,
                                         true}));
    REQUIRE(state.upsert_presentation_environment(
        project, DesiredPresentationEnvironment{id<PresentationEnvironmentInstanceId>("rain"),
                                                state.session_presentation_owner(),
                                                id<PresentationEnvironmentStopKey>("weather"),
                                                id<AssetId>("image-main"),
                                                id<MaterialId>("sprite-material"),
                                                {0.0, 0.0, 1.0, 1.0},
                                                PresentationPlane::WorldOverlay,
                                                8,
                                                LayoutClockDomain::Gameplay,
                                                {0.0, 0.25},
                                                0.75,
                                                true}));
    REQUIRE(state.present_text(
        project, PresentedTextState{id<CharacterId>("hero"), "Hello", TextMarkup::Plain}));
    REQUIRE(state.upsert_desired_audio(
        project, DesiredAudioInstance{.instance = id<DesiredAudioInstanceId>("background-music"),
                                      .owner = state.session_presentation_owner(),
                                      .purpose = compiled::AudioPurpose::Music,
                                      .pause_policy = compiled::AudioPausePolicy::Gameplay,
                                      .asset = id<AssetId>("audio-voice"),
                                      .gain = 0.75,
                                      .fade_in = std::chrono::milliseconds{150},
                                      .fade_out = std::chrono::milliseconds{250},
                                      .replacement_key =
                                          id<DesiredAudioReplacementKey>("background-music")}));
    return state;
}

const PresentationMountedLayout* find_layout(const PresentationLoweringDraft& snapshot,
                                             const MountedLayoutPresentationKey& key)
{
    const auto found =
        std::find_if(snapshot.publication.layouts.begin(), snapshot.publication.layouts.end(),
                     [&key](const auto& value) { return value.key == key; });
    return found == snapshot.publication.layouts.end() ? nullptr : &*found;
}

const PresentationMountedLayout* find_layout(const PresentationLoweringDraft& snapshot,
                                             const PresentationOwner& owner,
                                             const MountedLayoutPresentationKey& key)
{
    const auto found =
        std::find_if(snapshot.publication.layouts.begin(), snapshot.publication.layouts.end(),
                     [&](const auto& value) { return value.owner == owner && value.key == key; });
    return found == snapshot.publication.layouts.end() ? nullptr : &*found;
}

struct CountingRoomComposition final : RoomCompositionCallback {
    int calls = 0;
    Result<void, Diagnostics> compose(const RoomVisitContext&, RoomPresentationDraft&) override
    {
        ++calls;
        return Result<void, Diagnostics>::success();
    }
};
} // namespace

TEST_CASE("conditional Room cast does not depend on tracked Character Location")
{
    const auto project = fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    const auto room = id<RoomId>("start");
    const auto hero = id<CharacterId>("hero");
    REQUIRE(state.commit_room_entry(project, room, std::nullopt));
    RuntimeWorld world(project, state);
    const auto check_cast = [&](bool enabled, bool visible) {
        const auto resolved = resolve_room(project, state);
        REQUIRE(resolved.actors.size() == 1);
        CHECK(resolved.actors.front().character == hero);
        CHECK(resolved.actors.front().enabled == enabled);
        CHECK(resolved.actors.front().visible == visible);
    };

    REQUIRE(state.move_character(project, hero, compiled::RoomLocation{room}));
    check_cast(true, true);
    REQUIRE(state.move_character(project, hero, compiled::RoomLocation{id<RoomId>("hall")}));
    check_cast(true, true);
    CHECK(world.effective_room(hero) == id<RoomId>("hall"));
    REQUIRE(state.move_character(project, hero, compiled::UnplacedLocation{}));
    check_cast(true, true);
    CHECK_FALSE(world.effective_room(hero));
    REQUIRE(state.set_character_enabled(project, hero, false));
    REQUIRE(state.set_character_visible(project, hero, false));
    check_cast(false, false);
}

TEST_CASE("Reachability specificity is independent of rule declaration order", "[reachability]")
{
    const auto current = id<RoomId>("start");
    const auto sibling = id<RoomId>("hall");
    const compiled::InteractionSubject key =
        compiled::InteractableInteractionSubject{id<InteractableInstanceId>("key")};
    const compiled::InteractionSubject coin =
        compiled::InteractableInteractionSubject{id<InteractableInstanceId>("coin")};
    const auto inspect = id<VerbId>("inspect");
    const std::vector<compiled::ReachabilityRule> rules{
        {sibling, compiled::FullReachability{}},
        {compiled::SlotGroupReachabilityMatch{"far"}, compiled::VisualOnlyReachability{}},
        {key, compiled::DistantVerbReachability{{inspect}}}};
    CHECK(std::holds_alternative<compiled::VisualOnlyReachability>(
        compiled::resolve_reachability({}, key, current, sibling)));
    CHECK(std::holds_alternative<compiled::FullReachability>(
        compiled::resolve_reachability({}, key, current, current)));
    CHECK(std::holds_alternative<compiled::FullReachability>(
        compiled::resolve_reachability(rules, coin, current, sibling)));
    CHECK(std::holds_alternative<compiled::VisualOnlyReachability>(
        compiled::resolve_reachability(rules, coin, current, sibling, {"far"})));
    const auto exact = compiled::resolve_reachability(rules, key, current, sibling, {"far"});
    CHECK(compiled::reachability_allows(exact, inspect));
    CHECK_FALSE(compiled::reachability_allows(exact, id<VerbId>("use")));
}

TEST_CASE("staged Scene Room composition is visual-only and nested Stage unwind restores caller")
{
    const auto project = staged_scene_fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    RuntimeWorld world(project, state);
    const auto active_room = resolve_room(project, state);
    CHECK(world.effective_room(id<CharacterId>("hero")) == id<RoomId>("start"));
    REQUIRE(state.room_visit());
    CHECK(state.room_visit()->room == id<RoomId>("start"));

    CountingRoomComposition composition;
    RoomPresentationResolver resolver;
    const RoomVisitContext staged_visit{
        id<RoomId>("hall"), std::nullopt, std::nullopt, RoomEntryCause::DirectedRoomChange, 1, 1};
    auto staged = resolver.resolve(
        project, world, state, staged_visit,
        [](const Condition&) { return Result<bool, Diagnostics>::success(true); },
        [&project](const TextSource& source) {
            return Result<std::string, Diagnostics>::success(resolve_text(project, source));
        },
        &composition, RoomPresentationResolveMode::StagedScene);
    REQUIRE(staged);
    // Staged Rooms resolve visual composition but never admit exploration input.
    CHECK(composition.calls == 1);
    CHECK(staged.value().presentation.visit.room == id<RoomId>("hall"));
    CHECK(staged.value().eligible_subjects.empty());
    CHECK(staged.value().presentation.hotspots.empty());
    CHECK(world.effective_room(id<CharacterId>("hero")) == id<RoomId>("start"));
    REQUIRE(state.room_visit());
    CHECK(state.room_visit()->room == id<RoomId>("start"));

    FlowExecutor flow(project, state);
    REQUIRE(flow.mark_scene_stage_initialized(id<SceneId>("opening")));
    const auto& caller = std::get<SceneFrame>(state.flow_stack().back());
    const ScenePresentationOwner caller_owner{caller.frame_id, caller.scene};
    std::vector<SceneStageRoomPresentation> caller_stages{
        SceneStageRoomPresentation{caller_owner, staged.value()}};
    StageOccurrences occurrences;
    StageProjectionTransaction caller_projection{occurrences};
    auto caller_snapshot = PresentationProjector::prepare(project, world, state, &active_room,
                                                          &caller_stages, &caller_projection);
    if (!caller_snapshot) {
        std::string message;
        for (const auto& diagnostic : caller_snapshot.error())
            message += diagnostic.code + ": " + diagnostic.message + "\n";
        FAIL(message);
    }
    REQUIRE(caller_snapshot);
    CHECK(caller_snapshot.value().publication.current_room == id<RoomId>("start"));
    REQUIRE(caller_snapshot.value().background);
    CHECK(caller_snapshot.value().background->fit == compiled::BackgroundFit::Contain);
    REQUIRE(caller_projection.candidate);
    occurrences = std::move(*caller_projection.candidate);
    REQUIRE(occurrences.snapshot().outputs.size() == 2);
    const auto room_camera = occurrences.snapshot().outputs.front().camera;
    const auto caller_camera = occurrences.snapshot().outputs.back().camera;
    CHECK_FALSE(std::get<ViewportOutput>(occurrences.snapshot().outputs.front().target).visible);
    CHECK_FALSE(
        std::get<ViewportOutput>(occurrences.snapshot().outputs.back().target).admits_input);

    const auto caller_position = caller.position;
    REQUIRE(flow.call_child(id<SceneId>("closing"), caller_position));
    REQUIRE(flow.mark_scene_stage_initialized(id<SceneId>("closing")));
    StageProjectionTransaction child_projection{occurrences};
    auto child_snapshot = PresentationProjector::prepare(project, world, state, &active_room,
                                                         &caller_stages, &child_projection);
    REQUIRE(child_snapshot);
    CHECK(child_snapshot.value().publication.current_room == id<RoomId>("start"));
    REQUIRE(child_snapshot.value().background);
    CHECK(child_snapshot.value().background->color == std::optional<std::string>{"#0f172a"});
    REQUIRE(child_projection.candidate);
    occurrences = std::move(*child_projection.candidate);
    REQUIRE(occurrences.snapshot().outputs.size() == 3);
    CHECK(occurrences.snapshot().outputs.front().camera == room_camera);
    CHECK(occurrences.snapshot().outputs[1].camera == caller_camera);
    const auto child_camera = occurrences.snapshot().outputs.back().camera;

    REQUIRE(flow.return_from_flow());
    StageProjectionTransaction restored_projection{occurrences};
    auto restored_snapshot = PresentationProjector::prepare(project, world, state, &active_room,
                                                            &caller_stages, &restored_projection);
    REQUIRE(restored_snapshot);
    CHECK(restored_snapshot.value().publication.current_room == id<RoomId>("start"));
    REQUIRE(restored_snapshot.value().background);
    CHECK(restored_snapshot.value().background->fit == compiled::BackgroundFit::Contain);
    REQUIRE(restored_projection.candidate);
    occurrences = std::move(*restored_projection.candidate);
    REQUIRE(occurrences.snapshot().outputs.size() == 2);
    CHECK(occurrences.snapshot().outputs.front().camera == room_camera);
    CHECK(occurrences.snapshot().outputs.back().camera == caller_camera);
    CHECK_FALSE(occurrences.resolve(child_camera));
    CHECK(world.effective_room(id<CharacterId>("hero")) == id<RoomId>("start"));
}

TEST_CASE("Room Stage lowering retains a Current Room mount across a Scene invocation", "[spatial]")
{
    const auto project = fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    RuntimeWorld world(project, state);
    const auto room = resolve_room(project, state);
    const auto snapshot = PresentationProjector::prepare(project, world, state, &room);
    REQUIRE(snapshot);
    const auto* definition = world.resolved_configuration(room.visit.room);
    REQUIRE(definition);
    const auto current_owner = state.current_room_presentation_owner();
    REQUIRE(current_owner);
    const RoomStageSource current{*current_owner, room.visit.room, definition, snapshot.value(),
                                  room.overlays};
    const auto& frame = std::get<SceneFrame>(state.flow_stack().back());
    const RoomStageSource staged{ScenePresentationOwner{frame.frame_id, frame.scene},
                                 room.visit.room, definition, snapshot.value(), room.overlays};
    RoomStageProjection projection;
    REQUIRE(projection.recompose(project, world, {current}));
    const auto& initial = projection.snapshot();
    REQUIRE(initial.stages.size() == 1);
    REQUIRE(initial.outputs.size() == 1);
    CHECK(std::get<ViewportOutput>(initial.outputs.front().target).admits_input);
    const auto camera = initial.outputs.front().camera;
    CHECK(std::ranges::any_of(initial.stages.front().nodes, [](const auto& node) {
        return node.key.address.terminal.size() == 2 &&
               std::ranges::any_of(node.attachments, [](const auto& attachment) {
                   return std::holds_alternative<Visual>(attachment);
               });
    }));
    REQUIRE(projection.recompose(project, world, {current, staged}));
    const auto& nested = projection.snapshot();
    REQUIRE(nested.stages.size() == 2);
    REQUIRE(nested.outputs.size() == 2);
    CHECK(nested.outputs.front().camera == camera);
    CHECK_FALSE(std::get<ViewportOutput>(nested.outputs.back().target).admits_input);
    CHECK(nested.outputs.back().camera != camera);
    CHECK(nested.stages.front().stage == nested.stages.back().stage);
    const auto child_camera = nested.outputs.back().camera;
    REQUIRE(projection.recompose(project, world, {current}));
    REQUIRE(projection.snapshot().outputs.size() == 1);
    CHECK(projection.snapshot().outputs.front().camera == camera);
    CHECK_FALSE(projection.resolve(child_camera));

    // Recomposition preserves the visible Room's node identities and attachments,
    // not a reconstructed five-family projection.
    const auto& restored = projection.snapshot().stages.front();
    CHECK(restored.key.owner == PresentationOwner{*current_owner});
    REQUIRE(projection.resolve(camera));
    CHECK(std::ranges::any_of(restored.nodes, [](const auto& node) {
        return node.key.address.terminal.size() == 2 &&
               std::ranges::any_of(node.attachments, [](const auto& attachment) {
                   return std::holds_alternative<Visual>(attachment);
               });
    }));

    SpatialDefinitions authored;
    const auto canvas_id = id<StageId>("authored-canvas");
    StageNode camera_node{.id = id<StageNodeId>("camera")};
    camera_node.attachments.emplace_back(Camera{Canvas2D{}});
    authored.stages.emplace(canvas_id, Stage{canvas_id,
                                             StageSpace::Canvas2D,
                                             {camera_node},
                                             {{{{}, {camera_node.id}}, ViewportOutput{}}}});
    auto explicit_mounts = current;
    const auto lower = id<StageMountSlotId>("lower");
    const auto upper = id<StageMountSlotId>("upper");
    explicit_mounts.mounts = {{upper, canvas_id}, {lower, canvas_id}};
    REQUIRE(projection.recompose(project, world, {explicit_mounts}, authored));
    REQUIRE(projection.snapshot().stages.size() == 2);
    CHECK(projection.snapshot().stages.front().key.slot == upper);
    CHECK(projection.snapshot().stages.back().key.slot == lower);
    const auto upper_camera = projection.snapshot().outputs.front().camera;
    explicit_mounts.mounts = {{upper, canvas_id}, {upper, canvas_id}};
    CHECK_FALSE(projection.recompose(project, world, {explicit_mounts}, authored));
    CHECK(projection.snapshot().outputs.front().camera == upper_camera);
    CHECK(projection.resolve(upper_camera) != nullptr);
}

TEST_CASE("direct Dialogue Stage Slots project ordinary Character presentation actors")
{
    const auto project = dialogue_fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(std::holds_alternative<DialogueFrame>(state.flow_stack().back()));
    auto unrelated_instance = StrongId<ScopedActorInstanceTag>::create("unrelated-hero");
    REQUIRE(unrelated_instance);
    REQUIRE(state.set_actor(
        project, DesiredActorPresentation{ScopedActorKey{std::move(*unrelated_instance.value_if())},
                                          state.session_presentation_owner(),
                                          id<CharacterId>("hero"),
                                          id<CharacterPresentationProfileId>("stage"),
                                          id<CharacterPoseId>("default"),
                                          id<CharacterExpressionId>("neutral"),
                                          std::nullopt,
                                          std::nullopt,
                                          {},
                                          true,
                                          true,
                                          false}));
    REQUIRE(state.present_text(
        project, PresentedTextState{id<CharacterId>("hero"), "Hello", TextMarkup::Plain}));

    auto snapshot = project_snapshot(project, state);
    REQUIRE(snapshot);
    const auto actor = std::find_if(snapshot.value().actors.begin(), snapshot.value().actors.end(),
                                    [](const PresentationActor& value) {
                                        return value.character == id<CharacterId>("hero") &&
                                               std::holds_alternative<ScopedActorKey>(value.key);
                                    });
    REQUIRE(actor != snapshot.value().actors.end());
    CHECK(actor->profile == id<CharacterPresentationProfileId>("stage"));
    CHECK(actor->pose == id<CharacterPoseId>("default"));
    CHECK(actor->expression == id<CharacterExpressionId>("neutral"));
    CHECK(actor->placement.position == compiled::ActorPosition::Left);
    CHECK(actor->placement.offset.x == 10.0);
    CHECK(actor->placement.offset.y == -5.0);
    CHECK(actor->placement.scale == 1.1);
    CHECK(actor->visible);
    CHECK(actor->speaking);

    const auto unrelated =
        std::find_if(snapshot.value().actors.begin(), snapshot.value().actors.end(),
                     [](const PresentationActor& value) {
                         const auto* key = std::get_if<ScopedActorKey>(&value.key);
                         return key != nullptr && key->instance.text() == "unrelated-hero";
                     });
    REQUIRE(unrelated != snapshot.value().actors.end());
    CHECK_FALSE(unrelated->speaking);
}

TEST_CASE("camera Focus capture freezes Room occurrence and Anchor bounds in logical world space")
{
    const auto project = focus_fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    const auto room = resolve_room(project, state);
    auto projected = project_snapshot(project, state, &room);
    REQUIRE(projected);
    RuntimeWorld world(project, state);
    RoomStageProjection projection;
    const auto owner = state.current_room_presentation_owner();
    REQUIRE(owner);
    REQUIRE(projection.recompose(
        project, world,
        {{*owner, room.visit.room, world.resolved_configuration(room.visit.room), projected.value(),
          room.overlays}}));
    auto snapshot = projected.value().publication;
    snapshot.stages = std::make_shared<const StageSnapshot>(projection.snapshot());

    const compiled::RoomPlacementRef placement{id<RoomId>("start"),
                                               id<RoomPlacementId>("key-placement")};
    auto occurrence = capture_camera_focus(snapshot, CameraFocusSource{placement});
    REQUIRE(occurrence);
    CHECK(occurrence.value().source == CameraFocusSource{placement});
    CHECK(occurrence.value().bounds == compiled::WorldPresentationRect{192.0, 216.0, 384.0, 216.0});

    const RoomAnchorFocusSource anchor{id<RoomId>("start"), id<RoomAnchorId>("desk")};
    auto anchored = capture_camera_focus(snapshot, CameraFocusSource{anchor});
    REQUIRE(anchored);
    CHECK(anchored.value().source == CameraFocusSource{anchor});
    CHECK(anchored.value().bounds == compiled::WorldPresentationRect{960.0, 108.0, 384.0, 324.0});

    const RoomAnchorFocusSource missing{id<RoomId>("start"), id<RoomAnchorId>("missing")};
    auto rejected = capture_camera_focus(snapshot, CameraFocusSource{missing});
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "presentation.camera_focus_source_unavailable");
}

TEST_CASE("presentation projector assembles the complete effective target")
{
    const auto project = fixture();
    auto state = representative_state(project);
    const auto room = resolve_room(project, state);
    auto projected = project_snapshot(project, state, &room);
    REQUIRE(projected);
    const auto& snapshot = projected.value();
    CHECK(snapshot.publication.revision.number() == 0);
    CHECK(snapshot.publication.current_room == id<RoomId>("start"));
    REQUIRE(snapshot.background);
    CHECK(snapshot.background->asset == id<AssetId>("image-main"));
    CHECK(snapshot.background->color == "#112233");

    REQUIRE(snapshot.actors.size() == 2);
    CHECK(std::ranges::all_of(snapshot.actors, [](const auto& actor) { return actor.speaking; }));
    const auto world_actor =
        std::find_if(snapshot.actors.begin(), snapshot.actors.end(), [](const auto& actor) {
            return std::holds_alternative<RoomCastActorKey>(actor.key);
        });
    REQUIRE(world_actor != snapshot.actors.end());
    REQUIRE(world_actor->room_placement);
    REQUIRE(world_actor->room_bounds);
    CHECK(world_actor->room_placement->placement_id == id<RoomPlacementId>("key-placement"));
    REQUIRE_FALSE(world_actor->layers.empty());
    CHECK(world_actor->layers.front().visual ==
          compiled::Visual{compiled::ImageVisual{id<AssetId>("image-main")}});
    const auto scene_actor =
        std::find_if(snapshot.actors.begin(), snapshot.actors.end(), [](const auto& actor) {
            return std::holds_alternative<SceneActorKey>(actor.key);
        });
    REQUIRE(scene_actor != snapshot.actors.end());
    CHECK(scene_actor->order == 1);

    REQUIRE(snapshot.interactables.size() == 1);
    CHECK(snapshot.interactables.front().interactable == id<InteractableInstanceId>("key"));
    CHECK(snapshot.interactables.front().placement.placement_id ==
          id<RoomPlacementId>("key-placement"));
    REQUIRE(snapshot.interactables.front().visual);
    CHECK(std::get<compiled::ImageVisual>(*snapshot.interactables.front().visual).image ==
          id<AssetId>("image-main"));
    CHECK(snapshot.props.size() == 1);
    CHECK(snapshot.environments.size() == 1);
    CHECK(snapshot.environments.front().stop_key == id<PresentationEnvironmentStopKey>("weather"));
    CHECK(snapshot.environments.front().scroll_per_second.y == 0.25);
    CHECK(snapshot.environments.front().opacity == 0.75);

    REQUIRE(snapshot.publication.layouts.size() == 3);
    const auto* overlay =
        find_layout(snapshot, RoomOverlayLayoutMountKey{id<RoomId>("start"),
                                                        id<RoomOverlayId>("start-overlay")});
    REQUIRE(overlay);
    CHECK(overlay->layout == id<LayoutId>("hud-assets"));
    CHECK(overlay->policy.plane == PresentationPlane::WorldOverlay);
    CHECK(overlay->composition_group == PresentationCompositionGroup::World);
    const auto* placement_layout =
        find_layout(snapshot, RoomPlacementLayoutMountKey{id<RoomId>("start"),
                                                          id<RoomPlacementId>("key-placement")});
    REQUIRE(placement_layout);
    CHECK(placement_layout->layout == id<LayoutId>("hud-inline"));
    CHECK(placement_layout->policy.plane == PresentationPlane::WorldOverlay);
    CHECK(placement_layout->policy.local_order == 1024);
    CHECK(placement_layout->composition_group == PresentationCompositionGroup::World);
    REQUIRE(placement_layout->room_geometry);
    CHECK(placement_layout->room_geometry->bounds == compiled::NormalizedRect{0.1, 0.2, 0.2, 0.2});
    REQUIRE(snapshot.camera);
    CHECK(placement_layout->room_geometry->camera == *snapshot.camera);
    const auto* hud = find_layout(snapshot, ReservedLayoutMountKey{compiled::LayoutSlot::Hud});
    REQUIRE(hud);
    CHECK(hud->layout == id<LayoutId>("hud-inline"));
    CHECK(hud->policy.plane == PresentationPlane::GameUi);

    REQUIRE(snapshot.publication.text_and_choice.text);
    REQUIRE(snapshot.publication.desired_audio.size() == 1);
    CHECK(snapshot.publication.desired_audio.front().instance ==
          id<DesiredAudioInstanceId>("background-music"));
}

TEST_CASE("presentation projector uses effective runtime Room placement geometry for Layout mounts")
{
    const auto project = fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    RuntimeWorld world(project, state);

    auto runtime_room = world.create_room(
        noveltea::runtime::CompiledInstanceConfiguration{GameplayInstanceRef{id<RoomId>("start")}});
    REQUIRE(runtime_room);
    CHECK(project.find_room(runtime_room.value()) == nullptr);
    REQUIRE(state.commit_room_entry(project, runtime_room.value(), std::nullopt));
    REQUIRE(state.room_visit());

    RoomPresentationResolver resolver;
    auto resolution = resolver.resolve(
        project, world, state, *state.room_visit(),
        [](const Condition&) { return Result<bool, Diagnostics>::success(true); },
        [&project](const TextSource& source) {
            return Result<std::string, Diagnostics>::success(resolve_text(project, source));
        });
    REQUIRE(resolution);
    auto projected =
        PresentationProjector::prepare(project, world, state, &resolution.value().presentation);
    REQUIRE(projected);

    const auto* placement_layout = find_layout(
        projected.value(),
        RoomPlacementLayoutMountKey{runtime_room.value(), id<RoomPlacementId>("key-placement")});
    REQUIRE(placement_layout);
    REQUIRE(placement_layout->room_geometry);
    CHECK(placement_layout->room_geometry->bounds == compiled::NormalizedRect{0.1, 0.2, 0.2, 0.2});
}

TEST_CASE("shared Room snapshot projector matches the runtime Room baseline")
{
    const auto project = fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    REQUIRE(state.room_visit());

    RuntimeWorld world(project, state);
    RoomPresentationResolver resolver;
    auto resolution = resolver.resolve(
        project, world, state, *state.room_visit(),
        [](const Condition&) { return Result<bool, Diagnostics>::success(true); },
        [&project](const TextSource& source) {
            return Result<std::string, Diagnostics>::success(resolve_text(project, source));
        });
    REQUIRE(resolution);
    auto focused_baseline = RoomLoweringDraftBuilder::prepare(
        resolution.value(), visual_catalog(project, state, resolution.value()));
    REQUIRE(focused_baseline);
    auto runtime = project_snapshot(project, state, &resolution.value().presentation);
    REQUIRE(runtime);

    CHECK(focused_baseline.value().publication.current_room ==
          runtime.value().publication.current_room);
    CHECK(focused_baseline.value().background == runtime.value().background);
    CHECK(focused_baseline.value().actors == runtime.value().actors);
    CHECK(focused_baseline.value().interactables == runtime.value().interactables);
    CHECK(focused_baseline.value().props == runtime.value().props);
    CHECK(focused_baseline.value().environments == runtime.value().environments);
}

TEST_CASE("desired motion validates atomically and projects owner-scoped reconstructible policy")
{
    const auto project = animation_room_fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    const PresentationOwner owner{state.session_presentation_owner()};
    const MotionSelectionTarget target =
        InteractableMotionTarget{id<InteractableInstanceId>("key")};
    const MotionPlaybackPolicy policy{MotionRepeat::Once, 2.0,
                                      LayoutClockDomain::UnscaledPresentation, "end"};
    REQUIRE(state.upsert_motion_selection(project,
                                          {owner, target, id<AnimationMotionId>("still"), policy}));
    auto room = resolve_room(project, state);
    auto projected = project_snapshot(project, state, &room);
    REQUIRE(projected);
    REQUIRE_FALSE(projected.value().interactables.empty());
    CHECK(std::get<compiled::AnimationVisual>(*projected.value().interactables.front().visual)
              .playback == policy);
    CHECK(std::get<compiled::AnimationVisual>(*projected.value().interactables.front().visual)
              .motion == id<AnimationMotionId>("still"));
    CHECK_FALSE(state.upsert_motion_selection(
        project, {owner, target, id<AnimationMotionId>("missing"), policy}));
    auto invalid = policy;
    invalid.rate = 0.0;
    CHECK_FALSE(state.upsert_motion_selection(
        project, {owner, target, id<AnimationMotionId>("fall"), invalid}));
    CHECK(state.motion_selection(target, owner)->policy == policy);
    const MotionSelectionTarget definition_target =
        InteractableDefinitionMotionTarget{id<InteractableDefinitionId>("key")};
    const MotionPlaybackPolicy inherited{MotionRepeat::Loop, 0.5, LayoutClockDomain::Gameplay,
                                         "settled"};
    REQUIRE(state.upsert_motion_selection(
        project, {owner, definition_target, id<AnimationMotionId>("fall"), inherited}));
    const PresentationOwner current_owner{*state.current_room_presentation_owner()};
    REQUIRE(state.upsert_motion_selection(
        project, {current_owner, target, id<AnimationMotionId>("fall"), inherited}));
    projected = project_snapshot(project, state, &room);
    REQUIRE(projected);
    CHECK(std::get<compiled::AnimationVisual>(*projected.value().interactables.front().visual)
              .playback == inherited);
    REQUIRE(state.remove_motion_selection(target, current_owner));
    REQUIRE(state.remove_motion_selection(target, owner));
    projected = project_snapshot(project, state, &room);
    REQUIRE(projected);
    CHECK(std::get<compiled::AnimationVisual>(*projected.value().interactables.front().visual)
              .playback == inherited);
    REQUIRE(state.remove_motion_selection(definition_target, owner));
    projected = project_snapshot(project, state, &room);
    REQUIRE(projected);
    CHECK_FALSE(std::get<compiled::AnimationVisual>(*projected.value().interactables.front().visual)
                    .playback);
    REQUIRE(state.upsert_motion_selection(
        project, {current_owner, target, id<AnimationMotionId>("fall"), inherited}));
    state.remove_presentation_owned_by(current_owner);
    CHECK(state.motion_selections().empty());
    invalid.initial_marker = "missing";
    invalid.rate = 1.0;
    CHECK_FALSE(state.upsert_motion_selection(
        project, {owner, target, id<AnimationMotionId>("fall"), invalid}));
    const auto static_project = fixture();
    auto static_state = SessionState::create(static_project);
    REQUIRE(static_state);
    CHECK_FALSE(static_state.value().upsert_motion_selection(
        static_project, {PresentationOwner{static_state.value().session_presentation_owner()},
                         target, id<AnimationMotionId>("fall"), policy}));
    CHECK(static_state.value().motion_selections().empty());
}

TEST_CASE("Room runtime presentation preserves raster Animation Visual selection")
{
    const auto project = animation_room_fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    REQUIRE(state.room_visit());

    RuntimeWorld world(project, state);
    RoomPresentationResolver resolver;
    auto resolution = resolver.resolve(
        project, world, state, *state.room_visit(),
        [](const Condition&) { return Result<bool, Diagnostics>::success(true); },
        [&project](const TextSource& source) {
            return Result<std::string, Diagnostics>::success(resolve_text(project, source));
        });
    REQUIRE(resolution);
    auto projected = project_snapshot(project, state, &resolution.value().presentation);
    REQUIRE(projected);

    REQUIRE(projected.value().environments.size() == 1);
    const auto& environment = projected.value().environments.front();
    CHECK_FALSE(environment.asset);
    REQUIRE(environment.visual);
    const auto* animation = std::get_if<compiled::AnimationVisual>(&*environment.visual);
    REQUIRE(animation);
    CHECK(animation->animation == id<AnimationId>("rain"));
    CHECK_FALSE(animation->motion);
    CHECK(environment.clock == LayoutClockDomain::UnscaledPresentation);
    CHECK(environment.opacity == 0.8);
    REQUIRE(projected.value().interactables.size() == 1);
    const auto& interactable = projected.value().interactables.front();
    REQUIRE(interactable.visual);
    CHECK(std::get<compiled::AnimationVisual>(*interactable.visual).animation ==
          id<AnimationId>("rain"));
    REQUIRE(interactable.occurrence);
    REQUIRE(projected.value().publication.hotspots.size() == 1);
    const auto& hotspot = projected.value().publication.hotspots.front();
    CHECK_FALSE(hotspot.source_image);
    CHECK(hotspot.source_width == 64);
    CHECK(hotspot.source_height == 32);
    CHECK(hotspot.interactable_occurrence == interactable.occurrence);
}

TEST_CASE("Room and Character authored Material Applications project parameters and textures")
{
    const auto project = scoped_material_fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    auto room = resolve_room(project, state);
    auto projected = project_snapshot(project, state, &room);
    REQUIRE(projected);

    const auto material = id<MaterialId>("sprite-material");
    REQUIRE(projected.value().background);
    REQUIRE(projected.value().background->material);
    CHECK(*projected.value().background->material == material);
    REQUIRE(projected.value().background->material_owner);
    CHECK(*projected.value().background->material_owner ==
          PresentationOwner{RoomPresentationOwner{id<RoomId>("start")}});
    REQUIRE(projected.value().background->material_texture_overrides.size() == 1);
    const auto* image = project.find_asset(id<AssetId>("image-main"));
    REQUIRE(image != nullptr);
    CHECK(projected.value().background->material_texture_overrides.front().source ==
          "project:/" + image->path);

    const auto background_parameter = std::ranges::find_if(
        projected.value().publication.material_parameters, [&](const auto& value) {
            return value.occurrence == MaterialOccurrence{stage_background_material()} &&
                   value.material == material && value.parameter == "u_amount";
        });
    REQUIRE(background_parameter != projected.value().publication.material_parameters.end());
    REQUIRE(background_parameter->value);
    CHECK(std::get<double>(*background_parameter->value) == 0.4);

    const auto actor = std::ranges::find_if(projected.value().actors, [](const auto& value) {
        return value.character == id<CharacterId>("hero");
    });
    REQUIRE(actor != projected.value().actors.end());
    REQUIRE(actor->material_owner);
    const auto layer = std::ranges::find_if(actor->layers, [](const auto& value) {
        return value.id == id<CharacterPresentationLayerId>("body");
    });
    REQUIRE(layer != actor->layers.end());
    REQUIRE(layer->material);
    REQUIRE(layer->material_texture_overrides.size() == 1);
    CHECK(layer->material_texture_overrides.front().source == "project:/" + image->path);
    const auto actor_parameter = std::ranges::find_if(
        projected.value().publication.material_parameters, [&](const auto& value) {
            return value.occurrence ==
                       MaterialOccurrence{stage_actor_material(actor->key, layer->id)} &&
                   value.material == material && value.parameter == "u_amount";
        });
    REQUIRE(actor_parameter != projected.value().publication.material_parameters.end());
    REQUIRE(actor_parameter->value);
    CHECK(std::get<double>(*actor_parameter->value) == 0.6);
}

TEST_CASE("Interactable runtime Material parameters resolve scoped precedence and clearing")
{
    const auto project = scoped_material_fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    REQUIRE(state.room_visit());

    const PresentationOwner owner{state.session_presentation_owner()};
    const auto material = id<MaterialId>("sprite-material");
    const auto definition = id<InteractableDefinitionId>("key");
    const auto interactable = id<InteractableInstanceId>("key");
    const MaterialParameterTarget material_scope{MaterialWideMaterialOccurrence{}};
    const MaterialParameterTarget definition_scope{
        InteractableDefinitionMaterialOccurrence{definition}};
    const MaterialParameterTarget occurrence_scope{InteractableMaterialOccurrence{interactable}};

    REQUIRE(state.upsert_material_parameter(
        project, DesiredMaterialParameter{owner, material_scope, material, "u_amount", 0.1,
                                          std::nullopt, MaterialClockPolicy::Gameplay}));
    REQUIRE(state.upsert_material_parameter(
        project, DesiredMaterialParameter{owner, material_scope, material, "u_definition", 0.2,
                                          std::nullopt, MaterialClockPolicy::Gameplay}));
    REQUIRE(state.upsert_material_parameter(
        project, DesiredMaterialParameter{owner, material_scope, material, "u_material", 0.8,
                                          std::nullopt, MaterialClockPolicy::Gameplay}));
    REQUIRE(state.upsert_material_parameter(
        project,
        DesiredMaterialParameter{owner, definition_scope, material, "u_definition", std::nullopt,
                                 MaterialParameterBinding{MaterialStandardFacetBinding{
                                     MaterialStandardFacet::PaintWidth}},
                                 MaterialClockPolicy::Gameplay}));
    REQUIRE(state.upsert_material_parameter(
        project, DesiredMaterialParameter{owner, occurrence_scope, material, "u_amount", 0.9,
                                          std::nullopt, MaterialClockPolicy::Gameplay}));
    REQUIRE(state.upsert_background_override(
        project,
        DesiredBackgroundOverride{
            owner, compiled::BackgroundPresentation{id<AssetId>("image-main"), std::nullopt,
                                                    compiled::BackgroundFit::Contain, material}}));
    CHECK_FALSE(state.upsert_material_parameter(
        project, DesiredMaterialParameter{owner, material_scope, material, "u_renderer", 1.0,
                                          std::nullopt, MaterialClockPolicy::Gameplay}));

    RuntimeWorld world(project, state);
    RoomPresentationResolver resolver;
    auto resolution = resolver.resolve(
        project, world, state, *state.room_visit(),
        [](const Condition&) { return Result<bool, Diagnostics>::success(true); },
        [&project](const TextSource& source) {
            return Result<std::string, Diagnostics>::success(resolve_text(project, source));
        });
    REQUIRE(resolution);

    const auto find_parameter = [&](const PresentationLoweringDraft& snapshot,
                                    std::string_view name) {
        const auto entry = std::ranges::find_if(snapshot.interactables, [&](const auto& value) {
            return value.interactable == interactable;
        });
        REQUIRE(entry != snapshot.interactables.end());
        const MaterialOccurrence occurrence = stage_interactable_material(*entry);
        return std::ranges::find_if(
            snapshot.publication.material_parameters, [&](const auto& parameter) {
                return parameter.occurrence == occurrence && parameter.material == material &&
                       parameter.parameter == name;
            });
    };

    auto projected = project_snapshot(project, state, &resolution.value().presentation);
    REQUIRE(projected);
    auto amount = find_parameter(projected.value(), "u_amount");
    auto definition_value = find_parameter(projected.value(), "u_definition");
    auto material_value = find_parameter(projected.value(), "u_material");
    REQUIRE(amount != projected.value().publication.material_parameters.end());
    REQUIRE(amount->value);
    CHECK(std::get<double>(*amount->value) == 0.9);
    REQUIRE(definition_value != projected.value().publication.material_parameters.end());
    CHECK(definition_value->standard_facet == MaterialStandardFacet::PaintWidth);
    REQUIRE(material_value != projected.value().publication.material_parameters.end());
    REQUIRE(material_value->value);
    CHECK(std::get<double>(*material_value->value) == 0.8);
    const auto background_material_value = std::ranges::find_if(
        projected.value().publication.material_parameters, [&](const auto& parameter) {
            return parameter.occurrence == MaterialOccurrence{stage_background_material()} &&
                   parameter.material == material && parameter.parameter == "u_material";
        });
    REQUIRE(background_material_value != projected.value().publication.material_parameters.end());
    REQUIRE(background_material_value->value);
    CHECK(std::get<double>(*background_material_value->value) == 0.8);

    // The lowered graph retains selectors at concrete mounted addresses.
    // Operation delivery does not need the Room's family snapshot.
    const auto current = state.current_room_presentation_owner();
    REQUIRE(current);
    RoomStageProjection projection;
    const RoomStageSource source{
        *current, resolution.value().presentation.visit.room,
        world.resolved_configuration(resolution.value().presentation.visit.room), projected.value(),
        resolution.value().presentation.overlays};
    REQUIRE(projection.recompose(project, world, {source}));
    const auto entry =
        std::ranges::find_if(projected.value().interactables,
                             [&](const auto& value) { return value.interactable == interactable; });
    REQUIRE(entry != projected.value().interactables.end());
    REQUIRE(entry->material_owner);
    const auto expected = StageNodeKey{projection.snapshot().stages.front().key,
                                       stage_interactable_material(*entry).address};
    CHECK(stage_material_operation_nodes(projection.snapshot(),
                                         {*entry->material_owner, occurrence_scope, material,
                                          "u_amount"}) == std::vector{expected});
    CHECK(stage_material_operation_nodes(projection.snapshot(),
                                         {owner, definition_scope, material, "u_definition"}) ==
          std::vector{expected});
    CHECK(stage_material_operation_nodes(
              projection.snapshot(),
              {ShellPresentationOwner{ShellPresentationScopeId::from_number(1)}, occurrence_scope,
               material, "u_amount"})
              .empty());
    const auto wide_nodes = stage_material_operation_nodes(
        projection.snapshot(), {owner, material_scope, material, "u_material"});
    CHECK(std::ranges::find(wide_nodes, expected) != wide_nodes.end());
    CHECK(std::ranges::any_of(wide_nodes, [](const auto& key) {
        return key.address == stage_background_material().address;
    }));

    REQUIRE(state.remove_material_parameter(occurrence_scope, owner, material, "u_amount"));
    projected = project_snapshot(project, state, &resolution.value().presentation);
    REQUIRE(projected);
    amount = find_parameter(projected.value(), "u_amount");
    REQUIRE(amount != projected.value().publication.material_parameters.end());
    REQUIRE(amount->value);
    CHECK(std::get<double>(*amount->value) == 0.5);

    REQUIRE(state.remove_material_parameter(definition_scope, owner, material, "u_definition"));
    projected = project_snapshot(project, state, &resolution.value().presentation);
    REQUIRE(projected);
    definition_value = find_parameter(projected.value(), "u_definition");
    REQUIRE(definition_value != projected.value().publication.material_parameters.end());
    REQUIRE(definition_value->value);
    CHECK(std::get<double>(*definition_value->value) == 0.3);

    REQUIRE(state.remove_material_parameter(material_scope, owner, material, "u_material"));
    projected = project_snapshot(project, state, &resolution.value().presentation);
    REQUIRE(projected);
    CHECK(find_parameter(projected.value(), "u_material") ==
          projected.value().publication.material_parameters.end());
}

TEST_CASE(
    "Interactable runtime Material selection composes by scope without deleting dormant parameters")
{
    const auto project = scoped_material_fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    REQUIRE(state.room_visit());

    const PresentationOwner owner{state.session_presentation_owner()};
    const auto authored_material = id<MaterialId>("sprite-material");
    const auto alternate_material = id<MaterialId>("alternate-material");
    const auto definition = id<InteractableDefinitionId>("key");
    const auto interactable = id<InteractableInstanceId>("key");
    const MaterialSelectionTarget definition_target =
        InteractableDefinitionMaterialOccurrence{definition};
    const MaterialSelectionTarget instance_target = InteractableMaterialOccurrence{interactable};
    const MaterialParameterTarget occurrence_scope{InteractableMaterialOccurrence{interactable}};

    REQUIRE(state.upsert_material_parameter(
        project, DesiredMaterialParameter{owner, occurrence_scope, authored_material, "u_amount",
                                          0.9, std::nullopt, MaterialClockPolicy::Gameplay}));
    REQUIRE(state.upsert_material_parameter(
        project, DesiredMaterialParameter{owner, occurrence_scope, alternate_material, "u_amount",
                                          0.7, std::nullopt, MaterialClockPolicy::Gameplay}));
    REQUIRE(state.upsert_material_selection(
        project, DesiredMaterialSelection{owner, definition_target, alternate_material}));

    const auto authored_definition = project.find_interactable_definition(definition);
    REQUIRE(authored_definition != nullptr);
    CHECK(authored_definition->presentation.material == authored_material);

    auto room = resolve_room(project, state);
    auto projected = project_snapshot(project, state, &room);
    REQUIRE(projected);
    const auto find_interactable = [&](const PresentationLoweringDraft& snapshot) {
        return std::ranges::find_if(snapshot.interactables, [&](const auto& value) {
            return value.interactable == interactable;
        });
    };
    const auto find_amount = [&](const PresentationLoweringDraft& snapshot,
                                 const MaterialId& material) {
        const auto entry = find_interactable(snapshot);
        REQUIRE(entry != snapshot.interactables.end());
        const MaterialOccurrence occurrence = stage_interactable_material(*entry);
        return std::ranges::find_if(
            snapshot.publication.material_parameters, [&](const auto& value) {
                return value.occurrence == occurrence && value.material == material &&
                       value.parameter == "u_amount";
            });
    };

    auto visual = find_interactable(projected.value());
    REQUIRE(visual != projected.value().interactables.end());
    REQUIRE(visual->material);
    CHECK(*visual->material == alternate_material);
    auto amount = find_amount(projected.value(), alternate_material);
    REQUIRE(amount != projected.value().publication.material_parameters.end());
    REQUIRE(amount->value);
    CHECK(std::get<double>(*amount->value) == 0.7);
    CHECK(find_amount(projected.value(), authored_material) ==
          projected.value().publication.material_parameters.end());

    REQUIRE(state.upsert_material_selection(
        project, DesiredMaterialSelection{owner, instance_target, authored_material}));
    projected = project_snapshot(project, state, &room);
    REQUIRE(projected);
    visual = find_interactable(projected.value());
    REQUIRE(visual != projected.value().interactables.end());
    REQUIRE(visual->material);
    CHECK(*visual->material == authored_material);
    amount = find_amount(projected.value(), authored_material);
    REQUIRE(amount != projected.value().publication.material_parameters.end());
    REQUIRE(amount->value);
    CHECK(std::get<double>(*amount->value) == 0.9);

    REQUIRE(state.remove_material_selection(instance_target, owner));
    projected = project_snapshot(project, state, &room);
    REQUIRE(projected);
    visual = find_interactable(projected.value());
    REQUIRE(visual != projected.value().interactables.end());
    REQUIRE(visual->material);
    CHECK(*visual->material == alternate_material);
    amount = find_amount(projected.value(), alternate_material);
    REQUIRE(amount != projected.value().publication.material_parameters.end());
    REQUIRE(amount->value);
    CHECK(std::get<double>(*amount->value) == 0.7);

    REQUIRE(state.remove_material_selection(definition_target, owner));
    projected = project_snapshot(project, state, &room);
    REQUIRE(projected);
    visual = find_interactable(projected.value());
    REQUIRE(visual != projected.value().interactables.end());
    REQUIRE(visual->material);
    CHECK(*visual->material == authored_material);
    amount = find_amount(projected.value(), authored_material);
    REQUIRE(amount != projected.value().publication.material_parameters.end());
    REQUIRE(amount->value);
    CHECK(std::get<double>(*amount->value) == 0.9);
    CHECK(state.material_selections().empty());
    CHECK(state.material_parameters().size() == 2);
}

TEST_CASE("Reusable Interactable Input Regions dispatch owner-qualified Features",
          "[input-region][interactable]")
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/interaction-program.json");
    REQUIRE(input.good());
    auto document = nlohmann::json::parse(input);
    auto* definition =
        noveltea::test_support::json_object_by_id(document["definitions"]["interactables"], "key");
    REQUIRE(definition);
    auto second_feature = (*definition)["features"][0];
    second_feature["id"] = "handle";
    second_feature["label"] = "Key Handle";
    second_feature["inventories"] = nlohmann::json::array();
    (*definition)["features"].push_back(second_feature);
    auto& presentation = (*definition)["presentation"];
    auto behavior = presentation["inputRegions"][0];
    behavior.erase("sampleVisualAlpha");
    presentation["inputRegions"] = nlohmann::json::array();
    auto first = behavior;
    first["id"] = "triangle";
    first["highlight"] = {{"kind", "none"}};
    first["shape"] = {{"kind", "rect"},
                      {"bounds", {{"x", 0}, {"y", 0}, {"width", .5}, {"height", .6}}},
                      {"motionTracks", nlohmann::json::array()}};
    first["polygon"] = {{{"x", 0}, {"y", 0}}, {{"x", 1}, {"y", 0}}, {{"x", 0}, {"y", 1}}};
    first["hitTolerance"] = 2;
    auto second = first;
    second.erase("polygon");
    second["id"] = "handle";
    second["shape"]["bounds"]["x"] = .5;
    second["target"]["featureId"] = "handle";
    second["alphaMask"] = {{"kind", "asset"}, {"id", "image-main"}};
    second["maskMode"] = "indexed";
    second["maskIndex"] = 2;
    auto decorative = first;
    decorative.erase("polygon");
    decorative["id"] = "decorative";
    decorative["shape"]["bounds"] = {{"x", 0}, {"y", .7}, {"width", 1}, {"height", .3}};
    decorative["target"] = {{"kind", "none"}};
    presentation["inputRegions"] = {first, second, decorative};
    auto* mask =
        noveltea::test_support::json_object_by_id(document["resources"]["assets"], "image-main");
    REQUIRE(mask);
    (*mask)["sampling"] = "nearest";
    auto* instance =
        noveltea::test_support::json_object_by_id(document["interactableInstances"], "key");
    REQUIRE(instance);
    auto other = *instance;
    other["id"] = "second-key";
    document["interactableInstances"].push_back(other);
    auto* room =
        noveltea::test_support::json_object_by_id(document["definitions"]["rooms"], "start");
    REQUIRE(room);
    auto placement = (*room)["placements"][0];
    placement["id"] = "second-placement";
    placement["bounds"]["x"] = .5;
    placement["presentation"]["layoutOrder"] = 2048;
    (*room)["placements"].push_back(placement);
    auto occurrence = (*room)["interactables"][0];
    occurrence["id"] = "second-key";
    occurrence["interactable"]["id"] = "second-key";
    occurrence["placementId"] = "second-placement";
    occurrence["order"] = 2048;
    (*room)["interactables"].push_back(occurrence);
    (*room)["hotspots"] = nlohmann::json::array();

    bool invalid = false;
    bool world_regions = false;
    bool animated_highlight = false;
    SECTION("dispatch from two live instances") { CHECK_FALSE(invalid); }
    SECTION("animated envelope and highlight survive compiled admission")
    {
        document["resources"]["animations"] = nlohmann::json::parse(R"([
          {"id":"region-animation","canvas":{"width":1920,"height":1080},
           "defaultMotionId":"idle","motions":[{"id":"idle","kind":"sprite-sequence",
             "frames":[{"image":{"kind":"asset","id":"image-main"},"durationMs":150}],
             "markers":[]}]}
        ])");
        presentation["visual"] = {
            {"kind", "animation"},
            {"animation", {{"kind", "animation"}, {"id", "region-animation"}}},
            {"motionId", "idle"},
            {"playback", nullptr}};
        auto& region = presentation["inputRegions"][1];
        region["highlight"] = {{"kind", "default"}};
        region["shape"]["motionTracks"] = nlohmann::json::parse(R"([
          {"motionId":"idle","keyframes":[
            {"timeMs":0,"active":true,"interpolation":"hold","bounds":{"x":0.5,"y":0,"width":0.5,"height":0.6}},
            {"timeMs":75,"active":false,"interpolation":"hold","bounds":{"x":0.5,"y":0,"width":0.5,"height":0.6}}]}
        ])");
        animated_highlight = true;
    }
    SECTION("reject mixed legacy and new contracts")
    {
        presentation["hotspots"] = {{"kind", "visual-alpha"}, {"hotspot", behavior}};
        invalid = true;
    }
    SECTION("reject non-nearest mask")
    {
        (*mask)["sampling"] = "linear";
        invalid = true;
    }
    SECTION("reject duplicate indexed key")
    {
        auto duplicate = second;
        duplicate["id"] = "duplicate";
        presentation["inputRegions"].push_back(duplicate);
        invalid = true;
    }
    SECTION("reject foreign Feature")
    {
        presentation["inputRegions"][1]["target"]["featureId"] = "missing";
        invalid = true;
    }
    SECTION("World plane reuses normalized UV and owner targets")
    {
        presentation["visual"] = nullptr;
        presentation["material"] = nullptr;
        presentation["mesh"] = {{"primitive", "plane"},
                                {"size", {2, 2, 1}},
                                {"texture", {{"kind", "asset"}, {"id", "image-main"}}}};
        world_regions = true;
    }
    SECTION("World box reuses local InputBox")
    {
        presentation["visual"] = nullptr;
        presentation["material"] = nullptr;
        presentation["mesh"] = {{"primitive", "box"}, {"size", {2, 2, 2}}};
        auto& region = presentation["inputRegions"][0];
        region.erase("polygon");
        region.erase("hitTolerance");
        region["shape"] = {{"kind", "box"}, {"minimum", {-1, -1, -1}}, {"maximum", {1, 1, 1}}};
        presentation["inputRegions"] = nlohmann::json::array({region});
        world_regions = true;
    }
    SECTION("reject World box on Canvas")
    {
        presentation["inputRegions"][0]["shape"] = {
            {"kind", "box"}, {"minimum", {-1, -1, -1}}, {"maximum", {1, 1, 1}}};
        invalid = true;
    }
    SECTION("reject planar UV masks on World box")
    {
        presentation["visual"] = nullptr;
        presentation["material"] = nullptr;
        presentation["mesh"] = {{"primitive", "box"}};
        invalid = true;
    }
    SECTION("reject mixed Canvas and World visuals")
    {
        presentation["mesh"] = {{"primitive", "plane"}};
        invalid = true;
    }
    auto decoded = decode_compiled_project(document, "interactable-regions.json");
    if (invalid) {
        REQUIRE_FALSE(decoded);
        return;
    }
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(decoded);
    auto project = std::move(decoded).value();
    REQUIRE(project.feature_contract());
    const std::array<FeatureDependency, 1> roots{id<InteractableDefinitionId>("key")};
    const auto closure = project.feature_contract()->runtime_demand(roots);
    REQUIRE(closure);
    if (animated_highlight) {
        const auto* reusable =
            project.find_interactable_definition(id<InteractableDefinitionId>("key"));
        REQUIRE(reusable);
        const auto& region = reusable->presentation.input_regions[1];
        CHECK(std::holds_alternative<compiled::DefaultHotspotHighlight>(region.highlight));
        const auto& shape = std::get<compiled::RectHotspotShape>(region.shape);
        CHECK(compiled::sample_hotspot_shape(shape, id<AnimationMotionId>("idle"), 0).has_value());
        CHECK_FALSE(compiled::sample_hotspot_shape(shape, id<AnimationMotionId>("idle"), 75));
        CHECK(closure.value().region_highlight_masks.contains(
            {id<AssetId>("image-main"), {InputMaskMode::Indexed, .5f, 2}}));
        return;
    }
    if (world_regions) {
        const auto* reusable =
            project.find_interactable_definition(id<InteractableDefinitionId>("key"));
        REQUIRE(reusable);
        REQUIRE(reusable->presentation.mesh);
        const auto& mesh = *reusable->presentation.mesh;
        const auto region = reusable->presentation.input_regions.front();
        const noveltea::Rect viewport{0, 0, 100, 100};
        const CameraProjection projection = Orthographic3D{10, .1f, 20};
        const auto matrices = camera_matrices(projection, identity_matrix, viewport);
        REQUIRE(matrices);
        WorldStageOutputFrame frame{
            StageMountKey{SessionPresentationOwner{PresentationSessionId::from_number(1)},
                          id<StageMountSlotId>("world")},
            StageOccurrenceId::from_number(1),
            viewport,
            true,
            projection,
            identity_matrix,
            *matrices,
            {},
            {}};
        std::uint64_t ordinal = 2;
        for (const auto* instance : {"key", "second-key"}) {
            const auto live = lower_world_interactable_input_region(
                region, mesh, id<InteractableInstanceId>(instance), true);
            REQUIRE(live.admits_input);
            REQUIRE(live.target);
            auto transform = identity_matrix;
            transform[12] = ordinal == 2 ? -2.f : 2.f;
            transform[14] = -6;
            const auto occurrence = StageOccurrenceId::from_number(ordinal++);
            frame.regions.push_back({occurrence, live, transform});
            const auto& subject = std::get<compiled::InteractionSubject>(*live.target);
            const auto& feature = std::get<compiled::FeatureInteractionSubject>(subject);
            CHECK(std::get<InteractableFeatureRef>(feature.feature) ==
                  InteractableFeatureRef{id<InteractableInstanceId>(instance),
                                         id<FeatureId>("surface")});
            CHECK_FALSE(lower_world_interactable_input_region(
                            region, mesh, id<InteractableInstanceId>(instance), false)
                            .admits_input);
            if (mesh.primitive == MeshPrimitive::Plane) {
                CHECK(std::get<noveltea::Rect>(live.shape).y == Catch::Approx(-.2));
                CHECK(live.source_uv == noveltea::Rect{0, 0, .5f, .6f});
                CHECK(closure.value().explicit_region_masks.contains(id<AssetId>("image-main")));
                auto passive = lower_world_interactable_input_region(
                    reusable->presentation.input_regions.back(), mesh,
                    id<InteractableInstanceId>(instance), true);
                CHECK_FALSE(passive.admits_input);
                CHECK_FALSE(passive.target);
            } else {
                CHECK(std::holds_alternative<InputBox>(live.shape));
            }
        }
        for (std::size_t i = 0; i < frame.regions.size(); ++i) {
            // The normalized triangle covers the top-left of its plane;
            // the box is centered on the same instance transform.
            const auto center = i == 0 ? 30.f : 70.f;
            const auto pointer = mesh.primitive == MeshPrimitive::Plane
                                     ? noveltea::Vec2{center - 7, 42}
                                     : noveltea::Vec2{center, 50};
            const auto hit = pick_world_output(frame, pointer);
            REQUIRE(hit);
            CHECK(hit->node == frame.regions[i].node);
            CHECK(hit->region == frame.regions[i].region.id);
        }
        return;
    }
    CHECK(closure.value().explicit_region_masks.contains(id<AssetId>("image-main")));
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    RuntimeWorld world(project, state);
    const auto resolved = resolve_room(project, state);
    auto runtime = project_snapshot(project, state, &resolved);
    REQUIRE(runtime);
    REQUIRE(runtime.value().publication.hotspots.size() == 4);
    const auto owner = state.current_room_presentation_owner();
    REQUIRE(owner);
    RoomStageProjection stages;
    REQUIRE(stages.recompose(
        project, world,
        {{*owner, id<RoomId>("start"), world.resolved_configuration(id<RoomId>("start")),
          runtime.value(), resolved.overlays}}));
    const auto& snapshot = stages.snapshot();
    auto readiness = project.feature_contract()->mounted_readiness(snapshot);
    REQUIRE(readiness);
    CHECK(readiness.value().explicit_region_masks.contains(id<AssetId>("image-main")));
    auto frame = evaluate_canvas_output(snapshot.stages.front(), snapshot.outputs.front(),
                                        {0, 0, 1920, 1080}, snapshot.desired);
    REQUIRE(frame);
    auto metadata = runtime.value().publication;
    metadata.mode = PresentationRuntimeMode::Room;
    std::set<std::pair<InteractableInstanceId, FeatureId>> hit_targets;
    std::size_t inert = 0;
    for (const auto& node : snapshot.stages.front().nodes)
        for (const auto& attachment : node.attachments)
            if (const auto* region = std::get_if<InputRegion>(&attachment);
                region && region->id.text() == "decorative") {
                CHECK_FALSE(region->admits_input);
                ++inert;
            }
    for (const auto& target : frame.value().regions) {
        CHECK(target.region.id.text() != "decorative");
        REQUIRE(target.region.admits_input);
        const auto& bounds = std::get<noveltea::Rect>(target.region.shape);
        const auto point =
            transform_point(multiply(target.view, target.world),
                            {bounds.x + bounds.width * .2f, bounds.y + bounds.height * .2f, 0});
        const auto hit = pick_canvas_output(frame.value(), {point.x, point.y},
                                            [](auto, const auto&, auto) { return 1.f; });
        REQUIRE(hit);
        CHECK(hit->node == target.node);
        CHECK(hit->region == target.region.id);
        const auto semantic =
            RoomStageProjection::semantic_hotspot_target(snapshot, metadata, *hit);
        REQUIRE(semantic);
        const auto& subject = std::get<compiled::InteractionSubject>(*semantic);
        const auto& feature = std::get<compiled::FeatureInteractionSubject>(subject);
        const auto& ref = std::get<InteractableFeatureRef>(feature.feature);
        hit_targets.emplace(ref.interactable, ref.feature_id);
    }
    CHECK(inert == 2);
    CHECK(hit_targets.size() == 4);
    for (const auto* instance_id : {"key", "second-key"})
        for (const auto* feature_id : {"surface", "handle"})
            CHECK(hit_targets.contains(
                {id<InteractableInstanceId>(instance_id), id<FeatureId>(feature_id)}));
}

TEST_CASE("runtime and focused Room hotspot projection preserve semantic eligibility and geometry")
{
    const auto project = hotspot_fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    REQUIRE(state.room_visit());

    RuntimeWorld world(project, state);
    RoomPresentationResolver resolver;
    auto resolution = resolver.resolve(
        project, world, state, *state.room_visit(),
        [](const Condition& condition) {
            return Result<bool, Diagnostics>::success(
                std::holds_alternative<Always>(condition.value));
        },
        [&project](const TextSource& source) {
            return Result<std::string, Diagnostics>::success(resolve_text(project, source));
        });
    REQUIRE(resolution);
    REQUIRE(resolution.value().presentation.hotspots.size() == 3);

    const auto find_hotspot = [&](const char* hotspot_id) {
        return std::find_if(
            resolution.value().presentation.hotspots.begin(),
            resolution.value().presentation.hotspots.end(), [&](const auto& hotspot) {
                return std::visit(
                    [&](const auto& ref) { return ref.hotspot_id == id<HotspotId>(hotspot_id); },
                    hotspot.ref);
            });
    };
    const auto inspect = find_hotspot("inspect-door");
    const auto exit = find_hotspot("north-door");
    const auto alpha = find_hotspot("key-alpha");
    REQUIRE(inspect != resolution.value().presentation.hotspots.end());
    REQUIRE(exit != resolution.value().presentation.hotspots.end());
    REQUIRE(alpha != resolution.value().presentation.hotspots.end());
    CHECK(inspect->condition_eligible);
    CHECK(inspect->target_available);
    CHECK(exit->condition_eligible);
    CHECK(exit->target_available);
    CHECK(alpha->condition_eligible);
    CHECK(alpha->target_available);
    CHECK(inspect->target == compiled::ResolvedHotspotTarget{compiled::FeatureInteractionSubject{
                                 RoomFeatureRef{id<RoomId>("start"), id<FeatureId>("door")}}});
    CHECK(alpha->target == compiled::ResolvedHotspotTarget{
                               compiled::FeatureInteractionSubject{InteractableFeatureRef{
                                   id<InteractableInstanceId>("key"), id<FeatureId>("surface")}}});

    auto runtime = project_snapshot(project, state, &resolution.value().presentation);
    REQUIRE(runtime);
    REQUIRE(runtime.value().publication.hotspots.size() == 3);
    CHECK(std::count_if(runtime.value().publication.hotspots.begin(),
                        runtime.value().publication.hotspots.end(), [](const auto& hotspot) {
                            return hotspot.condition_eligible && !hotspot.target_available;
                        }) == 0);
    CHECK(std::any_of(runtime.value().publication.hotspots.begin(),
                      runtime.value().publication.hotspots.end(), [](const auto& hotspot) {
                          return std::holds_alternative<AlphaHotspotShape>(hotspot.shape);
                      }));

    const auto owner = state.current_room_presentation_owner();
    REQUIRE(owner);
    RoomStageProjection runtime_stages;
    REQUIRE(runtime_stages.recompose(
        project, world,
        {{*owner, id<RoomId>("start"), world.resolved_configuration(id<RoomId>("start")),
          runtime.value(), resolution.value().presentation.overlays}}));
    const auto& mounted = runtime_stages.snapshot().stages.front();
    const auto key_node = std::ranges::find_if(mounted.nodes, [](const auto& node) {
        return std::ranges::any_of(node.attachments, [](const auto& attachment) {
            const auto* region = std::get_if<InputRegion>(&attachment);
            return region && region->id.text() == "key-alpha" && region->admits_input;
        });
    });
    REQUIRE(key_node != mounted.nodes.end());
    const SpatialHitResult hit{
        key_node->occurrence, id<InputRegionId>("key-alpha"), {}, {}, std::nullopt, std::nullopt,
        std::nullopt};
    auto semantic_metadata = runtime.value().publication;
    // This fixture starts in Flow mode; the explicit Current Room mount above
    // models exploration, which is the only mode admitting semantic Hotspots.
    semantic_metadata.mode = PresentationRuntimeMode::Room;
    REQUIRE(RoomStageProjection::semantic_hotspot_target(runtime_stages.snapshot(),
                                                         semantic_metadata, hit) == alpha->target);

    auto focused = RoomLoweringDraftBuilder::prepare(
        resolution.value(), visual_catalog(project, state, resolution.value()));
    REQUIRE(focused);
    REQUIRE(focused.value().publication.hotspots.size() == 3);
    CHECK(std::count_if(focused.value().publication.hotspots.begin(),
                        focused.value().publication.hotspots.end(), [](const auto& hotspot) {
                            return hotspot.condition_eligible && !hotspot.target_available;
                        }) == 0);
    CHECK(std::any_of(focused.value().publication.hotspots.begin(),
                      focused.value().publication.hotspots.end(), [](const auto& hotspot) {
                          return std::holds_alternative<AlphaHotspotShape>(hotspot.shape);
                      }));

    // The focused preview does not load a full CompiledProject or RuntimeWorld.
    // Its bounded resource catalog must still lower the same visible geometry and Regions.
    const auto* definition = project.find_room(id<RoomId>("start"));
    REQUIRE(definition);
    const RoomStageGeometry geometry{&definition->presentation_space, definition->anchors,
                                     definition->placements, definition->hotspots,
                                     definition->overlays};
    const RoomStageCatalog catalog{
        {1920, 1080},
        {},
        {},
        [&](const InteractableInstanceId& instance) -> const compiled::InteractablePresentation* {
            const auto* config = world.resolved_configuration(instance);
            return config ? &config->presentation : nullptr;
        }};
    const StageOccurrences previous;
    const RoomStageSource room{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                               id<RoomId>("start"),
                               nullptr,
                               focused.value(),
                               resolution.value().presentation.overlays,
                               {},
                               true,
                               nullptr,
                               &geometry};
    auto stages = RoomStageProjection::prepare(previous, catalog, {room});
    REQUIRE(stages);
    REQUIRE(stages.value().snapshot().stages.size() == 1);
    const auto& stage = stages.value().snapshot().stages.front();
    const auto placeholder = std::ranges::find_if(
        stage.nodes, [](const auto& node) { return node.authoring_layout_placeholder; });
    REQUIRE(placeholder != stage.nodes.end());
    REQUIRE(placeholder->canvas_bounds);
    CHECK(placeholder->attachments.empty());
    // The golden interaction fixture already contains key-placement,
    // with a Layout reference and a normalized 0.2 x 0.2 rectangle.
    CHECK(placeholder->authored.path ==
          StageNodePath{id<StageNodeId>("placement-13-key-placement")});
    CHECK(placeholder->canvas_bounds->width == Catch::Approx(384));
    CHECK(placeholder->canvas_bounds->height == Catch::Approx(216));
    REQUIRE(placeholder->room_authoring_target);
    CHECK(std::get<RoomPlacementId>(*placeholder->room_authoring_target) ==
          id<RoomPlacementId>("key-placement"));
    std::size_t regions = 0;
    bool alpha_region = false;
    for (const auto& node : stage.nodes) {
        for (const auto& attachment : node.attachments) {
            if (const auto* region = std::get_if<InputRegion>(&attachment)) {
                ++regions;
                alpha_region |= region->sample_visual_alpha;
                CHECK_FALSE(region->admits_input);
            }
        }
    }
    CHECK(regions >= focused.value().publication.hotspots.size());
    CHECK(alpha_region);
    CHECK_FALSE(
        std::get<ViewportOutput>(stages.value().snapshot().outputs.front().target).admits_input);
}

TEST_CASE("inert Hotspots remain authored geometry but never enter runtime interaction projection")
{
    const auto project = hotspot_fixture(true);

    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    REQUIRE(state.room_visit());

    RuntimeWorld world(project, state);
    RoomPresentationResolver resolver;
    auto resolution = resolver.resolve(
        project, world, state, *state.room_visit(),
        [](const Condition&) { return Result<bool, Diagnostics>::success(true); },
        [&project](const TextSource& source) {
            return Result<std::string, Diagnostics>::success(resolve_text(project, source));
        });
    REQUIRE(resolution);

    const auto& hotspots = resolution.value().presentation.hotspots;
    CHECK(hotspots.size() == 1);
    CHECK(std::ranges::none_of(hotspots, [](const auto& hotspot) {
        return std::visit(
            [](const auto& ref) { return ref.hotspot_id == id<HotspotId>("inspect-door"); },
            hotspot.ref);
    }));
    CHECK(std::ranges::none_of(hotspots, [](const auto& hotspot) {
        return std::visit(
            [](const auto& ref) { return ref.hotspot_id == id<HotspotId>("key-alpha"); },
            hotspot.ref);
    }));

    auto runtime = project_snapshot(project, state, &resolution.value().presentation);
    REQUIRE(runtime);
    CHECK(runtime.value().publication.hotspots.size() == 1);
}

TEST_CASE("presentation projector represents absent optional families explicitly")
{
    const auto project = fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto& state = created.value();
    auto projected = project_snapshot(project, state);
    REQUIRE(projected);
    CHECK_FALSE(projected.value().background);
    CHECK(projected.value().actors.empty());
    CHECK(projected.value().interactables.empty());
    CHECK(projected.value().props.empty());
    CHECK(projected.value().environments.empty());
    CHECK(projected.value().publication.layouts.empty());
    CHECK_FALSE(projected.value().publication.text_and_choice.text);
    CHECK_FALSE(projected.value().publication.text_and_choice.choice);
}

TEST_CASE("active Room projection requires its complete resolved presentation")
{
    const auto project = fixture();
    auto state = representative_state(project);
    auto projected = project_snapshot(project, state);
    REQUIRE_FALSE(projected);
    CHECK(projected.error().front().code == "presentation.room_resolution_unavailable");
}

TEST_CASE("background precedence is Scene current Room named Room session then baseline")
{
    const auto project = fixture();
    auto state = representative_state(project);
    const auto room = resolve_room(project, state);
    REQUIRE(state.current_room_presentation_owner());
    const auto scene = std::get<SceneFrame>(state.flow_stack().back());
    const ScenePresentationOwner scene_owner{scene.frame_id, scene.scene};
    const RoomPresentationOwner room_owner{id<RoomId>("start")};
    const auto make_background = [](const char* color) {
        return compiled::BackgroundPresentation{std::nullopt, std::string{color},
                                                compiled::BackgroundFit::Cover, std::nullopt};
    };
    REQUIRE(state.set_background(project, room_owner, make_background("#220000")));
    REQUIRE(state.set_background(project, *state.current_room_presentation_owner(),
                                 make_background("#003300")));
    REQUIRE(state.set_background(project, scene_owner, make_background("#000044")));

    auto projected = project_snapshot(project, state, &room);
    REQUIRE(projected);
    CHECK(projected.value().background->color == "#000044");
    REQUIRE(state.remove_background_override(scene_owner));
    projected = project_snapshot(project, state, &room);
    REQUIRE(projected);
    CHECK(projected.value().background->color == "#003300");
    REQUIRE(state.remove_background_override(*state.current_room_presentation_owner()));
    projected = project_snapshot(project, state, &room);
    REQUIRE(projected);
    CHECK(projected.value().background->color == "#220000");
    REQUIRE(state.remove_background_override(room_owner));
    projected = project_snapshot(project, state, &room);
    REQUIRE(projected);
    CHECK(projected.value().background->color == "#112233");
    REQUIRE(state.remove_background_override(state.session_presentation_owner()));
    projected = project_snapshot(project, state, &room);
    REQUIRE(projected);
    CHECK(projected.value().background->color == "#101820");
}

TEST_CASE("presentation projector canonicalizes every multi-instance family")
{
    const auto project = fixture();
    auto state = representative_state(project);
    REQUIRE(state.set_layout(project, compiled::LayoutSlot::Custom, id<LayoutId>("hud-inline")));
    REQUIRE(state.upsert_desired_audio(
        project, DesiredAudioInstance{.instance = id<DesiredAudioInstanceId>("rain-left"),
                                      .owner = state.session_presentation_owner(),
                                      .purpose = compiled::AudioPurpose::Ambience,
                                      .pause_policy = compiled::AudioPausePolicy::Gameplay,
                                      .asset = id<AssetId>("audio-voice"),
                                      .gain = 0.5}));
    REQUIRE(state.upsert_desired_audio(
        project, DesiredAudioInstance{.instance = id<DesiredAudioInstanceId>("rain-right"),
                                      .owner = state.session_presentation_owner(),
                                      .purpose = compiled::AudioPurpose::Ambience,
                                      .pause_policy = compiled::AudioPausePolicy::Gameplay,
                                      .asset = id<AssetId>("audio-voice"),
                                      .gain = 0.4}));
    const auto room = resolve_room(project, state);
    auto first = project_snapshot(project, state, &room);
    auto second = project_snapshot(project, state, &room);
    REQUIRE(first);
    REQUIRE(second);
    CHECK(first.value() == second.value());
    CHECK(std::is_sorted(
        first.value().actors.begin(), first.value().actors.end(), [](const auto& a, const auto& b) {
            return std::tie(a.plane, a.order, a.key) < std::tie(b.plane, b.order, b.key);
        }));
    CHECK(std::is_sorted(first.value().publication.layouts.begin(),
                         first.value().publication.layouts.end(), [](const auto& a, const auto& b) {
                             return std::tie(a.policy.plane, a.policy.local_order, a.key) <
                                    std::tie(b.policy.plane, b.policy.local_order, b.key);
                         }));
    REQUIRE(first.value().publication.desired_audio.size() == 3);
    CHECK(first.value().publication.desired_audio[0].purpose == compiled::AudioPurpose::Music);
    CHECK(first.value().publication.desired_audio[1].purpose == compiled::AudioPurpose::Ambience);
    CHECK(first.value().publication.desired_audio[2].purpose == compiled::AudioPurpose::Ambience);
}

TEST_CASE("Layout Mount contracts keep owner-qualified identity and reevaluate bindings")
{
    const auto project = layout_contract_fixture();
    const auto input_id = id<LayoutInputId>("count");
    const auto signal_id = id<LayoutSignalId>("confirmed");
    const auto field_id = id<LayoutSignalFieldId>("choice");

    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    const auto key =
        MountedLayoutPresentationKey{ScopedLayoutMountKey{id<ScopedLayoutInstanceId>("widget")}};
    const auto session_owner = PresentationOwner{state.session_presentation_owner()};
    const auto current_room_owner = PresentationOwner{*state.current_room_presentation_owner()};
    const auto mount = [&](PresentationOwner owner) {
        return DesiredMountedLayout{key,
                                    std::move(owner),
                                    id<LayoutId>("contract-layout"),
                                    reserved_layout_policy(compiled::LayoutSlot::Custom),
                                    {},
                                    PresentationCompositionGroup::Interface,
                                    std::nullopt,
                                    {{input_id, LayoutVariableBinding{id<PropertyId>("count")}}},
                                    {signal_id}};
    };
    REQUIRE(state.upsert_mounted_layout(project, mount(session_owner)));
    REQUIRE(state.upsert_mounted_layout(project, mount(current_room_owner)));
    REQUIRE(state.mounted_layouts().size() >= 2);

    const auto room = resolve_room(project, state);
    auto snapshot = project_snapshot(project, state, &room);
    if (!snapshot)
        for (const auto& diagnostic : snapshot.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(snapshot);
    const auto* session_mount = find_layout(snapshot.value(), session_owner, key);
    const auto* room_mount = find_layout(snapshot.value(), current_room_owner, key);
    REQUIRE(session_mount);
    REQUIRE(room_mount);
    REQUIRE(session_mount->occurrence);
    REQUIRE(room_mount->occurrence);
    CHECK(*session_mount->occurrence != *room_mount->occurrence);
    REQUIRE(session_mount->inputs.size() == 1);
    CHECK(session_mount->inputs[0].value == RuntimeValue{std::int64_t{2}});

    PropertyResolver properties(project, state);
    REQUIRE(properties.set_global(id<PropertyId>("count"), RuntimeValue{std::int64_t{7}}));
    snapshot = project_snapshot(project, state, &room);
    REQUIRE(snapshot);
    session_mount = find_layout(snapshot.value(), session_owner, key);
    REQUIRE(session_mount);
    REQUIRE(session_mount->occurrence);
    const auto occurrence = *session_mount->occurrence;
    REQUIRE(session_mount->inputs.size() == 1);
    CHECK(session_mount->inputs[0].value == RuntimeValue{std::int64_t{7}});

    auto invalid = mount(session_owner);
    invalid.inputs.push_back(
        {id<LayoutInputId>("undeclared"), LayoutLiteralInput{RuntimeValue{std::int64_t{1}}}});
    CHECK_FALSE(state.upsert_mounted_layout(project, std::move(invalid)));
    const auto existing = std::find_if(
        state.mounted_layouts().begin(), state.mounted_layouts().end(),
        [&](const auto& value) { return value.owner == session_owner && value.key == key; });
    REQUIRE(existing != state.mounted_layouts().end());
    REQUIRE(existing->occurrence);
    CHECK(*existing->occurrence == occurrence);
    CHECK(existing->inputs.size() == 1);

    REQUIRE(state.validate_layout_signal(project, session_owner, key, occurrence, signal_id,
                                         {{field_id, RuntimeValue{std::int64_t{3}}}}));

    auto policy_update = mount(session_owner);
    policy_update.policy.local_order = 42;
    policy_update.policy.visibility = LayoutVisibility::Hidden;
    REQUIRE(state.upsert_mounted_layout(project, std::move(policy_update)));
    auto updated = std::find_if(
        state.mounted_layouts().begin(), state.mounted_layouts().end(),
        [&](const auto& value) { return value.owner == session_owner && value.key == key; });
    REQUIRE(updated != state.mounted_layouts().end());
    REQUIRE(updated->occurrence);
    CHECK(*updated->occurrence == occurrence);
    CHECK(updated->policy.local_order == 42);
    CHECK(updated->policy.visibility == LayoutVisibility::Hidden);

    auto replacement = DesiredMountedLayout{key,
                                            session_owner,
                                            id<LayoutId>("hud-assets"),
                                            reserved_layout_policy(compiled::LayoutSlot::Custom),
                                            {},
                                            PresentationCompositionGroup::Interface,
                                            std::nullopt,
                                            {},
                                            {}};
    REQUIRE(state.upsert_mounted_layout(project, std::move(replacement)));
    const auto replaced = std::find_if(
        state.mounted_layouts().begin(), state.mounted_layouts().end(),
        [&](const auto& value) { return value.owner == session_owner && value.key == key; });
    REQUIRE(replaced != state.mounted_layouts().end());
    REQUIRE(replaced->occurrence);
    CHECK(*replaced->occurrence != occurrence);
    CHECK(replaced->layout == id<LayoutId>("hud-assets"));
    auto stale = state.validate_layout_signal(project, session_owner, key, occurrence, signal_id,
                                              {{field_id, RuntimeValue{std::int64_t{3}}}});
    REQUIRE_FALSE(stale);
    REQUIRE_FALSE(stale.error().empty());
    CHECK(stale.error().front().code == "runtime.stale_layout_signal");
}

TEST_CASE("Layout State Slots survive unmount and expire with their semantic scope")
{
    const auto project = layout_contract_fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));

    const auto key =
        MountedLayoutPresentationKey{ScopedLayoutMountKey{id<ScopedLayoutInstanceId>("stateful")}};
    const auto mount_current_room = [&]() {
        return DesiredMountedLayout{
            key,
            PresentationOwner{*state.current_room_presentation_owner()},
            id<LayoutId>("contract-layout"),
            reserved_layout_policy(compiled::LayoutSlot::Custom),
            {},
            PresentationCompositionGroup::Interface,
            std::nullopt,
            {{id<LayoutInputId>("count"), LayoutVariableBinding{id<PropertyId>("count")}}},
            {id<LayoutSignalId>("confirmed")}};
    };
    REQUIRE(state.upsert_mounted_layout(project, mount_current_room()));
    auto mounted = std::find_if(state.mounted_layouts().begin(), state.mounted_layouts().end(),
                                [&](const auto& value) { return value.key == key; });
    REQUIRE(mounted != state.mounted_layouts().end());
    REQUIRE(mounted->occurrence);
    auto owner = mounted->owner;
    auto occurrence = *mounted->occurrence;

    auto visit_default =
        state.layout_state(project, owner, key, occurrence, LayoutStateScope::Visit);
    REQUIRE(visit_default);
    REQUIRE(visit_default.value());
    CHECK(*visit_default.value() == PersistableValue{std::int64_t{1}});

    REQUIRE(state.commit_layout_state(project, owner, key, occurrence, LayoutStateScope::Visit,
                                      PersistableValue{std::int64_t{2}}));
    REQUIRE(state.commit_layout_state(project, owner, key, occurrence, LayoutStateScope::Room,
                                      PersistableValue{std::int64_t{3}}));
    REQUIRE(state.commit_layout_state(project, owner, key, occurrence, LayoutStateScope::Session,
                                      PersistableValue{std::int64_t{4}}));
    const auto slots_before_unmount = state.layout_state_slots();
    REQUIRE(slots_before_unmount.size() == 3);

    REQUIRE(state.remove_mounted_layout(key, owner));
    CHECK(state.layout_state_slots().size() == 3);
    REQUIRE(state.upsert_mounted_layout(project, mount_current_room()));
    mounted = std::find_if(state.mounted_layouts().begin(), state.mounted_layouts().end(),
                           [&](const auto& value) { return value.key == key; });
    REQUIRE(mounted != state.mounted_layouts().end());
    REQUIRE(mounted->occurrence);
    owner = mounted->owner;
    occurrence = *mounted->occurrence;
    auto room_value = state.layout_state(project, owner, key, occurrence, LayoutStateScope::Room);
    REQUIRE(room_value);
    REQUIRE(room_value.value());
    CHECK(*room_value.value() == PersistableValue{std::int64_t{3}});

    auto invalid =
        state.commit_layout_state(project, owner, key, occurrence, LayoutStateScope::Room,
                                  PersistableValue{std::string("wrong")});
    REQUIRE_FALSE(invalid);
    room_value = state.layout_state(project, owner, key, occurrence, LayoutStateScope::Room);
    REQUIRE(room_value);
    REQUIRE(room_value.value());
    CHECK(*room_value.value() == PersistableValue{std::int64_t{3}});

    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    CHECK(state.layout_state_slots().size() == 2);
    REQUIRE(state.upsert_mounted_layout(project, mount_current_room()));
    mounted = std::find_if(state.mounted_layouts().begin(), state.mounted_layouts().end(),
                           [&](const auto& value) { return value.key == key; });
    REQUIRE(mounted != state.mounted_layouts().end());
    REQUIRE(mounted->occurrence);
    owner = mounted->owner;
    occurrence = *mounted->occurrence;
    visit_default = state.layout_state(project, owner, key, occurrence, LayoutStateScope::Visit);
    REQUIRE(visit_default);
    REQUIRE(visit_default.value());
    CHECK(*visit_default.value() == PersistableValue{std::int64_t{1}});
    room_value = state.layout_state(project, owner, key, occurrence, LayoutStateScope::Room);
    REQUIRE(room_value);
    REQUIRE(room_value.value());
    CHECK(*room_value.value() == PersistableValue{std::int64_t{3}});

    REQUIRE(state.clear_layout_state(project, owner, key, occurrence, LayoutStateScope::Room));
    room_value = state.layout_state(project, owner, key, occurrence, LayoutStateScope::Room);
    REQUIRE(room_value);
    REQUIRE(room_value.value());
    CHECK(*room_value.value() == PersistableValue{std::int64_t{1}});
}

TEST_CASE("Layout State Slot rejects incompatible remount without consuming retained state")
{
    const auto project = layout_contract_fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));

    const auto key = MountedLayoutPresentationKey{
        ScopedLayoutMountKey{id<ScopedLayoutInstanceId>("stateful-remount")}};
    const auto owner = PresentationOwner{*state.current_room_presentation_owner()};
    const auto mount = [&](const LayoutId& layout) {
        return DesiredMountedLayout{
            key,
            owner,
            layout,
            reserved_layout_policy(compiled::LayoutSlot::Custom),
            {},
            PresentationCompositionGroup::Interface,
            std::nullopt,
            {{id<LayoutInputId>("count"), LayoutVariableBinding{id<PropertyId>("count")}}},
            {id<LayoutSignalId>("confirmed")}};
    };

    REQUIRE(state.upsert_mounted_layout(project, mount(id<LayoutId>("contract-layout"))));
    const auto mounted =
        std::find_if(state.mounted_layouts().begin(), state.mounted_layouts().end(),
                     [&](const auto& value) { return value.owner == owner && value.key == key; });
    REQUIRE(mounted != state.mounted_layouts().end());
    REQUIRE(mounted->occurrence);
    REQUIRE(state.commit_layout_state(project, owner, key, *mounted->occurrence,
                                      LayoutStateScope::Room, PersistableValue{std::int64_t{9}}));
    REQUIRE(state.remove_mounted_layout(key, owner));

    auto incompatible =
        state.upsert_mounted_layout(project, mount(id<LayoutId>("contract-layout-string")));
    REQUIRE_FALSE(incompatible);
    REQUIRE_FALSE(incompatible.error().empty());
    CHECK(incompatible.error().front().code == "runtime.layout_state_reconstruction_failed");
    REQUIRE(state.layout_state_slots().size() == 1);
    CHECK(state.layout_state_slots().front().layout == id<LayoutId>("contract-layout"));
    CHECK(state.layout_state_slots().front().value == PersistableValue{std::int64_t{9}});
    CHECK(
        std::none_of(state.mounted_layouts().begin(), state.mounted_layouts().end(),
                     [&](const auto& value) { return value.owner == owner && value.key == key; }));
}

TEST_CASE("Layout State Slot validation ignores unrelated semantic scope owners")
{
    const auto project = layout_contract_fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));

    const auto key = MountedLayoutPresentationKey{
        ScopedLayoutMountKey{id<ScopedLayoutInstanceId>("room-scoped-state")}};
    const auto current_owner = PresentationOwner{*state.current_room_presentation_owner()};
    REQUIRE(state.upsert_mounted_layout(
        project, DesiredMountedLayout{
                     key,
                     current_owner,
                     id<LayoutId>("contract-layout"),
                     reserved_layout_policy(compiled::LayoutSlot::Custom),
                     {},
                     PresentationCompositionGroup::Interface,
                     std::nullopt,
                     {{id<LayoutInputId>("count"), LayoutVariableBinding{id<PropertyId>("count")}}},
                     {id<LayoutSignalId>("confirmed")}}));
    const auto mounted = std::find_if(
        state.mounted_layouts().begin(), state.mounted_layouts().end(),
        [&](const auto& value) { return value.owner == current_owner && value.key == key; });
    REQUIRE(mounted != state.mounted_layouts().end());
    REQUIRE(mounted->occurrence);
    REQUIRE(state.commit_layout_state(project, current_owner, key, *mounted->occurrence,
                                      LayoutStateScope::Room, PersistableValue{std::int64_t{9}}));
    REQUIRE(state.remove_mounted_layout(key, current_owner));

    const auto hall_owner = PresentationOwner{RoomPresentationOwner{id<RoomId>("hall")}};
    REQUIRE(state.upsert_mounted_layout(
        project, DesiredMountedLayout{key,
                                      hall_owner,
                                      id<LayoutId>("hud-assets"),
                                      reserved_layout_policy(compiled::LayoutSlot::Custom),
                                      {},
                                      PresentationCompositionGroup::Interface,
                                      std::nullopt,
                                      {},
                                      {}}));
    REQUIRE(state.layout_state_slots().size() == 1);
    CHECK(state.layout_state_slots().front().layout == id<LayoutId>("contract-layout"));
}

TEST_CASE("Stage publication preparation preserves occurrence identity and is failure atomic")
{
    const auto project = fixture();
    auto state = representative_state(project);
    const auto room = resolve_room(project, state);
    RuntimeWorld world(project, state);
    noveltea::presentation::RuntimePresentationModel model;
    StageOccurrences occurrences;
    StageProjectionTransaction initial{occurrences};
    auto first = model.project(project, world, state, &room, nullptr, &initial);
    REQUIRE(first);
    REQUIRE(initial.candidate);
    occurrences = std::move(*initial.candidate);
    StageProjectionTransaction repeated{occurrences};
    auto same = model.project(project, world, state, &room, nullptr, &repeated);
    REQUIRE(same);
    REQUIRE(repeated.candidate);
    CHECK(repeated.candidate->snapshot() == occurrences.snapshot());
    CHECK(same.value() == first.value());

    state.clear_presented_text();
    StageProjectionTransaction changed{occurrences};
    auto next = model.project(project, world, state, &room, nullptr, &changed);
    REQUIRE(next);
    REQUIRE(changed.candidate);
    CHECK(next.value().text_and_choice != first.value().text_and_choice);
    CHECK(changed.candidate->snapshot() == occurrences.snapshot());
    const auto before = occurrences.snapshot();

    std::ifstream input(std::string(NOVELTEA_SOURCE_DIR) +
                        "/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json");
    const std::string json((std::istreambuf_iterator<char>(input)), {});
    auto minimal = decode_compiled_project(nlohmann::json::parse(json), "minimal.json");
    REQUIRE(minimal);
    RuntimeWorld minimal_world(minimal.value(), state);
    StageProjectionTransaction rejected{occurrences};
    auto failed = model.project(minimal.value(), minimal_world, state, &room, nullptr, &rejected);
    REQUIRE_FALSE(failed);
    REQUIRE(failed.error().size() > 1);
    CHECK(std::any_of(failed.error().begin(), failed.error().end(), [](const auto& diagnostic) {
        return diagnostic.code == "presentation.unresolved_reference";
    }));
    // Effective Gameplay Instance configuration is session-owned, so the comprehensive-state actor
    // remains resolvable even while this test deliberately projects against a minimal immutable
    // Project. Missing Project resources still reject the candidate and must not replace
    // publication.
    CHECK_FALSE(rejected.candidate);
    CHECK(occurrences.snapshot() == before);
}
