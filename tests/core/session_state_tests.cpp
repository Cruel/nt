#include "../support/json_catch_string_makers.hpp"
#include "../support/json_test_utils.hpp"
#include <noveltea/core/compiled_project_codec.hpp>
#include <noveltea/core/feature_view.hpp>
#include <noveltea/core/flow_executor.hpp>
#include <noveltea/core/property_resolver.hpp>
#include <noveltea/core/session_state.hpp>
#include <noveltea/runtime/runtime_command_gateway.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>
#include <noveltea/core/spatial_stage.hpp>

#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

using namespace noveltea::core;
namespace compiled = noveltea::core::compiled;

namespace {
template<class Id> Id id(std::string value)
{
    auto result = Id::create(std::move(value));
    return std::move(result).value();
}

TextContent text(std::string value)
{
    return TextContent{InlineText{std::move(value)}, TextMarkup::Plain};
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
            0,
            LayoutClockDomain::Gameplay,
            {0.0, 0.0},
            1.0,
            true};
}

CompiledProject load_fixture(std::string_view filename)
{
    std::ifstream input(std::string(NOVELTEA_SOURCE_DIR) +
                        "/editor/src/renderer/test/fixtures/compiled-project-golden/" +
                        std::string(filename));
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)),
                             std::istreambuf_iterator<char>());
    auto document = noveltea::core::json_access::parse(source).value();

    auto decoded = decode_compiled_project(document, std::string(filename));
    REQUIRE(decoded);
    return std::move(decoded).value();
}

compiled::RoomDefinition room(RoomId room_id, std::vector<TraitId> traits = {},
                              std::vector<PropertyAssignment> assignments = {},
                              std::vector<compiled::OwnerPropertyContract> properties = {})
{
    return compiled::RoomDefinition{
        .identity = {std::move(room_id), std::move(traits), std::move(assignments)},
        .display_name = "Room",
        .properties = std::move(properties),
        .description = text("Room description"),
        .background = {std::nullopt, std::nullopt, compiled::BackgroundFit::Cover, std::nullopt},
        .lifecycle = {Always{}, Always{}},
        .overlays = {},
        .placements = {},
        .exits = {},
    };
}

CompiledProject project()
{
    const auto root = id<RoomId>("area");
    const auto child = id<RoomId>("hall");
    const auto leaf = id<RoomId>("tower");
    auto root_mood_definition = make_property_definition(PropertyDefinitionInput{
        .id = id<PropertyId>("mood"),
        .value_type = EnumPropertyType{{"calm", "tense", "bright"}},
        .nullable = false,
        .default_value = std::nullopt,
        .scope = PropertyScope::Identity,
        .allowed_owners = {},
        .exact_owner = PropertyOwnerRef{root},
    });
    auto root_light_definition = make_property_definition(PropertyDefinitionInput{
        .id = id<PropertyId>("light"),
        .value_type = NumberPropertyType{},
        .nullable = false,
        .default_value = std::nullopt,
        .scope = PropertyScope::Identity,
        .allowed_owners = {},
        .exact_owner = PropertyOwnerRef{root},
    });
    auto leaf_mood_definition = make_property_definition(PropertyDefinitionInput{
        .id = id<PropertyId>("mood"),
        .value_type = EnumPropertyType{{"calm", "tense", "bright"}},
        .nullable = false,
        .default_value = std::nullopt,
        .scope = PropertyScope::Identity,
        .allowed_owners = {},
        .exact_owner = PropertyOwnerRef{leaf},
    });
    auto flag = make_property_definition(PropertyDefinitionInput{
        .id = id<PropertyId>("flag"),
        .value_type = BooleanPropertyType{},
        .nullable = false,
        .default_value = RuntimeValue{false},
        .scope = PropertyScope::Global,
        .allowed_owners = {},
    });
    auto count = make_property_definition(PropertyDefinitionInput{
        .id = id<PropertyId>("count"),
        .value_type = IntegerPropertyType{},
        .nullable = false,
        .default_value = RuntimeValue{std::int64_t{2}},
        .scope = PropertyScope::Global,
        .allowed_owners = {},
    });
    auto weather = make_property_definition(PropertyDefinitionInput{
        .id = id<PropertyId>("weather"),
        .value_type = EnumPropertyType{{"calm", "tense"}},
        .nullable = false,
        .default_value = RuntimeValue{std::string{"calm"}},
        .scope = PropertyScope::Global,
        .allowed_owners = {},
    });
    auto root_state = make_property_definition(PropertyDefinitionInput{
        .id = id<PropertyId>("state"),
        .value_type = BooleanPropertyType{},
        .nullable = false,
        .default_value = std::nullopt,
        .scope = PropertyScope::Identity,
        .allowed_owners = {},
        .exact_owner = PropertyOwnerRef{root},
    });
    auto child_state = make_property_definition(PropertyDefinitionInput{
        .id = id<PropertyId>("state"),
        .value_type = StringPropertyType{},
        .nullable = false,
        .default_value = std::nullopt,
        .scope = PropertyScope::Identity,
        .allowed_owners = {},
        .exact_owner = PropertyOwnerRef{child},
    });
    REQUIRE(root_mood_definition);
    REQUIRE(root_light_definition);
    REQUIRE(leaf_mood_definition);
    REQUIRE(flag);
    REQUIRE(count);
    REQUIRE(weather);
    REQUIRE(root_state);
    REQUIRE(child_state);

    auto root_mood = make_property_assignment(PropertyOwnerKind::Room, root_mood_definition.value(),
                                              RuntimeValue{std::string{"tense"}});
    auto root_light = make_property_assignment(PropertyOwnerKind::Room,
                                               root_light_definition.value(), RuntimeValue{0.5});
    auto leaf_mood = make_property_assignment(PropertyOwnerKind::Room, leaf_mood_definition.value(),
                                              RuntimeValue{std::string{"calm"}});
    auto root_state_value =
        make_property_assignment(PropertyOwnerKind::Room, root_state.value(), RuntimeValue{true});
    auto child_state_value = make_property_assignment(PropertyOwnerKind::Room, child_state.value(),
                                                      RuntimeValue{std::string{"open"}});
    REQUIRE(root_mood);
    REQUIRE(root_light);
    REQUIRE(leaf_mood);
    REQUIRE(root_state_value);
    REQUIRE(child_state_value);
    std::vector<PropertyAssignment> root_assignments;
    root_assignments.push_back(std::move(root_mood).value());
    root_assignments.push_back(std::move(root_light).value());
    root_assignments.push_back(std::move(root_state_value).value());
    std::vector<PropertyAssignment> child_assignments;
    child_assignments.push_back(std::move(child_state_value).value());
    std::vector<PropertyAssignment> leaf_assignments;
    leaf_assignments.push_back(std::move(leaf_mood).value());

    std::vector<PropertyDefinition> properties;
    properties.push_back(std::move(root_mood_definition).value());
    properties.push_back(std::move(root_light_definition).value());
    properties.push_back(std::move(leaf_mood_definition).value());
    properties.push_back(std::move(flag).value());
    properties.push_back(std::move(count).value());
    properties.push_back(std::move(weather).value());
    properties.push_back(std::move(root_state).value());
    properties.push_back(std::move(child_state).value());

    const auto dim_room = id<TraitId>("dim-room");
    std::vector<compiled::TraitDefinition> traits;
    traits.push_back(compiled::TraitDefinition{
        dim_room,
        "Dim room",
        "Configures Room mood and light through ordinary Properties.",
        {PropertyOwnerKind::Room},
        {{id<PropertyId>("mood"),
          EnumPropertyType{{"calm", "tense", "bright"}},
          false,
          {"calm", "tense", "bright"},
          RuntimeValue{std::string{"tense"}},
          "mood",
          ""},
         {id<PropertyId>("light"),
          NumberPropertyType{},
          false,
          {},
          RuntimeValue{0.5},
          "light",
          ""}},
    });

    std::vector<compiled::RoomDefinition> rooms;
    rooms.push_back(room(root, {}, std::move(root_assignments)));
    rooms.push_back(
        room(child, {dim_room}, std::move(child_assignments),
             {{id<PropertyId>("note"), StringPropertyType{}, true, {}, std::nullopt, "note", ""}}));
    rooms.push_back(room(leaf, {dim_room}, std::move(leaf_assignments)));
    rooms.push_back(room(
        id<RoomId>("garden"), {}, {},
        {{id<PropertyId>("light"), NumberPropertyType{}, false, {}, RuntimeValue{1.0}, "light", ""},
         {id<PropertyId>("note"), StringPropertyType{}, true, {}, std::nullopt, "note", ""}}));

    compiled::CompiledProjectInput input({id<ProjectId>("session-test"), "Session", "1.0", "", ""},
                                         {{compiled::ReferenceResolution{1920, 1080}, "#000000",
                                           compiled::WorldRasterPolicy::Capped},
                                          {{true, 1.0, 2.0}, {true, 1.0, 2.0}},
                                          {},
                                          {false, true, "Start", "", std::nullopt}},
                                         child, id<ScriptId>("bootstrap"),
                                         "sc2:00000000000000000000000000000000",
                                         {"en", "en", {{"en", std::nullopt, true}}, {{"en", {}}}});
    input.properties = std::move(properties);
    input.traits = std::move(traits);
    input.material_interfaces = {
        {id<MaterialId>("int-material"),
         compiled::MaterialRole::Engine2D,
         {{"u_index", compiled::MaterialParameterType::Int, std::nullopt}}}};
    input.scripts = {{id<ScriptId>("bootstrap"), compiled::InlineLuaSource{"return {}"}}};
    input.rooms = std::move(rooms);
    auto result = CompiledProject::create(std::move(input));
    REQUIRE(result);
    return std::move(result).value();
}

const RuntimeValue& resolved_value(const Result<PropertyLookupResult, Diagnostics>& result)
{
    REQUIRE(result);
    const auto* value = std::get_if<RuntimeValue>(&result.value());
    REQUIRE(value != nullptr);
    return *value;
}
} // namespace

TEST_CASE("owner-local property keys resolve against the exact owner")
{
    const auto compiled_project = project();
    auto state_result = SessionState::create(compiled_project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    PropertyResolver resolver(compiled_project, state);
    const auto key = id<PropertyId>("state");
    const PropertyOwnerRef root{id<RoomId>("area")};
    const PropertyOwnerRef child{id<RoomId>("hall")};

    CHECK(resolved_value(resolver.get(root, key)) == RuntimeValue{true});
    CHECK(resolved_value(resolver.get(child, key)) == RuntimeValue{std::string{"open"}});
    CHECK_FALSE(resolver.set(root, key, RuntimeValue{std::string{"wrong-type"}}));
    CHECK_FALSE(resolver.set(child, key, RuntimeValue{false}));
    REQUIRE(resolver.set(root, key, RuntimeValue{false}));
    REQUIRE(resolver.set(child, key, RuntimeValue{std::string{"closed"}}));
    CHECK(resolved_value(resolver.get(root, key)) == RuntimeValue{false});
    CHECK(resolved_value(resolver.get(child, key)) == RuntimeValue{std::string{"closed"}});
}

TEST_CASE("global properties resolve authored defaults and enforce their types")
{
    const auto compiled_project = project();
    auto state_result = SessionState::create(compiled_project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();

    CHECK(std::holds_alternative<FlowMode>(state.mode()));
    REQUIRE(state.flow_stack().size() == 1);
    const auto* transition = std::get_if<RoomTransitionFrame>(&state.flow_stack().front());
    REQUIRE(transition != nullptr);
    CHECK_FALSE(transition->source_room);
    CHECK(transition->target_room == id<RoomId>("hall"));
    CHECK(transition->position.stage == RoomTransitionStage::TargetCanEnter);
    PropertyResolver resolver(compiled_project, state);
    CHECK(resolved_value(resolver.get_global(id<PropertyId>("flag"))) == RuntimeValue{false});
    CHECK(resolved_value(resolver.get_global(id<PropertyId>("count"))) ==
          RuntimeValue{std::int64_t{2}});

    CHECK(resolver.set_global(id<PropertyId>("flag"), RuntimeValue{true}));
    CHECK(resolved_value(resolver.get_global(id<PropertyId>("flag"))) == RuntimeValue{true});
    CHECK_FALSE(resolver.set_global(id<PropertyId>("flag"), RuntimeValue{std::int64_t{1}}));
    CHECK(resolver.set_global(id<PropertyId>("weather"), RuntimeValue{std::string{"tense"}}));
    CHECK_FALSE(resolver.set_global(id<PropertyId>("weather"), RuntimeValue{std::string{"rain"}}));
    CHECK(resolver.set_global(id<PropertyId>("missing"), RuntimeValue{true}));
    REQUIRE(resolver.unset_global(id<PropertyId>("flag")));
    CHECK(resolved_value(resolver.get_global(id<PropertyId>("flag"))) == RuntimeValue{false});
}

TEST_CASE("schema-less dynamic properties preserve presence and may change scalar type")
{
    const auto compiled_project = project();
    auto state_result = SessionState::create(compiled_project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    PropertyResolver resolver(compiled_project, state);
    const auto dynamic = id<PropertyId>("dynamic-state");
    const PropertyOwnerRef room{id<RoomId>("hall")};

    auto missing_global = resolver.get_global(dynamic);
    REQUIRE(missing_global);
    CHECK(std::holds_alternative<MissingPropertyValue>(missing_global.value()));
    auto missing_local = resolver.get(room, dynamic);
    REQUIRE(missing_local);
    CHECK(std::holds_alternative<MissingPropertyValue>(missing_local.value()));

    REQUIRE(resolver.set_global(dynamic, RuntimeValue{true}));
    CHECK(resolved_value(resolver.get_global(dynamic)) == RuntimeValue{true});
    REQUIRE(resolver.set_global(dynamic, RuntimeValue{std::string{"changed"}}));
    CHECK(resolved_value(resolver.get_global(dynamic)) == RuntimeValue{std::string{"changed"}});
    REQUIRE(resolver.set_global(dynamic, RuntimeValue{}));
    CHECK(std::holds_alternative<std::monostate>(resolved_value(resolver.get_global(dynamic))));

    REQUIRE(resolver.set(room, dynamic, RuntimeValue{std::int64_t{7}}));
    CHECK(resolved_value(resolver.get(room, dynamic)) == RuntimeValue{std::int64_t{7}});
    REQUIRE(resolver.set(room, dynamic, RuntimeValue{2.5}));
    CHECK(resolved_value(resolver.get(room, dynamic)) == RuntimeValue{2.5});
    REQUIRE(resolver.set(room, dynamic, RuntimeValue{}));
    CHECK(std::holds_alternative<std::monostate>(resolved_value(resolver.get(room, dynamic))));

    REQUIRE(resolver.unset_global(dynamic));
    REQUIRE(resolver.unset(room, dynamic));
    CHECK(std::holds_alternative<MissingPropertyValue>(resolver.get_global(dynamic).value()));
    CHECK(std::holds_alternative<MissingPropertyValue>(resolver.get(room, dynamic).value()));
}

TEST_CASE("property resolution follows override authored Trait default and missing order")
{
    const auto compiled_project = project();
    auto state_result = SessionState::create(compiled_project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    PropertyResolver resolver(compiled_project, state);

    const auto mood = id<PropertyId>("mood");
    const auto light = id<PropertyId>("light");
    CHECK(resolved_value(resolver.get(PropertyOwnerRef{id<RoomId>("hall")}, mood)) ==
          RuntimeValue{std::string{"tense"}});
    CHECK(resolved_value(resolver.get(PropertyOwnerRef{id<RoomId>("tower")}, mood)) ==
          RuntimeValue{std::string{"calm"}});
    CHECK(resolved_value(resolver.get(PropertyOwnerRef{id<RoomId>("hall")}, light)) ==
          RuntimeValue{0.5});
    CHECK(resolved_value(resolver.get(PropertyOwnerRef{id<RoomId>("garden")}, light)) ==
          RuntimeValue{1.0});

    auto missing = resolver.get(PropertyOwnerRef{id<RoomId>("garden")}, id<PropertyId>("note"));
    REQUIRE(missing);
    const auto* missing_value = std::get_if<MissingPropertyValue>(&missing.value());
    REQUIRE(missing_value != nullptr);
    CHECK(missing_value->target == property_target(PropertyOwnerRef{id<RoomId>("garden")}));
    CHECK(missing_value->property_id == id<PropertyId>("note"));
    CHECK(state.property_override_count() == 0);
}

TEST_CASE("sparse property overrides are owner-local and unset resumes authored Trait fallback")
{
    const auto compiled_project = project();
    auto state_result = SessionState::create(compiled_project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    PropertyResolver resolver(compiled_project, state);
    const auto mood = id<PropertyId>("mood");
    const PropertyOwnerRef root{id<RoomId>("area")};
    const PropertyOwnerRef child{id<RoomId>("hall")};
    const PropertyOwnerRef leaf{id<RoomId>("tower")};

    REQUIRE(resolver.set(root, mood, RuntimeValue{std::string{"bright"}}));
    CHECK(resolved_value(resolver.get(root, mood)) == RuntimeValue{std::string{"bright"}});
    CHECK(resolved_value(resolver.get(child, mood)) == RuntimeValue{std::string{"tense"}});
    CHECK(resolved_value(resolver.get(leaf, mood)) == RuntimeValue{std::string{"calm"}});
    CHECK(state.property_override_count() == 1);

    REQUIRE(resolver.set(child, mood, RuntimeValue{std::string{"bright"}}));
    CHECK(resolved_value(resolver.get(child, mood)) == RuntimeValue{std::string{"bright"}});
    CHECK(state.property_override_count() == 2);
    REQUIRE(resolver.unset(child, mood));
    CHECK(resolved_value(resolver.get(child, mood)) == RuntimeValue{std::string{"tense"}});
    CHECK(state.property_override_count() == 1);

    REQUIRE(resolver.set(leaf, mood, RuntimeValue{std::string{"bright"}}));
    CHECK(resolved_value(resolver.get(leaf, mood)) == RuntimeValue{std::string{"bright"}});
    REQUIRE(resolver.unset(leaf, mood));
    CHECK(resolved_value(resolver.get(leaf, mood)) == RuntimeValue{std::string{"calm"}});

    REQUIRE(resolver.unset(root, mood));
    CHECK(resolved_value(resolver.get(root, mood)) == RuntimeValue{std::string{"tense"}});
    CHECK(state.property_override_count() == 0);
}

TEST_CASE("property mutations enforce declaration owner nullability enum and scalar constraints")
{
    const auto compiled_project = project();
    auto state_result = SessionState::create(compiled_project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    PropertyResolver resolver(compiled_project, state);
    const PropertyOwnerRef room{id<RoomId>("hall")};

    CHECK(resolver.set(room, id<PropertyId>("note"), RuntimeValue{}));
    CHECK(std::holds_alternative<std::monostate>(
        resolved_value(resolver.get(room, id<PropertyId>("note")))));
    CHECK_FALSE(resolver.set(room, id<PropertyId>("mood"), RuntimeValue{}));
    CHECK_FALSE(resolver.set(room, id<PropertyId>("mood"), RuntimeValue{std::string{"rain"}}));
    CHECK_FALSE(resolver.set(room, id<PropertyId>("light"), RuntimeValue{std::string{"bright"}}));
    CHECK_FALSE(resolver.set(room, id<PropertyId>("light"),
                             RuntimeValue{std::numeric_limits<double>::infinity()}));
    CHECK_FALSE(resolver.get(PropertyOwnerRef{id<RoomId>("missing-room")}, id<PropertyId>("mood")));
    auto missing = resolver.get(room, id<PropertyId>("missing-property"));
    REQUIRE(missing);
    CHECK(std::holds_alternative<MissingPropertyValue>(missing.value()));
    CHECK_FALSE(
        resolver.unset(PropertyOwnerRef{id<RoomId>("missing-room")}, id<PropertyId>("mood")));
}

TEST_CASE("session state exposes session-owned flow state read-only")
{
    const auto compiled_project = project();
    auto state_result = SessionState::create(compiled_project);
    REQUIRE(state_result);
    const auto state = std::move(state_result).value();
    CHECK(std::holds_alternative<FlowMode>(state.mode()));
    CHECK(state.flow_stack().size() == 1);
    CHECK_FALSE(state.blocker());
    CHECK_FALSE(state.execution_fault());
}

TEST_CASE("session state initializes and validates unique Interactable live state")
{
    const auto compiled_project = load_fixture("comprehensive.json");
    auto state_result = SessionState::create(compiled_project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    const auto coin = id<InteractableInstanceId>("coin");
    const auto key = id<InteractableInstanceId>("key");

    const compiled::InventoryRef player_inventory{compiled::ProjectInventoryOwner{},
                                                  id<InventoryId>("player")};
    const compiled::InventoryRef key_hidden{compiled::InteractableInventoryOwner{key},
                                            id<InventoryId>("hidden")};
    const compiled::InventoryRef coin_pouch{compiled::InteractableInventoryOwner{coin},
                                            id<InventoryId>("pouch")};

    REQUIRE(state.interactables().size() == compiled_project.interactables().size());
    REQUIRE(state.interactable(coin) != nullptr);
    CHECK(std::holds_alternative<compiled::UnplacedLocation>(state.interactable(coin)->location));
    REQUIRE(state.interactable(key) != nullptr);
    const auto* initial_room =
        std::get_if<compiled::RoomLocation>(&state.interactable(key)->location);
    REQUIRE(initial_room != nullptr);
    CHECK(initial_room->room == id<RoomId>("start"));

    REQUIRE(
        state.move_interactable(compiled_project, coin, compiled::InventoryLocation{key_hidden}));
    CHECK(state.inventory_members(key_hidden) == std::vector<InteractableInstanceId>{coin});
    CHECK(state.effective_room(compiled_project, coin) == id<RoomId>("start"));
    const auto coin_direct_location = state.interactable(coin)->location;

    REQUIRE(
        state.move_interactable(compiled_project, key, compiled::RoomLocation{id<RoomId>("hall")}));
    CHECK(state.interactable(coin)->location == coin_direct_location);
    CHECK(state.effective_room(compiled_project, coin) == id<RoomId>("hall"));

    const auto key_before_cycle = state.interactable(key)->location;
    const auto cycle =
        state.move_interactable(compiled_project, key, compiled::InventoryLocation{coin_pouch});
    CHECK_FALSE(cycle);
    REQUIRE(state.interactable(key) != nullptr);
    CHECK(state.interactable(key)->location == key_before_cycle);
    CHECK(state.interactable(coin)->location == coin_direct_location);

    REQUIRE(state.move_interactable(compiled_project, key,
                                    compiled::InventoryLocation{player_inventory}));
    REQUIRE(state.set_interactable_enabled(compiled_project, key, false));
    REQUIRE(state.set_interactable_visible(compiled_project, key, false));
    const auto* key_inventory =
        std::get_if<compiled::InventoryLocation>(&state.interactable(key)->location);
    REQUIRE(key_inventory != nullptr);
    CHECK(key_inventory->inventory == player_inventory);
    CHECK_FALSE(state.interactable(key)->enabled);
    CHECK_FALSE(state.interactable(key)->visible);

    CHECK_FALSE(state.move_interactable(compiled_project, id<InteractableInstanceId>("missing"),
                                        compiled::UnplacedLocation{}));
    CHECK_FALSE(state.set_interactable_enabled(compiled_project,
                                               id<InteractableInstanceId>("missing"), true));
    CHECK_FALSE(state.set_interactable_visible(compiled_project,
                                               id<InteractableInstanceId>("missing"), true));

    noveltea::runtime::RuntimeWorld world(compiled_project, state);
    noveltea::runtime::RuntimeCommandGateway gateway(
        compiled_project, state, world, *noveltea::runtime::CapabilityGeneration::from_number(1));
    auto gateway_location = gateway.interactable_location(key);
    REQUIRE(gateway_location);
    const auto* gateway_inventory =
        std::get_if<compiled::InventoryLocation>(gateway_location.value_if());
    REQUIRE(gateway_inventory != nullptr);
    CHECK(gateway_inventory->inventory == player_inventory);
}

TEST_CASE("session state validates actors and shared Scene presentation state")
{
    const auto compiled_project = load_fixture("scene-program.json");
    auto state_result = SessionState::create(compiled_project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    const auto& frame = std::get<SceneFrame>(state.flow_stack().back());
    const ScenePresentationOwner owner{frame.frame_id, frame.scene};
    const ActorPresentationKey actor_key = SceneActorKey{owner, id<ActorSlotId>("hero-slot")};
    DesiredActorPresentation actor{
        .key = actor_key,
        .owner = owner,
        .character = id<CharacterId>("hero"),
        .profile = id<CharacterPresentationProfileId>("stage"),
        .pose = id<CharacterPoseId>("default"),
        .expression = id<CharacterExpressionId>("neutral"),
        .appearance = std::nullopt,
        .placement = {compiled::ActorPosition::Custom, {0.25, -0.1}, 1.25},
        .visible = true,
        .presentation_complete = false};

    REQUIRE(state.set_actor(compiled_project, actor));
    REQUIRE(state.actor(actor_key, owner) != nullptr);
    CHECK(state.actor(actor_key, owner)->character == id<CharacterId>("hero"));
    const compiled::AudioSpatialTarget hero =
        compiled::SceneActorAudioSpatialBinding{id<ActorSlotId>("hero-slot")};
    CHECK(state.resolve_audio_spatial_origin(compiled_project, owner, hero));
    CHECK_FALSE(state.resolve_audio_spatial_origin(compiled_project,
                                                   state.session_presentation_owner(), hero));
    REQUIRE(state.set_actor_presentation_complete(compiled_project, actor_key, owner, true));
    CHECK(state.actor(actor_key, owner)->presentation_complete);

    actor.pose = id<CharacterPoseId>("missing");
    CHECK_FALSE(state.set_actor(compiled_project, actor));
    CHECK_FALSE(state.set_actor_presentation_complete(
        compiled_project, SceneActorKey{owner, id<ActorSlotId>("missing-slot")}, owner, true));

    REQUIRE(state.set_background(
        compiled_project, compiled::BackgroundPresentation{
                              id<AssetId>("image-main"), std::string{"#223344"},
                              compiled::BackgroundFit::Center, id<MaterialId>("sprite-material")}));
    REQUIRE(state.set_layout(compiled_project, compiled::LayoutSlot::Custom,
                             id<LayoutId>("hud-assets")));
    REQUIRE(
        state.present_text(compiled_project, PresentedTextState{id<CharacterId>("hero"), "Hello",
                                                                TextMarkup::ActiveText}));
    REQUIRE(state.present_choice(
        compiled_project,
        SceneChoiceState{id<SceneId>("opening"),
                         id<SceneStepId>("choice"),
                         "Choose",
                         {{id<SceneChoiceOptionId>("layout-option"), "Layout", true},
                          {id<SceneChoiceOptionId>("transition-option"), "Transition", false}}}));
    REQUIRE(state.upsert_desired_audio(
        compiled_project,
        DesiredAudioInstance{.instance = id<DesiredAudioInstanceId>("background-music"),
                             .owner = state.session_presentation_owner(),
                             .purpose = compiled::AudioPurpose::Music,
                             .pause_policy = compiled::AudioPausePolicy::Gameplay,
                             .asset = id<AssetId>("audio-voice"),
                             .gain = 0.8,
                             .fade_in = std::chrono::milliseconds{100},
                             .fade_out = std::chrono::milliseconds{200},
                             .replacement_key =
                                 id<DesiredAudioReplacementKey>("background-music")}));

    CHECK(std::ranges::distance(state.background_overrides()) == 1);
    CHECK(state.mounted_layouts().size() == 1);
    CHECK(state.presented_text()->text == "Hello");
    CHECK(std::holds_alternative<SceneChoiceState>(*state.active_choice()));
    CHECK(state.desired_audio().size() == 1);

    CHECK_FALSE(state.set_background(
        compiled_project,
        compiled::BackgroundPresentation{id<AssetId>("missing"), std::nullopt,
                                         compiled::BackgroundFit::Cover, std::nullopt}));
    CHECK_FALSE(
        state.set_layout(compiled_project, compiled::LayoutSlot::Hud, id<LayoutId>("missing")));
    CHECK_FALSE(state.present_text(compiled_project, PresentedTextState{id<CharacterId>("missing"),
                                                                        "Bad", TextMarkup::Plain}));
    CHECK_FALSE(state.present_choice(
        compiled_project, SceneChoiceState{id<SceneId>("opening"),
                                           id<SceneStepId>("choice"),
                                           std::nullopt,
                                           {{id<SceneChoiceOptionId>("missing"), "Bad", true}}}));
    CHECK_FALSE(state.upsert_desired_audio(
        compiled_project, DesiredAudioInstance{.instance = id<DesiredAudioInstanceId>("voice"),
                                               .owner = state.session_presentation_owner(),
                                               .purpose = compiled::AudioPurpose::Voice,
                                               .pause_policy = compiled::AudioPausePolicy::Gameplay,
                                               .asset = id<AssetId>("audio-voice")}));

    REQUIRE(state.clear_layout(compiled::LayoutSlot::Custom));
    state.clear_presented_text();
    state.clear_choice();
    CHECK(state.mounted_layouts().empty());
    CHECK_FALSE(state.presented_text());
    CHECK_FALSE(state.active_choice());
    REQUIRE(state.remove_actor(compiled_project, actor_key, owner));
    CHECK(state.actors().empty());
    CHECK_FALSE(state.remove_actor(compiled_project, actor_key, owner));
}

TEST_CASE("Audio Spatial Bindings reach only Anchors of the current Room")
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json");
    REQUIRE(input.good());
    auto document = noveltea::core::json_access::parse(input).value();

    auto& start = document["definitions"]["rooms"][1];
    REQUIRE(start["id"] == "start");
    auto stage = std::find_if(
        (document["stages"]).array_range().begin(), (document["stages"]).array_range().end(),
        [](const auto& value) { return value["id"] == "room:start:default"; });
    REQUIRE(stage != (document["stages"]).array_range().end());
    (*stage)["nodes"].push_back(noveltea::core::json_access::parse(R"({
        "id":"door","anchor":true,"bounds":{"x":0,"y":0,"width":384,"height":432},
        "transform":{"position":[1344,216,0]}
    })")
                                    .value());
    auto decoded = decode_compiled_project(document, "audio-room-anchor.json");
    REQUIRE(decoded);
    auto project = std::move(decoded).value();
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    const auto owner = state.session_presentation_owner();
    const auto anchor = [](const char* room, const char* name) {
        return compiled::AudioSpatialTarget{
            compiled::RoomAnchorAudioSpatialBinding{id<RoomId>(room), id<RoomAnchorId>(name)}};
    };
    CHECK_FALSE(state.resolve_audio_spatial_origin(project, owner, anchor("start", "door")));
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt, false));
    CHECK(state.resolve_audio_spatial_origin(project, owner, anchor("start", "door")));
    CHECK_FALSE(state.resolve_audio_spatial_origin(project, owner, anchor("start", "missing")));
    CHECK_FALSE(state.resolve_audio_spatial_origin(project, owner, anchor("missing", "door")));

    DesiredAudioInstance loop{.instance = id<DesiredAudioInstanceId>("hum"),
                              .owner = owner,
                              .purpose = compiled::AudioPurpose::Ambience,
                              .asset = id<AssetId>("audio-voice"),
                              .spatial_binding = compiled::AudioSpatialBinding{
                                  anchor("start", "door"), compiled::AudioSpatialSampling::Track}};
    REQUIRE(state.upsert_desired_audio(project, loop));
    CHECK_FALSE(state.desired_audio().front().spatial_binding->sampling);
    loop.spatial_binding->sampling = compiled::AudioSpatialSampling::Snapshot;
    CHECK_FALSE(state.upsert_desired_audio(project, loop));
}

TEST_CASE("Stage Node and Character bindings resolve one exact owner's target", "[spatial-audio]")
{
    std::ifstream input(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/scene-program.json");
    REQUIRE(input.good());
    auto document = noveltea::core::json_access::parse(input).value();
    // The Scene, the Room and the Session all use the slot name "default" for different Stages.
    for (auto& stage : document["stages"].array_range()) {
        const bool start = stage["id"] == "room:start:default";
        stage["nodes"].push_back(
            noveltea::core::json_access::parse(start ? R"({"id":"radio"})" : R"({"id":"horn"})")
                .value());
        if (start)
            stage["cast"] = noveltea::core::json_access::parse(R"([{"id":"host","node":["radio"],
                "character":{"kind":"character","id":"hero"},"condition":{"kind":"always"}}])")
                                .value();
    }
    auto yard = *noveltea::test_support::json_object_by_id(document["stages"], "room:hall:default");
    yard["id"] = "yard";
    document["stages"].push_back(std::move(yard));
    auto decoded = decode_compiled_project(document, "audio-stage-node.json");
    REQUIRE(decoded);
    const auto project = std::move(decoded).value();
    auto state = SessionState::create(project).value();
    const auto root = std::get<SceneFrame>(state.flow_stack().back());
    const PresentationOwner scene = ScenePresentationOwner{root.frame_id, root.scene};
    const auto session = state.session_presentation_owner();
    FlowExecutor flow(project, state);
    REQUIRE(
        flow.call_child(id<DialogueId>("intro"), std::nullopt, FlowFramePosition{root.position}));
    const auto called = std::get<DialogueFrame>(state.flow_stack().back());
    const PresentationOwner dialogue = DialoguePresentationOwner{called.frame_id, called.dialogue};

    using Owner = compiled::AudioSpatialNodeOwner;
    const StageMountSlotId slot = id<StageMountSlotId>("default");
    const StageNodeAddress radio{{}, {id<StageNodeId>("radio")}};
    const StageNodeAddress horn{{}, {id<StageNodeId>("horn")}};
    const auto node = [&](std::optional<Owner> owner, const StageNodeAddress& address,
                          const char* room = nullptr) {
        return compiled::AudioSpatialTarget{compiled::StageNodeAudioSpatialBinding{
            owner, room ? std::optional{id<RoomId>(room)} : std::nullopt, slot, address}};
    };
    const auto resolve = [&](const PresentationOwner& owner,
                             const compiled::AudioSpatialTarget& target) {
        return state.resolve_audio_spatial_origin(project, owner, target);
    };
    const auto at = [&](const PresentationOwner& owner, const StageNodeAddress& address) {
        return std::optional<AudioSpatialOrigin>{StageNodeKey{{owner, slot}, address}};
    };

    const StageId start_stage =
        room_configuration_mounts(*project.spatial(), id<RoomId>("start"), nullptr)->front().stage;

    // Without a Room, a Dialogue never falls back to its caller's Stage.
    REQUIRE(
        state.upsert_mounted_stage(project, {.key = {scene, slot}, .stage = id<StageId>("yard")}));
    CHECK_FALSE(resolve(dialogue, node({}, horn)));
    CHECK_FALSE(resolve(dialogue, node(Owner::ActiveRoom, horn)));
    CHECK(resolve(dialogue, node(Owner::Invocation, horn)) == at(scene, horn));
    CHECK(resolve(scene, node({}, horn)) == at(scene, horn));

    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt, false));
    const PresentationOwner room = *state.current_room_presentation_owner();
    CHECK(resolve(dialogue, node({}, radio)) == at(room, radio));
    CHECK(resolve(scene, node(Owner::ActiveRoom, radio)) == at(room, radio));
    CHECK(resolve(session, node(Owner::Room, radio, "start")) == at(room, radio));
    CHECK_FALSE(resolve(dialogue, node({}, horn)));
    CHECK_FALSE(resolve(scene, node({}, radio)));
    CHECK_FALSE(resolve(dialogue, node(Owner::Room, horn, "hall")));
    CHECK_FALSE(resolve(dialogue, node(Owner::RuntimeSession, radio)));
    REQUIRE(state.upsert_mounted_stage(project,
                                       {.key = {session, slot}, .stage = id<StageId>("yard")}));
    CHECK(resolve(dialogue, node(Owner::RuntimeSession, horn)) == at(session, horn));

    const auto actor = [](auto key) {
        return compiled::AudioSpatialTarget{
            compiled::CharacterPresentationAudioSpatialBinding{std::move(key)}};
    };
    const auto cast = [&](const char* where, const char* entry) {
        return actor(compiled::RoomCastActor{id<RoomId>(where), slot, id<StageCastEntryId>(entry)});
    };
    CHECK(resolve(dialogue, cast("start", "host")) ==
          std::optional<AudioSpatialOrigin>{
              ActorAudioOrigin{stage_cast_actor_key(start_stage, id<StageCastEntryId>("host")),
                               StageMountKey{room, slot}}});
    CHECK_FALSE(resolve(dialogue, cast("start", "guest")));
    CHECK_FALSE(resolve(dialogue, cast("hall", "host")));
    // The same Character's own presentation is another target, never the cast entry.
    const CharacterActorKey hero{id<CharacterId>("hero")};
    CHECK(resolve(dialogue, actor(hero)) ==
          std::optional<AudioSpatialOrigin>{ActorAudioOrigin{hero}});
    CHECK_FALSE(
        resolve(dialogue, actor(compiled::DialogueSlotActor{id<DialogueStageSlotId>("speaker")})));

    // A scoped instance name that two owners use is ambiguous.
    const ScopedActorKey shared{StrongId<ScopedActorInstanceTag>::create("shared").value()};
    DesiredActorPresentation shown{.key = shared,
                                   .owner = scene,
                                   .character = id<CharacterId>("hero"),
                                   .profile = id<CharacterPresentationProfileId>("stage"),
                                   .pose = id<CharacterPoseId>("default"),
                                   .expression = id<CharacterExpressionId>("neutral"),
                                   .appearance = std::nullopt,
                                   .placement = {compiled::ActorPosition::Center, {0, 0}, 1},
                                   .visible = true};
    REQUIRE(state.set_actor(project, shown));
    CHECK(resolve(dialogue, actor(shared)));
    shown.owner = session;
    REQUIRE(state.set_actor(project, shown));
    CHECK_FALSE(resolve(dialogue, actor(shared)));

    const auto admit = [&](const PresentationOwner& owner, compiled::AudioSpatialBinding binding) {
        return static_cast<bool>(
            state.admit_desired_audio(project, {.instance = id<DesiredAudioInstanceId>("hum"),
                                                .owner = owner,
                                                .purpose = compiled::AudioPurpose::Ambience,
                                                .asset = id<AssetId>("audio-voice"),
                                                .spatial_binding = std::move(binding)}));
    };
    // A loop keeps the Room, not the visit, that was active when it started.
    CHECK(admit(session, {node(Owner::ActiveRoom, radio)}));
    CHECK(state.desired_audio().front().spatial_binding->target ==
          node(Owner::Room, radio, "start"));
    // A compiled target may start unmounted. Everything else has to be there and outlive the loop.
    CHECK(admit(session, {node(Owner::Room, horn, "hall")}));
    CHECK(admit(session, {cast("start", "host")}));
    CHECK(admit(session, {actor(hero)}));
    CHECK(admit(session, {node(Owner::RuntimeSession, horn)}));
    CHECK_FALSE(admit(session, {node(Owner::Room, radio, "hall")}));
    CHECK_FALSE(admit(session, {node(Owner::RuntimeSession, radio)}));
    CHECK_FALSE(admit(session, {node(Owner::Invocation, horn)}));
    CHECK_FALSE(admit(session, {actor(CharacterActorKey{id<CharacterId>("nobody")})}));
    CHECK_FALSE(admit(session, {compiled::SceneActorAudioSpatialBinding{id<ActorSlotId>("hero")}}));
    CHECK_FALSE(admit(
        session, {node(Owner::Room, radio, "start"), compiled::AudioSpatialSampling::Snapshot}));
    CHECK_FALSE(admit(session, {actor(shared)}));
    const ScopedActorKey lone{StrongId<ScopedActorInstanceTag>::create("lone").value()};
    shown.key = lone;
    shown.owner = scene;
    REQUIRE(state.set_actor(project, shown));
    CHECK(admit(scene, {actor(lone)}));
    CHECK_FALSE(admit(session, {actor(lone)}));
    const auto extra = id<StageMountSlotId>("extra");
    const compiled::AudioSpatialBinding visiting{
        compiled::StageNodeAudioSpatialBinding{Owner::ActiveRoom, std::nullopt, extra, horn}};
    CHECK_FALSE(admit(session, visiting));
    REQUIRE(
        state.upsert_mounted_stage(project, {.key = {room, extra}, .stage = id<StageId>("yard")}));
    CHECK_FALSE(admit(session, visiting));
    CHECK(admit(scene, visiting));
}

TEST_CASE("desired audio supports layered ambience and explicit replacement policy")
{
    const auto project = load_fixture("scene-program.json");
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    const auto owner = state.session_presentation_owner();
    const auto music_key = id<DesiredAudioReplacementKey>("background-music");

    REQUIRE(state.upsert_desired_audio(
        project, DesiredAudioInstance{.instance = id<DesiredAudioInstanceId>("music-one"),
                                      .owner = owner,
                                      .purpose = compiled::AudioPurpose::Music,
                                      .pause_policy = compiled::AudioPausePolicy::Gameplay,
                                      .asset = id<AssetId>("audio-voice"),
                                      .gain = 0.7,
                                      .fade_in = std::chrono::milliseconds{100},
                                      .fade_out = std::chrono::milliseconds{250},
                                      .replacement_key = music_key}));
    REQUIRE(state.upsert_desired_audio(
        project, DesiredAudioInstance{.instance = id<DesiredAudioInstanceId>("rain-near"),
                                      .owner = owner,
                                      .purpose = compiled::AudioPurpose::Ambience,
                                      .pause_policy = compiled::AudioPausePolicy::Gameplay,
                                      .asset = id<AssetId>("audio-voice"),
                                      .gain = 0.5}));
    REQUIRE(state.upsert_desired_audio(
        project, DesiredAudioInstance{.instance = id<DesiredAudioInstanceId>("rain-far"),
                                      .owner = owner,
                                      .purpose = compiled::AudioPurpose::Ambience,
                                      .pause_policy = compiled::AudioPausePolicy::Gameplay,
                                      .asset = id<AssetId>("audio-voice"),
                                      .gain = 0.25}));
    CHECK(state.desired_audio().size() == 3);

    REQUIRE(state.upsert_desired_audio(
        project, DesiredAudioInstance{.instance = id<DesiredAudioInstanceId>("music-two"),
                                      .owner = owner,
                                      .purpose = compiled::AudioPurpose::Music,
                                      .pause_policy = compiled::AudioPausePolicy::Gameplay,
                                      .asset = id<AssetId>("audio-voice"),
                                      .gain = 0.8,
                                      .fade_in = std::chrono::milliseconds{300},
                                      .fade_out = std::chrono::milliseconds{400},
                                      .replacement_key = music_key}));
    CHECK(state.desired_audio().size() == 3);
    CHECK(state.desired_audio(id<DesiredAudioInstanceId>("music-one"), owner) == nullptr);
    REQUIRE(state.desired_audio(id<DesiredAudioInstanceId>("music-two"), owner));

    REQUIRE(state.remove_desired_audio(id<DesiredAudioInstanceId>("rain-near"), owner));
    CHECK(state.desired_audio().size() == 2);
    REQUIRE(state.remove_desired_audio_purpose(compiled::AudioPurpose::Ambience, owner));
    REQUIRE(state.desired_audio().size() == 1);
    CHECK(state.desired_audio().front().instance == id<DesiredAudioInstanceId>("music-two"));
}

TEST_CASE("desired presentation ownership isolates nested Scene invocations and authorities")
{
    const auto project = load_fixture("scene-program.json");
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    auto second_created = SessionState::create(project);
    REQUIRE(second_created);
    CHECK(second_created.value().presentation_session_id() != state.presentation_session_id());
    CHECK(second_created.value().shell_presentation_owner() != state.shell_presentation_owner());
    FlowExecutor flow(project, state);

    const auto root = std::get<SceneFrame>(state.flow_stack().back());
    const ScenePresentationOwner root_owner{root.frame_id, root.scene};
    const ActorPresentationKey root_key = SceneActorKey{root_owner, id<ActorSlotId>("hero-slot")};
    REQUIRE(state.set_actor(project,
                            DesiredActorPresentation{root_key,
                                                     root_owner,
                                                     id<CharacterId>("hero"),
                                                     id<CharacterPresentationProfileId>("stage"),
                                                     id<CharacterPoseId>("default"),
                                                     id<CharacterExpressionId>("neutral"),
                                                     std::nullopt,
                                                     std::nullopt,
                                                     {},
                                                     true,
                                                     true}));

    REQUIRE(flow.call_child(root.scene, FlowFramePosition{root.position}));
    const auto child = std::get<SceneFrame>(state.flow_stack().back());
    const ScenePresentationOwner child_owner{child.frame_id, child.scene};
    const ActorPresentationKey child_key = SceneActorKey{child_owner, id<ActorSlotId>("hero-slot")};
    CHECK(child_key != root_key);
    REQUIRE(state.set_actor(project,
                            DesiredActorPresentation{child_key,
                                                     child_owner,
                                                     id<CharacterId>("hero"),
                                                     id<CharacterPresentationProfileId>("stage"),
                                                     id<CharacterPoseId>("default"),
                                                     id<CharacterExpressionId>("neutral"),
                                                     std::nullopt,
                                                     std::nullopt,
                                                     {},
                                                     true,
                                                     true}));
    REQUIRE(std::ranges::distance(state.actors()) == 2);

    REQUIRE(flow.return_from_flow());
    REQUIRE(state.actor(root_key, root_owner) != nullptr);
    CHECK(state.actor(child_key, child_owner) == nullptr);

    const ActorPresentationKey persistent_key = CharacterActorKey{id<CharacterId>("hero")};
    REQUIRE(state.set_actor(project,
                            DesiredActorPresentation{persistent_key,
                                                     state.session_presentation_owner(),
                                                     id<CharacterId>("hero"),
                                                     id<CharacterPresentationProfileId>("stage"),
                                                     id<CharacterPoseId>("default"),
                                                     id<CharacterExpressionId>("neutral"),
                                                     std::nullopt,
                                                     std::nullopt,
                                                     {},
                                                     true,
                                                     true}));
    REQUIRE(state.set_actor(project,
                            DesiredActorPresentation{persistent_key,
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
    CHECK(state.actor(persistent_key, state.session_presentation_owner()) != nullptr);
    CHECK(state.actor(persistent_key, state.shell_presentation_owner()) != nullptr);

    const auto environment_id = id<PresentationEnvironmentInstanceId>("shared-loop");
    REQUIRE(state.upsert_presentation_environment(
        project, environment(environment_id, state.session_presentation_owner(), "session-loop")));
    const PresentationOwner named_room = RoomPresentationOwner{id<RoomId>("start")};
    REQUIRE(state.upsert_presentation_environment(
        project, environment(environment_id, named_room, "room-loop")));
    REQUIRE(std::ranges::distance(state.presentation_environments()) == 2);
    REQUIRE(state.upsert_presentation_environment(
        project, environment(environment_id, state.shell_presentation_owner(), "shell-loop")));
    CHECK(std::ranges::distance(state.presentation_environments()) == 3);

    noveltea::runtime::RuntimeWorld world(project, state);
    noveltea::runtime::RuntimeCommandGateway gateway(
        project, state, world, *noveltea::runtime::CapabilityGeneration::from_number(1));
    CHECK_FALSE(gateway.upsert_presentation_environment(
        environment(id<PresentationEnvironmentInstanceId>("forbidden-shell"),
                    state.shell_presentation_owner(), "shell-only")));
    CHECK(gateway.command_queue().size() == 0);
    CHECK_FALSE(gateway.upsert_presentation_environment(
        environment(id<PresentationEnvironmentInstanceId>("missing-room"),
                    RoomPresentationOwner{id<RoomId>("missing")}, "invalid-loop")));
    CHECK(gateway.command_queue().size() == 0);
    REQUIRE(gateway.upsert_presentation_environment(
        environment(id<PresentationEnvironmentInstanceId>("queued-gameplay"),
                    state.session_presentation_owner(), "gameplay-loop")));
    CHECK(gateway.command_queue().size() == 1);

    CHECK_FALSE(state.validate_presentation_owner(child_owner));
}

TEST_CASE("Audio Filter arbitration uses qualified targets and foreground owner precedence")
{
    const auto project = load_fixture("scene-program.json");
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    const PresentationOwner session = state.session_presentation_owner();
    const auto root = std::get<SceneFrame>(state.flow_stack().back());
    const PresentationOwner scene = ScenePresentationOwner{root.frame_id, root.scene};
    const auto radio = id<DesiredAudioInstanceId>("radio");
    const AudioFilterTarget session_radio = AudioFilterInstanceTarget{session, radio};
    const AudioFilterTarget scene_radio = AudioFilterInstanceTarget{scene, radio};
    const AudioFilterTarget music = AudioFilterBusTarget{compiled::AudioPurpose::Music};
    const auto low = AudioFilterKind::LowPass;
    auto set = [&](const PresentationOwner& owner, const AudioFilterTarget& target, double hz) {
        REQUIRE(state.upsert_desired_audio_filter(
            project, {owner, target, low, AudioPassFilter{hz, 2, 1.0}}));
    };
    auto effective = [&](const AudioFilterTarget& target, const PresentationOwner& owner,
                         double hz) {
        const auto* filter = state.effective_audio_filter(target, low);
        REQUIRE(filter);
        CHECK(filter->owner == owner);
        CHECK(std::get<AudioPassFilter>(filter->params).cutoff_hz == hz);
    };
    set(session, session_radio, 900);
    set(scene, session_radio, 300);
    set(scene, scene_radio, 1200);
    CHECK(state.effective_audio_filter(session_radio, low) == nullptr);
    CHECK(state.desired_audio_filter(scene, session_radio, low) != nullptr);
    REQUIRE(state.upsert_desired_audio(
        project, {.instance = radio, .owner = session, .asset = id<AssetId>("audio-voice")}));
    REQUIRE(state.upsert_desired_audio(
        project, {.instance = radio, .owner = scene, .asset = id<AssetId>("audio-voice")}));
    effective(session_radio, scene, 300);
    effective(scene_radio, scene, 1200);

    set(session, music, 1000);
    const PresentationOwner named = RoomPresentationOwner{id<RoomId>("start")};
    set(named, music, 800);
    effective(music, session, 1000);
    REQUIRE(state.commit_room_entry(project, id<RoomId>("start"), std::nullopt));
    effective(music, named, 800);
    const auto current = state.current_room_presentation_owner();
    REQUIRE(current);
    set(*current, music, 600);
    effective(music, *current, 600);
    set(scene, music, 400);
    effective(music, scene, 400);
    FlowExecutor flow(project, state);
    REQUIRE(flow.call_child(root.scene, FlowFramePosition{root.position}));
    const auto child = std::get<SceneFrame>(state.flow_stack().back());
    const PresentationOwner child_owner = ScenePresentationOwner{child.frame_id, child.scene};
    set(child_owner, music, 200);
    effective(music, child_owner, 200);
    REQUIRE(
        flow.call_child(id<DialogueId>("intro"), std::nullopt, FlowFramePosition{child.position}));
    const auto dialogue = std::get<DialogueFrame>(state.flow_stack().back());
    const PresentationOwner dialogue_owner =
        DialoguePresentationOwner{dialogue.frame_id, dialogue.dialogue};
    set(dialogue_owner, music, 100);
    effective(music, dialogue_owner, 100);
    REQUIRE(state.remove_desired_audio_filter(project, dialogue_owner, music, std::nullopt));
    effective(music, child_owner, 200);
    REQUIRE(flow.return_from_flow());
    REQUIRE(flow.return_from_flow());
    effective(music, scene, 400);

    REQUIRE(flow.start_detached(id<SceneId>("closing"),
                                compiled::DetachedSceneOwner::RuntimeSession, {}));
    auto detached = flow.run_detached_flows([&]() {
        const auto branch = std::get<SceneFrame>(state.flow_stack().back());
        const PresentationOwner branch_owner =
            ScenePresentationOwner{branch.frame_id, branch.scene};
        set(branch_owner, music, 30);
        effective(music, scene, 400);
        effective(session_radio, scene, 300);
        CHECK(state.desired_audio_filter(branch_owner, music, low) != nullptr);
        return DetachedFlowStepResult{};
    });
    CHECK(detached.diagnostics.empty());
    effective(music, scene, 400);
    flow.discard_all_detached();

    state.clear_audio_filter_transitions();
    const auto scene_filter = *state.effective_audio_filter(music, low);
    REQUIRE(state.remove_desired_audio_filter(project, scene, music, low, 150));
    REQUIRE(state.audio_filter_transitions().size() == 1);
    const auto& transition = state.audio_filter_transitions().front();
    CHECK(transition.from == scene_filter);
    REQUIRE(transition.to);
    CHECK(transition.to->owner == PresentationOwner{*current});
    CHECK(transition.fade_ms == 150);
    effective(music, *current, 600);
    state.clear_audio_filter_transitions();
    set(scene, music, 400);

    const auto before = state.desired_audio_filters();
    CHECK_FALSE(state.upsert_desired_audio_filter(
        project,
        {scene, AudioFilterBusTarget{compiled::AudioPurpose::UiSound}, low, AudioPassFilter{}}));
    CHECK_FALSE(state.upsert_desired_audio_filter(
        project, {scene, music, low, AudioPassFilter{10.0, 3, 2.0}}));
    CHECK_FALSE(state.upsert_desired_audio_filter(
        project, {state.shell_presentation_owner(), music, low, AudioPassFilter{}}));
    CHECK(state.desired_audio_filters() == before);
    CHECK_FALSE(state.remove_desired_audio_filter(project, scene, music, low, 30001));

    REQUIRE(state.remove_desired_audio(radio, session));
    CHECK(state.effective_audio_filter(session_radio, low) == nullptr);
    REQUIRE(state.upsert_desired_audio(
        project, {.instance = radio, .owner = session, .asset = id<AssetId>("audio-voice")}));
    effective(session_radio, scene, 300);
    state.remove_presentation_owned_by(scene);
    effective(session_radio, session, 900);
    CHECK(state.desired_audio_filter(scene, scene_radio, low) == nullptr);
    effective(music, *current, 600);
    REQUIRE(state.commit_room_entry(project, id<RoomId>("hall"), std::nullopt));
    effective(music, session, 1000);
    CHECK(state.desired_audio_filter(named, music, low) != nullptr);
}

TEST_CASE("current Room presentation cleans up per visit while named Room state reactivates")
{
    const auto project = load_fixture("comprehensive.json");
    auto created = SessionState::create(project);
    REQUIRE(created);
    auto state = std::move(created).value();
    const auto start = id<RoomId>("start");
    const auto hall = id<RoomId>("hall");

    REQUIRE(state.commit_room_entry(project, start, std::nullopt));
    const auto first_visit = state.current_room_presentation_owner();
    REQUIRE(first_visit);
    REQUIRE(state.upsert_presentation_environment(
        project,
        environment(id<PresentationEnvironmentInstanceId>("visit-fog"), *first_visit, "fog")));
    const PresentationOwner named_start = RoomPresentationOwner{start};
    REQUIRE(state.upsert_presentation_environment(
        project,
        environment(id<PresentationEnvironmentInstanceId>("room-loop"), named_start, "rain-loop")));

    REQUIRE(state.commit_room_entry(project, hall, std::nullopt));
    CHECK(std::ranges::distance(state.presentation_environments()) == 1);
    CHECK_FALSE(state.presentation_owner_is_active(named_start));
    CHECK_FALSE(state.validate_presentation_owner(*first_visit));

    REQUIRE(state.commit_room_entry(project, start, std::nullopt));
    const auto second_visit = state.current_room_presentation_owner();
    REQUIRE(second_visit);
    CHECK(second_visit->visit != first_visit->visit);
    CHECK(state.presentation_owner_is_active(named_start));
    REQUIRE(std::ranges::distance(state.presentation_environments()) == 1);
    CHECK(state.presentation_environments().front().instance ==
          id<PresentationEnvironmentInstanceId>("room-loop"));
}

TEST_CASE("session random state is deterministic and invalid ranges are failure-atomic")
{
    const auto compiled_project = load_fixture("minimal.json");
    auto left_result = SessionState::create(compiled_project);
    auto right_result = SessionState::create(compiled_project);
    REQUIRE(left_result);
    REQUIRE(right_result);
    auto left = std::move(left_result).value();
    auto right = std::move(right_result).value();

    left.seed_random(123456789);
    right.seed_random(123456789);
    const auto first = left.next_random_u64();
    CHECK(first == 2466975172287755897ULL);
    CHECK(first == right.next_random_u64());
    CHECK(left.next_random_unit() == right.next_random_unit());
    REQUIRE(left.next_random_integer(-10, 10));
    REQUIRE(right.next_random_integer(-10, 10));
    CHECK(left.next_random_integer(-10, 10).value() == right.next_random_integer(-10, 10).value());

    const auto before = left.random_state();
    auto invalid = left.next_random_integer(5, 4);
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error().front().code == "runtime.invalid_random_range");
    CHECK(left.random_state() == before);
}

TEST_CASE("session state owns Dialogue history show-once choices and typed text log")
{
    const auto compiled_project = load_fixture("dialogue-program.json");
    auto state_result = SessionState::create(compiled_project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    const DialogueLineHistoryKey line{id<DialogueId>("intro"),
                                      id<DialogueSegmentId>("inline-line")};
    const DialogueChoiceHistoryKey choice{id<DialogueId>("intro"),
                                          id<DialogueEdgeId>("choice-redirect")};

    CHECK(state.dialogue_line_visits(line) == 0);
    REQUIRE(state.record_dialogue_line(compiled_project, line));
    REQUIRE(state.record_dialogue_line(compiled_project, line));
    CHECK(state.dialogue_line_visits(line) == 2);
    REQUIRE(state.record_dialogue_choice(compiled_project, choice));
    CHECK(state.dialogue_choice_visits(choice) == 1);
    CHECK_FALSE(state.record_dialogue_line(
        compiled_project,
        DialogueLineHistoryKey{id<DialogueId>("intro"), id<DialogueSegmentId>("missing")}));
    CHECK_FALSE(state.record_dialogue_choice(
        compiled_project,
        DialogueChoiceHistoryKey{id<DialogueId>("intro"), id<DialogueEdgeId>("start-choice")}));

    REQUIRE(state.present_choice(
        compiled_project,
        DialogueChoiceState{id<DialogueId>("intro"),
                            id<DialogueBlockId>("choice"),
                            {{id<DialogueEdgeId>("choice-redirect"), "Continue", true},
                             {id<DialogueEdgeId>("choice-final"), "Finish", false}}}));
    CHECK(std::holds_alternative<DialogueChoiceState>(*state.active_choice()));
    CHECK_FALSE(state.present_choice(
        compiled_project,
        DialogueChoiceState{id<DialogueId>("intro"),
                            id<DialogueBlockId>("start"),
                            {{id<DialogueEdgeId>("choice-redirect"), "Bad", true}}}));

    REQUIRE(state.append_text_log(
        compiled_project,
        TextLogEntry{TextLogEntryKind::Line,
                     DialogueLineTextLogOrigin{id<DialogueId>("intro"),
                                               id<DialogueSegmentId>("inline-line")},
                     id<CharacterId>("hero"), "Inline dialogue.", TextMarkup::Plain}));
    REQUIRE(state.append_text_log(
        compiled_project,
        TextLogEntry{TextLogEntryKind::Choice,
                     DialogueChoiceTextLogOrigin{id<DialogueId>("intro"),
                                                 id<DialogueEdgeId>("choice-redirect")},
                     std::nullopt, "Continue", TextMarkup::Plain}));
    CHECK(state.text_log().size() == 2);
    CHECK_FALSE(state.append_text_log(
        compiled_project, TextLogEntry{TextLogEntryKind::Line,
                                       DialogueLineTextLogOrigin{id<DialogueId>("intro"),
                                                                 id<DialogueSegmentId>("missing")},
                                       std::nullopt, "Bad", TextMarkup::Plain}));
    CHECK_FALSE(state.append_text_log(
        compiled_project,
        TextLogEntry{TextLogEntryKind::Notification,
                     DialogueLineTextLogOrigin{id<DialogueId>("intro"),
                                               id<DialogueSegmentId>("inline-line")},
                     std::nullopt, "Wrong kind", TextMarkup::Plain}));
}

TEST_CASE("session state validates Room visits and overlays")
{
    const auto compiled_project = load_fixture("comprehensive.json");
    auto state_result = SessionState::create(compiled_project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    const auto start = id<RoomId>("start");

    REQUIRE(state.record_room_visit(compiled_project, start));
    REQUIRE(state.record_room_visit(compiled_project, start));
    CHECK(state.room_visits(start) == 2);
    CHECK_FALSE(state.record_room_visit(compiled_project, id<RoomId>("missing")));
    REQUIRE(state.set_overlay(compiled_project, start, id<RoomOverlayId>("start-overlay"), false));
    REQUIRE(state.mounted_layouts().size() == 1);
    CHECK_FALSE(state.mounted_layouts().front().policy.visibility == LayoutVisibility::Visible);
    CHECK_FALSE(state.set_overlay(compiled_project, start, id<RoomOverlayId>("missing"), true));
}

TEST_CASE("Room entry overlays receive stable Mount occurrence identity")
{
    const auto compiled_project = load_fixture("comprehensive.json");
    auto state_result = SessionState::create(compiled_project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    const auto start = id<RoomId>("start");

    REQUIRE(state.commit_room_entry(compiled_project, start, std::nullopt));
    const auto overlay = std::find_if(
        state.mounted_layouts().begin(), state.mounted_layouts().end(), [&](const auto& layout) {
            const auto* key = std::get_if<RoomOverlayLayoutMountKey>(&layout.key);
            return key && key->room == start && key->overlay == id<RoomOverlayId>("start-overlay");
        });
    REQUIRE(overlay != state.mounted_layouts().end());
    REQUIRE(overlay->occurrence);
    const auto occurrence = *overlay->occurrence;
    const auto placement_layout = std::find_if(
        state.mounted_layouts().begin(), state.mounted_layouts().end(), [&](const auto& layout) {
            const auto* key = std::get_if<RoomPlacementLayoutMountKey>(&layout.key);
            return key && key->room == start &&
                   key->placement == id<RoomPlacementId>("key-placement");
        });
    REQUIRE(placement_layout != state.mounted_layouts().end());
    CHECK(placement_layout->layout == id<LayoutId>("hud-inline"));
    CHECK(placement_layout->policy.plane == PresentationPlane::WorldOverlay);
    CHECK(placement_layout->policy.local_order == 1024);

    REQUIRE(state.commit_room_entry(compiled_project, start, std::nullopt));
    const auto retained = std::find_if(
        state.mounted_layouts().begin(), state.mounted_layouts().end(), [&](const auto& layout) {
            const auto* key = std::get_if<RoomOverlayLayoutMountKey>(&layout.key);
            return key && key->room == start && key->overlay == id<RoomOverlayId>("start-overlay");
        });
    REQUIRE(retained != state.mounted_layouts().end());
    REQUIRE(retained->occurrence);
    CHECK(*retained->occurrence == occurrence);
}

TEST_CASE("presentation target application preserves compatible Layout Mount occurrences")
{
    const auto compiled_project = load_fixture("comprehensive.json");
    auto state_result = SessionState::create(compiled_project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    const auto owner = PresentationOwner{state.session_presentation_owner()};
    REQUIRE(state.set_layout(compiled_project, owner, compiled::LayoutSlot::Custom,
                             id<LayoutId>("hud-inline")));
    REQUIRE(state.mounted_layouts().size() == 1);
    REQUIRE(state.mounted_layouts().front().occurrence);
    const auto occurrence = *state.mounted_layouts().front().occurrence;

    auto updated = state.mounted_layouts().front();
    updated.policy.local_order = 17;
    REQUIRE(state.apply_presentation_target(
        compiled_project, PresentationTargetDraft{.nodes = state.stage_feature_state(),
                                                  .layouts = {std::move(updated)}}));
    REQUIRE(state.mounted_layouts().size() == 1);
    REQUIRE(state.mounted_layouts().front().occurrence);
    CHECK(*state.mounted_layouts().front().occurrence == occurrence);
    CHECK(state.mounted_layouts().front().policy.local_order == 17);
}

TEST_CASE("contextual Layout parent lifetime and replacement groups are occurrence-bound")
{
    const auto compiled_project = load_fixture("comprehensive.json");
    auto state_result = SessionState::create(compiled_project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    const PresentationOwner owner{state.session_presentation_owner()};

    REQUIRE(state.set_layout(compiled_project, owner, compiled::LayoutSlot::Custom,
                             id<LayoutId>("hud-inline")));
    REQUIRE(state.mounted_layouts().size() == 1);
    auto prototype = state.mounted_layouts().front();
    REQUIRE(state.remove_mounted_layout(prototype.key, owner));
    REQUIRE(state.mounted_layouts().empty());

    const auto replacement_group = id<LayoutReplacementGroupId>("contextual-default");
    const MountedLayoutPresentationKey first_key =
        ScopedLayoutMountKey{id<ScopedLayoutInstanceId>("contextual-first")};
    prototype.key = first_key;
    prototype.occurrence.reset();
    prototype.trigger_context = TriggerContext{
        .pointer = TriggerPoint{0.25, 0.5},
        .source_bounds = TriggerRect{0.2, 0.4, 0.1, 0.2},
    };
    prototype.presentation_parent.reset();
    prototype.replacement_group = replacement_group;
    REQUIRE(state.upsert_mounted_layout(compiled_project, prototype));
    REQUIRE(state.mounted_layouts().size() == 1);
    REQUIRE(state.mounted_layouts().front().occurrence);
    const auto first_occurrence = *state.mounted_layouts().front().occurrence;

    auto child = prototype;
    child.key = ScopedLayoutMountKey{id<ScopedLayoutInstanceId>("contextual-child")};
    child.occurrence.reset();
    child.replacement_group.reset();
    child.presentation_parent = LayoutPresentationParent{owner, first_key, first_occurrence};
    REQUIRE(state.upsert_mounted_layout(compiled_project, child));
    REQUIRE(state.mounted_layouts().size() == 2);
    const auto child_mount = std::ranges::find_if(
        state.mounted_layouts(), [&](const auto& mounted) { return mounted.key == child.key; });
    REQUIRE(child_mount != state.mounted_layouts().end());
    CHECK(child_mount->trigger_context == prototype.trigger_context);

    auto replacement = prototype;
    replacement.key = ScopedLayoutMountKey{id<ScopedLayoutInstanceId>("contextual-second")};
    replacement.occurrence.reset();
    replacement.trigger_context = TriggerContext{.pointer = TriggerPoint{0.75, 0.25}};
    REQUIRE(state.upsert_mounted_layout(compiled_project, replacement));
    REQUIRE(state.mounted_layouts().size() == 1);
    CHECK(state.mounted_layouts().front().key == replacement.key);
    CHECK(state.mounted_layouts().front().replacement_group == replacement_group);
    CHECK(state.mounted_layouts().front().trigger_context == replacement.trigger_context);

    auto stale_child = child;
    stale_child.key = ScopedLayoutMountKey{id<ScopedLayoutInstanceId>("contextual-stale-child")};
    stale_child.occurrence.reset();
    CHECK_FALSE(state.upsert_mounted_layout(compiled_project, stale_child));

    auto coexist = prototype;
    coexist.key = ScopedLayoutMountKey{id<ScopedLayoutInstanceId>("contextual-coexist")};
    coexist.occurrence.reset();
    coexist.replacement_group.reset();
    coexist.presentation_parent.reset();
    REQUIRE(state.upsert_mounted_layout(compiled_project, coexist));
    CHECK(state.mounted_layouts().size() == 2);

    REQUIRE(state.remove_mounted_layout(replacement.key, owner));
    REQUIRE(state.mounted_layouts().size() == 1);
    CHECK(state.mounted_layouts().front().key == coexist.key);
}

TEST_CASE("contextual Layout presentation parent rejects descendant cycles")
{
    const auto compiled_project = load_fixture("comprehensive.json");
    auto state_result = SessionState::create(compiled_project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    const PresentationOwner owner{state.session_presentation_owner()};

    REQUIRE(state.set_layout(compiled_project, owner, compiled::LayoutSlot::Custom,
                             id<LayoutId>("hud-inline")));
    auto prototype = state.mounted_layouts().front();
    REQUIRE(state.remove_mounted_layout(prototype.key, owner));

    prototype.key = ScopedLayoutMountKey{id<ScopedLayoutInstanceId>("parent")};
    prototype.occurrence.reset();
    REQUIRE(state.upsert_mounted_layout(compiled_project, prototype));
    REQUIRE(state.mounted_layouts().front().occurrence);
    const auto parent_occurrence = *state.mounted_layouts().front().occurrence;

    auto child = prototype;
    child.key = ScopedLayoutMountKey{id<ScopedLayoutInstanceId>("child")};
    child.occurrence.reset();
    child.presentation_parent = LayoutPresentationParent{owner, prototype.key, parent_occurrence};
    REQUIRE(state.upsert_mounted_layout(compiled_project, child));
    const auto child_mount = std::ranges::find_if(
        state.mounted_layouts(), [&](const auto& mounted) { return mounted.key == child.key; });
    REQUIRE(child_mount != state.mounted_layouts().end());
    REQUIRE(child_mount->occurrence);

    auto cyclic_parent = prototype;
    cyclic_parent.presentation_parent =
        LayoutPresentationParent{owner, child.key, *child_mount->occurrence};
    const auto rejected = state.upsert_mounted_layout(compiled_project, cyclic_parent);
    REQUIRE_FALSE(rejected);
    REQUIRE_FALSE(rejected.error().empty());
    CHECK(rejected.error().front().code == "runtime.invalid_layout_presentation_parent");
}

TEST_CASE("occurrence Material Parameters enforce binding authority and bounded postprocess state")
{
    const auto compiled_project = load_fixture("scene-program.json");
    auto state_result = SessionState::create(compiled_project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    const PresentationOwner owner{state.session_presentation_owner()};
    const auto sprite_material = id<MaterialId>("sprite-material");
    const auto postprocess_material = id<MaterialId>("scene-postprocess-material");

    REQUIRE(state.upsert_background_override(
        compiled_project,
        DesiredBackgroundOverride{owner, compiled::BackgroundPresentation{
                                             std::nullopt, std::string{"#ffffff"},
                                             compiled::BackgroundFit::Cover, sprite_material}}));

    const MaterialParameterTarget background = stage_background_material();
    CHECK_FALSE(state.upsert_material_parameter(
        compiled_project,
        DesiredMaterialParameter{owner, background, sprite_material, "u_useTexture", 0.5,
                                 std::nullopt, MaterialClockPolicy::Gameplay}));
    CHECK(state.material_parameter(background, owner, sprite_material, "u_useTexture") == nullptr);

    for (std::size_t index = 0; index < max_postprocess_effects_per_scope; ++index) {
        const auto instance = id<PostprocessEffectInstanceId>("fx-" + std::to_string(index));
        REQUIRE(state.upsert_postprocess_effect(
            compiled_project,
            DesiredPostprocessEffect{
                instance,
                owner,
                postprocess_material,
                compiled::MaterialPostprocessScope::World,
                static_cast<std::int32_t>(max_postprocess_effects_per_scope - index),
                MaterialClockPolicy::Gameplay,
                {},
                {},
                true}));
    }
    const auto bound_instance = id<PostprocessEffectInstanceId>("fx-0");
    const MaterialParameterTarget postprocess = PostprocessMaterialOccurrence{bound_instance};
    CHECK_FALSE(state.upsert_material_parameter(
        compiled_project, DesiredMaterialParameter{
                              owner, postprocess, postprocess_material, "u_tint", std::nullopt,
                              MaterialStandardFacetBinding{MaterialStandardFacet::OccurrenceTime},
                              MaterialClockPolicy::UnscaledPresentation}));
    REQUIRE(state.upsert_material_parameter(
        compiled_project,
        DesiredMaterialParameter{owner, postprocess, postprocess_material, "u_tint",
                                 compiled::MaterialColorValue{0.75, 0.75, 0.75, 1.0}, std::nullopt,
                                 MaterialClockPolicy::Gameplay}));
    REQUIRE(state.remove_material_parameter(postprocess, owner, postprocess_material, "u_tint"));
    CHECK(state.postprocess_effects().size() == max_postprocess_effects_per_scope);
    CHECK(std::is_sorted(state.postprocess_effects().begin(), state.postprocess_effects().end(),
                         [](const auto& left, const auto& right) {
                             if (left.order != right.order)
                                 return left.order < right.order;
                             return left.instance.text() < right.instance.text();
                         }));
    CHECK_FALSE(state.upsert_postprocess_effect(
        compiled_project, DesiredPostprocessEffect{id<PostprocessEffectInstanceId>("fx-overflow"),
                                                   owner,
                                                   postprocess_material,
                                                   compiled::MaterialPostprocessScope::World,
                                                   99,
                                                   MaterialClockPolicy::Gameplay,
                                                   {},
                                                   {},
                                                   true}));
}

TEST_CASE("runtime Material integers enforce the exact float-backed ABI boundary")
{
    const auto compiled_project = project();
    auto state_result = SessionState::create(compiled_project);
    REQUIRE(state_result);
    auto state = std::move(state_result).value();
    const PresentationOwner owner{state.session_presentation_owner()};
    const MaterialParameterTarget occurrence = MaterialWideMaterialOccurrence{};
    const auto material = id<MaterialId>("int-material");

    REQUIRE(state.upsert_material_parameter(
        compiled_project, DesiredMaterialParameter{owner, occurrence, material, "u_index",
                                                   -compiled::material_int_exact_limit,
                                                   std::nullopt, MaterialClockPolicy::Gameplay}));
    REQUIRE(state.upsert_material_parameter(
        compiled_project, DesiredMaterialParameter{owner, occurrence, material, "u_index",
                                                   compiled::material_int_exact_limit, std::nullopt,
                                                   MaterialClockPolicy::Gameplay}));
    CHECK_FALSE(state.upsert_material_parameter(
        compiled_project, DesiredMaterialParameter{owner, occurrence, material, "u_index",
                                                   -compiled::material_int_exact_limit - 1,
                                                   std::nullopt, MaterialClockPolicy::Gameplay}));
    CHECK_FALSE(state.upsert_material_parameter(
        compiled_project, DesiredMaterialParameter{owner, occurrence, material, "u_index",
                                                   compiled::material_int_exact_limit + 1,
                                                   std::nullopt, MaterialClockPolicy::Gameplay}));
}
