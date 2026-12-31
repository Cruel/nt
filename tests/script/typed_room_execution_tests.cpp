#include "../support/json_catch_string_makers.hpp"
#include <catch2/catch_test_macros.hpp>

#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/save_state.hpp"
#include "noveltea/core/save_state_codec.hpp"
#include "noveltea/presentation/runtime_presentation.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"
#include "noveltea/presentation/room_presentation.hpp"
#include "noveltea/script/script_runtime.hpp"
#include "noveltea/runtime/runtime_executor.hpp"
#include "fake_script_source.hpp"
#include "runtime_test_services.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>

#include <noveltea/core/json_access.hpp>
#include <catch2/generators/catch_generators.hpp>

namespace noveltea::script::test {
namespace {

using TypedExecutionKernel = runtime::RuntimeExecutor;

template<class Id> Id id(std::string value)
{
    auto result = Id::create(std::move(value));
    REQUIRE(result);
    return std::move(result).value();
}

jsoncons::json load_document(std::string_view filename)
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

core::CompiledProject decode_document(jsoncons::json document, std::string_view source)
{
    auto decoded = core::decode_compiled_project(document, std::string(source));
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message << " @ "
                                          << diagnostic.json_pointer);
    REQUIRE(decoded);
    return std::move(decoded).value();
}

jsoncons::json& room_document(jsoncons::json& document, std::string_view room)
{
    auto& rooms = document["definitions"]["rooms"];
    const auto found = std::find_if((rooms).array_range().begin(), (rooms).array_range().end(),
                                    [room](const jsoncons::json& value) {
                                        return noveltea::core::json_access::value_or(
                                                   value, "id", std::string{}) == room;
                                    });
    REQUIRE(found != (rooms).array_range().end());
    return *found;
}

struct RuntimeFixture {
    test_support::MemoryScriptSource sources;
    ScriptRuntime runtime;

    RuntimeFixture() { REQUIRE(runtime.initialize({&sources})); }
};

void install_room_scripts(RuntimeFixture& fixture, bool can_leave = true,
                          bool yielding_before_leave = false, bool failing_before_leave = false,
                          bool can_enter_hall = true)
{
    std::string before_leave;
    if (failing_before_leave) {
        before_leave = "error('before-leave failed')";
    } else if (yielding_before_leave) {
        before_leave = "noveltea.notify('before-leave-start'); coroutine.yield(); "
                       "noveltea.notify('before-leave-end')";
    }
    const std::string source = "function initialize_fixture() end\n"
                               "function can_leave_start() return " +
                               std::string(can_leave ? "true" : "false") +
                               " end\n"
                               "function can_enter_hall() return " +
                               std::string(can_enter_hall ? "true" : "false") +
                               " end\n"
                               "function after_enter_start() end\n"
                               "function before_leave_start() " +
                               before_leave +
                               " end\n"
                               "function hall_description() return 'Hall description.' end\n"
                               "function tower_open() return true end\n"
                               "function key_label() return 'Key' end";
    REQUIRE(fixture.runtime.execute(source, "room-test-setup"));
}

const core::RoomTransitionFrame& active_transition(const TypedExecutionKernel& kernel)
{
    REQUIRE_FALSE(kernel.state().flow_stack().empty());
    const auto* frame = std::get_if<core::RoomTransitionFrame>(&kernel.state().flow_stack().back());
    REQUIRE(frame != nullptr);
    return *frame;
}

void drive_to_room(TypedExecutionKernel& kernel, const core::RoomId& room,
                   std::string_view locale = "en")
{
    for (std::size_t iteration = 0; iteration < 64; ++iteration) {
        auto outcome = kernel.run_until_blocked(1, locale);
        if (std::holds_alternative<core::FlowPresentationBoundaryOutcome>(outcome)) {
            REQUIRE(kernel.pending_presentation_operation());
            kernel.commit_pending_presentation();
            continue;
        }
        if (const auto* blocked = std::get_if<core::FlowBlockedOutcome>(&outcome)) {
            if (const auto* script = std::get_if<core::ScriptFlowBlocker>(&blocked->blocker)) {
                auto resumed = kernel.resume_script(script->owner, script->handle);
                REQUIRE(resumed);
                REQUIRE(std::holds_alternative<ScriptInvocationCompleted>(resumed.value()));
            } else {
                const auto* presentation =
                    std::get_if<core::PresentationFlowBlocker>(&blocked->blocker);
                REQUIRE(presentation != nullptr);
                REQUIRE(kernel.pending_presentation_operation());
                kernel.commit_pending_presentation();
                REQUIRE(kernel.complete(presentation->owner, presentation->handle));
            }
            continue;
        }
        if (const auto* changed = std::get_if<core::FlowModeChangedOutcome>(&outcome)) {
            const auto* active = std::get_if<core::RoomMode>(&changed->mode);
            REQUIRE(active != nullptr);
            REQUIRE(active->room == room);
            return;
        }
        std::string fault_code;
        std::string fault_message;
        if (const auto* fault = std::get_if<core::FlowFaultOutcome>(&outcome);
            fault != nullptr && !fault->diagnostics.empty()) {
            fault_code = fault->diagnostics.front().code;
            fault_message = fault->diagnostics.front().message;
        }
        CAPTURE(fault_code, fault_message);
        REQUIRE_FALSE(std::holds_alternative<core::FlowFaultOutcome>(outcome));
    }
    FAIL("Room transition did not complete within the deterministic unit budget");
}

std::vector<std::string> notifications(const TypedExecutionKernel& kernel)
{
    std::vector<std::string> result;
    for (const auto& event : kernel.gateway().events()) {
        const auto* notification = std::get_if<runtime::NotificationEvent>(&event);
        if (notification != nullptr)
            result.push_back(notification->message);
    }
    return result;
}

const core::RuntimeValue&
property_value(const core::Result<core::PropertyLookupResult, core::Diagnostics>& result)
{
    REQUIRE(result);
    const auto* value = std::get_if<core::RuntimeValue>(&result.value());
    REQUIRE(value != nullptr);
    return *value;
}

} // namespace

TEST_CASE("typed Room entry commits visits presentation placements exits and transient inputs")
{
    RuntimeFixture fixture;
    install_room_scripts(fixture);
    auto project = decode_document(load_document("comprehensive.json"), "room-entry");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();

    drive_to_room(*kernel, id<core::RoomId>("start"));
    CHECK(kernel->state().room_visits(id<core::RoomId>("start")) == 1);
    REQUIRE(kernel->state().room_visit());
    CHECK(kernel->state().room_visit()->room == id<core::RoomId>("start"));
    CHECK_FALSE(kernel->state().room_visit()->source_room);
    CHECK_FALSE(kernel->state().room_visit()->entry_exit);
    CHECK(kernel->state().room_visit()->visit_index == 1);
    REQUIRE(kernel->refresh_room_presentation("en"));
    REQUIRE(kernel->room_presentation());
    core::StageOccurrences occurrences;
    core::StageProjectionTransaction stage_transaction{occurrences};
    REQUIRE(kernel->refresh_scene_stage_presentations("en"));
    auto presentation = core::PresentationProjector::prepare(
        project, kernel->world(), kernel->state(), &kernel->room_presentation()->presentation,
        &kernel->scene_stage_presentations(), &stage_transaction);
    REQUIRE(presentation);
    REQUIRE(stage_transaction.candidate);
    const auto& mounted = stage_transaction.candidate->snapshot().stages;
    REQUIRE(mounted.size() == 1);
    const auto background = std::ranges::find_if(mounted.front().nodes, [](const auto& node) {
        return node.key.address.terminal == std::vector{id<core::StageNodeId>("background")};
    });
    REQUIRE(background != mounted.front().nodes.end());
    const auto visual = std::ranges::find_if(background->attachments, [](const auto& attachment) {
        return std::holds_alternative<core::Visual>(attachment);
    });
    REQUIRE(visual != background->attachments.end());
    REQUIRE(std::get<core::Visual>(*visual).source);
    CHECK(*std::get<core::Visual>(*visual).source ==
          core::compiled::Visual{core::compiled::ImageVisual{id<core::AssetId>("image-main")}});
    const auto overlay = std::find_if(
        presentation.value().publication.layouts.begin(),
        presentation.value().publication.layouts.end(),
        [](const core::PresentationMountedLayout& layout) {
            const auto* key = std::get_if<core::RoomOverlayLayoutMountKey>(&layout.key);
            return key != nullptr && key->overlay == id<core::RoomOverlayId>("start-overlay");
        });
    REQUIRE(overlay != presentation.value().publication.layouts.end());
    CHECK(overlay->policy.visibility == core::LayoutVisibility::Visible);

    auto view = kernel->room_view("en");
    REQUIRE(view);
    CHECK(view.value().room == id<core::RoomId>("start"));
    CHECK(view.value().visits == 1);
    CHECK(view.value().description == "The starting room.");
    CHECK(view.value().description_markup == core::TextMarkup::ActiveText);
    REQUIRE(view.value().overlays.size() == 1);
    CHECK(view.value().overlays.front().layout == id<core::LayoutId>("hud-assets"));
    CHECK(view.value().overlays.front().visible);
    REQUIRE(view.value().placements.size() == 1);
    CHECK(view.value().placements.front().placement == id<core::RoomPlacementId>("key-placement"));
    CHECK(view.value().placements.front().label == "Key");
    CHECK(view.value().placements.front().layout == id<core::LayoutId>("hud-inline"));
    REQUIRE(view.value().placements.front().occupants.size() == 1);
    CHECK(std::holds_alternative<core::compiled::InteractableInteractionSubject>(
        view.value().placements.front().occupants.front().subject));
    CHECK(view.value().placements.front().occupants.front().enabled);
    CHECK(view.value().placements.front().occupants.front().visible);
    REQUIRE(view.value().exits.size() == 1);
    CHECK(view.value().exits.front().exit == id<core::RoomExitId>("north-exit"));
    CHECK(view.value().exits.front().target == id<core::RoomId>("hall"));
    CHECK(view.value().exits.front().enabled);
    auto runtime_ui = kernel->runtime_ui_view("en");
    REQUIRE(runtime_ui);
    CHECK(runtime_ui.value().mode == "room");
    REQUIRE(runtime_ui.value().room);
    CHECK(runtime_ui.value().room->room == view.value().room);
    CHECK(runtime_ui.value().room->description == view.value().description);
    CHECK_FALSE(runtime_ui.value().scene);
    CHECK_FALSE(runtime_ui.value().dialogue);
    CHECK_FALSE(runtime_ui.value().interaction);

    REQUIRE(kernel->start_transient(id<core::SceneId>("opening")));
    REQUIRE(std::holds_alternative<core::SceneFrame>(kernel->state().flow_stack().back()));
    REQUIRE(kernel->room_view("en"));
    REQUIRE(kernel->flow().return_from_flow());
    CHECK(std::get<core::RoomMode>(kernel->state().mode()).room == id<core::RoomId>("start"));

    REQUIRE(kernel->start_transient(id<core::DialogueId>("intro")));
    REQUIRE(std::holds_alternative<core::DialogueFrame>(kernel->state().flow_stack().back()));
    REQUIRE(kernel->flow().return_from_flow());
    CHECK(std::get<core::RoomMode>(kernel->state().mode()).room == id<core::RoomId>("start"));
}

TEST_CASE("Room navigation preparation resolves a complete target without mutating settled state")
{
    RuntimeFixture fixture;
    install_room_scripts(fixture);
    auto document = load_document("comprehensive.json");
    room_document(document, "start")["exits"][0]["transition"] = jsoncons::json::object(
        {{"kind", "dissolve"}, {"durationMs", 400}, {"color", nullptr}, {"skippable", true}});
    document["settings"]["roomNavigationTransition"] = jsoncons::json::object(
        {{"kind", "fade"}, {"durationMs", 150}, {"color", "#101010"}, {"skippable", false}});
    auto project = decode_document(std::move(document), "room-preparation");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();
    drive_to_room(*kernel, id<core::RoomId>("start"));

    const auto source_visit = *kernel->state().room_visit();
    const auto source_visits = kernel->state().room_visits(id<core::RoomId>("hall"));
    REQUIRE(kernel->navigate(id<core::RoomExitId>("north-exit")));
    const auto owner = active_transition(*kernel).frame_id;
    const auto source_position = active_transition(*kernel).position;
    core::RoomNavigationPreparationInput input{
        .owner = owner,
        .source_room = id<core::RoomId>("start"),
        .target_room = id<core::RoomId>("hall"),
        .selected_exit = core::compiled::RoomExitRef{id<core::RoomId>("start"),
                                                     id<core::RoomExitId>("north-exit")},
        .entry_cause = core::RoomEntryCause::NavigationAttempt,
        .source_context = source_visit,
        .explicit_transition =
            core::compiled::RoomNavigationTransition{core::compiled::TransitionKind::Fade, 250,
                                                     std::string{"#000000"}, false},
        .target_entry_sequence = kernel->state().room_entry_sequence() + 1,
        .target_visit_index = source_visits + 1,
    };
    auto prepared = core::prepare_room_navigation_target(
        project, kernel->world(), kernel->state(), input,
        [](const core::Condition&) { return core::Result<bool, core::Diagnostics>::success(true); },
        [](const core::TextSource&) {
            return core::Result<std::string, core::Diagnostics>::success("resolved");
        });
    REQUIRE(prepared);
    CHECK(prepared.value().transition.owner == owner);
    REQUIRE(prepared.value().transition.source_visit);
    CHECK(*prepared.value().transition.source_visit == source_visit);
    CHECK(prepared.value().transition.target_visit.room == id<core::RoomId>("hall"));
    CHECK(prepared.value().transition.target_visit.source_room == id<core::RoomId>("start"));
    CHECK(prepared.value().transition.target_visit.entry_exit == input.selected_exit);
    CHECK(prepared.value().resolution.presentation.visit ==
          prepared.value().transition.target_visit);
    CHECK(prepared.value().transition.policy.kind == core::compiled::TransitionKind::Fade);

    CHECK(std::holds_alternative<core::FlowMode>(kernel->state().mode()));
    CHECK(active_transition(*kernel).position == source_position);
    CHECK(*kernel->state().room_visit() == source_visit);
    CHECK(kernel->state().room_visits(id<core::RoomId>("hall")) == source_visits);

    input.explicit_transition.reset();
    auto exit_policy = core::prepare_room_navigation_target(
        project, kernel->world(), kernel->state(), input,
        [](const core::Condition&) { return core::Result<bool, core::Diagnostics>::success(true); },
        [](const core::TextSource&) {
            return core::Result<std::string, core::Diagnostics>::success("resolved");
        });
    REQUIRE(exit_policy);
    CHECK(exit_policy.value().transition.policy.kind == core::compiled::TransitionKind::Dissolve);
    CHECK(exit_policy.value().transition.policy.duration_ms == 400);

    input.selected_exit.reset();
    auto direct_entry = core::prepare_room_navigation_target(
        project, kernel->world(), kernel->state(), input,
        [](const core::Condition&) { return core::Result<bool, core::Diagnostics>::success(true); },
        [](const core::TextSource&) {
            return core::Result<std::string, core::Diagnostics>::success("resolved");
        });
    REQUIRE(direct_entry);
    CHECK_FALSE(direct_entry.value().transition.target_visit.entry_exit);
    CHECK(direct_entry.value().transition.policy.kind == core::compiled::TransitionKind::Fade);
    CHECK(direct_entry.value().transition.policy.duration_ms == 150);
    CHECK_FALSE(direct_entry.value().transition.policy.skippable);

    input.source_room.reset();
    input.entry_cause = core::RoomEntryCause::Entrypoint;
    auto entrypoint = core::prepare_room_navigation_target(
        project, kernel->world(), kernel->state(), input,
        [](const core::Condition&) { return core::Result<bool, core::Diagnostics>::success(true); },
        [](const core::TextSource&) {
            return core::Result<std::string, core::Diagnostics>::success("resolved");
        });
    REQUIRE(entrypoint);
    CHECK(entrypoint.value().transition.policy.kind == core::compiled::TransitionKind::Cut);
    CHECK(entrypoint.value().transition.policy.duration_ms == 0);

    input.source_room = id<core::RoomId>("missing-room");
    input.entry_cause = core::RoomEntryCause::DirectedRoomChange;
    auto invalid_source = core::prepare_room_navigation_target(
        project, kernel->world(), kernel->state(), input,
        [](const core::Condition&) { return core::Result<bool, core::Diagnostics>::success(true); },
        [](const core::TextSource&) {
            return core::Result<std::string, core::Diagnostics>::success("resolved");
        });
    REQUIRE_FALSE(invalid_source);
    CHECK(invalid_source.error().front().code == "room_navigation.missing_source");
    CHECK(active_transition(*kernel).position == source_position);
    CHECK(*kernel->state().room_visit() == source_visit);
    CHECK(kernel->state().room_visits(id<core::RoomId>("hall")) == source_visits);
}

TEST_CASE("Room resolution composes overlapping Character and Interactable occupancy synchronously")
{
    RuntimeFixture fixture;
    install_room_scripts(fixture);
    auto document = load_document("comprehensive.json");
    auto& stages = document["stages"];
    auto stage =
        std::find_if((stages).array_range().begin(), (stages).array_range().end(),
                     [](const auto& value) { return value["id"] == "room:start:default"; });
    REQUIRE(stage != (stages).array_range().end());
    (*stage)["cast"] = noveltea::core::json_access::parse(R"([
      {"id":"hero-cast","node":["key-placement"],"character":{"kind":"character","id":"hero"},
       "condition":{"kind":"always"}}
    ])")
                           .value();
    document["resources"]["scripts"].push_back(jsoncons::json::object(
        {{"id", "room-compose"},
         {"source",
          jsoncons::json::object({{"kind", "inline-lua"},
                                  {"source", "return { compose = function(context, presentation) "
                                             "assert(context.room == 'start'); local ok, err = "
                                             "presentation.set_interactable_visible('key', false); "
                                             "if not ok then error(err) end end }"}})}}));
    room_document(document, "start")["scriptHooks"].push_back(jsoncons::json::object(
        {{"hook", "resolve"},
         {"handler",
          jsoncons::json::object(
              {{"module", jsoncons::json::object({{"kind", "script"}, {"id", "room-compose"}})},
               {"export", "compose"}})}}));
    auto project = decode_document(std::move(document), "room-composition");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();
    drive_to_room(*kernel, id<core::RoomId>("start"));

    auto view = kernel->room_view("en");
    REQUIRE(view);
    REQUIRE(view.value().placements.size() == 1);
    REQUIRE(view.value().placements.front().occupants.size() == 1);
    CHECK(std::holds_alternative<core::compiled::InteractableInteractionSubject>(
        view.value().placements.front().occupants.front().subject));
    CHECK_FALSE(view.value().placements.front().occupants.front().visible);
    REQUIRE(kernel->refresh_room_presentation("en"));
    REQUIRE(kernel->room_presentation());
    auto owner = kernel->state().current_room_presentation_owner();
    REQUIRE(owner);
    auto cast =
        core::build_stage_cast_visuals(project, kernel->world(), kernel->state(), *owner,
                                       kernel->room_presentation()->presentation.stage_drafts);
    REQUIRE(cast);
    REQUIRE(cast.value().size() == 1);
    CHECK(cast.value().front().actor.character == id<core::CharacterId>("hero"));
    CHECK(cast.value().front().actor.visible);
    CHECK(cast.value().front().node == core::StageNodePath{id<core::StageNodeId>("key-placement")});
}

TEST_CASE("typed Room navigation preserves serialized atomic lifecycle order")
{
    RuntimeFixture fixture;
    install_room_scripts(fixture);
    auto document = load_document("comprehensive.json");
    document["resources"]["scripts"].push_back(jsoncons::json::object(
        {{"id", "ordered-room-hooks"},
         {"source",
          jsoncons::json::object({{"kind", "inline-lua"},
                                  {"source", "return { before_leave = function() "
                                             "noveltea.notify('before-leave-start'); "
                                             "noveltea.notify('before-leave-end') end }"}})}}));
    for (auto& hook : (room_document(document, "start")["scriptHooks"]).array_range()) {
        if (hook["hook"] == "before-leave")
            hook["handler"] = jsoncons::json::object(
                {{"module",
                  jsoncons::json::object({{"kind", "script"}, {"id", "ordered-room-hooks"}})},
                 {"export", "before_leave"}});
    }
    room_document(document, "start")["lifecycle"]["beforeLeave"] =
        jsoncons::json::array({jsoncons::json::object(
            {{"id", "before-leave-command"},
             {"kind", "set-global-property"},
             {"property", jsoncons::json::object({{"kind", "property"}, {"id", "count"}})},
             {"value", 10}})});
    room_document(document, "hall")["lifecycle"]["beforeEnter"] =
        jsoncons::json::array({jsoncons::json::object(
            {{"id", "before-enter-command"},
             {"kind", "set-global-property"},
             {"property", jsoncons::json::object({{"kind", "property"}, {"id", "count"}})},
             {"value", 20}})});
    room_document(document, "start")["lifecycle"]["afterLeave"] =
        jsoncons::json::array({jsoncons::json::object(
            {{"id", "after-leave-command"},
             {"kind", "set-global-property"},
             {"property", jsoncons::json::object({{"kind", "property"}, {"id", "count"}})},
             {"value", 30}})});
    room_document(document, "hall")["lifecycle"]["afterEnter"] =
        jsoncons::json::array({jsoncons::json::object(
            {{"id", "after-enter-command"},
             {"kind", "set-global-property"},
             {"property", jsoncons::json::object({{"kind", "property"}, {"id", "count"}})},
             {"value", 40}})});
    auto project = decode_document(std::move(document), "room-navigation");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();
    drive_to_room(*kernel, id<core::RoomId>("start"));

    REQUIRE(kernel->navigate(id<core::RoomExitId>("north-exit")));
    CHECK(active_transition(*kernel).position.stage == core::RoomTransitionStage::SourceCanLeave);
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(active_transition(*kernel).position.stage == core::RoomTransitionStage::ExitCondition);
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(active_transition(*kernel).position.stage == core::RoomTransitionStage::TargetCanEnter);
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(active_transition(*kernel).position.stage == core::RoomTransitionStage::BeforeLeave);

    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(active_transition(*kernel).position.stage == core::RoomTransitionStage::BeforeLeave);
    CHECK(active_transition(*kernel).position.next_effect == 1);
    CHECK(kernel->gateway().global_property(id<core::PropertyId>("count")).value() ==
          core::RuntimeValue{std::int64_t{10}});
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(active_transition(*kernel).position.stage == core::RoomTransitionStage::BeforeEnter);
    CHECK(active_transition(*kernel).position.next_effect == 0);
    CHECK_FALSE(active_transition(*kernel).position.awaiting_completion);
    CHECK(notifications(*kernel) ==
          std::vector<std::string>{"before-leave-start", "before-leave-end"});

    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(active_transition(*kernel).position.stage == core::RoomTransitionStage::BeforeEnter);
    CHECK(active_transition(*kernel).position.next_effect == 1);
    CHECK(kernel->gateway().global_property(id<core::PropertyId>("count")).value() ==
          core::RuntimeValue{std::int64_t{20}});
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(active_transition(*kernel).position.stage == core::RoomTransitionStage::CommitRoomSwitch);
    REQUIRE(std::holds_alternative<core::FlowPresentationBoundaryOutcome>(
        kernel->run_until_blocked(1, "en")));
    REQUIRE(kernel->pending_presentation_operation());
    kernel->commit_pending_presentation();
    CHECK(active_transition(*kernel).position.stage == core::RoomTransitionStage::AfterLeave);
    CHECK(kernel->state().room_visits(id<core::RoomId>("hall")) == 1);
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(active_transition(*kernel).position.stage == core::RoomTransitionStage::AfterLeave);
    CHECK(active_transition(*kernel).position.next_effect == 1);
    CHECK(kernel->gateway().global_property(id<core::PropertyId>("count")).value() ==
          core::RuntimeValue{std::int64_t{30}});
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(active_transition(*kernel).position.stage == core::RoomTransitionStage::AfterEnter);
    CHECK(kernel->gateway().global_property(id<core::PropertyId>("count")).value() ==
          core::RuntimeValue{std::int64_t{3}});
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(1, "en")));
    CHECK(active_transition(*kernel).position.stage == core::RoomTransitionStage::AfterEnter);
    CHECK(active_transition(*kernel).position.next_effect == 1);
    CHECK(kernel->gateway().global_property(id<core::PropertyId>("count")).value() ==
          core::RuntimeValue{std::int64_t{40}});
    REQUIRE(kernel->refresh_room_presentation("en"));
    REQUIRE(kernel->room_presentation());
    core::StageOccurrences occurrences;
    core::StageProjectionTransaction stage_transaction{occurrences};
    REQUIRE(kernel->refresh_scene_stage_presentations("en"));
    auto hall_presentation = core::PresentationProjector::prepare(
        project, kernel->world(), kernel->state(), &kernel->room_presentation()->presentation,
        &kernel->scene_stage_presentations(), &stage_transaction);
    REQUIRE(hall_presentation);
    REQUIRE(stage_transaction.candidate);
    const auto& mounted = stage_transaction.candidate->snapshot().stages;
    REQUIRE(mounted.size() == 1);
    const auto background = std::ranges::find_if(mounted.front().nodes, [](const auto& node) {
        return node.key.address.terminal == std::vector{id<core::StageNodeId>("background")};
    });
    REQUIRE(background != mounted.front().nodes.end());
    const auto visual = std::ranges::find_if(background->attachments, [](const auto& attachment) {
        return std::holds_alternative<core::Visual>(attachment);
    });
    REQUIRE(visual != background->attachments.end());
    REQUIRE(std::get<core::Visual>(*visual).source);
    CHECK(*std::get<core::Visual>(*visual).source ==
          core::compiled::Visual{core::compiled::ImageVisual{id<core::AssetId>("image-main")}});
    CHECK(std::get<core::Visual>(*visual).bounds == Rect{0, 0, 1920, 1080});
    CHECK(std::get<core::Visual>(*visual).source_uv == Rect{0, 0, 1, 1});

    drive_to_room(*kernel, id<core::RoomId>("hall"));
    CHECK(kernel->gateway().global_property(id<core::PropertyId>("count")).value() ==
          core::RuntimeValue{std::int64_t{40}});
    auto view = kernel->room_view("en");
    REQUIRE(view);
    CHECK(view.value().description == "Hall description.");
}

TEST_CASE("typed Room lifecycle rejection and failures preserve the room-switch boundary")
{
    SECTION("source canLeave rejection resumes the source without hooks")
    {
        RuntimeFixture fixture;
        install_room_scripts(fixture, false);
        auto project = decode_document(load_document("comprehensive.json"), "room-reject-source");
        auto created = test_support::create_execution_kernel(project, fixture.runtime);
        REQUIRE(created);
        auto kernel = std::move(created).value();
        drive_to_room(*kernel, id<core::RoomId>("start"));
        REQUIRE(kernel->navigate(id<core::RoomExitId>("north-exit")));
        const auto outcome = kernel->run_until_blocked(1, "en");
        REQUIRE(std::holds_alternative<core::FlowModeChangedOutcome>(outcome));
        CHECK(std::get<core::RoomMode>(kernel->state().mode()).room == id<core::RoomId>("start"));
        CHECK(kernel->state().room_visits(id<core::RoomId>("hall")) == 0);
        CHECK(notifications(*kernel).empty());
    }

    SECTION("rejection finalizes before a declarative child Scene starts")
    {
        RuntimeFixture fixture;
        install_room_scripts(fixture, false);
        auto document = load_document("comprehensive.json");
        room_document(document, "start")["lifecycle"]["onLeaveRejected"] =
            jsoncons::json::array({jsoncons::json::object(
                {{"id", "rejected-scene"},
                 {"kind", "call-scene"},
                 {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})}})});
        auto project = decode_document(std::move(document), "room-reject-child-scene");
        auto created = test_support::create_execution_kernel(project, fixture.runtime);
        REQUIRE(created);
        auto kernel = std::move(created).value();
        drive_to_room(*kernel, id<core::RoomId>("start"));
        const auto source_context = *kernel->state().room_visit();

        REQUIRE(kernel->navigate(id<core::RoomExitId>("north-exit")));
        REQUIRE(std::holds_alternative<core::FlowBudgetYieldOutcome>(
            kernel->run_until_blocked(1, "en")));
        const auto& rejected = active_transition(*kernel);
        CHECK(rejected.position.stage == core::RoomTransitionStage::RejectionProgram);
        CHECK(rejected.rejection_stage == core::RoomRejectionStage::SourceCanLeave);
        REQUIRE(kernel->state().room_visit());
        CHECK(*kernel->state().room_visit() == source_context);

        REQUIRE(std::holds_alternative<core::FlowBudgetYieldOutcome>(
            kernel->run_until_blocked(1, "en")));
        REQUIRE(kernel->state().flow_stack().size() >= 2);
        const auto& parent = std::get<core::RoomTransitionFrame>(
            kernel->state().flow_stack()[kernel->state().flow_stack().size() - 2]);
        CHECK(parent.position.stage == core::RoomTransitionStage::RejectionProgram);
        CHECK(parent.rejection_stage == core::RoomRejectionStage::SourceCanLeave);
        CHECK(std::holds_alternative<core::SceneFrame>(kernel->state().flow_stack().back()));
        REQUIRE(kernel->state().room_visit());
        CHECK(*kernel->state().room_visit() == source_context);
    }

    SECTION("selected exit rejection resumes the source")
    {
        RuntimeFixture fixture;
        install_room_scripts(fixture);
        auto project = decode_document(load_document("comprehensive.json"), "room-reject-exit");
        auto created = test_support::create_execution_kernel(project, fixture.runtime);
        REQUIRE(created);
        auto kernel = std::move(created).value();
        drive_to_room(*kernel, id<core::RoomId>("start"));
        REQUIRE(kernel->apply(core::SetGlobalProperty{id<core::PropertyId>("flag"), false}));
        REQUIRE(kernel->navigate(id<core::RoomExitId>("north-exit")));
        REQUIRE(std::holds_alternative<core::FlowBudgetYieldOutcome>(
            kernel->run_until_blocked(1, "en")));
        const auto outcome = kernel->run_until_blocked(1, "en");
        REQUIRE(std::holds_alternative<core::FlowModeChangedOutcome>(outcome));
        CHECK(std::get<core::RoomMode>(kernel->state().mode()).room == id<core::RoomId>("start"));
    }

    SECTION("target canEnter rejection resumes the source")
    {
        RuntimeFixture fixture;
        install_room_scripts(fixture, true, false, false, false);
        auto document = load_document("comprehensive.json");
        room_document(document, "hall")["lifecycle"]["canEnter"] =
            jsoncons::json::object({{"kind", "lua-predicate"}, {"source", "can_enter_hall()"}});
        auto project = decode_document(std::move(document), "room-reject-target");
        auto created = test_support::create_execution_kernel(project, fixture.runtime);
        REQUIRE(created);
        auto kernel = std::move(created).value();
        drive_to_room(*kernel, id<core::RoomId>("start"));
        REQUIRE(kernel->navigate(id<core::RoomExitId>("north-exit")));
        const auto outcome = kernel->run_until_blocked(3, "en");
        REQUIRE(std::holds_alternative<core::FlowModeChangedOutcome>(outcome));
        CHECK(std::get<core::RoomMode>(kernel->state().mode()).room == id<core::RoomId>("start"));
    }

    SECTION("initial target rejection faults because no source Room exists")
    {
        RuntimeFixture fixture;
        install_room_scripts(fixture, true, false, false, false);
        auto document = load_document("comprehensive.json");
        room_document(document, "start")["lifecycle"]["canEnter"] =
            jsoncons::json::object({{"kind", "lua-predicate"}, {"source", "can_enter_hall()"}});
        auto project = decode_document(std::move(document), "room-reject-initial");
        auto created = test_support::create_execution_kernel(project, fixture.runtime);
        REQUIRE(created);
        auto kernel = std::move(created).value();
        const auto outcome = kernel->run_until_blocked(1, "en");
        REQUIRE(std::holds_alternative<core::FlowFaultOutcome>(outcome));
        REQUIRE(kernel->flow().discard_fault());
        CHECK(std::holds_alternative<core::EndedMode>(kernel->state().mode()));
    }

    SECTION("hook failure rolls back the precommit state to the usable source")
    {
        RuntimeFixture fixture;
        install_room_scripts(fixture, true, false, true);
        auto project = decode_document(load_document("comprehensive.json"), "room-hook-failure");
        auto created = test_support::create_execution_kernel(project, fixture.runtime);
        REQUIRE(created);
        auto kernel = std::move(created).value();
        drive_to_room(*kernel, id<core::RoomId>("start"));
        REQUIRE_FALSE(kernel->navigate(id<core::RoomExitId>("missing")));
        CHECK(std::get<core::RoomMode>(kernel->state().mode()).room == id<core::RoomId>("start"));
        REQUIRE(kernel->navigate(id<core::RoomExitId>("north-exit")));
        REQUIRE(std::holds_alternative<core::FlowBudgetYieldOutcome>(
            kernel->run_until_blocked(3, "en")));
        const auto failed = kernel->run_until_blocked(1, "en");
        REQUIRE(std::holds_alternative<core::FlowFaultOutcome>(failed));
        CHECK(kernel->state().flow_stack().empty());
        CHECK_FALSE(kernel->state().execution_fault());
        CHECK(kernel->state().room_visits(id<core::RoomId>("hall")) == 0);
        CHECK(std::get<core::RoomMode>(kernel->state().mode()).room == id<core::RoomId>("start"));
    }

    SECTION("postcommit hook failure discards to the target Room")
    {
        RuntimeFixture fixture;
        install_room_scripts(fixture);
        auto document = load_document("comprehensive.json");
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "failing-after-enter"},
             {"source",
              jsoncons::json::object(
                  {{"kind", "inline-lua"},
                   {"source",
                    "return { after_enter = function() error('after-enter failed') end }"}})}}));
        room_document(document, "hall")["scriptHooks"].push_back(jsoncons::json::object(
            {{"hook", "after-enter"},
             {"handler", jsoncons::json::object(
                             {{"module", jsoncons::json::object(
                                             {{"kind", "script"}, {"id", "failing-after-enter"}})},
                              {"export", "after_enter"}})}}));
        auto project = decode_document(std::move(document), "room-postcommit-failure");
        auto created = test_support::create_execution_kernel(project, fixture.runtime);
        REQUIRE(created);
        auto kernel = std::move(created).value();
        drive_to_room(*kernel, id<core::RoomId>("start"));
        REQUIRE(kernel->navigate(id<core::RoomExitId>("north-exit")));
        const auto candidate = kernel->run_until_blocked(32, "en");
        REQUIRE(std::holds_alternative<core::FlowPresentationBoundaryOutcome>(candidate));
        REQUIRE(kernel->pending_presentation_operation());
        kernel->commit_pending_presentation();
        const auto failed = kernel->run_until_blocked(32, "en");
        REQUIRE(std::holds_alternative<core::FlowFaultOutcome>(failed));
        CHECK(active_transition(*kernel).position.stage == core::RoomTransitionStage::AfterEnter);
        CHECK(kernel->state().room_visits(id<core::RoomId>("hall")) == 1);
        REQUIRE(kernel->flow().discard_fault());
        CHECK(std::get<core::RoomMode>(kernel->state().mode()).room == id<core::RoomId>("hall"));
    }
}

TEST_CASE("Room self-loop navigation creates a distinct Active Room Context")
{
    RuntimeFixture fixture;
    install_room_scripts(fixture);
    auto document = load_document("comprehensive.json");
    room_document(document, "start")["exits"].push_back(jsoncons::json::object(
        {{"id", "self-loop"},
         {"condition", jsoncons::json::object({{"kind", "always"}})},
         {"direction", "custom"},
         {"label",
          jsoncons::json::object(
              {{"markup", "plain"},
               {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Stay"}})}})},
         {"target", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})},
         {"onRejected", jsoncons::json::array()},
         {"transition", nullptr}}));
    auto project = decode_document(std::move(document), "room-self-loop");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();
    drive_to_room(*kernel, id<core::RoomId>("start"));
    const auto before = *kernel->state().room_visit();

    REQUIRE(kernel->navigate(id<core::RoomExitId>("self-loop")));
    drive_to_room(*kernel, id<core::RoomId>("start"));
    REQUIRE(kernel->state().room_visit());
    const auto& after = *kernel->state().room_visit();
    CHECK(after.room == before.room);
    CHECK(after.source_room == id<core::RoomId>("start"));
    REQUIRE(after.entry_exit);
    CHECK(after.entry_exit->exit_id == id<core::RoomExitId>("self-loop"));
    CHECK(after.entry_cause == core::RoomEntryCause::NavigationAttempt);
    CHECK(after.entry_sequence == before.entry_sequence + 1);
    CHECK(after.visit_index == before.visit_index + 1);
    CHECK(kernel->state().room_entry_sequence() == after.entry_sequence);
}

TEST_CASE("Directed Room Change diagnoses false guards and remains authoritative")
{
    RuntimeFixture fixture;
    install_room_scripts(fixture, true, false, false, false);
    auto document = load_document("comprehensive.json");
    room_document(document, "hall")["lifecycle"]["canEnter"] =
        jsoncons::json::object({{"kind", "lua-predicate"}, {"source", "can_enter_hall()"}});
    auto project = decode_document(std::move(document), "directed-room-guard");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();
    drive_to_room(*kernel, id<core::RoomId>("start"));

    REQUIRE(kernel->start_transient(id<core::SceneId>("opening")));
    REQUIRE(kernel->flow().apply_target(core::FlowTarget{id<core::RoomId>("hall")}));
    drive_to_room(*kernel, id<core::RoomId>("hall"));
    auto diagnostics = kernel->take_room_presentation_diagnostics();
    REQUIRE_FALSE(diagnostics.empty());
    CHECK(std::any_of(diagnostics.begin(), diagnostics.end(), [](const core::Diagnostic& item) {
        return item.code == "execution.directed_room_guard_false" &&
               item.severity == core::ErrorSeverity::Warning;
    }));
    CHECK(std::get<core::RoomMode>(kernel->state().mode()).room == id<core::RoomId>("hall"));
}

TEST_CASE("Navigation rejection hook receives the failed stage and Active Room Context")
{
    RuntimeFixture fixture;
    install_room_scripts(fixture, false);
    auto document = load_document("comprehensive.json");
    document["resources"]["scripts"].push_back(jsoncons::json::object(
        {{"id", "room-rejection-hooks"},
         {"source",
          jsoncons::json::object(
              {{"kind", "inline-lua"},
               {"source", "return { reject_leave = function(context) "
                          "assert(context.origin == 'start'); assert(context.target == 'hall'); "
                          "assert(context.entry_cause == 'navigation-attempt'); "
                          "assert(context.rejection_stage == 'source-can-leave'); "
                          "assert(context.active_room_context.room == 'start'); "
                          "noveltea.notify('navigation-rejected') end }"}})}}));
    room_document(document, "start")["scriptHooks"].push_back(jsoncons::json::object(
        {{"hook", "reject-leave"},
         {"handler", jsoncons::json::object(
                         {{"module", jsoncons::json::object(
                                         {{"kind", "script"}, {"id", "room-rejection-hooks"}})},
                          {"export", "reject_leave"}})}}));
    auto project = decode_document(std::move(document), "room-rejection-context");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();
    drive_to_room(*kernel, id<core::RoomId>("start"));

    REQUIRE(kernel->navigate(id<core::RoomExitId>("north-exit")));
    const auto outcome = kernel->run_until_blocked(1, "en");
    REQUIRE(std::holds_alternative<core::FlowModeChangedOutcome>(outcome));
    CHECK(std::get<core::RoomMode>(kernel->state().mode()).room == id<core::RoomId>("start"));
    CHECK(notifications(*kernel) == std::vector<std::string>{"navigation-rejected"});
}

TEST_CASE("Room lifecycle Hook Registry handlers cannot yield")
{
    RuntimeFixture fixture;
    install_room_scripts(fixture);
    auto document = load_document("comprehensive.json");
    document["resources"]["scripts"].push_back(jsoncons::json::object(
        {{"id", "yielding-room-hooks"},
         {"source",
          jsoncons::json::object(
              {{"kind", "inline-lua"},
               {"source", "return { before_leave = function() coroutine.yield() end }"}})}}));
    for (auto& hook : (room_document(document, "start")["scriptHooks"]).array_range()) {
        if (hook["hook"] == "before-leave")
            hook["handler"] = jsoncons::json::object(
                {{"module",
                  jsoncons::json::object({{"kind", "script"}, {"id", "yielding-room-hooks"}})},
                 {"export", "before_leave"}});
    }
    auto project = decode_document(std::move(document), "room-yield-forbidden");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();
    drive_to_room(*kernel, id<core::RoomId>("start"));
    REQUIRE(kernel->navigate(id<core::RoomExitId>("north-exit")));
    REQUIRE(
        std::holds_alternative<core::FlowBudgetYieldOutcome>(kernel->run_until_blocked(3, "en")));
    const auto failed = kernel->run_until_blocked(1, "en");
    REQUIRE(std::holds_alternative<core::FlowFaultOutcome>(failed));
    CHECK(kernel->state().flow_stack().empty());
    CHECK_FALSE(kernel->state().execution_fault());
    CHECK(std::get<core::RoomMode>(kernel->state().mode()).room == id<core::RoomId>("start"));
}

TEST_CASE("typed Room flow targets run lifecycle and Trait-backed Properties have one resolver")
{
    RuntimeFixture fixture;
    install_room_scripts(fixture);
    auto document = load_document("comprehensive.json");
    room_document(document, "start")["properties"].push_back(
        jsoncons::json::object({{"id", "map"},
                                {"label", "Map"},
                                {"description", "Room map"},
                                {"type", "string"},
                                {"nullable", false},
                                {"enumValues", jsoncons::json::array()}}));
    document["properties"].push_back(jsoncons::json::object(
        {{"id", "map"},
         {"label", "Map"},
         {"description", "Room map"},
         {"type", "string"},
         {"nullable", false},
         {"enumValues", jsoncons::json::array()},
         {"owner", jsoncons::json::object(
                       {{"kind", "room"},
                        {"room", jsoncons::json::object({{"kind", "room"}, {"id", "tower"}})}})},
         {"scope", "identity"}}));
    document["traits"].push_back(jsoncons::json::object(
        {{"id", "mapped-room"},
         {"label", "Mapped Room"},
         {"description", "Provides the ordinary map Property."},
         {"ownerKinds", jsoncons::json::array({"room"})},
         {"properties",
          jsoncons::json::array({jsoncons::json::object({{"id", "map"},
                                                         {"label", "Map"},
                                                         {"description", "Room map"},
                                                         {"type", "string"},
                                                         {"nullable", false},
                                                         {"enumValues", jsoncons::json::array()},
                                                         {"defaultValue", "house"}})})}}));
    room_document(document, "start")["propertyAssignments"].push_back(
        jsoncons::json::object({{"propertyId", "map"}, {"value", "start-map"}}));
    room_document(document, "hall")["traits"].push_back("mapped-room");
    room_document(document, "tower")["traits"].push_back("mapped-room");
    room_document(document, "tower")["propertyAssignments"].push_back(
        jsoncons::json::object({{"propertyId", "map"}, {"value", "authored-tower"}}));
    auto project = decode_document(std::move(document), "room-traits");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();

    const auto map = id<core::PropertyId>("map");
    const core::PropertyOwnerRef start{id<core::RoomId>("start")};
    const core::PropertyOwnerRef hall{id<core::RoomId>("hall")};
    const core::PropertyOwnerRef tower{id<core::RoomId>("tower")};
    CHECK(property_value(kernel->gateway().property(hall, map)) ==
          core::RuntimeValue{std::string{"house"}});
    CHECK(property_value(kernel->gateway().property(tower, map)) ==
          core::RuntimeValue{std::string{"authored-tower"}});
    REQUIRE(kernel->gateway().set_property(start, map, std::string{"runtime-start"}));
    CHECK(property_value(kernel->gateway().property(start, map)) ==
          core::RuntimeValue{std::string{"runtime-start"}});
    CHECK(property_value(kernel->gateway().property(hall, map)) ==
          core::RuntimeValue{std::string{"house"}});
    CHECK(property_value(kernel->gateway().property(tower, map)) ==
          core::RuntimeValue{std::string{"authored-tower"}});
    REQUIRE(kernel->gateway().set_property(hall, map, std::string{"runtime-hall"}));
    CHECK(property_value(kernel->gateway().property(hall, map)) ==
          core::RuntimeValue{std::string{"runtime-hall"}});
    REQUIRE(kernel->gateway().unset_property(hall, map));
    CHECK(property_value(kernel->gateway().property(hall, map)) ==
          core::RuntimeValue{std::string{"house"}});

    drive_to_room(*kernel, id<core::RoomId>("start"));
    const auto start_sequence = kernel->state().room_entry_sequence();
    const auto start_context = *kernel->state().room_visit();

    REQUIRE(kernel->start_transient(id<core::SceneId>("opening")));
    REQUIRE(kernel->flow().apply_target(core::FlowTarget{id<core::RoomId>("start")}));
    CHECK(std::get<core::RoomMode>(kernel->state().mode()).room == id<core::RoomId>("start"));
    CHECK(kernel->state().room_entry_sequence() == start_sequence);
    CHECK(kernel->state().room_visits(id<core::RoomId>("start")) == 1);
    CHECK(*kernel->state().room_visit() == start_context);

    REQUIRE(kernel->start_transient(id<core::SceneId>("opening")));
    REQUIRE(kernel->flow().apply_target(core::FlowTarget{id<core::RoomId>("hall")}));
    const auto& transition = active_transition(*kernel);
    REQUIRE(transition.source_room);
    CHECK(*transition.source_room == id<core::RoomId>("start"));
    CHECK_FALSE(transition.selected_exit);
    CHECK(transition.kind == core::RoomTransitionKind::DirectedRoomChange);
    CHECK(transition.entry_cause == core::RoomEntryCause::DirectedRoomChange);
    REQUIRE(transition.source_context);
    CHECK(*transition.source_context == start_context);
    drive_to_room(*kernel, id<core::RoomId>("hall"));
    CHECK(kernel->state().room_visits(id<core::RoomId>("hall")) == 1);
    CHECK(kernel->state().room_entry_sequence() == start_sequence + 1);
    REQUIRE(kernel->state().room_visit());
    CHECK(kernel->state().room_visit()->entry_cause == core::RoomEntryCause::DirectedRoomChange);
    CHECK(kernel->state().room_visit()->source_room == id<core::RoomId>("start"));
    CHECK_FALSE(kernel->state().room_visit()->entry_exit);
}

TEST_CASE("Continuous Stage save restores durable overrides without running Room lifecycle",
          "[spatial][save][room]")
{
    RuntimeFixture fixture;
    install_room_scripts(fixture);
    auto document = load_document("comprehensive.json");
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"shared","space":"canvas-2d","continuity":"continuous","nodes":[
        {"id":"camera","camera":{"projection":"canvas-2d"}},
        {"id":"alternate","camera":{"projection":"canvas-2d"}},
        {"id":"object"}
      ],"outputs":[{"camera":{"compositionInstances":[],"terminal":["camera"]},
                    "target":{"kind":"viewport"}}]}
    ])")
                             .value();
    document["roomStageMounts"] = noveltea::core::json_access::parse(R"({
      "start":[{"slotId":"first","stage":{"kind":"stage","id":"shared"},"camera":"alternate"}],
      "hall":[{"slotId":"second","stage":{"kind":"stage","id":"shared"}}],
      "tower":[]
    })")
                                      .value();
    auto project = decode_document(std::move(document), "continuous-save");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();
    const auto start = id<core::RoomId>("start");
    const auto hall = id<core::RoomId>("hall");
    drive_to_room(*kernel, start);
    const auto stage = id<core::StageId>("shared");
    const core::StageNodeKey key{core::continuous_stage_mount_key(stage),
                                 {{}, {id<core::StageNodeId>("object")}}};
    const core::StageNodeKey camera{key.mount, {{}, {id<core::StageNodeId>("alternate")}}};
    const core::TransformOverride transform{.position = Vec3{12, 34, 0}};
    REQUIRE(kernel->state().set_stage_node_transform(project, key, transform));
    REQUIRE(kernel->state().set_stage_node_motion(project, key, std::nullopt,
                                                  core::DisabledStageNodeMotion{}));
    REQUIRE(kernel->state().set_stage_node_transform(project, camera, transform));
    core::StageOccurrences live;
    auto project_live = [&] {
        core::StageProjectionTransaction transaction{live};
        REQUIRE(kernel->refresh_room_presentation("en"));
        REQUIRE(core::PresentationProjector::prepare(project, kernel->world(), kernel->state(),
                                                     &kernel->room_presentation()->presentation,
                                                     nullptr, &transaction));
        REQUIRE(transaction.candidate);
        live = std::move(*transaction.candidate);
        kernel->state().adopt_inherited_stage_cameras(live.snapshot());
        REQUIRE(live.snapshot().outputs.size() == 1);
        CHECK(live.snapshot().outputs.front().camera == live.resolve(camera)->occurrence);
    };
    project_live();
    const auto retained = live.resolve(camera)->occurrence;
    REQUIRE(kernel->navigate(id<core::RoomExitId>("north-exit")));
    drive_to_room(*kernel, hall);
    project_live();
    CHECK(live.resolve(camera)->occurrence == retained);
    REQUIRE(kernel->state().stage_desired_state().at(key) == transform);
    const auto snapshot = core::make_save_state(project, kernel->state());
    REQUIRE(snapshot);
    const auto encoded = core::encode_save_state(project, snapshot.value());
    REQUIRE(encoded);
    const auto& rows = encoded.value()["presentation"]["stageNodes"];
    REQUIRE(rows.size() == 2);
    CHECK(rows[0]["owner"] == jsoncons::json(jsoncons::json::object(
                                  {{"kind", "continuous-stage"}, {"stage", "shared"}})));
    CHECK(rows[0]["slot"] == "continuous");
    CHECK(rows[1]["motion"]["idle"]["mode"] == "disabled");
    auto decoded = core::decode_save_state(project, encoded.value(), "continuous-save.json");
    REQUIRE(decoded);
    auto restored = core::FlowExecutor::restore_session(project, decoded.value());
    REQUIRE(restored);
    REQUIRE(std::holds_alternative<core::RoomMode>(restored.value().mode()));
    CHECK(std::get<core::RoomMode>(restored.value().mode()).room == hall);
    CHECK(restored.value().room_visit() == kernel->state().room_visit());
    CHECK(restored.value().room_entry_sequence() == kernel->state().room_entry_sequence());
    CHECK(restored.value().stage_desired_state().at(key) == transform);
    CHECK(restored.value().stage_desired_state().at(camera) == transform);
    CHECK(restored.value().stage_motion_state() == kernel->state().stage_motion_state());
    core::StageOccurrences before;
    REQUIRE(before.recompose(*project.spatial(), {{key.mount, stage}}));
    core::StageOccurrences after;
    REQUIRE(after.recompose(*project.spatial(), {{key.mount, stage}}));
    CHECK(after.resolve(key)->occurrence != before.resolve(key)->occurrence);
    auto room_draft = core::RoomLoweringDraftBuilder::prepare(
        project, *kernel->room_presentation(),
        core::build_room_presentation_visual_catalog(project, kernel->world(),
                                                     *kernel->room_presentation()));
    REQUIRE(room_draft);
    const auto restored_owner = restored.value().current_room_presentation_owner();
    REQUIRE(restored_owner);
    const core::RoomStageSource source{*restored_owner,
                                       hall,
                                       kernel->world().resolved_configuration(hall),
                                       room_draft.value(),
                                       kernel->room_presentation()->presentation.overlays,
                                       {},
                                       true,
                                       nullptr,
                                       nullptr,
                                       std::nullopt,
                                       {},
                                       &restored.value().stage_desired_state(),
                                       {},
                                       {},
                                       {},
                                       {},
                                       {},
                                       false,
                                       false,
                                       &restored.value().inherited_stage_cameras(),
                                       restored_owner->visit};
    auto restored_stages =
        core::RoomStageProjection::prepare(core::StageOccurrences{}, project, kernel->world(),
                                           kernel->state(), {source}, *project.spatial());
    REQUIRE(restored_stages);
    REQUIRE(restored_stages.value().snapshot().outputs.size() == 1);
    CHECK(restored_stages.value().snapshot().outputs.front().camera ==
          restored_stages.value().resolve(camera)->occurrence);
    CHECK(restored_stages.value().resolve(camera)->occurrence != retained);

    auto invalid = encoded.value();
    invalid["presentation"]["stageNodes"][0]["slot"] = "second";
    CHECK_FALSE(core::decode_save_state(project, invalid, "wrong-slot.json"));
    invalid = encoded.value();
    invalid["presentation"]["stageNodes"][0]["owner"]["stage"] = "not-mounted";
    CHECK_FALSE(core::decode_save_state(project, invalid, "wrong-owner.json"));
    invalid = encoded.value();
    invalid["presentation"]["stageNodes"][0]["address"]["terminal"] =
        jsoncons::json::array({"missing"});
    CHECK_FALSE(core::decode_save_state(project, invalid, "wrong-node.json"));
}

TEST_CASE("Stage resolve drafts precede Room composition and isolate staged Scenes",
          "[spatial][room][lighting]")
{
    RuntimeFixture fixture;
    install_room_scripts(fixture);
    auto document = load_document("comprehensive.json");
    document["stages"] = noveltea::core::json_access::parse(R"([
      {"id":"shared","space":"world-3d","continuity":"continuous","nodes":[
        {"id":"camera","camera":{"projection":"perspective-3d"}},
        {"id":"object","light":{"kind":"point","intensity":1}},
        {"id":"radio","audioSource":{"asset":{"kind":"asset","id":"hum"},"playback":"loop"}},
        {"id":"sparks","particleEmitter":{
          "processMaterial":{"material":{"kind":"material","id":"move"},
                             "parameters":[],"textures":[]},
          "drawMaterial":{"material":{"kind":"material","id":"spark"},
                          "parameters":[],"textures":[]}}},
        {"id":"avatar","model":{"asset":{"kind":"asset","id":"resolve-avatar"},"scene":0,
          "activeNodeCount":1,"ozzClipCount":0,"structureHash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","gaze":{"kind":"none"},
          "playbackCatalog":{"nodeCount":1,"writableNodes":[0],"clips":[],
                             "vrmExpressionKeys":["happy"]}}}
      ]},
      {"id":"twin","space":"canvas-2d","nodes":[
        {"id":"radio","audioSource":{"asset":{"kind":"asset","id":"hum"},"playback":"loop"}}
      ]}
    ])")
                             .value();
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "hum"},
                                {"kind", "audio"},
                                {"path", "assets/audio/hum.ogg"},
                                {"aliases", jsoncons::json::array()}}));
    document["resources"]["materialInterfaces"].push_back(
        noveltea::core::json_access::parse(
            R"({"id":"move","parameters":[],"role":"particle-process"})")
            .value());
    document["resources"]["materialInterfaces"].push_back(
        noveltea::core::json_access::parse(
            R"({"id":"spark","parameters":[],"role":"particle-draw"})")
            .value());
    document["resources"]["assets"].push_back(jsoncons::json::object(
        {{"id", "resolve-avatar"},
         {"kind", "model"},
         {"path", "assets/.prepared-models/resolve-avatar/model.ntpm"},
         {"aliases", jsoncons::json::array()},
         {"modelVrm",
          jsoncons::json::object({{"animationOnly", false}, {"hasBoneTracks", true}})}}));
    document["roomStageMounts"] = noveltea::core::json_access::parse(R"({
      "start":[{"slotId":"first","stage":{"kind":"stage","id":"shared"}},
               {"slotId":"extra","stage":{"kind":"stage","id":"twin"}}],
      "hall":[{"slotId":"second","stage":{"kind":"stage","id":"shared"}}],
      "tower":[]
    })")
                                      .value();
    document["resources"]["scripts"].push_back(jsoncons::json::object(
        {{"id", "stage-hooks"},
         {"source", jsoncons::json::object({{"kind", "inline-lua"}, {"source", R"lua(
            hooks.register('stage', 'resolve', 'shared', 'stage-hooks', 'resolve')
            hooks.register('room', 'resolve', 'start', 'stage-hooks', 'compose')
            return {
                resolve = function(ctx, draft)
                    local ok, err = Game.set_prop('count', 999)
                    assert(not ok, 'Stage resolve must not write gameplay')
                    assert(draft.set_node_position(ctx.slot, 'object', 10, 0, 0))
                    assert(draft:set_node_transform('object',
                        {scale={x=2,y=2,z=2}, rotation_deg={x=0,y=90,z=0}}))
                    assert(draft.set_node_transform(ctx.slot, 'camera', {position={x=0,y=0,z=7}}))
                    -- The aim reads this draft, including the Node that the line above moved.
                    assert(draft:set_node_transform('camera',
                        {position={x=10,y=0,z=7}, look_at={node='object', offset={x=0,y=0,z=1}}}))
                    for _, aim in ipairs({{}, 2, {world_point={x=1,y=2,z=3}, node='object'},
                            {world_point={x=1,y=2,z=3}, offset={x=0,y=1,z=0}}, {node='missing'},
                            {node='camera'}, {node=''}, {node='object/'}, {world_point={x=10,y=0,z=7}},
                            {world_point={x=1,y=2}}, {world_point={x=10,y=9,z=7}}, {node='object', roll=1},
                            {node='object', up={x=0,y=0,z=0}}}) do
                        local ok, err = draft:set_node_transform('camera', {look_at=aim})
                        assert(ok == false and type(err) == 'string')
                    end
                    assert(not draft:set_node_transform('camera',
                        {rotation_deg={x=0,y=0,z=0}, look_at={node='object'}}))
                    assert(not draft.set_node_transform('not-admitted', 'object', {scale={x=1,y=1,z=1}}))
                    for _, patch in ipairs({{}, {position={x=1,y=2}}, {position={1,2,3}},
                            {scale={x=1,y=1,z=1,w=1}}, {scale={x=0/0,y=1,z=1}}, {rotation={x=0,y=0,z=0}},
                            {position={x=1,y=2,z=3}, duration_ms=100}, {scale=2}, {await=true}}) do
                        local ok, err = draft:set_node_transform('object', patch)
                        assert(ok == false and type(err) == 'string')
                    end
                    assert(not draft:set_node_transform('object', {scale={x=1,y=1,z=1}}, {duration_ms=100}))
                    assert(not draft:set_node_transform('object'))
                    assert(not draft:set_node_transform('missing', {scale={x=1,y=1,z=1}}))
                    assert(draft:set_camera_lens('camera', {fov_deg=40}))
                    assert(draft.set_camera_lens(ctx.slot, 'camera', {fov_deg=35}))
                    for _, patch in ipairs({{}, {zoom=2}, {vertical_size=2}, {fov_deg=0}, {fov_deg=180},
                            {fov_deg=0/0}, {fov_deg='40'}, {fov_deg=40, duration_ms=100},
                            {fov_deg=40, zoom=1}, {await=true}, {owner='active-room'}}) do
                        local ok, err = draft:set_camera_lens('camera', patch)
                        assert(ok == false and type(err) == 'string')
                    end
                    assert(not draft:set_camera_lens('camera', {fov_deg=40}, {duration_ms=100}))
                    assert(not draft:set_camera_lens('camera'))
                    assert(not draft:set_camera_lens('object', {fov_deg=40}))
                    assert(draft.set_node_visible(ctx.slot, 'object', false))
                    assert(not draft.set_node_visible('not-admitted', 'object', true))
                    assert(draft:set_light('object', {intensity = 2}))
                    assert(not draft:set_light('object', {range = 0}))
                    assert(not draft:set_light('camera', {enabled = false}))
                    assert(draft:set_audio_playing('radio', false))
                    assert(draft.set_audio_loop_range(ctx.slot, 'radio', {startMs=100, endMs=200}))
                    assert(not draft:set_audio_playing('radio'))
                    assert(not draft.set_audio_playing(ctx.slot, 'radio'))
                    assert(not draft:set_audio_loop_range('radio'))
                    assert(not draft:set_audio_playing('radio', 1))
                    assert(not draft:set_audio_loop_range('radio', {startMs=2, endMs=1}))
                    assert(not draft:set_audio_playing('object', nil))
                    assert(not draft:set_audio_loop_range('object', nil))
                    assert(not draft.set_audio_playing('extra', 'radio', true))
                    assert(draft:set_particle_emitting('sparks', false))
                    assert(not draft:set_particle_emitting('sparks'))
                    assert(not draft.set_particle_emitting(ctx.slot, 'sparks'))
                    assert(not draft:set_particle_emitting('sparks', 1))
                    assert(not draft:set_particle_emitting('object', nil))
                    assert(draft:model_command('avatar', {action='set-gaze', gaze={kind='activeCamera'}}))
                    assert(draft:model_command('avatar', {action='set-expression', expression='happy',
                        expression_weight=0.25}))
                    assert(draft:model_command('avatar', {action='set-ik', ik={{
                        binding={limb='leftArm'}, target={kind='worldPoint',position={1,2,3}}}}}))
                    assert(not draft:model_command('avatar', {action='set-gaze', gaze={kind='pointer'}}))
                    assert(not draft:model_command('camera', {action='clear-gaze'}))
                    assert(not draft:model_command('avatar', {action='set-expression',
                        expression='unknown', expression_weight=1}))
                end,
                compose = function(ctx, draft)
                    assert(noveltea.stage_presentation.set_node_position('first', 'object', 20, 0, 0))
                    assert(noveltea.stage_presentation.set_node_transform('first', 'object',
                        {scale={x=3,y=3,z=3}}))
                    assert(not noveltea.stage_presentation.set_node_transform('radio',
                        {scale={x=4,y=4,z=4}}), 'two Stages match')
                    assert(noveltea.stage_presentation.set_camera_lens('first', 'camera', {fov_deg=25}))
                    assert(noveltea.stage_presentation.set_node_visible('first', 'object', true))
                    assert(draft:set_light('first', 'object', {intensity = 3}))
                    local audio = noveltea.stage_presentation
                    assert(not audio.set_audio_playing('radio', true), 'two Stages match')
                    assert(audio.set_audio_playing('extra', 'radio', false))
                    assert(audio.set_audio_playing('first', 'radio', true))
                    assert(audio.set_audio_loop_range('first', 'radio', 'full'))
                    -- Clearing the Room value shows the Stage value again.
                    assert(audio.set_audio_loop_range('first', 'radio', nil))
                    assert(audio.set_particle_emitting('first', 'sparks', true))
                    assert(audio.set_particle_emitting('first', 'sparks', nil))
                    assert(not audio.set_particle_emitting('first', 'object', false))
                    assert(draft:model_command('first', 'avatar', {action='set-expression',
                        expression='happy', expression_weight=0.75}))
                    assert(draft:model_command('first', 'avatar', {action='clear-ik'}))
                end
            }
        )lua"}})}}));
    document["bootstrapModule"] =
        jsoncons::json::object({{"kind", "script"}, {"id", "stage-hooks"}});
    for (auto& scene : (document["definitions"]["scenes"]).array_range())
        if (scene["id"] == "opening")
            scene["stage"] = jsoncons::json::object(
                {{"kind", "staged-room"},
                 {"room", jsoncons::json::object({{"kind", "room"}, {"id", "hall"}})}});
    auto inherited = (document["definitions"]["scenes"]).at(0);
    inherited["id"] = "inherited";
    inherited["stage"] = jsoncons::json::object({{"kind", "inherited"}});
    auto intruder = inherited;
    intruder["id"] = "intruder";
    intruder["program"]["events"] = noveltea::core::json_access::parse(R"([
      {"id":"mutate","timeline":{"trackId":"main","startMs":0,"durationMs":0},
       "completionDependencies":[],"instruction":{"id":"mutate","kind":"stage-motion",
       "mode":"ambient","action":"disable","entry":null,"enabled":false,"playbackRate":1,"track":null,
       "owner":"active-room","target":{"slotId":"first",
          "address":{"compositionInstances":[],"terminal":["object"]}}}}
    ])")
                                        .value();
    const bool transform_intrudes = GENERATE(false, true);
    if (transform_intrudes) {
        auto& cue = intruder["program"]["events"][0]["instruction"];
        const auto target = cue["target"];
        cue = noveltea::core::json_access::parse(R"({"id":"mutate","kind":"set-stage-transform",
          "owner":"active-room","set":{"position":[99,0,0]},"clear":[],"resetAll":false,
          "durationMs":100,"easing":"linear","clock":"gameplay","skippable":true,"await":false})")
                  .value();
        cue["target"] = target;
    }
    document["definitions"]["scenes"].push_back(std::move(inherited));
    document["definitions"]["scenes"].push_back(std::move(intruder));
    auto project = decode_document(std::move(document), "stage-resolve");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();
    drive_to_room(*kernel, id<core::RoomId>("start"));
    REQUIRE(kernel->refresh_room_presentation("en"));
    const auto stage = id<core::StageId>("shared");
    const auto address = core::StageNodeAddress{{}, {id<core::StageNodeId>("object")}};
    const core::StageNodeKey key{core::continuous_stage_mount_key(stage), address};
    core::StageOccurrences occurrences;
    auto project_stages = [&] {
        core::StageProjectionTransaction transaction{occurrences};
        REQUIRE(kernel->room_presentation());
        REQUIRE(kernel->refresh_scene_stage_presentations("en"));
        auto projected = core::PresentationProjector::prepare(
            project, kernel->world(), kernel->state(), &kernel->room_presentation()->presentation,
            &kernel->scene_stage_presentations(), &transaction);
        REQUIRE(projected);
        REQUIRE(transaction.candidate);
        occurrences = std::move(*transaction.candidate);
    };
    project_stages();
    REQUIRE(occurrences.resolve(key));
    const auto live = occurrences.resolve(key)->occurrence;
    CHECK(occurrences.resolve(key)->authored_transform.position.x == 20);
    // The Room layer applies after the Stage layer, and only for the channels that it names.
    CHECK(occurrences.resolve(key)->authored_transform.scale == Vec3{3, 3, 3});
    CHECK(occurrences.resolve(key)->authored_transform.rotation ==
          core::euler_yxz_degrees({0, 90, 0}));
    CHECK(occurrences.resolve(key)->visible);
    CHECK(std::get<core::Light>(occurrences.resolve(key)->attachments.front()).intensity == 3);
    CHECK(kernel->state().stage_light_state().empty());
    const core::StageNodeKey lens_key{key.mount, {{}, {id<core::StageNodeId>("camera")}}};
    const auto fov = [&](const core::StageNodeKey& camera) {
        REQUIRE(occurrences.resolve(camera));
        return core::camera_lens(
                   core::stage_camera(occurrences.resolve(camera)->attachments)->projection)
            .value;
    };
    CHECK(fov(lens_key) == 25);
    // The Stage hook aimed at [10,0,0] + turn90([0,0,2]) from [10,0,7]. The Room hook moved the
    // object later, which leaves the aim alone.
    const auto& aimed = occurrences.resolve(lens_key)->authored_transform;
    CHECK(aimed.position == Vec3{10, 0, 7});
    const auto aimed_axes = core::local_matrix({.rotation = aimed.rotation});
    REQUIRE(aimed_axes);
    const auto aimed_forward = core::transform_vector(*aimed_axes, {0, 0, -1});
    CHECK(std::abs(aimed_forward.x - 2 / std::sqrt(53.f)) < 1e-4f);
    CHECK(std::abs(aimed_forward.z + 7 / std::sqrt(53.f)) < 1e-4f);
    CHECK(kernel->state().stage_desired_state().empty());
    CHECK(kernel->state().stage_camera_lens_state().empty());
    REQUIRE(kernel->state().set_stage_camera_lens(
        project, lens_key, core::CameraLens{core::CameraLensKind::FovDeg, 70}));
    project_stages();
    CHECK(fov(lens_key) == 70);
    REQUIRE(kernel->state().set_stage_camera_lens(project, lens_key, std::nullopt));
    project_stages();
    CHECK(fov(lens_key) == 25);
    const core::StageNodeKey radio{key.mount, {{}, {id<core::StageNodeId>("radio")}}};
    const auto radio_source = [&] {
        REQUIRE(occurrences.resolve(radio));
        return *core::stage_audio_source(occurrences.resolve(radio)->attachments);
    };
    CHECK(radio_source().playing);
    CHECK((radio_source().loop_range ==
           core::compiled::AudioLoopOverride{core::compiled::AudioLoopRange{100, 200}}));
    CHECK(kernel->state().stage_audio_state().empty());
    // A saved override beats both hooks, and clearing it shows their value.
    REQUIRE(
        kernel->state().set_stage_node_audio(project, radio, core::StageAudioPlayingWrite{false}));
    project_stages();
    CHECK_FALSE(radio_source().playing);
    REQUIRE(kernel->state().set_stage_node_audio(project, radio, core::StageAudioPlayingWrite{}));
    project_stages();
    CHECK(radio_source().playing);
    const core::StageNodeKey avatar_key{key.mount, {{}, {id<core::StageNodeId>("avatar")}}};
    REQUIRE(occurrences.resolve(avatar_key));
    const auto& avatar =
        std::get<core::Model>(occurrences.resolve(avatar_key)->attachments.front());
    REQUIRE(avatar.gaze);
    CHECK(std::holds_alternative<core::ModelGazeActiveCamera>(avatar.gaze->target));
    CHECK(avatar.expression_weights.at("happy") == .75);
    CHECK(avatar.ik.empty());
    CHECK(kernel->state().model_playback_state().empty());
    REQUIRE(kernel->state().set_stage_node_transform(project, key, {.position = Vec3{30, 0, 0}}));
    project_stages();
    CHECK(occurrences.resolve(key)->occurrence == live);
    auto evaluated = core::evaluate_stage(occurrences.snapshot().stages.front(),
                                          occurrences.snapshot().desired, {}, {});
    REQUIRE(evaluated);
    const auto node =
        std::ranges::find(evaluated.value(), live, &core::EvaluatedStageNode::occurrence);
    REQUIRE(node != evaluated.value().end());
    CHECK(node->transform.local.position.x == 30);
    CHECK(kernel->gateway().global_property(id<core::PropertyId>("count")).value() !=
          core::RuntimeValue{std::int64_t{999}});

    const auto visit = kernel->state().room_visit();
    REQUIRE(kernel->start_transient(id<core::SceneId>("opening")));
    REQUIRE(kernel->flow().mark_scene_stage_initialized(id<core::SceneId>("opening")));
    const auto& scene = std::get<core::SceneFrame>(kernel->state().flow_stack().back());
    const core::StageNodeKey staged_key{{core::ScenePresentationOwner{scene.frame_id, scene.scene},
                                         id<core::StageMountSlotId>("second")},
                                        address};
    project_stages();
    REQUIRE(occurrences.resolve(staged_key));
    CHECK(occurrences.resolve(staged_key)->occurrence != live);
    CHECK(occurrences.resolve(staged_key)->authored_transform.position.x == 10);
    CHECK(occurrences.resolve(staged_key)->authored_transform.scale == Vec3{2, 2, 2});
    CHECK_FALSE(occurrences.resolve(staged_key)->visible);
    CHECK(fov({staged_key.mount, lens_key.address}) == 35);
    CHECK(std::get<core::Light>(occurrences.resolve(staged_key)->attachments.front()).intensity ==
          2);
    const core::StageNodeKey staged_avatar_key{staged_key.mount, avatar_key.address};
    REQUIRE(occurrences.resolve(staged_avatar_key));
    const auto& staged_avatar =
        std::get<core::Model>(occurrences.resolve(staged_avatar_key)->attachments.front());
    CHECK(staged_avatar.expression_weights.at("happy") == .25);
    REQUIRE(staged_avatar.ik.size() == 1);
    CHECK(kernel->state().model_playback_state().empty());
    CHECK(occurrences.resolve(key)->occurrence == live);
    CHECK(kernel->state().room_visit() == visit);
    CHECK(kernel->state().stage_desired_state().contains(key));
    REQUIRE(kernel->flow().apply_target(core::FlowTarget{id<core::RoomId>("start")}));
    project_stages();
    CHECK_FALSE(occurrences.resolve(staged_key));
    CHECK(occurrences.resolve(key)->occurrence == live);

    REQUIRE(kernel->start_transient(id<core::SceneId>("inherited")));
    REQUIRE(kernel->flow().mark_scene_stage_initialized(id<core::SceneId>("inherited")));
    const auto& inherited_frame = std::get<core::SceneFrame>(kernel->state().flow_stack().back());
    const core::StageNodeKey overlay_key{
        {core::ScenePresentationOwner{inherited_frame.frame_id, inherited_frame.scene},
         id<core::StageMountSlotId>("first")},
        address};
    REQUIRE(kernel->state().set_stage_node_transform(project, overlay_key,
                                                     {.position = Vec3{40, 0, 0}}));
    REQUIRE(kernel->state().set_stage_node_motion(project, overlay_key, std::nullopt,
                                                  core::DisabledStageNodeMotion{}));
    project_stages();
    CHECK(occurrences.resolve(key)->occurrence == live);
    CHECK(occurrences.snapshot().operation_aliases.at(overlay_key) == key);
    CHECK(occurrences.snapshot().desired.at(key).position == Vec3{40, 0, 0});
    CHECK(occurrences.snapshot().desired_motion.contains(key));
    CHECK(kernel->state().stage_desired_state().at(key).position == Vec3{30, 0, 0});
    REQUIRE(kernel->flow().apply_target(core::FlowTarget{id<core::RoomId>("start")}));
    project_stages();
    CHECK_FALSE(kernel->state().stage_desired_state().contains(overlay_key));
    CHECK_FALSE(kernel->state().stage_motion_state().contains(overlay_key));
    CHECK_FALSE(occurrences.snapshot().operation_aliases.contains(overlay_key));
    CHECK(occurrences.snapshot().desired.at(key).position == Vec3{30, 0, 0});
    CHECK_FALSE(occurrences.snapshot().desired_motion.contains(key));
    CHECK(occurrences.resolve(key)->occurrence == live);

    // An inherited child of a staged Scene inherits that invocation, not the
    // dormant gameplay Room, even when it explicitly names an active-room cue.
    REQUIRE(kernel->start_transient(id<core::SceneId>("opening")));
    REQUIRE(kernel->flow().mark_scene_stage_initialized(id<core::SceneId>("opening")));
    auto caller_position = std::get<core::SceneFrame>(kernel->state().flow_stack().back()).position;
    REQUIRE(kernel->flow().call_child(id<core::SceneId>("intruder"), caller_position));
    const auto failed = kernel->run_until_blocked(16, "en");
    const auto* fault = std::get_if<core::FlowFaultOutcome>(&failed);
    REQUIRE(fault);
    CHECK(std::ranges::any_of(fault->diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == "execution.scene_continuous_stage_isolated";
    }));
    CHECK(kernel->state().stage_desired_state().at(key).position == Vec3{30, 0, 0});
    CHECK_FALSE(kernel->state().stage_motion_state().contains(key));
}

} // namespace noveltea::script::test
