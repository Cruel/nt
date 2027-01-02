#include "host/layout_realizer.hpp"
#include "noveltea/assets/asset_request_orchestrator.hpp"
#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/assets/mandatory_asset_gate.hpp"
#include "noveltea/render/shader_manifest.hpp"
#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/editor_preview_contracts.hpp"
#include "noveltea/core/layout_policies.hpp"
#include "noveltea/runtime/runtime_capabilities.hpp"
#include "noveltea/runtime/runtime_contracts.hpp"
#include "noveltea/presentation/runtime_layout_manager.hpp"
#include "noveltea/surface.hpp"
#include "noveltea/world_presentation.hpp"
#include "noveltea/platform.hpp"
#include "noveltea/renderer.hpp"
#include "platform/sdl/sdl_platform.hpp"
#include "render/bgfx/bgfx_renderer_internal.hpp"
#include "ui/rmlui/runtime_ui_facade_access.hpp"
#include "ui/rmlui/rmlui_host.hpp"
#include "ui/rmlui/runtime_ui_playback_driver.hpp"
#include "ui/runtime_ui_lifecycle_fixture.hpp"
#include "frozen_wall_clock.hpp"

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/Types.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_mouse.h>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <bgfx/bgfx.h>
#include <lua.hpp>
#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <concepts>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace {

using RuntimeUiFacadeAccess = noveltea::ui::rmlui::RuntimeUiFacadeAccess;

noveltea::assets::AssetBytes one_pixel_cursor_png()
{
    return {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48,
            0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00,
            0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41, 0x54, 0x78,
            0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xf0, 0x1f, 0x00, 0x05, 0x00, 0x01, 0xff, 0x89, 0x99,
            0x3d, 0x1d, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};
}

noveltea::assets::AssetBytes solid_cursor_tga(std::uint16_t width, std::uint16_t height)
{
    noveltea::assets::AssetBytes bytes(18u + static_cast<std::size_t>(width) * height * 4u, 0);
    bytes[2] = 2;
    bytes[12] = static_cast<std::uint8_t>(width & 0xffu);
    bytes[13] = static_cast<std::uint8_t>(width >> 8u);
    bytes[14] = static_cast<std::uint8_t>(height & 0xffu);
    bytes[15] = static_cast<std::uint8_t>(height >> 8u);
    bytes[16] = 32;
    bytes[17] = 0x28;
    for (std::size_t index = 18; index < bytes.size(); index += 4) {
        bytes[index + 0] = 0x20;
        bytes[index + 1] = 0x40;
        bytes[index + 2] = 0x80;
        bytes[index + 3] = 0xff;
    }
    return bytes;
}

class CursorTexturePreparationTask final
    : public noveltea::assets::AssetPreparationTask<noveltea::assets::TextureAsset> {
public:
    CursorTexturePreparationTask(noveltea::assets::TextureAssetRequest request, bool fail)
        : m_request(std::move(request)), m_fail(fail)
    {
    }

    [[nodiscard]] noveltea::assets::ResidencyCost estimated_cost_on_owner() const noexcept override
    {
        return {};
    }

    [[nodiscard]] noveltea::jobs::JobStepOutcome
    step(noveltea::jobs::JobContext& context) noexcept override
    {
        if (context.cancellation_requested())
            return {.status = noveltea::jobs::JobStepStatus::Completed, .diagnostics = {}};
        m_ready = true;
        return {.status = noveltea::jobs::JobStepStatus::Completed, .diagnostics = {}};
    }

    [[nodiscard]] noveltea::core::Result<
        noveltea::assets::PreparedAsset<noveltea::assets::TextureAsset>,
        noveltea::core::Diagnostics>
    finalize_on_owner() noexcept override
    {
        if (!m_ready || m_fail) {
            return noveltea::core::Result<
                noveltea::assets::PreparedAsset<noveltea::assets::TextureAsset>,
                noveltea::core::Diagnostics>::failure({{.code = "test.cursor_texture_failed",
                                                        .message = "cursor texture failed"}});
        }
        return noveltea::core::Result<
            noveltea::assets::PreparedAsset<noveltea::assets::TextureAsset>,
            noveltea::core::Diagnostics>::success({.asset = {.handle = 1,
                                                             .path = m_request.path,
                                                             .width = 1,
                                                             .height = 1},
                                                   .cost = {},
                                                   .destroy_on_owner = {}});
    }

private:
    noveltea::assets::TextureAssetRequest m_request;
    bool m_fail = false;
    bool m_ready = false;
};

class CursorTextureLoader final : public noveltea::assets::TextureAssetLoader {
public:
    [[nodiscard]] std::unique_ptr<
        noveltea::assets::AssetPreparationTask<noveltea::assets::TextureAsset>>
    create_texture_preparation_task(const noveltea::assets::TextureAssetRequest& request) override
    {
        ++requests;
        return std::make_unique<CursorTexturePreparationTask>(request, fail);
    }

    std::size_t requests = 0;
    bool fail = false;
};

void require_lua(lua_State* state, const char* script)
{
    const int result = luaL_dostring(state, script);
    if (result != LUA_OK) {
        const char* lua_error = lua_tostring(state, -1);
        WARN((lua_error != nullptr ? lua_error : "unknown Lua error"));
    }
    REQUIRE(result == LUA_OK);
}

constexpr const char* kDocument = R"(
<rml>
  <head>
    <style>
      body { width: 640px; height: 360px; }
      button { width: 160px; height: 48px; }
    </style>
  </head>
  <body style="width: 640px; height: 360px;">
    <button id="action" tabindex="0" style="display: block; width: 160px; height: 48px;">
      Action
    </button>
  </body>
</rml>
)";

constexpr const char* kBaselineDocument = R"(
<rml>
  <head></head>
  <body id="baseline-body">
    <main id="baseline-main">
      <section id="baseline-section">Baseline section</section>
    </main>
    <p id="baseline-paragraph">Baseline paragraph</p>
    <button id="baseline-button">Baseline button</button>
    <div id="baseline-disabled" style="pointer-events: none;">
      <span id="baseline-disabled-child">Disabled child</span>
    </div>
  </body>
</rml>
)";

constexpr const char* kBaselineOverrideDocument = R"(
<rml>
  <head>
    <style>
      body { color: #010203; }
      p { display: inline-block; }
      button { background-color: #040506; }
    </style>
  </head>
  <body id="override-body">
    <p id="override-paragraph">Override paragraph</p>
    <button id="override-button">Override button</button>
  </body>
</rml>
)";

constexpr const char* kFullWidthButtonDocument = R"(
<rml>
  <head></head>
  <body>
    <div id="button-container" style="width: 240px;">
      <button id="full-width-button" style="display: block; width: 100%;">Action</button>
    </div>
  </body>
</rml>
)";

constexpr const char* kShellBindingDocument = R"(
<rml>
  <head></head>
  <body data-model="noveltea">
    <span id="nt-shell-status">{{ shell.status }}</span>
  </body>
</rml>
)";

constexpr const char* kAuthoredGameHudDocument = R"(
<rml>
  <head></head>
  <body data-model="noveltea">
    <span id="rt_mode">{{ gameplay.mode }}</span>
    <span id="rt_notification">{{ gameplay.notification }}</span>
    <div id="rt_background_image"><span>sentinel</span></div>
  </body>
</rml>
)";

constexpr const char* kCustomComponentScopeDocument = R"(
<rml>
  <head></head>
  <body>
    <nt-active-text id="active"></nt-active-text>
    <nt-map-view id="map"></nt-map-view>
  </body>
</rml>
)";

constexpr const char* kBinderCharacterizationDocument = R"RML(
<rml>
  <head></head>
  <body data-model="noveltea">
    <span id="rt_mode">{{ gameplay.mode }}</span>
    <span id="rt_title" data-if="gameplay.title != ''">{{ gameplay.title }}</span>
    <span id="rt_notification" data-if="gameplay.notification != ''">{{ gameplay.notification }}</span>
    <div id="rt_prompt">
      <button class="continue" data-if="gameplay.can_continue" data-event-click="ui_continue()">Continue</button>
    </div>
    <div id="rt_options">
      <button class="model-option" data-for="choice : gameplay.scene.choices"
              data-class-disabled="!choice.enabled" data-attrif-disabled="!choice.enabled"
              data-event-click="ui_choose('scene', choice.id)">{{ choice.label }}</button>
      <button class="model-dialogue-option" data-for="choice : gameplay.dialogue.choices"
              data-class-disabled="!choice.enabled" data-attrif-disabled="!choice.enabled"
              data-event-click="ui_choose('dialogue', choice.id)">{{ choice.label }}</button>
    </div>
    <div id="rt_text_panel"
         data-if="gameplay.active_text_available || gameplay.dialogue.choices.size > 0"
         data-style-pointer-events="gameplay.can_continue || gameplay.dialogue.choices.size > 0 ? 'auto' : 'none'"></div>
    <div id="rt_actors">
      <div class="model-actor" data-for="actor : gameplay.actors"
           data-attr-data-character-id="actor.character_id"
           data-attr-data-slot-id="actor.instance_id"
           data-attr-data-pose-id="actor.pose_id"
           data-attr-data-expression-id="actor.expression_id"
           data-attr-data-presentation-complete="actor.presentation_complete"></div>
    </div>
    <div id="rt_navigation" data-if="gameplay.room.has_enabled_exits">
      <button class="model-exit" data-for="exit : gameplay.room.exits" data-if="exit.enabled"
              data-attr-data-exit-id="exit.id" data-attr-data-direction="exit.direction"
              data-event-click="ui_navigate_room(exit.id)">{{ exit.glyph }} {{ exit.label }}</button>
    </div>
    <div id="rt_interaction_dock"
         data-if="gameplay.room.objects.size > 0 || gameplay.inventory.items.size > 0 || gameplay.interaction.has_selection || gameplay.interaction.actions.size > 0">
      <div id="rt_objects_group" data-if="gameplay.room.objects.size > 0"><div id="rt_objects">
        <button class="model-object" data-for="object : gameplay.room.objects"
                data-class-disabled="!object.enabled" data-class-selected="object.selected"
                data-attrif-disabled="!object.enabled"
                data-event-click="ui_toggle_subject(object.subject_kind, object.subject_id)">{{ object.label }}</button>
      </div></div>
      <div id="rt_inventory_group" data-if="gameplay.inventory.items.size > 0"><div id="rt_inventory">
        <button class="model-inventory" data-for="item : gameplay.inventory.items"
                data-class-disabled="!item.enabled" data-class-selected="item.selected"
                data-attrif-disabled="!item.enabled"
                data-event-click="ui_toggle_subject('interactable', item.id)">{{ item.display_name }}</button>
      </div></div>
      <div id="rt_actions_group"
           data-if="gameplay.interaction.has_selection || gameplay.interaction.actions.size > 0"><div id="rt_actions">
        <span id="rt_selected_subject" data-if="gameplay.interaction.has_selection"
              data-attr-data-subject-kind="gameplay.interaction.selected_subject_kind"
              data-attr-data-subject-id="gameplay.interaction.selected_subject_id"></span>
        <button class="clear-selection" data-if="gameplay.interaction.has_selection"
                data-event-click="ui_clear_selection()">Clear selection</button>
        <button class="model-action" data-for="action : gameplay.interaction.actions"
                data-attr-data-slot-id="action.slot_id"
                data-class-disabled="!action.enabled" data-attrif-disabled="!action.enabled"
                data-event-click="ui_invoke_interaction(action.verb_id)">{{ action.label }}</button>
      </div></div>
    </div>
  </body>
</rml>
)RML";

constexpr const char* kTextLogDataModelDocument = R"RML(
<rml>
  <head></head>
  <body data-model="noveltea">
    <div id="text-log">
      <div id="text-log-empty" data-if="gameplay.text_log.entries.size == 0">No log entries</div>
      <div class="text-log-entry" data-for="entry : gameplay.text_log.entries"
           data-attr-data-sequence="entry.sequence" data-attr-data-kind="entry.kind">
        <span class="text-log-speaker" data-if="entry.has_speaker">{{ entry.speaker_id }}</span>
        <div class="text-log-body" data-rml="entry.body_rml"></div>
      </div>
    </div>
  </body>
</rml>
)RML";

constexpr const char* kAuthoredTitleDocument = R"(
<rml>
  <head></head>
  <body data-model="noveltea">
    <span id="project-title">{{ project.title }}</span>
    <span id="project-subtitle">{{ project.subtitle }}</span>
    <span id="project-start">{{ project.start_label }}</span>
    <span id="shell-status">{{ shell.status }}</span>
  </body>
</rml>
)";

constexpr const char* kAuthoredSettingsDocument = R"(
<rml>
  <head></head>
  <body>
    <div id="nt-settings-ui-scale-control"><span id="nt-settings-ui-scale"></span></div>
    <span id="nt-settings-ui-scale-minimum"></span>
    <span id="nt-settings-ui-scale-maximum"></span>
    <div id="nt-settings-text-scale-control"><span id="nt-settings-text-scale"></span></div>
    <span id="nt-settings-text-scale-minimum"></span>
    <span id="nt-settings-text-scale-maximum"></span>
    <span id="nt-shell-status"></span>
  </body>
</rml>
)";

constexpr const char* kAuthoredSaveDocument = R"RML(
<rml>
  <head></head>
  <body data-model="noveltea">
    <span id="nt-shell-status">{{ shell.status }}</span>
    <span id="nt-checkpoint-summary">{{ shell.checkpoint.summary }}</span>
    <div id="nt-save-slots">
      <section class="nt-save-slot" data-for="slot : shell.save_slots" data-if="slot.kind != 'autosave'">
        <h2>{{ slot.label }}</h2><p>{{ slot.detail }}</p>
        <img class="nt-save-thumbnail" data-if="slot.thumbnail_available" data-attr-src="slot.thumbnail_url"/>
        <p class="nt-save-thumbnail-missing" data-if="!slot.thumbnail_available">No thumbnail</p>
        <button data-event-click="shell_save_slot(slot.number)">Save</button>
      </section>
    </div>
  </body>
</rml>
)RML";

constexpr const char* kAuthoredLoadDocument = R"RML(
<rml>
  <head></head>
  <body data-model="noveltea">
    <span id="nt-shell-status">{{ shell.status }}</span>
    <span id="nt-checkpoint-summary">{{ shell.checkpoint.summary }}</span>
    <div id="nt-save-slots">
      <section class="nt-save-slot" data-for="slot : shell.save_slots">
        <h2>{{ slot.label }}</h2><p>{{ slot.detail }}</p>
        <img class="nt-save-thumbnail" data-if="slot.thumbnail_available" data-attr-src="slot.thumbnail_url"/>
        <p class="nt-save-thumbnail-missing" data-if="!slot.thumbnail_available">No thumbnail</p>
        <button data-if="slot.occupied" data-event-click="shell_load_slot(slot.kind, slot.number)">Load</button>
      </section>
    </div>
  </body>
</rml>
)RML";

constexpr const char* kAuthoredModalDocument = R"(
<rml>
  <head></head>
  <body>
    <span id="nt-shell-status"></span>
    <span id="nt-modal-prompt"></span>
  </body>
</rml>
)";

constexpr const char* kReplacementDocument = R"(
<rml>
  <head>
    <style>
      body { width: 640px; height: 360px; }
      button { width: 180px; height: 52px; }
    </style>
  </head>
  <body style="width: 640px; height: 360px;">
    <button id="action" tabindex="0" style="display: block; width: 180px; height: 52px;">
      Replacement action
    </button>
  </body>
</rml>
)";

constexpr const char* kMediaQueryDocument = R"(
<rml>
  <head>
    <style>
      body { width: 100%; height: 100%; }
      #probe { display: block; width: 100px; height: 10px; }
      @media (min-width: 1500px) {
        #probe { width: 200px; }
      }
    </style>
  </head>
  <body>
    <div id="probe"></div>
  </body>
</rml>
)";

constexpr const char* kDataModelDocument = R"RML(
<rml>
  <head>
    <style>
      body { width: 640px; height: 360px; }
      #binding-probe { display: block; }
      button { display: block; width: 160px; height: 32px; }
    </style>
  </head>
  <body>
    <span id="outside">{{ 10 }}</span>
    <section id="model-root" data-model="noveltea">
      <span id="inside">{{ 10 }}</span>
      <span id="project-title">{{ project.title }}</span>
      <span id="gameplay-mode">{{ gameplay.mode }}</span>
      <span id="shell-status">{{ shell.status }}</span>
      <div id="binding-probe"
           data-if="gameplay.available"
           data-class-available="gameplay.available"
           data-attr-data-mode="gameplay.mode"
           data-style-width="'37px'">probe</div>
      <div id="choices"><span class="model-choice" data-for="choice : gameplay.scene.choices">{{ choice.label }}</span></div>
      <button id="choose" data-event-click="ui_choose('scene', 'choice-enabled')">Choose</button>
      <button id="assign" data-event-click="project.title = 'Mutated'">Assign</button>
    </section>
  </body>
</rml>
)RML";

constexpr const char* kDataModelCallbackDocument = R"RML(
<rml>
  <head></head>
  <body data-model="noveltea">
    <button id="ui-continue" data-event-click="ui_continue()">Continue</button>
    <button id="ui-choose-scene" data-event-click="ui_choose('scene', 'scene-enabled')">Scene</button>
    <button id="ui-choose-dialogue" data-event-click="ui_choose('dialogue', 'dialogue-enabled')">Dialogue</button>
    <button id="ui-navigate-room" data-event-click="ui_navigate_room('exit-enabled')">Navigate</button>
    <button id="ui-toggle-interactable" data-event-click="ui_toggle_subject('interactable', 'key')">Interactable</button>
    <button id="ui-toggle-character" data-event-click="ui_toggle_subject('character', 'alice')">Character</button>
    <button id="ui-clear-selection" data-event-click="ui_clear_selection()">Clear</button>
    <button id="ui-invoke-interaction" data-event-click="ui_invoke_interaction('inspect')">Invoke</button>

    <button id="shell-start" data-event-click="shell_start()">Start</button>
    <button id="shell-pause" data-event-click="shell_pause()">Pause</button>
    <button id="shell-resume" data-event-click="shell_resume()">Resume</button>
    <button id="shell-open-settings" data-event-click="shell_open_settings()">Settings</button>
    <button id="shell-open-save" data-event-click="shell_open_save()">Save menu</button>
    <button id="shell-open-load" data-event-click="shell_open_load()">Load menu</button>
    <button id="shell-open-text-log" data-event-click="shell_open_text_log()">Text log</button>
    <button id="shell-open-debug" data-event-click="shell_open_debug()">Debug</button>
    <button id="shell-close" data-event-click="shell_close()">Close</button>
    <button id="shell-return-to-title" data-event-click="shell_return_to_title()">Title</button>
    <button id="shell-quit" data-event-click="shell_quit()">Quit</button>
    <button id="shell-save-slot" data-event-click="shell_save_slot(7)">Save slot</button>
    <button id="shell-load-manual" data-event-click="shell_load_slot('manual', 8)">Load slot</button>
    <button id="shell-load-autosave" data-event-click="shell_load_slot('autosave', 0)">Autosave</button>
    <button id="shell-set-ui-scale" data-event-click="shell_set_ui_scale(1.25)">UI scale</button>
    <button id="shell-set-text-scale" data-event-click="shell_set_text_scale(1.5)">Text scale</button>
    <button id="shell-confirm" data-event-click="shell_confirm()">Confirm</button>
    <button id="shell-cancel" data-event-click="shell_cancel()">Cancel</button>

    <button id="shell-save-missing" data-event-click="shell_save_slot()">Bad save</button>
    <button id="shell-save-invalid-type" data-event-click="shell_save_slot('bad')">Bad save type</button>
    <button id="shell-save-hidden" data-event-click="shell_save_slot(9)">Hidden save</button>
    <button id="shell-load-missing-number" data-event-click="shell_load_slot('autosave')">Bad load</button>
    <button id="shell-load-invalid-kind" data-event-click="shell_load_slot('unknown', 0)">Bad load kind</button>
    <button id="shell-load-hidden" data-event-click="shell_load_slot('manual', 9)">Hidden load</button>
    <button id="shell-load-empty" data-event-click="shell_load_slot('manual', 7)">Empty load</button>
  </body>
</rml>
)RML";

class RecordingRuntimeUiInputSink final : public noveltea::RuntimeUiInputSink {
public:
    [[nodiscard]] bool submit_gameplay_input(noveltea::core::RuntimeInputMessage input) override
    {
        ++gameplay_inputs;
        last_gameplay_input = std::move(input);
        return true;
    }

    [[nodiscard]] bool submit_shell_command(noveltea::core::RuntimeShellCommand command) override
    {
        ++shell_commands;
        last_shell_command = std::move(command);
        return true;
    }

    [[nodiscard]] bool dispatch_layout_event(noveltea::core::MountedLayoutOwner owner,
                                             const std::function<bool()>& dispatch) override
    {
        ++layout_events;
        last_layout_owner = owner;
        return dispatch && dispatch();
    }

    std::size_t gameplay_inputs = 0;
    std::size_t shell_commands = 0;
    std::size_t layout_events = 0;
    std::optional<noveltea::core::RuntimeInputMessage> last_gameplay_input;
    std::optional<noveltea::core::RuntimeShellCommand> last_shell_command;
    noveltea::core::MountedLayoutOwner last_layout_owner =
        noveltea::core::MountedLayoutOwner::Gameplay;
};

class RecordingPointerCoordinates final : public Rml::EventListener {
public:
    void ProcessEvent(Rml::Event& event) override
    {
        ++calls;
        x = event.GetParameter<int>("mouse_x", -1);
        y = event.GetParameter<int>("mouse_y", -1);
    }

    int calls = 0;
    int x = -1;
    int y = -1;
};

} // namespace

template<class T>
concept HasTypedRuntimeSessionBinding =
    requires(T& value) { value.bind_typed_runtime_session(nullptr); };

template<class T>
concept HasPresentationOperationHandlerBinding =
    requires(T& value) { value.bind_presentation_operation_handler(nullptr); };

template<class T>
concept HasRuntimePublicationApplication =
    requires(T& value, const noveltea::runtime::RuntimePublication& publication) {
        value.apply_runtime_publication(publication);
    };

template<class T>
concept HasRuntimeCapabilityBinding =
    requires(T& value, std::optional<noveltea::runtime::RuntimeCapabilitySet> capabilities) {
        value.bind_layout_event_capabilities(capabilities, capabilities);
    };

template<class T>
concept HasBorrowedDocumentAccess = requires(T& value) { value.document("runtime"); };

template<class T>
concept HasBorrowedElementAccess = requires(T& value) { value.element("runtime", "element"); };

template<class T>
concept HasGenericDataModelAccess = requires(T& value) {
    value.create_data_model("runtime");
    value.data_model("runtime");
};

template<class T>
concept HasPlaybackClick = requires { &T::playback_click; };

template<class T>
concept HasGenericDocumentLoading = requires(T& value) {
    value.load_document("document", "project:/document.rml", true);
    value.load_document_from_memory("document", "<rml></rml>", "preview://document.rml", true);
};

template<class T>
concept HasPreviewVirtualFiles = requires(T& value) {
    value.set_preview_virtual_file("preview://document.rml", "<rml></rml>");
    value.clear_preview_virtual_files();
};

template<class T>
concept HasConvenienceDocuments = requires(T& value) {
    value.load_title_document();
    value.load_runtime_document();
    value.load_pause_menu_document();
};

template<class T>
concept HasDirectRuntimeInputDispatch =
    requires(T& value, const noveltea::core::RuntimeInputMessage& input) {
        value.dispatch_typed_runtime_input(input);
    };

template<class T>
concept HasGenericEventListeners = requires(T& value, std::function<void()> callback) {
    value.add_event_listener("document", "element", "click", callback);
    value.remove_event_listener(1);
};

template<class T>
concept HasToolingConfiguration = requires(T& value, std::function<void()> callback) {
    value.set_rmlui_base_direct_compatibility(true);
    value.set_density(1.0f);
    value.bind_game_started_handler(callback);
};

template<class T>
concept HasDensityBypass = requires(noveltea::RuntimeUI& value) { T::set_density(value, 1.0f); };

template<class T>
concept HasBackendReset = requires(T& value) {
    { value.reset_backend() } -> std::same_as<bool>;
};

TEST_CASE("private RuntimeUI is a view and input adapter without runtime authority")
{
    STATIC_REQUIRE_FALSE(HasTypedRuntimeSessionBinding<noveltea::RuntimeUI>);
    STATIC_REQUIRE_FALSE(HasPresentationOperationHandlerBinding<noveltea::RuntimeUI>);
    STATIC_REQUIRE_FALSE(HasRuntimePublicationApplication<noveltea::RuntimeUI>);
    STATIC_REQUIRE_FALSE(HasRuntimeCapabilityBinding<noveltea::RuntimeUI>);
    STATIC_REQUIRE_FALSE(HasBorrowedDocumentAccess<noveltea::RuntimeUI>);
    STATIC_REQUIRE_FALSE(HasBorrowedElementAccess<noveltea::RuntimeUI>);
    STATIC_REQUIRE_FALSE(HasGenericDataModelAccess<noveltea::RuntimeUI>);
    STATIC_REQUIRE_FALSE(HasPlaybackClick<noveltea::RuntimeUI>);
    STATIC_REQUIRE_FALSE(HasGenericDocumentLoading<noveltea::RuntimeUI>);
    STATIC_REQUIRE_FALSE(HasPreviewVirtualFiles<noveltea::RuntimeUI>);
    STATIC_REQUIRE_FALSE(HasConvenienceDocuments<noveltea::RuntimeUI>);
    STATIC_REQUIRE_FALSE(HasDirectRuntimeInputDispatch<noveltea::RuntimeUI>);
    STATIC_REQUIRE_FALSE(HasGenericEventListeners<noveltea::RuntimeUI>);
    STATIC_REQUIRE_FALSE(HasToolingConfiguration<noveltea::RuntimeUI>);
    STATIC_REQUIRE_FALSE(HasDensityBypass<RuntimeUiFacadeAccess>);
    STATIC_REQUIRE(HasBackendReset<noveltea::RuntimeUI>);

    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    // RmlUi initializes each context with its internal root focused.
    // That sentinel is not a keyboard-capturing RuntimeUI element.
    CHECK_FALSE(fixture.runtime_ui().wants_keyboard_input());
}

TEST_CASE("RuntimeUI noveltea data model binds seeded state across authored lifecycle contexts")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    auto& ui = fixture.runtime_ui();

    const auto scene = noveltea::core::SceneId::create("scene");
    const auto step = noveltea::core::SceneStepId::create("step");
    const auto choice = noveltea::core::SceneChoiceOptionId::create("choice-enabled");
    REQUIRE(scene);
    REQUIRE(step);
    REQUIRE(choice);

    noveltea::RuntimeUiGameplayValues values;
    values.revision = 1;
    values.view.mode = "seeded-mode";
    values.view.scene = noveltea::core::SceneView{
        .scene = scene.value(),
        .choice = noveltea::core::SceneChoiceState{
            .scene = scene.value(),
            .step = step.value(),
            .options = {{.option = choice.value(), .label = "Enabled choice", .enabled = true}}}};
    auto prepared = ui.prepare_gameplay_ui_values(values);
    REQUIRE(prepared);
    ui.commit_gameplay_ui_values(std::move(*prepared.value_if()));
    ui.bind_title_document("Seeded Project", "Seeded subtitle", "Begin");
    noveltea::core::RuntimeShellViewState shell;
    shell.status = "Seeded shell";
    ui.apply_runtime_shell_view(shell);

    RecordingRuntimeUiInputSink input_sink;
    ui.bind_input_sink(&input_sink);
    REQUIRE(fixture.initialize());

    const noveltea::core::MountedLayoutPolicy primary_policy{
        .plane = noveltea::core::PresentationPlane::GameUi,
        .clock = noveltea::core::LayoutClockDomain::Gameplay,
        .input = noveltea::core::LayoutInputMode::Normal,
        .gameplay_pause = noveltea::core::GameplayPausePolicy::Continue,
        .visibility = noveltea::core::LayoutVisibility::Visible,
        .escape_dismissal = noveltea::core::EscapeDismissalPolicy::Ignore,
    };
    const noveltea::core::MountedLayoutPolicy secondary_policy{
        .plane = noveltea::core::PresentationPlane::MenuOverlay,
        .clock = noveltea::core::LayoutClockDomain::UnscaledPresentation,
        .input = noveltea::core::LayoutInputMode::BlockGameplay,
        .gameplay_pause = noveltea::core::GameplayPausePolicy::Continue,
        .visibility = noveltea::core::LayoutVisibility::Visible,
        .escape_dismissal = noveltea::core::EscapeDismissalPolicy::Ignore,
    };
    REQUIRE(ui.load_document_from_memory_for_layout(
        "model-primary", kDataModelDocument, "preview://model-primary.rml", true, primary_policy,
        17, noveltea::core::MountedLayoutOwner::Gameplay));
    REQUIRE(ui.load_document_from_memory_for_layout(
        "model-secondary", kDataModelDocument, "preview://model-secondary.rml", true,
        secondary_policy, 18, noveltea::core::MountedLayoutOwner::Gameplay));

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* primary = driver->document("model-primary");
    auto* secondary = driver->document("model-secondary");
    REQUIRE(primary);
    REQUIRE(secondary);
    REQUIRE(primary->GetContext());
    REQUIRE(secondary->GetContext());
    CHECK(primary->GetContext() != secondary->GetContext());
    primary->GetContext()->Update();
    secondary->GetContext()->Update();

    const auto check_model_document = [&](const char* id) {
        auto* outside = driver->element(id, "outside");
        auto* inside = driver->element(id, "inside");
        auto* title = driver->element(id, "project-title");
        auto* mode = driver->element(id, "gameplay-mode");
        auto* status = driver->element(id, "shell-status");
        auto* probe = driver->element(id, "binding-probe");
        REQUIRE(outside);
        REQUIRE(inside);
        REQUIRE(title);
        REQUIRE(mode);
        REQUIRE(status);
        REQUIRE(probe);
        CHECK(outside->GetInnerRML().find("{{ 10 }}") != std::string::npos);
        CHECK(inside->GetInnerRML() == "10");
        CHECK(title->GetInnerRML() == "Seeded Project");
        CHECK(mode->GetInnerRML() == "seeded-mode");
        CHECK(status->GetInnerRML() == "Seeded shell");
        CHECK(probe->IsClassSet("available"));
        CHECK(probe->GetAttribute<Rml::String>("data-mode", "") == "seeded-mode");
        CHECK(probe->GetClientWidth() == Catch::Approx(37.0f));
        Rml::ElementList choices;
        driver->document(id)->GetElementsByClassName(choices, "model-choice");
        CHECK(std::count_if(choices.begin(), choices.end(), [](const Rml::Element* element) {
                  return element && element->GetInnerRML() == "Enabled choice";
              }) == 1);
    };
    check_model_document("model-primary");
    check_model_document("model-secondary");

    auto* choose_button = driver->element("model-primary", "choose");
    REQUIRE(choose_button);
    REQUIRE(choose_button->DispatchEvent("click", Rml::Dictionary{}));
    CHECK(input_sink.gameplay_inputs == 1);
    REQUIRE(input_sink.last_gameplay_input);
    REQUIRE(input_sink.last_gameplay_input->holds<noveltea::core::SelectSceneChoiceInput>());
    CHECK(input_sink.last_gameplay_input->get<noveltea::core::SelectSceneChoiceInput>().option ==
          choice.value());

    values.revision = 2;
    values.view.scene->choice->options.front().enabled = false;
    REQUIRE(ui.apply_gameplay_ui_values(values));
    primary->GetContext()->Update();
    secondary->GetContext()->Update();
    REQUIRE(choose_button->DispatchEvent("click", Rml::Dictionary{}));
    CHECK(input_sink.gameplay_inputs == 1);

    auto* assign_button = driver->element("model-primary", "assign");
    REQUIRE(assign_button);
    REQUIRE(assign_button->DispatchEvent("click", Rml::Dictionary{}));
    primary->GetContext()->Update();
    CHECK(driver->element("model-primary", "project-title")->GetInnerRML() == "Seeded Project");

    ui.bind_title_document("Updated Project", "Updated subtitle", "Continue");
    shell.status = "Updated shell";
    ui.apply_runtime_shell_view(shell);
    primary->GetContext()->Update();
    secondary->GetContext()->Update();
    CHECK(driver->element("model-primary", "project-title")->GetInnerRML() == "Updated Project");
    CHECK(driver->element("model-secondary", "project-title")->GetInnerRML() == "Updated Project");
    CHECK(driver->element("model-primary", "shell-status")->GetInnerRML() == "Updated shell");
    CHECK(driver->element("model-secondary", "shell-status")->GetInnerRML() == "Updated shell");

    ui.clear_gameplay_ui_values();
    primary->GetContext()->Update();
    secondary->GetContext()->Update();
    REQUIRE(driver->element("model-primary", "binding-probe"));
    REQUIRE(driver->element("model-secondary", "binding-probe"));
    CHECK_FALSE(driver->element("model-primary", "binding-probe")->IsVisible());
    CHECK_FALSE(driver->element("model-secondary", "binding-probe")->IsVisible());
}

TEST_CASE("RuntimeUI noveltea model callbacks preserve the Lua action paths and reject malformed "
          "slot arguments")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    auto& ui = fixture.runtime_ui();
    RecordingRuntimeUiInputSink input_sink;
    REQUIRE(fixture.initialize());
    ui.bind_input_sink(&input_sink);

    noveltea::core::RuntimeShellViewState shell_view;
    shell_view.slots = {
        {.slot = noveltea::core::TypedSaveSlotId::autosave(), .occupied = true},
        {.slot = noveltea::core::TypedSaveSlotId::manual(7), .occupied = false},
        {.slot = noveltea::core::TypedSaveSlotId::manual(8), .occupied = true},
    };
    ui.apply_runtime_shell_view(shell_view);

    const auto scene = noveltea::core::SceneId::create("scene");
    const auto step = noveltea::core::SceneStepId::create("step");
    const auto scene_choice = noveltea::core::SceneChoiceOptionId::create("scene-enabled");
    const auto dialogue = noveltea::core::DialogueId::create("dialogue");
    const auto block = noveltea::core::DialogueBlockId::create("block");
    const auto dialogue_choice = noveltea::core::DialogueEdgeId::create("dialogue-enabled");
    const auto room = noveltea::core::RoomId::create("room");
    const auto target = noveltea::core::RoomId::create("target");
    const auto exit = noveltea::core::RoomExitId::create("exit-enabled");
    const auto placement = noveltea::core::RoomPlacementId::create("placement");
    const auto interactable = noveltea::core::InteractableInstanceId::create("key");
    const auto character = noveltea::core::CharacterId::create("alice");
    const auto verb = noveltea::core::VerbId::create("inspect");
    const auto target_slot = noveltea::core::VerbSlotId::create("target");
    REQUIRE(scene);
    REQUIRE(step);
    REQUIRE(scene_choice);
    REQUIRE(dialogue);
    REQUIRE(block);
    REQUIRE(dialogue_choice);
    REQUIRE(room);
    REQUIRE(target);
    REQUIRE(exit);
    REQUIRE(placement);
    REQUIRE(interactable);
    REQUIRE(character);
    REQUIRE(verb);
    REQUIRE(target_slot);

    noveltea::RuntimeUiGameplayValues values;
    values.revision = 1;
    values.startup_context =
        noveltea::core::PersistableValue{noveltea::core::PersistableValue::Object{
            {"scenario", noveltea::core::PersistableValue{std::string("rooms")}},
            {"nested", noveltea::core::PersistableValue{noveltea::core::PersistableValue::Array{
                           noveltea::core::PersistableValue{std::int64_t{7}},
                           noveltea::core::PersistableValue{std::monostate{}}}}}}};
    values.view.can_continue = true;
    values.view.scene =
        noveltea::core::SceneView{.scene = scene.value(),
                                  .choice = noveltea::core::SceneChoiceState{
                                      .scene = scene.value(),
                                      .step = step.value(),
                                      .options = {{scene_choice.value(), "Scene", true}}}};
    values.view.dialogue = noveltea::core::DialogueView{
        .frame = std::bit_cast<noveltea::core::FlowFrameId>(std::uint64_t{1}),
        .dialogue = dialogue.value(),
        .choice = noveltea::core::DialogueChoiceState{
            .dialogue = dialogue.value(),
            .block = block.value(),
            .options = {{dialogue_choice.value(), "Dialogue", true}}}};
    values.view.room = noveltea::core::RoomView{
        .room = room.value(),
        .placements = {{.placement = placement.value(),
                        .occupants = {{.subject =
                                           noveltea::core::compiled::InteractableInteractionSubject{
                                               interactable.value()},
                                       .enabled = true,
                                       .visible = true},
                                      {.subject =
                                           noveltea::core::compiled::CharacterInteractionSubject{
                                               character.value()},
                                       .enabled = true,
                                       .visible = true}}}},
        .exits = {{exit.value(), target.value(), noveltea::core::compiled::RoomExitDirection::North,
                   "North", true}},
        .controls = {{verb.value(), "Inspect", {target_slot.value()}, true}}};
    REQUIRE(ui.apply_gameplay_ui_values(values));
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "model-callbacks", kDataModelCallbackDocument, "preview://model-callbacks.rml", true));
    ui.begin_frame(noveltea::core::RuntimeClockUpdate{});

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    const auto dispatch = [&](const char* id) {
        auto* button = driver->element("model-callbacks", id);
        REQUIRE(button);
        REQUIRE(button->DispatchEvent("click", Rml::Dictionary{}));
    };
    const auto expect_gameplay_parity = [&](const char* id, const char* lua_script) {
        const auto before = input_sink.gameplay_inputs;
        input_sink.last_gameplay_input.reset();
        dispatch(id);
        CHECK(input_sink.gameplay_inputs == before + 1);
        REQUIRE(input_sink.last_gameplay_input);
        const auto model_input = *input_sink.last_gameplay_input;
        input_sink.last_gameplay_input.reset();
        REQUIRE(luaL_dostring(fixture.lua_state(), lua_script) == LUA_OK);
        CHECK(input_sink.gameplay_inputs == before + 2);
        REQUIRE(input_sink.last_gameplay_input);
        CHECK(*input_sink.last_gameplay_input == model_input);
    };
    const auto expect_shell_parity = [&](const char* id, const char* lua_script) {
        const auto before = input_sink.shell_commands;
        input_sink.last_shell_command.reset();
        dispatch(id);
        CHECK(input_sink.shell_commands == before + 1);
        REQUIRE(input_sink.last_shell_command);
        const auto model_command = *input_sink.last_shell_command;
        input_sink.last_shell_command.reset();
        REQUIRE(luaL_dostring(fixture.lua_state(), lua_script) == LUA_OK);
        CHECK(input_sink.shell_commands == before + 2);
        REQUIRE(input_sink.last_shell_command);
        CHECK(*input_sink.last_shell_command == model_command);
    };

    expect_gameplay_parity("ui-continue", "assert(Game.ui.continue())");
    expect_gameplay_parity("ui-choose-scene", "assert(Game.ui.choose_scene('scene-enabled'))");
    expect_gameplay_parity("ui-choose-dialogue",
                           "assert(Game.ui.choose_dialogue('dialogue-enabled'))");
    expect_gameplay_parity("ui-navigate-room", "assert(Game.ui.navigate_room('exit-enabled'))");
    expect_gameplay_parity("ui-toggle-interactable", "assert(Game.ui.toggle_interactable('key'))");
    expect_gameplay_parity("ui-toggle-character", "assert(Game.ui.toggle_character('alice'))");
    expect_gameplay_parity("ui-clear-selection", "assert(Game.ui.clear_selection())");
    expect_gameplay_parity("ui-invoke-interaction",
                           "assert(Game.ui.invoke_interaction('inspect'))");

    expect_shell_parity("shell-start", "assert(Game.start())");
    expect_shell_parity("shell-pause", "assert(Game.shell.pause())");
    expect_shell_parity("shell-resume", "assert(Game.shell.resume())");
    expect_shell_parity("shell-open-settings", "assert(Game.shell.open_settings())");
    expect_shell_parity("shell-open-save", "assert(Game.shell.open_save())");
    expect_shell_parity("shell-open-load", "assert(Game.shell.open_load())");
    expect_shell_parity("shell-open-text-log", "assert(Game.shell.open_text_log())");
    expect_shell_parity("shell-open-debug", "assert(Game.shell.open_debug())");
    expect_shell_parity("shell-close", "assert(Game.shell.close())");
    expect_shell_parity("shell-return-to-title", "assert(Game.shell.return_to_title())");
    expect_shell_parity("shell-quit", "assert(Game.shell.quit())");
    expect_shell_parity("shell-save-slot", "assert(Game.shell.save(7))");
    expect_shell_parity("shell-load-manual", "assert(Game.shell.load(8))");
    expect_shell_parity("shell-load-autosave", "assert(Game.shell.load_autosave())");
    expect_shell_parity("shell-set-ui-scale", "assert(Game.shell.set_ui_scale(1.25))");
    expect_shell_parity("shell-set-text-scale", "assert(Game.shell.set_text_scale(1.5))");
    expect_shell_parity("shell-confirm", "assert(Game.shell.confirm())");
    expect_shell_parity("shell-cancel", "assert(Game.shell.cancel())");

    REQUIRE(luaL_dostring(fixture.lua_state(),
                          "local c=Game.startup_context(); assert(c.scenario == 'rooms' and "
                          "c.nested[1] == 7 and c.nested[2] == Data.null); c.scenario='changed'; "
                          "assert(Game.startup_context().scenario == 'rooms')") == LUA_OK);
    const auto gameplay_before_restart = input_sink.gameplay_inputs;
    input_sink.last_gameplay_input.reset();
    REQUIRE(
        luaL_dostring(fixture.lua_state(),
                      "assert(Game.restart({scenario='dialogue', nested={1, Data.null}}, true))") ==
        LUA_OK);
    CHECK(input_sink.gameplay_inputs == gameplay_before_restart + 1);
    REQUIRE(input_sink.last_gameplay_input);
    const auto* restart =
        input_sink.last_gameplay_input->get_if<noveltea::core::ResetRuntimeInput>();
    REQUIRE(restart != nullptr);
    CHECK(restart->show_title);
    const noveltea::core::PersistableValue expected_restart_context{
        noveltea::core::PersistableValue::Object{
            {"nested", noveltea::core::PersistableValue{noveltea::core::PersistableValue::Array{
                           noveltea::core::PersistableValue{std::int64_t{1}},
                           noveltea::core::PersistableValue{std::monostate{}}}}},
            {"scenario", noveltea::core::PersistableValue{std::string("dialogue")}}}};
    CHECK(restart->startup_context == expected_restart_context);

    const auto shell_commands_before_invalid = input_sink.shell_commands;
    dispatch("shell-save-missing");
    dispatch("shell-save-invalid-type");
    dispatch("shell-save-hidden");
    dispatch("shell-load-missing-number");
    dispatch("shell-load-invalid-kind");
    dispatch("shell-load-hidden");
    dispatch("shell-load-empty");
    REQUIRE(luaL_dostring(fixture.lua_state(), "assert(not Game.shell.save(9))") == LUA_OK);
    REQUIRE(luaL_dostring(fixture.lua_state(), "assert(not Game.shell.load(9))") == LUA_OK);
    REQUIRE(luaL_dostring(fixture.lua_state(), "assert(not Game.shell.load(7))") == LUA_OK);
    CHECK(input_sink.shell_commands == shell_commands_before_invalid);
}

TEST_CASE("RuntimeUI Mount Context remains available to focused environments created before input "
          "binding")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();

    auto environment = fixture.scripts().create_environment();
    REQUIRE(environment);

    RecordingRuntimeUiInputSink input_sink;
    ui.bind_input_sink(&input_sink);

    const auto instance = noveltea::core::ScopedLayoutInstanceId::create("focused-stateful");
    REQUIRE(instance);
    const auto key = noveltea::core::MountedLayoutPresentationKey{
        noveltea::core::ScopedLayoutMountKey{instance.value()}};
    const auto owner = noveltea::core::PresentationOwner{noveltea::core::SessionPresentationOwner{
        noveltea::core::PresentationSessionId::from_number(1)}};
    const noveltea::core::LayoutStateShape count_shape{
        .type = noveltea::core::LayoutStateShapeType::Integer,
        .nullable = false,
        .default_value = std::nullopt,
        .items = {},
        .fields = {}};
    const noveltea::core::LayoutStateShape state_shape{
        .type = noveltea::core::LayoutStateShapeType::Object,
        .nullable = false,
        .default_value = noveltea::core::PersistableValue{noveltea::core::PersistableValue::Object{
            {"saved_count", noveltea::core::PersistableValue{std::int64_t{0}}}}},
        .items = {},
        .fields = {noveltea::core::LayoutStateObjectField{
            .id = "saved_count", .required = true, .shape = {count_shape}}}};
    ui.set_layout_mount_context(
        "focused-state-doc",
        noveltea::RuntimeUiLayoutMountContext{
            owner,
            key,
            noveltea::core::LayoutMountOccurrenceId::from_number(1),
            {},
            {},
            state_shape,
            {{noveltea::core::LayoutStateScope::Session,
              noveltea::core::PersistableValue{noveltea::core::PersistableValue::Object{
                  {"saved_count", noveltea::core::PersistableValue{std::int64_t{0}}}}}}}});

    auto activation = fixture.scripts().activate_environment(*environment.value_if());
    REQUIRE(activation);
    REQUIRE(luaL_dostring(fixture.lua_state(),
                          "local m=assert(Game.mount_context('focused-state-doc')); "
                          "local s=assert(m:state('session')); assert(s.saved_count==0); "
                          "assert(m:commit_state('session', {saved_count=1}))") == LUA_OK);
    CHECK(input_sink.gameplay_inputs == 1);
}

TEST_CASE("RuntimeUI Layout Slot Lua conversion accepts only declared persistable trees")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    auto& ui = fixture.runtime_ui();
    RecordingRuntimeUiInputSink input_sink;
    REQUIRE(fixture.initialize());
    ui.bind_input_sink(&input_sink);

    const auto instance = noveltea::core::ScopedLayoutInstanceId::create("stateful");
    REQUIRE(instance);
    const auto key = noveltea::core::MountedLayoutPresentationKey{
        noveltea::core::ScopedLayoutMountKey{instance.value()}};
    const auto owner = noveltea::core::PresentationOwner{noveltea::core::SessionPresentationOwner{
        noveltea::core::PresentationSessionId::from_number(1)}};

    noveltea::core::LayoutStateShape nested_array{
        .type = noveltea::core::LayoutStateShapeType::Array,
        .nullable = false,
        .default_value = std::nullopt,
        .items = {noveltea::core::LayoutStateShape{
            .type = noveltea::core::LayoutStateShapeType::Array,
            .nullable = false,
            .default_value = std::nullopt,
            .items = {noveltea::core::LayoutStateShape{
                .type = noveltea::core::LayoutStateShapeType::String,
                .nullable = true,
                .default_value = std::nullopt,
                .items = {},
                .fields = {}}},
            .fields = {}}},
        .fields = {}};
    ui.set_layout_mount_context(
        "state-doc",
        noveltea::RuntimeUiLayoutMountContext{
            owner,
            key,
            noveltea::core::LayoutMountOccurrenceId::from_number(7),
            {},
            {},
            nested_array,
            {{noveltea::core::LayoutStateScope::Session,
              noveltea::core::PersistableValue{noveltea::core::PersistableValue::Array{
                  noveltea::core::PersistableValue{noveltea::core::PersistableValue::Array{
                      noveltea::core::PersistableValue{std::monostate{}},
                      noveltea::core::PersistableValue{std::string("saved")}}}}}}}});

    REQUIRE(luaL_dostring(fixture.lua_state(),
                          "local m=assert(Game.mount_context('state-doc')); "
                          "local s=assert(m:state('session')); assert(s[1][1]==m.null); "
                          "assert(s[1][2]=='saved'); "
                          "assert(m:commit_state('session', {{m.null, 'ok'}}))") == LUA_OK);
    REQUIRE(input_sink.gameplay_inputs == 1);
    REQUIRE(input_sink.last_gameplay_input);
    CHECK(input_sink.last_gameplay_input->holds<noveltea::core::CommitLayoutStateInput>());

    const auto accepted = input_sink.gameplay_inputs;
    REQUIRE(
        luaL_dostring(
            fixture.lua_state(),
            "local m=Game.mount_context('state-doc'); "
            "local sparse={[1]={'a'},[3]={'b'}}; assert(not m:commit_state('session', sparse)); "
            "local mixed={{'a'}}; mixed.x={'b'}; assert(not m:commit_state('session', mixed)); "
            "local cycle={}; cycle[1]=cycle; assert(not m:commit_state('session', cycle)); "
            "local meta=setmetatable({{'a'}}, {}); assert(not m:commit_state('session', meta)); "
            "assert(not m:commit_state('session', function() end)); "
            "assert(not m:commit_state('session', coroutine.create(function() end)))") == LUA_OK);
    CHECK(input_sink.gameplay_inputs == accepted);

    noveltea::core::LayoutStateShape object_shape{
        .type = noveltea::core::LayoutStateShapeType::Object,
        .nullable = false,
        .default_value = std::nullopt,
        .items = {},
        .fields = {
            {noveltea::core::LayoutStateObjectField{
                .id = "a",
                .required = true,
                .shape = {noveltea::core::LayoutStateShape{
                    .type = noveltea::core::LayoutStateShapeType::String,
                    .nullable = false,
                    .default_value = std::nullopt,
                    .items = {},
                    .fields = {}}}}},
            {noveltea::core::LayoutStateObjectField{
                .id = "z",
                .required = true,
                .shape = {noveltea::core::LayoutStateShape{
                    .type = noveltea::core::LayoutStateShapeType::String,
                    .nullable = false,
                    .default_value = std::nullopt,
                    .items = {},
                    .fields = {}}}}},
        }};
    ui.set_layout_mount_context("state-doc",
                                noveltea::RuntimeUiLayoutMountContext{
                                    owner,
                                    key,
                                    noveltea::core::LayoutMountOccurrenceId::from_number(7),
                                    {},
                                    {},
                                    object_shape,
                                    {}});
    input_sink.last_gameplay_input.reset();
    REQUIRE(luaL_dostring(fixture.lua_state(),
                          "local m=Game.mount_context('state-doc'); "
                          "local value={}; value.z='last'; value.a='first'; "
                          "assert(m:commit_state('session', value))") == LUA_OK);
    REQUIRE(input_sink.last_gameplay_input);
    const auto& canonical_commit =
        input_sink.last_gameplay_input->get<noveltea::core::CommitLayoutStateInput>();
    const auto& canonical_object =
        std::get<noveltea::core::PersistableValue::Object>(canonical_commit.value.value);
    REQUIRE(canonical_object.size() == 2);
    CHECK(canonical_object[0].first == "a");
    CHECK(canonical_object[1].first == "z");

    const auto accepted_after_object = input_sink.gameplay_inputs;
    noveltea::core::LayoutStateShape number_shape{.type =
                                                      noveltea::core::LayoutStateShapeType::Number,
                                                  .nullable = false,
                                                  .default_value = std::nullopt,
                                                  .items = {},
                                                  .fields = {}};
    ui.set_layout_mount_context("state-doc",
                                noveltea::RuntimeUiLayoutMountContext{
                                    owner,
                                    key,
                                    noveltea::core::LayoutMountOccurrenceId::from_number(7),
                                    {},
                                    {},
                                    number_shape,
                                    {}});
    REQUIRE(luaL_dostring(fixture.lua_state(),
                          "local m=Game.mount_context('state-doc'); "
                          "assert(not m:commit_state('session', math.huge)); "
                          "assert(not m:commit_state('session', 0/0))") == LUA_OK);
    CHECK(input_sink.gameplay_inputs == accepted_after_object);

    input_sink.last_gameplay_input.reset();
    REQUIRE(luaL_dostring(fixture.lua_state(), "local m=assert(Game.mount_context('state-doc')); "
                                               "assert(m:present_child('details'))") == LUA_OK);
    REQUIRE(input_sink.last_gameplay_input);
    const auto* child =
        input_sink.last_gameplay_input->get_if<noveltea::core::PresentContextualLayoutInput>();
    REQUIRE(child != nullptr);
    CHECK(child->layout.text() == "details");
    CHECK(child->presentation_parent.owner == owner);
    CHECK(child->presentation_parent.key == key);
    CHECK(child->presentation_parent.occurrence ==
          noveltea::core::LayoutMountOccurrenceId::from_number(7));
}

TEST_CASE("RuntimeUI exposes the active Layout Mount Context during document show lifecycle")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    RecordingRuntimeUiInputSink input_sink;
    ui.bind_input_sink(&input_sink);

    REQUIRE(luaL_dostring(fixture.lua_state(), R"LUA(
function layout_show_state(event, element, document)
    local mount = Game.mount_context()
    local value = document:GetElementById('state-value')
    if not mount then
        value.inner_rml = 'missing'
        return
    end
    local state = mount:state('session')
    value.inner_rml = state and tostring(state.saved_count) or 'missing'
end
)LUA") == LUA_OK);

    const std::string kDocument = R"RML(
<rml>
<head><title>Layout Show State</title></head>
<body onshow="layout_show_state(event, element, document)">
  <div id="state-value">unset</div>
</body>
</rml>
)RML";
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "layout-show-state", kDocument, "preview://layout-show-state.rml", false));

    const auto instance = noveltea::core::ScopedLayoutInstanceId::create("show-state");
    REQUIRE(instance);
    const auto key = noveltea::core::MountedLayoutPresentationKey{
        noveltea::core::ScopedLayoutMountKey{instance.value()}};
    const auto owner = noveltea::core::PresentationOwner{noveltea::core::SessionPresentationOwner{
        noveltea::core::PresentationSessionId::from_number(1)}};
    const noveltea::core::LayoutStateShape count_shape{
        .type = noveltea::core::LayoutStateShapeType::Integer,
        .nullable = false,
        .default_value = std::nullopt,
        .items = {},
        .fields = {}};
    noveltea::core::LayoutStateShape state_shape{
        .type = noveltea::core::LayoutStateShapeType::Object,
        .nullable = false,
        .default_value = noveltea::core::PersistableValue{noveltea::core::PersistableValue::Object{
            {"saved_count", noveltea::core::PersistableValue{std::int64_t{0}}}}},
        .items = {},
        .fields = {noveltea::core::LayoutStateObjectField{
            .id = "saved_count", .required = true, .shape = {count_shape}}}};
    ui.set_layout_mount_context(
        "layout-show-state",
        noveltea::RuntimeUiLayoutMountContext{
            owner,
            key,
            noveltea::core::LayoutMountOccurrenceId::from_number(3),
            {},
            {},
            state_shape,
            {{noveltea::core::LayoutStateScope::Session,
              noveltea::core::PersistableValue{noveltea::core::PersistableValue::Object{
                  {"saved_count", noveltea::core::PersistableValue{std::int64_t{7}}}}}}}});

    REQUIRE(ui.show_document("layout-show-state"));
    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver != nullptr);
    auto* value = driver->element("layout-show-state", "state-value");
    REQUIRE(value != nullptr);
    CHECK(value->GetInnerRML() == "7");
}

TEST_CASE("RuntimeUI keeps two copies of a HUD Layout apart and sends events only while connected")
{
    using Value = noveltea::core::PersistableValue;
    using Object = Value::Object;
    using Occurrence = noveltea::core::LayoutMountOccurrenceId;
    struct StageEventSink final : noveltea::RuntimeUiInputSink {
        bool submit_gameplay_input(noveltea::core::RuntimeInputMessage) override { return false; }
        bool submit_shell_command(noveltea::core::RuntimeShellCommand) override { return false; }
        bool dispatch_layout_event(noveltea::core::MountedLayoutOwner,
                                   const std::function<bool()>& dispatch) override
        {
            return dispatch();
        }
        noveltea::core::Result<void, noveltea::core::Diagnostics>
        submit_stage_event(Occurrence sender, std::string name, Value payload) override
        {
            events.emplace_back(sender, std::move(name), std::move(payload));
            return noveltea::core::Result<void, noveltea::core::Diagnostics>::success();
        }
        std::vector<std::tuple<Occurrence, std::string, Value>> events;
    } sink;
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    ui.bind_input_sink(&sink);
    const std::string kDocument = R"RML(<rml><head><title>HUD</title></head>
<body><div data-model="noveltea"><span id="label">{{ hud.label }}</span>
<span id="on" data-class-on="hud_connected">x</span></div></body></rml>)RML";
    const Value defaults{Object{{"label", Value{std::string("none")}}}};
    const auto owner = noveltea::core::PresentationOwner{noveltea::core::SessionPresentationOwner{
        noveltea::core::PresentationSessionId::from_number(1)}};
    const auto mount = [&](const std::string& id, std::uint64_t occurrence) {
        noveltea::RuntimeUiLayoutMountContext context{
            owner,
            noveltea::core::ScopedLayoutMountKey{
                noveltea::core::ScopedLayoutInstanceId::create(id).value()},
            Occurrence::from_number(occurrence)};
        context.hud_values = defaults;
        ui.set_layout_mount_context(id, std::move(context));
    };
    std::uint32_t group = 0;
    for (const std::string id : {"hud-a", "hud-b"}) {
        REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, id, kDocument,
                                                                 "preview://" + id + ".rml", true));
        REQUIRE(ui.apply_layout_policy(id, {}, 0, noveltea::core::MountedLayoutOwner::Gameplay, {},
                                       ++group));
        mount(id, group);
        REQUIRE(ui.show_document(id));
    }
    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    const auto shown = [&](const std::string& id) {
        driver->document(id)->GetContext()->Update();
        return std::string(driver->element(id, "label")->GetInnerRML()) +
               (driver->element(id, "on")->IsClassSet("on") ? ":on" : ":off");
    };
    const auto run = [&](const std::string& id, const std::string& source) {
        return ui.with_layout_invocation(id, [&] {
            require_lua(fixture.lua_state(), source.c_str());
            return true;
        });
    };
    CHECK(shown("hud-a") == "none:off");
    CHECK(shown("hud-b") == "none:off");

    const Value live{Object{{"label", Value{std::string("north")}}}};
    const std::array first{noveltea::RuntimeUiHudPublication{Occurrence::from_number(1), &live}};
    ui.publish_layout_huds(first);
    CHECK(shown("hud-a") == "north:on");
    CHECK(shown("hud-b") == "none:off");
    // Republishing the Mount itself keeps the live values.
    mount("hud-a", 1);
    CHECK(shown("hud-a") == "north:on");

    REQUIRE(run("hud-a", "assert(Game.mount_context():hud_connected()); "
                         "assert(Game.ui.send_stage_event('ping', {value = 3, list = {1, 2}})); "
                         "assert(Game.ui.send_stage_event('pong'))"));
    REQUIRE(run("hud-b", "assert(not Game.mount_context():hud_connected()); "
                         "assert(not Game.ui.send_stage_event('ping', {}))"));
    require_lua(fixture.lua_state(), "assert(not Game.ui.send_stage_event('ping', {}))");
    REQUIRE(sink.events.size() == 2);
    CHECK(std::get<0>(sink.events[0]) == Occurrence::from_number(1));
    CHECK(std::get<1>(sink.events[0]) == "ping");
    CHECK(
        std::get<2>(sink.events[0]) ==
        Value{Object{{"list", Value{Value::Array{Value{std::int64_t{1}}, Value{std::int64_t{2}}}}},
                     {"value", Value{std::int64_t{3}}}}});
    CHECK(std::get<2>(sink.events[1]) == Value{Object{}});

    // A replacement starts disconnected with the contract defaults.
    mount("hud-a", 9);
    CHECK(shown("hud-a") == "none:off");
    mount("hud-a", 1);
    CHECK(shown("hud-a") == "north:on");
    ui.publish_layout_huds({});
    CHECK(shown("hud-a") == "none:off");
}

TEST_CASE("RuntimeUI keeps ambient documents alive but inert while a Stage Activity runs")
{
    using namespace noveltea;
    using Suppression = presentation::LayoutModalSuppression;
    test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    RecordingRuntimeUiInputSink sink;
    ui.bind_input_sink(&sink);
    bool active = false;
    ui.bind_stage_activity_state([&] { return active; });
    const std::string rml = R"RML(<rml><head><style>
        body { width: 100%; height: 100%; }
        #action { position: absolute; left: 0; top: 0; width: 100%; height: 100%; cursor: pointer; }
    </style></head><body data-model="noveltea">
        <span id="bounds">{{ activity_bounds.available }}:{{ activity_bounds.x }}:{{ activity_bounds.y }}:{{ activity_bounds.width }}:{{ activity_bounds.height }}</span>
        <input id="action" type="text"/></body></rml>)RML";
    const auto owner = core::PresentationOwner{
        core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)}};
    std::uint32_t group = 0;
    for (const std::string id : {"ambient", "overlay"}) {
        REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, id, rml,
                                                                 "preview://" + id + ".rml", true));
        REQUIRE(ui.apply_layout_policy(id, {}, 0, core::MountedLayoutOwner::Gameplay, {}, ++group));
        RuntimeUiLayoutMountContext context{
            owner, core::ScopedLayoutMountKey{core::ScopedLayoutInstanceId::create(id).value()},
            core::LayoutMountOccurrenceId::from_number(group)};
        if (id == "overlay")
            context.activity_bounds = core::compiled::NormalizedRect{0.25, 0.125, 0.5, 0.75};
        ui.set_layout_mount_context(id, std::move(context));
        REQUIRE(ui.show_document(id));
    }
    auto* driver = ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    const auto run = [&](const std::string& id, const std::string& source) {
        return ui.with_layout_invocation(id, [&] {
            require_lua(fixture.lua_state(), source.c_str());
            return true;
        });
    };
    const auto bounds = [&](const char* id) {
        driver->document(id)->GetContext()->Update();
        return std::string(driver->element(id, "bounds")->GetInnerRML());
    };
    CHECK(bounds("overlay") == "1:0.25:0.125:0.5:0.75");
    CHECK(bounds("ambient") == "0:0:0:1:1");
    REQUIRE(run("overlay", "local b = Game.mount_context():activity_bounds(); "
                           "assert(b.x == 0.25 and b.y == 0.125 and b.width == 0.5 and "
                           "b.height == 0.75)"));
    REQUIRE(run("ambient", "assert(Game.mount_context():activity_bounds() == nil)"));

    int lifecycle = 0;
    for (const char* event : {"show", "hide", "unload"})
        REQUIRE(RuntimeUiFacadeAccess::add_event_listener(ui, "ambient", "", event,
                                                          [&] { ++lifecycle; }));
    auto* document = driver->document("ambient");
    driver->element("ambient", "action")->SetAttribute("value", "kept");
    REQUIRE(driver->element("ambient", "action")->Focus());
    REQUIRE(ui.hide_document("overlay"));
    document->GetContext()->Update();
    CHECK(ui.wants_keyboard_input());

    active = true;
    for (const auto policy : {Suppression::DisplayOnly, Suppression::Hidden}) {
        ui.set_document_modal_suppression("ambient", policy);
        CHECK(driver->document("ambient")->IsVisible() == (policy == Suppression::DisplayOnly));
        CHECK_FALSE(ui.wants_keyboard_input());
        CHECK_FALSE(ui.wants_pointer_input());
    }
    // The bindings every Layout can reach may not change gameplay, whatever Lua path is used.
    for (const char* id : {"ambient", "overlay"}) {
        REQUIRE(run(id, "assert(not Game.shell.pause())"));
        REQUIRE(run(id, "assert(not Game.mount_context():dismiss())"));
    }
    CHECK(sink.gameplay_inputs == 0);
    CHECK(sink.shell_commands == 0);
    ui.set_document_modal_suppression("ambient", Suppression::None);
    active = false;
    REQUIRE(run("ambient", "assert(Game.shell.pause())"));
    CHECK(sink.shell_commands == 1);
    CHECK(driver->document("ambient") == document);
    CHECK(document->IsVisible());
    CHECK(driver->element("ambient", "action")->GetAttribute<Rml::String>("value", "") == "kept");
    CHECK(ui.wants_keyboard_input());
    CHECK(lifecycle == 0);

    // A document unloaded while suppressed must not leave its context dead for the next one.
    ui.set_document_modal_suppression("ambient", Suppression::DisplayOnly);
    REQUIRE(ui.unload_document("ambient"));
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, "next", rml, "preview://next.rml",
                                                             true));
    REQUIRE(ui.apply_layout_policy("next", {}, 0, core::MountedLayoutOwner::Gameplay, {}, 1));
    REQUIRE(ui.show_document("next"));
    ui.set_document_modal_suppression("next", Suppression::None);
    REQUIRE(driver->element("next", "action")->Focus());
    driver->document("next")->GetContext()->Update();
    CHECK(ui.wants_keyboard_input());
    // A button that hides its own panel keeps RmlUi focus but not the keyboard.
    driver->element("next", "action")->SetProperty("display", "none");
    driver->document("next")->GetContext()->Update();
    CHECK_FALSE(ui.wants_keyboard_input());
}

TEST_CASE("RuntimeUI position hints derive activation advice from Trigger Context")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    RecordingRuntimeUiInputSink input_sink;
    ui.bind_input_sink(&input_sink);
    const std::string kDocument = R"RML(
<rml>
<head><title>Position Hint</title></head>
<body></body>
</rml>
)RML";
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, "position-hint-doc", kDocument,
                                                             "preview://position-hint.rml", true));

    const auto instance = noveltea::core::ScopedLayoutInstanceId::create("position-hint");
    REQUIRE(instance);
    const auto key = noveltea::core::MountedLayoutPresentationKey{
        noveltea::core::ScopedLayoutMountKey{instance.value()}};
    const auto owner = noveltea::core::PresentationOwner{noveltea::core::SessionPresentationOwner{
        noveltea::core::PresentationSessionId::from_number(1)}};
    const auto occurrence = noveltea::core::LayoutMountOccurrenceId::from_number(3);
    const auto set_context = [&](std::optional<noveltea::core::TriggerContext> trigger) {
        ui.set_layout_mount_context(
            "position-hint-doc",
            noveltea::RuntimeUiLayoutMountContext{
                owner, key, occurrence, {}, {}, std::nullopt, {}, {}, 1.0, std::move(trigger)});
    };

    set_context(noveltea::core::TriggerContext{.pointer = noveltea::core::TriggerPoint{0.25, 0.75},
                                               .source_bounds = std::nullopt});
    require_lua(fixture.lua_state(),
                "local m=assert(Game.mount_context('position-hint-doc')); "
                "local h=assert(m:position_hint()); local t=assert(m:trigger()); "
                "assert(h.x==t.pointer.x and h.y==t.pointer.y)");

    set_context(noveltea::core::TriggerContext{
        .pointer = std::nullopt, .source_bounds = noveltea::core::TriggerRect{0.2, 0.3, 0.4, 0.2}});
    require_lua(fixture.lua_state(),
                "local m=assert(Game.mount_context('position-hint-doc')); "
                "local h=assert(m:position_hint()); local t=assert(m:trigger()); "
                "assert(h.x==t.source_bounds.x+t.source_bounds.width*0.5); "
                "assert(h.y==t.source_bounds.y+t.source_bounds.height*0.5)");

    set_context(noveltea::core::TriggerContext{});
    require_lua(fixture.lua_state(),
                "local m=assert(Game.mount_context('position-hint-doc')); "
                "local h=assert(m:position_hint()); local t=assert(m:trigger()); "
                "assert(h.x==t.viewport.width*0.5 and h.y==t.viewport.height*0.5)");

    set_context(std::nullopt);
    require_lua(fixture.lua_state(), "local m=assert(Game.mount_context('position-hint-doc')); "
                                     "assert(m:position_hint()==nil)");
}

TEST_CASE("RuntimeUI Layout clamp_to_viewport keeps laid-out elements inside their viewport")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    require_lua(fixture.lua_state(), R"LUA(
layout_clamp_probe = function(event, element, document)
    local panel = assert(document:GetElementById("probe"))
    local oversized = assert(document:GetElementById("oversized"))
    LayoutClampResults = {
        edge = Layout.clamp_to_viewport(panel, 1900, 1070, 8),
        default_padding = Layout.clamp_to_viewport(panel, -5, -6),
        oversized = Layout.clamp_to_viewport(oversized, 500, 500, 8),
    }
    LayoutClampResults.invalid_x = not pcall(function()
        Layout.clamp_to_viewport(panel, 0 / 0, 0, 0)
    end)
    LayoutClampResults.invalid_padding = not pcall(function()
        Layout.clamp_to_viewport(panel, 0, 0, -1)
    end)
end
)LUA");

    const std::string document = R"RML(
<rml>
<head>
<style>
#probe { width: 200px; height: 100px; }
#oversized { width: 3000px; height: 2000px; }
</style>
</head>
<body onshow="layout_clamp_probe(event, element, document)">
<div id="probe"></div>
<div id="oversized"></div>
</body>
</rml>
)RML";
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, "layout-clamp-doc", document,
                                                             "preview://layout-clamp.rml", false));
    REQUIRE(ui.show_document("layout-clamp-doc"));

    require_lua(fixture.lua_state(), R"LUA(
assert(Layout ~= nil and Layout.clamp_to_viewport ~= nil)
assert(LayoutClampResults.edge.x == 1712 and LayoutClampResults.edge.y == 972)
assert(LayoutClampResults.edge.clamped_x and LayoutClampResults.edge.clamped_y)
assert(LayoutClampResults.default_padding.x == 0 and LayoutClampResults.default_padding.y == 0)
assert(LayoutClampResults.default_padding.clamped_x and LayoutClampResults.default_padding.clamped_y)
assert(LayoutClampResults.oversized.x == 8 and LayoutClampResults.oversized.y == 8)
assert(LayoutClampResults.oversized.clamped_x and LayoutClampResults.oversized.clamped_y)
assert(LayoutClampResults.invalid_x and LayoutClampResults.invalid_padding)
)LUA");
}

TEST_CASE("Devtools gesture cancellation releases a captured RmlUi mouse press without clicking",
          "[devtools-touch]")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize_scripts_only());
    const auto presentation = noveltea::make_presentation_metrics(
        noveltea::make_host_surface_metrics(1000, 700, 1000, 700),
        {.reference = {.size = {1000, 700}}});
    REQUIRE(presentation);
    noveltea::ui::rmlui::RmlUiHost host;
    REQUIRE(host.initialize({.assets = &fixture.assets(),
                             .lua_state = fixture.lua_state(),
                             .presentation = presentation.value(),
                             .headless_render = true}));
    auto* document = host.primary_context()->LoadDocumentFromMemory(
        "<rml><head><style>body { width: 1000px; height: 700px; font-family: Liberation Sans; }"
        "button { display: block; tab-index: auto; width: 200px; height: 100px; }</style></head>"
        "<body><button id='target'>Target</button></body></rml>");
    REQUIRE(document);
    document->Show();
    host.update_contexts();
    auto* button = document->GetElementById("target");
    REQUIRE(button);
    struct Listener final : Rml::EventListener {
        int clicks = 0;
        void ProcessEvent(Rml::Event&) override { ++clicks; }
    } listener;
    button->AddEventListener("click", &listener);
    const auto position = button->GetAbsoluteOffset(Rml::BoxArea::Border);
    const auto visible = [&host](Rml::Context* context) {
        return context == host.primary_context();
    };
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.x = position.x + 10;
    event.motion.y = position.y + 10;
    (void)host.process_event(event, visible, {});
    REQUIRE(host.primary_context()->GetHoverElement() == button);
    event = {};
    event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    event.button.button = SDL_BUTTON_LEFT;
    event.button.x = position.x + 10;
    event.button.y = position.y + 10;
    (void)host.process_event(event, visible, {});
    host.cancel_mouse_input();
    CHECK(listener.clicks == 0);
    // A later ordinary tap still works; cancellation must not leave the button pressed.
    SDL_Event moved{};
    moved.type = SDL_EVENT_MOUSE_MOTION;
    moved.motion.x = position.x + 10;
    moved.motion.y = position.y + 10;
    (void)host.process_event(moved, visible, {});
    (void)host.process_event(event, visible, {});
    event.type = SDL_EVENT_MOUSE_BUTTON_UP;
    (void)host.process_event(event, visible, {});
    CHECK(listener.clicks == 1);
    SDL_Event touch{};
    touch.type = SDL_EVENT_FINGER_DOWN;
    touch.tfinger.fingerID = 101;
    touch.tfinger.x = (position.x + 10.0f) / 1000.0f;
    touch.tfinger.y = (position.y + 10.0f) / 700.0f;
    (void)host.process_event(touch, visible, {});
    touch.type = SDL_EVENT_FINGER_CANCELED;
    (void)host.process_event(touch, visible, {});
    CHECK(listener.clicks == 1);
    touch.type = SDL_EVENT_FINGER_DOWN;
    (void)host.process_event(touch, visible, {});
    touch.type = SDL_EVENT_FINGER_UP;
    (void)host.process_event(touch, visible, {});
    CHECK(listener.clicks == 2);
    button->RemoveEventListener("click", &listener);
    document->Close();
}

#if NOVELTEA_ENABLE_DEVTOOLS
TEST_CASE("RmlUi debugger uses a fixed-scale debug host and routes input without Layout documents")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize_scripts_only());
    const auto presentation = noveltea::make_presentation_metrics(
        noveltea::make_host_surface_metrics(1000, 700, 2000, 1400),
        {.reference = {.size = {1280, 720}}});
    REQUIRE(presentation);
    noveltea::ui::rmlui::RmlUiHost host;
    REQUIRE(host.initialize({.assets = &fixture.assets(),
                             .lua_state = fixture.lua_state(),
                             .presentation = presentation.value(),
                             .headless_render = true}));
    REQUIRE(host.contexts().size() == 2);
    REQUIRE(host.debugger_host_context());
    CHECK(host.debugger_host_context() != host.primary_context());
    const auto debugger_record =
        std::find_if(host.contexts().begin(), host.contexts().end(), [&](const auto& record) {
            return record.context == host.debugger_host_context();
        });
    REQUIRE(debugger_record != host.contexts().end());
    CHECK(debugger_record->key.plane == noveltea::core::PresentationPlane::Debug);
    CHECK(debugger_record->key.scale_domain ==
          noveltea::ui::rmlui::LayoutScaleDomain::UiIgnoreTextIgnore);
    const auto scaled_settings = noveltea::core::RuntimeUserSettings::create(2.0, 1.5);
    REQUIRE(scaled_settings);
    REQUIRE(host.reconfigure_user_settings(*scaled_settings.value_if()));
    REQUIRE(host.context_metrics(host.primary_context()));
    REQUIRE(host.context_metrics(host.debugger_host_context()));
    CHECK(host.context_metrics(host.primary_context())->requested_ui_scale == Catch::Approx(2.0f));
    CHECK(host.context_metrics(host.primary_context())->text_scale_factor == Catch::Approx(1.5f));
    CHECK(host.context_metrics(host.debugger_host_context())->requested_ui_scale ==
          Catch::Approx(1.0f));
    CHECK(host.context_metrics(host.debugger_host_context())->text_scale_factor ==
          Catch::Approx(1.0f));
    CHECK(host.context_metrics(host.debugger_host_context())->layout_size ==
          noveltea::IntegerSize{1000, 700});
    CHECK(host.context_metrics(host.debugger_host_context())->media_query_size ==
          noveltea::IntegerSize{1000, 700});
    CHECK(host.context_metrics(host.debugger_host_context())->ui_raster_scale.x ==
          Catch::Approx(2.0f));
    CHECK(host.context_metrics(host.debugger_host_context())->ui_raster_scale.y ==
          Catch::Approx(2.0f));
    CHECK(host.context_metrics(host.debugger_host_context())->font_raster_scale ==
          Catch::Approx(2.0f));
    CHECK(host.debugger_host_context()->GetDensityIndependentPixelRatio() == Catch::Approx(1.0f));
    REQUIRE(host.set_debugger_scale(1.5f));
    CHECK(host.debugger_scale() == Catch::Approx(1.5f));
    CHECK(host.debugger_host_context()->GetDensityIndependentPixelRatio() == Catch::Approx(1.5f));
    CHECK(host.context_metrics(host.debugger_host_context())->font_raster_scale ==
          Catch::Approx(2.0f));
    CHECK_FALSE(host.set_debugger_scale(0.49f));
    CHECK_FALSE(host.set_debugger_scale(2.51f));
    REQUIRE(host.set_debugger_scale(1.0f));
    CHECK(host.debugger_snapshot().available);
    CHECK_FALSE(host.debugger_snapshot().visible);
    const auto primary = host.primary_context()->GetName();
    REQUIRE(host.set_debugger(true, primary));
    host.update_contexts();
    CHECK(host.debugger_snapshot().context == primary);
    CHECK(host.primary_context()->GetDocument("rmlui-debug-hook") != nullptr);
    auto* menu = host.debugger_host_context()->GetDocument("rmlui-debug-menu");
    REQUIRE(menu);
    REQUIRE(menu->IsVisible());
    auto* button = menu->GetElementById("debug-info-button");
    REQUIRE(button);
    const auto position = button->GetAbsoluteOffset(Rml::BoxArea::Border);
    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = position.x + 2;
    motion.motion.y = position.y + 2;
    CHECK(motion.motion.y < presentation.value().viewport.host_logical_rect.y);
    const auto no_layouts = [](Rml::Context*) { return false; };
    CHECK(host.process_event(motion, no_layouts, {}));
    CHECK(host.wants_pointer_input());
    button->Click();
    host.update_contexts();
    REQUIRE(host.set_debugger(false, primary));
    host.update_contexts();
    CHECK_FALSE(menu->IsVisible());
    CHECK(host.primary_context()->GetDocument("rmlui-debug-hook") == nullptr);
    auto* info = host.debugger_host_context()->GetDocument("rmlui-debug-info");
    REQUIRE(info);
    CHECK_FALSE(info->IsVisible());
    CHECK_FALSE(host.process_event(motion, no_layouts, {}));
    CHECK_FALSE(host.wants_pointer_input());
    CHECK_FALSE(host.set_debugger(true, "missing-context"));
    CHECK_FALSE(host.debugger_snapshot().visible);
    const noveltea::ui::rmlui::RmlUiHost::ContextKey secondary{
        .plane = noveltea::core::PresentationPlane::WorldOverlay,
        .composition_group = 1,
    };
    auto* inspected = host.context_for(secondary);
    REQUIRE(inspected);
    REQUIRE(host.set_debugger(true, inspected->GetName()));
    CHECK(host.debugger_snapshot().context == inspected->GetName());
    CHECK(inspected->GetDocument("rmlui-debug-hook") != nullptr);
    CHECK(menu->GetContext() == host.debugger_host_context());
    auto* underlying = inspected->LoadDocumentFromMemory(
        "<rml><head><style>body { width: 1280px; height: 720px; }</style></head><body/></rml>");
    REQUIRE(underlying);
    underlying->Show();
    host.update_contexts();
    int primary_dispatches = 0;
    int underlying_dispatches = 0;
    const auto dispatch_layout = [&](const auto& key, auto, const std::function<bool()>& dispatch) {
        if (key.plane == noveltea::core::PresentationPlane::GameUi)
            ++primary_dispatches;
        if (key.plane == noveltea::core::PresentationPlane::WorldOverlay)
            ++underlying_dispatches;
        return dispatch();
    };
    CHECK(host.process_event(motion, [](Rml::Context*) { return true; }, dispatch_layout));
    CHECK(primary_dispatches == 0);
    CHECK(underlying_dispatches == 0);
    REQUIRE(host.set_debugger(false, inspected->GetName()));
    CHECK(inspected->GetDocument("rmlui-debug-hook") == nullptr);
    SDL_Event runtime_motion = motion;
    runtime_motion.motion.x = presentation.value().viewport.host_logical_rect.x + 10.0f;
    runtime_motion.motion.y = presentation.value().viewport.host_logical_rect.y + 10.0f;
    (void)host.process_event(
        runtime_motion, [inspected](Rml::Context* context) { return context == inspected; },
        dispatch_layout);
    CHECK(primary_dispatches == 0);
    CHECK(underlying_dispatches == 1);

    SDL_Event runtime_down{};
    runtime_down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    runtime_down.button.button = SDL_BUTTON_LEFT;
    runtime_down.button.x = runtime_motion.motion.x;
    runtime_down.button.y = runtime_motion.motion.y;
    (void)host.process_event(
        runtime_down, [inspected](Rml::Context* context) { return context == inspected; },
        dispatch_layout);
    const int after_runtime_down = underlying_dispatches;
    SDL_Event outside_motion{};
    outside_motion.type = SDL_EVENT_MOUSE_MOTION;
    outside_motion.motion.x = 10.0f;
    outside_motion.motion.y = 10.0f;
    (void)host.process_event(
        outside_motion, [inspected](Rml::Context* context) { return context == inspected; },
        dispatch_layout);
    SDL_Event outside_up{};
    outside_up.type = SDL_EVENT_MOUSE_BUTTON_UP;
    outside_up.button.button = SDL_BUTTON_LEFT;
    outside_up.button.x = 10.0f;
    outside_up.button.y = 10.0f;
    (void)host.process_event(
        outside_up, [inspected](Rml::Context* context) { return context == inspected; },
        dispatch_layout);
    CHECK(underlying_dispatches > after_runtime_down);

    SDL_Event touch_down{};
    touch_down.type = SDL_EVENT_FINGER_DOWN;
    touch_down.tfinger.fingerID = 42;
    touch_down.tfinger.x = runtime_motion.motion.x / 1000.0f;
    touch_down.tfinger.y = runtime_motion.motion.y / 700.0f;
    (void)host.process_event(
        touch_down, [inspected](Rml::Context* context) { return context == inspected; },
        dispatch_layout);
    const int after_touch_down = underlying_dispatches;
    SDL_Event touch_outside = touch_down;
    touch_outside.type = SDL_EVENT_FINGER_MOTION;
    touch_outside.tfinger.x = 0.01f;
    touch_outside.tfinger.y = 0.01f;
    (void)host.process_event(
        touch_outside, [inspected](Rml::Context* context) { return context == inspected; },
        dispatch_layout);
    CHECK(underlying_dispatches == after_touch_down + 1);

    REQUIRE(host.set_debugger(true, inspected->GetName()));
    host.update_contexts();
    const auto debugger_position = button->GetAbsoluteOffset(Rml::BoxArea::Border);
    SDL_Event debugger_touch{};
    debugger_touch.type = SDL_EVENT_FINGER_DOWN;
    debugger_touch.tfinger.fingerID = 84;
    debugger_touch.tfinger.x = (debugger_position.x + 2.0f) / 1000.0f;
    debugger_touch.tfinger.y = (debugger_position.y + 2.0f) / 700.0f;
    CHECK(host.process_event(
        debugger_touch, [inspected](Rml::Context* context) { return context == inspected; },
        dispatch_layout));
    const int before_debugger_crossing = underlying_dispatches;
    SDL_Event debugger_touch_move = debugger_touch;
    debugger_touch_move.type = SDL_EVENT_FINGER_MOTION;
    debugger_touch_move.tfinger.x = runtime_motion.motion.x / 1000.0f;
    debugger_touch_move.tfinger.y = runtime_motion.motion.y / 700.0f;
    (void)host.process_event(
        debugger_touch_move, [inspected](Rml::Context* context) { return context == inspected; },
        dispatch_layout);
    CHECK(underlying_dispatches == before_debugger_crossing);
    debugger_touch_move.type = SDL_EVENT_FINGER_UP;
    (void)host.process_event(
        debugger_touch_move, [inspected](Rml::Context* context) { return context == inspected; },
        dispatch_layout);
    CHECK(underlying_dispatches == before_debugger_crossing);

    menu->SetProperty("pointer-events", "none");
    host.update_contexts();
    SDL_Event unclaimed_debugger_touch{};
    unclaimed_debugger_touch.type = SDL_EVENT_FINGER_DOWN;
    unclaimed_debugger_touch.tfinger.fingerID = 126;
    unclaimed_debugger_touch.tfinger.x = 0.99f;
    unclaimed_debugger_touch.tfinger.y = 0.01f;
    CHECK_FALSE(host.process_event(
        unclaimed_debugger_touch,
        [inspected](Rml::Context* context) { return context == inspected; }, dispatch_layout));
    unclaimed_debugger_touch.type = SDL_EVENT_FINGER_UP;
    CHECK_FALSE(host.process_event(
        unclaimed_debugger_touch,
        [inspected](Rml::Context* context) { return context == inspected; }, dispatch_layout));
    unclaimed_debugger_touch.type = SDL_EVENT_FINGER_DOWN;
    CHECK_FALSE(host.process_event(
        unclaimed_debugger_touch,
        [inspected](Rml::Context* context) { return context == inspected; }, dispatch_layout));
    unclaimed_debugger_touch.type = SDL_EVENT_FINGER_UP;
    CHECK_FALSE(host.process_event(
        unclaimed_debugger_touch,
        [inspected](Rml::Context* context) { return context == inspected; }, dispatch_layout));
    menu->RemoveProperty("pointer-events");

    host.shutdown();
    CHECK_FALSE(host.debugger_snapshot().available);
}
#endif

TEST_CASE("RmlUiHost interleaves ordered WorldOverlay contexts with external draws")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize_scripts_only());
    const auto presentation = noveltea::make_presentation_metrics(
        noveltea::make_host_surface_metrics(1280, 720, 1280, 720),
        {.reference = {.size = {1920, 1080}}});
    REQUIRE(presentation);

    noveltea::ui::rmlui::RmlUiHost host;
    REQUIRE(host.initialize({.assets = &fixture.assets(),
                             .lua_state = fixture.lua_state(),
                             .presentation = presentation.value(),
                             .headless_render = true}));

    noveltea::ui::rmlui::RmlUiHost::ContextKey lower{
        .plane = noveltea::core::PresentationPlane::WorldOverlay,
        .composition_group = 1,
        .compatibility_group = 1,
    };
    auto upper = lower;
    upper.compatibility_group = 2;
    auto* lower_context = host.context_for(lower);
    auto* upper_context = host.context_for(upper);
    REQUIRE(lower_context);
    REQUIRE(upper_context);
    auto* lower_document = lower_context->CreateDocument();
    auto* upper_document = upper_context->CreateDocument();
    REQUIRE(lower_document);
    REQUIRE(upper_document);
    lower_document->Show();
    upper_document->Show();
    host.set_context_presentation_order(lower_context, 10);
    host.set_context_presentation_order(upper_context, 30);

    std::vector<std::string> sequence;
    host.set_context_render_observer([&](const auto& key, const auto&) {
        if (key.plane != noveltea::core::PresentationPlane::WorldOverlay)
            return;
        if (key.compatibility_group == lower.compatibility_group)
            sequence.emplace_back("layout-10");
        else if (key.compatibility_group == upper.compatibility_group)
            sequence.emplace_back("layout-30");
    });

    const std::vector<std::int32_t> external_orders{5, 20, 40};
    host.begin_frame({});
    REQUIRE(host.render_world_overlay_target(
        external_orders, [&](std::size_t index, std::uint16_t view) {
            CHECK(view == 0);
            sequence.push_back("external-" + std::to_string(external_orders[index]));
        }));

    CHECK(sequence == std::vector<std::string>{"external-5", "layout-10", "external-20",
                                               "layout-30", "external-40"});

    // Closed documents leave their reusable contexts behind but should not submit draw passes.
    lower_document->Close();
    upper_document->Close();
    host.update_contexts();
    REQUIRE(lower_context->GetNumDocuments() == 0);
    REQUIRE(upper_context->GetNumDocuments() == 0);
    sequence.clear();
    host.begin_frame({});
    REQUIRE(host.render_world_overlay_target(
        external_orders, [&](std::size_t index, std::uint16_t view) {
            CHECK(view == 0);
            sequence.push_back("external-" + std::to_string(external_orders[index]));
        }));
    CHECK(sequence == std::vector<std::string>{"external-5", "external-20", "external-40"});
    CHECK(host.find_context(lower) == lower_context);
    CHECK(host.find_context(upper) == upper_context);
    host.shutdown();
}

TEST_CASE("RmlUiHost fails primary context creation when required context initialization fails")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize_scripts_only());
    const auto presentation = noveltea::make_presentation_metrics(
        noveltea::make_host_surface_metrics(1280, 720, 1280, 720),
        {.reference = {.size = {1920, 1080}}});
    REQUIRE(presentation);

    noveltea::ui::rmlui::RmlUiHost host;
    std::size_t initializer_calls = 0;
    host.set_context_initializer([&](Rml::Context&) {
        ++initializer_calls;
        return false;
    });
    CHECK_FALSE(host.initialize({.assets = &fixture.assets(),
                                 .lua_state = fixture.lua_state(),
                                 .presentation = presentation.value(),
                                 .headless_render = true}));
    CHECK(initializer_calls == 1);
    CHECK(host.primary_context() == nullptr);
    CHECK(host.contexts().empty());
}

TEST_CASE("RmlUiHost rejects a secondary context when required context initialization fails")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize_scripts_only());
    const auto presentation = noveltea::make_presentation_metrics(
        noveltea::make_host_surface_metrics(1280, 720, 1280, 720),
        {.reference = {.size = {1920, 1080}}});
    REQUIRE(presentation);

    noveltea::ui::rmlui::RmlUiHost host;
    std::size_t initializer_calls = 0;
    host.set_context_initializer([&](Rml::Context&) {
        ++initializer_calls;
        return initializer_calls == 1;
    });
    REQUIRE(host.initialize({.assets = &fixture.assets(),
                             .lua_state = fixture.lua_state(),
                             .presentation = presentation.value(),
                             .headless_render = true}));
    REQUIRE(host.primary_context());
    const auto context_count_before_secondary = host.contexts().size();
    REQUIRE(context_count_before_secondary >= 1);

    const noveltea::ui::rmlui::RmlUiHost::ContextKey secondary{
        .plane = noveltea::core::PresentationPlane::MenuOverlay,
        .composition_group = 1,
        .clock = noveltea::core::LayoutClockDomain::UnscaledPresentation,
        .input = noveltea::core::LayoutInputMode::BlockGameplay,
        .owner = noveltea::core::MountedLayoutOwner::Shell,
    };
    CHECK(host.context_for(secondary) == nullptr);
    CHECK(initializer_calls == 2);
    CHECK(host.contexts().size() == context_count_before_secondary);
    CHECK(host.primary_context() != nullptr);
    host.shutdown();
}

TEST_CASE("RuntimeUI reports Lua callback errors separately from successful pointer dispatch")
{
    std::vector<std::string> errors;
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    ui.bind_rmlui_error_sink([&](std::string message) { errors.push_back(std::move(message)); });
    constexpr const char* rml = R"RML(
<rml><head><style>
body { width: 640px; height: 360px; }
button { display: block; width: 160px; height: 48px; }
</style></head><body>
<button id="broken" onclick="callback_count = (callback_count or 0) + 1; error('callback-probe')">Fail</button>
<button id="healthy" onclick="callback_count = (callback_count or 0) + 1">Succeed</button>
</body></rml>)RML";
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, "callback-errors", rml,
                                                             "project:/callback-errors.rml", true));
    ui.begin_frame({});
    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    REQUIRE(errors.empty());
    const auto broken = driver->click({.document_id = "callback-errors", .selector = "#broken"});
    CHECK(broken.status == noveltea::ui::rmlui::RuntimeUiPlaybackClickStatus::Dispatched);
    REQUIRE(errors.size() == 1);
    CHECK(errors.front().find("callback-probe") != std::string::npos);
    CHECK(errors.front().find("stack traceback") != std::string::npos);
    lua_getglobal(fixture.lua_state(), "callback_count");
    CHECK(lua_tointeger(fixture.lua_state(), -1) == 1);
    lua_pop(fixture.lua_state(), 1);
    errors.clear();
    const auto healthy = driver->click({.document_id = "callback-errors", .selector = "#healthy"});
    CHECK(healthy.status == noveltea::ui::rmlui::RuntimeUiPlaybackClickStatus::Dispatched);
    CHECK(errors.empty());
    ui.bind_rmlui_error_sink({});
}

TEST_CASE("RuntimeUI selector playback and native inspection use the internal playback driver")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    auto& ui = fixture.runtime_ui();
    CHECK(noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui) == nullptr);
    REQUIRE(fixture.initialize());
    const auto presentation = noveltea::make_presentation_metrics(
        noveltea::make_host_surface_metrics(1000, 800, 1500, 1200),
        {.reference = {.size = {1920, 1080}}});
    REQUIRE(presentation);
    ui.resize(presentation.value());
    constexpr const char* kPlaybackDocument = R"(
<rml>
  <head>
    <style>
      body { width: 640px; height: 360px; }
      button, #attribute-action, #passive { display: block; width: 160px; height: 48px; }
      #hidden-action { display: none; }
      #empty-action { width: 0; height: 0; padding: 0; border-width: 0; }
      #blocked-action, #blocker { position: absolute; left: 240px; top: 0; width: 160px; height: 48px; }
    </style>
  </head>
  <body>
    <button id="action" tabindex="0">Action</button>
    <div id="attribute-action" data-test="confirm" tabindex="0">Attribute Action</div>
    <div id="passive">Passive</div>
    <button id="hidden-action" tabindex="0">Hidden Action</button>
    <button id="empty-action" tabindex="0">Empty Action</button>
    <button id="blocked-action" nt-action="blocked" tabindex="0">Blocked Action</button>
    <div id="blocker">Blocker</div>
  </body>
</rml>
)";
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, "gameplay", kPlaybackDocument,
                                                             "preview://playback.rml", true));

    int activations = 0;
    const auto listener = RuntimeUiFacadeAccess::add_event_listener(
        ui, "gameplay", "action", "click", [&activations]() { ++activations; });
    REQUIRE(listener != 0);
    const auto attribute_listener = RuntimeUiFacadeAccess::add_event_listener(
        ui, "gameplay", "attribute-action", "click", [&activations]() { ++activations; });
    REQUIRE(attribute_listener != 0);
    ui.begin_frame({});

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* document = driver->document("gameplay");
    REQUIRE(document);
    auto* context = document->GetContext();
    REQUIRE(context);
    CHECK(context->GetDimensions() == Rml::Vector2i(1920, 1080));
    CHECK(context->GetMediaQueryDimensions() ==
          Rml::Vector2i(presentation.value().ui_raster.size.width,
                        presentation.value().ui_raster.size.height));
    CHECK(context->GetDensityIndependentPixelRatio() ==
          Catch::Approx(static_cast<float>(presentation.value().ui_raster.size.width) / 1920.0f));
    CHECK(context->GetTextScaleFactor() == Catch::Approx(1.0f));
    REQUIRE(driver->element("gameplay", "action"));

    const auto direct_click = driver->click({.document_id = "gameplay", .selector = "#action"});
    CHECK(direct_click.status == noveltea::ui::rmlui::RuntimeUiPlaybackClickStatus::Dispatched);
    CHECK(direct_click.dispatched);
    CHECK(activations == 1);

    RecordingRuntimeUiInputSink input_sink;
    ui.bind_input_sink(&input_sink);
    const auto click = driver->click({.document_id = "gameplay", .selector = "#action"});
    CHECK(click.status == noveltea::ui::rmlui::RuntimeUiPlaybackClickStatus::Dispatched);
    CHECK(click.dispatched);
    CHECK(click.target_id == "action");
    CHECK(click.target_tag == "button");
    CHECK(click.width > 0.0f);
    CHECK(click.height > 0.0f);
    CHECK(activations == 2);
    CHECK(input_sink.layout_events == 1);
    CHECK(input_sink.last_layout_owner == noveltea::core::MountedLayoutOwner::Gameplay);
    CHECK(std::string(noveltea::ui::rmlui::to_string(click.status)) == "dispatched");

    const auto attribute_click =
        driver->click({.document_id = "gameplay", .selector = "[data-test='confirm']"});
    CHECK(attribute_click.status == noveltea::ui::rmlui::RuntimeUiPlaybackClickStatus::Dispatched);
    CHECK(attribute_click.target_id == "attribute-action");
    CHECK(activations == 3);
    CHECK(input_sink.layout_events == 2);

    const auto missing = driver->click({.document_id = "gameplay", .selector = "#missing"});
    CHECK(missing.status == noveltea::ui::rmlui::RuntimeUiPlaybackClickStatus::TargetNotFound);
    CHECK_FALSE(missing.dispatched);

    const auto hidden_target =
        driver->click({.document_id = "gameplay", .selector = "#hidden-action"});
    CHECK(hidden_target.status == noveltea::ui::rmlui::RuntimeUiPlaybackClickStatus::TargetHidden);
    CHECK_FALSE(hidden_target.dispatched);

    const auto empty_target =
        driver->click({.document_id = "gameplay", .selector = "#empty-action"});
    CHECK(empty_target.status ==
          noveltea::ui::rmlui::RuntimeUiPlaybackClickStatus::TargetEmptyBounds);
    CHECK_FALSE(empty_target.dispatched);

    const auto blocked = driver->click({.document_id = "gameplay", .selector = "#blocked-action"});
    CHECK(blocked.status == noveltea::ui::rmlui::RuntimeUiPlaybackClickStatus::TargetBlocked);
    CHECK_FALSE(blocked.dispatched);

    auto* action = driver->element("gameplay", "action");
    REQUIRE(action);
    action->SetAttribute("disabled", "");
    const auto disabled = driver->click({.document_id = "gameplay", .selector = "#action"});
    CHECK(disabled.status == noveltea::ui::rmlui::RuntimeUiPlaybackClickStatus::TargetDisabled);
    CHECK_FALSE(disabled.dispatched);
    action->RemoveAttribute("disabled");

    const auto passive = driver->click({.document_id = "gameplay", .selector = "#passive"});
    CHECK(passive.status ==
          noveltea::ui::rmlui::RuntimeUiPlaybackClickStatus::TargetNotInteractive);
    CHECK_FALSE(passive.dispatched);
    CHECK(activations == 3);
    CHECK(input_sink.layout_events == 2);

    REQUIRE(ui.hide_document("gameplay"));
    const auto hidden =
        driver->click({.document_id = "gameplay", .selector = "button[id='action']"});
    CHECK(hidden.status == noveltea::ui::rmlui::RuntimeUiPlaybackClickStatus::DocumentHidden);
    CHECK_FALSE(hidden.dispatched);

    ui.shutdown();
    CHECK(noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui) == nullptr);
}

TEST_CASE("built-in Title and Pause Licenses buttons dispatch through the runtime RmlUi model")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    RecordingRuntimeUiInputSink sink;
    ui.bind_input_sink(&sink);
    const noveltea::core::MountedLayoutPolicy menu_policy{
        .plane = noveltea::core::PresentationPlane::MenuOverlay,
        .clock = noveltea::core::LayoutClockDomain::UnscaledPresentation,
        .input = noveltea::core::LayoutInputMode::Modal,
        .gameplay_pause = noveltea::core::GameplayPausePolicy::PauseWhileVisible};
    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);

    const auto click = [&](const char* document_id, const char* element_id) {
        auto* button = driver->element(document_id, element_id);
        REQUIRE(button);
        const auto before = sink.shell_commands;
        REQUIRE(button->DispatchEvent("click", Rml::Dictionary{}));
        CHECK(sink.shell_commands == before + 1);
        REQUIRE(sink.last_shell_command.has_value());
    };
    for (const auto& [source, document_id, button_id] :
         {std::tuple{noveltea::presentation::RuntimeLayoutBuiltinDocument::Title, "runtime_title",
                     "nt-title-licenses"},
          std::tuple{noveltea::presentation::RuntimeLayoutBuiltinDocument::PauseMenu,
                     "runtime_pause_menu", "nt-pause-licenses"}}) {
        REQUIRE(ui.load_builtin_for_layout(source, true, menu_policy, 1,
                                           noveltea::core::MountedLayoutOwner::Shell));
        click(document_id, button_id);
        CHECK(sink.last_shell_command->holds<noveltea::core::OpenLicensesShellCommand>());
        REQUIRE(ui.unload_document(document_id));

        REQUIRE(ui.load_builtin_for_layout(
            noveltea::presentation::RuntimeLayoutBuiltinDocument::Licenses, true, menu_policy, 2,
            noveltea::core::MountedLayoutOwner::Shell));
        click("runtime_licenses", "nt-license-back");
        CHECK(sink.last_shell_command->holds<noveltea::core::CloseShellScreenCommand>());
        REQUIRE(ui.unload_document("runtime_licenses"));
    }
}

TEST_CASE("RuntimeUI selector playback defers inputs until data-event dispatch returns")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, "closing-menu", R"RML(<rml>
<head><style>button { width: 160px; height: 48px; }</style></head>
<body data-model="noveltea">
<button id="close" data-event-click="shell_close(); shell_open_settings()">Close</button>
</body></rml>)RML",
                                                             "preview://closing-menu.rml", true));

    class ClosingInputSink final : public noveltea::RuntimeUiInputSink {
    public:
        explicit ClosingInputSink(noveltea::RuntimeUI& ui) : ui(ui) {}

        bool submit_gameplay_input(noveltea::core::RuntimeInputMessage) override { return false; }
        bool submit_shell_command(noveltea::core::RuntimeShellCommand command) override
        {
            CHECK_FALSE(dispatch_active);
            commands.push_back(command);
            // Avoid undefined behavior on the red run while still checking the lifetime boundary.
            if (!dispatch_active && commands.size() == 1)
                CHECK(ui.unload_document("closing-menu"));
            return true;
        }
        bool dispatch_layout_event(noveltea::core::MountedLayoutOwner,
                                   const std::function<bool()>& dispatch) override
        {
            dispatch_active = true;
            const bool consumed = dispatch();
            dispatch_active = false;
            return consumed;
        }

        noveltea::RuntimeUI& ui;
        bool dispatch_active = false;
        std::vector<noveltea::core::RuntimeShellCommand> commands;
    } sink(ui);
    ui.bind_input_sink(&sink);
    ui.begin_frame({});
    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    const auto click = driver->click({.document_id = "closing-menu", .selector = "#close"});
    CHECK(click.dispatched);
    REQUIRE(sink.commands.size() == 2);
    CHECK(sink.commands[0].holds<noveltea::core::CloseShellScreenCommand>());
    CHECK(sink.commands[1].holds<noveltea::core::OpenSettingsShellCommand>());
    CHECK_FALSE(ui.has_document("closing-menu"));
    ui.bind_input_sink(nullptr);
}

TEST_CASE("RuntimeUI keeps context-logical event coordinates and leaves on presentation bars")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    const auto presentation = noveltea::make_presentation_metrics(
        noveltea::make_host_surface_metrics(1000, 800, 1500, 1200),
        {.reference = {.size = {1920, 1080}}});
    REQUIRE(presentation);
    ui.resize(presentation.value());
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, "gameplay", kDocument,
                                                             "preview://pointer-bars.rml", true));
    RecordingRuntimeUiInputSink input_sink;
    ui.bind_input_sink(&input_sink);
    ui.begin_frame({});

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* action = driver->element("gameplay", "action");
    REQUIRE(action);

    const noveltea::PresentationTransform transform{presentation.value()};
    const Rml::Vector2f action_offset = action->GetAbsoluteOffset(Rml::BoxArea::Content);
    const Rml::Vector2f action_size = action->GetBox().GetSize(Rml::BoxArea::Content);
    const noveltea::Vec2 action_center{action_offset.x + action_size.x * 0.5f,
                                       action_offset.y + action_size.y * 0.5f};
    RecordingPointerCoordinates coordinates;
    action->AddEventListener("mousemove", &coordinates);
    const noveltea::Vec2 host_inside = transform.reference_to_host_logical(action_center);
    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = host_inside.x;
    motion.motion.y = host_inside.y;
    (void)ui.process_event(motion);
    CHECK(action->IsPseudoClassSet("hover"));
    CHECK(coordinates.calls == 1);
    CHECK(coordinates.x == static_cast<int>(action_center.x));
    CHECK(coordinates.y == static_cast<int>(action_center.y));

    motion.motion.x = 500.0f;
    motion.motion.y = 10.0f;
    (void)ui.process_event(motion);
    CHECK_FALSE(action->IsPseudoClassSet("hover"));
    action->RemoveEventListener("mousemove", &coordinates);
}

TEST_CASE("RuntimeUI routes pointer clicks to gameplay WorldOverlay Layouts")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    const auto presentation = noveltea::make_presentation_metrics(
        noveltea::make_host_surface_metrics(1920, 1080, 1920, 1080),
        {.reference = {.size = {1920, 1080}}});
    REQUIRE(presentation);
    ui.resize(presentation.value());

    const auto policy = noveltea::core::room_overlay_policy(0, true);
    REQUIRE(ui.load_document_from_memory_for_layout(
        "room-overlay", kDocument, "preview://room-overlay.rml", true, policy, 1,
        noveltea::core::MountedLayoutOwner::Gameplay, {}, 0));

    int activations = 0;
    REQUIRE(RuntimeUiFacadeAccess::add_event_listener(ui, "room-overlay", "action", "click",
                                                      [&activations]() { ++activations; }) != 0);
    RecordingRuntimeUiInputSink input_sink;
    ui.bind_input_sink(&input_sink);
    ui.begin_frame({});

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* action = driver->element("room-overlay", "action");
    REQUIRE(action);
    const auto offset = action->GetAbsoluteOffset(Rml::BoxArea::Content);
    const auto size = action->GetBox().GetSize(Rml::BoxArea::Content);
    REQUIRE(size.x > 0.0f);
    REQUIRE(size.y > 0.0f);

    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = offset.x + size.x * 0.5f;
    motion.motion.y = offset.y + size.y * 0.5f;
    (void)ui.process_event(motion);

    SDL_Event down{};
    down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    down.button.button = SDL_BUTTON_LEFT;
    down.button.x = motion.motion.x;
    down.button.y = motion.motion.y;
    (void)ui.process_event(down);

    SDL_Event up{};
    up.type = SDL_EVENT_MOUSE_BUTTON_UP;
    up.button.button = SDL_BUTTON_LEFT;
    up.button.x = motion.motion.x;
    up.button.y = motion.motion.y;
    (void)ui.process_event(up);

    CHECK(activations == 1);
    CHECK(input_sink.last_layout_owner == noveltea::core::MountedLayoutOwner::Gameplay);
}

TEST_CASE("LayoutSurface renders premultiplied RmlUi into a projected World mesh", "[gpu][spatial]")
{
    using namespace noveltea;
    using namespace noveltea::core;
    constexpr std::uint16_t size = 128;
    const Rect viewport{0, 0, size, size};
    Platform platform;
    REQUIRE(platform.initialize(
        {.title = "LayoutSurface witness", .width = size, .height = size, .vsync = false}));
    test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize_scripts_only());
    fixture.assets().mount_directory("system",
                                     std::string(NOVELTEA_TEST_RUNTIME_ASSET_ROOT) + "/system");
    const auto handles = platform.native_window_handles();
    const auto presentation =
        make_presentation_metrics(platform.surface(), {.reference = {.size = {size, size}}});
    REQUIRE(presentation);
    REQUIRE(fixture.configure_async_assets());
    ShaderMaterialProject materials;
    Renderer renderer;
    REQUIRE(renderer.initialize({.native_display = handles.display,
                                 .native_window = handles.window,
                                 .native_window_type = handles.type,
                                 .presentation = presentation.value(),
                                 .vsync = false,
                                 .assets = &fixture.assets()}));
    REQUIRE(bgfx::getCaps()->limits.maxViews >= bgfx_backend::render_view_capacity);
    CHECK(bgfx_backend::native_video_view_capacity == 104);
    CHECK(bgfx_backend::simulation_view_begin == 104);
    CHECK(bgfx_backend::simulation_view_capacity == 64);
    CHECK(bgfx_backend::shadow_producer_begin == 168);
    CHECK(bgfx_backend::shadow_producer_capacity == 16);
    CHECK(bgfx_backend::layout_surface_first_view(0) == 184);
    CHECK(bgfx_backend::layout_surface_last_view(0) < bgfx_backend::layout_surface_first_view(1));
    bool authored_material = false;
    SECTION("builtin mesh sampling") {}
    SECTION("authored panel material sampling") { authored_material = true; }
    assets::MandatoryPublicationScope publication(fixture.assets(),
                                                  assets::AssetLeaseLookupScope::Runtime);
    if (authored_material) {
        const std::string variant = renderer.active_shader_variant();
        const auto binary = [&](std::string_view suffix) {
            return ShaderCompiledBinaryRef::trusted_system(
                variant,
                "system:/shaders/bgfx/" + variant + "/quad." + std::string(suffix) + ".bin");
        };
        ShaderDefinition shader;
        shader.id = ShaderId("panel-quad");
        shader.display_name = "Panel quad";
        shader.roles = {ShaderRole::Engine2D};
        ShaderStageDefinition vertex;
        vertex.stage = ShaderStage::Vertex;
        vertex.compiled = {binary("vs")};
        ShaderStageDefinition fragment;
        fragment.stage = ShaderStage::Fragment;
        fragment.compiled = {binary("fs")};
        shader.stages = {std::move(vertex), std::move(fragment)};
        shader.samplers.push_back({.name = "s_texColor"});
        MaterialDefinition material;
        material.id = noveltea::MaterialId("panel-material");
        material.shader = shader.id;
        materials.shaders.push_back(std::move(shader));
        materials.materials.push_back(std::move(material));
        renderer.set_shader_material_project(&materials);
        const auto resolved = resolve_material_shader_program(
            materials, noveltea::MaterialId("panel-material"), variant);
        REQUIRE(resolved.program);
        assets::MaterialAssetRequest material_request;
        material_request.id = "panel-material";
        assets::ShaderProgramAssetRequest shader_request;
        shader_request.resolution = *resolved.program;
        const auto generation = fixture.assets().source_generation_on_owner();
        assets::MandatoryAssetRequestGroup group(
            fixture.assets(),
            {{.request = material_request,
              .cache_key = assets::make_material_cache_key(material_request, generation)},
             {.request = shader_request,
              .cache_key = assets::make_shader_program_cache_key(shader_request, generation)}});
        for (int i = 0;
             i < 64 && group.state_on_owner() == assets::MandatoryAssetGroupState::Pending; ++i) {
            (void)fixture.run_asset_jobs_until_idle(64);
            fixture.assets().service_asset_progress_on_owner();
            group.poll_on_owner();
        }
        REQUIRE(group.state_on_owner() == assets::MandatoryAssetGroupState::Ready);
        auto leases = group.take_ready_leases_on_owner();
        REQUIRE(leases);
        auto transaction = publication.begin_transaction_on_owner(std::move(*leases), generation);
        REQUIRE(transaction.commit_on_owner());
    }
    ui::rmlui::RmlUiHost host;
    REQUIRE(host.initialize({.assets = &fixture.assets(),
                             .window = sdl_platform::native_window(platform),
                             .lua_state = fixture.lua_state(),
                             .presentation = presentation.value()}));
    auto* context = host.context_for({.plane = PresentationPlane::WorldContent,
                                      .composition_group = static_cast<std::uint32_t>(
                                          PresentationCompositionGroup::LayoutSurface),
                                      .surface_width = size,
                                      .surface_height = size});
    REQUIRE(context);
    const auto* panel_metrics = host.context_metrics(context);
    REQUIRE(panel_metrics);
    CHECK(panel_metrics->layout_size.width == static_cast<int>(size));
    CHECK(panel_metrics->layout_size.height == static_cast<int>(size));
    CHECK(panel_metrics->requested_ui_scale == Catch::Approx(1.0f));
    CHECK(panel_metrics->ui_raster_scale.x == Catch::Approx(1.0f));
    CHECK(panel_metrics->ui_raster_scale.y == Catch::Approx(1.0f));
    CHECK(panel_metrics->font_raster_scale == Catch::Approx(1.0f));
    auto* document = context->LoadDocumentFromMemory(
        "<rml><head><style>body { margin: 0; width: 128px; height: 128px; background-color: "
        "rgba(255,0,0,128); }</style></head><body></body></rml>");
    REQUIRE(document);
    document->Show();
    host.begin_frame({});
    host.update_contexts();
    auto panel = renderer.allocate_stage_surface(viewport);
    auto world = renderer.allocate_stage_surface(viewport, true);
    REQUIRE(panel);
    REQUIRE(world);
    const auto camera = camera_matrices(Orthographic3D{4, 0.1f, 100}, identity_matrix, viewport);
    REQUIRE(camera);
    auto at = [](float z) {
        auto matrix = identity_matrix;
        matrix[14] = z;
        return matrix;
    };
    std::vector<StageSurfacePass> passes{
        {panel.value(), viewport,
         LayoutSurfaceBatch{PresentationSnapshotRevision::from_number(1),
                            StageOccurrenceId::from_number(1),
                            LayoutId::create("panel").value(),
                            {size, size}}},
        {world.value(), viewport,
         WorldMeshBatch{*camera,
                        {{.shape = Rect{-4, -4, 8, 8}, .world = at(-5), .color = {0, 1, 0, 1}},
                         {.shape = Rect{-1, -1, 2, 2},
                          .world = at(-3),
                          .transparent = true,
                          .surface_source = panel.value()->surface}}}}};
    if (authored_material) {
        auto target = renderer.allocate_stage_surface(viewport);
        REQUIRE(target);
        QuadBatch material_batch;
        material_batch.draw({.rect = viewport,
                             .material = noveltea::MaterialId("panel-material"),
                             .surface_source = panel.value()->surface});
        std::get<WorldMeshBatch>(passes.back().content).commands.back().surface_source =
            target.value()->surface;
        passes.insert(passes.begin() + 1, {target.value(), viewport,
                                           LayoutSurfaceMaterialBatch{std::move(material_batch)}});
    }
    CHECK_FALSE(renderer.validate_stage_surface_passes(std::span(passes).subspan(1)));
    REQUIRE(renderer.validate_stage_surface_passes(passes));
    struct Readback {
        bgfx::TextureHandle color = BGFX_INVALID_HANDLE, readback = BGFX_INVALID_HANDLE;
        bgfx::FrameBufferHandle framebuffer = BGFX_INVALID_HANDLE;
        ~Readback()
        {
            if (bgfx::isValid(framebuffer))
                bgfx::destroy(framebuffer);
            if (bgfx::isValid(color))
                bgfx::destroy(color);
            if (bgfx::isValid(readback))
                bgfx::destroy(readback);
        }
    } capture;
    capture.color =
        bgfx::createTexture2D(size, size, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT);
    capture.readback = bgfx::createTexture2D(size, size, false, 1, bgfx::TextureFormat::RGBA8,
                                             BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
    REQUIRE(bgfx::isValid(capture.color));
    REQUIRE(bgfx::isValid(capture.readback));
    capture.framebuffer = bgfx::createFrameBuffer(1, &capture.color, false);
    REQUIRE(bgfx::isValid(capture.framebuffer));
    unsigned submissions = 0;
    Diagnostics submission_errors;
    bool exhaust_arena = false;
    const auto render_panel = [&](RenderSurfaceExtent extent, std::uint16_t framebuffer) {
        ++submissions;
        auto result = host.submit_layout_surface(context, extent, framebuffer);
        if (!result)
            submission_errors = result.error();
        return result;
    };
    const auto draw_and_read = [&] {
        renderer.begin_frame();
        bgfx::setViewFrameBuffer(bgfx_backend::ViewWorldTargetContent, capture.framebuffer);
        bgfx::setViewClear(bgfx_backend::ViewWorldTargetContent, BGFX_CLEAR_COLOR, 0x000000ff);
        if (exhaust_arena) {
            bgfx::VertexLayout layout;
            layout.begin().add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float).end();
            bgfx::TransientVertexBuffer consumed;
            const auto available = bgfx::getAvailTransientVertexBuffer(10000000, layout);
            REQUIRE(available > 0);
            bgfx::allocTransientVertexBuffer(&consumed, available, layout);
        }
        REQUIRE(renderer.draw_stage_surface_passes(
            passes, [&](const LayoutSurfaceBatch&, RenderSurfaceExtent, std::uint16_t) {
                return renderer.render_layout_surface_transaction(passes.front(), 0, false,
                                                                  render_panel);
            }));
        QuadBatch composite;
        composite.draw({.rect = viewport, .surface_source = world.value()->surface});
        renderer.draw_stage_canvas(composite, viewport, WorldCompositionPass::Ordinary);
        renderer.end_frame();
        bgfx::TextureRegion readback_region, color_region;
        readback_region.init(capture.readback, 0, 0, size, size);
        color_region.init(capture.color, 0, 0, size, size);
        bgfx::blit(0, readback_region, color_region);
        std::vector<std::array<std::uint8_t, 4>> pixels(size * size);
        const auto ready_frame = bgfx::read(readback_region, pixels.data());
        bool ready = false;
        for (unsigned frame = 0; frame < 16; ++frame) {
            if (bgfx::frame() >= ready_frame) {
                ready = true;
                break;
            }
        }
        REQUIRE(ready);
        return pixels;
    };
    // Admission submits before begin_frame; the ordinary draw must reuse that
    // submission, not reconfigure the same private views or clear the result.
    REQUIRE(renderer.render_layout_surface_transaction(passes.front(), 0, true, render_panel));
    const auto already_rendered = [](const LayoutSurfaceBatch&, RenderSurfaceExtent,
                                     std::uint16_t) {
        return Result<void, Diagnostics>::success();
    };
    REQUIRE(renderer.draw_stage_surface_passes(passes, already_rendered, true));
    host.begin_frame({});
    const auto pixels = draw_and_read();
    CHECK(submissions == 1);
    const auto center = pixels[(size / 2) * size + size / 2];
    CHECK(center[0] >= 125);
    CHECK(center[0] <= 131);
    CHECK(center[1] >= 124);
    CHECK(center[1] <= 131);
    CHECK(center[2] == 0);
    CHECK(center[3] == 255);
    CHECK(pixels[4 * size + 4] == std::array<std::uint8_t, 4>{0, 255, 0, 255});

    std::string effects;
    for (unsigned i = 0; i < 12; ++i)
        effects += "<div style='position:absolute;left:16px;top:16px;width:80px;"
                   "height:80px;background-color:#00ff00;filter:blur(4px);'></div>";
    document->SetInnerRML(effects);
    host.begin_frame({});
    host.update_contexts();
    // A live, authored effect-heavy document exceeds its private pass budget.
    // Geometry and authored panel Materials must still sample the last good image.
    CHECK(draw_and_read() == pixels);
    CHECK(submissions == 2);
    REQUIRE_FALSE(submission_errors.empty());
    CHECK(submission_errors.front().code == "stage.layout_surface_pass_capacity");

    // A replacement cannot be admitted merely because its predecessor has a
    // valid image, and rejected candidates keep their queued generations alive.
    host.begin_frame({});
    host.update_contexts();
    auto candidate = renderer.allocate_stage_surface(viewport);
    REQUIRE(candidate);
    auto replacement = passes.front();
    replacement.target = std::move(candidate).value();
    const auto rejected =
        renderer.render_layout_surface_transaction(replacement, 0, true, render_panel);
    REQUIRE_FALSE(rejected);
    REQUIRE_FALSE(rejected.error().empty());
    CHECK(rejected.error().front().code == "stage.layout_surface_pass_capacity");
    replacement.target.reset();
    CHECK(draw_and_read() == pixels);
    CHECK(submissions == 3);

    document->SetInnerRML("");
    REQUIRE(document->SetProperty("background-color", "rgba(0,0,255,128)"));
    host.begin_frame({});
    host.update_contexts();
    submission_errors.clear();
    const auto recovered = draw_and_read();
    CHECK(submissions == 4);
    CHECK(submission_errors.empty());
    const auto recovered_center = recovered[(size / 2) * size + size / 2];
    CHECK(recovered_center[0] == 0);
    CHECK(recovered_center[1] >= 124);
    CHECK(recovered_center[1] <= 131);
    CHECK(recovered_center[2] >= 125);
    CHECK(recovered_center[2] <= 131);
    CHECK(recovered_center[3] == 255);
    exhaust_arena = true;
    host.begin_frame({});
    host.update_contexts();
    CHECK(draw_and_read() == recovered);
    CHECK(renderer.retained_stage_sample());
    exhaust_arena = false;

    // Reject a valid but oversized candidate before it can consume the arena
    // required by the admitted image. Then force the same failure for a live
    // sample and prove that its World output is retained pixel-for-pixel.
    auto oversized = passes;
    auto candidate_world = renderer.allocate_stage_surface(viewport, true);
    REQUIRE(candidate_world);
    oversized.back().target = std::move(candidate_world).value();
    auto& big = std::get<WorldMeshBatch>(oversized.back().content);
    big.commands.resize(
        100000, WorldMeshCommand{.shape = InputBox{{-1, -1, -1}, {1, 1, 1}}, .world = at(-3)});
    REQUIRE(renderer.validate_stage_surface_passes(oversized));
    const auto refused = renderer.draw_stage_surface_passes(oversized, already_rendered, true);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().front().code == "stage.transient_capacity");
    host.begin_frame({});
    host.update_contexts();
    CHECK(draw_and_read() == recovered);
    auto normal_mesh = std::get<WorldMeshBatch>(passes.back().content);
    passes.back().content = std::move(big);
    host.begin_frame({});
    host.update_contexts();
    CHECK(draw_and_read() == recovered);
    CHECK(renderer.retained_stage_sample());
    passes.back().content = std::move(normal_mesh);

    if (authored_material) {
        // Shader definition and pass graph are valid, but the actual binding
        // cannot find the mandatory lease in this publication scope.
        auto rejected_material = passes;
        auto material_target = renderer.allocate_stage_surface(viewport);
        auto world_target = renderer.allocate_stage_surface(viewport, true);
        REQUIRE(material_target);
        REQUIRE(world_target);
        rejected_material[1].target = std::move(material_target).value();
        rejected_material.back().target = std::move(world_target).value();
        std::get<WorldMeshBatch>(rejected_material.back().content).commands.back().surface_source =
            rejected_material[1].target->surface;
        REQUIRE(renderer.validate_stage_surface_passes(rejected_material));
        renderer.set_asset_lease_lookup_scope(assets::AssetLeaseLookupScope::FocusedPreview);
        const auto failed =
            renderer.draw_stage_surface_passes(rejected_material, already_rendered, true);
        REQUIRE_FALSE(failed);
        CHECK(failed.error().front().code == "stage.layout_surface_material_failed");
        host.begin_frame({});
        host.update_contexts();
        CHECK(draw_and_read() == recovered);
        CHECK(renderer.retained_stage_sample());
        renderer.set_asset_lease_lookup_scope(assets::AssetLeaseLookupScope::Runtime);
        host.begin_frame({});
        host.update_contexts();
        CHECK(draw_and_read() == recovered);
    }
}

TEST_CASE("LayoutSurface routes UV pointer input and restores the cursor on exit", "[spatial]")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    const auto presentation =
        noveltea::make_presentation_metrics(noveltea::make_host_surface_metrics(640, 360, 640, 360),
                                            {.reference = {.size = {640, 360}}});
    REQUIRE(presentation);
    ui.resize(presentation.value());
    auto policy = noveltea::core::room_overlay_policy(0, true);
    policy.plane = noveltea::core::PresentationPlane::WorldContent;
    REQUIRE(ui.load_document_from_memory_for_layout(
        "panel", kDocument, "preview://panel.rml", true, policy,
        static_cast<std::uint32_t>(noveltea::core::PresentationCompositionGroup::LayoutSurface),
        noveltea::core::MountedLayoutOwner::Gameplay, {}, 0, {640, 360}));
    int activations = 0;
    int leaves = 0;
    REQUIRE(RuntimeUiFacadeAccess::add_event_listener(ui, "panel", "action", "click",
                                                      [&] { ++activations; }) != 0);
    REQUIRE(RuntimeUiFacadeAccess::add_event_listener(ui, "panel", "", "pointer_leave",
                                                      [&] { ++leaves; }) != 0);
    RecordingRuntimeUiInputSink input_sink;
    ui.bind_input_sink(&input_sink);
    ui.begin_frame({});
    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* action = driver->element("panel", "action");
    REQUIRE(action);
    const auto offset = action->GetAbsoluteOffset(Rml::BoxArea::Content);
    const auto size = action->GetBox().GetSize(Rml::BoxArea::Content);
    const noveltea::Vec2 uv{(offset.x + size.x * 0.5f) / 640.f, (offset.y + size.y * 0.5f) / 360.f};
    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = uv.x * 640;
    motion.motion.y = uv.y * 360;
    (void)ui.process_event(motion);
    CHECK_FALSE(action->IsPseudoClassSet("hover"));
    noveltea::WorldPointerEvent event{.kind = noveltea::WorldPointerEventKind::MouseMove,
                                      .pointer_id = 0,
                                      .primary = true,
                                      .admitted = true};
    CHECK(ui.process_layout_surface_pointer(event, "panel", uv).consumed);
    CHECK(action->IsPseudoClassSet("hover"));
    CHECK(RuntimeUiFacadeAccess::cursor_inspection(ui).effective ==
          noveltea::host::CursorShape::Hidden);
    event.kind = noveltea::WorldPointerEventKind::MouseDown;
    CHECK(ui.process_layout_surface_pointer(event, "panel", uv).consumed);
    event.kind = noveltea::WorldPointerEventKind::MouseUp;
    // A release of a different button on the same SDL mouse pointer must
    // never complete the captured left-button activation.
    event.primary = false;
    event.secondary = true;
    CHECK(ui.process_layout_surface_pointer(event, "panel", uv).consumed);
    CHECK(activations == 0);
    CHECK(action->IsPseudoClassSet("active"));
    event.primary = true;
    event.secondary = false;
    CHECK(ui.process_layout_surface_pointer(event, "panel", uv).consumed);
    CHECK(activations == 1);
    event.kind = noveltea::WorldPointerEventKind::MouseDown;
    (void)ui.process_layout_surface_pointer(event, "panel", uv);
    event.kind = noveltea::WorldPointerEventKind::MouseMove;
    CHECK(ui.process_layout_surface_pointer(event, std::nullopt, std::nullopt).consumed);
    CHECK(leaves == 1);
    CHECK(activations == 1);
    CHECK_FALSE(action->IsPseudoClassSet("hover"));
    CHECK(RuntimeUiFacadeAccess::cursor_inspection(ui).effective !=
          noveltea::host::CursorShape::Hidden);
    event.kind = noveltea::WorldPointerEventKind::TouchDown;
    event.pointer_id = 17;
    CHECK(ui.process_layout_surface_pointer(event, "panel", uv).consumed);
    REQUIRE(action->IsPseudoClassSet("active"));
    event.kind = noveltea::WorldPointerEventKind::TouchMove;
    event.pointer_id = 18;
    CHECK(ui.process_layout_surface_pointer(event, std::nullopt, std::nullopt).consumed);
    CHECK(action->IsPseudoClassSet("active"));
    CHECK(leaves == 1);
    event.kind = noveltea::WorldPointerEventKind::Cancel;
    CHECK(ui.process_layout_surface_pointer(event, std::nullopt, std::nullopt).consumed);
    CHECK(action->IsPseudoClassSet("active"));
    CHECK(leaves == 1);
    event.kind = noveltea::WorldPointerEventKind::TouchUp;
    CHECK(ui.process_layout_surface_pointer(event, "panel", uv).consumed);
    CHECK(activations == 1);
    event.pointer_id = 17;
    CHECK(ui.process_layout_surface_pointer(event, "panel", uv).consumed);
    CHECK(activations == 2);
    // Clamping keeps edge UVs at valid pixels without crashing or losing the document.
    event.kind = noveltea::WorldPointerEventKind::MouseMove;
    CHECK(ui.process_layout_surface_pointer(event, "panel", noveltea::Vec2{0.0f, 0.0f}).consumed);
    CHECK(ui.process_layout_surface_pointer(event, "panel", noveltea::Vec2{1.0f, 1.0f}).consumed);
    ui.bind_input_sink(nullptr);
}

TEST_CASE("LayoutSurface enforces exact occurrence, button, focus handoff and lifecycle clearing",
          "[spatial]")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    constexpr char kScreenDoc[] = R"RML(
<rml>
  <head><title>Screen</title>
    <style>
      body { margin: 0; width: 640px; height: 360px; pointer-events: none; }
      #screen-input { position: absolute; left: 400px; top: 20px; width: 180px; height: 40px; pointer-events: auto; }
      #overlay-btn { position: absolute; left: 400px; top: 80px; width: 180px; height: 40px; pointer-events: auto; }
    </style>
  </head>
  <body><input id="screen-input" type="text"/><button id="overlay-btn">Close</button></body>
</rml>)RML";
    constexpr char kKeypadDoc[] = R"RML(
<rml>
  <head><title>Keypad</title>
    <style>
      body { margin: 0; width: 640px; height: 360px; }
      #k1 { position: absolute; left: 10px; top: 10px; width: 100px; height: 60px; }
      #k2 { position: absolute; left: 130px; top: 10px; width: 100px; height: 60px; }
    </style>
  </head>
  <body><button id="k1">1</button><button id="k2">2</button></body>
</rml>)RML";
    auto policy = noveltea::core::room_overlay_policy(0, true);
    policy.plane = noveltea::core::PresentationPlane::WorldContent;
    constexpr auto kSurfaceGroup =
        static_cast<std::uint32_t>(noveltea::core::PresentationCompositionGroup::LayoutSurface);
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, "screen", kScreenDoc,
                                                             "preview://screen.rml", true));
    REQUIRE(ui.load_document_from_memory_for_layout(
        "panel", kKeypadDoc, "preview://panel.rml", true, policy, kSurfaceGroup,
        noveltea::core::MountedLayoutOwner::Gameplay, {}, 0, {640, 360}));
    const auto mount_instance = noveltea::core::ScopedLayoutInstanceId::create("panel-instance");
    REQUIRE(mount_instance);
    noveltea::RuntimeUiLayoutMountContext mount{
        .owner = noveltea::core::PresentationOwner{noveltea::core::SessionPresentationOwner{
            noveltea::core::PresentationSessionId::from_number(1)}},
        .key = noveltea::core::MountedLayoutPresentationKey{noveltea::core::ScopedLayoutMountKey{
            mount_instance.value()}},
        .occurrence = noveltea::core::LayoutMountOccurrenceId::from_number(1)};
    ui.set_layout_mount_context("panel", mount);

    int k1_clicks = 0;
    int k2_clicks = 0;
    int k1_keys = 0;
    REQUIRE(RuntimeUiFacadeAccess::add_event_listener(ui, "panel", "k1", "click",
                                                      [&] { ++k1_clicks; }) != 0);
    REQUIRE(RuntimeUiFacadeAccess::add_event_listener(ui, "panel", "k2", "click",
                                                      [&] { ++k2_clicks; }) != 0);
    REQUIRE(RuntimeUiFacadeAccess::add_event_listener(ui, "panel", "k1", "keydown",
                                                      [&] { ++k1_keys; }) != 0);
    RecordingRuntimeUiInputSink input_sink;
    ui.bind_input_sink(&input_sink);
    ui.begin_frame({});
    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    const auto center_uv = [&](const std::string& doc, const std::string& id) {
        auto* el = driver->element(doc, id);
        REQUIRE(el);
        const auto dims = el->GetContext()->GetDimensions();
        const auto off = el->GetAbsoluteOffset(Rml::BoxArea::Content);
        const auto sz = el->GetBox().GetSize(Rml::BoxArea::Content);
        return noveltea::Vec2{(off.x + sz.x * 0.5f) / static_cast<float>(dims.x),
                              (off.y + sz.y * 0.5f) / static_cast<float>(dims.y)};
    };
    const auto k1_uv = center_uv("panel", "k1");
    const auto k2_uv = center_uv("panel", "k2");
    auto* screen_input = driver->element("screen", "screen-input");
    REQUIRE(screen_input);
    REQUIRE(screen_input->Focus());

    // Hover stays separate from focus.
    CHECK(ui.process_layout_surface_pointer(
                {.kind = noveltea::WorldPointerEventKind::MouseMove, .admitted = true}, "panel",
                k1_uv)
              .consumed);
    CHECK_FALSE(ui.has_layout_surface_focus());
    CHECK(screen_input->IsPseudoClassSet("focus"));

    // Middle-button capture cannot be replaced or released by right or left buttons.
    CHECK(ui.process_layout_surface_pointer({.kind = noveltea::WorldPointerEventKind::MouseDown,
                                             .pointer_id = 0,
                                             .admitted = true,
                                             .button = SDL_BUTTON_MIDDLE},
                                            "panel", k1_uv)
              .consumed);
    CHECK(ui.has_layout_surface_capture());
    CHECK_FALSE(ui.has_layout_surface_focus());
    (void)ui.process_layout_surface_pointer({.kind = noveltea::WorldPointerEventKind::MouseUp,
                                             .pointer_id = 0,
                                             .primary = true,
                                             .admitted = true,
                                             .button = SDL_BUTTON_LEFT},
                                            "panel", k1_uv);
    CHECK(ui.has_layout_surface_capture());
    CHECK(k1_clicks == 0);
    (void)ui.process_layout_surface_pointer({.kind = noveltea::WorldPointerEventKind::MouseUp,
                                             .pointer_id = 0,
                                             .admitted = true,
                                             .button = SDL_BUTTON_MIDDLE},
                                            "panel", k1_uv);
    CHECK_FALSE(ui.has_layout_surface_capture());

    // Deliberate primary press focuses k1, blurs screen-input, and routes keys to k1.
    const auto pressed =
        ui.process_layout_surface_pointer({.kind = noveltea::WorldPointerEventKind::MouseDown,
                                           .pointer_id = 0,
                                           .primary = true,
                                           .admitted = true,
                                           .button = SDL_BUTTON_LEFT},
                                          "panel", k1_uv);
    CHECK(pressed.focus_handoff);
    CHECK(ui.has_layout_surface_focus());
    CHECK_FALSE(screen_input->IsPseudoClassSet("focus"));
    SDL_Event key_a{};
    key_a.type = SDL_EVENT_KEY_DOWN;
    key_a.key.key = SDLK_A;
    key_a.key.scancode = SDL_SCANCODE_A;
    const auto key_res = ui.process_event(key_a);
    CHECK(key_res.consumed);
    CHECK(key_res.panel_consumed_key);
    CHECK(k1_keys == 1);

    // Passive republish with the same occurrence preserves capture; Escape cancels & restores.
    ui.set_layout_mount_context("panel", mount);
    noveltea::RuntimeUiGameplayValues pub;
    pub.revision = 1;
    pub.view.mode = "running";
    REQUIRE(ui.apply_gameplay_ui_values(pub));
    CHECK(ui.has_layout_surface_capture());
    SDL_Event esc{};
    esc.type = SDL_EVENT_KEY_DOWN;
    esc.key.key = SDLK_ESCAPE;
    esc.key.scancode = SDL_SCANCODE_ESCAPE;
    const auto esc_res = ui.process_event(esc);
    CHECK(esc_res.consumed);
    CHECK(esc_res.panel_consumed_key);
    CHECK(esc_res.focus_handoff);
    CHECK_FALSE(ui.has_layout_surface_capture());
    CHECK_FALSE(ui.has_layout_surface_focus());
    CHECK(k1_clicks == 0);
    CHECK(screen_input->IsPseudoClassSet("focus"));

    // Cancellation near k2 never fires a click on either target.
    (void)ui.process_layout_surface_pointer({.kind = noveltea::WorldPointerEventKind::MouseDown,
                                             .pointer_id = 0,
                                             .primary = true,
                                             .admitted = true,
                                             .button = SDL_BUTTON_LEFT},
                                            "panel", k1_uv);
    (void)ui.process_layout_surface_pointer({.kind = noveltea::WorldPointerEventKind::MouseMove,
                                             .pointer_id = 0,
                                             .primary = true,
                                             .admitted = true},
                                            "panel", k2_uv);
    ui.cancel_layout_surface_interaction(true, true);
    CHECK(k1_clicks == 0);
    CHECK(k2_clicks == 0);
    CHECK(screen_input->IsPseudoClassSet("focus"));

    // Gameplay pause clears Gameplay-clock panel capture and focus, restoring screen-input.
    (void)ui.process_layout_surface_pointer({.kind = noveltea::WorldPointerEventKind::MouseDown,
                                             .pointer_id = 0,
                                             .primary = true,
                                             .admitted = true,
                                             .button = SDL_BUTTON_LEFT},
                                            "panel", k1_uv);
    REQUIRE(ui.has_layout_surface_capture());
    REQUIRE(ui.has_layout_surface_focus());
    ui.sync_layout_surface_eligibility(true, true, true);
    CHECK_FALSE(ui.has_layout_surface_capture());
    CHECK_FALSE(ui.has_layout_surface_focus());
    CHECK(k1_clicks == 0);
    CHECK(screen_input->IsPseudoClassSet("focus"));

    // Load/Rollback replacement clears disposable capture and focus without leaking a click.
    (void)ui.process_layout_surface_pointer({.kind = noveltea::WorldPointerEventKind::MouseDown,
                                             .pointer_id = 0,
                                             .primary = true,
                                             .admitted = true,
                                             .button = SDL_BUTTON_LEFT},
                                            "panel", k1_uv);
    REQUIRE(ui.has_layout_surface_capture());
    pub.revision = 2;
    REQUIRE(ui.replace_gameplay_ui_values(pub));
    CHECK_FALSE(ui.has_layout_surface_capture());
    CHECK_FALSE(ui.has_layout_surface_focus());
    CHECK(k1_clicks == 0);

    // Replacing the panel under the same name invalidates the prior capture and never clicks.
    (void)ui.process_layout_surface_pointer({.kind = noveltea::WorldPointerEventKind::MouseDown,
                                             .pointer_id = 0,
                                             .primary = true,
                                             .admitted = true,
                                             .button = SDL_BUTTON_LEFT},
                                            "panel", k1_uv);
    REQUIRE(ui.has_layout_surface_capture());
    int replacement_clicks = 0;
    REQUIRE(ui.load_document_from_memory_for_layout(
        "panel", kKeypadDoc, "preview://panel.rml", true, policy, kSurfaceGroup,
        noveltea::core::MountedLayoutOwner::Gameplay, {}, 0, {640, 360}));
    CHECK_FALSE(ui.has_layout_surface_capture());
    CHECK_FALSE(ui.has_layout_surface_focus());
    REQUIRE(RuntimeUiFacadeAccess::add_event_listener(ui, "panel", "k1", "click",
                                                      [&] { ++replacement_clicks; }) != 0);
    (void)ui.process_layout_surface_pointer({.kind = noveltea::WorldPointerEventKind::MouseUp,
                                             .pointer_id = 0,
                                             .primary = true,
                                             .admitted = true,
                                             .button = SDL_BUTTON_LEFT},
                                            "panel", k1_uv);
    CHECK(replacement_clicks == 0);
    CHECK(k1_clicks == 0);

    // Mount occurrence change under the same document ID cancels live capture.
    (void)ui.process_layout_surface_pointer({.kind = noveltea::WorldPointerEventKind::MouseDown,
                                             .pointer_id = 0,
                                             .primary = true,
                                             .admitted = true,
                                             .button = SDL_BUTTON_LEFT},
                                            "panel", k1_uv);
    REQUIRE(ui.has_layout_surface_capture());
    mount.occurrence = noveltea::core::LayoutMountOccurrenceId::from_number(2);
    ui.set_layout_mount_context("panel", mount);
    CHECK_FALSE(ui.has_layout_surface_capture());
    CHECK_FALSE(ui.has_layout_surface_focus());

    // Clicking an obscuring screen overlay control blurs panel focus without clobbering it.
    (void)ui.process_layout_surface_pointer({.kind = noveltea::WorldPointerEventKind::MouseDown,
                                             .pointer_id = 0,
                                             .primary = true,
                                             .admitted = true,
                                             .button = SDL_BUTTON_LEFT},
                                            "panel", k1_uv);
    REQUIRE(ui.has_layout_surface_focus());
    const auto overlay_uv = center_uv("screen", "overlay-btn");
    SDL_Event overlay_move{};
    overlay_move.type = SDL_EVENT_MOUSE_MOTION;
    overlay_move.motion.x = overlay_uv.x * 1280.f;
    overlay_move.motion.y = overlay_uv.y * 720.f;
    (void)ui.process_event(overlay_move);
    SDL_Event overlay_down{};
    overlay_down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    overlay_down.button.button = SDL_BUTTON_LEFT;
    overlay_down.button.x = overlay_uv.x * 1280.f;
    overlay_down.button.y = overlay_uv.y * 720.f;
    CHECK(ui.process_event(overlay_down).consumed);
    CHECK_FALSE(ui.has_layout_surface_focus());
    CHECK_FALSE(screen_input->IsPseudoClassSet("focus"));
    ui.bind_input_sink(nullptr);
}

TEST_CASE("RuntimeUI input sink rebinding preserves gameplay revision and shell bindings")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_runtime_document(ui));
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "runtime_title", kShellBindingDocument, "preview://shell-binding.rml", true));

    noveltea::RuntimeUiGameplayValues values;
    values.revision = 1;
    values.view.mode = "running";
    REQUIRE(ui.apply_gameplay_ui_values(values));
    ui.set_runtime_notification("before-rebind");

    noveltea::core::RuntimeShellViewState shell_view;
    shell_view.status = "shell-ready";
    ui.apply_runtime_shell_view(shell_view);

    RecordingRuntimeUiInputSink input_sink;
    ui.bind_input_sink(&input_sink);
    ui.bind_input_sink(nullptr);
    ui.bind_input_sink(&input_sink);
    ui.begin_frame(noveltea::core::RuntimeClockUpdate{});

    auto* playback_driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(playback_driver);
    auto* shell_status = playback_driver->element("runtime_title", "nt-shell-status");
    REQUIRE(shell_status);
    CHECK(shell_status->GetInnerRML() == "shell-ready");

    ui.set_runtime_notification("after-rebind");
    ui.begin_frame(noveltea::core::RuntimeClockUpdate{});

    auto* notification = playback_driver->element("runtime_game", "rt_notification");
    REQUIRE(notification);
    CHECK(playback_driver->element("runtime_game", "rt_mode") == nullptr);
    CHECK(notification->GetInnerRML() == "after-rebind");

    values.revision = 2;
    values.view.mode = "current";
    REQUIRE(ui.apply_gameplay_ui_values(values));
    values.revision = 1;
    values.view.mode = "stale";
    CHECK_FALSE(ui.apply_gameplay_ui_values(values));
    CHECK(notification->GetInnerRML() == "after-rebind");
}

TEST_CASE(
    "RuntimeUI baseline preserves content width when the Load menu enables a vertical scrollbar")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_builtin_system_document(ui, "runtime_load_menu",
                                                                "system:/ui/menu/load-menu.rml"));
    noveltea::core::RuntimeShellViewState view;
    view.checkpoint = noveltea::core::CheckpointRuntimeObservation{
        .readiness = {noveltea::core::CheckpointReadinessRevision::from_number(8), {}},
        .presentation = {noveltea::core::CheckpointStatusRevision::from_number(4),
                         {},
                         std::nullopt},
        .retained_revision = noveltea::core::SaveCheckpointRevision::from_number(2),
        .replay_distance = {0, 0, std::chrono::milliseconds{0}},
        .thumbnail_available = false,
        .thumbnail_capture_pending = false};
    view.slots.push_back({.slot = noveltea::core::TypedSaveSlotId::autosave(), .occupied = false});
    for (int slot = 1; slot <= 20; ++slot)
        view.slots.push_back(
            {.slot = noveltea::core::TypedSaveSlotId::manual(slot), .occupied = false});
    ui.apply_runtime_shell_view(view);
    ui.begin_frame(noveltea::core::RuntimeClockUpdate{});

    auto* playback_driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(playback_driver);
    auto* document = playback_driver->document("runtime_load_menu");
    REQUIRE(document);
    auto* panel = document->QuerySelector(".nt-shell-panel");
    auto* summary = document->GetElementById("nt-checkpoint-summary");
    REQUIRE(panel);
    REQUIRE(summary);
    CHECK(panel->GetBox().GetSize(Rml::BoxArea::Content).x == Catch::Approx(720.0f));
    CHECK(summary->GetBox().GetSize(Rml::BoxArea::Border).x > 500.0f);
    CHECK(summary->GetBox().GetSize(Rml::BoxArea::Border).y < 40.0f);
}

TEST_CASE("RuntimeUI built-in settings controls follow loaded project accessibility policy")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_builtin_system_document(
        ui, "runtime_settings_menu", "system:/ui/menu/settings-menu.rml"));

    const auto settings = noveltea::core::RuntimeUserSettings::create(1.0, 1.4);
    REQUIRE(settings);
    noveltea::core::RuntimeShellViewState view;
    view.settings = settings.value();
    view.accessibility = {
        .ui_scale = {.enabled = false, .minimum = 0.8, .maximum = 1.5},
        .text_scale = {.enabled = true, .minimum = 1.1, .maximum = 1.8},
    };
    view.status = "settings-ready";
    ui.apply_runtime_shell_view(view);
    ui.begin_frame(noveltea::core::RuntimeClockUpdate{});

    auto* playback_driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(playback_driver);
    auto* ui_control =
        playback_driver->element("runtime_settings_menu", "nt-settings-ui-scale-control");
    auto* text_control =
        playback_driver->element("runtime_settings_menu", "nt-settings-text-scale-control");
    auto* text_minimum =
        playback_driver->element("runtime_settings_menu", "nt-settings-text-scale-minimum");
    auto* text_maximum =
        playback_driver->element("runtime_settings_menu", "nt-settings-text-scale-maximum");
    auto* text_value = playback_driver->element("runtime_settings_menu", "nt-settings-text-scale");
    auto* shell_status = playback_driver->element("runtime_settings_menu", "nt-shell-status");
    REQUIRE(ui_control);
    REQUIRE(text_control);
    REQUIRE(text_minimum);
    REQUIRE(text_maximum);
    REQUIRE(text_value);
    REQUIRE(shell_status);
    CHECK_FALSE(ui_control->IsVisible());
    CHECK(text_control->IsVisible());
    CHECK(text_minimum->GetInnerRML() == "1.1");
    CHECK(text_maximum->GetInnerRML() == "1.8");
    CHECK(text_value->GetInnerRML() == "1.4");
    CHECK(shell_status->GetInnerRML() == "settings-ready");
}

TEST_CASE("RuntimeUI built-in settings dispatch typed player preferences")
{
    using namespace noveltea::core;
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_builtin_system_document(
        ui, "runtime_settings_menu", "system:/ui/menu/settings-menu.rml"));
    RecordingRuntimeUiInputSink input_sink;
    ui.bind_input_sink(&input_sink);
    RuntimeShellViewState view;
    auto preferences = view.settings.preferences();
    preferences.volumes.master = 0.5;
    preferences.voice_locale = "en";
    const auto settings = view.settings.with_preferences(preferences);
    REQUIRE(settings);
    view.settings = settings.value();
    view.input_actions = builtin_input_actions();
    view.available_voice_locales = {{.locale = "en",
                                     .native_name = "English",
                                     .display_name = "English",
                                     .right_to_left = false,
                                     .font_families = {}},
                                    {.locale = "ja",
                                     .native_name = "ja",
                                     .display_name = "ja",
                                     .right_to_left = false,
                                     .font_families = {}}};
    ui.apply_runtime_shell_view(view);
    ui.begin_frame(RuntimeClockUpdate{});
    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    const auto dispatch = [&](const char* id) {
        auto* button = driver->element("runtime_settings_menu", id);
        REQUIRE(button);
        input_sink.last_shell_command.reset();
        REQUIRE(button->DispatchEvent("click", Rml::Dictionary{}));
        REQUIRE(input_sink.last_shell_command);
        REQUIRE(input_sink.last_shell_command->holds<SetRuntimePlayerPreferenceShellCommand>());
        return input_sink.last_shell_command->get<SetRuntimePlayerPreferenceShellCommand>().change;
    };
    const auto master = std::get<RuntimeAudioVolumeChange>(dispatch("nt-settings-master-down"));
    CHECK(master.bus == RuntimeAudioVolumeBus::Master);
    CHECK(master.volume == Catch::Approx(0.45));
    for (const auto& [id, bus] :
         {std::pair{"nt-settings-music-down", RuntimeAudioVolumeBus::Music},
          std::pair{"nt-settings-ambience-down", RuntimeAudioVolumeBus::Ambience},
          std::pair{"nt-settings-voice-down", RuntimeAudioVolumeBus::Voice},
          std::pair{"nt-settings-sfx-down", RuntimeAudioVolumeBus::Sfx}}) {
        const auto change = std::get<RuntimeAudioVolumeChange>(dispatch(id));
        CHECK(change.bus == bus);
        CHECK(change.volume == Catch::Approx(0.95));
    }
    CHECK(std::get<double>(
              std::get<RuntimeTextRevealSpeedChange>(dispatch("nt-settings-speed-2")).speed) ==
          2.0);
    CHECK(std::holds_alternative<InstantTextReveal>(
        std::get<RuntimeTextRevealSpeedChange>(dispatch("nt-settings-speed-instant")).speed));
    CHECK(std::get<RuntimeAutoAdvanceDelayChange>(dispatch("nt-settings-delay-up")).milliseconds ==
          2000);
    CHECK(std::get<RuntimePlaybackFlagChange>(dispatch("nt-settings-skip_unseen")) ==
          RuntimePlaybackFlagChange{RuntimePlaybackFlag::SkipUnseen, true});
    CHECK(std::get<RuntimeVoiceLocaleChange>(dispatch("nt-settings-voice-ja")).locale == "ja");
    CHECK_FALSE(std::get<RuntimeVoiceLocaleChange>(dispatch("nt-settings-voice-follow")).locale);
    CHECK(std::get<RuntimeInputBindingEdit>(dispatch("nt-bind-keyboard-0-continue")) ==
          RuntimeInputBindingEdit{InputBindingEditKind::Capture, "continue", false, 0});
    CHECK(std::get<RuntimeInputBindingEdit>(dispatch("nt-bind-gamepad-1-rollback")) ==
          RuntimeInputBindingEdit{InputBindingEditKind::Capture, "rollback", true, 1});
    CHECK(std::get<RuntimeInputBindingEdit>(dispatch("nt-settings-reset-bindings")).kind ==
          InputBindingEditKind::ResetAll);
}

TEST_CASE("RuntimeUI built-in title and modal render and dispatch through the data model")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_title_document(ui));
    REQUIRE(RuntimeUiFacadeAccess::load_builtin_system_document(ui, "runtime_modal",
                                                                "system:/ui/menu/modal.rml"));

    RecordingRuntimeUiInputSink input_sink;
    ui.bind_input_sink(&input_sink);
    ui.bind_title_document("Project <One>", "Subtitle & more", "Begin");
    noveltea::core::RuntimeShellViewState view;
    view.status = "shell <ready>";
    view.confirmation = noveltea::core::RuntimeShellConfirmation{
        .kind = noveltea::core::RuntimeShellConfirmationKind::Quit,
        .slot = std::nullopt,
        .prompt = "Quit <now>?"};
    ui.apply_runtime_shell_view(std::move(view));
    ui.begin_frame(noveltea::core::RuntimeClockUpdate{});

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* project = driver->element("runtime_title", "nt-title-project");
    auto* subtitle = driver->element("runtime_title", "nt-title-subtitle");
    auto* start = driver->element("runtime_title", "nt-title-start");
    auto* title_status = driver->element("runtime_title", "nt-shell-status");
    auto* prompt = driver->element("runtime_modal", "nt-modal-prompt");
    REQUIRE(project);
    REQUIRE(subtitle);
    REQUIRE(start);
    REQUIRE(title_status);
    REQUIRE(prompt);
    CHECK(project->GetInnerRML() == "Project &lt;One&gt;");
    CHECK(subtitle->GetInnerRML() == "Subtitle &amp; more");
    CHECK(start->GetInnerRML() == "Begin");
    CHECK(title_status->GetInnerRML() == "shell &lt;ready&gt;");
    CHECK(prompt->GetInnerRML() == "Quit &lt;now&gt;?");

    REQUIRE(start->DispatchEvent("click", Rml::Dictionary{}));
    REQUIRE(input_sink.last_shell_command);
    CHECK(input_sink.last_shell_command->holds<noveltea::core::StartGameShellCommand>());
}

TEST_CASE("RuntimeUI binds gameplay values to the active authored Game HUD document")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "authored-game-hud", kAuthoredGameHudDocument,
        "project://generated/layouts/authored-game-hud.rml", true));
    ui.set_system_layout_documents({{.role = noveltea::core::compiled::SystemLayoutRole::GameHud,
                                     .document_id = "authored-game-hud"}});

    noveltea::RuntimeUiGameplayValues values;
    values.revision = 1;
    values.view.mode = "authored-room";
    REQUIRE(ui.apply_gameplay_ui_values(values));
    ui.set_runtime_notification("authored-notification");

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* mode = driver->element("authored-game-hud", "rt_mode");
    auto* notification = driver->element("authored-game-hud", "rt_notification");
    auto* background = driver->element("authored-game-hud", "rt_background_image");
    REQUIRE(mode);
    REQUIRE(notification);
    REQUIRE(background);
    REQUIRE(driver->document("authored-game-hud"));
    REQUIRE(driver->document("authored-game-hud")->GetContext());
    driver->document("authored-game-hud")->GetContext()->Update();
    CHECK(mode->GetInnerRML() == "authored-room");
    CHECK(notification->GetInnerRML() == "authored-notification");
    CHECK(background->GetInnerRML().find("sentinel") != std::string::npos);
    CHECK(driver->document("runtime_game") == nullptr);

    REQUIRE(ui.reload_documents_and_styles());
    mode = driver->element("authored-game-hud", "rt_mode");
    notification = driver->element("authored-game-hud", "rt_notification");
    REQUIRE(mode);
    REQUIRE(notification);
    REQUIRE(driver->document("authored-game-hud")->GetContext());
    driver->document("authored-game-hud")->GetContext()->Update();
    CHECK(mode->GetInnerRML() == "authored-room");
    CHECK(notification->GetInnerRML() == "authored-notification");
    background = driver->element("authored-game-hud", "rt_background_image");
    REQUIRE(background);
    CHECK(background->GetInnerRML().find("sentinel") != std::string::npos);
}

TEST_CASE("RuntimeUI renders gameplay collections in an ordinary non-system Layout")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "binder-characterization", kBinderCharacterizationDocument,
        "preview://binder-characterization.rml", true));

    const auto scene = noveltea::core::SceneId::create("scene");
    const auto scene_step = noveltea::core::SceneStepId::create("step");
    const auto scene_choice = noveltea::core::SceneChoiceOptionId::create("scene-enabled");
    const auto scene_choice_disabled =
        noveltea::core::SceneChoiceOptionId::create("scene-disabled");
    const auto dialogue = noveltea::core::DialogueId::create("dialogue");
    const auto block = noveltea::core::DialogueBlockId::create("block");
    const auto edge = noveltea::core::DialogueEdgeId::create("edge");
    const auto character = noveltea::core::CharacterId::create("alice");
    const auto pose = noveltea::core::CharacterPoseId::create("idle");
    const auto expression = noveltea::core::CharacterExpressionId::create("smile");
    const auto room = noveltea::core::RoomId::create("room");
    const auto target = noveltea::core::RoomId::create("target");
    const auto north = noveltea::core::RoomExitId::create("north");
    const auto south = noveltea::core::RoomExitId::create("south-disabled");
    const auto placement = noveltea::core::RoomPlacementId::create("placement");
    const auto interactable = noveltea::core::InteractableInstanceId::create("key");
    const auto hidden_interactable = noveltea::core::InteractableInstanceId::create("hidden-key");
    const auto player_inventory = noveltea::core::InventoryId::create("player");
    const auto verb = noveltea::core::VerbId::create("inspect");
    const auto disabled_verb = noveltea::core::VerbId::create("use");
    const auto target_slot = noveltea::core::VerbSlotId::create("target");
    const auto map = noveltea::core::MapId::create("map");
    REQUIRE(scene);
    REQUIRE(scene_step);
    REQUIRE(scene_choice);
    REQUIRE(scene_choice_disabled);
    REQUIRE(dialogue);
    REQUIRE(block);
    REQUIRE(edge);
    REQUIRE(character);
    REQUIRE(pose);
    REQUIRE(expression);
    REQUIRE(room);
    REQUIRE(target);
    REQUIRE(north);
    REQUIRE(south);
    REQUIRE(placement);
    REQUIRE(interactable);
    REQUIRE(hidden_interactable);
    REQUIRE(player_inventory);
    REQUIRE(verb);
    REQUIRE(disabled_verb);
    REQUIRE(target_slot);
    REQUIRE(map);

    noveltea::RuntimeUiGameplayValues values;
    values.revision = 1;
    values.view.mode = "scene";
    values.view.can_continue = true;
    values.view.scene = noveltea::core::SceneView{
        .scene = scene.value(),
        .actors = {{.key = noveltea::core::CharacterActorKey{character.value()},
                    .character = character.value(),
                    .pose = pose.value(),
                    .expression = expression.value(),
                    .visible = true,
                    .presentation_complete = true}},
        .choice = noveltea::core::SceneChoiceState{
            .scene = scene.value(),
            .step = scene_step.value(),
            .options = {
                {.option = scene_choice.value(), .label = "Open <door>", .enabled = true},
                {.option = scene_choice_disabled.value(), .label = "Locked", .enabled = false}}}};
    values.view.dialogue = noveltea::core::DialogueView{
        .frame = std::bit_cast<noveltea::core::FlowFrameId>(std::uint64_t{2}),
        .dialogue = dialogue.value(),
        .choice = noveltea::core::DialogueChoiceState{
            .dialogue = dialogue.value(),
            .block = block.value(),
            .options = {{.edge = edge.value(), .label = "Dialogue choice", .enabled = true}}}};
    values.view.room = noveltea::core::RoomView{
        .room = room.value(),
        .description = "Room body",
        .description_markup = noveltea::core::TextMarkup::Plain,
        .placements = {{.placement = placement.value(),
                        .label = "Brass <Key>",
                        .occupants = {{.subject =
                                           noveltea::core::compiled::InteractableInteractionSubject{
                                               interactable.value()},
                                       .enabled = true,
                                       .visible = true},
                                      {.subject =
                                           noveltea::core::compiled::InteractableInteractionSubject{
                                               hidden_interactable.value()},
                                       .enabled = true,
                                       .visible = false}}}},
        .exits = {{north.value(), target.value(),
                   noveltea::core::compiled::RoomExitDirection::North, "North Hall", true},
                  {south.value(), target.value(),
                   noveltea::core::compiled::RoomExitDirection::South, "Blocked South", false}},
        .controls = {{verb.value(), "Inspect", {target_slot.value()}, true},
                     {disabled_verb.value(), "Use", {target_slot.value()}, false}}};
    values.view.inventory.items = {
        {.interactable = interactable.value(),
         .inventory = {noveltea::core::compiled::ProjectInventoryOwner{}, player_inventory.value()},
         .effective_room = std::nullopt,
         .display_name = "Inventory Key",
         .presentation = {},
         .enabled = true,
         .visible = true},
        {.interactable = hidden_interactable.value(),
         .inventory = {noveltea::core::compiled::ProjectInventoryOwner{}, player_inventory.value()},
         .effective_room = std::nullopt,
         .display_name = "Hidden",
         .presentation = {},
         .enabled = true,
         .visible = false}};
    values.view.selected_subjects = {
        noveltea::core::compiled::InteractableInteractionSubject{interactable.value()}};
    values.view.verb_offers = {{.verb = verb.value(),
                                .slot = target_slot.value(),
                                .label = "Inspect",
                                .binding_order = {target_slot.value()},
                                .rank = 10,
                                .primary = true},
                               {.verb = disabled_verb.value(),
                                .slot = target_slot.value(),
                                .label = "Use",
                                .binding_order = {target_slot.value()},
                                .rank = 0,
                                .primary = false}};
    values.view.verb_menu_open = true;
    values.view.interaction = noveltea::core::InteractionView{
        .verb = verb.value(), .notification = "Interaction fallback"};
    values.view.maps.push_back(
        noveltea::core::MapView{.map = map.value(),
                                .initial_mode = noveltea::core::compiled::InitialMapMode::Minimap,
                                .title = "Map <Title>"});
    REQUIRE(ui.apply_gameplay_ui_values(values));

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* document = driver->document("binder-characterization");
    REQUIRE(document);
    REQUIRE(document->GetContext());
    document->GetContext()->Update();
    CHECK(driver->element("binder-characterization", "rt_mode")->GetInnerRML() == "scene");
    CHECK(driver->element("binder-characterization", "rt_title")->GetInnerRML().empty());
    CHECK(driver->element("binder-characterization", "rt_notification")->GetInnerRML() ==
          "Interaction fallback");
    Rml::ElementList continue_buttons;
    document->GetElementsByClassName(continue_buttons, "continue");
    REQUIRE(continue_buttons.size() == 1);
    CHECK(continue_buttons.front()->IsVisible());
    Rml::ElementList options;
    document->GetElementsByClassName(options, "model-option");
    REQUIRE(options.size() == 3);
    const auto find_inner = [](const Rml::ElementList& elements, std::string_view inner) {
        const auto found = std::find_if(elements.begin(), elements.end(), [&](const auto* element) {
            return element->GetInnerRML() == inner;
        });
        return found == elements.end() ? nullptr : *found;
    };
    auto* enabled_option = find_inner(options, "Open &lt;door&gt;");
    auto* disabled_option = find_inner(options, "Locked");
    REQUIRE(enabled_option);
    REQUIRE(disabled_option);
    CHECK(enabled_option->IsVisible());
    CHECK_FALSE(enabled_option->HasAttribute("disabled"));
    CHECK(disabled_option->HasAttribute("disabled"));
    CHECK(disabled_option->IsClassSet("disabled"));
    Rml::ElementList dialogue_options;
    document->GetElementsByClassName(dialogue_options, "model-dialogue-option");
    REQUIRE(dialogue_options.size() == 2);
    REQUIRE(find_inner(dialogue_options, "Dialogue choice"));
    CHECK(driver->element("binder-characterization", "rt_text_panel")
              ->GetComputedValues()
              .pointer_events() == Rml::Style::PointerEvents::Auto);
    Rml::ElementList actors;
    document->GetElementsByClassName(actors, "model-actor");
    REQUIRE(actors.size() == 2);
    const auto actor = std::find_if(actors.begin(), actors.end(), [](const Rml::Element* element) {
        return element->GetAttribute<Rml::String>("data-character-id", "") == "alice";
    });
    REQUIRE(actor != actors.end());
    CHECK((*actor)->GetAttribute<Rml::String>("data-slot-id", "") == "alice");
    CHECK((*actor)->GetAttribute<Rml::String>("data-presentation-complete", "") == "1");

    Rml::ElementList exits;
    document->GetElementsByClassName(exits, "model-exit");
    REQUIRE(exits.size() == 3);
    const auto find_exit = [&](std::string_view id) {
        const auto found =
            std::find_if(exits.begin(), exits.end(), [&](const Rml::Element* element) {
                return element->GetAttribute<Rml::String>("data-exit-id", "") == id;
            });
        return found == exits.end() ? nullptr : *found;
    };
    auto* north_button = find_exit("north");
    auto* south_button = find_exit("south-disabled");
    REQUIRE(north_button);
    REQUIRE(south_button);
    CHECK(north_button->IsVisible());
    CHECK(north_button->GetInnerRML() == "N North Hall");
    CHECK_FALSE(south_button->IsVisible());
    CHECK(driver->element("binder-characterization", "rt_navigation")->IsVisible());

    Rml::ElementList objects;
    document->GetElementsByClassName(objects, "model-object");
    REQUIRE(objects.size() == 2);
    auto* room_object = find_inner(objects, "Brass &lt;Key&gt;");
    REQUIRE(room_object);
    CHECK(room_object->IsClassSet("selected"));
    Rml::ElementList inventory;
    document->GetElementsByClassName(inventory, "model-inventory");
    REQUIRE(inventory.size() == 2);
    auto* inventory_item = find_inner(inventory, "Inventory Key");
    REQUIRE(inventory_item);
    CHECK(inventory_item->IsClassSet("selected"));
    Rml::ElementList actions;
    document->GetElementsByClassName(actions, "model-action");
    REQUIRE(actions.size() == 3);
    auto* inspect_action = find_inner(actions, "Inspect");
    auto* use_action = find_inner(actions, "Use");
    REQUIRE(inspect_action);
    REQUIRE(use_action);
    CHECK(inspect_action->GetAttribute<Rml::String>("data-slot-id", "") == "target");
    CHECK(use_action->HasAttribute("disabled"));
    auto* selected_subject = driver->element("binder-characterization", "rt_selected_subject");
    REQUIRE(selected_subject);
    CHECK(selected_subject->GetAttribute<Rml::String>("data-subject-kind", "") == "interactable");
    CHECK(selected_subject->GetAttribute<Rml::String>("data-subject-id", "") == "key");
    CHECK(driver->element("binder-characterization", "rt_objects_group")->IsVisible());
    CHECK(driver->element("binder-characterization", "rt_inventory_group")->IsVisible());
    CHECK(driver->element("binder-characterization", "rt_actions_group")->IsVisible());
    CHECK(driver->element("binder-characterization", "rt_interaction_dock")->IsVisible());

    ui.set_runtime_notification("Output notification");
    document->GetContext()->Update();
    CHECK(driver->element("binder-characterization", "rt_notification")->GetInnerRML() ==
          "Output notification");

    values.revision = 2;
    values.view.scene.reset();
    values.view.can_continue = false;
    values.view.room->description.clear();
    REQUIRE(ui.apply_gameplay_ui_values(values));
    document->GetContext()->Update();
    dialogue_options.clear();
    document->GetElementsByClassName(dialogue_options, "model-dialogue-option");
    REQUIRE(dialogue_options.size() == 2);
    REQUIRE(find_inner(dialogue_options, "Dialogue choice"));
    CHECK_FALSE(continue_buttons.front()->IsVisible());
}

TEST_CASE("RuntimeUI renders Text Log entries declaratively from the NovelTea data model")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "text-log-model", kTextLogDataModelDocument, "preview://text-log-model.rml", true));

    const auto speaker = noveltea::core::CharacterId::create("alice");
    REQUIRE(speaker);
    noveltea::RuntimeUiGameplayValues values;
    values.revision = 1;
    values.view.text_log.entries = {
        noveltea::core::TextLogEntry{.kind = noveltea::core::TextLogEntryKind::Line,
                                     .origin = noveltea::core::SystemTextLogOrigin{},
                                     .speaker = speaker.value(),
                                     .text = "[b]First <unsafe>[/b] [obj=key][font=sys][size=42]"
                                             "[fx=shake][s][color=#abcdef]linked[/color][/s]"
                                             "[/fx][/size][/font][/obj][pause 1s lock][wait]"
                                             "[page][fast] [i]italic[/i] [u]underline[/u]"
                                             " [page 600ms][speed 2]timed[/speed][nw]",
                                     .markup = noveltea::core::TextMarkup::ActiveText},
        noveltea::core::TextLogEntry{.kind = noveltea::core::TextLogEntryKind::Choice,
                                     .origin = noveltea::core::SystemTextLogOrigin{},
                                     .text = "Second",
                                     .markup = noveltea::core::TextMarkup::Plain},
        noveltea::core::TextLogEntry{.kind = noveltea::core::TextLogEntryKind::Notification,
                                     .origin = noveltea::core::SystemTextLogOrigin{},
                                     .text = "Third",
                                     .markup = noveltea::core::TextMarkup::Plain}};
    REQUIRE(ui.apply_gameplay_ui_values(values));

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* document = driver->document("text-log-model");
    REQUIRE(document);
    REQUIRE(document->GetContext());
    document->GetContext()->Update();

    auto* empty = driver->element("text-log-model", "text-log-empty");
    REQUIRE(empty);
    CHECK_FALSE(empty->IsVisible());

    Rml::ElementList entries;
    document->GetElementsByClassName(entries, "text-log-entry");
    const auto find_entry = [&](std::string_view sequence) {
        const auto found = std::find_if(entries.begin(), entries.end(), [&](Rml::Element* element) {
            return element->GetAttribute<Rml::String>("data-sequence", "") == sequence;
        });
        return found == entries.end() ? nullptr : *found;
    };
    auto* first = find_entry("0");
    auto* second = find_entry("1");
    auto* third = find_entry("2");
    REQUIRE(first);
    REQUIRE(second);
    REQUIRE(third);
    CHECK(first->GetAttribute<Rml::String>("data-kind", "") == "line");
    CHECK(second->GetAttribute<Rml::String>("data-kind", "") == "choice");
    CHECK(third->GetAttribute<Rml::String>("data-kind", "") == "notification");
    CHECK(first->GetParentNode() == second->GetParentNode());
    CHECK(second->GetParentNode() == third->GetParentNode());
    CHECK(first->GetNextSibling() == second);
    CHECK(second->GetNextSibling() == third);

    Rml::ElementList speakers;
    first->GetElementsByClassName(speakers, "text-log-speaker");
    REQUIRE(speakers.size() == 1);
    CHECK(speakers.front()->IsVisible());
    CHECK(speakers.front()->GetInnerRML() == "alice");
    speakers.clear();
    second->GetElementsByClassName(speakers, "text-log-speaker");
    REQUIRE(speakers.size() == 1);
    CHECK_FALSE(speakers.front()->IsVisible());

    Rml::ElementList bodies;
    first->GetElementsByClassName(bodies, "text-log-body");
    REQUIRE(bodies.size() == 1);
    const auto first_body = bodies.front()->GetInnerRML();
    CHECK(first_body.find("nt-active-text__run--bold") != std::string::npos);
    CHECK(first_body.find("nt-active-text__run--strike") != std::string::npos);
    CHECK(first_body.find("nt-active-text__run--italic") != std::string::npos);
    CHECK(first_body.find("nt-active-text__run--underlined") != std::string::npos);
    CHECK(first_body.find("abcdef") != std::string::npos);
    CHECK(first_body.find("nt-active-text__run--object") == std::string::npos);
    CHECK(first_body.find("shake") == std::string::npos);
    CHECK(first_body.find("font-size") == std::string::npos);
    CHECK(first_body.find("[pause") == std::string::npos);
    for (const auto* tag : {"[wait]", "[page", "[fast]", "[nw]", "[speed", "[/speed]", "[font",
                            "[size", "[fx", "[obj"})
        CHECK(first_body.find(tag) == std::string::npos);
    CHECK(first_body.find("font-family") == std::string::npos);
    CHECK(first_body.find("data-alpha") == std::string::npos);
    Rml::ElementList unsafe_elements;
    bodies.front()->GetElementsByTagName(unsafe_elements, "unsafe");
    CHECK(unsafe_elements.empty());

    values.revision = 2;
    values.view.text_log.entries.clear();
    REQUIRE(ui.apply_gameplay_ui_values(values));
    document->GetContext()->Update();
    CHECK(empty->IsVisible());
    entries.clear();
    document->GetElementsByClassName(entries, "text-log-entry");
    CHECK(std::none_of(entries.begin(), entries.end(), [](Rml::Element* element) {
        return element->HasAttribute("data-sequence");
    }));
}

TEST_CASE("RuntimeUI projects accepted profile flags and recursive properties", "[profile]")
{
    using namespace noveltea;
    test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    using Value = core::PersistableValue;
    const auto ending = core::UnlockId::create("ending").value();
    const auto count = core::ProfilePropertyId::create("count").value();
    const auto data = core::ProfilePropertyId::create("data").value();
    RuntimeUiProfileValues view{
        .unlocks = {{ending, core::UnlockKind::Ending, "The End", "Completed", std::nullopt,
                     false}},
        .properties = {{count, Value{std::int64_t{3}}},
                       {data, Value{Value::Object{
                                  {"items", Value{Value::Array{Value{std::string("first")}}}}}}}},
        .seen_count = 2,
    };
    ui.apply_profile_values(view);
    constexpr auto document = R"RML(
<rml><head></head><body data-model="noveltea">
    <div id="available">{{ profile.available }}</div>
    <div id="flag">{{ profile.unlocked.ending }}</div>
    <div id="count">{{ profile.properties.count }}</div>
    <div id="nested">{{ profile.properties.data.items[0] }}</div>
    <div id="title">{{ profile.unlocks[0].title }}</div>
    <div id="kind">{{ profile.unlocks[0].kind }}</div>
    <div id="art" data-attr-data-url="profile.unlocks[0].asset_url"></div>
    <div id="seen">{{ profile.seen_count }}</div>
</body></rml>)RML";
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, "profile-probe", document,
                                                             "preview://profile-probe.rml", true));
    auto* driver = ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* probe = driver->document("profile-probe");
    REQUIRE(probe);
    probe->GetContext()->Update();
    const auto inner = [&](const char* id) {
        auto* element = driver->element("profile-probe", id);
        REQUIRE(element);
        return element->GetInnerRML();
    };
    CHECK(inner("count") == "3");
    CHECK(inner("nested") == "first");
    CHECK(inner("title") == "The End");
    CHECK(inner("kind") == "ending");
    auto* art = driver->element("profile-probe", "art");
    REQUIRE(art);
    CHECK(art->GetAttribute<Rml::String>("data-url", "").empty());
    CHECK(inner("seen") == "2");
    const auto before = inner("flag");
    view.unlocks.front().unlocked = true;
    view.unlocks.front().asset = core::AssetId::create("gallery").value();
    view.unlocks.front().asset_url = "project:/assets/gallery.png";
    view.properties.at(count) = Value{std::int64_t{8}};
    view.seen_count = 4;
    ui.apply_profile_values(view);
    probe->GetContext()->Update();
    CHECK(inner("flag") != before);
    CHECK(inner("count") == "8");
    CHECK(art->GetAttribute<Rml::String>("data-url", "") == "project:/assets/gallery.png");
    CHECK(inner("seen") == "4");
}

TEST_CASE("RuntimeUI projects Dialogue Window metadata and sanitized previous line",
          "[phase5a][dialogue-window]")
{
    using namespace noveltea;
    test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    constexpr auto document = R"RML(
<rml><head></head><body data-model="noveltea">
    <span id="mode">{{ gameplay.dialogue.presentation_mode }}</span>
    <span id="tone">{{ gameplay.dialogue.window_entries[0].meta.tone }}</span>
    <span id="nested">{{ gameplay.dialogue.window_entries[0].meta.nested.count }}</span>
    <span id="array">{{ gameplay.dialogue.window_entries[0].meta.values[1] }}</span>
    <span id="seen">{{ gameplay.dialogue.window_entries[0].seen ? 'true' : 'false' }}</span>
    <span id="current-seen">{{ gameplay.dialogue.window_entries[1].seen ? 'true' : 'false' }}</span>
    <span id="previous-seen">{{ gameplay.dialogue.previous_line.seen ? 'true' : 'false' }}</span>
    <span id="age">{{ gameplay.dialogue.window_entries[0].age }}</span>
    <div id="previous" data-rml="gameplay.dialogue.previous_line.body_rml"></div>
    <div id="retained" data-rml="gameplay.dialogue.window_entries[0].body_rml"></div>
    <div id="current" data-rml="gameplay.dialogue.window_entries[1].body_rml"></div>
    <nt-active-text id="active"></nt-active-text>
</body></rml>)RML";
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, "window-probe", document,
                                                             "preview://window-probe.rml", true));
    ui.set_system_layout_documents(
        {{.role = core::compiled::SystemLayoutRole::Dialogue, .document_id = "window-probe"}});
    RuntimeUiGameplayValues values;
    values.revision = 1;
    values.view.mode = "dialogue";
    values.view.can_continue = true;
    const auto dialogue = core::DialogueId::create("intro").value();
    const std::string prior = "[b]First <unsafe>[/b][fx=shake]text[/fx][pause 1s lock]";
    const core::DialogueWindowEntry retained{
        .sequence = 1,
        .kind = core::DialogueWindowEntryKind::Line,
        .record_id = dialogue,
        .item_id = "first",
        .markup = core::TextMarkup::ActiveText,
        .raw_text = prior,
        .presentation_mode = "nvl",
        .meta = {{"tone", core::PersistableValue{std::string("quiet")}},
                 {"nested", core::PersistableValue{core::PersistableValue::Object{
                                {"count", core::PersistableValue{std::int64_t{3}}}}}},
                 {"values", core::PersistableValue{core::PersistableValue::Array{
                                core::PersistableValue{std::int64_t{4}},
                                core::PersistableValue{std::int64_t{5}}}}}}};
    auto current = retained;
    current.sequence = 2;
    current.item_id = "second";
    current.seen_key = "shared";
    current.markup = core::TextMarkup::Plain;
    current.raw_text = "Second";
    values.view.dialogue = core::DialogueView{
        .frame = std::bit_cast<core::FlowFrameId>(std::uint64_t{1}),
        .dialogue = dialogue,
        .segment = core::DialogueSegmentId::create("second").value(),
        .line = core::PresentedTextState{std::nullopt, "Second", core::TextMarkup::Plain},
        .window_entries = {{retained, prior, false}, {current, "Second", true}},
        .previous_line = core::DialogueView::WindowEntry{retained, prior, false},
        .presentation_mode = "nvl"};
    REQUIRE(ui.apply_gameplay_ui_values(values));
    auto* driver = ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* probe = driver->document("window-probe");
    REQUIRE(probe);
    probe->GetContext()->Update();
    const auto inner = [&](const char* id) {
        auto* element = driver->element("window-probe", id);
        REQUIRE(element);
        return element->GetInnerRML();
    };
    CHECK(inner("mode") == "nvl");
    CHECK(inner("tone") == "quiet");
    CHECK(inner("nested") == "3");
    CHECK(inner("array") == "5");
    CHECK(inner("age") == "1");
    CHECK(inner("seen") == "false");
    CHECK(inner("current-seen") == "false");
    RuntimeUiProfileValues profile;
    profile.seen_content.insert(
        core::SeenDialogueLine{dialogue, core::DialogueSegmentId::create("first").value()});
    profile.seen_content.insert(core::SeenExplicitKey{dialogue, "shared"});
    profile.seen_count = profile.seen_content.size();
    ui.apply_profile_values(profile);
    probe->GetContext()->Update();
    CHECK(inner("seen") == "true");
    CHECK(inner("previous-seen") == "true");
    CHECK(inner("current-seen") == "true");
    // The same window, restored at an older gameplay revision, uses the current profile.
    REQUIRE(ui.replace_gameplay_ui_values(values));
    probe->GetContext()->Update();
    CHECK(inner("seen") == "true");
    CHECK(inner("current-seen") == "true");
    ui.apply_profile_values(std::nullopt);
    probe->GetContext()->Update();
    CHECK(inner("seen") == "false");
    CHECK(inner("current-seen") == "false");
    CHECK(inner("current").empty());
    CHECK(inner("retained") == inner("previous"));
    CHECK(inner("retained").find("nt-active-text__run--bold") != std::string::npos);
    CHECK(inner("retained").find("shake") == std::string::npos);
    CHECK(inner("retained").find("[pause") == std::string::npos);
    Rml::ElementList unsafe;
    probe->GetElementsByTagName(unsafe, "unsafe");
    CHECK(unsafe.empty());
    auto* active = driver->element("window-probe", "active");
    REQUIRE(active);
    CHECK(active->HasAttribute("data-awaiting-continue"));
}

TEST_CASE("RuntimeUI Hide UI suppresses gameplay documents without lifecycle events")
{
    using namespace noveltea;
    using Role = core::compiled::SystemLayoutRole;
    test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    constexpr auto rml = R"RML(<rml><head></head><body data-model="noveltea">
        <span id="hidden">{{ gameplay.ui_hidden ? 'hidden' : 'visible' }}</span>
        <button id="action">Action</button>
    </body></rml>)RML";
    for (const auto* id : {"hud", "dialogue", "scene", "choice", "shell", "replacement"}) {
        REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, id, rml,
                                                                 "preview://hide-ui.rml", true));
    }
    ui.set_system_layout_documents({{Role::GameHud, "hud"},
                                    {Role::Dialogue, "dialogue"},
                                    {Role::SceneText, "scene"},
                                    {Role::SceneChoice, "choice"},
                                    {Role::PauseMenu, "shell"}});
    RuntimeUiGameplayValues values;
    values.revision = 1;
    values.view.mode = "dialogue";
    REQUIRE(ui.apply_gameplay_ui_values(values));
    auto* driver = ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    int lifecycle = 0;
    REQUIRE(RuntimeUiFacadeAccess::add_event_listener(ui, "dialogue", "", "show",
                                                      [&] { ++lifecycle; }));
    REQUIRE(RuntimeUiFacadeAccess::add_event_listener(ui, "dialogue", "", "hide",
                                                      [&] { ++lifecycle; }));
    REQUIRE(ui.hide_document("choice"));
    ui.set_gameplay_ui_hidden(true);
    CHECK(ui.gameplay_ui_hidden());
    for (const auto* id : {"hud", "dialogue", "scene", "choice"})
        CHECK_FALSE(driver->document(id)->IsVisible());
    CHECK(driver->document("shell")->IsVisible());
    CHECK_FALSE(ui.active_text_direct_render_enabled());
    driver->document("shell")->GetContext()->Update();
    CHECK(driver->element("shell", "hidden")->GetInnerRML() == "hidden");
    CHECK(lifecycle == 0);

    // Normal layout lifecycle changes while hidden update the underlying
    // visibility, without revealing the document prematurely.
    REQUIRE(ui.show_document("choice"));
    CHECK_FALSE(driver->document("choice")->IsVisible());
    REQUIRE(ui.hide_document("choice"));
    CHECK_FALSE(driver->document("choice")->IsVisible());

    // A normal publication and a role replacement must not expose hidden UI.
    values.revision = 2;
    REQUIRE(ui.apply_gameplay_ui_values(values));
    ui.set_system_layout_documents({{Role::GameHud, "hud"},
                                    {Role::Dialogue, "dialogue"},
                                    {Role::SceneText, "replacement"},
                                    {Role::SceneChoice, "choice"},
                                    {Role::PauseMenu, "shell"}});
    CHECK_FALSE(driver->document("replacement")->IsVisible());
    REQUIRE(ui.show_document("scene"));
    ui.set_gameplay_ui_hidden(false);
    CHECK_FALSE(ui.gameplay_ui_hidden());
    CHECK(driver->document("hud")->IsVisible());
    CHECK(driver->document("dialogue")->IsVisible());
    CHECK(driver->document("replacement")->IsVisible());
    CHECK_FALSE(driver->document("choice")->IsVisible());
    CHECK(lifecycle == 0);
    driver->document("shell")->GetContext()->Update();
    CHECK(driver->element("shell", "hidden")->GetInnerRML() == "visible");
}

TEST_CASE("RuntimeUI VN strips dispatch typed actions and provide a custom Layout fallback",
          "[phase5a][playback]")
{
    using namespace noveltea;
    using Role = core::compiled::SystemLayoutRole;
    test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    const core::compiled::Localization localization{
        .source_locale = "en",
        .default_locale = "en",
        .locales = {{.locale = "en", .supported = true}, {.locale = "pt-BR", .supported = true}},
        .catalogs = {{.locale = "en", .entries = {}}}};
    ui.bind_message_localization(localization, "en");
    const auto metrics = make_presentation_metrics(
        make_host_surface_metrics(1920, 1080, 1920, 1080), {.reference = {.size = {1920, 1080}}});
    REQUIRE(metrics);
    ui.resize(metrics.value());
    RecordingRuntimeUiInputSink sink;
    ui.bind_input_sink(&sink);
    const core::MountedLayoutPolicy policy{.plane = core::PresentationPlane::GameUi,
                                           .clock = core::LayoutClockDomain::Gameplay,
                                           .input = core::LayoutInputMode::Normal};
    REQUIRE(ui.load_builtin_for_layout(presentation::RuntimeLayoutBuiltinDocument::Dialogue, true,
                                       policy, 0, core::MountedLayoutOwner::Gameplay));
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "custom-vn", "<rml><head></head><body><nt-active-text/></body></rml>",
        "preview://custom-vn.rml", true));
    ui.set_system_layout_documents({{Role::Dialogue, "runtime_dialogue"}});
    RuntimeUiGameplayValues values;
    values.revision = 1;
    values.view.mode = "dialogue";
    values.view.can_continue = true;
    values.view.text_log.can_rollback = true;
    values.view.text_log.can_rollforward = true;
    values.view.dialogue = core::DialogueView{
        .frame = std::bit_cast<core::FlowFrameId>(std::uint64_t{1}),
        .dialogue = core::DialogueId::create("intro").value(),
        .segment = core::DialogueSegmentId::create("line").value(),
        .reveal_progress = 1.0,
        .line = core::PresentedTextState{std::nullopt, "Text", core::TextMarkup::Plain}};
    REQUIRE(ui.apply_gameplay_ui_values(values));
    core::RuntimeShellViewState shell;
    shell.slots.push_back({.slot = core::TypedSaveSlotId::quicksave(), .occupied = true});
    ui.apply_runtime_shell_view(shell);
    core::RuntimePlayerPreferences preferences;
    host::VnPlaybackFrame playback{.context = host::VnPlaybackContext::Text,
                                   .generation = 1,
                                   .line = host::VnLineOccurrence{1, 1, "en"},
                                   .seen = true};
    const auto tick = [&] { ui.begin_frame({}, false, preferences, playback); };
    tick();
    auto* driver = ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    constexpr auto builtin = "runtime_dialogue";
    constexpr auto fallback = "runtime_vn_fallback_controls";
    const auto label = [&](const char* doc, const char* id) {
        auto* button = driver->element(doc, id);
        REQUIRE(button);
        REQUIRE(button->GetFirstChild());
        return button->GetFirstChild()->GetInnerRML();
    };
    CHECK(label(builtin, "vn-hide") == "Hide");
    ui.bind_message_localization(localization, "pt-BR");
    tick();
    CHECK(label(builtin, "vn-hide") == "Ocultar");
    CHECK((!driver->document(fallback) || !driver->document(fallback)->IsVisible()));
    const auto click = [&](const char* doc, const char* id) {
        auto* button = driver->element(doc, id);
        REQUIRE(button);
        REQUIRE(button->DispatchEvent("click", Rml::Dictionary{}));
    };
    click(builtin, "vn-back");
    REQUIRE(sink.last_gameplay_input);
    CHECK(sink.last_gameplay_input->holds<core::RollbackInput>());
    click(builtin, "vn-forward");
    CHECK(sink.last_gameplay_input->holds<core::RollforwardInput>());
    click(builtin, "vn-log");
    REQUIRE(sink.last_shell_command);
    CHECK(sink.last_shell_command->holds<core::OpenTextLogShellCommand>());
    click(builtin, "vn-quicksave");
    CHECK(sink.last_gameplay_input->holds<core::SaveRuntimeInput>());
    click(builtin, "vn-quickload");
    CHECK(sink.last_gameplay_input->holds<core::LoadRuntimeInput>());
    const auto before = sink.gameplay_inputs;
    click(builtin, "vn-auto");
    tick();
    CHECK(driver->element(builtin, "vn-auto")->IsClassSet("active"));
    click(builtin, "vn-auto");
    tick();
    CHECK_FALSE(driver->element(builtin, "vn-auto")->IsClassSet("active"));
    CHECK(sink.gameplay_inputs == before);
    click(builtin, "vn-hide");
    tick();
    CHECK(ui.gameplay_ui_hidden());
    CHECK_FALSE(driver->document(builtin)->IsVisible());
    CHECK(sink.gameplay_inputs == before);
    ui.set_gameplay_ui_hidden(false);
    REQUIRE(ui.hide_document(builtin));
    ui.set_system_layout_documents({{Role::Dialogue, "custom-vn"}});
    tick();
    tick();
    REQUIRE(driver->document(fallback));
    CHECK(driver->document(fallback)->IsVisible());
    CHECK(label(fallback, "vn-hide") == "Ocultar");
    CHECK(label(fallback, "vn-continue") == "Avançar");
    ui.bind_message_localization(localization, "en");
    tick();
    CHECK(label(fallback, "vn-continue") == "Next");
    // A physical touch must be claimed by the fallback before the VN
    // gesture router can interpret it as a generic Continue.
    auto* back = driver->element(fallback, "vn-back");
    REQUIRE(back);
    const auto offset = back->GetAbsoluteOffset(Rml::BoxArea::Content);
    const auto size = back->GetBox().GetSize(Rml::BoxArea::Content);
    REQUIRE(size.x > 0);
    REQUIRE(size.y > 0);
    SDL_Event touch{};
    touch.type = SDL_EVENT_FINGER_DOWN;
    touch.tfinger.fingerID = 101;
    touch.tfinger.x = (offset.x + size.x * 0.5f) / 1920.0f;
    touch.tfinger.y = (offset.y + size.y * 0.5f) / 1080.0f;
    const auto down = ui.process_event(touch);
    touch.type = SDL_EVENT_FINGER_UP;
    const auto up = ui.process_event(touch);
    CHECK((down.consumed || up.consumed));
    REQUIRE(up.runtime_inputs.size() == 1);
    CHECK(up.runtime_inputs.front().holds<core::RollbackInput>());
    click(fallback, "vn-skip");
    tick();
    CHECK(driver->element(fallback, "vn-skip")->IsClassSet("active"));
    click(fallback, "vn-skip");
    tick();
    CHECK_FALSE(driver->element(fallback, "vn-skip")->IsClassSet("active"));
    click(fallback, "vn-hide");
    tick();
    CHECK_FALSE(driver->document(fallback)->IsVisible());
    CHECK_FALSE(driver->document("custom-vn")->IsVisible());
    ui.set_gameplay_ui_hidden(false);
    tick();
    CHECK(driver->document(fallback)->IsVisible());
    // Scene Text gets the same host-owned controls.
    REQUIRE(ui.load_builtin_for_layout(presentation::RuntimeLayoutBuiltinDocument::SceneText, true,
                                       policy, 0, core::MountedLayoutOwner::Gameplay));
    REQUIRE(ui.hide_document("custom-vn"));
    ui.set_system_layout_documents({{Role::SceneText, "runtime_scene_text"}});
    values.revision = 2;
    values.view.mode = "scene";
    values.view.dialogue.reset();
    values.view.scene = core::SceneView{
        .scene = core::SceneId::create("scene").value(),
        .text_step = core::SceneStepId::create("text").value(),
        .text = core::PresentedTextState{std::nullopt, "Scene text", core::TextMarkup::Plain}};
    playback.line->wait = 2;
    REQUIRE(ui.apply_gameplay_ui_values(values));
    tick();
    CHECK(driver->document(fallback)->IsVisible());
    click(fallback, "vn-log");
    CHECK(sink.last_shell_command->holds<core::OpenTextLogShellCommand>());
    // Auto must wait for the current cue and a fresh delay after its finish.
    preferences.text_reveal_speed = core::InstantTextReveal{};
    preferences.auto_advance_delay_ms = 500;
    playback.voice_pending = true;
    click(fallback, "vn-auto");
    const auto auto_before = sink.gameplay_inputs;
    using namespace std::chrono_literals;
    const auto elapsed = [&](std::chrono::microseconds delta) {
        ui.begin_frame({.gameplay_delta = delta}, false, preferences, playback);
    };
    elapsed(1s);
    CHECK(sink.gameplay_inputs == auto_before);
    preferences.voice_locale = "ja";
    elapsed(1s);
    CHECK(sink.gameplay_inputs == auto_before);
    playback.voice_pending = false;
    elapsed(1s);
    CHECK(sink.gameplay_inputs == auto_before);
    elapsed(499ms);
    CHECK(sink.gameplay_inputs == auto_before);
    // A rollback replacement invalidates the prior delay but preserves Auto.
    REQUIRE(ui.replace_gameplay_ui_values(values));
    playback.generation = playback.line->generation = 2;
    elapsed(1ms);
    CHECK(sink.gameplay_inputs == auto_before);
    elapsed(500ms);
    CHECK(sink.gameplay_inputs == auto_before + 1);
    REQUIRE(sink.last_gameplay_input);
    CHECK(sink.last_gameplay_input->holds<core::ContinueInput>());
    shell.screen = core::RuntimeShellScreen::Pause;
    ui.apply_runtime_shell_view(shell);
    CHECK_FALSE(driver->document(fallback)->IsVisible());
    ui.bind_input_sink(nullptr);
}

TEST_CASE("RuntimeUI isolates ActiveText and provisional Map updates to supported system roles")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "component-game-hud", kCustomComponentScopeDocument,
        "project://generated/layouts/component-game-hud.rml", true));
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "component-text-log", kCustomComponentScopeDocument,
        "project://generated/layouts/component-text-log.rml", true));
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "component-arbitrary", kCustomComponentScopeDocument,
        "project://generated/layouts/component-arbitrary.rml", true));
    ui.set_system_layout_documents({{.role = noveltea::core::compiled::SystemLayoutRole::GameHud,
                                     .document_id = "component-game-hud"},
                                    {.role = noveltea::core::compiled::SystemLayoutRole::TextLog,
                                     .document_id = "component-text-log"}});

    const auto map_id = noveltea::core::MapId::create("gameplay-map");
    const auto room_id = noveltea::core::RoomId::create("room");
    REQUIRE(map_id);
    REQUIRE(room_id);
    noveltea::RuntimeUiGameplayValues values;
    values.revision = 1;
    values.view.can_continue = true;
    values.view.maps.push_back(
        noveltea::core::MapView{.map = map_id.value(),
                                .initial_mode = noveltea::core::compiled::InitialMapMode::Minimap,
                                .current_room = room_id.value(),
                                .title = "Scoped map"});
    REQUIRE(ui.apply_gameplay_ui_values(values));

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* game_active = driver->element("component-game-hud", "active");
    auto* text_log_active = driver->element("component-text-log", "active");
    auto* arbitrary_active = driver->element("component-arbitrary", "active");
    auto* game_map = driver->element("component-game-hud", "map");
    auto* text_log_map = driver->element("component-text-log", "map");
    auto* arbitrary_map = driver->element("component-arbitrary", "map");
    REQUIRE(game_active);
    REQUIRE(text_log_active);
    REQUIRE(arbitrary_active);
    REQUIRE(game_map);
    REQUIRE(text_log_map);
    REQUIRE(arbitrary_map);

    CHECK(game_active->HasAttribute("data-awaiting-continue"));
    CHECK_FALSE(text_log_active->HasAttribute("data-awaiting-continue"));
    CHECK_FALSE(arbitrary_active->HasAttribute("data-awaiting-continue"));
    CHECK(game_map->GetInnerRML().find("Scoped map") != std::string::npos);
    CHECK(text_log_map->GetInnerRML().find("Scoped map") != std::string::npos);
    CHECK(arbitrary_map->GetInnerRML().empty());

    ui.clear_gameplay_ui_values();
    CHECK(game_map->GetInnerRML().find("Scoped map") != std::string::npos);
    CHECK(text_log_map->GetInnerRML().find("Scoped map") != std::string::npos);
}

TEST_CASE("RuntimeUI routes ActiveText host across Scene Text, Dialogue, and Game HUD roles")
{
    using Role = noveltea::core::compiled::SystemLayoutRole;
    constexpr const char* host_rml = R"RML(
<rml><head></head><body>
    <nt-active-text id="active"></nt-active-text>
</body></rml>)RML";

    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    for (const char* id :
         {"route-hud", "route-dialogue", "route-dialogue-override", "route-scene-text"}) {
        REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
            ui, id, host_rml, std::string("project://generated/layouts/") + id + ".rml", true));
    }
    ui.set_system_layout_documents({{.role = Role::GameHud, .document_id = "route-hud"},
                                    {.role = Role::Dialogue, .document_id = "route-dialogue"},
                                    {.role = Role::SceneText, .document_id = "route-scene-text"}});

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* hud = driver->element("route-hud", "active");
    auto* dialogue = driver->element("route-dialogue", "active");
    auto* dialogue_override = driver->element("route-dialogue-override", "active");
    auto* scene_text = driver->element("route-scene-text", "active");
    REQUIRE(hud);
    REQUIRE(dialogue);
    REQUIRE(dialogue_override);
    REQUIRE(scene_text);

    const auto clear_markers = [&] {
        for (auto* el : {hud, dialogue, dialogue_override, scene_text})
            el->RemoveAttribute("data-awaiting-continue");
    };
    const auto active_hosts = [&] {
        std::vector<std::string> hosts;
        if (hud->HasAttribute("data-awaiting-continue"))
            hosts.emplace_back("game-hud");
        if (dialogue->HasAttribute("data-awaiting-continue"))
            hosts.emplace_back("dialogue");
        if (dialogue_override->HasAttribute("data-awaiting-continue"))
            hosts.emplace_back("dialogue-override");
        if (scene_text->HasAttribute("data-awaiting-continue"))
            hosts.emplace_back("scene-text");
        return hosts;
    };

    const auto room_id = noveltea::core::RoomId::create("room").value();
    const auto dialogue_id = noveltea::core::DialogueId::create("talk").value();
    const auto segment_id = noveltea::core::DialogueSegmentId::create("seg").value();
    const auto scene_id = noveltea::core::SceneId::create("cutscene").value();
    const auto step_id = noveltea::core::SceneStepId::create("step").value();
    const auto frame_id = std::bit_cast<noveltea::core::FlowFrameId>(std::uint64_t{1});

    const auto apply_view = [&](std::uint64_t rev, std::optional<noveltea::core::SceneView> scene,
                                std::optional<noveltea::core::DialogueView> dialogue,
                                std::optional<noveltea::core::RoomView> room) {
        clear_markers();
        noveltea::RuntimeUiGameplayValues values;
        values.revision = rev;
        values.view.scene = std::move(scene);
        values.view.dialogue = std::move(dialogue);
        values.view.room = std::move(room);
        values.view.can_continue = true;
        REQUIRE(ui.apply_gameplay_ui_values(values));
    };

    // 1. Exploration Game HUD receives ActiveText when neither Scene nor Dialogue is active.
    apply_view(1, std::nullopt, std::nullopt,
               noveltea::core::RoomView{.room = room_id, .description = "Room text"});
    CHECK(active_hosts() == std::vector<std::string>{"game-hud"});

    // 2. Active Dialogue with a line routes to the dialogue System Layout Role.
    noveltea::core::DialogueView dialogue_with_line{
        .frame = frame_id,
        .dialogue = dialogue_id,
        .segment = segment_id,
        .line = noveltea::core::PresentedTextState{.text = "Line text"}};
    apply_view(2, std::nullopt, dialogue_with_line,
               noveltea::core::RoomView{.room = room_id, .description = "Room text"});
    CHECK(active_hosts() == std::vector<std::string>{"dialogue"});

    // 3. Per-Dialogue layout override replaces the dialogue role binding.
    ui.set_system_layout_documents(
        {{.role = Role::GameHud, .document_id = "route-hud"},
         {.role = Role::Dialogue, .document_id = "route-dialogue-override"},
         {.role = Role::SceneText, .document_id = "route-scene-text"}});
    apply_view(3, std::nullopt, dialogue_with_line, std::nullopt);
    CHECK(active_hosts() == std::vector<std::string>{"dialogue-override"});

    // 4. Active Dialogue without a line yields no host (no fallback to Game HUD).
    apply_view(4, std::nullopt,
               noveltea::core::DialogueView{
                   .frame = frame_id, .dialogue = dialogue_id, .line = std::nullopt},
               noveltea::core::RoomView{.room = room_id, .description = "Room text"});
    CHECK(active_hosts().empty());

    // 5. Active Scene with text wins over active Dialogue with a line.
    apply_view(
        5,
        noveltea::core::SceneView{.scene = scene_id,
                                  .text_step = step_id,
                                  .text = noveltea::core::PresentedTextState{.text = "Scene text"}},
        dialogue_with_line, noveltea::core::RoomView{.room = room_id, .description = "Room text"});
    CHECK(active_hosts() == std::vector<std::string>{"scene-text"});

    // 6. Active Scene without text yields no host even when Dialogue has a line.
    apply_view(6, noveltea::core::SceneView{.scene = scene_id, .text = std::nullopt},
               dialogue_with_line,
               noveltea::core::RoomView{.room = room_id, .description = "Room text"});
    CHECK(active_hosts().empty());
}

TEST_CASE("RuntimeUI authored system Layouts opt into model state without role-specific injection")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "authored-title", kAuthoredTitleDocument,
        "project://generated/layouts/authored-title.rml", true));
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "authored-settings", kAuthoredSettingsDocument,
        "project://generated/layouts/authored-settings.rml", true));
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "authored-save", kAuthoredSaveDocument, "project://generated/layouts/authored-save.rml",
        true));
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "authored-load", kAuthoredLoadDocument, "project://generated/layouts/authored-load.rml",
        true));
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "authored-modal", kAuthoredModalDocument,
        "project://generated/layouts/authored-modal.rml", true));
    ui.set_system_layout_documents(
        {{.role = noveltea::core::compiled::SystemLayoutRole::Title,
          .document_id = "authored-title"},
         {.role = noveltea::core::compiled::SystemLayoutRole::SettingsMenu,
          .document_id = "authored-settings"},
         {.role = noveltea::core::compiled::SystemLayoutRole::SaveMenu,
          .document_id = "authored-save"},
         {.role = noveltea::core::compiled::SystemLayoutRole::LoadMenu,
          .document_id = "authored-load"},
         {.role = noveltea::core::compiled::SystemLayoutRole::Modal,
          .document_id = "authored-modal"}});

    ui.bind_title_document("Authored Project", "Authored subtitle", "Begin");
    const auto settings = noveltea::core::RuntimeUserSettings::create(1.25, 1.5);
    REQUIRE(settings);
    noveltea::core::RuntimeShellViewState view;
    view.settings = settings.value();
    view.accessibility = {
        .ui_scale = {.enabled = true, .minimum = 0.75, .maximum = 1.5},
        .text_scale = {.enabled = true, .minimum = 1.0, .maximum = 2.0},
    };
    view.checkpoint = noveltea::core::CheckpointRuntimeObservation{
        .readiness = {noveltea::core::CheckpointReadinessRevision::from_number(8), {}},
        .presentation = {noveltea::core::CheckpointStatusRevision::from_number(4),
                         {},
                         std::nullopt},
        .retained_revision = noveltea::core::SaveCheckpointRevision::from_number(3),
        .replay_distance = {2, 1, std::chrono::milliseconds{350}},
        .thumbnail_available = true,
        .thumbnail_capture_pending = false};
    const auto metadata = noveltea::core::SaveCheckpointMetadata{
        .project = noveltea::core::ProjectId::create("project").value(),
        .project_version = "9C",
        .save_contract = "sc2:0123456789abcdef0123456789abcdef",
        .play_time = std::chrono::milliseconds{3210},
        .generations = {}};
    const auto thumbnail = noveltea::core::SaveCheckpointThumbnail{
        .encoding = noveltea::core::SaveCheckpointThumbnailEncoding::Png,
        .width = 1,
        .height = 1,
        .bytes = "\x89\x50\x4e\x47\x0d\x0a\x1a\x0a\x00\x00\x00\x0d\x49\x48\x44\x52"
                 "\x00\x00\x00\x01\x00\x00\x00\x01\x08\x04\x00\x00\x00\xb5\x1c\x0c\x02"
                 "\x00\x00\x00\x0b\x49\x44\x41\x54\x78\xda\x63\x64\xf8\x0f\x00\x01\x05"
                 "\x01\x01\x27\x18\xe3\x66\x00\x00\x00\x00\x49\x45\x4e\x44\xae\x42\x60"
                 "\x82"};
    view.slots.push_back({.slot = noveltea::core::TypedSaveSlotId::autosave(),
                          .occupied = true,
                          .metadata = metadata,
                          .thumbnail = thumbnail});
    view.slots.push_back({.slot = noveltea::core::TypedSaveSlotId::manual(2),
                          .occupied = true,
                          .metadata = metadata,
                          .thumbnail = thumbnail});
    view.slots.push_back({.slot = noveltea::core::TypedSaveSlotId::manual(3), .occupied = false});
    view.confirmation = noveltea::core::RuntimeShellConfirmation{
        .kind = noveltea::core::RuntimeShellConfirmationKind::Quit,
        .slot = std::nullopt,
        .prompt = "Quit the authored project?"};
    view.status = "authored-shell-ready";
    ui.apply_runtime_shell_view(view);
    ui.begin_frame(noveltea::core::RuntimeClockUpdate{});

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    REQUIRE(driver->element("authored-title", "project-title"));
    CHECK(driver->element("authored-title", "project-title")->GetInnerRML() == "Authored Project");
    CHECK(driver->element("authored-title", "project-subtitle")->GetInnerRML() ==
          "Authored subtitle");
    CHECK(driver->element("authored-title", "project-start")->GetInnerRML() == "Begin");
    CHECK(driver->element("authored-title", "shell-status")->GetInnerRML() ==
          "authored-shell-ready");
    CHECK(driver->element("authored-settings", "nt-settings-ui-scale")->GetInnerRML().empty());
    CHECK(driver->element("authored-settings", "nt-settings-text-scale")->GetInnerRML().empty());
    CHECK(driver->element("authored-settings", "nt-shell-status")->GetInnerRML().empty());
    const auto checkpoint_summary =
        driver->element("authored-save", "nt-checkpoint-summary")->GetInnerRML();
    CHECK(checkpoint_summary == "Ready to capture · retained 3 · replay distance 2 structural / 1 "
                                "time / 350 ms · thumbnail available");
    const auto save_slots = driver->element("authored-save", "nt-save-slots")->GetInnerRML();
    CHECK(save_slots.find("Slot 2") != std::string::npos);
    CHECK(save_slots.find("Play time 3210 ms · version 9C") != std::string::npos);
    CHECK(save_slots.find("nt-save-thumbnail") != std::string::npos);
    CHECK(save_slots.find("project:/generated/shell/slot-2-thumbnail-") != std::string::npos);
    CHECK(save_slots.find("shell_save_slot(slot.number)") != std::string::npos);
    CHECK(save_slots.find("Slot 3") != std::string::npos);
    CHECK(save_slots.find("No thumbnail") != std::string::npos);
    Rml::ElementList save_slot_sections;
    driver->document("authored-save")->GetElementsByClassName(save_slot_sections, "nt-save-slot");
    const auto find_slot_section = [](const Rml::ElementList& sections, std::string_view label) {
        const auto found = std::find_if(sections.begin(), sections.end(), [&](const auto* section) {
            return section->GetInnerRML().find(label) != std::string::npos;
        });
        return found == sections.end() ? nullptr : *found;
    };
    auto* save_autosave = find_slot_section(save_slot_sections, "Autosave");
    auto* save_manual = find_slot_section(save_slot_sections, "Slot 2");
    REQUIRE(save_autosave);
    REQUIRE(save_manual);
    CHECK_FALSE(save_autosave->IsVisible());
    CHECK(save_manual->IsVisible());
    const auto load_slots = driver->element("authored-load", "nt-save-slots")->GetInnerRML();
    CHECK(load_slots.find("Autosave") != std::string::npos);
    CHECK(load_slots.find("shell_load_slot(slot.kind, slot.number)") != std::string::npos);
    const auto empty_slot = load_slots.find("Slot 3");
    REQUIRE(empty_slot != std::string::npos);
    CHECK(load_slots.find("data-if=\"slot.occupied\"", empty_slot) != std::string::npos);
    Rml::ElementList load_slot_sections;
    driver->document("authored-load")->GetElementsByClassName(load_slot_sections, "nt-save-slot");
    auto* load_empty = find_slot_section(load_slot_sections, "Slot 3");
    REQUIRE(load_empty);
    Rml::ElementList empty_load_buttons;
    load_empty->GetElementsByTagName(empty_load_buttons, "button");
    REQUIRE(empty_load_buttons.size() == 1);
    CHECK_FALSE(empty_load_buttons.front()->IsVisible());

    const auto find_slot_thumbnail = [](const Rml::ElementList& images) {
        const auto found =
            std::find_if(images.begin(), images.end(), [](const Rml::Element* image) {
                const auto source = image->GetAttribute<Rml::String>("src", "");
                return source.find("project:/generated/shell/slot-2-thumbnail-") == 0;
            });
        return found == images.end() ? nullptr : *found;
    };
    Rml::ElementList save_thumbnails;
    driver->document("authored-save")->GetElementsByClassName(save_thumbnails, "nt-save-thumbnail");
    auto* visible_thumbnail = find_slot_thumbnail(save_thumbnails);
    REQUIRE(visible_thumbnail);
    const auto first_thumbnail_url = visible_thumbnail->GetAttribute<Rml::String>("src", "");
    CHECK(first_thumbnail_url.find("project:/generated/shell/slot-2-thumbnail-") == 0);

    REQUIRE(view.slots[1].thumbnail);
    view.slots[1].thumbnail->bytes += "-refreshed";
    ui.apply_runtime_shell_view(view);
    ui.begin_frame(noveltea::core::RuntimeClockUpdate{});
    save_thumbnails.clear();
    driver->document("authored-save")->GetElementsByClassName(save_thumbnails, "nt-save-thumbnail");
    auto* refreshed_thumbnail = find_slot_thumbnail(save_thumbnails);
    REQUIRE(refreshed_thumbnail);
    const auto refreshed_thumbnail_url = refreshed_thumbnail->GetAttribute<Rml::String>("src", "");
    CHECK(refreshed_thumbnail_url.find("project:/generated/shell/slot-2-thumbnail-") == 0);
    CHECK(refreshed_thumbnail_url != first_thumbnail_url);
    CHECK(driver->element("authored-modal", "nt-modal-prompt")->GetInnerRML().empty());
    CHECK(driver->element("authored-modal", "nt-shell-status")->GetInnerRML().empty());
}

TEST_CASE("RuntimeUI delegates ActiveText playback snapshot and completion to its presenter",
          "[wall-clock]")
{
    noveltea::test_support::FrozenWallClock clock;
    noveltea::test::RuntimeUiLifecycleFixture fixture({.wall_clock = &clock});
    REQUIRE(fixture.initialize());
    const char* calendar_checks = R"(
        assert(os.time() == 1709164800)
        assert(os.date('%Y-%m-%d %H:%M:%S') == '2024-02-29 05:30:00')
        assert(os.date('!%Y-%m-%d %H:%M:%S') == '2024-02-29 00:00:00')
        assert(os.time(os.date('*t')) == os.time())
        assert(os.difftime(os.time(), 1709078400) == 86400)
        for _, name in ipairs({'execute', 'exit', 'getenv', 'remove', 'rename',
                               'setlocale', 'tmpname', 'clock'}) do
            assert(os[name] == nil)
        end
    )";
    require_lua(fixture.lua_state(), calendar_checks);
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_runtime_document(ui));
    RecordingRuntimeUiInputSink input_sink;
    ui.bind_input_sink(&input_sink);

    const auto room = noveltea::core::RoomId::create("room");
    REQUIRE(room);
    noveltea::RuntimeUiGameplayValues values;
    values.revision = 1;
    values.view.mode = "room";
    values.view.can_continue = true;
    values.view.room =
        noveltea::core::RoomView{.room = *room.value_if(),
                                 .description = "Presenter-owned ActiveText",
                                 .description_markup = noveltea::core::TextMarkup::ActiveText};
    REQUIRE(ui.apply_gameplay_ui_values(values));

    ui.begin_frame(noveltea::core::RuntimeClockUpdate{.gameplay_delta = std::chrono::seconds(2),
                                                      .gameplay_time = std::chrono::seconds(2)});
    CHECK(ui.active_text_direct_render_enabled());
    CHECK(ui.active_text_render_snapshot().visible_text == "Presenter-owned ActiveText");
    CHECK(ui.active_text_presentation_phase() ==
          noveltea::core::ActiveTextPresentationPhase::Stable);

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    const auto click = driver->click({.document_id = "runtime_game", .selector = "#rt_body"});
    CHECK(click.status == noveltea::ui::rmlui::RuntimeUiPlaybackClickStatus::Dispatched);
    CHECK(click.dispatched);

    values.revision = 2;
    values.view = {};
    REQUIRE(ui.apply_gameplay_ui_values(values));
    ui.begin_frame(
        noveltea::core::RuntimeClockUpdate{.gameplay_delta = std::chrono::milliseconds(10),
                                           .gameplay_time = std::chrono::milliseconds(2010)});
    CHECK(ui.active_text_presentation_phase() == noveltea::core::ActiveTextPresentationPhase::Fade);
    require_lua(fixture.lua_state(), calendar_checks);
    clock.epoch += 86400;
    require_lua(fixture.lua_state(), "assert(os.date('!%Y-%m-%d') == '2024-03-01')");
    CHECK(ui.active_text_presentation_phase() == noveltea::core::ActiveTextPresentationPhase::Fade);
}

TEST_CASE("RuntimeUI retains a dialogue reveal cursor while host admission is paused")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_runtime_document(ui));
    RecordingRuntimeUiInputSink sink;
    ui.bind_input_sink(&sink);
    noveltea::RuntimeUiGameplayValues values;
    values.revision = 1;
    values.view.mode = "dialogue";
    values.view.can_continue = true;
    values.view.dialogue = noveltea::core::DialogueView{
        .frame = std::bit_cast<noveltea::core::FlowFrameId>(std::uint64_t{1}),
        .dialogue = noveltea::core::DialogueId::create("intro").value(),
        .segment = noveltea::core::DialogueSegmentId::create("line").value(),
        .reveal_progress = 0.0,
        .line = noveltea::core::PresentedTextState{std::nullopt, "Retained dialogue line.",
                                                   noveltea::core::TextMarkup::Plain}};
    REQUIRE(ui.apply_gameplay_ui_values(values));
    noveltea::core::RuntimePlayerPreferences preferences;
    preferences.text_reveal_speed = noveltea::core::InstantTextReveal{};
    noveltea::host::VnPlaybackFrame playback{
        .context = noveltea::host::VnPlaybackContext::Text, .generation = 1, .paused = true};
    // Host admission is paused even though the frame clock has not yet been
    // recomputed and the retained UI values still permit Continue.
    ui.begin_frame({.gameplay_delta = std::chrono::seconds(1)}, false, preferences, playback);
    CHECK(sink.gameplay_inputs == 0);
    playback.paused = false;
    ui.begin_frame({.gameplay_delta = std::chrono::seconds(1)}, false, preferences, playback);
    REQUIRE(sink.last_gameplay_input);
    CHECK(sink.last_gameplay_input->holds<noveltea::core::AdvanceDialogueRevealInput>());
    ui.bind_input_sink(nullptr);
}

TEST_CASE("built-in Game HUD realizes system Messages after the first context update")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    const noveltea::core::compiled::Localization localization{
        .source_locale = "en",
        .default_locale = "en",
        .locales = {{.locale = "en", .parent_locale = std::nullopt, .supported = true}},
        .catalogs = {{.locale = "en", .entries = {}}}};
    ui.bind_message_localization(localization, "en");
    REQUIRE(RuntimeUiFacadeAccess::load_runtime_document(ui));

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* document = driver->document("runtime_game");
    REQUIRE(document);
    auto* menu_button = document->GetElementById("rt_menu");
    REQUIRE(menu_button);
    auto* menu_label = menu_button->GetFirstChild();
    REQUIRE(menu_label);
    CHECK(menu_label->GetInnerRML().empty());

    ui.begin_frame({});
    CHECK(menu_label->GetInnerRML() == "Menu");
}

TEST_CASE("built-in Game HUD navigation button submits the selected Room exit")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_runtime_document(ui));

    RecordingRuntimeUiInputSink input_sink;
    ui.bind_input_sink(&input_sink);
    const auto room = noveltea::core::RoomId::create("start");
    const auto target = noveltea::core::RoomId::create("hall");
    const auto exit = noveltea::core::RoomExitId::create("north-exit");
    const auto northwest_exit = noveltea::core::RoomExitId::create("northwest-exit");
    const auto north_exit = noveltea::core::RoomExitId::create("north-compass-exit");
    const auto northeast_exit = noveltea::core::RoomExitId::create("northeast-exit");
    REQUIRE(room);
    REQUIRE(target);
    REQUIRE(exit);
    REQUIRE(northwest_exit);
    REQUIRE(north_exit);
    REQUIRE(northeast_exit);

    noveltea::RuntimeUiGameplayValues values;
    values.revision = 1;
    values.view.mode = "room";
    values.view.can_continue = true;
    values.view.room = noveltea::core::RoomView{
        .room = *room.value_if(),
        .description = "Start room.",
        .exits = {
            {*northwest_exit.value_if(), *target.value_if(),
             noveltea::core::compiled::RoomExitDirection::Northwest, "Northwest", true},
            {*north_exit.value_if(), *target.value_if(),
             noveltea::core::compiled::RoomExitDirection::North, "North", true},
            {*northeast_exit.value_if(), *target.value_if(),
             noveltea::core::compiled::RoomExitDirection::Northeast, "Northeast", true},
            {*exit.value_if(), *target.value_if(),
             noveltea::core::compiled::RoomExitDirection::Southwest, "Southwest", true},
        }};
    REQUIRE(ui.apply_gameplay_ui_values(values));
    ui.begin_frame(noveltea::core::RuntimeClockUpdate{});

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* document = driver->document("runtime_game");
    REQUIRE(document);
    const auto find_navigation_button = [&](std::string_view direction) -> Rml::Element* {
        Rml::ElementList buttons;
        document->GetElementsByClassName(buttons, "nav-slot-" + std::string(direction));
        return buttons.empty() ? nullptr : buttons.front();
    };
    auto* northwest_button = find_navigation_button("northwest");
    auto* north_button = find_navigation_button("north");
    auto* northeast_button = find_navigation_button("northeast");
    REQUIRE(northwest_button);
    REQUIRE(north_button);
    REQUIRE(northeast_button);
    const auto northwest_offset = northwest_button->GetAbsoluteOffset(Rml::BoxArea::Content);
    const auto north_offset = north_button->GetAbsoluteOffset(Rml::BoxArea::Content);
    const auto northeast_offset = northeast_button->GetAbsoluteOffset(Rml::BoxArea::Content);
    CHECK(northwest_offset.x < north_offset.x);
    CHECK(north_offset.x < northeast_offset.x);
    CHECK(northwest_offset.y == north_offset.y);
    CHECK(north_offset.y == northeast_offset.y);

    Rml::ElementList navigation_buttons;
    document->GetElementsByClassName(navigation_buttons, "nav-slot-southwest");
    REQUIRE(navigation_buttons.size() == 1);
    auto* navigation_button = navigation_buttons.front();
    const auto offset = navigation_button->GetAbsoluteOffset(Rml::BoxArea::Content);
    const auto size = navigation_button->GetBox().GetSize(Rml::BoxArea::Content);
    REQUIRE(size.x > 0.0f);
    REQUIRE(size.y > 0.0f);

    auto* text_panel = document->GetElementById("rt_text_panel");
    REQUIRE(text_panel);
    const auto text_offset = text_panel->GetAbsoluteOffset(Rml::BoxArea::Border);
    const auto text_size = text_panel->GetBox().GetSize(Rml::BoxArea::Border);
    CHECK(text_offset.x + text_size.x <= offset.x);

    auto* active_text = document->GetElementById("rt_body");
    REQUIRE(active_text);
    const auto active_text_offset = active_text->GetAbsoluteOffset(Rml::BoxArea::Border);
    const auto active_text_size = active_text->GetBox().GetSize(Rml::BoxArea::Border);
    CHECK(active_text_offset.x >= text_offset.x);
    CHECK(active_text_offset.x + active_text_size.x <= text_offset.x + text_size.x);
    CHECK(text_panel->GetComputedValues().pointer_events() == Rml::Style::PointerEvents::Auto);

    values.revision = 2;
    values.view.can_continue = false;
    REQUIRE(ui.apply_gameplay_ui_values(values));
    ui.begin_frame(noveltea::core::RuntimeClockUpdate{});
    CHECK(text_panel->GetComputedValues().pointer_events() == Rml::Style::PointerEvents::None);
    const noveltea::PresentationTransform transform{
        noveltea::make_presentation_metrics(
            noveltea::make_host_surface_metrics(1280, 720, 1280, 720),
            {.reference = {.size = {1920, 1080}}})
            .value()};
    const auto host_point =
        transform.reference_to_host_logical({offset.x + size.x * 0.5f, offset.y + size.y * 0.5f});

    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = host_point.x;
    motion.motion.y = host_point.y;
    (void)ui.process_event(motion);
    CHECK(navigation_button->IsPseudoClassSet("hover"));

    SDL_Event press{};
    press.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    press.button.button = SDL_BUTTON_LEFT;
    press.button.x = host_point.x;
    press.button.y = host_point.y;
    (void)ui.process_event(press);
    press.type = SDL_EVENT_MOUSE_BUTTON_UP;
    const auto released = ui.process_event(press);

    CHECK(input_sink.layout_events == 3);
    CHECK(input_sink.last_layout_owner == noveltea::core::MountedLayoutOwner::Gameplay);
    CHECK(input_sink.gameplay_inputs == 0);
    REQUIRE(released.runtime_inputs.size() == 1);
    const auto* navigation =
        released.runtime_inputs.front().get_if<noveltea::core::NavigateRoomInput>();
    REQUIRE(navigation);
    CHECK(navigation->exit == *exit.value_if());
}

TEST_CASE("built-in Verb Menu begins and Command Builder repairs a multi-slot Draft through RmlUi")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_builtin_system_document(
        ui, "runtime_verb_menu", "system:/ui/runtime/verb-menu.rml"));
    REQUIRE(RuntimeUiFacadeAccess::load_builtin_system_document(
        ui, "runtime_command_builder", "system:/ui/runtime/command-builder.rml"));

    RecordingRuntimeUiInputSink input_sink;
    ui.bind_input_sink(&input_sink);
    const auto room = noveltea::core::RoomId::create("start");
    const auto placement = noveltea::core::RoomPlacementId::create("placement");
    const auto key = noveltea::core::InteractableInstanceId::create("key");
    const auto coin = noveltea::core::InteractableInstanceId::create("coin");
    const auto combine = noveltea::core::VerbId::create("combine");
    const auto first = noveltea::core::VerbSlotId::create("first");
    const auto second = noveltea::core::VerbSlotId::create("second");
    REQUIRE(room);
    REQUIRE(placement);
    REQUIRE(key);
    REQUIRE(coin);
    REQUIRE(combine);
    REQUIRE(first);
    REQUIRE(second);
    const noveltea::core::compiled::InteractionSubject key_subject =
        noveltea::core::compiled::InteractableInteractionSubject{*key.value_if()};
    const noveltea::core::compiled::InteractionSubject coin_subject =
        noveltea::core::compiled::InteractableInteractionSubject{*coin.value_if()};

    noveltea::RuntimeUiGameplayValues values;
    values.revision = 1;
    values.view.mode = "room";
    values.view.room = noveltea::core::RoomView{
        .room = *room.value_if(),
        .placements =
            {{.placement = *placement.value_if(),
              .occupants = {{.subject = key_subject, .enabled = true, .visible = true},
                            {.subject = coin_subject, .enabled = true, .visible = true}}}},
        .controls = {
            {*combine.value_if(), "Combine", {*first.value_if(), *second.value_if()}, true}}};
    values.view.selected_subjects = {key_subject};
    values.view.verb_menu_open = true;
    values.view.verb_offers = {{.verb = *combine.value_if(),
                                .slot = *first.value_if(),
                                .label = "Combine",
                                .binding_order = {*first.value_if(), *second.value_if()},
                                .rank = 0,
                                .primary = false}};
    REQUIRE(ui.apply_gameplay_ui_values(values));
    ui.begin_frame({});

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* verb_menu_document = driver->document("runtime_verb_menu");
    auto* command_builder_document = driver->document("runtime_command_builder");
    REQUIRE(verb_menu_document);
    REQUIRE(command_builder_document);
    const noveltea::PresentationTransform transform{
        noveltea::make_presentation_metrics(
            noveltea::make_host_surface_metrics(1280, 720, 1280, 720),
            {.reference = {.size = {1920, 1080}}})
            .value()};
    const auto click_element = [&](Rml::Element& element) {
        const auto offset = element.GetAbsoluteOffset(Rml::BoxArea::Content);
        const auto size = element.GetBox().GetSize(Rml::BoxArea::Content);
        REQUIRE(size.x > 0.0f);
        REQUIRE(size.y > 0.0f);
        const auto host_point = transform.reference_to_host_logical(
            {offset.x + size.x * 0.5f, offset.y + size.y * 0.5f});
        SDL_Event motion{};
        motion.type = SDL_EVENT_MOUSE_MOTION;
        motion.motion.x = host_point.x;
        motion.motion.y = host_point.y;
        (void)ui.process_event(motion);
        SDL_Event press{};
        press.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        press.button.button = SDL_BUTTON_LEFT;
        press.button.x = host_point.x;
        press.button.y = host_point.y;
        (void)ui.process_event(press);
        press.type = SDL_EVENT_MOUSE_BUTTON_UP;
        return ui.process_event(press);
    };

    Rml::ElementList action_buttons;
    verb_menu_document->GetElementsByClassName(action_buttons, "nt-verb-menu-action");
    const auto action = std::find_if(action_buttons.begin(), action_buttons.end(),
                                     [](const auto* element) { return element->IsVisible(true); });
    REQUIRE(action != action_buttons.end());
    CHECK(std::count_if(action_buttons.begin(), action_buttons.end(),
                        [](const auto* element) { return element->IsVisible(true); }) == 1);
    const auto begin = click_element(**action);
    REQUIRE(begin.runtime_inputs.size() == 1);
    const auto* begun =
        begin.runtime_inputs.front().get_if<noveltea::core::BeginCommandBuilderInput>();
    REQUIRE(begun);
    REQUIRE(begun->watched_subjects.size() == 1);
    CHECK(begun->watched_subjects.front() == key_subject);

    values.revision = 2;
    values.view.verb_menu_open = false;
    values.view.command_builder.active = true;
    values.view.command_builder.occurrence =
        noveltea::core::CommandBuilderOccurrenceId::from_number(9);
    REQUIRE(ui.apply_gameplay_ui_values(values));
    values.revision = 3;
    values.view.command_builder.capture_revision = 1;
    values.view.command_builder.captured_subject = coin_subject;
    REQUIRE(ui.apply_gameplay_ui_values(values));
    ui.begin_frame({});

    Rml::ElementList rebind_buttons;
    command_builder_document->GetElementsByClassName(rebind_buttons, "command-builder-rebind");
    std::vector<Rml::Element*> visible_rebinds;
    std::copy_if(rebind_buttons.begin(), rebind_buttons.end(), std::back_inserter(visible_rebinds),
                 [](const auto* element) { return element->IsVisible(true); });
    REQUIRE(visible_rebinds.size() == 2);
    auto* submit_button = command_builder_document->GetElementById("command_builder_submit");
    auto* cancel_button = command_builder_document->GetElementById("command_builder_cancel");
    REQUIRE(submit_button);
    REQUIRE(cancel_button);
    CHECK(submit_button->IsVisible(true));
    CHECK(cancel_button->IsVisible(true));
    const auto submit_size = submit_button->GetBox().GetSize(Rml::BoxArea::Border);
    const auto cancel_size = cancel_button->GetBox().GetSize(Rml::BoxArea::Border);
    CHECK(submit_size.x > 0.0f);
    CHECK(submit_size.y > 0.0f);
    CHECK(cancel_size.x > 0.0f);
    CHECK(cancel_size.y > 0.0f);
    const auto submit = driver->click(
        {.document_id = "runtime_command_builder", .selector = "#command_builder_submit"});
    CHECK(submit.status == noveltea::ui::rmlui::RuntimeUiPlaybackClickStatus::Dispatched);
    CHECK(submit.dispatched);
    REQUIRE(input_sink.last_gameplay_input);
    const auto* submitted =
        input_sink.last_gameplay_input->get_if<noveltea::core::SubmitCommandBuilderInput>();
    REQUIRE(submitted);
    CHECK(submitted->occurrence == noveltea::core::CommandBuilderOccurrenceId::from_number(9));
    CHECK(submitted->verb == *combine.value_if());
    REQUIRE(submitted->bindings.size() == 2);
    const auto repair = click_element(*visible_rebinds.front());
    REQUIRE(repair.runtime_inputs.size() == 1);
    const auto* watch =
        repair.runtime_inputs.front().get_if<noveltea::core::UpdateCommandBuilderWatchInput>();
    REQUIRE(watch);
    CHECK(watch->occurrence == noveltea::core::CommandBuilderOccurrenceId::from_number(9));
    REQUIRE(watch->watched_subjects.size() == 1);
    CHECK(watch->watched_subjects.front() == coin_subject);
}

TEST_CASE("built-in Verb Menu clamps its settled geometry before the first visible frame")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    RecordingRuntimeUiInputSink input_sink;
    ui.bind_input_sink(&input_sink);
    const auto inspect = noveltea::core::VerbId::create("inspect");
    const auto use = noveltea::core::VerbId::create("use");
    const auto slot = noveltea::core::VerbSlotId::create("target");
    REQUIRE(inspect);
    REQUIRE(use);
    REQUIRE(slot);

    noveltea::RuntimeUiGameplayValues values;
    values.revision = 1;
    values.view.mode = "room";
    values.view.verb_menu_open = true;
    values.view.verb_offers = {{.verb = *inspect.value_if(),
                                .slot = *slot.value_if(),
                                .label = "Inspect",
                                .binding_order = {*slot.value_if()},
                                .rank = 10,
                                .primary = true},
                               {.verb = *use.value_if(),
                                .slot = *slot.value_if(),
                                .label = "Use",
                                .binding_order = {*slot.value_if()},
                                .rank = 0,
                                .primary = false}};
    REQUIRE(ui.apply_gameplay_ui_values(values));

    const auto instance = noveltea::core::ScopedLayoutInstanceId::create("verb-menu-ui");
    REQUIRE(instance);
    ui.set_layout_mount_context(
        "runtime_verb_menu",
        noveltea::RuntimeUiLayoutMountContext{
            noveltea::core::SessionPresentationOwner{
                noveltea::core::PresentationSessionId::from_number(1)},
            noveltea::core::ScopedLayoutMountKey{instance.value()},
            noveltea::core::LayoutMountOccurrenceId::from_number(1),
            {},
            {},
            std::nullopt,
            {},
            {},
            1.0,
            noveltea::core::TriggerContext{.pointer = noveltea::core::TriggerPoint{0.05, 0.95},
                                           .source_bounds =
                                               noveltea::core::TriggerRect{0.0, 0.9, 0.1, 0.1}}});
    REQUIRE(
        ui.load_builtin_for_layout(noveltea::presentation::RuntimeLayoutBuiltinDocument::VerbMenu,
                                   false, noveltea::core::MountedLayoutPolicy{}));

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* document = driver->document("runtime_verb_menu");
    REQUIRE(document);
    CHECK_FALSE(document->IsVisible());
    auto* panel = driver->element("runtime_verb_menu", "nt_verb_menu");
    REQUIRE(panel);
    CHECK_FALSE(panel->IsVisible(true));
    REQUIRE(ui.show_document("runtime_verb_menu"));
    CHECK(document->IsVisible());
    const auto laid_out_size = panel->GetBox().GetSize(Rml::BoxArea::Border);
    const auto first_offset = panel->GetAbsoluteOffset(Rml::BoxArea::Border);
    CHECK(laid_out_size.x > 0.0f);
    CHECK(laid_out_size.y > 0.0f);
    CHECK(panel->IsVisible(true));
    CHECK(first_offset.x == Catch::Approx(96.0f));
    CHECK(first_offset.y == Catch::Approx(1080.0f - laid_out_size.y - 8.0f));
    CHECK(first_offset.y < 1026.0f);
    ui.begin_frame({});
    const auto stable_offset = panel->GetAbsoluteOffset(Rml::BoxArea::Border);
    const auto stable_size = panel->GetBox().GetSize(Rml::BoxArea::Border);
    CHECK(laid_out_size == stable_size);
    CHECK(first_offset == stable_offset);
}

TEST_CASE("RuntimeUI DPR-only resize rerasterizes native text without replacing document state")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    auto test_system_assets = std::make_shared<noveltea::assets::MemoryAssetSource>();
    std::ifstream font_file(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                                "engine/assets/system/fonts/LiberationSans.ttf",
                            std::ios::binary);
    REQUIRE(font_file);
    noveltea::assets::AssetBytes font_bytes(std::istreambuf_iterator<char>(font_file), {});
    REQUIRE_FALSE(font_bytes.empty());
    test_system_assets->add("fonts/LiberationSans.ttf", std::move(font_bytes),
                            "ActiveText scale integration font");
    auto system_sources = fixture.assets().replace_namespace("system", {});
    system_sources.insert(system_sources.begin(), std::move(test_system_assets));
    (void)fixture.assets().replace_namespace("system", std::move(system_sources));
    auto& ui = fixture.runtime_ui();
    const auto high_density = noveltea::make_presentation_metrics(
        noveltea::make_host_surface_metrics(1920, 1080, 3840, 2160),
        {.reference = {.size = {1920, 1080}}});
    REQUIRE(high_density);
    ui.resize(high_density.value());
    REQUIRE(fixture.initialize());
    const auto settings = noveltea::core::RuntimeUserSettings::create(1.25, 1.5);
    REQUIRE(settings);
    REQUIRE(ui.reconfigure_user_settings(settings.value()));
    REQUIRE(RuntimeUiFacadeAccess::load_runtime_document(ui));

    const noveltea::core::MountedLayoutPolicy layout_policy{
        .plane = noveltea::core::PresentationPlane::WorldOverlay,
        .clock = noveltea::core::LayoutClockDomain::Gameplay,
        .input = noveltea::core::LayoutInputMode::Normal,
        .gameplay_pause = noveltea::core::GameplayPausePolicy::Continue,
        .visibility = noveltea::core::LayoutVisibility::Visible,
        .escape_dismissal = noveltea::core::EscapeDismissalPolicy::Ignore,
        .entrance_operation = std::nullopt,
        .exit_operation = std::nullopt,
    };
    const noveltea::core::LayoutScalePolicy inherited_scales{};
    const noveltea::core::LayoutScalePolicy ignored_ui_scale{
        noveltea::core::LayoutScaleInheritance::Ignore,
        noveltea::core::LayoutScaleInheritance::Inherit,
    };
    constexpr std::uint32_t composition_group = 17;
    REQUIRE(ui.load_document_from_memory_for_layout(
        "dpr-inherited", kDocument, "preview://dpr-inherited.rml", true, layout_policy,
        composition_group, noveltea::core::MountedLayoutOwner::Gameplay, inherited_scales, 0));
    REQUIRE(ui.load_document_from_memory_for_layout(
        "dpr-ignored", kDocument, "preview://dpr-ignored.rml", true, layout_policy,
        composition_group, noveltea::core::MountedLayoutOwner::Gameplay, ignored_ui_scale, 1));

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* document = driver->document("runtime_game");
    auto* element = driver->element("runtime_game", "rt_body");
    auto* title = driver->element("runtime_game", "rt_title");
    auto* inherited_document = driver->document("dpr-inherited");
    auto* ignored_document = driver->document("dpr-ignored");
    REQUIRE(document);
    REQUIRE(element);
    REQUIRE(title);
    REQUIRE(inherited_document);
    REQUIRE(ignored_document);
    auto* context = document->GetContext();
    auto* inherited_context = inherited_document->GetContext();
    auto* ignored_context = ignored_document->GetContext();
    REQUIRE(context);
    REQUIRE(inherited_context);
    REQUIRE(ignored_context);
    title->SetInnerRML("DPR-stable native RmlUi text");
    element->SetAttribute("data-resize-state", "preserved");
    inherited_document->SetAttribute("data-resize-state", "inherited-preserved");
    ignored_document->SetAttribute("data-resize-state", "ignored-preserved");
    context->Update();
    inherited_context->Update();
    ignored_context->Update();

    const auto room = noveltea::core::RoomId::create("room");
    REQUIRE(room);
    noveltea::RuntimeUiGameplayValues values;
    values.revision = 1;
    values.view.mode = "room";
    values.view.room = noveltea::core::RoomView{
        .room = *room.value_if(),
        .description = "Scale-aware ActiveText keeps shaping logical and rasterization native.",
        .description_markup = noveltea::core::TextMarkup::ActiveText};
    REQUIRE(ui.apply_gameplay_ui_values(values));
    ui.begin_frame(noveltea::core::RuntimeClockUpdate{.gameplay_delta = std::chrono::seconds(2),
                                                      .gameplay_time = std::chrono::seconds(2)});

    CHECK(context->GetDimensions() == Rml::Vector2i(1536, 864));
    CHECK(context->GetTextScaleFactor() == Catch::Approx(1.5f));
    CHECK(context->GetFontRasterScale() == Catch::Approx(2.5f));
    CHECK(inherited_context->GetDimensions() == Rml::Vector2i(1536, 864));
    CHECK(inherited_context->GetMediaQueryDimensions() == Rml::Vector2i(3840, 2160));
    CHECK(inherited_context->GetDensityIndependentPixelRatio() == Catch::Approx(2.5f));
    CHECK(inherited_context->GetTextScaleFactor() == Catch::Approx(1.5f));
    CHECK(inherited_context->GetFontRasterScale() == Catch::Approx(2.5f));
    CHECK(ignored_context->GetDimensions() == Rml::Vector2i(1920, 1080));
    CHECK(ignored_context->GetMediaQueryDimensions() == Rml::Vector2i(3840, 2160));
    CHECK(ignored_context->GetDensityIndependentPixelRatio() == Catch::Approx(2.0f));
    CHECK(ignored_context->GetTextScaleFactor() == Catch::Approx(1.5f));
    CHECK(ignored_context->GetFontRasterScale() == Catch::Approx(2.0f));
    const Rml::FontFaceHandle high_density_rmlui_font = title->GetFontFaceHandle();
    REQUIRE(high_density_rmlui_font != 0);

    const auto content_offset = element->GetAbsoluteOffset(Rml::BoxArea::Content);
    const auto content_size = element->GetBox().GetSize(Rml::BoxArea::Content);
    const auto high_density_layout = ui.active_text_render_snapshot();
    REQUIRE_FALSE(high_density_layout.glyphs.empty());
    CHECK(high_density_layout.bounds.x == Catch::Approx(content_offset.x));
    CHECK(high_density_layout.bounds.y == Catch::Approx(content_offset.y));
    CHECK(high_density_layout.bounds.width == Catch::Approx(content_size.x));
    CHECK(high_density_layout.bounds.height == Catch::Approx(content_size.y));
    REQUIRE(high_density_layout.glyphs.front().has_shaped_glyph);
    CHECK(high_density_layout.glyphs.front().shaped_glyph.logical_pixel_size ==
          Catch::Approx(25.5f));
    CHECK(high_density_layout.glyphs.front().shaped_glyph.raster_pixel_size ==
          Catch::Approx(64.0f));
    CHECK(std::any_of(high_density_layout.glyphs.begin(), high_density_layout.glyphs.end(),
                      [](const auto& glyph) {
                          return glyph.has_shaped_glyph &&
                                 std::abs(glyph.shaped_glyph.advance.x -
                                          std::round(glyph.shaped_glyph.advance.x)) > 0.01f;
                      }));
    const auto stable_visible_text = high_density_layout.visible_text;
    const auto stable_phase = ui.active_text_presentation_phase();

    const auto native_density = noveltea::make_presentation_metrics(
        noveltea::make_host_surface_metrics(1920, 1080, 1920, 1080),
        {.reference = {.size = {1920, 1080}}});
    REQUIRE(native_density);
    ui.resize(native_density.value());
    ui.begin_frame({});
    context->Update();
    inherited_context->Update();
    ignored_context->Update();
    CHECK(driver->document("runtime_game") == document);
    CHECK(driver->element("runtime_game", "rt_body") == element);
    CHECK(driver->document("dpr-inherited") == inherited_document);
    CHECK(driver->document("dpr-ignored") == ignored_document);
    CHECK(document->GetContext() == context);
    CHECK(inherited_document->GetContext() == inherited_context);
    CHECK(ignored_document->GetContext() == ignored_context);
    CHECK(element->GetAttribute<Rml::String>("data-resize-state", "") == "preserved");
    CHECK(inherited_document->GetAttribute<Rml::String>("data-resize-state", "") ==
          "inherited-preserved");
    CHECK(ignored_document->GetAttribute<Rml::String>("data-resize-state", "") ==
          "ignored-preserved");
    CHECK(context->GetDimensions() == Rml::Vector2i(1536, 864));
    CHECK(context->GetTextScaleFactor() == Catch::Approx(1.5f));
    CHECK(context->GetFontRasterScale() == Catch::Approx(1.25f));
    CHECK(inherited_context->GetDimensions() == Rml::Vector2i(1536, 864));
    CHECK(inherited_context->GetMediaQueryDimensions() == Rml::Vector2i(1920, 1080));
    CHECK(inherited_context->GetDensityIndependentPixelRatio() == Catch::Approx(1.25f));
    CHECK(inherited_context->GetTextScaleFactor() == Catch::Approx(1.5f));
    CHECK(inherited_context->GetFontRasterScale() == Catch::Approx(1.25f));
    CHECK(ignored_context->GetDimensions() == Rml::Vector2i(1920, 1080));
    CHECK(ignored_context->GetMediaQueryDimensions() == Rml::Vector2i(1920, 1080));
    CHECK(ignored_context->GetDensityIndependentPixelRatio() == Catch::Approx(1.0f));
    CHECK(ignored_context->GetTextScaleFactor() == Catch::Approx(1.5f));
    CHECK(ignored_context->GetFontRasterScale() == Catch::Approx(1.0f));
    const Rml::FontFaceHandle native_density_rmlui_font = title->GetFontFaceHandle();
    REQUIRE(native_density_rmlui_font != 0);
    CHECK(native_density_rmlui_font != high_density_rmlui_font);
    const auto native_density_layout = ui.active_text_render_snapshot();
    REQUIRE_FALSE(native_density_layout.glyphs.empty());
    REQUIRE(native_density_layout.glyphs.front().has_shaped_glyph);
    CHECK(native_density_layout.bounds.x == Catch::Approx(high_density_layout.bounds.x));
    CHECK(native_density_layout.bounds.y == Catch::Approx(high_density_layout.bounds.y));
    CHECK(native_density_layout.bounds.width == Catch::Approx(high_density_layout.bounds.width));
    CHECK(native_density_layout.bounds.height == Catch::Approx(high_density_layout.bounds.height));
    CHECK(native_density_layout.glyphs.front().shaped_glyph.logical_pixel_size ==
          Catch::Approx(25.5f));
    CHECK(native_density_layout.glyphs.front().shaped_glyph.raster_pixel_size ==
          Catch::Approx(32.0f));
    CHECK(native_density_layout.metrics.width ==
          Catch::Approx(high_density_layout.metrics.width).margin(1.0f));
    CHECK(native_density_layout.visible_text == stable_visible_text);
    CHECK(ui.active_text_presentation_phase() == stable_phase);

    ui.resize(native_density.value());
    ui.begin_frame({});
    context->Update();
    inherited_context->Update();
    ignored_context->Update();
    CHECK(driver->document("runtime_game") == document);
    CHECK(driver->document("dpr-inherited") == inherited_document);
    CHECK(driver->document("dpr-ignored") == ignored_document);
    CHECK(title->GetFontFaceHandle() == native_density_rmlui_font);
    CHECK(inherited_context->GetFontRasterScale() == Catch::Approx(1.25f));
    CHECK(ignored_context->GetFontRasterScale() == Catch::Approx(1.0f));
    CHECK(ui.active_text_render_snapshot().visible_text == stable_visible_text);
    CHECK(ui.active_text_presentation_phase() == stable_phase);
}

TEST_CASE("RuntimeUI accepts semantic cursor intent in headless pointerless composition")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();

    REQUIRE(ui.set_gameplay_cursor("pointer"));
    auto inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Pointer);
    CHECK(inspection.source == "gameplay-lua");
    CHECK(inspection.owner == "runtime-session");

    REQUIRE(ui.set_gameplay_cursor("none"));
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Hidden);
    CHECK(inspection.source == "gameplay-lua");
}

TEST_CASE("RuntimeUI cursor requests resolve through one inspectable authority")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    const auto presentation =
        noveltea::make_presentation_metrics(noveltea::make_host_surface_metrics(640, 360, 640, 360),
                                            {.reference = {.size = {640, 360}}});
    REQUIRE(presentation);
    ui.resize(presentation.value());

    constexpr const char* document = R"(
<rml>
  <head>
    <style>
      body { width: 640px; height: 360px; }
      #cursor-target { display: block; width: 160px; height: 48px; cursor: text; }
    </style>
  </head>
  <body><button id="cursor-target">Cursor target</button></body>
</rml>
)";
    noveltea::core::MountedLayoutPolicy policy;
    policy.plane = noveltea::core::PresentationPlane::GameUi;
    policy.input = noveltea::core::LayoutInputMode::Normal;
    REQUIRE(ui.load_document_from_memory_for_layout("cursor-text", document,
                                                    "preview://cursor-text.rml", true, policy));
    ui.begin_frame({});

    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = 20.0f;
    motion.motion.y = 20.0f;
    (void)ui.process_event(motion);

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* loaded_document = driver->document("cursor-text");
    REQUIRE(loaded_document);
    auto* hover = loaded_document->GetContext()->GetHoverElement();
    REQUIRE(hover);
    CHECK(hover->GetId() == "cursor-target");
    CHECK(hover->GetComputedValues().cursor() == "text");

    const auto inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(noveltea::host::cursor_shape_name(inspection.effective) == "text");
    CHECK(inspection.source == "rmlui");
    CHECK(inspection.owner == "cursor-text");

    REQUIRE(ui.set_gameplay_cursor("wait"));
    const auto gameplay = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(noveltea::host::cursor_shape_name(gameplay.effective) == "wait");
    CHECK(gameplay.source == "gameplay-lua");
    CHECK(gameplay.owner == "runtime-session");

    ui.clear_gameplay_cursor();
    const auto restored = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(noveltea::host::cursor_shape_name(restored.effective) == "text");
    CHECK(restored.source == "rmlui");
    CHECK(restored.owner == "cursor-text");
}

TEST_CASE("RuntimeUI composes Mount-owned Lua cursor intent by occurrence and presentation order")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    RecordingRuntimeUiInputSink input_sink;
    ui.bind_input_sink(&input_sink);

    const auto presentation =
        noveltea::make_presentation_metrics(noveltea::make_host_surface_metrics(640, 360, 640, 360),
                                            {.reference = {.size = {640, 360}}});
    REQUIRE(presentation);
    ui.resize(presentation.value());

    constexpr const char* document = R"(
<rml><head><style>
  body { width: 640px; height: 360px; margin: 0; padding: 0; }
  button { display: block; width: 200px; height: 80px; margin: 0; }
</style></head><body><button id="action">Cursor action</button></body></rml>
)";
    noveltea::core::MountedLayoutPolicy lower_policy;
    lower_policy.plane = noveltea::core::PresentationPlane::GameUi;
    lower_policy.input = noveltea::core::LayoutInputMode::Normal;
    auto upper_policy = lower_policy;
    upper_policy.plane = noveltea::core::PresentationPlane::MenuOverlay;

    REQUIRE(ui.load_document_from_memory_for_layout(
        "layout-cursor-lower", document, "preview://layout-cursor-lower.rml", true, lower_policy, 0,
        noveltea::core::MountedLayoutOwner::Gameplay, {}, 0));
    REQUIRE(ui.load_document_from_memory_for_layout(
        "layout-cursor-upper", document, "preview://layout-cursor-upper.rml", false, upper_policy,
        0, noveltea::core::MountedLayoutOwner::Shell, {}, 1));

    const auto lower_instance = noveltea::core::ScopedLayoutInstanceId::create("cursor-lower");
    const auto upper_instance = noveltea::core::ScopedLayoutInstanceId::create("cursor-upper");
    REQUIRE(lower_instance);
    REQUIRE(upper_instance);
    const auto lower_key = noveltea::core::MountedLayoutPresentationKey{
        noveltea::core::ScopedLayoutMountKey{lower_instance.value()}};
    const auto upper_key = noveltea::core::MountedLayoutPresentationKey{
        noveltea::core::ScopedLayoutMountKey{upper_instance.value()}};
    const auto session_owner =
        noveltea::core::PresentationOwner{noveltea::core::SessionPresentationOwner{
            noveltea::core::PresentationSessionId::from_number(1)}};
    const auto shell_owner =
        noveltea::core::PresentationOwner{noveltea::core::ShellPresentationOwner{
            noveltea::core::ShellPresentationScopeId::from_number(1)}};
    const auto lower_occurrence = noveltea::core::LayoutMountOccurrenceId::from_number(101);
    const auto upper_occurrence = noveltea::core::LayoutMountOccurrenceId::from_number(202);
    ui.set_layout_mount_context(
        "layout-cursor-lower",
        noveltea::RuntimeUiLayoutMountContext{session_owner, lower_key, lower_occurrence});
    ui.set_layout_mount_context(
        "layout-cursor-upper",
        noveltea::RuntimeUiLayoutMountContext{shell_owner, upper_key, upper_occurrence});
    REQUIRE(ui.apply_layout_order({"layout-cursor-lower", "layout-cursor-upper"}));

    enum class UpperAction {
        Set,
        Clear
    };
    UpperAction upper_action = UpperAction::Set;
    bool lower_command_ok = false;
    bool upper_command_ok = false;
    const auto lower_listener = RuntimeUiFacadeAccess::add_event_listener(
        ui, "layout-cursor-lower", "action", "click",
        [&]() { lower_command_ok = static_cast<bool>(ui.set_gameplay_cursor("wait")); });
    const auto upper_listener = RuntimeUiFacadeAccess::add_event_listener(
        ui, "layout-cursor-upper", "action", "click", [&]() {
            if (upper_action == UpperAction::Set)
                upper_command_ok = static_cast<bool>(ui.set_gameplay_cursor("crosshair"));
            else {
                ui.clear_gameplay_cursor();
                upper_command_ok = true;
            }
        });
    REQUIRE(lower_listener != 0);
    REQUIRE(upper_listener != 0);
    ui.begin_frame({});

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    const auto click = [&](const char* document_id) {
        auto* action = driver->element(document_id, "action");
        REQUIRE(action);
        const auto offset = action->GetAbsoluteOffset(Rml::BoxArea::Content);
        const auto size = action->GetBox().GetSize(Rml::BoxArea::Content);
        REQUIRE(size.x > 0.0f);
        REQUIRE(size.y > 0.0f);
        const float x = offset.x + size.x * 0.5f;
        const float y = offset.y + size.y * 0.5f;
        SDL_Event motion{};
        motion.type = SDL_EVENT_MOUSE_MOTION;
        motion.motion.x = x;
        motion.motion.y = y;
        (void)ui.process_event(motion);
        SDL_Event down{};
        down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        down.button.button = SDL_BUTTON_LEFT;
        down.button.x = x;
        down.button.y = y;
        (void)ui.process_event(down);
        SDL_Event up{};
        up.type = SDL_EVENT_MOUSE_BUTTON_UP;
        up.button.button = SDL_BUTTON_LEFT;
        up.button.x = x;
        up.button.y = y;
        (void)ui.process_event(up);
    };

    click("layout-cursor-lower");
    REQUIRE(lower_command_ok);
    auto inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Wait);
    CHECK(inspection.source == "layout-lua");
    CHECK(inspection.owner == "layout-cursor-lower#101");

    REQUIRE(ui.hide_document("layout-cursor-lower"));
    REQUIRE(ui.show_document("layout-cursor-upper"));
    ui.begin_frame({});
    click("layout-cursor-upper");
    REQUIRE(upper_command_ok);
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Crosshair);
    CHECK(inspection.owner == "layout-cursor-upper#202");

    REQUIRE(ui.show_document("layout-cursor-lower"));
    auto input_none = upper_policy;
    input_none.input = noveltea::core::LayoutInputMode::None;
    REQUIRE(ui.apply_layout_policy("layout-cursor-upper", input_none, 0,
                                   noveltea::core::MountedLayoutOwner::Shell, {}, 1));
    ui.begin_frame({});
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Crosshair);
    CHECK(inspection.owner == "layout-cursor-upper#202");

    REQUIRE(ui.hide_document("layout-cursor-upper"));
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Wait);
    CHECK(inspection.owner == "layout-cursor-lower#101");
    lower_command_ok = false;
    click("layout-cursor-lower");
    REQUIRE(lower_command_ok);
    REQUIRE(ui.show_document("layout-cursor-upper"));
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Crosshair);
    CHECK(inspection.owner == "layout-cursor-upper#202");

    ui.set_layout_mount_context(
        "layout-cursor-upper",
        noveltea::RuntimeUiLayoutMountContext{shell_owner, upper_key, upper_occurrence});
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Crosshair);

    REQUIRE(ui.apply_layout_policy("layout-cursor-upper", upper_policy, 0,
                                   noveltea::core::MountedLayoutOwner::Shell, {}, 1));
    upper_action = UpperAction::Clear;
    upper_command_ok = false;
    ui.begin_frame({});
    click("layout-cursor-upper");
    REQUIRE(upper_command_ok);
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Wait);
    CHECK(inspection.owner == "layout-cursor-lower#101");

    upper_action = UpperAction::Set;
    upper_command_ok = false;
    click("layout-cursor-upper");
    REQUIRE(upper_command_ok);
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Crosshair);
    const auto replacement_occurrence = noveltea::core::LayoutMountOccurrenceId::from_number(203);
    ui.set_layout_mount_context(
        "layout-cursor-upper",
        noveltea::RuntimeUiLayoutMountContext{shell_owner, upper_key, replacement_occurrence});
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Wait);
    CHECK(inspection.owner == "layout-cursor-lower#101");

    // A failed staged replacement restores the prior occurrence before the layout-order commit.
    ui.set_layout_mount_context(
        "layout-cursor-upper",
        noveltea::RuntimeUiLayoutMountContext{shell_owner, upper_key, upper_occurrence});
    REQUIRE(ui.apply_layout_order({"layout-cursor-lower", "layout-cursor-upper"}));
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Crosshair);
    CHECK(inspection.owner == "layout-cursor-upper#202");

    // A committed replacement retires the old occurrence's request.
    ui.set_layout_mount_context(
        "layout-cursor-upper",
        noveltea::RuntimeUiLayoutMountContext{shell_owner, upper_key, replacement_occurrence});
    REQUIRE(ui.apply_layout_order({"layout-cursor-lower", "layout-cursor-upper"}));
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Wait);
    CHECK(inspection.owner == "layout-cursor-lower#101");

    upper_command_ok = false;
    click("layout-cursor-upper");
    REQUIRE(upper_command_ok);
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Crosshair);
    CHECK(inspection.owner == "layout-cursor-upper#203");
    ui.set_layout_mount_context("layout-cursor-upper", std::nullopt);
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Wait);
    CHECK(inspection.owner == "layout-cursor-lower#101");

    REQUIRE(ui.hide_document("layout-cursor-lower"));
    REQUIRE(ui.set_gameplay_cursor("progress"));
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Progress);
    CHECK(inspection.source == "gameplay-lua");
    bool gameplay_admitted = false;
    ui.bind_layout_gameplay_admission([&]() { return gameplay_admitted; });
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.source == "native-default");
    gameplay_admitted = true;
    ui.begin_frame({});
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Progress);
    CHECK(inspection.source == "gameplay-lua");

    upper_command_ok = true;
    click("layout-cursor-upper");
    CHECK_FALSE(upper_command_ok);
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Progress);
    CHECK(inspection.source == "gameplay-lua");
}

TEST_CASE("Layout admission rejection preserves the live RmlUi document and its cursor",
          "[spatial]")
{
    using namespace noveltea;
    using host::LayoutRealizer;
    test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& runtime_ui = fixture.runtime_ui();
    const auto metrics = make_presentation_metrics(make_host_surface_metrics(640, 360, 640, 360),
                                                   {.reference = {.size = {640, 360}}});
    REQUIRE(metrics);
    runtime_ui.resize(metrics.value());
    LayoutRealizer realizer(fixture.assets(), runtime_ui);
    std::ifstream project_source(
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json");
    REQUIRE(project_source.good());
    const auto project = core::decode_compiled_project(
        noveltea::core::json_access::parse(project_source).value(), "layout-admission");
    REQUIRE(project);
    REQUIRE(realizer.bind_session(project.value(), *host::HostGeneration::from_number(4)));
    presentation::RuntimeMountedLayout layout{
        .mounted = {.instance = core::MountedLayoutInstanceId::from_number(1),
                    .layout = core::LayoutId::create("form").value(),
                    .owner = core::MountedLayoutOwner::Gameplay,
                    .policy = {.plane = core::PresentationPlane::GameUi,
                               .clock = core::LayoutClockDomain::Gameplay,
                               .input = core::LayoutInputMode::Normal,
                               .gameplay_pause = core::GameplayPausePolicy::Continue,
                               .visibility = core::LayoutVisibility::Visible,
                               .escape_dismissal = core::EscapeDismissalPolicy::Ignore}},
        .source =
            presentation::RuntimeLayoutMemorySource{
                .source_url = "memory://form.rml",
                .rml = "<rml><body><input id='field' type='text'/></body></rml>"},
    };
    layout.semantic_owner =
        core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)};
    layout.semantic_key =
        core::ScopedLayoutMountKey{core::ScopedLayoutInstanceId::create("form").value()};
    layout.occurrence = core::LayoutMountOccurrenceId::from_number(1);
    REQUIRE(realizer.reconcile_layouts({layout}));
    const auto predecessor = realizer.document_id(layout.mounted.instance);
    REQUIRE(predecessor);
    auto* driver = ui::rmlui::RuntimeUiPlaybackDriver::from(runtime_ui);
    REQUIRE(driver);
    auto* document = driver->document(*predecessor);
    auto* field = driver->element(*predecessor, "field");
    REQUIRE(document);
    REQUIRE(field);
    field->SetAttribute("value", Rml::String{"typed"});
    REQUIRE(field->Focus());
    CHECK(document->GetContext()->GetFocusElement() == field);
    CHECK(runtime_ui.wants_keyboard_input());
    REQUIRE(runtime_ui.with_layout_invocation(
        *predecessor, [&] { return static_cast<bool>(runtime_ui.set_gameplay_cursor("wait")); }));

    layout.mounted.policy.input = core::LayoutInputMode::Modal;
    std::optional<std::string> staged;
    const auto rejected = realizer.reconcile_layouts({layout}, [&] {
        staged = realizer.candidate_document_id(layout.mounted.instance);
        REQUIRE(staged);
        REQUIRE(*staged != *predecessor);
        auto* candidate = driver->document(*staged);
        REQUIRE(candidate);
        CHECK_FALSE(candidate->IsVisible());
        CHECK(candidate->GetContext() != document->GetContext());
        CHECK(driver->document(*predecessor) == document);
        REQUIRE(runtime_ui.with_layout_invocation(*staged, [&] {
            return static_cast<bool>(runtime_ui.set_gameplay_cursor("crosshair"));
        }));
        return core::Result<void, core::Diagnostics>::failure({{.code = "test.late_rejection"}});
    });
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "test.late_rejection");
    REQUIRE(staged);
    CHECK_FALSE(driver->document(*staged));
    CHECK(driver->document(*predecessor) == document);
    CHECK(document->IsVisible());
    CHECK(document->GetContext()->GetFocusElement() == field);
    CHECK(field->GetAttribute<Rml::String>("value", "") == "typed");
    const auto cursor = ui::rmlui::RuntimeUiFacadeAccess::cursor_inspection(runtime_ui);
    CHECK(cursor.effective == host::CursorShape::Wait);
    CHECK(cursor.owner == *predecessor + "#1");

    REQUIRE(realizer.reconcile_layouts({layout}));
    CHECK_FALSE(driver->document(*predecessor));
    REQUIRE(driver->document(*staged));
    CHECK(driver->document(*staged)->IsVisible());
    CHECK(RuntimeUiFacadeAccess::cursor_inspection(runtime_ui).effective !=
          host::CursorShape::Crosshair);
}

TEST_CASE("RuntimeUI resolves Project named cursors from RCSS without Layout dependencies")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();

    const std::string path =
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json";
    std::ifstream stream(path);
    REQUIRE(stream.good());
    auto document = noveltea::core::json_access::parse(stream).value();

    document["resources"]["assets"].push_back(jsoncons::json::object({
        {"aliases", jsoncons::json::array()},
        {"height", 24},
        {"id", "cursor-image"},
        {"kind", "image"},
        {"path", "assets/images/cursor-image.png"},
        {"sampling", "linear"},
        {"width", 32},
    }));
    document["settings"]["cursors"] = jsoncons::json::object({
        {"defaults",
         jsoncons::json::object(
             {{"default", jsoncons::json::object({{"cursor", "default"}, {"kind", "system"}})},
              {"hotspot", jsoncons::json::object({{"kind", "inherit"}, {"semantic", "pointer"}})},
              {"pointer", jsoncons::json::object({{"id", "tea-pointer"}, {"kind", "named"}})}})},
        {"named",
         jsoncons::json::array({jsoncons::json::object(
             {{"hotspotX", 1},
              {"hotspotY", 2},
              {"id", "tea-pointer"},
              {"image", jsoncons::json::object({{"id", "cursor-image"}, {"kind", "asset"}})}})})},
    });
    auto project = noveltea::core::decode_compiled_project(document, "cursor-project.json");
    REQUIRE(project);
    fixture.project_assets().add("assets/images/cursor-image.png", solid_cursor_tga(32, 24));
    ui.configure_project_cursors(*project.value_if());

    const auto presentation =
        noveltea::make_presentation_metrics(noveltea::make_host_surface_metrics(640, 360, 640, 360),
                                            {.reference = {.size = {640, 360}}});
    REQUIRE(presentation);
    ui.resize(presentation.value());
    constexpr const char* rml = R"(
<rml><head><style>
  body { width: 640px; height: 360px; margin: 0; padding: 0; }
  button { display: block; width: 160px; height: 48px; margin: 0; padding: 0; }
  #target { cursor: tea-pointer; }
  #semantic-pointer { cursor: pointer; }
</style></head><body>
  <button id="target">Named cursor</button>
  <button id="semantic-pointer">Semantic pointer</button>
</body></rml>
)";
    noveltea::core::MountedLayoutPolicy policy;
    policy.plane = noveltea::core::PresentationPlane::GameUi;
    policy.input = noveltea::core::LayoutInputMode::Normal;
    REQUIRE(ui.load_document_from_memory_for_layout("named-cursor", rml,
                                                    "preview://named-cursor.rml", true, policy));
    ui.begin_frame({});

    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = 20.0f;
    motion.motion.y = 20.0f;
    (void)ui.process_event(motion);

    const auto inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective_name == "tea-pointer");
    CHECK(inspection.effective == noveltea::host::CursorShape::Default);
    CHECK(inspection.source == "rmlui");
    CHECK(inspection.owner == "named-cursor");

    motion.motion.y = 64.0f;
    (void)ui.process_event(motion);
    const auto pointer_inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(pointer_inspection.effective_name == "tea-pointer");
    CHECK(pointer_inspection.effective == noveltea::host::CursorShape::Pointer);
    CHECK(pointer_inspection.source == "rmlui");
    CHECK(pointer_inspection.owner == "named-cursor");
}

TEST_CASE("RuntimeUI Lua semantic cursors resolve through Project cursor defaults")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();

    const std::string path =
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json";
    std::ifstream stream(path);
    REQUIRE(stream.good());
    auto document = noveltea::core::json_access::parse(stream).value();

    document["settings"]["cursors"] = jsoncons::json::object({
        {"defaults",
         jsoncons::json::object(
             {{"default", jsoncons::json::object({{"cursor", "crosshair"}, {"kind", "system"}})},
              {"hotspot", jsoncons::json::object({{"cursor", "wait"}, {"kind", "system"}})},
              {"pointer", jsoncons::json::object({{"cursor", "text"}, {"kind", "system"}})}})},
        {"named", jsoncons::json::array()},
    });
    auto project = noveltea::core::decode_compiled_project(document, "cursor-project.json");
    REQUIRE(project);
    ui.configure_project_cursors(*project.value_if());

    REQUIRE(ui.set_gameplay_cursor("default"));
    auto inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Crosshair);
    CHECK(inspection.source == "gameplay-lua");

    REQUIRE(ui.set_gameplay_cursor("pointer"));
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Text);
    CHECK(inspection.source == "gameplay-lua");
}

TEST_CASE("RuntimeUI resolves direct RCSS image cursors through the cursor authority")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();

    const std::string path =
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json";
    std::ifstream stream(path);
    REQUIRE(stream.good());
    auto project_document = noveltea::core::json_access::parse(stream).value();

    project_document["resources"]["assets"].push_back(jsoncons::json::object({
        {"aliases", jsoncons::json::array()},
        {"height", 64},
        {"id", "cursor-image"},
        {"kind", "image"},
        {"path", "assets/images/cursor-image.png"},
        {"sampling", "nearest"},
        {"width", 256},
    }));
    project_document["resources"]["assets"].push_back(jsoncons::json::object({
        {"aliases", jsoncons::json::array()},
        {"height", 24},
        {"id", "small-cursor-image"},
        {"kind", "image"},
        {"path", "assets/images/small-cursor-image.png"},
        {"sampling", "linear"},
        {"width", 32},
    }));
    auto project = noveltea::core::decode_compiled_project(project_document, "cursor-project.json");
    REQUIRE(project);
    fixture.project_assets().add("assets/images/cursor-image.png", solid_cursor_tga(256, 64));
    fixture.project_assets().add("assets/images/small-cursor-image.png", solid_cursor_tga(32, 24));
    ui.configure_project_cursors(*project.value_if());

    const auto presentation =
        noveltea::make_presentation_metrics(noveltea::make_host_surface_metrics(640, 360, 640, 360),
                                            {.reference = {.size = {640, 360}}});
    REQUIRE(presentation);
    ui.resize(presentation.value());
    constexpr const char* rml = R"(
<rml><head><style>
  body { width: 640px; height: 360px; margin: 0; padding: 0; }
  button { display: block; width: 160px; height: 48px; margin: 0; padding: 0; }
  #target { cursor: image("project:/assets/images/cursor-image.png"); }
  #small-target { cursor: image(project:/assets/images/small-cursor-image.png); }
</style></head><body>
  <button id="target">Direct image cursor</button>
  <button id="small-target">Small direct image cursor</button>
</body></rml>
)";
    noveltea::core::MountedLayoutPolicy policy;
    policy.plane = noveltea::core::PresentationPlane::GameUi;
    policy.input = noveltea::core::LayoutInputMode::Normal;
    ui.set_layout_cursor_image_dependencies("direct-image-cursor",
                                            {"project:/assets/images/cursor-image.png",
                                             "project:/assets/images/small-cursor-image.png"});
    REQUIRE(ui.load_document_from_memory_for_layout(
        "direct-image-cursor", rml, "project:/ui/direct-image-cursor.rml", true, policy));
    ui.begin_frame({});

    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = 20.0f;
    motion.motion.y = 20.0f;
    (void)ui.process_event(motion);

    const auto inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective_name == "image(project:/assets/images/cursor-image.png)");
    CHECK(inspection.source == "rmlui");
    CHECK(inspection.owner == "direct-image-cursor");
    REQUIRE(inspection.custom);
    CHECK(inspection.custom->width == 128);
    CHECK(inspection.custom->height == 32);
    CHECK(inspection.custom->hotspot_x == 0);
    CHECK(inspection.custom->hotspot_y == 0);
    CHECK(inspection.custom->sampling == noveltea::host::CursorImageSampling::Nearest);

    motion.motion.y = 64.0f;
    (void)ui.process_event(motion);
    const auto small_inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    REQUIRE(small_inspection.custom);
    CHECK(small_inspection.custom->width == 32);
    CHECK(small_inspection.custom->height == 24);
    CHECK(small_inspection.custom->hotspot_x == 0);
    CHECK(small_inspection.custom->hotspot_y == 0);
    CHECK(small_inspection.custom->sampling == noveltea::host::CursorImageSampling::Linear);
}

TEST_CASE("RuntimeUI rejects direct RCSS image cursors outside the Layout dependency closure")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();

    const std::string path =
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json";
    std::ifstream stream(path);
    REQUIRE(stream.good());
    auto project_document = noveltea::core::json_access::parse(stream).value();

    project_document["resources"]["assets"].push_back(jsoncons::json::object({
        {"aliases", jsoncons::json::array()},
        {"height", 32},
        {"id", "cursor-image"},
        {"kind", "image"},
        {"path", "assets/images/cursor-image.png"},
        {"sampling", "linear"},
        {"width", 32},
    }));
    auto project = noveltea::core::decode_compiled_project(project_document, "cursor-project.json");
    REQUIRE(project);
    ui.configure_project_cursors(*project.value_if());

    const auto presentation =
        noveltea::make_presentation_metrics(noveltea::make_host_surface_metrics(640, 360, 640, 360),
                                            {.reference = {.size = {640, 360}}});
    REQUIRE(presentation);
    ui.resize(presentation.value());
    constexpr const char* rml = R"(
<rml><head><style>
  body { width: 640px; height: 360px; margin: 0; padding: 0; }
  #target { display: block; width: 160px; height: 48px; cursor: image(project:/assets/images/cursor-image.png); }
</style></head><body><button id="target">Undeclared direct cursor</button></body></rml>
)";
    noveltea::core::MountedLayoutPolicy policy;
    policy.plane = noveltea::core::PresentationPlane::GameUi;
    policy.input = noveltea::core::LayoutInputMode::Normal;
    ui.set_layout_cursor_image_dependencies("undeclared-direct-image-cursor", {});
    REQUIRE(ui.load_document_from_memory_for_layout(
        "undeclared-direct-image-cursor", rml, "project:/ui/undeclared-cursor.rml", true, policy));
    ui.begin_frame({});

    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = 20.0f;
    motion.motion.y = 20.0f;
    (void)ui.process_event(motion);

    const auto inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective_name == "default");
    CHECK(inspection.source == "project-default");
}

TEST_CASE("RuntimeUI retains the effective cursor until a Lua image cursor becomes realizable")
{
    const bool video_already_initialized = (SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) != 0;
    if (!video_already_initialized) {
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
        REQUIRE(SDL_InitSubSystem(SDL_INIT_VIDEO));
    }

    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();

    const std::string path =
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json";
    std::ifstream stream(path);
    REQUIRE(stream.good());
    auto project_document = noveltea::core::json_access::parse(stream).value();

    project_document["resources"]["assets"].push_back(jsoncons::json::object({
        {"aliases", jsoncons::json::array()},
        {"height", 1},
        {"id", "dynamic-cursor"},
        {"kind", "image"},
        {"path", "assets/images/dynamic-cursor.png"},
        {"sampling", "nearest"},
        {"width", 1},
    }));
    auto project = noveltea::core::decode_compiled_project(project_document, "cursor-project.json");
    REQUIRE(project);
    ui.configure_project_cursors(*project.value_if());
    fixture.project_assets().add("assets/images/dynamic-cursor.png", one_pixel_cursor_png());
    CursorTextureLoader texture_loader;
    fixture.assets().bind_texture_loader(&texture_loader);

    REQUIRE(ui.set_gameplay_cursor("wait"));
    REQUIRE(ui.set_gameplay_cursor_image(noveltea::core::AssetId::create("dynamic-cursor").value(),
                                         std::nullopt, std::nullopt));
    auto inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Wait);
    CHECK(inspection.effective_name == "wait");
    CHECK(inspection.source == "gameplay-lua");
    CHECK(texture_loader.requests == 1);

    REQUIRE(fixture.run_asset_jobs_until_idle());
    ui.begin_frame({});
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective_name == "asset:dynamic-cursor");
    CHECK(inspection.source == "gameplay-lua");
    CHECK(inspection.owner == "runtime-session");
    REQUIRE(inspection.custom);
    CHECK(inspection.custom->width == 0);
    CHECK(inspection.custom->height == 0);
    CHECK(inspection.custom->hotspot_x == 0);
    CHECK(inspection.custom->hotspot_y == 0);
    CHECK(inspection.custom->sampling == noveltea::host::CursorImageSampling::Nearest);
    CHECK(inspection.custom->fit_to_portable_bound);
    CHECK(texture_loader.requests == 1);

    fixture.assets().bind_texture_loader(nullptr);
    fixture.shutdown();
    if (!video_already_initialized)
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

TEST_CASE("RuntimeUI terminal Lua cursor image failures fall back without retrying")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();

    const std::string path =
        std::string(NOVELTEA_SOURCE_DIR) +
        "/editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json";
    std::ifstream stream(path);
    REQUIRE(stream.good());
    auto project_document = noveltea::core::json_access::parse(stream).value();

    project_document["resources"]["assets"].push_back(jsoncons::json::object({
        {"aliases", jsoncons::json::array()},
        {"height", 1},
        {"id", "broken-cursor"},
        {"kind", "image"},
        {"path", "assets/images/broken-cursor.png"},
        {"sampling", "nearest"},
        {"width", 1},
    }));
    auto project = noveltea::core::decode_compiled_project(project_document, "cursor-project.json");
    REQUIRE(project);
    ui.configure_project_cursors(*project.value_if());
    fixture.project_assets().add("assets/images/broken-cursor.png", one_pixel_cursor_png());
    CursorTextureLoader texture_loader;
    texture_loader.fail = true;
    fixture.assets().bind_texture_loader(&texture_loader);

    REQUIRE(ui.set_gameplay_cursor("wait"));
    REQUIRE(ui.set_gameplay_cursor_image(noveltea::core::AssetId::create("broken-cursor").value(),
                                         std::nullopt, std::nullopt));
    auto inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Wait);
    CHECK(texture_loader.requests == 1);

    REQUIRE(fixture.run_asset_jobs_until_idle());
    ui.begin_frame({});
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Default);
    CHECK(inspection.effective_name == "default");
    CHECK(inspection.source == "gameplay-lua");
    CHECK(inspection.owner == "runtime-session");
    CHECK_FALSE(inspection.custom);

    ui.begin_frame({});
    CHECK(texture_loader.requests == 1);
    fixture.assets().bind_texture_loader(nullptr);
}

TEST_CASE("RuntimeUI focused Layout preview keeps direct cursor image sampling metadata")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    fixture.project_assets().add("assets/images/cursor-image.png", solid_cursor_tga(32, 24));
    ui.configure_focused_preview_cursor_resources({
        {.resource_id = "cursor-image",
         .source_kind = "authoring-asset",
         .logical_path = "project:/assets/images/cursor-image.png",
         .kind = "image",
         .sampling = "nearest"},
    });

    const auto presentation =
        noveltea::make_presentation_metrics(noveltea::make_host_surface_metrics(640, 360, 640, 360),
                                            {.reference = {.size = {640, 360}}});
    REQUIRE(presentation);
    ui.resize(presentation.value());
    constexpr const char* rml = R"(
<rml><head><style>
  body { width: 640px; height: 360px; margin: 0; padding: 0; }
  #target { display: block; width: 160px; height: 48px; cursor: image(project:/assets/images/cursor-image.png); }
</style></head><body><button id="target">Preview direct cursor</button></body></rml>
)";
    noveltea::core::MountedLayoutPolicy policy;
    policy.plane = noveltea::core::PresentationPlane::GameUi;
    policy.input = noveltea::core::LayoutInputMode::Normal;
    REQUIRE(ui.load_document_from_memory_for_layout(
        "editor_authored_layout_preview", rml, "project:/ui/focused-layout.rml", true, policy));
    ui.begin_frame({});

    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = 20.0f;
    motion.motion.y = 20.0f;
    (void)ui.process_event(motion);

    const auto inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective_name == "image(project:/assets/images/cursor-image.png)");
    CHECK(inspection.source == "rmlui");
    REQUIRE(inspection.custom);
    CHECK(inspection.custom->sampling == noveltea::host::CursorImageSampling::Nearest);
    CHECK(inspection.custom->fit_to_portable_bound);
}

TEST_CASE("RuntimeUI cursor semantics distinguish auto hidden and native shapes")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    const auto presentation =
        noveltea::make_presentation_metrics(noveltea::make_host_surface_metrics(640, 360, 640, 360),
                                            {.reference = {.size = {640, 360}}});
    REQUIRE(presentation);
    ui.resize(presentation.value());

    constexpr const char* document = R"(
<rml>
  <head>
    <style>
      body { width: 640px; height: 360px; margin: 0; padding: 0; }
      button { display: block; width: 220px; height: 16px; margin: 0; padding: 0; }
    </style>
  </head>
  <body>
    <button style="cursor: default;">default</button>
    <button style="cursor: pointer;">pointer</button>
    <button style="cursor: text;">text</button>
    <button style="cursor: wait;">wait</button>
    <button style="cursor: progress;">progress</button>
    <button style="cursor: crosshair;">crosshair</button>
    <button style="cursor: move;">move</button>
    <button style="cursor: not-allowed;">not-allowed</button>
    <button style="cursor: ns-resize;">ns-resize</button>
    <button style="cursor: ew-resize;">ew-resize</button>
    <button style="cursor: nesw-resize;">nesw-resize</button>
    <button style="cursor: nwse-resize;">nwse-resize</button>
    <button style="cursor: none;">none</button>
    <button style="cursor: auto;">auto</button>
    <button style="cursor: arrow;">legacy arrow</button>
    <button style="cursor: cross;">legacy cross</button>
    <button style="cursor: unavailable;">legacy unavailable</button>
    <button style="cursor: resize;">legacy resize</button>
    <button style="cursor: rmlui-scroll-up;">private autoscroll</button>
  </body>
</rml>
)";
    noveltea::core::MountedLayoutPolicy policy;
    policy.plane = noveltea::core::PresentationPlane::GameUi;
    policy.input = noveltea::core::LayoutInputMode::Normal;
    REQUIRE(ui.load_document_from_memory_for_layout(
        "cursor-semantics", document, "preview://cursor-semantics.rml", true, policy));
    ui.begin_frame({});

    struct Case {
        std::size_t row = 0;
        noveltea::host::CursorShape expected = noveltea::host::CursorShape::Default;
    };
    const std::vector<Case> cases{
        {0, noveltea::host::CursorShape::Default},
        {1, noveltea::host::CursorShape::Pointer},
        {2, noveltea::host::CursorShape::Text},
        {3, noveltea::host::CursorShape::Wait},
        {4, noveltea::host::CursorShape::Progress},
        {5, noveltea::host::CursorShape::Crosshair},
        {6, noveltea::host::CursorShape::Move},
        {7, noveltea::host::CursorShape::NotAllowed},
        {8, noveltea::host::CursorShape::NsResize},
        {9, noveltea::host::CursorShape::EwResize},
        {10, noveltea::host::CursorShape::NeswResize},
        {11, noveltea::host::CursorShape::NwseResize},
        {12, noveltea::host::CursorShape::Hidden},
        {14, noveltea::host::CursorShape::Default},
        {15, noveltea::host::CursorShape::Crosshair},
        {16, noveltea::host::CursorShape::NotAllowed},
        {17, noveltea::host::CursorShape::NwseResize},
        {18, noveltea::host::CursorShape::Move},
    };
    for (const auto& value : cases) {
        SDL_Event motion{};
        motion.type = SDL_EVENT_MOUSE_MOTION;
        motion.motion.x = 8.0f;
        motion.motion.y = 8.0f + 16.0f * static_cast<float>(value.row);
        (void)ui.process_event(motion);
        const auto inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
        CAPTURE(value.row);
        CHECK(inspection.effective == value.expected);
        CHECK(inspection.source == "rmlui");
        CHECK(inspection.owner == "cursor-semantics");
    }

    SDL_Event auto_motion{};
    auto_motion.type = SDL_EVENT_MOUSE_MOTION;
    auto_motion.motion.x = 8.0f;
    auto_motion.motion.y = 8.0f + 16.0f * 13.0f;
    (void)ui.process_event(auto_motion);
    const auto auto_inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(auto_inspection.effective == noveltea::host::CursorShape::Default);
    CHECK(auto_inspection.source == "native-default");
    CHECK(auto_inspection.owner.empty());
}

TEST_CASE("RuntimeUI world Hotspot cursors share central arbitration with click-through Layouts")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    const auto presentation =
        noveltea::make_presentation_metrics(noveltea::make_host_surface_metrics(640, 360, 640, 360),
                                            {.reference = {.size = {640, 360}}});
    REQUIRE(presentation);
    ui.resize(presentation.value());
    ui.configure_focused_preview_cursors({.default_cursor = "default",
                                          .pointer_cursor = "pointer",
                                          .hotspot_cursor = "crosshair",
                                          .named = {}});

    ui.set_world_hotspot_cursor(std::nullopt, "room-hotspot:room:desk");
    auto inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Crosshair);
    CHECK(inspection.source == "world-hotspot");
    CHECK(inspection.owner == "room-hotspot:room:desk");

    constexpr const char* clickthrough_document = R"(
<rml><head><style>
  body { width: 640px; height: 360px; margin: 0; padding: 0; pointer-events: none; }
  #overlay { width: 200px; height: 80px; cursor: wait; pointer-events: none; }
</style></head><body><div id="overlay">Overlay</div></body></rml>
)";
    constexpr const char* owning_document = R"(
<rml><head><style>
  body { width: 640px; height: 360px; margin: 0; padding: 0; }
  #target { display: block; width: 200px; height: 80px; margin: 0; cursor: text; }
</style></head><body><button id="target">Target</button></body></rml>
)";
    noveltea::core::MountedLayoutPolicy policy{};
    policy.plane = noveltea::core::PresentationPlane::MenuOverlay;
    policy.clock = noveltea::core::LayoutClockDomain::UnscaledPresentation;
    policy.input = noveltea::core::LayoutInputMode::Normal;
    REQUIRE(ui.load_document_from_memory_for_layout("hotspot-clickthrough", clickthrough_document,
                                                    "preview://hotspot-clickthrough.rml", true,
                                                    policy));
    ui.begin_frame({});
    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = 20.0f;
    motion.motion.y = 20.0f;
    (void)ui.process_event(motion);
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Crosshair);
    CHECK(inspection.source == "world-hotspot");

    REQUIRE(ui.load_document_from_memory_for_layout("hotspot-owner", owning_document,
                                                    "preview://hotspot-owner.rml", true, policy));
    ui.begin_frame({});
    (void)ui.process_event(motion);
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Text);
    CHECK(inspection.source == "rmlui");
    CHECK(inspection.owner == "hotspot-owner");
#if NOVELTEA_ENABLE_DEVTOOLS
    const auto devtools_contexts = ui.devtools_context_snapshot();
    const auto owning_context =
        std::find_if(devtools_contexts.begin(), devtools_contexts.end(), [](const auto& context) {
            return context.hover && context.hover->id == "target";
        });
    REQUIRE(owning_context != devtools_contexts.end());
    CHECK_FALSE(owning_context->name.empty());
    CHECK(owning_context->label == "Menu Overlay — hotspot-clickthrough + hotspot-owner");
    CHECK_FALSE(owning_context->lifecycle_identity.empty());
    CHECK(owning_context->plane == "menu-overlay");
    CHECK(owning_context->clock == "unscaled-presentation");
    CHECK(owning_context->input_mode == "normal");
    CHECK(owning_context->owner == "gameplay");
    CHECK(owning_context->scale_domain == "ui-inherit-text-inherit");
    CHECK(owning_context->width > 0);
    CHECK(owning_context->height > 0);
    CHECK(owning_context->media_query_width > 0);
    CHECK(owning_context->media_query_height > 0);
    CHECK(owning_context->requested_ui_scale > 0.0f);
    CHECK(owning_context->ui_raster_scale_x > 0.0f);
    CHECK(owning_context->ui_raster_scale_y > 0.0f);
    CHECK(owning_context->has_inspectable_documents);
    CHECK(owning_context->recent_event_processed);
    CHECK(owning_context->mouse_interacting);
    REQUIRE(owning_context->hover);
    CHECK(owning_context->hover->document_id == "hotspot-owner");
    CHECK(owning_context->hover->tag == "button");
    CHECK(owning_context->hover->id == "target");
    CHECK(owning_context->hover->pointer_events == "auto");
#endif

    REQUIRE(ui.hide_document("hotspot-owner"));
    ui.begin_frame({});
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Crosshair);
    CHECK(inspection.source == "world-hotspot");

    ui.set_world_hotspot_cursor(
        noveltea::core::compiled::CursorTarget{noveltea::core::compiled::CursorTargetKind::System,
                                               noveltea::core::compiled::CursorSystemName::Wait,
                                               {}},
        "room-hotspot:room:desk");
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Wait);
    CHECK(inspection.source == "world-hotspot");

    ui.clear_world_hotspot_cursor();
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Default);
    CHECK(inspection.source == "project-default");
}

TEST_CASE(
    "RuntimeUI cursor arbitration follows front-to-back input ownership under a stationary pointer")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    const auto presentation =
        noveltea::make_presentation_metrics(noveltea::make_host_surface_metrics(640, 360, 640, 360),
                                            {.reference = {.size = {640, 360}}});
    REQUIRE(presentation);
    ui.resize(presentation.value());

    constexpr const char* lower_document = R"(
<rml><head><style>
  body { width: 640px; height: 360px; margin: 0; padding: 0; }
  #lower { display: block; width: 200px; height: 80px; margin: 0; cursor: pointer; }
</style></head><body><button id="lower">Lower</button></body></rml>
)";
    constexpr const char* top_document = R"(
<rml><head><style>
  body { width: 640px; height: 360px; margin: 0; padding: 0; }
  #top { display: block; width: 200px; height: 80px; margin: 0; cursor: text; }
</style></head><body><button id="top">Top</button></body></rml>
)";
    constexpr const char* clickthrough_document = R"(
<rml><head><style>
  body { width: 640px; height: 360px; margin: 0; padding: 0; pointer-events: none; }
  #overlay { width: 200px; height: 80px; cursor: wait; pointer-events: none; }
</style></head><body><div id="overlay">Overlay</div></body></rml>
)";
    constexpr const char* modal_document = R"(
<rml><head><style>
  body { width: 640px; height: 360px; margin: 0; padding: 0; cursor: auto; }
</style></head><body>Modal shield</body></rml>
)";

    noveltea::core::MountedLayoutPolicy lower_policy;
    lower_policy.plane = noveltea::core::PresentationPlane::GameUi;
    lower_policy.input = noveltea::core::LayoutInputMode::Normal;
    auto top_policy = lower_policy;
    top_policy.plane = noveltea::core::PresentationPlane::MenuOverlay;
    auto modal_policy = top_policy;
    modal_policy.plane = noveltea::core::PresentationPlane::Modal;
    modal_policy.input = noveltea::core::LayoutInputMode::Modal;

    REQUIRE(ui.load_document_from_memory_for_layout(
        "cursor-lower", lower_document, "preview://cursor-lower.rml", true, lower_policy, 0,
        noveltea::core::MountedLayoutOwner::Gameplay, {}, 0));
    REQUIRE(ui.load_document_from_memory_for_layout(
        "cursor-top", top_document, "preview://cursor-top.rml", true, top_policy, 0,
        noveltea::core::MountedLayoutOwner::Gameplay, {}, 0));
    ui.begin_frame({});

    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = 20.0f;
    motion.motion.y = 20.0f;
    (void)ui.process_event(motion);
    auto inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Text);
    CHECK(inspection.source == "rmlui");
    CHECK(inspection.owner == "cursor-top");

    REQUIRE(ui.hide_document("cursor-top"));
    ui.begin_frame({});
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Pointer);
    CHECK(inspection.owner == "cursor-lower");

    REQUIRE(ui.load_document_from_memory_for_layout(
        "cursor-clickthrough", clickthrough_document, "preview://cursor-clickthrough.rml", true,
        top_policy, 1, noveltea::core::MountedLayoutOwner::Gameplay, {}, 1));
    ui.begin_frame({});
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Pointer);
    CHECK(inspection.owner == "cursor-lower");

    REQUIRE(ui.hide_document("cursor-clickthrough"));
    REQUIRE(ui.show_document("cursor-top"));
    ui.begin_frame({});
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Text);
    CHECK(inspection.owner == "cursor-top");

    REQUIRE(ui.hide_document("cursor-top"));
    REQUIRE(ui.load_document_from_memory_for_layout(
        "cursor-modal", modal_document, "preview://cursor-modal.rml", true, modal_policy, 0,
        noveltea::core::MountedLayoutOwner::Shell, {}, 2));
    ui.begin_frame({});
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Default);
    CHECK(inspection.source == "native-default");
}

TEST_CASE("RuntimeUI clears transient cursor eligibility across bars leave and focus loss")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    const auto presentation =
        noveltea::make_presentation_metrics(noveltea::make_host_surface_metrics(640, 480, 640, 480),
                                            {.reference = {.size = {640, 360}}});
    REQUIRE(presentation);
    ui.resize(presentation.value());

    constexpr const char* document = R"(
<rml><head><style>
  body { width: 640px; height: 360px; margin: 0; padding: 0; }
  #target { display: block; width: 200px; height: 120px; margin: 0; cursor: pointer; }
</style></head><body><button id="target">Target</button></body></rml>
)";
    noveltea::core::MountedLayoutPolicy policy;
    policy.plane = noveltea::core::PresentationPlane::GameUi;
    policy.input = noveltea::core::LayoutInputMode::Normal;
    REQUIRE(ui.load_document_from_memory_for_layout("cursor-leave", document,
                                                    "preview://cursor-leave.rml", true, policy));
    ui.begin_frame({});

    const auto move = [&](float x, float y) {
        SDL_Event motion{};
        motion.type = SDL_EVENT_MOUSE_MOTION;
        motion.motion.x = x;
        motion.motion.y = y;
        (void)ui.process_event(motion);
        return RuntimeUiFacadeAccess::cursor_inspection(ui);
    };

    auto inspection = move(20.0f, 80.0f);
    CHECK(inspection.effective == noveltea::host::CursorShape::Pointer);
    CHECK(inspection.owner == "cursor-leave");

    inspection = move(20.0f, 10.0f);
    CHECK(inspection.effective == noveltea::host::CursorShape::Default);
    CHECK(inspection.source == "native-default");

    inspection = move(20.0f, 80.0f);
    CHECK(inspection.effective == noveltea::host::CursorShape::Pointer);

    SDL_Event leave{};
    leave.type = SDL_EVENT_WINDOW_MOUSE_LEAVE;
    (void)ui.process_event(leave);
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Default);
    CHECK(inspection.source == "native-default");

    inspection = move(20.0f, 80.0f);
    CHECK(inspection.effective == noveltea::host::CursorShape::Pointer);

    SDL_Event focus_lost{};
    focus_lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    (void)ui.process_event(focus_lost);
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Default);
    CHECK(inspection.source == "native-default");

    REQUIRE(ui.set_gameplay_cursor("wait"));
    inspection = move(20.0f, 80.0f);
    CHECK(inspection.effective == noveltea::host::CursorShape::Wait);
    CHECK(inspection.source == "gameplay-lua");
    CHECK(inspection.owner == "runtime-session");

    inspection = move(20.0f, 10.0f);
    CHECK(inspection.effective == noveltea::host::CursorShape::Wait);
    CHECK(inspection.source == "gameplay-lua");

    (void)ui.process_event(leave);
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Wait);
    CHECK(inspection.source == "gameplay-lua");

    (void)ui.process_event(focus_lost);
    inspection = RuntimeUiFacadeAccess::cursor_inspection(ui);
    CHECK(inspection.effective == noveltea::host::CursorShape::Wait);
    CHECK(inspection.source == "gameplay-lua");
}

TEST_CASE("RuntimeUI preserves lifecycle document state across migration and reload")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, "gameplay", kDocument,
                                                             "preview://gameplay.rml", true));
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, "menu", kDocument,
                                                             "preview://menu.rml", true));

    noveltea::core::MountedLayoutPolicy gameplay;
    gameplay.plane = noveltea::core::PresentationPlane::GameUi;
    gameplay.clock = noveltea::core::LayoutClockDomain::Gameplay;
    gameplay.input = noveltea::core::LayoutInputMode::Normal;
    REQUIRE(ui.apply_layout_policy("gameplay", gameplay, 0));

    auto menu = gameplay;
    menu.clock = noveltea::core::LayoutClockDomain::UnscaledPresentation;
    menu.input = noveltea::core::LayoutInputMode::BlockGameplay;
    REQUIRE(ui.apply_layout_policy("menu", menu, 1));
    REQUIRE(ui.apply_layout_order({"gameplay", "menu"}));
    REQUIRE(ui.hide_document("menu"));

    int activations = 0;
    const auto listener = RuntimeUiFacadeAccess::add_event_listener(
        ui, "gameplay", "action", "click", [&activations]() { ++activations; });
    REQUIRE(listener != 0);

    auto* playback_driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(playback_driver);
    auto* action = playback_driver->element("gameplay", "action");
    REQUIRE(action);
    auto* action_before_context_migration = action;
    action->Focus();
    REQUIRE(action->IsPseudoClassSet("focus"));
    REQUIRE(action->DispatchEvent("click", Rml::Dictionary{}));
    CHECK(activations == 1);

    REQUIRE(ui.apply_layout_policy("gameplay", gameplay, 2));
    action = playback_driver->element("gameplay", "action");
    REQUIRE(action);
    CHECK(action != action_before_context_migration);
    CHECK(action->IsPseudoClassSet("focus"));
    REQUIRE(action->DispatchEvent("click", Rml::Dictionary{}));
    CHECK(activations == 2);

    REQUIRE(ui.reload_documents_and_styles());
    action = playback_driver->element("gameplay", "action");
    REQUIRE(action);
    CHECK(action->IsPseudoClassSet("focus"));
    REQUIRE(action->DispatchEvent("click", Rml::Dictionary{}));
    CHECK(activations == 3);

    REQUIRE(ui.reset_backend());
    action = playback_driver->element("gameplay", "action");
    REQUIRE(action);
    CHECK(action->IsPseudoClassSet("focus"));
    REQUIRE(action->DispatchEvent("click", Rml::Dictionary{}));
    CHECK(activations == 4);

    auto* menu_document = playback_driver->document("menu");
    REQUIRE(menu_document);
    CHECK_FALSE(menu_document->IsVisible());
    CHECK(RuntimeUiFacadeAccess::remove_event_listener(ui, listener));

    ui.shutdown();
    ui.shutdown();
    CHECK_FALSE(ui.is_initialized());
    REQUIRE(fixture.initialize());
    CHECK(ui.is_initialized());
}

TEST_CASE("RuntimeUI applies Room placement geometry to placement-attached Layout documents")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "room-placement-layout", kDocument, "preview://room-placement-layout.rml", true));

    noveltea::core::MountedLayoutPolicy policy;
    policy.plane = noveltea::core::PresentationPlane::WorldOverlay;
    policy.clock = noveltea::core::LayoutClockDomain::Gameplay;
    policy.input = noveltea::core::LayoutInputMode::Normal;
    REQUIRE(ui.apply_layout_policy("room-placement-layout", policy, 0));

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* document = driver->document("room-placement-layout");
    REQUIRE(document);
    REQUIRE(document->GetContext());
    const auto dimensions = document->GetContext()->GetDimensions();
    REQUIRE(dimensions.x > 0);
    REQUIRE(dimensions.y > 0);

    REQUIRE(document->SetProperty("left", "13px"));
    REQUIRE(document->SetProperty("top", "17px"));
    REQUIRE(document->SetProperty("width", "321px"));
    REQUIRE(document->SetProperty("height", "222px"));
    REQUIRE(document->SetProperty("transform-origin-x", "7px"));
    REQUIRE(document->SetProperty("transform-origin-y", "9px"));
    REQUIRE(document->SetProperty("transform", "rotate(3deg)"));
    const auto authored_left = *document->GetLocalProperty(Rml::PropertyId::Left);
    const auto authored_top = *document->GetLocalProperty(Rml::PropertyId::Top);
    const auto authored_width = *document->GetLocalProperty(Rml::PropertyId::Width);
    const auto authored_height = *document->GetLocalProperty(Rml::PropertyId::Height);
    const auto authored_origin_x = *document->GetLocalProperty(Rml::PropertyId::TransformOriginX);
    const auto authored_origin_y = *document->GetLocalProperty(Rml::PropertyId::TransformOriginY);
    const auto authored_transform = *document->GetLocalProperty(Rml::PropertyId::Transform);

    const auto room = noveltea::core::RoomId::create("room");
    const auto placement = noveltea::core::RoomPlacementId::create("panel");
    REQUIRE(room);
    REQUIRE(placement);
    const noveltea::core::PresentationCamera camera{
        .space = {.size = {static_cast<double>(dimensions.x), static_cast<double>(dimensions.y)},
                  .bounds = std::nullopt,
                  .edge_policy = noveltea::core::compiled::WorldPresentationEdgePolicy::Overscan},
        .view = {{static_cast<double>(dimensions.x) * 0.5, static_cast<double>(dimensions.y) * 0.5},
                 2.0,
                 15.0}};
    const noveltea::core::PresentationLayoutRoomGeometry geometry{.bounds = {0.1, 0.2, 0.25, 0.3},
                                                                  .camera = camera};

    noveltea::RuntimeUiLayoutMountContext mount_context{
        noveltea::core::PresentationOwner{noveltea::core::RoomPresentationOwner{*room.value_if()}},
        noveltea::core::MountedLayoutPresentationKey{
            noveltea::core::RoomPlacementLayoutMountKey{*room.value_if(), *placement.value_if()}},
        noveltea::core::LayoutMountOccurrenceId::from_number(1),
        {},
        {},
        std::nullopt,
        {},
        {},
        1.0,
        std::nullopt,
        {},
        "room-placement-layout",
        0,
        std::nullopt};

    // A Mount without engine-owned placement geometry must not alter authored root styles.
    ui.set_layout_mount_context("room-placement-layout", mount_context);
    REQUIRE(document->GetLocalProperty(Rml::PropertyId::Left));
    REQUIRE(document->GetLocalProperty(Rml::PropertyId::Top));
    REQUIRE(document->GetLocalProperty(Rml::PropertyId::Width));
    REQUIRE(document->GetLocalProperty(Rml::PropertyId::Height));
    REQUIRE(document->GetLocalProperty(Rml::PropertyId::TransformOriginX));
    REQUIRE(document->GetLocalProperty(Rml::PropertyId::TransformOriginY));
    REQUIRE(document->GetLocalProperty(Rml::PropertyId::Transform));
    CHECK(*document->GetLocalProperty(Rml::PropertyId::Left) == authored_left);
    CHECK(*document->GetLocalProperty(Rml::PropertyId::Top) == authored_top);
    CHECK(*document->GetLocalProperty(Rml::PropertyId::Width) == authored_width);
    CHECK(*document->GetLocalProperty(Rml::PropertyId::Height) == authored_height);
    CHECK(*document->GetLocalProperty(Rml::PropertyId::TransformOriginX) == authored_origin_x);
    CHECK(*document->GetLocalProperty(Rml::PropertyId::TransformOriginY) == authored_origin_y);
    CHECK(*document->GetLocalProperty(Rml::PropertyId::Transform) == authored_transform);

    mount_context.room_geometry = geometry;
    ui.set_layout_mount_context("room-placement-layout", mount_context);

    REQUIRE(document->GetContext()->Update());
    document->UpdateDocument();
    const auto expected = noveltea::WorldPresentationLayoutPolicy::project_room_rect(
        geometry.bounds, geometry.camera,
        {static_cast<float>(dimensions.x), static_cast<float>(dimensions.y)});
    const auto size = document->GetBox().GetSize(Rml::BoxArea::Border);
    const auto offset = document->GetAbsoluteOffset(Rml::BoxArea::Border);
    CHECK(size.x == Catch::Approx(expected.rect.width));
    CHECK(size.y == Catch::Approx(expected.rect.height));
    CHECK(offset.x == Catch::Approx(expected.rect.x));
    CHECK(offset.y == Catch::Approx(expected.rect.y));
    CHECK(document->GetComputedValues().transform() != nullptr);
    CHECK(document->GetProperty("transform-origin-x") != nullptr);
    CHECK(document->GetProperty("transform-origin-y") != nullptr);

    const auto resized_presentation = noveltea::make_presentation_metrics(
        noveltea::make_host_surface_metrics(1280, 720, 1280, 720),
        {.reference = {.size = {1280, 720}}});
    REQUIRE(resized_presentation);
    ui.resize(*resized_presentation.value_if());
    REQUIRE(document->GetContext()->Update());
    document->UpdateDocument();
    const auto resized_dimensions = document->GetContext()->GetDimensions();
    REQUIRE(resized_dimensions.x > 0);
    REQUIRE(resized_dimensions.y > 0);
    REQUIRE((resized_dimensions.x != dimensions.x || resized_dimensions.y != dimensions.y));
    const auto resized_expected = noveltea::WorldPresentationLayoutPolicy::project_room_rect(
        geometry.bounds, geometry.camera,
        {static_cast<float>(resized_dimensions.x), static_cast<float>(resized_dimensions.y)});
    const auto resized_size = document->GetBox().GetSize(Rml::BoxArea::Border);
    const auto resized_offset = document->GetAbsoluteOffset(Rml::BoxArea::Border);
    CHECK(resized_size.x == Catch::Approx(resized_expected.rect.width));
    CHECK(resized_size.y == Catch::Approx(resized_expected.rect.height));
    CHECK(resized_offset.x == Catch::Approx(resized_expected.rect.x));
    CHECK(resized_offset.y == Catch::Approx(resized_expected.rect.y));

    const auto candidate_presentation = noveltea::make_presentation_metrics(
        noveltea::make_host_surface_metrics(1024, 768, 1024, 768),
        {.reference = {.size = {1024, 768}}});
    REQUIRE(candidate_presentation);
    auto prepared_environment = ui.prepare_environment(
        *candidate_presentation.value_if(), noveltea::core::RuntimeUserSettings::defaults());
    REQUIRE(prepared_environment);
    ui.commit_environment(std::move(*prepared_environment.value_if()));
    REQUIRE(document->GetContext()->Update());
    document->UpdateDocument();
    const auto candidate_dimensions = document->GetContext()->GetDimensions();
    REQUIRE(candidate_dimensions.x > 0);
    REQUIRE(candidate_dimensions.y > 0);
    REQUIRE((candidate_dimensions.x != resized_dimensions.x ||
             candidate_dimensions.y != resized_dimensions.y));
    const auto candidate_expected = noveltea::WorldPresentationLayoutPolicy::project_room_rect(
        geometry.bounds, geometry.camera,
        {static_cast<float>(candidate_dimensions.x), static_cast<float>(candidate_dimensions.y)});
    const auto candidate_size = document->GetBox().GetSize(Rml::BoxArea::Border);
    const auto candidate_offset = document->GetAbsoluteOffset(Rml::BoxArea::Border);
    CHECK(candidate_size.x == Catch::Approx(candidate_expected.rect.width));
    CHECK(candidate_size.y == Catch::Approx(candidate_expected.rect.height));
    CHECK(candidate_offset.x == Catch::Approx(candidate_expected.rect.x));
    CHECK(candidate_offset.y == Catch::Approx(candidate_expected.rect.y));

    auto scaled_settings = noveltea::core::RuntimeUserSettings::create(1.5, 1.0);
    REQUIRE(scaled_settings);
    REQUIRE(ui.reconfigure_user_settings(*scaled_settings.value_if()));
    REQUIRE(document->GetContext()->Update());
    document->UpdateDocument();
    const auto scaled_dimensions = document->GetContext()->GetDimensions();
    REQUIRE(scaled_dimensions.x > 0);
    REQUIRE(scaled_dimensions.y > 0);
    REQUIRE((scaled_dimensions.x != candidate_dimensions.x ||
             scaled_dimensions.y != candidate_dimensions.y));
    const auto scaled_expected = noveltea::WorldPresentationLayoutPolicy::project_room_rect(
        geometry.bounds, geometry.camera,
        {static_cast<float>(scaled_dimensions.x), static_cast<float>(scaled_dimensions.y)});
    const auto scaled_size = document->GetBox().GetSize(Rml::BoxArea::Border);
    const auto scaled_offset = document->GetAbsoluteOffset(Rml::BoxArea::Border);
    CHECK(scaled_size.x == Catch::Approx(scaled_expected.rect.width));
    CHECK(scaled_size.y == Catch::Approx(scaled_expected.rect.height));
    CHECK(scaled_offset.x == Catch::Approx(scaled_expected.rect.x));
    CHECK(scaled_offset.y == Catch::Approx(scaled_expected.rect.y));

    REQUIRE(ui.reconfigure_user_settings(noveltea::core::RuntimeUserSettings::defaults()));
    REQUIRE(document->GetContext()->Update());
    document->UpdateDocument();
    const auto restored_dimensions = document->GetContext()->GetDimensions();
    const auto restored_expected = noveltea::WorldPresentationLayoutPolicy::project_room_rect(
        geometry.bounds, geometry.camera,
        {static_cast<float>(restored_dimensions.x), static_cast<float>(restored_dimensions.y)});
    const auto restored_size = document->GetBox().GetSize(Rml::BoxArea::Border);
    const auto restored_offset = document->GetAbsoluteOffset(Rml::BoxArea::Border);
    CHECK(restored_size.x == Catch::Approx(restored_expected.rect.width));
    CHECK(restored_size.y == Catch::Approx(restored_expected.rect.height));
    CHECK(restored_offset.x == Catch::Approx(restored_expected.rect.x));
    CHECK(restored_offset.y == Catch::Approx(restored_expected.rect.y));

    ui.set_layout_mount_context("room-placement-layout", std::nullopt);
    REQUIRE(document->GetContext()->Update());
    document->UpdateDocument();
    REQUIRE(document->GetLocalProperty(Rml::PropertyId::Left));
    REQUIRE(document->GetLocalProperty(Rml::PropertyId::Top));
    REQUIRE(document->GetLocalProperty(Rml::PropertyId::Width));
    REQUIRE(document->GetLocalProperty(Rml::PropertyId::Height));
    REQUIRE(document->GetLocalProperty(Rml::PropertyId::TransformOriginX));
    REQUIRE(document->GetLocalProperty(Rml::PropertyId::TransformOriginY));
    REQUIRE(document->GetLocalProperty(Rml::PropertyId::Transform));
    CHECK(*document->GetLocalProperty(Rml::PropertyId::Left) == authored_left);
    CHECK(*document->GetLocalProperty(Rml::PropertyId::Top) == authored_top);
    CHECK(*document->GetLocalProperty(Rml::PropertyId::Width) == authored_width);
    CHECK(*document->GetLocalProperty(Rml::PropertyId::Height) == authored_height);
    CHECK(*document->GetLocalProperty(Rml::PropertyId::TransformOriginX) == authored_origin_x);
    CHECK(*document->GetLocalProperty(Rml::PropertyId::TransformOriginY) == authored_origin_y);
    CHECK(*document->GetLocalProperty(Rml::PropertyId::Transform) == authored_transform);
    CHECK(document->GetComputedValues().transform() != nullptr);

    // A same-occurrence reload replaces the RmlUi document from authored source. Placement geometry
    // must be reapplied to the replacement without preserving the engine-owned pixels as authored
    // state, and ending ownership must restore the freshly reloaded source styles.
    ui.set_layout_mount_context("room-placement-layout", mount_context);
    REQUIRE(ui.reload_documents_and_styles());
    document = driver->document("room-placement-layout");
    REQUIRE(document);
    REQUIRE(document->GetContext());
    REQUIRE(document->GetContext()->Update());
    document->UpdateDocument();
    const auto reloaded_dimensions = document->GetContext()->GetDimensions();
    const auto reloaded_expected = noveltea::WorldPresentationLayoutPolicy::project_room_rect(
        geometry.bounds, geometry.camera,
        {static_cast<float>(reloaded_dimensions.x), static_cast<float>(reloaded_dimensions.y)});
    const auto reloaded_size = document->GetBox().GetSize(Rml::BoxArea::Border);
    const auto reloaded_offset = document->GetAbsoluteOffset(Rml::BoxArea::Border);
    CHECK(reloaded_size.x == Catch::Approx(reloaded_expected.rect.width));
    CHECK(reloaded_size.y == Catch::Approx(reloaded_expected.rect.height));
    CHECK(reloaded_offset.x == Catch::Approx(reloaded_expected.rect.x));
    CHECK(reloaded_offset.y == Catch::Approx(reloaded_expected.rect.y));

    ui.set_layout_mount_context("room-placement-layout", std::nullopt);
    REQUIRE(document->GetContext()->Update());
    document->UpdateDocument();
    const auto source_size = document->GetBox().GetSize(Rml::BoxArea::Border);
    CHECK(source_size.x == Catch::Approx(640.0f));
    CHECK(source_size.y == Catch::Approx(360.0f));
    CHECK(document->GetLocalProperty(Rml::PropertyId::Transform) == nullptr);
}

TEST_CASE("RuntimeUI migrates a Layout when its effective scale domain changes")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    const noveltea::core::MountedLayoutPolicy policy{
        .plane = noveltea::core::PresentationPlane::GameUi,
        .clock = noveltea::core::LayoutClockDomain::Gameplay,
        .input = noveltea::core::LayoutInputMode::Normal,
        .gameplay_pause = noveltea::core::GameplayPausePolicy::Continue,
        .visibility = noveltea::core::LayoutVisibility::Visible,
        .escape_dismissal = noveltea::core::EscapeDismissalPolicy::Ignore,
        .entrance_operation = std::nullopt,
        .exit_operation = std::nullopt,
    };
    REQUIRE(ui.load_document_from_memory_for_layout(
        "scaled", kDocument, "preview://scaled.rml", true, policy, 1,
        noveltea::core::MountedLayoutOwner::Gameplay, noveltea::core::LayoutScalePolicy{}, 0));
    REQUIRE(ui.load_document_from_memory_for_layout(
        "scaled-peer", kDocument, "preview://scaled-peer.rml", true, policy, 1,
        noveltea::core::MountedLayoutOwner::Gameplay, noveltea::core::LayoutScalePolicy{}, 0));

    int activations = 0;
    const auto listener = RuntimeUiFacadeAccess::add_event_listener(
        ui, "scaled", "action", "click", [&activations]() { ++activations; });
    REQUIRE(listener != 0);
    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* document = driver->document("scaled");
    auto* peer_document = driver->document("scaled-peer");
    auto* action = driver->element("scaled", "action");
    REQUIRE(document);
    REQUIRE(peer_document);
    REQUIRE(action);
    auto* context = document->GetContext();
    REQUIRE(context);
    CHECK(peer_document->GetContext() == context);
    action->Focus();
    REQUIRE(action->DispatchEvent("click", Rml::Dictionary{}));
    CHECK(activations == 1);

    const noveltea::core::LayoutScalePolicy ignore_ui{
        noveltea::core::LayoutScaleInheritance::Ignore,
        noveltea::core::LayoutScaleInheritance::Inherit,
    };
    REQUIRE(ui.apply_layout_policy("scaled", policy, 1,
                                   noveltea::core::MountedLayoutOwner::Gameplay, ignore_ui, 0));
    auto* migrated_document = driver->document("scaled");
    auto* migrated_action = driver->element("scaled", "action");
    REQUIRE(migrated_document);
    REQUIRE(migrated_action);
    CHECK(migrated_document != document);
    CHECK(migrated_document->GetContext() != context);
    CHECK(driver->document("scaled-peer") == peer_document);
    CHECK(peer_document->GetContext() == context);
    CHECK(migrated_document->IsVisible());
    CHECK(migrated_action->IsPseudoClassSet("focus"));
    REQUIRE(migrated_action->DispatchEvent("click", Rml::Dictionary{}));
    CHECK(activations == 2);

    REQUIRE(ui.apply_layout_policy("scaled", policy, 1,
                                   noveltea::core::MountedLayoutOwner::Gameplay, ignore_ui, 0));
    CHECK(driver->document("scaled") == migrated_document);
    CHECK(driver->element("scaled", "action") == migrated_action);
    CHECK(RuntimeUiFacadeAccess::remove_event_listener(ui, listener));
}

TEST_CASE("RuntimeUI reconfigures user scales without replacing documents focus or listeners")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, "gameplay", kDocument,
                                                             "preview://gameplay.rml", true));

    int activations = 0;
    const auto listener = RuntimeUiFacadeAccess::add_event_listener(
        ui, "gameplay", "action", "click", [&activations]() { ++activations; });
    REQUIRE(listener != 0);
    auto* playback_driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(playback_driver);
    auto* document = playback_driver->document("gameplay");
    auto* action = playback_driver->element("gameplay", "action");
    REQUIRE(document);
    REQUIRE(action);
    auto* context = action->GetContext();
    REQUIRE(context);
    const auto dimensions_before = context->GetDimensions();
    action->Focus();
    REQUIRE(action->DispatchEvent("click", Rml::Dictionary{}));
    CHECK(activations == 1);

    const auto settings = noveltea::core::RuntimeUserSettings::create(1.25, 1.4);
    REQUIRE(settings);
    REQUIRE(ui.reconfigure_user_settings(settings.value()));

    CHECK(playback_driver->document("gameplay") == document);
    CHECK(playback_driver->element("gameplay", "action") == action);
    CHECK(action->IsPseudoClassSet("focus"));
    CHECK(action->GetContext() == context);
    CHECK(context->GetDimensions() != dimensions_before);
    CHECK(context->GetTextScaleFactor() == Catch::Approx(1.4f));
    REQUIRE(action->DispatchEvent("click", Rml::Dictionary{}));
    CHECK(activations == 2);
    CHECK(RuntimeUiFacadeAccess::remove_event_listener(ui, listener));
}

TEST_CASE("RuntimeUI applies distinct metrics to simultaneous inherited and ignored scale domains")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    const auto presentation = noveltea::make_presentation_metrics(
        noveltea::make_host_surface_metrics(1920, 1080, 3840, 2160),
        {.reference = {.size = {1920, 1080}}});
    REQUIRE(presentation);
    ui.resize(presentation.value());

    const noveltea::core::MountedLayoutPolicy policy{
        .plane = noveltea::core::PresentationPlane::GameUi,
        .clock = noveltea::core::LayoutClockDomain::Gameplay,
        .input = noveltea::core::LayoutInputMode::Normal,
        .gameplay_pause = noveltea::core::GameplayPausePolicy::Continue,
        .visibility = noveltea::core::LayoutVisibility::Visible,
        .escape_dismissal = noveltea::core::EscapeDismissalPolicy::Ignore,
        .entrance_operation = std::nullopt,
        .exit_operation = std::nullopt,
    };
    const noveltea::core::LayoutScalePolicy ignore_both{
        noveltea::core::LayoutScaleInheritance::Ignore,
        noveltea::core::LayoutScaleInheritance::Ignore,
    };
    REQUIRE(ui.load_document_from_memory_for_layout(
        "inherits-scales", kDocument, "preview://inherits-scales.rml", true, policy, 7,
        noveltea::core::MountedLayoutOwner::Gameplay, {}, 0));
    REQUIRE(ui.load_document_from_memory_for_layout(
        "ignores-scales", kDocument, "preview://ignores-scales.rml", true, policy, 7,
        noveltea::core::MountedLayoutOwner::Gameplay, ignore_both, 0));

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* inherited_document = driver->document("inherits-scales");
    auto* ignored_document = driver->document("ignores-scales");
    REQUIRE(inherited_document);
    REQUIRE(ignored_document);
    auto* inherited_context = inherited_document->GetContext();
    auto* ignored_context = ignored_document->GetContext();
    REQUIRE(inherited_context);
    REQUIRE(ignored_context);
    REQUIRE(inherited_context != ignored_context);

    const auto settings = noveltea::core::RuntimeUserSettings::create(1.25, 1.4);
    REQUIRE(settings);
    REQUIRE(ui.reconfigure_user_settings(settings.value()));
    ui.begin_frame({});

    CHECK(driver->document("inherits-scales") == inherited_document);
    CHECK(driver->document("ignores-scales") == ignored_document);
    CHECK(inherited_document->GetContext() == inherited_context);
    CHECK(ignored_document->GetContext() == ignored_context);

    CHECK(inherited_context->GetDimensions() == Rml::Vector2i(1536, 864));
    CHECK(inherited_context->GetMediaQueryDimensions() == Rml::Vector2i(3840, 2160));
    CHECK(inherited_context->GetDensityIndependentPixelRatio() == Catch::Approx(2.5f));
    CHECK(inherited_context->GetTextScaleFactor() == Catch::Approx(1.4f));
    CHECK(inherited_context->GetFontRasterScale() == Catch::Approx(2.5f));

    CHECK(ignored_context->GetDimensions() == Rml::Vector2i(1920, 1080));
    CHECK(ignored_context->GetMediaQueryDimensions() == Rml::Vector2i(3840, 2160));
    CHECK(ignored_context->GetDensityIndependentPixelRatio() == Catch::Approx(2.0f));
    CHECK(ignored_context->GetTextScaleFactor() == Catch::Approx(1.0f));
    CHECK(ignored_context->GetFontRasterScale() == Catch::Approx(2.0f));

    REQUIRE(driver->element("inherits-scales", "action"));
    REQUIRE(driver->element("ignores-scales", "action"));
}

TEST_CASE("RuntimeUI renders interleaved Layout scale domains through isolated context metrics")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    const auto presentation = noveltea::make_presentation_metrics(
        noveltea::make_host_surface_metrics(1920, 1080, 3840, 2160),
        {.reference = {.size = {1920, 1080}}});
    REQUIRE(presentation);
    ui.resize(presentation.value());
    const auto settings = noveltea::core::RuntimeUserSettings::create(1.25, 1.0);
    REQUIRE(settings);
    REQUIRE(ui.reconfigure_user_settings(settings.value()));

    const noveltea::core::MountedLayoutPolicy policy{
        .plane = noveltea::core::PresentationPlane::WorldOverlay,
        .clock = noveltea::core::LayoutClockDomain::Gameplay,
        .input = noveltea::core::LayoutInputMode::Normal,
        .gameplay_pause = noveltea::core::GameplayPausePolicy::Continue,
        .visibility = noveltea::core::LayoutVisibility::Visible,
        .escape_dismissal = noveltea::core::EscapeDismissalPolicy::Ignore,
        .entrance_operation = std::nullopt,
        .exit_operation = std::nullopt,
    };
    const noveltea::core::LayoutScalePolicy inherited{};
    const noveltea::core::LayoutScalePolicy ignored_ui{
        noveltea::core::LayoutScaleInheritance::Ignore,
        noveltea::core::LayoutScaleInheritance::Inherit,
    };
    constexpr std::uint32_t composition_group = 9;
    REQUIRE(ui.load_document_from_memory_for_layout(
        "world-inherited-first", kDocument, "preview://world-inherited-first.rml", true, policy,
        composition_group, noveltea::core::MountedLayoutOwner::Gameplay, inherited, 0));
    REQUIRE(ui.load_document_from_memory_for_layout(
        "world-ignored-middle", kDocument, "preview://world-ignored-middle.rml", true, policy,
        composition_group, noveltea::core::MountedLayoutOwner::Gameplay, ignored_ui, 1));
    REQUIRE(ui.load_document_from_memory_for_layout(
        "world-inherited-last", kDocument, "preview://world-inherited-last.rml", true, policy,
        composition_group, noveltea::core::MountedLayoutOwner::Gameplay, inherited, 2));

    struct RenderedContext {
        noveltea::ui::rmlui::LifecycleContextKey key;
        noveltea::ResolvedContextMetrics metrics;
    };
    std::vector<RenderedContext> rendered;
    RuntimeUiFacadeAccess::set_context_render_observer(
        ui, [&](const auto& key, const auto& metrics) {
            if (key.plane == noveltea::core::PresentationPlane::WorldOverlay &&
                key.composition_group == composition_group) {
                rendered.push_back({key, metrics});
            }
        });

    ui.begin_frame({});
    ui.end_frame();
    REQUIRE(rendered.size() == 3);
    CHECK(rendered[0].key.compatibility_group == 0);
    CHECK(rendered[1].key.compatibility_group == 1);
    CHECK(rendered[2].key.compatibility_group == 2);
    CHECK(rendered[0].key.scale_domain ==
          noveltea::ui::rmlui::LayoutScaleDomain::UiInheritTextInherit);
    CHECK(rendered[1].key.scale_domain ==
          noveltea::ui::rmlui::LayoutScaleDomain::UiIgnoreTextInherit);
    CHECK(rendered[2].key.scale_domain ==
          noveltea::ui::rmlui::LayoutScaleDomain::UiInheritTextInherit);
    CHECK(rendered[0].metrics.layout_size == noveltea::IntegerSize{1536, 864});
    CHECK(rendered[1].metrics.layout_size == noveltea::IntegerSize{1920, 1080});
    CHECK(rendered[2].metrics.layout_size == noveltea::IntegerSize{1536, 864});

    const noveltea::PresentationTransform transform(presentation.value());
    const noveltea::Vec2 reference_anchor_with_offset{1008.0f, 516.0f};
    std::vector<noveltea::Vec2> raster_points;
    for (const auto& context : rendered) {
        const auto logical =
            transform.reference_to_context_logical(reference_anchor_with_offset, context.metrics);
        raster_points.push_back(
            transform.context_logical_to_native_ui_raster(logical, context.metrics));
    }
    REQUIRE(raster_points.size() == 3);
    CHECK(raster_points[0].x == Catch::Approx(2016.0f));
    CHECK(raster_points[0].y == Catch::Approx(1032.0f));
    CHECK(raster_points[1].x == Catch::Approx(raster_points[0].x));
    CHECK(raster_points[1].y == Catch::Approx(raster_points[0].y));
    CHECK(raster_points[2].x == Catch::Approx(raster_points[0].x));
    CHECK(raster_points[2].y == Catch::Approx(raster_points[0].y));
    RuntimeUiFacadeAccess::set_context_render_observer(ui, {});
}

TEST_CASE("RuntimeUI reevaluates output media dimensions and rejects invalid environment updates")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    const auto small = noveltea::make_presentation_metrics(
        noveltea::make_host_surface_metrics(1280, 720, 1280, 720),
        {.reference = {.size = {1920, 1080}}});
    const auto large = noveltea::make_presentation_metrics(
        noveltea::make_host_surface_metrics(1920, 1080, 1920, 1080),
        {.reference = {.size = {1920, 1080}}});
    REQUIRE(small);
    REQUIRE(large);
    ui.resize(small.value());
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, "media-query", kMediaQueryDocument,
                                                             "preview://media-query.rml", true));
    ui.begin_frame({});

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* document = driver->document("media-query");
    auto* probe = driver->element("media-query", "probe");
    REQUIRE(document);
    REQUIRE(probe);
    auto* context = document->GetContext();
    REQUIRE(context);
    CHECK(context->GetDimensions() == Rml::Vector2i(1920, 1080));
    CHECK(context->GetMediaQueryDimensions() == Rml::Vector2i(1280, 720));
    CHECK(probe->GetBox().GetSize().x == Catch::Approx(100.0f));

    ui.resize(large.value());
    ui.begin_frame({});
    CHECK(driver->document("media-query") == document);
    CHECK(document->GetContext() == context);
    CHECK(context->GetDimensions() == Rml::Vector2i(1920, 1080));
    CHECK(context->GetMediaQueryDimensions() == Rml::Vector2i(1920, 1080));
    CHECK(probe->GetBox().GetSize().x == Catch::Approx(200.0f));

    auto invalid = large.value();
    invalid.ui_raster.size.width = 0;
    ui.resize(invalid);
    ui.begin_frame({});
    CHECK(context->GetDimensions() == Rml::Vector2i(1920, 1080));
    CHECK(context->GetMediaQueryDimensions() == Rml::Vector2i(1920, 1080));
    CHECK(context->GetDensityIndependentPixelRatio() == Catch::Approx(1.0f));
    CHECK(probe->GetBox().GetSize().x == Catch::Approx(200.0f));
}

TEST_CASE("RuntimeUI applies universal RmlUi baselines below path and memory document styles")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();

    RuntimeUiFacadeAccess::set_preview_virtual_file(ui, "project:/baseline/path.rml",
                                                    kBaselineDocument);
    REQUIRE(RuntimeUiFacadeAccess::load_document(ui, "baseline-path", "project:/baseline/path.rml",
                                                 true));
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "baseline-memory", kBaselineOverrideDocument, "preview://baseline-memory.rml", true));
    ui.begin_frame({});

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);

    auto* main = driver->element("baseline-path", "baseline-main");
    auto* section = driver->element("baseline-path", "baseline-section");
    auto* paragraph = driver->element("baseline-path", "baseline-paragraph");
    auto* body = driver->element("baseline-path", "baseline-body");
    auto* button = driver->element("baseline-path", "baseline-button");
    auto* disabled = driver->element("baseline-path", "baseline-disabled");
    auto* disabled_child = driver->element("baseline-path", "baseline-disabled-child");
    REQUIRE(main);
    REQUIRE(section);
    REQUIRE(paragraph);
    REQUIRE(body);
    REQUIRE(button);
    REQUIRE(disabled);
    REQUIRE(disabled_child);
    CHECK(main->GetComputedValues().display() == Rml::Style::Display::Block);
    CHECK(section->GetComputedValues().display() == Rml::Style::Display::Block);
    CHECK(paragraph->GetComputedValues().display() == Rml::Style::Display::Block);
    CHECK(body->GetComputedValues().color() == Rml::Colourb(248, 250, 252, 255));
    CHECK(body->GetComputedValues().pointer_events() == Rml::Style::PointerEvents::None);
    CHECK(paragraph->GetComputedValues().pointer_events() == Rml::Style::PointerEvents::Auto);
    CHECK(button->GetComputedValues().pointer_events() == Rml::Style::PointerEvents::Auto);
    CHECK(disabled->GetComputedValues().pointer_events() == Rml::Style::PointerEvents::None);
    CHECK(disabled_child->GetComputedValues().pointer_events() == Rml::Style::PointerEvents::None);
    CHECK(button->GetComputedValues().background_color() == Rml::Colourb(51, 65, 85, 255));

    auto* override_paragraph = driver->element("baseline-memory", "override-paragraph");
    auto* override_body = driver->element("baseline-memory", "override-body");
    auto* override_button = driver->element("baseline-memory", "override-button");
    REQUIRE(override_paragraph);
    REQUIRE(override_body);
    REQUIRE(override_button);
    CHECK(override_paragraph->GetComputedValues().display() == Rml::Style::Display::InlineBlock);
    CHECK(override_body->GetComputedValues().color() == Rml::Colourb(1, 2, 3, 255));
    CHECK(override_button->GetComputedValues().background_color() == Rml::Colourb(4, 5, 6, 255));

    RuntimeUiFacadeAccess::clear_preview_virtual_files(ui);
}

TEST_CASE("RuntimeUI baseline keeps full-width button border boxes inside their container")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture;
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "full-width-button", kFullWidthButtonDocument, "preview://full-width-button.rml",
        true));
    ui.begin_frame({});

    auto* driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(driver);
    auto* container = driver->element("full-width-button", "button-container");
    auto* button = driver->element("full-width-button", "full-width-button");
    REQUIRE(container);
    REQUIRE(button);
    const float container_content_width = container->GetBox().GetSize(Rml::BoxArea::Content).x;
    const float button_border_width = button->GetBox().GetSize(Rml::BoxArea::Border).x;
    CHECK(button_border_width <= container_content_width);
}

TEST_CASE("RuntimeUI refuses document loads when required baseline assets are unavailable")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = false});
    REQUIRE(fixture.initialize());
    CHECK_FALSE(RuntimeUiFacadeAccess::load_document_from_memory(
        fixture.runtime_ui(), "missing-baseline", kBaselineDocument,
        "preview://missing-baseline.rml", true));
}

TEST_CASE("RuntimeUI document registry restores virtual path memory and built-in documents")
{
    noveltea::test::RuntimeUiLifecycleFixture fixture({.mount_system_assets = true});
    REQUIRE(fixture.initialize());
    auto& ui = fixture.runtime_ui();
    RuntimeUiFacadeAccess::set_preview_virtual_file(ui, "project:/registry/virtual.rml", kDocument);
    REQUIRE(
        RuntimeUiFacadeAccess::load_document(ui, "virtual", "project:/registry/virtual.rml", true));
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(ui, "custom", kDocument,
                                                             "preview://custom.rml", true));
    REQUIRE(RuntimeUiFacadeAccess::load_title_document(ui));

    REQUIRE(ui.hide_document("virtual"));
    int activations = 0;
    const auto listener = RuntimeUiFacadeAccess::add_event_listener(
        ui, "custom", "action", "click", [&activations]() { ++activations; });
    REQUIRE(listener != 0);
    auto* playback_driver = noveltea::ui::rmlui::RuntimeUiPlaybackDriver::from(ui);
    REQUIRE(playback_driver);
    auto* action = playback_driver->element("custom", "action");
    REQUIRE(action);
    action->Focus();

    CHECK_FALSE(
        RuntimeUiFacadeAccess::load_document(ui, "custom", "project:/registry/missing.rml", true));
    CHECK(playback_driver->element("custom", "action") == action);

    auto* original_action = action;
    REQUIRE(RuntimeUiFacadeAccess::load_document_from_memory(
        ui, "custom", kReplacementDocument, "preview://custom-replacement.rml", true));
    action = playback_driver->element("custom", "action");
    REQUIRE(action);
    CHECK(action != original_action);
    CHECK(action->IsPseudoClassSet("focus"));
    REQUIRE(action->DispatchEvent("click", Rml::Dictionary{}));
    CHECK(activations == 1);

    REQUIRE(ui.reload_documents_and_styles());
    CHECK(ui.has_document("virtual"));
    CHECK(ui.has_document("custom"));
    CHECK(ui.has_document("runtime_title"));

    auto* virtual_document = playback_driver->document("virtual");
    REQUIRE(virtual_document);
    CHECK_FALSE(virtual_document->IsVisible());

    action = playback_driver->element("custom", "action");
    REQUIRE(action);
    CHECK(action->IsPseudoClassSet("focus"));
    REQUIRE(action->DispatchEvent("click", Rml::Dictionary{}));
    CHECK(activations == 2);
    CHECK(RuntimeUiFacadeAccess::remove_event_listener(ui, listener));

    RuntimeUiFacadeAccess::clear_preview_virtual_files(ui);
}
