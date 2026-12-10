#include "host/host_input_router.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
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
        normalized.scancode = static_cast<std::int32_t>(event.key.scancode);
        normalized.repeat = event.key.repeat;
        normalized.shift = (event.key.mod & SDL_KMOD_SHIFT) != 0;
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        // The standard East/Back gamepad action shares Escape's shell-stack routing.
        normalized.controller_key = gamepad_controller_key(event.gbutton.button);
        if (normalized.controller_key != ControllerKey::Unknown) {
            normalized.kind = event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN
                                  ? NormalizedHostEventKind::KeyDown
                                  : NormalizedHostEventKind::KeyUp;
        }
        if (event.gbutton.button == SDL_GAMEPAD_BUTTON_EAST)
            normalized.key = NormalizedHostKey::Escape;
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        // SDL exposes analog triggers as axes. Normalize them to digital held
        // state at the midpoint; the controller router handles edge deduplication.
        if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ||
            event.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) {
            normalized.controller_key = event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER
                                            ? ControllerKey::GamepadL2
                                            : ControllerKey::GamepadR2;
            normalized.kind = event.gaxis.value >= 16384 ? NormalizedHostEventKind::KeyDown
                                                         : NormalizedHostEventKind::KeyUp;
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

    const bool hidden_preview = context.mode == HostInputMode::Preview && !context.preview_visible;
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
        if (event.shift)
            result.tooling_actions.emplace_back(ResetNativeDebugUiRectToolingAction{});
        else
            result.tooling_actions.emplace_back(ToggleNativeDebugUiToolingAction{});
        result.disposition = HostInputDisposition::Consumed;
    }

    if (!native_debug_shortcut && !suppress_hidden_interaction && context.devtools_enabled &&
        consumers.debug) {
        result.route_diagnostics.debug_processed = true;
        result.debug_result = consumers.debug();
    }
    if (!native_debug_shortcut && !suppress_hidden_interaction && !result.debug_result.consumed &&
        consumers.runtime_ui) {
        result.route_diagnostics.runtime_ui_processed = true;
        result.runtime_ui_result = consumers.runtime_ui();
        for (const auto& command : result.runtime_ui_result.shell_commands) {
            result.tooling_actions.emplace_back(
                RuntimeShellCommandToolingAction{.command = command});
        }
    }

    result.route_diagnostics.gameplay_event = is_gameplay_event(event.kind);
    result.route_diagnostics.governing_layout = context.layout_admission.governing_instance;
    result.route_diagnostics.governing_layout_mode = context.layout_admission.governing_mode;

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

    if (result.route_diagnostics.gameplay_event) {
        auto& diagnostics = result.route_diagnostics;
        if (hidden_preview) {
            diagnostics.block_reason = HostGameplayInputBlockReason::HiddenPreview;
        } else if (native_debug_shortcut) {
            diagnostics.block_reason = HostGameplayInputBlockReason::DevtoolsShortcut;
        } else if (result.debug_result.consumed) {
            diagnostics.block_reason = HostGameplayInputBlockReason::DebugOverlay;
        } else if (result.runtime_ui_result.consumed) {
            diagnostics.block_reason = HostGameplayInputBlockReason::RuntimeUi;
        } else if (is_pointer_event(event.kind) && event.has_host_position && !projected_pointer) {
            diagnostics.block_reason = HostGameplayInputBlockReason::OutsidePresentation;
        } else if (context.layout_admission.gameplay ==
                   presentation::GameplayInputDisposition::BlockedByLayout) {
            diagnostics.block_reason = HostGameplayInputBlockReason::MountedLayout;
        } else if (context.effective_pause.paused) {
            diagnostics.block_reason = HostGameplayInputBlockReason::EffectivePause;
        } else {
            diagnostics.gameplay_admitted = true;
        }
        diagnostics.controller_input_admitted =
            (diagnostics.gameplay_admitted ||
             diagnostics.block_reason == HostGameplayInputBlockReason::EffectivePause) &&
            !(context.devtools_enabled && event.controller_key == core::StageControllerKey::F10) &&
            !(is_pointer_event(event.kind) ? result.runtime_ui_result.wants_pointer
                                           : result.runtime_ui_result.wants_keyboard);

        if (!diagnostics.gameplay_admitted) {
            result.disposition = HostInputDisposition::Consumed;
        } else if (event.proposed_runtime_input) {
            result.runtime_inputs.push_back(*event.proposed_runtime_input);
            result.disposition = HostInputDisposition::Consumed;
        } else if ((event.kind == NormalizedHostEventKind::MouseButtonDown &&
                    event.mouse_button == SDL_BUTTON_LEFT) ||
                   event.kind == NormalizedHostEventKind::TouchDown) {
            // A primary gameplay press first gets a chance to complete the current skippable
            // presentation. The engine only consumes it when an operation is actually active.
            result.tooling_actions.emplace_back(FastForwardPresentationToolingAction{});
        }
    }

    if (!result.runtime_ui_result.runtime_inputs.empty()) {
        if (context.layout_admission.gameplay == presentation::GameplayInputDisposition::Eligible &&
            !context.effective_pause.paused) {
            result.runtime_inputs.insert(result.runtime_inputs.end(),
                                         result.runtime_ui_result.runtime_inputs.begin(),
                                         result.runtime_ui_result.runtime_inputs.end());
        } else {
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

    if (!hidden_preview && event.kind == NormalizedHostEventKind::KeyDown &&
        event.key == NormalizedHostKey::Escape && !event.repeat && !result.debug_result.consumed) {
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
    m_gesture_touches.clear();
    m_gesture_captured = false;
    m_gesture_eligible = false;
    m_suppress_touch_mouse = false;
    m_pointer_position = {};
    m_pointer_valid = false;
    m_active_touches.clear();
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
