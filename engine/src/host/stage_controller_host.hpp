#pragma once

#include "host/stage_controller_clock.hpp"

#include "noveltea/script/script_runtime.hpp"
#include "noveltea/script/stage_controller_context.hpp"
#include "noveltea/world_presentation.hpp"

#include <iterator>
#include <string_view>

namespace noveltea::host {

enum class ControllerCallback {
    Mount,
    FixedUpdate,
    Update,
    KeyDown,
    KeyUp,
    Action,
    PointerDown,
    PointerMove,
    PointerUp,
    Wheel,
    PointerLockChanged,
    UiEvent,
    Count
};

inline constexpr std::string_view controller_callback_names[] = {
    "on_mount",
    "on_fixed_update",
    "on_update",
    "on_key_down",
    "on_key_up",
    "on_action",
    "on_pointer_down",
    "on_pointer_move",
    "on_pointer_up",
    "on_wheel",
    "on_pointer_lock_changed",
    "on_ui_event",
};
static_assert(std::size(controller_callback_names) ==
              static_cast<std::size_t>(ControllerCallback::Count));

struct StageControllerFrameResult {
    std::vector<core::ControllerCommandBatchInput> batches;
    std::optional<core::CompleteStageActivityInput> activity_completion;
    core::Diagnostics diagnostics;
    std::vector<core::MountedCompositionSignal> preview_signals;
    std::optional<script::PreviewActivitySettlement> preview_settlement;
    bool consumed = false;
    [[nodiscard]] bool terminal() const noexcept
    {
        return activity_completion.has_value() || preview_settlement.has_value();
    }
};

// Presentation-owned VM. Never bootstraps Project gameplay hooks or shares
// the RmlUi global environment. Lifetime follows committed occurrences.
class StageControllerHost final {
public:
    explicit StageControllerHost(std::pair<std::uint32_t, std::uint32_t>* counters = nullptr)
        : m_counters(counters)
    {
    }
    ~StageControllerHost() { reset(); }
    [[nodiscard]] core::Result<void, script::ScriptError>
    initialize(const core::CompiledProject& project, const runtime::ScriptSourcePort& sources,
               std::function<void(const script::ScriptDebugMessage&)> sink = {},
               std::function<bool(const core::AssetId&)> cursor_image_ready = {},
               script::StageControllerTransientForest::Admission transient_admission = {},
               script::ControllerSfx sfx = {}, script::ControllerSfxRetire retire_sfx = {});
    [[nodiscard]] core::Result<void, script::ScriptError>
    initialize_preview(const core::StageControllerResourceCatalog& resources,
                       const runtime::ScriptSourcePort& sources,
                       std::function<void(const script::ScriptDebugMessage&)> sink = {},
                       std::function<bool(const core::AssetId&)> cursor_image_ready = {},
                       script::StageControllerTransientForest::Admission transient_admission = {},
                       script::ControllerSfx sfx = {}, script::ControllerSfxRetire retire_sfx = {});
    [[nodiscard]] std::shared_ptr<const core::StageSnapshot>
    compose_transients(std::shared_ptr<const core::StageSnapshot> base) const;
    void reset() noexcept;
    // Set before the first Controller runs. A preview leaves it out and stays silent.
    void set_audio_trigger(script::ControllerAudioTrigger trigger)
    {
        m_audio_trigger = std::move(trigger);
    }
    void set_character_blink_trigger(script::ControllerCharacterBlinkTrigger trigger)
    {
        m_character_blink_trigger = std::move(trigger);
    }
    void set_stage_impulse_sink(script::ControllerStageImpulse sink)
    {
        m_stage_impulse_sink = std::move(sink);
    }
    void set_particle_burst_sink(script::ControllerParticleBurst sink)
    {
        m_particle_burst_sink = std::move(sink);
    }
    void set_model_pose_lookup(script::StageControllerTransientForest::ModelPoseLookup lookup)
    {
        if (m_transients)
            m_transients->set_model_pose_lookup(std::move(lookup));
    }
    // Borrowed for the life of this host. Without it, projection and picking are unavailable.
    void set_outputs(const script::StageControllerOutputs* outputs) noexcept
    {
        m_outputs = outputs;
    }
    // Rechecked for each event just before its callback; a false answer drops the event.
    void set_ui_event_admission(
        std::function<bool(core::LayoutMountOccurrenceId sender, core::StageOccurrenceId receiver)>
            admission)
    {
        m_ui_event_admission = std::move(admission);
    }
    // Queues a validated event for the receiver's next eligible advance. Never runs Lua.
    [[nodiscard]] core::Result<void, core::Diagnostics>
    queue_ui_event(core::StageOccurrenceId receiver, core::LayoutMountOccurrenceId sender,
                   std::string name, core::PersistableValue payload);
    // Whether the Activity's primary Controller ran on_mount and neither faulted nor settled.
    [[nodiscard]] bool activity_continues(const core::StageSnapshot& snapshot) const noexcept;
    // Null while the Controller cannot supply a HUD: not mounted yet, faulted or settled.
    // Borrowed until the next host call.
    [[nodiscard]] const core::PersistableValue*
    hud_values(core::StageOccurrenceId owner) const noexcept;
    void set_preview_activity(core::StageOccurrenceId owner, core::CompositionInputs inputs)
    {
        m_preview_activity = owner;
        m_preview_inputs = std::move(inputs);
    }
    void retire_unmounted(const core::StageSnapshot& snapshot);
    [[nodiscard]] StageControllerFrameResult advance(const core::StageSnapshot& snapshot,
                                                     const core::RuntimeClockUpdate& clock,
                                                     const runtime::RuntimeCapabilityIssuer& issuer,
                                                     const core::StageEvaluationSamples& base,
                                                     bool read_only = false);
    [[nodiscard]] const script::ControllerSamples& samples() const noexcept { return m_samples; }
    struct Inspection {
        std::string_view state;
        std::string_view fault;
    };
    [[nodiscard]] std::optional<Inspection> inspect(core::StageOccurrenceId owner) const noexcept;
    [[nodiscard]] bool has_cursor_requests() const noexcept;
    [[nodiscard]] std::optional<core::StageControllerCursorSelection>
    cursor(const core::StageSnapshot& snapshot, Vec2 normalized_pointer,
           const std::optional<core::SpatialHitResult>& hit) const;
    [[nodiscard]] StageControllerFrameResult
    route_key(const core::StageSnapshot& snapshot, core::StageControllerKey key, bool down,
              bool gameplay_paused, const runtime::RuntimeCapabilityIssuer& issuer,
              const core::StageEvaluationSamples& base, bool read_only = false,
              bool semantic_arbitrated = false, bool semantic_cancel = false);
    [[nodiscard]] StageControllerFrameResult
    route_action(const core::StageSnapshot& snapshot, std::string_view action, bool pressed,
                 bool gameplay_paused, const runtime::RuntimeCapabilityIssuer& issuer,
                 const core::StageEvaluationSamples& base, bool read_only = false);
    void update_pointer(const core::StageSnapshot& snapshot, std::optional<Vec2> pointer,
                        bool gameplay_paused,
                        const std::optional<core::StageSurfaceEndpoint>& display = std::nullopt);
    // Held keys, actions and analog input go only to the Controllers behind a focused display.
    void focus_display(std::optional<core::StageSurfaceEndpoint> display);
    [[nodiscard]] bool display_capture_active() const noexcept
    {
        return m_capture && m_capture->display;
    }
    // Ends display hover and capture without an up or click callback.
    void leave_display() noexcept;
    void update_analog(const core::StageSnapshot& snapshot,
                       const core::StageControllerAnalogState& state,
                       bool gameplay_paused) noexcept;
    [[nodiscard]] StageControllerFrameResult
    route_pointer(const core::StageSnapshot& snapshot, const WorldPointerEvent& event,
                  const std::optional<core::SpatialHitResult>& hit, bool gameplay_paused,
                  const runtime::RuntimeCapabilityIssuer& issuer,
                  const core::StageEvaluationSamples& base, bool read_only = false);
    [[nodiscard]] bool capture_active() const noexcept { return m_capture.has_value(); }
    // The engine owns the platform side: it answers a pending request, and releases the mouse
    // whenever this is no longer Acquired. The owner hears of each change before its next
    // advance or locked event.
    [[nodiscard]] core::StagePointerLockState pointer_lock_state() const noexcept;
    // Identifies one request across every host, so a late platform answer cannot reach another
    // owner. Zero when released.
    [[nodiscard]] std::uint64_t pointer_lock_request() const noexcept
    {
        return m_lock ? m_lock->request : 0;
    }
    // Denies instead when the owner's clock is paused.
    void acquire_pointer_lock(bool gameplay_paused);
    // Denies a pending request or releases an acquired lock.
    void end_pointer_lock(core::StagePointerLockReason reason);
    // Keeps the pointer lock unless its owner has settled.
    void clear_input(bool gameplay_only = false) noexcept;
    void clear_analog(bool gameplay_only = false) noexcept;
    void set_locale(std::string_view locale);
    // Borrowed only for the duration of a single host advance or input dispatch.
    void set_motion_sample(const core::StageMotionNodeSamples* samples) noexcept
    {
        m_motion_samples = samples;
    }

private:
    [[nodiscard]] core::Result<void, script::ScriptError> initialize_resources(
        core::StageControllerResourceView resources, const runtime::ScriptSourcePort& sources,
        std::function<void(const script::ScriptDebugMessage&)> sink,
        std::function<bool(const core::AssetId&)> cursor_image_ready,
        script::StageControllerTransientForest::Admission transient_admission,
        script::ControllerSfx sfx, script::ControllerSfxRetire retire_sfx, bool preview);
    struct UiEvent {
        core::LayoutMountOccurrenceId sender;
        std::string name;
        core::PersistableValue payload;
    };
    struct Occurrence {
        core::StageControllerAttachment attachment;
        script::ScriptEnvironmentHandle environment;
        std::shared_ptr<script::StageControllerContext> context;
        StageControllerClock clock;
        bool faulted = false;
        bool mounted = false;
        bool mutated_last_frame = false;
        bool mutation_warning = false;
        bool activity_settled = false;
        std::string fault_message{};
        std::vector<UiEvent> ui_events{};
    };
    [[nodiscard]] std::optional<bool>
    invoke(Occurrence& occurrence, const core::MountedStageNode& node,
           const core::StageSnapshot& snapshot, const core::StageEvaluationSamples& samples,
           const runtime::RuntimeCapabilityIssuer& issuer, bool read_only,
           ControllerCallback callback, std::string_view args, StageControllerFrameResult& result);
    // Excludes the invoking owner so cleared lights, stage parameters, or stopped clips cannot
    // resurrect an earlier sample.
    [[nodiscard]] script::ControllerSamples
    merged_samples(const core::StageSnapshot& snapshot,
                   std::optional<core::StageOccurrenceId> excluded = std::nullopt) const;
    void rebuild_samples(const core::StageSnapshot& snapshot);
    void deliver_ui_events(Occurrence& occurrence, const core::MountedStageNode& node,
                           const core::StageSnapshot& snapshot,
                           const core::StageEvaluationSamples& samples,
                           const runtime::RuntimeCapabilityIssuer& issuer, bool read_only,
                           StageControllerFrameResult& result);
    void suppress_faulted_overlay_regions(const core::StageSnapshot& snapshot,
                                          script::ControllerSamples& samples) const;
    std::function<bool(core::LayoutMountOccurrenceId, core::StageOccurrenceId)>
        m_ui_event_admission;
    struct PointerCapture {
        core::StageOccurrenceId owner;
        core::StageOccurrenceId target;
        core::InputRegionId region;
        std::uint64_t pointer_id;
        bool touch;
        bool primary;
        std::optional<core::StageSurfaceEndpoint> display = std::nullopt;
    };
    std::optional<PointerCapture> m_capture;
    std::optional<core::StageSurfaceEndpoint> m_focused_display;
    struct PointerLock {
        core::StageOccurrenceId owner;
        std::uint64_t request;
        bool acquired = false;
    };
    struct PointerLockChange {
        core::StageOccurrenceId owner;
        core::StagePointerLockState state;
        core::StagePointerLockReason reason;
    };
    void change_pointer_lock(core::StageOccurrenceId owner, core::StagePointerLockState state,
                             core::StagePointerLockReason reason);
    void apply_pointer_lock_request(Occurrence& occurrence, core::StageOccurrenceId owner);
    void validate_pointer_lock(const core::StageSnapshot& snapshot, bool gameplay_paused);
    void deliver_pointer_lock_changes(const core::StageSnapshot& snapshot,
                                      const runtime::RuntimeCapabilityIssuer& issuer,
                                      const core::StageEvaluationSamples& base, bool read_only,
                                      StageControllerFrameResult& result);
    [[nodiscard]] StageControllerFrameResult
    route_locked_pointer(const core::StageSnapshot& snapshot, const WorldPointerEvent& event,
                         bool gameplay_paused, const runtime::RuntimeCapabilityIssuer& issuer,
                         const core::StageEvaluationSamples& base, bool read_only);
    std::optional<PointerLock> m_lock;
    std::vector<PointerLockChange> m_lock_changes;
    std::optional<core::StageMountKey> m_activity_mount;
    script::ScriptRuntime m_scripts;
    core::StageControllerResourceView m_project;
    bool m_preview = false;
    std::optional<core::StageOccurrenceId> m_preview_activity;
    core::CompositionInputs m_preview_inputs;
    const core::StageMotionNodeSamples* m_motion_samples = nullptr;
    const script::StageControllerOutputs* m_outputs = nullptr;
    std::map<core::StageOccurrenceId, Occurrence> m_occurrences;
    script::ControllerSamples m_samples;
    std::function<bool(const core::AssetId&)> m_cursor_image_ready;
    std::shared_ptr<script::StageControllerTransientForest> m_transients;
    script::StageControllerTransientForest::Admission m_transient_admission;
    script::ControllerSfx m_sfx;
    script::ControllerSfxRetire m_retire_sfx;
    script::ControllerAudioTrigger m_audio_trigger;
    script::ControllerCharacterBlinkTrigger m_character_blink_trigger;
    script::ControllerStageImpulse m_stage_impulse_sink;
    script::ControllerParticleBurst m_particle_burst_sink;
    // Borrowed engine-lifetime totals survive disposable Controller host replacement.
    std::pair<std::uint32_t, std::uint32_t>* m_counters;
};

} // namespace noveltea::host
