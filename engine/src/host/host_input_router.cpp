#include "host/host_input_router.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace noveltea::host {
namespace {

using ControllerKey = core::StageControllerKey;

[[nodiscard]] ControllerKey keyboard_controller_key(SDL_Keycode key) noexcept
{
    if (key >= SDLK_A && key <= SDLK_Z)
        return static_cast<ControllerKey>(static_cast<unsigned>(ControllerKey::A) + key - SDLK_A);
    if (key >= SDLK_0 && key <= SDLK_9)
        return static_cast<ControllerKey>(static_cast<unsigned>(ControllerKey::Digit0) + key -
                                          SDLK_0);
    if (key >= SDLK_F1 && key <= SDLK_F12)
        return static_cast<ControllerKey>(static_cast<unsigned>(ControllerKey::F1) + key - SDLK_F1);
    switch (key) {
    case SDLK_LEFT:
        return ControllerKey::Left;
    case SDLK_RIGHT:
        return ControllerKey::Right;
    case SDLK_UP:
        return ControllerKey::Up;
    case SDLK_DOWN:
        return ControllerKey::Down;
    case SDLK_SPACE:
        return ControllerKey::Space;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
        return ControllerKey::Enter;
    case SDLK_TAB:
        return ControllerKey::Tab;
    case SDLK_BACKSPACE:
        return ControllerKey::Backspace;
    case SDLK_ESCAPE:
        return ControllerKey::Escape;
    case SDLK_LSHIFT:
    case SDLK_RSHIFT:
        return ControllerKey::Shift;
    case SDLK_LCTRL:
    case SDLK_RCTRL:
        return ControllerKey::Ctrl;
    case SDLK_LALT:
    case SDLK_RALT:
        return ControllerKey::Alt;
    case SDLK_HOME:
        return ControllerKey::Home;
    case SDLK_END:
        return ControllerKey::End;
    case SDLK_PAGEUP:
        return ControllerKey::PageUp;
    case SDLK_PAGEDOWN:
        return ControllerKey::PageDown;
    default:
        return ControllerKey::Unknown;
    }
}

[[nodiscard]] ControllerKey gamepad_controller_key(std::uint8_t button) noexcept
{
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH:
        return ControllerKey::GamepadSouth;
    case SDL_GAMEPAD_BUTTON_EAST:
        return ControllerKey::GamepadEast;
    case SDL_GAMEPAD_BUTTON_WEST:
        return ControllerKey::GamepadWest;
    case SDL_GAMEPAD_BUTTON_NORTH:
        return ControllerKey::GamepadNorth;
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
        return ControllerKey::GamepadDpadUp;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        return ControllerKey::GamepadDpadDown;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
        return ControllerKey::GamepadDpadLeft;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
        return ControllerKey::GamepadDpadRight;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
        return ControllerKey::GamepadL1;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
        return ControllerKey::GamepadR1;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK:
        return ControllerKey::GamepadL3;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK:
        return ControllerKey::GamepadR3;
    case SDL_GAMEPAD_BUTTON_START:
        return ControllerKey::GamepadStart;
    case SDL_GAMEPAD_BUTTON_BACK:
        return ControllerKey::GamepadSelect;
    default:
        return ControllerKey::Unknown;
    }
}

[[nodiscard]] bool is_pointer_event(NormalizedHostEventKind kind) noexcept
{
    switch (kind) {
    case NormalizedHostEventKind::PointerLeft:
    case NormalizedHostEventKind::MouseButtonDown:
    case NormalizedHostEventKind::MouseButtonUp:
    case NormalizedHostEventKind::MouseMotion:
    case NormalizedHostEventKind::MouseWheel:
    case NormalizedHostEventKind::TouchDown:
    case NormalizedHostEventKind::TouchUp:
    case NormalizedHostEventKind::TouchMotion:
    case NormalizedHostEventKind::TouchCanceled:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] bool is_gameplay_event(NormalizedHostEventKind kind) noexcept
{
    switch (kind) {
    case NormalizedHostEventKind::MouseButtonDown:
    case NormalizedHostEventKind::MouseButtonUp:
    case NormalizedHostEventKind::MouseMotion:
    case NormalizedHostEventKind::MouseWheel:
    case NormalizedHostEventKind::KeyDown:
    case NormalizedHostEventKind::KeyUp:
    case NormalizedHostEventKind::TextInput:
    case NormalizedHostEventKind::TouchDown:
    case NormalizedHostEventKind::TouchUp:
    case NormalizedHostEventKind::TouchMotion:
    case NormalizedHostEventKind::TouchCanceled:
    case NormalizedHostEventKind::GamepadAxisMotion:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] bool is_interactive_event(NormalizedHostEventKind kind) noexcept
{
    return is_gameplay_event(kind) || kind == NormalizedHostEventKind::PointerLeft;
}

[[nodiscard]] bool invalidates_pointer(NormalizedHostEventKind kind) noexcept
{
    switch (kind) {
    case NormalizedHostEventKind::WindowMinimized:
    case NormalizedHostEventKind::FocusLost:
    case NormalizedHostEventKind::EnteredBackground:
    case NormalizedHostEventKind::WindowResized:
    case NormalizedHostEventKind::PointerLeft:
        return true;
    default:
        return false;
    }
}

void append_invalid_presentation_diagnostic(HostInputRouteResult& result)
{
    result.diagnostics.push_back(
        {.code = "host.input.presentation_unavailable",
         .message =
             "Pointer input could not be projected because presentation metrics are unavailable"});
}

core::InputActionContext action_context(HostActionMode mode)
{
    using C = core::InputActionContext;
    switch (mode) {
    case HostActionMode::Shell:
        return C::Shell;
    case HostActionMode::ModalActivity:
        return C::Modal;
    case HostActionMode::VN:
        return C::VN;
    case HostActionMode::Exploration:
        return C::Controller;
    default:
        return C::None;
    }
}

const core::InputActionDefinition* matching_action(const HostActionRoutingContext& context,
                                                   core::DesktopInputBinding token,
                                                   core::InputActionContext tier)
{
    if (!context.settings)
        return nullptr;
    const auto* key = std::get_if<ControllerKey>(&token);
    for (const auto& action : context.catalog) {
        if (!core::input_action_contexts_overlap(action.contexts, tier))
            continue;
        const auto binding =
            core::effective_input_binding(*context.settings, context.catalog, action.id);
        if (key && core::is_gamepad_key(*key)) {
            if (std::ranges::find(*binding.gamepad, *key) != binding.gamepad->end())
                return &action;
        } else if (std::ranges::find(*binding.keyboard, token) != binding.keyboard->end()) {
            return &action;
        }
    }
    return nullptr;
}

const core::InputActionDefinition* matching_action(const HostActionRoutingContext& context,
                                                   core::DesktopInputBinding token)
{
    if (const auto* action = matching_action(context, token, action_context(context.mode)))
        return action;
    if (context.mode == HostActionMode::VN)
        return matching_action(context, token, core::InputActionContext::Controller);
    return nullptr;
}

bool has_touch_actions(const HostActionRoutingContext& context)
{
    return context.mode == HostActionMode::HiddenUi ||
           (context.mode == HostActionMode::VN && context.settings &&
            context.settings->preferences().touch_gestures_enabled);
}

void consume_semantic_action(HostInputRouteResult& result)
{
    result.disposition = HostInputDisposition::Consumed;
    result.route_diagnostics.gameplay_admitted = false;
    result.route_diagnostics.controller_input_admitted = false;
    result.route_diagnostics.block_reason = HostGameplayInputBlockReason::SemanticAction;
}

} // namespace

NormalizedHostEvent normalize_host_event(const SDL_Event& event,
                                         const HostSurfaceMetrics& host_surface)
{
    NormalizedHostEvent normalized;
    normalized.timestamp_ms = event.common.timestamp / 1000000;
    switch (event.type) {
    case SDL_EVENT_QUIT:
        normalized.kind = NormalizedHostEventKind::QuitRequested;
        break;
    case SDL_EVENT_WINDOW_MINIMIZED:
        normalized.kind = NormalizedHostEventKind::WindowMinimized;
        break;
    case SDL_EVENT_WINDOW_RESTORED:
        normalized.kind = NormalizedHostEventKind::WindowRestored;
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        normalized.kind = NormalizedHostEventKind::FocusLost;
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        normalized.kind = NormalizedHostEventKind::FocusGained;
        break;
    case SDL_EVENT_DID_ENTER_BACKGROUND:
        normalized.kind = NormalizedHostEventKind::EnteredBackground;
        break;
    case SDL_EVENT_DID_ENTER_FOREGROUND:
        normalized.kind = NormalizedHostEventKind::EnteredForeground;
        break;
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        normalized.kind = NormalizedHostEventKind::WindowResized;
        break;
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        normalized.kind = NormalizedHostEventKind::PointerLeft;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        normalized.kind = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN
                              ? NormalizedHostEventKind::MouseButtonDown
                              : NormalizedHostEventKind::MouseButtonUp;
        normalized.touch_generated_mouse = event.button.which == SDL_TOUCH_MOUSEID;
        normalized.mouse_button = event.button.button;
        normalized.host_position = {event.button.x, event.button.y};
        normalized.has_host_position = true;
        break;
    case SDL_EVENT_MOUSE_MOTION:
        normalized.kind = NormalizedHostEventKind::MouseMotion;
        normalized.touch_generated_mouse = event.motion.which == SDL_TOUCH_MOUSEID;
        normalized.relative_motion = {event.motion.xrel, event.motion.yrel};
        normalized.host_position = {event.motion.x, event.motion.y};
        normalized.has_host_position = true;
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        normalized.kind = NormalizedHostEventKind::MouseWheel;
        normalized.host_position = {event.wheel.mouse_x, event.wheel.mouse_y};
        normalized.has_host_position = true;
        normalized.wheel_x = event.wheel.x;
        normalized.wheel_y = event.wheel.y;
        break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        normalized.kind = event.type == SDL_EVENT_KEY_DOWN ? NormalizedHostEventKind::KeyDown
                                                           : NormalizedHostEventKind::KeyUp;
        normalized.controller_key = keyboard_controller_key(event.key.key);
        if (event.key.key == SDLK_ESCAPE)
            normalized.key = NormalizedHostKey::Escape;
        else if (event.key.key == SDLK_F10)
            normalized.key = NormalizedHostKey::F10;
        else if (event.key.key == SDLK_AC_BACK)
            normalized.key = NormalizedHostKey::SystemBack;
        normalized.scancode = static_cast<std::int32_t>(event.key.scancode);
        normalized.input_device = event.key.which;
        normalized.repeat = event.key.repeat;
        normalized.shift = (event.key.mod & SDL_KMOD_SHIFT) != 0;
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        // The standard East/Back gamepad action shares Escape's shell-stack routing.
        normalized.controller_key = gamepad_controller_key(event.gbutton.button);
        normalized.input_device = event.gbutton.which;
        if (normalized.controller_key != ControllerKey::Unknown) {
            normalized.kind = event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN
                                  ? NormalizedHostEventKind::KeyDown
                                  : NormalizedHostEventKind::KeyUp;
        }
        if (event.gbutton.button == SDL_GAMEPAD_BUTTON_EAST)
            normalized.key = NormalizedHostKey::Escape;
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        normalized.kind = NormalizedHostEventKind::GamepadRemoved;
        normalized.input_device = event.gdevice.which;
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        normalized.input_device = event.gaxis.which;
        switch (event.gaxis.axis) {
        case SDL_GAMEPAD_AXIS_LEFTX:
            normalized.kind = NormalizedHostEventKind::GamepadAxisMotion;
            normalized.analog_axis = core::StageControllerAnalogAxis::LeftX;
            normalized.analog_value = core::normalize_gamepad_stick_axis(event.gaxis.value);
            break;
        case SDL_GAMEPAD_AXIS_LEFTY:
            normalized.kind = NormalizedHostEventKind::GamepadAxisMotion;
            normalized.analog_axis = core::StageControllerAnalogAxis::LeftY;
            normalized.analog_value = core::normalize_gamepad_stick_axis(event.gaxis.value);
            break;
        case SDL_GAMEPAD_AXIS_RIGHTX:
            normalized.kind = NormalizedHostEventKind::GamepadAxisMotion;
            normalized.analog_axis = core::StageControllerAnalogAxis::RightX;
            normalized.analog_value = core::normalize_gamepad_stick_axis(event.gaxis.value);
            break;
        case SDL_GAMEPAD_AXIS_RIGHTY:
            normalized.kind = NormalizedHostEventKind::GamepadAxisMotion;
            normalized.analog_axis = core::StageControllerAnalogAxis::RightY;
            normalized.analog_value = core::normalize_gamepad_stick_axis(event.gaxis.value);
            break;
        case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
        case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
            // SDL exposes analog triggers as axes. Preserve digital held state at
            // the midpoint while carrying the normalized analog sample alongside it.
            normalized.controller_key = event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER
                                            ? ControllerKey::GamepadL2
                                            : ControllerKey::GamepadR2;
            normalized.kind = event.gaxis.value >= 16384 ? NormalizedHostEventKind::KeyDown
                                                         : NormalizedHostEventKind::KeyUp;
            normalized.analog_axis = event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER
                                         ? core::StageControllerAnalogAxis::LeftTrigger
                                         : core::StageControllerAnalogAxis::RightTrigger;
            normalized.analog_value = core::normalize_gamepad_trigger_axis(event.gaxis.value);
            break;
        default:
            break;
        }
        break;
    case SDL_EVENT_TEXT_INPUT:
        normalized.kind = NormalizedHostEventKind::TextInput;
        break;
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_CANCELED:
        if (event.type == SDL_EVENT_FINGER_DOWN)
            normalized.kind = NormalizedHostEventKind::TouchDown;
        else if (event.type == SDL_EVENT_FINGER_UP)
            normalized.kind = NormalizedHostEventKind::TouchUp;
        else if (event.type == SDL_EVENT_FINGER_MOTION)
            normalized.kind = NormalizedHostEventKind::TouchMotion;
        else
            normalized.kind = NormalizedHostEventKind::TouchCanceled;
        normalized.touch_id = static_cast<std::uint64_t>(event.tfinger.fingerID);
        normalized.host_position = {
            event.tfinger.x * static_cast<float>(host_surface.logical_size.width),
            event.tfinger.y * static_cast<float>(host_surface.logical_size.height),
        };
        normalized.has_host_position =
            host_surface.logical_size.width > 0 && host_surface.logical_size.height > 0;
        break;
    default:
        break;
    }
    return normalized;
}

HostInputRouteResult HostInputRouter::route(const NormalizedHostEvent& event,
                                            const HostInputRoutingContext& context,
                                            const HostInputConsumers& consumers)
{
    HostInputRouteResult result;
    const bool hidden_preview = context.mode == HostInputMode::Preview && !context.preview_visible;
    const auto actions = hidden_preview ? HostActionRoutingContext{} : context.actions;
    const bool semantic_active = actions.mode != HostActionMode::Inactive;
    result.input_actions = synchronize_actions(actions);
    result.canceled_touch = std::exchange(m_pending_action_touch_cancel, std::nullopt);
    result.route_diagnostics.gameplay_event = is_gameplay_event(event.kind);
    result.route_diagnostics.governing_layout = context.layout_admission.governing_instance;
    result.route_diagnostics.governing_layout_mode = context.layout_admission.governing_mode;
    const bool lost_input = event.kind == NormalizedHostEventKind::FocusLost ||
                            event.kind == NormalizedHostEventKind::WindowMinimized ||
                            event.kind == NormalizedHostEventKind::EnteredBackground ||
                            event.kind == NormalizedHostEventKind::QuitRequested;
    if (lost_input) {
        result.cancel_binding_capture = actions.capture_gamepad.has_value();
        release_actions(result.input_actions);
        m_action_keys.clear();
        cancel_action_touch(&result);
        m_action_touch.reset();
        m_action_touches.clear();
        m_canceled_action_touches.clear();
        m_action_touch_owned = false;
        m_unhide_mouse_buttons.clear();
        m_gamepad_states.clear();
        m_active_gamepad.reset();
        result.clear_analog_input = true;
    }
    if (event.kind == NormalizedHostEventKind::GamepadRemoved) {
        m_gamepad_states.erase(event.input_device);
        if (!m_active_gamepad || *m_active_gamepad == event.input_device) {
            m_active_gamepad.reset();
            result.clear_analog_input = true;
        }
    }
    if (route_pointer_lock(event, context.pointer_locked && !hidden_preview, consumers, result))
        return result;
    const PhysicalActionKey physical_key{event.controller_key, event.scancode, event.input_device};
    bool new_press = false;
    if (semantic_active && event.kind == NormalizedHostEventKind::KeyDown)
        new_press = m_action_keys.try_emplace(physical_key).second && !event.repeat;

    switch (event.kind) {
    case NormalizedHostEventKind::QuitRequested:
        result.lifecycle_actions.emplace_back(RequestQuitHostAction{});
        break;
    case NormalizedHostEventKind::WindowMinimized:
    case NormalizedHostEventKind::EnteredBackground:
        result.lifecycle_actions.emplace_back(SuspendHostAction{});
        break;
    case NormalizedHostEventKind::FocusLost:
        // Ordinary focus changes are input-focus changes, not host lifecycle suspension. Native
        // desktops can emit focus churn during alt-tab, compositor transitions, dialogs, or window
        // manager operations; stopping/restarting the audio device on those edges is both
        // unnecessary and can leave the host suspended if a matching focus edge is not delivered.
        // Minimize/background events remain the authoritative suspension boundary.
        break;
    case NormalizedHostEventKind::WindowRestored:
    case NormalizedHostEventKind::EnteredForeground:
        result.lifecycle_actions.emplace_back(ResumeHostAction{});
        break;
    case NormalizedHostEventKind::FocusGained:
        break;
    case NormalizedHostEventKind::WindowResized:
        result.lifecycle_actions.emplace_back(RefreshHostSurfaceAction{});
        break;
    default:
        break;
    }

    const bool suppress_hidden_interaction = hidden_preview && is_interactive_event(event.kind);
    if (!context.devtools_enabled || !context.devtools_touch_gestures || hidden_preview ||
        event.kind == NormalizedHostEventKind::FocusLost ||
        event.kind == NormalizedHostEventKind::WindowMinimized ||
        event.kind == NormalizedHostEventKind::EnteredBackground ||
        event.kind == NormalizedHostEventKind::WindowResized) {
        m_gesture_touches.clear();
        m_gesture_captured = false;
        m_gesture_eligible = false;
        m_suppress_touch_mouse = false;
    }
    if (context.devtools_enabled && context.devtools_touch_gestures && !hidden_preview &&
        route_devtools_touch(event, result)) {
        release_actions(result.input_actions);
        (void)route_action_touch(event, actions, true, result);
        result.disposition = HostInputDisposition::Consumed;
        result.route_diagnostics.gameplay_event = is_gameplay_event(event.kind);
        result.route_diagnostics.block_reason = HostGameplayInputBlockReason::DevtoolsShortcut;
        m_pointer_valid = false;
        m_active_touches.clear();
        result.pointer_update =
            HostPointerStateUpdate{.reference_position = m_pointer_position, .valid = false};
        return result;
    }
    const bool native_debug_shortcut = context.devtools_enabled &&
                                       event.kind == NormalizedHostEventKind::KeyDown &&
                                       event.key == NormalizedHostKey::F10 && !event.repeat;

    if (native_debug_shortcut) {
        release_actions(result.input_actions);
        cancel_action_touch(&result);
        m_action_touch.reset();
        if (event.shift)
            result.tooling_actions.emplace_back(ResetNativeDebugUiRectToolingAction{});
        else
            result.tooling_actions.emplace_back(ToggleNativeDebugUiToolingAction{});
        result.disposition = HostInputDisposition::Consumed;
    }
    if (semantic_active &&
        (event.kind == NormalizedHostEventKind::KeyDown ||
         event.kind == NormalizedHostEventKind::KeyUp) &&
        (event.key == NormalizedHostKey::F10 || event.controller_key == ControllerKey::F10)) {
        if (event.kind == NormalizedHostEventKind::KeyUp)
            m_action_keys.erase(physical_key);
        result.disposition = HostInputDisposition::Consumed;
        result.route_diagnostics.block_reason = HostGameplayInputBlockReason::DevtoolsShortcut;
        return result;
    }

    if (!native_debug_shortcut && !suppress_hidden_interaction && context.devtools_enabled &&
        consumers.debug) {
        result.route_diagnostics.debug_processed = true;
        result.debug_result = consumers.debug();
    }

    if (result.debug_result.consumed) {
        release_actions(result.input_actions);
        cancel_action_touch(&result);
        m_action_touch.reset();
    }
    if (event.kind == NormalizedHostEventKind::KeyUp) {
        if (const auto it = m_action_keys.find(physical_key); it != m_action_keys.end()) {
            auto state = std::move(it->second);
            m_action_keys.erase(it);
            if (state.held && !std::ranges::any_of(m_action_keys, [&](const auto& entry) {
                    return entry.second.held == state.held;
                })) {
                state.held->pressed = false;
                result.input_actions.push_back(std::move(*state.held));
            }
            if (state.claimed) {
                consume_semantic_action(result);
                return result;
            }
        }
    }
    if (event.kind == NormalizedHostEventKind::KeyDown) {
        const auto it = m_action_keys.find(physical_key);
        if (it != m_action_keys.end() && it->second.claimed) {
            consume_semantic_action(result);
            return result;
        }
    }
    if (event.kind == NormalizedHostEventKind::MouseButtonUp &&
        m_unhide_mouse_buttons.erase(event.mouse_button) != 0) {
        consume_semantic_action(result);
        return result;
    }
    if (semantic_active && actions.capture_gamepad && !native_debug_shortcut &&
        !result.debug_result.consumed) {
        if (event.kind == NormalizedHostEventKind::KeyDown) {
            auto& state = m_action_keys[physical_key];
            state.claimed = true;
            if (new_press && event.key == NormalizedHostKey::SystemBack)
                result.cancel_binding_capture = true;
            else if (new_press &&
                     (*actions.capture_gamepad ? core::is_gamepad_key(event.controller_key)
                                               : core::is_keyboard_key(event.controller_key)))
                result.captured_binding = event.controller_key;
            consume_semantic_action(result);
            return result;
        }
        if (event.kind == NormalizedHostEventKind::MouseWheel) {
            if (!*actions.capture_gamepad && event.wheel_y != 0.0f)
                result.captured_binding = event.wheel_y > 0.0f ? core::DesktopWheelBinding::Up
                                                               : core::DesktopWheelBinding::Down;
            consume_semantic_action(result);
            return result;
        }
    }
    if (semantic_active && !native_debug_shortcut && !result.debug_result.consumed) {
        const bool defer_panel_escape =
            actions.mode == HostActionMode::ModalActivity &&
            event.kind == NormalizedHostEventKind::KeyDown && !event.repeat &&
            ((event.controller_key == ControllerKey::Escape &&
              (context.panel_has_focus || context.display_has_input)) ||
             (event.controller_key == ControllerKey::GamepadEast && context.display_has_input));
        if (event.touch_generated_mouse ||
            (!defer_panel_escape && route_action_key(event, actions, new_press, true, result))) {
            consume_semantic_action(result);
            return result;
        }
        if (actions.mode == HostActionMode::HiddenUi) {
            if (event.kind == NormalizedHostEventKind::MouseButtonDown &&
                m_unhide_mouse_buttons.insert(event.mouse_button).second)
                result.input_actions.push_back({"hide_ui", true, actions.mode});
            (void)route_action_touch(event, actions, false, result);
            if (is_interactive_event(event.kind)) {
                if (event.analog_axis != core::StageControllerAnalogAxis::Unknown) {
                    m_gamepad_states.clear();
                    m_active_gamepad.reset();
                    result.clear_analog_input = true;
                }
                consume_semantic_action(result);
                return result;
            }
        }
        if (actions.mode == HostActionMode::Shell &&
            event.kind == NormalizedHostEventKind::MouseWheel && event.wheel_y != 0.0f) {
            const auto token = event.wheel_y > 0.0f ? core::DesktopWheelBinding::Up
                                                    : core::DesktopWheelBinding::Down;
            if (const auto* action = matching_action(actions, token)) {
                result.input_actions.push_back({action->id, true, actions.mode});
                result.input_actions.push_back({action->id, false, actions.mode});
                consume_semantic_action(result);
                return result;
            }
        }
        // The Shell's legacy keyboard/gamepad navigation must not survive a rebind.
        // Ordinary text input remains available to Shell text fields.
        if (actions.mode == HostActionMode::Shell &&
            (event.kind == NormalizedHostEventKind::KeyDown ||
             event.kind == NormalizedHostEventKind::KeyUp)) {
            const auto key = event.controller_key;
            const bool navigation = key == ControllerKey::Enter || key == ControllerKey::Escape ||
                                    key == ControllerKey::Tab || key == ControllerKey::Up ||
                                    key == ControllerKey::Down || key == ControllerKey::Left ||
                                    key == ControllerKey::Right || core::is_gamepad_key(key);
            if (navigation) {
                if (event.kind == NormalizedHostEventKind::KeyDown)
                    m_action_keys[physical_key].claimed = true;
                consume_semantic_action(result);
                return result;
            }
        }
    }
    // Keep ActiveText's tap/interactive-object path, but cancel its UI press
    // before a gesture crosses the tap threshold. RmlUi must not also click.
    const bool touch_event = event.kind == NormalizedHostEventKind::TouchDown ||
                             event.kind == NormalizedHostEventKind::TouchMotion ||
                             event.kind == NormalizedHostEventKind::TouchUp ||
                             event.kind == NormalizedHostEventKind::TouchCanceled;
    if (m_action_touch && m_action_touch->ui_observed && touch_event) {
        const auto& down = m_action_touch->down;
        if (event.kind == NormalizedHostEventKind::TouchDown && event.touch_id != down.touch_id) {
            cancel_action_touch(&result);
            m_canceled_action_touches.insert(event.touch_id);
            m_action_touch.reset();
        } else if (event.touch_id == down.touch_id &&
                   (event.kind == NormalizedHostEventKind::TouchMotion ||
                    event.kind == NormalizedHostEventKind::TouchUp)) {
            const float dx = event.host_position.x - down.host_position.x;
            const float dy = event.host_position.y - down.host_position.y;
            constexpr float tap_radius = 12.0f;
            if (!event.has_host_position || dx * dx + dy * dy > tap_radius * tap_radius)
                cancel_action_touch(&result);
        }
    }
    const bool canceled_action_touch =
        touch_event && m_canceled_action_touches.contains(event.touch_id);
    if (!native_debug_shortcut && !suppress_hidden_interaction && !result.debug_result.consumed &&
        !canceled_action_touch && consumers.runtime_ui) {
        result.route_diagnostics.runtime_ui_processed = true;
        result.runtime_ui_result = consumers.runtime_ui();
        if (result.runtime_ui_result.focus_handoff) {
            auto released = clear_held_actions(true);
            for (auto& action : released)
                if (std::ranges::find(result.input_actions, action) == result.input_actions.end())
                    result.input_actions.push_back(std::move(action));
            m_gamepad_states.clear();
            m_active_gamepad.reset();
            result.clear_analog_input = true;
        }
        if (result.runtime_ui_result.panel_consumed_key &&
            event.kind == NormalizedHostEventKind::KeyDown) {
            m_action_keys[physical_key].claimed = true;
        }
        append_shell_command_actions(result.runtime_ui_result.shell_commands,
                                     result.tooling_actions);
    }

    std::optional<Vec2> projected_pointer;
    if (event.has_host_position && !suppress_hidden_interaction)
        projected_pointer = project_pointer(event, context);

    if (invalidates_pointer(event.kind) ||
        (suppress_hidden_interaction && is_pointer_event(event.kind))) {
        m_pointer_valid = false;
        m_active_touches.clear();
        result.pointer_update =
            HostPointerStateUpdate{.reference_position = m_pointer_position, .valid = false};
    } else if (is_pointer_event(event.kind) && event.kind != NormalizedHostEventKind::PointerLeft) {
        if (projected_pointer) {
            m_pointer_position = *projected_pointer;
            m_pointer_valid = true;
        } else {
            m_pointer_valid = false;
            if (event.has_host_position && !context.presentation)
                append_invalid_presentation_diagnostic(result);
        }

        if (event.kind == NormalizedHostEventKind::TouchDown && projected_pointer)
            m_active_touches.insert(event.touch_id);
        if (event.kind == NormalizedHostEventKind::TouchUp ||
            event.kind == NormalizedHostEventKind::TouchCanceled) {
            m_active_touches.erase(event.touch_id);
            if (m_active_touches.empty())
                m_pointer_valid = false;
        }
        result.pointer_update = HostPointerStateUpdate{.reference_position = m_pointer_position,
                                                       .valid = m_pointer_valid};
    }

    const bool secondary_panel_touch = context.panel_capture_pointer && touch_event &&
                                       event.touch_id != *context.panel_capture_pointer;
    const bool display_key = result.runtime_ui_result.display_key;
    const bool ui_hard_claimed = result.runtime_ui_result.scrollable_pointer_target ||
                                 result.runtime_ui_result.display_pointer ||
                                 !result.runtime_ui_result.runtime_inputs.empty() ||
                                 !result.runtime_ui_result.shell_commands.empty();
    const bool ui_claimed = result.runtime_ui_result.consumed ||
                            result.runtime_ui_result.panel_consumed_key || secondary_panel_touch ||
                            ui_hard_claimed;
    const bool policy_blocked = hidden_preview || native_debug_shortcut ||
                                result.debug_result.consumed ||
                                (event.has_host_position && !projected_pointer) ||
                                // A focused display was admitted past its own Layout's block.
                                (context.layout_admission.gameplay ==
                                     presentation::GameplayInputDisposition::BlockedByLayout &&
                                 !display_key);
    const bool action_blocked = policy_blocked || ui_claimed;
    const bool ui_tap = result.runtime_ui_result.consumed || result.runtime_ui_result.wants_pointer;
    const bool touch_owned = route_action_touch(
        event, actions, policy_blocked || ui_hard_claimed || context.effective_pause.paused, result,
        ui_tap, !ui_tap || result.runtime_ui_result.active_text_pointer_target);
    bool semantic_claimed = touch_owned;
    if (semantic_active && !action_blocked) {
        const bool controller_context = actions.mode == HostActionMode::ModalActivity ||
                                        actions.mode == HostActionMode::Exploration;
        if ((!context.effective_pause.paused || controller_context || display_key) &&
            !result.runtime_ui_result.wants_keyboard &&
            route_action_key(event, actions, new_press, false, result, display_key))
            semantic_claimed = true;
        if (!context.effective_pause.paused && event.kind == NormalizedHostEventKind::MouseWheel &&
            event.wheel_y != 0.0f) {
            const auto token = event.wheel_y > 0.0f ? core::DesktopWheelBinding::Up
                                                    : core::DesktopWheelBinding::Down;
            if (const auto* action = matching_action(actions, token)) {
                result.input_actions.push_back({action->id, true, actions.mode});
                semantic_claimed = true;
            }
        }
    }

    if (semantic_claimed) {
        consume_semantic_action(result);
    } else if (result.route_diagnostics.gameplay_event) {
        auto& diagnostics = result.route_diagnostics;
        if (hidden_preview) {
            diagnostics.block_reason = HostGameplayInputBlockReason::HiddenPreview;
        } else if (native_debug_shortcut) {
            diagnostics.block_reason = HostGameplayInputBlockReason::DevtoolsShortcut;
        } else if (result.debug_result.consumed) {
            diagnostics.block_reason = HostGameplayInputBlockReason::DebugOverlay;
        } else if (result.runtime_ui_result.consumed || display_key ||
                   result.runtime_ui_result.panel_consumed_key || secondary_panel_touch ||
                   (semantic_active && ui_claimed)) {
            diagnostics.block_reason = HostGameplayInputBlockReason::RuntimeUi;
        } else if (is_pointer_event(event.kind) && event.has_host_position && !projected_pointer) {
            diagnostics.block_reason = HostGameplayInputBlockReason::OutsidePresentation;
        } else if (actions.mode == HostActionMode::Shell ||
                   context.layout_admission.gameplay ==
                       presentation::GameplayInputDisposition::BlockedByLayout) {
            diagnostics.block_reason = HostGameplayInputBlockReason::MountedLayout;
        } else if (context.effective_pause.paused) {
            diagnostics.block_reason = HostGameplayInputBlockReason::EffectivePause;
        } else {
            diagnostics.gameplay_admitted = true;
        }
        diagnostics.controller_input_admitted =
            (diagnostics.gameplay_admitted || (display_key && !policy_blocked) ||
             diagnostics.block_reason == HostGameplayInputBlockReason::EffectivePause) &&
            !(context.devtools_enabled && event.controller_key == core::StageControllerKey::F10) &&
            !result.runtime_ui_result.panel_consumed_key && !secondary_panel_touch &&
            !(is_pointer_event(event.kind) ? result.runtime_ui_result.wants_pointer
                                           : result.runtime_ui_result.wants_keyboard);

        if (event.analog_axis != core::StageControllerAnalogAxis::Unknown) {
            if (diagnostics.controller_input_admitted) {
                auto& state = m_gamepad_states[event.input_device];
                state.set(event.analog_axis, event.analog_value);
                if (state.is_axis_active(event.analog_axis)) {
                    m_active_gamepad = event.input_device;
                    result.analog_update = state;
                } else if (m_active_gamepad && *m_active_gamepad == event.input_device) {
                    result.analog_update = state;
                }
            } else {
                m_gamepad_states.clear();
                m_active_gamepad.reset();
                result.clear_analog_input = true;
            }
        } else if (diagnostics.controller_input_admitted &&
                   event.kind == NormalizedHostEventKind::KeyDown &&
                   core::is_gamepad_key(event.controller_key) &&
                   (!m_active_gamepad || *m_active_gamepad != event.input_device)) {
            m_active_gamepad = event.input_device;
            const auto found = m_gamepad_states.find(event.input_device);
            result.analog_update = found != m_gamepad_states.end()
                                       ? found->second
                                       : core::StageControllerAnalogState{};
        }

        if (!diagnostics.gameplay_admitted) {
            result.disposition = HostInputDisposition::Consumed;
        } else if (event.proposed_runtime_input) {
            result.runtime_inputs.push_back(event.proposed_runtime_input);
            result.disposition = HostInputDisposition::Consumed;
        } else if ((event.kind == NormalizedHostEventKind::MouseButtonDown &&
                    event.mouse_button == SDL_BUTTON_LEFT) ||
                   (event.kind == NormalizedHostEventKind::TouchDown &&
                    actions.mode != HostActionMode::VN) ||
                   (context.cinematic_active && event.kind == NormalizedHostEventKind::KeyDown &&
                    !event.repeat &&
                    (event.controller_key == core::StageControllerKey::Space ||
                     event.controller_key == core::StageControllerKey::Enter))) {
            // A primary gameplay press (or fresh Space/Enter during a cinematic) first gets a
            // chance to complete the current skippable presentation. The engine only consumes it
            // when an operation is actually active.
            result.tooling_actions.emplace_back(FastForwardPresentationToolingAction{});
        }
    }

    if (!result.runtime_ui_result.runtime_inputs.empty()) {
        const bool gameplay_eligible =
            context.layout_admission.gameplay == presentation::GameplayInputDisposition::Eligible &&
            !context.effective_pause.paused;
        const bool history_screen = actions.mode == HostActionMode::Shell &&
                                    (context.shell_screen == core::RuntimeShellScreen::Pause ||
                                     context.shell_screen == core::RuntimeShellScreen::TextLog);
        const bool suppressed =
            append_admitted_ui_inputs(result.runtime_ui_result.runtime_inputs, gameplay_eligible,
                                      history_screen, context.shell_screen, result.runtime_inputs);
        if (suppressed) {
            result.diagnostics.push_back(
                {.code = context.effective_pause.paused
                             ? "host.input.runtime_ui_input_paused"
                             : "host.input.runtime_ui_input_blocked_by_layout",
                 .message =
                     context.effective_pause.paused
                         ? "RuntimeUI gameplay input was suppressed while gameplay is paused"
                         : "RuntimeUI gameplay input was suppressed by mounted Layout policy"});
        }
        result.disposition = HostInputDisposition::Consumed;
    }

    if (!semantic_active && !hidden_preview && event.kind == NormalizedHostEventKind::KeyDown &&
        (event.key == NormalizedHostKey::Escape || event.key == NormalizedHostKey::SystemBack) &&
        !event.repeat && !result.debug_result.consumed && !result.runtime_ui_result.consumed) {
        result.tooling_actions.emplace_back(RouteSystemEscapeAction{});
        if (context.escape_dismissal)
            result.tooling_actions.emplace_back(
                DismissLayoutEscapeAction{.dismissal = *context.escape_dismissal});
        result.tooling_actions.emplace_back(
            RequestQuitFallbackAction{.admitted = result.route_diagnostics.gameplay_admitted});
        result.disposition = HostInputDisposition::Consumed;
    }

    if (!result.lifecycle_actions.empty() || !result.tooling_actions.empty() ||
        result.debug_result.consumed || result.runtime_ui_result.consumed) {
        result.disposition = HostInputDisposition::Consumed;
    }

    return result;
}

bool HostInputRouter::route_pointer_lock(const NormalizedHostEvent& event, bool locked,
                                         const HostInputConsumers& consumers,
                                         HostInputRouteResult& result)
{
    using Kind = NormalizedHostEventKind;
    // Gamepad East and Android Back share NormalizedHostKey::Escape but not this key.
    if (event.controller_key == ControllerKey::Escape &&
        (event.kind == Kind::KeyDown || event.kind == Kind::KeyUp)) {
        const PhysicalActionKey key{event.controller_key, event.scancode, event.input_device};
        const bool fresh = event.kind == Kind::KeyDown && !event.repeat;
        if (fresh)
            m_unlock_key.reset();
        if (fresh && locked) {
            m_unlock_key = key;
            result.release_pointer_lock = true;
        }
        if (m_unlock_key != key)
            return false;
        if (event.kind == Kind::KeyUp)
            m_unlock_key.reset();
        consume_semantic_action(result);
        return true;
    }

    if (event.touch_generated_mouse)
        return false;
    const bool down = event.kind == Kind::MouseButtonDown;
    const bool up = event.kind == Kind::MouseButtonUp;
    // A press made under the lock must not release as a click on whatever is there afterwards.
    const bool locked_press = (down || up) && m_locked_mouse_buttons.erase(event.mouse_button) != 0;
    if (!locked) {
        const bool leftover = event.relative_only && (down || event.kind == Kind::MouseMotion ||
                                                      event.kind == Kind::MouseWheel);
        // The platform can let go later than the owner, or queue input before its notice.
        if (leftover && down)
            m_locked_mouse_buttons.insert(event.mouse_button);
        if (!leftover && !(up && locked_press))
            return false;
        consume_semantic_action(result);
        return true;
    }
    if (!down && !up && event.kind != Kind::MouseMotion && event.kind != Kind::MouseWheel)
        return false;
    if (down)
        m_locked_mouse_buttons.insert(event.mouse_button);
    if (up) {
        // DevTools saw a press made before the lock and would otherwise keep the button held.
        if (consumers.debug)
            (void)consumers.debug();
        if (m_unhide_mouse_buttons.erase(event.mouse_button) != 0) {
            consume_semantic_action(result);
            return true;
        }
    }
    result.locked_pointer = true;
    result.route_diagnostics.controller_input_admitted = true;
    result.disposition = HostInputDisposition::Consumed;
    return true;
}

void HostInputRouter::release_actions(std::vector<HostInputActionEvent>& events)
{
    for (auto& [key, state] : m_action_keys) {
        if (!state.held)
            continue;
        auto released = std::move(*state.held);
        state.held.reset();
        released.pressed = false;
        if (std::ranges::find(events, released) == events.end())
            events.push_back(std::move(released));
    }
}

std::vector<HostInputActionEvent> HostInputRouter::clear_held_actions(bool claim_keys)
{
    std::vector<HostInputActionEvent> events;
    for (auto& [key, state] : m_action_keys) {
        (void)key;
        if (!state.held)
            continue;
        auto released = std::move(*state.held);
        state.held.reset();
        released.pressed = false;
        if (std::ranges::find(events, released) == events.end())
            events.push_back(std::move(released));
        if (claim_keys)
            state.claimed = true;
    }
    cancel_action_touch();
    m_action_touch.reset();
    return events;
}

std::vector<HostInputActionEvent>
HostInputRouter::synchronize_actions(const HostActionRoutingContext& context)
{
    std::vector<HostInputActionEvent> events;
    static const core::InputBindingOverrides no_bindings;
    const auto& bindings =
        context.settings ? context.settings->preferences().input_bindings : no_bindings;
    const bool touch_enabled = has_touch_actions(context);
    const bool mode_or_gen_changed =
        context.mode != m_action_mode || context.generation != m_action_generation;
    if (mode_or_gen_changed || bindings != m_action_bindings ||
        touch_enabled != m_touch_actions_enabled || context.capture_gamepad != m_capture_gamepad) {
        release_actions(events);
        cancel_action_touch();
        m_action_touch.reset();
        m_action_mode = context.mode;
        m_action_generation = context.generation;
        m_action_bindings = bindings;
        m_touch_actions_enabled = touch_enabled;
        m_capture_gamepad = context.capture_gamepad;
        if (mode_or_gen_changed) {
            m_gamepad_states.clear();
            m_active_gamepad.reset();
        }
    }
    return events;
}

bool HostInputRouter::route_action_key(const NormalizedHostEvent& event,
                                       const HostActionRoutingContext& context, bool new_press,
                                       bool priority, HostInputRouteResult& result,
                                       bool controllers_only)
{
    if (event.kind != NormalizedHostEventKind::KeyDown)
        return false;
    std::string_view id;
    if (context.mode == HostActionMode::HiddenUi)
        id = "hide_ui";
    else if (event.key == NormalizedHostKey::SystemBack)
        id = context.mode == HostActionMode::Shell || context.mode == HostActionMode::ModalActivity
                 ? "cancel"
                 : "pause_menu";
    else if (event.controller_key != ControllerKey::Unknown) {
        if (const auto* action = controllers_only
                                     ? matching_action(context, event.controller_key,
                                                       core::InputActionContext::Controller)
                                     : matching_action(context, event.controller_key))
            id = action->id;
    }
    const bool priority_action =
        context.mode == HostActionMode::HiddenUi || event.key == NormalizedHostKey::SystemBack ||
        context.mode == HostActionMode::Shell || context.mode == HostActionMode::ModalActivity;
    if (id.empty() || priority != priority_action)
        return false;
    const PhysicalActionKey physical_key{event.controller_key, event.scancode, event.input_device};
    auto& state = m_action_keys[physical_key];
    // An unclaimed key from the previous context cannot become a new press.
    if (!new_press)
        return false;
    const HostInputActionEvent pressed{std::string(id), true, context.mode};
    if (!std::ranges::any_of(m_action_keys,
                             [&](const auto& entry) { return entry.second.held == pressed; }))
        result.input_actions.push_back(pressed);
    state.claimed = true;
    state.held = pressed;
    return true;
}

void HostInputRouter::cancel_action_touch(HostInputRouteResult* result)
{
    if (!m_action_touch || !m_action_touch->ui_observed || m_action_touch->ui_canceled)
        return;
    auto canceled = m_action_touch->down;
    canceled.kind = NormalizedHostEventKind::TouchCanceled;
    m_action_touch->ui_canceled = true;
    m_canceled_action_touches.insert(canceled.touch_id);
    if (result && !result->canceled_touch)
        result->canceled_touch = canceled;
    else if (!result || result->canceled_touch->touch_id != canceled.touch_id)
        m_pending_action_touch_cancel = canceled;
}

bool HostInputRouter::route_action_touch(const NormalizedHostEvent& event,
                                         const HostActionRoutingContext& context, bool blocked,
                                         HostInputRouteResult& result, bool ui_tap,
                                         bool allow_swipe)
{
    using Kind = NormalizedHostEventKind;
    if (event.kind == Kind::TouchDown) {
        if (context.mode == HostActionMode::Inactive && !m_action_touch_owned)
            return false;
        if (!m_action_touches.insert(event.touch_id).second)
            return m_action_touch_owned;
        if (m_action_touches.size() == 1) {
            m_action_touch_owned = has_touch_actions(context);
            if (m_action_touch_owned && !blocked && event.has_host_position)
                m_action_touch =
                    ActionTouch{.down = event,
                                .ui_tap = ui_tap,
                                .allow_swipe = allow_swipe,
                                .ui_observed = result.route_diagnostics.runtime_ui_processed};
        } else {
            cancel_action_touch(&result);
            m_action_touch.reset();
        }
        return m_action_touch_owned;
    }
    if (event.kind != Kind::TouchUp && event.kind != Kind::TouchCanceled &&
        event.kind != Kind::TouchMotion)
        return false;
    if (!m_action_touches.contains(event.touch_id))
        return false;
    const bool owned = m_action_touch_owned;
    if (blocked || !event.has_host_position || event.kind == Kind::TouchCanceled) {
        if (event.kind == Kind::TouchMotion || !result.route_diagnostics.runtime_ui_processed)
            cancel_action_touch(&result);
        m_action_touch.reset();
    }
    if (m_action_touch) {
        const float dx = event.host_position.x - m_action_touch->down.host_position.x;
        const float dy = event.host_position.y - m_action_touch->down.host_position.y;
        const float distance_squared = dx * dx + dy * dy;
        m_action_touch->maximum_distance_squared =
            std::max(distance_squared, m_action_touch->maximum_distance_squared);
        if (event.kind == Kind::TouchUp) {
            constexpr float tap_radius = 12.0f;
            constexpr float swipe_distance = 48.0f;
            constexpr float dominance = 1.25f;
            const bool tap = m_action_touch->maximum_distance_squared <= tap_radius * tap_radius;
            std::string_view id;
            if (context.mode == HostActionMode::HiddenUi && tap)
                id = "hide_ui";
            else if (context.mode == HostActionMode::VN && tap && !m_action_touch->ui_tap &&
                     !ui_tap)
                id = "continue";
            else if (context.mode == HostActionMode::VN && m_action_touch->allow_swipe &&
                     std::abs(dx) >= swipe_distance && std::abs(dx) >= dominance * std::abs(dy))
                id = dx < 0 ? "rollback" : "rollforward";
            else if (context.mode == HostActionMode::VN && m_action_touch->allow_swipe &&
                     std::abs(dy) >= swipe_distance && std::abs(dy) >= dominance * std::abs(dx))
                id = dy < 0 ? "hide_ui" : "text_log";
            if (!id.empty())
                result.input_actions.push_back({std::string(id), true, context.mode});
            m_action_touch.reset();
        }
    }
    if (event.kind == Kind::TouchUp || event.kind == Kind::TouchCanceled) {
        m_action_touches.erase(event.touch_id);
        m_canceled_action_touches.erase(event.touch_id);
        if (m_action_touches.empty()) {
            m_action_touch_owned = false;
            m_action_touch.reset();
        }
    }
    return owned;
}

bool HostInputRouter::advance_devtools_touch_hold(std::uint64_t now_ms) noexcept
{
    if (!m_gesture_captured || !m_gesture_eligible || m_gesture_reset_fired ||
        m_gesture_touches.size() != 2 || now_ms < m_gesture_started_ms ||
        now_ms - m_gesture_started_ms < 3000)
        return false;
    m_gesture_reset_fired = true;
    return true;
}

bool HostInputRouter::route_devtools_touch(const NormalizedHostEvent& event,
                                           HostInputRouteResult& result)
{
    if (event.touch_generated_mouse && (m_suppress_touch_mouse || m_gesture_captured)) {
        if (event.kind == NormalizedHostEventKind::MouseButtonUp && m_gesture_touches.empty())
            m_suppress_touch_mouse = false;
        return true;
    }
    const bool down = event.kind == NormalizedHostEventKind::TouchDown;
    const bool up = event.kind == NormalizedHostEventKind::TouchUp;
    const bool canceled = event.kind == NormalizedHostEventKind::TouchCanceled;
    const bool motion = event.kind == NormalizedHostEventKind::TouchMotion;
    if (!down && !up && !canceled && !motion)
        return false;

    auto touch =
        std::find_if(m_gesture_touches.begin(), m_gesture_touches.end(),
                     [&event](const auto& value) { return value.down.touch_id == event.touch_id; });
    if (down && touch == m_gesture_touches.end()) {
        if (m_gesture_touches.empty()) {
            m_gesture_eligible = event.has_host_position;
            m_gesture_reset_fired = false;
            m_suppress_touch_mouse = false;
        } else if (!m_gesture_captured && m_gesture_touches.size() == 1) {
            const auto& first = m_gesture_touches.front();
            m_gesture_eligible = m_gesture_eligible && !first.moved && event.has_host_position &&
                                 event.timestamp_ms >= first.down.timestamp_ms &&
                                 event.timestamp_ms - first.down.timestamp_ms <= 200;
            if (m_gesture_eligible) {
                m_gesture_captured = true;
                m_suppress_touch_mouse = true;
                m_gesture_started_ms = event.timestamp_ms;
                result.canceled_touch = first.down;
                result.canceled_touch->kind = NormalizedHostEventKind::TouchCanceled;
            }
        } else {
            m_gesture_eligible = false;
        }
        m_gesture_touches.push_back({.down = event});
        return m_gesture_captured;
    }
    if (touch == m_gesture_touches.end())
        return m_gesture_captured;
    const float dx = event.host_position.x - touch->down.host_position.x;
    const float dy = event.host_position.y - touch->down.host_position.y;
    if (!event.has_host_position || dx * dx + dy * dy > 12.0f * 12.0f) {
        touch->moved = true;
        m_gesture_eligible = false;
    }
    if (canceled)
        m_gesture_eligible = false;
    if (advance_devtools_touch_hold(event.timestamp_ms))
        result.tooling_actions.emplace_back(ResetAndShowNativeDebugUiToolingAction{});
    const bool consumed = m_gesture_captured;
    if (up || canceled) {
        if (up && m_gesture_captured && m_gesture_eligible && !m_gesture_reset_fired &&
            m_gesture_touches.size() == 2 && event.timestamp_ms >= m_gesture_started_ms &&
            event.timestamp_ms - m_gesture_started_ms >= 1000)
            result.tooling_actions.emplace_back(ToggleNativeDebugUiToolingAction{});
        m_gesture_eligible = false;
        m_gesture_touches.erase(touch);
        if (m_gesture_touches.empty())
            m_gesture_captured = false;
    }
    return consumed;
}

void HostInputRouter::reset() noexcept
{
    m_action_mode = HostActionMode::Inactive;
    m_action_generation = 0;
    m_action_bindings.clear();
    m_touch_actions_enabled = false;
    m_capture_gamepad.reset();
    m_action_keys.clear();
    m_unhide_mouse_buttons.clear();
    m_action_touches.clear();
    m_action_touch.reset();
    m_pending_action_touch_cancel.reset();
    m_canceled_action_touches.clear();
    m_action_touch_owned = false;
    m_gesture_touches.clear();
    m_gesture_captured = false;
    m_gesture_eligible = false;
    m_suppress_touch_mouse = false;
    m_pointer_position = {};
    m_pointer_valid = false;
    m_unlock_key.reset();
    m_locked_mouse_buttons.clear();
    m_active_touches.clear();
    m_gamepad_states.clear();
    m_active_gamepad.reset();
}

std::optional<Vec2> HostInputRouter::project_pointer(const NormalizedHostEvent& event,
                                                     const HostInputRoutingContext& context) const
{
    if (!event.has_host_position || !context.presentation)
        return std::nullopt;
    const PresentationTransform transform{*context.presentation};
    const auto normalized = transform.host_logical_to_normalized_game_viewport(event.host_position);
    if (!normalized)
        return std::nullopt;
    return transform.normalized_game_viewport_to_reference(*normalized);
}

} // namespace noveltea::host
