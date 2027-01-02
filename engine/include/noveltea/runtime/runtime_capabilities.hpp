#pragma once
#ifndef NOVELTEA_RUNTIME_RUNTIME_CAPABILITIES_HPP
#define NOVELTEA_RUNTIME_RUNTIME_CAPABILITIES_HPP

#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/domain_ids.hpp"
#include "noveltea/core/model_playback.hpp"
#include "noveltea/core/result.hpp"
#include "noveltea/core/runtime_world_types.hpp"
#include "noveltea/core/stage_light.hpp"
#include "noveltea/core/stage_parameter.hpp"
#include "noveltea/core/typed_save_slot_id.hpp"
#include "noveltea/runtime/runtime_command_types.hpp"
#include "noveltea/runtime/runtime_identity.hpp"
#include "noveltea/runtime/runtime_query_provider.hpp"
#include "noveltea/runtime/runtime_world.hpp"

#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace noveltea::core {
struct RoomPresentationDraft;
struct SpatialDefinitions;
} // namespace noveltea::core

namespace noveltea::runtime {

class RuntimeCommandGateway;
class RuntimeQueryProvider;

enum class RuntimePresentationOwnerScope : std::uint8_t {
    Scene,
    Session,
    CurrentRoom,
    Room,
    Dialogue,
};

class RuntimeCursorCommandProvider {
public:
    virtual ~RuntimeCursorCommandProvider() = default;

    [[nodiscard]] virtual bool active(CapabilityGeneration generation) const noexcept = 0;
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    set_gameplay_cursor(std::string name) = 0;
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    set_gameplay_cursor_image(core::AssetId asset, std::optional<std::uint32_t> hotspot_x,
                              std::optional<std::uint32_t> hotspot_y) = 0;
    [[nodiscard]] virtual core::Result<void, core::Diagnostics> clear_gameplay_cursor() = 0;
};

class RoomCompositionDraftAccess {
public:
    RoomCompositionDraftAccess() = default;
    // `project` and `spatial` must outlive the access.
    RoomCompositionDraftAccess(const core::CompiledProject& project,
                               core::RoomPresentationDraft& draft) noexcept
        : m_project(&project), m_draft(&draft)
    {
    }
    RoomCompositionDraftAccess(const core::CompiledProject& project,
                               core::RoomPresentationDraft& draft,
                               core::StageMountSlotId stage_slot) noexcept
        : m_project(&project), m_draft(&draft), m_stage_slot(std::move(stage_slot))
    {
    }
    RoomCompositionDraftAccess(core::RoomPresentationDraft& draft,
                               std::unordered_set<std::string> character_ids,
                               std::unordered_set<std::string> interactable_ids,
                               const core::SpatialDefinitions* spatial = nullptr) noexcept
        : m_spatial(spatial), m_draft(&draft), m_character_ids(std::move(character_ids)),
          m_interactable_ids(std::move(interactable_ids)), m_restricted(true)
    {
    }
    RoomCompositionDraftAccess(const RoomCompositionDraftAccess&) = delete;
    RoomCompositionDraftAccess& operator=(const RoomCompositionDraftAccess&) = delete;

    [[nodiscard]] bool active() const noexcept { return m_active; }
    void close() noexcept
    {
        m_active = false;
        m_draft = nullptr;
    }
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_character_visible(const core::CharacterId& character, bool visible);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_interactable_visible(const core::InteractableInstanceId& interactable, bool visible);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_stage_node_visible(const core::StageMountSlotId& slot, std::string_view path, bool visible);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_stage_node_position(const core::StageMountSlotId& slot, std::string_view path,
                            Vec3 position);
    // Sets the given channels. Without a slot, the path must match one Node of the draft, or one
    // Camera when the change sets a lens.
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_stage_node_transform(const std::optional<core::StageMountSlotId>& slot,
                             std::string_view path, const core::StageTransformChange& change);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_stage_node_light(const std::optional<core::StageMountSlotId>& slot, std::string_view path,
                         const core::LightOverride& patch);
    // Without a slot, the path must match one Audio Source Node of the draft.
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_stage_node_audio(const std::optional<core::StageMountSlotId>& slot, std::string_view path,
                         const core::StageAudioWrite& write);
    // Without a slot, the path must match one Particle Emitter Node of the draft.
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_stage_node_particle_emitting(const std::optional<core::StageMountSlotId>& slot,
                                     std::string_view path, std::optional<bool> emitting);
    // Selects a public Camera for one output. Without a slot, the path must match one Camera of the
    // draft. Without an output, selects for the first authored viewport.
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_stage_camera(const std::optional<core::StageMountSlotId>& slot, std::string_view path,
                     const std::optional<core::StageOutputId>& output);
    // Without a slot, the path must match one Composition mount of the draft.
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_stage_node_inputs(const std::optional<core::StageMountSlotId>& slot, std::string_view path,
                          const CompositionInputArguments& arguments);
    [[nodiscard]] core::Result<void, core::Diagnostics> set_stage_node_humanoid(
        const std::optional<core::StageMountSlotId>& slot, std::string_view path,
        core::compiled::ModelPlaybackAction action, std::optional<core::ModelGazeIntent> gaze,
        std::optional<std::vector<core::ModelIkIntent>> ik, std::optional<std::string> expression,
        std::optional<double> expression_weight);

private:
    const core::CompiledProject* m_project = nullptr;
    const core::SpatialDefinitions* m_spatial = nullptr; // For drafts without a project.
    core::RoomPresentationDraft* m_draft = nullptr;
    std::unordered_set<std::string> m_character_ids;
    std::unordered_set<std::string> m_interactable_ids;
    bool m_restricted = false;
    bool m_active = true;
    std::optional<core::StageMountSlotId> m_stage_slot;
};

enum class RuntimeCapabilityProfile : std::uint8_t {
    GameplayScript,
    OnGameReady,
    SynchronousExpression,
    RoomComposition,
    GameplayLayoutEvent,
    // A gameplay Layout during a Stage Activity. Reads gameplay; only the cursor is writable.
    ActivityLayoutEvent,
    ShellLayoutEvent,
    Tooling,
    StaticLayoutInitialization,
    StageControllerAmbient,
    StageControllerActivity
};

enum class RuntimeCapabilityGroup : std::uint8_t {
    Definitions,
    Properties,
    Flow,
    Room,
    Character,
    Interactable,
    Presentation,
    Audio,
    Map,
    Save,
    Game,
    Random,
    TextLog,
    Tooling,
    Cursor,
    Profile,
    Count
};

class RuntimeCapabilityIssuer;

// The owner-thread Layout callback can borrow profile write authority only
// while this lease is open. Copies of the capability cannot outlive it.
using LayoutProfileMutation =
    std::variant<core::UnlockProfileEntryCommand, core::SetProfilePropertyCommand,
                 core::ClearProfilePropertyCommand>;
class LayoutProfileWriteScope final {
public:
    [[nodiscard]] bool active() const noexcept { return m_active; }
    LayoutProfileWriteScope(const LayoutProfileWriteScope&) = delete;
    LayoutProfileWriteScope& operator=(const LayoutProfileWriteScope&) = delete;

private:
    friend class RuntimeSession;
    friend class RuntimeCapabilitySet;
    friend class RuntimeCapabilityIssuer;
    explicit LayoutProfileWriteScope(RuntimeCommandGateway& gateway) noexcept : m_gateway(&gateway)
    {
    }
    [[nodiscard]] std::vector<LayoutProfileMutation> close() noexcept
    {
        m_active = false;
        m_gateway = nullptr;
        return std::exchange(m_mutations, {});
    }

    bool m_active = true;
    RuntimeCommandGateway* m_gateway;
    std::vector<LayoutProfileMutation> m_mutations;
};

// Copyable capability sets retain the callback-local buffer, but closing it
// revokes all copies. Only a clean callback may take the accumulated commands.
class ControllerCommandBatch final {
public:
    explicit ControllerCommandBatch(core::ControllerCommandBatchInput input)
        : m_input(std::move(input))
    {
    }

    [[nodiscard]] bool active() const noexcept { return m_input.has_value(); }
    [[nodiscard]] core::StageOccurrenceId owner() const noexcept { return m_input->occurrence; }
    [[nodiscard]] std::span<const core::ControllerCommand> commands() const noexcept
    {
        return m_input ? std::span<const core::ControllerCommand>(m_input->commands)
                       : std::span<const core::ControllerCommand>{};
    }
    [[nodiscard]] core::Result<void, core::Diagnostics> append(core::ControllerCommand command);
    [[nodiscard]] std::optional<core::ControllerCommandBatchInput> finish() noexcept
    {
        return std::exchange(m_input, std::nullopt);
    }
    void discard() noexcept { m_input.reset(); }

private:
    std::optional<core::ControllerCommandBatchInput> m_input;
};

class RuntimeQueryCapabilities {
public:
    [[nodiscard]] bool has(RuntimeCapabilityGroup group) const noexcept
    {
        return (m_groups & (std::uint64_t{1} << static_cast<std::uint8_t>(group))) != 0;
    }
    [[nodiscard]] CapabilityGeneration generation() const noexcept { return m_generation; }

private:
    friend class RuntimeCapabilitySet;
    friend class RuntimeCapabilityIssuer;
    RuntimeQueryCapabilities(const RuntimeCommandGateway& gateway, std::uint64_t groups,
                             CapabilityGeneration generation) noexcept;
    RuntimeQueryCapabilities(const RuntimeQueryProvider& provider, std::uint64_t groups,
                             CapabilityGeneration generation) noexcept
        : m_provider(&provider), m_groups(groups), m_generation(generation)
    {
    }

    const RuntimeCommandGateway* m_gateway = nullptr;
    const RuntimeQueryProvider* m_provider = nullptr;
    std::uint64_t m_groups = 0;
    CapabilityGeneration m_generation;
};

class RuntimeCommandCapabilities {
public:
    [[nodiscard]] bool has(RuntimeCapabilityGroup group) const noexcept
    {
        return (m_groups & (std::uint64_t{1} << static_cast<std::uint8_t>(group))) != 0;
    }
    [[nodiscard]] CapabilityGeneration generation() const noexcept { return m_generation; }

private:
    friend class RuntimeCapabilitySet;
    friend class RuntimeCapabilityIssuer;
    RuntimeCommandCapabilities(RuntimeCommandGateway* gateway,
                               RuntimeCursorCommandProvider* cursor_commands, std::uint64_t groups,
                               CapabilityGeneration generation) noexcept
        : m_gateway(gateway), m_cursor_commands(cursor_commands), m_groups(groups),
          m_generation(generation)
    {
    }

    RuntimeCommandGateway* m_gateway = nullptr;
    RuntimeCursorCommandProvider* m_cursor_commands = nullptr;
    std::uint64_t m_groups = 0;
    CapabilityGeneration m_generation;
};

class RuntimeCapabilitySet {
public:
    [[nodiscard]] RuntimeCapabilityProfile profile() const noexcept { return m_profile; }
    [[nodiscard]] bool can_query(RuntimeCapabilityGroup group) const noexcept
    {
        return m_queries.has(group);
    }
    [[nodiscard]] bool can_command(RuntimeCapabilityGroup group) const noexcept
    {
        return m_commands.has(group) &&
               (group != RuntimeCapabilityGroup::Profile ||
                m_profile != RuntimeCapabilityProfile::GameplayLayoutEvent ||
                (m_layout_profile_scope && m_layout_profile_scope->active())) &&
               (m_profile != RuntimeCapabilityProfile::StageControllerAmbient ||
                (m_controller_batch && m_controller_batch->active()));
    }
    [[nodiscard]] CapabilityGeneration generation() const noexcept
    {
        return m_queries.generation();
    }
    [[nodiscard]] RoomCompositionDraftAccess* room_composition_draft() const noexcept
    {
        return m_room_composition_draft != nullptr && m_room_composition_draft->active()
                   ? m_room_composition_draft
                   : nullptr;
    }

    [[nodiscard]] core::Result<core::PresentationOwner, core::Diagnostics>
    query_presentation_owner(RuntimeCapabilityGroup group, RuntimePresentationOwnerScope scope,
                             std::optional<core::RoomId> room = std::nullopt) const;
    [[nodiscard]] core::Result<core::PresentationOwner, core::Diagnostics>
    command_presentation_owner(RuntimeCapabilityGroup group, RuntimePresentationOwnerScope scope,
                               std::optional<core::RoomId> room = std::nullopt) const;

    [[nodiscard]] core::Result<core::ProjectDefinitionSummary, core::Diagnostics>
    definition(core::ProjectDefinitionKind kind, std::string id) const;
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    profile_unlocked(const core::UnlockId& id) const;
    [[nodiscard]] core::Result<core::PersistableValue, core::Diagnostics>
    profile_property(const core::ProfilePropertyId& id) const;
    [[nodiscard]] core::Result<core::LayoutStateShape, core::Diagnostics>
    profile_property_shape(const core::ProfilePropertyId& id) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    unlock_profile_entry(const core::UnlockId& id) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_profile_property(const core::ProfilePropertyId& id, core::PersistableValue value) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    clear_profile_property(const core::ProfilePropertyId& id) const;
    [[nodiscard]] core::Result<core::RuntimeValue, core::Diagnostics>
    global_property(const core::PropertyId& id) const;
    [[nodiscard]] core::Result<core::PropertyLookupResult, core::Diagnostics>
    global_property_lookup(const core::PropertyId& id) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_global_property(const core::PropertyId& id, core::RuntimeValue value) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    unset_global_property(const core::PropertyId& id) const;
    [[nodiscard]] core::Result<core::PropertyLookupResult, core::Diagnostics>
    property(const core::PropertyOwnerRef& owner, const core::PropertyId& property) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_property(core::PropertyOwnerRef owner, core::PropertyId property,
                 core::RuntimeValue value) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    unset_property(const core::PropertyOwnerRef& owner, const core::PropertyId& property) const;

    [[nodiscard]] core::Result<core::RoomId, core::Diagnostics>
    create_room(RuntimeInstanceConfigurationRequest source) const;
    [[nodiscard]] core::Result<core::CharacterId, core::Diagnostics>
    create_character(RuntimeInstanceConfigurationRequest source,
                     core::CharacterWorldLocation location = core::compiled::UnplacedLocation{},
                     bool enabled = true, bool visible = true) const;
    [[nodiscard]] core::Result<InteractableQuantityMutation, core::Diagnostics>
    create_interactable_quantity(core::InteractableDefinitionId definition, std::uint64_t quantity,
                                 core::compiled::InteractableLocation location, bool enabled = true,
                                 bool visible = true,
                                 InteractableRoomPresentationPolicy presentation =
                                     InteractableRoomPresentationPolicy::Resolve) const;
    [[nodiscard]] core::Result<InteractableQuantityMutation, core::Diagnostics>
    split_interactable_quantity(core::InteractableInstanceId source, std::uint64_t quantity) const;
    [[nodiscard]] core::Result<InteractableQuantityMutation, core::Diagnostics>
    merge_interactable_quantities(core::InteractableInstanceId receiver,
                                  core::InteractableInstanceId donor) const;
    [[nodiscard]] core::Result<InteractableQuantityMutation, core::Diagnostics>
    transfer_interactable_quantity(core::InteractableInstanceId source, std::uint64_t quantity,
                                   core::compiled::InteractableLocation location) const;
    [[nodiscard]] core::Result<InteractableQuantityMutation, core::Diagnostics>
    transfer_interactable_quantity(InteractableQuantityFilter filter, std::uint64_t quantity,
                                   core::compiled::InteractableLocation location) const;
    [[nodiscard]] core::Result<InteractableQuantityMutation, core::Diagnostics>
    add_interactable_quantity(core::InteractableDefinitionId definition, std::uint64_t quantity,
                              core::compiled::InteractableLocation location) const;
    [[nodiscard]] core::Result<InteractableQuantityMutation, core::Diagnostics>
    consume_interactable_quantity(core::InteractableInstanceId instance,
                                  std::uint64_t quantity) const;
    [[nodiscard]] core::Result<InteractableQuantityMutation, core::Diagnostics>
    consume_interactable_quantity(InteractableQuantityFilter filter, std::uint64_t quantity) const;
    [[nodiscard]] core::Result<std::uint64_t, core::Diagnostics>
    aggregate_interactable_quantity(const InteractableQuantityFilter& filter) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    replace_instance_configuration(core::GameplayInstanceRef instance,
                                   RuntimeInstanceConfigurationRequest source) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    clear_instance_configuration(core::GameplayInstanceRef instance) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    retarget_room_exit(core::RoomId room, core::RoomExitId exit, core::RoomId target) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    destroy_instance(core::GameplayInstanceRef instance) const;
    [[nodiscard]] core::Result<core::RuntimeInstanceProvenance, core::Diagnostics>
    instance_provenance(const core::GameplayInstanceRef& instance) const;
    [[nodiscard]] core::Result<core::compiled::InteractableLocation, core::Diagnostics>
    interactable_location(const core::InteractableInstanceId& interactable) const;
    [[nodiscard]] core::Result<std::uint64_t, core::Diagnostics>
    interactable_quantity(const core::InteractableInstanceId& interactable) const;
    [[nodiscard]] core::Result<core::CharacterWorldLocation, core::Diagnostics>
    character_location(const core::CharacterId& character) const;
    [[nodiscard]] core::Result<void, core::Diagnostics> request_interactable_location(
        core::InteractableInstanceId interactable, core::compiled::InteractableLocation target,
        bool require_drop = false, std::optional<core::DropSelection> drop = std::nullopt) const;
    [[nodiscard]] core::Result<InteractableVisibilityObservation, core::Diagnostics>
    interactable_visibility(const core::InteractableInstanceId& interactable) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    move_interactable_offscreen(const core::InteractableInstanceId& interactable,
                                const core::RoomId& room, const core::StageMountSlotId& mount,
                                const core::StageNodePath& node,
                                RuntimePublicationRevision revision) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_character_location(core::CharacterId character,
                               core::CharacterWorldLocation target) const;

    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_navigation(core::compiled::RoomExitRef exit) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_transient(core::SceneId scene) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_transient(core::DialogueId dialogue) const;
    [[nodiscard]] core::Result<void, core::Diagnostics> request_child(core::SceneId scene) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_child(core::DialogueId dialogue) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_tail_replacement(core::FlowTarget target) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_notification(std::string message) const;
    [[nodiscard]] core::Result<void, core::Diagnostics> seed_random(std::uint64_t seed) const;
    [[nodiscard]] core::Result<std::int64_t, core::Diagnostics>
    random_integer(std::int64_t minimum, std::int64_t maximum) const;
    [[nodiscard]] core::Result<double, core::Diagnostics> random_unit() const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    activate_map_connection(core::MapId map, core::MapConnectionId connection) const;

    [[nodiscard]] core::Result<std::optional<core::LayoutId>, core::Diagnostics>
    layout(core::compiled::LayoutSlot slot) const;
    [[nodiscard]] core::Result<void, core::Diagnostics> set_layout(core::compiled::LayoutSlot slot,
                                                                   core::LayoutId layout) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    clear_layout(core::compiled::LayoutSlot slot) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_mounted_stage(core::DesiredMountedStage value) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_mounted_stage(core::StageMountKey key) const;
    [[nodiscard]] core::Result<std::optional<core::DesiredMountedStage>, core::Diagnostics>
    mounted_stage(const core::StageMountKey& key) const;
    [[nodiscard]] core::Result<core::StageNodeKey, core::Diagnostics>
    resolve_hud_controller(const StageMountSelector& mount, const core::StageNodePath& path,
                           const core::LayoutId& layout) const;
    [[nodiscard]] core::Result<core::StageMountKey, core::Diagnostics>
    resolve_feed_binding(const StageMountSelector& mount,
                         const core::RenderSurfaceId& surface) const;
    // The latest committed publication: resolved values with their saved overrides, without queued
    // commands, unfinished easing, motion, Controllers or Reactive Drivers.
    [[nodiscard]] core::Result<core::StageNodePath, core::Diagnostics>
    stage_camera(const StageMountSelector& mount,
                 const std::optional<core::StageOutputId>& output) const;
    [[nodiscard]] core::Result<core::Transform, core::Diagnostics>
    stage_transform(const StageMountSelector& mount, const core::StageNodePath& path) const;
    [[nodiscard]] core::Result<core::CameraLens, core::Diagnostics>
    stage_camera_lens(const StageMountSelector& mount, const core::StageNodePath& path) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_stage_parameters(const core::StageId& stage, core::StageNodePath path,
                         core::StageParameterOverride patch) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_stage_audio(const core::StageId& stage, core::StageNodePath path,
                    core::StageAudioWrite write) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_particle_emitting(const core::StageId& stage, core::StageNodePath path,
                          std::optional<bool> emitting) const;
    // Both return whether the calling script must yield. Only a yield-capable profile may await.
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    set_stage_transform(const StageMountSelector& mount, core::StageNodePath path,
                        core::StageTransformChange change, StageChangeTiming timing,
                        bool await_completion) const;
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    set_stage_camera(const StageMountSelector& mount, std::optional<core::StageOutputId> output,
                     std::optional<core::StageNodePath> camera,
                     std::optional<core::compiled::CameraSelectionOwner> selection_owner,
                     StageChangeTiming timing, bool await_completion) const;
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    set_composition_inputs(const core::StageId& stage, core::StageNodePath path,
                           const CompositionInputArguments& arguments, StageChangeTiming timing,
                           bool await_completion) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_stage_light(const core::StageId& stage, core::StageNodePath path,
                    core::LightOverride patch) const;
    [[nodiscard]] core::Result<StageMotionPosition, core::Diagnostics>
    stage_playback(core::PresentationOwner owner,
                   const core::compiled::StageMotionInstructionTarget& target,
                   const PlaybackIdentity* expected, const StageMotionControl* control) const;
    [[nodiscard]] core::Result<bool, core::Diagnostics> register_stage_playback_wait(
        core::PresentationOwner owner, const core::compiled::StageMotionInstructionTarget& target,
        const PlaybackIdentity* expected, const PlaybackWaitSpec& wait) const;
    [[nodiscard]] core::Result<std::optional<PlayVideoOutcome>, core::Diagnostics>
    take_last_playback_wait_outcome() const;
    [[nodiscard]] core::Result<std::uint64_t, core::Diagnostics>
    subscribe_stage_playback(core::PresentationOwner target_owner,
                             const core::compiled::StageMotionInstructionTarget& target,
                             const PlaybackIdentity* expected,
                             core::PresentationOwner subscription_owner, PlaybackEventKind event,
                             std::optional<std::string> marker_filter = std::nullopt) const;
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    unsubscribe_stage_playback(std::uint64_t subscription_id) const;
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_playback(const core::CinematicPlaybackFilter& filter,
                       const PlaybackIdentity* expected, const StageMotionControl* control) const;
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_audio_control(core::PresentationOperationId operation,
                            const PlaybackIdentity* expected, std::optional<float> volume,
                            std::optional<bool> muted) const;
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    register_cinematic_playback_wait(core::PresentationOperationId operation,
                                     const PlaybackIdentity* expected,
                                     const PlaybackWaitSpec& wait) const;
    [[nodiscard]] core::Result<std::uint64_t, core::Diagnostics> subscribe_cinematic_playback(
        core::PresentationOperationId operation, const PlaybackIdentity* expected,
        core::PresentationOwner subscription_owner, PlaybackEventKind event,
        std::optional<std::string> marker_filter = std::nullopt) const;
    [[nodiscard]] core::Result<core::PresentationOperationId, core::Diagnostics>
    scene_video_event_operation(const core::SceneStepId& event) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    apply_model_playback(core::PresentationOwner owner,
                         core::compiled::ModelPlaybackCommand command) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_mounted_layout(core::DesiredMountedLayout value,
                          std::optional<LayoutFadeRequest> entrance = std::nullopt) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_mounted_layout(core::MountedLayoutPresentationKey key, core::PresentationOwner owner,
                          std::optional<LayoutFadeRequest> exit = std::nullopt) const;
    [[nodiscard]] core::Result<std::optional<core::DesiredMountedLayout>, core::Diagnostics>
    mounted_layout(const core::MountedLayoutPresentationKey& key,
                   const core::PresentationOwner& owner) const;

    [[nodiscard]] core::Result<void, core::Diagnostics> set_gameplay_cursor(std::string name) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor_image(core::AssetId asset,
                              std::optional<std::uint32_t> hotspot_x = std::nullopt,
                              std::optional<std::uint32_t> hotspot_y = std::nullopt) const;
    [[nodiscard]] core::Result<void, core::Diagnostics> clear_gameplay_cursor() const;

    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_background_override(core::DesiredBackgroundOverride value) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_background_override(core::PresentationOwner owner) const;
    [[nodiscard]] core::Result<std::optional<core::DesiredBackgroundOverride>, core::Diagnostics>
    background_override(const core::PresentationOwner& owner) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_actor_presentation(core::DesiredActorPresentation value) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_actor_presentation(core::ActorPresentationKey key, core::PresentationOwner owner) const;
    [[nodiscard]] core::Result<std::optional<core::DesiredActorPresentation>, core::Diagnostics>
    actor_presentation(const core::ActorPresentationKey& key,
                       const core::PresentationOwner& owner) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_presentation_prop(core::DesiredPresentationProp value) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_presentation_prop(core::PresentationPropInstanceId instance,
                             core::PresentationOwner owner) const;
    [[nodiscard]] core::Result<std::optional<core::DesiredPresentationProp>, core::Diagnostics>
    presentation_prop(const core::PresentationPropInstanceId& instance,
                      const core::PresentationOwner& owner) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_presentation_environment(core::DesiredPresentationEnvironment value) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_presentation_environment(core::PresentationEnvironmentInstanceId instance,
                                    core::PresentationOwner owner) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_presentation_environments(core::PresentationEnvironmentStopKey stop_key,
                                     core::PresentationOwner owner) const;
    [[nodiscard]] core::Result<std::optional<core::DesiredPresentationEnvironment>,
                               core::Diagnostics>
    presentation_environment(const core::PresentationEnvironmentInstanceId& instance,
                             const core::PresentationOwner& owner) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_motion_selection(core::DesiredMotionSelection value) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_motion_selection(core::MotionSelectionTarget target,
                            core::PresentationOwner owner) const;
    [[nodiscard]] core::Result<void, core::Diagnostics> request_motion(MotionRequest request) const;
    [[nodiscard]] core::Result<PlayVideoStarted, core::Diagnostics>
    request_play_video(PlayVideoRequest request) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_cinematic_control(CinematicControlCommand command) const;
    [[nodiscard]] core::Result<std::optional<PlayVideoOutcome>, core::Diagnostics>
    take_last_play_video_outcome() const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_material_selection(core::DesiredMaterialSelection value) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_material_selection(core::MaterialSelectionTarget target,
                              core::PresentationOwner owner) const;
    [[nodiscard]] core::Result<std::optional<core::DesiredMaterialSelection>, core::Diagnostics>
    material_selection(const core::MaterialSelectionTarget& target,
                       const core::PresentationOwner& owner) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_material_parameter(core::DesiredMaterialParameter value) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_material_parameter(core::MaterialParameterTarget occurrence,
                              core::PresentationOwner owner, core::MaterialId material,
                              std::string parameter) const;
    [[nodiscard]] core::Result<std::optional<core::DesiredMaterialParameter>, core::Diagnostics>
    material_parameter(const core::MaterialParameterTarget& occurrence,
                       const core::PresentationOwner& owner, const core::MaterialId& material,
                       std::string_view parameter) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_postprocess_effect(core::DesiredPostprocessEffect value) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_postprocess_effect(core::PostprocessEffectInstanceId instance,
                              core::PresentationOwner owner) const;
    [[nodiscard]] core::Result<std::optional<core::DesiredPostprocessEffect>, core::Diagnostics>
    postprocess_effect(const core::PostprocessEffectInstanceId& instance,
                       const core::PresentationOwner& owner) const;

    [[nodiscard]] core::Result<bool, core::Diagnostics> gameplay_paused() const;
    [[nodiscard]] core::Result<std::string, core::Diagnostics> locale() const;
    [[nodiscard]] core::Result<void, core::Diagnostics> set_gameplay_paused(bool paused) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    restart(core::PersistableValue startup_context, bool show_title = false) const;

    [[nodiscard]] core::Result<void, core::Diagnostics> request_audio(
        core::compiled::AudioAction action, core::compiled::AudioPurpose purpose,
        std::optional<core::AssetId> asset, std::chrono::milliseconds fade, double gain, double pan,
        bool await_completion,
        core::compiled::AudioCausality causality = core::compiled::AudioCausality::Causal,
        core::compiled::AudioPausePolicy pause_policy = core::compiled::AudioPausePolicy::Gameplay,
        core::compiled::AudioSkipBehavior skip_behavior =
            core::compiled::AudioSkipBehavior::Suppress,
        std::optional<std::uint64_t> start_ms = std::nullopt,
        std::optional<core::CharacterId> speaker = {}, bool speech_sync = true, bool duck = true,
        std::optional<core::compiled::AudioSpatialBinding> spatial_binding = {}) const;
    [[nodiscard]] core::Result<std::size_t, core::Diagnostics>
    seek_audio(core::AudioSeekSelection selection, std::optional<core::PresentationOwner> owner,
               std::uint64_t time_ms) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_desired_audio(core::DesiredAudioInstance value) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_desired_audio(core::DesiredAudioInstanceId instance,
                         core::PresentationOwner owner) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_desired_audio_purpose(core::compiled::AudioPurpose purpose,
                                 core::PresentationOwner owner) const;
    [[nodiscard]] core::Result<std::optional<core::DesiredAudioInstance>, core::Diagnostics>
    desired_audio(const core::DesiredAudioInstanceId& instance,
                  const core::PresentationOwner& owner) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_desired_audio_filter(core::DesiredAudioFilter value, std::uint32_t fade_ms) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_desired_audio_filter(core::PresentationOwner owner, core::AudioFilterTarget target,
                                std::optional<core::AudioFilterKind> kind,
                                std::uint32_t fade_ms) const;
    [[nodiscard]] core::Result<std::vector<core::DesiredAudioFilter>, core::Diagnostics>
    audio_filter_state(const core::PresentationOwner& owner, const core::AudioFilterTarget& target,
                       std::optional<core::AudioFilterKind> kind, bool effective) const;

    [[nodiscard]] core::Result<void, core::Diagnostics>
    append_text_log(core::TextLogEntry entry) const;
    [[nodiscard]] core::Result<void, core::Diagnostics> clear_text_log() const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_composed_character_visible(const core::CharacterId& character, bool visible) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_composed_interactable_visible(const core::InteractableInstanceId& interactable,
                                      bool visible) const;

    [[nodiscard]] core::Result<void, core::Diagnostics> continue_game() const;
    [[nodiscard]] core::Result<void, core::Diagnostics> choose(std::size_t zero_based_index) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    navigate(std::size_t zero_based_index) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    select_interactable(core::InteractableInstanceId interactable) const;
    [[nodiscard]] core::Result<void, core::Diagnostics> clear_selection() const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    run_interaction(core::VerbId verb, std::vector<core::InteractionSubjectBinding> bindings) const;
    [[nodiscard]] core::Result<void, core::Diagnostics> save(core::TypedSaveSlotId slot) const;
    [[nodiscard]] core::Result<void, core::Diagnostics> load(core::TypedSaveSlotId slot) const;
    [[nodiscard]] core::Result<void, core::Diagnostics> autosave() const;
    [[nodiscard]] core::Result<void, core::Diagnostics> block_rollback() const;

private:
    friend class RuntimeCapabilityIssuer;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    buffer_controller_property(core::ControllerPropertyCommand command) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    buffer_controller_state(RuntimeCapabilityGroup group,
                            core::ControllerStateCommand command) const;
    [[nodiscard]] core::Result<core::ControllerWorldResult, core::Diagnostics>
    buffer_controller_world(RuntimeCapabilityGroup group,
                            core::ControllerWorldOperation operation) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    buffer_controller_transition(RuntimeCapabilityGroup group,
                                 core::ControllerTransition transition) const;
    [[nodiscard]] core::Result<const RuntimeQueryProvider*, core::Diagnostics>
    require_provider(RuntimeCapabilityGroup group, std::string_view operation) const;
    [[nodiscard]] core::Result<const RuntimeCommandGateway*, core::Diagnostics>
    require_query(RuntimeCapabilityGroup group, std::string_view operation) const;
    [[nodiscard]] core::Result<RuntimeCommandGateway*, core::Diagnostics>
    require_command(RuntimeCapabilityGroup group, std::string_view operation) const;
    [[nodiscard]] core::Result<RuntimeCommandGateway*, core::Diagnostics>
    require_stage_change(std::string_view operation, bool await_completion) const;
    [[nodiscard]] core::Result<RuntimeCursorCommandProvider*, core::Diagnostics>
    require_cursor_command(std::string_view operation) const;
    [[nodiscard]] const RuntimeCommandGateway*
    query_gateway(RuntimeCapabilityGroup group) const noexcept
    {
        return m_queries.has(group) ? m_queries.m_gateway : nullptr;
    }
    [[nodiscard]] RuntimeCommandGateway*
    command_gateway(RuntimeCapabilityGroup group) const noexcept
    {
        return m_commands.has(group) ? m_commands.m_gateway : nullptr;
    }
    [[nodiscard]] RuntimeCursorCommandProvider*
    cursor_command_provider(RuntimeCapabilityGroup group) const noexcept
    {
        return group == RuntimeCapabilityGroup::Cursor && m_commands.has(group)
                   ? m_commands.m_cursor_commands
                   : nullptr;
    }
    [[nodiscard]] const RuntimeQueryProvider*
    query_provider(RuntimeCapabilityGroup group) const noexcept
    {
        return m_queries.has(group) ? m_queries.m_provider : nullptr;
    }
    RuntimeCapabilitySet(RuntimeCapabilityProfile profile, RuntimeQueryCapabilities queries,
                         RuntimeCommandCapabilities commands,
                         RoomCompositionDraftAccess* room_composition_draft) noexcept
        : m_profile(profile), m_queries(queries), m_commands(commands),
          m_room_composition_draft(room_composition_draft)
    {
    }

    RuntimeCapabilityProfile m_profile;
    RuntimeQueryCapabilities m_queries;
    RuntimeCommandCapabilities m_commands;
    RoomCompositionDraftAccess* m_room_composition_draft = nullptr;
    std::shared_ptr<ControllerCommandBatch> m_controller_batch;
    std::shared_ptr<LayoutProfileWriteScope> m_layout_profile_scope;
};

struct RuntimeCapabilityProfileDescriptor {
    RuntimeCapabilityProfile profile;
    std::uint64_t query_groups = 0;
    std::uint64_t command_groups = 0;
    bool may_yield = false;
    bool admits_room_composition_draft = false;
    auto operator<=>(const RuntimeCapabilityProfileDescriptor&) const = default;
};

[[nodiscard]] constexpr std::uint64_t capability_bit(RuntimeCapabilityGroup group) noexcept
{
    return std::uint64_t{1} << static_cast<std::uint8_t>(group);
}

static_assert(static_cast<std::uint8_t>(RuntimeCapabilityGroup::Count) <= 64);

[[nodiscard]] constexpr RuntimeCapabilityProfileDescriptor
describe(RuntimeCapabilityProfile profile) noexcept
{
    using G = RuntimeCapabilityGroup;
    const auto all_gameplay_queries =
        capability_bit(G::Definitions) | capability_bit(G::Properties) | capability_bit(G::Flow) |
        capability_bit(G::Room) | capability_bit(G::Character) | capability_bit(G::Interactable) |
        capability_bit(G::Presentation) | capability_bit(G::Audio) | capability_bit(G::Map) |
        capability_bit(G::Save) | capability_bit(G::Game) | capability_bit(G::Random) |
        capability_bit(G::TextLog) | capability_bit(G::Cursor) | capability_bit(G::Profile);
    const auto gameplay_commands = all_gameplay_queries & ~capability_bit(G::Definitions);
    const auto expression_queries = capability_bit(G::Definitions) | capability_bit(G::Properties) |
                                    capability_bit(G::Room) | capability_bit(G::Character) |
                                    capability_bit(G::Interactable) | capability_bit(G::Game) |
                                    capability_bit(G::TextLog) | capability_bit(G::Profile);

    switch (profile) {
    case RuntimeCapabilityProfile::GameplayScript:
        return {profile, all_gameplay_queries, gameplay_commands, true, false};
    case RuntimeCapabilityProfile::OnGameReady:
        return {profile, all_gameplay_queries, 0, false, false};
    case RuntimeCapabilityProfile::SynchronousExpression:
    case RuntimeCapabilityProfile::StaticLayoutInitialization:
    case RuntimeCapabilityProfile::StageControllerActivity:
        return {profile, expression_queries, 0, false, false};
    case RuntimeCapabilityProfile::StageControllerAmbient:
        return {profile,
                expression_queries | capability_bit(G::Presentation) | capability_bit(G::Audio),
                capability_bit(G::Properties) | capability_bit(G::Interactable) |
                    capability_bit(G::Character) | capability_bit(G::Presentation) |
                    capability_bit(G::Audio) | capability_bit(G::Room) | capability_bit(G::Flow),
                false, false};
    case RuntimeCapabilityProfile::RoomComposition:
        return {profile, expression_queries, 0, false, true};
    case RuntimeCapabilityProfile::GameplayLayoutEvent:
        // Layout events receive write authority only through a callback admission boundary.
        return {profile, all_gameplay_queries, gameplay_commands & ~capability_bit(G::Profile),
                false, false};
    case RuntimeCapabilityProfile::ActivityLayoutEvent:
        return {profile, all_gameplay_queries, capability_bit(G::Cursor), false, false};
    case RuntimeCapabilityProfile::ShellLayoutEvent:
        return {profile,
                capability_bit(G::Save) | capability_bit(G::Game) | capability_bit(G::Profile),
                capability_bit(G::Save) | capability_bit(G::Game) | capability_bit(G::Cursor),
                false, false};
    case RuntimeCapabilityProfile::Tooling:
        return {profile, all_gameplay_queries | capability_bit(G::Tooling),
                (gameplay_commands & ~capability_bit(G::Profile)) | capability_bit(G::Tooling),
                false, false};
    }
    return {profile, 0, 0, false, false};
}

[[nodiscard]] constexpr bool is_valid(RuntimeCapabilityProfile profile) noexcept
{
    switch (profile) {
    case RuntimeCapabilityProfile::GameplayScript:
    case RuntimeCapabilityProfile::OnGameReady:
    case RuntimeCapabilityProfile::SynchronousExpression:
    case RuntimeCapabilityProfile::RoomComposition:
    case RuntimeCapabilityProfile::GameplayLayoutEvent:
    case RuntimeCapabilityProfile::ActivityLayoutEvent:
    case RuntimeCapabilityProfile::ShellLayoutEvent:
    case RuntimeCapabilityProfile::Tooling:
    case RuntimeCapabilityProfile::StaticLayoutInitialization:
    case RuntimeCapabilityProfile::StageControllerAmbient:
    case RuntimeCapabilityProfile::StageControllerActivity:
        return true;
    }
    return false;
}

class RuntimeCapabilityIssuer {
public:
    RuntimeCapabilityIssuer(RuntimeCommandGateway& gateway,
                            CapabilityGeneration generation) noexcept;

    RuntimeCapabilityIssuer(RuntimeQueryProvider& queries, CapabilityGeneration generation) noexcept
        : m_queries(queries), m_generation(generation)
    {
    }

    RuntimeCapabilityIssuer(RuntimeQueryProvider& queries, RuntimeCursorCommandProvider& cursors,
                            CapabilityGeneration generation) noexcept
        : m_queries(queries), m_cursor_commands(&cursors), m_generation(generation)
    {
    }

    [[nodiscard]] std::optional<RuntimeCapabilitySet>
    issue(RuntimeCapabilityProfile profile) const noexcept
    {
        if (!is_valid(profile) || profile == RuntimeCapabilityProfile::StageControllerAmbient) {
            return std::nullopt;
        }
        const auto descriptor = describe(profile);
        if (descriptor.admits_room_composition_draft) {
            return std::nullopt;
        }
        return make(profile, descriptor, nullptr);
    }

    [[nodiscard]] RuntimeCapabilitySet
    issue_layout_profile_event(std::shared_ptr<LayoutProfileWriteScope> scope) const noexcept
    {
        const auto profile = RuntimeCapabilityProfile::GameplayLayoutEvent;
        auto descriptor = describe(profile);
        if (scope && scope->active() && scope->m_gateway == m_commands)
            descriptor.command_groups |= capability_bit(RuntimeCapabilityGroup::Profile);
        else
            scope.reset();
        auto capabilities = make(profile, descriptor, nullptr);
        capabilities.m_layout_profile_scope = std::move(scope);
        return capabilities;
    }

    [[nodiscard]] RuntimeCapabilitySet
    issue_controller_ambient(std::shared_ptr<ControllerCommandBatch> batch) const noexcept
    {
        const auto profile = RuntimeCapabilityProfile::StageControllerAmbient;
        auto capabilities = make(profile, describe(profile), nullptr);
        capabilities.m_controller_batch = std::move(batch);
        return capabilities;
    }

    [[nodiscard]] RuntimeCapabilitySet
    issue_room_composition(RoomCompositionDraftAccess& draft) const noexcept
    {
        const auto profile = RuntimeCapabilityProfile::RoomComposition;
        return make(profile, describe(profile), &draft);
    }

private:
    [[nodiscard]] RuntimeCapabilitySet make(RuntimeCapabilityProfile profile,
                                            const RuntimeCapabilityProfileDescriptor& descriptor,
                                            RoomCompositionDraftAccess* draft) const noexcept
    {
        return RuntimeCapabilitySet(
            profile,
            m_commands
                ? RuntimeQueryCapabilities(*m_commands, descriptor.query_groups, m_generation)
                : RuntimeQueryCapabilities(m_queries, descriptor.query_groups, m_generation),
            RuntimeCommandCapabilities(
                m_commands, m_cursor_commands,
                m_commands ? descriptor.command_groups
                           : (m_cursor_commands ? descriptor.command_groups &
                                                      capability_bit(RuntimeCapabilityGroup::Cursor)
                                                : 0),
                m_generation),
            draft);
    }

    RuntimeQueryProvider& m_queries;
    RuntimeCommandGateway* m_commands = nullptr;
    RuntimeCursorCommandProvider* m_cursor_commands = nullptr;
    CapabilityGeneration m_generation;
};

} // namespace noveltea::runtime

#endif // NOVELTEA_RUNTIME_RUNTIME_CAPABILITIES_HPP
