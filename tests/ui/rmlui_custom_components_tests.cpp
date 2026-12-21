#include <catch2/catch_test_macros.hpp>

#include <noveltea/core/feature_view.hpp>
#include <noveltea/core/json_access.hpp>

#include <RmlUi/Core/Factory.h>

#include "ui/rmlui/rmlui_custom_components.hpp"
#include "ui/rmlui/runtime_ui_facade_access.hpp"
#include "ui/runtime_ui_lifecycle_fixture.hpp"

#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <string>

using namespace noveltea;
using namespace noveltea::core;
using namespace noveltea::ui::rmlui;

TEST_CASE("RmlUi custom component casts are checked")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    {
        NtActiveTextElement active("nt-active-text");
        NtMapViewElement map("nt-map-view");
        Rml::Element* active_base = &active;
        Rml::Element* map_base = &map;

        CHECK(rmlui_dynamic_cast<NtActiveTextElement*>(active_base) == &active);
        CHECK(rmlui_dynamic_cast<NtActiveTextElement*>(map_base) == nullptr);
        CHECK(rmlui_dynamic_cast<Rml::Element*>(active_base) == active_base);
    }
}

TEST_CASE("RmlUi nt-tr re-realizes the same live element through MessageRealizer")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());

    const compiled::Localization localization{
        .source_locale = "en",
        .default_locale = "en",
        .locales = {{.locale = "en", .parent_locale = std::nullopt, .supported = true},
                    {.locale = "es", .parent_locale = std::nullopt, .supported = true}},
        .catalogs = {
            {.locale = "en",
             .entries = {{.message_id = 7,
                          .value = "Hello <em>{name}</em>",
                          .arguments = {{"name", compiled::MessageArgumentType::String}}}}},
            {.locale = "es",
             .entries = {{.message_id = 7,
                          .value = "Hola <em>{name}</em>",
                          .arguments = {{"name", compiled::MessageArgumentType::String}}}}}}};
    const MessageRealizer realizer(localization);
    NtTrElement element("nt-tr");
    element.SetAttribute("message", "7");
    element.SetAttribute("arg-name", "Ada");

    REQUIRE(element.realize(realizer, "en"));
    CHECK(element.GetInnerRML() == "Hello <em>Ada</em>");

    element.SetAttribute("arg-name", "Lucia");
    REQUIRE(element.realize(realizer, "es"));
    CHECK(element.GetInnerRML() == "Hola <em>Lucia</em>");
    CHECK(element.GetAttribute<Rml::String>("message", "") == "7");
}

TEST_CASE("RmlUi nt-tr resolves reserved system Message keys through built-in translations")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());

    const compiled::Localization localization{
        .source_locale = "en",
        .default_locale = "pt-BR",
        .locales = {{.locale = "en", .parent_locale = std::nullopt, .supported = true},
                    {.locale = "pt-BR", .parent_locale = std::nullopt, .supported = true}},
        .catalogs = {{.locale = "en", .entries = {}}, {.locale = "pt-BR", .entries = {}}}};
    const MessageRealizer realizer(localization);
    NtTrElement element("nt-tr");
    element.SetAttribute("key", "noveltea.shell.settings");

    REQUIRE(element.realize(realizer, "pt-BR"));
    CHECK(element.GetInnerRML() == "Configurações");
}

TEST_CASE("RuntimeUI re-realizes mounted nt-tr elements when the locale binding changes")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());

    const compiled::Localization localization{
        .source_locale = "en",
        .default_locale = "en",
        .locales = {{.locale = "en", .parent_locale = std::nullopt, .supported = true},
                    {.locale = "es", .parent_locale = std::nullopt, .supported = true}},
        .catalogs = {{.locale = "en",
                      .entries = {{.message_id = 7, .value = "<span id='english'>Hello</span>"}}},
                     {.locale = "es",
                      .entries = {{.message_id = 7, .value = "<span id='spanish'>Hola</span>"}}}}};
    auto& runtime_ui = fixture.runtime_ui();
    runtime_ui.bind_message_localization(localization, "en");
    REQUIRE(ui::rmlui::RuntimeUiFacadeAccess::load_document_from_memory(
        runtime_ui, "localized",
        "<rml><head></head><body><nt-tr message='7'></nt-tr></body></rml>"));
    runtime_ui.begin_frame({});

    const auto english_listener = ui::rmlui::RuntimeUiFacadeAccess::add_event_listener(
        runtime_ui, "localized", "english", "click", [] {});
    REQUIRE(english_listener != 0);

    runtime_ui.bind_message_localization(localization, "es");
    runtime_ui.begin_frame({});
    const auto spanish_listener = ui::rmlui::RuntimeUiFacadeAccess::add_event_listener(
        runtime_ui, "localized", "spanish", "click", [] {});
    CHECK(spanish_listener != 0);
    CHECK(runtime_ui.has_document("localized"));
}

TEST_CASE("RmlUi typed component snapshots tolerate empty runtime state")
{
    TypedRuntimeUIViewState state;

    const auto active = make_active_text_snapshot(state);
    CHECK(active.body.empty());
    CHECK(active.rich_text.plain_text.empty());
    CHECK_FALSE(active.awaiting_continue);

    const auto map = make_map_view_snapshot(state);
    CHECK_FALSE(map.map);
    CHECK(map_view_rml(map) == "<p class=\"nt-map-view__placeholder\">Map unavailable</p>");
}

TEST_CASE("RmlUi typed Map snapshot preserves strong IDs and typed selection targets")
{
    const auto map_id = MapId::create("house");
    const auto room_id = RoomId::create("start");
    const auto target_room = RoomId::create("hall");
    const auto source_location = MapLocationId::create("start-location");
    const auto target_location = MapLocationId::create("hall-location");
    const auto connection_id = MapConnectionId::create("start-hall");
    const auto exit_id = RoomExitId::create("north-exit");
    const auto icon_id = AssetId::create("map-icon");
    REQUIRE(map_id);
    REQUIRE(room_id);
    REQUIRE(target_room);
    REQUIRE(source_location);
    REQUIRE(target_location);
    REQUIRE(connection_id);
    REQUIRE(exit_id);
    REQUIRE(icon_id);

    TypedRuntimeUIViewState state;
    state.mode = "room";
    state.maps.push_back(
        MapView{.map = map_id.value(),
                .initial_mode = compiled::InitialMapMode::Minimap,
                .current_room = room_id.value(),
                .title = "House",
                .locations = {{.location = source_location.value(),
                               .room = room_id.value(),
                               .regions = {{{{0.0, 0.0}, {0.4, 0.0}, {0.4, 0.4}}}},
                               .label = "Start",
                               .icon = icon_id.value(),
                               .style = "start-room",
                               .label_anchor = compiled::Vector2{0.1, 0.2},
                               .connection_anchor = compiled::Vector2{0.3, 0.4},
                               .current = true},
                              {.location = target_location.value(),
                               .room = target_room.value(),
                               .regions = {{{{0.6, 0.6}, {1.0, 0.6}, {1.0, 1.0}}}},
                               .label = "Hall",
                               .actionable = true,
                               .convenience_exit =
                                   core::compiled::RoomExitRef{room_id.value(), exit_id.value()}}},
                .connections = {
                    {.connection = connection_id.value(),
                     .exits = {{room_id.value(), exit_id.value()}},
                     .source = source_location.value(),
                     .target = target_location.value(),
                     .active_exit = core::compiled::RoomExitRef{room_id.value(), exit_id.value()},
                     .label = "Hall route",
                     .icon = icon_id.value(),
                     .style = "hall-route",
                     .actionable = true}}});

    const auto rml = map_view_rml(make_map_view_snapshot(state));
    CHECK(rml.find("data-map-id=\"house\"") != std::string::npos);
    CHECK(rml.find("data-exit-id=\"north-exit\"") != std::string::npos);
    CHECK(rml.find("data-location-id=\"hall-location\"") != std::string::npos);
    CHECK(rml.find("data-icon-id=\"map-icon\"") != std::string::npos);
    CHECK(rml.find("data-map-style=\"start-room\"") != std::string::npos);
    CHECK(rml.find("data-map-style=\"hall-route\"") != std::string::npos);
    CHECK(rml.find("data-label-anchor-x=\"0.1\"") != std::string::npos);
    CHECK(rml.find("data-label-anchor-y=\"0.2\"") != std::string::npos);
    CHECK(rml.find("data-connection-anchor-x=\"0.3\"") != std::string::npos);
    CHECK(rml.find("data-connection-anchor-y=\"0.4\"") != std::string::npos);
    CHECK(rml.find("Game.ui.navigate_map_connection(&#39;house&#39;, &#39;start-hall&#39;)") !=
          std::string::npos);
    CHECK(rml.find("nt-map-view__room--focused") != std::string::npos);
}

TEST_CASE("RmlUi Map view state is isolated per element occurrence")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());

    const auto map_id = MapId::create("house");
    const auto room_id = RoomId::create("start");
    const auto location_id = MapLocationId::create("start-location");
    REQUIRE(map_id);
    REQUIRE(room_id);
    REQUIRE(location_id);

    TypedMapViewComponentSnapshot snapshot;
    snapshot.map = MapView{.map = map_id.value(),
                           .initial_mode = compiled::InitialMapMode::Minimap,
                           .current_room = room_id.value(),
                           .title = "House",
                           .locations = {{.location = location_id.value(),
                                          .room = room_id.value(),
                                          .regions = {},
                                          .label = "Start",
                                          .current = true}}};
    snapshot.mode = compiled::InitialMapMode::Minimap;
    snapshot.focused_location = location_id.value();

    NtMapViewElement first("nt-map-view");
    NtMapViewElement second("nt-map-view");
    first.set_snapshot(snapshot);
    second.set_snapshot(snapshot);

    first.SetAttribute("open", "false");
    first.SetAttribute("zoom", "2");
    first.SetAttribute("pan-x", "0.25");

    CHECK(first.GetInnerRML().find("nt-map-view__root--closed") != std::string::npos);
    CHECK(first.GetAttribute<Rml::String>("zoom", "") == "2");
    CHECK(first.GetAttribute<Rml::String>("pan-x", "") == "0.25");
    CHECK(second.GetInnerRML().find("nt-map-view__root--closed") == std::string::npos);
    CHECK(second.GetAttribute<Rml::String>("zoom", "") == "1");
    CHECK(second.GetAttribute<Rml::String>("pan-x", "") == "0");

    first.set_snapshot(snapshot);
    second.set_snapshot(snapshot);
    CHECK(first.GetInnerRML().find("nt-map-view__root--closed") != std::string::npos);
    CHECK(first.GetAttribute<Rml::String>("zoom", "") == "2");
    CHECK(second.GetInnerRML().find("nt-map-view__root--closed") == std::string::npos);
    CHECK(second.GetAttribute<Rml::String>("zoom", "") == "1");
}

TEST_CASE("RmlUi provisional Map component preserves current placeholder and generated navigation "
          "contract")
{
    TypedRuntimeUIViewState empty;
    CHECK(map_view_rml(make_map_view_snapshot(empty)) ==
          "<p class=\"nt-map-view__placeholder\">Map unavailable</p>");

    const auto map_id = MapId::create("map");
    const auto room = RoomId::create("room");
    REQUIRE(map_id);
    REQUIRE(room);
    TypedRuntimeUIViewState state;
    state.maps.push_back(MapView{.map = map_id.value(),
                                 .initial_mode = compiled::InitialMapMode::Minimap,
                                 .current_room = room.value(),
                                 .title = "Provisional map"});
    auto snapshot = make_map_view_snapshot(state);
    snapshot.open = false;
    const auto rml = map_view_rml(snapshot);
    CHECK(rml.find("nt-map-view__root--closed") != std::string::npos);
    CHECK(rml.find("Provisional map") == std::string::npos);
}

TEST_CASE("ActiveText typed snapshot remains data-only for direct rendering")
{
    const auto room_id = RoomId::create("start");
    REQUIRE(room_id);

    SECTION("active-text Room descriptions use rich-text parsing")
    {
        TypedRuntimeUIViewState state;
        state.room = RoomView{.room = room_id.value(),
                              .description = "[b]Styled[/b] direct text",
                              .description_markup = TextMarkup::ActiveText};
        state.can_continue = true;

        const auto snapshot = make_active_text_snapshot(state);
        CHECK(snapshot.body == "[b]Styled[/b] direct text");
        CHECK(snapshot.rich_text.plain_text == "Styled direct text");
    }

    SECTION("plain Room descriptions enter the same direct-render path")
    {
        TypedRuntimeUIViewState state;
        state.room = RoomView{.room = room_id.value(),
                              .description = "Plain direct text",
                              .description_markup = TextMarkup::Plain};
        state.can_continue = true;

        const auto snapshot = make_active_text_snapshot(state);
        CHECK(snapshot.body == "Plain direct text");
        CHECK(snapshot.rich_text.plain_text == "Plain direct text");
    }
}

TEST_CASE("RmlUi custom components match engine/contracts/rmlui-data-model.json bi-directionally")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());

    const auto contract_path =
        std::filesystem::path(NOVELTEA_SOURCE_DIR) / "engine/contracts/rmlui-data-model.json";
    std::ifstream input(contract_path);
    REQUIRE(input.is_open());
    std::ostringstream buffer;
    buffer << input.rdbuf();
    std::string error;
    auto contract = core::json_access::parse(buffer.str(), &error);
    INFO("Contract parse error: " << error);
    REQUIRE(contract.has_value());

    RuntimeUiComponentRegistry registry;
    std::set<std::string> live_tags(registry.registered_tags().begin(),
                                    registry.registered_tags().end());
    std::set<std::string> contract_tags;
    for (const auto& component : contract->at("components").array_range())
        contract_tags.insert(component.at("tag").as<std::string>());

    std::string report;
    for (const auto& tag : live_tags) {
        if (!contract_tags.contains(tag))
            report += "missing component in contract: " + tag + "\n";
        CHECK(Rml::Factory::GetElementInstancer(tag) != nullptr);
    }
    for (const auto& tag : contract_tags) {
        if (!live_tags.contains(tag))
            report += "stale component in contract: " + tag + "\n";
        CHECK(Rml::Factory::GetElementInstancer(tag) != nullptr);
    }

    // Ensure no raw RegisterElementInstancer call bypasses register_component.
    std::ifstream source(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                         "engine/src/ui/rmlui/rmlui_custom_components.cpp");
    REQUIRE(source.is_open());
    std::ostringstream source_buffer;
    source_buffer << source.rdbuf();
    const auto source_text = source_buffer.str();
    const std::regex raw_instancer(R"(RegisterElementInstancer\()");
    std::ptrdiff_t raw_count = 0;
    for (std::sregex_iterator it(source_text.begin(), source_text.end(), raw_instancer), end;
         it != end; ++it)
        ++raw_count;
    CHECK(raw_count == 1);

    INFO(report);
    CHECK(report.empty());
}
