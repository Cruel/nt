#pragma once
#ifndef NOVELTEA_RUNTIME_RUNTIME_COMMAND_GATEWAY_HPP
#define NOVELTEA_RUNTIME_RUNTIME_COMMAND_GATEWAY_HPP

#include "noveltea/runtime/runtime_query_provider.hpp"

#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/flow_executor.hpp"
#include "noveltea/core/property_resolver.hpp"
#include "noveltea/core/runtime_capability_types.hpp"
#include "noveltea/core/runtime_world_types.hpp"
#include "noveltea/runtime/runtime_capabilities.hpp"
#include "noveltea/runtime/runtime_commands.hpp"
#include "noveltea/runtime/runtime_contracts.hpp"
#include "noveltea/runtime/runtime_world.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace noveltea::core {
class SessionState;
struct RuntimeInputMessage;
} // namespace noveltea::core

namespace noveltea::runtime {

class RuntimeProfileProgression;

class RuntimeCommandGatewayServices {
public:
    virtual ~RuntimeCommandGatewayServices() = default;
    virtual void inject_stage_impulse(const core::StageNodeKey&, const core::StageImpulse&) {}
    virtual void trigger_particle_burst(const core::StageNodeKey&, std::uint32_t) {}
    [[nodiscard]] virtual core::Result<StageMotionPosition, core::Diagnostics>
    stage_playback(const core::StageNodeKey&, core::StageOccurrenceId, const PlaybackIdentity*,
                   const StageMotionControl*)
    {
        return core::Result<StageMotionPosition, core::Diagnostics>::failure(
            {{"playback.unavailable", "Stage playback is unavailable."}});
    }
    [[nodiscard]] virtual core::Result<bool, core::Diagnostics>
    validate_stage_playback_wait(const core::StageNodeKey&, core::StageOccurrenceId,
                                 const PlaybackIdentity*, const StageMotionControl*,
                                 const PlaybackWaitSpec&)
    {
        return core::Result<bool, core::Diagnostics>::failure(
            {{"playback.unavailable", "Stage playback wait is unavailable."}});
    }
    [[nodiscard]] virtual core::Result<bool, core::Diagnostics>
    register_stage_playback_wait(const core::StageNodeKey&, core::StageOccurrenceId,
                                 const PlaybackIdentity*, const PlaybackWaitSpec&,
                                 std::optional<core::PresentationFlowCompletion>)
    {
        return core::Result<bool, core::Diagnostics>::failure(
            {{"playback.unavailable", "Stage playback wait is unavailable."}});
    }
    [[nodiscard]] virtual std::optional<PlayVideoOutcome> take_last_playback_wait_outcome()
    {
        return std::nullopt;
    }
    [[nodiscard]] virtual core::Result<std::uint64_t, core::Diagnostics>
    subscribe_stage_playback(const core::StageNodeKey&, core::StageOccurrenceId,
                             const PlaybackIdentity*, const core::PresentationOwner&,
                             PlaybackEventKind, std::optional<std::string>)
    {
        return core::Result<std::uint64_t, core::Diagnostics>::failure(
            {{"playback.unavailable", "Stage playback callbacks are unavailable."}});
    }
    [[nodiscard]] virtual bool unsubscribe_stage_playback(std::uint64_t) { return false; }
    [[nodiscard]] virtual core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_playback(const core::CinematicPlaybackFilter&, const PlaybackIdentity*,
                       const StageMotionControl*)
    {
        return core::Result<core::CinematicPlaybackStatus, core::Diagnostics>::failure(
            {{"playback.unavailable", "Cinematic playback is unavailable."}});
    }
    [[nodiscard]] virtual core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_audio_control(core::PresentationOperationId, const PlaybackIdentity*,
                            std::optional<float>, std::optional<bool>)
    {
        return core::Result<core::CinematicPlaybackStatus, core::Diagnostics>::failure(
            {{"playback.unavailable", "Cinematic playback is unavailable."}});
    }
    [[nodiscard]] virtual core::Result<bool, core::Diagnostics>
    validate_cinematic_playback_wait(core::PresentationOperationId, const PlaybackIdentity*,
                                     const StageMotionControl*, const PlaybackWaitSpec&)
    {
        return core::Result<bool, core::Diagnostics>::failure(
            {{"playback.unavailable", "Cinematic playback wait is unavailable."}});
    }
    [[nodiscard]] virtual core::Result<bool, core::Diagnostics>
    register_cinematic_playback_wait(core::PresentationOperationId, const PlaybackIdentity*,
                                     const PlaybackWaitSpec&,
                                     std::optional<core::PresentationFlowCompletion>)
    {
        return core::Result<bool, core::Diagnostics>::failure(
            {{"playback.unavailable", "Cinematic playback wait is unavailable."}});
    }
    [[nodiscard]] virtual core::Result<std::uint64_t, core::Diagnostics>
    subscribe_cinematic_playback(core::PresentationOperationId, const PlaybackIdentity*,
                                 const core::PresentationOwner&, PlaybackEventKind,
                                 std::optional<std::string>)
    {
        return core::Result<std::uint64_t, core::Diagnostics>::failure(
            {{"playback.unavailable", "Cinematic playback callbacks are unavailable."}});
    }
    [[nodiscard]] virtual std::optional<core::PresentationOperationId>
    scene_video_event_operation(const core::FlowFrameId&, const core::SceneId&,
                                const core::SceneStepId&) const noexcept
    {
        return std::nullopt;
    }

    [[nodiscard]] virtual StageChangeContext stage_change_context() const = 0;
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    request_motion(MotionRequest request) = 0;
    [[nodiscard]] virtual core::Result<PlayVideoStarted, core::Diagnostics>
    request_play_video(PlayVideoRequest request) = 0;
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    request_cinematic_control(CinematicControlCommand command) = 0;
    [[nodiscard]] virtual std::optional<PlayVideoOutcome> take_last_play_video_outcome() = 0;

    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    request_audio(core::compiled::AudioAction action, core::compiled::AudioPurpose purpose,
                  std::optional<core::AssetId> asset, std::chrono::milliseconds fade, double gain,
                  double pan, bool await_completion, core::compiled::AudioCausality causality,
                  core::compiled::AudioPausePolicy pause_policy,
                  core::compiled::AudioSkipBehavior skip_behavior,
                  std::optional<std::uint64_t> start_ms, std::optional<core::CharacterId> speaker,
                  bool speech_sync, bool duck,
                  std::optional<core::compiled::AudioSpatialBinding> spatial_binding) = 0;
    [[nodiscard]] virtual core::Result<std::size_t, core::Diagnostics>
    seek_audio(core::AudioSeekTarget target, std::uint64_t time_ms) = 0;
    [[nodiscard]] virtual const core::TypedRuntimeUIViewState& current_view() const noexcept = 0;
    [[nodiscard]] virtual const core::StageSnapshot& controller_stage_snapshot() const noexcept = 0;
    [[nodiscard]] virtual bool stage_channel_write_active(std::uint64_t) const noexcept
    {
        return false;
    }
    [[nodiscard]] virtual std::shared_ptr<const core::ModelPoseInputs>
    model_playback_source(const core::StageNodeKey&) const
    {
        return {};
    }
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    set_gameplay_cursor(std::string name) = 0;
    [[nodiscard]] virtual core::Result<void, core::Diagnostics>
    set_gameplay_cursor_image(core::AssetId asset, std::optional<std::uint32_t> hotspot_x,
                              std::optional<std::uint32_t> hotspot_y) = 0;
    [[nodiscard]] virtual core::Result<void, core::Diagnostics> clear_gameplay_cursor() = 0;
    virtual void queue_input(core::RuntimeInputMessage input) = 0;
    [[nodiscard]] virtual core::Result<InteractableVisibilityObservation, core::Diagnostics>
    interactable_visibility(const core::InteractableInstanceId& interactable) const = 0;
};

class RuntimeCommandGateway final : public RuntimeQueryProvider,
                                    public RuntimeCursorCommandProvider {
public:
    RuntimeCommandGateway(const core::CompiledProject& project, core::SessionState& state,
                          RuntimeWorld& world, CapabilityGeneration generation) noexcept;

    RuntimeCommandGateway(const RuntimeCommandGateway&) = delete;
    RuntimeCommandGateway& operator=(const RuntimeCommandGateway&) = delete;

    [[nodiscard]] core::Result<void, core::Diagnostics> request_motion(MotionRequest request);
    [[nodiscard]] core::Result<PlayVideoStarted, core::Diagnostics>
    request_play_video(PlayVideoRequest request);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_cinematic_control(CinematicControlCommand command);
    [[nodiscard]] std::optional<PlayVideoOutcome> take_last_play_video_outcome();

    [[nodiscard]] const core::CompositionInputs*
    published_composition_inputs(const core::StageNodeKey& key) const;
    // Replaces `look_at` with a rotation solved from the published Stage and the transforms that
    // `state` saves.
    [[nodiscard]] core::Result<core::StageTransformChange, core::Diagnostics>
    solve_stage_look_at(const core::StageNodeKey& key, core::StageTransformChange change,
                        const core::SessionState& state) const;
    // Whether easing this change would show anything: the picture still moves on a named channel,
    // or lands somewhere else. Call before the change is saved. `queued` replaces the published
    // values, for a change that waits behind others.
    [[nodiscard]] bool
    stage_transform_change_visible(const core::StageNodeKey& key,
                                   const core::StageTransformChange& change,
                                   const core::SessionState* queued = nullptr) const;
    // Whether the published picture shows this output. Without one, realization decides.
    [[nodiscard]] bool stage_output_displayed(const core::StageMountKey& mount,
                                              std::uint32_t output) const;
    void bind_services(RuntimeCommandGatewayServices* services) noexcept { m_services = services; }
    void bind_profile(RuntimeProfileProgression& profile) noexcept { m_profile = &profile; }
    void set_controller_precommit(bool active) noexcept { m_controller_precommit = active; }
    void invalidate() noexcept { m_active = false; }
    [[nodiscard]] bool active(CapabilityGeneration generation) const noexcept override
    {
        return m_active && generation == m_generation;
    }
    [[nodiscard]] CapabilityGeneration generation() const noexcept { return m_generation; }
    [[nodiscard]] RuntimeSourceContext current_source_context() const { return source_context(); }

    // Internal native command seam; deliberately not exposed as a Lua capability.
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_stage_node_transform(core::StageOccurrenceId occurrence, core::StageNodeKey key,
                                 core::TransformOverride transform);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    validate_controller_property(const core::ControllerPropertyCommand& command,
                                 std::span<const core::ControllerCommand> prior = {}) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    validate_controller_state_command(const core::ControllerStateCommand& command,
                                      std::span<const core::ControllerCommand> prior = {}) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    validate_controller_stage_mount(core::StageOccurrenceId owner,
                                    const core::StageId& stage) const;
    [[nodiscard]] core::Result<core::ControllerWorldCommand, core::Diagnostics>
    prepare_controller_world_command(std::span<const core::ControllerCommand> prior,
                                     core::ControllerWorldOperation operation) const;
    [[nodiscard]] static core::Result<void, core::Diagnostics>
    apply_controller_state_command(const core::CompiledProject& project, core::SessionState& state,
                                   const core::ControllerStateCommand& command,
                                   const DropMoveSource& drop_source = {});
    [[nodiscard]] static core::Result<void, core::Diagnostics>
    apply_controller_model_command(const core::CompiledProject& project, core::SessionState& state,
                                   const core::MountedStageNode& node,
                                   const core::ControllerModelCommand& command,
                                   const core::ModelPoseInputs* source = nullptr);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    validate_controller_transition(const core::ControllerTransition& transition,
                                   std::span<const core::ControllerCommand> prior = {}) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    validate_controller_audio(const core::ControllerAudioCommand& command) const;
    [[nodiscard]] static core::Result<void, core::Diagnostics>
    validate_controller_audio(const core::CompiledProject& project,
                              const core::ControllerAudioCommand& command);
    [[nodiscard]] static core::Result<void, core::Diagnostics>
    apply_controller_transition(const core::CompiledProject& project, core::SessionState& state,
                                const core::ControllerTransition& transition);

    [[nodiscard]] core::Result<core::ProjectDefinitionSummary, core::Diagnostics>
    definition(core::ProjectDefinitionKind kind, std::string id) const override;
    [[nodiscard]] core::Result<core::RuntimeValue, core::Diagnostics>
    global_property(const core::PropertyId& id) const override;
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    profile_unlocked(const core::UnlockId& id) const override;
    [[nodiscard]] core::Result<core::PersistableValue, core::Diagnostics>
    profile_property(const core::ProfilePropertyId& id) const override;
    [[nodiscard]] core::Result<core::LayoutStateShape, core::Diagnostics>
    profile_property_shape(const core::ProfilePropertyId& id) const override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    unlock_profile_entry(const core::UnlockId& id);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_profile_property(const core::ProfilePropertyId& id, core::PersistableValue value);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    clear_profile_property(const core::ProfilePropertyId& id);
    [[nodiscard]] core::Result<core::PropertyLookupResult, core::Diagnostics>
    global_property_lookup(const core::PropertyId& id) const override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_global_property(const core::PropertyId& id, core::RuntimeValue value);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    unset_global_property(const core::PropertyId& id);
    [[nodiscard]] core::Result<core::PropertyLookupResult, core::Diagnostics>
    property(const core::PropertyOwnerRef& owner, const core::PropertyId& property) const override;
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    has_trait(const core::PropertyOwnerRef& owner, const core::TraitId& trait) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_property(core::PropertyOwnerRef owner, core::PropertyId property, core::RuntimeValue value);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    unset_property(const core::PropertyOwnerRef& owner, const core::PropertyId& property);

    [[nodiscard]] core::Result<core::RoomId, core::Diagnostics>
    create_room(RuntimeInstanceConfigurationRequest source);
    [[nodiscard]] core::Result<core::CharacterId, core::Diagnostics>
    create_character(RuntimeInstanceConfigurationRequest source,
                     core::CharacterWorldLocation location = core::compiled::UnplacedLocation{},
                     bool enabled = true, bool visible = true);
    [[nodiscard]] core::Result<InteractableQuantityMutation, core::Diagnostics>
    create_interactable_quantity(core::InteractableDefinitionId definition, std::uint64_t quantity,
                                 core::compiled::InteractableLocation location, bool enabled = true,
                                 bool visible = true,
                                 InteractableRoomPresentationPolicy presentation =
                                     InteractableRoomPresentationPolicy::Resolve);
    [[nodiscard]] core::Result<InteractableQuantityMutation, core::Diagnostics>
    split_interactable_quantity(core::InteractableInstanceId source, std::uint64_t quantity);
    [[nodiscard]] core::Result<InteractableQuantityMutation, core::Diagnostics>
    merge_interactable_quantities(core::InteractableInstanceId receiver,
                                  core::InteractableInstanceId donor);
    [[nodiscard]] core::Result<InteractableQuantityMutation, core::Diagnostics>
    transfer_interactable_quantity(core::InteractableInstanceId source, std::uint64_t quantity,
                                   core::compiled::InteractableLocation location);
    [[nodiscard]] core::Result<InteractableQuantityMutation, core::Diagnostics>
    transfer_interactable_quantity(InteractableQuantityFilter filter, std::uint64_t quantity,
                                   core::compiled::InteractableLocation location);
    [[nodiscard]] core::Result<InteractableQuantityMutation, core::Diagnostics>
    add_interactable_quantity(core::InteractableDefinitionId definition, std::uint64_t quantity,
                              core::compiled::InteractableLocation location);
    [[nodiscard]] core::Result<InteractableQuantityMutation, core::Diagnostics>
    consume_interactable_quantity(core::InteractableInstanceId instance, std::uint64_t quantity);
    [[nodiscard]] core::Result<InteractableQuantityMutation, core::Diagnostics>
    consume_interactable_quantity(InteractableQuantityFilter filter, std::uint64_t quantity);
    [[nodiscard]] core::Result<std::uint64_t, core::Diagnostics>
    aggregate_interactable_quantity(const InteractableQuantityFilter& filter) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    replace_instance_configuration(core::GameplayInstanceRef instance,
                                   RuntimeInstanceConfigurationRequest source);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    clear_instance_configuration(core::GameplayInstanceRef instance);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    retarget_room_exit(core::RoomId room, core::RoomExitId exit, core::RoomId target);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    destroy_instance(core::GameplayInstanceRef instance);
    [[nodiscard]] core::Result<core::RuntimeInstanceProvenance, core::Diagnostics>
    instance_provenance(const core::GameplayInstanceRef& instance) const;

    [[nodiscard]] core::Result<core::compiled::InteractableLocation, core::Diagnostics>
    interactable_location(const core::InteractableInstanceId& interactable) const override;
    [[nodiscard]] core::Result<core::InteractableState, core::Diagnostics>
    interactable_state(const core::InteractableInstanceId& interactable) const;
    [[nodiscard]] core::Result<std::uint64_t, core::Diagnostics>
    interactable_quantity(const core::InteractableInstanceId& interactable) const;
    [[nodiscard]] core::Result<core::CharacterWorldLocation, core::Diagnostics>
    character_location(const core::CharacterId& character) const override;
    [[nodiscard]] core::Result<core::CharacterWorldState, core::Diagnostics>
    character_world_state(const core::CharacterId& character) const;
    [[nodiscard]] core::Result<void, core::Diagnostics> request_interactable_location(
        core::InteractableInstanceId interactable, core::compiled::InteractableLocation target,
        bool require_drop = false, std::optional<core::DropSelection> drop = std::nullopt);
    [[nodiscard]] core::Result<InteractableVisibilityObservation, core::Diagnostics>
    interactable_visibility(const core::InteractableInstanceId& interactable) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    move_interactable_offscreen(const core::InteractableInstanceId& interactable,
                                const core::RoomId& room, const core::StageMountSlotId& mount,
                                const core::StageNodePath& node,
                                RuntimePublicationRevision revision);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_interactable_state(core::InteractableInstanceId interactable,
                               std::optional<core::compiled::InteractableLocation> location,
                               std::optional<bool> enabled, std::optional<bool> visible);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_character_world_state(core::CharacterId character,
                                  std::optional<core::CharacterWorldLocation> location,
                                  std::optional<bool> enabled, std::optional<bool> visible);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_navigation(core::compiled::RoomExitRef exit);
    [[nodiscard]] core::Result<void, core::Diagnostics> request_transient(core::SceneId scene);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_transient(core::DialogueId dialogue);
    [[nodiscard]] core::Result<void, core::Diagnostics> request_child(core::SceneId scene);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_detached(core::SceneId scene, std::vector<core::compiled::SceneInputBinding> inputs,
                     core::compiled::DetachedSceneOwner owner);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_child(core::DialogueId dialogue,
                  std::optional<core::DialogueBlockId> start_block = std::nullopt);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    request_tail_replacement(core::FlowTarget target);
    [[nodiscard]] core::Result<void, core::Diagnostics> request_notification(std::string message);

    [[nodiscard]] core::Result<void, core::Diagnostics> seed_random(std::uint64_t seed);
    [[nodiscard]] core::Result<std::int64_t, core::Diagnostics>
    random_integer(std::int64_t minimum, std::int64_t maximum);
    [[nodiscard]] core::Result<double, core::Diagnostics> random_unit();

    [[nodiscard]] core::Result<void, core::Diagnostics>
    activate_map_connection(core::MapId map, core::MapConnectionId connection);

    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_background_override(core::DesiredBackgroundOverride value);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_background_override(core::PresentationOwner owner);
    [[nodiscard]] core::Result<std::optional<core::DesiredBackgroundOverride>, core::Diagnostics>
    background_override(const core::PresentationOwner& owner) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_actor_presentation(core::DesiredActorPresentation value);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_actor_presentation(core::ActorPresentationKey key, core::PresentationOwner owner);
    [[nodiscard]] core::Result<std::optional<core::DesiredActorPresentation>, core::Diagnostics>
    actor_presentation(const core::ActorPresentationKey& key,
                       const core::PresentationOwner& owner) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_presentation_prop(core::DesiredPresentationProp value);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_presentation_prop(core::PresentationPropInstanceId instance,
                             core::PresentationOwner owner);
    [[nodiscard]] core::Result<std::optional<core::DesiredPresentationProp>, core::Diagnostics>
    presentation_prop(const core::PresentationPropInstanceId& instance,
                      const core::PresentationOwner& owner) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_presentation_environment(core::DesiredPresentationEnvironment value);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_presentation_environment(core::PresentationEnvironmentInstanceId instance,
                                    core::PresentationOwner owner);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_presentation_environments(core::PresentationEnvironmentStopKey stop_key,
                                     core::PresentationOwner owner);
    [[nodiscard]] core::Result<std::optional<core::DesiredPresentationEnvironment>,
                               core::Diagnostics>
    presentation_environment(const core::PresentationEnvironmentInstanceId& instance,
                             const core::PresentationOwner& owner) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_material_selection(core::DesiredMaterialSelection value);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_motion_selection(core::DesiredMotionSelection value);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_motion_selection(core::MotionSelectionTarget target, core::PresentationOwner owner);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_material_selection(core::MaterialSelectionTarget target, core::PresentationOwner owner);
    [[nodiscard]] core::Result<std::optional<core::DesiredMaterialSelection>, core::Diagnostics>
    material_selection(const core::MaterialSelectionTarget& target,
                       const core::PresentationOwner& owner) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_material_parameter(core::DesiredMaterialParameter value);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_material_parameter(core::MaterialParameterTarget occurrence,
                              core::PresentationOwner owner, core::MaterialId material,
                              std::string parameter);
    [[nodiscard]] core::Result<std::optional<core::DesiredMaterialParameter>, core::Diagnostics>
    material_parameter(const core::MaterialParameterTarget& occurrence,
                       const core::PresentationOwner& owner, const core::MaterialId& material,
                       std::string_view parameter) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_postprocess_effect(core::DesiredPostprocessEffect value);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_postprocess_effect(core::PostprocessEffectInstanceId instance,
                              core::PresentationOwner owner);
    [[nodiscard]] core::Result<std::optional<core::DesiredPostprocessEffect>, core::Diagnostics>
    postprocess_effect(const core::PostprocessEffectInstanceId& instance,
                       const core::PresentationOwner& owner) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_desired_audio(core::DesiredAudioInstance value);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_desired_audio(core::DesiredAudioInstanceId instance, core::PresentationOwner owner);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_desired_audio_purpose(core::compiled::AudioPurpose purpose,
                                 core::PresentationOwner owner);
    [[nodiscard]] core::Result<std::optional<core::DesiredAudioInstance>, core::Diagnostics>
    desired_audio(const core::DesiredAudioInstanceId& instance,
                  const core::PresentationOwner& owner) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_desired_audio_filter(core::DesiredAudioFilter value, std::uint32_t fade_ms);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_desired_audio_filter(core::PresentationOwner owner, core::AudioFilterTarget target,
                                std::optional<core::AudioFilterKind> kind, std::uint32_t fade_ms);
    [[nodiscard]] core::Result<std::vector<core::DesiredAudioFilter>, core::Diagnostics>
    audio_filter_state(const core::PresentationOwner& owner, const core::AudioFilterTarget& target,
                       std::optional<core::AudioFilterKind> kind, bool effective) const;
    [[nodiscard]] core::Result<core::PresentationOwner, core::Diagnostics>
    presentation_owner(RuntimePresentationOwnerScope scope,
                       std::optional<core::RoomId> room = std::nullopt) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_mounted_stage(core::DesiredMountedStage value);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_mounted_stage(core::StageMountKey key);
    [[nodiscard]] core::Result<std::optional<core::DesiredMountedStage>, core::Diagnostics>
    mounted_stage(const core::StageMountKey& key) const;
    // The physical mount behind a selector, so a Room alias and its continuous Stage agree. Fails
    // when the mount is stale, unpublished or out of reach of the running Flow.
    [[nodiscard]] core::Result<core::StageMountKey, core::Diagnostics>
    resolve_stage_mount(const StageMountSelector& selector) const;
    // The public Controller Node behind a HUD connection. Reads desired state, so a Stage whose
    // first publication is still pending already counts as mounted.
    [[nodiscard]] core::Result<core::StageNodeKey, core::Diagnostics>
    resolve_hud_controller(const StageMountSelector& selector, const core::StageNodePath& path,
                           const core::LayoutId& layout) const;
    // The physical Stage Mount behind a camera feed connection. Requires an exact public
    // SurfaceOutput name on the mounted Stage and never creates a Stage implicitly.
    [[nodiscard]] core::Result<core::StageMountKey, core::Diagnostics>
    resolve_feed_binding(const StageMountSelector& selector,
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
    // A public Node of that mount. Never null on success.
    [[nodiscard]] core::Result<const core::MountedStageNode*, core::Diagnostics>
    published_stage_node(const StageMountSelector& mount, const core::StageNodePath& path) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_stage_parameters(const core::StageId& stage, core::StageNodePath path,
                         core::StageParameterOverride patch);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_stage_audio(const core::StageId& stage, core::StageNodePath path,
                    core::StageAudioWrite write);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_particle_emitting(const core::StageId& stage, core::StageNodePath path,
                          std::optional<bool> emitting);
    // Returns whether the calling script must yield until the easing ends.
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    set_composition_inputs(const core::StageId& stage, core::StageNodePath path,
                           const CompositionInputArguments& arguments, StageChangeTiming timing,
                           bool await_completion);
    // Both check the change after every Stage change that is already queued, then queue it. They
    // return whether the calling script must yield until the easing ends.
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    set_stage_transform(const StageMountSelector& mount, core::StageNodePath path,
                        core::StageTransformChange change, StageChangeTiming timing,
                        bool await_completion);
    // Without a camera it clears. Without a selection owner the running Scene or Dialogue selects.
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    set_stage_camera(const StageMountSelector& mount, std::optional<core::StageOutputId> output,
                     std::optional<core::StageNodePath> camera,
                     std::optional<core::compiled::CameraSelectionOwner> selection_owner,
                     StageChangeTiming timing, bool await_completion);
    // The only mounted gameplay Node at this path, or null when it is absent or ambiguous.
    [[nodiscard]] const core::MountedStageNode*
    unique_gameplay_stage_node(const core::StageId& stage, const core::StageNodeAddress& address,
                               std::optional<core::StageSpace> space) const;
    [[nodiscard]] core::Result<void, core::Diagnostics> set_stage_light(const core::StageId& stage,
                                                                        core::StageNodePath path,
                                                                        core::LightOverride patch);
    [[nodiscard]] core::Result<StageMotionPosition, core::Diagnostics>
    stage_playback(core::PresentationOwner owner,
                   const core::compiled::StageMotionInstructionTarget& target,
                   const PlaybackIdentity* expected, const StageMotionControl* control);
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    validate_stage_playback_wait(core::PresentationOwner owner,
                                 const core::compiled::StageMotionInstructionTarget& target,
                                 const PlaybackIdentity* expected,
                                 const StageMotionControl* control, const PlaybackWaitSpec& wait);
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    register_stage_playback_wait(core::PresentationOwner owner,
                                 const core::compiled::StageMotionInstructionTarget& target,
                                 const PlaybackIdentity* expected, const PlaybackWaitSpec& wait,
                                 std::optional<core::PresentationFlowCompletion> completion);
    [[nodiscard]] std::optional<PlayVideoOutcome> take_last_playback_wait_outcome();
    [[nodiscard]] core::Result<std::uint64_t, core::Diagnostics>
    subscribe_stage_playback(core::PresentationOwner target_owner,
                             const core::compiled::StageMotionInstructionTarget& target,
                             const PlaybackIdentity* expected,
                             core::PresentationOwner subscription_owner, PlaybackEventKind event,
                             std::optional<std::string> marker_filter = std::nullopt);
    [[nodiscard]] bool unsubscribe_stage_playback(std::uint64_t subscription_id);
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_playback(const core::CinematicPlaybackFilter& filter,
                       const PlaybackIdentity* expected, const StageMotionControl* control);
    [[nodiscard]] core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_audio_control(core::PresentationOperationId operation,
                            const PlaybackIdentity* expected, std::optional<float> volume,
                            std::optional<bool> muted);
    [[nodiscard]] core::Result<bool, core::Diagnostics> validate_cinematic_playback_wait(
        core::PresentationOperationId operation, const PlaybackIdentity* expected,
        const StageMotionControl* control, const PlaybackWaitSpec& wait);
    [[nodiscard]] core::Result<bool, core::Diagnostics>
    register_cinematic_playback_wait(core::PresentationOperationId operation,
                                     const PlaybackIdentity* expected, const PlaybackWaitSpec& wait,
                                     std::optional<core::PresentationFlowCompletion> completion);
    [[nodiscard]] core::Result<std::uint64_t, core::Diagnostics> subscribe_cinematic_playback(
        core::PresentationOperationId operation, const PlaybackIdentity* expected,
        core::PresentationOwner subscription_owner, PlaybackEventKind event,
        std::optional<std::string> marker_filter = std::nullopt);
    [[nodiscard]] core::Result<core::PresentationOperationId, core::Diagnostics>
    scene_video_event_operation(const core::SceneStepId& event,
                                std::optional<core::FlowFrameId> owner = std::nullopt,
                                std::optional<core::SceneId> scene = std::nullopt) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    apply_model_playback(core::PresentationOwner owner,
                         core::compiled::ModelPlaybackCommand command);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    upsert_mounted_layout(core::DesiredMountedLayout value,
                          std::optional<LayoutFadeRequest> entrance = std::nullopt);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    remove_mounted_layout(core::MountedLayoutPresentationKey key, core::PresentationOwner owner,
                          std::optional<LayoutFadeRequest> exit = std::nullopt);
    [[nodiscard]] core::Result<std::optional<core::DesiredMountedLayout>, core::Diagnostics>
    mounted_layout(const core::MountedLayoutPresentationKey& key,
                   const core::PresentationOwner& owner) const;
    [[nodiscard]] std::vector<core::PersistableValue>
    layout_states(const core::LayoutId& layout) const;

    [[nodiscard]] core::Result<std::optional<core::LayoutId>, core::Diagnostics>
    layout(core::compiled::LayoutSlot slot) const;
    [[nodiscard]] core::Result<void, core::Diagnostics> set_layout(core::compiled::LayoutSlot slot,
                                                                   core::LayoutId layout);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    clear_layout(core::compiled::LayoutSlot slot);
    [[nodiscard]] core::Result<bool, core::Diagnostics> gameplay_paused() const;
    [[nodiscard]] core::Result<std::string, core::Diagnostics> locale() const
    {
        if (m_services == nullptr)
            return core::Result<std::string, core::Diagnostics>::failure(
                {{.code = "runtime.gateway_services_unavailable",
                  .message = "Locale query requires active runtime services"}});
        return core::Result<std::string, core::Diagnostics>::success(
            m_services->current_view().locale.active_locale);
    }
    [[nodiscard]] core::Result<void, core::Diagnostics> set_gameplay_paused(bool paused);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor(std::string name) override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor_image(core::AssetId asset, std::optional<std::uint32_t> hotspot_x,
                              std::optional<std::uint32_t> hotspot_y) override;
    [[nodiscard]] core::Result<void, core::Diagnostics> clear_gameplay_cursor() override;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    restart(core::PersistableValue startup_context, bool show_title = false);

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
        std::optional<core::compiled::AudioSpatialBinding> spatial_binding = {});
    [[nodiscard]] core::Result<std::size_t, core::Diagnostics>
    seek_audio(core::AudioSeekSelection selection, std::optional<core::PresentationOwner> owner,
               std::uint64_t time_ms);
    [[nodiscard]] core::Result<void, core::Diagnostics> append_text_log(core::TextLogEntry entry);
    [[nodiscard]] core::Result<void, core::Diagnostics> clear_text_log();

    [[nodiscard]] core::Result<void, core::Diagnostics> continue_game();
    [[nodiscard]] core::Result<void, core::Diagnostics> choose(std::size_t zero_based_index);
    [[nodiscard]] core::Result<void, core::Diagnostics> navigate(std::size_t zero_based_index);
    [[nodiscard]] core::Result<void, core::Diagnostics>
    select_interactable(core::InteractableInstanceId interactable);
    [[nodiscard]] core::Result<void, core::Diagnostics> clear_selection();
    [[nodiscard]] core::Result<void, core::Diagnostics>
    run_interaction(core::VerbId verb, std::vector<core::InteractionSubjectBinding> bindings);
    [[nodiscard]] core::Result<void, core::Diagnostics> save(core::TypedSaveSlotId slot);
    [[nodiscard]] core::Result<void, core::Diagnostics> load(core::TypedSaveSlotId slot);
    [[nodiscard]] core::Result<void, core::Diagnostics> autosave();

    void request_autosave_safe_point();
    void request_rollback_barrier() noexcept
    {
        m_mutations.record(MutationImpact::RollbackBarrier);
    }

    [[nodiscard]] DeferredRuntimeCommandQueue& command_queue() noexcept { return m_commands; }
    [[nodiscard]] const DeferredRuntimeCommandQueue& command_queue() const noexcept
    {
        return m_commands;
    }
    void inject_stage_impulse(const core::StageNodeKey& key, const core::StageImpulse& impulse)
    {
        if (m_services)
            m_services->inject_stage_impulse(key, impulse);
    }
    void trigger_particle_burst(const core::StageNodeKey& key, std::uint32_t count)
    {
        if (m_services)
            m_services->trigger_particle_burst(key, count);
    }
    [[nodiscard]] std::vector<RuntimeEvent> take_events() noexcept;
    [[nodiscard]] const std::vector<RuntimeEvent>& events() const noexcept { return m_events; }
    [[nodiscard]] MutationImpactJournal take_mutation_impacts() noexcept;
    void merge_mutation_impacts(const MutationImpactJournal& impacts) noexcept
    {
        m_mutations.merge(impacts);
    }
    [[nodiscard]] bool has_frame_sensitive_command() const noexcept;
    void clear_transient_state() noexcept;

private:
    [[nodiscard]] core::Result<core::SessionState, core::Diagnostics>
    controller_candidate(std::span<const core::ControllerCommand> prior) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    require_services(std::string operation) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    require_room_mode(std::string operation) const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    require_flow_mode(std::string operation) const;
    [[nodiscard]] RuntimeSourceContext source_context() const;
    [[nodiscard]] core::Result<void, core::Diagnostics>
    enqueue(DeferredRuntimeCommandPayload payload);
    // Drops an easing that Skip makes instant, and rejects a wait or an easing that cannot run.
    [[nodiscard]] core::Result<StageChangeContext, core::Diagnostics>
    admit_stage_change(StageChangeTiming& timing, bool await_completion) const;
    // Writes the queued Camera Selections, transforms and lenses to `state`, in order.
    [[nodiscard]] core::Result<void, core::Diagnostics>
    apply_queued_stage_changes(core::SessionState& state) const;
    void record_structural_mutation() noexcept;

    const core::CompiledProject& m_project;
    core::SessionState& m_state;
    RuntimeWorld& m_world;
    RuntimeCommandGatewayServices* m_services = nullptr;
    DeferredRuntimeCommandQueue m_commands;
    std::vector<RuntimeEvent> m_events;
    MutationImpactJournal m_mutations;
    CapabilityGeneration m_generation;
    bool m_active = true;
    RuntimeProfileProgression* m_profile = nullptr;
    bool m_controller_precommit = false;
};

} // namespace noveltea::runtime

#endif // NOVELTEA_RUNTIME_RUNTIME_COMMAND_GATEWAY_HPP
