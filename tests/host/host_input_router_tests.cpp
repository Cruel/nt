#include "host/host_input_router.hpp"
#include "host/vn_playback_controller.hpp"
#include "noveltea/core/runtime_messages.hpp"
#include "noveltea/core/runtime_shell_contracts.hpp"

#include <catch2/catch_test_macros.hpp>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_mouse.h>

#include <array>
#include <type_traits>
#include <variant>
#include <vector>

namespace noveltea::host {

using presentation::GameplayInputDisposition;
using presentation::RuntimeLayoutDismissal;

static_assert(!std::is_copy_constructible_v<HostInputRouter>);
static_assert(!std::is_copy_assignable_v<HostInputRouter>);
static_assert(!std::is_move_constructible_v<HostInputRouter>);
static_assert(!std::is_move_assignable_v<HostInputRouter>);

namespace {

PresentationMetrics test_presentation()
{
    auto presentation =
        make_presentation_metrics(make_host_surface_metrics(1000, 1000, 1000, 1000), {});
    REQUIRE(presentation);
    return std::move(presentation).value();
}

NormalizedHostEvent gameplay_key()
{
    return {.kind = NormalizedHostEventKind::KeyDown,
            .proposed_runtime_input = core::RuntimeInputMessage{core::ContinueInput{}}};
}

HostInputConsumers passive_consumers(int* debug_calls = nullptr, int* runtime_ui_calls = nullptr)
{
    return {
        .debug =
            [debug_calls] {
                if (debug_calls)
                    ++*debug_calls;
                return DebugInputResult{};
            },
        .runtime_ui =
            [runtime_ui_calls] {
                if (runtime_ui_calls)
                    ++*runtime_ui_calls;
                return RuntimeUiInputResult{};
            },
    };
}

TEST_CASE("normalize_host_event preserves native debugger shortcut state")
{
    SDL_Event event{};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.key = SDLK_F10;
    event.key.mod = SDL_KMOD_LSHIFT;
    event.key.repeat = true;

    const auto normalized = normalize_host_event(event, {});
    CHECK(normalized.kind == NormalizedHostEventKind::KeyDown);
    CHECK(normalized.key == NormalizedHostKey::F10);
    CHECK(normalized.shift);
    CHECK(normalized.repeat);
}

TEST_CASE("gamepad East button uses the same typed shell Escape route")
{
    SDL_Event event{};
    event.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    event.gbutton.button = SDL_GAMEPAD_BUTTON_EAST;
    const auto normalized = normalize_host_event(event, {});
    CHECK(normalized.kind == NormalizedHostEventKind::KeyDown);
    CHECK(normalized.key == NormalizedHostKey::Escape);
    CHECK(normalized.controller_key == core::StageControllerKey::GamepadEast);

    HostInputRouter router;
    const auto presentation = test_presentation();
    const auto routed =
        router.route(normalized, {.presentation = &presentation}, passive_consumers());
    REQUIRE_FALSE(routed.tooling_actions.empty());
    CHECK(std::holds_alternative<RouteSystemEscapeAction>(routed.tooling_actions.front()));
    event.type = SDL_EVENT_GAMEPAD_BUTTON_UP;
    CHECK(normalize_host_event(event, {}).kind == NormalizedHostEventKind::KeyUp);
}

TEST_CASE("Stage Controller input vocabulary normalizes every supported SDL key")
{
    using Key = core::StageControllerKey;
    const std::array navigation{
        std::pair{SDLK_LEFT, "left"},
        std::pair{SDLK_RIGHT, "right"},
        std::pair{SDLK_UP, "up"},
        std::pair{SDLK_DOWN, "down"},
        std::pair{SDLK_SPACE, "space"},
        std::pair{SDLK_RETURN, "enter"},
        std::pair{SDLK_TAB, "tab"},
        std::pair{SDLK_BACKSPACE, "backspace"},
        std::pair{SDLK_ESCAPE, "escape"},
        std::pair{SDLK_LSHIFT, "shift"},
        std::pair{SDLK_RSHIFT, "shift"},
        std::pair{SDLK_LCTRL, "ctrl"},
        std::pair{SDLK_RCTRL, "ctrl"},
        std::pair{SDLK_LALT, "alt"},
        std::pair{SDLK_RALT, "alt"},
        std::pair{SDLK_HOME, "home"},
        std::pair{SDLK_END, "end"},
        std::pair{SDLK_PAGEUP, "page_up"},
        std::pair{SDLK_PAGEDOWN, "page_down"},
        std::pair{SDLK_KP_ENTER, "enter"},
    };
    const auto keyboard = [&](SDL_Keycode code, std::string_view name) {
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.key = code;
        const auto down = normalize_host_event(event, {});
        CHECK(down.kind == NormalizedHostEventKind::KeyDown);
        CHECK(core::stage_controller_key_name(down.controller_key) == name);
        CHECK(core::stage_controller_key_from_name(name) == down.controller_key);
        event.type = SDL_EVENT_KEY_UP;
        const auto up = normalize_host_event(event, {});
        CHECK(up.kind == NormalizedHostEventKind::KeyUp);
        CHECK(up.controller_key == down.controller_key);
    };
    for (const auto& [code, name] : navigation)
        keyboard(code, name);
    for (SDL_Keycode code = SDLK_A; code <= SDLK_Z; ++code)
        keyboard(code, std::string(1, static_cast<char>('a' + code - SDLK_A)));
    for (SDL_Keycode code = SDLK_0; code <= SDLK_9; ++code)
        keyboard(code, std::string(1, static_cast<char>('0' + code - SDLK_0)));
    for (SDL_Keycode code = SDLK_F1; code <= SDLK_F12; ++code)
        keyboard(code, "f" + std::to_string(code - SDLK_F1 + 1));

    const std::array gamepad{
        std::pair{SDL_GAMEPAD_BUTTON_SOUTH, "gamepad_south"},
        std::pair{SDL_GAMEPAD_BUTTON_EAST, "gamepad_east"},
        std::pair{SDL_GAMEPAD_BUTTON_WEST, "gamepad_west"},
        std::pair{SDL_GAMEPAD_BUTTON_NORTH, "gamepad_north"},
        std::pair{SDL_GAMEPAD_BUTTON_DPAD_UP, "gamepad_dpad_up"},
        std::pair{SDL_GAMEPAD_BUTTON_DPAD_DOWN, "gamepad_dpad_down"},
        std::pair{SDL_GAMEPAD_BUTTON_DPAD_LEFT, "gamepad_dpad_left"},
        std::pair{SDL_GAMEPAD_BUTTON_DPAD_RIGHT, "gamepad_dpad_right"},
        std::pair{SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, "gamepad_l1"},
        std::pair{SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, "gamepad_r1"},
        std::pair{SDL_GAMEPAD_BUTTON_LEFT_STICK, "gamepad_l3"},
        std::pair{SDL_GAMEPAD_BUTTON_RIGHT_STICK, "gamepad_r3"},
        std::pair{SDL_GAMEPAD_BUTTON_START, "gamepad_start"},
        std::pair{SDL_GAMEPAD_BUTTON_BACK, "gamepad_select"},
    };
    for (const auto& [button, name] : gamepad) {
        SDL_Event event{};
        event.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
        event.gbutton.button = static_cast<Uint8>(button);
        const auto down = normalize_host_event(event, {});
        CHECK(down.kind == NormalizedHostEventKind::KeyDown);
        CHECK(core::stage_controller_key_name(down.controller_key) == name);
        CHECK(core::stage_controller_key_from_name(name) == down.controller_key);
        event.type = SDL_EVENT_GAMEPAD_BUTTON_UP;
        const auto up = normalize_host_event(event, {});
        CHECK(up.kind == NormalizedHostEventKind::KeyUp);
        CHECK(up.controller_key == down.controller_key);
    }
    for (const auto& [axis, key] :
         std::array{std::pair{SDL_GAMEPAD_AXIS_LEFT_TRIGGER, Key::GamepadL2},
                    std::pair{SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, Key::GamepadR2}}) {
        SDL_Event event{};
        event.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
        event.gaxis.axis = static_cast<Uint8>(axis);
        event.gaxis.value = 16384;
        CHECK(normalize_host_event(event, {}).controller_key == key);
        CHECK(normalize_host_event(event, {}).kind == NormalizedHostEventKind::KeyDown);
        event.gaxis.value = 16383;
        CHECK(normalize_host_event(event, {}).kind == NormalizedHostEventKind::KeyUp);
    }
    CHECK(core::stage_controller_key_from_name("SDL_SCANCODE_A") == Key::Unknown);
    CHECK(core::stage_controller_key_from_name("F10") == Key::Unknown);
    for (std::size_t i = 1; i < static_cast<std::size_t>(Key::Count); ++i) {
        const auto key = static_cast<Key>(i);
        CHECK_FALSE(core::stage_controller_key_name(key).empty());
        CHECK(core::stage_controller_key_from_name(core::stage_controller_key_name(key)) == key);
    }
}

TEST_CASE("HostInputRouter orders debug RuntimeUI and typed runtime admission")
{
    HostInputRouter router;
    const auto presentation = test_presentation();
    std::vector<HostInputRouteStage> order;

    const auto result =
        router.route(gameplay_key(), {.presentation = &presentation, .devtools_enabled = true},
                     {.debug =
                          [&] {
                              order.push_back(HostInputRouteStage::Devtools);
                              return DebugInputResult{};
                          },
                      .runtime_ui =
                          [&] {
                              order.push_back(HostInputRouteStage::RuntimeUi);
                              return RuntimeUiInputResult{};
                          }});

    REQUIRE(order.size() == 2);
    CHECK(order[0] == HostInputRouteStage::Devtools);
    CHECK(order[1] == HostInputRouteStage::RuntimeUi);
    CHECK(result.route_diagnostics.gameplay_admitted);
    CHECK(result.route_diagnostics.block_reason == HostGameplayInputBlockReason::None);
    REQUIRE(result.runtime_inputs.size() == 1);
    CHECK(result.runtime_inputs.front().holds<core::ContinueInput>());
    CHECK(result.disposition == HostInputDisposition::Consumed);
}

TEST_CASE("HostInputRouter native debugger capture stops lower input")
{
    HostInputRouter router;
    const auto presentation = test_presentation();
    int runtime_ui_calls = 0;

    const auto result =
        router.route(gameplay_key(), {.presentation = &presentation, .devtools_enabled = true},
                     {.debug = [] { return DebugInputResult{.consumed = true}; },
                      .runtime_ui =
                          [&] {
                              ++runtime_ui_calls;
                              return RuntimeUiInputResult{};
                          }});

    CHECK(result.route_diagnostics.debug_processed);
    CHECK_FALSE(result.route_diagnostics.runtime_ui_processed);
    CHECK(runtime_ui_calls == 0);
    CHECK(result.route_diagnostics.block_reason == HostGameplayInputBlockReason::DebugOverlay);
    CHECK(result.runtime_inputs.empty());
    CHECK(result.disposition == HostInputDisposition::Consumed);
}

TEST_CASE("HostInputRouter handles native debugger shortcuts before debug and RuntimeUI input")
{
    HostInputRouter router;
    const auto presentation = test_presentation();
    int debug_calls = 0;
    int runtime_ui_calls = 0;

    const NormalizedHostEvent toggle{
        .kind = NormalizedHostEventKind::KeyDown,
        .key = NormalizedHostKey::F10,
    };
    const auto toggled =
        router.route(toggle, {.presentation = &presentation, .devtools_enabled = true},
                     passive_consumers(&debug_calls, &runtime_ui_calls));

    REQUIRE(toggled.tooling_actions.size() == 1);
    CHECK(
        std::holds_alternative<ToggleNativeDebugUiToolingAction>(toggled.tooling_actions.front()));
    CHECK(toggled.disposition == HostInputDisposition::Consumed);
    CHECK_FALSE(toggled.route_diagnostics.debug_processed);
    CHECK_FALSE(toggled.route_diagnostics.runtime_ui_processed);
    CHECK_FALSE(toggled.route_diagnostics.gameplay_admitted);
    CHECK(toggled.route_diagnostics.block_reason == HostGameplayInputBlockReason::DevtoolsShortcut);
    CHECK(debug_calls == 0);
    CHECK(runtime_ui_calls == 0);

    const NormalizedHostEvent reset{
        .kind = NormalizedHostEventKind::KeyDown,
        .key = NormalizedHostKey::F10,
        .shift = true,
    };
    const auto reset_result =
        router.route(reset, {.presentation = &presentation, .devtools_enabled = true},
                     passive_consumers(&debug_calls, &runtime_ui_calls));

    REQUIRE(reset_result.tooling_actions.size() == 1);
    CHECK(std::holds_alternative<ResetNativeDebugUiRectToolingAction>(
        reset_result.tooling_actions.front()));
    CHECK(reset_result.disposition == HostInputDisposition::Consumed);
    CHECK(debug_calls == 0);
    CHECK(runtime_ui_calls == 0);
}

TEST_CASE("HostInputRouter ignores repeated or unavailable native debugger shortcuts")
{
    HostInputRouter router;
    const auto presentation = test_presentation();
    int debug_calls = 0;
    int runtime_ui_calls = 0;

    const NormalizedHostEvent repeated{
        .kind = NormalizedHostEventKind::KeyDown,
        .key = NormalizedHostKey::F10,
        .repeat = true,
    };
    const auto repeated_result =
        router.route(repeated, {.presentation = &presentation, .devtools_enabled = true},
                     passive_consumers(&debug_calls, &runtime_ui_calls));
    CHECK(repeated_result.tooling_actions.empty());
    CHECK(repeated_result.route_diagnostics.debug_processed);
    CHECK(repeated_result.route_diagnostics.runtime_ui_processed);

    const NormalizedHostEvent unavailable{
        .kind = NormalizedHostEventKind::KeyDown,
        .key = NormalizedHostKey::F10,
    };
    const auto unavailable_result =
        router.route(unavailable, {.presentation = &presentation, .devtools_enabled = false},
                     passive_consumers(&debug_calls, &runtime_ui_calls));
    CHECK(unavailable_result.tooling_actions.empty());
    CHECK_FALSE(unavailable_result.route_diagnostics.debug_processed);
    CHECK(unavailable_result.route_diagnostics.runtime_ui_processed);
}

TEST_CASE("HostInputRouter RuntimeUI consumption stops gameplay")
{
    HostInputRouter router;
    const auto presentation = test_presentation();

    const auto result =
        router.route(gameplay_key(), {.presentation = &presentation, .devtools_enabled = true},
                     {.debug = [] { return DebugInputResult{}; },
                      .runtime_ui =
                          [] {
                              return RuntimeUiInputResult{
                                  .consumed = true, .wants_pointer = false, .wants_keyboard = true};
                          }});

    CHECK(result.route_diagnostics.runtime_ui_processed);
    CHECK(result.runtime_ui_result.wants_keyboard);
    CHECK(result.route_diagnostics.block_reason == HostGameplayInputBlockReason::RuntimeUi);
    CHECK(result.runtime_inputs.empty());
}

TEST_CASE("HostInputRouter offers admitted primary presses to skippable presentation handling")
{
    HostInputRouter router;
    const auto presentation = test_presentation();
    const NormalizedHostEvent primary_press{.kind = NormalizedHostEventKind::MouseButtonDown,
                                            .mouse_button = SDL_BUTTON_LEFT,
                                            .host_position = {500.0f, 500.0f},
                                            .has_host_position = true};

    const auto admitted =
        router.route(primary_press, {.presentation = &presentation}, passive_consumers());
    CHECK(admitted.route_diagnostics.gameplay_admitted);
    REQUIRE(admitted.tooling_actions.size() == 1);
    CHECK(std::holds_alternative<FastForwardPresentationToolingAction>(
        admitted.tooling_actions.front()));

    const auto ui_consumed =
        router.route(primary_press, {.presentation = &presentation}, {.runtime_ui = [] {
                         return RuntimeUiInputResult{.consumed = true, .wants_pointer = true};
                     }});
    CHECK_FALSE(ui_consumed.route_diagnostics.gameplay_admitted);
    CHECK(ui_consumed.tooling_actions.empty());

    // A keyboard focus is not a pointer capture. Conversely a mouse hover
    // must not suppress a Controller key that RuntimeUI did not consume.
    const auto keyboard_focus =
        router.route(primary_press, {.presentation = &presentation},
                     {.runtime_ui = [] { return RuntimeUiInputResult{.wants_keyboard = true}; }});
    CHECK(keyboard_focus.route_diagnostics.controller_input_admitted);
    const auto pointer_hover =
        router.route(gameplay_key(), {.presentation = &presentation},
                     {.runtime_ui = [] { return RuntimeUiInputResult{.wants_pointer = true}; }});
    CHECK(pointer_hover.route_diagnostics.controller_input_admitted);
    const auto pointer_capture =
        router.route(primary_press, {.presentation = &presentation},
                     {.runtime_ui = [] { return RuntimeUiInputResult{.wants_pointer = true}; }});
    CHECK_FALSE(pointer_capture.route_diagnostics.controller_input_admitted);
    const auto keyboard_capture =
        router.route(gameplay_key(), {.presentation = &presentation},
                     {.runtime_ui = [] { return RuntimeUiInputResult{.wants_keyboard = true}; }});
    CHECK_FALSE(keyboard_capture.route_diagnostics.controller_input_admitted);

    // During active cinematic playback, fresh Space/Enter presses count as deliberate skip input;
    // key repeats and passive mouse motion do not.
    const NormalizedHostEvent space_down{.kind = NormalizedHostEventKind::KeyDown,
                                         .controller_key = core::StageControllerKey::Space,
                                         .repeat = false};
    const NormalizedHostEvent space_repeat{.kind = NormalizedHostEventKind::KeyDown,
                                           .controller_key = core::StageControllerKey::Space,
                                           .repeat = true};
    const NormalizedHostEvent motion{.kind = NormalizedHostEventKind::MouseMotion,
                                     .host_position = {500.0f, 500.0f},
                                     .has_host_position = true};

    const auto without_cinematic =
        router.route(space_down, {.presentation = &presentation, .cinematic_active = false},
                     passive_consumers());
    CHECK(without_cinematic.tooling_actions.empty());

    const auto with_cinematic = router.route(
        space_down, {.presentation = &presentation, .cinematic_active = true}, passive_consumers());
    REQUIRE(with_cinematic.tooling_actions.size() == 1);
    CHECK(std::holds_alternative<FastForwardPresentationToolingAction>(
        with_cinematic.tooling_actions.front()));

    const auto repeat_press =
        router.route(space_repeat, {.presentation = &presentation, .cinematic_active = true},
                     passive_consumers());
    CHECK(repeat_press.tooling_actions.empty());

    const auto passive_motion = router.route(
        motion, {.presentation = &presentation, .cinematic_active = true}, passive_consumers());
    CHECK(passive_motion.tooling_actions.empty());
}

TEST_CASE("HostInputRouter emits captured RuntimeUI inputs after routing")
{
    HostInputRouter router;
    const auto presentation = test_presentation();
    const auto exit = core::RoomExitId::create("north-exit");
    REQUIRE(exit);

    const auto result = router.route(
        gameplay_key(), {.presentation = &presentation}, {.runtime_ui = [exit] {
            RuntimeUiInputResult result;
            result.consumed = true;
            result.runtime_inputs.emplace_back(core::ContinueInput{});
            result.runtime_inputs.emplace_back(core::NavigateRoomInput{*exit.value_if()});
            result.shell_commands.emplace_back(core::OpenPauseShellCommand{});
            return result;
        }});

    REQUIRE(result.runtime_inputs.size() == 2);
    CHECK(result.runtime_inputs.front().holds<core::ContinueInput>());
    const auto* navigation = result.runtime_inputs.back().get_if<core::NavigateRoomInput>();
    REQUIRE(navigation);
    CHECK(navigation->exit == *exit.value_if());
    REQUIRE(result.tooling_actions.size() == 1);
    REQUIRE(
        std::holds_alternative<RuntimeShellCommandToolingAction>(result.tooling_actions.front()));
    CHECK(std::get<RuntimeShellCommandToolingAction>(result.tooling_actions.front())
              .command.value()
              .holds<core::OpenPauseShellCommand>());
}

TEST_CASE("HostInputRouter suppresses captured RuntimeUI gameplay input while paused")
{
    HostInputRouter router;
    const auto presentation = test_presentation();

    const auto result = router.route(
        gameplay_key(),
        {.presentation = &presentation,
         .effective_pause =
             {.paused = true,
              .active_sources = {{.kind = core::GameplayPauseSourceKind::ExplicitSession}}}},
        {.runtime_ui = [] {
            RuntimeUiInputResult result;
            result.consumed = true;
            result.runtime_inputs.emplace_back(core::ContinueInput{});
            return result;
        }});

    CHECK(result.runtime_inputs.empty());
    REQUIRE(result.diagnostics.size() == 1);
    CHECK(result.diagnostics.front().code == "host.input.runtime_ui_input_paused");
}

TEST_CASE("HostInputRouter gates stationary synthetic mouse motion like physical motion",
          "[spatial]")
{
    HostInputRouter router;
    const auto presentation = test_presentation();
    const NormalizedHostEvent motion{.kind = NormalizedHostEventKind::MouseMotion,
                                     .host_position = {320, 180},
                                     .has_host_position = true,
                                     .proposed_runtime_input = std::nullopt};
    HostInputRoutingContext context{};
    context.presentation = &presentation;
    context.effective_pause.paused = true;
    const auto consumers = HostInputConsumers{.runtime_ui = [] {
        RuntimeUiInputResult result;
        result.runtime_inputs.emplace_back(core::ContinueInput{});
        return result;
    }};
    auto paused = router.route(motion, context, consumers);
    CHECK(paused.runtime_inputs.empty());
    REQUIRE_FALSE(paused.diagnostics.empty());
    CHECK(paused.diagnostics.front().code == "host.input.runtime_ui_input_paused");
    context.effective_pause.paused = false;
    context.layout_admission.gameplay = GameplayInputDisposition::BlockedByLayout;
    auto blocked = router.route(motion, context, consumers);
    CHECK(blocked.runtime_inputs.empty());
    REQUIRE_FALSE(blocked.diagnostics.empty());
    CHECK(blocked.diagnostics.front().code == "host.input.runtime_ui_input_blocked_by_layout");
    context.layout_admission.gameplay = GameplayInputDisposition::Eligible;
    auto admitted = router.route(motion, context, consumers);
    REQUIRE(admitted.runtime_inputs.size() == 1);
    CHECK(admitted.runtime_inputs.front().holds<core::ContinueInput>());
}

TEST_CASE("HostInputRouter admits only history restoration through the active history shell")
{
    HostInputRouter router;
    const auto presentation = test_presentation();
    HostInputRoutingContext context{};
    context.presentation = &presentation;
    context.effective_pause.paused = true;
    context.layout_admission.gameplay = GameplayInputDisposition::BlockedByLayout;
    context.actions.mode = HostActionMode::Shell;
    const auto consumers = HostInputConsumers{.runtime_ui = [] {
        RuntimeUiInputResult result;
        result.consumed = true;
        result.runtime_inputs.emplace_back(core::ContinueInput{});
        result.runtime_inputs.emplace_back(core::RollbackInput{});
        result.runtime_inputs.emplace_back(core::RollforwardInput{});
        result.runtime_inputs.emplace_back(core::TextLogJumpInput{9007199254740993ULL});
        return result;
    }};
    context.shell_screen = core::RuntimeShellScreen::TextLog;
    auto result = router.route(gameplay_key(), context, consumers);
    REQUIRE(result.runtime_inputs.size() == 3);
    CHECK(result.runtime_inputs[0].holds<core::RollbackInput>());
    CHECK(result.runtime_inputs[1].holds<core::RollforwardInput>());
    CHECK(result.runtime_inputs[2].get<core::TextLogJumpInput>().occurrence_id ==
          9007199254740993ULL);
    REQUIRE(result.diagnostics.size() == 1);
    CHECK(result.diagnostics.front().code == "host.input.runtime_ui_input_paused");
    context.shell_screen = core::RuntimeShellScreen::Pause;
    result = router.route(gameplay_key(), context, consumers);
    REQUIRE(result.runtime_inputs.size() == 2);
    context.shell_screen = core::RuntimeShellScreen::Settings;
    CHECK(router.route(gameplay_key(), context, consumers).runtime_inputs.empty());
    context.shell_screen = core::RuntimeShellScreen::TextLog;
    context.actions.mode = HostActionMode::ModalActivity;
    CHECK(router.route(gameplay_key(), context, consumers).runtime_inputs.empty());
}

TEST_CASE("HostInputRouter distinguishes modal and BlockGameplay admission")
{
    const auto presentation = test_presentation();
    const auto instance = core::MountedLayoutInstanceId::from_number(7);

    for (const auto mode :
         std::array{core::LayoutInputMode::Modal, core::LayoutInputMode::BlockGameplay}) {
        HostInputRouter router;
        const auto result = router.route(
            gameplay_key(),
            {.presentation = &presentation,
             .layout_admission = {.gameplay = GameplayInputDisposition::BlockedByLayout,
                                  .governing_instance = instance,
                                  .governing_mode = mode}},
            passive_consumers());

        CHECK_FALSE(result.route_diagnostics.gameplay_admitted);
        CHECK(result.route_diagnostics.block_reason == HostGameplayInputBlockReason::MountedLayout);
        CHECK(result.route_diagnostics.governing_layout == instance);
        CHECK(result.route_diagnostics.governing_layout_mode == mode);
        CHECK(result.runtime_inputs.empty());
    }
}

TEST_CASE("HostInputRouter preserves active UI while effective pause blocks gameplay")
{
    HostInputRouter router;
    const auto presentation = test_presentation();
    int runtime_ui_calls = 0;

    const auto result = router.route(
        gameplay_key(),
        {.presentation = &presentation,
         .effective_pause =
             {.paused = true,
              .active_sources = {{.kind = core::GameplayPauseSourceKind::ExplicitSession}}}},
        passive_consumers(nullptr, &runtime_ui_calls));

    CHECK(runtime_ui_calls == 1);
    CHECK(result.route_diagnostics.runtime_ui_processed);
    CHECK(result.route_diagnostics.block_reason == HostGameplayInputBlockReason::EffectivePause);
    CHECK(result.runtime_inputs.empty());
}

TEST_CASE("HostInputRouter suppresses hidden preview interaction")
{
    HostInputRouter router;
    const auto presentation = test_presentation();
    int debug_calls = 0;
    int runtime_ui_calls = 0;

    const auto result =
        router.route({.kind = NormalizedHostEventKind::MouseButtonDown,
                      .mouse_button = 1,
                      .host_position = {500.0f, 500.0f},
                      .has_host_position = true,
                      .proposed_runtime_input = core::RuntimeInputMessage{core::ContinueInput{}}},
                     {.presentation = &presentation,
                      .mode = HostInputMode::Preview,
                      .preview_visible = false,
                      .devtools_enabled = true},
                     passive_consumers(&debug_calls, &runtime_ui_calls));

    CHECK(debug_calls == 0);
    CHECK(runtime_ui_calls == 0);
    CHECK(result.route_diagnostics.block_reason == HostGameplayInputBlockReason::HiddenPreview);
    CHECK(result.runtime_inputs.empty());
    CHECK(result.tooling_actions.empty());
    REQUIRE(result.pointer_update);
    CHECK_FALSE(result.pointer_update->valid);
}

TEST_CASE("embedded preview focus changes do not suspend or resume the runtime")
{
    HostInputRouter router;
    const auto presentation = test_presentation();

    const auto lost = router.route(
        {.kind = NormalizedHostEventKind::FocusLost},
        {.presentation = &presentation, .mode = HostInputMode::Preview, .preview_visible = true},
        passive_consumers());
    CHECK(lost.lifecycle_actions.empty());

    const auto gained = router.route(
        {.kind = NormalizedHostEventKind::FocusGained},
        {.presentation = &presentation, .mode = HostInputMode::Preview, .preview_visible = true},
        passive_consumers());
    CHECK(gained.lifecycle_actions.empty());
}

TEST_CASE("standalone runtime focus changes do not suspend or resume the host")
{
    HostInputRouter router;
    const auto presentation = test_presentation();

    const auto lost = router.route({.kind = NormalizedHostEventKind::FocusLost},
                                   {.presentation = &presentation, .mode = HostInputMode::Runtime},
                                   passive_consumers());
    CHECK(lost.lifecycle_actions.empty());

    const auto gained = router.route(
        {.kind = NormalizedHostEventKind::FocusGained},
        {.presentation = &presentation, .mode = HostInputMode::Runtime}, passive_consumers());
    CHECK(gained.lifecycle_actions.empty());
}

TEST_CASE("HostInputRouter projects mouse coordinates and rejects presentation bars")
{
    HostInputRouter router;
    const auto presentation = test_presentation();

    const auto inside = router.route({.kind = NormalizedHostEventKind::MouseButtonDown,
                                      .mouse_button = 1,
                                      .host_position = {500.0f, 500.0f},
                                      .has_host_position = true},
                                     {.presentation = &presentation}, passive_consumers());

    REQUIRE(inside.pointer_update);
    CHECK(inside.pointer_update->valid);
    const PresentationTransform transform{presentation};
    const auto normalized = transform.host_logical_to_normalized_game_viewport({500.0f, 500.0f});
    REQUIRE(normalized);
    const Vec2 expected = transform.normalized_game_viewport_to_reference(*normalized);
    CHECK(inside.pointer_update->reference_position.x == expected.x);
    CHECK(inside.pointer_update->reference_position.y == expected.y);
    REQUIRE(inside.tooling_actions.size() == 1);
    CHECK(std::holds_alternative<FastForwardPresentationToolingAction>(
        inside.tooling_actions.front()));

    const auto outside = router.route({.kind = NormalizedHostEventKind::MouseMotion,
                                       .host_position = {500.0f, 10.0f},
                                       .has_host_position = true},
                                      {.presentation = &presentation}, passive_consumers());

    REQUIRE(outside.pointer_update);
    CHECK_FALSE(outside.pointer_update->valid);
    CHECK(outside.route_diagnostics.block_reason ==
          HostGameplayInputBlockReason::OutsidePresentation);
}

TEST_CASE("HostInputRouter tracks touch release and cancellation")
{
    HostInputRouter router;
    const auto presentation = test_presentation();

    const auto down = router.route({.kind = NormalizedHostEventKind::TouchDown,
                                    .touch_id = 42,
                                    .host_position = {500.0f, 500.0f},
                                    .has_host_position = true},
                                   {.presentation = &presentation}, passive_consumers());
    REQUIRE(down.pointer_update);
    CHECK(down.pointer_update->valid);

    const auto up = router.route({.kind = NormalizedHostEventKind::TouchUp,
                                  .touch_id = 42,
                                  .host_position = {500.0f, 500.0f},
                                  .has_host_position = true},
                                 {.presentation = &presentation}, passive_consumers());
    REQUIRE(up.pointer_update);
    CHECK_FALSE(up.pointer_update->valid);

    const auto canceled = router.route({.kind = NormalizedHostEventKind::TouchCanceled,
                                        .touch_id = 99,
                                        .host_position = {500.0f, 500.0f},
                                        .has_host_position = true},
                                       {.presentation = &presentation}, passive_consumers());
    REQUIRE(canceled.pointer_update);
    CHECK_FALSE(canceled.pointer_update->valid);
}

TEST_CASE("HostInputRouter invalidates pointer for resize and focus loss")
{
    HostInputRouter router;
    const auto presentation = test_presentation();
    (void)router.route({.kind = NormalizedHostEventKind::MouseMotion,
                        .host_position = {500.0f, 500.0f},
                        .has_host_position = true},
                       {.presentation = &presentation}, passive_consumers());

    const auto resized = router.route({.kind = NormalizedHostEventKind::WindowResized},
                                      {.presentation = &presentation}, passive_consumers());
    REQUIRE(resized.pointer_update);
    CHECK_FALSE(resized.pointer_update->valid);
    REQUIRE(resized.lifecycle_actions.size() == 1);
    CHECK(std::holds_alternative<RefreshHostSurfaceAction>(resized.lifecycle_actions.front()));

    int debug_calls = 0;
    int runtime_ui_calls = 0;
    const auto focus_lost = router.route({.kind = NormalizedHostEventKind::FocusLost},
                                         {.presentation = &presentation, .devtools_enabled = true},
                                         {.debug =
                                              [&] {
                                                  ++debug_calls;
                                                  return DebugInputResult{};
                                              },
                                          .runtime_ui =
                                              [&] {
                                                  ++runtime_ui_calls;
                                                  return RuntimeUiInputResult{};
                                              }});
    REQUIRE(focus_lost.pointer_update);
    CHECK_FALSE(focus_lost.pointer_update->valid);
    CHECK(focus_lost.lifecycle_actions.empty());
    CHECK(debug_calls == 1);
    CHECK(runtime_ui_calls == 1);

    const auto focus_gained = router.route({.kind = NormalizedHostEventKind::FocusGained},
                                           {.presentation = &presentation}, passive_consumers());
    CHECK(focus_gained.lifecycle_actions.empty());
}

TEST_CASE("HostInputRouter emits deterministic Escape fallback actions")
{
    HostInputRouter router;
    const auto presentation = test_presentation();
    const RuntimeLayoutDismissal dismissal{
        .instance = core::MountedLayoutInstanceId::from_number(12),
        .owner = core::MountedLayoutOwner::Gameplay,
    };

    const auto result = router.route(
        {.kind = NormalizedHostEventKind::KeyDown, .key = NormalizedHostKey::Escape},
        {.presentation = &presentation, .escape_dismissal = dismissal}, passive_consumers());

    REQUIRE(result.tooling_actions.size() == 3);
    CHECK(std::holds_alternative<RouteSystemEscapeAction>(result.tooling_actions[0]));
    CHECK(std::holds_alternative<DismissLayoutEscapeAction>(result.tooling_actions[1]));
    CHECK(std::holds_alternative<RequestQuitFallbackAction>(result.tooling_actions[2]));
    CHECK(std::get<RequestQuitFallbackAction>(result.tooling_actions[2]).admitted);
    CHECK(result.runtime_inputs.empty());
    CHECK(result.disposition == HostInputDisposition::Consumed);
}

TEST_CASE("SDL normalization preserves touch clock and synthetic mouse identity",
          "[devtools-touch]")
{
    SDL_Event event{};
    event.type = SDL_EVENT_FINGER_DOWN;
    event.tfinger.timestamp = 1234000000;
    event.tfinger.fingerID = 42;
    event.tfinger.x = 0.25f;
    event.tfinger.y = 0.5f;
    const auto normalized =
        normalize_host_event(event, make_host_surface_metrics(1000, 1000, 1000, 1000));
    CHECK(normalized.timestamp_ms == 1234);
    CHECK(normalized.touch_id == 42);
    CHECK(normalized.host_position.x == 250);
    event = {};
    event.type = SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.which = SDL_TOUCH_MOUSEID;
    CHECK(normalize_host_event(event, {}).touch_generated_mouse);
}

TEST_CASE("Android devtools two-finger holds toggle on release and reset while stationary",
          "[devtools-touch]")
{
    HostInputRouter router;
    const auto presentation = test_presentation();
    const HostInputRoutingContext context{
        .presentation = &presentation, .devtools_enabled = true, .devtools_touch_gestures = true};
    int debug_calls = 0;
    int ui_calls = 0;
    const auto send = [&](NormalizedHostEventKind kind, std::uint64_t id, std::uint64_t time,
                          Vec2 position = {100, 100}) {
        return router.route({.kind = kind,
                             .touch_id = id,
                             .host_position = position,
                             .has_host_position = true,
                             .timestamp_ms = time},
                            context, passive_consumers(&debug_calls, &ui_calls));
    };
    (void)send(NormalizedHostEventKind::TouchDown, 1, 100);
    const auto captured = send(NormalizedHostEventKind::TouchDown, 2, 200);
    REQUIRE(captured.canceled_touch);
    CHECK(captured.canceled_touch->touch_id == 1);
    CHECK(captured.route_diagnostics.block_reason ==
          HostGameplayInputBlockReason::DevtoolsShortcut);
    CHECK(debug_calls == 1);
    CHECK(ui_calls == 1);
    CHECK_FALSE(router.advance_devtools_touch_hold(1199));

    SECTION("one second arms toggle but does not toggle before release")
    {
        CHECK_FALSE(router.advance_devtools_touch_hold(1200));
        const auto release = send(NormalizedHostEventKind::TouchUp, 1, 1200);
        REQUIRE(release.tooling_actions.size() == 1);
        CHECK(std::holds_alternative<ToggleNativeDebugUiToolingAction>(release.tooling_actions[0]));
        CHECK(send(NormalizedHostEventKind::TouchUp, 2, 1250).tooling_actions.empty());
    }
    SECTION("three seconds resets without any motion events and fires once")
    {
        CHECK_FALSE(router.advance_devtools_touch_hold(3199));
        CHECK(router.advance_devtools_touch_hold(3200));
        CHECK_FALSE(router.advance_devtools_touch_hold(5000));
        CHECK(send(NormalizedHostEventKind::TouchUp, 1, 5100).tooling_actions.empty());
        CHECK(send(NormalizedHostEventKind::TouchUp, 2, 5200).tooling_actions.empty());
    }
    SECTION("release at three seconds resets and shows instead of toggling")
    {
        const auto release = send(NormalizedHostEventKind::TouchUp, 1, 3200);
        REQUIRE(release.tooling_actions.size() == 1);
        CHECK(std::holds_alternative<ResetAndShowNativeDebugUiToolingAction>(
            release.tooling_actions[0]));
    }
    SECTION("both fingers must lift before rearming")
    {
        (void)send(NormalizedHostEventKind::TouchUp, 1, 1500);
        CHECK_FALSE(send(NormalizedHostEventKind::TouchDown, 3, 1550).canceled_touch);
        CHECK_FALSE(router.advance_devtools_touch_hold(5000));
        (void)send(NormalizedHostEventKind::TouchUp, 2, 5100);
        (void)send(NormalizedHostEventKind::TouchUp, 3, 5101);
        (void)send(NormalizedHostEventKind::TouchDown, 4, 5200);
        REQUIRE(send(NormalizedHostEventKind::TouchDown, 5, 5250).canceled_touch);
        const auto release = send(NormalizedHostEventKind::TouchUp, 4, 6250);
        REQUIRE(release.tooling_actions.size() == 1);
        CHECK(std::holds_alternative<ToggleNativeDebugUiToolingAction>(release.tooling_actions[0]));
    }
    SECTION("early release cancels")
    {
        CHECK(send(NormalizedHostEventKind::TouchUp, 1, 1199).tooling_actions.empty());
    }
    SECTION("movement cancels and remaining touches stay consumed")
    {
        const auto moved = send(NormalizedHostEventKind::TouchMotion, 1, 1100, {113, 100});
        CHECK(moved.disposition == HostInputDisposition::Consumed);
        CHECK_FALSE(router.advance_devtools_touch_hold(4000));
        CHECK(send(NormalizedHostEventKind::TouchUp, 1, 4100).tooling_actions.empty());
    }
    SECTION("OS cancellation never toggles")
    {
        CHECK(send(NormalizedHostEventKind::TouchCanceled, 1, 1500).tooling_actions.empty());
        CHECK_FALSE(router.advance_devtools_touch_hold(4000));
    }
    SECTION("third finger cancels")
    {
        (void)send(NormalizedHostEventKind::TouchDown, 3, 250);
        CHECK_FALSE(router.advance_devtools_touch_hold(4000));
        CHECK(send(NormalizedHostEventKind::TouchUp, 1, 4100).tooling_actions.empty());
    }
    SECTION("focus loss cancels")
    {
        (void)router.route({.kind = NormalizedHostEventKind::FocusLost}, context,
                           passive_consumers());
        CHECK_FALSE(router.advance_devtools_touch_hold(4000));
    }
    SECTION("SDL synthesized mouse events cannot leak a gesture click")
    {
        (void)send(NormalizedHostEventKind::TouchUp, 1, 1500);
        (void)send(NormalizedHostEventKind::TouchUp, 2, 1501);
        const auto mouse = router.route(
            {.kind = NormalizedHostEventKind::MouseButtonUp, .touch_generated_mouse = true},
            context, passive_consumers(&debug_calls, &ui_calls));
        CHECK(mouse.disposition == HostInputDisposition::Consumed);
        CHECK_FALSE(mouse.route_diagnostics.runtime_ui_processed);
        CHECK(debug_calls == 1);
    }
}

TEST_CASE("Devtools touch gestures require enabled Android routing and near-simultaneous fingers",
          "[devtools-touch]")
{
    HostInputRouter router;
    HostInputRoutingContext context{.devtools_enabled = true, .devtools_touch_gestures = true};
    std::uint64_t second_time = 200;
    SECTION("devtools disabled") { context.devtools_enabled = false; }
    SECTION("non-Android host") { context.devtools_touch_gestures = false; }
    SECTION("second finger too late") { second_time = 301; }
    (void)router.route({.kind = NormalizedHostEventKind::TouchDown,
                        .touch_id = 1,
                        .has_host_position = true,
                        .timestamp_ms = 100},
                       context, passive_consumers());
    const auto second = router.route({.kind = NormalizedHostEventKind::TouchDown,
                                      .touch_id = 2,
                                      .has_host_position = true,
                                      .timestamp_ms = second_time},
                                     context, passive_consumers());
    CHECK_FALSE(second.canceled_touch);
    CHECK_FALSE(router.advance_devtools_touch_hold(4000));
}

TEST_CASE("HostInputRouter dispatches remapped semantic actions once per physical sequence",
          "[input-actions][phase5a][input]")
{
    using Key = core::StageControllerKey;
    const auto catalog = core::builtin_input_actions();
    const auto settings = core::rebind_input_action(
                              core::RuntimeUserSettings::defaults(), catalog, "skip_hold",
                              {.keyboard = std::vector<core::DesktopInputBinding>{Key::J, Key::K},
                               .gamepad = std::vector<Key>{Key::GamepadL2}})
                              .value();
    const auto presentation = test_presentation();
    HostInputRoutingContext context{
        .presentation = &presentation,
        .actions = {.mode = HostActionMode::VN, .settings = &settings, .catalog = catalog}};
    HostInputRouter router;
    const auto send = [&](Key key, NormalizedHostEventKind kind, bool repeat = false) {
        return router.route({.kind = kind, .controller_key = key, .repeat = repeat}, context,
                            passive_consumers());
    };
    const auto down = NormalizedHostEventKind::KeyDown;
    const auto up = NormalizedHostEventKind::KeyUp;
    const auto press = send(Key::J, down);
    CHECK(press.input_actions ==
          std::vector<HostInputActionEvent>{{"skip_hold", true, HostActionMode::VN}});
    CHECK_FALSE(press.route_diagnostics.controller_input_admitted);
    CHECK(send(Key::J, down, true).input_actions.empty());
    CHECK(send(Key::K, down).input_actions.empty());
    CHECK(send(Key::J, up).input_actions.empty());
    CHECK(send(Key::K, up).input_actions ==
          std::vector<HostInputActionEvent>{{"skip_hold", false, HostActionMode::VN}});
    REQUIRE(send(Key::GamepadL2, down).input_actions.size() == 1);
    CHECK(send(Key::GamepadL2, down).input_actions.empty());
    context.actions.mode = HostActionMode::Shell;
    CHECK(router.synchronize_actions(context.actions) ==
          std::vector<HostInputActionEvent>{{"skip_hold", false, HostActionMode::VN}});
    context.actions.mode = HostActionMode::VN;
    CHECK(send(Key::GamepadL2, down).input_actions.empty());
    CHECK(send(Key::GamepadL2, up).input_actions.empty());
    REQUIRE(send(Key::GamepadL2, down).input_actions.size() == 1);
    CHECK(router.route({.kind = NormalizedHostEventKind::FocusLost}, context, passive_consumers())
              .input_actions ==
          std::vector<HostInputActionEvent>{{"skip_hold", false, HostActionMode::VN}});
    CHECK(send(Key::Ctrl, down).input_actions.empty());
}

TEST_CASE("HostInputRouter gives Hide UI Shell and Modal Back priority over RuntimeUI",
          "[input-actions][phase5a][input]")
{
    const auto catalog = core::builtin_input_actions();
    const auto settings = core::RuntimeUserSettings::defaults();
    const auto presentation = test_presentation();
    HostInputRoutingContext context{
        .presentation = &presentation,
        .actions = {.mode = HostActionMode::HiddenUi, .settings = &settings, .catalog = catalog}};
    HostInputRouter router;
    int ui_calls = 0;
    auto consumers = passive_consumers(nullptr, &ui_calls);
    consumers.runtime_ui = [&] {
        ++ui_calls;
        return RuntimeUiInputResult{.consumed = true};
    };
    SDL_Event back{};
    back.type = SDL_EVENT_KEY_DOWN;
    back.key.key = SDLK_AC_BACK;
    back.key.scancode = SDL_SCANCODE_AC_BACK;
    const auto normalized = normalize_host_event(back, {});
    REQUIRE(normalized.key == NormalizedHostKey::SystemBack);
    for (const auto& [mode, expected] :
         std::array{std::pair{HostActionMode::HiddenUi, "hide_ui"},
                    std::pair{HostActionMode::Shell, "cancel"},
                    std::pair{HostActionMode::ModalActivity, "cancel"},
                    std::pair{HostActionMode::VN, "pause_menu"},
                    std::pair{HostActionMode::Exploration, "pause_menu"}}) {
        context.actions.mode = mode;
        const auto routed = router.route(normalized, context, consumers);
        CHECK(routed.input_actions == std::vector<HostInputActionEvent>{{expected, true, mode}});
        CHECK_FALSE(routed.route_diagnostics.controller_input_admitted);
        auto release = normalized;
        release.kind = NormalizedHostEventKind::KeyUp;
        CHECK(router.route(release, context, consumers).input_actions ==
              std::vector<HostInputActionEvent>{{expected, false, mode}});
    }
    CHECK(ui_calls == 0);
}

TEST_CASE("HostInputRouter consumes the entire input sequence that restores hidden gameplay UI",
          "[input-actions][phase5a][input]")
{
    using Kind = NormalizedHostEventKind;
    const auto catalog = core::builtin_input_actions();
    auto preferences = core::RuntimeUserSettings::defaults().preferences();
    preferences.touch_gestures_enabled = false;
    const auto settings =
        core::RuntimeUserSettings::defaults().with_preferences(preferences).value();
    const auto presentation = test_presentation();
    HostInputRoutingContext context{
        .presentation = &presentation,
        .actions = {.mode = HostActionMode::HiddenUi, .settings = &settings, .catalog = catalog}};
    HostInputRouter router;
    int ui_calls = 0;
    auto consumers = passive_consumers(nullptr, &ui_calls);
    const auto send = [&](NormalizedHostEvent event) {
        auto result = router.route(event, context, consumers);
        CHECK_FALSE(result.route_diagnostics.gameplay_admitted);
        CHECK_FALSE(result.route_diagnostics.controller_input_admitted);
        return result;
    };
    SECTION("mouse press restores UI but its release cannot hit newly visible controls")
    {
        NormalizedHostEvent event{.kind = Kind::MouseButtonDown,
                                  .mouse_button = SDL_BUTTON_LEFT,
                                  .host_position = {500, 500},
                                  .has_host_position = true};
        CHECK(send(event).input_actions ==
              std::vector<HostInputActionEvent>{{"hide_ui", true, HostActionMode::HiddenUi}});
        context.actions.mode = HostActionMode::VN;
        event.kind = Kind::MouseButtonUp;
        CHECK(send(event).input_actions.empty());
    }
    SECTION("touch tap restores UI even when VN gestures are disabled")
    {
        NormalizedHostEvent event{.kind = Kind::TouchDown,
                                  .touch_id = 1,
                                  .host_position = {500, 500},
                                  .has_host_position = true};
        CHECK(send(event).input_actions.empty());
        event.kind = Kind::TouchUp;
        CHECK(send(event).input_actions ==
              std::vector<HostInputActionEvent>{{"hide_ui", true, HostActionMode::HiddenUi}});
    }
    CHECK(ui_calls == 0);
}

TEST_CASE("VN auto advance waits for the current occurrence's reveal and voice",
          "[vn-playback][phase5a][input]")
{
    using namespace std::chrono_literals;
    VnPlaybackController controller;
    core::RuntimePlayerPreferences preferences;
    preferences.auto_advance_delay_ms = 500;
    VnPlaybackFrame frame{.context = VnPlaybackContext::Text,
                          .generation = 1,
                          .line = VnLineOccurrence{1, 10, "en"},
                          .seen = true};
    controller.observe(frame, preferences);
    controller.toggle_auto();
    CHECK_FALSE(controller.should_continue(frame, preferences, false, 1s));
    frame.voice_pending = true;
    CHECK_FALSE(controller.should_continue(frame, preferences, true, 1s));
    preferences.voice_locale = "ja";
    controller.observe(frame, preferences);
    CHECK(controller.auto_active());
    CHECK_FALSE(controller.should_continue(frame, preferences, true, 1s));
    frame.voice_pending = false;
    CHECK_FALSE(controller.should_continue(frame, preferences, true, 1s));
    CHECK_FALSE(controller.should_continue(frame, preferences, true, 499ms));
    CHECK(controller.should_continue(frame, preferences, true, 1ms));

    SECTION("a replaced wait rejects an old timer even for the same authored line")
    {
        CHECK_FALSE(controller.should_continue(frame, preferences, true, 0ms));
        CHECK_FALSE(controller.should_continue(frame, preferences, true, 499ms));
        const auto stale = frame;
        frame.line->wait = 11;
        controller.observe(frame, preferences);
        CHECK_FALSE(controller.should_continue(stale, preferences, true, 1s));
        CHECK_FALSE(controller.should_continue(frame, preferences, true, 1s));
        CHECK_FALSE(controller.should_continue(frame, preferences, true, 499ms));
        CHECK_FALSE(controller.should_continue(stale, preferences, true, 1s));
        CHECK(controller.should_continue(frame, preferences, true, 1ms));
    }
    SECTION("a locale or session replacement invalidates the delay")
    {
        CHECK_FALSE(controller.should_continue(frame, preferences, true, 0ms));
        CHECK_FALSE(controller.should_continue(frame, preferences, true, 499ms));
        frame.line->text_locale = "fr";
        controller.observe(frame, preferences);
        CHECK_FALSE(controller.should_continue(frame, preferences, true, 1s));
        frame.generation = frame.line->generation = 2;
        controller.observe(frame, preferences);
        CHECK_FALSE(controller.should_continue(frame, preferences, true, 1s));
        CHECK(controller.should_continue(frame, preferences, true, 500ms));
    }
    SECTION("manual advance stops Auto and Skip")
    {
        frame.manual_advance = true;
        controller.observe(frame, preferences);
        CHECK_FALSE(controller.auto_active());
        controller.toggle_skip();
        controller.observe(frame, preferences);
        CHECK_FALSE(controller.skip_active());
        controller.hold_skip(true);
        controller.observe(frame, preferences);
        CHECK_FALSE(controller.skip_active());
        CHECK_FALSE(controller.should_continue(frame, preferences, true, 1s));
        frame.manual_advance = false;
        controller.observe(frame, preferences);
        CHECK(controller.skip_active());
    }
    SECTION("manual continue and inactive contexts cancel Auto")
    {
        controller.manual_continue();
        CHECK_FALSE(controller.auto_active());
        controller.toggle_auto();
        frame.context = VnPlaybackContext::Choice;
        controller.observe(frame, preferences);
        CHECK_FALSE(controller.auto_active());
        controller.toggle_auto();
        frame.context = VnPlaybackContext::Inactive;
        controller.observe(frame, preferences);
        CHECK_FALSE(controller.auto_active());
    }
}

TEST_CASE("VN skip respects seen policy, held release, and accepted choice selection",
          "[vn-playback][phase5a][input]")
{
    using namespace std::chrono_literals;
    VnPlaybackController controller;
    core::RuntimePlayerPreferences preferences;
    VnPlaybackFrame frame{.context = VnPlaybackContext::Text,
                          .generation = 1,
                          .line = VnLineOccurrence{1, 1, "en"},
                          .seen = true};
    controller.observe(frame, preferences);
    controller.hold_skip(true);
    CHECK(controller.skip_active());
    CHECK(controller.should_continue(frame, preferences, true, 0ms));
    controller.hold_skip(false);
    CHECK_FALSE(controller.skip_active());
    controller.hold_skip(true);
    frame.seen = false;
    controller.observe(frame, preferences);
    CHECK_FALSE(controller.skip_active());
    preferences.skip_unseen = true;
    controller.observe(frame, preferences);
    CHECK(controller.skip_active());
    CHECK_FALSE(controller.should_continue(frame, preferences, false, 1s));
    controller.hold_skip(false);
    controller.toggle_skip();
    CHECK(controller.skip_active());
    preferences.skip_after_choices = true;
    frame.context = VnPlaybackContext::Choice;
    frame.line.reset();
    controller.observe(frame, preferences);
    CHECK_FALSE(controller.skip_active());
    CHECK_FALSE(controller.should_continue(frame, preferences, true, 1s));
    frame.context = VnPlaybackContext::Text;
    frame.line = VnLineOccurrence{1, 2, "en"};
    SECTION("accepted manual selection resumes toggle skip")
    {
        ++frame.accepted_choices;
        controller.observe(frame, preferences);
        CHECK(controller.skip_active());
        frame.context = VnPlaybackContext::Inactive;
        controller.observe(frame, preferences);
        CHECK_FALSE(controller.skip_active());
    }
    SECTION("leaving a choice without selection never resumes toggle skip")
    {
        controller.observe(frame, preferences);
        CHECK_FALSE(controller.skip_active());
    }
}

TEST_CASE("HostInputRouter binding capture consumes keys before Shell navigation",
          "[input-actions]")
{
    using K = core::StageControllerKey;
    using Kind = NormalizedHostEventKind;
    const auto catalog = core::builtin_input_actions();
    const auto settings = core::RuntimeUserSettings::defaults();
    HostInputRouter router;
    HostInputRoutingContext context{.actions = {.mode = HostActionMode::Shell,
                                                .settings = &settings,
                                                .catalog = catalog,
                                                .capture_gamepad = false}};
    const auto send = [&](K key, Kind kind = Kind::KeyDown) {
        return router.route({.kind = kind, .controller_key = key}, context, passive_consumers());
    };
    const auto captured = send(K::Enter);
    CHECK(captured.captured_binding == core::DesktopInputBinding{K::Enter});
    CHECK(captured.input_actions.empty());
    context.actions.capture_gamepad.reset();
    CHECK(send(K::Enter, Kind::KeyUp).input_actions.empty());
    CHECK(send(K::Enter).input_actions ==
          std::vector<HostInputActionEvent>{{"ui_confirm", true, HostActionMode::Shell}});
    (void)send(K::Enter, Kind::KeyUp);
    context.actions.capture_gamepad = true;
    CHECK_FALSE(send(K::F10).captured_binding);
    CHECK_FALSE(send(K::A).captured_binding);
    CHECK(send(K::GamepadSouth).captured_binding == core::DesktopInputBinding{K::GamepadSouth});
    CHECK(send(K::GamepadSouth, Kind::KeyUp).input_actions.empty());
    CHECK(router.route({.kind = Kind::FocusLost}, context, passive_consumers())
              .cancel_binding_capture);
}

TEST_CASE("HostInputRouter defers VN touch actions until an unclaimed sequence ends",
          "[input-actions][phase5a][input]")
{
    using Kind = NormalizedHostEventKind;
    const auto catalog = core::builtin_input_actions();
    const auto settings = core::RuntimeUserSettings::defaults();
    const auto presentation = test_presentation();
    HostInputRoutingContext context{
        .presentation = &presentation,
        .devtools_enabled = true,
        .devtools_touch_gestures = true,
        .actions = {.mode = HostActionMode::VN, .settings = &settings, .catalog = catalog}};
    HostInputRouter router;
    bool ui_consumes = false;
    bool scrollable_target = false;
    bool active_text_target = false;
    int ui_calls = 0;
    auto consumers = passive_consumers();
    consumers.runtime_ui = [&] {
        ++ui_calls;
        return RuntimeUiInputResult{.consumed = ui_consumes,
                                    .scrollable_pointer_target = scrollable_target,
                                    .active_text_pointer_target = active_text_target};
    };
    const auto send = [&](Kind kind, Vec2 position, std::uint64_t id = 1,
                          std::uint64_t timestamp = 100) {
        return router.route({.kind = kind,
                             .touch_id = id,
                             .host_position = position,
                             .has_host_position = true,
                             .timestamp_ms = timestamp},
                            context, consumers);
    };
    for (const auto& [end, expected] :
         std::array{std::pair{Vec2{500, 500}, "continue"}, std::pair{Vec2{380, 500}, "rollback"},
                    std::pair{Vec2{620, 500}, "rollforward"}, std::pair{Vec2{500, 620}, "text_log"},
                    std::pair{Vec2{500, 380}, "hide_ui"}}) {
        const auto start = send(Kind::TouchDown, {500, 500});
        CHECK(start.input_actions.empty());
        CHECK(start.tooling_actions.empty());
        CHECK_FALSE(start.route_diagnostics.gameplay_admitted);
        CHECK(send(Kind::TouchMotion, end).input_actions.empty());
        CHECK(send(Kind::TouchUp, end).input_actions ==
              std::vector<HostInputActionEvent>{{expected, true, HostActionMode::VN}});
    }
    SECTION("scrolling UI owns the sequence even if it releases capture")
    {
        scrollable_target = true;
        CHECK(send(Kind::TouchDown, {500, 500}).input_actions.empty());
        scrollable_target = false;
        CHECK(send(Kind::TouchUp, {500, 380}).input_actions.empty());
    }
    SECTION("UI actions suppress touch fallback")
    {
        ui_consumes = true;
        CHECK(send(Kind::TouchDown, {500, 500}).input_actions.empty());
        ui_consumes = false;
        CHECK(send(Kind::TouchUp, {500, 500}).input_actions.empty());
    }
    SECTION("ActiveText retains taps but yields swipes without clicking")
    {
        ui_consumes = true;
        active_text_target = true;
        CHECK(send(Kind::TouchDown, {500, 500}).input_actions.empty());
        CHECK(send(Kind::TouchUp, {500, 500}).input_actions.empty());
        const int before = ui_calls;
        CHECK(send(Kind::TouchDown, {500, 500}).input_actions.empty());
        const auto motion = send(Kind::TouchMotion, {500, 470});
        REQUIRE(motion.canceled_touch);
        CHECK(motion.canceled_touch->touch_id == 1);
        CHECK(motion.input_actions.empty());
        const auto release = send(Kind::TouchUp, {500, 380});
        CHECK(release.input_actions ==
              std::vector<HostInputActionEvent>{{"hide_ui", true, HostActionMode::VN}});
        CHECK_FALSE(release.canceled_touch);
        CHECK(ui_calls == before + 1);
    }
    SECTION("A non-scrollable UI control does not turn a drag into a click or swipe")
    {
        ui_consumes = true;
        const int before = ui_calls;
        CHECK(send(Kind::TouchDown, {500, 500}).input_actions.empty());
        CHECK(send(Kind::TouchUp, {500, 380}).canceled_touch);
        CHECK(ui_calls == before + 1);
    }
    SECTION("two-finger DevTools capture cancels pending VN action")
    {
        CHECK(send(Kind::TouchDown, {500, 500}, 1, 100).input_actions.empty());
        CHECK(send(Kind::TouchDown, {550, 500}, 2, 150).input_actions.empty());
        const auto released = send(Kind::TouchUp, {550, 500}, 2, 1200);
        REQUIRE(released.tooling_actions.size() == 1);
        CHECK(std::holds_alternative<ToggleNativeDebugUiToolingAction>(
            released.tooling_actions.front()));
        CHECK(released.input_actions.empty());
        CHECK(send(Kind::TouchUp, {500, 500}, 1, 1300).input_actions.empty());
    }
    SECTION("context switches discard a gesture without admitting its release")
    {
        CHECK(send(Kind::TouchDown, {500, 500}).input_actions.empty());
        context.actions.mode = HostActionMode::Exploration;
        const auto released = send(Kind::TouchUp, {500, 380});
        CHECK(released.input_actions.empty());
        CHECK_FALSE(released.route_diagnostics.gameplay_admitted);
    }
    SECTION("disabled gestures and non-VN contexts never emit swipe actions")
    {
        auto disabled_preferences = settings.preferences();
        disabled_preferences.touch_gestures_enabled = false;
        const auto disabled = settings.with_preferences(disabled_preferences).value();
        context.actions.settings = &disabled;
        CHECK(send(Kind::TouchDown, {500, 500}).input_actions.empty());
        CHECK(send(Kind::TouchUp, {500, 380}).input_actions.empty());
        context.actions.settings = &settings;
        for (auto mode :
             {HostActionMode::Exploration, HostActionMode::ModalActivity, HostActionMode::Shell}) {
            context.actions.mode = mode;
            CHECK(send(Kind::TouchDown, {500, 500}).input_actions.empty());
            CHECK(send(Kind::TouchUp, {500, 380}).input_actions.empty());
        }
    }
}

TEST_CASE("HostInputRouter prioritizes VN bindings before shared Controller actions",
          "[input-actions][phase5a][input]")
{
    using Key = core::StageControllerKey;
    auto catalog = core::builtin_input_actions();
    catalog.push_back(
        {.id = "move",
         .contexts = core::InputActionContext::Controller | core::InputActionContext::Modal,
         .defaults = {.keyboard = std::vector<core::DesktopInputBinding>{Key::Space, Key::W},
                      .gamepad = std::vector<Key>{}}});
    const auto settings = core::RuntimeUserSettings::defaults();
    HostInputRoutingContext context{
        .actions = {.mode = HostActionMode::VN, .settings = &settings, .catalog = catalog}};
    HostInputRouter router;
    const auto send = [&](Key key, NormalizedHostEventKind kind) {
        return router.route({.kind = kind, .controller_key = key}, context, passive_consumers());
    };
    const auto down = NormalizedHostEventKind::KeyDown;
    const auto up = NormalizedHostEventKind::KeyUp;
    CHECK(send(Key::Space, down).input_actions ==
          std::vector<HostInputActionEvent>{{"continue", true, HostActionMode::VN}});
    (void)send(Key::Space, up);
    CHECK(send(Key::W, down).input_actions ==
          std::vector<HostInputActionEvent>{{"move", true, HostActionMode::VN}});
    (void)send(Key::W, up);
    context.actions.mode = HostActionMode::ModalActivity;
    const auto modal =
        router.route({.kind = down, .controller_key = Key::Space}, context,
                     {.runtime_ui = [] { return RuntimeUiInputResult{.consumed = true}; }});
    CHECK(modal.input_actions ==
          std::vector<HostInputActionEvent>{{"move", true, HostActionMode::ModalActivity}});
    CHECK_FALSE(modal.route_diagnostics.runtime_ui_processed);
    (void)send(Key::Space, up);
    context.actions.mode = HostActionMode::Exploration;
    CHECK(send(Key::Space, down).input_actions ==
          std::vector<HostInputActionEvent>{{"move", true, HostActionMode::Exploration}});
    (void)send(Key::Space, up);
    catalog.push_back(
        {.id = "inspect",
         .contexts = core::InputActionContext::Controller | core::InputActionContext::Modal,
         .defaults = {.keyboard = std::vector<core::DesktopInputBinding>{Key::E},
                      .gamepad = std::vector<Key>{}}});
    const auto remapped = core::rebind_input_action(
        settings, catalog, "move",
        {.keyboard = std::vector<core::DesktopInputBinding>{Key::Space, Key::E}});
    REQUIRE(remapped);
    CHECK(core::effective_input_binding(remapped.value(), catalog, "inspect").keyboard->empty());
    context.actions.catalog = catalog;
    context.actions.settings = &remapped.value();
    CHECK(send(Key::E, down).input_actions ==
          std::vector<HostInputActionEvent>{{"move", true, HostActionMode::Exploration}});
    (void)send(Key::E, up);
    CHECK(send(Key::W, down).input_actions.empty());
    (void)send(Key::W, up);
    context.actions.mode = HostActionMode::VN;
    CHECK(send(Key::Space, down).input_actions ==
          std::vector<HostInputActionEvent>{{"continue", true, HostActionMode::VN}});
}

TEST_CASE("HostInputRouter offers wheel bindings only after scrollable UI admission",
          "[input-actions]")
{
    const auto catalog = core::builtin_input_actions();
    const auto settings = core::RuntimeUserSettings::defaults();
    const auto presentation = test_presentation();
    HostInputRoutingContext context{
        .presentation = &presentation,
        .actions = {.mode = HostActionMode::VN, .settings = &settings, .catalog = catalog}};
    HostInputRouter router;
    const NormalizedHostEvent wheel{.kind = NormalizedHostEventKind::MouseWheel,
                                    .wheel_y = 1.0f,
                                    .host_position = {500, 500},
                                    .has_host_position = true};
    const auto scroll = router.route(
        wheel, context,
        {.runtime_ui = [] { return RuntimeUiInputResult{.scrollable_pointer_target = true}; }});
    CHECK(scroll.input_actions.empty());
    CHECK_FALSE(scroll.route_diagnostics.gameplay_admitted);
    const auto rollback = router.route(
        wheel, context, {.runtime_ui = [] { return RuntimeUiInputResult{.wants_pointer = true}; }});
    CHECK(rollback.input_actions ==
          std::vector<HostInputActionEvent>{{"rollback", true, HostActionMode::VN}});
    CHECK_FALSE(rollback.route_diagnostics.controller_input_admitted);
    const auto rebound = core::rebind_input_action(
        settings, catalog, "ui_up",
        {.keyboard = std::vector<core::DesktopInputBinding>{core::DesktopWheelBinding::Up}});
    REQUIRE(rebound);
    context.actions.settings = &rebound.value();
    context.actions.mode = HostActionMode::Shell;
    const auto shell = router.route(
        wheel, context,
        {.runtime_ui = [] { return RuntimeUiInputResult{.scrollable_pointer_target = true}; }});
    CHECK(shell.input_actions ==
          std::vector<HostInputActionEvent>{{"ui_up", true, HostActionMode::Shell},
                                            {"ui_up", false, HostActionMode::Shell}});
    CHECK_FALSE(shell.route_diagnostics.runtime_ui_processed);
}

TEST_CASE("HostInputRouter normalizes gamepad analog axes, selects active device, and clears on "
          "interruption",
          "[input-actions][gamepad-analog]")
{
    const auto surface = make_host_surface_metrics(1000, 1000, 1000, 1000);
    const auto presentation = test_presentation();
    const auto catalog = core::builtin_input_actions();
    const auto settings = core::RuntimeUserSettings::defaults();

    const auto axis_event = [&](SDL_JoystickID device, SDL_GamepadAxis axis, Sint16 value) {
        SDL_Event event{};
        event.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
        event.gaxis.which = device;
        event.gaxis.axis = static_cast<Uint8>(axis);
        event.gaxis.value = value;
        return normalize_host_event(event, surface);
    };
    const auto removed_event = [&](SDL_JoystickID device) {
        SDL_Event event{};
        event.type = SDL_EVENT_GAMEPAD_REMOVED;
        event.gdevice.which = device;
        return normalize_host_event(event, surface);
    };

    SECTION("stick and trigger normalization preserves endpoints, Y-down, and L2/R2 midpoint")
    {
        using Axis = core::StageControllerAnalogAxis;
        using K = core::StageControllerKey;
        const auto lx_min = axis_event(1, SDL_GAMEPAD_AXIS_LEFTX, -32768);
        CHECK(lx_min.kind == NormalizedHostEventKind::GamepadAxisMotion);
        CHECK(lx_min.analog_axis == Axis::LeftX);
        CHECK(lx_min.analog_value == -1.0f);

        const auto lx_zero = axis_event(1, SDL_GAMEPAD_AXIS_LEFTX, 0);
        CHECK(lx_zero.analog_value == 0.0f);

        const auto ly_down = axis_event(1, SDL_GAMEPAD_AXIS_LEFTY, 32767);
        CHECK(ly_down.analog_axis == Axis::LeftY);
        CHECK(ly_down.analog_value == 1.0f);

        const auto rx_max = axis_event(1, SDL_GAMEPAD_AXIS_RIGHTX, 32767);
        CHECK(rx_max.analog_axis == Axis::RightX);
        CHECK(rx_max.analog_value == 1.0f);

        const auto ry_up = axis_event(1, SDL_GAMEPAD_AXIS_RIGHTY, -32768);
        CHECK(ry_up.analog_axis == Axis::RightY);
        CHECK(ry_up.analog_value == -1.0f);

        const auto lt_zero = axis_event(1, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 0);
        CHECK(lt_zero.kind == NormalizedHostEventKind::KeyUp);
        CHECK(lt_zero.controller_key == K::GamepadL2);
        CHECK(lt_zero.analog_axis == Axis::LeftTrigger);
        CHECK(lt_zero.analog_value == 0.0f);

        const auto lt_below = axis_event(1, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 16383);
        CHECK(lt_below.kind == NormalizedHostEventKind::KeyUp);
        CHECK(lt_below.controller_key == K::GamepadL2);
        CHECK(lt_below.analog_value > 0.499f);
        CHECK(lt_below.analog_value < 0.5f);

        const auto lt_mid = axis_event(1, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 16384);
        CHECK(lt_mid.kind == NormalizedHostEventKind::KeyDown);
        CHECK(lt_mid.controller_key == K::GamepadL2);
        CHECK(lt_mid.analog_value > 0.5f);

        const auto rt_max = axis_event(1, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
        CHECK(rt_max.kind == NormalizedHostEventKind::KeyDown);
        CHECK(rt_max.controller_key == K::GamepadR2);
        CHECK(rt_max.analog_axis == Axis::RightTrigger);
        CHECK(rt_max.analog_value == 1.0f);
    }

    SECTION("scalar and rescaled radial deadzones preserve direction and usable range")
    {
        CHECK(core::apply_scalar_deadzone(0.0f, 0.2f, true) == 0.0f);
        CHECK(core::apply_scalar_deadzone(0.2f, 0.2f, true) == 0.0f);
        CHECK(core::apply_scalar_deadzone(-0.2f, 0.2f, true) == 0.0f);
        CHECK(std::abs(core::apply_scalar_deadzone(0.6f, 0.2f, true) - 0.5f) < 1e-5f);
        CHECK(std::abs(core::apply_scalar_deadzone(-0.6f, 0.2f, true) + 0.5f) < 1e-5f);
        CHECK(core::apply_scalar_deadzone(1.0f, 0.2f, true) == 1.0f);
        CHECK(core::apply_scalar_deadzone(-1.0f, 0.2f, true) == -1.0f);
        CHECK(core::apply_scalar_deadzone(-0.5f, 0.0f, false) == 0.0f);
        CHECK(core::apply_scalar_deadzone(0.19f, 0.2f, false) == 0.0f);
        CHECK(std::abs(core::apply_scalar_deadzone(0.6f, 0.2f, false) - 0.5f) < 1e-5f);
        CHECK(core::apply_scalar_deadzone(1.0f, 0.2f, false) == 1.0f);

        const auto inside = core::apply_radial_deadzone(0.12f, 0.16f, 0.2f);
        CHECK(inside.x == 0.0f);
        CHECK(inside.y == 0.0f);
        const auto mid = core::apply_radial_deadzone(0.36f, 0.48f, 0.2f);
        CHECK(std::abs(mid.x - 0.3f) < 1e-5f);
        CHECK(std::abs(mid.y - 0.4f) < 1e-5f);
        const auto outer = core::apply_radial_deadzone(0.6f, 0.8f, 0.2f);
        CHECK(std::abs(outer.x - 0.6f) < 1e-5f);
        CHECK(std::abs(outer.y - 0.8f) < 1e-5f);
        const auto diag = core::apply_radial_deadzone(1.0f, 1.0f, 0.2f);
        CHECK(std::abs(diag.x - 0.70710677f) < 1e-5f);
        CHECK(std::abs(diag.y - 0.70710677f) < 1e-5f);
    }

    SECTION("competing devices ignore drift, switch cleanly, and keep VN digital trigger parity")
    {
        using Axis = core::StageControllerAnalogAxis;
        HostInputRoutingContext context{.presentation = &presentation,
                                        .actions = {.mode = HostActionMode::Exploration,
                                                    .settings = &settings,
                                                    .catalog = catalog}};
        HostInputRouter router;

        // Resting drift on an inactive gamepad never selects it.
        const auto drift1 =
            router.route(axis_event(1, SDL_GAMEPAD_AXIS_LEFTX, 3000), context, passive_consumers());
        CHECK_FALSE(drift1.analog_update.has_value());

        // Meaningful activity selects device 1.
        const auto dev1 = router.route(axis_event(1, SDL_GAMEPAD_AXIS_LEFTX, 24000), context,
                                       passive_consumers());
        REQUIRE(dev1.analog_update.has_value());
        CHECK(dev1.analog_update->get(Axis::LeftX) > 0.7f);

        // Drift on device 2 does not steal selection from device 1.
        const auto drift2 =
            router.route(axis_event(2, SDL_GAMEPAD_AXIS_LEFTX, 3500), context, passive_consumers());
        CHECK_FALSE(drift2.analog_update.has_value());

        // Active device returning to center still updates.
        const auto dev1_center =
            router.route(axis_event(1, SDL_GAMEPAD_AXIS_LEFTX, 0), context, passive_consumers());
        REQUIRE(dev1_center.analog_update.has_value());
        CHECK(dev1_center.analog_update->get(Axis::LeftX) == 0.0f);

        // Hold device 1 again, then meaningfully activate device 2 on another axis:
        // stale axes from device 1 must not linger.
        REQUIRE(
            router.route(axis_event(1, SDL_GAMEPAD_AXIS_LEFTX, 24000), context, passive_consumers())
                .analog_update.has_value());
        const auto dev2 = router.route(axis_event(2, SDL_GAMEPAD_AXIS_RIGHTX, -20000), context,
                                       passive_consumers());
        REQUIRE(dev2.analog_update.has_value());
        CHECK(dev2.analog_update->get(Axis::RightX) < -0.6f);
        CHECK(dev2.analog_update->get(Axis::LeftX) > 0.0f); // device 2's prior axis, not dev1's
        CHECK(std::abs(dev2.analog_update->get(Axis::LeftX) - (3500.0f / 32767.0f)) < 1e-5f);

        // In VN mode, L2 retains its digital skip_hold binding at the midpoint.
        context.actions.mode = HostActionMode::VN;
        (void)router.synchronize_actions(context.actions);
        const auto l2_press = router.route(axis_event(2, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 16384),
                                           context, passive_consumers());
        CHECK(l2_press.input_actions ==
              std::vector<HostInputActionEvent>{{"skip_hold", true, HostActionMode::VN}});
        const auto l2_release = router.route(axis_event(2, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 16383),
                                             context, passive_consumers());
        CHECK(l2_release.input_actions ==
              std::vector<HostInputActionEvent>{{"skip_hold", false, HostActionMode::VN}});
    }

    SECTION("focus loss, blocking UI, removal, pause and reconnect rules")
    {
        using Axis = core::StageControllerAnalogAxis;
        HostInputRoutingContext context{.presentation = &presentation,
                                        .actions = {.mode = HostActionMode::Exploration,
                                                    .settings = &settings,
                                                    .catalog = catalog}};
        HostInputRouter router;

        const auto active = router.route(axis_event(1, SDL_GAMEPAD_AXIS_LEFTX, 26000), context,
                                         passive_consumers());
        REQUIRE(active.analog_update.has_value());

        // Removing an inactive device leaves the active device untouched.
        const auto other_removed = router.route(removed_event(2), context, passive_consumers());
        CHECK_FALSE(other_removed.clear_analog_input);

        // Removing the active device clears analog samples.
        const auto active_removed = router.route(removed_event(1), context, passive_consumers());
        CHECK(active_removed.clear_analog_input);

        // Re-activate, then lose focus; regaining focus alone produces no sample.
        REQUIRE(
            router.route(axis_event(1, SDL_GAMEPAD_AXIS_LEFTX, 26000), context, passive_consumers())
                .analog_update.has_value());
        const auto lost = router.route({.kind = NormalizedHostEventKind::FocusLost}, context,
                                       passive_consumers());
        CHECK(lost.clear_analog_input);
        const auto regained = router.route({.kind = NormalizedHostEventKind::FocusGained}, context,
                                           passive_consumers());
        CHECK_FALSE(regained.analog_update.has_value());
        CHECK_FALSE(
            router.route(axis_event(1, SDL_GAMEPAD_AXIS_LEFTX, 2000), context, passive_consumers())
                .analog_update.has_value());
        REQUIRE(
            router.route(axis_event(1, SDL_GAMEPAD_AXIS_LEFTX, 22000), context, passive_consumers())
                .analog_update.has_value());

        // Blocking UI clears analog input.
        auto blocked_context = context;
        blocked_context.layout_admission.gameplay = GameplayInputDisposition::BlockedByLayout;
        const auto blocked = router.route(axis_event(1, SDL_GAMEPAD_AXIS_LEFTX, 22000),
                                          blocked_context, passive_consumers());
        CHECK(blocked.clear_analog_input);
        CHECK_FALSE(blocked.analog_update.has_value());

        // Gameplay pause keeps controller_input_admitted true for unscaled-clock Controllers
        // and emits analog updates without setting clear_analog_input.
        auto paused_context = context;
        paused_context.effective_pause.paused = true;
        const auto paused = router.route(axis_event(1, SDL_GAMEPAD_AXIS_LEFTY, 20000),
                                         paused_context, passive_consumers());
        CHECK(paused.route_diagnostics.controller_input_admitted);
        CHECK_FALSE(paused.clear_analog_input);
        REQUIRE(paused.analog_update.has_value());
        CHECK(paused.analog_update->get(Axis::LeftY) > 0.6f);

        // Modal entry clears remembered device state so drift after returning emits nothing.
        auto modal_context = context;
        modal_context.actions.mode = HostActionMode::ModalActivity;
        (void)router.synchronize_actions(modal_context.actions);
        CHECK_FALSE(router
                        .route(axis_event(1, SDL_GAMEPAD_AXIS_LEFTY, 2000), modal_context,
                               passive_consumers())
                        .analog_update.has_value());
    }
}

TEST_CASE("HostInputRouter gives locked mouse input and the first Escape to the lock owner",
          "[input-actions][pointer-lock]")
{
    const auto presentation = test_presentation();
    const auto catalog = core::builtin_input_actions();
    const auto settings = core::RuntimeUserSettings::defaults();
    HostInputRouter router;
    int ui_calls = 0;
    auto consumers = passive_consumers(nullptr, &ui_calls);
    HostInputRoutingContext context{.presentation = &presentation,
                                    .actions = {.mode = HostActionMode::ModalActivity,
                                                .settings = &settings,
                                                .catalog = catalog},
                                    .pointer_locked = true};
    const auto surface = make_host_surface_metrics(1000, 1000, 1000, 1000);
    const auto route = [&](const SDL_Event& event) {
        return router.route(normalize_host_event(event, surface), context, consumers);
    };
    const auto button = [&](bool down) {
        SDL_Event event{};
        event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        event.button.button = SDL_BUTTON_LEFT;
        event.button.x = event.button.y = 500;
        return route(event);
    };
    const auto escape = [&](bool down, bool repeat = false) {
        SDL_Event event{};
        event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
        event.key.key = SDLK_ESCAPE;
        event.key.scancode = SDL_SCANCODE_ESCAPE;
        event.key.repeat = repeat;
        return route(event);
    };
    const auto cancels = [](const HostInputRouteResult& result, bool pressed) {
        return result.input_actions == std::vector<HostInputActionEvent>{
                                           {"cancel", pressed, HostActionMode::ModalActivity}};
    };

    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = -400; // Outside the presentation, which must not matter.
    motion.motion.xrel = 12.5f;
    motion.motion.yrel = -3.0f;
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.y = 1.0f;
    CHECK(normalize_host_event(motion, surface).relative_motion.x == 12.5f);
    for (const auto& routed : {route(motion), route(wheel), button(true)}) {
        CHECK(routed.locked_pointer);
        CHECK(routed.route_diagnostics.controller_input_admitted);
        CHECK_FALSE(routed.pointer_update);
        CHECK(routed.input_actions.empty());
        CHECK(routed.tooling_actions.empty());
    }
    CHECK(ui_calls == 0);

    SDL_Event east{};
    east.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    east.gbutton.button = SDL_GAMEPAD_BUTTON_EAST;
    CHECK(cancels(route(east), true));
    east.type = SDL_EVENT_GAMEPAD_BUTTON_UP;
    CHECK(cancels(route(east), false));
    SDL_Event back{};
    back.type = SDL_EVENT_KEY_DOWN;
    back.key.key = SDLK_AC_BACK;
    back.key.scancode = SDL_SCANCODE_AC_BACK;
    const auto backed = route(back);
    CHECK(cancels(backed, true));
    CHECK_FALSE(backed.release_pointer_lock);
    back.type = SDL_EVENT_KEY_UP;
    (void)route(back);

    CHECK(escape(true).release_pointer_lock);
    context.pointer_locked = false;
    for (const auto& routed : {escape(true, true), escape(false)}) {
        CHECK_FALSE(routed.release_pointer_lock);
        CHECK(routed.input_actions.empty());
        CHECK(routed.tooling_actions.empty());
        CHECK(routed.disposition == HostInputDisposition::Consumed);
    }
    CHECK(ui_calls == 0);

    // The button went down under the lock. Its release must not reach the UI as a click.
    CHECK(button(false).disposition == HostInputDisposition::Consumed);
    CHECK(ui_calls == 0);
    const auto free_press = button(true);
    CHECK(free_press.pointer_update->valid);
    CHECK(free_press.route_diagnostics.gameplay_admitted);
    CHECK(ui_calls == 1);

    CHECK(cancels(escape(true), true));
    CHECK(cancels(escape(false), false));
    (void)button(false);

    // A browser can hold the pointer before the grant is seen and after the owner lets go.
    ui_calls = 0;
    const auto leftover = [&](SDL_Event event) {
        auto normalized = normalize_host_event(event, surface);
        normalized.relative_only = true;
        return router.route(normalized, context, consumers);
    };
    SDL_Event press{};
    press.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    press.button.button = SDL_BUTTON_LEFT;
    for (const auto& routed : {leftover(motion), leftover(wheel), leftover(press), button(false)}) {
        CHECK(routed.disposition == HostInputDisposition::Consumed);
        CHECK_FALSE(routed.locked_pointer);
        CHECK_FALSE(routed.pointer_update);
    }
    CHECK(ui_calls == 0);
    CHECK(button(true).pointer_update->valid);
    CHECK(ui_calls == 1);
}

TEST_CASE("HostInputRouter coordinates focused panel Escape, lock priority and held-key handoff",
          "[spatial][input-actions]")
{
    const auto surface = make_host_surface_metrics(1000, 1000, 1000, 1000);
    const auto presentation = test_presentation();
    const auto catalog = core::builtin_input_actions();
    const auto settings = core::RuntimeUserSettings::defaults();
    HostInputRoutingContext context{.presentation = &presentation,
                                    .actions = {.mode = HostActionMode::ModalActivity,
                                                .settings = &settings,
                                                .catalog = catalog},
                                    .panel_has_focus = true};
    HostInputRouter router;

    const auto key_event = [&](SDL_EventType type, SDL_Keycode key, SDL_Scancode scancode,
                               bool repeat = false) {
        SDL_Event event{};
        event.type = type;
        event.key.key = key;
        event.key.scancode = scancode;
        event.key.repeat = repeat;
        return normalize_host_event(event, surface);
    };

    int ui_calls = 0;
    const HostInputConsumers panel_consumes_key{.runtime_ui = [&] {
        ++ui_calls;
        return RuntimeUiInputResult{
            .consumed = true, .wants_keyboard = true, .panel_consumed_key = true};
    }};

    // Pointer lock Escape takes priority over panel focus and consumes repeats and release.
    context.pointer_locked = true;
    const auto lock_down =
        router.route(key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE), context,
                     panel_consumes_key);
    CHECK(lock_down.release_pointer_lock);
    CHECK(lock_down.input_actions.empty());
    CHECK(lock_down.tooling_actions.empty());
    CHECK(ui_calls == 0);
    context.pointer_locked = false;
    const auto lock_repeat =
        router.route(key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE, true), context,
                     panel_consumes_key);
    const auto lock_up = router.route(key_event(SDL_EVENT_KEY_UP, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE),
                                      context, panel_consumes_key);
    CHECK(lock_repeat.disposition == HostInputDisposition::Consumed);
    CHECK(lock_up.disposition == HostInputDisposition::Consumed);
    CHECK(ui_calls == 0);

    // Without lock, panel Escape wins over ModalActivity cancel and claims KeyUp.
    const auto panel_escape =
        router.route(key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE), context,
                     panel_consumes_key);
    CHECK(panel_escape.disposition == HostInputDisposition::Consumed);
    CHECK(panel_escape.input_actions.empty());
    CHECK(panel_escape.tooling_actions.empty());
    CHECK(ui_calls == 1);
    context.panel_has_focus = false;
    const auto panel_escape_up =
        router.route(key_event(SDL_EVENT_KEY_UP, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE), context,
                     passive_consumers());
    CHECK(panel_escape_up.disposition == HostInputDisposition::Consumed);
    CHECK(panel_escape_up.input_actions.empty());

    // Inactive mode never falls back to quit/dismissal when the panel consumes Escape.
    context.actions.mode = HostActionMode::Inactive;
    context.panel_has_focus = true;
    const auto inactive_escape =
        router.route(key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE), context,
                     panel_consumes_key);
    CHECK(inactive_escape.disposition == HostInputDisposition::Consumed);
    CHECK(inactive_escape.tooling_actions.empty());
    (void)router.route(key_event(SDL_EVENT_KEY_UP, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE), context,
                       passive_consumers());

    // Focus handoff releases held semantic actions and claims their keys until KeyUp.
    context.actions.mode = HostActionMode::VN;
    context.panel_has_focus = false;
    const auto move_key = key_event(SDL_EVENT_KEY_DOWN, SDLK_SPACE, SDL_SCANCODE_SPACE);
    const auto held = router.route(move_key, context, passive_consumers());
    REQUIRE(held.input_actions ==
            std::vector<HostInputActionEvent>{{"continue", true, HostActionMode::VN}});
    const auto handoff = router.route(
        key_event(SDL_EVENT_KEY_DOWN, SDLK_A, SDL_SCANCODE_A), context, {.runtime_ui = [] {
            return RuntimeUiInputResult{
                .consumed = true, .panel_consumed_key = true, .focus_handoff = true};
        }});
    CHECK(handoff.clear_analog_input);
    CHECK(handoff.input_actions ==
          std::vector<HostInputActionEvent>{{"continue", false, HostActionMode::VN}});
    const auto released_after_handoff = router.route(
        key_event(SDL_EVENT_KEY_UP, SDLK_SPACE, SDL_SCANCODE_SPACE), context, passive_consumers());
    CHECK(released_after_handoff.disposition == HostInputDisposition::Consumed);
    CHECK(released_after_handoff.input_actions.empty());

    // A secondary touch cannot leak to gameplay while a panel holds pointer capture.
    context.actions.mode = HostActionMode::Exploration;
    context.panel_capture_pointer = 17;
    SDL_Event second_finger{};
    second_finger.type = SDL_EVENT_FINGER_DOWN;
    second_finger.tfinger.fingerID = 18;
    second_finger.tfinger.x = 0.5f;
    second_finger.tfinger.y = 0.5f;
    const auto second =
        router.route(normalize_host_event(second_finger, surface), context, passive_consumers());
    CHECK_FALSE(second.route_diagnostics.gameplay_admitted);
    CHECK_FALSE(second.route_diagnostics.controller_input_admitted);
    CHECK(second.route_diagnostics.block_reason == HostGameplayInputBlockReason::RuntimeUi);
}

TEST_CASE("HostInputRouter sends focused camera feed input to Controllers only",
          "[spatial][input-actions][camera_feed]")
{
    const auto surface = make_host_surface_metrics(1000, 1000, 1000, 1000);
    const auto presentation = test_presentation();
    const auto catalog = core::builtin_input_actions();
    const auto settings = core::RuntimeUserSettings::defaults();
    HostInputRoutingContext context{
        .presentation = &presentation,
        .actions = {.mode = HostActionMode::VN, .settings = &settings, .catalog = catalog}};
    context.layout_admission.gameplay = presentation::GameplayInputDisposition::BlockedByLayout;
    const auto key_event = [&](SDL_Keycode key, SDL_Scancode scancode) {
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.key = key;
        event.key.scancode = scancode;
        return normalize_host_event(event, surface);
    };
    const HostInputConsumers feed_key{
        .runtime_ui = [] { return RuntimeUiInputResult{.display_key = true}; }};

    // Space would advance the Visual Novel text, but a focused feed owns it, and its own Layout's
    // block does not stop it.
    HostInputRouter router;
    const auto space = router.route(key_event(SDLK_SPACE, SDL_SCANCODE_SPACE), context, feed_key);
    CHECK(space.route_diagnostics.controller_input_admitted);
    CHECK_FALSE(space.route_diagnostics.gameplay_admitted);
    CHECK(space.input_actions.empty());

    HostInputRouter unfocused;
    const auto blocked =
        unfocused.route(key_event(SDLK_SPACE, SDL_SCANCODE_SPACE), context, passive_consumers());
    CHECK_FALSE(blocked.route_diagnostics.controller_input_admitted);

    // The display already delivered its pointer event, so gameplay must not see it too.
    SDL_Event press{};
    press.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    press.button.button = SDL_BUTTON_LEFT;
    press.button.x = press.button.y = 500;
    context.layout_admission = {};
    const auto pointer =
        router.route(normalize_host_event(press, surface), context, {.runtime_ui = [] {
                         return RuntimeUiInputResult{
                             .consumed = true, .wants_pointer = true, .display_pointer = true};
                     }});
    CHECK_FALSE(pointer.route_diagnostics.gameplay_admitted);
    CHECK_FALSE(pointer.route_diagnostics.controller_input_admitted);

    // Escape and gamepad East leave the display before they can cancel a modal Activity.
    context.actions.mode = HostActionMode::ModalActivity;
    context.display_has_input = true;
    SDL_Event east{};
    east.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    east.gbutton.button = SDL_GAMEPAD_BUTTON_EAST;
    for (const auto& event :
         {key_event(SDLK_ESCAPE, SDL_SCANCODE_ESCAPE), normalize_host_event(east, surface)}) {
        HostInputRouter leaving;
        const auto result = leaving.route(event, context, {.runtime_ui = [] {
                                              return RuntimeUiInputResult{
                                                  .consumed = true, .panel_consumed_key = true};
                                          }});
        CHECK(result.disposition == HostInputDisposition::Consumed);
        CHECK(result.input_actions.empty());
        CHECK(result.tooling_actions.empty());
    }
}

} // namespace
} // namespace noveltea::host
