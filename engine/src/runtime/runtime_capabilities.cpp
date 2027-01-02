#include "noveltea/runtime/runtime_capabilities.hpp"

#include "noveltea/runtime/runtime_command_gateway.hpp"

#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace noveltea::runtime {
namespace {

core::Diagnostics denied(std::string_view operation)
{
    return {core::Diagnostic{.code = "runtime.capability_denied",
                             .message = std::string(operation) +
                                        " is not admitted by this runtime capability profile"}};
}

core::Diagnostics stale()
{
    return {core::Diagnostic{.code = "runtime.capability_stale",
                             .message = "The runtime capability generation is no longer active"}};
}

RuntimeCapabilityGroup instance_group(const core::GameplayInstanceRef& instance) noexcept
{
    return std::visit(
        [](const auto& id) {
            using T = std::decay_t<decltype(id)>;
            if constexpr (std::is_same_v<T, core::RoomId>)
                return RuntimeCapabilityGroup::Room;
            else if constexpr (std::is_same_v<T, core::CharacterId>)
                return RuntimeCapabilityGroup::Character;
            else
                return RuntimeCapabilityGroup::Interactable;
        },
        instance);
}

template<class Ptr, class Fn>
auto invoke_checked(core::Result<Ptr, core::Diagnostics> target, Fn&& fn)
{
    using Result = decltype(fn(*target.value_if()));
    if (!target)
        return Result::failure(std::move(target).error());
    return fn(*target.value_if());
}

} // namespace

core::Result<void, core::Diagnostics>
ControllerCommandBatch::append(core::ControllerCommand command)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (!m_input)
        return Result::failure(stale());
    if (!m_input->commands.empty() &&
        std::holds_alternative<core::ControllerTransition>(m_input->commands.back()))
        return Result::failure({core::Diagnostic{
            .code = "runtime.controller_transition_not_last",
            .message =
                "A Controller callback permits only one trailing Flow or navigation transition"}});
    if (m_input->commands.size() >= RuntimeBudgetConfiguration{}.command_limit)
        return Result::failure(
            {core::Diagnostic{.code = "runtime.command_budget_exhausted",
                              .message = "Controller callback command budget exhausted"}});
    m_input->commands.push_back(std::move(command));
    return Result::success();
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::buffer_controller_property(core::ControllerPropertyCommand command) const
{
    using Result = core::Result<void, core::Diagnostics>;
    if (!m_controller_batch || !m_controller_batch->active())
        return Result::failure(stale());
    if (!can_command(RuntimeCapabilityGroup::Properties))
        return Result::failure(denied("Controller Property write"));
    auto gateway = require_query(RuntimeCapabilityGroup::Properties, "Controller Property write");
    if (!gateway)
        return Result::failure(std::move(gateway).error());
    auto checked =
        gateway.value()->validate_controller_property(command, m_controller_batch->commands());
    if (!checked)
        return checked;
    return m_controller_batch->append(std::move(command));
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::buffer_controller_state(RuntimeCapabilityGroup group,
                                              core::ControllerStateCommand command) const
{
    using Result = core::Result<void, core::Diagnostics>;
    if (!m_controller_batch || !m_controller_batch->active())
        return Result::failure(stale());
    if (!can_command(group))
        return Result::failure(denied("Controller state command"));
    auto gateway = require_query(group, "Controller state command");
    if (!gateway)
        return Result::failure(std::move(gateway).error());
    if (const auto* mount = std::get_if<core::ControllerMountStage>(&command)) {
        auto admitted = gateway.value()->validate_controller_stage_mount(
            m_controller_batch->owner(), mount->mount.stage);
        if (!admitted)
            return admitted;
    }
    auto checked =
        gateway.value()->validate_controller_state_command(command, m_controller_batch->commands());
    if (!checked)
        return checked;
    return m_controller_batch->append(core::ControllerCommand{std::move(command)});
}

core::Result<core::ControllerWorldResult, core::Diagnostics>
RuntimeCapabilitySet::buffer_controller_world(RuntimeCapabilityGroup group,
                                              core::ControllerWorldOperation operation) const
{
    using Result = core::Result<core::ControllerWorldResult, core::Diagnostics>;
    if (!m_controller_batch || !m_controller_batch->active())
        return Result::failure(stale());
    if (!can_command(group))
        return Result::failure(denied("Controller world command"));
    auto gateway = require_query(group, "Controller world command");
    if (!gateway)
        return Result::failure(std::move(gateway).error());
    auto prepared = gateway.value()->prepare_controller_world_command(
        m_controller_batch->commands(), std::move(operation));
    if (!prepared)
        return Result::failure(std::move(prepared).error());
    auto expected = prepared.value().expected;
    auto appended =
        m_controller_batch->append(core::ControllerStateCommand{std::move(prepared).value()});
    if (!appended)
        return Result::failure(std::move(appended).error());
    return Result::success(std::move(expected));
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::buffer_controller_transition(RuntimeCapabilityGroup group,
                                                   core::ControllerTransition transition) const
{
    using Result = core::Result<void, core::Diagnostics>;
    if (!m_controller_batch || !m_controller_batch->active())
        return Result::failure(stale());
    if (!can_command(group))
        return Result::failure(denied("Controller transition"));
    const auto* gateway = command_gateway(group);
    if (!gateway || !gateway->active(generation()))
        return Result::failure(stale());
    auto checked =
        gateway->validate_controller_transition(transition, m_controller_batch->commands());
    if (!checked)
        return checked;
    return m_controller_batch->append(core::ControllerCommand{std::move(transition)});
}

core::Result<const RuntimeQueryProvider*, core::Diagnostics>
RuntimeCapabilitySet::require_provider(RuntimeCapabilityGroup group,
                                       std::string_view operation) const
{
    using Result = core::Result<const RuntimeQueryProvider*, core::Diagnostics>;
    if (m_layout_profile_scope && !m_layout_profile_scope->active())
        return Result::failure(stale());
    const auto* provider = query_provider(group);
    if (provider == nullptr)
        return Result::failure(denied(operation));
    if (!provider->active(generation()))
        return Result::failure(stale());
    return Result::success(provider);
}

core::Result<const RuntimeCommandGateway*, core::Diagnostics>
RuntimeCapabilitySet::require_query(RuntimeCapabilityGroup group, std::string_view operation) const
{
    using Result = core::Result<const RuntimeCommandGateway*, core::Diagnostics>;
    if (m_layout_profile_scope && !m_layout_profile_scope->active())
        return Result::failure(stale());
    const auto* gateway = query_gateway(group);
    if (gateway == nullptr)
        return Result::failure(denied(operation));
    if (!gateway->active(generation()))
        return Result::failure(stale());
    return Result::success(gateway);
}

core::Result<RuntimeCommandGateway*, core::Diagnostics>
RuntimeCapabilitySet::require_command(RuntimeCapabilityGroup group,
                                      std::string_view operation) const
{
    using Result = core::Result<RuntimeCommandGateway*, core::Diagnostics>;
    // Ambient writes must never fall through to the immediate gateway.
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient || !can_command(group) ||
        (m_layout_profile_scope && !m_layout_profile_scope->active()))
        return Result::failure(denied(operation));
    auto* gateway = command_gateway(group);
    if (gateway == nullptr)
        return Result::failure(denied(operation));
    if (!gateway->active(generation()))
        return Result::failure(stale());
    return Result::success(gateway);
}

core::Result<RuntimeCursorCommandProvider*, core::Diagnostics>
RuntimeCapabilitySet::require_cursor_command(std::string_view operation) const
{
    using Result = core::Result<RuntimeCursorCommandProvider*, core::Diagnostics>;
    auto* provider = cursor_command_provider(RuntimeCapabilityGroup::Cursor);
    if (provider == nullptr)
        return Result::failure(denied(operation));
    if (!provider->active(generation()))
        return Result::failure(stale());
    return Result::success(provider);
}

core::Result<core::PresentationOwner, core::Diagnostics>
RuntimeCapabilitySet::query_presentation_owner(RuntimeCapabilityGroup group,
                                               RuntimePresentationOwnerScope scope,
                                               std::optional<core::RoomId> room) const
{
    return invoke_checked(require_query(group, "presentation owner query"),
                          [&](const RuntimeCommandGateway* gateway) {
                              return gateway->presentation_owner(scope, std::move(room));
                          });
}

core::Result<core::PresentationOwner, core::Diagnostics>
RuntimeCapabilitySet::command_presentation_owner(RuntimeCapabilityGroup group,
                                                 RuntimePresentationOwnerScope scope,
                                                 std::optional<core::RoomId> room) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient && can_command(group))
        return query_presentation_owner(group, scope, std::move(room));
    return invoke_checked(require_command(group, "presentation owner command"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->presentation_owner(scope, std::move(room));
                          });
}

core::Result<core::ProjectDefinitionSummary, core::Diagnostics>
RuntimeCapabilitySet::definition(core::ProjectDefinitionKind kind, std::string id) const
{
    return invoke_checked(require_provider(RuntimeCapabilityGroup::Definitions, "definition query"),
                          [&](const RuntimeQueryProvider* provider) {
                              return provider->definition(kind, std::move(id));
                          });
}

core::Result<bool, core::Diagnostics>
RuntimeCapabilitySet::profile_unlocked(const core::UnlockId& id) const
{
    return invoke_checked(
        require_provider(RuntimeCapabilityGroup::Profile, "Profile Unlock read"),
        [&](const RuntimeQueryProvider* provider) { return provider->profile_unlocked(id); });
}

core::Result<core::PersistableValue, core::Diagnostics>
RuntimeCapabilitySet::profile_property(const core::ProfilePropertyId& id) const
{
    return invoke_checked(
        require_provider(RuntimeCapabilityGroup::Profile, "Profile Property read"),
        [&](const RuntimeQueryProvider* provider) { return provider->profile_property(id); });
}

core::Result<core::LayoutStateShape, core::Diagnostics>
RuntimeCapabilitySet::profile_property_shape(const core::ProfilePropertyId& id) const
{
    return invoke_checked(
        require_provider(RuntimeCapabilityGroup::Profile, "Profile Property declaration"),
        [&](const RuntimeQueryProvider* provider) { return provider->profile_property_shape(id); });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::unlock_profile_entry(const core::UnlockId& id) const
{
    auto result = invoke_checked(
        require_command(RuntimeCapabilityGroup::Profile, "Profile Unlock write"),
        [&](RuntimeCommandGateway* gateway) { return gateway->unlock_profile_entry(id); });
    if (result && m_layout_profile_scope)
        m_layout_profile_scope->m_mutations.emplace_back(core::UnlockProfileEntryCommand{id});
    return result;
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::set_profile_property(const core::ProfilePropertyId& id,
                                           core::PersistableValue value) const
{
    if (!m_layout_profile_scope)
        return invoke_checked(
            require_command(RuntimeCapabilityGroup::Profile, "Profile Property write"),
            [&](RuntimeCommandGateway* gateway) {
                return gateway->set_profile_property(id, std::move(value));
            });
    auto result = invoke_checked(
        require_command(RuntimeCapabilityGroup::Profile, "Profile Property write"),
        [&](RuntimeCommandGateway* gateway) { return gateway->set_profile_property(id, value); });
    if (result && m_layout_profile_scope)
        m_layout_profile_scope->m_mutations.emplace_back(
            core::SetProfilePropertyCommand{id, std::move(value)});
    return result;
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::clear_profile_property(const core::ProfilePropertyId& id) const
{
    auto result = invoke_checked(
        require_command(RuntimeCapabilityGroup::Profile, "Profile Property clear"),
        [&](RuntimeCommandGateway* gateway) { return gateway->clear_profile_property(id); });
    if (result && m_layout_profile_scope)
        m_layout_profile_scope->m_mutations.emplace_back(core::ClearProfilePropertyCommand{id});
    return result;
}

core::Result<core::RuntimeValue, core::Diagnostics>
RuntimeCapabilitySet::global_property(const core::PropertyId& id) const
{
    return invoke_checked(
        require_provider(RuntimeCapabilityGroup::Properties, "Global Property read"),
        [&](const RuntimeQueryProvider* provider) { return provider->global_property(id); });
}

core::Result<core::PropertyLookupResult, core::Diagnostics>
RuntimeCapabilitySet::global_property_lookup(const core::PropertyId& id) const
{
    return invoke_checked(
        require_provider(RuntimeCapabilityGroup::Properties, "Global Property read"),
        [&](const RuntimeQueryProvider* provider) { return provider->global_property_lookup(id); });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::set_global_property(const core::PropertyId& id,
                                          core::RuntimeValue value) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_property({std::nullopt, id, std::move(value)});
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Properties, "Global Property write"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->set_global_property(id, std::move(value));
        });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::unset_global_property(const core::PropertyId& id) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_property({std::nullopt, id, std::nullopt});
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Properties, "Global Property unset"),
        [&](RuntimeCommandGateway* gateway) { return gateway->unset_global_property(id); });
}

core::Result<core::PropertyLookupResult, core::Diagnostics>
RuntimeCapabilitySet::property(const core::PropertyOwnerRef& owner,
                               const core::PropertyId& property) const
{
    return invoke_checked(
        require_provider(RuntimeCapabilityGroup::Properties, "property read"),
        [&](const RuntimeQueryProvider* provider) { return provider->property(owner, property); });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::set_property(core::PropertyOwnerRef owner, core::PropertyId property,
                                   core::RuntimeValue value) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_property(
            {std::move(owner), std::move(property), std::move(value)});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Properties, "property write"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->set_property(std::move(owner), std::move(property),
                                                           std::move(value));
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::unset_property(const core::PropertyOwnerRef& owner,
                                     const core::PropertyId& property) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_property({owner, property, std::nullopt});
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Properties, "property unset"),
        [&](RuntimeCommandGateway* gateway) { return gateway->unset_property(owner, property); });
}

core::Result<core::RoomId, core::Diagnostics>
RuntimeCapabilitySet::create_room(RuntimeInstanceConfigurationRequest source) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Room, "Room instance creation"),
        [&](RuntimeCommandGateway* gateway) { return gateway->create_room(std::move(source)); });
}

core::Result<core::CharacterId, core::Diagnostics>
RuntimeCapabilitySet::create_character(RuntimeInstanceConfigurationRequest source,
                                       core::CharacterWorldLocation location, bool enabled,
                                       bool visible) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient) {
        auto buffered =
            buffer_controller_world(RuntimeCapabilityGroup::Character,
                                    core::ControllerCreateCharacter{
                                        std::move(source), std::move(location), enabled, visible});
        using Result = core::Result<core::CharacterId, core::Diagnostics>;
        if (!buffered)
            return Result::failure(std::move(buffered).error());
        return Result::success(std::get<core::CharacterId>(std::move(buffered).value()));
    }
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Character, "Character instance creation"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->create_character(std::move(source), std::move(location), enabled,
                                             visible);
        });
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeCapabilitySet::create_interactable_quantity(
    core::InteractableDefinitionId definition, std::uint64_t quantity,
    core::compiled::InteractableLocation location, bool enabled, bool visible,
    InteractableRoomPresentationPolicy presentation) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient) {
        auto buffered = buffer_controller_world(
            RuntimeCapabilityGroup::Interactable,
            core::ControllerCreateQuantity{std::move(definition), quantity, std::move(location),
                                           enabled, visible, presentation});
        using Result = core::Result<InteractableQuantityMutation, core::Diagnostics>;
        if (!buffered)
            return Result::failure(std::move(buffered).error());
        return Result::success(std::get<InteractableQuantityMutation>(std::move(buffered).value()));
    }
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Interactable, "Interactable quantity creation"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->create_interactable_quantity(std::move(definition), quantity,
                                                         std::move(location), enabled, visible,
                                                         presentation);
        });
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeCapabilitySet::split_interactable_quantity(core::InteractableInstanceId source,
                                                  std::uint64_t quantity) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient) {
        auto buffered =
            buffer_controller_world(RuntimeCapabilityGroup::Interactable,
                                    core::ControllerSplitQuantity{std::move(source), quantity});
        using Result = core::Result<InteractableQuantityMutation, core::Diagnostics>;
        if (!buffered)
            return Result::failure(std::move(buffered).error());
        return Result::success(std::get<InteractableQuantityMutation>(std::move(buffered).value()));
    }
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Interactable, "Interactable quantity split"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->split_interactable_quantity(std::move(source), quantity);
        });
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeCapabilitySet::merge_interactable_quantities(core::InteractableInstanceId receiver,
                                                    core::InteractableInstanceId donor) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient) {
        auto buffered = buffer_controller_world(
            RuntimeCapabilityGroup::Interactable,
            core::ControllerMergeQuantity{std::move(receiver), std::move(donor)});
        using Result = core::Result<InteractableQuantityMutation, core::Diagnostics>;
        if (!buffered)
            return Result::failure(std::move(buffered).error());
        return Result::success(std::get<InteractableQuantityMutation>(std::move(buffered).value()));
    }
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Interactable, "Interactable quantity merge"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->merge_interactable_quantities(std::move(receiver), std::move(donor));
        });
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeCapabilitySet::transfer_interactable_quantity(
    core::InteractableInstanceId source, std::uint64_t quantity,
    core::compiled::InteractableLocation location) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient) {
        auto buffered = buffer_controller_world(
            RuntimeCapabilityGroup::Interactable,
            core::ControllerTransferQuantity{std::move(source), quantity, std::move(location)});
        using Result = core::Result<InteractableQuantityMutation, core::Diagnostics>;
        if (!buffered)
            return Result::failure(std::move(buffered).error());
        return Result::success(std::get<InteractableQuantityMutation>(std::move(buffered).value()));
    }
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Interactable, "Interactable quantity transfer"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->transfer_interactable_quantity(std::move(source), quantity,
                                                           std::move(location));
        });
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeCapabilitySet::transfer_interactable_quantity(
    InteractableQuantityFilter filter, std::uint64_t quantity,
    core::compiled::InteractableLocation location) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient) {
        auto buffered = buffer_controller_world(
            RuntimeCapabilityGroup::Interactable,
            core::ControllerTransferQuantity{std::move(filter), quantity, std::move(location)});
        using Result = core::Result<InteractableQuantityMutation, core::Diagnostics>;
        if (!buffered)
            return Result::failure(std::move(buffered).error());
        return Result::success(std::get<InteractableQuantityMutation>(std::move(buffered).value()));
    }
    return invoke_checked(require_command(RuntimeCapabilityGroup::Interactable,
                                          "Interactable aggregate quantity transfer"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->transfer_interactable_quantity(
                                  std::move(filter), quantity, std::move(location));
                          });
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeCapabilitySet::add_interactable_quantity(core::InteractableDefinitionId definition,
                                                std::uint64_t quantity,
                                                core::compiled::InteractableLocation location) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient) {
        auto buffered = buffer_controller_world(
            RuntimeCapabilityGroup::Interactable,
            core::ControllerAddQuantity{std::move(definition), quantity, std::move(location)});
        using Result = core::Result<InteractableQuantityMutation, core::Diagnostics>;
        if (!buffered)
            return Result::failure(std::move(buffered).error());
        return Result::success(std::get<InteractableQuantityMutation>(std::move(buffered).value()));
    }
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Interactable, "Interactable quantity add"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->add_interactable_quantity(std::move(definition), quantity,
                                                      std::move(location));
        });
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeCapabilitySet::consume_interactable_quantity(core::InteractableInstanceId instance,
                                                    std::uint64_t quantity) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient) {
        auto buffered =
            buffer_controller_world(RuntimeCapabilityGroup::Interactable,
                                    core::ControllerConsumeQuantity{std::move(instance), quantity});
        using Result = core::Result<InteractableQuantityMutation, core::Diagnostics>;
        if (!buffered)
            return Result::failure(std::move(buffered).error());
        return Result::success(std::get<InteractableQuantityMutation>(std::move(buffered).value()));
    }
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Interactable, "Interactable quantity consume"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->consume_interactable_quantity(std::move(instance), quantity);
        });
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeCapabilitySet::consume_interactable_quantity(InteractableQuantityFilter filter,
                                                    std::uint64_t quantity) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient) {
        auto buffered =
            buffer_controller_world(RuntimeCapabilityGroup::Interactable,
                                    core::ControllerConsumeQuantity{std::move(filter), quantity});
        using Result = core::Result<InteractableQuantityMutation, core::Diagnostics>;
        if (!buffered)
            return Result::failure(std::move(buffered).error());
        return Result::success(std::get<InteractableQuantityMutation>(std::move(buffered).value()));
    }
    return invoke_checked(require_command(RuntimeCapabilityGroup::Interactable,
                                          "Interactable aggregate quantity consume"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->consume_interactable_quantity(std::move(filter),
                                                                            quantity);
                          });
}

core::Result<std::uint64_t, core::Diagnostics>
RuntimeCapabilitySet::aggregate_interactable_quantity(
    const InteractableQuantityFilter& filter) const
{
    return invoke_checked(
        require_query(RuntimeCapabilityGroup::Interactable, "Interactable aggregate quantity"),
        [&](const RuntimeCommandGateway* gateway) {
            return gateway->aggregate_interactable_quantity(filter);
        });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::replace_instance_configuration(
    core::GameplayInstanceRef instance, RuntimeInstanceConfigurationRequest source) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient) {
        auto buffered = buffer_controller_world(
            instance_group(instance),
            core::ControllerReplaceConfiguration{instance, std::move(source)});
        using Result = core::Result<void, core::Diagnostics>;
        if (!buffered)
            return Result::failure(std::move(buffered).error());
        return Result::success();
    }
    return invoke_checked(
        require_command(instance_group(instance), "Gameplay Instance configuration replacement"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->replace_instance_configuration(std::move(instance), std::move(source));
        });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::clear_instance_configuration(core::GameplayInstanceRef instance) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient) {
        auto buffered = buffer_controller_world(instance_group(instance),
                                                core::ControllerClearConfiguration{instance});
        using Result = core::Result<void, core::Diagnostics>;
        if (!buffered)
            return Result::failure(std::move(buffered).error());
        return Result::success();
    }
    return invoke_checked(
        require_command(instance_group(instance), "Gameplay Instance configuration clearing"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->clear_instance_configuration(std::move(instance));
        });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::retarget_room_exit(core::RoomId room, core::RoomExitId exit,
                                         core::RoomId target) const
{
    return invoke_checked(require_command(RuntimeCapabilityGroup::Room, "Room Exit retargeting"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->retarget_room_exit(std::move(room), std::move(exit),
                                                                 std::move(target));
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::destroy_instance(core::GameplayInstanceRef instance) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient) {
        auto buffered = buffer_controller_world(instance_group(instance),
                                                core::ControllerDestroyInstance{instance});
        using Result = core::Result<void, core::Diagnostics>;
        if (!buffered)
            return Result::failure(std::move(buffered).error());
        return Result::success();
    }
    return invoke_checked(
        require_command(instance_group(instance), "Gameplay Instance destruction"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->destroy_instance(std::move(instance));
        });
}

core::Result<core::RuntimeInstanceProvenance, core::Diagnostics>
RuntimeCapabilitySet::instance_provenance(const core::GameplayInstanceRef& instance) const
{
    return invoke_checked(
        require_query(instance_group(instance), "Gameplay Instance provenance query"),
        [&](const RuntimeCommandGateway* gateway) {
            return gateway->instance_provenance(instance);
        });
}

core::Result<core::compiled::InteractableLocation, core::Diagnostics>
RuntimeCapabilitySet::interactable_location(const core::InteractableInstanceId& interactable) const
{
    return invoke_checked(
        require_provider(RuntimeCapabilityGroup::Interactable, "Interactable location query"),
        [&](const RuntimeQueryProvider* provider) {
            return provider->interactable_location(interactable);
        });
}

core::Result<std::uint64_t, core::Diagnostics>
RuntimeCapabilitySet::interactable_quantity(const core::InteractableInstanceId& interactable) const
{
    return invoke_checked(
        require_query(RuntimeCapabilityGroup::Interactable, "Interactable quantity query"),
        [&](const RuntimeCommandGateway* gateway) {
            return gateway->interactable_quantity(interactable);
        });
}

core::Result<core::CharacterWorldLocation, core::Diagnostics>
RuntimeCapabilitySet::character_location(const core::CharacterId& character) const
{
    return invoke_checked(
        require_provider(RuntimeCapabilityGroup::Character, "Character location query"),
        [&](const RuntimeQueryProvider* provider) {
            return provider->character_location(character);
        });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::request_interactable_location(
    core::InteractableInstanceId interactable, core::compiled::InteractableLocation target,
    bool require_drop, std::optional<core::DropSelection> drop) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient) {
        return buffer_controller_state(
            RuntimeCapabilityGroup::Interactable,
            core::ControllerMoveInteractable{std::move(interactable), std::move(target),
                                             require_drop, std::move(drop)});
    }
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Interactable, "Interactable move"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->request_interactable_location(
                std::move(interactable), std::move(target), require_drop, std::move(drop));
        });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::request_character_location(core::CharacterId character,
                                                 core::CharacterWorldLocation target) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_state(
            RuntimeCapabilityGroup::Character,
            core::ControllerMoveCharacter{std::move(character), std::move(target)});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Character, "Character move"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->request_character_world_state(
                                  std::move(character), std::move(target), std::nullopt,
                                  std::nullopt);
                          });
}

core::Result<InteractableVisibilityObservation, core::Diagnostics>
RuntimeCapabilitySet::interactable_visibility(
    const core::InteractableInstanceId& interactable) const
{
    return invoke_checked(
        require_query(RuntimeCapabilityGroup::Interactable, "Canonical Interactable visibility"),
        [&](const RuntimeCommandGateway* gateway) {
            return gateway->interactable_visibility(interactable);
        });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::move_interactable_offscreen(
    const core::InteractableInstanceId& interactable, const core::RoomId& room,
    const core::StageMountSlotId& mount, const core::StageNodePath& node,
    RuntimePublicationRevision revision) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_state(
            RuntimeCapabilityGroup::Interactable,
            core::ControllerMoveOffscreen{interactable, room, mount, node, revision.number()});
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Interactable, "Off-screen Interactable relocation"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->move_interactable_offscreen(interactable, room, mount, node, revision);
        });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::request_navigation(core::compiled::RoomExitRef exit) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_transition(RuntimeCapabilityGroup::Room,
                                            core::ControllerNavigate{std::move(exit)});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Room, "Room navigation"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->request_navigation(std::move(exit));
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::request_transient(core::SceneId scene) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_transition(RuntimeCapabilityGroup::Flow,
                                            core::ControllerStartTransient{std::move(scene)});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Flow, "transient Scene start"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->request_transient(std::move(scene));
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::request_transient(core::DialogueId dialogue) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_transition(RuntimeCapabilityGroup::Flow,
                                            core::ControllerStartTransient{std::move(dialogue)});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Flow, "transient Dialogue start"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->request_transient(std::move(dialogue));
                          });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::request_child(core::SceneId scene) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_transition(RuntimeCapabilityGroup::Flow,
                                            core::ControllerCallChild{std::move(scene)});
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Flow, "child Scene call"),
        [&](RuntimeCommandGateway* gateway) { return gateway->request_child(std::move(scene)); });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::request_child(core::DialogueId dialogue) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_transition(RuntimeCapabilityGroup::Flow,
                                            core::ControllerCallChild{std::move(dialogue)});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Flow, "child Dialogue call"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->request_child(std::move(dialogue));
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::request_tail_replacement(core::FlowTarget target) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_transition(RuntimeCapabilityGroup::Flow,
                                            core::ControllerReplaceFlow{std::move(target)});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Flow, "Flow tail replacement"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->request_tail_replacement(std::move(target));
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::request_notification(std::string message) const
{
    return invoke_checked(require_command(RuntimeCapabilityGroup::Game, "notification"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->request_notification(std::move(message));
                          });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::seed_random(std::uint64_t seed) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Random, "random seed"),
        [&](RuntimeCommandGateway* gateway) { return gateway->seed_random(seed); });
}

core::Result<std::int64_t, core::Diagnostics>
RuntimeCapabilitySet::random_integer(std::int64_t minimum, std::int64_t maximum) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Random, "random integer draw"),
        [&](RuntimeCommandGateway* gateway) { return gateway->random_integer(minimum, maximum); });
}

core::Result<double, core::Diagnostics> RuntimeCapabilitySet::random_unit() const
{
    return invoke_checked(require_command(RuntimeCapabilityGroup::Random, "random unit draw"),
                          [](RuntimeCommandGateway* gateway) { return gateway->random_unit(); });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::activate_map_connection(core::MapId map,
                                              core::MapConnectionId connection) const
{
    return invoke_checked(require_command(RuntimeCapabilityGroup::Map, "Map activation"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->activate_map_connection(std::move(map),
                                                                      std::move(connection));
                          });
}

core::Result<std::optional<core::LayoutId>, core::Diagnostics>
RuntimeCapabilitySet::layout(core::compiled::LayoutSlot slot) const
{
    return invoke_checked(
        require_query(RuntimeCapabilityGroup::Presentation, "Layout query"),
        [&](const RuntimeCommandGateway* gateway) { return gateway->layout(slot); });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::set_layout(core::compiled::LayoutSlot slot, core::LayoutId layout) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_state(RuntimeCapabilityGroup::Presentation,
                                       core::ControllerReservedLayout{slot, std::move(layout)});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Presentation, "Layout mutation"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->set_layout(slot, std::move(layout));
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::clear_layout(core::compiled::LayoutSlot slot) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_state(RuntimeCapabilityGroup::Presentation,
                                       core::ControllerReservedLayout{slot, std::nullopt});
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "Layout clearing"),
        [&](RuntimeCommandGateway* gateway) { return gateway->clear_layout(slot); });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::upsert_mounted_stage(core::DesiredMountedStage value) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_state(RuntimeCapabilityGroup::Presentation,
                                       core::ControllerMountStage{std::move(value)});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Presentation, "Stage mount"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->upsert_mounted_stage(std::move(value));
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::remove_mounted_stage(core::StageMountKey key) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_state(RuntimeCapabilityGroup::Presentation,
                                       core::ControllerUnmountStage{std::move(key)});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Presentation, "Stage unmount"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->remove_mounted_stage(std::move(key));
                          });
}

core::Result<std::optional<core::DesiredMountedStage>, core::Diagnostics>
RuntimeCapabilitySet::mounted_stage(const core::StageMountKey& key) const
{
    return invoke_checked(
        require_query(RuntimeCapabilityGroup::Presentation, "Stage mount query"),
        [&](const RuntimeCommandGateway* gateway) { return gateway->mounted_stage(key); });
}

core::Result<core::StageNodeKey, core::Diagnostics>
RuntimeCapabilitySet::resolve_hud_controller(const StageMountSelector& mount,
                                             const core::StageNodePath& path,
                                             const core::LayoutId& layout) const
{
    return invoke_checked(require_query(RuntimeCapabilityGroup::Presentation, "HUD connection"),
                          [&](const RuntimeCommandGateway* gateway) {
                              return gateway->resolve_hud_controller(mount, path, layout);
                          });
}

core::Result<core::StageMountKey, core::Diagnostics>
RuntimeCapabilitySet::resolve_feed_binding(const StageMountSelector& mount,
                                           const core::RenderSurfaceId& surface) const
{
    return invoke_checked(require_query(RuntimeCapabilityGroup::Presentation, "Feed binding"),
                          [&](const RuntimeCommandGateway* gateway) {
                              return gateway->resolve_feed_binding(mount, surface);
                          });
}

core::Result<core::StageNodePath, core::Diagnostics>
RuntimeCapabilitySet::stage_camera(const StageMountSelector& mount,
                                   const std::optional<core::StageOutputId>& output) const
{
    return invoke_checked(
        require_query(RuntimeCapabilityGroup::Presentation, "Stage Camera query"),
        [&](const RuntimeCommandGateway* gateway) { return gateway->stage_camera(mount, output); });
}

core::Result<core::Transform, core::Diagnostics>
RuntimeCapabilitySet::stage_transform(const StageMountSelector& mount,
                                      const core::StageNodePath& path) const
{
    return invoke_checked(
        require_query(RuntimeCapabilityGroup::Presentation, "Stage transform query"),
        [&](const RuntimeCommandGateway* gateway) {
            return gateway->stage_transform(mount, path);
        });
}

core::Result<core::CameraLens, core::Diagnostics>
RuntimeCapabilitySet::stage_camera_lens(const StageMountSelector& mount,
                                        const core::StageNodePath& path) const
{
    return invoke_checked(require_query(RuntimeCapabilityGroup::Presentation, "Camera lens query"),
                          [&](const RuntimeCommandGateway* gateway) {
                              return gateway->stage_camera_lens(mount, path);
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::set_stage_parameters(const core::StageId& stage, core::StageNodePath path,
                                           core::StageParameterOverride patch) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return core::Result<void, core::Diagnostics>::failure(
            {{"spatial.controller_parameters_unavailable",
              "Stage Controllers cannot write saved Stage parameters."}});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Presentation, "Stage parameters"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->set_stage_parameters(stage, std::move(path),
                                                                   std::move(patch));
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::set_stage_audio(const core::StageId& stage, core::StageNodePath path,
                                      core::StageAudioWrite write) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return core::Result<void, core::Diagnostics>::failure(
            {{"spatial.controller_audio_unavailable",
              "A Stage Controller cannot change saved Audio Source playback."}});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Presentation, "Stage audio"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->set_stage_audio(stage, std::move(path), write);
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::set_particle_emitting(const core::StageId& stage, core::StageNodePath path,
                                            std::optional<bool> emitting) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return core::Result<void, core::Diagnostics>::failure(
            {{"spatial.controller_particle_unavailable",
              "A Stage Controller cannot change saved Particle Emitter state."}});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Presentation, "Particle Emitter"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->set_particle_emitting(stage, std::move(path),
                                                                    emitting);
                          });
}

core::Result<RuntimeCommandGateway*, core::Diagnostics>
RuntimeCapabilitySet::require_stage_change(std::string_view operation, bool await_completion) const
{
    // Another script may be suspended while a Layout event or tool runs. It must not wait for them.
    if (await_completion && !describe(m_profile).may_yield)
        return core::Result<RuntimeCommandGateway*, core::Diagnostics>::failure(denied(operation));
    return require_command(RuntimeCapabilityGroup::Presentation, operation);
}

core::Result<bool, core::Diagnostics>
RuntimeCapabilitySet::set_stage_transform(const StageMountSelector& mount, core::StageNodePath path,
                                          core::StageTransformChange change,
                                          StageChangeTiming timing, bool await_completion) const
{
    return invoke_checked(require_stage_change("Stage transform", await_completion),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->set_stage_transform(mount, std::move(path),
                                                                  std::move(change), timing,
                                                                  await_completion);
                          });
}

core::Result<bool, core::Diagnostics> RuntimeCapabilitySet::set_stage_camera(
    const StageMountSelector& mount, std::optional<core::StageOutputId> output,
    std::optional<core::StageNodePath> camera,
    std::optional<core::compiled::CameraSelectionOwner> selection_owner, StageChangeTiming timing,
    bool await_completion) const
{
    return invoke_checked(require_stage_change("Stage Camera selection", await_completion),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->set_stage_camera(mount, std::move(output),
                                                               std::move(camera), selection_owner,
                                                               timing, await_completion);
                          });
}

core::Result<bool, core::Diagnostics>
RuntimeCapabilitySet::set_composition_inputs(const core::StageId& stage, core::StageNodePath path,
                                             const CompositionInputArguments& arguments,
                                             StageChangeTiming timing, bool await_completion) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return core::Result<bool, core::Diagnostics>::failure(
            {{"composition.controller_inputs_unavailable",
              "A Stage Controller cannot change saved Composition Inputs."}});
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "Composition Input"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->set_composition_inputs(stage, std::move(path), arguments, timing,
                                                   await_completion);
        });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::set_stage_light(const core::StageId& stage, core::StageNodePath path,
                                      core::LightOverride patch) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return core::Result<void, core::Diagnostics>::failure(
            {{"spatial.controller_light_unavailable", "Use the Stage Controller Light contract."}});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Presentation, "Stage Light"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->set_stage_light(stage, std::move(path), patch);
                          });
}

core::Result<StageMotionPosition, core::Diagnostics> RuntimeCapabilitySet::stage_playback(
    core::PresentationOwner owner, const core::compiled::StageMotionInstructionTarget& target,
    const PlaybackIdentity* expected, const StageMotionControl* control) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return core::Result<StageMotionPosition, core::Diagnostics>::failure(
            {{"playback.unavailable", "Stage playback requires gameplay authority."}});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Presentation, "Stage playback"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->stage_playback(std::move(owner), target, expected,
                                                             control);
                          });
}
core::Result<bool, core::Diagnostics> RuntimeCapabilitySet::register_stage_playback_wait(
    core::PresentationOwner owner, const core::compiled::StageMotionInstructionTarget& target,
    const PlaybackIdentity* expected, const PlaybackWaitSpec& wait) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return core::Result<bool, core::Diagnostics>::failure(
            {{"playback.wait_unavailable",
              "Stage playback waits require a yield-capable gameplay Lua invocation."}});
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "Stage playback wait"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->register_stage_playback_wait(std::move(owner), target, expected, wait,
                                                         std::nullopt);
        });
}
core::Result<std::optional<PlayVideoOutcome>, core::Diagnostics>
RuntimeCapabilitySet::take_last_playback_wait_outcome() const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "Stage playback wait outcome"),
        [](RuntimeCommandGateway* gateway) {
            return core::Result<std::optional<PlayVideoOutcome>, core::Diagnostics>::success(
                gateway->take_last_playback_wait_outcome());
        });
}
core::Result<std::uint64_t, core::Diagnostics> RuntimeCapabilitySet::subscribe_stage_playback(
    core::PresentationOwner target_owner,
    const core::compiled::StageMotionInstructionTarget& target, const PlaybackIdentity* expected,
    core::PresentationOwner subscription_owner, PlaybackEventKind event,
    std::optional<std::string> marker_filter) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return core::Result<std::uint64_t, core::Diagnostics>::failure(
            {{"playback.unavailable", "Stage playback callbacks require gameplay authority."}});
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "Stage playback callback"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->subscribe_stage_playback(std::move(target_owner), target, expected,
                                                     std::move(subscription_owner), event,
                                                     std::move(marker_filter));
        });
}
core::Result<bool, core::Diagnostics>
RuntimeCapabilitySet::unsubscribe_stage_playback(std::uint64_t subscription_id) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "Stage playback unsubscribe"),
        [&](RuntimeCommandGateway* gateway) {
            return core::Result<bool, core::Diagnostics>::success(
                gateway->unsubscribe_stage_playback(subscription_id));
        });
}
core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
RuntimeCapabilitySet::cinematic_playback(const core::CinematicPlaybackFilter& filter,
                                         const PlaybackIdentity* expected,
                                         const StageMotionControl* control) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return core::Result<core::CinematicPlaybackStatus, core::Diagnostics>::failure(
            {{"playback.unavailable", "Cinematic playback requires gameplay authority."}});
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "Cinematic playback"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->cinematic_playback(filter, expected, control);
        });
}
core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
RuntimeCapabilitySet::cinematic_audio_control(core::PresentationOperationId operation,
                                              const PlaybackIdentity* expected,
                                              std::optional<float> volume,
                                              std::optional<bool> muted) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return core::Result<core::CinematicPlaybackStatus, core::Diagnostics>::failure(
            {{"playback.unavailable", "Cinematic playback requires gameplay authority."}});
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "Cinematic audio control"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->cinematic_audio_control(operation, expected, volume, muted);
        });
}
core::Result<bool, core::Diagnostics>
RuntimeCapabilitySet::register_cinematic_playback_wait(core::PresentationOperationId operation,
                                                       const PlaybackIdentity* expected,
                                                       const PlaybackWaitSpec& wait) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return core::Result<bool, core::Diagnostics>::failure(
            {{"playback.wait_unavailable",
              "Cinematic playback waits require a yield-capable gameplay Lua invocation."}});
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "Cinematic playback wait"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->register_cinematic_playback_wait(operation, expected, wait,
                                                             std::nullopt);
        });
}
core::Result<std::uint64_t, core::Diagnostics> RuntimeCapabilitySet::subscribe_cinematic_playback(
    core::PresentationOperationId operation, const PlaybackIdentity* expected,
    core::PresentationOwner subscription_owner, PlaybackEventKind event,
    std::optional<std::string> marker_filter) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return core::Result<std::uint64_t, core::Diagnostics>::failure(
            {{"playback.unavailable", "Cinematic playback callbacks require gameplay authority."}});
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "Cinematic playback callback"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->subscribe_cinematic_playback(operation, expected,
                                                         std::move(subscription_owner), event,
                                                         std::move(marker_filter));
        });
}
core::Result<core::PresentationOperationId, core::Diagnostics>
RuntimeCapabilitySet::scene_video_event_operation(const core::SceneStepId& event) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return core::Result<core::PresentationOperationId, core::Diagnostics>::failure(
            {{"playback.unavailable", "Cinematic playback requires gameplay authority."}});
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "Cinematic event lookup"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->scene_video_event_operation(event);
        });
}
core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::apply_model_playback(core::PresentationOwner owner,
                                           core::compiled::ModelPlaybackCommand command) const
{
    // Disposable/controller-local playback is deliberately owned by the separate
    // Stage Controller contract, not the gameplay deferred command queue.
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return core::Result<void, core::Diagnostics>::failure(
            {{"model.controller_playback_unavailable",
              "Use the Stage Controller playback contract."}});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Presentation, "Model playback"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->apply_model_playback(std::move(owner),
                                                                   std::move(command));
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::upsert_mounted_layout(core::DesiredMountedLayout value,
                                            std::optional<LayoutFadeRequest> entrance) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient) {
        return buffer_controller_state(RuntimeCapabilityGroup::Presentation,
                                       core::ControllerMountLayout{std::move(value), entrance});
    }
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "custom Layout mutation"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->upsert_mounted_layout(std::move(value), entrance);
        });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::remove_mounted_layout(core::MountedLayoutPresentationKey key,
                                            core::PresentationOwner owner,
                                            std::optional<LayoutFadeRequest> exit) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient) {
        return buffer_controller_state(
            RuntimeCapabilityGroup::Presentation,
            core::ControllerUnmountLayout{std::move(key), std::move(owner), exit});
    }
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "custom Layout clearing"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->remove_mounted_layout(std::move(key), std::move(owner), exit);
        });
}

core::Result<std::optional<core::DesiredMountedLayout>, core::Diagnostics>
RuntimeCapabilitySet::mounted_layout(const core::MountedLayoutPresentationKey& key,
                                     const core::PresentationOwner& owner) const
{
    return invoke_checked(
        require_query(RuntimeCapabilityGroup::Presentation, "custom Layout query"),
        [&](const RuntimeCommandGateway* gateway) { return gateway->mounted_layout(key, owner); });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::set_gameplay_cursor(std::string name) const
{
    return invoke_checked(require_cursor_command("cursor command"),
                          [&](RuntimeCursorCommandProvider* provider) {
                              return provider->set_gameplay_cursor(std::move(name));
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::set_gameplay_cursor_image(core::AssetId asset,
                                                std::optional<std::uint32_t> hotspot_x,
                                                std::optional<std::uint32_t> hotspot_y) const
{
    return invoke_checked(require_cursor_command("cursor image command"),
                          [&](RuntimeCursorCommandProvider* provider) {
                              return provider->set_gameplay_cursor_image(std::move(asset),
                                                                         hotspot_x, hotspot_y);
                          });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::clear_gameplay_cursor() const
{
    return invoke_checked(
        require_cursor_command("cursor clear command"),
        [](RuntimeCursorCommandProvider* provider) { return provider->clear_gameplay_cursor(); });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::upsert_background_override(core::DesiredBackgroundOverride value) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "background mutation"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->upsert_background_override(std::move(value));
        });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::remove_background_override(core::PresentationOwner owner) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "background clearing"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->remove_background_override(std::move(owner));
        });
}

core::Result<std::optional<core::DesiredBackgroundOverride>, core::Diagnostics>
RuntimeCapabilitySet::background_override(const core::PresentationOwner& owner) const
{
    return invoke_checked(
        require_query(RuntimeCapabilityGroup::Presentation, "background query"),
        [&](const RuntimeCommandGateway* gateway) { return gateway->background_override(owner); });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::upsert_actor_presentation(core::DesiredActorPresentation value) const
{
    return invoke_checked(require_command(RuntimeCapabilityGroup::Presentation, "actor mutation"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->upsert_actor_presentation(std::move(value));
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::remove_actor_presentation(core::ActorPresentationKey key,
                                                core::PresentationOwner owner) const
{
    return invoke_checked(require_command(RuntimeCapabilityGroup::Presentation, "actor clearing"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->remove_actor_presentation(std::move(key),
                                                                        std::move(owner));
                          });
}

core::Result<std::optional<core::DesiredActorPresentation>, core::Diagnostics>
RuntimeCapabilitySet::actor_presentation(const core::ActorPresentationKey& key,
                                         const core::PresentationOwner& owner) const
{
    return invoke_checked(require_query(RuntimeCapabilityGroup::Presentation, "actor query"),
                          [&](const RuntimeCommandGateway* gateway) {
                              return gateway->actor_presentation(key, owner);
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::upsert_presentation_prop(core::DesiredPresentationProp value) const
{
    return invoke_checked(require_command(RuntimeCapabilityGroup::Presentation, "prop mutation"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->upsert_presentation_prop(std::move(value));
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::remove_presentation_prop(core::PresentationPropInstanceId instance,
                                               core::PresentationOwner owner) const
{
    return invoke_checked(require_command(RuntimeCapabilityGroup::Presentation, "prop clearing"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->remove_presentation_prop(std::move(instance),
                                                                       std::move(owner));
                          });
}

core::Result<std::optional<core::DesiredPresentationProp>, core::Diagnostics>
RuntimeCapabilitySet::presentation_prop(const core::PresentationPropInstanceId& instance,
                                        const core::PresentationOwner& owner) const
{
    return invoke_checked(require_query(RuntimeCapabilityGroup::Presentation, "prop query"),
                          [&](const RuntimeCommandGateway* gateway) {
                              return gateway->presentation_prop(instance, owner);
                          });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::upsert_presentation_environment(
    core::DesiredPresentationEnvironment value) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "environment loop mutation"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->upsert_presentation_environment(std::move(value));
        });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::remove_presentation_environment(
    core::PresentationEnvironmentInstanceId instance, core::PresentationOwner owner) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "environment loop clearing"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->remove_presentation_environment(std::move(instance), std::move(owner));
        });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::remove_presentation_environments(
    core::PresentationEnvironmentStopKey stop_key, core::PresentationOwner owner) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "environment loop stop-key clearing"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->remove_presentation_environments(std::move(stop_key), std::move(owner));
        });
}

core::Result<std::optional<core::DesiredPresentationEnvironment>, core::Diagnostics>
RuntimeCapabilitySet::presentation_environment(
    const core::PresentationEnvironmentInstanceId& instance,
    const core::PresentationOwner& owner) const
{
    return invoke_checked(require_query(RuntimeCapabilityGroup::Presentation, "environment query"),
                          [&](const RuntimeCommandGateway* gateway) {
                              return gateway->presentation_environment(instance, owner);
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::upsert_motion_selection(core::DesiredMotionSelection value) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "motion selection mutation"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->upsert_motion_selection(std::move(value));
        });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::remove_motion_selection(core::MotionSelectionTarget target,
                                              core::PresentationOwner owner) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "motion selection clearing"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->remove_motion_selection(std::move(target), std::move(owner));
        });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::request_motion(MotionRequest request) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "finite motion request"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->request_motion(std::move(request));
        });
}

core::Result<PlayVideoStarted, core::Diagnostics>
RuntimeCapabilitySet::request_play_video(PlayVideoRequest request) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "cinematic video playback request"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->request_play_video(std::move(request));
        });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::request_cinematic_control(CinematicControlCommand command) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "cinematic video control"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->request_cinematic_control(std::move(command));
        });
}

core::Result<std::optional<PlayVideoOutcome>, core::Diagnostics>
RuntimeCapabilitySet::take_last_play_video_outcome() const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "cinematic video playback outcome"),
        [&](RuntimeCommandGateway* gateway) {
            return core::Result<std::optional<PlayVideoOutcome>, core::Diagnostics>::success(
                gateway->take_last_play_video_outcome());
        });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::upsert_material_selection(core::DesiredMaterialSelection value) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "Material selection mutation"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->upsert_material_selection(std::move(value));
        });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::remove_material_selection(core::MaterialSelectionTarget target,
                                                core::PresentationOwner owner) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "Material selection clearing"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->remove_material_selection(std::move(target), std::move(owner));
        });
}

core::Result<std::optional<core::DesiredMaterialSelection>, core::Diagnostics>
RuntimeCapabilitySet::material_selection(const core::MaterialSelectionTarget& target,
                                         const core::PresentationOwner& owner) const
{
    return invoke_checked(
        require_query(RuntimeCapabilityGroup::Presentation, "Material selection query"),
        [&](const RuntimeCommandGateway* gateway) {
            return gateway->material_selection(target, owner);
        });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::upsert_material_parameter(core::DesiredMaterialParameter value) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "Material Parameter mutation"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->upsert_material_parameter(std::move(value));
        });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::remove_material_parameter(
    core::MaterialParameterTarget occurrence, core::PresentationOwner owner,
    core::MaterialId material, std::string parameter) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "Material Parameter clearing"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->remove_material_parameter(std::move(occurrence), std::move(owner),
                                                      std::move(material), std::move(parameter));
        });
}

core::Result<std::optional<core::DesiredMaterialParameter>, core::Diagnostics>
RuntimeCapabilitySet::material_parameter(const core::MaterialParameterTarget& occurrence,
                                         const core::PresentationOwner& owner,
                                         const core::MaterialId& material,
                                         std::string_view parameter) const
{
    return invoke_checked(
        require_query(RuntimeCapabilityGroup::Presentation, "Material Parameter query"),
        [&](const RuntimeCommandGateway* gateway) {
            return gateway->material_parameter(occurrence, owner, material, parameter);
        });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::upsert_postprocess_effect(core::DesiredPostprocessEffect value) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "postprocess Effect mutation"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->upsert_postprocess_effect(std::move(value));
        });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::remove_postprocess_effect(core::PostprocessEffectInstanceId instance,
                                                core::PresentationOwner owner) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Presentation, "postprocess Effect clearing"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->remove_postprocess_effect(std::move(instance), std::move(owner));
        });
}

core::Result<std::optional<core::DesiredPostprocessEffect>, core::Diagnostics>
RuntimeCapabilitySet::postprocess_effect(const core::PostprocessEffectInstanceId& instance,
                                         const core::PresentationOwner& owner) const
{
    return invoke_checked(
        require_query(RuntimeCapabilityGroup::Presentation, "postprocess Effect query"),
        [&](const RuntimeCommandGateway* gateway) {
            return gateway->postprocess_effect(instance, owner);
        });
}

core::Result<bool, core::Diagnostics> RuntimeCapabilitySet::gameplay_paused() const
{
    return invoke_checked(
        require_query(RuntimeCapabilityGroup::Game, "gameplay pause query"),
        [](const RuntimeCommandGateway* gateway) { return gateway->gameplay_paused(); });
}

core::Result<std::string, core::Diagnostics> RuntimeCapabilitySet::locale() const
{
    return invoke_checked(require_query(RuntimeCapabilityGroup::Game, "locale query"),
                          [](const RuntimeCommandGateway* gateway) { return gateway->locale(); });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::set_gameplay_paused(bool paused) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Game, "gameplay pause mutation"),
        [&](RuntimeCommandGateway* gateway) { return gateway->set_gameplay_paused(paused); });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::restart(core::PersistableValue startup_context, bool show_title) const
{
    return invoke_checked(require_command(RuntimeCapabilityGroup::Game, "Game.restart"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->restart(std::move(startup_context), show_title);
                          });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::request_audio(
    core::compiled::AudioAction action, core::compiled::AudioPurpose purpose,
    std::optional<core::AssetId> asset, std::chrono::milliseconds fade, double gain, double pan,
    bool await_completion, core::compiled::AudioCausality causality,
    core::compiled::AudioPausePolicy pause_policy, core::compiled::AudioSkipBehavior skip_behavior,
    std::optional<std::uint64_t> start_ms, std::optional<core::CharacterId> speaker,
    bool speech_sync, bool duck,
    std::optional<core::compiled::AudioSpatialBinding> spatial_binding) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient) {
        using Result = core::Result<void, core::Diagnostics>;
        if (await_completion || start_ms || speaker || !speech_sync || !m_controller_batch ||
            !m_controller_batch->active() || !can_command(RuntimeCapabilityGroup::Audio))
            return Result::failure(denied("Controller awaited audio"));
        auto gateway = require_query(RuntimeCapabilityGroup::Audio, "Controller audio");
        if (!gateway)
            return Result::failure(std::move(gateway).error());
        core::ControllerAudioCommand command{action,
                                             purpose,
                                             std::move(asset),
                                             fade,
                                             gain,
                                             pan,
                                             causality,
                                             pause_policy,
                                             skip_behavior,
                                             duck,
                                             std::move(spatial_binding)};
        auto valid = gateway.value()->validate_controller_audio(command);
        return valid ? m_controller_batch->append(std::move(command)) : valid;
    }
    return invoke_checked(require_command(RuntimeCapabilityGroup::Audio, "audio command"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->request_audio(action, purpose, std::move(asset), fade,
                                                            gain, pan, await_completion, causality,
                                                            pause_policy, skip_behavior, start_ms,
                                                            std::move(speaker), speech_sync, duck,
                                                            std::move(spatial_binding));
                          });
}

core::Result<std::size_t, core::Diagnostics>
RuntimeCapabilitySet::seek_audio(core::AudioSeekSelection selection,
                                 std::optional<core::PresentationOwner> owner,
                                 std::uint64_t time_ms) const
{
    using Result = core::Result<std::size_t, core::Diagnostics>;
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return Result::failure(denied("Controller audio seek"));
    return invoke_checked(require_command(RuntimeCapabilityGroup::Audio, "audio seek"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->seek_audio(std::move(selection), std::move(owner),
                                                         time_ms);
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::upsert_desired_audio(core::DesiredAudioInstance value) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_state(RuntimeCapabilityGroup::Audio,
                                       core::ControllerSetAudio{std::move(value)});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Audio, "desired audio mutation"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->upsert_desired_audio(std::move(value));
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::remove_desired_audio(core::DesiredAudioInstanceId instance,
                                           core::PresentationOwner owner) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_state(
            RuntimeCapabilityGroup::Audio,
            core::ControllerRemoveAudio{std::move(instance), std::move(owner)});
    return invoke_checked(require_command(RuntimeCapabilityGroup::Audio, "desired audio clearing"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->remove_desired_audio(std::move(instance),
                                                                   std::move(owner));
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::remove_desired_audio_purpose(core::compiled::AudioPurpose purpose,
                                                   core::PresentationOwner owner) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient)
        return buffer_controller_state(
            RuntimeCapabilityGroup::Audio,
            core::ControllerRemoveAudioPurpose{purpose, std::move(owner)});
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Audio, "desired audio purpose clearing"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->remove_desired_audio_purpose(purpose, std::move(owner));
        });
}

core::Result<std::optional<core::DesiredAudioInstance>, core::Diagnostics>
RuntimeCapabilitySet::desired_audio(const core::DesiredAudioInstanceId& instance,
                                    const core::PresentationOwner& owner) const
{
    return invoke_checked(require_query(RuntimeCapabilityGroup::Audio, "desired audio query"),
                          [&](const RuntimeCommandGateway* gateway) {
                              return gateway->desired_audio(instance, owner);
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::upsert_desired_audio_filter(core::DesiredAudioFilter value,
                                                  std::uint32_t fade_ms) const
{
    return invoke_checked(require_command(RuntimeCapabilityGroup::Audio, "Audio Filter mutation"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->upsert_desired_audio_filter(std::move(value),
                                                                          fade_ms);
                          });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::remove_desired_audio_filter(
    core::PresentationOwner owner, core::AudioFilterTarget target,
    std::optional<core::AudioFilterKind> kind, std::uint32_t fade_ms) const
{
    return invoke_checked(require_command(RuntimeCapabilityGroup::Audio, "Audio Filter clearing"),
                          [&](RuntimeCommandGateway* gateway) {
                              return gateway->remove_desired_audio_filter(
                                  std::move(owner), std::move(target), kind, fade_ms);
                          });
}

core::Result<std::vector<core::DesiredAudioFilter>, core::Diagnostics>
RuntimeCapabilitySet::audio_filter_state(const core::PresentationOwner& owner,
                                         const core::AudioFilterTarget& target,
                                         std::optional<core::AudioFilterKind> kind,
                                         bool effective) const
{
    if (m_profile == RuntimeCapabilityProfile::StageControllerAmbient ||
        m_profile == RuntimeCapabilityProfile::StageControllerActivity)
        return core::Result<std::vector<core::DesiredAudioFilter>, core::Diagnostics>::failure(
            denied("Audio Filter query"));
    return invoke_checked(require_query(RuntimeCapabilityGroup::Audio, "Audio Filter query"),
                          [&](const RuntimeCommandGateway* gateway) {
                              return gateway->audio_filter_state(owner, target, kind, effective);
                          });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::append_text_log(core::TextLogEntry entry) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::TextLog, "text-log append"),
        [&](RuntimeCommandGateway* gateway) { return gateway->append_text_log(std::move(entry)); });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::clear_text_log() const
{
    return invoke_checked(require_command(RuntimeCapabilityGroup::TextLog, "text-log clearing"),
                          [](RuntimeCommandGateway* gateway) { return gateway->clear_text_log(); });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::set_composed_character_visible(const core::CharacterId& character,
                                                     bool visible) const
{
    auto* draft = room_composition_draft();
    if (draft == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            denied("Room composition Character visibility"));
    return draft->set_character_visible(character, visible);
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::set_composed_interactable_visible(
    const core::InteractableInstanceId& interactable, bool visible) const
{
    auto* draft = room_composition_draft();
    if (draft == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            denied("Room composition Interactable visibility"));
    return draft->set_interactable_visible(interactable, visible);
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::continue_game() const
{
    return invoke_checked(require_command(RuntimeCapabilityGroup::Game, "Game.continue"),
                          [](RuntimeCommandGateway* gateway) { return gateway->continue_game(); });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::choose(std::size_t zero_based_index) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Game, "Game.choose"),
        [&](RuntimeCommandGateway* gateway) { return gateway->choose(zero_based_index); });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::navigate(std::size_t zero_based_index) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Room, "Game.navigate"),
        [&](RuntimeCommandGateway* gateway) { return gateway->navigate(zero_based_index); });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::select_interactable(core::InteractableInstanceId interactable) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Interactable, "Game.select_interactable"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->select_interactable(std::move(interactable));
        });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::clear_selection() const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Interactable, "Game.clear_selection"),
        [](RuntimeCommandGateway* gateway) { return gateway->clear_selection(); });
}

core::Result<void, core::Diagnostics>
RuntimeCapabilitySet::run_interaction(core::VerbId verb,
                                      std::vector<core::InteractionSubjectBinding> bindings) const
{
    return invoke_checked(
        require_command(RuntimeCapabilityGroup::Interactable, "Game.run_interaction"),
        [&](RuntimeCommandGateway* gateway) {
            return gateway->run_interaction(std::move(verb), std::move(bindings));
        });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::save(core::TypedSaveSlotId slot) const
{
    return invoke_checked(require_command(RuntimeCapabilityGroup::Save, "Game.save"),
                          [&](RuntimeCommandGateway* gateway) { return gateway->save(slot); });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::load(core::TypedSaveSlotId slot) const
{
    return invoke_checked(require_command(RuntimeCapabilityGroup::Save, "Game.load"),
                          [&](RuntimeCommandGateway* gateway) { return gateway->load(slot); });
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::autosave() const
{
    return save(core::TypedSaveSlotId::autosave());
}

core::Result<void, core::Diagnostics> RuntimeCapabilitySet::block_rollback() const
{
    if (m_profile != RuntimeCapabilityProfile::GameplayScript)
        return core::Result<void, core::Diagnostics>::failure(denied("noveltea.rollback.block"));
    return invoke_checked(require_command(RuntimeCapabilityGroup::Flow, "noveltea.rollback.block"),
                          [](RuntimeCommandGateway* gateway) {
                              gateway->request_rollback_barrier();
                              return core::Result<void, core::Diagnostics>::success();
                          });
}

} // namespace noveltea::runtime
