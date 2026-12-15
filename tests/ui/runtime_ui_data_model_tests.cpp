#include "ui/text_icon_fixture.hpp"
#include "noveltea/presentation/runtime_layout_manager.hpp"
#include "noveltea/core/player_bootstrap.hpp"
#include "ui/rmlui/runtime_ui_playback_driver.hpp"
#include "ui/rmlui/runtime_ui_action_gateway.hpp"
#include "ui/rmlui/runtime_ui_data_model.hpp"
#include "ui/rmlui/runtime_license_catalog.hpp"
#include "ui/runtime_ui_lifecycle_fixture.hpp"

#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Core.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/RenderInterface.h>
#include <RmlUi/Core/Types.h>
#include <catch2/catch_test_macros.hpp>

#define MINIZ_NO_ZLIB_APIS
#if __has_include(<miniz/miniz.h>)
#include <miniz/miniz.h>
#else
#include <miniz.h>
#endif

#include <algorithm>
#include <bit>
#include <map>
#include <span>
#include <string_view>
#include <utility>

namespace {

constexpr const char* kDataModelDocument = R"RML(
<rml>
  <head></head>
  <body>
    <span id="outside">{{ 10 }}</span>
    <section data-model="noveltea">
      <span id="inside">{{ 10 }}</span>
      <span id="project-title">{{ project.title }}</span>
      <span id="gameplay-mode">{{ gameplay.mode }}</span>
      <span id="shell-status">{{ shell.status }}</span>
      <div id="gameplay-probe" data-if="gameplay.available"
           data-class-available="gameplay.available"
           data-attr-data-mode="gameplay.mode"></div>
      <span class="choice" data-for="choice : gameplay.scene.choices">{{ choice.label }}</span>
      <button id="assign" data-event-click="project.title = 'Mutated'">Assign</button>
    </section>
  </body>
</rml>
)RML";

noveltea::core::MountedLayoutPolicy policy(noveltea::core::PresentationPlane plane,
                                           noveltea::core::LayoutClockDomain clock,
                                           noveltea::core::LayoutInputMode input)
{
    return {.plane = plane,
            .clock = clock,
            .input = input,
            .gameplay_pause = noveltea::core::GameplayPausePolicy::Continue,
            .visibility = noveltea::core::LayoutVisibility::Visible,
            .escape_dismissal = noveltea::core::EscapeDismissalPolicy::Ignore};
}

} // namespace

TEST_CASE("Licenses model renders literal notice text and selects entries through shared callbacks")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    // Read notices from a real ZIP-backed project namespace, as with a loaded .ntpkg,
    // through the production AssetManager, DataModel and RmlUi rendering boundary.
    mz_zip_archive archive{};
    REQUIRE(mz_zip_writer_init_heap(&archive, 0, 0));
    const auto add_project = [&](std::string_view path, std::string_view value) {
        REQUIRE(mz_zip_writer_add_mem(&archive, std::string(path).c_str(), value.data(),
                                      value.size(), MZ_DEFAULT_COMPRESSION));
    };
    const auto digest = [](std::string_view value) {
        return noveltea::core::sha256_hex(std::as_bytes(std::span(value.data(), value.size())));
    };
    constexpr std::string_view alpha = "Alpha <b>not markup</b> & characters\nSecond line";
    constexpr std::string_view beta = "Beta license body";
    add_project("licenses/alpha.txt", alpha);
    add_project("licenses/beta.txt", beta);
    add_project("licenses/index.json",
                "{\"schema\":\"noveltea.project-notices\",\"notices\":["
                "{\"path\":\"licenses/alpha.txt\",\"source\":\"alpha.txt\","
                "\"displayName\":\"Alpha\",\"contentHash\":\"sha256:" +
                    digest(alpha) +
                    "\"},{\"path\":\"licenses/beta.txt\",\"source\":\"beta.txt\","
                    "\"displayName\":\"Beta\",\"contentHash\":\"sha256:" +
                    digest(beta) + "\"}]}");
    void* archive_data = nullptr;
    size_t archive_size = 0;
    REQUIRE(mz_zip_writer_finalize_heap_archive(&archive, &archive_data, &archive_size));
    REQUIRE(archive_data != nullptr);
    const auto* archive_start = static_cast<const std::uint8_t*>(archive_data);
    noveltea::assets::AssetBytes archive_bytes(archive_start, archive_start + archive_size);
    mz_free(archive_data);
    REQUIRE(mz_zip_writer_end(&archive));
    (void)fixture.assets().replace_namespace(
        "project", {std::make_shared<noveltea::assets::ZipAssetSource>(std::move(archive_bytes))});
    const auto catalog = noveltea::ui::rmlui::RuntimeLicenseCatalog::load(fixture.assets());
    REQUIRE_FALSE(catalog.invalid_inventory);
    REQUIRE(catalog.notices.size() == 2);
    auto& ui = fixture.runtime_ui();
    noveltea::core::RuntimeShellViewState shell;
    shell.screen = noveltea::core::RuntimeShellScreen::Licenses;
    REQUIRE(fixture.initialize());
    ui.apply_runtime_shell_view(shell);
    constexpr const char* document = R"RML(
    <rml><head></head><body data-model="noveltea">
      <p id="notice-title">{{ shell.licenses.selected_title }}</p>
      <p id="notice-text">{{ shell.licenses.selected_text }}</p>
      <p id="missing-engine">{{ shell.licenses.engine_missing }}</p>
      <button data-for="entry : shell.licenses.project" data-event-click="shell_select_license(entry.index)">{{ entry.label }}</button>
    </body></rml>)RML";
    REQUIRE(ui.load_document_from_memory_for_layout(
        "licenses-test", document, "preview://licenses.rml", true,
        policy(noveltea::core::PresentationPlane::MenuOverlay,
               noveltea::core::LayoutClockDomain::UnscaledPresentation,
               noveltea::core::LayoutInputMode::Modal),
        3, noveltea::core::MountedLayoutOwner::Shell));
    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* view = driver->document("licenses-test");
    REQUIRE(view);
    view->GetContext()->Update();
    CHECK(driver->element("licenses-test", "notice-title")->GetInnerRML() == "Alpha");
    const auto markup = driver->element("licenses-test", "notice-text")->GetInnerRML();
    CHECK(markup.find("&lt;b&gt;not markup&lt;/b&gt;") != std::string::npos);
    Rml::ElementList children;
    view->GetElementsByTagName(children, "b");
    CHECK(children.empty());

    Rml::ElementList buttons;
    view->GetElementsByTagName(buttons, "button");
    auto found_beta = std::find_if(buttons.begin(), buttons.end(), [](const Rml::Element* button) {
        return button && button->GetInnerRML() == "Beta";
    });
    REQUIRE(found_beta != buttons.end());
    REQUIRE((*found_beta)->DispatchEvent("click", Rml::Dictionary{}));
    view->GetContext()->Update();
    CHECK(driver->element("licenses-test", "notice-title")->GetInnerRML() == "Beta");
    CHECK(driver->element("licenses-test", "notice-text")->GetInnerRML() == beta);

    REQUIRE(ui.load_builtin_for_layout(
        noveltea::presentation::RuntimeLayoutBuiltinDocument::Licenses, true,
        policy(noveltea::core::PresentationPlane::MenuOverlay,
               noveltea::core::LayoutClockDomain::UnscaledPresentation,
               noveltea::core::LayoutInputMode::Modal),
        4, noveltea::core::MountedLayoutOwner::Shell));
    auto* builtin = driver->document("runtime_licenses");
    REQUIRE(builtin);
    builtin->GetContext()->Update();
    auto* builtin_text = builtin->GetElementById("nt-license-text");
    REQUIRE(builtin_text);
    CHECK(builtin_text->GetInnerRML() == beta);
    CHECK(builtin->GetElementById("nt-license-list") != nullptr);
    CHECK(builtin->GetElementById("nt-license-text-scroll") != nullptr);
}

TEST_CASE("noveltea data model is opt-in, read-only, current, and context-local")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    auto& ui = fixture.runtime_ui();

    const auto scene = noveltea::core::SceneId::create("scene");
    const auto step = noveltea::core::SceneStepId::create("step");
    const auto choice = noveltea::core::SceneChoiceOptionId::create("choice");
    REQUIRE(scene);
    REQUIRE(step);
    REQUIRE(choice);

    noveltea::RuntimeUiGameplayValues values;
    values.revision = 1;
    values.view.mode = "scene";
    values.view.scene = noveltea::core::SceneView{
        .scene = scene.value(),
        .choice = noveltea::core::SceneChoiceState{
            .scene = scene.value(),
            .step = step.value(),
            .options = {{.option = choice.value(), .label = "Choice", .enabled = true}}}};
    auto prepared = ui.prepare_gameplay_ui_values(values);
    REQUIRE(prepared);
    ui.commit_gameplay_ui_values(std::move(*prepared.value_if()));
    ui.bind_title_document("Project", "Subtitle", "Start");
    noveltea::core::RuntimeShellViewState shell;
    shell.status = "Ready";
    ui.apply_runtime_shell_view(shell);
    REQUIRE(fixture.initialize());

    REQUIRE(ui.load_document_from_memory_for_layout(
        "model-game", kDataModelDocument, "preview://model-game.rml", true,
        policy(noveltea::core::PresentationPlane::GameUi,
               noveltea::core::LayoutClockDomain::Gameplay,
               noveltea::core::LayoutInputMode::Normal),
        1, noveltea::core::MountedLayoutOwner::Gameplay));
    REQUIRE(ui.load_document_from_memory_for_layout(
        "model-menu", kDataModelDocument, "preview://model-menu.rml", true,
        policy(noveltea::core::PresentationPlane::MenuOverlay,
               noveltea::core::LayoutClockDomain::UnscaledPresentation,
               noveltea::core::LayoutInputMode::BlockGameplay),
        2, noveltea::core::MountedLayoutOwner::Gameplay));

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* game_document = driver->document("model-game");
    auto* menu_document = driver->document("model-menu");
    REQUIRE(game_document);
    REQUIRE(menu_document);
    REQUIRE(game_document->GetContext());
    REQUIRE(menu_document->GetContext());
    CHECK(game_document->GetContext() != menu_document->GetContext());
    game_document->GetContext()->Update();
    menu_document->GetContext()->Update();

    for (const char* document_id : {"model-game", "model-menu"}) {
        CHECK(driver->element(document_id, "outside")->GetInnerRML().find("{{ 10 }}") !=
              std::string::npos);
        CHECK(driver->element(document_id, "inside")->GetInnerRML() == "10");
        CHECK(driver->element(document_id, "project-title")->GetInnerRML() == "Project");
        CHECK(driver->element(document_id, "gameplay-mode")->GetInnerRML() == "scene");
        CHECK(driver->element(document_id, "shell-status")->GetInnerRML() == "Ready");
        CHECK(driver->element(document_id, "gameplay-probe")->IsClassSet("available"));

        Rml::ElementList choices;
        driver->document(document_id)->GetElementsByClassName(choices, "choice");
        CHECK(std::count_if(choices.begin(), choices.end(), [](const Rml::Element* element) {
                  return element && element->GetInnerRML() == "Choice";
              }) == 1);
    }

    auto* assign = driver->element("model-game", "assign");
    REQUIRE(assign);
    REQUIRE(assign->DispatchEvent("click", Rml::Dictionary{}));
    game_document->GetContext()->Update();
    CHECK(driver->element("model-game", "project-title")->GetInnerRML() == "Project");

    ui.bind_title_document("Updated", "Subtitle", "Start");
    game_document->GetContext()->Update();
    menu_document->GetContext()->Update();
    CHECK(driver->element("model-game", "project-title")->GetInnerRML() == "Updated");
    CHECK(driver->element("model-menu", "project-title")->GetInnerRML() == "Updated");

    ui.clear_gameplay_ui_values();
    game_document->GetContext()->Update();
    menu_document->GetContext()->Update();
    CHECK_FALSE(driver->element("model-game", "gameplay-probe")->IsVisible());
    CHECK_FALSE(driver->element("model-menu", "gameplay-probe")->IsVisible());
}

TEST_CASE("Data model projects seen state on Dialogue and Scene choices and refreshes on profile "
          "updates")
{
    constexpr const char* kChoiceSeenDocument = R"RML(
<rml>
  <head></head>
  <body data-model="noveltea">
    <div id="dialogue-choices">
      <button class="dchoice" data-for="choice : gameplay.dialogue.choices"
              data-class-seen="choice.seen">{{ choice.label }}</button>
    </div>
    <div id="scene-choices">
      <button class="schoice" data-for="choice : gameplay.scene.choices"
              data-class-seen="choice.seen">{{ choice.label }}</button>
    </div>
  </body>
</rml>
)RML";

    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    auto& ui = fixture.runtime_ui();
    const auto dialogue_id = noveltea::core::DialogueId::create("opening").value();
    const auto edge_seen = noveltea::core::DialogueEdgeId::create("yes").value();
    const auto edge_untracked = noveltea::core::DialogueEdgeId::create("skip").value();
    const auto scene_id = noveltea::core::SceneId::create("intro").value();
    const auto step_id = noveltea::core::SceneStepId::create("pick").value();
    const auto option_keyed = noveltea::core::SceneChoiceOptionId::create("opt-a").value();

    noveltea::RuntimeUiGameplayValues values;
    values.revision = 1;
    values.view.mode = "dialogue";
    values.view.dialogue = noveltea::core::DialogueView{
        .frame = std::bit_cast<noveltea::core::FlowFrameId>(std::uint64_t{1}),
        .dialogue = dialogue_id,
        .choice =
            noveltea::core::DialogueChoiceState{
                .dialogue = dialogue_id,
                .block = noveltea::core::DialogueBlockId::create("choose").value(),
                .options = {{.edge = edge_seen, .label = "Yes", .enabled = true},
                            {.edge = edge_untracked, .label = "Skip", .enabled = true}}},
        .choice_seen_identities = {noveltea::core::SeenDialogueChoice{dialogue_id, edge_seen},
                                   std::nullopt}};
    values.view.scene = noveltea::core::SceneView{
        .scene = scene_id,
        .choice =
            noveltea::core::SceneChoiceState{
                .scene = scene_id,
                .step = step_id,
                .options = {{.option = option_keyed, .label = "Option A", .enabled = true}}},
        .choice_seen_identities = {noveltea::core::SeenExplicitKey{scene_id, "shared-opt"}}};
    auto prepared = ui.prepare_gameplay_ui_values(values);
    REQUIRE(prepared);
    ui.commit_gameplay_ui_values(std::move(*prepared.value_if()));
    REQUIRE(fixture.initialize());
    REQUIRE(ui.load_document_from_memory_for_layout(
        "choice-seen", kChoiceSeenDocument, "preview://choice-seen.rml", true,
        policy(noveltea::core::PresentationPlane::GameUi,
               noveltea::core::LayoutClockDomain::Gameplay,
               noveltea::core::LayoutInputMode::Normal),
        1, noveltea::core::MountedLayoutOwner::Gameplay));

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* doc = driver->document("choice-seen");
    REQUIRE(doc);
    doc->GetContext()->Update();

    auto check_seen = [&](const char* cls, std::vector<bool> expected) {
        Rml::ElementList raw;
        doc->GetElementsByClassName(raw, cls);
        Rml::ElementList elements;
        for (Rml::Element* element : raw)
            if (element && !element->HasAttribute("data-for"))
                elements.push_back(element);
        REQUIRE(elements.size() == expected.size());
        for (std::size_t i = 0; i < expected.size(); ++i)
            CHECK(elements[i]->IsClassSet("seen") == expected[i]);
    };
    check_seen("dchoice", {false, false});
    check_seen("schoice", {false});

    noveltea::RuntimeUiProfileValues profile;
    profile.seen_content.insert(noveltea::core::SeenDialogueChoice{dialogue_id, edge_seen});
    profile.seen_content.insert(noveltea::core::SeenExplicitKey{scene_id, "shared-opt"});
    ui.apply_profile_values(profile);
    doc->GetContext()->Update();
    check_seen("dchoice", {true, false});
    check_seen("schoice", {true});

    ui.apply_profile_values(std::nullopt);
    doc->GetContext()->Update();
    check_seen("dchoice", {false, false});
    check_seen("schoice", {false});
}

TEST_CASE("History icons use the active text locale and sanitized RmlUi image properties")
{
    using namespace noveltea;
    const auto project = test::text_icon_project();
    test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    ui.bind_message_localization(project.localization(), "en", &project);
    const auto dialogue = core::DialogueId::create("intro").value();
    const std::string body = "[obj=key][font=body][size=42][fx=wave][color=#123456]"
                             "[icon=flag scale=1.5 tint=current align=bottom][/color][/fx][/size]"
                             "[/font][/obj][wait]<unsafe>[icon=absent]";
    RuntimeUiGameplayValues values{.revision = 1};
    values.view.text_log.entries = {{.kind = core::TextLogEntryKind::Line,
                                     .origin = core::SystemTextLogOrigin{},
                                     .text = body,
                                     .markup = core::TextMarkup::ActiveText}};
    const std::string missing = "[icon=absent][icon=absent]";
    values.view.text_log.entries.push_back({.kind = core::TextLogEntryKind::Line,
                                            .origin = core::SystemTextLogOrigin{},
                                            .text = missing,
                                            .markup = core::TextMarkup::ActiveText});
    const core::DialogueWindowEntry prior{.sequence = 1,
                                          .record_id = dialogue,
                                          .item_id = "first",
                                          .markup = core::TextMarkup::ActiveText,
                                          .raw_text = body};
    values.view.dialogue =
        core::DialogueView{.frame = std::bit_cast<core::FlowFrameId>(std::uint64_t{1}),
                           .dialogue = dialogue,
                           .window_entries = {{prior, body, false}}};
    auto absent = prior;
    absent.sequence = 2;
    absent.item_id = "second";
    absent.raw_text = missing;
    values.view.dialogue->window_entries.push_back({absent, missing, false});
    REQUIRE(ui.apply_gameplay_ui_values(values));
    constexpr auto document = R"RML(<rml><head></head><body data-model="noveltea">
        <div data-rml="gameplay.text_log.entries[0].body_rml"></div>
        <div data-rml="gameplay.dialogue.window_entries[0].body_rml"></div>
        <div id="missing-log" data-rml="gameplay.text_log.entries[1].body_rml"></div>
        <div id="missing-window" data-rml="gameplay.dialogue.window_entries[1].body_rml"></div>
        </body></rml>)RML";
    REQUIRE(ui.load_document_from_memory_for_layout(
        "icon-history", document, "preview://history.rml", true,
        policy(core::PresentationPlane::GameUi, core::LayoutClockDomain::Gameplay,
               core::LayoutInputMode::Normal),
        1, core::MountedLayoutOwner::Gameplay));
    auto* driver = ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* doc = driver->document("icon-history");
    REQUIRE(doc);
    for (const auto* locale : {"en", "fr"}) {
        ui.bind_message_localization(project.localization(), locale, &project);
        doc->GetContext()->Update();
        Rml::ElementList images;
        doc->GetElementsByTagName(images, "img");
        REQUIRE(images.size() == 2);
        for (auto* image : images) {
            CHECK(image->GetAttribute<Rml::String>("data-nt-history-source", "") ==
                  (std::string_view(locale) == "fr" ? "project:/assets/flag-fr.png"
                                                    : "project:/assets/flag.png"));
            const auto style = image->GetAttribute<Rml::String>("style", "");
            CHECK(style.find("height: 1.5em") != std::string::npos);
            CHECK(style.find(std::string_view(locale) == "fr" ? "width: 0.75em" : "width: 3em") !=
                  std::string::npos);
            CHECK(style.find("vertical-align: text-bottom") != std::string::npos);
            CHECK(style.find("image-color: #123456ff") != std::string::npos);
            CHECK(image->GetLocalProperty("image-color"));
            CHECK(image->GetLocalProperty("vertical-align"));
            CHECK(image->GetLocalProperty("height"));
            CHECK(image->GetLocalProperty("width"));
        }
        Rml::ElementList unsafe;
        doc->GetElementsByTagName(unsafe, "unsafe");
        CHECK(unsafe.empty());
        for (const auto* id : {"missing-log", "missing-window"}) {
            auto* element = doc->GetElementById(id);
            REQUIRE(element);
            CHECK(element->GetInnerRML().empty());
        }
    }
}

TEST_CASE("TextLog texture residency is limited to the open log and its current entries")
{
    using namespace noveltea;
    const auto project = test::text_icon_project();
    test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    ui.bind_message_localization(project.localization(), "en", &project);
    const auto image = test::publish_icon(fixture.assets());
    RuntimeUiGameplayValues values{.revision = 1};
    constexpr auto markup = R"RML(<rml><head></head><body data-model="noveltea">
        <div id="history" style="height: 80px; width: 240px; overflow: auto;">
            <div data-for="entry : gameplay.text_log.entries" style="height: 100px;" data-rml="entry.body_rml"></div>
        </div>
    </body></rml>)RML";
    REQUIRE(ui.load_document_from_memory_for_layout(
        "log-icons", markup, "preview://log.rml", true,
        policy(core::PresentationPlane::MenuOverlay, core::LayoutClockDomain::UnscaledPresentation,
               core::LayoutInputMode::Modal),
        3, core::MountedLayoutOwner::Shell));
    ui.set_system_layout_documents(
        {{.role = core::compiled::SystemLayoutRole::TextLog, .document_id = "log-icons"}});
    values.view.text_log.entries = {{.kind = core::TextLogEntryKind::Line,
                                     .origin = core::SystemTextLogOrigin{},
                                     .text = "[icon=flag][icon=flag]",
                                     .markup = core::TextMarkup::ActiveText}};
    for (int i = 0; i < 20; ++i)
        values.view.text_log.entries.push_back({.kind = core::TextLogEntryKind::Line,
                                                .origin = core::SystemTextLogOrigin{},
                                                .text = "offscreen"});
    REQUIRE(ui.apply_gameplay_ui_values(values));
    CHECK(image->pins == 1);
    core::RuntimeShellViewState shell;
    shell.screen = core::RuntimeShellScreen::TextLog;
    ui.apply_runtime_shell_view(shell);
    ui.begin_frame({});
    CHECK(image->pins == 2);
    auto* driver = ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* history = driver->element("log-icons", "history");
    REQUIRE(history);
    const auto check_sources = [&](bool visible) {
        Rml::ElementList images;
        history->GetElementsByTagName(images, "img");
        REQUIRE(images.size() == 2);
        for (auto* image : images)
            CHECK(image->GetAttribute<Rml::String>("src", "") ==
                  (visible ? "project:/assets/flag.png" : ""));
    };
    check_sources(true);
    history->SetScrollTop(300);
    ui.begin_frame({});
    CHECK(image->pins == 1);
    check_sources(false);
    history->SetScrollTop(0);
    ui.begin_frame({});
    CHECK(image->pins == 2);
    check_sources(true);
    ui.clear_runtime_shell_view();
    CHECK(image->pins == 1);
    ui.apply_runtime_shell_view(shell);
    ui.begin_frame({});
    CHECK(image->pins == 2);
    ui.bind_message_localization(project.localization(), "fr", &project);
    CHECK(image->pins == 1);
    ui.bind_message_localization(project.localization(), "en", &project);
    ui.begin_frame({});
    CHECK(image->pins == 2);
    values.view.text_log.entries.clear();
    ++values.revision;
    REQUIRE(ui.apply_gameplay_ui_values(values));
    CHECK(image->pins == 1);
}

TEST_CASE("History icon current tint follows the inherited RmlUi text color")
{
    using namespace noveltea;
    const auto project = test::text_icon_project();
    test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    ui.bind_message_localization(project.localization(), "en", &project);
    RuntimeUiGameplayValues values{.revision = 1};
    const core::DialogueWindowEntry prior{.sequence = 1,
                                          .record_id = core::DialogueId::create("intro").value(),
                                          .item_id = "first",
                                          .markup = core::TextMarkup::ActiveText,
                                          .raw_text = "[icon=flag tint=current]"};
    values.view.dialogue =
        core::DialogueView{.frame = std::bit_cast<core::FlowFrameId>(std::uint64_t{1}),
                           .dialogue = prior.record_id,
                           .window_entries = {{prior, prior.raw_text, false}}};
    REQUIRE(ui.apply_gameplay_ui_values(values));
    constexpr auto document = R"RML(<rml><head></head><body data-model="noveltea">
        <div id="history" style="color: #abcdee;" data-rml="gameplay.dialogue.window_entries[0].body_rml"></div>
        </body></rml>)RML";
    REQUIRE(ui.load_document_from_memory_for_layout(
        "inherited-icon-color", document, "preview://history.rml", true,
        policy(core::PresentationPlane::GameUi, core::LayoutClockDomain::Gameplay,
               core::LayoutInputMode::Normal),
        1, core::MountedLayoutOwner::Gameplay));
    ui.begin_frame({});
    auto* driver = ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* history = driver->element("inherited-icon-color", "history");
    REQUIRE(history);
    Rml::ElementList images;
    history->GetElementsByTagName(images, "img");
    REQUIRE(images.size() == 1);
    const auto* color = images.front()->GetLocalProperty("image-color");
    REQUIRE(color);
    CHECK((color->Get<Rml::Colourb>() == Rml::Colourb{0xab, 0xcd, 0xee, 255}));
    history->SetProperty("color", "#126543");
    ui.begin_frame({});
    color = images.front()->GetLocalProperty("image-color");
    REQUIRE(color);
    CHECK((color->Get<Rml::Colourb>() == Rml::Colourb{0x12, 0x65, 0x43, 255}));
}

TEST_CASE("RmlUi releases real file texture handles when history icons leave the viewport")
{
    using namespace noveltea;
    struct CountingRenderer final : Rml::RenderInterface {
        std::map<Rml::TextureHandle, std::string> live;
        Rml::TextureHandle next = 0;
        Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex>,
                                                    Rml::Span<const int>) override
        {
            return ++next;
        }
        void RenderGeometry(Rml::CompiledGeometryHandle, Rml::Vector2f, Rml::TextureHandle) override
        {
        }
        void ReleaseGeometry(Rml::CompiledGeometryHandle) override {}
        Rml::TextureHandle LoadTexture(Rml::Vector2i& dimensions,
                                       const Rml::String& source) override
        {
            dimensions = {32, 16};
            live.emplace(++next, source);
            return next;
        }
        Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte>, Rml::Vector2i) override
        {
            return ++next;
        }
        void ReleaseTexture(Rml::TextureHandle handle) override { live.erase(handle); }
        void EnableScissorRegion(bool) override {}
        void SetScissorRegion(Rml::Rectanglei) override {}
        bool holds(std::string_view source) const
        {
            return std::any_of(live.begin(), live.end(),
                               [&](const auto& item) { return item.second == source; });
        }
    } renderer;
    const auto project = test::text_icon_project();
    test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto* context = Rml::CreateContext("history-file-textures", {320, 200}, &renderer);
    REQUIRE(context);
    struct ContextCleanup {
        ~ContextCleanup() { Rml::RemoveContext("history-file-textures"); }
    } cleanup;
    core::Diagnostics diagnostics;
    ui::rmlui::RuntimeUiActionGateway gateway(diagnostics);
    ui::rmlui::RuntimeUiDataModel model(gateway);
    REQUIRE(model.attach_context(*context));
    RuntimeUiGameplayValues values{.revision = 1};
    for (const auto* body : {"[icon=flag]", "empty", "empty", "[icon=flag-fr]"})
        values.view.text_log.entries.push_back({.kind = core::TextLogEntryKind::Line,
                                                .origin = core::SystemTextLogOrigin{},
                                                .text = body,
                                                .markup = core::TextMarkup::ActiveText});
    REQUIRE(gateway.apply(values));
    model.refresh_gameplay({}, &project, "en");
    core::RuntimeShellViewState shell;
    shell.screen = core::RuntimeShellScreen::TextLog;
    model.set_shell(shell, {});
    auto* doc = context->LoadDocumentFromMemory(R"RML(<rml><head><style>
        body { font-family: Liberation Sans; font-size: 16px; }
        #history { display: block; height: 80px; width: 240px; overflow: auto; }
        .history-entry { display: block; height: 100px; }
        .history-body { display: block; }
        </style></head><body data-model="noveltea">
        <div id="history">
            <div data-for="entry : gameplay.text_log.entries" class="history-entry">
                <div class="history-body" data-rml="entry.body_rml"></div>
            </div>
        </div></body></rml>)RML",
                                                "preview://history.rml");
    REQUIRE(doc);
    doc->Show();
    const auto frame = [&] {
        context->Update();
        model.update_history_icons(doc);
        context->Render();
        Rml::ElementList images;
        doc->GetElementsByTagName(images, "img");
        for (auto* image : images) {
            const auto offset = image->GetAbsoluteOffset(Rml::BoxArea::Border);
            const auto size = image->GetBox().GetSize(Rml::BoxArea::Border);
            UNSCOPED_INFO(image->GetAttribute<Rml::String>("data-nt-history-source", "")
                          << " src=" << image->GetAttribute<Rml::String>("src", "") << " box="
                          << offset.x << ',' << offset.y << ' ' << size.x << 'x' << size.y);
        }
    };
    frame();
    REQUIRE(doc->GetElementById("history")->GetScrollHeight() >= 400.f);
    CHECK(renderer.holds("project:/assets/flag.png"));
    CHECK_FALSE(renderer.holds("project:/assets/flag-fr.png"));
    doc->GetElementById("history")->SetScrollTop(300);
    frame();
    CHECK_FALSE(renderer.holds("project:/assets/flag.png"));
    CHECK(renderer.holds("project:/assets/flag-fr.png"));
    model.clear_shell();
    frame();
    CHECK_FALSE(renderer.holds("project:/assets/flag-fr.png"));
}
