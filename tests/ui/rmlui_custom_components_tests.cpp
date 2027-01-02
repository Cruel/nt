#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <noveltea/core/feature_view.hpp>
#include <noveltea/core/json_access.hpp>

#include <RmlUi/Core/Factory.h>

#include "ui/rmlui/rmlui_custom_components.hpp"
#include "noveltea/core/camera_feed_mapping.hpp"
#include "ui/rmlui/runtime_ui_facade_access.hpp"
#include "ui/runtime_ui_lifecycle_fixture.hpp"

#include <filesystem>
#include <fstream>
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

    INFO(report);
    CHECK(report.empty());
}

TEST_CASE("Camera feed mapping is invertible across fits, crops, flips and border coordinates")
{
    using noveltea::Vec2;
    using noveltea::core::CameraFeedFit;
    using noveltea::core::CameraFeedView;
    using noveltea::core::compute_camera_feed_mapping;

    constexpr float kTol = 1e-4f;
    // 100x50 image in 100x100 box -> Contain letterboxes vertically to y in [25, 75].
    const auto contain = compute_camera_feed_mapping(
        {100.0f, 100.0f}, {100.0f, 50.0f}, {{0.0f, 0.0f, 1.0f, 1.0f}, CameraFeedFit::Contain});
    REQUIRE(contain.valid);
    CHECK(contain.content_rect.x == Catch::Approx(0.0f).margin(kTol));
    CHECK(contain.content_rect.y == Catch::Approx(25.0f).margin(kTol));
    CHECK(contain.content_rect.width == Catch::Approx(100.0f).margin(kTol));
    CHECK(contain.content_rect.height == Catch::Approx(50.0f).margin(kTol));
    CHECK_FALSE(contain.element_to_source_uv({50.0f, 24.9f}).has_value());
    const auto top_edge = contain.element_to_source_uv({0.0f, 25.0f});
    REQUIRE(top_edge.has_value());
    CHECK(top_edge->x == Catch::Approx(0.0f).margin(kTol));
    CHECK(top_edge->y == Catch::Approx(0.0f).margin(kTol));
    const auto bottom_edge = contain.element_to_source_uv({100.0f, 75.0f});
    REQUIRE(bottom_edge.has_value());
    CHECK(bottom_edge->x == Catch::Approx(1.0f).margin(kTol));
    CHECK(bottom_edge->y == Catch::Approx(1.0f).margin(kTol));

    // Cropped + flipped Cover round-trips identically both inside and with allow_outside capture.
    const CameraFeedView flipped_crop{
        .crop = {0.1f, 0.2f, 0.6f, 0.4f},
        .fit = CameraFeedFit::Cover,
        .flip_x = true,
        .flip_y = true,
    };
    const auto cover = compute_camera_feed_mapping({120.0f, 80.0f}, {200.0f, 100.0f}, flipped_crop);
    REQUIRE(cover.valid);
    for (const Vec2 pt : {Vec2{0.0f, 0.0f}, Vec2{33.5f, 51.25f}, Vec2{120.0f, 80.0f}}) {
        const auto uv = cover.element_to_source_uv(pt);
        REQUIRE(uv.has_value());
        const auto back = cover.source_uv_to_element(*uv);
        REQUIRE(back.has_value());
        CHECK(back->x == Catch::Approx(pt.x).margin(kTol));
        CHECK(back->y == Catch::Approx(pt.y).margin(kTol));
    }
    const auto outside_uv = cover.element_to_source_uv({-15.0f, 95.0f}, true);
    REQUIRE(outside_uv.has_value());
    CHECK_FALSE(cover.element_to_source_uv({-15.0f, 95.0f}, false).has_value());
    const auto outside_back = cover.source_uv_to_element(*outside_uv, true);
    REQUIRE(outside_back.has_value());
    CHECK(outside_back->x == Catch::Approx(-15.0f).margin(kTol));
    CHECK(outside_back->y == Catch::Approx(95.0f).margin(kTol));

    // Invalid crop fails closed.
    CHECK_FALSE(compute_camera_feed_mapping({100.0f, 100.0f}, {100.0f, 100.0f},
                                            {{0.7f, 0.0f, 0.5f, 1.0f}, CameraFeedFit::Stretch})
                    .valid);
}

TEST_CASE("nt-camera-feed enforces admission, declared ports, copies and disconnected placeholder")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());

    const std::vector<core::LayoutFeedPortDefinition> ports{{"evidence_cam"}};
    NtCameraFeedElement first("nt-camera-feed");
    NtCameraFeedElement second("nt-camera-feed");
    first.SetAttribute("port", "evidence_cam");
    second.SetAttribute("port", "evidence_cam");
    second.SetAttribute("fit", "cover");
    second.SetAttribute("flip-x", "true");

    // Ineligible context stays disconnected even if given a token.
    first.set_admission(false, &ports);
    first.set_port_binding("evidence_cam", CameraFeedBinding{StageImageToken{42}, {128, 64}});
    CHECK_FALSE(first.connected());
    CHECK(first.GetAttribute<Rml::String>("data-feed-state", "") == "unavailable");
    CHECK(first.GetInnerRML().find("nt-camera-feed__placeholder") != std::string::npos);

    // Admitted context connects both copies to the same shared token with independent views.
    first.set_admission(true, &ports);
    second.set_admission(true, &ports);
    const CameraFeedBinding shared{StageImageToken{42}, {128, 64}};
    first.set_port_binding("evidence_cam", shared);
    second.set_port_binding("evidence_cam", shared);
    CHECK(first.connected());
    CHECK(second.connected());
    CHECK(first.view().fit == core::CameraFeedFit::Contain);
    CHECK(second.view().fit == core::CameraFeedFit::Cover);
    CHECK(second.view().flip_x);
    CHECK(first.GetAttribute<Rml::String>("data-feed-state", "") == "connected");
    CHECK(first.GetInnerRML().empty());

    // Dynamic switch to an undeclared port fails closed to unavailable placeholder.
    second.SetAttribute("port", "rogue_cam");
    CHECK_FALSE(second.connected());
    CHECK(second.GetAttribute<Rml::String>("data-feed-state", "") == "unavailable");
    CHECK(first.connected());

    // Invalid crop fails closed.
    first.SetAttribute("crop-x", "0.8");
    first.SetAttribute("crop-width", "0.5");
    CHECK_FALSE(first.view_valid());
    CHECK_FALSE(first.connected());
    CHECK(first.GetAttribute<Rml::String>("data-feed-state", "") == "unavailable");
}
