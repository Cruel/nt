#include <noveltea/core/flow_executor.hpp>
#include <noveltea/presentation/presentation_operation_requests.hpp>
#include <noveltea/presentation/presentation_coordinator.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <type_traits>
#include <utility>

using namespace noveltea::core;
namespace compiled = noveltea::core::compiled;

namespace noveltea::core {
struct FlowExecutorTestAccess {
    static void set_running(FlowExecutor& executor, bool value) { executor.running_flag() = value; }
    static Result<void, Diagnostics> commit_current_room(FlowExecutor& executor)
    {
        const auto* mode = std::get_if<RoomMode>(&executor.m_state.mode());
        if (mode == nullptr)
            return Result<void, Diagnostics>::failure(
                {Diagnostic{.code = "test.invalid_room_mode",
                            .message = "Expected completed Room mode in test helper"}});
        return executor.m_state.commit_room_entry(executor.m_project, mode->room);
    }
};
} // namespace noveltea::core

namespace {
template<class Id> Id id(std::string value)
{
    auto result = Id::create(std::move(value));
    return std::move(result).value();
}

TextContent text(std::string value)
{
    return TextContent{InlineText{std::move(value)}, TextMarkup::Plain};
}

PropertyDefinition flag_property()
{
    auto definition = make_property_definition(PropertyDefinitionInput{
        .id = id<PropertyId>("flag"),
        .value_type = BooleanPropertyType{},
        .nullable = false,
        .default_value = RuntimeValue{false},
        .scope = PropertyScope::Global,
        .allowed_owners = {},
    });
    REQUIRE(definition);
    return std::move(definition).value();
}

compiled::RoomDefinition make_room(RoomId room_id, std::vector<compiled::RoomExit> exits = {})
{
    return compiled::RoomDefinition{
        .identity = {std::move(room_id), {}, {}},
        .display_name = "Room",
        .description = text("Room"),
        .background = {std::nullopt, std::nullopt, compiled::BackgroundFit::Cover, std::nullopt},
        .lifecycle = {Always{}, Always{}},
        .overlays = {},
        .placements = {},
        .exits = std::move(exits),
    };
}

compiled::SceneDefinition make_scene(SceneId scene_id, std::string first, std::string second)
{
    std::vector<compiled::SceneInstruction> instructions;
    const auto first_step = id<SceneStepId>(std::move(first));
    const auto second_step = id<SceneStepId>(std::move(second));
    instructions.emplace_back(compiled::GameplayEffectBatchSceneInstruction{
        first_step,
        std::nullopt,
        {GameplayCommand{id<InteractionInstructionId>(first_step.text()),
                         SetGlobalPropertyCommand{id<PropertyId>("flag"), RuntimeValue{false}}}}});
    instructions.emplace_back(compiled::GameplayEffectBatchSceneInstruction{
        second_step,
        std::nullopt,
        {GameplayCommand{id<InteractionInstructionId>(second_step.text()),
                         SetGlobalPropertyCommand{id<PropertyId>("flag"), RuntimeValue{true}}}}});
    std::vector<compiled::SceneEventMetadata> events;
    for (const auto& instruction : instructions) {
        const auto event_id = std::visit([](const auto& value) { return value.id; }, instruction);
        events.push_back({event_id, {"main", 0, 0}, {}});
    }
    return compiled::SceneDefinition{
        .identity = {std::move(scene_id)},
        .display_name = "Scene",
        .stage = compiled::BlankSceneStage{{std::nullopt, std::nullopt,
                                            compiled::BackgroundFit::Cover, std::nullopt},
                                           std::nullopt},
        .inputs = {},
        .outcomes = {{id<SceneOutcomeId>("ok"), "OK"}},
        .program = {std::move(instructions), std::move(events)},
        .terminal = compiled::CompleteGameSceneTerminal{},
    };
}

compiled::DialogueDefinition make_dialogue(DialogueId dialogue_id)
{
    std::vector<compiled::DialogueBlock> blocks;
    blocks.emplace_back(
        compiled::DialogueSequenceBlock{id<DialogueBlockId>("entry"), std::nullopt, {}});
    return compiled::DialogueDefinition{
        .identity = {std::move(dialogue_id)},
        .display_name = "Dialogue",
        .default_speaker = std::nullopt,
        .program = {std::move(blocks), {}, id<DialogueBlockId>("entry")},
        .settings = {compiled::DialogueLogMode::Everything, false},
        .completion = EndFlow{},
    };
}

CompiledProject make_project(compiled::Entrypoint entrypoint)
{
    const auto hall = id<RoomId>("hall");
    const auto garden = id<RoomId>("garden");
    std::vector<compiled::RoomExit> exits;
    exits.push_back(compiled::RoomExit{id<RoomExitId>("to-garden"), Always{},
                                       compiled::RoomExitDirection::East, text("Garden"), garden});

    compiled::InteractionProgram default_program{
        {}, EndFlow{}, compiled::InteractionOutcome::Handled};
    compiled::InteractionProgram rule_program{
        {GameplayCommand{id<InteractionInstructionId>("notify"), NotifyCommand{text("Done")}}},
        ReturnFlow{},
        compiled::InteractionOutcome::Handled};
    compiled::VerbDefinition verb{
        .identity = {id<VerbId>("look")},
        .action_text = text("Look"),
        .completed_command_text = text("Look"),
        .slots = {},
        .binding_order = {},
        .offers = {},
        .availability = Always{},
        .default_program = std::move(default_program),
    };
    compiled::InteractionRule rule{id<InteractionRuleId>("look-rule"),
                                   id<VerbId>("look"),
                                   {},
                                   std::nullopt,
                                   Always{},
                                   0,
                                   std::move(rule_program)};
    compiled::InteractionDefinition interaction{{id<InteractionId>("room-actions")},
                                                {std::move(rule)}};

    compiled::CompiledProjectInput input{
        .identity = {id<ProjectId>("flow-test"), "Flow", "1.0", "", ""},
        .settings = {{compiled::ReferenceResolution{1920, 1080}, "#000000",
                      compiled::WorldRasterPolicy::Capped},
                     {{true, 1.0, 2.0}, {true, 1.0, 2.0}},
                     {},
                     {std::nullopt},
                     {false, true, "Start", "", std::nullopt}},
        .entrypoint = std::move(entrypoint),
        .bootstrap_module = id<ScriptId>("bootstrap"),
        .save_contract = "sc2:00000000000000000000000000000000",
        .localization = {"en", "en", {{"en", std::nullopt, true}}, {{"en", {}}}},
        .properties = {flag_property()},
        .traits = {},
        .assets = {},
        .layouts = {},
        .scripts = {{id<ScriptId>("bootstrap"), compiled::InlineLuaSource{"return {}"}}},
        .characters = {},
        .rooms = {make_room(hall, std::move(exits)), make_room(garden)},
        .interactables = {},
        .verbs = {std::move(verb)},
        .interactions = {std::move(interaction)},
        .scenes = {make_scene(id<SceneId>("opening"), "opening-a", "opening-b"),
                   make_scene(id<SceneId>("nested"), "nested-a", "nested-b")},
        .dialogues = {make_dialogue(id<DialogueId>("greeting"))},
        .maps = {},
    };
    auto result = CompiledProject::create(std::move(input));
    REQUIRE(result);
    return std::move(result).value();
}

SessionState make_state(const CompiledProject& project)
{
    auto result = SessionState::create(project);
    REQUIRE(result);
    return std::move(result).value();
}

void finish_initial_room_transition(FlowExecutor& executor)
{
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::BeforeEnter));
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::CommitRoomSwitch));
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::AfterEnter));
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::Complete));
    REQUIRE(executor.complete_room_transition());
    REQUIRE(FlowExecutorTestAccess::commit_current_room(executor));
}

SceneFramePosition scene_position(std::string step)
{
    return SceneFramePosition{id<SceneStepId>(std::move(step)), SceneStepReady{}};
}
} // namespace

TEST_CASE("flow state initializes entrypoint frames and only executor changes mode and stack")
{
    const auto project = make_project(id<RoomId>("hall"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    REQUIRE(state.flow_stack().size() == 1);
    const auto initial_id = flow_frame_id(state.flow_stack().front()).number();
    finish_initial_room_transition(executor);
    CHECK(std::get<RoomMode>(state.mode()).room == id<RoomId>("hall"));
    CHECK(state.flow_stack().empty());

    REQUIRE(executor.start_transient(id<SceneId>("opening")));
    REQUIRE(state.flow_stack().size() == 1);
    CHECK(flow_frame_id(state.flow_stack().front()).number() > initial_id);
    CHECK(std::holds_alternative<ResumeRoomDestination>(
        flow_return_destination(state.flow_stack().front())));
}

TEST_CASE("child calls advance callers atomically and nested returns preserve explicit stack order")
{
    const auto project = make_project(id<RoomId>("hall"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);
    REQUIRE(executor.start_transient(id<SceneId>("opening")));
    const auto root_id = flow_frame_id(state.flow_stack().back()).number();

    REQUIRE(
        executor.call_child(id<DialogueId>("greeting"), std::nullopt, scene_position("opening-b")));
    REQUIRE(state.flow_stack().size() == 2);
    CHECK(std::get<SceneFrame>(state.flow_stack().front()).position.next_step ==
          id<SceneStepId>("opening-b"));
    const auto dialogue_id = flow_frame_id(state.flow_stack().back()).number();
    CHECK(dialogue_id > root_id);

    const DialogueFramePosition dialogue_next{id<DialogueBlockId>("entry"), std::nullopt,
                                              std::nullopt, DialogueFramePosition::Stage::Complete,
                                              0};
    REQUIRE(executor.call_child(id<SceneId>("nested"), dialogue_next));
    REQUIRE(state.flow_stack().size() == 3);
    CHECK(flow_frame_id(state.flow_stack().back()).number() > dialogue_id);
    REQUIRE(executor.return_from_flow());
    REQUIRE(state.flow_stack().size() == 2);
    CHECK(std::get<DialogueFrame>(state.flow_stack().back()).position.stage ==
          DialogueFramePosition::Stage::Complete);
    REQUIRE(executor.return_from_flow());
    REQUIRE(state.flow_stack().size() == 1);
    REQUIRE(executor.return_from_flow());
    CHECK(std::get<RoomMode>(state.mode()).room == id<RoomId>("hall"));
    CHECK(state.flow_stack().empty());
}

TEST_CASE("Dialogue Handoff resumes the exact awaiting Scene and can repeat on one invocation")
{
    const auto project = make_project(id<RoomId>("hall"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);
    REQUIRE(executor.start_transient(id<SceneId>("opening")));
    REQUIRE(
        executor.call_child(id<DialogueId>("greeting"), std::nullopt, scene_position("opening-b")));
    const auto dialogue_id = flow_frame_id(state.flow_stack().back());
    const DialogueFramePosition dialogue_next{id<DialogueBlockId>("entry"), std::nullopt,
                                              std::nullopt, DialogueFramePosition::Stage::Complete,
                                              0};

    auto first = executor.handoff_dialogue(dialogue_next, RuntimeValue{std::string("first")});
    REQUIRE(first);
    REQUIRE(*first.value_if());
    REQUIRE(state.flow_stack().size() == 2);
    const auto& awaiting_scene = std::get<SceneFrame>(state.flow_stack().back());
    REQUIRE(awaiting_scene.dialogue_handoff);
    CHECK(awaiting_scene.dialogue_handoff->dialogue_frame == dialogue_id);
    REQUIRE(awaiting_scene.dialogue_handoff->payload);
    CHECK(std::get<std::string>(*awaiting_scene.dialogue_handoff->payload) == "first");

    REQUIRE(executor.resume_handed_off_dialogue(scene_position("opening-b")));
    REQUIRE(state.flow_stack().size() == 2);
    CHECK(flow_frame_id(state.flow_stack().back()) == dialogue_id);
    CHECK_FALSE(std::get<SceneFrame>(state.flow_stack().front()).dialogue_handoff);

    auto second = executor.handoff_dialogue(dialogue_next, RuntimeValue{std::int64_t{2}});
    REQUIRE(second);
    REQUIRE(*second.value_if());
    CHECK(std::get<SceneFrame>(state.flow_stack().back()).dialogue_handoff->dialogue_frame ==
          dialogue_id);
    REQUIRE(executor.resume_handed_off_dialogue(scene_position("opening-b")));
    CHECK(flow_frame_id(state.flow_stack().back()) == dialogue_id);
}

TEST_CASE("Dialogue Handoff without a direct awaiting Scene advances once and remains active")
{
    const auto project = make_project(id<RoomId>("hall"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);
    REQUIRE(executor.start_transient(id<DialogueId>("greeting")));
    const auto dialogue_id = flow_frame_id(state.flow_stack().back());
    const DialogueFramePosition dialogue_next{id<DialogueBlockId>("entry"), std::nullopt,
                                              std::nullopt, DialogueFramePosition::Stage::Complete,
                                              0};

    auto handed_off = executor.handoff_dialogue(dialogue_next, std::nullopt);
    REQUIRE(handed_off);
    CHECK_FALSE(*handed_off.value_if());
    REQUIRE(state.flow_stack().size() == 1);
    CHECK(flow_frame_id(state.flow_stack().back()) == dialogue_id);
    CHECK(std::get<DialogueFrame>(state.flow_stack().back()).position == dialogue_next);
}

TEST_CASE("awaiting Scene termination discards a suspended handed-off Dialogue")
{
    const auto project = make_project(id<RoomId>("hall"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);
    REQUIRE(executor.start_transient(id<SceneId>("opening")));
    REQUIRE(
        executor.call_child(id<DialogueId>("greeting"), std::nullopt, scene_position("opening-b")));
    const DialogueFramePosition dialogue_next{id<DialogueBlockId>("entry"), std::nullopt,
                                              std::nullopt, DialogueFramePosition::Stage::Complete,
                                              0};
    auto handed_off = executor.handoff_dialogue(dialogue_next, std::nullopt);
    REQUIRE(handed_off);
    REQUIRE(*handed_off.value_if());
    REQUIRE(state.flow_stack().size() == 2);

    REQUIRE(executor.return_from_scene(std::nullopt));
    CHECK(state.flow_stack().empty());
    CHECK(std::get<RoomMode>(state.mode()).room == id<RoomId>("hall"));
}

TEST_CASE("Scene Return resumes its caller and publishes an optional declared Outcome")
{
    const auto project = make_project(id<RoomId>("hall"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);
    REQUIRE(executor.start_transient(id<SceneId>("opening")));
    REQUIRE(executor.call_child(id<SceneId>("nested"), scene_position("opening-b")));
    REQUIRE(state.flow_stack().size() == 2);

    REQUIRE(executor.return_from_scene(id<SceneOutcomeId>("ok")));
    REQUIRE(state.flow_stack().size() == 1);
    const auto& caller = std::get<SceneFrame>(state.flow_stack().back());
    REQUIRE(caller.last_child_outcome);
    CHECK(*caller.last_child_outcome == id<SceneOutcomeId>("ok"));
    CHECK(caller.position.next_step == id<SceneStepId>("opening-b"));
}

TEST_CASE("Scene Continue replaces the invocation while preserving its original destination")
{
    const auto project = make_project(id<RoomId>("hall"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);
    REQUIRE(executor.start_transient(id<SceneId>("opening")));

    REQUIRE(
        executor.apply_scene_terminal(compiled::ContinueSceneTerminal{id<SceneId>("nested"), {}}));
    REQUIRE(state.flow_stack().size() == 1);
    const auto& replacement = std::get<SceneFrame>(state.flow_stack().back());
    CHECK(replacement.scene == id<SceneId>("nested"));
    const auto* destination = std::get_if<ResumeRoomDestination>(&replacement.destination);
    REQUIRE(destination != nullptr);
    CHECK(destination->room == id<RoomId>("hall"));

    REQUIRE(executor.return_from_scene(std::nullopt));
    CHECK(std::get<RoomMode>(state.mode()).room == id<RoomId>("hall"));
    CHECK(state.flow_stack().empty());
}

TEST_CASE("Scene Release returns to Current Room without completing the game")
{
    const auto project = make_project(id<RoomId>("hall"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);
    REQUIRE(executor.start_transient(id<SceneId>("opening")));

    REQUIRE(executor.apply_scene_terminal(compiled::ReleaseToExplorationSceneTerminal{}));
    CHECK(std::get<RoomMode>(state.mode()).room == id<RoomId>("hall"));
    CHECK(state.flow_stack().empty());
    CHECK_FALSE(state.game_completed());
}

TEST_CASE("Scene Complete Game ends the session and records completed-playthrough semantics")
{
    const auto project = make_project(id<RoomId>("hall"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);
    REQUIRE(executor.start_transient(id<SceneId>("opening")));

    REQUIRE(executor.apply_scene_terminal(compiled::CompleteGameSceneTerminal{}));
    CHECK(std::holds_alternative<EndedMode>(state.mode()));
    CHECK(state.flow_stack().empty());
    CHECK(state.game_completed());
}

TEST_CASE("Scene call recursion is bounded at runtime")
{
    const auto project = make_project(id<RoomId>("hall"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);
    REQUIRE(executor.start_transient(id<SceneId>("opening")));

    REQUIRE(executor.call_child(id<SceneId>("nested"), scene_position("opening-b")));
    for (std::size_t depth = 2; depth < 64; ++depth) {
        CAPTURE(depth);
        auto called = executor.call_child(id<SceneId>("nested"), scene_position("nested-b"));
        REQUIRE(called);
    }
    auto exhausted = executor.call_child(id<SceneId>("nested"), scene_position("nested-b"));
    REQUIRE_FALSE(exhausted);
    REQUIRE_FALSE(exhausted.error().empty());
    CHECK(exhausted.error().front().code == "execution.scene_recursion_budget_exhausted");
}

TEST_CASE("invalid child targets and positions fault without partially advancing the caller")
{
    const auto project = make_project(id<RoomId>("hall"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);
    REQUIRE(executor.start_transient(id<SceneId>("opening")));
    const auto before = std::get<SceneFrame>(state.flow_stack().back()).position.next_step;
    const auto frame_id = flow_frame_id(state.flow_stack().back());

    CHECK_FALSE(executor.call_child(id<SceneId>("missing"), scene_position("opening-b")));
    REQUIRE(state.execution_fault());
    CHECK(state.flow_stack().size() == 1);
    CHECK(flow_frame_id(state.flow_stack().back()) == frame_id);
    CHECK(std::get<SceneFrame>(state.flow_stack().back()).position.next_step == before);
    REQUIRE(executor.discard_fault());
    CHECK(std::get<RoomMode>(state.mode()).room == id<RoomId>("hall"));
}

TEST_CASE("Interaction roots retain typed invocation program and instruction positions")
{
    const auto project = make_project(id<RoomId>("hall"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);
    InteractionInvocationContext invocation{id<VerbId>("look"), id<RoomId>("hall"), {}};
    InteractionProgramRef program = InteractionRuleProgramRef{id<InteractionId>("room-actions"),
                                                              id<InteractionRuleId>("look-rule")};
    REQUIRE(executor.start_interaction(invocation, program));
    const auto& frame = std::get<InteractionFrame>(state.flow_stack().back());
    CHECK(frame.invocation.verb == id<VerbId>("look"));
    CHECK(frame.position.next_instruction == id<InteractionInstructionId>("notify"));
    CHECK(frame.position.fallback_stage == InteractionFallbackStage::SelectedProgram);
    CHECK(std::holds_alternative<ResumeRoomDestination>(frame.destination));
}

TEST_CASE("root NoReturn rejects Return and explicit discard ends the session")
{
    const auto project = make_project(id<SceneId>("opening"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    CHECK_FALSE(executor.return_from_flow());
    REQUIRE(state.execution_fault());
    CHECK(state.flow_stack().size() == 1);
    REQUIRE(executor.discard_fault());
    CHECK(std::holds_alternative<EndedMode>(state.mode()));
    CHECK(state.flow_stack().empty());
}

TEST_CASE("terminal replacement preserves depth and destination while invalidating old blockers")
{
    const auto project = make_project(id<RoomId>("hall"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);
    REQUIRE(executor.start_transient(id<SceneId>("opening")));
    const auto old_id = flow_frame_id(state.flow_stack().back());
    auto blocker = executor.block_top(FlowBlockerKind::Input);
    REQUIRE(blocker);

    REQUIRE(executor.apply_target(FlowTarget{id<DialogueId>("greeting")}));
    REQUIRE(state.flow_stack().size() == 1);
    CHECK_FALSE(state.blocker());
    CHECK(flow_frame_id(state.flow_stack().back()) != old_id);
    CHECK(std::holds_alternative<ResumeRoomDestination>(
        flow_return_destination(state.flow_stack().back())));

    REQUIRE(executor.apply_target(FlowTarget{id<RoomId>("garden")}));
    REQUIRE(state.flow_stack().size() == 1);
    const auto& transition = std::get<RoomTransitionFrame>(state.flow_stack().back());
    REQUIRE(transition.source_room);
    CHECK(*transition.source_room == id<RoomId>("hall"));
    CHECK(transition.target_room == id<RoomId>("garden"));
    REQUIRE(executor.apply_target(FlowTarget{EndFlow{}}));
    CHECK(std::holds_alternative<EndedMode>(state.mode()));
    CHECK(state.flow_stack().empty());
}

TEST_CASE("execution provenance records causal ancestry and lifecycle automatically")
{
    const auto project = make_project(id<SceneId>("opening"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);

    REQUIRE(state.execution_provenance().size() == 1);
    const auto root = flow_frame_id(state.flow_stack().back());
    const auto& root_provenance = state.execution_provenance().front();
    CHECK(root_provenance.frame == root);
    CHECK_FALSE(root_provenance.parent);
    CHECK(root_provenance.root == root);
    CHECK(root_provenance.relationship == ExecutionRelationship::Root);
    CHECK_FALSE(root_provenance.source);
    CHECK(root_provenance.state == ExecutionState::Running);

    REQUIRE(executor.call_child(id<SceneId>("nested"), scene_position("opening-b")));
    const auto child = flow_frame_id(state.flow_stack().back());
    REQUIRE(state.execution_provenance().size() == 2);
    const auto child_provenance = std::ranges::find_if(
        state.execution_provenance(),
        [child](const ExecutionProvenance& provenance) { return provenance.frame == child; });
    REQUIRE(child_provenance != state.execution_provenance().end());
    REQUIRE(child_provenance->parent);
    REQUIRE(child_provenance->source);
    CHECK(*child_provenance->parent == root);
    CHECK(*child_provenance->source == root);
    CHECK(child_provenance->root == root);
    CHECK(child_provenance->relationship == ExecutionRelationship::Call);
    CHECK(child_provenance->state == ExecutionState::Running);
    CHECK(state.execution_provenance().front().state == ExecutionState::Suspended);

    auto blocker = executor.block_top(FlowBlockerKind::Input);
    REQUIRE(blocker);
    CHECK(child_provenance->state == ExecutionState::Waiting);
    REQUIRE(executor.resume_blocker(child, flow_blocker_handle(blocker.value())));
    CHECK(child_provenance->state == ExecutionState::Running);

    REQUIRE(executor.return_from_scene(id<SceneOutcomeId>("ok")));
    CHECK(child_provenance->state == ExecutionState::Completed);
    CHECK(state.execution_provenance().front().state == ExecutionState::Running);

    const auto continued_from = flow_frame_id(state.flow_stack().back());
    REQUIRE(executor.apply_target(FlowTarget{id<SceneId>("nested")}));
    const auto continued = flow_frame_id(state.flow_stack().back());
    const auto continued_provenance = std::ranges::find_if(
        state.execution_provenance(), [continued](const ExecutionProvenance& provenance) {
            return provenance.frame == continued;
        });
    REQUIRE(continued_provenance != state.execution_provenance().end());
    REQUIRE(continued_provenance->source);
    CHECK(*continued_provenance->source == continued_from);
    CHECK_FALSE(continued_provenance->parent);
    CHECK(continued_provenance->root == root);
    CHECK(continued_provenance->relationship == ExecutionRelationship::Continue);
    CHECK(continued_provenance->state == ExecutionState::Running);
}

TEST_CASE("invalid terminal targets preserve the active frame and fail stop execution")
{
    const auto project = make_project(id<SceneId>("opening"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    const auto frame_id = flow_frame_id(state.flow_stack().back());
    const auto position = flow_frame_position(state.flow_stack().back());
    CHECK_FALSE(executor.apply_target(FlowTarget{id<DialogueId>("missing")}));
    REQUIRE(state.execution_fault());
    REQUIRE(state.flow_stack().size() == 1);
    CHECK(flow_frame_id(state.flow_stack().back()) == frame_id);
    CHECK(std::get<SceneFramePosition>(flow_frame_position(state.flow_stack().back())).next_step ==
          std::get<SceneFramePosition>(position).next_step);
}

TEST_CASE("blocker resume and cancellation require exact owner handle and kind")
{
    const auto project = make_project(id<SceneId>("opening"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    const auto wrong_owner = flow_frame_id(state.flow_stack().front());
    REQUIRE(executor.call_child(id<SceneId>("nested"), scene_position("opening-b")));
    auto blocker = executor.block_top(FlowBlockerKind::Presentation);
    REQUIRE(blocker);
    const auto owner = flow_blocker_owner(blocker.value());
    const auto handle = flow_blocker_handle(blocker.value());
    CHECK(flow_blocker_kind(blocker.value()) == FlowBlockerKind::Presentation);
    CHECK(owner != wrong_owner);
    CHECK_FALSE(executor.resume_blocker(wrong_owner, handle));
    REQUIRE(state.blocker());
    REQUIRE(executor.resume_blocker(owner, handle));
    CHECK_FALSE(state.blocker());
    CHECK_FALSE(executor.resume_blocker(owner, handle));

    auto second = executor.block_top(FlowBlockerKind::Script);
    REQUIRE(second);
    const auto script_handle = flow_blocker_handle(second.value());
    REQUIRE(executor.cancel_blocker(flow_blocker_owner(second.value()), script_handle));
    CHECK_FALSE(state.blocker());

    auto third = executor.block_top(FlowBlockerKind::Presentation);
    REQUIRE(third);
    CHECK_FALSE(executor.resume_blocker(flow_blocker_owner(third.value()), script_handle));
    REQUIRE(state.blocker());
    REQUIRE(executor.resume_blocker(flow_blocker_owner(third.value()),
                                    flow_blocker_handle(third.value())));
    CHECK_FALSE(state.blocker());
}

TEST_CASE("direct Room navigation validates exits and rejected transitions resume their source")
{
    const auto project = make_project(id<RoomId>("hall"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);
    const compiled::RoomExitRef exit{id<RoomId>("hall"), id<RoomExitId>("to-garden")};
    REQUIRE(executor.start_navigation(id<RoomId>("garden"), exit));
    const auto& transition = std::get<RoomTransitionFrame>(state.flow_stack().back());
    REQUIRE(transition.selected_exit);
    CHECK(transition.position.stage == RoomTransitionStage::SourceCanLeave);
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::ExitCondition));
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::TargetCanEnter));
    REQUIRE(executor.finalize_room_rejection({RoomTransitionStage::TargetCanEnter, 0, false},
                                             RoomRejectionStage::TargetCanEnter));
    const auto& rejected = std::get<RoomTransitionFrame>(state.flow_stack().back());
    CHECK(rejected.position.stage == RoomTransitionStage::RejectionProgram);
    REQUIRE(rejected.rejection_stage);
    CHECK(static_cast<int>(*rejected.rejection_stage) ==
          static_cast<int>(RoomRejectionStage::TargetCanEnter));
    REQUIRE(state.room_visit());
    CHECK(state.room_visit()->room == id<RoomId>("hall"));
    REQUIRE(executor.complete_room_rejection());
    CHECK(std::get<RoomMode>(state.mode()).room == id<RoomId>("hall"));
}

TEST_CASE("Scene-directed Room changes return to the same Scene invocation")
{
    const auto project = make_project(id<RoomId>("hall"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);
    REQUIRE(executor.start_transient(id<SceneId>("opening")));
    const auto scene_frame = flow_frame_id(state.flow_stack().back());

    REQUIRE(executor.call_directed_room_change(id<RoomId>("garden"), scene_position("opening-b")));
    REQUIRE(state.flow_stack().size() == 2);
    const auto& transition = std::get<RoomTransitionFrame>(state.flow_stack().back());
    CHECK(transition.kind == RoomTransitionKind::DirectedRoomChange);
    CHECK(std::holds_alternative<CallerDestination>(transition.destination));

    REQUIRE(executor.advance_room_transition(RoomTransitionStage::TargetCanEnter));
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::BeforeLeave));
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::BeforeEnter));
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::CommitRoomSwitch));
    REQUIRE(state.commit_room_entry(project, id<RoomId>("garden")));
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::AfterLeave));
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::AfterEnter));
    REQUIRE(executor.advance_room_transition(RoomTransitionStage::Complete));
    REQUIRE(executor.complete_room_transition());

    REQUIRE(state.flow_stack().size() == 1);
    CHECK(std::holds_alternative<FlowMode>(state.mode()));
    CHECK(flow_frame_id(state.flow_stack().back()) == scene_frame);
    CHECK(std::get<SceneFrame>(state.flow_stack().back()).position.next_step ==
          id<SceneStepId>("opening-b"));
    REQUIRE(state.room_visit());
    CHECK(state.room_visit()->room == id<RoomId>("garden"));
}

TEST_CASE(
    "fault discard selects precommit source postcommit target and no-source Ended destinations")
{
    const auto project = make_project(id<RoomId>("hall"));

    SECTION("precommit resumes source")
    {
        auto state = make_state(project);
        FlowExecutor executor(project, state);
        finish_initial_room_transition(executor);
        REQUIRE(executor.start_transient(id<SceneId>("opening")));
        REQUIRE(executor.apply_target(FlowTarget{id<RoomId>("garden")}));
        CHECK(std::holds_alternative<FlowFaultOutcome>(executor.run_until_blocked(1)));
        REQUIRE(executor.discard_fault());
        CHECK(std::get<RoomMode>(state.mode()).room == id<RoomId>("hall"));
    }

    SECTION("postcommit resumes target")
    {
        auto state = make_state(project);
        FlowExecutor executor(project, state);
        finish_initial_room_transition(executor);
        REQUIRE(executor.start_transient(id<SceneId>("opening")));
        REQUIRE(executor.apply_target(FlowTarget{id<RoomId>("garden")}));
        REQUIRE(executor.advance_room_transition(RoomTransitionStage::TargetCanEnter));
        REQUIRE(executor.advance_room_transition(RoomTransitionStage::BeforeLeave));
        REQUIRE(executor.advance_room_transition(RoomTransitionStage::BeforeEnter));
        REQUIRE(executor.advance_room_transition(RoomTransitionStage::CommitRoomSwitch));
        REQUIRE(executor.advance_room_transition(RoomTransitionStage::AfterLeave));
        CHECK(std::holds_alternative<FlowFaultOutcome>(executor.run_until_blocked(1)));
        REQUIRE(executor.discard_fault());
        CHECK(std::get<RoomMode>(state.mode()).room == id<RoomId>("garden"));
    }

    SECTION("initial transition has no discardable Room")
    {
        auto state = make_state(project);
        FlowExecutor executor(project, state);
        CHECK(std::holds_alternative<FlowFaultOutcome>(executor.run_until_blocked(1)));
        REQUIRE(executor.discard_fault());
        CHECK(std::holds_alternative<EndedMode>(state.mode()));
    }
}

TEST_CASE("bounded execution reports blockers and completed gameplay modes as closed outcomes")
{
    const auto project = make_project(id<SceneId>("opening"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    auto blocker = executor.block_top(FlowBlockerKind::Input);
    REQUIRE(blocker);
    const auto blocked = executor.run_until_blocked(8);
    REQUIRE(std::holds_alternative<FlowBlockedOutcome>(blocked));
    CHECK(flow_blocker_handle(std::get<FlowBlockedOutcome>(blocked).blocker) ==
          flow_blocker_handle(blocker.value()));
    REQUIRE(executor.apply_target(FlowTarget{EndFlow{}}));
    const auto mode_changed = executor.run_until_blocked(8);
    REQUIRE(std::holds_alternative<FlowModeChangedOutcome>(mode_changed));
    CHECK(std::holds_alternative<EndedMode>(std::get<FlowModeChangedOutcome>(mode_changed).mode));
}

TEST_CASE("bounded execution yields deterministically and rejects reentrant entry")
{
    const auto project = make_project(id<SceneId>("opening"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    const auto yielded = executor.run_until_blocked(0);
    REQUIRE(std::holds_alternative<FlowBudgetYieldOutcome>(yielded));
    CHECK(std::get<FlowBudgetYieldOutcome>(yielded).executed_units == 0);
    CHECK_FALSE(state.execution_fault());

    FlowExecutor second_executor(project, state);
    FlowExecutorTestAccess::set_running(executor, true);
    const auto reentrant = second_executor.run_until_blocked(1);
    REQUIRE(std::holds_alternative<FlowFaultOutcome>(reentrant));
    CHECK(std::get<FlowFaultOutcome>(reentrant).diagnostics.front().code ==
          "execution.non_reentrant");
    FlowExecutorTestAccess::set_running(executor, false);
    REQUIRE(state.execution_fault());
    REQUIRE(executor.discard_fault());
    CHECK(std::holds_alternative<EndedMode>(state.mode()));
}

TEST_CASE("discarding an empty-stack kernel fault preserves a valid Room mode")
{
    const auto project = make_project(id<RoomId>("hall"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);
    FlowExecutor second_executor(project, state);

    FlowExecutorTestAccess::set_running(executor, true);
    CHECK(std::holds_alternative<FlowFaultOutcome>(second_executor.run_until_blocked(1)));
    FlowExecutorTestAccess::set_running(executor, false);
    REQUIRE(state.execution_fault());
    REQUIRE(executor.discard_fault());
    CHECK_FALSE(state.execution_fault());
    CHECK(std::get<RoomMode>(state.mode()).room == id<RoomId>("hall"));
    CHECK(state.flow_stack().empty());
}

TEST_CASE("FlowExecutor is a unique noncopyable mutation service")
{
    STATIC_REQUIRE_FALSE(std::is_copy_constructible_v<FlowExecutor>);
    STATIC_REQUIRE_FALSE(std::is_copy_assignable_v<FlowExecutor>);
    STATIC_REQUIRE_FALSE(std::is_move_constructible_v<FlowExecutor>);
    STATIC_REQUIRE_FALSE(std::is_move_assignable_v<FlowExecutor>);
}

TEST_CASE("invalid Room-mode starts fail without faulting or ending the active Room")
{
    const auto project = make_project(id<RoomId>("hall"));
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);

    CHECK_FALSE(executor.start_transient(id<SceneId>("missing")));
    CHECK_FALSE(state.execution_fault());
    CHECK(std::get<RoomMode>(state.mode()).room == id<RoomId>("hall"));
    CHECK(state.flow_stack().empty());

    const compiled::RoomExitRef missing_exit{id<RoomId>("hall"), id<RoomExitId>("missing")};
    CHECK_FALSE(executor.start_navigation(id<RoomId>("garden"), missing_exit));
    CHECK_FALSE(state.execution_fault());
    CHECK(std::get<RoomMode>(state.mode()).room == id<RoomId>("hall"));
}

TEST_CASE("child-call cursor validation rejects incoherent Dialogue and Room positions atomically")
{
    const auto project = make_project(id<RoomId>("hall"));

    SECTION("Dialogue FollowEdge requires an edge owned by the current block")
    {
        auto state = make_state(project);
        FlowExecutor executor(project, state);
        finish_initial_room_transition(executor);
        REQUIRE(executor.start_transient(id<DialogueId>("greeting")));
        const DialogueFramePosition invalid{id<DialogueBlockId>("entry"), std::nullopt,
                                            std::nullopt, DialogueFramePosition::Stage::FollowEdge,
                                            0};
        CHECK_FALSE(executor.call_child(id<SceneId>("nested"), invalid));
        REQUIRE(state.execution_fault());
        CHECK(state.flow_stack().size() == 1);
        const auto& position = std::get<DialogueFrame>(state.flow_stack().back()).position;
        CHECK(position.block == id<DialogueBlockId>("entry"));
        CHECK(position.stage == DialogueFramePosition::Stage::EnterBlock);
        CHECK_FALSE(position.segment);
        CHECK_FALSE(position.edge);
    }

    SECTION("Room transition effect cursors must fit their active hook")
    {
        auto state = make_state(project);
        FlowExecutor executor(project, state);
        const RoomTransitionPosition invalid{RoomTransitionStage::BeforeEnter, 999};
        CHECK_FALSE(executor.call_child(id<SceneId>("nested"), invalid));
        REQUIRE(state.execution_fault());
        CHECK(state.flow_stack().size() == 1);
        const auto& position = std::get<RoomTransitionFrame>(state.flow_stack().back()).position;
        CHECK(position.stage == RoomTransitionStage::TargetCanEnter);
        CHECK(position.next_effect == 0);
    }
}

TEST_CASE("Room lifecycle stages are atomic and cannot be skipped")
{
    const auto hall = id<RoomId>("hall");
    compiled::CompiledProjectInput input{
        .identity = {id<ProjectId>("hook-test"), "Hooks", "1.0", "", ""},
        .settings = {{compiled::ReferenceResolution{1920, 1080}, "#000000",
                      compiled::WorldRasterPolicy::Capped},
                     {{true, 1.0, 2.0}, {true, 1.0, 2.0}},
                     {},
                     {std::nullopt},
                     {false, true, "Start", "", std::nullopt}},
        .entrypoint = hall,
        .bootstrap_module = id<ScriptId>("bootstrap"),
        .save_contract = "sc2:00000000000000000000000000000000",
        .localization = {"en", "en", {{"en", std::nullopt, true}}, {{"en", {}}}},
        .properties = {flag_property()},
        .traits = {},
        .assets = {},
        .layouts = {},
        .scripts = {{id<ScriptId>("bootstrap"), compiled::InlineLuaSource{"return {}"}}},
        .characters = {},
        .rooms = {make_room(hall)},
        .interactables = {},
        .verbs = {},
        .interactions = {},
        .scenes = {},
        .dialogues = {},
        .maps = {},
    };
    auto project_result = CompiledProject::create(std::move(input));
    REQUIRE(project_result);
    auto project = std::move(project_result).value();
    auto state = make_state(project);
    FlowExecutor executor(project, state);

    REQUIRE(executor.advance_room_transition(RoomTransitionStage::BeforeEnter));
    CHECK_FALSE(executor.advance_room_transition(RoomTransitionStage::BeforeEnter, 1));
    REQUIRE(state.execution_fault());
    const auto& failed = std::get<RoomTransitionFrame>(state.flow_stack().back());
    CHECK(failed.position.next_effect == 0);
    REQUIRE(executor.discard_fault());
    CHECK(std::holds_alternative<EndedMode>(state.mode()));

    auto fresh_state = make_state(project);
    FlowExecutor fresh_executor(project, fresh_state);
    REQUIRE(fresh_executor.advance_room_transition(RoomTransitionStage::BeforeEnter));
    CHECK_FALSE(fresh_executor.advance_room_transition(RoomTransitionStage::AfterEnter));
    REQUIRE(fresh_state.execution_fault());
}

TEST_CASE("awaited Scene and Room finite operations register exact causal ownership")
{
    const auto opening = id<SceneId>("opening");
    const auto project = make_project(opening);
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    auto blocked = executor.block_top(FlowBlockerKind::Presentation);
    REQUIRE(blocked);
    const auto& presentation = std::get<PresentationFlowBlocker>(blocked.value());
    const PresentationFlowCompletion completion{presentation.owner, presentation.handle};

    PresentationCoordinator coordinator;
    SceneTransitionGroupOperation scene_operation{
        .common = {.id = PresentationOperationId::from_number(1),
                   .duration = std::chrono::milliseconds{250},
                   .skippable = true,
                   .clock = LayoutClockDomain::Gameplay,
                   .revisions = {PresentationSnapshotRevision::from_number(1),
                                 PresentationSnapshotRevision::from_number(2)}},
        .kind = compiled::TransitionKind::Fade,
        .color = std::string{"#000000"},
        .completion = completion,
    };
    auto accepted_scene = coordinator.accept(PresentationOperation{scene_operation});
    REQUIRE(accepted_scene);
    CHECK(accepted_scene.value().metadata.checkpoint_class == CheckpointClass::CausalBarrier);
    CHECK(std::get<PresentationFlowCompletion>(accepted_scene.value().metadata.completion) ==
          completion);

    RoomNavigationTransitionOperation room_operation{
        .common = {.id = PresentationOperationId::from_number(2),
                   .duration = std::chrono::milliseconds{300},
                   .skippable = false,
                   .clock = LayoutClockDomain::Gameplay,
                   .revisions = {PresentationSnapshotRevision::from_number(2),
                                 PresentationSnapshotRevision::from_number(3)}},
        .target = {.source_room = id<RoomId>("hall"), .target_room = id<RoomId>("garden")},
        .kind = compiled::TransitionKind::Dissolve,
        .color = std::nullopt,
        .completion = completion,
    };
    auto accepted_room = coordinator.accept(PresentationOperation{room_operation});
    REQUIRE(accepted_room);
    CHECK(accepted_room.value().metadata.checkpoint_class == CheckpointClass::CausalBarrier);
    CHECK(std::get<PresentationFlowCompletion>(accepted_room.value().metadata.completion) ==
          completion);
    CHECK(std::holds_alternative<WholeStageOperationTarget>(
        operation_target(lower_finite_operation(AuthoredPresentationOperation{room_operation}))));
}

TEST_CASE("detached Scene start failure preserves foreground Flow state")
{
    const auto opening = id<SceneId>("opening");
    const auto project = make_project(opening);
    auto state = make_state(project);
    FlowExecutor executor(project, state);

    auto blocked = executor.block_top(FlowBlockerKind::Input);
    REQUIRE(blocked);
    const auto foreground_id = flow_frame_id(state.flow_stack().back());
    const auto foreground_blocker = std::get<InputFlowBlocker>(blocked.value());

    auto missing_owner =
        executor.start_detached(id<SceneId>("nested"), compiled::DetachedSceneOwner::Flow, {});
    REQUIRE_FALSE(missing_owner);
    CHECK(missing_owner.error().front().code == "runtime.detached_owner_unavailable");

    auto missing_room = executor.start_detached(
        id<SceneId>("nested"), compiled::DetachedSceneOwner::ActiveRoom, {}, foreground_id);
    REQUIRE_FALSE(missing_room);
    CHECK(missing_room.error().front().code == "runtime.detached_owner_unavailable");

    auto missing_scene = executor.start_detached(
        id<SceneId>("missing"), compiled::DetachedSceneOwner::RuntimeSession, {}, foreground_id);
    REQUIRE_FALSE(missing_scene);
    CHECK(missing_scene.error().front().code == "execution.invalid_detached_start");

    CHECK(state.detached_flow_executions().empty());
    CHECK(std::holds_alternative<FlowMode>(state.mode()));
    REQUIRE(state.flow_stack().size() == 1);
    CHECK(flow_frame_id(state.flow_stack().back()) == foreground_id);
    REQUIRE(state.blocker());
    const auto* restored_blocker = std::get_if<InputFlowBlocker>(&*state.blocker());
    REQUIRE(restored_blocker != nullptr);
    CHECK(restored_blocker->owner == foreground_blocker.owner);
    CHECK(restored_blocker->handle == foreground_blocker.handle);
    CHECK_FALSE(state.execution_fault());
}

TEST_CASE("detached Flow fault and discard restore foreground context and isolate provenance")
{
    const auto opening = id<SceneId>("opening");
    const auto project = make_project(opening);
    auto state = make_state(project);
    FlowExecutor executor(project, state);

    auto blocked = executor.block_top(FlowBlockerKind::Input);
    REQUIRE(blocked);
    const auto foreground_id = flow_frame_id(state.flow_stack().back());
    const auto foreground_blocker = std::get<InputFlowBlocker>(blocked.value());

    REQUIRE(executor.start_detached(
        id<SceneId>("nested"), compiled::DetachedSceneOwner::RuntimeSession, {}, foreground_id));
    REQUIRE(state.detached_flow_executions().size() == 1);
    const auto detached_id =
        flow_frame_id(state.detached_flow_executions().front().context.flow_stack.back());

    auto summary = executor.run_detached_flows([&]() -> DetachedFlowStepResult {
        CHECK(flow_frame_id(state.flow_stack().back()) == detached_id);
        auto invalid_terminal =
            executor.apply_scene_terminal(compiled::CompleteGameSceneTerminal{});
        REQUIRE_FALSE(invalid_terminal);
        return {.diagnostics = std::move(invalid_terminal).error(), .failed = true};
    });

    REQUIRE_FALSE(summary.diagnostics.empty());
    CHECK(summary.diagnostics.front().code == "execution.detached_scene_invalid_terminal");
    CHECK(summary.state_changed);
    CHECK(state.detached_flow_executions().empty());
    CHECK_FALSE(state.execution_fault());
    CHECK(std::holds_alternative<FlowMode>(state.mode()));
    REQUIRE(state.flow_stack().size() == 1);
    CHECK(flow_frame_id(state.flow_stack().back()) == foreground_id);
    REQUIRE(state.blocker());
    const auto* restored_blocker = std::get_if<InputFlowBlocker>(&*state.blocker());
    REQUIRE(restored_blocker != nullptr);
    CHECK(restored_blocker->owner == foreground_blocker.owner);
    CHECK(restored_blocker->handle == foreground_blocker.handle);

    const auto provenance =
        std::ranges::find_if(state.execution_provenance(), [&](const ExecutionProvenance& entry) {
            return entry.frame == detached_id;
        });
    REQUIRE(provenance != state.execution_provenance().end());
    CHECK(provenance->relationship == ExecutionRelationship::Detached);
    CHECK(provenance->source == foreground_id);
    CHECK(provenance->state == ExecutionState::Failed);
}

TEST_CASE("detached Flow owner expiry, nested spawns, and discard_all_detached preserve foreground")
{
    const auto hall = id<RoomId>("hall");
    const auto garden = id<RoomId>("garden");
    const auto project = make_project(hall);
    auto state = make_state(project);
    FlowExecutor executor(project, state);
    finish_initial_room_transition(executor);

    REQUIRE(executor.start_transient(id<SceneId>("opening")));
    const auto foreground_id = flow_frame_id(state.flow_stack().back());

    REQUIRE(executor.start_detached(id<SceneId>("nested"), compiled::DetachedSceneOwner::Flow, {},
                                    foreground_id));
    REQUIRE(executor.start_detached(id<SceneId>("nested"), compiled::DetachedSceneOwner::ActiveRoom,
                                    {}, foreground_id));
    REQUIRE(executor.start_detached(
        id<SceneId>("nested"), compiled::DetachedSceneOwner::RuntimeSession, {}, foreground_id));
    REQUIRE(state.detached_flow_executions().size() == 3);

    const auto flow_owned_id =
        flow_frame_id(state.detached_flow_executions()[0].context.flow_stack.back());
    const auto room_owned_id =
        flow_frame_id(state.detached_flow_executions()[1].context.flow_stack.back());
    const auto session_owned_id =
        flow_frame_id(state.detached_flow_executions()[2].context.flow_stack.back());

    // Spawning a nested detached Scene during a step must execute cleanly in the same pass.
    std::vector<FlowFrameId> stepped_frames;
    bool spawned_nested = false;
    auto nested_summary = executor.run_detached_flows([&]() -> DetachedFlowStepResult {
        const auto current_id = flow_frame_id(state.flow_stack().back());
        stepped_frames.push_back(current_id);
        if (!spawned_nested && current_id == session_owned_id) {
            spawned_nested = true;
            auto started = executor.start_detached(id<SceneId>("nested"),
                                                   compiled::DetachedSceneOwner::RuntimeSession, {},
                                                   current_id);
            REQUIRE(started);
        }
        return {};
    });
    CHECK(nested_summary.diagnostics.empty());
    CHECK_FALSE(nested_summary.state_changed);
    CHECK(stepped_frames.size() == 4);
    REQUIRE(state.detached_flow_executions().size() == 4);
    CHECK(flow_frame_id(state.flow_stack().back()) == foreground_id);

    // Returning foreground to Room ends the Flow owner, and entering another Room ends ActiveRoom.
    REQUIRE(executor.return_from_scene(std::nullopt));
    REQUIRE(std::holds_alternative<RoomMode>(state.mode()));
    REQUIRE(state.commit_room_entry(project, garden));

    std::vector<FlowFrameId> surviving_frames;
    auto expiry_summary = executor.run_detached_flows([&]() -> DetachedFlowStepResult {
        surviving_frames.push_back(flow_frame_id(state.flow_stack().back()));
        return {};
    });
    CHECK(expiry_summary.diagnostics.empty());
    CHECK(expiry_summary.state_changed);
    CHECK(surviving_frames.size() == 2);
    REQUIRE(state.detached_flow_executions().size() == 2);
    CHECK(std::holds_alternative<RoomMode>(state.mode()));
    CHECK(std::get<RoomMode>(state.mode()).room == hall);

    const auto state_of = [&](const FlowFrameId& frame) {
        const auto it = std::ranges::find_if(
            state.execution_provenance(),
            [&](const ExecutionProvenance& entry) { return entry.frame == frame; });
        REQUIRE(it != state.execution_provenance().end());
        return it->state;
    };
    CHECK(state_of(flow_owned_id) == ExecutionState::Cancelled);
    CHECK(state_of(room_owned_id) == ExecutionState::Cancelled);
    CHECK(state_of(session_owned_id) == ExecutionState::Running);

    executor.discard_all_detached();
    CHECK(state.detached_flow_executions().empty());
    CHECK(state_of(session_owned_id) == ExecutionState::Cancelled);
    CHECK(std::holds_alternative<RoomMode>(state.mode()));
    CHECK(std::get<RoomMode>(state.mode()).room == hall);
}
