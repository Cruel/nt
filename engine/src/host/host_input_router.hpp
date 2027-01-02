#pragma once

#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/gameplay_pause.hpp"
#include "noveltea/core/input_actions.hpp"
#include "noveltea/core/runtime_shell_screen.hpp"
#include "noveltea/core/runtime_user_settings.hpp"
#include "noveltea/core/stage_controller_input.hpp"
#include "noveltea/presentation/runtime_layout_input_policy.hpp"
#include "noveltea/surface.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

union SDL_Event;

namespace noveltea::core {
struct RuntimeInputMessage;
struct RuntimeShellCommand;
} // namespace noveltea::core

namespace noveltea::host {

class HostRuntimeInputSlot final {
public:
    HostRuntimeInputSlot() noexcept;
    HostRuntimeInputSlot(std::nullopt_t) noexcept;
    HostRuntimeInputSlot(core::RuntimeInputMessage input);
    ~HostRuntimeInputSlot();
    HostRuntimeInputSlot(const HostRuntimeInputSlot&);
    HostRuntimeInputSlot& operator=(const HostRuntimeInputSlot&);
    HostRuntimeInputSlot(HostRuntimeInputSlot&&) noexcept;
    HostRuntimeInputSlot& operator=(HostRuntimeInputSlot&&) noexcept;

    [[nodiscard]] explicit operator bool() const noexcept { return static_cast<bool>(m_value); }
    [[nodiscard]] bool has_value() const noexcept { return static_cast<bool>(m_value); }
    void reset() noexcept;
    [[nodiscard]] const core::RuntimeInputMessage* get() const noexcept { return m_value.get(); }
    [[nodiscard]] const core::RuntimeInputMessage& operator*() const noexcept { return *m_value; }

private:
    std::unique_ptr<core::RuntimeInputMessage> m_value;
};

class HostRuntimeInputBatch final {
public:
    HostRuntimeInputBatch() noexcept;
    HostRuntimeInputBatch(std::vector<core::RuntimeInputMessage> items);
    ~HostRuntimeInputBatch();
    HostRuntimeInputBatch(const HostRuntimeInputBatch&);
    HostRuntimeInputBatch& operator=(const HostRuntimeInputBatch&);
    HostRuntimeInputBatch(HostRuntimeInputBatch&&) noexcept;
    HostRuntimeInputBatch& operator=(HostRuntimeInputBatch&&) noexcept;

    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] std::size_t size() const noexcept;
    void clear() noexcept;

    void push_back(const HostRuntimeInputSlot& slot);
    void push_back(core::RuntimeInputMessage input);
    template<class Msg = core::RuntimeInputMessage, class... Args> void emplace_back(Args&&... args)
    {
        push_back(Msg(std::forward<Args>(args)...));
    }

    [[nodiscard]] core::RuntimeInputMessage* begin() noexcept;
    [[nodiscard]] core::RuntimeInputMessage* end() noexcept;
    [[nodiscard]] const core::RuntimeInputMessage* begin() const noexcept;
    [[nodiscard]] const core::RuntimeInputMessage* end() const noexcept;
    [[nodiscard]] core::RuntimeInputMessage& front() noexcept;
    [[nodiscard]] const core::RuntimeInputMessage& front() const noexcept;
    [[nodiscard]] core::RuntimeInputMessage& back() noexcept;
    [[nodiscard]] const core::RuntimeInputMessage& back() const noexcept;
    [[nodiscard]] core::RuntimeInputMessage& operator[](std::size_t index) noexcept;
    [[nodiscard]] const core::RuntimeInputMessage& operator[](std::size_t index) const noexcept;

private:
    std::unique_ptr<std::vector<core::RuntimeInputMessage>> m_items;
};

class HostShellCommandSlot final {
public:
    HostShellCommandSlot();
    HostShellCommandSlot(core::RuntimeShellCommand command);
    ~HostShellCommandSlot();
    HostShellCommandSlot(const HostShellCommandSlot&);
    HostShellCommandSlot& operator=(const HostShellCommandSlot&);
    HostShellCommandSlot(HostShellCommandSlot&&) noexcept;
    HostShellCommandSlot& operator=(HostShellCommandSlot&&) noexcept;

    [[nodiscard]] const core::RuntimeShellCommand& value() const noexcept;
    [[nodiscard]] operator const core::RuntimeShellCommand&() const noexcept { return value(); }

private:
    std::unique_ptr<core::RuntimeShellCommand> m_value;
};

class HostShellCommandBatch final {
public:
    HostShellCommandBatch() noexcept;
    HostShellCommandBatch(std::vector<core::RuntimeShellCommand> items);
    ~HostShellCommandBatch();
    HostShellCommandBatch(const HostShellCommandBatch&);
    HostShellCommandBatch& operator=(const HostShellCommandBatch&);
    HostShellCommandBatch(HostShellCommandBatch&&) noexcept;
    HostShellCommandBatch& operator=(HostShellCommandBatch&&) noexcept;

    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] std::size_t size() const noexcept;
    void clear() noexcept;

    void push_back(core::RuntimeShellCommand command);
    template<class Cmd = core::RuntimeShellCommand, class... Args> void emplace_back(Args&&... args)
    {
        push_back(Cmd(std::forward<Args>(args)...));
    }

    [[nodiscard]] const core::RuntimeShellCommand* begin() const noexcept;
    [[nodiscard]] const core::RuntimeShellCommand* end() const noexcept;

private:
    std::unique_ptr<std::vector<core::RuntimeShellCommand>> m_items;
};

enum class HostInputRouteStage : std::uint8_t {
    PlatformLifecycle,
    Devtools,
    RuntimeUi,
    MountedLayoutAdmission,
    Gameplay,
};

inline constexpr std::array kHostInputRouteOrder{
    HostInputRouteStage::PlatformLifecycle, HostInputRouteStage::Devtools,
    HostInputRouteStage::RuntimeUi,         HostInputRouteStage::MountedLayoutAdmission,
    HostInputRouteStage::Gameplay,
};

enum class NormalizedHostEventKind : std::uint8_t {
    Unknown,
    QuitRequested,
    WindowMinimized,
    WindowRestored,
    FocusLost,
    FocusGained,
    EnteredBackground,
    EnteredForeground,
    WindowResized,
    PointerLeft,
    MouseButtonDown,
    MouseButtonUp,
    MouseMotion,
    MouseWheel,
    KeyDown,
    KeyUp,
    TextInput,
    TouchDown,
    TouchUp,
    TouchMotion,
    TouchCanceled,
    GamepadAxisMotion,
    GamepadRemoved,
};

enum class NormalizedHostKey : std::uint8_t {
    Unknown,
    Escape,
    F10,
    SystemBack,
};

struct NormalizedHostEvent {
    NormalizedHostEventKind kind = NormalizedHostEventKind::Unknown;
    NormalizedHostKey key = NormalizedHostKey::Unknown;
    core::StageControllerKey controller_key = core::StageControllerKey::Unknown;
    core::StageControllerAnalogAxis analog_axis = core::StageControllerAnalogAxis::Unknown;
    float analog_value = 0.0f;
    std::int32_t scancode = 0;
    std::uint32_t input_device = 0;
    std::uint8_t mouse_button = 0;
    float wheel_x = 0.0f;
    float wheel_y = 0.0f;
    Vec2 relative_motion{};
    std::uint64_t touch_id = 0;
    Vec2 host_position{};
    bool has_host_position = false;
    bool repeat = false;
    bool shift = false;
    bool touch_generated_mouse = false;
    // Mouse input made under a platform lock. Its position is meaningless.
    bool relative_only = false;
    std::uint64_t timestamp_ms = 0;
    HostRuntimeInputSlot proposed_runtime_input;
};

[[nodiscard]] NormalizedHostEvent normalize_host_event(const SDL_Event& event,
                                                       const HostSurfaceMetrics& host_surface);

enum class HostInputMode : std::uint8_t {
    Runtime,
    Preview,
};

struct DebugInputResult {
    bool consumed = false;
};

struct RuntimeUiInputResult {
    bool consumed = false;
    bool wants_pointer = false;
    bool wants_keyboard = false;
    bool scrollable_pointer_target = false;
    bool active_text_pointer_target = false;
    bool panel_consumed_key = false;
    bool focus_handoff = false;
    // A camera feed display owns this pointer event.
    bool display_pointer = false;
    // This key belongs to the Controllers behind the focused camera feed.
    bool display_key = false;
    HostRuntimeInputBatch runtime_inputs;
    HostShellCommandBatch shell_commands;
};

enum class HostActionMode : std::uint8_t {
    Inactive,
    HiddenUi,
    Shell,
    ModalActivity,
    VN,
    Exploration,
};

struct HostActionRoutingContext {
    HostActionMode mode = HostActionMode::Inactive;
    const core::RuntimeUserSettings* settings = nullptr;
    std::span<const core::InputActionDefinition> catalog;
    std::uint64_t generation = 0;
    std::optional<bool> capture_gamepad = std::nullopt;
};

struct HostInputActionEvent {
    std::string action;
    bool pressed = true;
    HostActionMode mode = HostActionMode::Inactive;
    bool operator==(const HostInputActionEvent&) const = default;
};

struct HostInputRoutingContext {
    const PresentationMetrics* presentation = nullptr;
    presentation::RuntimeLayoutInputPolicyEvaluation layout_admission;
    core::EffectiveGameplayPause effective_pause;
    std::optional<presentation::RuntimeLayoutDismissal> escape_dismissal;
    HostInputMode mode = HostInputMode::Runtime;
    bool preview_visible = true;
    bool devtools_enabled = false;
    bool devtools_touch_gestures = false;
    HostActionRoutingContext actions{};
    core::RuntimeShellScreen shell_screen = core::RuntimeShellScreen::None;
    bool cinematic_active = false;
    // The platform delivers relative mouse input to one Controller.
    bool pointer_locked = false;
    // A visible LayoutSurface control owns keyboard focus (lower priority than
    // lock/devtools/shell).
    bool panel_has_focus = false;
    // The single pointer currently holding capture on a LayoutSurface, if any.
    std::optional<std::uint64_t> panel_capture_pointer = std::nullopt;
    // A camera feed display holds focus or a pointer, so Escape and gamepad East end that first.
    bool display_has_input = false;
};

struct RequestQuitHostAction {};
struct SuspendHostAction {};
struct ResumeHostAction {};
struct RefreshHostSurfaceAction {};

using HostLifecycleAction = std::variant<RequestQuitHostAction, SuspendHostAction, ResumeHostAction,
                                         RefreshHostSurfaceAction>;

struct HostInputConsumers {
    std::function<DebugInputResult()> debug;
    std::function<RuntimeUiInputResult()> runtime_ui;
};

struct RouteSystemEscapeAction {};

struct DismissLayoutEscapeAction {
    presentation::RuntimeLayoutDismissal dismissal;
};

struct RequestQuitFallbackAction {
    bool admitted = false;
};

struct RuntimeShellCommandToolingAction {
    HostShellCommandSlot command;
};

struct FastForwardPresentationToolingAction {};
struct ToggleNativeDebugUiToolingAction {};
struct ResetNativeDebugUiRectToolingAction {};
struct ResetAndShowNativeDebugUiToolingAction {};

using HostToolingAction =
    std::variant<RouteSystemEscapeAction, DismissLayoutEscapeAction, RequestQuitFallbackAction,
                 RuntimeShellCommandToolingAction, FastForwardPresentationToolingAction,
                 ToggleNativeDebugUiToolingAction, ResetNativeDebugUiRectToolingAction,
                 ResetAndShowNativeDebugUiToolingAction>;

void append_shell_command_actions(const HostShellCommandBatch& commands,
                                  std::vector<HostToolingAction>& actions);
[[nodiscard]] bool append_admitted_ui_inputs(const HostRuntimeInputBatch& ui_inputs,
                                             bool gameplay_eligible, bool history_screen,
                                             core::RuntimeShellScreen shell_screen,
                                             HostRuntimeInputBatch& out);

struct HostPointerStateUpdate {
    Vec2 reference_position{};
    bool valid = false;
};

enum class HostGameplayInputBlockReason : std::uint8_t {
    None,
    HiddenPreview,
    DevtoolsShortcut,
    DebugOverlay,
    RuntimeUi,
    OutsidePresentation,
    MountedLayout,
    EffectivePause,
    SemanticAction,
};

struct HostInputRouteDiagnostics {
    bool debug_processed = false;
    bool runtime_ui_processed = false;
    bool gameplay_event = false;
    bool gameplay_admitted = false;
    // Gameplay pause alone does not block unscaled Controller input.
    bool controller_input_admitted = false;
    HostGameplayInputBlockReason block_reason = HostGameplayInputBlockReason::None;
    std::optional<core::MountedLayoutInstanceId> governing_layout;
    core::LayoutInputMode governing_layout_mode = core::LayoutInputMode::None;
};

enum class HostInputDisposition : std::uint8_t {
    Unhandled,
    Consumed,
};

struct HostInputRouteResult {
    std::vector<HostLifecycleAction> lifecycle_actions;
    HostRuntimeInputBatch runtime_inputs;
    std::vector<HostToolingAction> tooling_actions;
    std::vector<HostInputActionEvent> input_actions;
    std::optional<core::DesktopInputBinding> captured_binding;
    bool cancel_binding_capture = false;
    std::optional<HostPointerStateUpdate> pointer_update;
    std::optional<core::StageControllerAnalogState> analog_update;
    bool clear_analog_input = false;
    // This mouse event belongs to the lock owner and carries no position.
    bool locked_pointer = false;
    bool release_pointer_lock = false;
    std::optional<NormalizedHostEvent> canceled_touch;
    DebugInputResult debug_result;
    RuntimeUiInputResult runtime_ui_result;
    HostInputRouteDiagnostics route_diagnostics;
    core::Diagnostics diagnostics;
    HostInputDisposition disposition = HostInputDisposition::Unhandled;
};

class HostInputRouter final {
public:
    HostInputRouter() = default;
    ~HostInputRouter() = default;

    HostInputRouter(const HostInputRouter&) = delete;
    HostInputRouter& operator=(const HostInputRouter&) = delete;
    HostInputRouter(HostInputRouter&&) = delete;
    HostInputRouter& operator=(HostInputRouter&&) = delete;

    [[nodiscard]] HostInputRouteResult route(const NormalizedHostEvent& event,
                                             const HostInputRoutingContext& context,
                                             const HostInputConsumers& consumers);

    // Holds must advance even when stationary fingers produce no SDL events.
    [[nodiscard]] bool advance_devtools_touch_hold(std::uint64_t now_ms) noexcept;
    // The host also synchronizes at publication/frame boundaries without physical input.
    [[nodiscard]] std::vector<HostInputActionEvent>
    synchronize_actions(const HostActionRoutingContext& context);
    // Clears held semantic actions on focus handoff; physically held keys stay claimed until KeyUp.
    [[nodiscard]] std::vector<HostInputActionEvent> clear_held_actions(bool claim_keys = true);
    [[nodiscard]] HostActionMode action_mode() const noexcept { return m_action_mode; }
    void clear_pointer() noexcept { m_pointer_valid = false; }
    void clear_analog_state() noexcept
    {
        m_gamepad_states.clear();
        m_active_gamepad.reset();
    }
    [[nodiscard]] bool gesture_captured() const noexcept { return m_gesture_captured; }
    void reset() noexcept;

private:
    [[nodiscard]] std::optional<Vec2> project_pointer(const NormalizedHostEvent& event,
                                                      const HostInputRoutingContext& context) const;

    // True when pointer lock takes the event before every other consumer.
    bool route_pointer_lock(const NormalizedHostEvent& event, bool locked,
                            const HostInputConsumers& consumers, HostInputRouteResult& result);
    bool route_devtools_touch(const NormalizedHostEvent& event, HostInputRouteResult& result);
    void release_actions(std::vector<HostInputActionEvent>& events);
    bool route_action_key(const NormalizedHostEvent& event, const HostActionRoutingContext& context,
                          bool new_press, bool priority, HostInputRouteResult& result,
                          bool controllers_only = false);
    bool route_action_touch(const NormalizedHostEvent& event,
                            const HostActionRoutingContext& context, bool blocked,
                            HostInputRouteResult& result, bool ui_tap = false,
                            bool allow_swipe = true);
    void cancel_action_touch(HostInputRouteResult* result = nullptr);

    struct PhysicalActionKey {
        core::StageControllerKey key;
        std::int32_t scancode;
        std::uint32_t device;
        auto operator<=>(const PhysicalActionKey&) const = default;
    };
    struct ActionKeyState {
        bool claimed = false;
        std::optional<HostInputActionEvent> held;
    };
    struct ActionTouch {
        NormalizedHostEvent down;
        float maximum_distance_squared = 0.0f;
        bool ui_tap = false;
        bool allow_swipe = true;
        bool ui_observed = false;
        bool ui_canceled = false;
    };
    HostActionMode m_action_mode = HostActionMode::Inactive;
    std::uint64_t m_action_generation = 0;
    core::InputBindingOverrides m_action_bindings;
    bool m_touch_actions_enabled = false;
    std::optional<bool> m_capture_gamepad;
    std::map<PhysicalActionKey, ActionKeyState> m_action_keys;
    std::unordered_set<std::uint8_t> m_unhide_mouse_buttons;
    std::unordered_set<std::uint64_t> m_action_touches;
    std::optional<ActionTouch> m_action_touch;
    std::optional<NormalizedHostEvent> m_pending_action_touch_cancel;
    std::unordered_set<std::uint64_t> m_canceled_action_touches;
    bool m_action_touch_owned = false;

    struct GestureTouch {
        NormalizedHostEvent down;
        bool moved = false;
    };
    std::vector<GestureTouch> m_gesture_touches;
    std::uint64_t m_gesture_started_ms = 0;
    bool m_gesture_captured = false;
    bool m_gesture_eligible = false;
    bool m_gesture_reset_fired = false;
    bool m_suppress_touch_mouse = false;

    Vec2 m_pointer_position{};
    bool m_pointer_valid = false;
    // The Escape press that released the lock, until its key comes up.
    std::optional<PhysicalActionKey> m_unlock_key;
    std::unordered_set<std::uint8_t> m_locked_mouse_buttons;
    std::unordered_set<std::uint64_t> m_active_touches;
    // Per-device raw analog values for drift-free active-gamepad selection; cleared on
    // focus loss, mode change, blocking UI and device removal.
    std::map<std::uint32_t, core::StageControllerAnalogState> m_gamepad_states;
    std::optional<std::uint32_t> m_active_gamepad;
};

} // namespace noveltea::host
