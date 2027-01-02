#include "noveltea/runtime/runtime_executor.hpp"
#include "composition_input_change.hpp"
#include "model_playback_target.hpp"
#include "stage_change.hpp"
#include "noveltea/core/property_resolver.hpp"
#include "noveltea/core/stage_motion.hpp"
#include "noveltea/runtime/runtime_profile_progression.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <type_traits>
#include <utility>

namespace noveltea::runtime {
namespace {

core::Diagnostics execution_error(std::string code, std::string message)
{
    return core::Diagnostics{
        core::Diagnostic{.code = std::move(code), .message = std::move(message)}};
}

core::Diagnostics script_diagnostics(const ScriptInvocationError& error)
{
    return execution_error("execution.scene_script_failed", error.message);
}

runtime::RuntimeCapabilitySet issue_capabilities(runtime::RuntimeCommandGateway& gateway,
                                                 runtime::RuntimeCapabilityProfile profile)
{
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    return *issuer.issue(profile);
}

const core::compiled::SceneInstruction*
find_instruction(const core::compiled::SceneDefinition& scene, const core::SceneStepId& step)
{
    const auto found = std::find_if(
        scene.program.instructions.begin(), scene.program.instructions.end(),
        [&step](const core::compiled::SceneInstruction& instruction) {
            return std::visit([&step](const auto& value) { return value.id == step; }, instruction);
        });
    return found == scene.program.instructions.end() ? nullptr : &*found;
}

core::CompositionValue committed_input(const core::MotionValue& sample)
{
    auto value = core::input_composition_value(sample);
    const auto* color = std::get_if<Color>(&value);
    if (!color)
        return value;
    // Desired colors use the same RGBA8 spelling as authored mount inputs.
    constexpr std::string_view digits = "0123456789abcdef";
    std::string hex = "#";
    for (const float channel : {color->r, color->g, color->b, color->a}) {
        const auto byte = static_cast<unsigned>(std::lround(std::clamp(channel, 0.f, 1.f) * 255));
        hex += digits[byte >> 4];
        hex += digits[byte & 15];
    }
    return hex;
}

std::optional<core::RuntimeValue> activity_payload(const core::CompositionValue& value)
{
    return std::visit(
        [](const auto& item) -> std::optional<core::RuntimeValue> {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, std::int64_t> ||
                          std::is_same_v<T, double> || std::is_same_v<T, std::string>)
                return core::RuntimeValue{item};
            return std::nullopt;
        },
        value);
}

const core::StageActivityContract* activity_contract(const core::CompiledProject& project,
                                                     const core::StageId& id)
{
    const auto* spatial = project.spatial();
    if (!spatial)
        return nullptr;
    const auto found = spatial->stages.find(id);
    if (found == spatial->stages.end())
        return nullptr;
    const auto* primary = core::find_stage_activity_controller(found->second);
    return primary ? &*primary->activity_contract : nullptr;
}

core::Result<core::CompositionInputs, core::Diagnostics>
resolve_activity_inputs(const core::CompiledProject& project, core::SessionState& state,
                        const core::SceneFrame& frame,
                        const core::compiled::RunStageActivityInstruction& instruction)
{
    using Result = core::Result<core::CompositionInputs, core::Diagnostics>;
    const auto* contract = activity_contract(project, instruction.stage);
    if (!contract || contract->inputs.size() != instruction.inputs.size())
        return Result::failure(execution_error("execution.activity_input_mismatch",
                                               "Activity inputs do not match its contract"));
    core::CompositionInputs inputs;
    core::PropertyResolver properties(project, state);
    for (const auto& [name, source] : instruction.inputs) {
        std::optional<core::CompositionValue> value;
        if (const auto* literal = std::get_if<core::CompositionValue>(&source))
            value = *literal;
        else if (const auto* property =
                     std::get_if<core::compiled::StageActivityGlobalInput>(&source)) {
            auto read = properties.get_global(property->property);
            if (!read)
                return Result::failure(read.error());
            if (const auto* found = std::get_if<core::RuntimeValue>(read.value_if()))
                value = core::scalar_composition_value(*found);
        } else {
            const auto& input = std::get<core::compiled::StageActivitySceneInput>(source);
            const auto found = std::ranges::find(frame.inputs, input.input,
                                                 &core::compiled::SceneInputBinding::input_id);
            if (found != frame.inputs.end())
                value = core::scalar_composition_value(found->value);
        }
        const auto declaration = contract->inputs.find(name);
        if (!value || declaration == contract->inputs.end() ||
            !core::validate_composition_value(declaration->second, *value))
            return Result::failure(execution_error("execution.activity_input_mismatch",
                                                   "Invalid evaluated Activity input: " + name));
        inputs.emplace(name, std::move(*value));
    }
    return Result::success(std::move(inputs));
}

std::optional<core::SceneStepId> next_instruction(const core::compiled::SceneDefinition& scene,
                                                  const core::SceneStepId& step)
{
    for (std::size_t index = 0; index < scene.program.instructions.size(); ++index) {
        const bool matches = std::visit([&step](const auto& value) { return value.id == step; },
                                        scene.program.instructions[index]);
        if (!matches)
            continue;
        if (index + 1 == scene.program.instructions.size())
            return std::nullopt;
        return std::visit([](const auto& value) { return value.id; },
                          scene.program.instructions[index + 1]);
    }
    return std::nullopt;
}

const core::compiled::SceneChoiceOption*
find_choice_option(const core::compiled::ChoiceSceneInstruction& choice,
                   const core::SceneChoiceOptionId& option)
{
    const auto found = std::find_if(choice.options.begin(), choice.options.end(),
                                    [&option](const auto& value) { return value.id == option; });
    return found == choice.options.end() ? nullptr : &*found;
}

core::Result<core::PresentationOwner, core::Diagnostics>
resolve_invocation_presentation_owner(const core::SessionState& state,
                                      const core::PresentationOwner& invocation,
                                      core::compiled::ScenePresentationOwner requested)
{
    switch (requested) {
    case core::compiled::ScenePresentationOwner::Invocation:
        return core::Result<core::PresentationOwner, core::Diagnostics>::success(invocation);
    case core::compiled::ScenePresentationOwner::ActiveRoom: {
        const auto owner = state.current_room_presentation_owner();
        if (!owner)
            return core::Result<core::PresentationOwner, core::Diagnostics>::failure(
                execution_error("execution.scene_active_room_owner_unavailable",
                                "Scene operation requested Active Room ownership without an "
                                "active Room Context"));
        return core::Result<core::PresentationOwner, core::Diagnostics>::success(*owner);
    }
    case core::compiled::ScenePresentationOwner::RuntimeSession:
        return core::Result<core::PresentationOwner, core::Diagnostics>::success(
            state.session_presentation_owner());
    }
    return core::Result<core::PresentationOwner, core::Diagnostics>::failure(
        execution_error("execution.invalid_scene_presentation_owner",
                        "Scene operation has an invalid presentation owner"));
}

core::Result<core::PresentationOwner, core::Diagnostics>
resolve_scene_presentation_owner(const core::SessionState& state, const core::SceneFrame& frame,
                                 core::compiled::ScenePresentationOwner requested)
{
    return resolve_invocation_presentation_owner(
        state, core::ScenePresentationOwner{frame.frame_id, frame.scene}, requested);
}

core::Result<core::ActorPresentationKey, core::Diagnostics>
scene_actor_key(const core::SceneFrame& frame, core::compiled::ScenePresentationOwner requested,
                const core::PresentationOwner& owner, const core::ActorSlotId& slot)
{
    if (requested == core::compiled::ScenePresentationOwner::Invocation)
        return core::Result<core::ActorPresentationKey, core::Diagnostics>::success(
            core::SceneActorKey{std::get<core::ScenePresentationOwner>(owner), slot});

    auto instance = core::StrongId<core::ScopedActorInstanceTag>::create(
        "scene-" + frame.scene.text() + "-actor-" + slot.text());
    return instance
               ? core::Result<core::ActorPresentationKey, core::Diagnostics>::success(
                     core::ScopedActorKey{std::move(*instance.value_if())})
               : core::Result<core::ActorPresentationKey, core::Diagnostics>::failure(
                     execution_error("execution.invalid_scene_actor_identity",
                                     "Scene actor slot could not form a stable scoped identity"));
}

core::GameplayInstanceRef
runtime_instance_ref(const core::compiled::SceneGameplayInstanceRef& instance)
{
    return std::visit([](const auto& value) -> core::GameplayInstanceRef { return value; },
                      instance);
}

RuntimeInstanceConfigurationRequest
runtime_configuration_request(const core::compiled::SceneInstanceConfigurationSource& source)
{
    return std::visit(
        [](const auto& value) -> RuntimeInstanceConfigurationRequest {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::compiled::SceneArchetypeConfigurationSource>)
                return ArchetypeInstanceConfiguration{value.archetype};
            else if constexpr (std::is_same_v<
                                   T, core::compiled::SceneCompiledInstanceConfigurationSource>)
                return CompiledInstanceConfiguration{runtime_instance_ref(value.instance)};
            else
                return EffectiveInstanceConfiguration{runtime_instance_ref(value.instance)};
        },
        source);
}

RuntimeCapabilityGroup
scene_world_operation_capability(const core::compiled::SceneRuntimeWorldOperation& operation)
{
    return std::visit(
        [](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::compiled::CreateRoomSceneWorldOperation> ||
                          std::is_same_v<T, core::compiled::RetargetRoomExitSceneWorldOperation>)
                return RuntimeCapabilityGroup::Room;
            else if constexpr (std::is_same_v<T,
                                              core::compiled::CreateCharacterSceneWorldOperation>)
                return RuntimeCapabilityGroup::Character;
            else if constexpr (std::is_same_v<
                                   T, core::compiled::CreateInteractableSceneWorldOperation>)
                return RuntimeCapabilityGroup::Interactable;
            else
                return RuntimeCapabilityGroup::Game;
        },
        operation);
}

core::Result<void, core::Diagnostics>
apply_scene_world_operation(const core::compiled::SceneRuntimeWorldOperation& operation,
                            RuntimeCommandGateway& gateway)
{
    return std::visit(
        [&](const auto& value) -> core::Result<void, core::Diagnostics> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::compiled::CreateRoomSceneWorldOperation>) {
                auto created = gateway.create_room(runtime_configuration_request(value.source));
                return created ? core::Result<void, core::Diagnostics>::success()
                               : core::Result<void, core::Diagnostics>::failure(created.error());
            } else if constexpr (std::is_same_v<
                                     T, core::compiled::CreateCharacterSceneWorldOperation>) {
                auto created =
                    gateway.create_character(runtime_configuration_request(value.source),
                                             value.location, value.enabled, value.visible);
                return created ? core::Result<void, core::Diagnostics>::success()
                               : core::Result<void, core::Diagnostics>::failure(created.error());
            } else if constexpr (std::is_same_v<
                                     T, core::compiled::CreateInteractableSceneWorldOperation>) {
                auto created = gateway.create_interactable_quantity(
                    value.definition, value.quantity, value.location, value.enabled, value.visible,
                    value.room_presentation == core::RoomPresentationPolicy::None
                        ? InteractableRoomPresentationPolicy::None
                        : InteractableRoomPresentationPolicy::Resolve);
                return created ? core::Result<void, core::Diagnostics>::success()
                               : core::Result<void, core::Diagnostics>::failure(created.error());
            } else if constexpr (std::is_same_v<
                                     T, core::compiled::ReplaceConfigurationSceneWorldOperation>) {
                return gateway.replace_instance_configuration(
                    runtime_instance_ref(value.instance),
                    runtime_configuration_request(value.source));
            } else if constexpr (std::is_same_v<
                                     T, core::compiled::ClearConfigurationSceneWorldOperation>) {
                return gateway.clear_instance_configuration(runtime_instance_ref(value.instance));
            } else if constexpr (std::is_same_v<
                                     T, core::compiled::RetargetRoomExitSceneWorldOperation>) {
                return gateway.retarget_room_exit(value.room, value.exit, value.target);
            } else {
                return gateway.destroy_instance(runtime_instance_ref(value.instance));
            }
        },
        operation);
}

core::Result<RuntimeInstanceConfigurationRequest, core::Diagnostics>
runtime_configuration_request(const core::GameplayConfigurationSource& source,
                              core::SharedPrimitiveEvaluator& primitives,
                              core::ConditionEvaluationContext context)
{
    if (source.kind == core::GameplayConfigurationSourceKind::Archetype) {
        const auto* archetype = std::get_if<core::ArchetypeId>(&source.source);
        return archetype
                   ? core::Result<RuntimeInstanceConfigurationRequest, core::Diagnostics>::success(
                         ArchetypeInstanceConfiguration{*archetype})
                   : core::Result<RuntimeInstanceConfigurationRequest, core::Diagnostics>::failure(
                         execution_error("execution.invalid_gameplay_command_source",
                                         "Archetype Gameplay Command source is malformed"));
    }
    const auto* operand = std::get_if<core::GameplayIdentityOperand>(&source.source);
    if (operand == nullptr)
        return core::Result<RuntimeInstanceConfigurationRequest, core::Diagnostics>::failure(
            execution_error("execution.invalid_gameplay_command_source",
                            "Instance Gameplay Command source is malformed"));
    auto resolved = primitives.resolve_identity(*operand, context);
    const auto* value = resolved.value_if();
    if (value == nullptr)
        return core::Result<RuntimeInstanceConfigurationRequest, core::Diagnostics>::failure(
            resolved.error());
    const auto instance = std::visit(
        [](const auto& typed) -> std::optional<core::GameplayInstanceRef> {
            using T = std::decay_t<decltype(typed)>;
            if constexpr (std::is_same_v<T, core::RoomId> || std::is_same_v<T, core::CharacterId> ||
                          std::is_same_v<T, core::InteractableInstanceId>)
                return core::GameplayInstanceRef{typed};
            else
                return std::nullopt;
        },
        *value);
    if (!instance)
        return core::Result<RuntimeInstanceConfigurationRequest, core::Diagnostics>::failure(
            execution_error("execution.invalid_gameplay_command_source",
                            "Gameplay Command configuration source must resolve to a top-level "
                            "Gameplay Instance"));
    return core::Result<RuntimeInstanceConfigurationRequest, core::Diagnostics>::success(
        source.kind == core::GameplayConfigurationSourceKind::CompiledInstance
            ? RuntimeInstanceConfigurationRequest{CompiledInstanceConfiguration{*instance}}
            : RuntimeInstanceConfigurationRequest{EffectiveInstanceConfiguration{*instance}});
}

core::Result<InteractableMatcher, core::Diagnostics>
runtime_matcher(const core::ConditionInteractableMatcher& matcher,
                core::SharedPrimitiveEvaluator& primitives,
                core::ConditionEvaluationContext context)
{
    InteractableMatcher result;
    result.definition = matcher.definition;
    result.traits = matcher.traits;
    result.properties.reserve(matcher.properties.size());
    for (const auto& property : matcher.properties)
        result.properties.push_back({property.property_id, property.value});
    if (matcher.exact) {
        auto exact = primitives.resolve_interactable(*matcher.exact, context);
        if (!exact)
            return core::Result<InteractableMatcher, core::Diagnostics>::failure(exact.error());
        result.instance = *exact.value_if();
    }
    return core::Result<InteractableMatcher, core::Diagnostics>::success(std::move(result));
}

core::Result<void, core::Diagnostics>
bind_command_result(std::vector<core::CommandResultBinding>& bindings,
                    const std::optional<core::CommandResultBindingId>& binding_id,
                    core::GameplayOperandValue value)
{
    if (!binding_id)
        return core::Result<void, core::Diagnostics>::success();
    if (std::any_of(bindings.begin(), bindings.end(),
                    [&](const auto& binding) { return binding.binding_id == *binding_id; }))
        return core::Result<void, core::Diagnostics>::failure(execution_error(
            "execution.duplicate_command_result",
            "Gameplay Command result binding '" + binding_id->text() + "' is already bound"));
    bindings.push_back(core::CommandResultBinding{*binding_id, std::move(value)});
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
mount_inventory_presentation(const core::CompiledProject& project, core::SessionState& state,
                             RuntimeWorld& world, const core::compiled::InventoryRef& inventory,
                             std::optional<core::LayoutId> layout,
                             const core::ScopedLayoutInstanceId& instance,
                             std::optional<core::TriggerContext> trigger_context,
                             std::optional<core::LayoutPresentationParent> presentation_parent,
                             std::optional<core::LayoutReplacementGroupId> replacement_group)
{
    if (!world.has_inventory(inventory))
        return core::Result<void, core::Diagnostics>::failure(
            execution_error("execution.inventory_missing",
                            "Present Inventory resolved an Inventory that does not exist"));
    if (!layout)
        layout = project.settings().inventory.default_layout;
    if (!layout) {
        auto builtin =
            core::LayoutId::create(std::string(core::compiled::builtin_inventory_layout_id));
        if (!builtin)
            return core::Result<void, core::Diagnostics>::failure(builtin.error());
        layout = *builtin.value_if();
    }
    if (project.find_layout(*layout) == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            execution_error("execution.inventory_layout_missing",
                            "Present Inventory resolved a Layout that does not exist"));
    auto input = core::LayoutInputId::create(std::string(core::inventory_layout_context_input));
    if (!input)
        return core::Result<void, core::Diagnostics>::failure(input.error());
    return state.upsert_mounted_layout(
        project, core::DesiredMountedLayout{
                     core::ScopedLayoutMountKey{instance},
                     state.session_presentation_owner(),
                     *layout,
                     core::MountedLayoutPolicy{
                         .plane = core::PresentationPlane::GameUi,
                         .clock = core::LayoutClockDomain::Gameplay,
                         .input = core::LayoutInputMode::Normal,
                         .gameplay_pause = core::GameplayPausePolicy::Continue,
                         .visibility = core::LayoutVisibility::Visible,
                         .escape_dismissal = core::EscapeDismissalPolicy::Ignore,
                         .entrance_operation = std::nullopt,
                         .exit_operation = std::nullopt,
                     },
                     {},
                     core::PresentationCompositionGroup::Interface,
                     std::nullopt,
                     {core::LayoutInputAssignment{
                         *input.value_if(), core::LayoutLiteralInput{core::RuntimeValue{
                                                core::compiled::inventory_ref_key(inventory)}}}},
                     {},
                     std::move(trigger_context),
                     std::move(presentation_parent),
                     std::move(replacement_group),
                 });
}

std::string interaction_subject_key(const core::compiled::InteractionSubject& subject)
{
    return std::visit(
        [](const auto& value) -> std::string {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::compiled::CharacterInteractionSubject>)
                return "character:" + value.character.text();
            else if constexpr (std::is_same_v<T, core::compiled::InteractableInteractionSubject>)
                return "interactable:" + value.interactable.text();
            else
                return std::visit(
                    [](const auto& feature) -> std::string {
                        using F = std::decay_t<decltype(feature)>;
                        if constexpr (std::is_same_v<F, core::RoomFeatureRef>)
                            return "room-feature:" + feature.room.text() + ":" +
                                   feature.feature_id.text();
                        else
                            return "interactable-feature:" + feature.interactable.text() + ":" +
                                   feature.feature_id.text();
                    },
                    value.feature);
        },
        subject);
}

std::optional<core::ScopedLayoutInstanceId>
unique_contextual_layout_instance(const core::SessionState& state, std::string_view prefix)
{
    for (std::uint64_t number = 1; number != 0; ++number) {
        auto candidate = core::ScopedLayoutInstanceId::create(std::string(prefix) + "-" +
                                                              std::to_string(number));
        if (!candidate)
            return std::nullopt;
        const bool used = std::ranges::any_of(state.mounted_layouts(), [&](const auto& mounted) {
            const auto* scoped = std::get_if<core::ScopedLayoutMountKey>(&mounted.key);
            return scoped && scoped->instance == *candidate.value_if();
        });
        if (!used)
            return *candidate.value_if();
    }
    return std::nullopt;
}

} // namespace

bool RuntimeExecutor::gameplay_command_is_immediate(const core::GameplayCommand& command) const
{
    return std::visit(
        [this](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::CallSceneCommand> ||
                          std::is_same_v<T, core::CallDialogueCommand> ||
                          std::is_same_v<T, core::PresentInventoryCommand> ||
                          std::is_same_v<T, core::NavigateExitCommand> ||
                          std::is_same_v<T, core::ChangeRoomCommand> ||
                          std::is_same_v<T, core::NotifyCommand> ||
                          std::is_same_v<T, core::RunLuaCommand>)
                return false;
            else if constexpr (std::is_same_v<T, core::IfGameplayCommand>)
                return std::ranges::all_of(value.then_commands,
                                           [this](const auto& child) {
                                               return gameplay_command_is_immediate(child);
                                           }) &&
                       std::ranges::all_of(value.else_commands, [this](const auto& child) {
                           return gameplay_command_is_immediate(child);
                       });
            else
                return true;
        },
        command.value);
}

core::Result<void, core::Diagnostics> RuntimeExecutor::present_inventory(
    const core::compiled::InventoryRef& inventory, std::optional<core::LayoutId> layout,
    std::optional<core::TriggerContext> trigger_context,
    std::optional<core::LayoutPresentationParent> presentation_parent, bool coexist,
    bool inherit_trigger_context)
{
    std::optional<core::ScopedLayoutInstanceId> instance;
    if (coexist || presentation_parent) {
        instance = unique_contextual_layout_instance(m_state, "inventory-ui");
    } else {
        auto created = core::ScopedLayoutInstanceId::create("inventory-ui");
        if (created)
            instance = *created.value_if();
    }
    if (!instance)
        return core::Result<void, core::Diagnostics>::failure(
            execution_error("execution.inventory_mount_identity_invalid",
                            "Inventory presentation identity could not be created"));

    std::optional<core::LayoutReplacementGroupId> replacement;
    if (!coexist && !presentation_parent) {
        auto created = core::LayoutReplacementGroupId::create("inventory-default");
        if (!created)
            return core::Result<void, core::Diagnostics>::failure(created.error());
        replacement = *created.value_if();
    }
    return mount_inventory_presentation(
        m_project, m_state, m_world, inventory, std::move(layout), *instance,
        trigger_context ? std::move(trigger_context)
                        : (inherit_trigger_context ? m_trigger_context : std::nullopt),
        std::move(presentation_parent), std::move(replacement));
}

core::Result<void, core::Diagnostics>
RuntimeExecutor::present_contextual_layout(core::LayoutId layout,
                                           std::optional<core::ScopedLayoutInstanceId> instance,
                                           std::optional<core::TriggerContext> trigger_context,
                                           core::LayoutPresentationParent presentation_parent)
{
    if (m_project.find_layout(layout) == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            execution_error("execution.contextual_layout_missing",
                            "Contextual presentation resolved a Layout that does not exist"));
    if (!instance)
        instance = unique_contextual_layout_instance(m_state, "contextual-ui");
    if (!instance)
        return core::Result<void, core::Diagnostics>::failure(
            execution_error("execution.contextual_layout_mount_identity_invalid",
                            "Contextual Layout presentation identity could not be created"));

    return m_state.upsert_mounted_layout(
        m_project,
        core::DesiredMountedLayout{
            core::ScopedLayoutMountKey{*instance},
            presentation_parent.owner,
            std::move(layout),
            core::MountedLayoutPolicy{.plane = core::PresentationPlane::GameUi,
                                      .clock = core::LayoutClockDomain::Gameplay,
                                      .input = core::LayoutInputMode::Normal,
                                      .gameplay_pause = core::GameplayPausePolicy::Continue,
                                      .visibility = core::LayoutVisibility::Visible,
                                      .escape_dismissal = core::EscapeDismissalPolicy::Dismiss,
                                      .entrance_operation = std::nullopt,
                                      .exit_operation = std::nullopt},
            {},
            core::PresentationCompositionGroup::Interface,
            std::nullopt,
            {},
            {},
            trigger_context ? std::move(trigger_context) : m_trigger_context,
            std::move(presentation_parent),
            std::nullopt});
}

core::Result<void, core::Diagnostics>
RuntimeExecutor::present_verb_menu(const core::compiled::InteractionSubject& subject,
                                   std::optional<core::TriggerContext> trigger_context)
{
    auto instance = core::ScopedLayoutInstanceId::create("verb-menu-ui");
    auto group = core::LayoutReplacementGroupId::create("verb-menu-default");
    auto input = core::LayoutInputId::create(std::string(core::verb_menu_layout_subject_input));
    auto layout = m_project.settings().interaction.default_verb_menu_layout;
    if (!layout) {
        auto builtin =
            core::LayoutId::create(std::string(core::compiled::builtin_verb_menu_layout_id));
        if (builtin)
            layout = *builtin.value_if();
    }
    if (!instance || !group || !input || !layout)
        return core::Result<void, core::Diagnostics>::failure(
            execution_error("execution.verb_menu_mount_invalid",
                            "Verb Menu presentation identity could not be created"));
    if (m_project.find_layout(*layout) == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            execution_error("execution.verb_menu_layout_missing",
                            "Verb Menu resolved a Layout that does not exist"));
    return m_state.upsert_mounted_layout(
        m_project,
        core::DesiredMountedLayout{
            core::ScopedLayoutMountKey{*instance.value_if()},
            m_state.session_presentation_owner(),
            *layout,
            core::MountedLayoutPolicy{.plane = core::PresentationPlane::GameUi,
                                      .clock = core::LayoutClockDomain::Gameplay,
                                      .input = core::LayoutInputMode::Normal,
                                      .gameplay_pause = core::GameplayPausePolicy::Continue,
                                      .visibility = core::LayoutVisibility::Visible,
                                      .escape_dismissal = core::EscapeDismissalPolicy::Dismiss,
                                      .entrance_operation = std::nullopt,
                                      .exit_operation = std::nullopt},
            {},
            core::PresentationCompositionGroup::Interface,
            std::nullopt,
            {core::LayoutInputAssignment{
                *input.value_if(),
                core::LayoutLiteralInput{core::RuntimeValue{interaction_subject_key(subject)}}}},
            {},
            trigger_context ? std::move(trigger_context) : m_trigger_context,
            std::nullopt,
            *group.value_if()});
}

core::Result<void, core::Diagnostics> RuntimeExecutor::dismiss_verb_menu()
{
    auto instance = core::ScopedLayoutInstanceId::create("verb-menu-ui");
    return instance
               ? m_state.remove_mounted_layout(core::ScopedLayoutMountKey{*instance.value_if()},
                                               m_state.session_presentation_owner())
               : core::Result<void, core::Diagnostics>::failure(instance.error());
}

core::Result<void, core::Diagnostics> RuntimeExecutor::apply_immediate_gameplay_command(
    const core::GameplayCommand& command, core::SessionState& state, RuntimeWorld& world,
    core::FlowExecutor& flow, core::SharedPrimitiveEvaluator& primitives,
    std::span<const core::InteractionSubjectBinding> interaction_bindings,
    std::vector<core::CommandResultBinding>& command_results,
    std::span<const core::InterruptPayloadBinding> interrupt_payload) const
{
    const core::ConditionEvaluationContext context{.interaction_bindings = interaction_bindings,
                                                   .command_results = command_results,
                                                   .interrupt_payload = interrupt_payload};
    core::PropertyResolver properties(m_project, state);
    return std::visit(
        [&](const auto& value) -> core::Result<void, core::Diagnostics> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::SetGlobalPropertyCommand>) {
                auto resolved = primitives.resolve_value(value.value, context);
                return resolved ? properties.set_global(value.property, *resolved.value_if())
                                : core::Result<void, core::Diagnostics>::failure(resolved.error());
            } else if constexpr (std::is_same_v<T, core::UnsetGlobalPropertyCommand>)
                return properties.unset_global(value.property);
            else if constexpr (std::is_same_v<T, core::UnlockProfileEntryCommand> ||
                               std::is_same_v<T, core::SetProfilePropertyCommand> ||
                               std::is_same_v<T, core::ClearProfilePropertyCommand>)
                return primitives.apply_profile(value);
            else if constexpr (std::is_same_v<T, core::SetPropertyCommand> ||
                               std::is_same_v<T, core::UnsetPropertyCommand>) {
                auto owner = primitives.resolve_property_owner_operand(value.owner, context);
                if (!owner)
                    return core::Result<void, core::Diagnostics>::failure(owner.error());
                if constexpr (std::is_same_v<T, core::SetPropertyCommand>) {
                    auto resolved = primitives.resolve_value(value.value, context);
                    return resolved
                               ? properties.set(*owner.value_if(), value.property,
                                                *resolved.value_if())
                               : core::Result<void, core::Diagnostics>::failure(resolved.error());
                } else
                    return properties.unset(*owner.value_if(), value.property);
            } else if constexpr (std::is_same_v<T, core::AddTraitCommand> ||
                                 std::is_same_v<T, core::RemoveTraitCommand>) {
                auto owner = primitives.resolve_property_owner_operand(value.owner, context);
                return owner ? world.set_trait(*owner.value_if(), value.trait,
                                               std::is_same_v<T, core::AddTraitCommand>)
                             : core::Result<void, core::Diagnostics>::failure(owner.error());
            } else if constexpr (std::is_same_v<T, core::SetEnabledCommand> ||
                                 std::is_same_v<T, core::SetVisibleCommand> ||
                                 std::is_same_v<T, core::MoveInstanceCommand>) {
                auto subject = primitives.resolve_location_subject_value(value.subject, context);
                if (!subject)
                    return core::Result<void, core::Diagnostics>::failure(subject.error());
                if constexpr (std::is_same_v<T, core::MoveInstanceCommand>) {
                    auto location = primitives.resolve_location(value.location, context);
                    if (!location)
                        return core::Result<void, core::Diagnostics>::failure(location.error());
                    if (const auto* character =
                            std::get_if<core::CharacterId>(subject.value_if())) {
                        if (value.room_presentation == core::RoomPresentationPolicy::Drop)
                            return core::Result<void, core::Diagnostics>::failure(execution_error(
                                "execution.invalid_drop_subject", "Drop requires an Interactable"));
                        if (std::holds_alternative<core::compiled::InventoryLocation>(
                                *location.value_if()))
                            return core::Result<void, core::Diagnostics>::failure(execution_error(
                                "execution.invalid_character_location",
                                "Character Gameplay Commands cannot move a Character into an "
                                "Inventory"));
                        const core::CharacterWorldLocation character_location =
                            std::holds_alternative<core::compiled::UnplacedLocation>(
                                *location.value_if())
                                ? core::CharacterWorldLocation{core::compiled::UnplacedLocation{}}
                                : core::CharacterWorldLocation{
                                      std::get<core::compiled::RoomLocation>(*location.value_if())};
                        return world.move_character(*character, character_location);
                    }
                    if (const auto* interactable =
                            std::get_if<core::InteractableInstanceId>(subject.value_if()))
                        return world.move_interactable(
                            *interactable, *location.value_if(),
                            value.room_presentation == core::RoomPresentationPolicy::None
                                ? InteractableRoomPresentationPolicy::None
                            : value.room_presentation == core::RoomPresentationPolicy::Drop
                                ? InteractableRoomPresentationPolicy::Drop
                                : InteractableRoomPresentationPolicy::Resolve,
                            value.drop);
                } else if constexpr (std::is_same_v<T, core::SetEnabledCommand>) {
                    if (const auto* character = std::get_if<core::CharacterId>(subject.value_if()))
                        return world.set_character_enabled(*character, value.enabled);
                    if (const auto* interactable =
                            std::get_if<core::InteractableInstanceId>(subject.value_if()))
                        return world.set_interactable_enabled(*interactable, value.enabled);
                } else {
                    if (const auto* character = std::get_if<core::CharacterId>(subject.value_if()))
                        return world.set_character_visible(*character, value.visible);
                    if (const auto* interactable =
                            std::get_if<core::InteractableInstanceId>(subject.value_if()))
                        return world.set_interactable_visible(*interactable, value.visible);
                }
                return core::Result<void, core::Diagnostics>::failure(execution_error(
                    "execution.invalid_gameplay_command_subject",
                    "Gameplay Command subject does not resolve to a movable Gameplay Instance"));
            } else if constexpr (std::is_same_v<T, core::CreateRoomCommand> ||
                                 std::is_same_v<T, core::CreateCharacterCommand>) {
                auto source = runtime_configuration_request(value.source, primitives, context);
                if (!source)
                    return core::Result<void, core::Diagnostics>::failure(source.error());
                if constexpr (std::is_same_v<T, core::CreateRoomCommand>) {
                    auto created = world.create_room(*source.value_if());
                    return created
                               ? bind_command_result(command_results, value.result,
                                                     *created.value_if())
                               : core::Result<void, core::Diagnostics>::failure(created.error());
                } else {
                    auto location = primitives.resolve_location(value.location, context);
                    if (!location)
                        return core::Result<void, core::Diagnostics>::failure(location.error());
                    if constexpr (std::is_same_v<T, core::CreateCharacterCommand>) {
                        if (std::holds_alternative<core::compiled::InventoryLocation>(
                                *location.value_if()))
                            return core::Result<void, core::Diagnostics>::failure(execution_error(
                                "execution.invalid_character_location",
                                "Character Gameplay Commands cannot create a Character in an "
                                "Inventory"));
                        const core::CharacterWorldLocation character_location =
                            std::holds_alternative<core::compiled::UnplacedLocation>(
                                *location.value_if())
                                ? core::CharacterWorldLocation{core::compiled::UnplacedLocation{}}
                                : core::CharacterWorldLocation{
                                      std::get<core::compiled::RoomLocation>(*location.value_if())};
                        auto created = world.create_character(
                            *source.value_if(), character_location, value.enabled, value.visible);
                        return created ? bind_command_result(command_results, value.result,
                                                             *created.value_if())
                                       : core::Result<void, core::Diagnostics>::failure(
                                             created.error());
                    }
                }
            } else if constexpr (std::is_same_v<T, core::CreateInteractableCommand>) {
                auto location = primitives.resolve_location(value.location, context);
                if (!location)
                    return core::Result<void, core::Diagnostics>::failure(location.error());
                auto created = world.create_interactable_quantity(
                    value.definition, value.quantity, *location.value_if(), value.enabled,
                    value.visible,
                    value.room_presentation == core::RoomPresentationPolicy::None
                        ? InteractableRoomPresentationPolicy::None
                        : InteractableRoomPresentationPolicy::Resolve);
                if (!created)
                    return core::Result<void, core::Diagnostics>::failure(created.error());
                if (!value.result)
                    return core::Result<void, core::Diagnostics>::success();
                if (created.value_if()->created.size() != 1)
                    return core::Result<void, core::Diagnostics>::failure(execution_error(
                        "execution.multi_create_result_binding",
                        "Create Interactable produced multiple exact Instances and cannot bind "
                        "one singular result"));
                return bind_command_result(command_results, value.result,
                                           created.value_if()->created.front());
            } else if constexpr (std::is_same_v<T, core::DestroyInstanceCommand>) {
                auto instance = primitives.resolve_identity(value.instance, context);
                if (!instance)
                    return core::Result<void, core::Diagnostics>::failure(instance.error());
                return std::visit(
                    [&](const auto& typed) -> core::Result<void, core::Diagnostics> {
                        using I = std::decay_t<decltype(typed)>;
                        if constexpr (std::is_same_v<I, core::RoomId> ||
                                      std::is_same_v<I, core::CharacterId> ||
                                      std::is_same_v<I, core::InteractableInstanceId>)
                            return world.destroy(core::GameplayInstanceRef{typed});
                        else
                            return core::Result<void, core::Diagnostics>::failure(execution_error(
                                "execution.invalid_destroy_subject",
                                "Destroy Instance requires a top-level Gameplay Instance"));
                    },
                    *instance.value_if());
            } else if constexpr (std::is_same_v<T, core::SplitQuantityCommand>) {
                auto source = primitives.resolve_interactable(value.source, context);
                if (!source)
                    return core::Result<void, core::Diagnostics>::failure(source.error());
                auto mutation =
                    world.split_interactable_quantity(*source.value_if(), value.quantity);
                if (!mutation)
                    return core::Result<void, core::Diagnostics>::failure(mutation.error());
                if (!value.result)
                    return core::Result<void, core::Diagnostics>::success();
                if (mutation.value_if()->created.size() != 1)
                    return core::Result<void, core::Diagnostics>::failure(execution_error(
                        "execution.invalid_quantity_result",
                        "Split Quantity did not produce exactly one boundary Instance"));
                return bind_command_result(command_results, value.result,
                                           mutation.value_if()->created.front());
            } else if constexpr (std::is_same_v<T, core::MergeQuantityCommand>) {
                auto receiver = primitives.resolve_interactable(value.receiver, context);
                auto donor = primitives.resolve_interactable(value.donor, context);
                if (!receiver)
                    return core::Result<void, core::Diagnostics>::failure(receiver.error());
                if (!donor)
                    return core::Result<void, core::Diagnostics>::failure(donor.error());
                auto mutation =
                    world.merge_interactable_quantities(*receiver.value_if(), *donor.value_if());
                return mutation ? core::Result<void, core::Diagnostics>::success()
                                : core::Result<void, core::Diagnostics>::failure(mutation.error());
            } else if constexpr (std::is_same_v<T, core::TransferQuantityCommand> ||
                                 std::is_same_v<T, core::ConsumeQuantityCommand>) {
                const auto* exact = std::get_if<core::InteractableOperand>(&value.source);
                if (exact != nullptr) {
                    auto source = primitives.resolve_interactable(*exact, context);
                    if (!source)
                        return core::Result<void, core::Diagnostics>::failure(source.error());
                    if constexpr (std::is_same_v<T, core::ConsumeQuantityCommand>) {
                        auto mutation =
                            world.consume_interactable_quantity(*source.value_if(), value.quantity);
                        return mutation ? core::Result<void, core::Diagnostics>::success()
                                        : core::Result<void, core::Diagnostics>::failure(
                                              mutation.error());
                    } else {
                        auto location = primitives.resolve_location(value.location, context);
                        if (!location)
                            return core::Result<void, core::Diagnostics>::failure(location.error());
                        auto mutation = world.transfer_interactable_quantity(
                            *source.value_if(), value.quantity, *location.value_if());
                        if (!mutation)
                            return core::Result<void, core::Diagnostics>::failure(mutation.error());
                        if (!value.result)
                            return core::Result<void, core::Diagnostics>::success();
                        const auto& changed = *mutation.value_if();
                        const core::InteractableInstanceId result =
                            changed.created.empty() ? *source.value_if() : changed.created.front();
                        return bind_command_result(command_results, value.result, result);
                    }
                }
                const auto* matcher =
                    std::get_if<core::ConditionInteractableMatcher>(&value.source);
                if (matcher == nullptr)
                    return core::Result<void, core::Diagnostics>::failure(
                        execution_error("execution.invalid_quantity_source",
                                        "Quantity matcher source is malformed"));
                auto compiled_matcher = runtime_matcher(*matcher, primitives, context);
                if (!compiled_matcher)
                    return core::Result<void, core::Diagnostics>::failure(compiled_matcher.error());
                InteractableQuantityFilter filter;
                filter.matcher = std::move(*compiled_matcher.value_if());
                if (value.source_inventory) {
                    auto inventory = primitives.resolve_inventory(*value.source_inventory, context);
                    if (!inventory)
                        return core::Result<void, core::Diagnostics>::failure(inventory.error());
                    filter.location = core::compiled::InventoryLocation{*inventory.value_if()};
                }
                if constexpr (std::is_same_v<T, core::ConsumeQuantityCommand>) {
                    auto mutation = world.consume_interactable_quantity(filter, value.quantity);
                    return mutation
                               ? core::Result<void, core::Diagnostics>::success()
                               : core::Result<void, core::Diagnostics>::failure(mutation.error());
                } else {
                    if (value.result)
                        return core::Result<void, core::Diagnostics>::failure(execution_error(
                            "execution.aggregate_result_binding",
                            "Aggregate Transfer cannot bind a singular Gameplay Command result"));
                    auto location = primitives.resolve_location(value.location, context);
                    if (!location)
                        return core::Result<void, core::Diagnostics>::failure(location.error());
                    auto mutation = world.transfer_interactable_quantity(filter, value.quantity,
                                                                         *location.value_if());
                    return mutation
                               ? core::Result<void, core::Diagnostics>::success()
                               : core::Result<void, core::Diagnostics>::failure(mutation.error());
                }
            } else if constexpr (std::is_same_v<T, core::AddQuantityCommand>) {
                auto location = primitives.resolve_location(value.location, context);
                if (!location)
                    return core::Result<void, core::Diagnostics>::failure(location.error());
                auto mutation = world.add_interactable_quantity(value.definition, value.quantity,
                                                                *location.value_if());
                return mutation ? core::Result<void, core::Diagnostics>::success()
                                : core::Result<void, core::Diagnostics>::failure(mutation.error());
            } else if constexpr (std::is_same_v<T, core::IfGameplayCommand>) {
                auto condition = primitives.evaluate(value.condition, context);
                if (!condition)
                    return core::Result<void, core::Diagnostics>::failure(condition.error());
                const auto& branch =
                    *condition.value_if() ? value.then_commands : value.else_commands;
                for (const auto& child : branch) {
                    if (!gameplay_command_is_immediate(child))
                        return core::Result<void, core::Diagnostics>::failure(
                            execution_error("execution.yielding_nested_gameplay_command",
                                            "Yielding Gameplay Commands are not admissible inside "
                                            "If/Else branches"));
                    auto applied = apply_immediate_gameplay_command(
                        child, state, world, flow, primitives, interaction_bindings,
                        command_results, interrupt_payload);
                    if (!applied)
                        return applied;
                }
                return core::Result<void, core::Diagnostics>::success();
            } else
                return core::Result<void, core::Diagnostics>::failure(execution_error(
                    "execution.non_immediate_gameplay_command",
                    "Observable Gameplay Command entered an immediate mutation batch"));
        },
        command.value);
}

const core::StageNode* find_stage_node_in_list(const std::vector<core::StageNode>& roots,
                                               const core::StageNodePath& path)
{
    const auto* list = &roots;
    const core::StageNode* current_node = nullptr;
    for (const auto& segment : path) {
        const auto found = std::ranges::find(*list, segment, &core::StageNode::id);
        if (found == list->end())
            return nullptr;
        current_node = &*found;
        list = &found->children;
    }
    return current_node;
}

struct ResolvedStageNodeWalk {
    const core::StageNode* leaf = nullptr;
    const core::Composition* owner_composition = nullptr;
};

ResolvedStageNodeWalk walk_stage_node_address(const core::SpatialDefinitions* spatial,
                                              const core::Stage* stage,
                                              const core::StageNodeAddress& address)
{
    if (!spatial || !stage)
        return {};
    const std::vector<core::StageNode>* scope = &stage->nodes;
    const core::Composition* owner_comp = nullptr;
    for (const auto& instance : address.composition_instances) {
        const auto* host = find_stage_node_in_list(*scope, instance);
        if (!host || !host->composition)
            return {};
        const auto comp = spatial->compositions.find(*host->composition);
        if (comp == spatial->compositions.end())
            return {};
        owner_comp = &comp->second;
        scope = &owner_comp->nodes;
    }
    return {find_stage_node_in_list(*scope, address.terminal), owner_comp};
}

// An inherited child inherits the nearest enclosing Scene's foreground stage,
// not necessarily the active gameplay Room. In particular a nested inherited
// Scene must never escape a staged-room or blank isolation boundary.
const core::compiled::SceneDefinition*
enclosing_isolated_scene(const core::CompiledProject& project, const core::SessionState& state)
{
    for (auto it = state.flow_stack().rbegin(); it != state.flow_stack().rend(); ++it) {
        const auto* frame = std::get_if<core::SceneFrame>(&*it);
        const auto* scene = frame ? project.find_scene(frame->scene) : nullptr;
        if (scene && !std::holds_alternative<core::compiled::InheritedSceneStage>(scene->stage))
            return scene;
    }
    return nullptr;
}

const core::Stage* find_mounted_stage_for_motion(const core::CompiledProject& project,
                                                 const core::SessionState& state,
                                                 const core::SceneFrame& frame,
                                                 const core::PresentationOwner& owner,
                                                 const core::StageMountSlotId& slot)
{
    const auto* spatial = project.spatial();
    if (!spatial)
        return nullptr;
    if (const auto* desired = state.mounted_stage({owner, slot})) {
        const auto found = spatial->stages.find(desired->stage);
        return found == spatial->stages.end() ? nullptr : &found->second;
    }
    if (std::holds_alternative<core::SessionPresentationOwner>(owner))
        return nullptr;
    std::optional<core::RoomId> room_id;
    if (const auto* current = std::get_if<core::CurrentRoomPresentationOwner>(&owner)) {
        room_id = current->room;
    } else if (const auto* room_owner = std::get_if<core::RoomPresentationOwner>(&owner)) {
        room_id = room_owner->room;
    } else {
        if (const auto* scene_def = enclosing_isolated_scene(project, state)) {
            if (const auto* staged =
                    std::get_if<core::compiled::StagedRoomSceneStage>(&scene_def->stage))
                room_id = staged->room;
            else
                return nullptr;
        } else {
            if (const auto active = state.current_room_presentation_owner())
                room_id = active->room;
        }
    }
    if (room_id) {
        const auto record =
            std::ranges::find(state.runtime_rooms(), *room_id, &core::RuntimeRoomConfiguration::id);
        const auto* configuration =
            record == state.runtime_rooms().end() ? nullptr : &record->effective_configuration();
        if (const auto* mounts =
                core::room_configuration_mounts(*spatial, *room_id, configuration)) {
            const auto slot_it = std::ranges::find(*mounts, slot, &core::RoomStageMount::slot);
            if (slot_it != mounts->end()) {
                if (const auto st = spatial->stages.find(slot_it->stage);
                    st != spatial->stages.end())
                    return &st->second;
            }
        }
    }
    return nullptr;
}

std::optional<Vec3>
resolved_node_position(const std::optional<core::RoomPresentationResolution>& room,
                       const core::StageMountSlotId& slot, const core::StageNodeAddress& address)
{
    if (!room || !address.composition_instances.empty())
        return std::nullopt;
    const auto& drafts = room->presentation.stage_drafts;
    const auto draft = std::ranges::find(drafts, slot, &core::RoomStageResolveDraft::slot);
    if (draft == drafts.end())
        return std::nullopt;
    const auto node = draft->nodes.find(address.terminal);
    return node == draft->nodes.end() ? std::nullopt : node->second.position;
}

core::Diagnostics continuous_stage_isolated_error()
{
    return execution_error("execution.scene_continuous_stage_isolated",
                           "An isolated Scene cannot mutate the Current Room's continuous Stage");
}

std::optional<core::MotionTrack> resolve_stage_motion_track(const core::SpatialDefinitions* spatial,
                                                            const core::Stage* stage,
                                                            const core::StageNodeAddress& address,
                                                            const core::MotionTrackRef& ref)
{
    if (!spatial)
        return std::nullopt;
    if (ref.kind == core::MotionTrackRefKind::Record) {
        const auto found = spatial->motion_tracks.find(ref.id);
        return found == spatial->motion_tracks.end() ? std::nullopt : std::optional{found->second};
    }
    if (!stage)
        return std::nullopt;
    const auto walked = walk_stage_node_address(spatial, stage, address);
    const std::vector<core::MotionTrack>* inline_tracks =
        address.composition_instances.empty()
            ? &stage->motion_tracks
            : (walked.owner_composition ? &walked.owner_composition->motion_tracks : nullptr);
    if (!inline_tracks)
        return std::nullopt;
    const auto found = std::ranges::find(*inline_tracks, ref.id, &core::MotionTrack::id);
    return found == inline_tracks->end() ? std::nullopt : std::optional{*found};
}

std::optional<core::compiled::MaterialParameterValue>
motion_value_to_material_parameter(const core::MotionValue& value)
{
    return std::visit(
        [](const auto& item) -> std::optional<core::compiled::MaterialParameterValue> {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, double> || std::is_same_v<T, std::array<double, 2>> ||
                          std::is_same_v<T, std::array<double, 3>> ||
                          std::is_same_v<T, std::array<double, 4>> ||
                          std::is_same_v<T, core::compiled::MaterialColorValue>)
                return core::compiled::MaterialParameterValue{item};
            else
                return std::nullopt;
        },
        value);
}

core::Result<std::size_t, core::Diagnostics> RuntimeExecutor::apply_immediate_gameplay_batch(
    std::span<const core::GameplayCommand> commands,
    std::span<const core::InteractionSubjectBinding> interaction_bindings,
    std::vector<core::CommandResultBinding>& command_results)
{
    std::size_t count = 0;
    while (count < commands.size() && gameplay_command_is_immediate(commands[count]))
        ++count;
    if (count == 0)
        return core::Result<std::size_t, core::Diagnostics>::success(0);

    auto staged_state = m_state;
    core::FlowExecutor staged_flow(m_project, staged_state);
    core::SharedPrimitiveEvaluator staged_primitives(m_project, staged_state, staged_flow);
    staged_primitives.stage_profile_from(m_primitives);
    RuntimeWorld staged_world(m_project, staged_state);
    staged_world.bind_drop_move_source(m_world.drop_move_source());
    auto staged_results = command_results;
    for (std::size_t index = 0; index < count; ++index) {
        auto applied = apply_immediate_gameplay_command(commands[index], staged_state, staged_world,
                                                        staged_flow, staged_primitives,
                                                        interaction_bindings, staged_results);
        if (!applied)
            return core::Result<std::size_t, core::Diagnostics>::failure(applied.error());
    }
    for (std::size_t index = 0; index < count; ++index) {
        auto applied =
            apply_immediate_gameplay_command(commands[index], m_state, m_world, m_flow,
                                             m_primitives, interaction_bindings, command_results);
        if (!applied)
            return core::Result<std::size_t, core::Diagnostics>::failure(applied.error());
    }
    return core::Result<std::size_t, core::Diagnostics>::success(count);
}

RuntimeExecutor::RuntimeExecutor(const core::CompiledProject& project,
                                 ScriptInvocationPort& scripts,
                                 PresentationModelPort& presentation_model,
                                 core::SessionState state, CapabilityGeneration generation) noexcept
    : m_project(project), m_state(std::move(state)), m_world(m_project, m_state),
      m_flow(m_project, m_state, m_world), m_primitives(m_project, m_state, m_flow),
      m_gateway(m_project, m_state, m_world, generation), m_scripts(scripts),
      m_presentation_model(presentation_model),
      m_gameplay_capabilities(
          issue_capabilities(m_gateway, runtime::RuntimeCapabilityProfile::GameplayScript)),
      m_expression_capabilities(
          issue_capabilities(m_gateway, runtime::RuntimeCapabilityProfile::SynchronousExpression)),
      m_room_lifecycle_capabilities(
          issue_capabilities(m_gateway, runtime::RuntimeCapabilityProfile::GameplayLayoutEvent))
{
}

void RuntimeExecutor::stage_pending_presentation(
    PendingPresentationOperation operation, core::SessionState source_state,
    std::optional<core::RoomPresentationResolution> source_room)
{
    m_pending_presentation_operation = std::move(operation);
    m_pending_presentation_source_state = std::move(source_state);
    m_pending_presentation_source_room = std::move(source_room);
    m_pending_presentation_source_locale = m_room_presentation_locale;
    m_pending_presentation_source_dirty = m_room_presentation_dirty;
}

void RuntimeExecutor::commit_pending_presentation(bool retain_source) noexcept
{
    m_pending_presentation_operation.reset();
    if (retain_source)
        return;
    m_pending_presentation_source_state.reset();
    m_pending_presentation_source_room.reset();
    m_pending_presentation_source_locale.clear();
    m_pending_presentation_source_dirty = true;
}

void RuntimeExecutor::rollback_pending_presentation(bool preserve_flow_stack) noexcept
{
    const bool room_navigation =
        m_pending_presentation_source_state &&
        ((!m_pending_presentation_source_state->flow_stack().empty() &&
          std::holds_alternative<core::RoomTransitionFrame>(
              m_pending_presentation_source_state->flow_stack().back())) ||
         (!m_state.flow_stack().empty() &&
          std::holds_alternative<core::RoomTransitionFrame>(m_state.flow_stack().back())));
    if (m_pending_presentation_source_state) {
        ++m_presentation_rollback_serial;
        auto preserved_flow =
            preserve_flow_stack ? std::optional{std::move(m_state.m_flow_stack)} : std::nullopt;
        m_state = std::move(*m_pending_presentation_source_state);
        if (preserved_flow)
            m_state.m_flow_stack = std::move(*preserved_flow);
        // The source was captured inside the Flow run that requested publication.
        m_flow.end_run();
        m_flow.abort_unpublished_navigation();
    }
    m_room_presentation = std::move(m_pending_presentation_source_room);
    m_room_presentation_locale = std::move(m_pending_presentation_source_locale);
    m_room_presentation_dirty = m_pending_presentation_source_dirty;
    if (room_navigation) {
        m_gateway.clear_transient_state();
        m_pending_audio_operations.clear();
    }
    commit_pending_presentation();
}

void RuntimeExecutor::rollback_room_precommit() noexcept
{
    if (!m_room_precommit_state)
        return;
    ++m_presentation_rollback_serial;
    m_state = std::move(*m_room_precommit_state);
    m_room_precommit_state.reset();
    m_controller_room_precommit = false;
    m_gateway.set_controller_precommit(false);
    m_flow.abort_unpublished_navigation();
    m_gateway.clear_transient_state();
    m_pending_audio_operations.clear();
}

core::Result<void, core::Diagnostics>
RuntimeExecutor::fail_pending_presentation(std::string code, std::string message)
{
    commit_pending_presentation();
    return m_flow.fault(execution_error(std::move(code), std::move(message)));
}

core::Result<AppliedStageCommand, core::Diagnostics>
RuntimeExecutor::apply_stage_command(const core::PresentationOwner& invocation,
                                     const core::compiled::StageTransformCommand& command,
                                     bool fast_forward)
{
    using Result = core::Result<AppliedStageCommand, core::Diagnostics>;
    auto owner = resolve_invocation_presentation_owner(m_state, invocation, command.owner);
    if (!owner)
        return Result::failure(owner.error());
    const auto mount =
        resolve_model_playback_mount(m_project, m_state, *owner.value_if(), command.target.slot);
    if (!mount)
        return Result::failure(execution_error("spatial.invalid_transform_target",
                                               "Target Stage mount is unavailable."));
    if (enclosing_isolated_scene(m_project, m_state) &&
        std::holds_alternative<core::ContinuousStagePresentationOwner>(mount->key.owner))
        return Result::failure(continuous_stage_isolated_error());
    return apply_stage_transform(
        {mount->key, command.target.address}, command.change,
        {command.duration_ms, command.easing, command.clock, command.skippable}, fast_forward);
}

core::Result<AppliedStageCommand, core::Diagnostics>
RuntimeExecutor::apply_stage_transform(const core::StageNodeKey& key,
                                       const core::StageTransformChange& requested,
                                       const StageChangeTiming& timing, bool fast_forward)
{
    using Result = core::Result<AppliedStageCommand, core::Diagnostics>;
    const auto change = m_gateway.solve_stage_look_at(key, requested, m_state);
    if (!change)
        return Result::failure(change.error());
    const bool eases = timing.duration_ms != 0 && !(fast_forward && timing.skippable) &&
                       m_gateway.stage_transform_change_visible(key, *change.value_if());
    auto written = write_stage_transform(m_project, m_state, key, *change.value_if());
    if (!written)
        return Result::failure(written.error());
    AppliedStageCommand result;
    if (eases)
        result.easing =
            PendingDirectTransformOperation{core::StageNodeOperationTarget{key.address, key.mount},
                                            std::move(written).value(),
                                            std::chrono::milliseconds{timing.duration_ms},
                                            timing.skippable,
                                            timing.clock,
                                            timing.easing,
                                            std::nullopt};
    return Result::success(std::move(result));
}

core::Result<AppliedStageCommand, core::Diagnostics>
RuntimeExecutor::apply_stage_command(const core::PresentationOwner& invocation,
                                     const core::compiled::StageCameraCommand& command,
                                     bool fast_forward)
{
    using Result = core::Result<AppliedStageCommand, core::Diagnostics>;
    auto owner = resolve_invocation_presentation_owner(m_state, invocation, command.owner);
    if (!owner)
        return Result::failure(owner.error());
    const auto mount =
        resolve_model_playback_mount(m_project, m_state, *owner.value_if(), command.slot);
    if (!mount)
        return Result::failure(execution_error("spatial.invalid_camera_selection_target",
                                               "Target Stage mount is unavailable."));
    if (enclosing_isolated_scene(m_project, m_state) &&
        std::holds_alternative<core::ContinuousStagePresentationOwner>(mount->key.owner))
        return Result::failure(continuous_stage_isolated_error());
    auto selection_owner =
        resolve_camera_selection_owner(m_state, invocation, command.selection_owner, mount->key);
    if (!selection_owner)
        return Result::failure(
            execution_error("spatial.invalid_camera_selection_owner",
                            "This owner cannot select a Camera on the target Stage mount"));
    return apply_stage_camera(
        {mount->key, mount->stage, command.output, std::move(*selection_owner), command.camera},
        {command.duration_ms, command.easing, command.clock, command.skippable}, fast_forward);
}

core::Result<AppliedStageCommand, core::Diagnostics>
RuntimeExecutor::apply_stage_camera(const StageCameraChange& change,
                                    const StageChangeTiming& timing, bool fast_forward)
{
    using Result = core::Result<AppliedStageCommand, core::Diagnostics>;
    const auto& outputs = m_project.spatial()->stages.find(change.stage)->second.outputs;
    const auto output = core::resolve_stage_output(outputs, change.output);
    const core::StageOutputOperationTarget target{
        change.mount, output ? static_cast<std::uint32_t>(output->index) : 0};
    const bool blends = timing.duration_ms != 0 && !(fast_forward && timing.skippable) && output &&
                        m_gateway.stage_output_displayed(target.mount, target.output);
    const auto changed = m_state.set_stage_camera(m_project, change.selection_owner, change.mount,
                                                  change.output, change.camera);
    if (!changed)
        return Result::failure(changed.error());
    // A hidden or repeated selection leaves the picture alone.
    AppliedStageCommand result{.publishes = *changed.value_if()};
    if (blends && result.publishes)
        result.easing = PendingCameraSelectionOperation{
            target,           std::chrono::milliseconds{timing.duration_ms},
            timing.skippable, timing.clock,
            timing.easing,    std::nullopt};
    return Result::success(std::move(result));
}

core::Result<std::optional<core::PresentationFlowCompletion>, core::Diagnostics>
RuntimeExecutor::advance_scene_for_presentation(const core::SceneId& scene,
                                                const core::SceneStepId& step,
                                                std::optional<core::SceneStepId> next,
                                                const core::PresentationInstructionWait& wait)
{
    if (!std::holds_alternative<core::PresentationCompletionWait>(wait)) {
        auto advanced =
            m_flow.advance_scene(scene, step, {std::move(next), core::SceneStepReady{}});
        return advanced ? core::Result<std::optional<core::PresentationFlowCompletion>,
                                       core::Diagnostics>::success(std::nullopt)
                        : core::Result<std::optional<core::PresentationFlowCompletion>,
                                       core::Diagnostics>::failure(advanced.error());
    }

    auto waiting = begin(core::WaitSpec{core::PresentationCompletionWait{}});
    const auto* wait_outcome = waiting.value_if();
    const auto* blocked =
        wait_outcome == nullptr ? nullptr : std::get_if<core::WaitBlocked>(wait_outcome);
    const auto* presentation = blocked == nullptr
                                   ? nullptr
                                   : std::get_if<core::PresentationFlowBlocker>(&blocked->blocker);
    if (presentation == nullptr)
        return core::Result<std::optional<core::PresentationFlowCompletion>, core::Diagnostics>::
            failure(waiting ? execution_error(
                                  "execution.invalid_presentation_wait",
                                  "Presentation wait did not allocate a presentation blocker")
                            : waiting.error());

    auto marked = m_flow.mark_scene_wait(
        scene, step,
        core::SceneInstructionCompletionPosition{std::move(next), false, std::nullopt});
    if (!marked)
        return core::Result<std::optional<core::PresentationFlowCompletion>,
                            core::Diagnostics>::failure(marked.error());
    return core::Result<std::optional<core::PresentationFlowCompletion>,
                        core::Diagnostics>::success(core::PresentationFlowCompletion{
        presentation->owner, presentation->handle});
}

core::Result<std::unique_ptr<RuntimeExecutor>, core::Diagnostics>
RuntimeExecutor::create(const core::CompiledProject& project, ScriptInvocationPort& scripts,
                        PresentationModelPort& presentation_model, CapabilityGeneration generation)
{
    auto state = core::SessionState::create(project);
    auto* value = state.value_if();
    if (value == nullptr)
        return core::Result<std::unique_ptr<RuntimeExecutor>, core::Diagnostics>::failure(
            state.error());
    return core::Result<std::unique_ptr<RuntimeExecutor>, core::Diagnostics>::success(
        std::unique_ptr<RuntimeExecutor>(new RuntimeExecutor(project, scripts, presentation_model,
                                                             std::move(*value), generation)));
}

core::Result<std::unique_ptr<RuntimeExecutor>, core::Diagnostics>
RuntimeExecutor::restore(const core::CompiledProject& project, ScriptInvocationPort& scripts,
                         PresentationModelPort& presentation_model, const core::SaveState& save,
                         CapabilityGeneration generation)
{
    auto state = core::FlowExecutor::restore_session(project, save);
    auto* value = state.value_if();
    if (value == nullptr)
        return core::Result<std::unique_ptr<RuntimeExecutor>, core::Diagnostics>::failure(
            state.error());
    return core::Result<std::unique_ptr<RuntimeExecutor>, core::Diagnostics>::success(
        std::unique_ptr<RuntimeExecutor>(new RuntimeExecutor(project, scripts, presentation_model,
                                                             std::move(*value), generation)));
}

core::Result<bool, ScriptInvocationError>
RuntimeExecutor::evaluate_script(const core::LuaPredicate& predicate)
{
    runtime::ScriptInvocationRequest request{.source = predicate.source,
                                             .chunk_name = "lua-condition",
                                             .owner = std::nullopt,
                                             .invocation = std::nullopt,
                                             .source_context = m_gateway.current_source_context(),
                                             .result_kind =
                                                 runtime::ScriptInvocationResultKind::Boolean,
                                             .asset_path = std::nullopt};
    auto result = m_scripts.invoke(request, m_expression_capabilities);
    const auto* outcome = result.value_if();
    if (outcome == nullptr)
        return core::Result<bool, ScriptInvocationError>::failure(result.error());
    const auto* completed = std::get_if<runtime::ScriptInvocationCompleted>(outcome);
    const auto* value = completed == nullptr ? nullptr : std::get_if<bool>(&completed->value);
    return value ? core::Result<bool, ScriptInvocationError>::success(*value)
                 : core::Result<bool, ScriptInvocationError>::failure(
                       ScriptInvocationError{.code = ScriptInvocationErrorCode::InvalidResult,
                                             .message = "Lua condition did not return a boolean",
                                             .chunk = request.chunk_name,
                                             .traceback = {}});
}

core::Result<std::string, ScriptInvocationError>
RuntimeExecutor::resolve_script(const core::LuaTextExpression& expression)
{
    runtime::ScriptInvocationRequest request{.source = expression.source,
                                             .chunk_name = "lua-text-expression",
                                             .owner = std::nullopt,
                                             .invocation = std::nullopt,
                                             .source_context = m_gateway.current_source_context(),
                                             .result_kind =
                                                 runtime::ScriptInvocationResultKind::String,
                                             .asset_path = std::nullopt};
    auto result = m_scripts.invoke(request, m_expression_capabilities);
    const auto* outcome = result.value_if();
    if (outcome == nullptr)
        return core::Result<std::string, ScriptInvocationError>::failure(result.error());
    const auto* completed = std::get_if<runtime::ScriptInvocationCompleted>(outcome);
    const auto* value =
        completed == nullptr ? nullptr : std::get_if<std::string>(&completed->value);
    return value ? core::Result<std::string, ScriptInvocationError>::success(*value)
                 : core::Result<std::string, ScriptInvocationError>::failure(ScriptInvocationError{
                       .code = ScriptInvocationErrorCode::InvalidResult,
                       .message = "Lua text expression did not return a string",
                       .chunk = request.chunk_name,
                       .traceback = {}});
}

core::Result<ScriptInvocationOutcome, ScriptInvocationError>
RuntimeExecutor::invoke_script(std::string_view source, std::string_view chunk_name)
{
    using Result = core::Result<ScriptInvocationOutcome, ScriptInvocationError>;
    auto allocated = m_flow.block_top(core::FlowBlockerKind::Script);
    const auto* blocker = allocated.value_if();
    if (blocker == nullptr) {
        const std::string message = allocated.error().empty()
                                        ? "Script invocation blocker is invalid"
                                        : allocated.error().front().message;
        return Result::failure(
            ScriptInvocationError{.code = ScriptInvocationErrorCode::StaleInvocation,
                                  .message = message,
                                  .chunk = std::string(chunk_name),
                                  .traceback = message});
    }
    const auto* script_blocker = std::get_if<core::ScriptFlowBlocker>(blocker);
    if (script_blocker == nullptr) {
        return Result::failure(
            ScriptInvocationError{.code = ScriptInvocationErrorCode::StaleInvocation,
                                  .message = "FlowExecutor allocated a non-script blocker",
                                  .chunk = std::string(chunk_name),
                                  .traceback = {}});
    }

    runtime::ScriptInvocationRequest request{.source = std::string(source),
                                             .chunk_name = std::string(chunk_name),
                                             .owner = script_blocker->owner,
                                             .invocation = script_blocker->handle,
                                             .source_context = m_gateway.current_source_context(),
                                             .result_kind =
                                                 runtime::ScriptInvocationResultKind::None,
                                             .asset_path = std::nullopt};
    auto invoked = m_scripts.invoke(request, m_gameplay_capabilities);
    if (!invoked) {
        (void)m_flow.cancel_blocker(script_blocker->owner, script_blocker->handle);
        return Result::failure(invoked.error());
    }
    const auto* outcome = invoked.value_if();
    if (outcome != nullptr && std::holds_alternative<ScriptInvocationCompleted>(*outcome)) {
        auto completed = m_flow.resume_blocker(script_blocker->owner, script_blocker->handle);
        if (!completed) {
            const std::string message = completed.error().empty()
                                            ? "Script invocation blocker is invalid"
                                            : completed.error().front().message;
            return Result::failure(
                ScriptInvocationError{.code = ScriptInvocationErrorCode::StaleInvocation,
                                      .message = message,
                                      .chunk = std::string(chunk_name),
                                      .traceback = message});
        }
    }
    return invoked;
}

core::Result<bool, RuntimeExecutionError>
RuntimeExecutor::evaluate(const core::Condition& condition,
                          core::ConditionEvaluationContext context)
{
    if (const auto* lua = std::get_if<core::LuaPredicate>(&condition.value)) {
        auto result = evaluate_script(*lua);
        const auto* value = result.value_if();
        return value ? core::Result<bool, RuntimeExecutionError>::success(*value)
                     : core::Result<bool, RuntimeExecutionError>::failure(result.error());
    }
    if (const auto* all = std::get_if<core::AllCondition>(&condition.value)) {
        for (const auto& child : all->conditions) {
            auto result = evaluate(child, context);
            const auto* value = result.value_if();
            if (value == nullptr)
                return core::Result<bool, RuntimeExecutionError>::failure(result.error());
            if (!*value)
                return core::Result<bool, RuntimeExecutionError>::success(false);
        }
        return core::Result<bool, RuntimeExecutionError>::success(true);
    }
    if (const auto* any = std::get_if<core::AnyCondition>(&condition.value)) {
        for (const auto& child : any->conditions) {
            auto result = evaluate(child, context);
            const auto* value = result.value_if();
            if (value == nullptr)
                return core::Result<bool, RuntimeExecutionError>::failure(result.error());
            if (*value)
                return core::Result<bool, RuntimeExecutionError>::success(true);
        }
        return core::Result<bool, RuntimeExecutionError>::success(false);
    }
    if (const auto* not_condition = std::get_if<core::NotCondition>(&condition.value)) {
        if (not_condition->condition.size() != 1)
            return core::Result<bool, RuntimeExecutionError>::failure(
                core::Diagnostics{core::Diagnostic{
                    .code = "execution.invalid_condition_shape",
                    .message = "Not Condition must contain exactly one nested Condition"}});
        auto result = evaluate(not_condition->condition.front(), context);
        const auto* value = result.value_if();
        return value ? core::Result<bool, RuntimeExecutionError>::success(!*value)
                     : core::Result<bool, RuntimeExecutionError>::failure(result.error());
    }
    auto result = m_primitives.evaluate(condition, context);
    const auto* value = result.value_if();
    return value ? core::Result<bool, RuntimeExecutionError>::success(*value)
                 : core::Result<bool, RuntimeExecutionError>::failure(result.error());
}

core::Result<RuntimeEffectOutcome, RuntimeExecutionError>
RuntimeExecutor::apply(const core::Effect& effect, std::string_view chunk_name)
{
    if (const auto* lua = std::get_if<core::RunLuaEffect>(&effect)) {
        auto result = invoke_script(lua->source, chunk_name);
        const auto* outcome = result.value_if();
        if (outcome == nullptr)
            return core::Result<RuntimeEffectOutcome, RuntimeExecutionError>::failure(
                result.error());
        return std::visit(
            [](const auto& value) -> core::Result<RuntimeEffectOutcome, RuntimeExecutionError> {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, ScriptInvocationCompleted>)
                    return core::Result<RuntimeEffectOutcome, RuntimeExecutionError>::success(
                        core::WaitCompleted{});
                else
                    return core::Result<RuntimeEffectOutcome, RuntimeExecutionError>::success(
                        value);
            },
            *outcome);
    }
    auto result = m_primitives.apply(effect);
    if (!result)
        return core::Result<RuntimeEffectOutcome, RuntimeExecutionError>::failure(result.error());
    return core::Result<RuntimeEffectOutcome, RuntimeExecutionError>::success(
        core::WaitCompleted{});
}

core::Result<std::string, RuntimeExecutionError>
RuntimeExecutor::resolve(const core::TextSource& source, std::string_view runtime_locale)
{
    if (const auto* lua = std::get_if<core::LuaTextExpression>(&source)) {
        auto result = resolve_script(*lua);
        const auto* value = result.value_if();
        return value ? core::Result<std::string, RuntimeExecutionError>::success(*value)
                     : core::Result<std::string, RuntimeExecutionError>::failure(result.error());
    }
    auto result = m_primitives.resolve(source, runtime_locale);
    const auto* value = result.value_if();
    return value ? core::Result<std::string, RuntimeExecutionError>::success(*value)
                 : core::Result<std::string, RuntimeExecutionError>::failure(result.error());
}

core::Result<runtime::ScriptTextResult, RuntimeExecutionError>
RuntimeExecutor::resolve_causal_text(const core::TextSource& source,
                                     std::string_view runtime_locale, core::TextMarkup markup)
{
    if (const auto* lua = std::get_if<core::LuaTextExpression>(&source)) {
        runtime::ScriptInvocationRequest request{
            .source = lua->source,
            .chunk_name = "lua-text-expression",
            .owner = std::nullopt,
            .invocation = std::nullopt,
            .source_context = m_gateway.current_source_context(),
            .result_kind = runtime::ScriptInvocationResultKind::Text,
            .asset_path = std::nullopt,
            .text_markup = markup};
        auto result = m_scripts.invoke(request, m_expression_capabilities);
        const auto* outcome = result.value_if();
        if (outcome == nullptr)
            return core::Result<runtime::ScriptTextResult, RuntimeExecutionError>::failure(
                result.error());
        const auto* completed = std::get_if<runtime::ScriptInvocationCompleted>(outcome);
        const auto* value = completed == nullptr
                                ? nullptr
                                : std::get_if<runtime::ScriptTextResult>(&completed->value);
        return value
                   ? core::Result<runtime::ScriptTextResult, RuntimeExecutionError>::success(*value)
                   : core::Result<runtime::ScriptTextResult, RuntimeExecutionError>::failure(
                         RuntimeExecutionError{runtime::ScriptInvocationError{
                             .code = runtime::ScriptInvocationErrorCode::InvalidResult,
                             .message = "Lua text expression did not return text",
                             .chunk = request.chunk_name,
                             .traceback = {}}});
    }
    auto resolved = m_primitives.resolve(source, runtime_locale);
    const auto* text = resolved.value_if();
    if (text == nullptr)
        return core::Result<runtime::ScriptTextResult, RuntimeExecutionError>::failure(
            resolved.error());
    runtime::ScriptTextResult result{*text, std::nullopt};
    if (const auto* message = std::get_if<core::MessageRef>(&source))
        result.localized_message = core::CapturedMessageOccurrence{message->id, {}};
    return core::Result<runtime::ScriptTextResult, RuntimeExecutionError>::success(
        std::move(result));
}

core::Result<core::WaitEvaluation, core::Diagnostics>
RuntimeExecutor::begin(const core::WaitSpec& wait)
{
    return m_primitives.begin(wait);
}

core::Result<void, core::Diagnostics>
RuntimeExecutor::complete(const core::FlowFrameId& owner, const core::AnyFlowBlockerHandle& handle)
{
    return m_primitives.complete(owner, handle);
}

core::Result<void, core::Diagnostics>
RuntimeExecutor::cancel(const core::FlowFrameId& owner, const core::AnyFlowBlockerHandle& handle)
{
    return m_primitives.cancel(owner, handle);
}

core::Result<void, core::Diagnostics>
RuntimeExecutor::complete_stage_activity(const core::CompleteStageActivityInput& input)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto* blocker = m_state.blocker()
                              ? std::get_if<core::StageActivityFlowBlocker>(&*m_state.blocker())
                              : nullptr;
    const auto* frame = m_state.flow_stack().empty()
                            ? nullptr
                            : std::get_if<core::SceneFrame>(&m_state.flow_stack().back());
    if (input.session != m_state.presentation_session_id() || !blocker ||
        blocker->owner != input.owner || blocker->handle != input.handle || !frame ||
        frame->frame_id != input.owner || !frame->position.next_step ||
        !std::holds_alternative<core::SceneActivityPreEntryPosition>(frame->position.substate))
        return Result::failure(
            execution_error("execution.stale_stage_activity",
                            "Activity completion does not match the active invocation"));
    const auto scene = m_project.find_scene(frame->scene);
    const auto* raw = scene ? find_instruction(*scene, *frame->position.next_step) : nullptr;
    const auto* activity =
        raw ? std::get_if<core::compiled::RunStageActivityInstruction>(raw) : nullptr;
    const auto* contract = activity ? activity_contract(m_project, activity->stage) : nullptr;
    if (!activity || !contract)
        return Result::failure(execution_error("execution.invalid_stage_activity",
                                               "Active Activity contract is missing"));
    if (input.expect_inputs && *input.expect_inputs != blocker->inputs)
        return Result::failure(
            execution_error("execution.activity_expected_inputs",
                            "Evaluated Activity inputs did not match expected inputs"));
    std::optional<core::SceneStepId> target;
    std::optional<core::PropertyId> binding;
    std::optional<core::RuntimeValue> payload;
    switch (input.settlement) {
    case core::StageActivitySettlement::Finished: {
        const auto outcome = contract->outcomes.find(input.outcome);
        const auto branch = activity->outcomes.find(input.outcome);
        if (outcome == contract->outcomes.end() || branch == activity->outcomes.end() ||
            outcome->second.has_value() != input.payload.has_value() ||
            (input.payload && !core::validate_composition_value(*outcome->second, *input.payload)))
            return Result::failure(
                execution_error("execution.invalid_activity_outcome",
                                "Activity outcome or payload does not match its contract"));
        target = branch->second.target;
        binding = branch->second.payload_property;
        if (input.payload)
            payload = activity_payload(*input.payload);
        break;
    }
    case core::StageActivitySettlement::Cancelled:
        if (!contract->allow_cancel || !activity->on_cancel || input.payload ||
            !input.outcome.empty())
            return Result::failure(execution_error("execution.activity_cancel_not_allowed",
                                                   "Activity does not admit cancellation"));
        target = activity->on_cancel;
        break;
    case core::StageActivitySettlement::Faulted:
        if (input.payload || !input.outcome.empty())
            return Result::failure(
                execution_error("execution.invalid_activity_fault",
                                "Activity fault cannot carry an outcome or payload"));
        target = activity->on_fault;
        break;
    default:
        return Result::failure(execution_error("execution.invalid_activity_settlement",
                                               "Unknown Activity settlement"));
    }
    core::PropertyResolver properties(m_project, m_state);
    if (binding) {
        if (!payload)
            return Result::failure(execution_error("execution.invalid_activity_payload_binding",
                                                   "Activity payload is not a Property value"));
        auto valid = properties.validate_global_write(*binding, payload);
        if (!valid)
            return valid;
    }
    const auto scene_id = frame->scene;
    const auto step = *frame->position.next_step;
    auto resumed = m_flow.resume_blocker(input.owner, input.handle);
    if (!resumed)
        return resumed;
    if (!target)
        return m_flow.fault(execution_error("execution.stage_activity_fault",
                                            "Primary Stage Activity controller faulted"));
    if (binding) {
        auto written = properties.set_global(*binding, *payload);
        if (!written)
            return m_flow.fault(written.error());
    }
    return m_flow.advance_scene(scene_id, step, {*target, core::SceneStepReady{}});
}

core::Result<void, core::Diagnostics> RuntimeExecutor::fail_stage_activity_entry()
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto* frame = m_state.flow_stack().empty()
                            ? nullptr
                            : std::get_if<core::SceneFrame>(&m_state.flow_stack().back());
    if (!frame || !frame->position.next_step ||
        !std::holds_alternative<core::SceneActivityPreEntryPosition>(frame->position.substate) ||
        m_state.blocker())
        return Result::failure(
            execution_error("execution.invalid_stage_activity",
                            "Activity admission rollback lost its pre-entry cursor"));
    const auto* scene = m_project.find_scene(frame->scene);
    const auto* raw = scene ? find_instruction(*scene, *frame->position.next_step) : nullptr;
    const auto* activity =
        raw ? std::get_if<core::compiled::RunStageActivityInstruction>(raw) : nullptr;
    if (!activity || !activity->on_fault)
        return m_flow.fault(execution_error("execution.stage_activity_admission_failed",
                                            "Stage Activity presentation admission failed"));
    return m_flow.advance_scene(frame->scene, *frame->position.next_step,
                                {*activity->on_fault, core::SceneStepReady{}});
}

core::Result<bool, core::Diagnostics>
RuntimeExecutor::advance(const core::FlowFrameId& owner,
                         const core::DurationFlowBlockerHandle& handle,
                         std::chrono::milliseconds elapsed)
{
    return m_primitives.advance(owner, handle, elapsed);
}

core::Result<bool, core::Diagnostics> RuntimeExecutor::resume_scene_semantic_wait_if_ready()
{
    const auto* blocker =
        m_state.blocker() ? std::get_if<core::InputFlowBlocker>(&*m_state.blocker()) : nullptr;
    const auto* frame = !m_state.flow_stack().empty()
                            ? std::get_if<core::SceneFrame>(&m_state.flow_stack().back())
                            : nullptr;
    if (blocker == nullptr || frame == nullptr)
        return core::Result<bool, core::Diagnostics>::success(false);
    const auto* completion =
        std::get_if<core::SceneInstructionCompletionPosition>(&frame->position.substate);
    if (completion == nullptr || !completion->semantic_wait)
        return core::Result<bool, core::Diagnostics>::success(false);

    bool ready = false;
    if (std::holds_alternative<core::SceneConditionWaitTarget>(*completion->semantic_wait)) {
        if (!frame->position.next_step)
            return core::Result<bool, core::Diagnostics>::failure(
                execution_error("execution.scene_condition_wait_position_missing",
                                "Scene condition wait lost its Event position"));
        const auto* scene = m_project.find_scene(frame->scene);
        const auto* instruction =
            scene ? find_instruction(*scene, *frame->position.next_step) : nullptr;
        const auto* wait = instruction
                               ? std::get_if<core::compiled::WaitConditionInstruction>(instruction)
                               : nullptr;
        if (wait == nullptr)
            return core::Result<bool, core::Diagnostics>::failure(
                execution_error("execution.scene_condition_wait_instruction_missing",
                                "Scene condition wait no longer names a condition wait Event"));
        auto evaluated = evaluate(wait->wait_condition);
        if (!evaluated) {
            if (const auto* diagnostics = std::get_if<core::Diagnostics>(&evaluated.error()))
                return core::Result<bool, core::Diagnostics>::failure(*diagnostics);
            return core::Result<bool, core::Diagnostics>::failure(
                script_diagnostics(std::get<ScriptInvocationError>(evaluated.error())));
        }
        ready = evaluated.value_if() != nullptr && *evaluated.value_if();
    } else if (const auto* target = std::get_if<core::ScenePresentationOperationWaitTarget>(
                   &*completion->semantic_wait)) {
        ready = !m_scene_event_presentation_operation_checker ||
                !m_scene_event_presentation_operation_checker(frame->frame_id, frame->scene,
                                                              target->event);
    } else if (const auto* target =
                   std::get_if<core::SceneAudioOperationWaitTarget>(&*completion->semantic_wait)) {
        ready =
            !m_scene_event_audio_operation_checker ||
            !m_scene_event_audio_operation_checker(frame->frame_id, frame->scene, target->event);
    }
    if (!ready)
        return core::Result<bool, core::Diagnostics>::success(false);
    auto completed = complete(blocker->owner, core::AnyFlowBlockerHandle{blocker->handle});
    return completed ? core::Result<bool, core::Diagnostics>::success(true)
                     : core::Result<bool, core::Diagnostics>::failure(completed.error());
}

core::Result<bool, core::Diagnostics>
RuntimeExecutor::consume_layout_signal_wait(const core::LayoutSignalInput& input)
{
    const auto* blocker =
        m_state.blocker() ? std::get_if<core::InputFlowBlocker>(&*m_state.blocker()) : nullptr;
    const auto* frame = !m_state.flow_stack().empty()
                            ? std::get_if<core::SceneFrame>(&m_state.flow_stack().back())
                            : nullptr;
    if (blocker == nullptr || frame == nullptr)
        return core::Result<bool, core::Diagnostics>::success(false);
    const auto* completion =
        std::get_if<core::SceneInstructionCompletionPosition>(&frame->position.substate);
    const auto* target =
        completion && completion->semantic_wait
            ? std::get_if<core::SceneLayoutSignalWaitTarget>(&*completion->semantic_wait)
            : nullptr;
    if (target == nullptr)
        return core::Result<bool, core::Diagnostics>::success(false);
    auto resolved_owner = resolve_scene_presentation_owner(m_state, *frame, target->owner);
    if (!resolved_owner)
        return core::Result<bool, core::Diagnostics>::failure(resolved_owner.error());
    const core::MountedLayoutPresentationKey key = core::ReservedLayoutMountKey{target->slot};
    if (input.owner != *resolved_owner.value_if() || input.key != key ||
        input.occurrence.number() != target->occurrence || input.signal != target->signal)
        return core::Result<bool, core::Diagnostics>::success(false);
    auto completed = complete(blocker->owner, core::AnyFlowBlockerHandle{blocker->handle});
    return completed ? core::Result<bool, core::Diagnostics>::success(true)
                     : core::Result<bool, core::Diagnostics>::failure(completed.error());
}

core::Result<bool, core::Diagnostics>
RuntimeExecutor::consume_composition_signal_wait(const core::MountedCompositionSignal& signal)
{
    return consume_composition_signal_wait(m_project, m_state, signal);
}

core::Result<bool, core::Diagnostics>
RuntimeExecutor::consume_composition_signal_wait(const core::CompiledProject& project,
                                                 core::SessionState& state,
                                                 const core::MountedCompositionSignal& signal)
{
    const auto* blocker =
        state.blocker() ? std::get_if<core::InputFlowBlocker>(&*state.blocker()) : nullptr;
    const auto* frame = !state.flow_stack().empty()
                            ? std::get_if<core::SceneFrame>(&state.flow_stack().back())
                            : nullptr;
    if (!blocker || !frame || blocker->owner != frame->frame_id)
        return core::Result<bool, core::Diagnostics>::success(false);
    const auto* completion =
        std::get_if<core::SceneInstructionCompletionPosition>(&frame->position.substate);
    const auto* target =
        completion && completion->semantic_wait
            ? std::get_if<core::SceneCompositionSignalWaitTarget>(&*completion->semantic_wait)
            : nullptr;
    if (!target)
        return core::Result<bool, core::Diagnostics>::success(false);
    auto owner = resolve_scene_presentation_owner(state, *frame, target->owner);
    if (!owner)
        return core::Result<bool, core::Diagnostics>::failure(owner.error());
    auto signal_owner = *owner.value_if();
    auto selector = target->target;
    if (const auto* spatial = project.spatial()) {
        if (auto* instance =
                std::get_if<core::compiled::CompositionSignalInstanceTarget>(&selector)) {
            const auto key =
                core::normalize_room_stage_mount(*spatial, signal_owner, instance->slot);
            signal_owner = key.owner;
            instance->slot = key.slot;
        } else if (const auto* current =
                       std::get_if<core::CurrentRoomPresentationOwner>(&signal_owner)) {
            if (const auto* continuous = std::get_if<core::ContinuousStagePresentationOwner>(
                    &signal.instance.mount.owner);
                continuous &&
                core::find_continuous_room_mount(*spatial, current->room, continuous->stage))
                signal_owner = *continuous;
        }
    }
    if (!core::matches_composition_signal(signal, signal_owner, selector, target->signal))
        return core::Result<bool, core::Diagnostics>::success(false);
    RuntimeWorld world(project, state);
    core::FlowExecutor flow(project, state, world);
    auto completed =
        flow.resume_blocker(blocker->owner, core::AnyFlowBlockerHandle{blocker->handle});
    return completed ? core::Result<bool, core::Diagnostics>::success(true)
                     : core::Result<bool, core::Diagnostics>::failure(completed.error());
}

core::Result<ScriptInvocationOutcome, ScriptInvocationError>
RuntimeExecutor::resume_script(const core::FlowFrameId& owner,
                               const core::ScriptInvocationHandle& invocation)
{
    using Result = core::Result<ScriptInvocationOutcome, ScriptInvocationError>;
    auto valid = m_flow.validate_blocker(owner, invocation);
    if (!valid) {
        const std::string message = valid.error().empty() ? "Script invocation blocker is invalid"
                                                          : valid.error().front().message;
        return Result::failure(
            ScriptInvocationError{.code = ScriptInvocationErrorCode::StaleInvocation,
                                  .message = message,
                                  .chunk = "resume",
                                  .traceback = message});
    }
    auto resumed = m_scripts.resume(invocation, m_gameplay_capabilities);
    if (!resumed) {
        (void)m_flow.cancel_blocker(owner, invocation);
        return Result::failure(resumed.error());
    }
    const auto* outcome = resumed.value_if();
    if (outcome != nullptr && std::holds_alternative<ScriptInvocationCompleted>(*outcome)) {
        auto completed = m_flow.resume_blocker(owner, invocation);
        if (!completed) {
            const std::string message = completed.error().empty()
                                            ? "Script invocation blocker is invalid"
                                            : completed.error().front().message;
            return Result::failure(
                ScriptInvocationError{.code = ScriptInvocationErrorCode::StaleInvocation,
                                      .message = message,
                                      .chunk = "resume",
                                      .traceback = message});
        }
    }
    return resumed;
}

core::Result<void, ScriptInvocationError>
RuntimeExecutor::cancel_script(const core::FlowFrameId& owner,
                               const core::ScriptInvocationHandle& invocation)
{
    using Result = core::Result<void, ScriptInvocationError>;
    auto valid = m_flow.validate_blocker(owner, invocation);
    if (!valid) {
        const std::string message = valid.error().empty() ? "Script invocation blocker is invalid"
                                                          : valid.error().front().message;
        return Result::failure(
            ScriptInvocationError{.code = ScriptInvocationErrorCode::StaleInvocation,
                                  .message = message,
                                  .chunk = "cancel",
                                  .traceback = message});
    }
    m_scripts.cancel(invocation, runtime::ScriptCancellationReason::OwnerEnded);
    auto released = m_flow.cancel_blocker(owner, invocation);
    if (released)
        return Result::success();
    const std::string message = released.error().empty() ? "Script invocation blocker is invalid"
                                                         : released.error().front().message;
    return Result::failure(ScriptInvocationError{.code = ScriptInvocationErrorCode::StaleInvocation,
                                                 .message = message,
                                                 .chunk = "cancel",
                                                 .traceback = message});
}

core::FlowRunOutcome RuntimeExecutor::run_until_blocked(std::size_t instruction_budget,
                                                        std::string_view runtime_locale,
                                                        bool fast_forward)
{
    if (m_state.gameplay_paused())
        return core::FlowBudgetYieldOutcome{0};

    auto fault = [this](core::Diagnostics diagnostics) -> core::FlowRunOutcome {
        const auto copy = diagnostics;
        (void)m_flow.fault(std::move(diagnostics));
        return core::FlowFaultOutcome{copy};
    };
    auto commit =
        [this, &fault](const core::SceneId& scene, const core::SceneStepId& step,
                       core::SceneFramePosition position) -> std::optional<core::FlowRunOutcome> {
        auto result = m_flow.advance_scene(scene, step, std::move(position));
        if (!result)
            return fault(result.error());
        return std::nullopt;
    };
    auto queue_autosave = [this](const core::SceneId& scene, const core::SceneStepId& step) {
        (void)scene;
        (void)step;
        m_gateway.request_autosave_safe_point();
    };

    auto started = m_flow.begin_run();
    if (!started)
        return core::FlowFaultOutcome{started.error()};
    struct RunGuard {
        core::FlowExecutor& flow;
        ~RunGuard() { flow.end_run(); }
    } run_guard{m_flow};

    if (m_state.execution_fault())
        return core::FlowFaultOutcome{*m_state.execution_fault()};
    if (m_state.blocker())
        return core::FlowBlockedOutcome{*m_state.blocker()};
    if (!std::holds_alternative<core::FlowMode>(m_state.mode()))
        return core::FlowModeChangedOutcome{m_state.mode()};
    if (instruction_budget == 0)
        return core::FlowBudgetYieldOutcome{0};

    std::size_t executed = 0;
    while (executed < instruction_budget) {
        if (m_gateway.has_frame_sensitive_command())
            return core::FlowBudgetYieldOutcome{executed};
        if (m_state.gameplay_paused())
            return core::FlowBudgetYieldOutcome{executed};
        if (m_state.blocker())
            return core::FlowBlockedOutcome{*m_state.blocker()};
        if (!std::holds_alternative<core::FlowMode>(m_state.mode()))
            return core::FlowModeChangedOutcome{m_state.mode()};
        if (m_state.flow_stack().empty())
            return fault(execution_error("execution.invalid_stack",
                                         "Flow mode requires an active typed frame"));
        if (std::holds_alternative<core::RoomTransitionFrame>(m_state.flow_stack().back())) {
            auto outcome = run_room_unit(runtime_locale);
            if (outcome)
                return *outcome;
            ++executed;
            continue;
        }
        if (std::holds_alternative<core::DialogueFrame>(m_state.flow_stack().back())) {
            auto outcome = run_dialogue_unit(runtime_locale);
            if (outcome)
                return *outcome;
            ++executed;
            continue;
        }
        if (std::holds_alternative<core::InteractionFrame>(m_state.flow_stack().back())) {
            auto outcome = run_interaction_unit(runtime_locale);
            if (outcome)
                return *outcome;
            ++executed;
            continue;
        }
        const auto* frame = std::get_if<core::SceneFrame>(&m_state.flow_stack().back());
        if (frame == nullptr)
            return fault(execution_error("execution.invalid_frame_variant",
                                         "The active Flow frame variant is not executable"));
        const auto* scene = m_project.find_scene(frame->scene);
        if (scene == nullptr)
            return fault(execution_error("execution.invalid_scene",
                                         "The active Scene definition is missing"));

        if (!frame->position.stage_initialized) {
            auto initialized = m_flow.mark_scene_stage_initialized(frame->scene);
            if (!initialized)
                return fault(initialized.error());
            ++executed;
            continue;
        }

        if (!frame->position.next_step) {
            auto applied = m_flow.apply_scene_terminal(scene->terminal);
            if (!applied)
                return fault(applied.error());
            ++executed;
            continue;
        }
        const auto step = *frame->position.next_step;
        const auto sequential = next_instruction(*scene, step);

        if (std::holds_alternative<core::SceneStepReady>(frame->position.substate) &&
            m_scene_event_dependency_checker &&
            m_scene_event_dependency_checker(frame->frame_id, frame->scene, step))
            return core::FlowBudgetYieldOutcome{executed};

        if (const auto* completion =
                std::get_if<core::SceneInstructionCompletionPosition>(&frame->position.substate)) {
            if (completion->autosave_safe_point)
                queue_autosave(frame->scene, step);
            if (auto failed =
                    commit(frame->scene, step, {completion->next_step, core::SceneStepReady{}}))
                return *failed;
            ++executed;
            continue;
        }
        if (const auto* pending =
                std::get_if<core::SceneAutosavePendingPosition>(&frame->position.substate)) {
            queue_autosave(frame->scene, pending->completed_step);
            if (auto failed =
                    commit(frame->scene, step, {pending->next_step, core::SceneStepReady{}}))
                return *failed;
            ++executed;
            continue;
        }
        if (const auto* effects =
                std::get_if<core::SceneChoiceEffectPosition>(&frame->position.substate)) {
            const auto* instruction = find_instruction(*scene, step);
            const auto* choice =
                instruction == nullptr
                    ? nullptr
                    : std::get_if<core::compiled::ChoiceSceneInstruction>(instruction);
            const auto* option =
                choice == nullptr ? nullptr : find_choice_option(*choice, effects->option);
            if (choice == nullptr || option == nullptr)
                return fault(execution_error("execution.invalid_scene_choice",
                                             "Active Scene choice position is invalid"));
            if (effects->next_effect >= option->effects.size()) {
                if (choice->autosave_safe_point)
                    queue_autosave(frame->scene, step);
                if (auto failed = commit(frame->scene, step,
                                         {option->target_instruction_id, core::SceneStepReady{}}))
                    return *failed;
                ++executed;
                continue;
            }
            if (effects->awaiting_completion) {
                if (auto failed =
                        commit(frame->scene, step,
                               {step, core::SceneChoiceEffectPosition{
                                          effects->option, effects->next_effect + 1, false}}))
                    return *failed;
                ++executed;
                continue;
            }
            const auto& command = option->effects[effects->next_effect];
            if (gameplay_command_is_immediate(command)) {
                std::vector<core::CommandResultBinding> command_results;
                const std::span remaining{option->effects.data() + effects->next_effect,
                                          option->effects.size() - effects->next_effect};
                auto applied = apply_immediate_gameplay_batch(remaining, {}, command_results);
                if (!applied)
                    return fault(applied.error());
                const auto* applied_count = applied.value_if();
                if (applied_count == nullptr || *applied_count == 0)
                    return fault(execution_error(
                        "execution.scene_choice_gameplay_command_not_admitted",
                        "Scene choice Gameplay Command is not admitted by the choice host"));
                core::SceneChoiceEffectPosition next{effects->option,
                                                     effects->next_effect + *applied_count, false};
                if (auto failed = commit(frame->scene, step, {step, next}))
                    return *failed;
                ++executed;
                continue;
            }
            const auto* run_lua = std::get_if<core::RunLuaCommand>(&command.value);
            if (run_lua == nullptr)
                return fault(execution_error(
                    "execution.scene_choice_gameplay_command_not_admitted",
                    "Scene choice admits only immediate Gameplay Commands and top-level Run Lua"));
            auto invoked = invoke_script(run_lua->source, "scene-choice-gameplay-command");
            if (!invoked)
                return fault(script_diagnostics(invoked.error()));
            const auto* invoked_outcome = invoked.value_if();
            const bool suspended =
                invoked_outcome != nullptr &&
                std::holds_alternative<ScriptInvocationSuspended>(*invoked_outcome);
            core::SceneChoiceEffectPosition next{
                effects->option, effects->next_effect + (suspended ? 0 : 1), suspended};
            if (suspended) {
                auto marked = m_flow.mark_scene_wait(frame->scene, step, next);
                if (!marked)
                    return fault(marked.error());
                return core::FlowBlockedOutcome{*m_state.blocker()};
            }
            if (auto failed = commit(frame->scene, step, {step, next}))
                return *failed;
            ++executed;
            continue;
        }
        if (std::holds_alternative<core::SceneChoiceSelectionPosition>(frame->position.substate))
            return fault(execution_error("execution.scene_choice_without_blocker",
                                         "Scene choice selection lost its input blocker"));

        const auto* instruction = find_instruction(*scene, step);
        if (instruction == nullptr)
            return fault(execution_error("execution.invalid_scene_position",
                                         "Active Scene instruction is missing"));

        if (std::holds_alternative<core::SceneActivityPreEntryPosition>(frame->position.substate)) {
            const auto* activity =
                std::get_if<core::compiled::RunStageActivityInstruction>(instruction);
            if (!activity)
                return fault(execution_error("execution.invalid_stage_activity",
                                             "Activity pre-entry cursor is invalid"));
            auto inputs = resolve_activity_inputs(m_project, m_state, *frame, *activity);
            if (!inputs) {
                if (!activity->on_fault)
                    return fault(inputs.error());
                if (auto failed =
                        commit(frame->scene, step, {*activity->on_fault, core::SceneStepReady{}}))
                    return *failed;
                ++executed;
                continue;
            }
            const core::SessionState source_state = m_state;
            auto blocked = m_flow.block_stage_activity(std::move(inputs).value());
            if (!blocked)
                return fault(blocked.error());
            stage_pending_presentation(PendingSpatialCutOperation{}, source_state,
                                       m_room_presentation);
            return core::FlowBlockedOutcome{std::move(blocked).value()};
        }

        auto outcome = std::visit(
            [&, this](const auto& value) -> std::optional<core::FlowRunOutcome> {
                using T = std::decay_t<decltype(value)>;
                if (value.condition) {
                    auto condition = evaluate(*value.condition);
                    if (!condition) {
                        if (const auto* diagnostics =
                                std::get_if<core::Diagnostics>(&condition.error()))
                            return fault(*diagnostics);
                        return fault(
                            script_diagnostics(std::get<ScriptInvocationError>(condition.error())));
                    }
                    const auto* condition_value = condition.value_if();
                    if (condition_value == nullptr)
                        return fault(execution_error("execution.invalid_condition_result",
                                                     "Scene condition produced no value"));
                    if (!*condition_value)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                }

                const auto event = std::ranges::find(scene->program.events, step,
                                                     &core::compiled::SceneEventMetadata::id);
                if (event != scene->program.events.end() && event->block_rollback)
                    m_gateway.request_rollback_barrier();

                if constexpr (std::is_same_v<T, core::compiled::RunStageActivityInstruction>) {
                    if (auto failed = commit(frame->scene, step,
                                             {step, core::SceneActivityPreEntryPosition{}}))
                        return failed;
                    return core::FlowActivityPreEntryOutcome{};
                } else if constexpr (std::is_same_v<T, core::compiled::SetBackgroundInstruction>) {
                    auto resolved_owner =
                        resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!resolved_owner)
                        return fault(resolved_owner.error());
                    const core::PresentationOwner owner = *resolved_owner.value_if();
                    const core::DesiredBackgroundOverride desired{owner, value.background};
                    const auto* current = core::stage_feature<core::DesiredBackgroundOverride>(
                        m_state.stage_feature_state(), core::stage_background_key(owner));
                    if (current && *current == desired)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});

                    const core::SessionState source_state = m_state;
                    const auto source_room = m_room_presentation;
                    auto changed = m_state.set_background(m_project, owner, value.background);
                    if (!changed)
                        return fault(changed.error());
                    if (fast_forward && value.skippable)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    if (value.transition == core::compiled::BackgroundTransition::Fade) {
                        auto completion = advance_scene_for_presentation(frame->scene, step,
                                                                         sequential, value.wait);
                        if (!completion) {
                            m_state = source_state;
                            return fault(completion.error());
                        }
                        stage_pending_presentation(
                            PendingBackgroundOperation{std::chrono::milliseconds{value.duration_ms},
                                                       value.skippable, *completion.value_if()},
                            source_state, source_room);
                        return completion.value_if()->has_value()
                                   ? std::optional<core::FlowRunOutcome>{core::FlowBlockedOutcome{
                                         *m_state.blocker()}}
                                   : std::optional<core::FlowRunOutcome>{
                                         core::FlowPresentationBoundaryOutcome{}};
                    }
                    return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                } else if constexpr (std::is_same_v<T, core::compiled::ActorCueInstruction>) {
                    const auto* character = m_world.resolved_configuration(value.character);
                    if (character == nullptr)
                        return fault(execution_error("execution.invalid_actor_character",
                                                     "Actor cue Character is missing"));
                    auto resolved_owner =
                        resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!resolved_owner)
                        return fault(resolved_owner.error());
                    const core::PresentationOwner owner = *resolved_owner.value_if();
                    auto resolved_key = scene_actor_key(*frame, value.owner, owner, value.slot_id);
                    if (!resolved_key)
                        return fault(resolved_key.error());
                    const core::ActorPresentationKey key = *resolved_key.value_if();
                    const auto* current = m_state.actor(key, owner);
                    const bool same_character =
                        current != nullptr && current->character == value.character;
                    const auto profile = value.profile_id ? *value.profile_id
                                         : same_character ? current->profile
                                                          : character->defaults.profile_id;
                    const auto profile_definition =
                        std::ranges::find_if(character->profiles, [&](const auto& candidate) {
                            return candidate.id == profile;
                        });
                    if (profile_definition == character->profiles.end())
                        return fault(execution_error("execution.invalid_actor_profile",
                                                     "Actor cue Profile is missing"));
                    const bool preserve_pose = same_character && current->profile == profile;
                    const auto pose = value.pose_id   ? *value.pose_id
                                      : preserve_pose ? current->pose
                                                      : profile_definition->default_pose_id;
                    const auto expression = value.expression_id ? *value.expression_id
                                            : same_character    ? current->expression
                                                                : character->defaults.expression_id;
                    const auto appearance =
                        value.action == core::compiled::ActorCueAction::Appearance
                            ? value.appearance_id
                        : value.appearance_id ? value.appearance_id
                        : same_character      ? current->appearance
                                              : character->defaults.appearance_id;
                    bool visible = current != nullptr && current->visible;
                    if (value.action == core::compiled::ActorCueAction::Show)
                        visible = true;
                    else if (value.action == core::compiled::ActorCueAction::Hide)
                        visible = false;
                    core::DesiredActorPresentation actor{
                        key,
                        owner,
                        value.character,
                        profile,
                        pose,
                        expression,
                        appearance,
                        current != nullptr ? current->idle : character->defaults.idle_id,
                        {value.position, value.offset, value.scale},
                        visible,
                        true,
                        false,
                        core::compiled::updated_expression_weight(
                            value.expression_id.has_value(), value.expression_weight,
                            same_character ? current->expression_weight : 1.0)};
                    if (current != nullptr && *current == actor)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    if (value.transition == core::compiled::ActorTransition::Slide && current &&
                        (current->character != actor.character ||
                         current->profile != actor.profile || current->pose != actor.pose ||
                         current->expression != actor.expression ||
                         current->expression_weight != actor.expression_weight ||
                         current->appearance != actor.appearance))
                        return fault(execution_error("presentation.actor_slide_semantics_invalid",
                                                     "Actor slide cannot change Character, "
                                                     "Profile, Pose, Expression or Appearance"));
                    const core::SessionState source_state = m_state;
                    const auto source_room = m_room_presentation;
                    auto changed = m_state.set_actor(m_project, std::move(actor));
                    if (!changed)
                        return fault(changed.error());
                    if (fast_forward && value.skippable)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    if (value.transition != core::compiled::ActorTransition::None) {
                        auto completion = advance_scene_for_presentation(frame->scene, step,
                                                                         sequential, value.wait);
                        if (!completion) {
                            m_state = source_state;
                            return fault(completion.error());
                        }
                        stage_pending_presentation(
                            PendingActorOperation{key,
                                                  value.transition ==
                                                          core::compiled::ActorTransition::Fade
                                                      ? core::ActorOperationKind::Fade
                                                      : core::ActorOperationKind::Slide,
                                                  std::chrono::milliseconds{value.duration_ms},
                                                  value.skippable, *completion.value_if()},
                            source_state, source_room);
                        return completion.value_if()->has_value()
                                   ? std::optional<core::FlowRunOutcome>{core::FlowBlockedOutcome{
                                         *m_state.blocker()}}
                                   : std::optional<core::FlowRunOutcome>{
                                         core::FlowPresentationBoundaryOutcome{}};
                    }
                    return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                } else if constexpr (std::is_same_v<T, core::compiled::CallSceneSceneInstruction>) {
                    core::SceneStepSubstate substate =
                        value.autosave_safe_point
                            ? core::SceneStepSubstate{core::SceneAutosavePendingPosition{
                                  step, sequential}}
                            : core::SceneStepSubstate{core::SceneStepReady{}};
                    auto called = m_flow.call_child(
                        value.scene, value.inputs,
                        core::SceneFramePosition{value.autosave_safe_point
                                                     ? std::optional<core::SceneStepId>{step}
                                                     : sequential,
                                                 std::move(substate)});
                    return called ? std::nullopt
                                  : std::optional<core::FlowRunOutcome>{fault(called.error())};
                } else if constexpr (std::is_same_v<
                                         T, core::compiled::StartDetachedSceneInstruction>) {
                    auto queued =
                        m_gateway.request_detached(value.scene, value.inputs, value.owner);
                    if (!queued)
                        return fault(queued.error());
                    if (value.autosave_safe_point)
                        queue_autosave(frame->scene, step);
                    return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                } else if constexpr (std::is_same_v<T,
                                                    core::compiled::CallDialogueSceneInstruction>) {
                    core::SceneStepSubstate substate =
                        value.autosave_safe_point
                            ? core::SceneStepSubstate{core::SceneAutosavePendingPosition{
                                  step, sequential}}
                            : core::SceneStepSubstate{core::SceneStepReady{}};
                    auto called = m_flow.call_child(
                        value.dialogue, value.start_block_id,
                        core::SceneFramePosition{value.autosave_safe_point
                                                     ? std::optional<core::SceneStepId>{step}
                                                     : sequential,
                                                 std::move(substate)});
                    return called ? std::nullopt
                                  : std::optional<core::FlowRunOutcome>{fault(called.error())};
                } else if constexpr (std::is_same_v<
                                         T, core::compiled::ResumeDialogueSceneInstruction>) {
                    auto resumed = m_flow.resume_handed_off_dialogue(
                        core::SceneFramePosition{sequential, core::SceneStepReady{}});
                    if (!resumed)
                        return fault(resumed.error());
                    if (value.autosave_safe_point)
                        m_gateway.request_autosave_safe_point();
                    return core::FlowPresentationBoundaryOutcome{};
                } else if constexpr (std::is_same_v<T, core::compiled::ShowTextInstruction>) {
                    auto text =
                        resolve_causal_text(value.text.source, runtime_locale, value.text.markup);
                    if (!text) {
                        if (const auto* diagnostics = std::get_if<core::Diagnostics>(&text.error()))
                            return fault(*diagnostics);
                        return fault(
                            script_diagnostics(std::get<ScriptInvocationError>(text.error())));
                    }
                    auto* resolved_text = text.value_if();
                    if (resolved_text == nullptr)
                        return fault(execution_error("execution.invalid_text_result",
                                                     "Scene text produced no value"));
                    auto presented = m_state.present_text(
                        m_project, {value.speaker, resolved_text->text, value.text.markup,
                                    resolved_text->localized_message});
                    if (!presented)
                        return fault(presented.error());
                    auto logged = m_state.append_text_log(
                        m_project,
                        {core::TextLogEntryKind::Line, core::SceneTextLogOrigin{frame->scene, step},
                         value.speaker, resolved_text->text, value.text.markup,
                         resolved_text->localized_message});
                    if (!logged)
                        return fault(logged.error());
                    if (fast_forward) {
                        // Skip advances a reached input-waiting text instruction, even
                        // when no separate Continue blocker was created for it.
                        if (m_profile && std::holds_alternative<core::InputWait>(value.wait)) {
                            auto seen = core::resolve_seen_content_id(
                                core::SeenSceneText{frame->scene, step}, !value.seen_tracking,
                                value.seen_key);
                            if (seen)
                                m_profile->credit_seen(std::move(*seen));
                        }
                        if (value.autosave_safe_point)
                            queue_autosave(frame->scene, step);
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    }
                    core::WaitSpec wait = std::visit(
                        [](const auto& item) -> core::WaitSpec { return item; }, value.wait);
                    auto waiting = begin(wait);
                    if (!waiting)
                        return fault(waiting.error());
                    const auto* wait_outcome = waiting.value_if();
                    if (wait_outcome != nullptr &&
                        std::holds_alternative<core::WaitBlocked>(*wait_outcome)) {
                        auto marked = m_flow.mark_scene_wait(
                            frame->scene, step,
                            core::SceneInstructionCompletionPosition{
                                sequential, value.autosave_safe_point, std::nullopt});
                        if (!marked)
                            return fault(marked.error());
                        return core::FlowRunOutcome{core::FlowBlockedOutcome{*m_state.blocker()}};
                    }
                    if (value.autosave_safe_point)
                        queue_autosave(frame->scene, step);
                    return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                } else if constexpr (std::is_same_v<T, core::compiled::AudioFilterInstruction>) {
                    auto owner = resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!owner)
                        return fault(owner.error());
                    auto source_state = m_state;
                    auto changed = m_state.apply_audio_filter_mutation(m_project, *owner.value_if(),
                                                                       value.filter, fast_forward);
                    if (!changed)
                        return fault(changed.error());
                    if (auto advanced =
                            commit(frame->scene, step, {sequential, core::SceneStepReady{}})) {
                        m_state = std::move(source_state);
                        return advanced;
                    }
                    // Detached execution is published only after restoring the foreground stack.
                    if (m_state.m_detached_flow_active ||
                        m_state.desired_audio_filters() == source_state.desired_audio_filters())
                        return std::nullopt;
                    stage_pending_presentation(PendingSpatialCutOperation{},
                                               std::move(source_state), m_room_presentation);
                    return core::FlowPresentationBoundaryOutcome{};
                } else if constexpr (std::is_same_v<T, core::compiled::AudioCueInstruction>) {
                    const bool playing = value.action == core::compiled::AudioAction::Play ||
                                         value.action == core::compiled::AudioAction::FadeIn;
                    const bool desired =
                        value.lifetime == core::compiled::AudioLifetime::DesiredLoop;
                    auto resolved_owner =
                        resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!resolved_owner)
                        return fault(resolved_owner.error());
                    const core::PresentationOwner owner = *resolved_owner.value_if();
                    if (desired) {
                        if (!value.instance_id)
                            return fault(execution_error(
                                "execution.desired_audio_identity_missing",
                                "Desired looping audio requires a stable instance ID"));
                        auto instance = core::DesiredAudioInstanceId::create(*value.instance_id);
                        if (!instance)
                            return fault(
                                execution_error("execution.desired_audio_identity_invalid",
                                                "Desired looping audio instance ID is invalid"));
                        if (!playing) {
                            auto changed =
                                m_state.remove_desired_audio(*instance.value_if(), owner);
                            if (!changed)
                                return fault(changed.error());
                            return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                        }
                        if (!value.asset)
                            return fault(execution_error(
                                "execution.desired_audio_asset_missing",
                                "Desired looping audio playback requires an Audio Asset"));
                        std::optional<core::DesiredAudioReplacementKey> replacement;
                        if (value.replacement_group) {
                            auto key =
                                core::DesiredAudioReplacementKey::create(*value.replacement_group);
                            if (!key)
                                return fault(
                                    execution_error("execution.desired_audio_replacement_invalid",
                                                    "Desired audio replacement group is invalid"));
                            replacement = *key.value_if();
                        }
                        auto changed = m_state.admit_desired_audio(
                            m_project,
                            core::DesiredAudioInstance{
                                *instance.value_if(), owner, value.purpose, value.pause_policy,
                                *value.asset, value.gain, value.pan, value.spatial_binding,
                                value.action == core::compiled::AudioAction::FadeIn
                                    ? std::chrono::milliseconds{value.fade_ms}
                                    : std::chrono::milliseconds{0},
                                std::chrono::milliseconds{value.fade_ms}, std::move(replacement),
                                value.loop_range, value.start_ms},
                            m_room_presentation && !m_room_presentation_dirty
                                ? &m_room_presentation->presentation
                                : nullptr);
                        if (!changed)
                            return fault(changed.error());
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    }

                    if (!playing)
                        return fault(
                            execution_error("execution.one_shot_audio_action_invalid",
                                            "One-shot Scene audio must start a new playback"));
                    if (fast_forward &&
                        value.skip_behavior != core::compiled::AudioSkipBehavior::Play)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    std::optional<core::AudioSpatialSource> spatial;
                    if (value.spatial_binding)
                        spatial.emplace(
                            resolve_audio_spatial_source(owner, *value.spatial_binding));
                    if (spatial && !spatial->origin) {
                        auto missing =
                            execution_error("runtime.audio_spatial_binding_unavailable",
                                            "Audio Spatial Binding target is missing or ambiguous");
                        if (value.causality != core::compiled::AudioCausality::Disposable)
                            return fault(std::move(missing));
                        for (auto& item : missing) {
                            item.severity = core::ErrorSeverity::Warning;
                            m_flow_diagnostics.push_back(std::move(item));
                        }
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    }
                    core::WaitSpec wait = std::visit(
                        [](const auto& item) -> core::WaitSpec { return item; }, value.wait);
                    auto waiting = begin(wait);
                    if (!waiting)
                        return fault(waiting.error());
                    std::optional<core::AudioFlowCompletion> completion;
                    const auto* wait_outcome = waiting.value_if();
                    if (wait_outcome != nullptr &&
                        std::holds_alternative<core::WaitBlocked>(*wait_outcome)) {
                        const auto* blocker =
                            std::get_if<core::AudioFlowBlocker>(&*m_state.blocker());
                        if (blocker == nullptr)
                            return fault(execution_error(
                                "execution.audio_blocker_missing",
                                "Awaited audio cue did not create an audio flow blocker"));
                        completion = core::AudioFlowCompletion{blocker->owner, blocker->handle};
                    }
                    m_pending_audio_operations.push_back(PendingAudioOperation{
                        value.action, value.purpose, value.pause_policy, owner, value.asset,
                        std::chrono::milliseconds{value.fade_ms}, value.gain, value.pan,
                        std::move(spatial), completion,
                        core::AudioOperationTarget{core::NewAudioPlaybackTarget{}}, value.causality,
                        value.synchronized, value.skip_behavior,
                        PendingAudioOperation::SceneSource{frame->frame_id, frame->scene, step},
                        value.start_ms, value.speaker, value.speech_sync, value.duck});
                    if (completion) {
                        auto marked =
                            m_flow.mark_scene_wait(frame->scene, step,
                                                   core::SceneInstructionCompletionPosition{
                                                       sequential, false, std::nullopt});
                        if (!marked)
                            return fault(marked.error());
                        return core::FlowRunOutcome{core::FlowBlockedOutcome{*m_state.blocker()}};
                    }
                    return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                } else if constexpr (std::is_same_v<
                                         T, core::compiled::GameplayEffectBatchSceneInstruction>) {
                    std::vector<core::CommandResultBinding> command_results;
                    auto applied =
                        apply_immediate_gameplay_batch(value.operations, {}, command_results);
                    if (!applied)
                        return fault(applied.error());
                    const auto* applied_count = applied.value_if();
                    if (applied_count == nullptr || *applied_count != value.operations.size())
                        return fault(execution_error(
                            "execution.scene_gameplay_command_not_immediate",
                            "Scene Gameplay Effect Batch admits only immediate Gameplay Commands"));
                    m_room_presentation_dirty = true;
                    return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                } else if constexpr (std::is_same_v<
                                         T,
                                         core::compiled::RuntimeWorldTransactionSceneInstruction>) {
                    const core::SceneId scene_id = frame->scene;
                    core::SessionState staged_state = m_state;
                    RuntimeWorld staged_world(m_project, staged_state);
                    staged_world.bind_drop_move_source(m_world.drop_move_source());
                    RuntimeCommandGateway staged_gateway(m_project, staged_state, staged_world,
                                                         m_gateway.generation());
                    for (const auto& operation : value.operations) {
                        const auto capability = scene_world_operation_capability(operation);
                        if (!m_gameplay_capabilities.can_command(capability))
                            return fault(execution_error(
                                "execution.scene_world_capability_denied",
                                "Scene Runtime World Transaction requires an unavailable gameplay "
                                "capability"));
                        auto changed = apply_scene_world_operation(operation, staged_gateway);
                        if (!changed)
                            return fault(changed.error());
                    }
                    auto impacts = staged_gateway.take_mutation_impacts();
                    m_state = std::move(staged_state);
                    m_gateway.merge_mutation_impacts(impacts);
                    if (impacts.contains(MutationImpact::RoomPresentationInvalidated))
                        m_room_presentation_dirty = true;
                    return commit(scene_id, step, {sequential, core::SceneStepReady{}});
                } else if constexpr (std::is_same_v<
                                         T, core::compiled::DirectedRoomChangeSceneInstruction>) {
                    if (!m_gameplay_capabilities.can_command(RuntimeCapabilityGroup::Room))
                        return fault(execution_error(
                            "execution.scene_room_capability_denied",
                            "Scene Directed Room Change requires the Room gameplay capability"));
                    auto called = m_flow.call_directed_room_change(
                        value.room, core::SceneFramePosition{sequential, core::SceneStepReady{}});
                    if (!called)
                        return fault(called.error());
                    m_room_presentation_dirty = true;
                    return std::nullopt;
                } else if constexpr (std::is_same_v<
                                         T, core::compiled::NavigationAttemptSceneInstruction>) {
                    if (!m_gameplay_capabilities.can_command(RuntimeCapabilityGroup::Room))
                        return fault(execution_error(
                            "execution.scene_room_capability_denied",
                            "Scene Navigation Attempt requires the Room gameplay capability"));
                    if (!m_state.room_visit())
                        return fault(execution_error("execution.navigation_without_room",
                                                     "Navigation Attempt requires a Current Room"));
                    auto called = m_flow.call_navigation(
                        value.room,
                        core::compiled::RoomExitRef{m_state.room_visit()->room, value.exit},
                        core::SceneFramePosition{sequential, core::SceneStepReady{}});
                    if (!called)
                        return fault(called.error());
                    return std::nullopt;
                } else if constexpr (std::is_same_v<
                                         T, core::compiled::CallInteractionSceneInstruction>) {
                    if (!m_gameplay_capabilities.can_command(RuntimeCapabilityGroup::Flow))
                        return fault(execution_error(
                            "execution.scene_flow_capability_denied",
                            "Scene Interaction call requires the Flow gameplay capability"));
                    std::vector<core::InteractionSubjectBinding> bindings;
                    bindings.reserve(value.bindings.size());
                    for (const auto& binding : value.bindings)
                        bindings.push_back({binding.slot, binding.subject});
                    auto called = interact_in_context(
                        value.verb, std::move(bindings),
                        core::SceneFramePosition{sequential, core::SceneStepReady{}});
                    if (!called) {
                        if (const auto* diagnostics =
                                std::get_if<core::Diagnostics>(&called.error()))
                            return fault(*diagnostics);
                        return fault(execution_error("execution.scene_interaction_failed",
                                                     "Scene Interaction call failed"));
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<T, core::compiled::RunLuaSceneInstruction>) {
                    auto invoked = invoke_script(value.source, "scene-run-lua");
                    if (!invoked)
                        return fault(script_diagnostics(invoked.error()));
                    const auto* invocation_outcome = invoked.value_if();
                    if (invocation_outcome != nullptr &&
                        std::holds_alternative<ScriptInvocationSuspended>(*invocation_outcome)) {
                        if (!value.may_yield) {
                            const auto& suspended =
                                std::get<ScriptInvocationSuspended>(*invocation_outcome);
                            (void)cancel_script(suspended.owner, suspended.invocation);
                            return fault(execution_error("execution.scene_yield_forbidden",
                                                         "Scene RunLua instruction may not yield"));
                        }
                        auto marked = m_flow.mark_scene_wait(
                            frame->scene, step,
                            core::SceneInstructionCompletionPosition{
                                sequential, value.autosave_safe_point, std::nullopt});
                        if (!marked)
                            return fault(marked.error());
                        return core::FlowRunOutcome{core::FlowBlockedOutcome{*m_state.blocker()}};
                    }
                    if (value.autosave_safe_point)
                        queue_autosave(frame->scene, step);
                    return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                } else if constexpr (std::is_same_v<T, core::compiled::WaitDurationInstruction>) {
                    if (fast_forward && value.skippable)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    auto waiting = begin(core::WaitSpec{value.wait});
                    if (!waiting)
                        return fault(waiting.error());
                    const auto* wait_outcome = waiting.value_if();
                    if (wait_outcome != nullptr &&
                        std::holds_alternative<core::WaitBlocked>(*wait_outcome)) {
                        auto marked =
                            m_flow.mark_scene_wait(frame->scene, step,
                                                   core::SceneInstructionCompletionPosition{
                                                       sequential, false, std::nullopt});
                        if (!marked)
                            return fault(marked.error());
                        return core::FlowRunOutcome{core::FlowBlockedOutcome{*m_state.blocker()}};
                    }
                    return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                } else if constexpr (std::is_same_v<T, core::compiled::WaitInputInstruction>) {
                    if (fast_forward && value.skippable)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    auto waiting = begin(core::WaitSpec{core::InputWait{}});
                    if (!waiting)
                        return fault(waiting.error());
                    auto marked = m_flow.mark_scene_wait(
                        frame->scene, step,
                        core::SceneInstructionCompletionPosition{sequential, false, std::nullopt});
                    if (!marked)
                        return fault(marked.error());
                    return core::FlowRunOutcome{core::FlowBlockedOutcome{*m_state.blocker()}};
                } else if constexpr (std::is_same_v<T, core::compiled::WaitConditionInstruction>) {
                    if (fast_forward && value.skippable)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    auto condition = evaluate(value.wait_condition);
                    if (!condition) {
                        if (const auto* diagnostics =
                                std::get_if<core::Diagnostics>(&condition.error()))
                            return fault(*diagnostics);
                        return fault(
                            script_diagnostics(std::get<ScriptInvocationError>(condition.error())));
                    }
                    if (const auto* ready = condition.value_if(); ready != nullptr && *ready)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    auto waiting = begin(core::WaitSpec{core::InputWait{}});
                    if (!waiting)
                        return fault(waiting.error());
                    auto marked = m_flow.mark_scene_wait(
                        frame->scene, step,
                        core::SceneInstructionCompletionPosition{
                            sequential, false,
                            core::SceneSemanticWaitTarget{core::SceneConditionWaitTarget{}}});
                    if (!marked)
                        return fault(marked.error());
                    return core::FlowRunOutcome{core::FlowBlockedOutcome{*m_state.blocker()}};
                } else if constexpr (std::is_same_v<T, core::compiled::WaitOperationInstruction>) {
                    const bool active = m_scene_event_presentation_operation_checker &&
                                        m_scene_event_presentation_operation_checker(
                                            frame->frame_id, frame->scene, value.event);
                    if (!active)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    auto waiting = begin(core::WaitSpec{core::InputWait{}});
                    if (!waiting)
                        return fault(waiting.error());
                    auto marked = m_flow.mark_scene_wait(
                        frame->scene, step,
                        core::SceneInstructionCompletionPosition{
                            sequential, false,
                            core::SceneSemanticWaitTarget{
                                core::ScenePresentationOperationWaitTarget{value.event}}});
                    if (!marked)
                        return fault(marked.error());
                    return core::FlowRunOutcome{core::FlowBlockedOutcome{*m_state.blocker()}};
                } else if constexpr (std::is_same_v<T, core::compiled::WaitAudioInstruction>) {
                    const bool pending = std::ranges::any_of(
                        m_pending_audio_operations, [&](const PendingAudioOperation& operation) {
                            return operation.scene_source &&
                                   operation.scene_source->invocation == frame->frame_id &&
                                   operation.scene_source->scene == frame->scene &&
                                   operation.scene_source->event == value.event;
                        });
                    const bool active =
                        pending || (m_scene_event_audio_operation_checker &&
                                    m_scene_event_audio_operation_checker(
                                        frame->frame_id, frame->scene, value.event));
                    if (!active)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    auto waiting = begin(core::WaitSpec{core::InputWait{}});
                    if (!waiting)
                        return fault(waiting.error());
                    auto marked = m_flow.mark_scene_wait(
                        frame->scene, step,
                        core::SceneInstructionCompletionPosition{
                            sequential, false,
                            core::SceneSemanticWaitTarget{
                                core::SceneAudioOperationWaitTarget{value.event}}});
                    if (!marked)
                        return fault(marked.error());
                    return core::FlowRunOutcome{core::FlowBlockedOutcome{*m_state.blocker()}};
                } else if constexpr (std::is_same_v<
                                         T, core::compiled::WaitCompositionSignalInstruction>) {
                    if (fast_forward && value.skippable)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    auto resolved_owner =
                        resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!resolved_owner)
                        return fault(resolved_owner.error());
                    auto waiting = begin(core::WaitSpec{core::InputWait{}});
                    if (!waiting)
                        return fault(waiting.error());
                    auto marked = m_flow.mark_scene_wait(
                        frame->scene, step,
                        core::SceneInstructionCompletionPosition{
                            sequential, false,
                            core::SceneSemanticWaitTarget{core::SceneCompositionSignalWaitTarget{
                                value.owner, value.target, value.signal}}});
                    if (!marked)
                        return fault(marked.error());
                    return core::FlowRunOutcome{core::FlowBlockedOutcome{*m_state.blocker()}};
                } else if constexpr (std::is_same_v<T,
                                                    core::compiled::WaitLayoutSignalInstruction>) {
                    if (fast_forward && value.skippable)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    auto resolved_owner =
                        resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!resolved_owner)
                        return fault(resolved_owner.error());
                    const core::PresentationOwner owner = *resolved_owner.value_if();
                    const core::MountedLayoutPresentationKey key =
                        core::ReservedLayoutMountKey{value.slot};
                    auto mounted = std::ranges::find_if(
                        m_state.mounted_layouts(), [&](const core::DesiredMountedLayout& item) {
                            return item.owner == owner && item.key == key;
                        });
                    if (mounted == m_state.mounted_layouts().end() || !mounted->occurrence)
                        return fault(execution_error(
                            "execution.scene_layout_signal_mount_missing",
                            "Scene Layout Signal wait requires a live mounted Layout occurrence"));
                    if (std::ranges::find(mounted->connected_signals, value.signal) ==
                        mounted->connected_signals.end()) {
                        auto connected = *mounted;
                        connected.connected_signals.push_back(value.signal);
                        auto updated =
                            m_state.upsert_mounted_layout(m_project, std::move(connected));
                        if (!updated)
                            return fault(updated.error());
                        mounted = std::ranges::find_if(
                            m_state.mounted_layouts(), [&](const core::DesiredMountedLayout& item) {
                                return item.owner == owner && item.key == key;
                            });
                        if (mounted == m_state.mounted_layouts().end() || !mounted->occurrence)
                            return fault(execution_error(
                                "execution.scene_layout_signal_mount_missing",
                                "Scene Layout Signal wait lost its mounted Layout occurrence"));
                    }
                    auto waiting = begin(core::WaitSpec{core::InputWait{}});
                    if (!waiting)
                        return fault(waiting.error());
                    auto marked = m_flow.mark_scene_wait(
                        frame->scene, step,
                        core::SceneInstructionCompletionPosition{
                            sequential, false,
                            core::SceneSemanticWaitTarget{core::SceneLayoutSignalWaitTarget{
                                value.owner, value.slot, mounted->occurrence->number(),
                                value.signal}}});
                    if (!marked)
                        return fault(marked.error());
                    return core::FlowRunOutcome{core::FlowBlockedOutcome{*m_state.blocker()}};
                } else if constexpr (std::is_same_v<T,
                                                    core::compiled::ConditionalBranchInstruction>) {
                    for (const auto& branch : value.branches) {
                        auto condition = evaluate(branch.condition);
                        if (!condition) {
                            if (const auto* diagnostics =
                                    std::get_if<core::Diagnostics>(&condition.error()))
                                return fault(*diagnostics);
                            return fault(script_diagnostics(
                                std::get<ScriptInvocationError>(condition.error())));
                        }
                        const auto* condition_value = condition.value_if();
                        if (condition_value == nullptr)
                            return fault(execution_error("execution.invalid_condition_result",
                                                         "Scene branch produced no value"));
                        if (*condition_value)
                            return commit(frame->scene, step,
                                          {branch.target_instruction_id, core::SceneStepReady{}});
                    }
                    return commit(frame->scene, step,
                                  {value.fallback_instruction_id, core::SceneStepReady{}});
                } else if constexpr (std::is_same_v<T, core::compiled::ChoiceSceneInstruction>) {
                    core::SceneChoiceState state{
                        frame->scene, step, std::nullopt, {}, std::nullopt};
                    if (value.prompt) {
                        auto prompt = resolve_causal_text(value.prompt->source, runtime_locale,
                                                          value.prompt->markup);
                        if (!prompt) {
                            if (const auto* diagnostics =
                                    std::get_if<core::Diagnostics>(&prompt.error()))
                                return fault(*diagnostics);
                            return fault(script_diagnostics(
                                std::get<ScriptInvocationError>(prompt.error())));
                        }
                        auto* prompt_value = prompt.value_if();
                        if (prompt_value == nullptr)
                            return fault(execution_error("execution.invalid_text_result",
                                                         "Scene choice prompt produced no value"));
                        state.prompt = std::move(prompt_value->text);
                        state.localized_prompt = std::move(prompt_value->localized_message);
                    }
                    for (const auto& option : value.options) {
                        bool enabled = true;
                        if (option.condition) {
                            auto condition = evaluate(*option.condition);
                            if (!condition) {
                                if (const auto* diagnostics =
                                        std::get_if<core::Diagnostics>(&condition.error()))
                                    return fault(*diagnostics);
                                return fault(script_diagnostics(
                                    std::get<ScriptInvocationError>(condition.error())));
                            }
                            const auto* condition_value = condition.value_if();
                            if (condition_value == nullptr)
                                return fault(
                                    execution_error("execution.invalid_condition_result",
                                                    "Scene choice condition produced no value"));
                            enabled = *condition_value;
                        }
                        auto label = resolve_causal_text(option.label.source, runtime_locale,
                                                         option.label.markup);
                        if (!label) {
                            if (const auto* diagnostics =
                                    std::get_if<core::Diagnostics>(&label.error()))
                                return fault(*diagnostics);
                            return fault(
                                script_diagnostics(std::get<ScriptInvocationError>(label.error())));
                        }
                        auto* label_value = label.value_if();
                        if (label_value == nullptr)
                            return fault(execution_error("execution.invalid_text_result",
                                                         "Scene choice label produced no value"));
                        state.options.push_back({option.id, std::move(label_value->text), enabled,
                                                 std::move(label_value->localized_message)});
                    }
                    auto waiting = begin(core::WaitSpec{core::InputWait{}});
                    if (!waiting)
                        return fault(waiting.error());
                    auto presented = m_state.present_choice(m_project, std::move(state));
                    if (!presented)
                        return fault(presented.error());
                    auto marked = m_flow.mark_scene_wait(frame->scene, step,
                                                         core::SceneChoiceSelectionPosition{});
                    if (!marked)
                        return fault(marked.error());
                    return core::FlowBlockedOutcome{*m_state.blocker()};
                } else if constexpr (std::is_same_v<T, core::compiled::MountStageInstruction> ||
                                     std::is_same_v<T, core::compiled::UnmountStageInstruction>) {
                    auto owner = resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!owner)
                        return fault(owner.error());
                    const auto source_state = m_state;
                    const auto source_room = m_room_presentation;
                    auto changed = [&]() {
                        if constexpr (std::is_same_v<T, core::compiled::MountStageInstruction>) {
                            const auto& mount = value.mount;
                            return m_state.upsert_mounted_stage(m_project,
                                                                {{*owner.value_if(), mount.slot},
                                                                 mount.stage,
                                                                 mount.order,
                                                                 mount.bounds,
                                                                 mount.visible,
                                                                 mount.admits_input,
                                                                 mount.during_modal_activity});
                        } else {
                            return m_state.remove_mounted_stage({*owner.value_if(), value.slot});
                        }
                    }();
                    if (!changed)
                        return fault(changed.error());
                    if (auto advanced =
                            commit(frame->scene, step, {sequential, core::SceneStepReady{}})) {
                        m_state = source_state;
                        return advanced;
                    }
                    if (m_state.desired_mounted_stages() == source_state.desired_mounted_stages())
                        return std::nullopt;
                    stage_pending_presentation(PendingSpatialCutOperation{}, source_state,
                                               source_room);
                    return core::FlowPresentationBoundaryOutcome{};
                } else if constexpr (std::is_same_v<T, core::compiled::SetLayoutInstruction>) {
                    auto resolved_owner =
                        resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!resolved_owner)
                        return fault(resolved_owner.error());
                    const core::PresentationOwner owner = *resolved_owner.value_if();
                    const core::MountedLayoutPresentationKey key =
                        core::ReservedLayoutMountKey{value.slot};
                    const core::SessionState source_state = m_state;
                    const auto source_room = m_room_presentation;
                    core::Result<void, core::Diagnostics> changed =
                        core::Result<void, core::Diagnostics>::success();
                    if (value.action == core::compiled::LayoutAction::Hide) {
                        changed = m_state.clear_layout(owner, value.slot);
                    } else if (value.layout) {
                        std::vector<core::LayoutFeedBinding> feed_bindings;
                        feed_bindings.reserve(value.feeds.size());
                        for (const auto& binding : value.feeds) {
                            if (const auto* continuous =
                                    std::get_if<core::compiled::SetLayoutFeedContinuousMount>(
                                        &binding.mount)) {
                                feed_bindings.push_back(core::LayoutFeedBinding{
                                    binding.port,
                                    core::continuous_stage_mount_key(continuous->stage),
                                    binding.surface});
                            } else {
                                const auto& slot =
                                    std::get<core::compiled::SetLayoutFeedMountSlot>(binding.mount);
                                auto mount_owner =
                                    resolve_scene_presentation_owner(m_state, *frame, slot.owner);
                                if (!mount_owner) {
                                    changed = core::Result<void, core::Diagnostics>::failure(
                                        mount_owner.error());
                                    break;
                                }
                                const auto* spatial = m_project.spatial();
                                const auto mount_key =
                                    spatial
                                        ? core::normalize_room_stage_mount(
                                              *spatial, *mount_owner.value_if(), slot.slot)
                                        : core::StageMountKey{*mount_owner.value_if(), slot.slot};
                                feed_bindings.push_back(core::LayoutFeedBinding{
                                    binding.port, mount_key, binding.surface});
                            }
                        }
                        if (changed)
                            changed = m_state.set_layout(
                                m_project, owner, value.slot, *value.layout, value.scale_overrides,
                                value.during_modal_activity, std::move(feed_bindings));
                    } else {
                        changed = core::Result<void, core::Diagnostics>::failure(
                            execution_error("execution.invalid_scene_layout",
                                            "Scene layout action requires a Layout"));
                    }
                    if (!changed)
                        return fault(changed.error());
                    if (m_state.mounted_layouts() == source_state.mounted_layouts())
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    if (fast_forward && value.skippable)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    if (value.transition == core::compiled::LayoutTransition::Fade) {
                        auto completion = advance_scene_for_presentation(frame->scene, step,
                                                                         sequential, value.wait);
                        if (!completion) {
                            m_state = source_state;
                            return fault(completion.error());
                        }
                        stage_pending_presentation(
                            PendingLayoutOperation{key, owner,
                                                   std::chrono::milliseconds{value.duration_ms},
                                                   value.skippable, *completion.value_if()},
                            source_state, source_room);
                        return completion.value_if()->has_value()
                                   ? std::optional<core::FlowRunOutcome>{core::FlowBlockedOutcome{
                                         *m_state.blocker()}}
                                   : std::optional<core::FlowRunOutcome>{
                                         core::FlowPresentationBoundaryOutcome{}};
                    }
                    return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                } else if constexpr (std::is_same_v<T,
                                                    core::compiled::MaterialParameterInstruction>) {
                    auto resolved_owner =
                        resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!resolved_owner)
                        return fault(resolved_owner.error());
                    const core::PresentationOwner owner = *resolved_owner.value_if();
                    const auto occurrence = std::visit(
                        [&](const auto& target)
                            -> core::Result<core::MaterialParameterTarget, core::Diagnostics> {
                            using Target = std::decay_t<decltype(target)>;
                            if constexpr (std::is_same_v<Target,
                                                         core::compiled::
                                                             BackgroundMaterialInstructionTarget>) {
                                return core::Result<
                                    core::MaterialParameterTarget,
                                    core::Diagnostics>::success(core::stage_background_material());
                            } else if constexpr (std::is_same_v<
                                                     Target, core::compiled::
                                                                 ActorMaterialInstructionTarget>) {
                                auto key = scene_actor_key(*frame, value.owner, owner, target.slot);
                                return key ? core::Result<core::MaterialParameterTarget,
                                                          core::Diagnostics>::
                                                 success(core::stage_actor_material(*key.value_if(),
                                                                                    target.layer))
                                           : core::Result<core::MaterialParameterTarget,
                                                          core::Diagnostics>::failure(key.error());
                            } else if constexpr (std::is_same_v<
                                                     Target, core::compiled::
                                                                 LayoutMaterialInstructionTarget>) {
                                return core::Result<
                                    core::MaterialParameterTarget,
                                    core::Diagnostics>::success(core::LayoutMaterialOccurrence{
                                    core::MountedLayoutPresentationKey{
                                        core::ReservedLayoutMountKey{target.slot}},
                                    value.material});
                            } else {
                                return core::Result<
                                    core::MaterialParameterTarget,
                                    core::Diagnostics>::success(core::PostprocessMaterialOccurrence{
                                    target.instance});
                            }
                        },
                        value.target);
                    if (!occurrence)
                        return fault(occurrence.error());
                    const auto clock = value.clock == core::compiled::MaterialClock::Gameplay
                                           ? core::MaterialClockPolicy::Gameplay
                                           : core::MaterialClockPolicy::UnscaledPresentation;
                    const auto* current = m_state.material_parameter(
                        *occurrence.value_if(), owner, value.material, value.parameter);
                    if (current && current->binding)
                        return fault(
                            execution_error("execution.material_parameter_binding_authoritative",
                                            "A bound Material Parameter must be unbound before "
                                            "direct assignment or transition"));
                    if (current && current->value == std::optional{value.value} &&
                        current->clock == clock)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});

                    const core::SessionState source_state = m_state;
                    const auto source_room = m_room_presentation;
                    std::optional<core::compiled::MaterialParameterValue> source_value;
                    if (current) {
                        source_value = current->value;
                    } else if (const auto* postprocess =
                                   std::get_if<core::PostprocessMaterialOccurrence>(
                                       occurrence.value_if())) {
                        const auto effect = std::ranges::find_if(
                            m_state.postprocess_effects(), [&](const auto& candidate) {
                                return candidate.instance == postprocess->instance &&
                                       candidate.owner == owner &&
                                       candidate.material == value.material;
                            });
                        if (effect != m_state.postprocess_effects().end()) {
                            const auto parameter = std::ranges::find_if(
                                effect->material_parameters, [&](const auto& candidate) {
                                    return candidate.name == value.parameter;
                                });
                            if (parameter != effect->material_parameters.end()) {
                                if (const auto* literal = std::get_if<
                                        core::compiled::MaterialApplicationLiteralSource>(
                                        &parameter->source))
                                    source_value = literal->value;
                            }
                        }
                    }
                    auto changed = m_state.upsert_material_parameter(
                        m_project, core::DesiredMaterialParameter{
                                       owner, *occurrence.value_if(), value.material,
                                       value.parameter, value.value, std::nullopt, clock});
                    if (!changed)
                        return fault(changed.error());
                    if (value.transition == core::compiled::MaterialParameterTransition::Tween) {
                        if (!source_value) {
                            m_state = source_state;
                            return fault(execution_error(
                                "execution.material_parameter_transition_source_missing",
                                "A finite Material Parameter transition requires an existing "
                                "occurrence-local source value"));
                        }
                        if (fast_forward && value.skippable)
                            return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                        auto completion = advance_scene_for_presentation(frame->scene, step,
                                                                         sequential, value.wait);
                        if (!completion) {
                            m_state = source_state;
                            return fault(completion.error());
                        }
                        const auto easing =
                            value.easing == core::compiled::MaterialEasing::Linear
                                ? core::PresentationEasing::Linear
                            : value.easing == core::compiled::MaterialEasing::EaseIn
                                ? core::PresentationEasing::EaseIn
                            : value.easing == core::compiled::MaterialEasing::EaseOut
                                ? core::PresentationEasing::EaseOut
                                : core::PresentationEasing::EaseInOut;
                        stage_pending_presentation(
                            PendingMaterialParameterOperation{
                                core::MaterialParameterOperationTarget{
                                    owner, *occurrence.value_if(), value.material, value.parameter},
                                std::move(*source_value), value.value,
                                std::chrono::milliseconds{value.duration_ms}, value.skippable,
                                clock, easing, *completion.value_if()},
                            source_state, source_room);
                        return completion.value_if()->has_value()
                                   ? std::optional<core::FlowRunOutcome>{core::FlowBlockedOutcome{
                                         *m_state.blocker()}}
                                   : std::optional<core::FlowRunOutcome>{
                                         core::FlowPresentationBoundaryOutcome{}};
                    }
                    return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                } else if constexpr (std::is_same_v<T,
                                                    core::compiled::PostprocessEffectInstruction>) {
                    auto resolved_owner =
                        resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!resolved_owner)
                        return fault(resolved_owner.error());
                    const core::PresentationOwner owner = *resolved_owner.value_if();
                    if (value.action == core::compiled::PostprocessEffectAction::Remove) {
                        auto removed = m_state.remove_postprocess_effect(value.instance, owner);
                        if (!removed)
                            return fault(removed.error());
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    }
                    if (!value.material)
                        return fault(
                            execution_error("execution.postprocess_material_missing",
                                            "Postprocess Effect upsert requires a Material"));
                    const core::SessionState source_state = m_state;
                    auto changed = m_state.upsert_postprocess_effect(
                        m_project,
                        core::DesiredPostprocessEffect{
                            value.instance, owner, *value.material, value.scope, value.order,
                            value.clock == core::compiled::MaterialClock::Gameplay
                                ? core::MaterialClockPolicy::Gameplay
                                : core::MaterialClockPolicy::UnscaledPresentation,
                            value.material_parameters, value.material_textures, true});
                    if (!changed) {
                        m_state = source_state;
                        return fault(changed.error());
                    }
                    return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                } else if constexpr (std::is_same_v<
                                         T, core::compiled::SetCompositionInputsInstruction>) {
                    auto owner = resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!owner)
                        return fault(owner.error());
                    const auto* spatial = m_project.spatial();
                    const auto mount =
                        spatial ? core::normalize_room_stage_mount(*spatial, *owner.value_if(),
                                                                   value.target.slot)
                                : core::StageMountKey{*owner.value_if(), value.target.slot};
                    if (enclosing_isolated_scene(m_project, m_state) &&
                        std::holds_alternative<core::ContinuousStagePresentationOwner>(mount.owner))
                        return fault(execution_error(
                            "execution.scene_continuous_stage_isolated",
                            "An isolated Scene cannot mutate the Current Room's continuous Stage"));
                    const core::StageNodeKey key{mount, value.target.address};
                    core::CompositionInputs current;
                    const auto& previous = m_state.stage_composition_inputs();
                    if (auto it = previous.find(key); it != previous.end())
                        current = it->second;
                    const CompositionInputChange change{
                        value.set, {value.clear.begin(), value.clear.end()}, value.reset_all};
                    PreparedCompositionInputChange prepared;
                    if (value.duration_ms != 0 && !(fast_forward && value.skippable)) {
                        const auto physical = resolve_model_playback_mount(
                            m_project, m_state, *owner.value_if(), value.target.slot);
                        if (!spatial || !physical)
                            return fault(
                                execution_error("composition.invalid_desired_target",
                                                "Composition Input easing target is unavailable."));
                        auto eased = prepare_composition_input_change(
                            *spatial,
                            core::property_bound_stage(m_project, m_state, key.mount,
                                                       physical->stage),
                            physical->stage, key, std::move(current), change);
                        if (!eased)
                            return fault(eased.error());
                        prepared = std::move(eased).value();
                    } else {
                        prepared.saved = merge_composition_inputs(std::move(current), change);
                    }
                    const core::SessionState source_state = m_state;
                    const auto source_room = m_room_presentation;
                    auto changed = commit_composition_input_change(m_project, m_state, key, change,
                                                                   std::move(prepared));
                    if (!changed)
                        return fault(changed.error());
                    auto easing = std::move(changed).value();
                    if (!easing.inputs.empty()) {
                        auto completion = advance_scene_for_presentation(frame->scene, step,
                                                                         sequential, value.wait);
                        if (!completion) {
                            m_state = source_state;
                            return fault(completion.error());
                        }
                        stage_pending_presentation(
                            PendingCompositionInputOperation{
                                core::StageNodeOperationTarget{key.address, key.mount},
                                std::move(easing), std::chrono::milliseconds{value.duration_ms},
                                value.skippable, value.clock, value.easing, *completion.value_if()},
                            source_state, source_room);
                        return completion.value_if()->has_value()
                                   ? std::optional<core::FlowRunOutcome>{core::FlowBlockedOutcome{
                                         *m_state.blocker()}}
                                   : std::optional<core::FlowRunOutcome>{
                                         core::FlowPresentationBoundaryOutcome{}};
                    }
                    if (auto advanced =
                            commit(frame->scene, step, {sequential, core::SceneStepReady{}})) {
                        m_state = source_state;
                        return advanced;
                    }
                    stage_pending_presentation(PendingSpatialCutOperation{}, source_state,
                                               source_room);
                    return core::FlowPresentationBoundaryOutcome{};
                } else if constexpr (std::is_same_v<T,
                                                    core::compiled::SetStageTransformInstruction> ||
                                     std::is_same_v<T, core::compiled::SetStageCameraInstruction>) {
                    const core::SessionState source_state = m_state;
                    const auto source_room = m_room_presentation;
                    auto applied = apply_stage_command(
                        core::ScenePresentationOwner{frame->frame_id, frame->scene}, value.command,
                        fast_forward);
                    if (!applied)
                        return fault(applied.error());
                    if (applied.value_if()->easing) {
                        auto completion = advance_scene_for_presentation(
                            frame->scene, step, sequential, value.command.wait);
                        if (!completion) {
                            m_state = source_state;
                            return fault(completion.error());
                        }
                        const bool waits = completion.value_if()->has_value();
                        stage_pending_presentation(
                            std::move(*applied.value_if()).operation(*completion.value_if()),
                            source_state, source_room);
                        return waits ? std::optional<core::FlowRunOutcome>{core::FlowBlockedOutcome{
                                           *m_state.blocker()}}
                                     : std::optional<core::FlowRunOutcome>{
                                           core::FlowPresentationBoundaryOutcome{}};
                    }
                    if (auto advanced =
                            commit(frame->scene, step, {sequential, core::SceneStepReady{}})) {
                        m_state = source_state;
                        return advanced;
                    }
                    if (!applied.value_if()->publishes)
                        return std::nullopt;
                    stage_pending_presentation(PendingSpatialCutOperation{}, source_state,
                                               source_room);
                    return core::FlowPresentationBoundaryOutcome{};
                } else if constexpr (std::is_same_v<T, core::compiled::PlayVideoInstruction>) {
                    auto resolved_owner =
                        resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!resolved_owner)
                        return fault(resolved_owner.error());
                    const auto* asset = m_project.find_asset(value.video);
                    if (!asset || asset->kind != core::compiled::AssetKind::Video) {
                        m_flow_diagnostics.push_back(
                            core::Diagnostic{.code = "presentation.cinematic_playback_failed",
                                             .message = "Play Video Asset '" + value.video.text() +
                                                        "' is unavailable.",
                                             .severity = core::ErrorSeverity::Warning});
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    }
                    std::optional<std::uint64_t> duration_ms;
                    if (m_video_duration_lookup) {
                        duration_ms = m_video_duration_lookup(value.video, runtime_locale);
                        if (!duration_ms || *duration_ms == 0) {
                            m_flow_diagnostics.push_back(core::Diagnostic{
                                .code = "presentation.cinematic_playback_failed",
                                .message = "Prepared cinematic video '" + value.video.text() +
                                           "' is unavailable or has zero duration.",
                                .severity = core::ErrorSeverity::Warning});
                            return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                        }
                    } else {
                        // Headless semantic test fallback when no prepared-media catalog is bound.
                        duration_ms = 1000;
                    }
                    const core::SessionState source_state = m_state;
                    const auto source_room = m_room_presentation;
                    const core::PresentationInstructionWait wait =
                        value.wait_for_completion
                            ? core::PresentationInstructionWait{core::PresentationCompletionWait{}}
                            : core::PresentationInstructionWait{core::ImmediateWait{}};
                    auto completion =
                        advance_scene_for_presentation(frame->scene, step, sequential, wait);
                    if (!completion) {
                        m_state = source_state;
                        return fault(completion.error());
                    }
                    const bool previously_viewed =
                        m_profile &&
                        m_profile->state().seen().contains(core::SeenVideoAsset{value.video});
                    const bool skippable = core::cinematic_skip_permitted(
                        value.presentation.skip_policy, value.presentation.allow_player_controls,
                        previously_viewed);
                    stage_pending_presentation(
                        PendingPlayVideoOperation{
                            *resolved_owner.value_if(), value.video,
                            std::chrono::milliseconds{static_cast<std::int64_t>(*duration_ms)},
                            value.audio_source, value.audio_asset, value.volume, value.muted,
                            value.background_audio_mix, value.presentation, *completion.value_if(),
                            std::nullopt, skippable},
                        source_state, source_room);
                    return completion.value_if()->has_value()
                               ? std::optional<core::FlowRunOutcome>{core::FlowBlockedOutcome{
                                     *m_state.blocker()}}
                               : std::optional<core::FlowRunOutcome>{
                                     core::FlowPresentationBoundaryOutcome{}};
                } else if constexpr (std::is_same_v<
                                         T, core::compiled::InjectStageImpulseInstruction>) {
                    if (fast_forward)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    auto owner = resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!owner)
                        return fault(owner.error());
                    const auto mount = resolve_model_playback_mount(
                        m_project, m_state, *owner.value_if(), value.target.slot);
                    if (!mount)
                        return fault(execution_error("spatial.invalid_impulse_target",
                                                     "Target Stage mount is unavailable."));
                    if (enclosing_isolated_scene(m_project, m_state) &&
                        std::holds_alternative<core::ContinuousStagePresentationOwner>(
                            mount->key.owner))
                        return fault(execution_error(
                            "execution.scene_continuous_stage_isolated",
                            "An isolated Scene cannot inject a Room Stage impulse"));
                    if (auto advanced =
                            commit(frame->scene, step, {sequential, core::SceneStepReady{}}))
                        return advanced;
                    m_gateway.inject_stage_impulse({mount->key, value.target.address},
                                                   value.impulse);
                    return std::nullopt;
                } else if constexpr (std::is_same_v<
                                         T, core::compiled::TriggerParticleBurstInstruction>) {
                    // Disposable burst cues are suppressed during Semantic Skip.
                    if (fast_forward)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    auto owner = resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!owner)
                        return fault(owner.error());
                    const auto mount = resolve_model_playback_mount(
                        m_project, m_state, *owner.value_if(), value.target.slot);
                    if (!mount)
                        return fault(execution_error("spatial.invalid_particle_burst",
                                                     "Target Stage mount is unavailable."));
                    if (enclosing_isolated_scene(m_project, m_state) &&
                        std::holds_alternative<core::ContinuousStagePresentationOwner>(
                            mount->key.owner))
                        return fault(execution_error(
                            "execution.scene_continuous_stage_isolated",
                            "An isolated Scene cannot burst a Room Stage Particle Emitter"));
                    const core::StageNodeKey key{mount->key, value.target.address};
                    if (auto valid = m_state.validate_particle_burst(m_project, key, value.count);
                        !valid)
                        return fault(valid.error());
                    if (auto advanced =
                            commit(frame->scene, step, {sequential, core::SceneStepReady{}}))
                        return advanced;
                    m_gateway.trigger_particle_burst(key, value.count);
                    return std::nullopt;
                } else if constexpr (std::is_same_v<T, core::compiled::SetStageLightInstruction> ||
                                     std::is_same_v<
                                         T, core::compiled::SetStageParametersInstruction> ||
                                     std::is_same_v<T, core::compiled::SetStageAudioInstruction> ||
                                     std::is_same_v<
                                         T, core::compiled::SetParticleEmittingInstruction>) {
                    constexpr bool light =
                        std::is_same_v<T, core::compiled::SetStageLightInstruction>;
                    constexpr bool audio =
                        std::is_same_v<T, core::compiled::SetStageAudioInstruction>;
                    constexpr bool particle =
                        std::is_same_v<T, core::compiled::SetParticleEmittingInstruction>;
                    auto owner = resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!owner)
                        return fault(owner.error());
                    const auto mount = resolve_model_playback_mount(
                        m_project, m_state, *owner.value_if(), value.target.slot);
                    if (!mount)
                        return fault(execution_error(light   ? "spatial.invalid_light_target"
                                                     : audio ? "spatial.invalid_audio_target"
                                                     : particle
                                                         ? "spatial.invalid_particle_emitting"
                                                         : "spatial.invalid_parameter_target",
                                                     "Target Stage mount is unavailable."));
                    if (enclosing_isolated_scene(m_project, m_state) &&
                        std::holds_alternative<core::ContinuousStagePresentationOwner>(
                            mount->key.owner))
                        return fault(execution_error(
                            "execution.scene_continuous_stage_isolated",
                            "An isolated Scene cannot mutate the Current Room's continuous Stage"));
                    const core::SessionState source_state = m_state;
                    const auto source_room = m_room_presentation;
                    const core::StageNodeKey key{mount->key, value.target.address};
                    auto changed = [&] {
                        if constexpr (light)
                            return m_state.set_stage_node_light(m_project, key, value.patch);
                        else if constexpr (audio)
                            return m_state.set_stage_node_audio(m_project, key, value.write);
                        else if constexpr (particle)
                            return m_state.set_stage_node_particle_emitting(m_project, key,
                                                                            value.emitting);
                        else
                            return m_state.set_stage_node_parameters(m_project, key, value.patch);
                    }();
                    if (!changed)
                        return fault(changed.error());
                    if (auto advanced =
                            commit(frame->scene, step, {sequential, core::SceneStepReady{}})) {
                        m_state = source_state;
                        return advanced;
                    }
                    if (source_state.stage_light_state() == m_state.stage_light_state() &&
                        source_state.stage_parameter_state() == m_state.stage_parameter_state() &&
                        source_state.stage_audio_state() == m_state.stage_audio_state() &&
                        source_state.stage_particle_emitting_state() ==
                            m_state.stage_particle_emitting_state() &&
                        source_state.stage_audio_triggers() == m_state.stage_audio_triggers())
                        return std::nullopt;
                    stage_pending_presentation(PendingSpatialCutOperation{}, source_state,
                                               source_room);
                    return core::FlowPresentationBoundaryOutcome{};
                } else if constexpr (std::is_same_v<T, core::compiled::StagePlaybackInstruction>) {
                    auto owner = resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!owner)
                        return fault(owner.error());
                    const auto cursor = std::pair{frame->frame_id, step};
                    if (value.wait) {
                        auto valid_wait = m_gateway.validate_stage_playback_wait(
                            *owner.value_if(), value.target, nullptr, &value.command, *value.wait);
                        if (!valid_wait && !valid_wait.error().empty() &&
                            valid_wait.error().front().code == "playback.unpublished" &&
                            m_playback_publication_retry != cursor) {
                            m_playback_publication_retry = cursor;
                            return core::FlowPresentationBoundaryOutcome{};
                        }
                        if (!valid_wait) {
                            m_playback_publication_retry.reset();
                            return fault(valid_wait.error());
                        }
                    }
                    auto applied = m_gateway.stage_playback(*owner.value_if(), value.target,
                                                            nullptr, &value.command);
                    // A Scene can reach its first command before its Stage has been published.
                    // Yield once at this cursor so a genuinely missing target still faults.
                    if (!applied && !applied.error().empty() &&
                        applied.error().front().code == "playback.unpublished" &&
                        m_playback_publication_retry != cursor) {
                        m_playback_publication_retry = cursor;
                        return core::FlowPresentationBoundaryOutcome{};
                    }
                    m_playback_publication_retry.reset();
                    if (!applied)
                        return fault(applied.error());
                    if (value.wait && !(fast_forward && value.wait->skippable)) {
                        auto completion = advance_scene_for_presentation(
                            frame->scene, step, sequential, core::PresentationCompletionWait{});
                        if (!completion)
                            return fault(completion.error());
                        if (!completion.value_if() || !completion.value_if()->has_value())
                            return std::nullopt;
                        const auto flow_completion = completion.value_if()->value();
                        auto registered = m_gateway.register_stage_playback_wait(
                            *owner.value_if(), value.target, applied.value().identity.get(),
                            *value.wait, flow_completion);
                        if (!registered) {
                            (void)m_flow.cancel_blocker(flow_completion.owner,
                                                        flow_completion.blocker);
                            return fault(registered.error());
                        }
                        if (!registered.value()) {
                            auto completed =
                                complete(flow_completion.owner,
                                         core::AnyFlowBlockerHandle{flow_completion.blocker});
                            if (!completed)
                                return fault(completed.error());
                            return std::nullopt;
                        }
                        return core::FlowRunOutcome{core::FlowBlockedOutcome{*m_state.blocker()}};
                    }
                    return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                } else if constexpr (std::is_same_v<T, core::compiled::VideoPlaybackInstruction>) {
                    const auto cursor = std::pair{frame->frame_id, step};
                    auto operation = m_gateway.scene_video_event_operation(
                        value.event, frame->frame_id, frame->scene);
                    if (!operation)
                        return fault(operation.error());
                    const auto op_id = *operation.value_if();
                    const auto* stage_cmd = std::get_if<StageMotionControl>(&value.command);
                    if (value.wait) {
                        auto valid_wait = m_gateway.validate_cinematic_playback_wait(
                            op_id, nullptr, stage_cmd, *value.wait);
                        if (!valid_wait && !valid_wait.error().empty() &&
                            valid_wait.error().front().code == "playback.unpublished" &&
                            m_playback_publication_retry != cursor) {
                            m_playback_publication_retry = cursor;
                            return core::FlowPresentationBoundaryOutcome{};
                        }
                        if (!valid_wait) {
                            m_playback_publication_retry.reset();
                            return fault(valid_wait.error());
                        }
                    }
                    core::Result<core::CinematicPlaybackStatus, core::Diagnostics> applied =
                        std::visit(
                            [&](const auto& cmd)
                                -> core::Result<core::CinematicPlaybackStatus, core::Diagnostics> {
                                using C = std::decay_t<decltype(cmd)>;
                                if constexpr (std::is_same_v<C, StageMotionControl>) {
                                    return m_gateway.cinematic_playback(
                                        core::CinematicPlaybackFilter{.operation = op_id}, nullptr,
                                        &cmd);
                                } else if constexpr (std::is_same_v<C, CinematicVolumeControl>) {
                                    return m_gateway.cinematic_audio_control(
                                        op_id, nullptr, static_cast<float>(cmd.volume),
                                        std::nullopt);
                                } else {
                                    return m_gateway.cinematic_audio_control(
                                        op_id, nullptr, std::nullopt, cmd.muted);
                                }
                            },
                            value.command);
                    if (!applied && !applied.error().empty() &&
                        applied.error().front().code == "playback.unpublished" &&
                        m_playback_publication_retry != cursor) {
                        m_playback_publication_retry = cursor;
                        return core::FlowPresentationBoundaryOutcome{};
                    }
                    m_playback_publication_retry.reset();
                    if (!applied)
                        return fault(applied.error());
                    if (value.wait && !(fast_forward && value.wait->skippable)) {
                        auto completion = advance_scene_for_presentation(
                            frame->scene, step, sequential, core::PresentationCompletionWait{});
                        if (!completion)
                            return fault(completion.error());
                        if (!completion.value_if() || !completion.value_if()->has_value())
                            return std::nullopt;
                        const auto flow_completion = completion.value_if()->value();
                        auto registered = m_gateway.register_cinematic_playback_wait(
                            op_id, applied.value().position.identity.get(), *value.wait,
                            flow_completion);
                        if (!registered) {
                            (void)m_flow.cancel_blocker(flow_completion.owner,
                                                        flow_completion.blocker);
                            return fault(registered.error());
                        }
                        if (!registered.value()) {
                            auto completed =
                                complete(flow_completion.owner,
                                         core::AnyFlowBlockerHandle{flow_completion.blocker});
                            if (!completed)
                                return fault(completed.error());
                            return std::nullopt;
                        }
                        return core::FlowRunOutcome{core::FlowBlockedOutcome{*m_state.blocker()}};
                    }
                    return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                } else if constexpr (std::is_same_v<T, core::compiled::WaitPlaybackInstruction>) {
                    if (fast_forward && value.wait.skippable)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    if (const auto* stage =
                            std::get_if<core::compiled::StagePlaybackWaitTarget>(&value.target)) {
                        auto owner =
                            resolve_scene_presentation_owner(m_state, *frame, stage->owner);
                        if (!owner)
                            return fault(owner.error());
                        const auto cursor = std::pair{frame->frame_id, step};
                        auto valid_wait = m_gateway.validate_stage_playback_wait(
                            *owner.value_if(), stage->target, nullptr, nullptr, value.wait);
                        if (!valid_wait && !valid_wait.error().empty() &&
                            valid_wait.error().front().code == "playback.unpublished" &&
                            m_playback_publication_retry != cursor) {
                            m_playback_publication_retry = cursor;
                            return core::FlowPresentationBoundaryOutcome{};
                        }
                        m_playback_publication_retry.reset();
                        if (!valid_wait)
                            return fault(valid_wait.error());
                        auto completion = advance_scene_for_presentation(
                            frame->scene, step, sequential, core::PresentationCompletionWait{});
                        if (!completion)
                            return fault(completion.error());
                        if (!completion.value_if() || !completion.value_if()->has_value())
                            return std::nullopt;
                        const auto flow_completion = completion.value_if()->value();
                        auto registered = m_gateway.register_stage_playback_wait(
                            *owner.value_if(), stage->target, nullptr, value.wait, flow_completion);
                        if (!registered) {
                            (void)m_flow.cancel_blocker(flow_completion.owner,
                                                        flow_completion.blocker);
                            return fault(registered.error());
                        }
                        if (!registered.value()) {
                            auto completed =
                                complete(flow_completion.owner,
                                         core::AnyFlowBlockerHandle{flow_completion.blocker});
                            if (!completed)
                                return fault(completed.error());
                            return std::nullopt;
                        }
                        return core::FlowRunOutcome{core::FlowBlockedOutcome{*m_state.blocker()}};
                    }
                    const auto& video =
                        std::get<core::compiled::VideoEventPlaybackWaitTarget>(value.target);
                    const auto cursor = std::pair{frame->frame_id, step};
                    auto operation = m_gateway.scene_video_event_operation(
                        video.event, frame->frame_id, frame->scene);
                    if (!operation) {
                        // If the earlier Play Video Event has already completed/ended, Wait on
                        // completion continues cleanly; other waits fail if never active.
                        if (value.wait.kind == PlaybackWaitKind::Completion)
                            return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                        return fault(operation.error());
                    }
                    const auto op_id = *operation.value_if();
                    auto valid_wait = m_gateway.validate_cinematic_playback_wait(
                        op_id, nullptr, nullptr, value.wait);
                    if (!valid_wait && !valid_wait.error().empty() &&
                        valid_wait.error().front().code == "playback.unpublished" &&
                        m_playback_publication_retry != cursor) {
                        m_playback_publication_retry = cursor;
                        return core::FlowPresentationBoundaryOutcome{};
                    }
                    m_playback_publication_retry.reset();
                    if (!valid_wait) {
                        if (value.wait.kind == PlaybackWaitKind::Completion &&
                            !valid_wait.error().empty() &&
                            (valid_wait.error().front().code == "playback.unavailable" ||
                             valid_wait.error().front().code == "playback.stale")) {
                            return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                        }
                        return fault(valid_wait.error());
                    }
                    auto completion = advance_scene_for_presentation(
                        frame->scene, step, sequential, core::PresentationCompletionWait{});
                    if (!completion)
                        return fault(completion.error());
                    if (!completion.value_if() || !completion.value_if()->has_value())
                        return std::nullopt;
                    const auto flow_completion = completion.value_if()->value();
                    auto registered = m_gateway.register_cinematic_playback_wait(
                        op_id, nullptr, value.wait, flow_completion);
                    if (!registered) {
                        (void)m_flow.cancel_blocker(flow_completion.owner, flow_completion.blocker);
                        return fault(registered.error());
                    }
                    if (!registered.value()) {
                        auto completed =
                            complete(flow_completion.owner,
                                     core::AnyFlowBlockerHandle{flow_completion.blocker});
                        if (!completed)
                            return fault(completed.error());
                        return std::nullopt;
                    }
                    return core::FlowRunOutcome{core::FlowBlockedOutcome{*m_state.blocker()}};
                } else if constexpr (std::is_same_v<T, core::compiled::ModelPlaybackInstruction>) {
                    const auto& command = value.command;
                    auto resolved_owner =
                        resolve_scene_presentation_owner(m_state, *frame, command.owner);
                    if (!resolved_owner)
                        return fault(resolved_owner.error());
                    const auto& owner = *resolved_owner.value_if();
                    const auto* spatial = m_project.spatial();
                    const auto mount = resolve_model_playback_mount(m_project, m_state, owner,
                                                                    command.target.slot);
                    if (!mount || !spatial)
                        return fault(execution_error("model.invalid_target",
                                                     "Model Stage mount is unavailable."));
                    if (enclosing_isolated_scene(m_project, m_state) &&
                        std::holds_alternative<core::ContinuousStagePresentationOwner>(
                            mount->key.owner))
                        return fault(execution_error(
                            "execution.scene_continuous_stage_isolated",
                            "An isolated Scene cannot mutate the Current Room's continuous Stage"));
                    const auto* leaf = core::find_mounted_stage_node(
                        *spatial, core::RoomStageMount{mount->key.slot, mount->stage},
                        command.target.address);
                    const core::Model* model = nullptr;
                    if (leaf)
                        for (const auto& attachment : leaf->attachments)
                            if (const auto* candidate = std::get_if<core::Model>(&attachment)) {
                                if (model)
                                    return fault(execution_error("model.ambiguous_target",
                                                                 "Model target is ambiguous."));
                                model = candidate;
                            }
                    std::optional<core::Model> cast_model;
                    auto address = command.target.address;
                    if (!model && core::character_model_intent_command(command.action)) {
                        const auto* cast =
                            core::find_stage_cast_model_target(*spatial, mount->stage, address);
                        if (cast)
                            if (const auto* character =
                                    m_world.resolved_configuration(cast->character)) {
                                cast_model =
                                    core::select_stage_cast_model(m_project, *character, *cast);
                                if (cast_model) {
                                    model = &*cast_model;
                                    address = core::stage_cast_model_address(mount->stage, *cast);
                                }
                            }
                    }
                    if (!model)
                        return fault(
                            execution_error("model.invalid_target", "Target has no Model."));
                    const core::StageNodeKey key{mount->key, address};
                    const auto& previous = m_state.model_playback_state();
                    const auto it = previous.find(key);
                    const auto source = command.fade_ms && !fast_forward && m_model_playback_source
                                            ? m_model_playback_source(key)
                                            : nullptr;
                    auto next = core::apply_model_playback_command(
                        *model, it == previous.end() ? nullptr : &it->second, command, fast_forward,
                        source.get());
                    if (!next)
                        return fault(next.error());
                    const core::SessionState source_state = m_state;
                    const auto source_room = m_room_presentation;
                    auto updated =
                        m_state.set_model_playback(m_project, key, std::move(next).value());
                    if (!updated)
                        return fault(updated.error());
                    if (auto advanced =
                            commit(frame->scene, step, {sequential, core::SceneStepReady{}})) {
                        m_state = source_state;
                        return advanced;
                    }
                    if (m_state.model_playback_state() == source_state.model_playback_state())
                        return std::nullopt;
                    stage_pending_presentation(PendingSpatialCutOperation{}, source_state,
                                               source_room);
                    return core::FlowPresentationBoundaryOutcome{};
                } else if constexpr (std::is_same_v<T, core::compiled::StageMotionInstruction>) {
                    auto resolved_owner =
                        resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!resolved_owner)
                        return fault(resolved_owner.error());
                    const core::PresentationOwner owner = *resolved_owner.value_if();
                    const auto* definitions = m_project.spatial();
                    const auto mount = definitions ? core::normalize_room_stage_mount(
                                                         *definitions, owner, value.target.slot)
                                                   : core::StageMountKey{owner, value.target.slot};
                    if (enclosing_isolated_scene(m_project, m_state) &&
                        std::holds_alternative<core::ContinuousStagePresentationOwner>(mount.owner))
                        return fault(execution_error(
                            "execution.scene_continuous_stage_isolated",
                            "An isolated Scene cannot mutate the Current Room's continuous Stage"));
                    const core::StageNodeKey target_key{mount, value.target.address};
                    if (value.mode == core::compiled::StageMotionMode::Ambient) {
                        std::optional<core::DesiredStageNodeMotion> next_motion;
                        if (value.action == core::compiled::StageMotionAmbientAction::Set) {
                            if (!value.track)
                                return fault(execution_error(
                                    "execution.invalid_stage_motion",
                                    "Ambient stage-motion set requires a Motion Track"));
                            next_motion = core::BoundStageNodeMotion{*value.track, value.enabled,
                                                                     value.playback_rate};
                        } else if (value.action ==
                                   core::compiled::StageMotionAmbientAction::Disable) {
                            next_motion = core::DisabledStageNodeMotion{};
                        }
                        auto updated = m_state.set_stage_node_motion(m_project, target_key,
                                                                     value.entry, next_motion);
                        if (!updated)
                            return fault(updated.error());
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    }
                    if (!value.track)
                        return fault(execution_error("execution.invalid_stage_motion",
                                                     "Finite stage-motion requires a track"));
                    const auto* spatial = m_project.spatial();
                    const core::Stage* mounted_stage = find_mounted_stage_for_motion(
                        m_project, m_state, *frame, owner, value.target.slot);
                    auto resolved_track = resolve_stage_motion_track(
                        spatial, mounted_stage, value.target.address, *value.track);
                    if (!resolved_track)
                        return fault(execution_error("motion.missing_track",
                                                     "Stage motion track could not be resolved: " +
                                                         value.track->id.text()));
                    resolved_track->playback_rate = value.playback_rate;
                    resolved_track->clock = value.clock;
                    if (resolved_track->loop != core::MotionTrackLoop::Once)
                        return fault(execution_error(
                            "execution.invalid_stage_motion",
                            "Finite stage-motion requires a once-mode Motion Track"));
                    auto checked = core::validate_motion_track(*resolved_track);
                    if (!checked)
                        return fault(checked.error());

                    const core::SessionState source_state = m_state;
                    const auto source_room = m_room_presentation;
                    const auto channels = core::motion_track_channels(*resolved_track);
                    if (!channels)
                        return fault(channels.error());
                    if (value.persistence == core::compiled::StageMotionPersistence::Commit &&
                        std::ranges::any_of(channels.value(), [](const auto& channel) {
                            return core::is_avatar_motion_property(channel.property);
                        }))
                        return fault(
                            execution_error("motion.avatar_commit",
                                            "Avatar Motion Tracks require transient persistence."));
                    const bool model_targeted =
                        std::ranges::any_of(channels.value(), [](const auto& channel) {
                            return channel.model_node.has_value();
                        });
                    const bool light_targeted =
                        std::ranges::any_of(channels.value(), [](const auto& channel) {
                            return core::is_light_motion_property(channel.property);
                        });
                    const bool parameter_targeted =
                        std::ranges::any_of(channels.value(), [](const auto& channel) {
                            return channel.property == core::MotionProperty::StageParameter;
                        });
                    const bool input_targeted =
                        std::ranges::any_of(channels.value(), [](const auto& channel) {
                            return channel.property == core::MotionProperty::CompositionInput;
                        });
                    if (model_targeted || light_targeted || parameter_targeted || input_targeted) {
                        const auto* target_code = light_targeted ? "motion.light_target_invalid"
                                                  : parameter_targeted
                                                      ? "motion.parameter_target_invalid"
                                                  : input_targeted ? "motion.input_target"
                                                                   : "motion.model_target_invalid";
                        const auto physical = resolve_model_playback_mount(
                            m_project, m_state, owner, value.target.slot);
                        if (!spatial || !physical)
                            return fault(
                                execution_error(target_code, "Motion Track Stage is unavailable."));
                        if (enclosing_isolated_scene(m_project, m_state) &&
                            std::holds_alternative<core::ContinuousStagePresentationOwner>(
                                physical->key.owner))
                            return fault(
                                execution_error("execution.scene_continuous_stage_isolated",
                                                "An isolated Scene cannot mutate the Current "
                                                "Room's continuous Stage"));
                        core::StageOccurrences empty;
                        auto recomposed = empty.prepare_with_composition_inputs(
                            *spatial, {{physical->key, physical->stage}},
                            core::property_bound_stage(m_project, m_state, physical->key,
                                                       physical->stage),
                            m_state.stage_composition_inputs());
                        if (!recomposed)
                            return fault(recomposed.error());
                        auto mounted = std::move(recomposed).value();
                        if (light_targeted) {
                            auto lights_bound =
                                mounted.bind_desired_lights(m_state.stage_light_state());
                            if (!lights_bound)
                                return fault(lights_bound.error());
                        }
                        if (parameter_targeted) {
                            auto bound =
                                mounted.bind_desired_parameters(m_state.stage_parameter_state());
                            if (!bound)
                                return fault(bound.error());
                        }
                        const auto* binding =
                            mounted.resolve({physical->key, value.target.address});
                        if (!binding)
                            return fault(execution_error(target_code,
                                                         "Motion Track binding is unavailable."));
                        const auto& stage = mounted.snapshot().stages.front();
                        auto prepared = core::prepare_mounted_motion_track(
                            stage, binding->occurrence, value.track->kind, *resolved_track);
                        if (!prepared)
                            return fault(prepared.error());
                        for (const auto& channel : channels.value()) {
                            if (channel.property != core::MotionProperty::StageParameter ||
                                channel.parameter != core::stage_blur_parameter)
                                continue;
                            const auto occurrence = core::resolve_motion_target_occurrence(
                                stage, binding->occurrence, value.track->kind, channel.target);
                            if (const auto* node =
                                    occurrence ? mounted.resolve(*occurrence) : nullptr)
                                m_state.reserve_stage_blur(node->key);
                        }
                        if (value.persistence == core::compiled::StageMotionPersistence::Commit) {
                            const double end = static_cast<double>(resolved_track->duration_ms) /
                                               resolved_track->playback_rate;
                            auto terminal = prepared.value().sample_at(end);
                            if (!terminal)
                                return fault(terminal.error());
                            core::StageMotionNodeSamples samples;
                            core::accumulate_motion_track_sample(stage, binding->occurrence,
                                                                 value.track->kind,
                                                                 terminal.value(), true, samples);
                            const bool additive =
                                terminal.value().blend == core::MotionBlend::Additive;
                            for (const auto& [occurrence, writes] : samples.eval.input_motion) {
                                const auto* node = mounted.resolve(occurrence);
                                if (!node) {
                                    m_state = source_state;
                                    return fault(
                                        execution_error("motion.input_target",
                                                        "Motion Track mount is unavailable."));
                                }
                                core::CompositionInputs next;
                                const auto& saved = m_state.stage_composition_inputs();
                                if (const auto found = saved.find(node->key); found != saved.end())
                                    next = found->second;
                                // The transition uses the published predecessor, including resolve
                                // hooks.
                                const auto* published =
                                    m_gateway.published_composition_inputs(node->key);
                                const auto& inputs =
                                    published ? *published : node->composition_inputs;
                                for (const auto& [name, motion] : writes)
                                    if (const auto base = inputs.find(name); base != inputs.end())
                                        next.insert_or_assign(
                                            name, committed_input(motion.apply(
                                                      core::input_motion_value(base->second))));
                                auto committed = m_state.set_stage_composition_inputs(
                                    m_project, node->key, std::move(next));
                                if (!committed) {
                                    m_state = source_state;
                                    return fault(committed.error());
                                }
                                std::set<std::string> written;
                                for (const auto& [name, _] : writes)
                                    written.insert(name);
                                m_state.mark_stage_composition_input_writes(node->key, written);
                            }
                            const auto& parameter_updates =
                                additive ? samples.eval.parameter_motion_additive
                                         : samples.eval.parameter_motion_finite;
                            for (const auto& [occurrence, writes] : parameter_updates) {
                                const auto* node = mounted.resolve(occurrence);
                                if (!node) {
                                    m_state = source_state;
                                    return fault(execution_error(
                                        "motion.parameter_target_invalid",
                                        "Motion Track parameter target is unavailable."));
                                }
                                // Only the written channels become durable, at the value that the
                                // finite layer shows last.
                                const auto effective =
                                    core::evaluate_stage_parameters(*node, samples.eval);
                                core::StageParameterOverride patch;
                                for (const auto& [path, _] : writes)
                                    if (const auto found = effective.find(path);
                                        found != effective.end())
                                        patch.insert(*found);
                                auto committed =
                                    m_state.set_stage_node_parameters(m_project, node->key, patch);
                                if (!committed) {
                                    m_state = source_state;
                                    return fault(committed.error());
                                }
                            }
                            const auto& light_updates = additive
                                                            ? samples.eval.light_motion_additive
                                                            : samples.eval.light_motion_finite;
                            for (const auto& [occurrence, writes] : light_updates) {
                                const auto* node = mounted.resolve(occurrence);
                                const core::Light* light = nullptr;
                                if (node)
                                    for (const auto& attachment : node->attachments)
                                        if (const auto* candidate =
                                                std::get_if<core::Light>(&attachment))
                                            light = candidate;
                                const auto base = light ? core::apply_light_override(
                                                              *light, node->desired_light,
                                                              core::LightOverridePolicy::Sampled)
                                                        : std::nullopt;
                                if (!base) {
                                    m_state = source_state;
                                    return fault(execution_error(
                                        "motion.light_target_invalid",
                                        "Light Motion Track target is unavailable."));
                                }
                                const auto sampled =
                                    core::evaluate_sampled_light(*base, occurrence, samples.eval);
                                core::LightOverride patch;
                                using P = core::MotionProperty;
                                if (writes.contains(P::LightColor))
                                    patch.color = sampled.color;
                                if (writes.contains(P::LightGroundColor))
                                    patch.ground_color = sampled.ground_color;
                                if (writes.contains(P::LightIntensity))
                                    patch.intensity = sampled.intensity;
                                if (writes.contains(P::LightRange))
                                    patch.range = sampled.range;
                                if (writes.contains(P::LightInnerConeAngle) ||
                                    sampled.inner_cone_angle_deg != base->inner_cone_angle_deg)
                                    patch.inner_cone_angle_deg = sampled.inner_cone_angle_deg;
                                if (writes.contains(P::LightOuterConeAngle))
                                    patch.outer_cone_angle_deg = sampled.outer_cone_angle_deg;
                                auto committed = m_state.set_stage_node_light(
                                    m_project, node->key, patch,
                                    core::LightOverridePolicy::Sampled);
                                if (!committed) {
                                    m_state = source_state;
                                    return fault(committed.error());
                                }
                            }
                            const auto& updates = additive ? samples.eval.model_motion_additive
                                                           : samples.eval.model_motion_finite;
                            for (const auto& [occurrence, writes] : updates) {
                                const auto* node = mounted.resolve(occurrence);
                                const core::Model* model = nullptr;
                                if (node)
                                    for (const auto& attachment : node->attachments)
                                        if (const auto* candidate =
                                                std::get_if<core::Model>(&attachment))
                                            model = candidate;
                                if (!model || !model->playback_catalog) {
                                    m_state = source_state;
                                    return fault(execution_error(
                                        "motion.model_target_invalid",
                                        "Model Motion Track target is unavailable."));
                                }
                                const auto catalog = model->effective_playback_catalog();
                                core::ModelPlayback playback;
                                if (const auto existing =
                                        m_state.model_playback_state().find(node->key);
                                    existing != m_state.model_playback_state().end())
                                    playback = existing->second;
                                else
                                    for (const auto& initial : model->initial_clips) {
                                        const auto started = playback.play(catalog, initial);
                                        if (!started) {
                                            m_state = source_state;
                                            return fault({started.error()});
                                        }
                                    }
                                for (const auto& [index, sample] : writes)
                                    if (!playback.commit_node_motion(catalog, index, sample,
                                                                     additive)) {
                                        m_state = source_state;
                                        return fault(
                                            execution_error("motion.model_commit_invalid",
                                                            "Invalid terminal Model Node motion."));
                                    }
                                auto committed = m_state.set_model_playback(m_project, node->key,
                                                                            std::move(playback));
                                if (!committed) {
                                    m_state = source_state;
                                    return fault(committed.error());
                                }
                            }
                            const auto& morph_updates =
                                additive ? samples.eval.model_morph_motion_additive
                                         : samples.eval.model_morph_motion_finite;
                            for (const auto& [occurrence, writes] : morph_updates) {
                                const auto* node = mounted.resolve(occurrence);
                                const core::Model* model = nullptr;
                                if (node)
                                    for (const auto& attachment : node->attachments)
                                        if (const auto* candidate =
                                                std::get_if<core::Model>(&attachment))
                                            model = candidate;
                                if (!model || !model->playback_catalog) {
                                    m_state = source_state;
                                    return fault(execution_error("motion.model_target_invalid",
                                                                 "Missing Model morph target."));
                                }
                                const auto catalog = model->effective_playback_catalog();
                                core::ModelPlayback playback;
                                if (const auto existing =
                                        m_state.model_playback_state().find(node->key);
                                    existing != m_state.model_playback_state().end())
                                    playback = existing->second;
                                else
                                    for (const auto& initial : model->initial_clips) {
                                        const auto started = playback.play(catalog, initial);
                                        if (!started) {
                                            m_state = source_state;
                                            return fault({started.error()});
                                        }
                                    }
                                for (const auto& [key, sample] : writes) {
                                    double weight = sample;
                                    if (additive) {
                                        // A durable logical override must represent every
                                        // physical target of the binding with one weight.
                                        const auto& desired = playback.morph_weights();
                                        if (const auto it = desired.find(key); it != desired.end())
                                            weight += it->second;
                                        else if (const auto it = model->morph_weights.find(key);
                                                 it != model->morph_weights.end())
                                            weight += it->second;
                                        else {
                                            const auto source =
                                                m_model_playback_source
                                                    ? m_model_playback_source(node->key)
                                                    : nullptr;
                                            const auto targets = catalog.morph_keys.find(key);
                                            std::optional<double> base;
                                            if (source && targets != catalog.morph_keys.end()) {
                                                auto inputs =
                                                    std::make_shared<core::ModelPoseInputs>(
                                                        *source);
                                                if (core::sample_model_playback_inputs(
                                                        *inputs, playback, false)) {
                                                    core::StageEvaluationSamples evaluation;
                                                    evaluation.model_pose_inputs[occurrence] =
                                                        inputs;
                                                    auto pose = core::evaluate_sampled_model_morphs(
                                                        *model, occurrence, evaluation);
                                                    if (pose)
                                                        for (const auto& target : targets->second) {
                                                            const auto it =
                                                                pose.value().find(target);
                                                            if (it == pose.value().end() ||
                                                                (base && *base != it->second)) {
                                                                base.reset();
                                                                break;
                                                            }
                                                            base = it->second;
                                                        }
                                                }
                                            }
                                            if (!base) {
                                                m_state = source_state;
                                                return fault(execution_error(
                                                    "motion.model_commit_invalid",
                                                    "Additive morph commit requires a common "
                                                    "authoritative base weight."));
                                            }
                                            weight += *base;
                                        }
                                    }
                                    if (!std::isfinite(weight) ||
                                        !playback.set_morph_weight(catalog, key,
                                                                   std::clamp(weight, -4., 4.))) {
                                        m_state = source_state;
                                        return fault(
                                            execution_error("motion.model_commit_invalid",
                                                            "Invalid terminal morph weight."));
                                    }
                                }
                                auto committed = m_state.set_model_playback(m_project, node->key,
                                                                            std::move(playback));
                                if (!committed) {
                                    m_state = source_state;
                                    return fault(committed.error());
                                }
                            }
                        }
                    }
                    const auto channel_address = [&](const core::MotionChannel& channel) {
                        auto address = value.target.address;
                        if (channel.target.empty())
                            return address;
                        if (value.track->kind == core::MotionTrackRefKind::Inline)
                            address.terminal = channel.target;
                        else
                            address.terminal.insert(address.terminal.end(), channel.target.begin(),
                                                    channel.target.end());
                        return address;
                    };
                    if (value.persistence == core::compiled::StageMotionPersistence::Commit) {
                        const double end_time = static_cast<double>(resolved_track->duration_ms) /
                                                resolved_track->playback_rate;
                        auto terminal = core::evaluate_motion_track_at(*resolved_track, end_time);
                        if (!terminal) {
                            m_state = source_state;
                            return fault(terminal.error());
                        }
                        std::map<core::StageNodeAddress, core::TransformOverride> updates;
                        for (const auto& [channel, sample] : terminal.value().channels) {
                            if (channel.model_node)
                                continue;
                            const auto address = channel_address(channel);
                            if (channel.property == core::MotionProperty::MaterialParameter) {
                                const auto walked =
                                    walk_stage_node_address(spatial, mounted_stage, address);
                                std::optional<core::MaterialId> material_id;
                                if (walked.leaf) {
                                    if (walked.leaf->flatten_material)
                                        material_id = walked.leaf->flatten_material->material;
                                    else {
                                        for (const auto& att : walked.leaf->attachments) {
                                            if (const auto* vis = std::get_if<core::Visual>(&att);
                                                vis && vis->material) {
                                                material_id = vis->material->material;
                                                break;
                                            }
                                            if (const auto* mesh = std::get_if<core::Mesh>(&att);
                                                mesh && mesh->material) {
                                                material_id = mesh->material->material;
                                                break;
                                            }
                                        }
                                    }
                                }
                                auto param_value = motion_value_to_material_parameter(sample.value);
                                if (material_id && param_value) {
                                    const auto mat_clock =
                                        value.clock == core::LayoutClockDomain::Gameplay
                                            ? core::MaterialClockPolicy::Gameplay
                                            : core::MaterialClockPolicy::UnscaledPresentation;
                                    auto committed_param = m_state.upsert_material_parameter(
                                        m_project, core::DesiredMaterialParameter{
                                                       owner,
                                                       core::StageNodeMaterialOccurrence{
                                                           value.target.slot, address},
                                                       *material_id, channel.parameter,
                                                       *param_value, std::nullopt, mat_clock});
                                    if (!committed_param) {
                                        m_state = source_state;
                                        return fault(committed_param.error());
                                    }
                                }
                                continue;
                            }
                            if (sample.space != core::MotionSpace::Local)
                                continue;
                            if (channel.property != core::MotionProperty::Position &&
                                channel.property != core::MotionProperty::Rotation &&
                                channel.property != core::MotionProperty::Scale &&
                                channel.property != core::MotionProperty::Pivot)
                                continue;
                            auto& delta = updates[address];
                            if (channel.property == core::MotionProperty::Position)
                                delta.position = std::get<Vec3>(sample.value);
                            else if (channel.property == core::MotionProperty::Rotation)
                                delta.rotation = std::get<core::Quaternion>(sample.value);
                            else if (channel.property == core::MotionProperty::Scale)
                                delta.scale = std::get<Vec3>(sample.value);
                            else if (channel.property == core::MotionProperty::Pivot)
                                delta.pivot = std::get<Vec3>(sample.value);
                        }
                        for (const auto& [address, delta] : updates) {
                            const core::StageNodeKey channel_key{mount, address};
                            const auto existing_it =
                                m_state.stage_desired_state().find(channel_key);
                            core::TransformOverride committed =
                                existing_it == m_state.stage_desired_state().end()
                                    ? core::TransformOverride{}
                                    : existing_it->second;
                            if (terminal.value().blend == core::MotionBlend::Replace) {
                                if (delta.position)
                                    committed.position = delta.position;
                                if (delta.rotation)
                                    committed.rotation = delta.rotation;
                                if (delta.scale)
                                    committed.scale = delta.scale;
                                if (delta.pivot)
                                    committed.pivot = delta.pivot;
                            } else {
                                const auto walked =
                                    walk_stage_node_address(spatial, mounted_stage, address);
                                const core::Transform authored_base =
                                    walked.leaf ? walked.leaf->transform : core::Transform{};
                                auto base = committed;
                                // An additive position starts from the displayed inherited pose
                                // and stores it, which consumes the offset.
                                const auto physical = resolve_model_playback_mount(
                                    m_project, m_state, owner, value.target.slot);
                                const core::StageNodeKey live{physical ? physical->key : mount,
                                                              address};
                                const auto offset = m_state.inherited_camera_offset(live);
                                // A Scene-owned position already covers the inherited pose.
                                if (delta.position && offset != Vec3{} &&
                                    (live == channel_key || !base.position)) {
                                    const auto underneath =
                                        m_state.stage_desired_state().find(live);
                                    if (underneath != m_state.stage_desired_state().end())
                                        base.position = underneath->second.position;
                                    const auto position = base.position.value_or(
                                        resolved_node_position(m_room_presentation,
                                                               value.target.slot, address)
                                            .value_or(authored_base.position));
                                    base.position =
                                        Vec3{position.x + offset.x, position.y + offset.y,
                                             position.z + offset.z};
                                }
                                const auto composed = core::evaluate_transform(authored_base, base,
                                                                               {}, {}, delta, {});
                                if (!composed) {
                                    m_state = source_state;
                                    return fault(execution_error(
                                        "spatial.invalid_desired_transform",
                                        "Committed stage-motion terminal transform is invalid"));
                                }
                                if (delta.position)
                                    committed.position = composed->local.position;
                                if (delta.rotation)
                                    committed.rotation = composed->local.rotation;
                                if (delta.scale)
                                    committed.scale = composed->local.scale;
                            }
                            auto applied = m_state.set_stage_node_transform(
                                m_project, channel_key, std::move(committed), !delta.position);
                            if (!applied) {
                                m_state = source_state;
                                return fault(applied.error());
                            }
                        }
                    }
                    const bool settled =
                        (resolved_track->duration_ms == 0 || (fast_forward && value.skippable)) &&
                        !core::motion_track_has_routable_markers(*resolved_track);
                    std::uint64_t serial = 0;
                    if (!settled ||
                        value.persistence == core::compiled::StageMotionPersistence::Commit) {
                        std::map<core::StageNodeKey, std::set<core::StageNodeChannel>> written;
                        for (const auto& channel : channels.value())
                            if (const auto node_channel = core::stage_node_channel(channel))
                                written[{mount, channel_address(channel)}].insert(*node_channel);
                        serial = m_state.mark_stage_channel_writes(
                            written, core::StageChannelWriter::Motion);
                    }
                    if (settled)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    auto completion =
                        advance_scene_for_presentation(frame->scene, step, sequential, value.wait);
                    if (!completion) {
                        m_state = source_state;
                        return fault(completion.error());
                    }
                    const auto effective_ms = std::max<std::int64_t>(
                        1, static_cast<std::int64_t>(
                               std::llround(static_cast<double>(resolved_track->duration_ms) /
                                            resolved_track->playback_rate)));
                    stage_pending_presentation(
                        PendingStageMotionOperation{
                            core::StageNodeOperationTarget{value.target.address, mount},
                            std::move(*resolved_track), value.track->kind, value.persistence,
                            std::chrono::milliseconds{effective_ms}, value.skippable, value.clock,
                            *completion.value_if(), serial},
                        source_state, source_room);
                    return completion.value_if()->has_value()
                               ? std::optional<core::FlowRunOutcome>{core::FlowBlockedOutcome{
                                     *m_state.blocker()}}
                               : std::optional<core::FlowRunOutcome>{
                                     core::FlowPresentationBoundaryOutcome{}};
                } else if constexpr (std::is_same_v<T,
                                                    core::compiled::TransitionGroupInstruction>) {
                    auto resolved_owner =
                        resolve_scene_presentation_owner(m_state, *frame, value.owner);
                    if (!resolved_owner)
                        return fault(resolved_owner.error());
                    const core::PresentationOwner owner = *resolved_owner.value_if();
                    const core::PresentationTargetDraft source_target{m_state.stage_feature_state(),
                                                                      m_state.mounted_layouts()};
                    std::vector<core::TransitionGroupTargetMutation> mutations;
                    mutations.reserve(value.children.size());
                    for (const auto& child : value.children) {
                        auto converted = std::visit(
                            [&](const auto& item)
                                -> core::Result<core::TransitionGroupTargetMutation,
                                                core::Diagnostics> {
                                using C = std::decay_t<decltype(item)>;
                                if constexpr (std::is_same_v<
                                                  C, core::compiled::
                                                         TransitionGroupSetBackgroundMutation>) {
                                    return core::Result<core::TransitionGroupTargetMutation,
                                                        core::Diagnostics>::
                                        success(core::stage_node_mutation(
                                            core::DesiredBackgroundOverride{owner,
                                                                            item.background}));
                                } else if constexpr (
                                    std::is_same_v<
                                        C,
                                        core::compiled::TransitionGroupClearBackgroundMutation>) {
                                    return core::Result<core::TransitionGroupTargetMutation,
                                                        core::Diagnostics>::
                                        success(core::TransitionGroupStageNodeMutation{
                                            core::stage_background_key(owner), std::nullopt});
                                } else if constexpr (std::is_same_v<
                                                         C, core::compiled::
                                                                TransitionGroupActorMutation>) {
                                    const auto* character =
                                        m_world.resolved_configuration(item.character);
                                    if (character == nullptr)
                                        return core::Result<core::TransitionGroupTargetMutation,
                                                            core::Diagnostics>::
                                            failure(execution_error(
                                                "execution.invalid_actor_character",
                                                "TransitionGroup Actor Character is missing"));
                                    auto resolved_key =
                                        scene_actor_key(*frame, value.owner, owner, item.slot_id);
                                    if (!resolved_key)
                                        return core::Result<
                                            core::TransitionGroupTargetMutation,
                                            core::Diagnostics>::failure(resolved_key.error());
                                    const core::ActorPresentationKey key = *resolved_key.value_if();
                                    const auto* current = m_state.actor(key, owner);
                                    const bool same_character =
                                        current != nullptr && current->character == item.character;
                                    const auto profile = item.profile_id ? *item.profile_id
                                                         : same_character
                                                             ? current->profile
                                                             : character->defaults.profile_id;
                                    const auto profile_definition = std::ranges::find_if(
                                        character->profiles, [&](const auto& candidate) {
                                            return candidate.id == profile;
                                        });
                                    if (profile_definition == character->profiles.end())
                                        return core::Result<core::TransitionGroupTargetMutation,
                                                            core::Diagnostics>::
                                            failure(execution_error(
                                                "execution.invalid_actor_profile",
                                                "TransitionGroup Actor Profile is missing"));
                                    const bool preserve_pose =
                                        same_character && current->profile == profile;
                                    const auto pose = item.pose_id ? *item.pose_id
                                                      : preserve_pose
                                                          ? current->pose
                                                          : profile_definition->default_pose_id;
                                    const auto expression = item.expression_id ? *item.expression_id
                                                            : same_character
                                                                ? current->expression
                                                                : character->defaults.expression_id;
                                    const auto appearance =
                                        item.action == core::compiled::ActorCueAction::Appearance
                                            ? item.appearance_id
                                        : item.appearance_id ? item.appearance_id
                                        : same_character     ? current->appearance
                                                             : character->defaults.appearance_id;
                                    bool visible = current != nullptr && current->visible;
                                    if (item.action == core::compiled::ActorCueAction::Show)
                                        visible = true;
                                    else if (item.action == core::compiled::ActorCueAction::Hide)
                                        visible = false;
                                    return core::Result<core::TransitionGroupTargetMutation,
                                                        core::Diagnostics>::
                                        success(core::stage_node_mutation(
                                            core::DesiredActorPresentation{
                                                key,
                                                owner,
                                                item.character,
                                                profile,
                                                pose,
                                                expression,
                                                appearance,
                                                current != nullptr ? current->idle
                                                                   : character->defaults.idle_id,
                                                {item.position, item.offset, item.scale},
                                                visible,
                                                true,
                                                false,
                                                core::compiled::updated_expression_weight(
                                                    item.expression_id.has_value(),
                                                    item.expression_weight,
                                                    same_character ? current->expression_weight
                                                                   : 1.0)}));
                                } else {
                                    const core::MountedLayoutPresentationKey key =
                                        core::ReservedLayoutMountKey{item.slot};
                                    if (item.action == core::compiled::LayoutAction::Hide)
                                        return core::Result<core::TransitionGroupTargetMutation,
                                                            core::Diagnostics>::
                                            success(core::TransitionGroupLayoutMutation{
                                                {key, owner}, std::nullopt});
                                    if (!item.layout)
                                        return core::Result<core::TransitionGroupTargetMutation,
                                                            core::Diagnostics>::
                                            failure(execution_error(
                                                "execution.invalid_scene_layout",
                                                "TransitionGroup Layout action requires a Layout"));
                                    core::SessionState scratch = m_state;
                                    auto changed =
                                        scratch.set_layout(m_project, owner, item.slot,
                                                           *item.layout, item.scale_overrides);
                                    if (!changed)
                                        return core::Result<
                                            core::TransitionGroupTargetMutation,
                                            core::Diagnostics>::failure(changed.error());
                                    const auto mounted = std::find_if(
                                        scratch.mounted_layouts().begin(),
                                        scratch.mounted_layouts().end(),
                                        [&](const core::DesiredMountedLayout& candidate) {
                                            return candidate.key == key && candidate.owner == owner;
                                        });
                                    if (mounted == scratch.mounted_layouts().end())
                                        return core::Result<core::TransitionGroupTargetMutation,
                                                            core::Diagnostics>::
                                            failure(execution_error(
                                                "execution.invalid_scene_layout",
                                                "TransitionGroup Layout target was not created"));
                                    return core::Result<core::TransitionGroupTargetMutation,
                                                        core::Diagnostics>::
                                        success(core::layout_mutation(*mounted));
                                }
                            },
                            child);
                        if (!converted)
                            return fault(converted.error());
                        mutations.push_back(std::move(*converted.value_if()));
                    }

                    auto target =
                        m_presentation_model.build_transition_target(source_target, mutations);
                    if (!target)
                        return fault(target.error());
                    if (*target.value_if() == source_target)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});

                    const core::SessionState source_state = m_state;
                    const auto source_room = m_room_presentation;
                    auto applied = m_state.apply_presentation_target(m_project, *target.value_if());
                    if (!applied)
                        return fault(applied.error());
                    if (fast_forward && value.skippable)
                        return commit(frame->scene, step, {sequential, core::SceneStepReady{}});
                    auto completion =
                        advance_scene_for_presentation(frame->scene, step, sequential, value.wait);
                    if (!completion) {
                        m_state = source_state;
                        return fault(completion.error());
                    }
                    if (value.transition_kind == core::compiled::TransitionKind::Cut)
                        return core::FlowPresentationBoundaryOutcome{};
                    stage_pending_presentation(
                        PendingSceneTransitionGroupOperation{
                            value.transition_kind, std::chrono::milliseconds{value.duration_ms},
                            value.color, value.skippable, *completion.value_if()},
                        source_state, source_room);
                    return completion.value_if()->has_value()
                               ? std::optional<core::FlowRunOutcome>{core::FlowBlockedOutcome{
                                     *m_state.blocker()}}
                               : std::optional<core::FlowRunOutcome>{
                                     core::FlowPresentationBoundaryOutcome{}};
                } else {
                    static_assert(std::is_same_v<T, void>, "Unhandled Scene instruction");
                }
            },
            *instruction);
        if (outcome)
            return *outcome;
        ++executed;
    }
    return core::FlowBudgetYieldOutcome{executed};
}

core::Result<void, core::Diagnostics>
RuntimeExecutor::choose_scene_option(const core::FlowFrameId& owner,
                                     const core::InputFlowBlockerHandle& handle,
                                     const core::SceneChoiceOptionId& option)
{
    return m_flow.choose_scene_option(owner, handle, option);
}

core::Result<core::SceneView, core::Diagnostics> RuntimeExecutor::scene_view() const
{
    if (m_state.flow_stack().empty())
        return core::Result<core::SceneView, core::Diagnostics>::failure(execution_error(
            "execution.scene_view_unavailable", "Scene view requires an active Scene frame"));
    const auto* frame = std::get_if<core::SceneFrame>(&m_state.flow_stack().back());
    if (frame == nullptr)
        return core::Result<core::SceneView, core::Diagnostics>::failure(execution_error(
            "execution.scene_view_unavailable", "Active flow frame is not a Scene"));
    const core::ScenePresentationOwner owner{frame->frame_id, frame->scene};
    std::optional<core::compiled::BackgroundPresentation> background;
    for (const auto& candidate : m_state.background_overrides()) {
        if (candidate.owner == core::PresentationOwner{owner})
            background = candidate.background;
    }
    core::SceneView view{.scene = frame->scene,
                         .text_step =
                             m_state.presented_text() ? frame->position.next_step : std::nullopt,
                         .background = std::move(background),
                         .actors = {},
                         .text = m_state.presented_text(),
                         .choice = std::nullopt,
                         .layouts = {},
                         .desired_audio = m_state.desired_audio()};
    if (m_state.active_choice()) {
        if (const auto* choice = std::get_if<core::SceneChoiceState>(&*m_state.active_choice())) {
            view.choice = *choice;
            view.choice_seen_identities.reserve(choice->options.size());
            const core::compiled::ChoiceSceneInstruction* compiled_step = nullptr;
            if (const auto* scene = m_project.find_scene(choice->scene)) {
                for (const auto& instruction : scene->program.instructions) {
                    if (const auto* step =
                            std::get_if<core::compiled::ChoiceSceneInstruction>(&instruction);
                        step && step->id == choice->step) {
                        compiled_step = step;
                        break;
                    }
                }
            }
            for (const auto& option : choice->options) {
                std::optional<core::SeenContentId> identity;
                if (compiled_step) {
                    for (const auto& candidate : compiled_step->options) {
                        if (candidate.id == option.option) {
                            identity = core::resolve_seen_content_id(
                                core::SeenSceneChoice{choice->scene, choice->step, option.option},
                                !candidate.seen_tracking, candidate.seen_key);
                            break;
                        }
                    }
                }
                view.choice_seen_identities.push_back(std::move(identity));
            }
        }
    }
    for (const auto& actor : m_state.actors()) {
        const auto* scene_key = std::get_if<core::SceneActorKey>(&actor.key);
        if (scene_key != nullptr && scene_key->owner == owner)
            view.actors.push_back({actor.key, actor.character, actor.pose, actor.expression,
                                   actor.placement, actor.visible, actor.presentation_complete,
                                   actor.expression_weight});
    }
    for (const auto& mount : m_state.mounted_layouts()) {
        if (core::presentation_authority(mount.owner) != core::PresentationAuthority::Gameplay ||
            !m_state.presentation_owner_is_active(mount.owner))
            continue;
        const auto* reserved = std::get_if<core::ReservedLayoutMountKey>(&mount.key);
        if (reserved != nullptr)
            view.layouts.push_back({reserved->slot, mount.layout});
    }
    return core::Result<core::SceneView, core::Diagnostics>::success(std::move(view));
}

core::AudioSpatialSource RuntimeExecutor::resolve_audio_spatial_source(
    const core::PresentationOwner& owner, const core::compiled::AudioSpatialBinding& binding) const
{
    return {m_state.resolve_audio_spatial_origin(m_project, owner, binding.target,
                                                 m_room_presentation && !m_room_presentation_dirty
                                                     ? &m_room_presentation->presentation
                                                     : nullptr),
            binding};
}

} // namespace noveltea::runtime
