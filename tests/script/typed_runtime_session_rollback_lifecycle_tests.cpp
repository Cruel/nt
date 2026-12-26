#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/json_access.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "runtime_test_services.hpp"

#include <catch2/generators/catch_generators.hpp>

namespace noveltea::script::test {
using namespace runtime_session_fixture;

TEST_CASE("typed runtime session dispatches lifecycle debug mutation save and replacement requests")
{
    Fixture fixture;
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    CHECK(started.disposition == runtime::RuntimeInputDisposition::Handled);
    CHECK(has_output_kind(started, DispatchArtifactKind::Publication));

    const auto count = make_id<core::PropertyIdTag>("count");
    auto changed = dispatch_settled(
        *fixture.session,
        core::RuntimeInputMessage{core::SetVariableDebugInput{count, std::int64_t{7}}});
    CHECK(changed.disposition == runtime::RuntimeInputDisposition::Handled);
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});

    const auto slot = core::TypedSaveSlotId::manual(4);
    auto saved =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::SaveRuntimeInput{slot}});
    REQUIRE(saved.diagnostics.empty());
    auto save_outcomes = fixture.session->take_checkpoint_save_outcomes();
    REQUIRE(save_outcomes.size() == 1);
    CHECK(std::holds_alternative<core::CheckpointWriteSucceeded>(save_outcomes.front()));
    const auto saved_bytes = fixture.saves.read_slot(slot).value();
    const auto retained_before_load = *fixture.session->checkpoint_service().latest_checkpoint();
    fixture.presentation.terminations.clear();
    (void)fixture.session->dispatch(
        core::RuntimeInputMessage{core::SetVariableDebugInput{count, std::int64_t{9}}});
    const auto retained_before_failed_load =
        *fixture.session->checkpoint_service().latest_checkpoint();
    CHECK(retained_before_failed_load.revision.number() ==
          retained_before_load.revision.number() + 1);

    const auto corrupt_slot = core::TypedSaveSlotId::manual(5);
    REQUIRE(fixture.saves.write_slot(corrupt_slot, "{corrupt"));
    auto failed_load_request =
        fixture.session->dispatch(core::RuntimeInputMessage{core::LoadRuntimeInput{corrupt_slot}});
    REQUIRE(failed_load_request.diagnostics.empty());
    REQUIRE(failed_load_request.session_replacement_request);
    const auto* corrupt_request =
        failed_load_request.session_replacement_request->get_if<core::LoadRuntimeInput>();
    REQUIRE(corrupt_request);
    CHECK(corrupt_request->slot == corrupt_slot);
    auto rejected_candidate = runtime::RuntimeSession::restore(
        fixture.project, fixture.script_port, test_support::presentation_model(),
        fixture.presentation, fixture.saves, corrupt_slot, "en", fixture.runtime_budget);
    REQUIRE_FALSE(rejected_candidate);
    CHECK(fixture.presentation.terminations.empty());
    CHECK(*fixture.session->checkpoint_service().latest_checkpoint() ==
          retained_before_failed_load);
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});

    auto load_request =
        fixture.session->dispatch(core::RuntimeInputMessage{core::LoadRuntimeInput{slot}});
    REQUIRE(load_request.diagnostics.empty());
    REQUIRE(load_request.session_replacement_request);
    const auto* requested_load =
        load_request.session_replacement_request->get_if<core::LoadRuntimeInput>();
    REQUIRE(requested_load);
    CHECK(requested_load->slot == slot);
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});

    commit_load_candidate(fixture, slot);
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
    REQUIRE(fixture.session->checkpoint_service().latest_checkpoint());
    CHECK(fixture.session->checkpoint_service().latest_checkpoint()->encoded_save == saved_bytes);
    CHECK(fixture.session->checkpoint_service().latest_checkpoint()->revision.number() == 1);
    CHECK(fixture.session->checkpoint_service().generations() == core::CheckpointGenerationState{});
}

TEST_CASE("rollback captures dialogue waits once and hydrates a private timeline", "[rollback]")
{
    Fixture fixture("dialogue-program.json", {}, [](jsoncons::json& document) {
        for (auto& dialogue : document["definitions"]["dialogues"].array_range()) {
            if (dialogue["id"] == "intro") {
                auto& second = dialogue["program"]["blocks"][0]["segments"][1];
                second["condition"] = jsoncons::json::object({{"kind", "always"}});
                second["effects"] = jsoncons::json::array();
            }
        }
    });
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    const auto& history = fixture.session->checkpoint_service().rollback_history();
    REQUIRE(history.find(1));
    CHECK(history.backward_depth() == 0);
    const auto bytes = history.retained_bytes();
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{std::chrono::seconds{2}})
                .diagnostics.empty());
    CHECK(history.retained_bytes() == bytes);
    CHECK_FALSE(history.find(2));
    REQUIRE(dispatch_settled(*fixture.session, core::ContinueInput{}).diagnostics.empty());
    REQUIRE(history.find(2));
    REQUIRE(history.backward_target(1));
    CHECK(history.backward_target(1)->id == 1);

    ScriptRuntime candidate_runtime;
    REQUIRE(candidate_runtime.initialize({&fixture.sources}));
    prepare_project_scripts(candidate_runtime, fixture.project);
    RecordingScriptPort candidate_scripts{candidate_runtime};
    FakePresentationRuntime candidate_presentation;
    candidate_scripts.fail_next_ready = true;
    auto rejected = fixture.session->prepare_rollback_candidate(
        1, candidate_scripts, candidate_presentation, fixture.saves);
    REQUIRE_FALSE(rejected);
    CHECK(history.backward_depth() == 1);
    CHECK(history.forward_depth() == 0);

    ScriptRuntime admitted_runtime;
    REQUIRE(admitted_runtime.initialize({&fixture.sources}));
    prepare_project_scripts(admitted_runtime, fixture.project);
    RecordingScriptPort admitted_scripts{admitted_runtime};
    auto restored = fixture.session->prepare_rollback_candidate(
        1, admitted_scripts, candidate_presentation, fixture.saves);
    REQUIRE(restored);
    REQUIRE(restored.value()->publish_initial_state().diagnostics.empty());
    const auto& candidate_history = restored.value()->checkpoint_service().rollback_history();
    CHECK(candidate_history.backward_depth() == 0);
    REQUIRE(candidate_history.forward_target(1));
    CHECK(candidate_history.forward_target(1)->id == 2);
    REQUIRE(dispatch_settled(*restored.value(), core::ContinueInput{}).diagnostics.empty());
    CHECK(candidate_history.forward_depth() == 0);
    CHECK_FALSE(candidate_history.find(2));
    CHECK(candidate_history.find(3));
    CHECK(history.find(2));
}

TEST_CASE("disabled rollback does not disable the quicksave slot", "[rollback]")
{
    Fixture fixture("dialogue-program.json", {}, [](jsoncons::json& document) {
        document["settings"]["rollback"] = jsoncons::json::object({{"enabled", false}});
    });
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    const auto& history = fixture.session->checkpoint_service().rollback_history();
    CHECK_FALSE(history.find(1));
    REQUIRE(fixture.session->dispatch(core::SaveRuntimeInput{core::TypedSaveSlotId::quicksave()})
                .diagnostics.empty());
    REQUIRE(fixture.saves.has_slot(core::TypedSaveSlotId::quicksave()).value());
    commit_load_candidate(fixture, core::TypedSaveSlotId::quicksave());
    CHECK_FALSE(fixture.session->checkpoint_service().rollback_history().find(1));
}

TEST_CASE("Oversized rollback checkpoints warn without disturbing the retained save", "[rollback]")
{
    Fixture fixture("dialogue-program.json", {}, [](jsoncons::json& document) {
        document["settings"]["rollback"] = jsoncons::json::object({{"memoryBudgetBytes", 1}});
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.accepted());
    REQUIRE(started.publication);
    CHECK(std::ranges::any_of(started.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == "rollback.checkpoint_budget_exceeded" &&
               diagnostic.severity == core::ErrorSeverity::Warning;
    }));
    CHECK(fixture.session->checkpoint_service().rollback_history().retained_bytes() == 0);
    REQUIRE(fixture.session->checkpoint_service().latest_checkpoint());
    REQUIRE(fixture.session->dispatch(core::SaveRuntimeInput{core::TypedSaveSlotId::quicksave()})
                .accepted());
    CHECK(fixture.saves.has_slot(core::TypedSaveSlotId::quicksave()).value());
}

TEST_CASE("Text Log repeated Scene visits jump exactly and never reuse evicted or divergent IDs",
          "[rollback]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        document["settings"]["rollback"] = jsoncons::json::object({{"maxSteps", 1}});
        document["unlocks"] =
            jsoncons::json::object({{"ending", jsoncons::json::object({{"kind", "ending"}})}});
        document["profileProperties"] = noveltea::core::json_access::parse(R"json({
            "count":{"type":"integer","nullable":false,"hasDefault":true,"defaultValue":0}
        })json")
                                            .value();
        auto& opening = document["definitions"]["scenes"][1];
        auto text = jsoncons::json(jsoncons::json::object(
            {{"id", "repeat"},
             {"kind", "show-text"},
             {"text",
              jsoncons::json::object(
                  {{"markup", "plain"},
                   {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Repeat"}})}})},
             {"speaker", nullptr},
             {"autosaveSafePoint", false},
             {"wait", "input"}}));
        auto branch = jsoncons::json(jsoncons::json::object(
            {{"id", "loop"},
             {"kind", "conditional-branch"},
             {"branches", jsoncons::json::array({jsoncons::json::object(
                              {{"id", "again"},
                               {"condition", jsoncons::json::object({{"kind", "always"}})},
                               {"targetInstructionId", "repeat"}})})},
             {"fallbackInstructionId", "repeat"}}));
        auto progression = jsoncons::json(jsoncons::json::object(
            {{"id", "progression"},
             {"kind", "run-lua"},
             {"autosaveSafePoint", false},
             {"mayYield", false},
             {"source", "assert(Game.profile.set('count', Game.profile.get('count') + 1)); "
                        "assert(Game.profile.unlock('ending'))"}}));
        opening["program"]["events"] =
            scene_events(jsoncons::json::array({text, progression, branch}));
        document["flowPrediction"] = nullptr;
    });
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    REQUIRE(dispatch_settled(*fixture.session, core::ContinueInput{}).diagnostics.empty());
    const auto third = dispatch_settled(*fixture.session, core::ContinueInput{});
    REQUIRE(third.diagnostics.empty());
    REQUIRE(third.publication);
    const auto count = core::ProfilePropertyId::create("count").value();
    const auto ending = core::UnlockId::create("ending").value();
    const auto profile = fixture.session->profile_state();
    CHECK(profile.properties().at(count) == core::PersistableValue{std::int64_t{2}});
    CHECK(profile.unlocked().contains(ending));
    const auto& log = third.publication->gameplay_ui.text_log;
    REQUIRE(log.entries.size() == 3);
    CHECK(log.entries[0].text == log.entries[1].text);
    CHECK(log.entries[0].occurrence_id == 1);
    CHECK(log.entries[1].occurrence_id == 2);
    CHECK(log.entries[2].occurrence_id == 3);
    CHECK(log.jumpable_occurrences == std::vector<std::uint64_t>{2});
    CHECK(log.can_rollback);
    CHECK_FALSE(log.can_rollforward);
    CHECK_FALSE(fixture.session->rollback_target(core::TextLogJumpInput{1}));
    CHECK_FALSE(fixture.session->rollback_target(core::TextLogJumpInput{3}));
    const auto* target = fixture.session->rollback_target(core::TextLogJumpInput{2});
    REQUIRE(target);
    CHECK(target->id == 2);
    ScriptRuntime candidate_runtime;
    REQUIRE(candidate_runtime.initialize({&fixture.sources}));
    prepare_project_scripts(candidate_runtime, fixture.project);
    RecordingScriptPort candidate_scripts{candidate_runtime};
    FakePresentationRuntime candidate_presentation;
    auto candidate = fixture.session->prepare_rollback_candidate(
        target->id, candidate_scripts, candidate_presentation, fixture.saves);
    REQUIRE(candidate);
    CHECK(candidate.value()->profile_state() == profile);
    const auto initial = candidate.value()->publish_initial_state();
    REQUIRE(initial.diagnostics.empty());
    REQUIRE(initial.publication);
    const auto& restored = initial.publication->gameplay_ui.text_log;
    REQUIRE(restored.entries.size() == 2);
    CHECK(restored.entries.back().occurrence_id == 2);
    CHECK(restored.can_rollforward);
    REQUIRE(candidate.value()->rollback_target(core::RollforwardInput{100}));
    CHECK(candidate.value()->rollback_target(core::RollforwardInput{100})->id == 3);
    const auto diverged = dispatch_settled(*candidate.value(), core::ContinueInput{});
    REQUIRE(diverged.diagnostics.empty());
    REQUIRE(diverged.publication);
    CHECK(diverged.publication->gameplay_ui.text_log.entries.back().occurrence_id == 4);
    CHECK_FALSE(diverged.publication->gameplay_ui.text_log.can_rollforward);
    CHECK(candidate.value()->profile_state().properties().at(count) ==
          core::PersistableValue{std::int64_t{3}});
    CHECK(candidate.value()->profile_state().unlocked().contains(ending));
    CHECK_FALSE(candidate.value()->checkpoint_service().rollback_history().find(3));
    CHECK(fixture.session->checkpoint_service().rollback_history().find(3));
}

TEST_CASE("Gameplay Lua rollback barrier clears history at the next settled wait", "[rollback]")
{
    Fixture fixture("dialogue-program.json", {}, [](jsoncons::json& document) {
        for (auto& dialogue : document["definitions"]["dialogues"].array_range()) {
            if (dialogue["id"] != "intro")
                continue;
            auto& segments = dialogue["program"]["blocks"][0]["segments"];
            segments[0]["effects"].push_back(
                jsoncons::json::object({{"id", "rollback-barrier"},
                                        {"kind", "run-lua"},
                                        {"source", "assert(noveltea.rollback.block())"}}));
            segments[1]["condition"] = jsoncons::json::object({{"kind", "always"}});
            segments[1]["effects"] = jsoncons::json::array();
        }
    });
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    const auto& history = fixture.session->checkpoint_service().rollback_history();
    REQUIRE(history.find(1));
    REQUIRE(dispatch_settled(*fixture.session, core::ContinueInput{}).diagnostics.empty());
    REQUIRE(history.find(2));
    CHECK_FALSE(history.find(1));
    CHECK(history.backward_depth() == 0);
}

TEST_CASE("authored Dialogue rollback barriers apply only to presented lines", "[rollback]")
{
    const bool condition = GENERATE(true, false);
    CAPTURE(condition);
    Fixture fixture("dialogue-program.json", {}, [condition](jsoncons::json& document) {
        for (auto& dialogue : document["definitions"]["dialogues"].array_range()) {
            if (dialogue["id"] != "intro")
                continue;
            auto& segments = dialogue["program"]["blocks"][0]["segments"];
            segments[1]["blockRollback"] = true;
            segments[1]["condition"] =
                condition ? jsoncons::json(jsoncons::json::object({{"kind", "always"}}))
                          : jsoncons::json(jsoncons::json::object(
                                {{"kind", "global-property-comparison"},
                                 {"operator", "less"},
                                 {"property",
                                  jsoncons::json::object({{"kind", "property"}, {"id", "count"}})},
                                 {"value", -1}}));
            segments[1]["effects"] = jsoncons::json::array();
            segments[2]["condition"] = jsoncons::json::object({{"kind", "always"}});
            segments[2]["text"] = jsoncons::json(segments[0]["text"]);
        }
    });
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    const auto& history = fixture.session->checkpoint_service().rollback_history();
    REQUIRE(history.find(1));
    REQUIRE(dispatch_settled(*fixture.session, core::ContinueInput{}).diagnostics.empty());
    REQUIRE(history.find(2));
    CHECK(static_cast<bool>(history.find(1)) == !condition);
    CHECK(history.backward_depth() == (condition ? 0 : 1));
}

TEST_CASE("authored Scene event rollback barrier cuts history even on an immediate step",
          "[rollback]")
{
    const bool condition = GENERATE(true, false);
    CAPTURE(condition);
    Fixture fixture("scene-program.json", {}, [condition](jsoncons::json& document) {
        auto& opening = document["definitions"]["scenes"][1];
        auto text = [](const char* id) {
            return jsoncons::json(jsoncons::json::object(
                {{"id", id},
                 {"kind", "show-text"},
                 {"text",
                  jsoncons::json::object(
                      {{"markup", "plain"},
                       {"source", jsoncons::json::object({{"kind", "inline"}, {"text", id}})}})},
                 {"speaker", nullptr},
                 {"autosaveSafePoint", false},
                 {"wait", "input"}}));
        };
        auto barrier = set_global_property_instruction("barrier", "count", 7);
        if (!condition)
            barrier["condition"] = jsoncons::json::object(
                {{"kind", "global-property-comparison"},
                 {"operator", "less"},
                 {"property", jsoncons::json::object({{"kind", "property"}, {"id", "count"}})},
                 {"value", -1}});
        auto events = scene_events(jsoncons::json::array({text("first"), barrier, text("second")}));
        events[1]["blockRollback"] = true;
        opening["program"]["events"] = std::move(events);
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    const auto& history = fixture.session->checkpoint_service().rollback_history();
    REQUIRE(history.find(1));
    REQUIRE(dispatch_settled(*fixture.session, core::ContinueInput{}).diagnostics.empty());
    REQUIRE(history.find(2));
    CHECK(static_cast<bool>(history.find(1)) == !condition);
    CHECK(history.backward_depth() == (condition ? 0 : 1));
}

TEST_CASE("rollback room policy retains only the destination when crossing is prohibited",
          "[rollback]")
{
    for (const bool allow : {true, false}) {
        CAPTURE(allow);
        Fixture fixture("comprehensive.json", {}, [allow](jsoncons::json& document) {
            document["settings"]["rollback"] =
                jsoncons::json::object({{"allowAcrossRoomTransitions", allow}});
        });
        REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        REQUIRE(history.find(1));
        REQUIRE(
            dispatch_settled(*fixture.session,
                             core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit")})
                .diagnostics.empty());
        REQUIRE(history.find(2));
        CHECK(static_cast<bool>(history.find(1)) == allow);
        CHECK(history.backward_depth() == (allow ? 1 : 0));
    }
}

TEST_CASE("rollback choice policy clears history on accepted choice only", "[rollback]")
{
    for (const bool allow : {true, false}) {
        CAPTURE(allow);
        Fixture fixture("dialogue-program.json", {}, [allow](jsoncons::json& document) {
            document["settings"]["rollback"] =
                jsoncons::json::object({{"allowAcrossChoices", allow}});
            for (auto& dialogue : document["definitions"]["dialogues"].array_range()) {
                if (dialogue["id"] != "intro")
                    continue;
                auto& program = dialogue["program"];
                program["entryBlockId"] = "choice";
                program["edges"] = jsoncons::json::array({jsoncons::json::object(
                    {{"id", "pick"},
                     {"kind", "choice"},
                     {"fromBlockId", "choice"},
                     {"toBlockId", "final"},
                     {"autosaveSafePoint", false},
                     {"condition", jsoncons::json::object({{"kind", "always"}})},
                     {"effects", jsoncons::json::array()},
                     {"logged", false},
                     {"label", jsoncons::json::object(
                                   {{"markup", "plain"},
                                    {"source", jsoncons::json::object(
                                                   {{"kind", "inline"}, {"text", "Pick"}})}})}})});
                auto& blocks = program["blocks"];
                for (auto it = blocks.array_range().begin(); it != blocks.array_range().end();) {
                    if ((*it)["id"] != "choice" && (*it)["id"] != "final")
                        it = blocks.erase(it);
                    else
                        ++it;
                }
                dialogue["completion"] = jsoncons::json::object({{"kind", "end"}});
            }
            document["flowPrediction"] = nullptr;
        });
        REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        REQUIRE(history.find(1));
        const auto rejected = fixture.session->dispatch(
            core::SelectDialogueChoiceInput{make_id<core::DialogueEdgeIdTag>("invalid")});
        CHECK(rejected.disposition != runtime::RuntimeInputDisposition::Handled);
        REQUIRE(history.find(1));
        REQUIRE(dispatch_settled(
                    *fixture.session,
                    core::SelectDialogueChoiceInput{make_id<core::DialogueEdgeIdTag>("pick")})
                    .diagnostics.empty());
        REQUIRE(history.find(2));
        CHECK(static_cast<bool>(history.find(1)) == allow);
        CHECK(history.backward_depth() == (allow ? 1 : 0));
    }
}

TEST_CASE("quicksave writes a retained checkpoint and loads it independently", "[rollback]")
{
    Fixture fixture;
    const auto count = make_id<core::PropertyIdTag>("count");
    const auto quicksave = core::TypedSaveSlotId::quicksave();
    const auto autosave = core::TypedSaveSlotId::autosave();
    REQUIRE(fixture.saves.write_slot(autosave, "untouched"));
    REQUIRE(dispatch_settled(*fixture.session, core::SetVariableDebugInput{count, std::int64_t{7}})
                .diagnostics.empty());
    REQUIRE(
        dispatch_settled(*fixture.session, core::SaveRuntimeInput{quicksave}).diagnostics.empty());
    CHECK(fixture.saves.read_slot(quicksave).value() ==
          fixture.session->checkpoint_service().latest_checkpoint()->encoded_save);
    REQUIRE(dispatch_settled(*fixture.session, core::SetVariableDebugInput{count, std::int64_t{9}})
                .diagnostics.empty());
    auto requested = fixture.session->dispatch(core::LoadRuntimeInput{quicksave});
    REQUIRE(requested.diagnostics.empty());
    REQUIRE(requested.session_replacement_request);
    commit_load_candidate(fixture, quicksave);
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
    CHECK(fixture.saves.read_slot(autosave).value() == "untouched");
}

TEST_CASE("structured restore hydrates a candidate without reading or writing a save slot",
          "[rollback]")
{
    Fixture fixture;
    const auto count = make_id<core::PropertyIdTag>("count");
    REQUIRE(dispatch_settled(*fixture.session, core::SetVariableDebugInput{count, std::int64_t{7}})
                .diagnostics.empty());
    auto saved = core::make_save_state(fixture.project, fixture.session->presentation_state());
    REQUIRE(saved);
    REQUIRE(dispatch_settled(*fixture.session, core::SetVariableDebugInput{count, std::int64_t{9}})
                .diagnostics.empty());
    const auto retained = *fixture.session->checkpoint_service().latest_checkpoint();
    const auto slot = core::TypedSaveSlotId::manual(4);
    REQUIRE(fixture.saves.write_slot(slot, "untouched"));

    ScriptRuntime candidate_runtime;
    REQUIRE(candidate_runtime.initialize({&fixture.sources}));
    prepare_project_scripts(candidate_runtime, fixture.project);
    RecordingScriptPort candidate_scripts{candidate_runtime};
    FakePresentationRuntime candidate_presentation;
    candidate_scripts.fail_next_ready = true;
    auto rejected = runtime::RuntimeSession::restore_structured(
        fixture.project, candidate_scripts, test_support::presentation_model(),
        candidate_presentation, fixture.saves, saved.value(), "en", fixture.runtime_budget);
    REQUIRE_FALSE(rejected);
    CHECK(diagnostics_have_code(rejected.error(), "runtime.on_game_ready_failed"));
    CHECK(*fixture.session->checkpoint_service().latest_checkpoint() == retained);
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});
    CHECK(fixture.saves.read_slot(slot).value() == "untouched");

    ScriptRuntime admitted_runtime;
    REQUIRE(admitted_runtime.initialize({&fixture.sources}));
    prepare_project_scripts(admitted_runtime, fixture.project);
    RecordingScriptPort admitted_scripts{admitted_runtime};
    auto restored = runtime::RuntimeSession::restore_structured(
        fixture.project, admitted_scripts, test_support::presentation_model(),
        candidate_presentation, fixture.saves, std::move(saved).value(), "en",
        fixture.runtime_budget);
    REQUIRE(restored);
    CHECK(admitted_scripts.ready_calls == 1);
    CHECK(restored.value()->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});
    CHECK(fixture.saves.read_slot(slot).value() == "untouched");
}

TEST_CASE("On Game Ready runs during candidate construction before replacement commit")
{
    Fixture fixture("minimal.json");
    REQUIRE(fixture.script_port.ready_calls == 1);
    REQUIRE(fixture.script_port.ready_profiles ==
            std::vector{runtime::RuntimeCapabilityProfile::OnGameReady});

    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto slot = core::TypedSaveSlotId::manual(8);
    REQUIRE(
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::SaveRuntimeInput{slot}})
            .diagnostics.empty());

    fixture.presentation.terminations.clear();
    fixture.script_port.fail_next_ready = true;
    auto* const live_session = fixture.session.get();
    auto reset_request =
        fixture.session->dispatch(core::RuntimeInputMessage{core::ResetRuntimeInput{}});
    REQUIRE(reset_request.diagnostics.empty());
    REQUIRE(reset_request.session_replacement_request);
    CHECK(reset_request.session_replacement_request->holds<core::ResetRuntimeInput>());
    CHECK(fixture.script_port.ready_calls == 1);

    auto failed_reset = test_support::create_runtime_session(fixture.project, fixture.script_port,
                                                             fixture.presentation, fixture.saves,
                                                             "en", fixture.runtime_budget);
    REQUIRE_FALSE(failed_reset);
    CHECK(diagnostics_have_code(failed_reset.error(), "runtime.on_game_ready_failed"));
    CHECK(fixture.presentation.terminations.empty());
    CHECK(fixture.session.get() == live_session);
    CHECK(fixture.script_port.ready_calls == 2);

    commit_reset_candidate(fixture);
    CHECK(fixture.script_port.ready_calls == 3);

    const auto corrupt_slot = core::TypedSaveSlotId::manual(7);
    REQUIRE(fixture.saves.write_slot(corrupt_slot, "{corrupt"));
    auto corrupt_request =
        fixture.session->dispatch(core::RuntimeInputMessage{core::LoadRuntimeInput{corrupt_slot}});
    REQUIRE(corrupt_request.diagnostics.empty());
    REQUIRE(corrupt_request.session_replacement_request);
    auto corrupt = runtime::RuntimeSession::restore(
        fixture.project, fixture.script_port, test_support::presentation_model(),
        fixture.presentation, fixture.saves, corrupt_slot, "en", fixture.runtime_budget);
    REQUIRE_FALSE(corrupt);
    CHECK(fixture.script_port.ready_calls == 3);

    fixture.presentation.terminations.clear();
    auto load_request =
        fixture.session->dispatch(core::RuntimeInputMessage{core::LoadRuntimeInput{slot}});
    REQUIRE(load_request.diagnostics.empty());
    REQUIRE(load_request.session_replacement_request);
    commit_load_candidate(fixture, slot);
    CHECK(fixture.script_port.ready_calls == 4);
    CHECK(fixture.script_port.ready_profiles.back() ==
          runtime::RuntimeCapabilityProfile::OnGameReady);
}

TEST_CASE("reset replacement request leaves live checkpoint state untouched until candidate commit")
{
    Fixture fixture("minimal.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    REQUIRE(fixture.session->checkpoint_service().latest_checkpoint());
    fixture.presentation.terminations.clear();

    const auto checkpoint_before = *fixture.session->checkpoint_service().latest_checkpoint();
    auto reset_request =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::ResetRuntimeInput{}});
    REQUIRE(reset_request.diagnostics.empty());
    REQUIRE(reset_request.session_replacement_request);
    CHECK(reset_request.session_replacement_request->holds<core::ResetRuntimeInput>());
    CHECK(fixture.presentation.terminations.empty());
    CHECK(*fixture.session->checkpoint_service().latest_checkpoint() == checkpoint_before);

    commit_reset_candidate(fixture);
    REQUIRE(fixture.session->checkpoint_service().latest_checkpoint());
}

TEST_CASE("stop and candidate replacement cancel staged runtime commands without mutation")
{
    Fixture fixture;
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    const auto original = fixture.session->gateway().interactable_location(key);
    REQUIRE(original);
    const auto* original_room = std::get_if<core::compiled::RoomLocation>(original.value_if());
    REQUIRE(original_room != nullptr);

    const auto missing = make_id<core::InteractableInstanceIdTag>("missing");
    auto invalid = fixture.session->gateway().request_interactable_location(
        missing, player_inventory_location());
    REQUIRE_FALSE(invalid);
    CHECK(fixture.session->pending_command_count() == 0);

    REQUIRE(
        fixture.session->gateway().request_interactable_location(key, player_inventory_location()));
    REQUIRE(fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}})
                .diagnostics.empty());
    auto after_stop = fixture.session->gateway().interactable_location(key);
    REQUIRE(after_stop);
    const auto* stopped_room = std::get_if<core::compiled::RoomLocation>(after_stop.value_if());
    REQUIRE(stopped_room != nullptr);
    CHECK(stopped_room->room == original_room->room);
    CHECK(fixture.session->pending_command_count() == 0);

    REQUIRE(
        fixture.session->gateway().request_interactable_location(key, player_inventory_location()));
    commit_reset_candidate(fixture);
    auto after_reset = fixture.session->gateway().interactable_location(key);
    REQUIRE(after_reset);
    const auto* reset_room = std::get_if<core::compiled::RoomLocation>(after_reset.value_if());
    REQUIRE(reset_room != nullptr);
    CHECK(reset_room->room == original_room->room);
    CHECK(fixture.session->pending_command_count() == 0);
}

TEST_CASE("successful load candidate discards commands staged against the replaced session state")
{
    Fixture fixture;
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto slot = core::TypedSaveSlotId::manual(6);
    REQUIRE(
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::SaveRuntimeInput{slot}})
            .diagnostics.empty());

    REQUIRE(
        fixture.session->gateway().request_interactable_location(key, player_inventory_location()));
    commit_load_candidate(fixture, slot);
    CHECK(fixture.session->pending_command_count() == 0);
    const auto location = fixture.session->gateway().interactable_location(key);
    REQUIRE(location);
    CHECK(std::holds_alternative<core::compiled::RoomLocation>(location.value()));
}

TEST_CASE("runtime Lua text log validates metadata and survives save restore")
{
    Fixture fixture;
    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.text_log.append('notification', 'system', "
        "'[b]Saved[/b]', 'active-text'); assert(ok and err == nil)\n"
        "ok, err = noveltea.text_log.append('line', 'system', 'bad', 'plain'); "
        "assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.text_log.append('notification', 'legacy', 'bad', 'plain'); "
        "assert(not ok and err ~= nil)",
        "typed-text-log"));
    auto promoted =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(promoted.diagnostics.empty());
    const auto& saved_view = published_view(promoted);
    REQUIRE(execute_session_lua(fixture, "local ok, err = Game.save(14); assert(ok and err == nil)",
                                "typed-text-log-save"));
    auto saved =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(saved.diagnostics.empty());
    REQUIRE(saved_view.text_log.entries.size() == 1);
    CHECK(saved_view.text_log.entries.front().text == "[b]Saved[/b]");
    CHECK(saved_view.text_log.entries.front().markup == core::TextMarkup::ActiveText);

    REQUIRE(execute_session_lua(fixture,
                                "local ok = noveltea.text_log.clear(); assert(ok)\n"
                                "ok = Game.load(14); assert(ok)",
                                "typed-text-log-load"));
    auto load_request =
        fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(load_request.diagnostics.empty());
    REQUIRE(load_request.session_replacement_request);
    commit_load_candidate(fixture, core::TypedSaveSlotId::manual(14));
    auto restored = fixture.session->publish_initial_state();
    REQUIRE(restored.diagnostics.empty());
    const auto& restored_view = published_view(restored);
    REQUIRE(restored_view.text_log.entries.size() == 1);
    CHECK(restored_view.text_log.entries.front().text == "[b]Saved[/b]");
}

} // namespace noveltea::script::test
