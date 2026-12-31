#include "../support/json_catch_string_makers.hpp"
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/save_state.hpp"
#include "noveltea/script/script_runtime.hpp"
#include "noveltea/runtime/runtime_executor.hpp"
#include "fake_script_source.hpp"
#include "runtime_test_services.hpp"

#include <fstream>
#include <chrono>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>

#include <noveltea/core/json_access.hpp>

namespace noveltea::script::test {
namespace {

using TypedExecutionKernel = runtime::RuntimeExecutor;

jsoncons::json load_fixture_document(std::string_view filename)
{
    std::ifstream input(std::string(NOVELTEA_SOURCE_DIR) +
                        "/editor/src/renderer/test/fixtures/compiled-project-golden/" +
                        std::string(filename));
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)),
                             std::istreambuf_iterator<char>());
    auto document = noveltea::core::json_access::parse(source).value();

    return document;
}

core::CompiledProject decode_fixture_document(jsoncons::json document, std::string_view filename)
{
    auto decoded = core::decode_compiled_project(document, std::string(filename));
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message << " @ "
                                          << diagnostic.json_pointer);
    REQUIRE(decoded);
    return std::move(decoded).value();
}

core::CompiledProject load_fixture(std::string_view filename)
{
    return decode_fixture_document(load_fixture_document(filename), filename);
}

struct RuntimeFixture {
    test_support::MemoryScriptSource sources;
    ScriptRuntime runtime;

    RuntimeFixture() { REQUIRE(runtime.initialize({&sources})); }
};

template<class Frame> bool has_root_frame(const TypedExecutionKernel& kernel)
{
    return kernel.state().flow_stack().size() == 1 &&
           std::holds_alternative<Frame>(kernel.state().flow_stack().front());
}

const core::SceneFrame& active_scene(const TypedExecutionKernel& kernel)
{
    REQUIRE_FALSE(kernel.state().flow_stack().empty());
    const auto* frame = std::get_if<core::SceneFrame>(&kernel.state().flow_stack().back());
    REQUIRE(frame != nullptr);
    return *frame;
}

core::FlowBlocker active_blocker(const TypedExecutionKernel& kernel)
{
    REQUIRE(kernel.state().blocker());
    return *kernel.state().blocker();
}

} // namespace

TEST_CASE("typed execution kernel composes Scene primitives Lua waits and host state")
{
    RuntimeFixture fixture;
    auto project = load_fixture("scene-program.json");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();

    REQUIRE(has_root_frame<core::SceneFrame>(*kernel));

    auto condition = kernel->evaluate(core::Always{});
    REQUIRE(condition);
    CHECK(condition.value());

    const auto count = core::PropertyId::create("count").value();
    auto assigned = kernel->apply(core::SetGlobalProperty{count, std::int64_t{9}});
    REQUIRE(assigned);
    CHECK(std::holds_alternative<core::WaitCompleted>(assigned.value()));
    CHECK(kernel->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{9}});

    const auto dynamic = core::PropertyId::create("runtime-dynamic").value();
    REQUIRE(kernel->gateway().set_global_property(dynamic, core::RuntimeValue{std::int64_t{4}}));
    auto dynamic_lookup = kernel->gateway().global_property_lookup(dynamic);
    REQUIRE(dynamic_lookup);
    CHECK(std::get<core::RuntimeValue>(dynamic_lookup.value()) ==
          core::RuntimeValue{std::int64_t{4}});
    REQUIRE(
        kernel->gateway().set_global_property(dynamic, core::RuntimeValue{std::string{"four"}}));
    CHECK(kernel->gateway().global_property(dynamic).value() ==
          core::RuntimeValue{std::string{"four"}});
    REQUIRE(kernel->gateway().unset_global_property(dynamic));
    dynamic_lookup = kernel->gateway().global_property_lookup(dynamic);
    REQUIRE(dynamic_lookup);
    CHECK(std::holds_alternative<core::MissingPropertyValue>(dynamic_lookup.value()));

    auto lua_condition = kernel->evaluate(core::LuaPredicate{"Game.prop('count') == 9"});
    REQUIRE(lua_condition);
    CHECK(lua_condition.value());

    auto text = kernel->resolve(
        core::LuaTextExpression{"local count = Game.prop('count')\nreturn 'count=' .. count"},
        "en");
    REQUIRE(text);
    CHECK(text.value() == "count=9");

    auto suspended =
        kernel->apply(core::RunLuaEffect{"Game.set_prop('count', 10); coroutine.yield(); "
                                         "noveltea.notify('resumed')"},
                      "kernel-suspension");
    REQUIRE(suspended);
    const auto* wait = std::get_if<ScriptInvocationSuspended>(&suspended.value());
    REQUIRE(wait != nullptr);
    CHECK(kernel->state().blocker().has_value());
    CHECK(kernel->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{10}});

    auto resumed = kernel->resume_script(wait->owner, wait->invocation);
    REQUIRE(resumed);
    CHECK(std::holds_alternative<ScriptInvocationCompleted>(resumed.value()));
    auto events = kernel->gateway().take_events();
    REQUIRE(events.size() == 1);
    CHECK(std::holds_alternative<runtime::NotificationEvent>(events.front()));
}

TEST_CASE("Scene gameplay effect batches commit atomically and preserve earlier commits")
{
    RuntimeFixture fixture;
    auto document = load_fixture_document("scene-program.json");
    auto& scenes = document["definitions"]["scenes"];
    auto opening = std::find_if((scenes).array_range().begin(), (scenes).array_range().end(),
                                [](const jsoncons::json& scene) {
                                    return noveltea::core::json_access::value_or(
                                               scene, "id", std::string("")) == "opening";
                                });
    REQUIRE(opening != (scenes).array_range().end());
    (*opening)["program"]["events"] = jsoncons::json::array(
        {jsoncons::json::object(
             {{"completionDependencies", jsoncons::json::array()},
              {"id", "first-commit"},
              {"instruction",
               jsoncons::json::object(
                   {{"id", "first-commit"},
                    {"kind", "gameplay-effect-batch"},
                    {"operations",
                     jsoncons::json::array({jsoncons::json::object(
                         {{"id", "branch"},
                          {"kind", "if"},
                          {"condition", jsoncons::json::object({{"kind", "always"}})},
                          {"then", jsoncons::json::array({jsoncons::json::object(
                                       {{"id", "set-count"},
                                        {"kind", "set-global-property"},
                                        {"property", jsoncons::json::object(
                                                         {{"id", "count"}, {"kind", "property"}})},
                                        {"value", 4}})})},
                          {"else", jsoncons::json::array()}})})}})},
              {"timeline",
               jsoncons::json::object({{"durationMs", 0}, {"startMs", 0}, {"trackId", "main"}})}}),
         jsoncons::json::object(
             {{"completionDependencies", jsoncons::json::array()},
              {"id", "atomic-failure"},
              {"instruction",
               jsoncons::json::object(
                   {{"id", "atomic-failure"},
                    {"kind", "gameplay-effect-batch"},
                    {"operations",
                     jsoncons::json::array(
                         {jsoncons::json::object(
                              {{"id", "set-count"},
                               {"kind", "set-global-property"},
                               {"property",
                                jsoncons::json::object({{"id", "count"}, {"kind", "property"}})},
                               {"value", 9}}),
                          jsoncons::json::object(
                              {{"id", "consume-key"},
                               {"kind", "consume-quantity"},
                               {"mode", "exact"},
                               {"source", jsoncons::json::object(
                                              {{"kind", "interactable"},
                                               {"interactable",
                                                jsoncons::json::object(
                                                    {{"id", "key"}, {"kind", "interactable"}})}})},
                               {"quantity", 2}})})}})},
              {"timeline", jsoncons::json::object(
                               {{"durationMs", 0}, {"startMs", 0}, {"trackId", "main"}})}})});
    (*opening)["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});

    auto project = decode_fixture_document(std::move(document), "scene-atomic-batch.json");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();

    const auto outcome = kernel->run_until_blocked(8, "en");
    CHECK(std::holds_alternative<core::FlowFaultOutcome>(outcome));
    const auto count = core::PropertyId::create("count").value();
    REQUIRE(kernel->gateway().global_property(count));
    CHECK(kernel->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{4}});
}

TEST_CASE("root Scene return preserves a committed directed Room change")
{
    RuntimeFixture fixture;
    auto document = load_fixture_document("comprehensive.json");
    auto& start = *std::find_if(
        (document["definitions"]["rooms"]).array_range().begin(),
        (document["definitions"]["rooms"]).array_range().end(), [](const jsoncons::json& room) {
            return noveltea::core::json_access::value_or(room, "id", std::string("")) == "start";
        });
    start["lifecycle"]["canLeave"] = jsoncons::json::object({
        {"kind", "global-property-comparison"},
        {"property", jsoncons::json::object({{"id", "count"}, {"kind", "property"}})},
        {"operator", "greater"},
        {"value", 999},
    });
    auto& hall = *std::find_if(
        (document["definitions"]["rooms"]).array_range().begin(),
        (document["definitions"]["rooms"]).array_range().end(), [](const jsoncons::json& room) {
            return noveltea::core::json_access::value_or(room, "id", std::string("")) == "hall";
        });
    hall["description"] = jsoncons::json::object(
        {{"markup", "plain"},
         {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Hall."}})}});
    for (auto& exit : (hall["exits"]).array_range())
        exit["condition"] = jsoncons::json::object({{"kind", "always"}});

    auto opening = std::find_if(
        (document["definitions"]["scenes"]).array_range().begin(),
        (document["definitions"]["scenes"]).array_range().end(), [](const jsoncons::json& scene) {
            return noveltea::core::json_access::value_or(scene, "id", std::string("")) == "opening";
        });
    REQUIRE(opening != (document["definitions"]["scenes"]).array_range().end());
    (*opening)["program"]["events"] = jsoncons::json::array({jsoncons::json::object(
        {{"completionDependencies", jsoncons::json::array()},
         {"id", "change-room"},
         {"instruction",
          jsoncons::json::object(
              {{"id", "change-room"},
               {"kind", "directed-room-change"},
               {"room", jsoncons::json::object({{"kind", "room"}, {"id", "hall"}})}})},
         {"timeline",
          jsoncons::json::object({{"durationMs", 0}, {"startMs", 0}, {"trackId", "main"}})}})});
    (*opening)["terminal"] = jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});

    auto project = decode_fixture_document(std::move(document), "scene-change-room-return.json");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();
    REQUIRE(kernel->flow().advance_room_transition(core::RoomTransitionStage::BeforeEnter));
    REQUIRE(kernel->flow().advance_room_transition(core::RoomTransitionStage::CommitRoomSwitch));
    REQUIRE(kernel->flow().advance_room_transition(core::RoomTransitionStage::AfterEnter));
    REQUIRE(kernel->flow().advance_room_transition(core::RoomTransitionStage::Complete));
    REQUIRE(kernel->flow().complete_room_transition());

    REQUIRE(kernel->start_transient(core::SceneId::create("opening").value()));
    bool settled = false;
    for (std::size_t iteration = 0; iteration < 64 && !settled; ++iteration) {
        auto outcome = kernel->run_until_blocked(1, "en");
        if (const auto* blocked = std::get_if<core::FlowBlockedOutcome>(&outcome)) {
            const auto* presentation =
                std::get_if<core::PresentationFlowBlocker>(&blocked->blocker);
            REQUIRE(presentation != nullptr);
            REQUIRE(kernel->pending_presentation_operation());
            kernel->commit_pending_presentation();
            REQUIRE(kernel->complete(presentation->owner, presentation->handle));
            continue;
        }
        std::string fault_code;
        std::string fault_message;
        if (const auto* fault = std::get_if<core::FlowFaultOutcome>(&outcome);
            fault != nullptr && !fault->diagnostics.empty()) {
            fault_code = fault->diagnostics.front().code;
            fault_message = fault->diagnostics.front().message;
        } else if (kernel->state().execution_fault() &&
                   !kernel->state().execution_fault()->empty()) {
            fault_code = kernel->state().execution_fault()->front().code;
            fault_message = kernel->state().execution_fault()->front().message;
        }
        CAPTURE(fault_code, fault_message);
        REQUIRE_FALSE(std::holds_alternative<core::FlowFaultOutcome>(outcome));
        settled = std::holds_alternative<core::FlowModeChangedOutcome>(outcome);
    }
    REQUIRE(settled);
    REQUIRE(std::holds_alternative<core::RoomMode>(kernel->state().mode()));
    CHECK(std::get<core::RoomMode>(kernel->state().mode()).room ==
          core::RoomId::create("hall").value());
}

TEST_CASE("typed execution kernel initializes each frame category from compiled fixtures")
{
    RuntimeFixture fixture;

    auto dialogue_project = load_fixture("dialogue-program.json");
    auto dialogue = test_support::create_execution_kernel(dialogue_project, fixture.runtime);
    REQUIRE(dialogue);
    CHECK(has_root_frame<core::DialogueFrame>(*dialogue.value()));
    dialogue.value().reset();

    auto room_project = load_fixture("comprehensive.json");
    auto room = test_support::create_execution_kernel(room_project, fixture.runtime);
    REQUIRE(room);
    CHECK(has_root_frame<core::RoomTransitionFrame>(*room.value()));
    room.value().reset();

    auto interaction_project = load_fixture("interaction-program.json");
    auto interaction = test_support::create_execution_kernel(interaction_project, fixture.runtime);
    REQUIRE(interaction);
    auto& kernel = *interaction.value();
    REQUIRE(kernel.flow().advance_room_transition(core::RoomTransitionStage::BeforeEnter));
    REQUIRE(kernel.flow().advance_room_transition(core::RoomTransitionStage::CommitRoomSwitch));
    REQUIRE(kernel.flow().advance_room_transition(core::RoomTransitionStage::AfterEnter));
    REQUIRE(kernel.flow().advance_room_transition(core::RoomTransitionStage::Complete));
    REQUIRE(kernel.flow().complete_room_transition());

    const auto interaction_id = core::InteractionId::create("actions").value();
    const auto rule_id = core::InteractionRuleId::create("any-context").value();
    const auto verb_id = core::VerbId::create("use").value();
    REQUIRE(kernel.flow().start_interaction(
        core::InteractionInvocationContext{
            verb_id,
            core::RoomId::create("start").value(),
            {{core::VerbSlotId::create("target").value(),
              core::compiled::InteractableInteractionSubject{
                  core::InteractableInstanceId::create("key").value()}}}},
        core::InteractionRuleProgramRef{interaction_id, rule_id}));
    CHECK(has_root_frame<core::InteractionFrame>(kernel));
}

TEST_CASE("flow admission accepts Features on runtime-created Interactable owners")
{
    RuntimeFixture fixture;
    auto project = load_fixture("interaction-program.json");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();
    REQUIRE(kernel->flow().advance_room_transition(core::RoomTransitionStage::BeforeEnter));
    REQUIRE(kernel->flow().advance_room_transition(core::RoomTransitionStage::CommitRoomSwitch));
    REQUIRE(kernel->flow().advance_room_transition(core::RoomTransitionStage::AfterEnter));
    REQUIRE(kernel->flow().advance_room_transition(core::RoomTransitionStage::Complete));
    REQUIRE(kernel->flow().complete_room_transition());

    auto created_instances = kernel->gateway().create_interactable_quantity(
        core::InteractableDefinitionId::create("key").value(), 1,
        core::compiled::UnplacedLocation{});
    REQUIRE(created_instances);
    REQUIRE(created_instances.value_if()->created.size() == 1);
    const auto instance = created_instances.value_if()->created.front();
    const auto subject = core::compiled::FeatureInteractionSubject{
        core::InteractableFeatureRef{instance, core::FeatureId::create("surface").value()}};
    REQUIRE(kernel->flow().start_interaction(
        core::InteractionInvocationContext{core::VerbId::create("use").value(),
                                           core::RoomId::create("start").value(),
                                           {{core::VerbSlotId::create("target").value(), subject}}},
        core::InteractionRuleProgramRef{core::InteractionId::create("actions").value(),
                                        core::InteractionRuleId::create("any-context").value()}));
    CHECK(has_root_frame<core::InteractionFrame>(*kernel));
}

TEST_CASE("save projection ignores internal runtime actions")
{
    RuntimeFixture fixture;
    auto project = load_fixture("scene-program.json");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();

    REQUIRE(core::make_save_state(project, kernel->state()));
    REQUIRE(kernel->gateway().request_notification("pending"));
    auto pending = core::make_save_state(project, kernel->state());
    REQUIRE(pending);
    CHECK(kernel->gateway().take_events().size() == 1);
    REQUIRE(core::make_save_state(project, kernel->state()));
}

TEST_CASE("typed execution kernel preserves exact blocker ownership and fail-stops errors")
{
    RuntimeFixture fixture;
    auto project = load_fixture("scene-program.json");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();

    auto duration = core::DurationWait::create(std::chrono::milliseconds{50});
    REQUIRE(duration);
    auto blocked = kernel->begin(duration.value());
    REQUIRE(blocked);
    const auto* wait = std::get_if<core::WaitBlocked>(&blocked.value());
    REQUIRE(wait != nullptr);
    const auto* duration_blocker = std::get_if<core::DurationFlowBlocker>(&wait->blocker);
    REQUIRE(duration_blocker != nullptr);
    const auto owner = duration_blocker->owner;
    const auto handle = duration_blocker->handle;

    REQUIRE(kernel->advance(owner, handle, std::chrono::milliseconds{50}));
    CHECK_FALSE(kernel->state().blocker().has_value());

    auto second_duration = core::DurationWait::create(std::chrono::milliseconds{20});
    REQUIRE(second_duration);
    auto second_blocked = kernel->begin(second_duration.value());
    REQUIRE(second_blocked);
    CHECK_FALSE(kernel->advance(owner, handle, std::chrono::milliseconds{10}));
    CHECK(kernel->state().blocker().has_value());
    const auto* second_wait = std::get_if<core::WaitBlocked>(&second_blocked.value());
    REQUIRE(second_wait != nullptr);
    const auto* second_blocker = std::get_if<core::DurationFlowBlocker>(&second_wait->blocker);
    REQUIRE(second_blocker != nullptr);
    REQUIRE(kernel->advance(second_blocker->owner, second_blocker->handle,
                            std::chrono::milliseconds{20}));

    auto bad_effect = kernel->apply(
        core::SetGlobalProperty{core::PropertyId::create("missing").value(), std::int64_t{1}});
    REQUIRE_FALSE(bad_effect);
    CHECK(std::holds_alternative<core::Diagnostics>(bad_effect.error()));

    auto bad_lua = kernel->evaluate(core::LuaPredicate{"coroutine.yield()"});
    REQUIRE_FALSE(bad_lua);
    const auto* script_error = std::get_if<ScriptError>(&bad_lua.error());
    REQUIRE(script_error != nullptr);
    CHECK(script_error->code == ScriptErrorCode::YieldForbidden);
}

TEST_CASE(
    "typed Scene execution covers live V1 instructions and stages one atomic transition group")
{
    RuntimeFixture fixture;
    REQUIRE(
        fixture.runtime.execute("function show_hero() return true end\n"
                                "function dynamic_line() return 'Dynamic line.' end\n"
                                "function run_scene_effect() coroutine.yield() end\n"
                                "function take_layout_branch() return false end\n"
                                "function can_transition() return true end\n"
                                "function prepare_transition() noveltea.notify('prepared') end\n"
                                "function transition_label() return 'Transition' end",
                                "scene-test-setup"));
    auto project = load_fixture("scene-program.json");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();

    auto first = kernel->run_until_blocked(3, "en");
    const auto* first_budget = std::get_if<core::FlowBudgetYieldOutcome>(&first);
    REQUIRE(first_budget != nullptr);
    CHECK(first_budget->executed_units == 3);
    auto view = kernel->scene_view();
    REQUIRE(view);
    REQUIRE(view.value().background);
    REQUIRE(view.value().actors.size() == 1);
    CHECK(view.value().actors.front().character == core::CharacterId::create("hero").value());
    CHECK_FALSE(view.value().actors.front().visible);
    CHECK(view.value().actors.front().presentation_complete);
    auto runtime_ui = kernel->runtime_ui_view("en");
    REQUIRE(runtime_ui);
    CHECK(runtime_ui.value().mode == "scene");
    REQUIRE(runtime_ui.value().scene);
    CHECK(runtime_ui.value().scene->scene == view.value().scene);
    REQUIRE(runtime_ui.value().scene->actors.size() == 1);
    CHECK(runtime_ui.value().scene->actors.front().character ==
          view.value().actors.front().character);
    CHECK_FALSE(runtime_ui.value().dialogue);
    CHECK_FALSE(runtime_ui.value().room);
    CHECK_FALSE(runtime_ui.value().interaction);

    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    REQUIRE(std::holds_alternative<core::DialogueFrame>(kernel->state().flow_stack().back()));
    REQUIRE(kernel->flow().return_from_flow());
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    REQUIRE(kernel->gateway().command_queue().size() == 1);
    auto autosave = kernel->gateway().command_queue().pop_front();
    REQUIRE(autosave.has_value());
    REQUIRE((autosave->payload).holds<runtime::RequestAutosaveCommand>());

    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(kernel->state().presented_text()->text == "Inline text.");
    CHECK(kernel->state().text_log().size() == 1);

    auto localized = kernel->run_until_blocked(1, "en");
    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(localized));
    auto localized_blocker = active_blocker(*kernel);
    CHECK(kernel->state().presented_text()->text == "Welcome.");
    const auto localized_owner = core::flow_blocker_owner(localized_blocker);
    const auto localized_handle = core::flow_blocker_handle(localized_blocker);
    REQUIRE(kernel->complete(localized_owner, localized_handle));
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(active_scene(*kernel).position.next_step ==
          core::SceneStepId::create("lua-text").value());

    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(kernel->run_until_blocked(1, "en")));
    auto lua_text_blocker = active_blocker(*kernel);
    REQUIRE(kernel->complete(core::flow_blocker_owner(lua_text_blocker),
                             core::flow_blocker_handle(lua_text_blocker)));
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(kernel->state().presented_text()->text == "Dynamic line.");

    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(kernel->run_until_blocked(1, "en")));
    auto audio_blocker = active_blocker(*kernel);
    CHECK(core::flow_blocker_kind(audio_blocker) == core::FlowBlockerKind::Audio);
    auto pending_audio = kernel->take_pending_audio_operations();
    REQUIRE(pending_audio.size() == 1);
    CHECK(pending_audio.front().asset == core::AssetId::create("audio-voice").value());
    CHECK(pending_audio.front().completion.has_value());
    CHECK(kernel->state().desired_audio().empty());
    REQUIRE(kernel->complete(core::flow_blocker_owner(audio_blocker),
                             core::flow_blocker_handle(audio_blocker)));
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(kernel->state().desired_audio().empty());

    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(kernel->gateway().global_property(core::PropertyId::create("flag").value()).value() ==
          core::RuntimeValue{true});

    auto script = kernel->run_until_blocked(1, "en");
    const auto* script_blocked = std::get_if<core::FlowBlockedOutcome>(&script);
    REQUIRE(script_blocked != nullptr);
    const auto* script_wait = std::get_if<core::ScriptFlowBlocker>(&script_blocked->blocker);
    REQUIRE(script_wait != nullptr);
    auto resumed = kernel->resume_script(script_wait->owner, script_wait->handle);
    REQUIRE(resumed);
    CHECK(std::holds_alternative<ScriptInvocationCompleted>(resumed.value()));
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));

    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(kernel->run_until_blocked(1, "en")));
    auto duration_blocker = active_blocker(*kernel);
    const auto* duration = std::get_if<core::DurationFlowBlocker>(&duration_blocker);
    REQUIRE(duration != nullptr);
    REQUIRE(kernel->advance(duration->owner, duration->handle, std::chrono::milliseconds{1500}));
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));

    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(kernel->run_until_blocked(1, "en")));
    auto input_blocker = active_blocker(*kernel);
    REQUIRE(kernel->cancel(core::flow_blocker_owner(input_blocker),
                           core::flow_blocker_handle(input_blocker)));
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));

    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(kernel->run_until_blocked(1, "en")));
    auto choice_blocker = active_blocker(*kernel);
    const auto* choice_input = std::get_if<core::InputFlowBlocker>(&choice_blocker);
    REQUIRE(choice_input != nullptr);
    auto choice_view = kernel->scene_view();
    REQUIRE(choice_view);
    REQUIRE(choice_view.value().choice);
    CHECK(choice_view.value().choice->options.size() == 2);
    CHECK_FALSE(kernel->choose_scene_option(choice_input->owner, choice_input->handle,
                                            core::SceneChoiceOptionId::create("missing").value()));
    REQUIRE(kernel->state().blocker());
    REQUIRE(
        kernel->choose_scene_option(choice_input->owner, choice_input->handle,
                                    core::SceneChoiceOptionId::create("layout-option").value()));
    CHECK_FALSE(kernel->state().blocker());
    CHECK_FALSE(
        kernel->choose_scene_option(choice_input->owner, choice_input->handle,
                                    core::SceneChoiceOptionId::create("layout-option").value()));

    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(kernel->gateway().global_property(core::PropertyId::create("ratio").value()).value() ==
          core::RuntimeValue{0.75});
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    REQUIRE(kernel->state().mounted_layouts().size() == 1);
    CHECK(kernel->state().mounted_layouts().front().layout ==
          core::LayoutId::create("hud-assets").value());

    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    REQUIRE(kernel->state().postprocess_effects().size() == 1);
    CHECK(kernel->state().postprocess_effects().front().instance ==
          core::PostprocessEffectInstanceId::create("scene-grade").value());
    CHECK(kernel->state().material_parameters().empty());
    REQUIRE(kernel->state().postprocess_effects().front().material_parameters.size() == 1);
    const auto& authored_tint =
        kernel->state().postprocess_effects().front().material_parameters.front();
    CHECK(authored_tint.name == "u_tint");
    const auto* literal =
        std::get_if<core::compiled::MaterialApplicationLiteralSource>(&authored_tint.source);
    REQUIRE(literal != nullptr);
    CHECK(std::get<core::compiled::MaterialColorValue>(literal->value) ==
          core::compiled::MaterialColorValue{0.4, 0.4, 0.4, 1.0});

    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(kernel->state().material_parameters().empty());

    auto material_transition = kernel->run_until_blocked(1, "en");
    const auto* material_blocked = std::get_if<core::FlowBlockedOutcome>(&material_transition);
    REQUIRE(material_blocked != nullptr);
    const auto* material_presentation =
        std::get_if<core::PresentationFlowBlocker>(&material_blocked->blocker);
    REQUIRE(material_presentation != nullptr);
    REQUIRE(kernel->pending_presentation_operation());
    const auto* pending_material = std::get_if<runtime::PendingMaterialParameterOperation>(
        &*kernel->pending_presentation_operation());
    REQUIRE(pending_material != nullptr);
    CHECK(std::get<core::compiled::MaterialColorValue>(pending_material->source_value) ==
          core::compiled::MaterialColorValue{0.4, 0.4, 0.4, 1.0});
    CHECK(std::get<core::compiled::MaterialColorValue>(pending_material->target_value) ==
          core::compiled::MaterialColorValue{0.75, 0.75, 0.75, 1.0});
    CHECK(pending_material->duration == std::chrono::milliseconds{350});
    CHECK(pending_material->clock == core::MaterialClockPolicy::UnscaledPresentation);
    CHECK(pending_material->easing == core::PresentationEasing::EaseInOut);
    const auto target_parameter =
        std::ranges::find_if(kernel->state().material_parameters(),
                             [](const auto& parameter) { return parameter.parameter == "u_tint"; });
    REQUIRE(target_parameter != kernel->state().material_parameters().end());
    REQUIRE(target_parameter->value);
    CHECK(std::get<core::compiled::MaterialColorValue>(*target_parameter->value) ==
          core::compiled::MaterialColorValue{0.75, 0.75, 0.75, 1.0});

    kernel->commit_pending_presentation();
    REQUIRE(kernel->complete(material_presentation->owner, material_presentation->handle));
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(active_scene(*kernel).position.next_step ==
          core::SceneStepId::create("postprocess-remove").value());
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(kernel->state().postprocess_effects().empty());
    CHECK(std::ranges::none_of(kernel->state().material_parameters(), [](const auto& parameter) {
        return std::holds_alternative<core::PostprocessMaterialOccurrence>(parameter.occurrence);
    }));

    auto transition = kernel->run_until_blocked(1, "en");
    const auto* transition_blocked = std::get_if<core::FlowBlockedOutcome>(&transition);
    REQUIRE(transition_blocked != nullptr);
    const auto* presentation =
        std::get_if<core::PresentationFlowBlocker>(&transition_blocked->blocker);
    REQUIRE(presentation != nullptr);
    REQUIRE(kernel->pending_presentation_operation());
    CHECK(std::holds_alternative<runtime::PendingSceneTransitionGroupOperation>(
        *kernel->pending_presentation_operation()));
    CHECK(active_scene(*kernel).position.next_step ==
          core::SceneStepId::create("transition").value());
    REQUIRE_FALSE(kernel->state().background_overrides().empty());
    CHECK(kernel->state().background_overrides().back().background.color == "#0f172a");

    kernel->commit_pending_presentation();
    REQUIRE(kernel->complete(presentation->owner, presentation->handle));
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
}

TEST_CASE("Scene Actor cues apply sparse Expression weights", "[character]")
{
    RuntimeFixture fixture;
    auto document = load_fixture_document("scene-program.json");
    auto& characters = document["definitions"]["characters"];
    auto rival = characters[0];
    rival["id"] = "rival";
    characters.push_back(std::move(rival));
    auto& events = document["definitions"]["scenes"][1]["program"]["events"];
    const auto actor_event = events[1];
    const auto transition_event = events[events.size() - 1];
    REQUIRE(actor_event["instruction"]["kind"] == "actor-cue");
    REQUIRE(transition_event["instruction"]["kind"] == "transition-group");
    struct Step {
        const char* character;
        bool selects_expression;
        std::optional<double> weight;
        double expected;
    };
    const std::vector<Step> steps{
        {"hero", true, 0.4, 0.4},   {"hero", false, std::nullopt, 0.4},
        {"hero", false, 0.2, 0.2},  {"hero", true, std::nullopt, 1.0},
        {"hero", false, 0.3, 0.3},  {"rival", false, std::nullopt, 1.0},
        {"rival", false, 0.0, 0.0},
    };
    const bool grouped = GENERATE(false, true);
    events = jsoncons::json::array();
    for (std::size_t index = 0; index < steps.size(); ++index) {
        const auto& step = steps[index];
        auto cue = actor_event["instruction"];
        cue.erase("condition");
        cue["character"]["id"] = step.character;
        cue["expressionId"] =
            step.selects_expression ? jsoncons::json("neutral") : jsoncons::json::null();
        if (step.weight)
            cue["weight"] = *step.weight;
        const auto name = "step-" + std::to_string(index);
        auto event = grouped ? transition_event : actor_event;
        event["id"] = name;
        if (grouped) {
            for (const auto* key :
                 {"durationMs", "owner", "skippable", "transition", "waitForCompletion"})
                cue.erase(key);
            cue["id"] = "actor";
            event["instruction"]["children"] = jsoncons::json::array({std::move(cue)});
        } else {
            event["instruction"] = std::move(cue);
        }
        event["instruction"]["id"] = name;
        events.push_back(std::move(event));
    }
    // A Scene Actor slot is only valid for Characters that a plain Actor cue names.
    for (const auto* character : {"hero", "rival"}) {
        auto event = actor_event;
        event["id"] = std::string("declare-") + character;
        event["instruction"]["id"] = event["id"];
        event["instruction"]["character"]["id"] = character;
        events.push_back(std::move(event));
    }
    auto invalid = document;
    auto& instruction = invalid["definitions"]["scenes"][1]["program"]["events"][0]["instruction"];
    (grouped ? instruction["children"][0] : instruction)["weight"] = 1.5;
    CHECK_FALSE(core::decode_compiled_project(invalid, "invalid-expression-weight.json"));

    const auto project = decode_fixture_document(std::move(document), "weighted-actor-cues.json");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();
    // The first budgeted instruction enters the Scene.
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    for (std::size_t index = 0; index < steps.size(); ++index) {
        CAPTURE(index, grouped);
        const auto outcome = kernel->run_until_blocked(1, "en");
        // A transition group publishes its target when the presentation commits. One that changes
        // nothing completes at once.
        if (const auto* blocked = std::get_if<core::FlowBlockedOutcome>(&outcome)) {
            const auto* presentation =
                std::get_if<core::PresentationFlowBlocker>(&blocked->blocker);
            REQUIRE(presentation);
            kernel->commit_pending_presentation();
            REQUIRE(kernel->complete(presentation->owner, presentation->handle));
            REQUIRE(std::holds_alternative<core::FlowBudgetYieldOutcome>(
                kernel->run_until_blocked(1, "en")));
        } else {
            REQUIRE(std::holds_alternative<core::FlowBudgetYieldOutcome>(outcome));
        }
        REQUIRE_FALSE(kernel->state().actors().empty());
        CHECK(kernel->state().actors().front().expression_weight == steps[index].expected);
        CHECK(kernel->state().actors().front().character.text() == steps[index].character);
    }
}

TEST_CASE("typed Scene failures preserve the stable cursor and stale resumes do not mutate state")
{
    RuntimeFixture fixture;
    REQUIRE(fixture.runtime.execute("function show_hero() error('actor condition failed') end",
                                    "scene-failure-setup"));
    auto project = load_fixture("scene-program.json");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    const auto before = active_scene(*kernel).position.next_step;
    auto failed = kernel->run_until_blocked(1, "en");
    REQUIRE(std::holds_alternative<core::FlowFaultOutcome>(failed));
    CHECK(active_scene(*kernel).position.next_step == before);
    CHECK(kernel->state().execution_fault());
}

} // namespace noveltea::script::test
