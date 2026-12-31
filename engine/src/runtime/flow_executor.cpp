#include "noveltea/core/flow_executor.hpp"
#include "noveltea/runtime/runtime_world.hpp"

#include <algorithm>
#include <limits>
#include <type_traits>
#include <unordered_set>
#include <utility>

namespace noveltea::core {
namespace {

Diagnostics execution_error(std::string code, std::string message)
{
    return Diagnostics{Diagnostic{.code = std::move(code), .message = std::move(message)}};
}

bool room_child_flow_allowed(const FlowFrame& frame, const FlowFramePosition& position) noexcept
{
    if (!std::holds_alternative<RoomTransitionFrame>(frame))
        return true;
    const auto* room = std::get_if<RoomTransitionPosition>(&position);
    return room != nullptr && (room->stage == RoomTransitionStage::AfterLeave ||
                               room->stage == RoomTransitionStage::AfterEnter ||
                               room->stage == RoomTransitionStage::RejectionProgram);
}

void remove_scene_presentation(SessionState& state, const FlowStack& stack) noexcept
{
    for (const auto& frame : stack)
        state.remove_scene_presentation(frame);
}

template<class Instruction> auto instruction_id(const Instruction& instruction)
{
    return instruction.id;
}

std::optional<SceneStepId> first_scene_step(const compiled::SceneDefinition& scene)
{
    if (scene.program.instructions.empty())
        return std::nullopt;
    return std::visit([](const auto& value) { return instruction_id(value); },
                      scene.program.instructions.front());
}

bool scene_input_matches(const compiled::SceneInputDefinition& input, const RuntimeValue& value)
{
    if (std::holds_alternative<std::monostate>(value))
        return input.nullable;
    switch (input.type) {
    case compiled::SceneInputType::Boolean:
        return std::holds_alternative<bool>(value);
    case compiled::SceneInputType::Integer:
        return std::holds_alternative<std::int64_t>(value);
    case compiled::SceneInputType::Number:
        return std::holds_alternative<std::int64_t>(value) || std::holds_alternative<double>(value);
    case compiled::SceneInputType::String:
        return std::holds_alternative<std::string>(value);
    }
    return false;
}

Result<std::vector<compiled::SceneInputBinding>, Diagnostics>
resolve_scene_inputs(const compiled::SceneDefinition& scene,
                     std::vector<compiled::SceneInputBinding> supplied)
{
    std::unordered_set<SceneInputId> seen;
    for (const auto& binding : supplied) {
        const auto declaration =
            std::ranges::find_if(scene.inputs, [&](const compiled::SceneInputDefinition& input) {
                return input.id == binding.input_id;
            });
        if (declaration == scene.inputs.end())
            return Result<std::vector<compiled::SceneInputBinding>, Diagnostics>::failure(
                execution_error("execution.unknown_scene_input",
                                "Scene invocation supplies an undeclared input"));
        if (!seen.insert(binding.input_id).second)
            return Result<std::vector<compiled::SceneInputBinding>, Diagnostics>::failure(
                execution_error("execution.duplicate_scene_input",
                                "Scene invocation supplies an input more than once"));
        if (!scene_input_matches(*declaration, binding.value))
            return Result<std::vector<compiled::SceneInputBinding>, Diagnostics>::failure(
                execution_error("execution.scene_input_type_mismatch",
                                "Scene invocation input does not match its declared type"));
    }
    for (const auto& input : scene.inputs) {
        if (seen.contains(input.id))
            continue;
        if (input.default_value) {
            supplied.push_back({input.id, *input.default_value});
            continue;
        }
        if (input.nullable) {
            supplied.push_back({input.id, RuntimeValue{std::monostate{}}});
            continue;
        }
        return Result<std::vector<compiled::SceneInputBinding>, Diagnostics>::failure(
            execution_error("execution.missing_scene_input",
                            "Scene invocation is missing a required input"));
    }
    return Result<std::vector<compiled::SceneInputBinding>, Diagnostics>::success(
        std::move(supplied));
}

std::optional<InteractionInstructionId>
first_interaction_instruction(const compiled::InteractionProgram& program)
{
    if (program.instructions.empty())
        return std::nullopt;
    return program.instructions.front().id;
}

std::vector<DialogueStageSlotRuntimeState>
initial_dialogue_stage_slots(const compiled::DialogueDefinition& dialogue)
{
    std::vector<DialogueStageSlotRuntimeState> result;
    result.reserve(dialogue.stage_slots.size());
    for (const auto& slot : dialogue.stage_slots)
        result.push_back({slot.id, slot.initial});
    return result;
}

std::vector<DialogueMediaSlotRuntimeState>
initial_dialogue_media_slots(const compiled::DialogueDefinition& dialogue)
{
    std::vector<DialogueMediaSlotRuntimeState> result;
    result.reserve(dialogue.media_slots.size());
    for (const auto& slot : dialogue.media_slots)
        result.push_back({slot.id, slot.initial, slot.visible});
    return result;
}

const compiled::InteractionProgram* find_interaction_program(const CompiledProject& project,
                                                             const InteractionProgramRef& reference)
{
    return std::visit(
        [&project](const auto& value) -> const compiled::InteractionProgram* {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, InteractionRuleProgramRef>) {
                const auto* interaction = project.find_interaction(value.interaction);
                if (interaction == nullptr)
                    return nullptr;
                const auto found =
                    std::find_if(interaction->rules.begin(), interaction->rules.end(),
                                 [&value](const compiled::InteractionRule& rule) {
                                     return rule.id == value.rule;
                                 });
                return found == interaction->rules.end() ? nullptr : &found->program;
            } else if constexpr (std::is_same_v<T, VerbDefaultProgramRef>) {
                const auto* verb = project.find_verb(value.verb);
                return verb == nullptr ? nullptr : &verb->default_program;
            } else {
                const auto& fallback = project.undefined_interaction_program();
                return fallback ? &*fallback : nullptr;
            }
        },
        reference);
}

bool has_scene_step(const compiled::SceneDefinition& scene, const SceneStepId& id)
{
    return std::any_of(scene.program.instructions.begin(), scene.program.instructions.end(),
                       [&id](const compiled::SceneInstruction& instruction) {
                           return std::visit([&id](const auto& value) { return value.id == id; },
                                             instruction);
                       });
}

const compiled::ChoiceSceneInstruction*
find_scene_choice_instruction(const compiled::SceneDefinition& scene, const SceneStepId& step)
{
    const auto found = std::find_if(
        scene.program.instructions.begin(), scene.program.instructions.end(),
        [&step](const compiled::SceneInstruction& instruction) {
            return std::visit([&step](const auto& value) { return value.id == step; }, instruction);
        });
    return found == scene.program.instructions.end()
               ? nullptr
               : std::get_if<compiled::ChoiceSceneInstruction>(&*found);
}

const compiled::DialogueBlock* find_dialogue_block(const compiled::DialogueDefinition& dialogue,
                                                   const DialogueBlockId& id)
{
    const auto found = std::find_if(
        dialogue.program.blocks.begin(), dialogue.program.blocks.end(),
        [&id](const compiled::DialogueBlock& block) {
            return std::visit([&id](const auto& value) { return value.id == id; }, block);
        });
    return found == dialogue.program.blocks.end() ? nullptr : &*found;
}

bool has_dialogue_block(const compiled::DialogueDefinition& dialogue, const DialogueBlockId& id)
{
    return std::any_of(dialogue.program.blocks.begin(), dialogue.program.blocks.end(),
                       [&id](const compiled::DialogueBlock& block) {
                           return std::visit([&id](const auto& value) { return value.id == id; },
                                             block);
                       });
}

const compiled::DialogueSegment* find_dialogue_segment(const compiled::DialogueBlock& block,
                                                       const DialogueSegmentId& id)
{
    const auto* sequence = std::get_if<compiled::DialogueSequenceBlock>(&block);
    if (sequence == nullptr)
        return nullptr;
    const auto found = std::find_if(
        sequence->segments.begin(), sequence->segments.end(),
        [&id](const compiled::DialogueSegment& segment) {
            return std::visit([&id](const auto& value) { return value.id == id; }, segment);
        });
    return found == sequence->segments.end() ? nullptr : &*found;
}

const compiled::DialogueEdge* find_dialogue_edge(const compiled::DialogueDefinition& dialogue,
                                                 const DialogueEdgeId& id)
{
    const auto found = std::find_if(
        dialogue.program.edges.begin(), dialogue.program.edges.end(),
        [&id](const compiled::DialogueEdge& edge) {
            return std::visit([&id](const auto& value) { return value.id == id; }, edge);
        });
    return found == dialogue.program.edges.end() ? nullptr : &*found;
}

bool dialogue_edge_starts_at(const compiled::DialogueEdge& edge, const DialogueBlockId& block)
{
    return std::visit([&block](const auto& value) { return value.from_block_id == block; }, edge);
}

bool has_interaction_instruction(const compiled::InteractionProgram& program,
                                 const InteractionInstructionId& id)
{
    const auto contains = [&id](const auto& self,
                                std::span<const GameplayCommand> commands) -> bool {
        for (const auto& command : commands) {
            if (command.id == id)
                return true;
            if (const auto* branch = std::get_if<IfGameplayCommand>(&command.value);
                branch && (self(self, branch->then_commands) || self(self, branch->else_commands)))
                return true;
        }
        return false;
    };
    return contains(contains, program.instructions);
}

bool valid_dialogue_effect_command(const std::vector<GameplayCommand>& effects,
                                   const DialogueFramePosition& position)
{
    if (!position.effect_command)
        return true;
    if (position.next_effect >= effects.size())
        return false;
    const auto* branch = std::get_if<IfGameplayCommand>(&effects[position.next_effect].value);
    if (!branch)
        return false;
    const auto contains = [&position](const auto& self,
                                      std::span<const GameplayCommand> commands) -> bool {
        for (const auto& command : commands) {
            if (command.id == *position.effect_command)
                return true;
            if (const auto* child = std::get_if<IfGameplayCommand>(&command.value);
                child && (self(self, child->then_commands) || self(self, child->else_commands)))
                return true;
        }
        return false;
    };
    return contains(contains, branch->then_commands) || contains(contains, branch->else_commands);
}

void assign_position(FlowFrame& frame, FlowFramePosition position)
{
    std::visit(
        [&position](auto& value) {
            using Frame = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<Frame, SceneFrame>)
                value.position = std::get<SceneFramePosition>(std::move(position));
            else if constexpr (std::is_same_v<Frame, DialogueFrame>)
                value.position = std::get<DialogueFramePosition>(std::move(position));
            else if constexpr (std::is_same_v<Frame, InteractionFrame>)
                value.position = std::get<InteractionFramePosition>(std::move(position));
            else
                value.position = std::get<RoomTransitionPosition>(std::move(position));
        },
        frame);
}

} // namespace

const compiled::RoomDefinition* FlowExecutor::room_definition(const RoomId& room) const noexcept
{
    return m_world->resolved_configuration(room);
}

const compiled::CharacterDefinition*
FlowExecutor::character_definition(const CharacterId& character) const noexcept
{
    return m_world->resolved_configuration(character);
}

const compiled::InteractableDefinition*
FlowExecutor::interactable_definition(const InteractableInstanceId& interactable) const noexcept
{
    return m_world->resolved_configuration(interactable);
}

const compiled::FeatureDefinition*
FlowExecutor::feature_definition(const FeatureRef& feature) const noexcept
{
    return std::visit(
        [this](const auto& reference) -> const compiled::FeatureDefinition* {
            const auto* owner = m_world->resolved_configuration([&]() {
                using T = std::decay_t<decltype(reference)>;
                if constexpr (std::is_same_v<T, RoomFeatureRef>)
                    return reference.room;
                else
                    return reference.interactable;
            }());
            if (owner == nullptr)
                return nullptr;
            const auto found = std::find_if(
                owner->features.begin(), owner->features.end(), [&](const auto& candidate) {
                    return candidate.identity.id == reference.feature_id;
                });
            return found == owner->features.end() ? nullptr : &*found;
        },
        feature);
}

Result<void, Diagnostics> FlowExecutor::fail(Diagnostics diagnostics)
{
    if (!m_state.m_execution_fault)
        m_state.m_execution_fault = diagnostics;
    if (!m_state.m_flow_stack.empty())
        set_execution_state(flow_frame_id(m_state.m_flow_stack.back()), ExecutionState::Failed);
    return Result<void, Diagnostics>::failure(std::move(diagnostics));
}

const ExecutionProvenance*
FlowExecutor::execution_provenance(const FlowFrameId& frame) const noexcept
{
    const auto found = std::ranges::find_if(
        m_state.m_execution_provenance,
        [&](const ExecutionProvenance& provenance) { return provenance.frame == frame; });
    return found == m_state.m_execution_provenance.end() ? nullptr : &*found;
}

void FlowExecutor::record_execution_provenance(const FlowFrameId& frame,
                                               ExecutionRelationship relationship,
                                               std::optional<FlowFrameId> source,
                                               std::optional<FlowFrameId> parent) noexcept
{
    if (execution_provenance(frame) != nullptr)
        return;
    if (!parent && relationship != ExecutionRelationship::Continue)
        parent = source;
    FlowFrameId root = frame;
    if (source) {
        if (const auto* provenance = execution_provenance(*source))
            root = provenance->root;
    } else if (parent) {
        if (const auto* provenance = execution_provenance(*parent))
            root = provenance->root;
    }
    m_state.m_execution_provenance.push_back(
        ExecutionProvenance{frame, parent, root, relationship, source, ExecutionState::Running});
}

void FlowExecutor::set_execution_state(const FlowFrameId& frame, ExecutionState state) noexcept
{
    const auto found = std::ranges::find_if(
        m_state.m_execution_provenance,
        [&](const ExecutionProvenance& provenance) { return provenance.frame == frame; });
    if (found != m_state.m_execution_provenance.end())
        found->state = state;
}

void FlowExecutor::set_stack_execution_state(const FlowStack& stack, ExecutionState state) noexcept
{
    for (const auto& frame : stack) {
        const auto id = flow_frame_id(frame);
        if (state == ExecutionState::Cancelled) {
            const auto found = std::ranges::find_if(
                m_state.m_execution_provenance,
                [id](const ExecutionProvenance& provenance) { return provenance.frame == id; });
            if (found != m_state.m_execution_provenance.end() &&
                found->state == ExecutionState::Failed)
                continue;
        }
        set_execution_state(id, state);
    }
}

Result<void, Diagnostics> FlowExecutor::ensure_flow_ready() const
{
    if (m_state.m_execution_fault)
        return Result<void, Diagnostics>::failure(
            execution_error("execution.fail_stopped",
                            "Flow execution is faulted and must be discarded or reloaded"));
    if (!std::holds_alternative<FlowMode>(m_state.m_mode) || m_state.m_flow_stack.empty())
        return Result<void, Diagnostics>::failure(
            execution_error("execution.invalid_mode", "Operation requires an active flow frame"));
    if (m_state.m_blocker)
        return Result<void, Diagnostics>::failure(
            execution_error("execution.blocked", "Active flow frame is blocked"));
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> FlowExecutor::validate_position(const FlowFrame& frame,
                                                          const FlowFramePosition& position) const
{
    const bool valid = std::visit(
        [this, &position](const auto& value) {
            using Frame = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<Frame, SceneFrame>) {
                const auto* candidate = std::get_if<SceneFramePosition>(&position);
                const auto* scene = m_project.find_scene(value.scene);
                if (candidate == nullptr || scene == nullptr ||
                    (candidate->next_step && !has_scene_step(*scene, *candidate->next_step)))
                    return false;
                if (std::holds_alternative<SceneStepReady>(candidate->substate))
                    return true;
                if (const auto* completion =
                        std::get_if<SceneInstructionCompletionPosition>(&candidate->substate))
                    return candidate->next_step && (!completion->next_step ||
                                                    has_scene_step(*scene, *completion->next_step));
                if (const auto* pending =
                        std::get_if<SceneAutosavePendingPosition>(&candidate->substate))
                    return candidate->next_step == pending->completed_step &&
                           (!pending->next_step || has_scene_step(*scene, *pending->next_step));
                if (!candidate->next_step)
                    return false;
                if (std::holds_alternative<SceneActivityPreEntryPosition>(candidate->substate))
                    return std::ranges::any_of(
                        scene->program.instructions, [&](const auto& instruction) {
                            const auto* activity =
                                std::get_if<compiled::RunStageActivityInstruction>(&instruction);
                            return activity && activity->id == *candidate->next_step;
                        });
                const auto* instruction =
                    find_scene_choice_instruction(*scene, *candidate->next_step);
                if (instruction == nullptr)
                    return false;
                if (std::holds_alternative<SceneChoiceSelectionPosition>(candidate->substate))
                    return true;
                const auto* choice = std::get_if<SceneChoiceEffectPosition>(&candidate->substate);
                if (choice == nullptr)
                    return false;
                const auto found =
                    std::find_if(instruction->options.begin(), instruction->options.end(),
                                 [&choice](const compiled::SceneChoiceOption& option) {
                                     return option.id == choice->option;
                                 });
                const auto* option = found == instruction->options.end() ? nullptr : &*found;
                return option != nullptr && choice->next_effect <= option->effects.size() &&
                       (!choice->awaiting_completion ||
                        choice->next_effect < option->effects.size());
            } else if constexpr (std::is_same_v<Frame, DialogueFrame>) {
                const auto* candidate = std::get_if<DialogueFramePosition>(&position);
                const auto* dialogue = m_project.find_dialogue(value.dialogue);
                const auto* block = candidate == nullptr || dialogue == nullptr
                                        ? nullptr
                                        : find_dialogue_block(*dialogue, candidate->block);
                if (candidate == nullptr || dialogue == nullptr || block == nullptr ||
                    candidate->stage > DialogueFramePosition::Stage::ApplyInterruptEffects)
                    return false;
                const auto* segment = candidate->segment
                                          ? find_dialogue_segment(*block, *candidate->segment)
                                          : nullptr;
                const auto* edge =
                    candidate->edge ? find_dialogue_edge(*dialogue, *candidate->edge) : nullptr;
                if ((candidate->segment && segment == nullptr) ||
                    (candidate->edge &&
                     (edge == nullptr || !dialogue_edge_starts_at(*edge, candidate->block))))
                    return false;
                switch (candidate->stage) {
                case DialogueFramePosition::Stage::EnterBlock:
                case DialogueFramePosition::Stage::Complete:
                    return !candidate->segment && !candidate->edge && candidate->next_effect == 0 &&
                           !candidate->awaiting_completion && !candidate->effect_command;
                case DialogueFramePosition::Stage::PresentSegment:
                    return segment != nullptr && !candidate->edge && candidate->next_effect == 0 &&
                           (!candidate->awaiting_completion ||
                            std::holds_alternative<compiled::DialogueRunLuaSegment>(*segment)) &&
                           !candidate->effect_command;
                case DialogueFramePosition::Stage::ApplySegmentEffects: {
                    const auto* line = segment == nullptr
                                           ? nullptr
                                           : std::get_if<compiled::DialogueLineSegment>(segment);
                    return line != nullptr && !candidate->edge &&
                           candidate->next_effect <= line->effects.size() &&
                           (!candidate->awaiting_completion ||
                            candidate->next_effect < line->effects.size()) &&
                           valid_dialogue_effect_command(line->effects, *candidate);
                }
                case DialogueFramePosition::Stage::ApplyInterruptEffects: {
                    const auto* route =
                        value.active_interrupt && candidate->segment && !candidate->edge
                            ? compiled::find_interrupt_route(*dialogue, candidate->block,
                                                             *candidate->segment,
                                                             *value.active_interrupt)
                            : nullptr;
                    return route != nullptr && candidate->next_effect <= route->effects.size() &&
                           (!candidate->awaiting_completion ||
                            candidate->next_effect < route->effects.size()) &&
                           valid_dialogue_effect_command(route->effects, *candidate);
                }
                case DialogueFramePosition::Stage::PresentChoices:
                    return std::holds_alternative<compiled::DialogueChoiceBlock>(*block) &&
                           !candidate->segment && !candidate->edge && candidate->next_effect == 0 &&
                           !candidate->effect_command;
                case DialogueFramePosition::Stage::ApplyChoiceEffects: {
                    const auto* choice =
                        edge == nullptr ? nullptr : std::get_if<compiled::DialogueChoiceEdge>(edge);
                    return choice != nullptr && !candidate->segment &&
                           candidate->next_effect <= choice->effects.size() &&
                           (!candidate->awaiting_completion ||
                            candidate->next_effect < choice->effects.size()) &&
                           valid_dialogue_effect_command(choice->effects, *candidate);
                }
                case DialogueFramePosition::Stage::FollowEdge:
                    return edge != nullptr && !candidate->segment && candidate->next_effect == 0 &&
                           !candidate->awaiting_completion && !candidate->effect_command;
                }
                return false;
            } else if constexpr (std::is_same_v<Frame, InteractionFrame>) {
                const auto* candidate = std::get_if<InteractionFramePosition>(&position);
                const auto* program = find_interaction_program(m_project, value.program);
                return candidate != nullptr && program != nullptr &&
                       (!candidate->next_instruction ||
                        has_interaction_instruction(*program, *candidate->next_instruction)) &&
                       candidate->fallback_stage <= InteractionFallbackStage::Complete &&
                       candidate->outcome <= InteractionExecutionOutcome::Failed &&
                       (!candidate->awaiting_completion || candidate->next_instruction.has_value());
            } else {
                const auto* candidate = std::get_if<RoomTransitionPosition>(&position);
                if (candidate == nullptr || candidate->stage > RoomTransitionStage::Complete)
                    return false;
                const bool program_stage =
                    candidate->stage == RoomTransitionStage::BeforeLeave ||
                    candidate->stage == RoomTransitionStage::BeforeEnter ||
                    candidate->stage == RoomTransitionStage::AfterLeave ||
                    candidate->stage == RoomTransitionStage::AfterEnter ||
                    candidate->stage == RoomTransitionStage::RejectionProgram;
                if (!program_stage && candidate->next_effect != 0)
                    return false;
                return !candidate->awaiting_completion ||
                       candidate->stage == RoomTransitionStage::CommitRoomSwitch ||
                       candidate->stage == RoomTransitionStage::AfterLeave ||
                       candidate->stage == RoomTransitionStage::AfterEnter ||
                       candidate->stage == RoomTransitionStage::RejectionProgram;
            }
        },
        frame);
    return valid ? Result<void, Diagnostics>::success()
                 : Result<void, Diagnostics>::failure(
                       execution_error("execution.invalid_frame_position",
                                       "Frame position is invalid for its owner"));
}

Result<void, Diagnostics> FlowExecutor::start_transient(const SceneId& scene)
{
    if (m_state.m_execution_fault)
        return Result<void, Diagnostics>::failure(*m_state.m_execution_fault);
    const auto* definition = m_project.find_scene(scene);
    const auto* room = std::get_if<RoomMode>(&m_state.m_mode);
    if (definition == nullptr || room == nullptr || !m_state.m_flow_stack.empty())
        return Result<void, Diagnostics>::failure(
            execution_error("execution.invalid_transient_start",
                            "Scene transient start requires Room mode and a valid Scene"));
    auto inputs = resolve_scene_inputs(*definition, {});
    if (!inputs)
        return fail(std::move(inputs).error());
    if (m_state.m_next_frame_id == std::numeric_limits<std::uint64_t>::max())
        return fail(
            execution_error("execution.frame_id_exhausted", "Flow frame IDs are exhausted"));
    const FlowFrameId id{m_state.m_next_frame_id++};
    m_state.m_flow_stack.emplace_back(SceneFrame{id,
                                                 scene,
                                                 {first_scene_step(*definition), {}},
                                                 ResumeRoomDestination{room->room},
                                                 std::move(*inputs.value_if()),
                                                 std::nullopt,
                                                 std::nullopt,
                                                 std::nullopt});
    record_execution_provenance(id, ExecutionRelationship::Root);
    m_state.m_mode = FlowMode{};
    return Result<void, Diagnostics>::success();
}

class FlowExecutor::ScopedExecutionContext {
public:
    ScopedExecutionContext(FlowExecutor& executor, ExecutionContext next) noexcept
        : m_executor(executor), m_previous(executor.take_execution_context())
    {
        if (!m_previous.detached && next.detached) {
            auto& owners = m_executor.m_state.m_audio_filter_foreground_owners;
            owners.clear();
            for (const auto& frame : m_previous.flow_stack) {
                if (const auto* scene = std::get_if<SceneFrame>(&frame))
                    owners.emplace_back(ScenePresentationOwner{scene->frame_id, scene->scene});
                else if (const auto* dialogue = std::get_if<DialogueFrame>(&frame))
                    owners.emplace_back(
                        DialoguePresentationOwner{dialogue->frame_id, dialogue->dialogue});
            }
        }
        m_executor.install_execution_context(std::move(next));
    }
    ScopedExecutionContext(const ScopedExecutionContext&) = delete;
    ScopedExecutionContext& operator=(const ScopedExecutionContext&) = delete;
    ScopedExecutionContext(ScopedExecutionContext&&) = delete;
    ScopedExecutionContext& operator=(ScopedExecutionContext&&) = delete;
    ~ScopedExecutionContext() noexcept { restore(); }

    [[nodiscard]] ExecutionContext take_and_restore() noexcept
    {
        ExecutionContext current = m_executor.take_execution_context();
        restore();
        return current;
    }

private:
    void restore() noexcept
    {
        if (m_restored)
            return;
        if (!m_previous.detached)
            m_executor.m_state.m_audio_filter_foreground_owners.clear();
        m_executor.install_execution_context(std::move(m_previous));
        m_restored = true;
    }

    FlowExecutor& m_executor;
    ExecutionContext m_previous;
    bool m_restored = false;
};

Result<void, Diagnostics>
FlowExecutor::start_detached(const SceneId& scene, compiled::DetachedSceneOwner owner,
                             std::vector<compiled::SceneInputBinding> inputs,
                             std::optional<FlowFrameId> source)
{
    if (owner == compiled::DetachedSceneOwner::Flow && !source)
        return Result<void, Diagnostics>::failure(
            execution_error("runtime.detached_owner_unavailable",
                            "Flow-owned detached Scene requires an initiating Flow frame"));
    if (owner == compiled::DetachedSceneOwner::ActiveRoom && !m_state.m_room_visit)
        return Result<void, Diagnostics>::failure(
            execution_error("runtime.detached_owner_unavailable",
                            "Active Room detached ownership requires a Current Room"));

    ScopedExecutionContext scope(
        *this, ExecutionContext{FlowMode{}, {}, std::nullopt, std::nullopt, false, true});
    const auto* definition = m_project.find_scene(scene);
    if (definition == nullptr)
        return Result<void, Diagnostics>::failure(execution_error(
            "execution.invalid_detached_start", "Detached Scene requires a valid Scene"));
    auto resolved_inputs = resolve_scene_inputs(*definition, std::move(inputs));
    if (!resolved_inputs)
        return Result<void, Diagnostics>::failure(std::move(resolved_inputs).error());
    if (m_state.m_next_frame_id == std::numeric_limits<std::uint64_t>::max())
        return Result<void, Diagnostics>::failure(
            execution_error("execution.frame_id_exhausted", "Flow frame IDs are exhausted"));
    const FlowFrameId id{m_state.m_next_frame_id++};
    m_state.m_flow_stack.emplace_back(SceneFrame{id,
                                                 scene,
                                                 {first_scene_step(*definition), {}},
                                                 NoReturnDestination{},
                                                 std::move(*resolved_inputs.value_if()),
                                                 std::nullopt,
                                                 std::nullopt,
                                                 std::nullopt});
    record_execution_provenance(id, ExecutionRelationship::Detached, source);
    auto detached = scope.take_and_restore();
    m_state.m_detached_flow_executions.push_back(DetachedFlowExecution{
        owner, owner == compiled::DetachedSceneOwner::Flow ? source : std::nullopt,
        m_state.m_room_entry_sequence, std::move(detached)});
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> FlowExecutor::start_transient(const DialogueId& dialogue)
{
    if (m_state.m_execution_fault)
        return Result<void, Diagnostics>::failure(*m_state.m_execution_fault);
    const auto* definition = m_project.find_dialogue(dialogue);
    const auto* room = std::get_if<RoomMode>(&m_state.m_mode);
    if (definition == nullptr || room == nullptr || !m_state.m_flow_stack.empty())
        return Result<void, Diagnostics>::failure(
            execution_error("execution.invalid_transient_start",
                            "Dialogue transient start requires Room mode and a valid Dialogue"));
    if (m_state.m_next_frame_id == std::numeric_limits<std::uint64_t>::max())
        return fail(
            execution_error("execution.frame_id_exhausted", "Flow frame IDs are exhausted"));
    const FlowFrameId id{m_state.m_next_frame_id++};
    m_state.m_flow_stack.emplace_back(
        DialogueFrame{id,
                      dialogue,
                      {definition->program.entry_block_id, std::nullopt, std::nullopt,
                       DialogueFramePosition::Stage::EnterBlock, 0},
                      initial_dialogue_stage_slots(*definition),
                      initial_dialogue_media_slots(*definition),
                      ResumeRoomDestination{room->room},
                      {}});
    record_execution_provenance(id, ExecutionRelationship::Root);
    m_state.m_mode = FlowMode{};
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> FlowExecutor::start_interaction(InteractionInvocationContext invocation,
                                                          InteractionProgramRef program_reference)
{
    if (m_state.m_execution_fault)
        return Result<void, Diagnostics>::failure(*m_state.m_execution_fault);
    const auto* program = find_interaction_program(m_project, program_reference);
    const auto* verb = m_project.find_verb(invocation.verb);
    const auto* room = std::get_if<RoomMode>(&m_state.m_mode);
    const bool program_matches_verb = std::visit(
        [this, &invocation](const auto& reference) {
            using T = std::decay_t<decltype(reference)>;
            if constexpr (std::is_same_v<T, VerbDefaultProgramRef>)
                return reference.verb == invocation.verb;
            else if constexpr (std::is_same_v<T, ProjectUndefinedProgramRef>)
                return true;
            else {
                const auto* interaction = m_project.find_interaction(reference.interaction);
                if (interaction == nullptr)
                    return false;
                const auto found =
                    std::find_if(interaction->rules.begin(), interaction->rules.end(),
                                 [&reference](const compiled::InteractionRule& rule) {
                                     return rule.id == reference.rule;
                                 });
                return found != interaction->rules.end() && found->verb == invocation.verb;
            }
        },
        program_reference);
    std::unordered_set<VerbSlotId> bound_slots;
    const bool bindings_valid =
        verb != nullptr && invocation.bindings.size() == verb->slots.size() &&
        std::all_of(
            invocation.bindings.begin(), invocation.bindings.end(),
            [this, verb, &bound_slots](const InteractionSubjectBinding& binding) {
                const bool known_slot =
                    std::any_of(verb->slots.begin(), verb->slots.end(),
                                [&](const auto& slot) { return slot.id == binding.slot_id; });
                if (!known_slot || !bound_slots.insert(binding.slot_id).second)
                    return false;
                return std::visit(
                    [this](const auto& value) {
                        using T = std::decay_t<decltype(value)>;
                        if constexpr (std::is_same_v<T, compiled::CharacterInteractionSubject>)
                            return character_definition(value.character) != nullptr;
                        else if constexpr (std::is_same_v<T,
                                                          compiled::InteractableInteractionSubject>)
                            return interactable_definition(value.interactable) != nullptr;
                        else {
                            static_assert(std::is_same_v<T, compiled::FeatureInteractionSubject>);
                            return feature_definition(value.feature) != nullptr;
                        }
                    },
                    binding.subject);
            });
    if (program == nullptr || verb == nullptr || room == nullptr || !m_state.m_flow_stack.empty() ||
        !program_matches_verb || !bindings_valid)
        return Result<void, Diagnostics>::failure(
            execution_error("execution.invalid_interaction_start",
                            "Interaction start requires Room mode and a matching typed program"));
    if (invocation.room && *invocation.room != room->room)
        return Result<void, Diagnostics>::failure(
            execution_error("execution.invalid_interaction_context",
                            "Interaction context does not match the active Room"));
    if (m_state.m_next_frame_id == std::numeric_limits<std::uint64_t>::max())
        return fail(
            execution_error("execution.frame_id_exhausted", "Flow frame IDs are exhausted"));
    const FlowFrameId id{m_state.m_next_frame_id++};
    m_state.m_flow_stack.emplace_back(InteractionFrame{
        id,
        std::move(invocation),
        std::move(program_reference),
        {first_interaction_instruction(*program), InteractionFallbackStage::SelectedProgram,
         InteractionExecutionOutcome::Pending, false},
        ResumeRoomDestination{room->room},
        {}});
    record_execution_provenance(id, ExecutionRelationship::Interaction);
    m_state.m_mode = FlowMode{};
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> FlowExecutor::call_interaction(InteractionInvocationContext invocation,
                                                         InteractionProgramRef program_reference,
                                                         FlowFramePosition caller_next_position)
{
    auto ready = ensure_flow_ready();
    if (!ready)
        return fail(ready.error());
    const auto* program = find_interaction_program(m_project, program_reference);
    const auto* verb = m_project.find_verb(invocation.verb);
    const auto* room = m_state.m_room_visit ? &m_state.m_room_visit->room : nullptr;
    const bool program_matches_verb = std::visit(
        [this, &invocation](const auto& reference) {
            using T = std::decay_t<decltype(reference)>;
            if constexpr (std::is_same_v<T, VerbDefaultProgramRef>)
                return reference.verb == invocation.verb;
            else if constexpr (std::is_same_v<T, ProjectUndefinedProgramRef>)
                return true;
            else {
                const auto* interaction = m_project.find_interaction(reference.interaction);
                if (interaction == nullptr)
                    return false;
                const auto found =
                    std::find_if(interaction->rules.begin(), interaction->rules.end(),
                                 [&reference](const compiled::InteractionRule& rule) {
                                     return rule.id == reference.rule;
                                 });
                return found != interaction->rules.end() && found->verb == invocation.verb;
            }
        },
        program_reference);
    std::unordered_set<VerbSlotId> bound_slots;
    const bool bindings_valid =
        verb != nullptr && invocation.bindings.size() == verb->slots.size() &&
        std::all_of(
            invocation.bindings.begin(), invocation.bindings.end(),
            [this, verb, &bound_slots](const InteractionSubjectBinding& binding) {
                const bool known_slot =
                    std::any_of(verb->slots.begin(), verb->slots.end(),
                                [&](const auto& slot) { return slot.id == binding.slot_id; });
                if (!known_slot || !bound_slots.insert(binding.slot_id).second)
                    return false;
                return std::visit(
                    [this](const auto& value) {
                        using T = std::decay_t<decltype(value)>;
                        if constexpr (std::is_same_v<T, compiled::CharacterInteractionSubject>)
                            return character_definition(value.character) != nullptr;
                        else if constexpr (std::is_same_v<T,
                                                          compiled::InteractableInteractionSubject>)
                            return interactable_definition(value.interactable) != nullptr;
                        else {
                            static_assert(std::is_same_v<T, compiled::FeatureInteractionSubject>);
                            return feature_definition(value.feature) != nullptr;
                        }
                    },
                    binding.subject);
            });
    auto position = validate_position(m_state.m_flow_stack.back(), caller_next_position);
    if (program == nullptr || verb == nullptr || room == nullptr || !program_matches_verb ||
        !bindings_valid || !position)
        return fail(!position ? position.error()
                              : execution_error("execution.invalid_interaction_call",
                                                "Interaction call requires a Current Room and a "
                                                "matching typed program"));
    if (invocation.room && *invocation.room != *room)
        return fail(execution_error("execution.invalid_interaction_context",
                                    "Interaction context does not match the Current Room"));
    if (m_state.m_next_frame_id == std::numeric_limits<std::uint64_t>::max())
        return fail(
            execution_error("execution.frame_id_exhausted", "Flow frame IDs are exhausted"));

    const auto caller = flow_frame_id(m_state.m_flow_stack.back());
    const FlowFrameId id{m_state.m_next_frame_id};
    FlowFrame child = InteractionFrame{id,
                                       std::move(invocation),
                                       std::move(program_reference),
                                       {first_interaction_instruction(*program),
                                        InteractionFallbackStage::SelectedProgram,
                                        InteractionExecutionOutcome::Pending, false},
                                       CallerDestination{},
                                       {}};
    assign_position(m_state.m_flow_stack.back(), std::move(caller_next_position));
    set_execution_state(caller, ExecutionState::Suspended);
    ++m_state.m_next_frame_id;
    m_state.m_flow_stack.push_back(std::move(child));
    record_execution_provenance(id, ExecutionRelationship::Interaction, caller);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> FlowExecutor::call_child(const SceneId& scene,
                                                   FlowFramePosition caller_next_position)
{
    return call_child(scene, {}, std::move(caller_next_position));
}

Result<void, Diagnostics> FlowExecutor::call_child(const SceneId& scene,
                                                   std::vector<compiled::SceneInputBinding> inputs,
                                                   FlowFramePosition caller_next_position,
                                                   bool preserve_dialogue_caller_ui)
{
    auto ready = ensure_flow_ready();
    if (!ready)
        return fail(ready.error());
    if (const auto* caller = std::get_if<SceneFrame>(&m_state.m_flow_stack.back()))
        if (auto* next = std::get_if<SceneFramePosition>(&caller_next_position))
            next->stage_initialized = caller->position.stage_initialized;
    const auto* definition = m_project.find_scene(scene);
    auto position = validate_position(m_state.m_flow_stack.back(), caller_next_position);
    if (definition == nullptr || !position ||
        !room_child_flow_allowed(m_state.m_flow_stack.back(), caller_next_position))
        return fail(definition == nullptr ? execution_error("execution.invalid_target",
                                                            "Child Scene target is missing")
                    : !position           ? position.error()
                                          : execution_error("execution.invalid_room_child_flow",
                                                            "Room child Flow is allowed only after commit "
                                                                      "or after rejection finalization"));
    auto resolved_inputs = resolve_scene_inputs(*definition, std::move(inputs));
    if (!resolved_inputs)
        return fail(std::move(resolved_inputs).error());
    constexpr std::size_t k_max_scene_call_depth = 64;
    const auto scene_depth = static_cast<std::size_t>(
        std::ranges::count_if(m_state.m_flow_stack, [](const FlowFrame& frame) {
            return std::holds_alternative<SceneFrame>(frame);
        }));
    if (scene_depth >= k_max_scene_call_depth)
        return fail(execution_error("execution.scene_recursion_budget_exhausted",
                                    "Scene call recursion budget is exhausted"));
    if (m_state.m_next_frame_id == std::numeric_limits<std::uint64_t>::max())
        return fail(
            execution_error("execution.frame_id_exhausted", "Flow frame IDs are exhausted"));

    const std::optional<FlowFrameId> preserved_dialogue_caller =
        preserve_dialogue_caller_ui &&
                std::holds_alternative<DialogueFrame>(m_state.m_flow_stack.back())
            ? std::optional<FlowFrameId>{flow_frame_id(m_state.m_flow_stack.back())}
            : std::nullopt;
    const auto caller = flow_frame_id(m_state.m_flow_stack.back());
    const FlowFrameId id{m_state.m_next_frame_id};
    FlowFrame child = SceneFrame{id,
                                 scene,
                                 {first_scene_step(*definition), {}},
                                 CallerDestination{},
                                 std::move(*resolved_inputs.value_if()),
                                 std::nullopt,
                                 std::nullopt,
                                 preserved_dialogue_caller};
    assign_position(m_state.m_flow_stack.back(), std::move(caller_next_position));
    set_execution_state(caller, ExecutionState::Suspended);
    ++m_state.m_next_frame_id;
    m_state.m_flow_stack.push_back(std::move(child));
    record_execution_provenance(id, ExecutionRelationship::Call, caller);
    return Result<void, Diagnostics>::success();
}

Result<bool, Diagnostics> FlowExecutor::handoff_dialogue(DialogueFramePosition next_position,
                                                         std::optional<RuntimeValue> payload)
{
    auto ready = ensure_flow_ready();
    if (!ready)
        return Result<bool, Diagnostics>::failure(ready.error());
    if (m_state.m_flow_stack.empty() ||
        !std::holds_alternative<DialogueFrame>(m_state.m_flow_stack.back()))
        return Result<bool, Diagnostics>::failure(
            execution_error("execution.invalid_dialogue_handoff",
                            "Dialogue Handoff requires an active Dialogue frame"));
    auto valid = validate_position(m_state.m_flow_stack.back(), next_position);
    if (!valid)
        return Result<bool, Diagnostics>::failure(valid.error());

    auto& dialogue_frame = std::get<DialogueFrame>(m_state.m_flow_stack.back());
    const auto dialogue_id = dialogue_frame.frame_id;
    const bool has_direct_scene =
        std::holds_alternative<CallerDestination>(dialogue_frame.destination) &&
        m_state.m_flow_stack.size() >= 2 &&
        std::holds_alternative<SceneFrame>(m_state.m_flow_stack[m_state.m_flow_stack.size() - 2]);
    assign_position(m_state.m_flow_stack.back(), std::move(next_position));
    if (!has_direct_scene)
        return Result<bool, Diagnostics>::success(false);

    auto& scene_frame = std::get<SceneFrame>(m_state.m_flow_stack[m_state.m_flow_stack.size() - 2]);
    if (scene_frame.dialogue_handoff)
        return Result<bool, Diagnostics>::failure(
            execution_error("execution.dialogue_handoff_already_active",
                            "Direct awaiting Scene already owns a suspended Dialogue Handoff"));
    scene_frame.dialogue_handoff = DialogueHandoffState{dialogue_id, std::move(payload)};
    set_execution_state(dialogue_id, ExecutionState::Suspended);
    set_execution_state(scene_frame.frame_id, ExecutionState::Running);
    std::swap(m_state.m_flow_stack[m_state.m_flow_stack.size() - 1],
              m_state.m_flow_stack[m_state.m_flow_stack.size() - 2]);
    return Result<bool, Diagnostics>::success(true);
}

Result<void, Diagnostics>
FlowExecutor::resume_handed_off_dialogue(SceneFramePosition scene_next_position)
{
    auto ready = ensure_flow_ready();
    if (!ready)
        return fail(ready.error());
    if (m_state.m_flow_stack.size() < 2 ||
        !std::holds_alternative<SceneFrame>(m_state.m_flow_stack.back()))
        return fail(execution_error("execution.dialogue_resume_unavailable",
                                    "Resume Dialogue requires an active Scene Handoff"));
    auto& scene = std::get<SceneFrame>(m_state.m_flow_stack.back());
    auto valid = validate_position(m_state.m_flow_stack.back(), scene_next_position);
    if (!valid)
        return fail(valid.error());
    const auto handoff = scene.dialogue_handoff;
    auto* dialogue =
        std::get_if<DialogueFrame>(&m_state.m_flow_stack[m_state.m_flow_stack.size() - 2]);
    if (!handoff || dialogue == nullptr || dialogue->frame_id != handoff->dialogue_frame)
        return fail(execution_error("execution.dialogue_resume_unavailable",
                                    "Scene has no exact suspended Dialogue to resume"));

    assign_position(m_state.m_flow_stack.back(), std::move(scene_next_position));
    const auto scene_id = scene.frame_id;
    const auto dialogue_id = dialogue->frame_id;
    scene.dialogue_handoff.reset();
    std::swap(m_state.m_flow_stack[m_state.m_flow_stack.size() - 1],
              m_state.m_flow_stack[m_state.m_flow_stack.size() - 2]);
    set_execution_state(scene_id, ExecutionState::Suspended);
    set_execution_state(dialogue_id, ExecutionState::Running);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> FlowExecutor::call_child(const DialogueId& dialogue,
                                                   std::optional<DialogueBlockId> start_block,
                                                   FlowFramePosition caller_next_position)
{
    auto ready = ensure_flow_ready();
    if (!ready)
        return fail(ready.error());
    if (const auto* caller = std::get_if<SceneFrame>(&m_state.m_flow_stack.back()))
        if (auto* next = std::get_if<SceneFramePosition>(&caller_next_position))
            next->stage_initialized = caller->position.stage_initialized;
    const auto* definition = m_project.find_dialogue(dialogue);
    auto position = validate_position(m_state.m_flow_stack.back(), caller_next_position);
    if (definition == nullptr || !position ||
        !room_child_flow_allowed(m_state.m_flow_stack.back(), caller_next_position))
        return fail(definition == nullptr ? execution_error("execution.invalid_target",
                                                            "Child Dialogue target is missing")
                    : !position           ? position.error()
                                          : execution_error("execution.invalid_room_child_flow",
                                                            "Room child Flow is allowed only after commit "
                                                                      "or after rejection finalization"));
    const DialogueBlockId block = start_block ? *start_block : definition->program.entry_block_id;
    if (!has_dialogue_block(*definition, block))
        return fail(execution_error("execution.invalid_dialogue_position",
                                    "Child Dialogue start block is missing"));
    if (m_state.m_next_frame_id == std::numeric_limits<std::uint64_t>::max())
        return fail(
            execution_error("execution.frame_id_exhausted", "Flow frame IDs are exhausted"));

    const auto caller = flow_frame_id(m_state.m_flow_stack.back());
    const FlowFrameId id{m_state.m_next_frame_id};
    FlowFrame child = DialogueFrame{
        id,
        dialogue,
        {block, std::nullopt, std::nullopt, DialogueFramePosition::Stage::EnterBlock, 0},
        initial_dialogue_stage_slots(*definition),
        initial_dialogue_media_slots(*definition),
        CallerDestination{},
        {}};
    assign_position(m_state.m_flow_stack.back(), std::move(caller_next_position));
    set_execution_state(caller, ExecutionState::Suspended);
    ++m_state.m_next_frame_id;
    m_state.m_flow_stack.push_back(std::move(child));
    record_execution_provenance(id, ExecutionRelationship::Call, caller);
    return Result<void, Diagnostics>::success();
}

void FlowExecutor::clear_blocker_for(const FlowFrameId& owner) noexcept
{
    if (m_state.m_blocker && flow_blocker_owner(*m_state.m_blocker) == owner)
        m_state.m_blocker.reset();
}

void FlowExecutor::discard_handed_off_dialogue_for_active_scene() noexcept
{
    if (m_state.m_flow_stack.size() < 2)
        return;
    auto* scene = std::get_if<SceneFrame>(&m_state.m_flow_stack.back());
    if (scene == nullptr || !scene->dialogue_handoff)
        return;
    const auto suspended_index = m_state.m_flow_stack.size() - 2;
    const auto* dialogue = std::get_if<DialogueFrame>(&m_state.m_flow_stack[suspended_index]);
    if (dialogue == nullptr || dialogue->frame_id != scene->dialogue_handoff->dialogue_frame)
        return;
    clear_blocker_for(dialogue->frame_id);
    set_execution_state(dialogue->frame_id, ExecutionState::Cancelled);
    m_state.remove_scene_presentation(m_state.m_flow_stack[suspended_index]);
    m_state.m_flow_stack.erase(m_state.m_flow_stack.begin() +
                               static_cast<std::ptrdiff_t>(suspended_index));
}

bool& FlowExecutor::running_flag() noexcept { return m_state.m_flow_running; }

Result<void, Diagnostics> FlowExecutor::return_from_flow()
{
    if (m_state.m_execution_fault)
        return Result<void, Diagnostics>::failure(*m_state.m_execution_fault);
    if (!std::holds_alternative<FlowMode>(m_state.m_mode) || m_state.m_flow_stack.empty())
        return fail(
            execution_error("execution.invalid_mode", "Return requires an active flow frame"));
    const auto destination = flow_return_destination(m_state.m_flow_stack.back());
    if (std::holds_alternative<CallerDestination>(destination)) {
        if (m_state.m_flow_stack.size() < 2)
            return fail(execution_error("execution.invalid_return",
                                        "Caller destination requires a caller frame"));
        clear_blocker_for(flow_frame_id(m_state.m_flow_stack.back()));
        set_execution_state(flow_frame_id(m_state.m_flow_stack.back()), ExecutionState::Completed);
        m_state.remove_scene_presentation(m_state.m_flow_stack.back());
        m_state.m_flow_stack.pop_back();
        set_execution_state(flow_frame_id(m_state.m_flow_stack.back()), ExecutionState::Running);
        return Result<void, Diagnostics>::success();
    }
    if (const auto* room = std::get_if<ResumeRoomDestination>(&destination)) {
        clear_blocker_for(flow_frame_id(m_state.m_flow_stack.back()));
        set_stack_execution_state(m_state.m_flow_stack, ExecutionState::Completed);
        remove_scene_presentation(m_state, m_state.m_flow_stack);
        m_state.m_flow_stack.clear();
        m_state.m_mode = RoomMode{m_state.m_room_visit ? m_state.m_room_visit->room : room->room};
        return Result<void, Diagnostics>::success();
    }
    return fail(execution_error("execution.invalid_root_return",
                                "Return is invalid for a NoReturn root frame"));
}

Result<void, Diagnostics> FlowExecutor::return_from_scene(std::optional<SceneOutcomeId> outcome)
{
    if (m_state.m_flow_stack.empty() ||
        !std::holds_alternative<SceneFrame>(m_state.m_flow_stack.back()))
        return fail(execution_error("execution.invalid_scene_return",
                                    "Scene Return requires an active Scene frame"));
    const auto destination = flow_return_destination(m_state.m_flow_stack.back());
    discard_handed_off_dialogue_for_active_scene();
    if (std::holds_alternative<CallerDestination>(destination)) {
        if (m_state.m_flow_stack.size() < 2)
            return fail(execution_error("execution.invalid_return",
                                        "Scene Return requires a caller frame"));
        clear_blocker_for(flow_frame_id(m_state.m_flow_stack.back()));
        set_execution_state(flow_frame_id(m_state.m_flow_stack.back()), ExecutionState::Completed);
        m_state.remove_scene_presentation(m_state.m_flow_stack.back());
        m_state.m_flow_stack.pop_back();
        set_execution_state(flow_frame_id(m_state.m_flow_stack.back()), ExecutionState::Running);
        if (auto* caller = std::get_if<SceneFrame>(&m_state.m_flow_stack.back()))
            caller->last_child_outcome = std::move(outcome);
        return Result<void, Diagnostics>::success();
    }
    if (const auto* room = std::get_if<ResumeRoomDestination>(&destination)) {
        if (outcome)
            return fail(execution_error("execution.invalid_scene_return_outcome",
                                        "A root transient Scene cannot return an Outcome"));
        clear_blocker_for(flow_frame_id(m_state.m_flow_stack.back()));
        set_stack_execution_state(m_state.m_flow_stack, ExecutionState::Completed);
        remove_scene_presentation(m_state, m_state.m_flow_stack);
        m_state.m_flow_stack.clear();
        m_state.m_mode = RoomMode{m_state.m_room_visit ? m_state.m_room_visit->room : room->room};
        return Result<void, Diagnostics>::success();
    }
    if (m_state.m_detached_flow_active) {
        if (outcome)
            return fail(execution_error("execution.invalid_scene_return_outcome",
                                        "A detached root Scene cannot return an Outcome"));
        clear_blocker_for(flow_frame_id(m_state.m_flow_stack.back()));
        set_stack_execution_state(m_state.m_flow_stack, ExecutionState::Completed);
        remove_scene_presentation(m_state, m_state.m_flow_stack);
        m_state.m_flow_stack.clear();
        m_state.m_mode = EndedMode{};
        return Result<void, Diagnostics>::success();
    }
    return fail(execution_error("execution.invalid_root_return",
                                "Scene Return is invalid for a NoReturn root frame"));
}

Result<void, Diagnostics>
FlowExecutor::replace_with_scene(const SceneId& scene,
                                 std::vector<compiled::SceneInputBinding> inputs)
{
    const auto* definition = m_project.find_scene(scene);
    if (definition == nullptr)
        return fail(execution_error("execution.invalid_target", "Scene target is missing"));
    auto resolved_inputs = resolve_scene_inputs(*definition, std::move(inputs));
    if (!resolved_inputs)
        return fail(std::move(resolved_inputs).error());
    if (m_state.m_next_frame_id == std::numeric_limits<std::uint64_t>::max())
        return fail(
            execution_error("execution.frame_id_exhausted", "Flow frame IDs are exhausted"));
    const auto destination = flow_return_destination(m_state.m_flow_stack.back());
    discard_handed_off_dialogue_for_active_scene();
    const auto old_id = flow_frame_id(m_state.m_flow_stack.back());
    const auto old_parent = execution_provenance(old_id) ? execution_provenance(old_id)->parent
                                                         : std::optional<FlowFrameId>{};
    const FlowFrameId id{m_state.m_next_frame_id++};
    m_state.remove_scene_presentation(m_state.m_flow_stack.back());
    m_state.m_flow_stack.back() = SceneFrame{id,
                                             scene,
                                             {first_scene_step(*definition), {}},
                                             destination,
                                             std::move(*resolved_inputs.value_if()),
                                             std::nullopt,
                                             std::nullopt,
                                             std::nullopt};
    set_execution_state(old_id, ExecutionState::Completed);
    record_execution_provenance(id, ExecutionRelationship::Continue, old_id, old_parent);
    clear_blocker_for(old_id);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics>
FlowExecutor::apply_scene_terminal(const compiled::SceneTerminal& terminal)
{
    if (m_state.m_execution_fault)
        return Result<void, Diagnostics>::failure(*m_state.m_execution_fault);
    if (!std::holds_alternative<FlowMode>(m_state.m_mode) || m_state.m_flow_stack.empty() ||
        !std::holds_alternative<SceneFrame>(m_state.m_flow_stack.back()))
        return fail(execution_error("execution.invalid_mode",
                                    "Scene terminal action requires an active Scene frame"));
    return std::visit(
        [this](const auto& value) -> Result<void, Diagnostics> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, compiled::ReturnSceneTerminal>) {
                return return_from_scene(value.outcome);
            } else if constexpr (std::is_same_v<T, compiled::ContinueSceneTerminal>) {
                return replace_with_scene(value.scene, value.inputs);
            } else if constexpr (std::is_same_v<T, compiled::ContinueDialogueSceneTerminal>) {
                return replace_with_dialogue(value.dialogue);
            } else if constexpr (std::is_same_v<T, compiled::ReleaseToExplorationSceneTerminal>) {
                if (m_state.m_detached_flow_active)
                    return fail(execution_error("execution.detached_scene_invalid_terminal",
                                                "Detached Scene cannot Release to Exploration"));
                if (!m_state.m_room_visit)
                    return fail(execution_error("execution.scene_release_without_room",
                                                "Release to Exploration requires a Current Room"));
                remove_scene_presentation(m_state, m_state.m_flow_stack);
                set_stack_execution_state(m_state.m_flow_stack, ExecutionState::Completed);
                m_state.m_flow_stack.clear();
                m_state.m_blocker.reset();
                m_state.m_mode = RoomMode{m_state.m_room_visit->room};
                return Result<void, Diagnostics>::success();
            } else {
                if (m_state.m_detached_flow_active)
                    return fail(execution_error("execution.detached_scene_invalid_terminal",
                                                "Detached Scene cannot Complete Game"));
                remove_scene_presentation(m_state, m_state.m_flow_stack);
                set_stack_execution_state(m_state.m_flow_stack, ExecutionState::Completed);
                m_state.m_flow_stack.clear();
                m_state.m_blocker.reset();
                m_state.m_game_completed = true;
                m_state.m_mode = EndedMode{};
                return Result<void, Diagnostics>::success();
            }
        },
        terminal);
}

Result<void, Diagnostics> FlowExecutor::replace_with_dialogue(const DialogueId& dialogue)
{
    const auto* definition = m_project.find_dialogue(dialogue);
    if (definition == nullptr)
        return fail(execution_error("execution.invalid_target", "Dialogue target is missing"));
    if (m_state.m_next_frame_id == std::numeric_limits<std::uint64_t>::max())
        return fail(
            execution_error("execution.frame_id_exhausted", "Flow frame IDs are exhausted"));
    const auto destination = flow_return_destination(m_state.m_flow_stack.back());
    discard_handed_off_dialogue_for_active_scene();
    const auto old_id = flow_frame_id(m_state.m_flow_stack.back());
    const auto old_parent = execution_provenance(old_id) ? execution_provenance(old_id)->parent
                                                         : std::optional<FlowFrameId>{};
    const FlowFrameId id{m_state.m_next_frame_id++};
    m_state.remove_scene_presentation(m_state.m_flow_stack.back());
    m_state.m_flow_stack.back() =
        DialogueFrame{id,
                      dialogue,
                      {definition->program.entry_block_id, std::nullopt, std::nullopt,
                       DialogueFramePosition::Stage::EnterBlock, 0},
                      initial_dialogue_stage_slots(*definition),
                      initial_dialogue_media_slots(*definition),
                      destination,
                      {}};
    set_execution_state(old_id, ExecutionState::Completed);
    record_execution_provenance(id, ExecutionRelationship::Continue, old_id, old_parent);
    clear_blocker_for(old_id);
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> FlowExecutor::replace_with_room(const RoomId& room)
{
    if (room_definition(room) == nullptr)
        return fail(execution_error("execution.invalid_target", "Room target is missing"));

    const std::optional<RoomVisitContext> source_context = m_state.m_room_visit;
    const std::optional<RoomId> source =
        source_context ? std::optional<RoomId>{source_context->room} : std::nullopt;
    if (source && *source == room) {
        set_stack_execution_state(m_state.m_flow_stack, ExecutionState::Completed);
        remove_scene_presentation(m_state, m_state.m_flow_stack);
        m_state.m_flow_stack.clear();
        m_state.m_blocker.reset();
        m_state.m_mode = RoomMode{room};
        return Result<void, Diagnostics>::success();
    }

    if (m_state.m_next_frame_id == std::numeric_limits<std::uint64_t>::max())
        return fail(
            execution_error("execution.frame_id_exhausted", "Flow frame IDs are exhausted"));
    const auto first_stage =
        source ? RoomTransitionStage::SourceCanLeave : RoomTransitionStage::TargetCanEnter;
    const auto old_id = flow_frame_id(m_state.m_flow_stack.back());
    const auto old_parent = execution_provenance(old_id) ? execution_provenance(old_id)->parent
                                                         : std::optional<FlowFrameId>{};
    const FlowFrameId id{m_state.m_next_frame_id++};
    set_stack_execution_state(m_state.m_flow_stack, ExecutionState::Completed);
    remove_scene_presentation(m_state, m_state.m_flow_stack);
    m_state.m_flow_stack.clear();
    m_state.m_blocker.reset();
    m_state.m_flow_stack.emplace_back(RoomTransitionFrame{id,
                                                          source,
                                                          room,
                                                          std::nullopt,
                                                          RoomTransitionKind::DirectedRoomChange,
                                                          RoomEntryCause::DirectedRoomChange,
                                                          source_context,
                                                          {first_stage, 0},
                                                          NoReturnDestination{},
                                                          std::nullopt,
                                                          {}});
    record_execution_provenance(id, ExecutionRelationship::Continue, old_id, old_parent);
    m_state.m_mode = FlowMode{};
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> FlowExecutor::apply_target(const FlowTarget& target)
{
    if (m_state.m_execution_fault)
        return Result<void, Diagnostics>::failure(*m_state.m_execution_fault);
    if (!std::holds_alternative<FlowMode>(m_state.m_mode) || m_state.m_flow_stack.empty())
        return fail(execution_error("execution.invalid_mode",
                                    "Terminal target requires an active flow frame"));
    return std::visit(
        [this](const auto& value) -> Result<void, Diagnostics> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, SceneId>)
                return replace_with_scene(value);
            else if constexpr (std::is_same_v<T, DialogueId>)
                return replace_with_dialogue(value);
            else if constexpr (std::is_same_v<T, RoomId>)
                return replace_with_room(value);
            else if constexpr (std::is_same_v<T, ReturnFlow>)
                return return_from_flow();
            else {
                set_stack_execution_state(m_state.m_flow_stack, ExecutionState::Completed);
                remove_scene_presentation(m_state, m_state.m_flow_stack);
                m_state.m_flow_stack.clear();
                m_state.m_blocker.reset();
                m_state.m_mode = EndedMode{};
                return Result<void, Diagnostics>::success();
            }
        },
        target);
}

Result<void, Diagnostics> FlowExecutor::fault(Diagnostics diagnostics)
{
    return fail(std::move(diagnostics));
}

Result<void, Diagnostics> FlowExecutor::begin_run()
{
    auto& running = running_flag();
    if (running)
        return fail(execution_error("execution.non_reentrant",
                                    "Flow execution cannot be entered recursively"));
    running = true;
    return Result<void, Diagnostics>::success();
}

void FlowExecutor::end_run() noexcept { running_flag() = false; }

FlowRunOutcome FlowExecutor::run_until_blocked(std::size_t instruction_budget)
{
    auto& running = running_flag();
    if (running) {
        auto diagnostics = execution_error("execution.non_reentrant",
                                           "Flow execution cannot be entered recursively");
        m_state.m_execution_fault = diagnostics;
        return FlowFaultOutcome{std::move(diagnostics)};
    }
    struct RunningGuard {
        bool& running;
        ~RunningGuard() { running = false; }
    } guard{running};
    running = true;

    if (m_state.m_execution_fault)
        return FlowFaultOutcome{*m_state.m_execution_fault};
    if (m_state.m_blocker)
        return FlowBlockedOutcome{*m_state.m_blocker};
    if (!std::holds_alternative<FlowMode>(m_state.m_mode))
        return FlowModeChangedOutcome{m_state.m_mode};
    if (instruction_budget == 0)
        return FlowBudgetYieldOutcome{0};
    if (m_state.m_flow_stack.empty()) {
        auto diagnostics =
            execution_error("execution.invalid_stack", "Flow mode requires a non-empty flow stack");
        m_state.m_execution_fault = diagnostics;
        return FlowFaultOutcome{std::move(diagnostics)};
    }

    auto diagnostics = execution_error("execution.direct_flow_execution_unsupported",
                                       "FlowExecutor owns Flow mutation but does not execute "
                                       "feature programs; use RuntimeExecutor");
    m_state.m_execution_fault = diagnostics;
    return FlowFaultOutcome{std::move(diagnostics)};
}

Result<void, Diagnostics> FlowExecutor::discard_fault()
{
    if (!m_state.m_execution_fault)
        return Result<void, Diagnostics>::failure(
            execution_error("execution.not_faulted", "Flow execution is not faulted"));
    if (m_state.m_flow_stack.empty()) {
        m_state.m_execution_fault.reset();
        m_state.m_blocker.reset();
        if (std::holds_alternative<FlowMode>(m_state.m_mode))
            m_state.m_mode = EndedMode{};
        return Result<void, Diagnostics>::success();
    }

    if (const auto* transition = std::get_if<RoomTransitionFrame>(&m_state.m_flow_stack.back())) {
        const bool rejected = transition->position.stage == RoomTransitionStage::RejectionProgram;
        const bool committed =
            !rejected && (transition->position.stage > RoomTransitionStage::CommitRoomSwitch ||
                          (transition->position.stage == RoomTransitionStage::CommitRoomSwitch &&
                           transition->position.awaiting_completion));
        const std::optional<RoomId> destination =
            committed ? std::optional<RoomId>{transition->target_room} : transition->source_room;
        set_stack_execution_state(m_state.m_flow_stack, ExecutionState::Cancelled);
        remove_scene_presentation(m_state, m_state.m_flow_stack);
        m_state.m_flow_stack.clear();
        m_state.m_blocker.reset();
        m_state.m_execution_fault.reset();
        m_state.m_mode =
            destination ? RuntimeMode{RoomMode{*destination}} : RuntimeMode{EndedMode{}};
        return Result<void, Diagnostics>::success();
    }

    const auto root_destination = flow_return_destination(m_state.m_flow_stack.front());
    const auto* resume = std::get_if<ResumeRoomDestination>(&root_destination);
    set_stack_execution_state(m_state.m_flow_stack, ExecutionState::Cancelled);
    remove_scene_presentation(m_state, m_state.m_flow_stack);
    m_state.m_flow_stack.clear();
    m_state.m_blocker.reset();
    m_state.m_execution_fault.reset();
    m_state.m_mode = resume ? RuntimeMode{RoomMode{resume->room}} : RuntimeMode{EndedMode{}};
    return Result<void, Diagnostics>::success();
}

bool FlowExecutor::flow_frame_alive(const FlowFrameId& frame) const noexcept
{
    if (std::ranges::any_of(m_state.m_flow_stack, [&](const FlowFrame& candidate) {
            return flow_frame_id(candidate) == frame;
        }))
        return true;
    return std::ranges::any_of(
        m_state.m_detached_flow_executions, [&](const DetachedFlowExecution& item) {
            return std::ranges::any_of(item.context.flow_stack, [&](const FlowFrame& candidate) {
                return flow_frame_id(candidate) == frame;
            });
        });
}

bool FlowExecutor::detached_owner_alive(const DetachedFlowExecution& execution) const noexcept
{
    switch (execution.owner) {
    case compiled::DetachedSceneOwner::Flow:
        return execution.flow_owner && flow_frame_alive(*execution.flow_owner);
    case compiled::DetachedSceneOwner::ActiveRoom:
        return m_state.m_room_visit &&
               m_state.m_room_entry_sequence == execution.room_entry_sequence;
    case compiled::DetachedSceneOwner::RuntimeSession:
        return true;
    }
    return false;
}

DetachedFlowRunSummary
FlowExecutor::run_detached_flows(const std::function<DetachedFlowStepResult()>& step)
{
    DetachedFlowRunSummary summary;
    if (m_state.m_detached_flow_active || m_state.m_detached_flow_executions.empty())
        return summary;

    // Index-based iteration lets a detached step append nested detached Scenes without
    // invalidation.
    for (std::size_t index = 0; index < m_state.m_detached_flow_executions.size();) {
        if (!detached_owner_alive(m_state.m_detached_flow_executions[index])) {
            {
                ScopedExecutionContext scope(
                    *this, std::move(m_state.m_detached_flow_executions[index].context));
                discard_active_detached();
            }
            m_state.m_detached_flow_executions.erase(m_state.m_detached_flow_executions.begin() +
                                                     static_cast<std::ptrdiff_t>(index));
            summary.state_changed = true;
            continue;
        }

        DetachedFlowStepResult branch_result;
        bool finished = false;
        bool branch_failed = false;
        ExecutionContext stored_context = [&]() {
            ScopedExecutionContext scope(
                *this, std::move(m_state.m_detached_flow_executions[index].context));
            if (step)
                branch_result = step();
            if (branch_result.diagnostics.empty() && m_state.m_execution_fault)
                branch_result.diagnostics = *m_state.m_execution_fault;
            finished =
                !std::holds_alternative<FlowMode>(m_state.m_mode) || m_state.m_flow_stack.empty();
            branch_failed = branch_result.failed || !branch_result.diagnostics.empty() ||
                            m_state.m_execution_fault.has_value();
            if (branch_failed)
                discard_active_detached();
            return scope.take_and_restore();
        }();

        if (!branch_result.diagnostics.empty())
            append_diagnostics(summary.diagnostics, std::move(branch_result.diagnostics));

        if (index >= m_state.m_detached_flow_executions.size())
            break;

        if (branch_failed || finished) {
            m_state.m_detached_flow_executions.erase(m_state.m_detached_flow_executions.begin() +
                                                     static_cast<std::ptrdiff_t>(index));
            summary.state_changed = true;
            continue;
        }

        m_state.m_detached_flow_executions[index].context = std::move(stored_context);
        ++index;
    }
    return summary;
}

void FlowExecutor::discard_all_detached() noexcept
{
    for (auto& execution : m_state.m_detached_flow_executions) {
        ScopedExecutionContext scope(*this, std::move(execution.context));
        discard_active_detached();
    }
    m_state.m_detached_flow_executions.clear();
}

void FlowExecutor::discard_active_detached() noexcept
{
    if (!m_state.m_detached_flow_active)
        return;
    set_stack_execution_state(m_state.m_flow_stack, ExecutionState::Cancelled);
    remove_scene_presentation(m_state, m_state.m_flow_stack);
    m_state.m_flow_stack.clear();
    m_state.m_blocker.reset();
    m_state.m_execution_fault.reset();
    m_state.m_mode = EndedMode{};
}

FlowExecutor::ExecutionContext FlowExecutor::take_execution_context() noexcept
{
    ExecutionContext context{std::move(m_state.m_mode),    std::move(m_state.m_flow_stack),
                             std::move(m_state.m_blocker), std::move(m_state.m_execution_fault),
                             m_state.m_flow_running,       m_state.m_detached_flow_active};
    m_state.m_mode = EndedMode{};
    m_state.m_flow_stack.clear();
    m_state.m_blocker.reset();
    m_state.m_execution_fault.reset();
    m_state.m_flow_running = false;
    m_state.m_detached_flow_active = false;
    return context;
}

void FlowExecutor::install_execution_context(ExecutionContext context) noexcept
{
    m_state.m_mode = std::move(context.mode);
    m_state.m_flow_stack = std::move(context.flow_stack);
    m_state.m_blocker = std::move(context.blocker);
    m_state.m_execution_fault = std::move(context.execution_fault);
    m_state.m_flow_running = context.running;
    m_state.m_detached_flow_active = context.detached;
}

} // namespace noveltea::core
