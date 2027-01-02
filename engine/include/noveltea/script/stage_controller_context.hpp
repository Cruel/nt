#pragma once
#ifndef NOVELTEA_SCRIPT_STAGE_CONTROLLER_CONTEXT_HPP
#define NOVELTEA_SCRIPT_STAGE_CONTROLLER_CONTEXT_HPP

#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/stage_controller_resources.hpp"
#include "noveltea/core/stage_collider_query.hpp"
#include "noveltea/core/stage_controller_input.hpp"
#include "noveltea/core/stage_motion.hpp"
#include "noveltea/core/stage_output_view.hpp"
#include "noveltea/core/runtime_world_types.hpp"
#include "noveltea/core/runtime_clock.hpp"
#include "noveltea/runtime/runtime_capabilities.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <functional>
#include <string_view>
#include <utility>

namespace noveltea::script {

// Engine-owned per-call Lua budget; engine/contracts/stage-controller-api.json mirrors it.
inline constexpr std::uint32_t stage_controller_instruction_budget = 1'000'000;
inline constexpr std::chrono::milliseconds stage_controller_call_time_budget{50};

using ControllerSamples = std::map<core::StageOccurrenceId, core::StageControllerSample>;
using ControllerSfx = std::function<core::Result<void, core::Diagnostic>(
    core::StageOccurrenceId, const core::AssetId&, core::LayoutClockDomain, double, double,
    const std::optional<core::ControllerSfxSpatial>&)>;
using ControllerSfxRetire = std::function<void(core::StageOccurrenceId)>;
using ControllerStageImpulse =
    std::function<void(core::StageOccurrenceId, const core::StageImpulse&)>;
using ControllerParticleBurst = std::function<void(core::StageOccurrenceId, std::uint32_t)>;
using ControllerAudioTrigger = std::function<void(core::StageOccurrenceId)>;
using ControllerCharacterBlinkTrigger = std::function<bool(core::StageOccurrenceId)>;

// The live presentation as Controllers query it. Borrowed by the host for its lifetime.
class StageControllerOutputs {
public:
    struct Hit {
        core::StageMountKey stage;
        std::uint32_t output = 0; // StageOutputSnapshot::authored_index
        core::SpatialHitResult hit;
    };
    virtual ~StageControllerOutputs() = default;
    // Empty when the live frame has no such output.
    [[nodiscard]] virtual std::optional<Rect>
    viewport(const core::StageOutputSnapshot& output) const = 0;
    // True while a running operation shows something other than the output's own Camera.
    [[nodiscard]] virtual bool animates_view(const core::StageOutputSnapshot& output) const = 0;
    // `live` is the logical view of the output's own Camera.
    [[nodiscard]] virtual std::optional<core::StageViewOverride>
    displayed_view(const core::StageOutputSnapshot& output, const core::StageViewOverride& live,
                   const core::StageEvaluationSamples& samples) const = 0;
    // The hit at one point of `output`, over the given logical state and the admitted rasters. A
    // viewport uses the ordinary input stack at a reference-pixel point, so another output can
    // answer. A surface uses its own pixels, and an admitted display must show that point.
    [[nodiscard]] virtual std::optional<Hit> pick(const core::StageSnapshot& snapshot,
                                                  const core::StageEvaluationSamples& samples,
                                                  const core::StageOutputSnapshot& output,
                                                  Vec2 position) const = 0;
};

// One forest per presentation-side controller host. A successful admission is the
// only operation allowed to change the live forest or its aggregate accounting.
class StageControllerTransientForest final {
public:
    using Admission =
        std::function<core::Result<void, core::Diagnostics>(const core::StageSnapshot&)>;
    using ModelPoseLookup =
        std::function<std::shared_ptr<const core::ModelPoseInputs>(core::StageOccurrenceId)>;
    explicit StageControllerTransientForest(Admission admit,
                                            std::uint32_t* allocated_nodes = nullptr)
        : m_admit(std::move(admit)), m_allocated_nodes(allocated_nodes)
    {
    }
    [[nodiscard]] bool empty() const noexcept { return m_owned.empty(); }
    void set_model_pose_lookup(ModelPoseLookup lookup) { m_model_pose_lookup = std::move(lookup); }
    [[nodiscard]] std::shared_ptr<const core::ModelPoseInputs>
    model_pose_input(core::StageOccurrenceId id) const
    {
        return m_model_pose_lookup ? m_model_pose_lookup(id) : nullptr;
    }
    [[nodiscard]] core::StageSnapshot compose(const core::StageSnapshot& base) const;
    [[nodiscard]] const core::MountedStageNode* resolve(core::StageOccurrenceId owner,
                                                        core::StageOccurrenceId id) const;
    [[nodiscard]] core::Result<core::StageOccurrenceId, core::Diagnostics>
    spawn(const core::SpatialDefinitions& definitions, const core::StageSnapshot& base,
          core::StageOccurrenceId owner, core::StageOccurrenceId parent, core::StageNode root,
          std::size_t owner_limit);
    [[nodiscard]] core::Result<void, core::Diagnostics> destroy(const core::StageSnapshot& base,
                                                                core::StageOccurrenceId owner,
                                                                core::StageOccurrenceId id);
    // Appends live transient Nodes below `nodes`, in the order compose() adds them.
    void append_live(std::vector<const core::MountedStageNode*>& nodes) const;
    void retire(core::StageOccurrenceId owner) noexcept { m_owned.erase(owner); }
    // Only committed base publications may retire orphaned parent subtrees.
    void prune(const core::StageSnapshot& base);

private:
    [[nodiscard]] core::StageSnapshot
    compose_without(const core::StageSnapshot& base,
                    const std::set<core::StageOccurrenceId>& excluded) const;
    std::map<core::StageOccurrenceId, core::StageTransientSubtree> m_owned;
    Admission m_admit;
    ModelPoseLookup m_model_pose_lookup;
    std::uint32_t* m_allocated_nodes;
};

// A preview settlement carries no gameplay Flow identity and cannot be enqueued
// as a runtime input.
struct PreviewActivitySettlement {
    core::StageActivitySettlement settlement;
    std::string outcome;
    std::optional<core::CompositionValue> payload;
};

// Owned by the mounted controller; Lua handles retain this state rather than
// borrowing StageSnapshot node addresses. All borrowed data is callback-scoped.
class StageControllerContext final {
public:
    explicit StageControllerContext(
        core::StageOccurrenceId owner, const core::CompiledProject* project = nullptr,
        std::function<bool(const core::AssetId&)> cursor_image_ready = {},
        std::shared_ptr<StageControllerTransientForest> transients = {}, ControllerSfx sfx = {},
        ControllerSfxRetire retire_sfx = {})
        : StageControllerContext(owner, core::StageControllerResourceView(project),
                                 std::move(cursor_image_ready), std::move(transients),
                                 std::move(sfx), std::move(retire_sfx))
    {
    }

    StageControllerContext(core::StageOccurrenceId owner, core::StageControllerResourceView project,
                           std::function<bool(const core::AssetId&)> cursor_image_ready = {},
                           std::shared_ptr<StageControllerTransientForest> transients = {},
                           ControllerSfx sfx = {}, ControllerSfxRetire retire_sfx = {},
                           bool preview = false)
        : m_owner(owner), m_project(project), m_cursor_image_ready(std::move(cursor_image_ready)),
          m_transients(std::move(transients)), m_sfx(std::move(sfx)),
          m_retire_sfx(std::move(retire_sfx)), m_preview(preview)
    {
    }

    [[nodiscard]] std::vector<core::MountedCompositionSignal> take_preview_signals()
    {
        return std::exchange(m_preview_signals, {});
    }

    void set_preview_activity_inputs(core::CompositionInputs inputs)
    {
        m_preview_inputs = std::move(inputs);
    }
    [[nodiscard]] std::optional<PreviewActivitySettlement> take_preview_settlement()
    {
        return std::exchange(m_preview_settlement, std::nullopt);
    }

    // Starts the HUD Channel at its contract defaults. Borrowed from the immutable project.
    void set_hud_contract(const core::LayoutHudContract* contract);
    [[nodiscard]] const core::LayoutHudContract* hud_contract() const noexcept
    {
        return m_hud_contract;
    }
    // Merges into this callback's pending snapshot. A failure changes nothing.
    [[nodiscard]] core::Result<void, core::Diagnostics>
    patch_hud(core::PersistableValue::Object patch);
    // Publishes the callback's writes together. A callback that faults never reaches this.
    void commit_hud();
    [[nodiscard]] const core::PersistableValue& hud_values() const noexcept { return m_hud_values; }

    void begin(const core::StageSnapshot& snapshot, const core::StageEvaluationSamples& samples,
               std::shared_ptr<runtime::ControllerCommandBatch> batch) noexcept;
    void end() noexcept;
    // Reset frame-local Light channels independently of retained Controller pose.
    void clear_light_samples() noexcept;
    void set_motion_sample(const core::StageMotionNodeSamples* samples) noexcept
    {
        m_motion_samples = samples;
    }
    void set_outputs(const StageControllerOutputs* outputs) noexcept { m_outputs = outputs; }
    void set_locale(std::string_view locale) noexcept { m_locale = locale; }
    void retire() noexcept;
    [[nodiscard]] const core::StageActivityContract* activity_contract() const;
    [[nodiscard]] const core::CompositionInputs* activity_inputs() const;
    [[nodiscard]] bool finish_activity(std::string outcome,
                                       std::optional<core::CompositionValue> payload);
    [[nodiscard]] bool cancel_activity();
    [[nodiscard]] std::optional<core::CompleteStageActivityInput> take_activity_completion()
    {
        return std::exchange(m_activity_completion, std::nullopt);
    }
    [[nodiscard]] core::StageOccurrenceId owner() const noexcept { return m_owner; }
    [[nodiscard]] const ControllerSamples& samples() const noexcept { return m_writes; }
    [[nodiscard]] const core::MountedStageNode* resolve(core::StageOccurrenceId id) const;
    [[nodiscard]] const core::MountedStageNode* node(std::string_view path) const;
    [[nodiscard]] const core::MountedStageNode* node(core::StageOccurrenceId root,
                                                     std::string_view path) const;
    [[nodiscard]] core::Result<core::StageOccurrenceId, core::Diagnostics>
    spawn(core::StageNode root, std::span<const core::FeatureDependency> resources,
          std::optional<core::StageOccurrenceId> parent = std::nullopt);
    [[nodiscard]] core::Result<core::Model, core::Diagnostics>
    prepare_spawn_model(const core::AssetId& asset, std::optional<std::string_view> scene,
                        const std::optional<std::vector<std::string>>& roots,
                        const core::NamedModelTextures& textures,
                        const std::optional<core::ModelSceneOrdinal>& ordinal = {},
                        const core::NamedModelMaterials& materials = {}) const;
    [[nodiscard]] core::Result<void, core::Diagnostics> destroy(core::StageOccurrenceId id);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    play_sfx(const core::AssetId& asset, std::optional<core::LayoutClockDomain> clock, double gain,
             double pan, const std::optional<core::ControllerSfxSpatial>& spatial = std::nullopt);
    void report_rejection(core::Diagnostics diagnostics);
    [[nodiscard]] bool is_preview() const noexcept { return m_preview; }
    [[nodiscard]] core::Diagnostics take_diagnostics() { return std::exchange(m_diagnostics, {}); }
    [[nodiscard]] std::optional<core::Transform> transform(core::StageOccurrenceId id) const;
    // The full logical transform of an accessible Node, including this callback's own writes.
    [[nodiscard]] std::optional<core::Mat4> world_matrix(core::StageOccurrenceId id);
    // Writes the rotation that aims local -Z from the pivot. Returns an error code, or null. A
    // failure writes nothing.
    [[nodiscard]] const char* look_at(core::StageOccurrenceId id, Vec3 target, Vec3 up);
    [[nodiscard]] const char* look_at(core::StageOccurrenceId id, core::StageOccurrenceId target,
                                      Vec3 up);
    [[nodiscard]] std::optional<std::uint32_t> model_node(core::StageOccurrenceId id,
                                                          std::string_view selector) const;
    [[nodiscard]] bool set_model_wind(core::StageOccurrenceId id, std::optional<Vec3> wind);
    [[nodiscard]] std::optional<core::PreparedModelNodePose> model_pose(core::StageOccurrenceId id,
                                                                        std::uint32_t index) const;
    [[nodiscard]] bool write_model_node(core::StageOccurrenceId id, std::uint32_t index,
                                        const core::TransformOverride& value);
    [[nodiscard]] bool commit_model_node(core::StageOccurrenceId id, std::uint32_t index);
    [[nodiscard]] std::optional<double> morph_weight(core::StageOccurrenceId id,
                                                     std::string_view key) const;
    [[nodiscard]] std::optional<bool> node_visibility(core::StageOccurrenceId id,
                                                      std::string_view key) const;
    [[nodiscard]] bool valid_model_socket_targets(const core::MountedStageNode& node,
                                                  const core::ModelPlayback& playback) const;
    [[nodiscard]] bool commit_model_command(core::StageOccurrenceId id,
                                            core::compiled::ModelPlaybackCommand command);
    [[nodiscard]] bool disposable_model_command(core::StageOccurrenceId id,
                                                core::compiled::ModelPlaybackCommand command);
    void advance_model_clips(const core::StageSnapshot& snapshot,
                             const core::StageEvaluationSamples& samples,
                             const core::RuntimeClockUpdate& clock);
    [[nodiscard]] std::optional<bool> visible(core::StageOccurrenceId id) const;
    [[nodiscard]] bool write(core::StageOccurrenceId id, const core::TransformOverride& value);
    [[nodiscard]] bool set_visible(core::StageOccurrenceId id, bool value);
    // Without a trigger, as in a silent preview, a valid request does nothing.
    void set_audio_trigger(ControllerAudioTrigger trigger) { m_audio_trigger = std::move(trigger); }
    [[nodiscard]] core::Result<void, core::Diagnostics> trigger_audio(core::StageOccurrenceId id);
    void set_character_blink_trigger(ControllerCharacterBlinkTrigger trigger)
    {
        m_character_blink_trigger = std::move(trigger);
    }
    [[nodiscard]] core::Result<void, core::Diagnostics> trigger_blink(core::StageOccurrenceId id);
    [[nodiscard]] bool queue_stage_impulse(core::StageOccurrenceId id, core::StageImpulse impulse);
    void flush_stage_impulses(const ControllerStageImpulse& sink);
    [[nodiscard]] bool queue_particle_burst(core::StageOccurrenceId id, std::uint32_t count);
    void flush_particle_bursts(const ControllerParticleBurst& sink);
    [[nodiscard]] std::optional<double> opacity(core::StageOccurrenceId id) const;
    [[nodiscard]] bool set_opacity(core::StageOccurrenceId id, double value);
    [[nodiscard]] std::optional<double> text_reveal(core::StageOccurrenceId id) const;
    [[nodiscard]] bool set_text_reveal(core::StageOccurrenceId id, double value);
    [[nodiscard]] std::optional<std::string> text_content(core::StageOccurrenceId id) const;
    [[nodiscard]] bool set_text_content(core::StageOccurrenceId id, std::string_view value);
    [[nodiscard]] std::optional<float> camera_zoom(core::StageOccurrenceId id) const;
    [[nodiscard]] bool set_camera_zoom(core::StageOccurrenceId id, float value);
    [[nodiscard]] std::optional<float> camera_fov(core::StageOccurrenceId id) const;
    [[nodiscard]] bool set_camera_fov(core::StageOccurrenceId id, float value);
    [[nodiscard]] std::optional<core::compiled::MaterialParameterType>
    material_type(core::StageOccurrenceId id, std::string_view parameter) const;
    [[nodiscard]] std::optional<core::compiled::MaterialParameterValue>
    material_parameter(core::StageOccurrenceId id, std::string_view parameter) const;
    [[nodiscard]] bool set_material_parameter(core::StageOccurrenceId id,
                                              std::string_view parameter,
                                              core::compiled::MaterialParameterValue value);
    [[nodiscard]] std::optional<bool> region_admission(core::StageOccurrenceId id,
                                                       std::string_view region) const;
    [[nodiscard]] bool set_region_admission(core::StageOccurrenceId id, std::string_view region,
                                            bool value);
    [[nodiscard]] bool commit_transform(core::StageOccurrenceId id);
    [[nodiscard]] bool set_light(core::StageOccurrenceId id, const core::LightOverride& patch);
    [[nodiscard]] bool commit_light(core::StageOccurrenceId id, const core::LightOverride& patch);
    [[nodiscard]] std::optional<core::StageParameterValue>
    stage_parameter(core::StageOccurrenceId id, std::string_view path) const;
    [[nodiscard]] bool set_stage_parameters(core::StageOccurrenceId id,
                                            const core::StageParameterOverride& patch);
    [[nodiscard]] bool commit_stage_parameters(core::StageOccurrenceId id,
                                               const core::StageParameterOverride& patch);
    [[nodiscard]] const core::CompositionSignal* signal_contract(std::string_view name) const;
    [[nodiscard]] bool emit_signal(std::string name, core::CompositionInputs payload);
    [[nodiscard]] bool set_cursor(std::string name);
    [[nodiscard]] bool set_cursor_image(core::AssetId asset, std::optional<std::uint32_t> x,
                                        std::optional<std::uint32_t> y);
    [[nodiscard]] bool clear_cursor() noexcept;
    [[nodiscard]] const std::optional<core::StageControllerCursor>& cursor() const noexcept
    {
        return m_cursor;
    }
    [[nodiscard]] bool pointer_admitted() const noexcept { return m_pointer.has_value(); }
    enum class CaptureRequest {
        None,
        Capture,
        Release
    };
    void prepare_pointer_capture(bool can_capture, bool owns_capture) noexcept
    {
        m_can_capture = can_capture;
        m_owns_capture = owns_capture;
        m_capture_request = CaptureRequest::None;
    }
    struct PointerLockRequest {
        bool release = false;
        bool acquire = false;
    };
    // `available` is false while another Controller holds the lock or a pointer capture.
    void prepare_pointer_lock(bool available) noexcept
    {
        m_lock_available = available;
        m_lock_request = {};
    }
    void set_pointer_lock_state(core::StagePointerLockState state) noexcept
    {
        m_lock_state = state;
    }
    // Includes this callback's own requests.
    [[nodiscard]] core::StagePointerLockState pointer_lock_state() const noexcept;
    [[nodiscard]] bool request_pointer_lock();
    [[nodiscard]] bool release_pointer_lock() noexcept;
    [[nodiscard]] PointerLockRequest pointer_lock_request() const noexcept
    {
        return m_lock_request;
    }
    [[nodiscard]] bool request_pointer_capture() noexcept
    {
        if (!m_snapshot || !m_can_capture || m_lock_request.acquire || !pointer_target())
            return false;
        m_capture_request = CaptureRequest::Capture;
        return true;
    }
    [[nodiscard]] bool request_pointer_release() noexcept
    {
        if (!m_snapshot || (!m_owns_capture && m_capture_request != CaptureRequest::Capture))
            return false;
        m_capture_request = CaptureRequest::Release;
        return true;
    }
    [[nodiscard]] CaptureRequest capture_request() const noexcept { return m_capture_request; }
    void clear_input() noexcept;
    void clear_held() noexcept; // Everything but the pointer.
    void clear_analog() noexcept;
    void set_analog(const core::StageControllerAnalogState& state) noexcept;
    [[nodiscard]] float analog_axis(core::StageControllerAnalogAxis axis,
                                    float deadzone = 0.0f) const noexcept;
    [[nodiscard]] core::StageControllerStickValue stick(core::StageControllerStick which,
                                                        float deadzone = 0.0f) const noexcept;
    [[nodiscard]] bool set_key(core::StageControllerKey key, bool down);
    [[nodiscard]] bool set_action(std::string_view action, bool down);
    [[nodiscard]] bool knows_action(std::string_view action) const;
    [[nodiscard]] bool is_action_down(std::string_view action) const noexcept;
    void set_pointer(std::optional<Vec2> pointer) noexcept { m_pointer = pointer; }
    void set_pointer_target(std::optional<core::StageOccurrenceId> target) noexcept
    {
        m_pointer_target = target;
    }
    [[nodiscard]] const core::MountedStageNode* pointer_target() const
    {
        return m_pointer_target ? resolve(*m_pointer_target) : nullptr;
    }
    [[nodiscard]] bool is_down(core::StageControllerKey key) const noexcept;
    [[nodiscard]] std::optional<Vec2> pointer() const noexcept;
    // Every enabled Collider of this Controller's mount, at the logical pose this callback sees.
    // nullopt outside a callback.
    [[nodiscard]] std::optional<core::StageColliderRayResult>
    raycast(const core::ColliderRay& ray, const core::ColliderFilter& filter);
    [[nodiscard]] std::optional<core::StageColliderOverlapResult>
    overlap(const core::ColliderVolume& volume, const core::ColliderFilter& filter);
    [[nodiscard]] std::optional<core::StageMovementResult>
    move_and_slide(const core::StageMovement& movement, const core::ColliderFilter& filter);
    [[nodiscard]] std::optional<core::StageRecoveryResult>
    nearest_valid_position(const core::StageRecovery& recovery, const core::ColliderFilter& filter);
    // What an output of this Controller's mount shows now. No selector means the first authored
    // viewport.
    [[nodiscard]] core::Result<core::StageOutputView, core::StageOutputFailure>
    output_view(const std::optional<core::StageOutputId>& selector);
    // Empty when nothing is hit, or when another output takes the input at that point.
    [[nodiscard]] core::Result<std::optional<core::SpatialHitResult>, core::StageOutputFailure>
    pick_at(const std::optional<core::StageOutputId>& selector, Vec2 position);
    [[nodiscard]] std::optional<core::StageSpace> stage_space() const;
    [[nodiscard]] const core::Collider* collider(core::StageOccurrenceId id,
                                                 std::string_view collider_id) const;
    // `collider` comes from collider(). Both fields of the result are set.
    [[nodiscard]] core::ColliderOverride collider_state(core::StageOccurrenceId id,
                                                        const core::Collider& collider) const;
    void override_collider(core::StageOccurrenceId id, const core::Collider& collider,
                           const core::ColliderOverride& value);

private:
    // Null outside a callback.
    [[nodiscard]] core::StageColliderQuery* collider_query();
    [[nodiscard]] core::StageColliderQuery::WorldTransform collider_transform() const;
    [[nodiscard]] std::optional<core::EvaluatedTransform>
    logical_transform(const core::MountedStageNode& node, const core::Mat4& parent) const;
    [[nodiscard]] std::optional<core::Mat4> evaluated_parent(const core::MountedStageNode& node);
    // The frame that `node` applies its local transform in, including its own Model Socket.
    [[nodiscard]] std::optional<core::Mat4> socket_parent(const core::MountedStageNode& node,
                                                          const core::Mat4& parent) const;
    [[nodiscard]] const std::optional<core::Mat4>&
    evaluated_world(const core::MountedStageNode& node);
    [[nodiscard]] const core::MountedStage* mounted_stage() const;
    [[nodiscard]] core::Result<const core::StageOutputSnapshot*, core::StageOutputFailure>
    mounted_output(const std::optional<core::StageOutputId>& selector) const;
    [[nodiscard]] core::Result<core::StageOutputView, core::StageOutputFailure>
    evaluate_view(const core::StageOutputSnapshot& output);
    // The base samples with everything this Controller has written so far.
    [[nodiscard]] core::StageEvaluationSamples logical_samples() const;
    void invalidate_geometry() noexcept;
    [[nodiscard]] std::optional<core::PreparedModelStaticPose>
    evaluate_model(core::StageOccurrenceId id,
                   std::optional<std::pair<std::uint32_t, core::TransformOverride>> write =
                       std::nullopt) const;
    [[nodiscard]] std::shared_ptr<const core::ModelPoseInputs>
    model_pose_input(core::StageOccurrenceId id, const core::StageEvaluationSamples& samples) const;
    template<class T>
    [[nodiscard]] std::optional<T>
    sample(core::StageOccurrenceId id, std::optional<T> core::StageControllerSample::*field) const
    {
        if (const auto found = m_writes.find(id); found != m_writes.end() && found->second.*field)
            return found->second.*field;
        if (m_base_samples)
            if (const auto found = m_base_samples->controllers.find(id);
                found != m_base_samples->controllers.end() && found->second.*field)
                return found->second.*field;
        return std::nullopt;
    }
    core::StageOccurrenceId m_owner;
    bool m_retired = false;
    core::StageControllerResourceView m_project;
    const core::StageSnapshot* m_snapshot = nullptr;
    const core::StageEvaluationSamples* m_base_samples = nullptr;
    const core::StageMotionNodeSamples* m_motion_samples = nullptr;
    const StageControllerOutputs* m_outputs = nullptr;
    std::string_view m_locale;
    std::shared_ptr<runtime::ControllerCommandBatch> m_batch;
    std::optional<core::CompleteStageActivityInput> m_activity_completion;
    ControllerSamples m_writes;
    std::map<core::StageOccurrenceId, core::ModelPlayback> m_model_clips;
    std::set<core::StageControllerKey> m_held;
    std::set<std::string, std::less<>> m_held_actions;
    core::StageControllerAnalogState m_analog{};
    std::optional<Vec2> m_pointer;
    std::optional<core::StageOccurrenceId> m_pointer_target;
    CaptureRequest m_capture_request = CaptureRequest::None;
    bool m_can_capture = false;
    bool m_owns_capture = false;
    core::StagePointerLockState m_lock_state = core::StagePointerLockState::Released;
    PointerLockRequest m_lock_request;
    bool m_lock_available = false;
    std::optional<core::StageControllerCursor> m_cursor;
    std::function<bool(const core::AssetId&)> m_cursor_image_ready;
    std::shared_ptr<StageControllerTransientForest> m_transients;
    ControllerSfx m_sfx;
    ControllerSfxRetire m_retire_sfx;
    ControllerAudioTrigger m_audio_trigger;
    ControllerCharacterBlinkTrigger m_character_blink_trigger;
    std::vector<std::pair<core::StageOccurrenceId, core::StageImpulse>> m_stage_impulses;
    std::vector<std::pair<core::StageOccurrenceId, std::uint32_t>> m_particle_bursts;
    core::Diagnostics m_diagnostics;
    const core::LayoutHudContract* m_hud_contract = nullptr;
    core::PersistableValue m_hud_values;
    std::optional<core::PersistableValue> m_hud_pending;
    bool m_preview = false;
    std::optional<core::CompositionInputs> m_preview_inputs;
    std::optional<PreviewActivitySettlement> m_preview_settlement;
    std::vector<core::MountedCompositionSignal> m_preview_signals;
    // Built by the first query of a callback. Points into the snapshot and live transients.
    std::optional<core::StageColliderQuery> m_colliders;
    bool m_collider_nodes_changed = false; // Until the next query rebuilds from the live Nodes.
    // World matrices read in this callback. Any transform write clears them.
    std::map<core::StageOccurrenceId, std::optional<core::Mat4>> m_worlds;
    mutable std::map<core::StageOccurrenceId, std::optional<core::Mat4>> m_socket_joints;
    // Views read in this callback, by authored output. Transform and lens writes clear them.
    std::map<std::uint32_t, core::Result<core::StageOutputView, core::StageOutputFailure>> m_views;
};

void merge_controller_samples(ControllerSamples& target, const ControllerSamples& source);

} // namespace noveltea::script

#endif // NOVELTEA_SCRIPT_STAGE_CONTROLLER_CONTEXT_HPP
