#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "composition_input_change.hpp"
#include "stage_change.hpp"
#include "model_playback_target.hpp"
#include "noveltea/core/feature_contract_graph.hpp"

#include "noveltea/core/runtime_diagnostic_context.hpp"
#include "noveltea/core/flow_executor.hpp"
#include "noveltea/runtime/runtime_profile_progression.hpp"

#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>

namespace noveltea::runtime {

RuntimeQueryCapabilities::RuntimeQueryCapabilities(const RuntimeCommandGateway& gateway,
                                                   std::uint64_t groups,
                                                   CapabilityGeneration generation) noexcept
    : m_gateway(&gateway), m_provider(&gateway), m_groups(groups), m_generation(generation)
{
}

RuntimeCapabilityIssuer::RuntimeCapabilityIssuer(RuntimeCommandGateway& gateway,
                                                 CapabilityGeneration generation) noexcept
    : m_queries(gateway), m_commands(&gateway), m_cursor_commands(&gateway),
      m_generation(generation)
{
}
namespace {

core::Diagnostics gateway_error(std::string code, std::string message)
{
    return core::Diagnostics{
        core::Diagnostic{.code = std::move(code), .message = std::move(message)}};
}

bool changes_interactable_quantities(const InteractableQuantityMutation& mutation) noexcept
{
    return !mutation.changed.empty() || !mutation.created.empty() || !mutation.ended.empty();
}

template<class Definition>
core::ProjectDefinitionSummary summary(core::ProjectDefinitionKind kind,
                                       const Definition& definition)
{
    std::optional<std::string> display_name;
    if constexpr (requires { definition.display_name; })
        display_name = definition.display_name;
    return core::ProjectDefinitionSummary{kind, definition.identity.id.text(),
                                          std::move(display_name)};
}

bool has_dialogue_block(const core::compiled::DialogueDefinition& dialogue,
                        const core::DialogueBlockId& block) noexcept
{
    return std::any_of(
        dialogue.program.blocks.begin(), dialogue.program.blocks.end(),
        [&block](const core::compiled::DialogueBlock& candidate) {
            return std::visit([&block](const auto& value) { return value.id == block; }, candidate);
        });
}

core::Diagnostics index_error(std::string operation)
{
    return gateway_error("runtime.script_index_out_of_range",
                         std::move(operation) +
                             " uses zero-based indices and the index is out of range");
}

core::Result<void, core::Diagnostics> require_gameplay_owner(const core::CompiledProject& project,
                                                             const core::SessionState& state,
                                                             const core::PresentationOwner& owner)
{
    if (core::presentation_authority(owner) == core::PresentationAuthority::Shell)
        return core::Result<void, core::Diagnostics>::failure(gateway_error(
            "runtime.shell_presentation_forbidden",
            "Gameplay runtime commands cannot create or mutate shell-owned presentation"));
    return state.validate_presentation_owner(project, owner);
}

// A staged or blank Scene anywhere in the Flow hides the Room's continuous Stages.
bool continuous_stages_isolated(const core::CompiledProject& project,
                                const core::SessionState& state)
{
    return std::ranges::any_of(state.flow_stack(), [&](const auto& flow) {
        const auto* scene = std::get_if<core::SceneFrame>(&flow);
        const auto* definition = scene ? project.find_scene(scene->scene) : nullptr;
        return definition &&
               !std::holds_alternative<core::compiled::InheritedSceneStage>(definition->stage);
    });
}

} // namespace

core::Result<void, core::Diagnostics>
RoomCompositionDraftAccess::set_character_visible(const core::CharacterId& character, bool visible)
{
    if (!m_active || m_draft == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            {core::Diagnostic{.code = "room_composition.draft_closed",
                              .message = "Room composition draft is no longer active"}});
    if (m_stage_slot || (m_restricted && !m_character_ids.contains(character.text())))
        return core::Result<void, core::Diagnostics>::failure({core::Diagnostic{
            .code = "room_composition.character_unadmitted",
            .message = "Character is not admitted for Room composition mutation"}});
    const auto found = std::find_if(m_draft->actors.begin(), m_draft->actors.end(),
                                    [&character](const core::ResolvedRoomActor& actor) {
                                        return actor.character == character;
                                    });
    if (found == m_draft->actors.end())
        return core::Result<void, core::Diagnostics>::failure({core::Diagnostic{
            .code = "room_composition.unknown_character",
            .message = "Character is not present in the Room composition draft"}});
    found->visible = visible;
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> RoomCompositionDraftAccess::set_interactable_visible(
    const core::InteractableInstanceId& interactable, bool visible)
{
    if (!m_active || m_draft == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            {core::Diagnostic{.code = "room_composition.draft_closed",
                              .message = "Room composition draft is no longer active"}});
    if (m_stage_slot || (m_restricted && !m_interactable_ids.contains(interactable.text())))
        return core::Result<void, core::Diagnostics>::failure({core::Diagnostic{
            .code = "room_composition.interactable_unadmitted",
            .message = "Interactable is not admitted for Room composition mutation"}});
    const auto found = std::find_if(m_draft->interactables.begin(), m_draft->interactables.end(),
                                    [&interactable](const core::ResolvedRoomInteractable& value) {
                                        return value.interactable == interactable;
                                    });
    if (found == m_draft->interactables.end())
        return core::Result<void, core::Diagnostics>::failure({core::Diagnostic{
            .code = "room_composition.unknown_interactable",
            .message = "Interactable is not present in the Room composition draft"}});
    found->visible = visible;
    return core::Result<void, core::Diagnostics>::success();
}

namespace {
std::optional<core::StageNodePath> parse_draft_node_path(std::string_view path)
{
    if (path.empty())
        return std::nullopt;
    core::StageNodePath parsed;
    while (!path.empty()) {
        const auto slash = path.find('/');
        auto id = core::StageNodeId::create(std::string(path.substr(0, slash)));
        if (!id)
            return std::nullopt;
        parsed.push_back(std::move(id).value());
        if (slash == std::string_view::npos)
            break;
        path.remove_prefix(slash + 1);
        if (path.empty())
            return std::nullopt;
    }
    return parsed;
}

core::StageNodeResolveFields* resolve_draft_node(core::RoomPresentationDraft* draft,
                                                 const core::StageMountSlotId& slot,
                                                 std::string_view path)
{
    const auto parsed = parse_draft_node_path(path);
    if (!draft || !parsed)
        return nullptr;
    const auto stage =
        std::ranges::find(draft->stage_drafts, slot, &core::RoomStageResolveDraft::slot);
    if (stage == draft->stage_drafts.end())
        return nullptr;
    const auto node = stage->nodes.find(*parsed);
    return node == stage->nodes.end() ? nullptr : &node->second;
}
} // namespace

core::Result<void, core::Diagnostics>
RoomCompositionDraftAccess::set_stage_node_visible(const core::StageMountSlotId& slot,
                                                   std::string_view path, bool visible)
{
    auto* node = m_active && (!m_stage_slot || *m_stage_slot == slot)
                     ? resolve_draft_node(m_draft, slot, path)
                     : nullptr;
    if (!node)
        return core::Result<void, core::Diagnostics>::failure(gateway_error(
            "stage_resolve.invalid_target", "Stage resolve requires an admitted public node path"));
    node->visible = visible;
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RoomCompositionDraftAccess::set_stage_node_position(const core::StageMountSlotId& slot,
                                                    std::string_view path, Vec3 position)
{
    auto* node = m_active && (!m_stage_slot || *m_stage_slot == slot)
                     ? resolve_draft_node(m_draft, slot, path)
                     : nullptr;
    core::TransformOverride transform{};
    transform.position = position;
    if (!node || !core::valid_stage_transform_override(transform))
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("stage_resolve.invalid_target",
                          "Stage resolve requires a public node and finite position"));
    node->position = position;
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> RoomCompositionDraftAccess::set_stage_node_transform(
    const std::optional<core::StageMountSlotId>& slot, std::string_view path,
    const core::StageTransformChange& change)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto* spatial = m_project ? m_project->spatial() : m_spatial;
    if (!m_active || !m_draft || !spatial)
        return Result::failure(
            gateway_error("stage_resolve.draft_closed", "Stage draft is unavailable in this hook"));
    const auto& selected = slot ? slot : m_stage_slot;
    const core::RoomStageResolveDraft* target = nullptr;
    for (const auto& stage : m_draft->stage_drafts) {
        if ((selected && stage.slot != *selected) ||
            (m_stage_slot && stage.slot != *m_stage_slot) ||
            !resolve_draft_node(m_draft, stage.slot, path) ||
            (change.lens && !resolve_draft_node(m_draft, stage.slot, path)->camera_lens))
            continue;
        if (target)
            return Result::failure(gateway_error("stage_resolve.ambiguous_target",
                                                 "Node path matches more than one Stage"));
        target = &stage;
    }
    const auto stage = target ? spatial->stages.find(target->stage) : spatial->stages.end();
    if (stage == spatial->stages.end())
        return Result::failure(
            gateway_error("stage_resolve.invalid_target",
                          change.lens ? "A lens change requires an admitted public Camera Node path"
                                      : "Stage resolve requires an admitted public node path"));
    if (auto valid = core::validate_stage_transform_change(change, stage->second.space); !valid)
        return valid;
    const auto solved =
        core::solve_stage_look_at(stage->second, *target, *parse_draft_node_path(path), change);
    if (!solved)
        return Result::failure(solved.error());
    const auto value = core::apply_stage_transform_change({}, *solved.value_if());
    auto& node = *resolve_draft_node(m_draft, target->slot, path);
    if (change.lens) {
        if (change.lens->kind != node.camera_lens->kind)
            return Result::failure(gateway_error("stage_resolve.camera_lens_projection_mismatch",
                                                 "This Camera projection uses another lens field"));
        node.camera_lens = change.lens;
    }
    if (value.position)
        node.position = value.position;
    if (value.rotation)
        node.rotation = value.rotation;
    if (value.scale)
        node.scale = value.scale;
    return Result::success();
}

core::Result<void, core::Diagnostics>
RoomCompositionDraftAccess::set_stage_node_light(const std::optional<core::StageMountSlotId>& slot,
                                                 std::string_view path,
                                                 const core::LightOverride& patch)
{
    auto selected = slot ? slot : m_stage_slot;
    if (!selected && m_active && m_draft) {
        for (const auto& stage : m_draft->stage_drafts)
            if (const auto* node = resolve_draft_node(m_draft, stage.slot, path);
                node && node->light) {
                if (selected)
                    return core::Result<void, core::Diagnostics>::failure(gateway_error(
                        "stage_resolve.ambiguous_light", "Light path matches more than one Stage"));
                selected = stage.slot;
            }
    }
    auto* node = m_active && selected && (!m_stage_slot || *m_stage_slot == *selected)
                     ? resolve_draft_node(m_draft, *selected, path)
                     : nullptr;
    auto light =
        node && node->light ? core::apply_light_override(*node->light, patch) : std::nullopt;
    if (!light || patch == core::LightOverride{})
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("stage_resolve.invalid_light",
                          "Light patch requires an admitted Light and valid fields"));
    node->light = *light;
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RoomCompositionDraftAccess::set_stage_node_audio(const std::optional<core::StageMountSlotId>& slot,
                                                 std::string_view path,
                                                 const core::StageAudioWrite& write)
{
    using Result = core::Result<void, core::Diagnostics>;
    auto selected = slot ? slot : m_stage_slot;
    if (!selected && m_active && m_draft) {
        for (const auto& stage : m_draft->stage_drafts)
            if (const auto* node = resolve_draft_node(m_draft, stage.slot, path);
                node && node->audio_source) {
                if (selected)
                    return Result::failure(gateway_error("stage_resolve.ambiguous_audio",
                                                         "Audio path matches more than one Stage"));
                selected = stage.slot;
            }
    }
    auto* node = m_active && selected && (!m_stage_slot || *m_stage_slot == *selected)
                     ? resolve_draft_node(m_draft, *selected, path)
                     : nullptr;
    // A hook only edits its draft, so it cannot fire anything.
    if (!node || !node->audio_source || std::holds_alternative<core::StageAudioTrigger>(write) ||
        !core::accepts_stage_audio_write(*node->audio_source, write))
        return Result::failure(
            gateway_error("stage_resolve.invalid_audio",
                          "Audio playback requires an admitted Audio Source and a valid value"));
    core::merge_stage_audio(m_stage_slot ? node->stage_audio : node->room_audio, write);
    return Result::success();
}

core::Result<void, core::Diagnostics> RoomCompositionDraftAccess::set_stage_node_particle_emitting(
    const std::optional<core::StageMountSlotId>& slot, std::string_view path,
    std::optional<bool> emitting)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (!m_active || !m_draft || m_restricted)
        return Result::failure(
            gateway_error("stage_resolve.draft_closed", "Stage draft is unavailable in this hook"));
    std::optional<core::StageMountSlotId> selected = slot;
    if (!selected) {
        for (const auto& stage : m_draft->stage_drafts)
            if (const auto* node = resolve_draft_node(m_draft, stage.slot, path);
                node && node->particle_emitter) {
                if (selected)
                    return Result::failure(
                        gateway_error("stage_resolve.ambiguous_particle_emitting",
                                      "Particle Emitter path matches more than one Stage"));
                selected = stage.slot;
            }
    }
    auto* node = m_active && selected && (!m_stage_slot || *m_stage_slot == *selected)
                     ? resolve_draft_node(m_draft, *selected, path)
                     : nullptr;
    if (!node || !node->particle_emitter)
        return Result::failure(gateway_error(
            "stage_resolve.invalid_particle_emitting",
            "Particle emitting requires an admitted public Particle Emitter and a valid value"));
    auto& layer = m_stage_slot ? node->stage_particle_emitting : node->room_particle_emitting;
    layer = emitting;
    return Result::success();
}

core::Result<void, core::Diagnostics>
RoomCompositionDraftAccess::set_stage_camera(const std::optional<core::StageMountSlotId>& slot,
                                             std::string_view path,
                                             const std::optional<core::StageOutputId>& output)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto* spatial = m_project ? m_project->spatial() : m_spatial;
    if (!m_active || !m_draft || !spatial)
        return Result::failure(
            gateway_error("stage_resolve.draft_closed", "Stage draft is unavailable in this hook"));
    const auto parsed = parse_draft_node_path(path);
    const auto is_camera = [&](const core::RoomStageResolveDraft& stage) {
        const auto* node =
            parsed && stage.nodes.contains(*parsed)
                ? core::find_mounted_stage_node(*spatial, {stage.slot, stage.stage}, {{}, *parsed})
                : nullptr;
        return node && std::ranges::any_of(node->attachments, [](const auto& attachment) {
                   return std::holds_alternative<core::Camera>(attachment);
               });
    };
    const auto& selected = slot ? slot : m_stage_slot;
    core::RoomStageResolveDraft* target = nullptr;
    for (auto& stage : m_draft->stage_drafts) {
        if ((selected && stage.slot != *selected) ||
            (m_stage_slot && stage.slot != *m_stage_slot) || !is_camera(stage))
            continue;
        if (target)
            return Result::failure(gateway_error("stage_resolve.ambiguous_camera",
                                                 "Camera path matches more than one Stage"));
        target = &stage;
    }
    if (!target)
        return Result::failure(
            gateway_error("stage_resolve.invalid_camera",
                          "Camera Selection requires a public Camera Node of this draft"));
    const auto stage = spatial->stages.find(target->stage);
    const auto resolved = stage == spatial->stages.end()
                              ? std::nullopt
                              : core::resolve_stage_output(stage->second.outputs, output);
    if (!resolved)
        return Result::failure(
            gateway_error("stage_resolve.invalid_output",
                          output ? "Stage has no output named " + output->text()
                                 : "Stage has no viewport output. Name a surface output"));
    target->cameras.insert_or_assign(resolved->key, *parsed);
    return Result::success();
}

core::Result<void, core::Diagnostics>
RoomCompositionDraftAccess::set_stage_node_inputs(const std::optional<core::StageMountSlotId>& slot,
                                                  std::string_view path,
                                                  const CompositionInputArguments& arguments)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto* spatial = m_project ? m_project->spatial() : nullptr;
    if (!m_active || !m_draft || m_restricted || !spatial)
        return Result::failure(
            gateway_error("stage_resolve.draft_closed", "Stage draft is unavailable in this hook"));
    auto selected = slot ? slot : m_stage_slot;
    if (!selected) {
        for (const auto& stage : m_draft->stage_drafts)
            if (const auto* node = resolve_draft_node(m_draft, stage.slot, path);
                node && node->composition_mount) {
                if (selected)
                    return Result::failure(
                        gateway_error("stage_resolve.ambiguous_inputs",
                                      "Composition path matches more than one Stage"));
                selected = stage.slot;
            }
    }
    auto* node = selected && (!m_stage_slot || *m_stage_slot == *selected)
                     ? resolve_draft_node(m_draft, *selected, path)
                     : nullptr;
    const auto parsed = parse_draft_node_path(path);
    if (!node || !node->composition_mount || !parsed)
        return Result::failure(
            gateway_error("stage_resolve.invalid_inputs",
                          "Inputs require a public Composition mount of this draft"));
    const auto stage =
        std::ranges::find(m_draft->stage_drafts, *selected, &core::RoomStageResolveDraft::slot)
            ->stage;
    const core::StageNodeAddress address{{}, *parsed};
    const auto* mount =
        core::find_mounted_stage_node(*spatial, core::RoomStageMount{*selected, stage}, address);
    if (!mount)
        return Result::failure(
            gateway_error("stage_resolve.invalid_inputs", "Composition mount is unavailable"));
    auto change = type_composition_input_change(*spatial, *mount, arguments);
    if (!change)
        return Result::failure(std::move(change).error());
    auto& layer = m_stage_slot ? node->stage_inputs : node->room_inputs;
    // Any owner serves here, because the key only names the mount inside this check.
    const core::StageNodeKey key{
        {core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)}, *selected},
        address};
    auto prepared =
        prepare_composition_input_change(*spatial, {}, stage, key, layer, change.value());
    if (!prepared)
        return Result::failure(std::move(prepared).error());
    auto valid =
        core::validate_composition_mount_inputs(*m_project, *mount, prepared.value().saved);
    if (!valid)
        return valid;
    layer = std::move(prepared.value().saved);
    return Result::success();
}

core::Result<void, core::Diagnostics> RoomCompositionDraftAccess::set_stage_node_humanoid(
    const std::optional<core::StageMountSlotId>& slot, std::string_view path,
    core::compiled::ModelPlaybackAction action, std::optional<core::ModelGazeIntent> gaze,
    std::optional<std::vector<core::ModelIkIntent>> ik, std::optional<std::string> expression,
    std::optional<double> expression_weight)
{
    using Result = core::Result<void, core::Diagnostics>;
    using Action = core::compiled::ModelPlaybackAction;
    if (!m_active || !m_draft || m_restricted)
        return Result::failure(
            gateway_error("stage_resolve.invalid_target",
                          "Model resolve requires an active Stage or Room draft."));
    auto selected = slot ? slot : m_stage_slot;
    if (!selected) {
        for (const auto& stage : m_draft->stage_drafts)
            if (const auto* node = resolve_draft_node(m_draft, stage.slot, path);
                node && node->model) {
                if (selected)
                    return Result::failure(
                        gateway_error("stage_resolve.ambiguous_model",
                                      "Model path matches more than one Stage."));
                selected = stage.slot;
            }
    }
    auto* node = selected && (!m_stage_slot || *m_stage_slot == *selected)
                     ? resolve_draft_node(m_draft, *selected, path)
                     : nullptr;
    const auto address = parse_draft_node_path(path);
    if (!node || !node->model || !address || node->model->character ||
        (action != Action::SetGaze && action != Action::ClearGaze && action != Action::SetIk &&
         action != Action::ClearIk && action != Action::SetExpression))
        return Result::failure(
            gateway_error("stage_resolve.invalid_model",
                          "Resolve requires a standalone Model and a humanoid intent."));
    core::compiled::ModelPlaybackCommand command{.target = {*selected, {{}, *address}},
                                                 .action = action,
                                                 .gaze = std::move(gaze),
                                                 .ik = std::move(ik),
                                                 .expression = std::move(expression),
                                                 .expression_weight = expression_weight};
    const auto checked = core::apply_model_playback_command(*node->model, nullptr, command);
    if (!checked)
        return Result::failure(checked.error());
    auto derived = std::make_shared<core::Model>(*node->model);
    switch (action) {
    case Action::SetGaze:
        derived->gaze = command.gaze;
        break;
    case Action::ClearGaze:
        derived->gaze.reset();
        break;
    case Action::SetIk:
        derived->ik = *command.ik;
        break;
    case Action::ClearIk:
        derived->ik.clear();
        break;
    case Action::SetExpression:
        derived->expression_weights.insert_or_assign(*command.expression,
                                                     *command.expression_weight);
        break;
    default:
        return Result::failure(
            gateway_error("stage_resolve.invalid_model", "Invalid Model action."));
    }
    node->model = std::move(derived);
    return Result::success();
}

RuntimeCommandGateway::RuntimeCommandGateway(const core::CompiledProject& project,
                                             core::SessionState& state, RuntimeWorld& world,
                                             CapabilityGeneration generation) noexcept
    : m_project(project), m_state(state), m_world(world), m_generation(generation)
{
}

core::Result<core::ProjectDefinitionSummary, core::Diagnostics>
RuntimeCommandGateway::definition(core::ProjectDefinitionKind kind, std::string id) const
{
    using Result = core::Result<core::ProjectDefinitionSummary, core::Diagnostics>;
    switch (kind) {
    case core::ProjectDefinitionKind::Room: {
        auto parsed = core::RoomId::create(std::move(id));
        const auto* parsed_id = parsed.value_if();
        const auto* value = parsed_id ? m_world.resolved_configuration(*parsed_id) : nullptr;
        return value ? Result::success(summary(kind, *value))
                     : Result::failure(gateway_error("runtime.unknown_room",
                                                     "Room definition is missing or invalid"));
    }
    case core::ProjectDefinitionKind::Scene: {
        auto parsed = core::SceneId::create(std::move(id));
        const auto* parsed_id = parsed.value_if();
        const auto* value = parsed_id ? m_project.find_scene(*parsed_id) : nullptr;
        return value ? Result::success(summary(kind, *value))
                     : Result::failure(gateway_error("runtime.unknown_scene",
                                                     "Scene definition is missing or invalid"));
    }
    case core::ProjectDefinitionKind::Dialogue: {
        auto parsed = core::DialogueId::create(std::move(id));
        const auto* parsed_id = parsed.value_if();
        const auto* value = parsed_id ? m_project.find_dialogue(*parsed_id) : nullptr;
        return value ? Result::success(summary(kind, *value))
                     : Result::failure(gateway_error("runtime.unknown_dialogue",
                                                     "Dialogue definition is missing or invalid"));
    }
    case core::ProjectDefinitionKind::Character: {
        auto parsed = core::CharacterId::create(std::move(id));
        const auto* parsed_id = parsed.value_if();
        const auto* value = parsed_id ? m_world.resolved_configuration(*parsed_id) : nullptr;
        return value ? Result::success(summary(kind, *value))
                     : Result::failure(gateway_error("runtime.unknown_character",
                                                     "Character definition is missing or invalid"));
    }
    case core::ProjectDefinitionKind::Interactable: {
        auto parsed = core::InteractableInstanceId::create(std::move(id));
        const auto* parsed_id = parsed.value_if();
        const auto* value = parsed_id ? m_world.resolved_configuration(*parsed_id) : nullptr;
        return value ? Result::success(summary(kind, *value))
                     : Result::failure(
                           gateway_error("runtime.unknown_interactable",
                                         "Interactable definition is missing or invalid"));
    }
    case core::ProjectDefinitionKind::Verb: {
        auto parsed = core::VerbId::create(std::move(id));
        const auto* parsed_id = parsed.value_if();
        const auto* value = parsed_id ? m_project.find_verb(*parsed_id) : nullptr;
        return value ? Result::success(summary(kind, *value))
                     : Result::failure(gateway_error("runtime.unknown_verb",
                                                     "Verb definition is missing or invalid"));
    }
    case core::ProjectDefinitionKind::Interaction: {
        auto parsed = core::InteractionId::create(std::move(id));
        const auto* parsed_id = parsed.value_if();
        const auto* value = parsed_id ? m_project.find_interaction(*parsed_id) : nullptr;
        return value
                   ? Result::success(summary(kind, *value))
                   : Result::failure(gateway_error("runtime.unknown_interaction",
                                                   "Interaction definition is missing or invalid"));
    }
    case core::ProjectDefinitionKind::Map: {
        auto parsed = core::MapId::create(std::move(id));
        const auto* parsed_id = parsed.value_if();
        const auto* value = parsed_id ? m_project.find_map(*parsed_id) : nullptr;
        return value ? Result::success(summary(kind, *value))
                     : Result::failure(gateway_error("runtime.unknown_map",
                                                     "Map definition is missing or invalid"));
    }
    }
    return Result::failure(
        gateway_error("runtime.invalid_definition_kind", "Definition kind is invalid"));
}

core::Result<bool, core::Diagnostics>
RuntimeCommandGateway::profile_unlocked(const core::UnlockId& id) const
{
    using Result = core::Result<bool, core::Diagnostics>;
    if (!m_profile)
        return Result::failure(
            gateway_error("runtime.profile_unavailable", "No active Player Profile is available"));
    if (!m_project.profile_declarations().unlocks.contains(id))
        return Result::failure(gateway_error("player_profile.unknown_unlock", id.text()));
    return Result::success(m_profile->state().unlocked().contains(id));
}

core::Result<core::PersistableValue, core::Diagnostics>
RuntimeCommandGateway::profile_property(const core::ProfilePropertyId& id) const
{
    using Result = core::Result<core::PersistableValue, core::Diagnostics>;
    if (!m_profile)
        return Result::failure(
            gateway_error("runtime.profile_unavailable", "No active Player Profile is available"));
    const auto& properties = m_profile->state().properties();
    const auto value = properties.find(id);
    if (value == properties.end())
        return Result::failure(gateway_error("player_profile.unknown_property", id.text()));
    return Result::success(value->second);
}

core::Result<core::LayoutStateShape, core::Diagnostics>
RuntimeCommandGateway::profile_property_shape(const core::ProfilePropertyId& id) const
{
    using Result = core::Result<core::LayoutStateShape, core::Diagnostics>;
    if (!m_profile)
        return Result::failure(
            gateway_error("runtime.profile_unavailable", "No active Player Profile is available"));
    const auto& properties = m_project.profile_declarations().properties;
    const auto definition = properties.find(id);
    if (definition == properties.end())
        return Result::failure(gateway_error("player_profile.unknown_property", id.text()));
    return Result::success(definition->second.shape);
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::unlock_profile_entry(const core::UnlockId& id)
{
    if (!m_profile)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.profile_unavailable", "No active Player Profile is available"));
    return m_profile->unlock(id);
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::set_profile_property(const core::ProfilePropertyId& id,
                                            core::PersistableValue value)
{
    if (!m_profile)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.profile_unavailable", "No active Player Profile is available"));
    return m_profile->set_property(id, std::move(value));
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::clear_profile_property(const core::ProfilePropertyId& id)
{
    if (!m_profile)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.profile_unavailable", "No active Player Profile is available"));
    return m_profile->clear_property(id);
}

core::Result<core::RuntimeValue, core::Diagnostics>
RuntimeCommandGateway::global_property(const core::PropertyId& id) const
{
    auto resolved = global_property_lookup(id);
    const auto* lookup = resolved.value_if();
    if (lookup == nullptr)
        return core::Result<core::RuntimeValue, core::Diagnostics>::failure(resolved.error());
    const auto* value = std::get_if<core::RuntimeValue>(lookup);
    if (value == nullptr)
        return core::Result<core::RuntimeValue, core::Diagnostics>::failure(gateway_error(
            "runtime.missing_global_property", "Global Property resolved without a value"));
    return core::Result<core::RuntimeValue, core::Diagnostics>::success(*value);
}

core::Result<core::PropertyLookupResult, core::Diagnostics>
RuntimeCommandGateway::global_property_lookup(const core::PropertyId& id) const
{
    core::PropertyResolver resolver(m_project, m_state);
    return resolver.get_global(id);
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::validate_controller_property(
    const core::ControllerPropertyCommand& command,
    std::span<const core::ControllerCommand> prior) const
{
    if (prior.empty()) {
        core::PropertyResolver resolver(m_project, m_state);
        return command.owner
                   ? resolver.validate_write(*command.owner, command.property, command.value)
                   : resolver.validate_global_write(command.property, command.value);
    }
    auto candidate = controller_candidate(prior);
    if (!candidate)
        return core::Result<void, core::Diagnostics>::failure(std::move(candidate).error());
    core::PropertyResolver resolver(m_project, candidate.value());
    return command.owner ? resolver.validate_write(*command.owner, command.property, command.value)
                         : resolver.validate_global_write(command.property, command.value);
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::validate_controller_stage_mount(core::StageOccurrenceId owner,
                                                       const core::StageId& stage) const
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto* graph = m_project.feature_contract();
    if (!m_services || !graph)
        return Result::failure(gateway_error("spatial.resource_not_admitted",
                                             "Controller has no Stage resource allowlist"));
    auto allowed = graph->controller_allowlist(m_services->controller_stage_snapshot(), owner);
    if (!allowed)
        return Result::failure(std::move(allowed).error());
    if (!allowed.value().admitted.contains(core::FeatureDependency{stage}))
        return Result::failure(gateway_error("spatial.resource_not_admitted",
                                             "Controller Stage is not admitted: " + stage.text()));
    return Result::success();
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::validate_controller_state_command(
    const core::ControllerStateCommand& command,
    std::span<const core::ControllerCommand> prior) const
{
    if (const auto* move = std::get_if<core::ControllerMoveOffscreen>(&command)) {
        auto observation = interactable_visibility(move->instance);
        if (!observation)
            return core::Result<void, core::Diagnostics>::failure(std::move(observation).error());
        if (observation.value().visible || observation.value().revision.number() != move->revision)
            return core::Result<void, core::Diagnostics>::failure(
                gateway_error("runtime.stale_visibility_revision",
                              "Off-screen relocation requires a current invisible Interactable"));
    }
    auto candidate = controller_candidate(prior);
    if (!candidate)
        return core::Result<void, core::Diagnostics>::failure(std::move(candidate).error());
    return apply_controller_state_command(m_project, candidate.value(), command,
                                          m_world.drop_move_source());
}

namespace {
using WorldResult = core::Result<core::ControllerWorldResult, core::Diagnostics>;

WorldResult apply_controller_world(const core::CompiledProject& project, core::SessionState& state,
                                   const core::ControllerWorldOperation& operation,
                                   const DropMoveSource& drop_source)
{
    RuntimeWorld world(project, state);
    world.bind_drop_move_source(drop_source);
    const auto convert = [](auto result) -> WorldResult {
        if (!result)
            return WorldResult::failure(std::move(result).error());
        using R = std::decay_t<decltype(result)>;
        if constexpr (std::is_same_v<R, core::Result<void, core::Diagnostics>>)
            return WorldResult::success(std::monostate{});
        else
            return WorldResult::success(std::move(result).value());
    };
    return std::visit(
        [&](const auto& item) -> WorldResult {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, core::ControllerCreateCharacter>) {
                return convert(
                    world.create_character(item.source, item.location, item.enabled, item.visible));
            } else if constexpr (std::is_same_v<T, core::ControllerCreateQuantity>) {
                // Bound the native work of one non-yielding Lua call even for non-stackable
                // definitions.
                const auto* definition = project.find_interactable_definition(item.definition);
                if (definition) {
                    const auto limit = definition->stackable
                                           ? definition->stack_limit.value_or(
                                                 core::compiled::max_interactable_quantity)
                                           : 1;
                    if (limit == 0 || item.quantity / limit + (item.quantity % limit != 0) > 4096)
                        return WorldResult::failure(
                            gateway_error("runtime.controller_quantity_budget",
                                          "Controller quantity creation exceeds the per-command "
                                          "instance budget"));
                }
                return convert(world.create_interactable_quantity(item.definition, item.quantity,
                                                                  item.location, item.enabled,
                                                                  item.visible, item.presentation));
            } else if constexpr (std::is_same_v<T, core::ControllerSplitQuantity>) {
                return convert(world.split_interactable_quantity(item.source, item.quantity));
            } else if constexpr (std::is_same_v<T, core::ControllerMergeQuantity>) {
                return convert(world.merge_interactable_quantities(item.receiver, item.donor));
            } else if constexpr (std::is_same_v<T, core::ControllerTransferQuantity>) {
                return std::visit(
                    [&](const auto& source) {
                        return convert(world.transfer_interactable_quantity(source, item.quantity,
                                                                            item.location));
                    },
                    item.source);
            } else if constexpr (std::is_same_v<T, core::ControllerAddQuantity>) {
                const auto* definition = project.find_interactable_definition(item.definition);
                if (definition) {
                    const auto limit = definition->stackable
                                           ? definition->stack_limit.value_or(
                                                 core::compiled::max_interactable_quantity)
                                           : 1;
                    if (limit == 0 || item.quantity / limit + (item.quantity % limit != 0) > 4096)
                        return WorldResult::failure(
                            gateway_error("runtime.controller_quantity_budget",
                                          "Controller quantity addition exceeds the per-command "
                                          "instance budget"));
                }
                return convert(
                    world.add_interactable_quantity(item.definition, item.quantity, item.location));
            } else if constexpr (std::is_same_v<T, core::ControllerConsumeQuantity>) {
                return std::visit(
                    [&](const auto& source) {
                        return convert(world.consume_interactable_quantity(source, item.quantity));
                    },
                    item.source);
            } else {
                if (std::holds_alternative<core::RoomId>(item.instance))
                    return WorldResult::failure(
                        gateway_error("runtime.controller_instance_denied",
                                      "Controller instance mutations are restricted to Characters "
                                      "and Interactables"));
                if constexpr (std::is_same_v<T, core::ControllerDestroyInstance>)
                    return convert(world.destroy(item.instance));
                else if constexpr (std::is_same_v<T, core::ControllerReplaceConfiguration>)
                    return std::visit(
                        [&](const auto& instance) {
                            return convert(
                                world.replace_structural_configuration(instance, item.source));
                        },
                        item.instance);
                else
                    return std::visit(
                        [&](const auto& instance) {
                            return convert(world.clear_structural_configuration(instance));
                        },
                        item.instance);
            }
        },
        operation);
}
} // namespace

core::Result<core::SessionState, core::Diagnostics>
RuntimeCommandGateway::controller_candidate(std::span<const core::ControllerCommand> prior) const
{
    using Result = core::Result<core::SessionState, core::Diagnostics>;
    auto candidate = m_state;
    core::PropertyResolver resolver(m_project, candidate);
    for (const auto& command : prior) {
        auto applied = std::visit(
            [&](const auto& item) -> core::Result<void, core::Diagnostics> {
                using T = std::decay_t<decltype(item)>;
                if constexpr (std::is_same_v<T, core::ControllerPropertyCommand>) {
                    if (item.owner)
                        return item.value ? resolver.set(*item.owner, item.property, *item.value)
                                          : resolver.unset(*item.owner, item.property);
                    return item.value ? resolver.set_global(item.property, *item.value)
                                      : resolver.unset_global(item.property);
                } else if constexpr (std::is_same_v<T, core::ControllerStateCommand>) {
                    return apply_controller_state_command(m_project, candidate, item,
                                                          m_world.drop_move_source());
                } else if constexpr (std::is_same_v<T, core::ControllerTransformCommand>) {
                    return candidate.set_stage_node_transform(m_project, item.key, item.transform);
                } else if constexpr (std::is_same_v<T, core::ControllerLightCommand>) {
                    return candidate.set_stage_node_light(m_project, item.key, item.patch);
                } else if constexpr (std::is_same_v<T, core::ControllerStageParametersCommand>) {
                    return candidate.set_stage_node_parameters(m_project, item.key, item.patch);
                } else if constexpr (std::is_same_v<T, core::ControllerModelCommand>) {
                    const auto* node = m_services
                                           ? core::mounted_stage_node(
                                                 m_services->controller_stage_snapshot(), item.key)
                                           : nullptr;
                    if (!node)
                        return core::Result<void, core::Diagnostics>::failure(
                            gateway_error("model.invalid_target", "Model target is unavailable."));
                    return apply_controller_model_command(
                        m_project, candidate, *node, item,
                        item.command.fade_ms ? m_services->model_playback_source(item.key).get()
                                             : nullptr);
                } else if constexpr (std::is_same_v<T, core::ControllerTransition>) {
                    return core::Result<void, core::Diagnostics>::failure(
                        gateway_error("runtime.controller_transition_not_last",
                                      "A Controller transition must be last"));
                } else {
                    return core::Result<void, core::Diagnostics>::success();
                }
            },
            command);
        if (!applied)
            return Result::failure(std::move(applied).error());
    }
    return Result::success(std::move(candidate));
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::apply_controller_model_command(
    const core::CompiledProject& project, core::SessionState& state,
    const core::MountedStageNode& node, const core::ControllerModelCommand& command,
    const core::ModelPoseInputs* source)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (node.transient || node.occurrence != command.occurrence || node.key != command.key ||
        command.command.target.slot != node.key.mount.slot ||
        command.command.target.address != node.key.address)
        return Result::failure(gateway_error("model.invalid_target", "Stale Model target."));
    const core::Model* model = nullptr;
    for (const auto& attachment : node.attachments)
        if (const auto* value = std::get_if<core::Model>(&attachment)) {
            if (model)
                return Result::failure(gateway_error("model.ambiguous_target", "Ambiguous Model."));
            model = value;
        }
    if (!model)
        return Result::failure(gateway_error("model.invalid_target", "Stage Node has no Model."));
    const auto& previous = state.model_playback_state();
    const auto found = previous.find(node.key);
    auto next = core::apply_model_playback_command(
        *model, found == previous.end() ? nullptr : &found->second, command.command, false, source);
    if (!next)
        return Result::failure(std::move(next).error());
    return state.set_model_playback(project, node.key, std::move(next).value());
}

core::Result<core::ControllerWorldCommand, core::Diagnostics>
RuntimeCommandGateway::prepare_controller_world_command(
    std::span<const core::ControllerCommand> prior, core::ControllerWorldOperation operation) const
{
    using Result = core::Result<core::ControllerWorldCommand, core::Diagnostics>;
    auto candidate = controller_candidate(prior);
    if (!candidate)
        return Result::failure(std::move(candidate).error());
    auto expected =
        apply_controller_world(m_project, candidate.value(), operation, m_world.drop_move_source());
    if (!expected)
        return Result::failure(std::move(expected).error());
    return Result::success({std::move(operation), std::move(expected).value()});
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::apply_controller_state_command(
    const core::CompiledProject& project, core::SessionState& state,
    const core::ControllerStateCommand& command, const DropMoveSource& drop_source)
{
    return std::visit(
        [&](const auto& item) -> core::Result<void, core::Diagnostics> {
            using T = std::decay_t<decltype(item)>;
            using Result = core::Result<void, core::Diagnostics>;
            if constexpr (std::is_same_v<T, core::ControllerMoveInteractable>) {
                RuntimeWorld world(project, state);
                world.bind_drop_move_source(drop_source);
                return world.move_interactable(item.instance, item.location,
                                               item.require_drop
                                                   ? InteractableRoomPresentationPolicy::Drop
                                                   : InteractableRoomPresentationPolicy::Resolve,
                                               item.drop);
            } else if constexpr (std::is_same_v<T, core::ControllerMoveOffscreen>) {
                RuntimeWorld world(project, state);
                return world.move_interactable_to_slot(item.instance, item.room, item.mount,
                                                       item.node);
            } else if constexpr (std::is_same_v<T, core::ControllerMoveCharacter>) {
                RuntimeWorld world(project, state);
                return world.move_character(item.character, item.location);
            } else if constexpr (std::is_same_v<T, core::ControllerMountStage>) {
                auto valid = require_gameplay_owner(project, state, item.mount.key.owner);
                return valid ? state.upsert_mounted_stage(project, item.mount) : valid;
            } else if constexpr (std::is_same_v<T, core::ControllerUnmountStage>) {
                auto valid = require_gameplay_owner(project, state, item.key.owner);
                return valid ? state.remove_mounted_stage(item.key) : valid;
            } else if constexpr (std::is_same_v<T, core::ControllerMountLayout>) {
                if (item.entrance && item.entrance->duration.count() <= 0)
                    return Result::failure(gateway_error("runtime.invalid_layout_transition",
                                                         "Layout fade duration must be positive"));
                auto valid = require_gameplay_owner(project, state, item.mount.owner);
                return valid ? state.upsert_mounted_layout(project, item.mount) : valid;
            } else if constexpr (std::is_same_v<T, core::ControllerUnmountLayout>) {
                if (item.exit && item.exit->duration.count() <= 0)
                    return Result::failure(gateway_error("runtime.invalid_layout_transition",
                                                         "Layout fade duration must be positive"));
                auto valid = require_gameplay_owner(project, state, item.owner);
                return valid ? state.remove_mounted_layout(item.key, item.owner) : valid;
            } else if constexpr (std::is_same_v<T, core::ControllerReservedLayout>) {
                if (item.slot > core::compiled::LayoutSlot::Custom)
                    return Result::failure(
                        gateway_error("runtime.invalid_layout_slot", "Layout slot is invalid"));
                return item.layout ? state.set_layout(project, item.slot, *item.layout)
                                   : state.clear_layout(item.slot);
            } else if constexpr (std::is_same_v<T, core::ControllerSetAudio>) {
                auto valid = require_gameplay_owner(project, state, item.value.owner);
                return valid ? state.admit_desired_audio(project, item.value) : valid;
            } else if constexpr (std::is_same_v<T, core::ControllerRemoveAudio>) {
                auto valid = require_gameplay_owner(project, state, item.owner);
                return valid ? state.remove_desired_audio(item.instance, item.owner) : valid;
            } else if constexpr (std::is_same_v<T, core::ControllerRemoveAudioPurpose>) {
                auto valid = require_gameplay_owner(project, state, item.owner);
                return valid ? state.remove_desired_audio_purpose(item.purpose, item.owner) : valid;
            } else if constexpr (std::is_same_v<T, core::ControllerWorldCommand>) {
                auto applied = apply_controller_world(project, state, item.operation, drop_source);
                if (!applied)
                    return Result::failure(std::move(applied).error());
                if (applied.value() != item.expected)
                    return Result::failure(gateway_error(
                        "runtime.controller_world_result_changed",
                        "Controller world operation no longer produces its predicted result"));
                return Result::success();
            }
        },
        command);
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::validate_controller_transition(
    const core::ControllerTransition& transition,
    std::span<const core::ControllerCommand> prior) const
{
    auto candidate = controller_candidate(prior);
    if (!candidate)
        return core::Result<void, core::Diagnostics>::failure(std::move(candidate).error());
    return apply_controller_transition(m_project, candidate.value(), transition);
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::validate_controller_audio(const core::ControllerAudioCommand& command) const
{
    return validate_controller_audio(m_project, command);
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::validate_controller_audio(const core::CompiledProject& project,
                                                 const core::ControllerAudioCommand& command)
{
    using Result = core::Result<void, core::Diagnostics>;
    const bool playing = command.action == core::compiled::AudioAction::Play ||
                         command.action == core::compiled::AudioAction::FadeIn;
    if (command.action > core::compiled::AudioAction::FadeOut ||
        command.purpose > core::compiled::AudioPurpose::UiSound ||
        command.pause_policy > core::compiled::AudioPausePolicy::Unscaled ||
        command.causality > core::compiled::AudioCausality::Disposable ||
        command.skip_behavior > core::compiled::AudioSkipBehavior::Play ||
        command.fade.count() < 0 || !std::isfinite(command.gain) || command.gain < 0 ||
        command.gain > 1 || !std::isfinite(command.pan) || command.pan < -1 || command.pan > 1 ||
        playing != command.asset.has_value() ||
        (command.spatial_binding &&
         (!playing || !core::compiled::valid_audio_spatial_binding(*command.spatial_binding,
                                                                   command.purpose, command.pan))))
        return Result::failure(
            gateway_error("runtime.invalid_audio_request", "Invalid Controller audio request"));
    if (command.asset) {
        const auto* asset = project.find_asset(*command.asset);
        if (!asset || asset->kind != core::compiled::AssetKind::Audio)
            return Result::failure(gateway_error("runtime.invalid_audio_asset",
                                                 "Controller audio requires an Audio Asset"));
    }
    if ((command.skip_behavior == core::compiled::AudioSkipBehavior::Play &&
         command.causality != core::compiled::AudioCausality::Causal) ||
        (command.purpose == core::compiled::AudioPurpose::UiSound &&
         (!playing || command.causality != core::compiled::AudioCausality::Disposable ||
          command.pause_policy != core::compiled::AudioPausePolicy::Unscaled)))
        return Result::failure(
            gateway_error("runtime.invalid_audio_causality", "Invalid Controller audio causality"));
    return Result::success();
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::apply_controller_transition(const core::CompiledProject& project,
                                                   core::SessionState& state,
                                                   const core::ControllerTransition& transition)
{
    using Result = core::Result<void, core::Diagnostics>;
    if (state.gameplay_paused() || state.execution_fault() ||
        (!state.flow_stack().empty() &&
         std::holds_alternative<core::RoomTransitionFrame>(state.flow_stack().back())))
        return Result::failure(
            gateway_error("runtime.controller_transition_unavailable",
                          "Controller transition requires settled, unpaused gameplay"));
    RuntimeWorld world(project, state);
    core::FlowExecutor flow(project, state, world);
    auto changed = std::visit(
        [&](const auto& item) -> Result {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, core::ControllerNavigate>) {
                const auto* mode = std::get_if<core::RoomMode>(&state.mode());
                const auto* room = mode && mode->room == item.exit.room
                                       ? world.resolved_configuration(mode->room)
                                       : nullptr;
                if (room) {
                    const auto selected = std::ranges::find(room->exits, item.exit.exit_id,
                                                            &core::compiled::RoomExit::id);
                    if (selected != room->exits.end())
                        return flow.start_navigation(selected->target, item.exit);
                }
                return Result::failure(
                    gateway_error("runtime.invalid_navigation",
                                  "Controller navigation requires an exit from the active Room"));
            } else if constexpr (std::is_same_v<T, core::ControllerStartTransient>) {
                return std::visit([&](const auto& target) { return flow.start_transient(target); },
                                  item.target);
            } else if constexpr (std::is_same_v<T, core::ControllerCallChild>) {
                if (state.flow_stack().empty() || state.blocker())
                    return Result::failure(
                        gateway_error("runtime.invalid_child_request",
                                      "Controller child Flow requires an unblocked active frame"));
                const auto position = core::flow_frame_position(state.flow_stack().back());
                return std::visit(
                    [&](const auto& target) -> Result {
                        if constexpr (std::is_same_v<std::decay_t<decltype(target)>, core::SceneId>)
                            return flow.call_child(target, position);
                        else
                            return flow.call_child(target, std::nullopt, position);
                    },
                    item.target);
            } else {
                // Replacing an active causal invocation would abandon its host-owned completion.
                if (state.blocker() &&
                    !std::holds_alternative<core::InputFlowBlocker>(*state.blocker()))
                    return Result::failure(gateway_error(
                        "runtime.controller_transition_unavailable",
                        "Controller Flow replacement cannot abandon a causal blocker"));
                return flow.apply_target(item.target);
            }
        },
        transition);
    if (!changed)
        return changed;
    // Admit initial Scene Stage resources before running the new Scene's instructions.
    if (!state.flow_stack().empty())
        if (const auto* scene = std::get_if<core::SceneFrame>(&state.flow_stack().back());
            scene && !scene->position.stage_initialized)
            return flow.mark_scene_stage_initialized(scene->scene);
    return Result::success();
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::set_global_property(const core::PropertyId& id, core::RuntimeValue value)
{
    const auto before = global_property(id);
    core::PropertyResolver resolver(m_project, m_state);
    auto changed = resolver.set_global(id, std::move(value));
    if (!changed)
        return changed;
    const auto after = global_property(id);
    const auto* before_value = before.value_if();
    const auto* after_value = after.value_if();
    if (before_value == nullptr || after_value == nullptr || *before_value != *after_value)
        record_structural_mutation();
    return changed;
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::unset_global_property(const core::PropertyId& id)
{
    const auto before = global_property(id);
    core::PropertyResolver resolver(m_project, m_state);
    auto changed = resolver.unset_global(id);
    if (!changed)
        return changed;
    const auto after = global_property(id);
    const auto* before_value = before.value_if();
    const auto* after_value = after.value_if();
    if (before_value == nullptr || after_value == nullptr || *before_value != *after_value)
        record_structural_mutation();
    return changed;
}

core::Result<core::PropertyLookupResult, core::Diagnostics>
RuntimeCommandGateway::property(const core::PropertyOwnerRef& owner,
                                const core::PropertyId& property_id) const
{
    return std::visit(
        [this, &property_id](
            const auto& id) -> core::Result<core::PropertyLookupResult, core::Diagnostics> {
            using T = std::decay_t<decltype(id)>;
            if constexpr (std::is_same_v<T, core::RoomId> || std::is_same_v<T, core::CharacterId> ||
                          std::is_same_v<T, core::InteractableInstanceId>) {
                return m_world.resolve_property(id, property_id);
            } else {
                core::PropertyResolver resolver(m_project, m_state);
                return resolver.get(core::PropertyOwnerRef{id}, property_id);
            }
        },
        owner);
}

core::Result<bool, core::Diagnostics>
RuntimeCommandGateway::has_trait(const core::PropertyOwnerRef& owner,
                                 const core::TraitId& trait) const
{
    return std::visit(
        [this, &trait](const auto& id) -> core::Result<bool, core::Diagnostics> {
            using T = std::decay_t<decltype(id)>;
            if constexpr (std::is_same_v<T, core::RoomId> || std::is_same_v<T, core::CharacterId> ||
                          std::is_same_v<T, core::InteractableInstanceId>) {
                const auto* configuration = m_world.resolved_configuration(id);
                if (configuration == nullptr)
                    return core::Result<bool, core::Diagnostics>::failure(gateway_error(
                        "runtime.unknown_property_owner", "Gameplay Instance is not live"));
                return core::Result<bool, core::Diagnostics>::success(
                    std::find(configuration->identity.traits.begin(),
                              configuration->identity.traits.end(),
                              trait) != configuration->identity.traits.end());
            } else {
                return core::Result<bool, core::Diagnostics>::failure(
                    gateway_error("runtime.unsupported_trait_owner",
                                  "Trait query supports Room, Character, and Interactable owners"));
            }
        },
        owner);
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::set_property(core::PropertyOwnerRef owner, core::PropertyId property_id,
                                    core::RuntimeValue value)
{
    const auto target = core::property_target(owner);
    const auto* before = m_state.property_override(target, property_id);
    const auto before_value = before ? std::optional<core::RuntimeValue>{*before} : std::nullopt;
    core::PropertyResolver resolver(m_project, m_state);
    auto changed = resolver.set(owner, property_id, std::move(value));
    if (!changed)
        return changed;
    const auto* after = m_state.property_override(target, property_id);
    if (before_value != (after ? std::optional<core::RuntimeValue>{*after} : std::nullopt))
        record_structural_mutation();
    return changed;
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::unset_property(const core::PropertyOwnerRef& owner,
                                      const core::PropertyId& property_id)
{
    const bool existed =
        m_state.property_override(core::property_target(owner), property_id) != nullptr;
    core::PropertyResolver resolver(m_project, m_state);
    auto changed = resolver.unset(owner, property_id);
    if (changed && existed)
        record_structural_mutation();
    return changed;
}

core::Result<core::RoomId, core::Diagnostics>
RuntimeCommandGateway::create_room(RuntimeInstanceConfigurationRequest source)
{
    auto created = m_world.create_room(std::move(source));
    if (created)
        record_structural_mutation();
    return created;
}

core::Result<core::CharacterId, core::Diagnostics>
RuntimeCommandGateway::create_character(RuntimeInstanceConfigurationRequest source,
                                        core::CharacterWorldLocation location, bool enabled,
                                        bool visible)
{
    auto created =
        m_world.create_character(std::move(source), std::move(location), enabled, visible);
    if (created)
        record_structural_mutation();
    return created;
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeCommandGateway::create_interactable_quantity(core::InteractableDefinitionId definition,
                                                    std::uint64_t quantity,
                                                    core::compiled::InteractableLocation location,
                                                    bool enabled, bool visible,
                                                    InteractableRoomPresentationPolicy presentation)
{
    auto result = m_world.create_interactable_quantity(definition, quantity, std::move(location),
                                                       enabled, visible, presentation);
    if (const auto* mutation = result.value_if();
        mutation != nullptr && changes_interactable_quantities(*mutation))
        record_structural_mutation();
    return result;
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeCommandGateway::split_interactable_quantity(core::InteractableInstanceId source,
                                                   std::uint64_t quantity)
{
    auto result = m_world.split_interactable_quantity(source, quantity);
    if (const auto* mutation = result.value_if();
        mutation != nullptr && changes_interactable_quantities(*mutation))
        record_structural_mutation();
    return result;
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeCommandGateway::merge_interactable_quantities(core::InteractableInstanceId receiver,
                                                     core::InteractableInstanceId donor)
{
    auto result = m_world.merge_interactable_quantities(receiver, donor);
    if (const auto* mutation = result.value_if();
        mutation != nullptr && changes_interactable_quantities(*mutation))
        record_structural_mutation();
    return result;
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeCommandGateway::transfer_interactable_quantity(core::InteractableInstanceId source,
                                                      std::uint64_t quantity,
                                                      core::compiled::InteractableLocation location)
{
    auto result = m_world.transfer_interactable_quantity(source, quantity, std::move(location));
    if (const auto* mutation = result.value_if();
        mutation != nullptr && changes_interactable_quantities(*mutation))
        record_structural_mutation();
    return result;
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeCommandGateway::transfer_interactable_quantity(InteractableQuantityFilter filter,
                                                      std::uint64_t quantity,
                                                      core::compiled::InteractableLocation location)
{
    auto result = m_world.transfer_interactable_quantity(filter, quantity, std::move(location));
    if (const auto* mutation = result.value_if();
        mutation != nullptr && changes_interactable_quantities(*mutation))
        record_structural_mutation();
    return result;
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeCommandGateway::add_interactable_quantity(core::InteractableDefinitionId definition,
                                                 std::uint64_t quantity,
                                                 core::compiled::InteractableLocation location)
{
    auto result = m_world.add_interactable_quantity(definition, quantity, std::move(location));
    if (const auto* mutation = result.value_if();
        mutation != nullptr && changes_interactable_quantities(*mutation))
        record_structural_mutation();
    return result;
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeCommandGateway::consume_interactable_quantity(core::InteractableInstanceId instance,
                                                     std::uint64_t quantity)
{
    auto result = m_world.consume_interactable_quantity(instance, quantity);
    if (const auto* mutation = result.value_if();
        mutation != nullptr && changes_interactable_quantities(*mutation))
        record_structural_mutation();
    return result;
}

core::Result<InteractableQuantityMutation, core::Diagnostics>
RuntimeCommandGateway::consume_interactable_quantity(InteractableQuantityFilter filter,
                                                     std::uint64_t quantity)
{
    auto result = m_world.consume_interactable_quantity(filter, quantity);
    if (const auto* mutation = result.value_if();
        mutation != nullptr && changes_interactable_quantities(*mutation))
        record_structural_mutation();
    return result;
}

core::Result<std::uint64_t, core::Diagnostics>
RuntimeCommandGateway::aggregate_interactable_quantity(
    const InteractableQuantityFilter& filter) const
{
    return m_world.aggregate_interactable_quantity(filter);
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::replace_instance_configuration(core::GameplayInstanceRef instance,
                                                      RuntimeInstanceConfigurationRequest source)
{
    auto result = std::visit(
        [&](const auto& id) {
            return m_world.replace_structural_configuration(id, std::move(source));
        },
        instance);
    if (result)
        record_structural_mutation();
    return result;
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::clear_instance_configuration(core::GameplayInstanceRef instance)
{
    auto result = std::visit(
        [&](const auto& id) { return m_world.clear_structural_configuration(id); }, instance);
    if (result)
        record_structural_mutation();
    return result;
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::retarget_room_exit(core::RoomId room, core::RoomExitId exit,
                                          core::RoomId target)
{
    auto result = m_world.retarget_room_exit(room, exit, target);
    if (result)
        record_structural_mutation();
    return result;
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::destroy_instance(core::GameplayInstanceRef instance)
{
    auto result = m_world.destroy(instance);
    if (result)
        record_structural_mutation();
    return result;
}

core::Result<core::RuntimeInstanceProvenance, core::Diagnostics>
RuntimeCommandGateway::instance_provenance(const core::GameplayInstanceRef& instance) const
{
    const auto* value = m_world.provenance(instance);
    return value != nullptr
               ? core::Result<core::RuntimeInstanceProvenance, core::Diagnostics>::success(*value)
               : core::Result<core::RuntimeInstanceProvenance, core::Diagnostics>::failure(
                     gateway_error("runtime.unknown_gameplay_instance",
                                   "Gameplay Instance is not live"));
}

core::Result<core::compiled::InteractableLocation, core::Diagnostics>
RuntimeCommandGateway::interactable_location(const core::InteractableInstanceId& interactable) const
{
    const auto* state = m_world.interactable_state(interactable);
    if (state == nullptr) {
        return core::Result<core::compiled::InteractableLocation, core::Diagnostics>::failure(
            gateway_error("runtime.unknown_interactable",
                          "Interactable definition or live state is missing"));
    }
    return core::Result<core::compiled::InteractableLocation, core::Diagnostics>::success(
        state->location);
}

core::Result<core::InteractableState, core::Diagnostics>
RuntimeCommandGateway::interactable_state(const core::InteractableInstanceId& interactable) const
{
    const auto* state = m_world.interactable_state(interactable);
    return state != nullptr
               ? core::Result<core::InteractableState, core::Diagnostics>::success(*state)
               : core::Result<core::InteractableState, core::Diagnostics>::failure(
                     gateway_error("runtime.unknown_interactable",
                                   "Interactable definition or live state is missing"));
}

core::Result<std::uint64_t, core::Diagnostics>
RuntimeCommandGateway::interactable_quantity(const core::InteractableInstanceId& interactable) const
{
    const auto* state = m_world.interactable_state(interactable);
    return state != nullptr
               ? core::Result<std::uint64_t, core::Diagnostics>::success(state->quantity)
               : core::Result<std::uint64_t, core::Diagnostics>::failure(
                     gateway_error("runtime.unknown_interactable",
                                   "Interactable definition or live state is missing"));
}

core::Result<core::CharacterWorldLocation, core::Diagnostics>
RuntimeCommandGateway::character_location(const core::CharacterId& character) const
{
    const auto* state = m_world.character_state(character);
    return state != nullptr
               ? core::Result<core::CharacterWorldLocation, core::Diagnostics>::success(
                     state->location)
               : core::Result<core::CharacterWorldLocation, core::Diagnostics>::failure(
                     gateway_error("runtime.unknown_character",
                                   "Character definition or live world state is missing"));
}

core::Result<core::CharacterWorldState, core::Diagnostics>
RuntimeCommandGateway::character_world_state(const core::CharacterId& character) const
{
    const auto* state = m_world.character_state(character);
    return state != nullptr
               ? core::Result<core::CharacterWorldState, core::Diagnostics>::success(*state)
               : core::Result<core::CharacterWorldState, core::Diagnostics>::failure(
                     gateway_error("runtime.unknown_character",
                                   "Character definition or live world state is missing"));
}

RuntimeSourceContext RuntimeCommandGateway::source_context() const
{
    if (m_state.flow_stack().empty())
        return {};
    const auto frame = core::flow_frame_id(m_state.flow_stack().back());
    return RuntimeSourceContext{
        .frame = frame,
        .diagnostic = core::RuntimeDiagnosticContext{
            core::RuntimeDiagnosticContextValue{core::FlowFrameRuntimeContext{frame}}}};
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::enqueue(DeferredRuntimeCommandPayload payload)
{
    auto queued = m_commands.enqueue(
        DeferredRuntimeCommandRequest{.source = source_context(), .payload = std::move(payload)});
    return queued ? core::Result<void, core::Diagnostics>::success()
                  : core::Result<void, core::Diagnostics>::failure(std::move(queued).error());
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::request_stage_node_transform(
    core::StageOccurrenceId occurrence, core::StageNodeKey key, core::TransformOverride transform)
{
    if (!m_active)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.stale_stage_node", "Runtime command gateway is inactive"));
    return enqueue(SetStageNodeTransformCommand{occurrence, std::move(key), std::move(transform)});
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::request_interactable_location(
    core::InteractableInstanceId interactable, core::compiled::InteractableLocation target,
    bool require_drop, std::optional<core::DropSelection> drop)
{
    if (m_world.resolved_configuration(interactable) == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.unknown_interactable", "Interactable definition is missing"));
    if (const auto* room = std::get_if<core::compiled::RoomLocation>(&target);
        room && m_world.resolved_configuration(room->room) == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.invalid_interactable_location", "Room Location is unresolved"));
    if (const auto* inventory = std::get_if<core::compiled::InventoryLocation>(&target);
        inventory && !m_world.has_inventory(inventory->inventory))
        return core::Result<void, core::Diagnostics>::failure(gateway_error(
            "runtime.invalid_interactable_location", "Inventory Location is unresolved"));
    if (drop && !require_drop)
        return core::Result<void, core::Diagnostics>::failure(gateway_error(
            "runtime.invalid_drop_selection", "Explicit target requires Drop policy"));
    if (require_drop) {
        if (!std::holds_alternative<core::compiled::RoomLocation>(target))
            return core::Result<void, core::Diagnostics>::failure(
                gateway_error("runtime.invalid_drop_location", "Drop requires a Room Location"));
        return enqueue(MoveInteractableCommand{std::move(interactable), std::move(target), true,
                                               std::move(drop)});
    }
    return enqueue(SetInteractableWorldStateCommand{std::move(interactable), std::move(target),
                                                    std::nullopt, std::nullopt});
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::request_interactable_state(
    core::InteractableInstanceId interactable,
    std::optional<core::compiled::InteractableLocation> location, std::optional<bool> enabled,
    std::optional<bool> visible)
{
    if (m_world.resolved_configuration(interactable) == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.unknown_interactable", "Interactable definition is missing"));
    if (location) {
        if (const auto* room = std::get_if<core::compiled::RoomLocation>(&*location);
            room && m_world.resolved_configuration(room->room) == nullptr)
            return core::Result<void, core::Diagnostics>::failure(gateway_error(
                "runtime.invalid_interactable_location", "Room Location is unresolved"));
        if (const auto* inventory = std::get_if<core::compiled::InventoryLocation>(&*location);
            inventory && !m_world.has_inventory(inventory->inventory))
            return core::Result<void, core::Diagnostics>::failure(gateway_error(
                "runtime.invalid_interactable_location", "Inventory Location is unresolved"));
    }
    return enqueue(SetInteractableWorldStateCommand{std::move(interactable), std::move(location),
                                                    enabled, visible});
}

core::Result<InteractableVisibilityObservation, core::Diagnostics>
RuntimeCommandGateway::interactable_visibility(
    const core::InteractableInstanceId& interactable) const
{
    auto services = require_services("Canonical Interactable visibility");
    if (!services)
        return core::Result<InteractableVisibilityObservation, core::Diagnostics>::failure(
            std::move(services.error()));
    if (!m_world.interactable_state(interactable))
        return core::Result<InteractableVisibilityObservation, core::Diagnostics>::failure(
            gateway_error("runtime.unknown_interactable", "Interactable is not live"));
    if (!m_mutations.empty() || !m_commands.empty())
        return core::Result<InteractableVisibilityObservation, core::Diagnostics>::failure(
            gateway_error("runtime.stale_visibility_revision",
                          "Gameplay changes are not yet committed"));
    return m_services->interactable_visibility(interactable);
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::move_interactable_offscreen(
    const core::InteractableInstanceId& interactable, const core::RoomId& room,
    const core::StageMountSlotId& mount, const core::StageNodePath& node,
    RuntimePublicationRevision revision)
{
    const auto observation = interactable_visibility(interactable);
    if (!observation)
        return core::Result<void, core::Diagnostics>::failure(observation.error());
    if (observation.value_if()->revision != revision)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.stale_visibility_revision",
                          "Visibility revision no longer matches committed state"));
    if (observation.value_if()->visible)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.interactable_visible",
                          "Off-screen relocation rejected by the logical Camera"));
    auto moved = m_world.move_interactable_to_slot(interactable, room, mount, node);
    if (moved)
        record_structural_mutation();
    return moved;
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::request_character_world_state(
    core::CharacterId character, std::optional<core::CharacterWorldLocation> location,
    std::optional<bool> enabled, std::optional<bool> visible)
{
    if (m_world.resolved_configuration(character) == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.unknown_character", "Character definition is missing"));
    if (location) {
        if (const auto* room = std::get_if<core::compiled::RoomLocation>(&*location);
            room && m_world.resolved_configuration(room->room) == nullptr)
            return core::Result<void, core::Diagnostics>::failure(
                gateway_error("runtime.invalid_character_location", "Room Location is unresolved"));
    }
    return enqueue(
        SetCharacterWorldStateCommand{std::move(character), std::move(location), enabled, visible});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::require_room_mode(std::string operation) const
{
    if (!std::holds_alternative<core::RoomMode>(m_state.mode()) || !m_state.flow_stack().empty()) {
        return core::Result<void, core::Diagnostics>::failure(gateway_error(
            "runtime.invalid_room_mode", std::move(operation) + " requires Room mode"));
    }
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::require_flow_mode(std::string operation) const
{
    if (!std::holds_alternative<core::FlowMode>(m_state.mode()) || m_state.flow_stack().empty()) {
        return core::Result<void, core::Diagnostics>::failure(gateway_error(
            "runtime.invalid_flow_mode", std::move(operation) + " requires an active frame"));
    }
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::request_navigation(core::compiled::RoomExitRef exit)
{
    auto mode = require_room_mode("Navigation");
    if (!mode)
        return mode;
    const auto* active = std::get_if<core::RoomMode>(&m_state.mode());
    const auto* room = active == nullptr ? nullptr : m_world.resolved_configuration(active->room);
    if (room == nullptr || exit.room != active->room) {
        return core::Result<void, core::Diagnostics>::failure(gateway_error(
            "runtime.invalid_navigation", "Navigation exit is not in the active Room"));
    }
    const auto found = std::find_if(room->exits.begin(), room->exits.end(),
                                    [&exit](const core::compiled::RoomExit& candidate) {
                                        return candidate.id == exit.exit_id;
                                    });
    if (found == room->exits.end()) {
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.invalid_navigation", "Navigation exit is missing"));
    }
    return enqueue(NavigateRoomCommand{std::move(exit), found->target});
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::request_transient(core::SceneId scene)
{
    auto mode = require_room_mode("Transient Scene start");
    if (!mode)
        return mode;
    if (m_project.find_scene(scene) == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.unknown_scene", "Scene definition is missing"));
    return enqueue(StartTransientSceneCommand{std::move(scene)});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::request_transient(core::DialogueId dialogue)
{
    auto mode = require_room_mode("Transient Dialogue start");
    if (!mode)
        return mode;
    if (m_project.find_dialogue(dialogue) == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.unknown_dialogue", "Dialogue definition is missing"));
    return enqueue(StartTransientDialogueCommand{std::move(dialogue)});
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::request_child(core::SceneId scene)
{
    auto mode = require_flow_mode("Child Scene call");
    if (!mode)
        return mode;
    if (m_project.find_scene(scene) == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.unknown_scene", "Scene definition is missing"));
    return enqueue(CallChildSceneCommand{std::move(scene)});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::request_detached(core::SceneId scene,
                                        std::vector<core::compiled::SceneInputBinding> inputs,
                                        core::compiled::DetachedSceneOwner owner)
{
    auto mode = require_flow_mode("Detached Scene start");
    if (!mode)
        return mode;
    if (m_project.find_scene(scene) == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.unknown_scene", "Scene definition is missing"));
    if (owner == core::compiled::DetachedSceneOwner::ActiveRoom && !m_state.room_visit())
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.detached_owner_unavailable",
                          "Active Room detached ownership requires a Current Room"));
    return enqueue(StartDetachedSceneCommand{std::move(scene), std::move(inputs), owner});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::request_child(core::DialogueId dialogue,
                                     std::optional<core::DialogueBlockId> start_block)
{
    auto mode = require_flow_mode("Child Dialogue call");
    if (!mode)
        return mode;
    const auto* definition = m_project.find_dialogue(dialogue);
    if (definition == nullptr || (start_block && !has_dialogue_block(*definition, *start_block))) {
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.invalid_dialogue_target",
                          "Dialogue definition or requested start block is missing"));
    }
    return enqueue(CallChildDialogueCommand{std::move(dialogue), std::move(start_block)});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::request_tail_replacement(core::FlowTarget target)
{
    auto mode = require_flow_mode("Tail replacement");
    if (!mode)
        return mode;
    const bool valid = std::visit(
        [this](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::SceneId>)
                return m_project.find_scene(value) != nullptr;
            else if constexpr (std::is_same_v<T, core::DialogueId>)
                return m_project.find_dialogue(value) != nullptr;
            else if constexpr (std::is_same_v<T, core::RoomId>)
                return m_world.resolved_configuration(value) != nullptr;
            else
                return true;
        },
        target);
    if (!valid) {
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.invalid_flow_target", "Flow target definition is missing"));
    }
    return enqueue(TailReplaceFlowCommand{std::move(target)});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::request_notification(std::string message)
{
    if (message.empty()) {
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.invalid_notification", "Notification cannot be empty"));
    }
    m_events.emplace_back(NotificationEvent{std::move(message)});
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::seed_random(std::uint64_t seed)
{
    const auto before = m_state.random_state();
    m_state.seed_random(seed);
    if (before != seed)
        record_structural_mutation();
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<std::int64_t, core::Diagnostics>
RuntimeCommandGateway::random_integer(std::int64_t minimum, std::int64_t maximum)
{
    auto result = m_state.next_random_integer(minimum, maximum);
    if (result)
        record_structural_mutation();
    return result;
}

core::Result<double, core::Diagnostics> RuntimeCommandGateway::random_unit()
{
    const auto value = m_state.next_random_unit();
    record_structural_mutation();
    return core::Result<double, core::Diagnostics>::success(value);
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::require_services(std::string operation) const
{
    if (m_controller_precommit)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.room_precommit_service_forbidden",
                          std::move(operation) + " requires committed Room presentation"));
    if (m_services != nullptr)
        return core::Result<void, core::Diagnostics>::success();
    return core::Result<void, core::Diagnostics>::failure(
        gateway_error("runtime.capability_service_unavailable",
                      std::move(operation) + " requires a live runtime session service"));
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::activate_map_connection(core::MapId map, core::MapConnectionId connection)
{
    const auto* definition = m_project.find_map(map);
    if (definition == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.invalid_map", "Map definition is missing"));
    const auto found =
        std::find_if(definition->connections.begin(), definition->connections.end(),
                     [&connection](const auto& candidate) { return candidate.id == connection; });
    if (found == definition->connections.end())
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.invalid_map_connection", "Map connection is missing"));
    const auto* active = std::get_if<core::RoomMode>(&m_state.mode());
    if (active == nullptr || !m_state.flow_stack().empty())
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.invalid_navigation", "Map activation requires the active Room"));
    const core::compiled::RoomExitRef* selected = nullptr;
    for (const auto& exit : found->exits) {
        if (exit.room != active->room)
            continue;
        if (selected != nullptr)
            return core::Result<void, core::Diagnostics>::failure(gateway_error(
                "runtime.invalid_map_connection", "Map connection has ambiguous outgoing Exits"));
        selected = &exit;
    }
    if (selected == nullptr)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.map_connection_unavailable",
                          "Map connection has no outgoing Exit from the active Room"));
    return request_navigation(*selected);
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::upsert_background_override(core::DesiredBackgroundOverride value)
{
    auto owner = require_gameplay_owner(m_project, m_state, value.owner);
    return owner ? enqueue(UpsertBackgroundOverrideCommand{std::move(value)}) : owner;
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::remove_background_override(core::PresentationOwner owner)
{
    auto valid = require_gameplay_owner(m_project, m_state, owner);
    return valid ? enqueue(RemoveBackgroundOverrideCommand{std::move(owner)}) : valid;
}

core::Result<std::optional<core::DesiredBackgroundOverride>, core::Diagnostics>
RuntimeCommandGateway::background_override(const core::PresentationOwner& owner) const
{
    const auto* found = core::stage_feature<core::DesiredBackgroundOverride>(
        m_state.stage_feature_state(), core::stage_background_key(owner));
    return core::Result<std::optional<core::DesiredBackgroundOverride>, core::Diagnostics>::success(
        !found ? std::nullopt : std::optional<core::DesiredBackgroundOverride>{*found});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::upsert_actor_presentation(core::DesiredActorPresentation value)
{
    if (!core::compiled::valid_expression_weight(value.expression_weight))
        return core::Result<void, core::Diagnostics>::failure(gateway_error(
            "runtime.invalid_actor_state", "Actor expression weight must be between 0 and 1"));
    auto owner = require_gameplay_owner(m_project, m_state, value.owner);
    return owner ? enqueue(UpsertActorPresentationCommand{std::move(value)}) : owner;
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::remove_actor_presentation(core::ActorPresentationKey key,
                                                 core::PresentationOwner owner)
{
    auto valid = require_gameplay_owner(m_project, m_state, owner);
    return valid ? enqueue(RemoveActorPresentationCommand{std::move(key), std::move(owner)})
                 : valid;
}

core::Result<std::optional<core::DesiredActorPresentation>, core::Diagnostics>
RuntimeCommandGateway::actor_presentation(const core::ActorPresentationKey& key,
                                          const core::PresentationOwner& owner) const
{
    const auto* value = m_state.actor(key, owner);
    return core::Result<std::optional<core::DesiredActorPresentation>, core::Diagnostics>::success(
        value == nullptr ? std::nullopt : std::optional<core::DesiredActorPresentation>{*value});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::upsert_presentation_prop(core::DesiredPresentationProp value)
{
    auto owner = require_gameplay_owner(m_project, m_state, value.owner);
    return owner ? enqueue(UpsertPresentationPropCommand{std::move(value)}) : owner;
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::remove_presentation_prop(core::PresentationPropInstanceId instance,
                                                core::PresentationOwner owner)
{
    auto valid = require_gameplay_owner(m_project, m_state, owner);
    return valid ? enqueue(RemovePresentationPropCommand{std::move(instance), std::move(owner)})
                 : valid;
}

core::Result<std::optional<core::DesiredPresentationProp>, core::Diagnostics>
RuntimeCommandGateway::presentation_prop(const core::PresentationPropInstanceId& instance,
                                         const core::PresentationOwner& owner) const
{
    const auto* found = core::stage_feature<core::DesiredPresentationProp>(
        m_state.stage_feature_state(), core::stage_prop_key(owner, instance));
    return core::Result<std::optional<core::DesiredPresentationProp>, core::Diagnostics>::success(
        !found ? std::nullopt : std::optional<core::DesiredPresentationProp>{*found});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::upsert_presentation_environment(core::DesiredPresentationEnvironment value)
{
    auto owner = require_gameplay_owner(m_project, m_state, value.owner);
    return owner ? enqueue(UpsertPresentationEnvironmentCommand{std::move(value)}) : owner;
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::remove_presentation_environment(
    core::PresentationEnvironmentInstanceId instance, core::PresentationOwner owner)
{
    auto valid = require_gameplay_owner(m_project, m_state, owner);
    return valid ? enqueue(
                       RemovePresentationEnvironmentCommand{std::move(instance), std::move(owner)})
                 : valid;
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::remove_presentation_environments(
    core::PresentationEnvironmentStopKey stop_key, core::PresentationOwner owner)
{
    auto valid = require_gameplay_owner(m_project, m_state, owner);
    return valid ? enqueue(RemovePresentationEnvironmentsByStopKeyCommand{std::move(stop_key),
                                                                          std::move(owner)})
                 : valid;
}

core::Result<std::optional<core::DesiredPresentationEnvironment>, core::Diagnostics>
RuntimeCommandGateway::presentation_environment(
    const core::PresentationEnvironmentInstanceId& instance,
    const core::PresentationOwner& owner) const
{
    const auto* found = core::stage_feature<core::DesiredPresentationEnvironment>(
        m_state.stage_feature_state(), core::stage_environment_key(owner, instance));
    return core::Result<std::optional<core::DesiredPresentationEnvironment>, core::Diagnostics>::
        success(!found ? std::nullopt
                       : std::optional<core::DesiredPresentationEnvironment>{*found});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::upsert_motion_selection(core::DesiredMotionSelection value)
{
    auto owner = require_gameplay_owner(m_project, m_state, value.owner);
    return owner ? enqueue(UpsertMotionSelectionCommand{std::move(value)}) : owner;
}
core::Result<void, core::Diagnostics>
RuntimeCommandGateway::remove_motion_selection(core::MotionSelectionTarget target,
                                               core::PresentationOwner owner)
{
    auto valid = require_gameplay_owner(m_project, m_state, owner);
    return valid ? enqueue(RemoveMotionSelectionCommand{std::move(target), std::move(owner)})
                 : valid;
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::upsert_material_selection(core::DesiredMaterialSelection value)
{
    auto owner = require_gameplay_owner(m_project, m_state, value.owner);
    return owner ? enqueue(UpsertMaterialSelectionCommand{std::move(value)}) : owner;
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::remove_material_selection(core::MaterialSelectionTarget target,
                                                 core::PresentationOwner owner)
{
    auto valid = require_gameplay_owner(m_project, m_state, owner);
    return valid ? enqueue(RemoveMaterialSelectionCommand{std::move(target), std::move(owner)})
                 : valid;
}

core::Result<std::optional<core::DesiredMaterialSelection>, core::Diagnostics>
RuntimeCommandGateway::material_selection(const core::MaterialSelectionTarget& target,
                                          const core::PresentationOwner& owner) const
{
    const auto* value = m_state.material_selection(target, owner);
    return core::Result<std::optional<core::DesiredMaterialSelection>, core::Diagnostics>::success(
        value == nullptr ? std::nullopt : std::optional<core::DesiredMaterialSelection>{*value});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::upsert_material_parameter(core::DesiredMaterialParameter value)
{
    auto owner = require_gameplay_owner(m_project, m_state, value.owner);
    return owner ? enqueue(UpsertMaterialParameterCommand{std::move(value)}) : owner;
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::remove_material_parameter(core::MaterialParameterTarget occurrence,
                                                 core::PresentationOwner owner,
                                                 core::MaterialId material, std::string parameter)
{
    auto valid = require_gameplay_owner(m_project, m_state, owner);
    return valid
               ? enqueue(RemoveMaterialParameterCommand{std::move(occurrence), std::move(owner),
                                                        std::move(material), std::move(parameter)})
               : valid;
}

core::Result<std::optional<core::DesiredMaterialParameter>, core::Diagnostics>
RuntimeCommandGateway::material_parameter(const core::MaterialParameterTarget& occurrence,
                                          const core::PresentationOwner& owner,
                                          const core::MaterialId& material,
                                          std::string_view parameter) const
{
    const auto* value = m_state.material_parameter(occurrence, owner, material, parameter);
    return core::Result<std::optional<core::DesiredMaterialParameter>, core::Diagnostics>::success(
        value == nullptr ? std::nullopt : std::optional<core::DesiredMaterialParameter>{*value});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::upsert_postprocess_effect(core::DesiredPostprocessEffect value)
{
    auto owner = require_gameplay_owner(m_project, m_state, value.owner);
    return owner ? enqueue(UpsertPostprocessEffectCommand{std::move(value)}) : owner;
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::remove_postprocess_effect(core::PostprocessEffectInstanceId instance,
                                                 core::PresentationOwner owner)
{
    auto valid = require_gameplay_owner(m_project, m_state, owner);
    return valid ? enqueue(RemovePostprocessEffectCommand{std::move(instance), std::move(owner)})
                 : valid;
}

core::Result<std::optional<core::DesiredPostprocessEffect>, core::Diagnostics>
RuntimeCommandGateway::postprocess_effect(const core::PostprocessEffectInstanceId& instance,
                                          const core::PresentationOwner& owner) const
{
    const auto* value = m_state.postprocess_effect(instance, owner);
    return core::Result<std::optional<core::DesiredPostprocessEffect>, core::Diagnostics>::success(
        value == nullptr ? std::nullopt : std::optional<core::DesiredPostprocessEffect>{*value});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::upsert_desired_audio(core::DesiredAudioInstance value)
{
    auto owner = require_gameplay_owner(m_project, m_state, value.owner);
    return owner ? enqueue(UpsertDesiredAudioCommand{std::move(value)}) : owner;
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::remove_desired_audio(core::DesiredAudioInstanceId instance,
                                            core::PresentationOwner owner)
{
    auto valid = require_gameplay_owner(m_project, m_state, owner);
    return valid ? enqueue(RemoveDesiredAudioCommand{std::move(instance), std::move(owner)})
                 : valid;
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::remove_desired_audio_purpose(core::compiled::AudioPurpose purpose,
                                                    core::PresentationOwner owner)
{
    auto valid = require_gameplay_owner(m_project, m_state, owner);
    return valid ? enqueue(RemoveDesiredAudioPurposeCommand{purpose, std::move(owner)}) : valid;
}

core::Result<std::optional<core::DesiredAudioInstance>, core::Diagnostics>
RuntimeCommandGateway::desired_audio(const core::DesiredAudioInstanceId& instance,
                                     const core::PresentationOwner& owner) const
{
    const auto* value = m_state.desired_audio(instance, owner);
    return core::Result<std::optional<core::DesiredAudioInstance>, core::Diagnostics>::success(
        value == nullptr ? std::nullopt : std::optional<core::DesiredAudioInstance>{*value});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::upsert_desired_audio_filter(core::DesiredAudioFilter value,
                                                   std::uint32_t fade_ms)
{
    auto valid = m_state.validate_audio_filter_target(m_project, value.owner, value.target);
    if (!valid)
        return valid;
    if (fade_ms > core::max_audio_filter_fade_ms ||
        !core::valid_audio_filter_parameters(value.kind, value.params))
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.invalid_audio_filter_parameters",
                          "Audio Filter parameters or fade are invalid"));
    return enqueue(UpsertDesiredAudioFilterCommand{std::move(value), fade_ms});
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::remove_desired_audio_filter(
    core::PresentationOwner owner, core::AudioFilterTarget target,
    std::optional<core::AudioFilterKind> kind, std::uint32_t fade_ms)
{
    auto valid = m_state.validate_audio_filter_target(m_project, owner, target);
    if (!valid)
        return valid;
    if (fade_ms > core::max_audio_filter_fade_ms || (kind && *kind > core::AudioFilterKind::Reverb))
        return core::Result<void, core::Diagnostics>::failure(gateway_error(
            "runtime.invalid_audio_filter_parameters", "Audio Filter kind or fade is invalid"));
    return enqueue(
        RemoveDesiredAudioFilterCommand{std::move(owner), std::move(target), kind, fade_ms});
}

core::Result<std::vector<core::DesiredAudioFilter>, core::Diagnostics>
RuntimeCommandGateway::audio_filter_state(const core::PresentationOwner& owner,
                                          const core::AudioFilterTarget& target,
                                          std::optional<core::AudioFilterKind> kind,
                                          bool effective) const
{
    using Result = core::Result<std::vector<core::DesiredAudioFilter>, core::Diagnostics>;
    auto valid = m_state.validate_audio_filter_target(m_project, owner, target);
    if (!valid)
        return Result::failure(std::move(valid).error());
    if (kind && *kind > core::AudioFilterKind::Reverb)
        return Result::failure(gateway_error("runtime.invalid_audio_filter_parameters",
                                             "Audio Filter kind is invalid"));
    std::vector<core::DesiredAudioFilter> filters;
    for (const auto k : {core::AudioFilterKind::HighPass, core::AudioFilterKind::LowPass,
                         core::AudioFilterKind::Reverb}) {
        if (kind && *kind != k)
            continue;
        const auto* filter = effective ? m_state.effective_audio_filter(target, k)
                                       : m_state.desired_audio_filter(owner, target, k);
        if (filter)
            filters.push_back(*filter);
    }
    return Result::success(std::move(filters));
}

core::Result<core::PresentationOwner, core::Diagnostics>
RuntimeCommandGateway::presentation_owner(RuntimePresentationOwnerScope scope,
                                          std::optional<core::RoomId> room) const
{
    switch (scope) {
    case RuntimePresentationOwnerScope::Scene:
        for (auto frame = m_state.flow_stack().rbegin(); frame != m_state.flow_stack().rend();
             ++frame) {
            if (const auto* scene = std::get_if<core::SceneFrame>(&*frame)) {
                return core::Result<core::PresentationOwner, core::Diagnostics>::success(
                    core::ScenePresentationOwner{scene->frame_id, scene->scene});
            }
        }
        return core::Result<core::PresentationOwner, core::Diagnostics>::failure(
            gateway_error("runtime.scene_owner_unavailable",
                          "A Scene presentation owner requires an active Scene frame"));
    case RuntimePresentationOwnerScope::Dialogue:
        for (auto frame = m_state.flow_stack().rbegin(); frame != m_state.flow_stack().rend();
             ++frame) {
            if (const auto* dialogue = std::get_if<core::DialogueFrame>(&*frame)) {
                return core::Result<core::PresentationOwner, core::Diagnostics>::success(
                    core::DialoguePresentationOwner{dialogue->frame_id, dialogue->dialogue});
            }
        }
        return core::Result<core::PresentationOwner, core::Diagnostics>::failure(
            gateway_error("runtime.dialogue_owner_unavailable",
                          "A Dialogue presentation owner requires an active Dialogue frame"));
    case RuntimePresentationOwnerScope::Session:
        return core::Result<core::PresentationOwner, core::Diagnostics>::success(
            m_state.session_presentation_owner());
    case RuntimePresentationOwnerScope::CurrentRoom: {
        const auto owner = m_state.current_room_presentation_owner();
        if (!owner)
            return core::Result<core::PresentationOwner, core::Diagnostics>::failure(
                gateway_error("runtime.current_room_owner_unavailable",
                              "A current-Room presentation owner requires an active Room visit"));
        return core::Result<core::PresentationOwner, core::Diagnostics>::success(*owner);
    }
    case RuntimePresentationOwnerScope::Room:
        if (!room && m_state.room_visit())
            room = m_state.room_visit()->room;
        if (!room || m_world.resolved_configuration(*room) == nullptr)
            return core::Result<core::PresentationOwner, core::Diagnostics>::failure(
                gateway_error("runtime.room_owner_unavailable",
                              "A Room presentation owner requires a valid Room"));
        return core::Result<core::PresentationOwner, core::Diagnostics>::success(
            core::RoomPresentationOwner{std::move(*room)});
    }
    return core::Result<core::PresentationOwner, core::Diagnostics>::failure(gateway_error(
        "runtime.invalid_presentation_owner_scope", "Presentation owner scope is invalid"));
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::upsert_mounted_stage(core::DesiredMountedStage value)
{
    auto owner = require_gameplay_owner(m_project, m_state, value.key.owner);
    if (!owner)
        return owner;
    const auto* spatial = m_project.spatial();
    if (!core::valid_dynamic_stage_owner(value.key.owner) || !spatial ||
        !core::valid_dynamic_stage_target(*spatial, value.stage) ||
        value.during_modal_activity > core::StageDuringModalActivity::Visible ||
        (value.bounds && !core::valid_stage_mount_bounds(*value.bounds)))
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.invalid_mounted_stage", "Invalid Stage mount target or bounds"));
    return enqueue(UpsertMountedStageCommand{std::move(value)});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::remove_mounted_stage(core::StageMountKey key)
{
    if (!core::valid_dynamic_stage_owner(key.owner))
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.invalid_mounted_stage", "Invalid dynamic Stage mount owner"));
    auto valid = require_gameplay_owner(m_project, m_state, key.owner);
    return valid ? enqueue(RemoveMountedStageCommand{std::move(key)}) : valid;
}

core::Result<std::optional<core::DesiredMountedStage>, core::Diagnostics>
RuntimeCommandGateway::mounted_stage(const core::StageMountKey& key) const
{
    const auto* found = m_state.mounted_stage(key);
    return core::Result<std::optional<core::DesiredMountedStage>, core::Diagnostics>::success(
        found ? std::optional{*found} : std::nullopt);
}

const core::MountedStageNode*
RuntimeCommandGateway::unique_gameplay_stage_node(const core::StageId& stage,
                                                  const core::StageNodeAddress& address,
                                                  std::optional<core::StageSpace> space) const
{
    if (!m_services || !core::valid_stage_node_address(address))
        return nullptr;
    const auto& snapshot = m_services->controller_stage_snapshot();
    const core::MountedStageNode* target = nullptr;
    for (const auto& mounted : snapshot.stages) {
        if (mounted.stage != stage || (space && mounted.space != *space) ||
            !m_state.presentation_owner_is_active(mounted.key.owner) ||
            !require_gameplay_owner(m_project, m_state, mounted.key.owner) ||
            (snapshot.activity && snapshot.activity->mount == mounted.key))
            continue;
        const auto node = std::ranges::find(mounted.nodes, core::StageNodeKey{mounted.key, address},
                                            &core::MountedStageNode::key);
        if (node == mounted.nodes.end() || node->transient)
            continue;
        if (target)
            return nullptr;
        target = &*node;
    }
    if (!target)
        return nullptr;
    if (std::holds_alternative<core::ContinuousStagePresentationOwner>(target->key.mount.owner) &&
        continuous_stages_isolated(m_project, m_state))
        return nullptr;
    return target;
}

namespace {
core::Result<ModelPlaybackMount, core::Diagnostics>
resolve_desired_stage_mount(const core::CompiledProject& project, const core::SessionState& state,
                            const StageMountSelector& selector)
{
    using Result = core::Result<ModelPlaybackMount, core::Diagnostics>;
    const auto unavailable = [](std::string message) {
        return Result::failure(
            gateway_error("spatial.stage_mount_unavailable", std::move(message)));
    };
    std::optional<core::StageMountKey> target;
    if (const auto* direct = std::get_if<ContinuousStageSelector>(&selector)) {
        target = core::continuous_stage_mount_key(direct->stage);
    } else {
        const auto& [owner, slot] = std::get<StageSlotSelector>(selector);
        switch (owner) {
        case core::compiled::ScenePresentationOwner::Invocation:
            if (auto invocation = running_stage_invocation(state))
                target = {std::move(*invocation), slot};
            else
                return unavailable("An invocation mount requires an active Scene or Dialogue");
            break;
        case core::compiled::ScenePresentationOwner::ActiveRoom:
            if (const auto room = state.current_room_presentation_owner())
                target = {*room, slot};
            else
                return unavailable("An active-room mount requires an active Room visit");
            break;
        case core::compiled::ScenePresentationOwner::RuntimeSession:
            target = {state.session_presentation_owner(), slot};
            break;
        }
    }
    auto mount = resolve_model_playback_mount(project, state, target->owner, target->slot);
    if (!mount)
        return unavailable("The selected Stage is not mounted");
    if (std::holds_alternative<core::ContinuousStagePresentationOwner>(mount->key.owner) &&
        continuous_stages_isolated(project, state))
        return unavailable("An isolated Scene cannot reach the Current Room's continuous Stage");
    return Result::success(std::move(*mount));
}
} // namespace

core::Result<core::StageMountKey, core::Diagnostics>
RuntimeCommandGateway::resolve_stage_mount(const StageMountSelector& selector) const
{
    using Result = core::Result<core::StageMountKey, core::Diagnostics>;
    const auto resolved = resolve_desired_stage_mount(m_project, m_state, selector);
    if (!resolved)
        return Result::failure(resolved.error());
    const auto& mount = *resolved.value_if();
    const auto unpublished = [] {
        return Result::failure(gateway_error("spatial.stage_mount_unavailable",
                                             "The selected Stage mount is not published"));
    };
    if (!m_services)
        return unpublished();
    const auto& snapshot = m_services->controller_stage_snapshot();
    const auto published = std::ranges::find(snapshot.stages, mount.key, &core::MountedStage::key);
    if (published == snapshot.stages.end() || published->stage != mount.stage ||
        (snapshot.activity && snapshot.activity->mount == mount.key))
        return unpublished();
    return Result::success(mount.key);
}

core::Result<core::StageNodeKey, core::Diagnostics>
RuntimeCommandGateway::resolve_hud_controller(const StageMountSelector& selector,
                                              const core::StageNodePath& path,
                                              const core::LayoutId& layout) const
{
    using Result = core::Result<core::StageNodeKey, core::Diagnostics>;
    auto resolved = resolve_desired_stage_mount(m_project, m_state, selector);
    if (!resolved)
        return Result::failure(resolved.error());
    auto& mount = *resolved.value_if();
    // An empty instance list keeps private Composition Controllers out of reach.
    core::StageNodeKey key{mount.key, {{}, path}};
    const auto* node = core::find_mounted_stage_node(*m_project.spatial(),
                                                     {mount.key.slot, mount.stage}, key.address);
    const core::StageControllerAttachment* controller = nullptr;
    if (node)
        for (const auto& attachment : node->attachments)
            if (const auto* found = std::get_if<core::StageControllerAttachment>(&attachment))
                controller = found;
    if (!controller)
        return Result::failure(gateway_error("runtime.hud_controller_missing",
                                             "The path is not a public Controller Node of the "
                                             "selected Stage"));
    if (controller->hud_layout != layout)
        return Result::failure(
            gateway_error("runtime.hud_layout_mismatch",
                          "The Controller's hudLayout does not name the mounted Layout"));
    return Result::success(std::move(key));
}

core::Result<core::StageMountKey, core::Diagnostics>
RuntimeCommandGateway::resolve_feed_binding(const StageMountSelector& selector,
                                            const core::RenderSurfaceId& surface) const
{
    using Result = core::Result<core::StageMountKey, core::Diagnostics>;
    auto resolved = resolve_desired_stage_mount(m_project, m_state, selector);
    if (!resolved)
        return Result::failure(resolved.error());
    auto& mount = *resolved.value_if();
    const auto* spatial = m_project.spatial();
    const auto stage = spatial ? spatial->stages.find(mount.stage)
                               : std::map<core::StageId, core::Stage>::const_iterator{};
    if (!spatial || stage == spatial->stages.end() ||
        !core::stage_has_surface_output(stage->second, surface))
        return Result::failure(
            gateway_error("layout.camera_feed_missing_producer",
                          "The selected Stage does not declare a public Surface Output named '" +
                              surface.text() + "'"));
    return Result::success(mount.key);
}

core::Result<const core::MountedStageNode*, core::Diagnostics>
RuntimeCommandGateway::published_stage_node(const StageMountSelector& mount,
                                            const core::StageNodePath& path) const
{
    using Result = core::Result<const core::MountedStageNode*, core::Diagnostics>;
    auto key = resolve_stage_mount(mount);
    if (!key)
        return Result::failure(std::move(key).error());
    // Paths never enter a Composition, so its private Nodes are out of reach.
    const auto* node = core::mounted_stage_node(m_services->controller_stage_snapshot(),
                                                {std::move(key).value(), {{}, path}});
    return node && !node->transient
               ? Result::success(node)
               : Result::failure(gateway_error("spatial.invalid_stage_node",
                                               "The path is not a public Node of this Stage"));
}

core::Result<core::StageNodePath, core::Diagnostics>
RuntimeCommandGateway::stage_camera(const StageMountSelector& mount,
                                    const std::optional<core::StageOutputId>& output) const
{
    using Result = core::Result<core::StageNodePath, core::Diagnostics>;
    const auto key = resolve_stage_mount(mount);
    if (!key)
        return Result::failure(key.error());
    const auto& snapshot = m_services->controller_stage_snapshot();
    const auto& stage =
        *std::ranges::find(snapshot.stages, *key.value_if(), &core::MountedStage::key);
    const auto resolved = core::resolve_stage_output(stage.outputs, output);
    if (!resolved)
        return Result::failure(
            gateway_error("spatial.invalid_stage_output",
                          output ? "The Stage has no output named " + output->text()
                                 : "The Stage has no viewport output. Name a surface output"));
    const auto& camera = stage.outputs[resolved->index].camera;
    if (!camera.composition_instances.empty())
        return Result::failure(gateway_error("spatial.private_stage_camera",
                                             "This output uses a private Composition Camera"));
    return Result::success(camera.terminal);
}

core::Result<core::Transform, core::Diagnostics>
RuntimeCommandGateway::stage_transform(const StageMountSelector& mount,
                                       const core::StageNodePath& path) const
{
    using Result = core::Result<core::Transform, core::Diagnostics>;
    const auto found = published_stage_node(mount, path);
    if (!found)
        return Result::failure(found.error());
    const auto& node = **found.value_if();
    const auto& desired = m_services->controller_stage_snapshot().desired;
    const auto saved = desired.find(node.key);
    return Result::success(core::committed_transform(
        node, saved == desired.end() ? core::TransformOverride{} : saved->second, {}));
}

core::Result<core::CameraLens, core::Diagnostics>
RuntimeCommandGateway::stage_camera_lens(const StageMountSelector& mount,
                                         const core::StageNodePath& path) const
{
    using Result = core::Result<core::CameraLens, core::Diagnostics>;
    const auto node = published_stage_node(mount, path);
    if (!node)
        return Result::failure(node.error());
    const auto* camera = core::stage_camera((*node.value_if())->attachments);
    return camera ? Result::success(core::camera_lens(camera->projection))
                  : Result::failure(gateway_error("spatial.invalid_camera_lens_target",
                                                  "The Node has no Camera"));
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::set_stage_parameters(const core::StageId& stage, core::StageNodePath path,
                                            core::StageParameterOverride patch)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto* target =
        core::valid_stage_parameters(patch, stage_node_registry::ParameterWriter::lua)
            ? unique_gameplay_stage_node(stage, {{}, std::move(path)}, std::nullopt)
            : nullptr;
    if (!target)
        return Result::failure(
            gateway_error("spatial.invalid_parameter_target",
                          "Parameter target must be a unique mounted gameplay Stage Node"));
    auto candidate = m_state;
    for (const auto& pending : m_commands.pending())
        if (const auto* earlier = pending.payload.get_if<SetStageParametersCommand>();
            earlier && earlier->occurrence == target->occurrence && earlier->key == target->key) {
            auto changed =
                candidate.set_stage_node_parameters(m_project, earlier->key, earlier->patch);
            if (!changed)
                return changed;
        }
    auto checked = candidate.set_stage_node_parameters(m_project, target->key, patch);
    if (!checked)
        return checked;
    return enqueue(SetStageParametersCommand{target->occurrence, target->key, std::move(patch)});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::set_stage_audio(const core::StageId& stage, core::StageNodePath path,
                                       core::StageAudioWrite write)
{
    const auto* target = unique_gameplay_stage_node(stage, {{}, std::move(path)}, std::nullopt);
    if (!target)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("spatial.invalid_audio_target",
                          "Audio target must be a unique mounted gameplay Stage Node"));
    // Fields are independent, so earlier pending writes cannot change this check.
    auto candidate = m_state;
    auto checked = candidate.set_stage_node_audio(m_project, target->key, write);
    if (!checked)
        return checked;
    return enqueue(SetStageAudioCommand{target->occurrence, target->key, write});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::set_particle_emitting(const core::StageId& stage, core::StageNodePath path,
                                             std::optional<bool> emitting)
{
    const auto* target = unique_gameplay_stage_node(stage, {{}, std::move(path)}, std::nullopt);
    if (!target)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("spatial.invalid_particle_emitting",
                          "Particle Emitter target must be a unique mounted gameplay Stage Node"));
    auto candidate = m_state;
    auto checked = candidate.set_stage_node_particle_emitting(m_project, target->key, emitting);
    if (!checked)
        return checked;
    return enqueue(SetParticleEmittingCommand{target->occurrence, target->key, emitting});
}

const core::CompositionInputs*
RuntimeCommandGateway::published_composition_inputs(const core::StageNodeKey& key) const
{
    const auto* node = m_services
                           ? core::mounted_stage_node(m_services->controller_stage_snapshot(), key)
                           : nullptr;
    return node ? &node->composition_inputs : nullptr;
}

core::Result<core::StageTransformChange, core::Diagnostics>
RuntimeCommandGateway::solve_stage_look_at(const core::StageNodeKey& key,
                                           core::StageTransformChange change,
                                           const core::SessionState& state) const
{
    using Result = core::Result<core::StageTransformChange, core::Diagnostics>;
    if (!change.look_at)
        return Result::success(std::move(change));
    if (!m_services || !m_project.spatial())
        return Result::failure(
            gateway_error("spatial.look_at_unavailable", "lookAt requires a published Stage"));
    return core::solve_stage_look_at(
        *m_project.spatial(),
        stage_with_saved_transforms(m_services->controller_stage_snapshot(), key.mount, state), key,
        std::move(change));
}

bool RuntimeCommandGateway::stage_transform_change_visible(const core::StageNodeKey& key,
                                                           const core::StageTransformChange& change,
                                                           const core::SessionState* queued) const
{
    const auto* snapshot = m_services ? &m_services->controller_stage_snapshot() : nullptr;
    std::optional<core::StageSnapshot> replaced;
    if (snapshot && queued)
        snapshot = &replaced.emplace(stage_with_saved_transforms(*snapshot, key.mount, *queued));
    const auto* node = snapshot ? core::mounted_stage_node(*snapshot, key) : nullptr;
    // Without a published picture, realization decides.
    if (!node)
        return true;
    const auto saved = snapshot->desired.find(node->key);
    const auto current =
        saved == snapshot->desired.end() ? core::TransformOverride{} : saved->second;
    const auto before = core::committed_transform(*node, current, {});
    const auto landing = core::apply_stage_transform_change(current, change);
    const auto& authored = node->authored_transform;
    const auto differs = [&](core::StageNodeChannel channel) {
        switch (channel) {
        case core::StageNodeChannel::Position:
            // A named position also consumes the inherited Camera offset.
            return landing.position.value_or(authored.position) != before.position;
        case core::StageNodeChannel::Rotation:
            return landing.rotation.value_or(authored.rotation) != before.rotation;
        case core::StageNodeChannel::Scale:
            return landing.scale.value_or(authored.scale) != before.scale;
        case core::StageNodeChannel::Lens:
            if (const auto* camera = core::stage_camera(node->attachments)) {
                auto lens = core::camera_lens(camera->projection);
                const auto underlying = node->underlying_lens.value_or(lens);
                if (queued) {
                    const auto& lenses = queued->stage_camera_lens_state();
                    const auto found = lenses.find(node->key);
                    lens = found == lenses.end() ? underlying : found->second;
                }
                return change.lens.value_or(underlying) != lens;
            }
            break;
        }
        return false;
    };
    return std::ranges::any_of(core::stage_node_channels, [&](const auto channel) {
        return change.names(channel) &&
               (differs(channel) ||
                m_services->stage_channel_write_active(
                    node->channel_writes.latest[static_cast<std::size_t>(channel)]));
    });
}

bool RuntimeCommandGateway::stage_output_displayed(const core::StageMountKey& mount,
                                                   std::uint32_t output) const
{
    const auto* snapshot = m_services ? &m_services->controller_stage_snapshot() : nullptr;
    if (!snapshot)
        return true;
    const auto found = std::ranges::find_if(snapshot->outputs, [&](const auto& candidate) {
        return candidate.stage == mount && candidate.authored_index == output;
    });
    if (found == snapshot->outputs.end())
        return true;
    if (const auto* viewport = std::get_if<core::ViewportOutput>(&found->target))
        return viewport->visible;
    return core::displayed_stage_mounts(*snapshot).contains(mount);
}

core::Result<StageChangeContext, core::Diagnostics>
RuntimeCommandGateway::admit_stage_change(StageChangeTiming& timing, bool await_completion) const
{
    using Result = core::Result<StageChangeContext, core::Diagnostics>;
    auto available = require_services("Stage change command");
    if (!available)
        return Result::failure(std::move(available).error());
    auto context = m_services->stage_change_context();
    if (await_completion && !context.script)
        return Result::failure(
            gateway_error("spatial.stage_wait_unavailable",
                          "Waiting requires an active yield-capable Lua invocation"));
    if (context.fast_forward && timing.skippable)
        timing.duration_ms = 0;
    if (timing.duration_ms != 0 && !context.can_ease)
        return Result::failure(
            gateway_error("spatial.stage_easing_unavailable",
                          "A Stage cannot ease before a Room change is committed"));
    return Result::success(std::move(context));
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::apply_queued_stage_changes(core::SessionState& state) const
{
    using Result = core::Result<void, core::Diagnostics>;
    for (const auto& pending : m_commands.pending()) {
        if (const auto* moved = pending.payload.get_if<ChangeStageTransformCommand>()) {
            auto change = solve_stage_look_at(moved->key, moved->change, state);
            if (!change)
                return Result::failure(std::move(change).error());
            auto written = write_stage_transform(m_project, state, moved->key, *change.value_if());
            if (!written)
                return Result::failure(std::move(written).error());
        } else if (const auto* selected = pending.payload.get_if<SelectStageCameraCommand>()) {
            const auto& change = selected->change;
            auto written = state.set_stage_camera(m_project, change.selection_owner, change.mount,
                                                  change.output, change.camera);
            if (!written)
                return Result::failure(std::move(written).error());
        } else if (const auto* committed = pending.payload.get_if<SetStageNodeTransformCommand>()) {
            auto written =
                state.write_stage_node_transform(m_project, committed->key, committed->transform);
            if (!written)
                return Result::failure(std::move(written).error());
        }
    }
    return Result::success();
}

core::Result<bool, core::Diagnostics> RuntimeCommandGateway::set_stage_transform(
    const StageMountSelector& mount, core::StageNodePath path, core::StageTransformChange change,
    StageChangeTiming timing, bool await_completion)
{
    using Result = core::Result<bool, core::Diagnostics>;
    const auto context = admit_stage_change(timing, await_completion);
    if (!context)
        return Result::failure(context.error());
    const auto found = published_stage_node(mount, path);
    if (!found)
        return Result::failure(found.error());
    const auto& target = **found.value_if();
    auto candidate = m_state;
    if (auto queued = apply_queued_stage_changes(candidate); !queued)
        return Result::failure(std::move(queued).error());
    const auto solved = solve_stage_look_at(target.key, change, candidate);
    if (!solved)
        return Result::failure(solved.error());

    // An earlier easing of the same channel still runs when this change starts.
    const bool interrupts = std::ranges::any_of(m_commands.pending(), [&](const auto& pending) {
        const auto* earlier = pending.payload.template get_if<ChangeStageTransformCommand>();
        return earlier && earlier->key == target.key && earlier->timing.duration_ms != 0 &&
               std::ranges::any_of(core::stage_node_channels, [&](const auto channel) {
                   return earlier->change.names(channel) && change.names(channel);
               });
    });
    const bool eases =
        timing.duration_ms != 0 &&
        (interrupts || stage_transform_change_visible(target.key, *solved.value_if(), &candidate));
    const auto saved_stage = [&] {
        return stage_with_saved_transforms(m_services->controller_stage_snapshot(),
                                           target.key.mount, candidate);
    };
    const auto before = eases ? saved_stage() : core::StageSnapshot{};
    auto written = write_stage_transform(m_project, candidate, target.key, *solved.value_if());
    if (!written)
        return Result::failure(std::move(written).error());
    if (eases) {
        const auto after = saved_stage();
        const auto pose = [&](const core::StageSnapshot& stage) {
            const auto saved = stage.desired.find(target.key);
            return core::committed_transform(
                *core::mounted_stage_node(stage, target.key),
                saved == stage.desired.end() ? core::TransformOverride{} : saved->second, {});
        };
        auto valid =
            core::validate_stage_transform_ease(before.stages.front(), target.occurrence,
                                                pose(before), pose(after), *written.value_if());
        if (!valid)
            return Result::failure(std::move(valid).error());
    }
    const bool waits = await_completion && eases;
    auto queued = enqueue(
        ChangeStageTransformCommand{target.occurrence, target.key, std::move(change), timing,
                                    waits ? context.value_if()->script : std::nullopt});
    return queued ? Result::success(waits) : Result::failure(std::move(queued).error());
}

core::Result<bool, core::Diagnostics> RuntimeCommandGateway::set_stage_camera(
    const StageMountSelector& mount, std::optional<core::StageOutputId> output,
    std::optional<core::StageNodePath> camera,
    std::optional<core::compiled::CameraSelectionOwner> selection_owner, StageChangeTiming timing,
    bool await_completion)
{
    using Result = core::Result<bool, core::Diagnostics>;
    const auto context = admit_stage_change(timing, await_completion);
    if (!context)
        return Result::failure(context.error());
    const auto key = resolve_stage_mount(mount);
    if (!key)
        return Result::failure(key.error());
    const auto invocation = running_stage_invocation(m_state);
    if (!selection_owner && !invocation)
        return Result::failure(
            gateway_error("spatial.camera_selection_owner_required",
                          "Outside a Scene or Dialogue, set_camera requires a selection_owner"));
    auto owner = resolve_camera_selection_owner(
        m_state, invocation,
        selection_owner.value_or(core::compiled::CameraSelectionOwner::Invocation),
        *key.value_if());
    if (!owner)
        return Result::failure(
            gateway_error("spatial.invalid_camera_selection_owner",
                          "This owner cannot select a Camera on the target Stage mount"));
    const auto& stage = *std::ranges::find(m_services->controller_stage_snapshot().stages,
                                           *key.value_if(), &core::MountedStage::key);
    if (stage.nodes.empty())
        return Result::failure(
            gateway_error("spatial.invalid_camera_selection_target", "The Stage has no Nodes"));
    StageCameraChange change{stage.key, stage.stage, std::move(output), std::move(*owner),
                             std::nullopt};
    if (camera)
        change.camera = core::StageNodeAddress{{}, std::move(*camera)};
    auto candidate = m_state;
    if (auto queued = apply_queued_stage_changes(candidate); !queued)
        return Result::failure(std::move(queued).error());
    const auto changed = candidate.set_stage_camera(m_project, change.selection_owner, change.mount,
                                                    change.output, change.camera);
    if (!changed)
        return Result::failure(changed.error());
    const auto resolved = core::resolve_stage_output(stage.outputs, change.output);
    const bool waits =
        await_completion && timing.duration_ms != 0 && *changed.value_if() && resolved &&
        stage_output_displayed(change.mount, static_cast<std::uint32_t>(resolved->index));
    auto queued =
        enqueue(SelectStageCameraCommand{stage.nodes.front().occurrence, std::move(change), timing,
                                         waits ? context.value_if()->script : std::nullopt});
    return queued ? Result::success(waits) : Result::failure(std::move(queued).error());
}

core::Result<bool, core::Diagnostics>
RuntimeCommandGateway::set_composition_inputs(const core::StageId& stage, core::StageNodePath path,
                                              const CompositionInputArguments& arguments,
                                              StageChangeTiming timing, bool await_completion)
{
    using Result = core::Result<bool, core::Diagnostics>;
    const auto reject = [](std::string code, std::string message) {
        return Result::failure(gateway_error(std::move(code), std::move(message)));
    };
    auto available = require_services("Composition Input command");
    if (!available)
        return Result::failure(std::move(available).error());
    const auto context = m_services->stage_change_context();
    if (await_completion && !context.script)
        return reject("composition.input_wait_unavailable",
                      "Waiting requires an active yield-capable Lua invocation");
    const auto* spatial = m_project.spatial();
    const auto* target = unique_gameplay_stage_node(stage, {{}, std::move(path)}, std::nullopt);
    const auto* mount = spatial && target
                            ? core::find_mounted_stage_node(
                                  *spatial, core::RoomStageMount{target->key.mount.slot, stage},
                                  target->key.address)
                            : nullptr;
    if (!mount || !mount->composition)
        return reject("composition.invalid_desired_target",
                      "Input target must be a unique mounted gameplay Composition mount");
    auto change = type_composition_input_change(*spatial, *mount, arguments);
    if (!change)
        return Result::failure(std::move(change).error());
    if (context.fast_forward && timing.skippable)
        timing.duration_ms = 0;

    core::CompositionInputs current;
    if (const auto saved = m_state.stage_composition_inputs().find(target->key);
        saved != m_state.stage_composition_inputs().end())
        current = saved->second;
    for (const auto& pending : m_commands.pending())
        if (const auto* earlier = pending.payload.get_if<SetCompositionInputsCommand>();
            earlier && earlier->occurrence == target->occurrence && earlier->key == target->key)
            current = merge_composition_inputs(std::move(current), earlier->change);
    auto prepared = prepare_composition_input_change(
        *spatial, core::property_bound_stage(m_project, m_state, target->key.mount, stage), stage,
        target->key, std::move(current), change.value());
    if (!prepared)
        return Result::failure(std::move(prepared).error());
    auto candidate = m_state;
    auto checked = candidate.set_stage_composition_inputs(m_project, target->key,
                                                          std::move(prepared.value().saved));
    if (!checked)
        return Result::failure(std::move(checked).error());
    if (prepared.value().easing.inputs.empty())
        timing.duration_ms = 0;
    if (timing.duration_ms != 0 && !context.can_ease)
        return reject("composition.input_easing_unavailable",
                      "Inputs cannot ease before a Room change is committed");
    const bool waits = await_completion && timing.duration_ms != 0;
    auto queued = enqueue(SetCompositionInputsCommand{target->occurrence, target->key,
                                                      std::move(change).value(), timing,
                                                      waits ? context.script : std::nullopt});
    return queued ? Result::success(waits) : Result::failure(std::move(queued).error());
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::set_stage_light(const core::StageId& stage, core::StageNodePath path,
                                       core::LightOverride patch)
{
    using Result = core::Result<void, core::Diagnostics>;
    const auto bad = [] {
        return Result::failure(
            gateway_error("spatial.invalid_light_target",
                          "Light target must be a unique mounted gameplay Stage Node"));
    };
    const core::StageNodeAddress address{{}, std::move(path)};
    if (!core::valid_light_override(patch))
        return bad();
    const auto* target = unique_gameplay_stage_node(stage, address, core::StageSpace::World3D);
    if (!target)
        return bad();
    auto candidate = m_state;
    for (const auto& pending : m_commands.pending())
        if (const auto* light = pending.payload.get_if<SetStageLightCommand>();
            light && light->occurrence == target->occurrence && light->key == target->key) {
            auto changed = candidate.set_stage_node_light(m_project, light->key, light->patch);
            if (!changed)
                return changed;
        }
    auto checked = candidate.set_stage_node_light(m_project, target->key, patch);
    if (!checked)
        return checked;
    return enqueue(SetStageLightCommand{target->occurrence, target->key, patch});
}

core::Result<StageMotionPosition, core::Diagnostics> RuntimeCommandGateway::stage_playback(
    core::PresentationOwner owner, const core::compiled::StageMotionInstructionTarget& target,
    const PlaybackIdentity* expected, const StageMotionControl* control)
{
    using Result = core::Result<StageMotionPosition, core::Diagnostics>;
    auto valid = require_gameplay_owner(m_project, m_state, owner);
    if (!valid)
        return Result::failure(valid.error());
    const auto mount = resolve_model_playback_mount(m_project, m_state, owner, target.slot);
    if (!mount || !m_services)
        return Result::failure(gateway_error("playback.unavailable", "Stage mount unavailable."));
    if (std::holds_alternative<core::ContinuousStagePresentationOwner>(mount->key.owner))
        for (const auto& flow : m_state.flow_stack()) {
            const auto* scene = std::get_if<core::SceneFrame>(&flow);
            const auto* definition = scene ? m_project.find_scene(scene->scene) : nullptr;
            if (definition &&
                !std::holds_alternative<core::compiled::InheritedSceneStage>(definition->stage))
                return Result::failure(
                    gateway_error("playback.isolated",
                                  "An isolated Scene cannot control a continuous Room Stage."));
        }
    core::StageNodeKey key{mount->key, target.address};
    const auto* node = core::mounted_stage_node(m_services->controller_stage_snapshot(), key);
    if (!node)
        return Result::failure(gateway_error("playback.unpublished", "Stage node is unavailable."));
    auto result = m_services->stage_playback(key, node->occurrence, expected, control);
    if (result && control && !std::holds_alternative<StageMotionCancelWaits>(*control)) {
        m_state.control_stage_playback(key, result.value());
        record_structural_mutation();
    }
    return result;
}
core::Result<bool, core::Diagnostics> RuntimeCommandGateway::validate_stage_playback_wait(
    core::PresentationOwner owner, const core::compiled::StageMotionInstructionTarget& target,
    const PlaybackIdentity* expected, const StageMotionControl* control,
    const PlaybackWaitSpec& wait)
{
    using Result = core::Result<bool, core::Diagnostics>;
    auto valid = require_gameplay_owner(m_project, m_state, owner);
    if (!valid)
        return Result::failure(valid.error());
    const auto mount = resolve_model_playback_mount(m_project, m_state, owner, target.slot);
    if (!mount || !m_services)
        return Result::failure(gateway_error("playback.unavailable", "Stage mount unavailable."));
    if (std::holds_alternative<core::ContinuousStagePresentationOwner>(mount->key.owner))
        for (const auto& flow : m_state.flow_stack()) {
            const auto* scene = std::get_if<core::SceneFrame>(&flow);
            const auto* definition = scene ? m_project.find_scene(scene->scene) : nullptr;
            if (definition &&
                !std::holds_alternative<core::compiled::InheritedSceneStage>(definition->stage))
                return Result::failure(
                    gateway_error("playback.isolated",
                                  "An isolated Scene cannot control a continuous Room Stage."));
        }
    core::StageNodeKey key{mount->key, target.address};
    const auto* node = core::mounted_stage_node(m_services->controller_stage_snapshot(), key);
    if (!node)
        return Result::failure(gateway_error("playback.unpublished", "Stage node is unavailable."));
    return m_services->validate_stage_playback_wait(key, node->occurrence, expected, control, wait);
}
core::Result<bool, core::Diagnostics> RuntimeCommandGateway::register_stage_playback_wait(
    core::PresentationOwner owner, const core::compiled::StageMotionInstructionTarget& target,
    const PlaybackIdentity* expected, const PlaybackWaitSpec& wait,
    std::optional<core::PresentationFlowCompletion> completion)
{
    using Result = core::Result<bool, core::Diagnostics>;
    auto valid = require_gameplay_owner(m_project, m_state, owner);
    if (!valid)
        return Result::failure(valid.error());
    const auto mount = resolve_model_playback_mount(m_project, m_state, owner, target.slot);
    if (!mount || !m_services)
        return Result::failure(gateway_error("playback.unavailable", "Stage mount unavailable."));
    if (std::holds_alternative<core::ContinuousStagePresentationOwner>(mount->key.owner))
        for (const auto& flow : m_state.flow_stack()) {
            const auto* scene = std::get_if<core::SceneFrame>(&flow);
            const auto* definition = scene ? m_project.find_scene(scene->scene) : nullptr;
            if (definition &&
                !std::holds_alternative<core::compiled::InheritedSceneStage>(definition->stage))
                return Result::failure(
                    gateway_error("playback.isolated",
                                  "An isolated Scene cannot control a continuous Room Stage."));
        }
    core::StageNodeKey key{mount->key, target.address};
    const auto* node = core::mounted_stage_node(m_services->controller_stage_snapshot(), key);
    if (!node)
        return Result::failure(gateway_error("playback.unpublished", "Stage node is unavailable."));
    return m_services->register_stage_playback_wait(key, node->occurrence, expected, wait,
                                                    std::move(completion));
}
std::optional<PlayVideoOutcome> RuntimeCommandGateway::take_last_playback_wait_outcome()
{
    return m_services ? m_services->take_last_playback_wait_outcome() : std::nullopt;
}
core::Result<std::uint64_t, core::Diagnostics> RuntimeCommandGateway::subscribe_stage_playback(
    core::PresentationOwner target_owner,
    const core::compiled::StageMotionInstructionTarget& target, const PlaybackIdentity* expected,
    core::PresentationOwner subscription_owner, PlaybackEventKind event,
    std::optional<std::string> marker_filter)
{
    using Result = core::Result<std::uint64_t, core::Diagnostics>;
    auto valid_target = require_gameplay_owner(m_project, m_state, target_owner);
    if (!valid_target)
        return Result::failure(valid_target.error());
    auto valid_sub = require_gameplay_owner(m_project, m_state, subscription_owner);
    if (!valid_sub)
        return Result::failure(valid_sub.error());
    const auto mount = resolve_model_playback_mount(m_project, m_state, target_owner, target.slot);
    if (!mount || !m_services)
        return Result::failure(gateway_error("playback.unavailable", "Stage mount unavailable."));
    if (std::holds_alternative<core::ContinuousStagePresentationOwner>(mount->key.owner))
        for (const auto& flow : m_state.flow_stack()) {
            const auto* scene = std::get_if<core::SceneFrame>(&flow);
            const auto* definition = scene ? m_project.find_scene(scene->scene) : nullptr;
            if (definition &&
                !std::holds_alternative<core::compiled::InheritedSceneStage>(definition->stage))
                return Result::failure(
                    gateway_error("playback.isolated",
                                  "An isolated Scene cannot control a continuous Room Stage."));
        }
    core::StageNodeKey key{mount->key, target.address};
    const auto* node = core::mounted_stage_node(m_services->controller_stage_snapshot(), key);
    if (!node)
        return Result::failure(gateway_error("playback.unpublished", "Stage node is unavailable."));
    return m_services->subscribe_stage_playback(key, node->occurrence, expected, subscription_owner,
                                                event, std::move(marker_filter));
}
bool RuntimeCommandGateway::unsubscribe_stage_playback(std::uint64_t subscription_id)
{
    return m_services && m_services->unsubscribe_stage_playback(subscription_id);
}
core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
RuntimeCommandGateway::cinematic_playback(const core::CinematicPlaybackFilter& filter,
                                          const PlaybackIdentity* expected,
                                          const StageMotionControl* control)
{
    using Result = core::Result<core::CinematicPlaybackStatus, core::Diagnostics>;
    if (!m_services)
        return Result::failure(
            gateway_error("playback.unavailable", "Cinematic playback is unavailable."));
    return m_services->cinematic_playback(filter, expected, control);
}
core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
RuntimeCommandGateway::cinematic_audio_control(core::PresentationOperationId operation,
                                               const PlaybackIdentity* expected,
                                               std::optional<float> volume,
                                               std::optional<bool> muted)
{
    using Result = core::Result<core::CinematicPlaybackStatus, core::Diagnostics>;
    if (!m_services)
        return Result::failure(
            gateway_error("playback.unavailable", "Cinematic playback is unavailable."));
    return m_services->cinematic_audio_control(operation, expected, volume, muted);
}
core::Result<bool, core::Diagnostics> RuntimeCommandGateway::validate_cinematic_playback_wait(
    core::PresentationOperationId operation, const PlaybackIdentity* expected,
    const StageMotionControl* control, const PlaybackWaitSpec& wait)
{
    using Result = core::Result<bool, core::Diagnostics>;
    if (!m_services)
        return Result::failure(
            gateway_error("playback.unavailable", "Cinematic playback wait is unavailable."));
    return m_services->validate_cinematic_playback_wait(operation, expected, control, wait);
}
core::Result<bool, core::Diagnostics> RuntimeCommandGateway::register_cinematic_playback_wait(
    core::PresentationOperationId operation, const PlaybackIdentity* expected,
    const PlaybackWaitSpec& wait, std::optional<core::PresentationFlowCompletion> completion)
{
    using Result = core::Result<bool, core::Diagnostics>;
    if (!m_services)
        return Result::failure(
            gateway_error("playback.unavailable", "Cinematic playback wait is unavailable."));
    return m_services->register_cinematic_playback_wait(operation, expected, wait,
                                                        std::move(completion));
}
core::Result<std::uint64_t, core::Diagnostics> RuntimeCommandGateway::subscribe_cinematic_playback(
    core::PresentationOperationId operation, const PlaybackIdentity* expected,
    core::PresentationOwner subscription_owner, PlaybackEventKind event,
    std::optional<std::string> marker_filter)
{
    using Result = core::Result<std::uint64_t, core::Diagnostics>;
    auto valid_sub = require_gameplay_owner(m_project, m_state, subscription_owner);
    if (!valid_sub)
        return Result::failure(valid_sub.error());
    if (!m_services)
        return Result::failure(
            gateway_error("playback.unavailable", "Cinematic playback callbacks are unavailable."));
    return m_services->subscribe_cinematic_playback(operation, expected, subscription_owner, event,
                                                    std::move(marker_filter));
}
core::Result<core::PresentationOperationId, core::Diagnostics>
RuntimeCommandGateway::scene_video_event_operation(const core::SceneStepId& event,
                                                   std::optional<core::FlowFrameId> owner,
                                                   std::optional<core::SceneId> scene) const
{
    using Result = core::Result<core::PresentationOperationId, core::Diagnostics>;
    if (!m_services)
        return Result::failure(
            gateway_error("playback.unavailable", "Cinematic playback is unavailable."));
    if (!owner || !scene) {
        if (m_state.flow_stack().empty())
            return Result::failure(
                gateway_error("playback.unavailable",
                              "Play Video Event targeting requires an active Scene invocation."));
        const auto* frame = std::get_if<core::SceneFrame>(&m_state.flow_stack().back());
        if (!frame)
            return Result::failure(
                gateway_error("playback.unavailable",
                              "Play Video Event targeting requires an active Scene invocation."));
        owner = frame->frame_id;
        scene = frame->scene;
    }
    if (auto op = m_services->scene_video_event_operation(*owner, *scene, event))
        return Result::success(*op);
    return Result::failure(
        gateway_error("playback.unavailable",
                      "No active cinematic Playback Instance found for Play Video Event '" +
                          event.text() + "'."));
}
core::Result<void, core::Diagnostics>
RuntimeCommandGateway::apply_model_playback(core::PresentationOwner owner,
                                            core::compiled::ModelPlaybackCommand command)
{
    using Result = core::Result<void, core::Diagnostics>;
    auto valid = require_gameplay_owner(m_project, m_state, owner);
    if (!valid)
        return valid;
    const auto* spatial = m_project.spatial();
    if (!m_services || !spatial || !core::valid_stage_node_address(command.target.address))
        return Result::failure(
            gateway_error("model.invalid_target", "Model playback target is unavailable."));
    const auto resolved_mount =
        resolve_model_playback_mount(m_project, m_state, owner, command.target.slot);
    if (!resolved_mount)
        return Result::failure(
            gateway_error("model.invalid_target", "Model Stage mount is unavailable."));
    const auto& mount = resolved_mount->key;
    if (std::holds_alternative<core::ContinuousStagePresentationOwner>(mount.owner))
        for (const auto& flow : m_state.flow_stack()) {
            const auto* scene = std::get_if<core::SceneFrame>(&flow);
            const auto* definition = scene ? m_project.find_scene(scene->scene) : nullptr;
            if (definition &&
                !std::holds_alternative<core::compiled::InheritedSceneStage>(definition->stage))
                return Result::failure(
                    gateway_error("model.invalid_target",
                                  "An isolated Scene cannot mutate a continuous Room Stage."));
        }
    core::StageNodeKey key{mount, command.target.address};
    const auto& snapshot = m_services->controller_stage_snapshot();
    const core::MountedStageNode* target = nullptr;
    for (const auto& stage : snapshot.stages)
        if (stage.key == mount) {
            const auto node = std::ranges::find(stage.nodes, key, &core::MountedStageNode::key);
            if (node != stage.nodes.end())
                target = &*node;
            break;
        }
    if (core::character_model_intent_command(command.action) &&
        (!target || std::ranges::none_of(target->attachments, [](const auto& attachment) {
            return std::holds_alternative<core::Model>(attachment);
        })))
        if (const auto* cast =
                core::find_stage_cast_model_target(*spatial, resolved_mount->stage, key.address)) {
            key.address = core::stage_cast_model_address(resolved_mount->stage, *cast);
            target = core::mounted_stage_node(snapshot, key);
        }
    if (!target || target->transient || (snapshot.activity && snapshot.activity->mount == mount))
        return Result::failure(gateway_error("model.invalid_target",
                                             "Model target must be a mounted durable Stage Node."));
    const core::Model* model = nullptr;
    for (const auto& attachment : target->attachments)
        if (const auto* candidate = std::get_if<core::Model>(&attachment)) {
            if (model)
                return Result::failure(
                    gateway_error("model.ambiguous_target", "Model target is ambiguous."));
            model = candidate;
        }
    if (!model)
        return Result::failure(gateway_error("model.invalid_target", "Stage Node has no Model."));
    std::optional<core::ModelPlayback> projected;
    if (const auto it = m_state.model_playback_state().find(key);
        it != m_state.model_playback_state().end())
        projected = it->second;
    // Validate against earlier queued writes to the same live occurrence, so a
    // play followed by pause in one Lua callback has the usual ordered semantics.
    for (const auto& pending : m_commands.pending())
        if (const auto* playback = pending.payload.get_if<ApplyModelPlaybackCommand>();
            playback && playback->occurrence == target->occurrence && playback->key == key) {
            const auto source =
                playback->command.fade_ms ? m_services->model_playback_source(key) : nullptr;
            auto next = core::apply_model_playback_command(
                *model, projected ? &*projected : nullptr, playback->command, false, source.get());
            if (!next)
                return Result::failure(next.error());
            projected = std::move(next).value();
        }
    const auto source = command.fade_ms ? m_services->model_playback_source(key) : nullptr;
    auto next = core::apply_model_playback_command(*model, projected ? &*projected : nullptr,
                                                   command, false, source.get());
    if (!next)
        return Result::failure(next.error());
    const auto stage = std::ranges::find(snapshot.stages, mount, &core::MountedStage::key);
    if (auto targets = core::validate_model_socket_targets(*stage, next.value()); !targets)
        return Result::failure(std::move(targets).error());
    return enqueue(ApplyModelPlaybackCommand{target->occurrence, key, std::move(command)});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::upsert_mounted_layout(core::DesiredMountedLayout value,
                                             std::optional<LayoutFadeRequest> entrance)
{
    auto owner = require_gameplay_owner(m_project, m_state, value.owner);
    if (!owner)
        return owner;
    if (entrance && entrance->duration.count() <= 0)
        return core::Result<void, core::Diagnostics>::failure(gateway_error(
            "runtime.invalid_layout_transition", "Layout fade duration must be greater than zero"));
    if (entrance && m_commands.has_pending_layout_fade())
        return core::Result<void, core::Diagnostics>::failure(gateway_error(
            "runtime.presentation_operation_already_pending",
            "Only one finite Layout fade may be requested in one runtime command batch"));
    if (!value.feed_bindings.empty()) {
        const auto* layout_definition = m_project.find_layout(value.layout);
        if (!layout_definition ||
            std::holds_alternative<core::ShellPresentationOwner>(value.owner) ||
            std::holds_alternative<core::RoomOverlayLayoutMountKey>(value.key) ||
            std::holds_alternative<core::RoomPlacementLayoutMountKey>(value.key) ||
            (value.policy.plane != core::PresentationPlane::GameUi &&
             value.policy.plane != core::PresentationPlane::Modal))
            return core::Result<void, core::Diagnostics>::failure(gateway_error(
                "layout.camera_feed_unsupported_context",
                "Camera feed bindings are allowed only on custom screen GameUi or Modal Mounts"));
        for (std::size_t index = 0; index < value.feed_bindings.size(); ++index) {
            const auto& binding = value.feed_bindings[index];
            const bool declared = std::ranges::any_of(
                layout_definition->contract.feeds, [&](const core::LayoutFeedPortDefinition& port) {
                    return port.id == binding.port;
                });
            if (!declared)
                return core::Result<void, core::Diagnostics>::failure(
                    gateway_error("runtime.undeclared_layout_feed_port",
                                  "Mounted Layout feed binding '" + binding.port +
                                      "' is not declared by the Layout contract"));
            if (std::holds_alternative<core::ShellPresentationOwner>(binding.mount.owner))
                return core::Result<void, core::Diagnostics>::failure(
                    gateway_error("runtime.invalid_layout_feed_binding",
                                  "A camera feed binding cannot target a Shell owner"));
            for (std::size_t other = 0; other < index; ++other) {
                if (value.feed_bindings[other].port == binding.port)
                    return core::Result<void, core::Diagnostics>::failure(gateway_error(
                        "runtime.duplicate_layout_feed_binding",
                        "Mounted Layout binds feed port '" + binding.port + "' more than once"));
            }
        }
    }
    return enqueue(UpsertMountedLayoutCommand{std::move(value), entrance});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::remove_mounted_layout(core::MountedLayoutPresentationKey key,
                                             core::PresentationOwner owner,
                                             std::optional<LayoutFadeRequest> exit)
{
    auto valid = require_gameplay_owner(m_project, m_state, owner);
    if (!valid)
        return valid;
    if (exit && exit->duration.count() <= 0)
        return core::Result<void, core::Diagnostics>::failure(gateway_error(
            "runtime.invalid_layout_transition", "Layout fade duration must be greater than zero"));
    if (exit && m_commands.has_pending_layout_fade())
        return core::Result<void, core::Diagnostics>::failure(gateway_error(
            "runtime.presentation_operation_already_pending",
            "Only one finite Layout fade may be requested in one runtime command batch"));
    return enqueue(RemoveMountedLayoutCommand{std::move(key), std::move(owner), exit});
}

core::Result<std::optional<core::DesiredMountedLayout>, core::Diagnostics>
RuntimeCommandGateway::mounted_layout(const core::MountedLayoutPresentationKey& key,
                                      const core::PresentationOwner& owner) const
{
    const auto found =
        std::find_if(m_state.mounted_layouts().begin(), m_state.mounted_layouts().end(),
                     [&key, &owner](const core::DesiredMountedLayout& value) {
                         return value.key == key && value.owner == owner;
                     });
    return core::Result<std::optional<core::DesiredMountedLayout>, core::Diagnostics>::success(
        found == m_state.mounted_layouts().end()
            ? std::nullopt
            : std::optional<core::DesiredMountedLayout>{*found});
}

std::vector<core::PersistableValue>
RuntimeCommandGateway::layout_states(const core::LayoutId& layout_id) const
{
    std::vector<core::PersistableValue> values;
    for (const auto& slot : m_state.layout_state_slots())
        if (slot.layout == layout_id)
            values.push_back(slot.value);
    return values;
}

core::Result<std::optional<core::LayoutId>, core::Diagnostics>
RuntimeCommandGateway::layout(core::compiled::LayoutSlot slot) const
{
    return m_state.layout(slot);
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::set_layout(core::compiled::LayoutSlot slot, core::LayoutId layout_id)
{
    if (slot > core::compiled::LayoutSlot::Custom || m_project.find_layout(layout_id) == nullptr)
        return core::Result<void, core::Diagnostics>::failure(gateway_error(
            "runtime.invalid_layout", "Layout command references an invalid slot or Layout"));
    return enqueue(
        SetReservedLayoutCommand{m_state.session_presentation_owner(), slot, std::move(layout_id)});
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::clear_layout(core::compiled::LayoutSlot slot)
{
    if (slot > core::compiled::LayoutSlot::Custom)
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.invalid_layout_slot", "Layout slot is invalid"));
    return enqueue(RemoveMountedLayoutCommand{core::ReservedLayoutMountKey{slot},
                                              m_state.session_presentation_owner(), std::nullopt});
}

core::Result<bool, core::Diagnostics> RuntimeCommandGateway::gameplay_paused() const
{
    return core::Result<bool, core::Diagnostics>::success(m_state.gameplay_paused());
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::set_gameplay_paused(bool paused)
{
    const bool before = m_state.gameplay_paused();
    m_state.set_gameplay_paused(paused);
    if (before != paused)
        record_structural_mutation();
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::set_gameplay_cursor(std::string name)
{
    auto available = require_services("Gameplay cursor command");
    if (!available)
        return available;
    return m_services->set_gameplay_cursor(std::move(name));
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::set_gameplay_cursor_image(core::AssetId asset,
                                                 std::optional<std::uint32_t> hotspot_x,
                                                 std::optional<std::uint32_t> hotspot_y)
{
    auto available = require_services("Gameplay cursor image command");
    if (!available)
        return available;
    return m_services->set_gameplay_cursor_image(std::move(asset), hotspot_x, hotspot_y);
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::clear_gameplay_cursor()
{
    auto available = require_services("Gameplay cursor clear command");
    if (!available)
        return available;
    return m_services->clear_gameplay_cursor();
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::request_motion(MotionRequest request)
{
    auto available = require_services("Motion command");
    if (!available)
        return available;
    if (request.transition_target) {
        auto owner = require_gameplay_owner(m_project, m_state, request.transition_target->owner);
        if (!owner)
            return owner;
    }
    return m_services->request_motion(std::move(request));
}

core::Result<PlayVideoStarted, core::Diagnostics>
RuntimeCommandGateway::request_play_video(PlayVideoRequest request)
{
    using Result = core::Result<PlayVideoStarted, core::Diagnostics>;
    auto available = require_services("Play Video command");
    if (!available)
        return Result::failure(std::move(available).error());
    auto owner = require_gameplay_owner(m_project, m_state, request.owner);
    if (!owner)
        return Result::failure(std::move(owner).error());
    return m_services->request_play_video(std::move(request));
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::request_cinematic_control(CinematicControlCommand command)
{
    auto available = require_services("Cinematic control command");
    if (!available)
        return available;
    return m_services->request_cinematic_control(std::move(command));
}

std::optional<PlayVideoOutcome> RuntimeCommandGateway::take_last_play_video_outcome()
{
    return m_services ? m_services->take_last_play_video_outcome() : std::nullopt;
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::request_audio(
    core::compiled::AudioAction action, core::compiled::AudioPurpose purpose,
    std::optional<core::AssetId> asset, std::chrono::milliseconds fade, double gain, double pan,
    bool await_completion, core::compiled::AudioCausality causality,
    core::compiled::AudioPausePolicy pause_policy, core::compiled::AudioSkipBehavior skip_behavior,
    std::optional<std::uint64_t> start_ms, std::optional<core::CharacterId> speaker,
    bool speech_sync, bool duck, std::optional<core::compiled::AudioSpatialBinding> spatial_binding)
{
    auto available = require_services("Audio command");
    if (!available)
        return available;
    return m_services->request_audio(action, purpose, std::move(asset), fade, gain, pan,
                                     await_completion, causality, pause_policy, skip_behavior,
                                     start_ms, std::move(speaker), speech_sync, duck,
                                     std::move(spatial_binding));
}

core::Result<std::size_t, core::Diagnostics>
RuntimeCommandGateway::seek_audio(core::AudioSeekSelection selection,
                                  std::optional<core::PresentationOwner> owner,
                                  std::uint64_t time_ms)
{
    using Result = core::Result<std::size_t, core::Diagnostics>;
    auto available = require_services("Audio seek command");
    if (!available)
        return Result::failure(std::move(available).error());
    if (time_ms > core::compiled::max_audio_time_ms)
        return Result::failure(gateway_error("runtime.invalid_audio_seek", "Invalid seek offset"));
    if (!owner) {
        owner = m_state.session_presentation_owner();
        if (std::holds_alternative<core::compiled::AudioPurpose>(selection) &&
            !m_state.flow_stack().empty()) {
            const auto& top = m_state.flow_stack().back();
            if (const auto* scene = std::get_if<core::SceneFrame>(&top))
                owner = core::ScenePresentationOwner{scene->frame_id, scene->scene};
            else if (const auto* dialogue = std::get_if<core::DialogueFrame>(&top))
                owner = core::DialoguePresentationOwner{dialogue->frame_id, dialogue->dialogue};
        }
    }
    auto valid = require_gameplay_owner(m_project, m_state, *owner);
    if (!valid)
        return Result::failure(std::move(valid).error());
    if (const auto* instance = std::get_if<core::DesiredAudioInstanceId>(&selection)) {
        if (!m_state.desired_audio(*instance, *owner))
            return Result::failure(gateway_error(
                "audio.seek_instance_missing", "Desired audio instance does not exist for owner"));
        return m_services->seek_audio(core::DesiredAudioOperationTarget{*instance, *owner},
                                      time_ms);
    }
    const auto purpose = std::get<core::compiled::AudioPurpose>(selection);
    if (purpose > core::compiled::AudioPurpose::UiSound)
        return Result::failure(
            gateway_error("runtime.invalid_audio_seek", "Invalid audio purpose"));
    return m_services->seek_audio(core::AudioPurposeOperationTarget{purpose, *owner}, time_ms);
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::append_text_log(core::TextLogEntry entry)
{
    auto changed = m_state.append_text_log(m_project, std::move(entry));
    if (changed)
        record_structural_mutation();
    return changed;
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::clear_text_log()
{
    const bool changed = !m_state.text_log().empty();
    m_state.clear_text_log();
    if (changed)
        record_structural_mutation();
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::continue_game()
{
    auto available = require_services("Game.continue");
    if (!available)
        return available;
    m_services->queue_input(core::ContinueInput{});
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::choose(std::size_t index)
{
    auto available = require_services("Game.choose");
    if (!available)
        return available;
    const auto& view = m_services->current_view();
    if (view.scene && view.scene->choice) {
        if (index >= view.scene->choice->options.size())
            return core::Result<void, core::Diagnostics>::failure(index_error("Game.choose"));
        m_services->queue_input(
            core::SelectSceneChoiceInput{view.scene->choice->options[index].option});
        return core::Result<void, core::Diagnostics>::success();
    }
    if (view.dialogue && view.dialogue->choice) {
        if (index >= view.dialogue->choice->options.size())
            return core::Result<void, core::Diagnostics>::failure(index_error("Game.choose"));
        m_services->queue_input(
            core::SelectDialogueChoiceInput{view.dialogue->choice->options[index].edge});
        return core::Result<void, core::Diagnostics>::success();
    }
    return core::Result<void, core::Diagnostics>::failure(index_error("Game.choose"));
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::navigate(std::size_t index)
{
    auto available = require_services("Game.navigate");
    if (!available)
        return available;
    const auto& view = m_services->current_view();
    if (!view.room || index >= view.room->exits.size())
        return core::Result<void, core::Diagnostics>::failure(index_error("Game.navigate"));
    m_services->queue_input(core::NavigateRoomInput{view.room->exits[index].exit});
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::select_interactable(core::InteractableInstanceId interactable)
{
    auto available = require_services("Game.select_interactable");
    if (!available)
        return available;
    if (m_world.resolved_configuration(interactable) == nullptr) {
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.unknown_interactable", "Interactable definition is missing"));
    }
    m_services->queue_input(core::SelectInteractionSubjectsInput{
        {core::compiled::InteractableInteractionSubject{std::move(interactable)}}});
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::clear_selection()
{
    auto available = require_services("Game.clear_selection");
    if (!available)
        return available;
    m_services->queue_input(core::ClearInteractionSubjectSelectionInput{});
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::run_interaction(core::VerbId verb,
                                       std::vector<core::InteractionSubjectBinding> bindings)
{
    auto available = require_services("Game.run_interaction");
    if (!available)
        return available;
    if (m_project.find_verb(verb) == nullptr) {
        return core::Result<void, core::Diagnostics>::failure(
            gateway_error("runtime.unknown_verb", "Verb definition is missing"));
    }
    for (const auto& binding : bindings)
        if (!std::visit(
                [this](const auto& value) {
                    using T = std::decay_t<decltype(value)>;
                    if constexpr (std::is_same_v<T, core::compiled::CharacterInteractionSubject>)
                        return m_world.resolved_configuration(value.character) != nullptr;
                    else if constexpr (std::is_same_v<
                                           T, core::compiled::InteractableInteractionSubject>)
                        return m_world.resolved_configuration(value.interactable) != nullptr;
                    else {
                        static_assert(std::is_same_v<T, core::compiled::FeatureInteractionSubject>);
                        return std::visit(
                            [this](const auto& feature) {
                                const auto* owner = m_world.resolved_configuration([&]() {
                                    if constexpr (std::is_same_v<std::decay_t<decltype(feature)>,
                                                                 core::RoomFeatureRef>)
                                        return feature.room;
                                    else
                                        return feature.interactable;
                                }());
                                return owner &&
                                       std::any_of(owner->features.begin(), owner->features.end(),
                                                   [&](const auto& item) {
                                                       return item.identity.id ==
                                                              feature.feature_id;
                                                   });
                            },
                            value.feature);
                    }
                },
                binding.subject))
            return core::Result<void, core::Diagnostics>::failure(
                gateway_error("runtime.unknown_interaction_subject",
                              "Interaction subject definition is missing"));
    m_services->queue_input(core::InvokeInteractionInput{std::move(verb), std::move(bindings)});
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics>
RuntimeCommandGateway::restart(core::PersistableValue startup_context, bool show_title)
{
    auto available = require_services("Game.restart");
    if (!available)
        return available;
    m_services->queue_input(core::ResetRuntimeInput{std::move(startup_context), show_title});
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::save(core::TypedSaveSlotId slot)
{
    auto available = require_services("Game.save");
    if (!available)
        return available;
    m_services->queue_input(core::SaveRuntimeInput{slot});
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::load(core::TypedSaveSlotId slot)
{
    auto available = require_services("Game.load");
    if (!available)
        return available;
    m_services->queue_input(core::LoadRuntimeInput{slot});
    return core::Result<void, core::Diagnostics>::success();
}

core::Result<void, core::Diagnostics> RuntimeCommandGateway::autosave()
{
    return save(core::TypedSaveSlotId::autosave());
}

void RuntimeCommandGateway::request_autosave_safe_point()
{
    (void)enqueue(RequestAutosaveCommand{});
}

std::vector<RuntimeEvent> RuntimeCommandGateway::take_events() noexcept
{
    std::vector<RuntimeEvent> result;
    result.swap(m_events);
    return result;
}

MutationImpactJournal RuntimeCommandGateway::take_mutation_impacts() noexcept
{
    auto result = m_mutations;
    m_mutations.clear();
    return result;
}

bool RuntimeCommandGateway::has_frame_sensitive_command() const noexcept
{
    // Autosave is the only command that can safely remain queued while a frame-sensitive command
    // changes or destroys the active Flow owner.
    auto copy = m_commands;
    while (auto command = copy.pop_front()) {
        if (!(command->payload).holds<RequestAutosaveCommand>())
            return true;
    }
    return false;
}

void RuntimeCommandGateway::clear_transient_state() noexcept
{
    m_commands.clear();
    m_events.clear();
    m_mutations.clear();
}

void RuntimeCommandGateway::record_structural_mutation() noexcept
{
    m_mutations.record(MutationImpact::StructuralStateChanged);
    m_mutations.record(MutationImpact::GameplayUiInvalidated);
    m_mutations.record(MutationImpact::PresentationInvalidated);
    m_mutations.record(MutationImpact::CheckpointReadinessInvalidated);
    m_mutations.record(MutationImpact::RoomPresentationInvalidated);
}

} // namespace noveltea::runtime
