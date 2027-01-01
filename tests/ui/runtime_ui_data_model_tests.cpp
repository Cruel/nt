#include "ui/text_icon_fixture.hpp"
#include "noveltea/presentation/runtime_layout_manager.hpp"
#include "noveltea/core/json_access.hpp"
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
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <span>
#include <sstream>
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

TEST_CASE("noveltea data model isolates mount-local hud and hud_connected per context")
{
    struct LocalNullRenderInterface final : Rml::RenderInterface {
        Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex>,
                                                    Rml::Span<const int>) override
        {
            return 1;
        }
        void RenderGeometry(Rml::CompiledGeometryHandle, Rml::Vector2f, Rml::TextureHandle) override
        {
        }
        void ReleaseGeometry(Rml::CompiledGeometryHandle) override {}
        Rml::TextureHandle LoadTexture(Rml::Vector2i& dimensions, const Rml::String&) override
        {
            dimensions = {1, 1};
            return 1;
        }
        Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte>, Rml::Vector2i) override
        {
            return 1;
        }
        void ReleaseTexture(Rml::TextureHandle) override {}
        void EnableScissorRegion(bool) override {}
        void SetScissorRegion(Rml::Rectanglei) override {}
    };
    LocalNullRenderInterface renderer;
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto* ctx_a = Rml::CreateContext("hud-copy-a", {320, 200}, &renderer);
    auto* ctx_b = Rml::CreateContext("hud-copy-b", {320, 200}, &renderer);
    REQUIRE(ctx_a);
    REQUIRE(ctx_b);
    struct Cleanup {
        ~Cleanup()
        {
            Rml::RemoveContext("hud-copy-a");
            Rml::RemoveContext("hud-copy-b");
        }
    } cleanup;

    noveltea::core::Diagnostics diagnostics;
    noveltea::ui::rmlui::RuntimeUiActionGateway gateway(diagnostics);
    noveltea::ui::rmlui::RuntimeUiDataModel model(gateway);
    REQUIRE(model.attach_context(*ctx_a));
    REQUIRE(model.attach_context(*ctx_b));

    constexpr const char* kHudDoc = R"rml(<rml><body><div data-model="noveltea">
      <span id="label">{{ hud.label }}</span>
      <span id="connected" data-class-on="hud_connected">status</span>
      <span id="mode">{{ gameplay.mode }}</span>
    </div></body></rml>)rml";
    auto* doc_a = ctx_a->LoadDocumentFromMemory(kHudDoc);
    auto* doc_b = ctx_b->LoadDocumentFromMemory(kHudDoc);
    REQUIRE(doc_a);
    REQUIRE(doc_b);
    doc_a->Show();
    doc_b->Show();

    const noveltea::core::PersistableValue val_a{noveltea::core::PersistableValue::Object{
        {"label", noveltea::core::PersistableValue{std::string{"Alpha"}}}}};
    const noveltea::core::PersistableValue val_b{noveltea::core::PersistableValue::Object{
        {"label", noveltea::core::PersistableValue{std::string{"Beta"}}}}};

    model.set_hud(*ctx_a, &val_a, false);
    model.set_hud(*ctx_b, &val_b, true);
    ctx_a->Update();
    ctx_b->Update();

    CHECK(doc_a->GetElementById("label")->GetInnerRML() == "Alpha");
    CHECK_FALSE(doc_a->GetElementById("connected")->IsClassSet("on"));
    CHECK(doc_b->GetElementById("label")->GetInnerRML() == "Beta");
    CHECK(doc_b->GetElementById("connected")->IsClassSet("on"));

    // Clearing gameplay must never wipe mount-local HUD mocks or connection status.
    model.clear_gameplay();
    ctx_a->Update();
    ctx_b->Update();
    CHECK(doc_a->GetElementById("label")->GetInnerRML() == "Alpha");
    CHECK(doc_b->GetElementById("label")->GetInnerRML() == "Beta");
    CHECK(doc_b->GetElementById("connected")->IsClassSet("on"));

    model.clear_hud(*ctx_a);
    ctx_a->Update();
    ctx_b->Update();
    CHECK(doc_a->GetElementById("label")->GetInnerRML().empty());
    CHECK(doc_b->GetElementById("label")->GetInnerRML() == "Beta");
    CHECK(doc_b->GetElementById("connected")->IsClassSet("on"));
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

namespace {

std::string read_text_file(const std::filesystem::path& path)
{
    std::ifstream input(path);
    REQUIRE(input.is_open());
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

jsoncons::json load_rmlui_contract()
{
    const auto path =
        std::filesystem::path(NOVELTEA_SOURCE_DIR) / "engine/contracts/rmlui-data-model.json";
    std::string error;
    auto parsed = noveltea::core::json_access::parse(read_text_file(path), &error);
    INFO("Contract parse error: " << error);
    REQUIRE(parsed.has_value());
    return std::move(*parsed);
}

std::string field_kind_name(noveltea::ui::rmlui::RuntimeUiDataModelFieldKind kind)
{
    using Kind = noveltea::ui::rmlui::RuntimeUiDataModelFieldKind;
    switch (kind) {
    case Kind::Scalar:
        return "scalar";
    case Kind::Object:
        return "object";
    case Kind::Array:
        return "array";
    case Kind::DynamicObject:
        return "dynamic-object";
    }
    return "unknown";
}

void compare_schema_fields(
    const std::string& path,
    const std::vector<noveltea::ui::rmlui::RuntimeUiDataModelFieldSchema>& live_fields,
    const jsoncons::json& contract_fields,
    const std::map<std::string, const noveltea::ui::rmlui::RuntimeUiDataModelStructSchema*>&
        live_structs,
    const jsoncons::json& contract_types, std::set<std::string>& visited_types,
    std::vector<std::string>& diffs)
{
    std::map<std::string, const noveltea::ui::rmlui::RuntimeUiDataModelFieldSchema*> live_map;
    for (const auto& field : live_fields)
        live_map.emplace(field.name, &field);

    std::map<std::string, const jsoncons::json*> contract_map;
    for (const auto& member : contract_fields.object_range())
        contract_map.emplace(std::string(member.key()), &member.value());

    for (const auto& [name, live] : live_map) {
        const auto field_path = path.empty() ? name : path + "." + name;
        const auto found = contract_map.find(name);
        if (found == contract_map.end()) {
            diffs.push_back("missing in contract: " + field_path + " (" +
                            field_kind_name(live->kind) + ")");
            continue;
        }
        const auto& spec = *found->second;
        const auto live_kind = field_kind_name(live->kind);
        const auto spec_kind = spec.at("kind").as<std::string>();
        if (live_kind != spec_kind) {
            diffs.push_back("kind mismatch at " + field_path + ": live=" + live_kind +
                            " contract=" + spec_kind);
            continue;
        }
        if (live->kind == noveltea::ui::rmlui::RuntimeUiDataModelFieldKind::Scalar) {
            const auto spec_type = spec.at("type").as<std::string>();
            if (live->scalar_type != spec_type) {
                diffs.push_back("scalar type mismatch at " + field_path +
                                ": live=" + live->scalar_type + " contract=" + spec_type);
            }
        } else if (live->kind == noveltea::ui::rmlui::RuntimeUiDataModelFieldKind::Object) {
            const auto spec_ref = spec.at("ref").as<std::string>();
            if (live->type_name != spec_ref) {
                diffs.push_back("object ref mismatch at " + field_path +
                                ": live=" + live->type_name + " contract=" + spec_ref);
                continue;
            }
            if (visited_types.insert(field_path + ":" + spec_ref).second) {
                const auto live_struct = live_structs.find(live->type_name);
                if (live_struct == live_structs.end()) {
                    diffs.push_back("missing live struct: " + live->type_name + " at " +
                                    field_path);
                } else if (!contract_types.contains(spec_ref)) {
                    diffs.push_back("missing contract type: " + spec_ref + " at " + field_path);
                } else {
                    compare_schema_fields(field_path, live_struct->second->fields,
                                          contract_types.at(spec_ref).at("fields"), live_structs,
                                          contract_types, visited_types, diffs);
                }
            }
        } else if (live->kind == noveltea::ui::rmlui::RuntimeUiDataModelFieldKind::Array) {
            const auto& items = spec.at("items");
            const auto item_kind = items.at("kind").as<std::string>();
            if (live->items_are_scalar) {
                if (item_kind != "scalar" ||
                    live->item_scalar_type != items.at("type").as<std::string>()) {
                    diffs.push_back("array item mismatch at " + field_path + "[]: live=scalar:" +
                                    live->item_scalar_type + " contract=" + item_kind);
                }
            } else {
                const auto spec_ref = items.at("ref").as<std::string>();
                if (item_kind != "object" || live->type_name != spec_ref) {
                    diffs.push_back("array item mismatch at " + field_path +
                                    "[]: live=object:" + live->type_name + " contract=" + spec_ref);
                    continue;
                }
                if (visited_types.insert(field_path + "[]:" + spec_ref).second) {
                    const auto live_struct = live_structs.find(live->type_name);
                    if (live_struct == live_structs.end()) {
                        diffs.push_back("missing live struct: " + live->type_name + " at " +
                                        field_path + "[]");
                    } else if (!contract_types.contains(spec_ref)) {
                        diffs.push_back("missing contract type: " + spec_ref + " at " + field_path +
                                        "[]");
                    } else {
                        compare_schema_fields(field_path + "[]", live_struct->second->fields,
                                              contract_types.at(spec_ref).at("fields"),
                                              live_structs, contract_types, visited_types, diffs);
                    }
                }
            }
        }
    }

    for (const auto& [name, _] : contract_map) {
        if (!live_map.contains(name)) {
            const auto field_path = path.empty() ? name : path + "." + name;
            diffs.push_back("stale in contract: " + field_path);
        }
    }
}

struct NullRenderInterface final : Rml::RenderInterface {
    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex>,
                                                Rml::Span<const int>) override
    {
        return 1;
    }
    void RenderGeometry(Rml::CompiledGeometryHandle, Rml::Vector2f, Rml::TextureHandle) override {}
    void ReleaseGeometry(Rml::CompiledGeometryHandle) override {}
    Rml::TextureHandle LoadTexture(Rml::Vector2i& dimensions, const Rml::String&) override
    {
        dimensions = {1, 1};
        return 1;
    }
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte>, Rml::Vector2i) override
    {
        return 1;
    }
    void ReleaseTexture(Rml::TextureHandle) override {}
    void EnableScissorRegion(bool) override {}
    void SetScissorRegion(Rml::Rectanglei) override {}
};

} // namespace

TEST_CASE("RmlUi noveltea data model matches engine/contracts/rmlui-data-model.json recursively")
{
    using namespace noveltea;
    const auto contract = load_rmlui_contract();
    REQUIRE(contract.at("modelName").as<std::string>() == "noveltea");

    NullRenderInterface renderer;
    test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto* context = Rml::CreateContext("schema-parity", {320, 200}, &renderer);
    REQUIRE(context);
    struct ContextCleanup {
        ~ContextCleanup() { Rml::RemoveContext("schema-parity"); }
    } cleanup;

    core::Diagnostics diagnostics;
    ui::rmlui::RuntimeUiActionGateway gateway(diagnostics);
    ui::rmlui::RuntimeUiDataModel model(gateway);
    REQUIRE(model.attach_context(*context));
    const auto& live = model.registered_schema();

    std::map<std::string, const ui::rmlui::RuntimeUiDataModelStructSchema*> live_structs;
    for (const auto& entry : live.structs)
        live_structs.emplace(entry.name, &entry);

    std::vector<std::string> diffs;
    std::set<std::string> visited_types;
    compare_schema_fields("", live.roots, contract.at("roots"), live_structs, contract.at("types"),
                          visited_types, diffs);

    std::set<std::string> live_callbacks(live.callbacks.begin(), live.callbacks.end());
    std::set<std::string> contract_callbacks;
    for (const auto& entry : contract.at("callbacks").array_range())
        contract_callbacks.insert(entry.at("name").as<std::string>());

    for (const auto& name : live_callbacks)
        if (!contract_callbacks.contains(name))
            diffs.push_back("missing callback in contract: " + name);
    for (const auto& name : contract_callbacks)
        if (!live_callbacks.contains(name))
            diffs.push_back("stale callback in contract: " + name);

    // Ensure every callback referenced by shipped system UI RML is declared.
    const auto system_ui_root =
        std::filesystem::path(NOVELTEA_SOURCE_DIR) / "engine/assets/system/ui";
    const std::regex event_attr(R"RE(data-event-[a-z-]+="([^"]+)")RE");
    const std::regex call_name(R"RE(\b([a-z_][a-z0-9_]*)\s*\()RE");
    for (const auto& entry : std::filesystem::recursive_directory_iterator(system_ui_root)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".rml")
            continue;
        const auto text = read_text_file(entry.path());
        for (std::sregex_iterator it(text.begin(), text.end(), event_attr), end; it != end; ++it) {
            const auto expr = (*it)[1].str();
            for (std::sregex_iterator call(expr.begin(), expr.end(), call_name), call_end;
                 call != call_end; ++call) {
                const auto name = (*call)[1].str();
                if (!contract_callbacks.contains(name)) {
                    diffs.push_back("shipped RML callback missing in contract: " + name + " in " +
                                    entry.path().filename().string());
                }
            }
        }
    }

    // Probe the dynamic PersistableValue-backed profile root live against contract fields.
    RuntimeUiProfileValues profile;
    profile.seen_count = 2;
    profile.pending_durable_flush = true;
    profile.properties.emplace(core::ProfilePropertyId::create("score").value(),
                               core::PersistableValue{std::int64_t{7}});
    profile.unlocks.push_back({.id = core::UnlockId::create("ending").value(),
                               .kind = core::UnlockKind::Ending,
                               .title = "Ending A",
                               .description = "First ending",
                               .asset = std::nullopt,
                               .unlocked = true,
                               .asset_url = {}});
    model.set_profile(profile);
    auto* doc = context->LoadDocumentFromMemory(R"RML(<rml><head></head><body data-model="noveltea">
        <span id="p-avail">{{ profile.available }}</span>
        <span id="p-seen">{{ profile.seen_count }}</span>
        <span id="p-flush">{{ profile.pending_durable_flush }}</span>
        <span id="p-score">{{ profile.properties.score }}</span>
        <span id="p-unlocked">{{ profile.unlocked.ending }}</span>
        <span id="u-id">{{ profile.unlocks[0].id }}</span>
        <span id="u-kind">{{ profile.unlocks[0].kind }}</span>
        <span id="u-title">{{ profile.unlocks[0].title }}</span>
        <span id="u-desc">{{ profile.unlocks[0].description }}</span>
        <span id="u-has-asset">{{ profile.unlocks[0].has_asset }}</span>
        <span id="u-asset-id">{{ profile.unlocks[0].asset_id }}</span>
        <span id="u-asset-url">{{ profile.unlocks[0].asset_url }}</span>
        <span id="u-unlocked">{{ profile.unlocks[0].unlocked }}</span>
    </body></rml>)RML",
                                                "preview://profile-parity.rml");
    REQUIRE(doc);
    doc->Show();
    context->Update();
    CHECK(doc->GetElementById("p-avail")->GetInnerRML() == "1");
    CHECK(doc->GetElementById("p-seen")->GetInnerRML() == "2");
    CHECK(doc->GetElementById("p-flush")->GetInnerRML() == "1");
    CHECK(doc->GetElementById("p-score")->GetInnerRML() == "7");
    CHECK(doc->GetElementById("p-unlocked")->GetInnerRML() == "1");
    CHECK(doc->GetElementById("u-id")->GetInnerRML() == "ending");
    CHECK(doc->GetElementById("u-kind")->GetInnerRML() == "ending");
    CHECK(doc->GetElementById("u-title")->GetInnerRML() == "Ending A");
    CHECK(doc->GetElementById("u-desc")->GetInnerRML() == "First ending");
    CHECK(doc->GetElementById("u-has-asset")->GetInnerRML() == "0");
    CHECK(doc->GetElementById("u-asset-id")->GetInnerRML().empty());
    CHECK(doc->GetElementById("u-asset-url")->GetInnerRML().empty());
    CHECK(doc->GetElementById("u-unlocked")->GetInnerRML() == "1");

    const auto& profile_contract_fields = contract.at("roots").at("profile").at("fields");
    const std::set<std::string> expected_profile_fields{
        "available", "seen_count", "pending_durable_flush", "properties", "unlocked", "unlocks"};
    std::set<std::string> actual_profile_fields;
    for (const auto& member : profile_contract_fields.object_range())
        actual_profile_fields.insert(std::string(member.key()));
    CHECK(actual_profile_fields == expected_profile_fields);

    std::string report;
    for (const auto& diff : diffs)
        report += diff + "\n";
    INFO(report);
    CHECK(diffs.empty());
}

TEST_CASE("RmlUi callbacks validate argument domains and reject disallowed contexts")
{
    using namespace noveltea;
    struct RecordingSink final : RuntimeUiInputSink {
        std::vector<core::RuntimeInputMessage> inputs;
        std::vector<core::RuntimeShellCommand> shell_commands;
        bool submit_gameplay_input(core::RuntimeInputMessage input) override
        {
            inputs.push_back(std::move(input));
            return true;
        }
        bool submit_shell_command(core::RuntimeShellCommand command) override
        {
            shell_commands.push_back(std::move(command));
            return true;
        }
        bool dispatch_layout_event(core::MountedLayoutOwner,
                                   const std::function<bool()>& dispatch) override
        {
            return dispatch && dispatch();
        }
    } sink;

    NullRenderInterface renderer;
    test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto* context = Rml::CreateContext("callback-validation", {320, 200}, &renderer);
    REQUIRE(context);
    struct ContextCleanup {
        ~ContextCleanup() { Rml::RemoveContext("callback-validation"); }
    } cleanup;

    core::Diagnostics diagnostics;
    ui::rmlui::RuntimeUiActionGateway gateway(diagnostics);
    gateway.bind_input_sink(&sink);
    ui::rmlui::RuntimeUiDataModel model(gateway);
    REQUIRE(model.attach_context(*context));

    RuntimeUiGameplayValues values{.revision = 1};
    REQUIRE(gateway.apply(values));
    gateway.set_shell_slots({{.slot = core::TypedSaveSlotId::quicksave(), .occupied = true}});

    auto* doc = context->LoadDocumentFromMemory(R"RML(<rml><head></head><body data-model="noveltea">
        <button id="bad-choice" data-event-click="ui_choose('bogus', 'a')"></button>
        <button id="bad-volume-bus" data-event-click="shell_set_volume('bogus', 0.5)"></button>
        <button id="bad-volume-range" data-event-click="shell_set_volume('master', 1.5)"></button>
        <button id="bad-flag" data-event-click="shell_set_playback_flag('bogus', true)"></button>
        <button id="bad-sub-scale" data-event-click="shell_set_subtitle_scale(4.0)"></button>
        <button id="bad-quicksave-num" data-event-click="shell_load_slot('quicksave', 1)"></button>
        <button id="closed-scroll" data-event-click="shell_scroll_license(1)"></button>
        <button id="good-quicksave-load" data-event-click="shell_load_slot('quicksave', 0)"></button>
        <button id="good-volume" data-event-click="shell_set_volume('voice', 0.5)"></button>
        <div id="nt-license-text-scroll" style="height: 100px; overflow: auto;"></div>
    </body></rml>)RML",
                                                "preview://callback-validation.rml");
    REQUIRE(doc);
    doc->Show();
    context->Update();

    for (const char* id : {"bad-choice", "bad-volume-bus", "bad-volume-range", "bad-flag",
                           "bad-sub-scale", "bad-quicksave-num", "closed-scroll"}) {
        REQUIRE(doc->GetElementById(id)->DispatchEvent("click", Rml::Dictionary{}));
    }
    CHECK(sink.inputs.empty());
    CHECK(sink.shell_commands.empty());

    REQUIRE(doc->GetElementById("good-quicksave-load")->DispatchEvent("click", Rml::Dictionary{}));
    REQUIRE(doc->GetElementById("good-volume")->DispatchEvent("click", Rml::Dictionary{}));
    REQUIRE(sink.shell_commands.size() == 2);
    CHECK(sink.shell_commands[0].holds<core::RequestLoadShellSlotCommand>());
    CHECK(sink.shell_commands[1].holds<core::SetRuntimePlayerPreferenceShellCommand>());
}

TEST_CASE("Dialogue interrupts and Statement Navigation publish model state and guard actions")
{
    using namespace noveltea;
    struct RecordingSink final : RuntimeUiInputSink {
        std::vector<core::RuntimeInputMessage> inputs;
        bool submit_gameplay_input(core::RuntimeInputMessage input) override
        {
            inputs.push_back(std::move(input));
            return true;
        }
        bool submit_shell_command(core::RuntimeShellCommand) override { return true; }
        bool dispatch_layout_event(core::MountedLayoutOwner,
                                   const std::function<bool()>& dispatch) override
        {
            return dispatch && dispatch();
        }
    } sink;

    NullRenderInterface renderer;
    test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto* context = Rml::CreateContext("dialogue-interrupt-model", {640, 360}, &renderer);
    REQUIRE(context);
    struct ContextCleanup {
        ~ContextCleanup() { Rml::RemoveContext("dialogue-interrupt-model"); }
    } cleanup;

    core::Diagnostics diagnostics;
    ui::rmlui::RuntimeUiActionGateway gateway(diagnostics);
    gateway.bind_input_sink(&sink);
    ui::rmlui::RuntimeUiDataModel model(gateway);
    REQUIRE(model.attach_context(*context));

    core::InputActionDefinition press_action{
        .id = "press_statement",
        .contexts = core::InputActionContext::VN,
        .defaults = {.keyboard =
                         std::vector<core::DesktopInputBinding>{core::StageControllerKey::P}},
    };
    core::RuntimeShellViewState shell_view{};
    const std::array<core::InputActionDefinition, 1> catalog{press_action};
    auto rebound = core::rebind_input_action(
        shell_view.settings, catalog, press_action.id,
        {.keyboard = std::vector<core::DesktopInputBinding>{core::StageControllerKey::J}});
    REQUIRE(rebound);
    shell_view.settings = std::move(*rebound.value_if());
    shell_view.input_actions = {press_action};
    model.set_shell(shell_view, {});

    const auto dialogue_id = core::DialogueId::create("intro").value();
    const auto frame_id = std::bit_cast<core::FlowFrameId>(std::uint64_t{7});
    const auto wait_handle = std::bit_cast<core::InputFlowBlockerHandle>(std::uint64_t{3});
    RuntimeUiGameplayValues values{.revision = 1};
    values.view.dialogue = core::DialogueView{
        .frame = frame_id,
        .dialogue = dialogue_id,
        .segment = core::DialogueSegmentId::create("line-1").value(),
        .line_wait = wait_handle,
        .line = core::PresentedTextState{std::nullopt, "Testimony", core::TextMarkup::Plain,
                                         std::nullopt},
        .manual_advance = true,
        .interrupts =
            {core::DialogueInterruptView{.id = core::DialogueInterruptId::create("press").value(),
                                         .label = "Press",
                                         .icon = core::AssetId::create("press-icon").value(),
                                         .enabled = true,
                                         .payload_required = false,
                                         .hide_from_built_in = false,
                                         .input_actions = {"press_statement"}},
             core::DialogueInterruptView{.id = core::DialogueInterruptId::create("hidden").value(),
                                         .label = "Hidden",
                                         .icon = std::nullopt,
                                         .enabled = true,
                                         .payload_required = false,
                                         .hide_from_built_in = true,
                                         .input_actions = {}},
             core::DialogueInterruptView{.id = core::DialogueInterruptId::create("present").value(),
                                         .label = "Present",
                                         .icon = std::nullopt,
                                         .enabled = true,
                                         .payload_required = true,
                                         .hide_from_built_in = false,
                                         .input_actions = {}}},
        .can_navigate_previous = true,
        .can_navigate_next = false,
    };
    REQUIRE(gateway.apply(values));
    model.refresh_gameplay({}, nullptr, {});

    auto* doc = context->LoadDocumentFromMemory(R"RML(<rml><head></head><body data-model="noveltea">
        <span id="manual">{{ gameplay.dialogue.manual_advance }}</span>
        <span id="hint">{{ gameplay.dialogue.interrupts[0].binding_hint }}</span>
        <span id="icon">{{ gameplay.dialogue.interrupts[0].icon_url }}</span>
        <div id="btns">
            <div data-for="interrupt : gameplay.dialogue.interrupts">
                <button class="int-btn"
                        data-if="!interrupt.hidden_from_built_in && !interrupt.requires_payload"
                        data-attr-id="'btn-' + interrupt.id"
                        data-event-click="ui_dialogue_interrupt(interrupt.id)">{{ interrupt.label }}</button>
            </div>
        </div>
        <button id="prev" data-attrif-disabled="!gameplay.dialogue.can_previous"
                data-event-click="ui_statement_navigate('previous')">Prev</button>
        <button id="next" data-attrif-disabled="!gameplay.dialogue.can_next"
                data-event-click="ui_statement_navigate('next')">Next</button>
        <button id="bad-payload" data-event-click="ui_dialogue_interrupt('present')"></button>
        <button id="hidden-shortcut" data-event-click="ui_dialogue_interrupt('hidden')"></button>
    </body></rml>)RML",
                                                "preview://dialogue-interrupt-model.rml");
    REQUIRE(doc);
    doc->Show();
    context->Update();

    CHECK(doc->GetElementById("manual")->GetInnerRML() == "1");
    CHECK(doc->GetElementById("hint")->GetInnerRML() == "j");
    CHECK(doc->GetElementById("icon")->GetInnerRML() == "project|/press-icon");
    Rml::ElementList buttons;
    doc->GetElementsByClassName(buttons, "int-btn");
    REQUIRE(buttons.size() == 3);
    CHECK(doc->GetElementById("btn-press")->IsVisible());
    CHECK_FALSE(doc->GetElementById("btn-hidden")->IsVisible());
    CHECK_FALSE(doc->GetElementById("btn-present")->IsVisible());

    REQUIRE(doc->GetElementById("btn-press")->DispatchEvent("click", Rml::Dictionary{}));
    REQUIRE(doc->GetElementById("prev")->DispatchEvent("click", Rml::Dictionary{}));
    REQUIRE(doc->GetElementById("next")->DispatchEvent("click", Rml::Dictionary{}));
    REQUIRE(doc->GetElementById("bad-payload")->DispatchEvent("click", Rml::Dictionary{}));
    REQUIRE(sink.inputs.size() == 2);
    const auto* interrupt_input = sink.inputs[0].get_if<core::DialogueInterruptInput>();
    REQUIRE(interrupt_input);
    CHECK(interrupt_input->interrupt.text() == "press");
    REQUIRE(interrupt_input->occurrence);
    CHECK(interrupt_input->occurrence->frame == frame_id);
    CHECK(interrupt_input->occurrence->wait == wait_handle);
    const auto* nav_input = sink.inputs[1].get_if<core::StatementNavigationInput>();
    REQUIRE(nav_input);
    CHECK(nav_input->direction == core::StatementNavigationDirection::Previous);

    // Hide UI blocks interrupt and statement navigation callbacks cleanly.
    model.set_gameplay_ui_hidden(true);
    REQUIRE(doc->GetElementById("hidden-shortcut")->DispatchEvent("click", Rml::Dictionary{}));
    REQUIRE(doc->GetElementById("prev")->DispatchEvent("click", Rml::Dictionary{}));
    CHECK(sink.inputs.size() == 2);
}

TEST_CASE(
    "TextLog and Dialogue Window strip [say] pronunciation markup while keeping plain literal")
{
    using namespace noveltea;
    test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    RuntimeUiGameplayValues values{.revision = 1};
    const auto dialogue_id = core::DialogueId::create("intro").value();
    const core::DialogueWindowEntry active_entry{
        .sequence = 1,
        .record_id = dialogue_id,
        .item_id = "first",
        .markup = core::TextMarkup::ActiveText,
        .raw_text = R"(Hello [say="Doctor"][b]Dr.[/b][/say]!)",
    };
    const core::DialogueWindowEntry plain_entry{
        .sequence = 2,
        .record_id = dialogue_id,
        .item_id = "second",
        .markup = core::TextMarkup::Plain,
        .raw_text = R"([say="Doctor"]Dr.[/say])",
    };
    values.view.text_log.entries = {
        {.kind = core::TextLogEntryKind::Line,
         .origin = core::SystemTextLogOrigin{},
         .text = active_entry.raw_text,
         .markup = active_entry.markup},
        {.kind = core::TextLogEntryKind::Line,
         .origin = core::SystemTextLogOrigin{},
         .text = plain_entry.raw_text,
         .markup = plain_entry.markup},
    };
    values.view.dialogue = core::DialogueView{
        .frame = std::bit_cast<core::FlowFrameId>(std::uint64_t{1}),
        .dialogue = dialogue_id,
        .window_entries = {{active_entry, active_entry.raw_text, false},
                           {plain_entry, plain_entry.raw_text, false}},
    };
    REQUIRE(ui.apply_gameplay_ui_values(values));
    constexpr auto document = R"RML(<rml><head></head><body data-model="noveltea">
        <div id="log-active" data-rml="gameplay.text_log.entries[0].body_rml"></div>
        <div id="log-plain" data-rml="gameplay.text_log.entries[1].body_rml"></div>
        <div id="win-active" data-rml="gameplay.dialogue.window_entries[0].body_rml"></div>
        <div id="win-plain" data-rml="gameplay.dialogue.window_entries[1].body_rml"></div>
        </body></rml>)RML";
    REQUIRE(ui.load_document_from_memory_for_layout(
        "say-history", document, "preview://say-history.rml", true,
        policy(core::PresentationPlane::GameUi, core::LayoutClockDomain::Gameplay,
               core::LayoutInputMode::Normal),
        1, core::MountedLayoutOwner::Gameplay));
    ui.begin_frame({});
    auto* driver = ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    for (const auto* id : {"log-active", "win-active"}) {
        auto* el = driver->element("say-history", id);
        REQUIRE(el);
        const auto rml = el->GetInnerRML();
        CHECK(rml.find("Doctor") == std::string::npos);
        CHECK(rml.find("[say") == std::string::npos);
        CHECK(rml.find("nt-active-text__run--bold") != std::string::npos);
        std::string plain;
        bool in_tag = false;
        for (const char ch : rml) {
            if (ch == '<')
                in_tag = true;
            else if (ch == '>')
                in_tag = false;
            else if (!in_tag)
                plain.push_back(ch);
        }
        CHECK(plain == "Hello\xC2\xA0"
                       "Dr.!");
    }
    for (const auto* id : {"log-plain", "win-plain"}) {
        auto* el = driver->element("say-history", id);
        REQUIRE(el);
        const auto rml = el->GetInnerRML();
        CHECK(rml.find(R"([say=&quot;Doctor&quot;]Dr.[/say])") != std::string::npos);
    }
}
