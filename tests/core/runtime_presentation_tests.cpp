#include "../support/json_catch_string_makers.hpp"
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
#include <noveltea/core/json_access.hpp>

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
    auto document = noveltea::core::json_access::parse(source).value();
    auto* stage =
        noveltea::test_support::json_object_by_id(document["stages"], "room:start:default");
    REQUIRE(stage);
    (*stage)["cast"] = noveltea::core::json_access::parse(R"([
      {"id":"hero-cast","node":["key-placement"],"character":{"kind":"character","id":"hero"},
       "condition":{"kind":"always"}}
    ])")
                           .value();
    auto decoded = decode_compiled_project(document, "scene-program.json");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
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
    auto document = noveltea::core::json_access::parse(source).value();
    jsoncons::json animation;
    animation["id"] = "rain";
    animation["canvas"] = jsoncons::json::object({{"width", 64}, {"height", 32}});
    animation["defaultMotionId"] = "fall";
    jsoncons::json motion;
    motion["id"] = "fall";
    motion["kind"] = "sprite-sequence";
    motion["markers"] =
        jsoncons::json::array({jsoncons::json::object({{"id", "settled"}, {"timeMs", 75}})});
    motion["frames"] = jsoncons::json::array(
        {jsoncons::json::object(
             {{"image", jsoncons::json::object({{"kind", "asset"}, {"id", "image-main"}})},
              {"durationMs", 75}}),
         jsoncons::json::object(
             {{"image", jsoncons::json::object({{"kind", "asset"}, {"id", "image-main"}})},
              {"durationMs", 125}})});
    auto still = motion;
    still["id"] = "still";
    still["markers"] = jsoncons::json::array();
    still["frames"] = jsoncons::json::array({jsoncons::json::object(
        {{"image", jsoncons::json::object({{"kind", "asset"}, {"id", "image-main"}})},
         {"durationMs", 100}})});
    animation["motions"] = jsoncons::json::array({std::move(motion), std::move(still)});
    document["resources"]["animations"] = jsoncons::json::array({std::move(animation)});
    auto* stage =
        noveltea::test_support::json_object_by_id(document["stages"], "room:start:default");
    REQUIRE(stage);
    (*stage)["nodes"].push_back(noveltea::core::json_access::parse(R"({
      "id":"rain","visual":{"kind":"animation","animation":{"kind":"animation","id":"rain"},"motionId":null,"playback":null},
      "materialApplication":{"material":{"kind":"material","id":"sprite-material"},"parameters":[],"textures":[]},
      "bounds":{"x":0,"y":0,"width":1920,"height":1080},"plane":"world-overlay","painterOrder":4,
      "visualClock":"unscaled-presentation","scrollPerSecond":[0,0],"visualOpacity":0.8
    })")
                                    .value());
    auto* key =
        noveltea::test_support::json_object_by_id(document["definitions"]["interactables"], "key");
    REQUIRE(key != nullptr);
    (*key)["presentation"]["visual"] = jsoncons::json::object(
        {{"kind", "animation"},
         {"animation", jsoncons::json::object({{"kind", "animation"}, {"id", "rain"}})},
         {"motionId", nullptr}});
    (*key)["presentation"]["visual"]["playback"] = nullptr;
    (*key)["presentation"]["inputRegions"] = jsoncons::json::array({jsoncons::json::object(
        {{"id", "alpha"},
         {"label", "Key"},
         {"condition", jsoncons::json::object({{"kind", "always"}})},
         {"inputOrder", 0},
         {"highlight", jsoncons::json::object({{"kind", "none"}})},
         {"target", jsoncons::json::object({{"kind", "owner"}})},
         {"cursor", nullptr},
         {"sampleVisualAlpha", true},
         {"shape", jsoncons::json::object(
                       {{"kind", "rect"},
                        {"bounds",
                         jsoncons::json::object({{"x", 0}, {"y", 0}, {"width", 1}, {"height", 1}})},
                        {"motionTracks", jsoncons::json::array()}})}})});
    auto decoded = decode_compiled_project(document, "animation-room.json");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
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
    auto document = noveltea::core::json_access::parse(source).value();
    auto& scenes = document["definitions"]["scenes"];
    auto opening =
        std::find_if((scenes).array_range().begin(), (scenes).array_range().end(),
                     [](const jsoncons::json& value) { return value["id"] == "opening"; });
    REQUIRE(opening != (scenes).array_range().end());
    (*opening)["stage"] = jsoncons::json::object({
        {"kind", "staged-room"},
        {"room", jsoncons::json::object({{"kind", "room"}, {"id", "hall"}})},
    });
    auto decoded = decode_compiled_project(document, "staged-scene-program.json");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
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
    auto document = noveltea::core::json_access::parse(source).value();
    auto* stage =
        noveltea::test_support::json_object_by_id(document["stages"], "room:start:default");
    REQUIRE(stage);
    (*stage)["nodes"].push_back(
        noveltea::core::json_access::parse(
            R"({"id":"desk","anchor":true,"bounds":{"x":0,"y":0,"width":384,"height":324},"transform":{"position":[960,108,0]}})")
            .value());
    auto decoded = decode_compiled_project(document, "scene-program-focus.json");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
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
    auto document = noveltea::core::json_access::parse(source).value();
    if (inert_targets) {
        auto& bindings = document["roomStageMounts"]["start"][0]["regionBindings"];
        auto room_hotspot =
            std::find_if((bindings).array_range().begin(), (bindings).array_range().end(),
                         [](const auto& value) { return value["regionId"] == "inspect-door"; });
        REQUIRE(room_hotspot != (bindings).array_range().end());
        bindings.erase(room_hotspot);

        auto interactable =
            std::find_if((document["definitions"]["interactables"]).array_range().begin(),
                         (document["definitions"]["interactables"]).array_range().end(),
                         [](const auto& value) { return value["id"] == "key"; });
        REQUIRE(interactable != (document["definitions"]["interactables"]).array_range().end());
        (*interactable)["presentation"]["inputRegions"][0]["target"] =
            jsoncons::json::object({{"kind", "none"}});
    }
    auto decoded = decode_compiled_project(document, "interaction-program.json");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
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
    auto document = noveltea::core::json_access::parse(source).value();

    auto material =
        std::find_if((document["resources"]["materialInterfaces"]).array_range().begin(),
                     (document["resources"]["materialInterfaces"]).array_range().end(),
                     [](const auto& value) { return value["id"] == "sprite-material"; });
    REQUIRE(material != (document["resources"]["materialInterfaces"]).array_range().end());
    (*material)["parameters"] = jsoncons::json::array(
        {jsoncons::json::object(
             {{"name", "u_amount"}, {"type", "float"}, {"rendererBinding", nullptr}}),
         jsoncons::json::object(
             {{"name", "u_definition"}, {"type", "float"}, {"rendererBinding", nullptr}}),
         jsoncons::json::object(
             {{"name", "u_material"}, {"type", "float"}, {"rendererBinding", nullptr}}),
         jsoncons::json::object(
             {{"name", "u_renderer"}, {"type", "float"}, {"rendererBinding", "engine.time"}})});
    auto alternate_material = *material;
    alternate_material["id"] = "alternate-material";
    document["resources"]["materialInterfaces"].push_back(std::move(alternate_material));

    auto definition = std::find_if((document["definitions"]["interactables"]).array_range().begin(),
                                   (document["definitions"]["interactables"]).array_range().end(),
                                   [](const auto& value) { return value["id"] == "key"; });
    REQUIRE(definition != (document["definitions"]["interactables"]).array_range().end());
    (*definition)["presentation"]["materialParameters"] = jsoncons::json::array(
        {jsoncons::json::object(
             {{"name", "u_amount"},
              {"type", "float"},
              {"source",
               jsoncons::json::object(
                   {{"kind", "literal"},
                    {"value", jsoncons::json::object({{"type", "float"}, {"value", 0.25}})}})}}),
         jsoncons::json::object(
             {{"name", "u_definition"},
              {"type", "float"},
              {"source",
               jsoncons::json::object(
                   {{"kind", "literal"},
                    {"value", jsoncons::json::object({{"type", "float"}, {"value", 0.3}})}})}})});

    auto instance = std::find_if((document["interactableInstances"]).array_range().begin(),
                                 (document["interactableInstances"]).array_range().end(),
                                 [](const auto& value) { return value["id"] == "key"; });
    REQUIRE(instance != (document["interactableInstances"]).array_range().end());
    (*instance)["materialParameters"] = jsoncons::json::array({jsoncons::json::object(
        {{"name", "u_amount"},
         {"type", "float"},
         {"source",
          jsoncons::json::object(
              {{"kind", "literal"},
               {"value", jsoncons::json::object({{"type", "float"}, {"value", 0.5}})}})}})});

    auto* stage =
        noveltea::test_support::json_object_by_id(document["stages"], "room:start:default");
    REQUIRE(stage);
    auto* background = noveltea::test_support::json_object_by_id((*stage)["nodes"], "background");
    REQUIRE(background);
    (*background)["materialApplication"]["parameters"] =
        jsoncons::json::array({jsoncons::json::object(
            {{"name", "u_amount"},
             {"type", "float"},
             {"source",
              jsoncons::json::object(
                  {{"kind", "literal"},
                   {"value", jsoncons::json::object({{"type", "float"}, {"value", 0.4}})}})}})});
    (*background)["materialApplication"]["textures"] =
        jsoncons::json::array({jsoncons::json::object(
            {{"name", "s_overlay"},
             {"source", jsoncons::json::object({{"kind", "asset"}, {"id", "image-main"}})}})});
    (*stage)["cast"] = noveltea::core::json_access::parse(R"([
      {"id":"hero-cast","node":["key-placement"],"character":{"kind":"character","id":"hero"},
       "condition":{"kind":"always"},"profileId":"stage","poseId":"default","expressionId":"neutral"}
    ])")
                           .value();

    auto character = std::find_if((document["definitions"]["characters"]).array_range().begin(),
                                  (document["definitions"]["characters"]).array_range().end(),
                                  [](const auto& value) { return value["id"] == "hero"; });
    REQUIRE(character != (document["definitions"]["characters"]).array_range().end());
    auto& layer = (*character)["profiles"][0]["poses"][0]["layers"][0];
    layer["materialParameters"] = jsoncons::json::array({jsoncons::json::object(
        {{"name", "u_amount"},
         {"type", "float"},
         {"source",
          jsoncons::json::object(
              {{"kind", "literal"},
               {"value", jsoncons::json::object({{"type", "float"}, {"value", 0.6}})}})}})});
    layer["materialTextures"] = jsoncons::json::array({jsoncons::json::object(
        {{"name", "s_overlay"},
         {"source", jsoncons::json::object({{"kind", "asset"}, {"id", "image-main"}})}})});
    auto& expression_layer = (*character)["expressions"][0]["profiles"][0]["layers"][0];
    expression_layer["materialParameters"] = jsoncons::json::array({jsoncons::json::object(
        {{"name", "u_amount"},
         {"type", "float"},
         {"source",
          jsoncons::json::object(
              {{"kind", "literal"},
               {"value", jsoncons::json::object({{"type", "float"}, {"value", 0.6}})}})}})});
    expression_layer["materialTextures"] = jsoncons::json::array({jsoncons::json::object(
        {{"name", "s_overlay"},
         {"source", jsoncons::json::object({{"kind", "asset"}, {"id", "image-main"}})}})});

    auto decoded = decode_compiled_project(document, "scoped-material-parameters.json");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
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
    auto document = noveltea::core::json_access::parse(source).value();
    auto& dialogues = document["definitions"]["dialogues"];
    auto intro = std::find_if((dialogues).array_range().begin(), (dialogues).array_range().end(),
                              [](const jsoncons::json& value) { return value["id"] == "intro"; });
    REQUIRE(intro != (dialogues).array_range().end());
    (*intro)["stageSlots"] = jsoncons::json::array({
        jsoncons::json::object(
            {{"id", "speaker"},
             {"speakerSync", true},
             {"initial",
              jsoncons::json::object(
                  {{"character", jsoncons::json::object({{"kind", "character"}, {"id", "hero"}})},
                   {"profileId", "stage"},
                   {"poseId", "default"},
                   {"expressionId", "neutral"},
                   {"appearanceId", nullptr},
                   {"position", "left"},
                   {"offset", jsoncons::json::object({{"x", 10.0}, {"y", -5.0}})},
                   {"scale", 1.1},
                   {"visible", true}})}}),
    });
    (*intro)["mediaSlots"] = jsoncons::json::array();
    auto decoded = decode_compiled_project(document, "dialogue-presentation.json");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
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
    auto document = noveltea::core::json_access::parse(source).value();
    auto& layouts = document["resources"]["layouts"];
    auto layout =
        std::find_if((layouts).array_range().begin(), (layouts).array_range().end(),
                     [](const jsoncons::json& value) { return value["id"] == "hud-inline"; });
    REQUIRE(layout != (layouts).array_range().end());
    auto contract_layout = *layout;
    contract_layout["id"] = "contract-layout";
    contract_layout["contract"] = jsoncons::json::object({
        {"feeds", jsoncons::json::array()},
        {"inputs", jsoncons::json::array({jsoncons::json::object({{"id", "count"},
                                                                  {"type", "integer"},
                                                                  {"nullable", false},
                                                                  {"hasDefault", false},
                                                                  {"defaultValue", nullptr}})})},
        {"signals", jsoncons::json::array({jsoncons::json::object(
                        {{"id", "confirmed"},
                         {"fields", jsoncons::json::array(
                                        {jsoncons::json::object({{"id", "choice"},
                                                                 {"type", "integer"},
                                                                 {"nullable", false},
                                                                 {"required", true}})})}})})},
        {"state", jsoncons::json::object({{"type", "integer"},
                                          {"nullable", false},
                                          {"hasDefault", true},
                                          {"defaultValue", 1}})},
        {"hud", nullptr},
    });
    auto incompatible_layout = contract_layout;
    incompatible_layout["id"] = "contract-layout-string";
    incompatible_layout["contract"]["state"] = jsoncons::json::object({
        {"type", "string"},
        {"nullable", false},
        {"hasDefault", true},
        {"defaultValue", "default"},
    });
    layouts.push_back(std::move(contract_layout));
    layouts.push_back(std::move(incompatible_layout));
    auto decoded = decode_compiled_project(document, "layout-contract.json");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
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

Result<StageOccurrences, Diagnostics> mount_resolved_room(const CompiledProject& project,
                                                          const RuntimeWorld& world,
                                                          const SessionState& state,
                                                          const ResolvedRoomPresentation& resolved,
                                                          const PresentationLoweringDraft& draft)
{
    const auto owner = state.current_room_presentation_owner();
    REQUIRE(owner);
    auto cast = build_stage_cast_visuals(project, world, state, *owner, resolved.stage_drafts);
    REQUIRE(cast);
    RoomStageSource source{*owner, resolved.visit.room,
                           world.resolved_configuration(resolved.visit.room), draft,
                           resolved.overlays};
    source.stage_drafts = resolved.stage_drafts;
    source.region_targets = resolved.stage_region_targets;
    source.reachability = resolved.subject_reachability;
    source.stage_cast = cast.value();
    source.desired_transforms = &state.stage_desired_state();
    REQUIRE(project.spatial());
    auto result = RoomStageProjection::prepare(StageOccurrences{}, project, world, state, {source},
                                               *project.spatial());
    if (!result)
        for (const auto& diagnostic : result.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    return result;
}

const Visual* authored_visual(const StageSnapshot& snapshot, std::string_view id)
{
    for (const auto& stage : snapshot.stages)
        for (const auto& node : stage.nodes)
            if (node.key.address.terminal.size() == 1 &&
                node.key.address.terminal.front().text() == id)
                for (const auto& attachment : node.attachments)
                    if (const auto* visual = std::get_if<Visual>(&attachment))
                        return visual;
    return nullptr;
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

TEST_CASE("Model Character projection preserves upright alignment and semantic playback ownership",
          "[character]")
{
    const auto hero = id<CharacterId>("hero");
    const auto profile = id<CharacterPresentationProfileId>("model");
    const ActorPresentationKey actor_key = CharacterActorKey{hero};
    Model model{id<AssetId>("hero-model"), {0, std::nullopt, false, {}}, {}, {}};
    model.ozz_clip_count = 1;
    model.active_node_count = 1;
    model.playback_catalog =
        ModelPlaybackCatalog{{{1, {{0, ModelProperty::Translation}}}}, {}, {true}};
    model.playback_catalog->blocked_tracking_nodes.insert(0);
    model.character = CharacterModelPresentation{
        hero, profile, {{0, MotionTrackLoop::Loop, ModelClock::Gameplay, 1, false, 1}}};
    model.cast_shadows = false;
    PresentationActor actor{.key = actor_key,
                            .character = hero,
                            .profile = profile,
                            .pose = id<CharacterPoseId>("stand"),
                            .expression = id<CharacterExpressionId>("neutral"),
                            .visible = true,
                            .model = PresentationActorModel{
                                model, Transform{.position = {1, 2, 3}, .scale = {2, 2, 2}}}};
    PresentationLoweringDraft draft;
    const auto stage = id<StageId>("world");
    const auto slot = id<StageMountSlotId>("main");
    const auto anchor = id<StageNodeId>("anchor");
    const PresentationOwner owner = SessionPresentationOwner{PresentationSessionId::from_number(1)};
    SpatialDefinitions authored;
    authored.stages.emplace(stage, Stage{stage, StageSpace::World3D, {{.id = anchor}}, {}});
    RoomStageCatalog catalog{.reference_size = {800, 600}};
    RoomStageSource source{.owner = owner,
                           .room = std::nullopt,
                           .definition = nullptr,
                           .presentation = draft,
                           .overlays = {},
                           .mounts = {{slot, stage}}};
    std::vector<StageCastVisual> cast;
    SECTION("Stage cast attaches to the authored anchor")
    {
        cast.push_back({slot, {anchor}, actor});
        source.stage_cast = cast;
    }
    SECTION("Direct desired actor mounts on the primary World Stage")
    {
        draft.actors.push_back(actor);
    }
    auto projected = RoomStageProjection::prepare({}, catalog, {source}, authored);
    REQUIRE(projected);
    const StageNodeKey key{{owner, slot}, stage_actor_address(actor_key)};
    const auto alias = projected.value().snapshot().operation_aliases.find(key);
    const auto* node = projected.value().resolve(
        alias == projected.value().snapshot().operation_aliases.end() ? key : alias->second);
    REQUIRE(node);
    REQUIRE(node->attachments.size() == 1);
    CHECK(std::get<Model>(node->attachments.front()) == model);
    CHECK(node->authored_transform == actor.model->alignment);
    const auto local = local_matrix(node->authored_transform);
    REQUIRE(local);
    CHECK_FALSE(model_transform_mirrored(*local));
    REQUIRE(projected.value().bind_model_playback({}));
    CHECK(projected.value().snapshot().model_playback.empty());
    authored.stages.at(stage).space = StageSpace::Canvas2D;
    authored.stages.at(stage).tone_mapping = ToneMapping::None;
    const auto rejected = RoomStageProjection::prepare({}, catalog, {source}, authored);
    REQUIRE_FALSE(rejected);
    CHECK(std::ranges::any_of(rejected.error(), [](const auto& diagnostic) {
        return diagnostic.code == "model.cross_space";
    }));
}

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
        const auto owner = state.current_room_presentation_owner();
        REQUIRE(owner);
        auto visuals =
            build_stage_cast_visuals(project, world, state, *owner, resolved.stage_drafts);
        REQUIRE(visuals);
        if (visible) {
            REQUIRE(visuals.value().size() == 1);
            CHECK(visuals.value().front().actor.character == hero);
            CHECK(visuals.value().front().actor.enabled == enabled);
            CHECK(visuals.value().front().actor.visible);
        } else {
            CHECK(visuals.value().empty());
        }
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
    REQUIRE(caller_projection.candidate);
    occurrences = std::move(*caller_projection.candidate);
    REQUIRE(occurrences.snapshot().outputs.size() == 2);
    REQUIRE(occurrences.snapshot().stages.size() == 2);
    CHECK(occurrences.snapshot().stages.back().stage.text() == "room:hall:default");
    const auto& hall_nodes = occurrences.snapshot().stages.back().nodes;
    const auto hall_background = std::ranges::find_if(hall_nodes, [](const auto& node) {
        return node.key.address.terminal.size() == 1 &&
               node.key.address.terminal.front().text() == "background";
    });
    REQUIRE(hall_background != hall_nodes.end());
    REQUIRE(hall_background->canvas_bounds);
    CHECK(*hall_background->canvas_bounds == noveltea::Rect{0, 0, 1920, 1080});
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
    auto cast = build_stage_cast_visuals(project, world, state, *current_owner, room.stage_drafts);
    REQUIRE(cast);
    RoomStageSource current{*current_owner, room.visit.room, definition, snapshot.value(),
                            room.overlays};
    current.stage_drafts = room.stage_drafts;
    current.region_targets = room.stage_region_targets;
    current.reachability = room.subject_reachability;
    current.stage_cast = cast.value();
    const auto& frame = std::get<SceneFrame>(state.flow_stack().back());
    auto staged = current;
    staged.owner = ScenePresentationOwner{frame.frame_id, frame.scene};
    auto staged_cast =
        build_stage_cast_visuals(project, world, state, staged.owner, room.stage_drafts);
    REQUIRE(staged_cast);
    staged.stage_cast = staged_cast.value();
    RoomStageProjection projection;
    REQUIRE(project.spatial());
    REQUIRE(projection.recompose(project, world, state, {current}, *project.spatial()));
    const auto& initial = projection.snapshot();
    REQUIRE(initial.stages.size() == 1);
    REQUIRE(initial.outputs.size() == 1);
    CHECK(std::get<ViewportOutput>(initial.outputs.front().target).admits_input);
    const auto camera = initial.outputs.front().camera;
    CHECK(std::ranges::any_of(initial.stages.front().nodes, [](const auto& node) {
        return node.key.address.terminal.size() >= 2 &&
               std::ranges::any_of(node.attachments, [](const auto& attachment) {
                   return std::holds_alternative<Visual>(attachment);
               });
    }));
    REQUIRE(projection.recompose(project, world, state, {current, staged}, *project.spatial()));
    const auto& nested = projection.snapshot();
    REQUIRE(nested.stages.size() == 2);
    REQUIRE(nested.outputs.size() == 2);
    CHECK(nested.outputs.front().camera == camera);
    CHECK_FALSE(std::get<ViewportOutput>(nested.outputs.back().target).admits_input);
    CHECK(nested.outputs.back().camera != camera);
    CHECK(nested.stages.front().stage == nested.stages.back().stage);
    const auto child_camera = nested.outputs.back().camera;
    REQUIRE(projection.recompose(project, world, state, {current}, *project.spatial()));
    REQUIRE(projection.snapshot().outputs.size() == 1);
    CHECK(projection.snapshot().outputs.front().camera == camera);
    CHECK_FALSE(projection.resolve(child_camera));

    // Recomposition preserves the visible Room's node identities and attachments,
    // not a reconstructed five-family projection.
    const auto& restored = projection.snapshot().stages.front();
    CHECK(restored.key.owner == PresentationOwner{*current_owner});
    REQUIRE(projection.resolve(camera));
    CHECK(std::ranges::any_of(restored.nodes, [](const auto& node) {
        return node.key.address.terminal.size() >= 2 &&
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
    explicit_mounts.stage_drafts = {};
    explicit_mounts.stage_cast = {};
    explicit_mounts.region_targets = {};
    REQUIRE(projection.recompose(project, world, state, {explicit_mounts}, authored));
    REQUIRE(projection.snapshot().stages.size() == 2);
    CHECK(projection.snapshot().stages.front().key.slot == upper);
    CHECK(projection.snapshot().stages.back().key.slot == lower);
    const auto upper_camera = projection.snapshot().outputs.front().camera;
    explicit_mounts.mounts = {{upper, canvas_id}, {upper, canvas_id}};
    CHECK_FALSE(projection.recompose(project, world, state, {explicit_mounts}, authored));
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

TEST_CASE("Layered Expression weight switches discrete overrides at one half", "[character]")
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/dialogue-program.json");
    auto document =
        noveltea::core::json_access::parse(std::string((std::istreambuf_iterator<char>(input)), {}))
            .value();
    auto characters = document["definitions"]["characters"].array_range();
    auto& hero =
        *std::ranges::find_if(characters, [](const auto& value) { return value["id"] == "hero"; });
    // Only visibility distinguishes the three sources: Pose shows, neutral hides, angry shows.
    hero["profiles"][0]["poses"][0]["layers"][0]["visible"] = true;
    auto& neutral = hero["expressions"][0];
    neutral["profiles"][0]["layers"][0]["visible"] = false;
    auto angry = neutral;
    angry["id"] = "angry";
    angry["profiles"][0]["layers"][0]["visible"] = true;
    hero["expressions"].push_back(std::move(angry));
    hero["expressions"].push_back(
        jsoncons::json::object({{"id", "unmapped"}, {"profiles", jsoncons::json::array()}}));
    auto decoded = decode_compiled_project(document, "weighted-layers.json");
    REQUIRE(decoded);
    const auto& project = decoded.value();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    const auto visible = [&](const char* expression, double weight) {
        const ScopedActorKey key{id<StrongId<ScopedActorInstanceTag>>("weighted")};
        DesiredActorPresentation actor{key,
                                       state.session_presentation_owner(),
                                       id<CharacterId>("hero"),
                                       id<CharacterPresentationProfileId>("stage"),
                                       id<CharacterPoseId>("default"),
                                       id<CharacterExpressionId>(expression),
                                       std::nullopt,
                                       std::nullopt,
                                       {},
                                       true};
        actor.expression_weight = weight;
        REQUIRE(state.set_actor(project, std::move(actor)));
        const auto snapshot = project_snapshot(project, state);
        REQUIRE(snapshot);
        const auto found = std::ranges::find(snapshot.value().actors, ActorPresentationKey{key},
                                             &PresentationActor::key);
        REQUIRE(found != snapshot.value().actors.end());
        CHECK(found->expression_weight == weight);
        return found->layers.at(0).visible;
    };
    CHECK(visible("angry", 1.0));
    CHECK(visible("angry", 0.5));
    CHECK_FALSE(visible("angry", 0.49)); // The default Expression lies beneath.
    CHECK_FALSE(visible("angry", 0.0));
    CHECK_FALSE(visible("neutral", 0.5));
    CHECK(visible("neutral", 0.0));        // The Pose lies beneath the default Expression.
    CHECK_FALSE(visible("unmapped", 0.0)); // Fallback to the default is not scaled.
}

TEST_CASE("Model Expression weight scales morphs, VRM expressions and Materials",
          "[character][vrm]")
{
    const auto material = id<MaterialId>("skin");
    const auto other = id<MaterialId>("glow");
    const auto application = [&](const MaterialId& target, double value) {
        return compiled::MaterialApplication{target,
                                             {{"u_blush", compiled::MaterialParameterType::Float,
                                               compiled::MaterialApplicationLiteralSource{value}}},
                                             {}};
    };
    auto prepared = std::make_shared<PreparedModel>();
    prepared->nodes.resize(1);
    auto& expressions = prepared->vrm.emplace().expressions;
    expressions["happy"].morph_binds.push_back({0, 1, 1});
    expressions["wink"].is_binary = true;
    expressions["wink"].morph_binds.push_back({0, 2, 1});
    expressions["muffle"].override_blink = ModelExpressionOverride::Blend;
    expressions["blink"].is_binary = true;
    expressions["blink"].morph_binds.push_back({0, 3, 1});

    const auto asset_id = id<AssetId>("avatar");
    ModelSpawnScene scene{.name = "main",
                          .model = Model{asset_id, {0, std::nullopt, false, {}}, {}, {}}};
    scene.model.playback_catalog = ModelPlaybackCatalog{{}, {}, {true}};
    auto& catalog = *scene.model.playback_catalog;
    catalog.parents.emplace(1);
    catalog.morph_channels = {{0, 0}, {0, 1}, {0, 2}, {0, 3}};
    catalog.morph_keys = {{"smile", {{0, 0}}}};
    catalog.vrm_expression_keys = std::set<std::string>{"happy", "wink", "muffle", "blink"};
    scene.roots = {0};
    scene.node_materials = {{0, {0, 1}}};
    scene.texture_keys = {{"face", 0}, {"eyes", 1}};
    compiled::AssetResource asset{asset_id};
    asset.kind = compiled::AssetKind::Model;
    asset.model_spawn = std::make_shared<const ModelSpawnCatalog>(
        ModelSpawnCatalog{0, {std::move(scene)}, "revision"});

    const auto fixture = dialogue_fixture();
    auto character = *fixture.find_character(id<CharacterId>("hero"));
    const auto profile_id = id<CharacterPresentationProfileId>("world");
    compiled::CharacterPose pose{character.profiles.front().default_pose_id, {}};
    pose.model.emplace().morph_weights = {{"smile", .2}};
    compiled::CharacterPresentationProfile profile{profile_id, {}, pose.id, {pose}, {}, {}};
    profile.model = compiled::CharacterModelProfile{.asset = asset_id};
    profile.model->material_overrides = {{"face", application(material, 0)},
                                         {"eyes", application(material, 0)}};
    compiled::CharacterProfileLayerOverrides overrides{profile_id, {}};
    auto& patch = overrides.model.emplace();
    patch.morph_weights = {{"smile", 1.}};
    patch.expression_weights = {{"happy", .8}, {"wink", .8}, {"muffle", .8}, {"blink", 1.}};
    patch.material_overrides = {{"face", application(material, 1)},
                                {"eyes", application(other, 1)}};
    character.expressions.push_back({id<CharacterExpressionId>("glad"), {overrides}});

    const auto resolve = [&](double weight) {
        auto resolved = resolve_focused_character_model(asset, character, profile, pose.id,
                                                        id<CharacterExpressionId>("glad"),
                                                        std::nullopt, std::nullopt, weight);
        if (!resolved)
            for (const auto& diagnostic : resolved.error())
                UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
        REQUIRE(resolved);
        return std::move(resolved).value().attachment;
    };
    const auto morphs = [&](const Model& model) {
        ModelPoseInputs inputs{prepared,
                               std::make_shared<std::vector<std::optional<PreparedModelBounds>>>(),
                               {},
                               {},
                               {}};
        inputs.morph_defaults = {{{0, 0}, 0}, {{0, 1}, 0}, {{0, 2}, 0}, {{0, 3}, 0}};
        REQUIRE(sample_character_model_playback_inputs(inputs, *model.character, ModelPlayback{}));
        const auto occurrence = StageOccurrenceId::from_number(1);
        StageEvaluationSamples samples;
        samples.model_pose_inputs.emplace(occurrence,
                                          std::make_shared<const ModelPoseInputs>(inputs));
        auto evaluated = evaluate_sampled_model_morphs(model, occurrence, samples, true);
        REQUIRE(evaluated);
        return std::move(evaluated).value();
    };
    const auto blush = [&](const Model& model, std::uint32_t slot) {
        const auto& applied = *model.material_overrides.at(slot).application;
        return std::pair{applied.material,
                         std::get<double>(std::get<compiled::MaterialApplicationLiteralSource>(
                                              applied.parameters.at(0).source)
                                              .value)};
    };
    struct Row {
        double weight, smile, happy, wink, blink;
    };
    // `wink` crosses its threshold at .8 * weight; `muffle` attenuates `blink` before its own.
    for (const auto& row : std::vector<Row>{{1, 1, .8, 1, 0},
                                            {.7, .76, .56, 1, 0},
                                            {.6, .68, .48, 0, 0},
                                            {.25, .4, .2, 0, 0},
                                            {0, .2, 0, 0, 0}}) {
        CAPTURE(row.weight);
        const auto model = resolve(row.weight);
        const auto sampled = morphs(model);
        CHECK(sampled.at({0, 0}) == Catch::Approx(row.smile));
        CHECK(sampled.at({0, 1}) == Catch::Approx(row.happy));
        CHECK(sampled.at({0, 2}) == Catch::Approx(row.wink));
        CHECK(sampled.at({0, 3}) == Catch::Approx(row.blink));
        CHECK(blush(model, 0) == std::pair{material, row.weight});
        CHECK(blush(model, 1) ==
              (row.weight >= .5 ? std::pair{other, 1.} : std::pair{material, 0.}));
    }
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
    auto projection = mount_resolved_room(project, world, state, room, projected.value());
    REQUIRE(projection);
    auto snapshot = projected.value().publication;
    snapshot.stages = std::make_shared<const StageSnapshot>(projection.value().snapshot());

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

    REQUIRE(snapshot.actors.size() == 1);
    CHECK(snapshot.actors.front().speaking);
    RuntimeWorld world(project, state);
    auto owner = state.current_room_presentation_owner();
    REQUIRE(owner);
    auto cast = build_stage_cast_visuals(project, world, state, *owner, room.stage_drafts);
    REQUIRE(cast);
    REQUIRE(cast.value().size() == 1);
    const auto& world_actor = cast.value().front();
    CHECK(world_actor.node == StageNodePath{id<StageNodeId>("key-placement")});
    CHECK(world_actor.actor.character == id<CharacterId>("hero"));
    REQUIRE_FALSE(world_actor.actor.layers.empty());
    CHECK(world_actor.actor.layers.front().visual ==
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
    const auto& geometry = placement_layout->room_geometry->bounds;
    CHECK(geometry.x == Catch::Approx(0.1));
    CHECK(geometry.y == Catch::Approx(0.2));
    CHECK(geometry.width == Catch::Approx(0.2));
    CHECK(geometry.height == Catch::Approx(0.2));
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
    const auto& geometry = placement_layout->room_geometry->bounds;
    CHECK(geometry.x == Catch::Approx(0.1));
    CHECK(geometry.y == Catch::Approx(0.2));
    CHECK(geometry.width == Catch::Approx(0.2));
    CHECK(geometry.height == Catch::Approx(0.2));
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
    // Background presentation is authored in the mounted Stage, not the
    // transitional Room-level background projection.
    auto focused_stage = mount_resolved_room(project, world, state, resolution.value().presentation,
                                             focused_baseline.value());
    auto runtime_stage = mount_resolved_room(project, world, state, resolution.value().presentation,
                                             runtime.value());
    REQUIRE(focused_stage);
    REQUIRE(runtime_stage);
    const auto* focused_background =
        authored_visual(focused_stage.value().snapshot(), "background");
    const auto* runtime_background =
        authored_visual(runtime_stage.value().snapshot(), "background");
    REQUIRE(focused_background);
    REQUIRE(runtime_background);
    CHECK(*focused_background == *runtime_background);
    REQUIRE(runtime_background->source);
    CHECK(*runtime_background->source ==
          compiled::Visual{compiled::ImageVisual{id<AssetId>("image-main")}});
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

    auto stages = mount_resolved_room(project, world, state, resolution.value().presentation,
                                      projected.value());
    REQUIRE(stages);
    const auto* environment = authored_visual(stages.value().snapshot(), "rain");
    REQUIRE(environment);
    REQUIRE(environment->source);
    const auto* animation = std::get_if<compiled::AnimationVisual>(&*environment->source);
    REQUIRE(animation);
    CHECK(animation->animation == id<AnimationId>("rain"));
    CHECK_FALSE(animation->motion);
    CHECK(environment->clock == LayoutClockDomain::UnscaledPresentation);
    REQUIRE(environment->color);
    CHECK(environment->color->a == Catch::Approx(0.8));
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
    RuntimeWorld world(project, state);
    auto stages = mount_resolved_room(project, world, state, room, projected.value());
    REQUIRE(stages);
    const auto* background = authored_visual(stages.value().snapshot(), "background");
    REQUIRE(background);
    REQUIRE(background->material);
    CHECK(background->material->material == material);
    REQUIRE(background->material->textures.size() == 1);
    CHECK(background->material->textures.front().source == id<AssetId>("image-main"));
    REQUIRE(background->material->parameters.size() == 1);
    const auto& parameter = background->material->parameters.front();
    CHECK(parameter.name == "u_amount");
    CHECK(std::get<double>(
              std::get<compiled::MaterialApplicationLiteralSource>(parameter.source).value) == 0.4);
    const auto owner = state.current_room_presentation_owner();
    REQUIRE(owner);
    auto cast = build_stage_cast_visuals(project, world, state, *owner, room.stage_drafts);
    REQUIRE(cast);
    REQUIRE(cast.value().size() == 1);
    const auto& actor = cast.value().front().actor;
    CHECK(actor.character == id<CharacterId>("hero"));
    REQUIRE(actor.material_owner);
    const auto layer = std::ranges::find_if(actor.layers, [](const auto& value) {
        return value.id == id<CharacterPresentationLayerId>("body");
    });
    REQUIRE(layer != actor.layers.end());
    REQUIRE(layer->material);
    REQUIRE(layer->material_texture_overrides.size() == 1);
    const auto* image = project.find_asset(id<AssetId>("image-main"));
    REQUIRE(image);
    CHECK(layer->material_texture_overrides.front().source == "project:/" + image->path);
    REQUIRE(layer->material_parameters.size() == 1);
    CHECK(layer->material_parameters.front().name == "u_amount");
    CHECK(std::get<double>(std::get<compiled::MaterialApplicationLiteralSource>(
                               layer->material_parameters.front().source)
                               .value) == 0.6);
}

TEST_CASE("Output filter parameters resolve Global Properties, then Material-wide values")
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/interaction-program.json");
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)), {});
    auto document = json_access::parse(source).value();
    document["resources"]["materialInterfaces"].push_back(json_access::parse(R"({
      "id":"tint","role":"postprocess","parameters":[
        {"name":"u_heat","type":"float","rendererBinding":null},
        {"name":"u_time","type":"float","rendererBinding":null},
        {"name":"u_wide","type":"float","rendererBinding":null}]})")
                                                              .value());
    document["properties"].insert(
        document["properties"].array_range().begin(),
        json_access::parse(R"({"id":"heat","label":"Heat","description":"","type":"integer",
          "nullable":false,"defaultValue":2,"enumValues":[],"scope":"global"})")
            .value());
    auto* stage =
        noveltea::test_support::json_object_by_id(document["stages"], "room:start:default");
    REQUIRE(stage);
    (*stage)["outputs"][0]["postprocess"] = json_access::parse(R"([
      {"material":{"kind":"material","id":"tint"},"textures":[],"clock":"unscaled","parameters":[
        {"name":"u_heat","type":"float","source":{"kind":"property","property":"heat"}},
        {"name":"u_time","type":"float","source":{"kind":"standard-facet","facet":"occurrence-time"}}]},
      {"material":{"kind":"material","id":"tint"},"textures":[],"parameters":[]}
    ])")
                                                .value();

    SECTION("incompatible sources are rejected")
    {
        const auto rejects = [&](const char* pointer, jsoncons::json value) {
            auto invalid = document;
            auto* target =
                noveltea::test_support::json_object_by_id(invalid["stages"], "room:start:default");
            auto& pass = (*target)["outputs"][0]["postprocess"][0];
            if (std::string_view(pointer) == "clock")
                pass["clock"] = std::move(value);
            else
                pass["parameters"][0]["source"] = std::move(value);
            CHECK_FALSE(decode_compiled_project(invalid, "filters.json"));
        };
        rejects("clock", "wall");
        rejects("source",
                json_access::parse(R"({"kind":"property","property":"missing"})").value());
        // Owned by a Room, so it is not global.
        rejects("source", json_access::parse(R"({"kind":"property","property":"mood"})").value());
        return;
    }

    auto decoded = decode_compiled_project(document, "filters.json");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message << diagnostic.source_path);
    REQUIRE(decoded);
    const auto project = std::move(decoded).value();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    const auto room = resolve_room(project, state);
    const auto material = id<MaterialId>("tint");
    const MaterialParameterTarget wide{MaterialWideMaterialOccurrence{}};
    const auto owner = state.session_presentation_owner();
    StageOccurrences occurrences;
    const auto passes = [&] {
        RuntimeWorld world(project, state);
        StageProjectionTransaction projection{occurrences};
        auto projected =
            PresentationProjector::prepare(project, world, state, &room, nullptr, &projection);
        REQUIRE(projected);
        REQUIRE(projected.value().publication.stages);
        return projected.value().publication.stages->outputs.front().postprocess;
    };
    const auto literal = [](const StageOutputPassSnapshot& pass,
                            std::string_view name) -> std::optional<double> {
        const auto found = std::ranges::find(pass.parameters, name,
                                             &compiled::MaterialApplicationParameterOverride::name);
        if (found == pass.parameters.end())
            return std::nullopt;
        return std::get<double>(
            std::get<compiled::MaterialApplicationLiteralSource>(found->source).value);
    };

    auto chain = passes();
    REQUIRE(chain.size() == 2);
    CHECK(chain[0].clock == LayoutClockDomain::UnscaledPresentation);
    CHECK(chain[1].clock == LayoutClockDomain::Gameplay);
    CHECK(literal(chain[0], "u_heat") == 2.0);
    CHECK_FALSE(literal(chain[1], "u_heat"));

    PropertyResolver properties(project, state);
    REQUIRE(properties.set_global(id<PropertyId>("heat"), std::int64_t{7}));
    for (const char* name : {"u_heat", "u_wide"})
        REQUIRE(state.upsert_material_parameter(
            project, DesiredMaterialParameter{owner, wide, material, name, 0.5, std::nullopt,
                                              MaterialClockPolicy::Gameplay}));
    chain = passes();
    // The occurrence override wins on its own pass only.
    CHECK(literal(chain[0], "u_heat") == 7.0);
    CHECK(literal(chain[1], "u_heat") == 0.5);
    CHECK(literal(chain[0], "u_wide") == 0.5);
    CHECK(chain[1].material_wide.size() == 2);

    REQUIRE(state.remove_material_parameter(wide, owner, material, "u_heat"));
    CHECK_FALSE(literal(passes()[1], "u_heat"));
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
    RoomStageSource source{*current, resolution.value().presentation.visit.room,
                           world.resolved_configuration(resolution.value().presentation.visit.room),
                           projected.value(), resolution.value().presentation.overlays};
    source.stage_drafts = resolution.value().presentation.stage_drafts;
    source.region_targets = resolution.value().presentation.stage_region_targets;
    source.reachability = resolution.value().presentation.subject_reachability;
    source.background_override = true;
    REQUIRE(projection.recompose(project, world, state, {source}, *project.spatial()));
    const auto entry =
        std::ranges::find_if(projected.value().interactables,
                             [&](const auto& value) { return value.interactable == interactable; });
    REQUIRE(entry != projected.value().interactables.end());
    REQUIRE(entry->material_owner);
    const auto alias = StageNodeKey{projection.snapshot().stages.front().key,
                                    stage_interactable_material(*entry).address};
    REQUIRE(projection.snapshot().operation_aliases.contains(alias));
    const auto& expected = projection.snapshot().operation_aliases.at(alias);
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
    const auto background_alias =
        StageNodeKey{projection.snapshot().stages.front().key, stage_background_material().address};
    REQUIRE(projection.snapshot().operation_aliases.contains(background_alias));
    CHECK(std::ranges::find(wide_nodes, projection.snapshot().operation_aliases.at(
                                            background_alias)) != wide_nodes.end());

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
    auto document = noveltea::core::json_access::parse(input).value();
    auto* definition =
        noveltea::test_support::json_object_by_id(document["definitions"]["interactables"], "key");
    REQUIRE(definition);
    auto second_feature = (*definition)["features"][0];
    second_feature["id"] = "handle";
    second_feature["label"] = "Key Handle";
    second_feature["inventories"] = jsoncons::json::array();
    (*definition)["features"].push_back(second_feature);
    auto& presentation = (*definition)["presentation"];
    auto behavior = jsoncons::json(presentation["inputRegions"][0]);
    behavior.erase("sampleVisualAlpha");
    presentation["inputRegions"] = jsoncons::json::array();
    auto first = behavior;
    first["id"] = "triangle";
    first["highlight"] = jsoncons::json::object({{"kind", "none"}});
    first["shape"] = jsoncons::json::object(
        {{"kind", "rect"},
         {"bounds", jsoncons::json::object({{"x", 0}, {"y", 0}, {"width", .5}, {"height", .6}})},
         {"motionTracks", jsoncons::json::array()}});
    first["polygon"] = jsoncons::json::array({jsoncons::json::object({{"x", 0}, {"y", 0}}),
                                              jsoncons::json::object({{"x", 1}, {"y", 0}}),
                                              jsoncons::json::object({{"x", 0}, {"y", 1}})});
    first["hitTolerance"] = 2;
    auto second = first;
    second.erase("polygon");
    second["id"] = "handle";
    second["shape"]["bounds"]["x"] = .5;
    second["target"]["featureId"] = "handle";
    second["alphaMask"] = jsoncons::json::object({{"kind", "asset"}, {"id", "image-main"}});
    second["maskMode"] = "indexed";
    second["maskIndex"] = 2;
    auto decorative = first;
    decorative.erase("polygon");
    decorative["id"] = "decorative";
    decorative["shape"]["bounds"] =
        jsoncons::json::object({{"x", 0}, {"y", .7}, {"width", 1}, {"height", .3}});
    decorative["target"] = jsoncons::json::object({{"kind", "none"}});
    presentation["inputRegions"] = jsoncons::json::array({first, second, decorative});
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
    auto* stage =
        noveltea::test_support::json_object_by_id(document["stages"], "room:start:default");
    REQUIRE(stage);
    auto* original_node =
        noveltea::test_support::json_object_by_id((*stage)["nodes"], "key-placement");
    REQUIRE(original_node);
    auto placement = *original_node;
    placement["id"] = "second-placement";
    placement["transform"]["position"][0] = 960;
    placement["painterOrder"] = 2048;
    placement["canvasLayout"]["order"] = 2048;
    (*stage)["nodes"].push_back(placement);
    auto& claims = document["roomStageMounts"]["start"][0]["slotClaims"];
    auto claim = jsoncons::json(claims[0]);
    claim["node"] = jsoncons::json::array({"second-placement"});
    claim["placementId"] = "second-placement";
    claim["occupants"][0]["id"] = "second-key";
    claim["occupants"][0]["interactable"]["id"] = "second-key";
    claims.push_back(claim);
    document["roomStageMounts"]["start"][0].erase("regionBindings");

    bool invalid = false;
    bool world_regions = false;
    bool animated_highlight = false;
    SECTION("dispatch from two live instances") { CHECK_FALSE(invalid); }
    SECTION("animated envelope and highlight survive compiled admission")
    {
        document["resources"]["animations"] = noveltea::core::json_access::parse(R"([
          {"id":"region-animation","canvas":{"width":1920,"height":1080},
           "defaultMotionId":"idle","motions":[{"id":"idle","kind":"sprite-sequence",
             "frames":[{"image":{"kind":"asset","id":"image-main"},"durationMs":150}],
             "markers":[]}]}
        ])")
                                                  .value();
        presentation["visual"] = jsoncons::json::object(
            {{"kind", "animation"},
             {"animation",
              jsoncons::json::object({{"kind", "animation"}, {"id", "region-animation"}})},
             {"motionId", "idle"},
             {"playback", nullptr}});
        auto& region = presentation["inputRegions"][1];
        region["highlight"] = jsoncons::json::object({{"kind", "default"}});
        region["shape"]["motionTracks"] = noveltea::core::json_access::parse(R"([
          {"motionId":"idle","keyframes":[
            {"timeMs":0,"active":true,"interpolation":"hold","bounds":{"x":0.5,"y":0,"width":0.5,"height":0.6}},
            {"timeMs":75,"active":false,"interpolation":"hold","bounds":{"x":0.5,"y":0,"width":0.5,"height":0.6}}]}
        ])")
                                              .value();
        animated_highlight = true;
    }
    SECTION("reject mixed legacy and new contracts")
    {
        presentation["hotspots"] =
            jsoncons::json::object({{"kind", "visual-alpha"}, {"hotspot", behavior}});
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
        presentation["mesh"] = jsoncons::json::object(
            {{"primitive", "plane"},
             {"size", jsoncons::json::array({2, 2, 1})},
             {"texture", jsoncons::json::object({{"kind", "asset"}, {"id", "image-main"}})}});
        world_regions = true;
    }
    SECTION("World box reuses local InputBox")
    {
        presentation["visual"] = nullptr;
        presentation["material"] = nullptr;
        presentation["mesh"] = jsoncons::json::object(
            {{"primitive", "box"}, {"size", jsoncons::json::array({2, 2, 2})}});
        auto& region = presentation["inputRegions"][0];
        region.erase("polygon");
        region.erase("hitTolerance");
        region["shape"] = jsoncons::json::object({{"kind", "box"},
                                                  {"minimum", jsoncons::json::array({-1, -1, -1})},
                                                  {"maximum", jsoncons::json::array({1, 1, 1})}});
        presentation["inputRegions"] = jsoncons::json::array({region});
        world_regions = true;
    }
    SECTION("reject World box on Canvas")
    {
        presentation["inputRegions"][0]["shape"] =
            jsoncons::json::object({{"kind", "box"},
                                    {"minimum", jsoncons::json::array({-1, -1, -1})},
                                    {"maximum", jsoncons::json::array({1, 1, 1})}});
        invalid = true;
    }
    SECTION("reject planar UV masks on World box")
    {
        presentation["visual"] = nullptr;
        presentation["material"] = nullptr;
        presentation["mesh"] = jsoncons::json::object({{"primitive", "box"}});
        invalid = true;
    }
    SECTION("reject mixed Canvas and World visuals")
    {
        presentation["mesh"] = jsoncons::json::object({{"primitive", "plane"}});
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
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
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
    auto stages = mount_resolved_room(project, world, state, resolved, runtime.value());
    REQUIRE(stages);
    const auto& snapshot = stages.value().snapshot();
    auto readiness = project.feature_contract()->mounted_readiness(snapshot);
    REQUIRE(readiness);
    CHECK(readiness.value().explicit_region_masks.contains(id<AssetId>("image-main")));
    auto frame = evaluate_canvas_output(snapshot.stages.front(), snapshot.outputs.front(),
                                        {0, 0, 1920, 1080}, snapshot.desired);
    REQUIRE(frame);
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
        const auto& semantic = target.region.target;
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

TEST_CASE("runtime and focused Room Input Regions preserve semantic eligibility and geometry")
{
    const auto project = hotspot_fixture();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    const auto room = id<RoomId>("start");
    REQUIRE(state.commit_room_entry(project, room, std::nullopt));
    RuntimeWorld world(project, state);
    const auto resolved = resolve_room(project, state);
    auto runtime = project_snapshot(project, state, &resolved);
    REQUIRE(runtime);
    auto stages = mount_resolved_room(project, world, state, resolved, runtime.value());
    REQUIRE(stages);
    const auto& mounted = stages.value().snapshot();
    REQUIRE(mounted.stages.size() == 1);
    const auto regions = [](const StageSnapshot& snapshot) {
        std::map<std::string, InputRegion> result;
        for (const auto& node : snapshot.stages.front().nodes)
            for (const auto& attachment : node.attachments)
                if (const auto* region = std::get_if<InputRegion>(&attachment))
                    result.emplace(region->id.text(), *region);
        return result;
    };
    const auto inputs = regions(mounted);
    REQUIRE(inputs.size() == 3);
    REQUIRE(inputs.contains("inspect-door"));
    REQUIRE(inputs.contains("north-door"));
    REQUIRE(inputs.contains("key-alpha"));
    for (const auto& [_, input] : inputs) {
        CHECK(input.admits_input);
        REQUIRE(input.target);
    }
    CHECK(inputs.at("inspect-door").target ==
          compiled::ResolvedHotspotTarget{compiled::InteractionSubject{
              compiled::FeatureInteractionSubject{RoomFeatureRef{room, id<FeatureId>("door")}}}});
    CHECK(inputs.at("north-door").target == compiled::ResolvedHotspotTarget{compiled::RoomExitRef{
                                                room, id<RoomExitId>("north-exit")}});
    CHECK(inputs.at("key-alpha").target ==
          compiled::ResolvedHotspotTarget{compiled::InteractionSubject{
              compiled::FeatureInteractionSubject{InteractableFeatureRef{
                  id<InteractableInstanceId>("key"), id<FeatureId>("surface")}}}});
    CHECK(inputs.at("key-alpha").sample_visual_alpha);

    // Focused preview uses the same authored geometry and bounded resource
    // catalog, but must never admit gameplay input.
    const auto* definition = project.find_room(room);
    REQUIRE(definition);
    const RoomStageGeometry geometry{&definition->presentation_space, definition->anchors,
                                     definition->placements, definition->hotspots,
                                     definition->overlays};
    const RoomStageCatalog catalog{
        {1920, 1080},
        [&](const compiled::Visual& visual) -> std::optional<noveltea::Size> {
            if (const auto* image = std::get_if<compiled::ImageVisual>(&visual))
                if (const auto* asset = project.find_asset(image->image);
                    asset && asset->width && asset->height)
                    return noveltea::Size{static_cast<float>(*asset->width),
                                          static_cast<float>(*asset->height)};
            return std::nullopt;
        },
        {},
        [&](const InteractableInstanceId& instance) -> const compiled::InteractablePresentation* {
            const auto* config = world.resolved_configuration(instance);
            return config ? &config->presentation : nullptr;
        }};
    const auto* mounts = room_configuration_mounts(*project.spatial(), room, definition);
    REQUIRE(mounts);
    RoomStageSource focus{ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                          room,
                          nullptr,
                          runtime.value(),
                          resolved.overlays,
                          *mounts,
                          true,
                          nullptr,
                          &geometry};
    focus.stage_drafts = resolved.stage_drafts;
    focus.region_targets = resolved.stage_region_targets;
    auto focused =
        RoomStageProjection::prepare(StageOccurrences{}, catalog, {focus}, *project.spatial());
    REQUIRE(focused);
    const auto focus_inputs = regions(focused.value().snapshot());
    REQUIRE(focus_inputs.size() == inputs.size());
    for (const auto& [name, region] : inputs) {
        REQUIRE(focus_inputs.contains(name));
        CHECK(focus_inputs.at(name).shape == region.shape);
        CHECK(focus_inputs.at(name).sample_visual_alpha == region.sample_visual_alpha);
        CHECK_FALSE(focus_inputs.at(name).admits_input);
    }
    CHECK_FALSE(
        std::get<ViewportOutput>(focused.value().snapshot().outputs.front().target).admits_input);
}

TEST_CASE("inert Input Regions remain authored geometry but never admit gameplay input")
{
    const auto project = hotspot_fixture(true);
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    RuntimeWorld world(project, state);
    const auto resolved = resolve_room(project, state);
    auto draft = project_snapshot(project, state, &resolved);
    REQUIRE(draft);
    auto stages = mount_resolved_room(project, world, state, resolved, draft.value());
    REQUIRE(stages);
    std::size_t count = 0, admitted = 0;
    for (const auto& node : stages.value().snapshot().stages.front().nodes)
        for (const auto& attachment : node.attachments)
            if (const auto* region = std::get_if<InputRegion>(&attachment)) {
                ++count;
                if (region->admits_input) {
                    ++admitted;
                    CHECK(region->id.text() == "north-door");
                    REQUIRE(region->target);
                } else {
                    CHECK_FALSE(region->target);
                }
            }
    CHECK(count == 3);
    CHECK(admitted == 1);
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
    RuntimeWorld world(project, state);
    auto stages = mount_resolved_room(project, world, state, room, projected.value());
    REQUIRE(stages);
    const auto* baseline = authored_visual(stages.value().snapshot(), "background-color");
    REQUIRE(baseline);
    REQUIRE(baseline->color);
    CHECK(*baseline->color == noveltea::Color::from_rgba8(16, 24, 32));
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
    auto minimal =
        decode_compiled_project(noveltea::core::json_access::parse(json).value(), "minimal.json");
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

TEST_CASE("2D Stage cast profiles admit every selectable resource",
          "[runtime-presentation][feature-contract]")
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json");
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)), {});
    auto document = json_access::parse(source).value();
    auto& assets = document["resources"]["assets"];
    const auto* main = noveltea::test_support::json_object_by_id(assets, "image-main");
    REQUIRE(main);
    const auto image = *main;
    const std::array admitted{"pose-image",       "pose-texture", "clip-image",
                              "expression-image", "alt-image",    "appearance-image"};
    for (const auto* name : admitted) {
        auto asset = image;
        asset["id"] = name;
        asset["aliases"] = jsoncons::json::array();
        asset["path"] = std::string("assets/images/") + name + ".png";
        assets.push_back(std::move(asset));
    }
    auto* hero =
        noveltea::test_support::json_object_by_id(document["definitions"]["characters"], "hero");
    REQUIRE(hero);
    const auto set_image = [](jsoncons::json& layer, const char* name) {
        layer["visual"]["image"]["id"] = name;
    };
    auto& profile = (*hero)["profiles"][0];
    auto& base = profile["poses"][0]["layers"][0];
    set_image(base, "pose-image");
    base["materialTextures"] = json_access::parse(R"([
      {"name":"s_overlay","source":{"kind":"asset","id":"pose-texture"}}])")
                                   .value();
    profile["animationClips"] = json_access::parse(R"([
      {"id":"wave","clock":"gameplay","frames":[{"durationMs":100,"layers":[
        {"layerId":"body","visual":{"kind":"image","image":{"kind":"asset","id":"clip-image"}}}]}]}])")
                                    .value();
    (*hero)["gestures"] = json_access::parse(R"([
      {"id":"greet","profiles":[{"profileId":"stage","clipId":"wave","cues":[
        {"id":"voice","kind":"audio","atMs":0,"asset":{"kind":"asset","id":"audio-voice"},
         "gain":1,"pan":0}]}]}])")
                              .value();
    auto unused = profile;
    unused["id"] = "alt";
    set_image(unused["poses"][0]["layers"][0], "alt-image");
    (*hero)["profiles"].push_back(std::move(unused));
    auto& expression = (*hero)["expressions"][0];
    // The neutral Expression leaves the Pose artwork showing.
    expression["profiles"] = jsoncons::json::array();
    auto smile = json_access::parse(R"({"id":"smile","profiles":[{"profileId":"stage","layers":[
      {"layerId":"body","visual":{"kind":"image","image":{"kind":"asset","id":"expression-image"}}}]}]})")
                     .value();
    auto coat = smile;
    coat["id"] = "coat";
    set_image(coat["profiles"][0]["layers"][0], "appearance-image");
    (*hero)["expressions"].push_back(std::move(smile));
    (*hero)["appearances"].push_back(std::move(coat));
    auto* stage =
        noveltea::test_support::json_object_by_id(document["stages"], "room:start:default");
    REQUIRE(stage);
    (*stage)["cast"] = json_access::parse(R"([
      {"id":"hero-cast","node":["key-placement"],"character":{"kind":"character","id":"hero"},
       "condition":{"kind":"always"}}])")
                           .value();
    const auto decoded = decode_compiled_project(document, "cast-2d.json");
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(decoded);
    const auto& project = decoded.value();
    REQUIRE(project.feature_contract());

    const std::array roots{
        FeatureDependency{StageId::create_inline_stage("start", "default").value()}};
    const auto closure = project.feature_contract()->runtime_demand(roots);
    REQUIRE(closure);
    for (const auto* name : admitted) {
        INFO(name);
        // Only the selected Profile belongs to the Stage.
        CHECK(closure.value().resources.contains(id<AssetId>(name)) ==
              (std::string_view(name) != "alt-image"));
    }
    CHECK(closure.value().resources.contains(id<AssetId>("audio-voice")));
    CHECK(closure.value().resources.contains(id<MaterialId>("sprite-material")));

    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    RuntimeWorld world(project, state);
    const auto resolved = resolve_room(project, state);
    const auto runtime = project_snapshot(project, state, &resolved);
    REQUIRE(runtime);
    const auto stages = mount_resolved_room(project, world, state, resolved, runtime.value());
    REQUIRE(stages);
    const auto readiness = project.feature_contract()->mounted_readiness(stages.value().snapshot());
    if (!readiness)
        for (const auto& diagnostic : readiness.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(readiness);
    CHECK(readiness.value().resources.contains(id<AssetId>("pose-image")));
}
