#include "typed_runtime_session_fixture.hpp"

#include "../support/phase5a_rollback_fixture.hpp"
#include "noveltea/core/json_access.hpp"
#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "runtime_test_services.hpp"

#include <catch2/catch_approx.hpp>

namespace noveltea::script::test {
using namespace runtime_session_fixture;

TEST_CASE("Continue does not consume an active Scene choice blocker")
{
    auto project = make_localized_lua_scene_choice_project();
    test_support::MemoryScriptSource sources;
    ScriptRuntime runtime;
    REQUIRE(runtime.initialize({&sources}));
    prepare_project_scripts(runtime, project);
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, runtime, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();

    auto started = dispatch_settled(*session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(published_view(started).scene);
    REQUIRE(published_view(started).scene->choice);

    auto continued = session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(continued.disposition == runtime::RuntimeInputDisposition::Unhandled);
    CHECK(continued.diagnostics.empty());

    auto publication = session->publish_initial_state();
    REQUIRE(publication.diagnostics.empty());
    REQUIRE(publication.publication);
    REQUIRE(publication.publication->gameplay_ui.scene);
    REQUIRE(publication.publication->gameplay_ui.scene->choice);
}

TEST_CASE("Continue does not consume an active Dialogue choice blocker")
{
    auto project = make_localized_lua_dialogue_choice_project();
    test_support::MemoryScriptSource sources;
    ScriptRuntime runtime;
    REQUIRE(runtime.initialize({&sources}));
    prepare_project_scripts(runtime, project);
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, runtime, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(published_view(started).dialogue);
    REQUIRE(published_view(started).dialogue->choice);

    auto continued = session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(continued.disposition == runtime::RuntimeInputDisposition::Unhandled);
    CHECK(continued.diagnostics.empty());

    auto publication = session->publish_initial_state();
    REQUIRE(publication.diagnostics.empty());
    REQUIRE(publication.publication);
    REQUIRE(publication.publication->gameplay_ui.dialogue);
    REQUIRE(publication.publication->gameplay_ui.dialogue->choice);
}

TEST_CASE("Dialogue Window reconstructs mixed entries during a child Scene and restores its Layout",
          "[phase5a][dialogue-window]")
{
    for (const bool preserve : {true, false}) {
        CAPTURE(preserve);
        auto project = make_localized_lua_dialogue_choice_project(preserve);
        test_support::MemoryScriptSource sources;
        ScriptRuntime runtime;
        REQUIRE(runtime.initialize({&sources}));
        prepare_project_scripts(runtime, project);
        FakePresentationRuntime presentation;
        core::TypedMemorySaveSlotStore saves;
        auto created =
            test_support::create_runtime_session(project, runtime, presentation, saves, "en");
        REQUIRE(created);
        auto session = std::move(created).value();
        const auto override_mount =
            [](const auto& result) -> const core::PresentationMountedLayout& {
            REQUIRE(result.publication);
            const auto& layouts = result.publication->presentation.layouts;
            const auto found = std::ranges::find_if(
                layouts, [](const auto& mount) { return mount.dialogue_document; });
            REQUIRE(found != layouts.end());
            CHECK(found->layout.text() == "hud-inline");
            CHECK(std::holds_alternative<core::DialoguePresentationOwner>(found->owner));
            return *found;
        };
        const auto check_window = [](const auto& result, std::string_view localized) {
            const auto& view = published_view(result);
            REQUIRE(view.dialogue);
            const auto& entries = view.dialogue->window_entries;
            REQUIRE(entries.size() == 3);
            CHECK(entries[0].text == localized);
            CHECK(entries[0].entry.localized_message.has_value());
            CHECK(entries[1].text == "Frozen Lua");
            CHECK_FALSE(entries[1].entry.localized_message);
            CHECK(entries[2].text == localized);
            CHECK(entries[2].entry.kind == core::DialogueWindowEntryKind::Choice);
            CHECK(
                std::ranges::none_of(entries, [](const auto& entry) { return entry.is_current; }));
            CHECK_FALSE(view.dialogue->line);
            CHECK_FALSE(view.dialogue->choice);
        };
        auto started = dispatch_settled(*session, core::StartRuntimeInput{});
        REQUIRE(started.diagnostics.empty());
        CHECK(override_mount(started).policy.visibility == core::LayoutVisibility::Visible);
        CHECK(started.publication->presentation.dialogue_visible);
        CHECK(started.publication->presentation.dialogue_foreground);
        REQUIRE(published_view(started).dialogue->line);
        CHECK(published_view(started).dialogue->line->text == "Choose Ada");
        auto frozen = dispatch_settled(*session, core::ContinueInput{});
        REQUIRE(frozen.diagnostics.empty());
        REQUIRE(published_view(frozen).dialogue->line);
        CHECK(published_view(frozen).dialogue->line->text == "Frozen Lua");
        auto choices = dispatch_settled(*session, core::ContinueInput{});
        REQUIRE(choices.diagnostics.empty());
        REQUIRE(published_view(choices).dialogue->choice);
        auto child = dispatch_settled(*session, core::SelectDialogueChoiceInput{
                                                    core::DialogueEdgeId::create("pick").value()});
        REQUIRE(child.diagnostics.empty());
        REQUIRE(published_view(child).scene);
        CHECK(child.publication->presentation.dialogue_visible == preserve);
        CHECK_FALSE(child.publication->presentation.dialogue_foreground);
        CHECK(override_mount(child).policy.input == core::LayoutInputMode::None);
        CHECK(override_mount(child).policy.visibility ==
              (preserve ? core::LayoutVisibility::Visible : core::LayoutVisibility::Hidden));
        if (preserve)
            check_window(child, "Choose Ada");
        else
            CHECK_FALSE(published_view(child).dialogue);

        const auto slot = core::TypedSaveSlotId::manual(1);
        REQUIRE(
            dispatch_settled(*session, core::SaveRuntimeInput{.slot = slot}).diagnostics.empty());
        const auto checkpoint = saves.read_checkpoint(slot);
        REQUIRE(checkpoint);
        const auto json =
            noveltea::core::json_access::parse(checkpoint.value_if()->encoded_save).value();
        REQUIRE(json["flowStack"].size() == 2);
        const auto& entries = json["flowStack"][0]["window"]["entries"];
        REQUIRE(entries.size() == 3);
        CHECK(entries[0]["rawText"] == "Choose Ada");
        CHECK(entries[1]["rawText"] == "Frozen Lua");
        CHECK(entries[2]["kind"] == "choice");
        auto spanish = session->commit_locale("es");
        REQUIRE(spanish.diagnostics.empty());
        if (preserve)
            check_window(spanish, "Elige Ada");
        const auto profile = session->profile_state();
        const auto dialogue = core::DialogueId::create("intro").value();
        CHECK(profile.seen().contains(core::SeenDialogueLine{
            dialogue, core::DialogueSegmentId::create("localized").value()}));
        CHECK(profile.seen().contains(
            core::SeenDialogueLine{dialogue, core::DialogueSegmentId::create("frozen").value()}));
        CHECK(profile.seen().contains(
            core::SeenDialogueChoice{dialogue, core::DialogueEdgeId::create("pick").value()}));
        const auto& log = published_view(spanish).text_log.entries;
        const auto frozen_log =
            std::ranges::find_if(log, [](const auto& entry) { return entry.text == "Frozen Lua"; });
        REQUIRE(frozen_log != log.end());
        const auto* target =
            session->rollback_target(core::TextLogJumpInput{frozen_log->occurrence_id});
        REQUIRE(target);
        ScriptRuntime rollback_runtime;
        REQUIRE(rollback_runtime.initialize({&sources}));
        prepare_project_scripts(rollback_runtime, project);
        RecordingScriptPort rollback_scripts{rollback_runtime};
        FakePresentationRuntime rollback_presentation;
        auto rewound = session->prepare_rollback_candidate(target->id, rollback_scripts,
                                                           rollback_presentation, saves);
        REQUIRE(rewound);
        const auto rewind_view = rewound.value()->publish_initial_state();
        REQUIRE(rewind_view.diagnostics.empty());
        CHECK(rewound.value()->profile_state() == profile);
        REQUIRE(published_view(rewind_view).dialogue);
        const auto& rewind_entries = published_view(rewind_view).dialogue->window_entries;
        REQUIRE(rewind_entries.size() == 2);
        CHECK(rewind_entries[0].text == "Elige Ada");
        CHECK(rewind_entries[1].text == "Frozen Lua");
        CHECK(rewind_entries[1].is_current);
        auto not_rerun = rollback_runtime.evaluate_bool(
            "window_localized_runs == nil and window_frozen_runs == nil",
            "dialogue-window-rewind-does-not-rerun-lua");
        REQUIRE(not_rerun);
        CHECK(not_rerun.value());
        const auto* future = rewound.value()->rollback_target(core::RollforwardInput{100});
        REQUIRE(future);
        ScriptRuntime forward_runtime;
        REQUIRE(forward_runtime.initialize({&sources}));
        prepare_project_scripts(forward_runtime, project);
        RecordingScriptPort forward_scripts{forward_runtime};
        FakePresentationRuntime forward_presentation;
        auto forwarded = rewound.value()->prepare_rollback_candidate(future->id, forward_scripts,
                                                                     forward_presentation, saves);
        REQUIRE(forwarded);
        const auto forward_view = forwarded.value()->publish_initial_state();
        REQUIRE(forward_view.diagnostics.empty());
        REQUIRE(published_view(forward_view).scene);
        CHECK(forwarded.value()->profile_state() == profile);
        if (preserve)
            check_window(forward_view, "Elige Ada");
        else
            CHECK_FALSE(published_view(forward_view).dialogue);
        auto restored =
            runtime::RuntimeSession::restore(project, runtime, test_support::presentation_model(),
                                             presentation, saves, slot, "es", {});
        REQUIRE(restored);
        auto publication = (*restored.value_if())->publish_initial_state();
        REQUIRE(publication.diagnostics.empty());
        REQUIRE(published_view(publication).scene);
        CHECK(override_mount(publication).policy.visibility ==
              (preserve ? core::LayoutVisibility::Visible : core::LayoutVisibility::Hidden));
        if (preserve)
            check_window(publication, "Elige Ada");
        auto returned = dispatch_settled(**restored.value_if(), core::ContinueInput{});
        REQUIRE(returned.diagnostics.empty());
        CHECK(override_mount(returned).policy.visibility == core::LayoutVisibility::Visible);
        REQUIRE(published_view(returned).dialogue);
        const auto& after = published_view(returned).dialogue->window_entries;
        REQUIRE(after.size() == 4);
        CHECK(after[0].text == "Elige Ada");
        CHECK(after[1].text == "Frozen Lua");
        CHECK(after[2].text == "Elige Ada");
        CHECK(after[3].text == "Done");
        CHECK(after[3].is_current);
        auto runs = runtime.evaluate_bool(
            "window_localized_runs == 1 and window_frozen_runs == 1 and lua_choice_runs == 1",
            "dialogue-window-run-count");
        REQUIRE(runs);
        CHECK(runs.value());
    }
}

TEST_CASE("Resolved semantic dialogue replay preserves page identity and exactly-once history",
          "[typography][semantic-replay]")
{
    const std::string text = "A[page][pause 1s lock]B[page 600ms]C[nw]";
    auto project =
        make_dialogue_cue_project(jsoncons::json::array(), "typography-semantic-replay.json", text);
    std::vector<core::RuntimeInputMessage> recorded;
    struct Witness {
        std::string segment;
        double reveal;
        std::size_t page;
        std::vector<std::string> history;
        bool operator==(const Witness&) const = default;
    };
    std::vector<Witness> expected;
    for (bool replay : {false, true}) {
        test_support::MemoryScriptSource sources;
        ScriptRuntime runtime;
        REQUIRE(runtime.initialize({&sources}));
        prepare_project_scripts(runtime, project);
        FakePresentationRuntime presentation;
        core::TypedMemorySaveSlotStore saves;
        auto created =
            test_support::create_runtime_session(project, runtime, presentation, saves, "en");
        REQUIRE(created);
        auto session = std::move(created).value();
        const auto started = session->dispatch(core::StartRuntimeInput{});
        REQUIRE(started.diagnostics.empty());
        const auto& initial = published_view(started);
        REQUIRE(initial.dialogue);
        REQUIRE(initial.dialogue->segment);
        const auto frame = initial.dialogue->frame;
        const auto dialogue = initial.dialogue->dialogue;
        const auto segment = *initial.dialogue->segment;
        REQUIRE(initial.text_log.entries.size() == 1);
        if (!replay) {
            // Record committed advances, including the page-only boundary. No
            // pointer, frame delta, locked-pause timer or visual feather state.
            for (const auto [progress, page] : std::array<std::pair<double, std::size_t>, 5>{
                     {{1.0 / 3, 0}, {1.0 / 3, 1}, {2.0 / 3, 1}, {2.0 / 3, 2}, {1.0, 2}}})
                recorded.emplace_back(core::AdvanceDialogueRevealInput{frame, dialogue, segment,
                                                                       progress, false, page});
            recorded.emplace_back(core::ContinueInput{});
        }
        REQUIRE(session->dispatch(core::BeginPlaybackInput{}).diagnostics.empty());
        for (std::size_t i = 0; i < recorded.size(); ++i) {
            const auto step = session->dispatch(recorded[i]);
            REQUIRE(step.diagnostics.empty());
            const auto& view = published_view(step);
            REQUIRE(view.dialogue);
            REQUIRE(view.dialogue->segment);
            Witness witness{view.dialogue->segment->text(),
                            view.dialogue->reveal_progress,
                            view.dialogue->reveal_page,
                            {}};
            for (const auto& entry : view.text_log.entries)
                witness.history.push_back(entry.text);
            REQUIRE(witness.history.size() == (i + 1 == recorded.size() ? 2 : 1));
            CHECK(witness.history.front() == text);
            if (i + 1 == recorded.size()) {
                CHECK(witness.segment == "history");
                CHECK(witness.page == 0);
                CHECK(witness.reveal == 0.0);
                CHECK(witness.history.back() == "Next line");
            } else {
                const auto& advance = recorded[i].get<core::AdvanceDialogueRevealInput>();
                CHECK(witness.reveal == advance.progress);
                CHECK(witness.page == *advance.page);
            }
            if (replay)
                CHECK(witness == expected[i]);
            else
                expected.push_back(std::move(witness));
        }
        REQUIRE(session->dispatch(core::EndPlaybackInput{}).diagnostics.empty());
    }
}

TEST_CASE("Dialogue fast-forward suppresses unreached disposable audio and skippable camera cues")
{
    const jsoncons::json cues = jsoncons::json::array(
        {jsoncons::json::object(
             {{"id", "sfx"},
              {"kind", "sound-effect"},
              {"position", jsoncons::json::object({{"offset", 1}, {"order", 0}})},
              {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "audio-voice"}})},
              {"pausePolicy", "gameplay"},
              {"gain", 1.0},
              {"pan", 0.0},
              {"waitForCompletion", false},
              {"causality", "disposable"},
              {"synchronized", false},
              {"skipBehavior", "suppress"}}),
         jsoncons::json::object(
             {{"id", "voice"},
              {"kind", "voice"},
              {"position", jsoncons::json::object({{"offset", 2}, {"order", 0}})},
              {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "audio-voice"}})},
              {"pausePolicy", "gameplay"},
              {"gain", 1.0},
              {"pan", 0.0},
              {"waitForCompletion", false},
              {"skipBehavior", "stop"}}),
         jsoncons::json::object(
             {{"id", "camera"},
              {"kind", "camera"},
              {"position", jsoncons::json::object({{"offset", 3}, {"order", 0}})},
              {"emphasis", jsoncons::json::object(
                               {{"kind", "shake"},
                                {"amplitude", jsoncons::json::object({{"x", 4.0}, {"y", 2.0}})},
                                {"frequencyHz", 12.0},
                                {"durationMs", 150},
                                {"skippable", true},
                                {"waitForCompletion", false}})}})});
    auto project = make_dialogue_cue_project(cues, "dialogue-cue-fast-forward.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime runtime;
    REQUIRE(runtime.initialize({&sources}));
    prepare_project_scripts(runtime, project);
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, runtime, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    auto skipped = session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    REQUIRE(skipped.diagnostics.empty());
    CHECK(presentation.audio_operations.empty());
    CHECK(presentation.presentation_operations.empty());
}

TEST_CASE("Dialogue camera cue emits one typed finite operation at its reveal position")
{
    auto project = make_dialogue_cue_project(
        jsoncons::json::array({jsoncons::json::object(
            {{"id", "camera"},
             {"kind", "camera"},
             {"position", jsoncons::json::object({{"offset", 1}, {"order", 0}})},
             {"emphasis", jsoncons::json::object(
                              {{"kind", "punch"},
                               {"translation", jsoncons::json::object({{"x", 6.0}, {"y", -3.0}})},
                               {"zoomDelta", 0.15},
                               {"rotationDegrees", 2.0},
                               {"durationMs", 120},
                               {"skippable", true},
                               {"waitForCompletion", false}})}})}),
        "dialogue-cue-camera.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime runtime;
    REQUIRE(runtime.initialize({&sources}));
    prepare_project_scripts(runtime, project);
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, runtime, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    const auto& view = published_view(started);
    REQUIRE(view.dialogue);
    REQUIRE(view.dialogue->segment);
    const auto reveal = core::AdvanceDialogueRevealInput{
        view.dialogue->frame, view.dialogue->dialogue, *view.dialogue->segment, 0.2, false};
    auto crossed = session->dispatch(core::RuntimeInputMessage{reveal});
    REQUIRE(crossed.diagnostics.empty());
    REQUIRE(presentation.presentation_operations.size() == 1);
    const auto* punch =
        presentation.presentation_operations.front().get_if<core::CameraPunchOperation>();
    REQUIRE(punch != nullptr);
    CHECK(punch->translation.x == Catch::Approx(6.0));
    CHECK(punch->translation.y == Catch::Approx(-3.0));
    CHECK(punch->zoom_delta == Catch::Approx(0.15));
    CHECK(punch->rotation_degrees == Catch::Approx(2.0));

    auto repeated = session->dispatch(core::RuntimeInputMessage{reveal});
    REQUIRE(repeated.diagnostics.empty());
    CHECK(presentation.presentation_operations.size() == 1);
}

TEST_CASE("Repeated Dialogue visits and completed Activity share a non-rewinding Profile timeline",
          "[phase5a][rollback]")
{
    Fixture fixture("dialogue-program.json", {}, test_support::prepare_phase5a_rollback_fixture);
    const auto visits = core::ProfilePropertyId::create("visits").value();
    const auto ending = core::UnlockId::create("ending").value();
    const auto count = core::PropertyId::create("count").value();
    const auto again = core::DialogueEdgeId::create("again").value();
    const auto finish = core::DialogueEdgeId::create("finish").value();
    const auto run = [&](TypedRuntimeSession& session, core::RuntimeInputMessage input) {
        auto result = session.dispatch(input);
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
        REQUIRE(result.diagnostics.empty());
        return result;
    };
    auto& live = *fixture.session;
    const auto first = run(live, core::StartRuntimeInput{});
    REQUIRE(published_view(first).text_log.entries.size() == 1);
    const auto first_occurrence = published_view(first).text_log.entries.front().occurrence_id;
    run(live, core::BeginPlaybackInput{});
    run(live, core::ContinueInput{});
    const auto second = run(live, core::SelectDialogueChoiceInput{again});
    const auto& repeated = published_view(second).text_log.entries;
    REQUIRE(repeated.size() == 2);
    CHECK(repeated.front().text == repeated.back().text);
    CHECK(repeated.front().occurrence_id == first_occurrence);
    CHECK(repeated.back().occurrence_id != first_occurrence);
    run(live, core::ContinueInput{});
    run(live, core::SelectDialogueChoiceInput{finish});
    run(live, core::AdvanceTimeInput{});
    REQUIRE(live.presentation_state().blocker());
    REQUIRE(std::holds_alternative<core::StageActivityFlowBlocker>(
        *live.presentation_state().blocker()));
    const auto& active =
        std::get<core::StageActivityFlowBlocker>(*live.presentation_state().blocker());
    run(live, core::CompleteStageActivityInput{live.presentation_state().presentation_session_id(),
                                               active.owner,
                                               active.handle,
                                               core::StageActivitySettlement::Finished,
                                               "done",
                                               core::CompositionValue{std::int64_t{9}},
                                               {}});
    REQUIRE(live.recorded_stage_activity_outcomes().size() == 1);
    const auto recorded = live.recorded_stage_activity_outcomes().front().input;
    const auto profile = live.profile_state();
    CHECK(profile.properties().at(visits) == core::PersistableValue{std::int64_t{2}});
    CHECK(profile.unlocked().contains(ending));
    CHECK(live.gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{9}});
    const auto& history = live.checkpoint_service().rollback_history();
    const auto* pre_entry = history.backward_target(1);
    REQUIRE(pre_entry);
    REQUIRE(std::holds_alternative<core::SavedSceneFrame>(pre_entry->state->flow_stack.back()));
    CHECK(std::holds_alternative<core::SceneActivityPreEntryPosition>(
        std::get<core::SavedSceneFrame>(pre_entry->state->flow_stack.back()).position.substate));
    const auto bytes = history.retained_bytes();
    const auto depth = history.backward_depth();
    const auto pre_entry_id = pre_entry->id;

    ScriptRuntime candidate_runtime;
    REQUIRE(candidate_runtime.initialize({&fixture.sources}));
    prepare_project_scripts(candidate_runtime, fixture.project);
    RecordingScriptPort candidate_scripts{candidate_runtime};
    FakePresentationRuntime candidate_presentation;
    candidate_scripts.fail_next_ready = true;
    CHECK_FALSE(live.prepare_rollback_candidate(pre_entry_id, candidate_scripts,
                                                candidate_presentation, fixture.saves));
    CHECK(history.retained_bytes() == bytes);
    CHECK(history.backward_depth() == depth);
    CHECK(live.profile_state() == profile);

    auto candidate = live.prepare_rollback_candidate(pre_entry_id, candidate_scripts,
                                                     candidate_presentation, fixture.saves);
    REQUIRE(candidate);
    auto& held = *candidate.value();
    REQUIRE(held.publish_initial_state().diagnostics.empty());
    run(held, core::AdvanceTimeInput{std::chrono::seconds{2}});
    CHECK_FALSE(held.presentation_state().blocker());
    CHECK(held.profile_state() == profile);
    CHECK(held.gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{7}});
    const auto* visit = held.rollback_target(core::TextLogJumpInput{first_occurrence});
    REQUIRE(visit);
    ScriptRuntime jump_runtime;
    REQUIRE(jump_runtime.initialize({&fixture.sources}));
    prepare_project_scripts(jump_runtime, fixture.project);
    RecordingScriptPort jump_scripts{jump_runtime};
    FakePresentationRuntime jump_presentation;
    auto jumped =
        held.prepare_rollback_candidate(visit->id, jump_scripts, jump_presentation, fixture.saves);
    REQUIRE(jumped);
    const auto initial = jumped.value()->publish_initial_state();
    REQUIRE(initial.diagnostics.empty());
    REQUIRE(published_view(initial).text_log.entries.size() == 1);
    CHECK(published_view(initial).text_log.entries.front().occurrence_id == first_occurrence);
    CHECK(jumped.value()->profile_state() == profile);
    const auto* future = jumped.value()->rollback_target(core::RollforwardInput{100});
    REQUIRE(future);
    ScriptRuntime forward_runtime;
    REQUIRE(forward_runtime.initialize({&fixture.sources}));
    prepare_project_scripts(forward_runtime, fixture.project);
    RecordingScriptPort forward_scripts{forward_runtime};
    FakePresentationRuntime forward_presentation;
    auto forwarded = jumped.value()->prepare_rollback_candidate(
        future->id, forward_scripts, forward_presentation, fixture.saves);
    REQUIRE(forwarded);
    CHECK(forwarded.value()->profile_state() == profile);
    CHECK(forwarded.value()->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});
    run(*jumped.value(), core::ContinueInput{});
    CHECK_FALSE(jumped.value()->rollback_target(core::RollforwardInput{}));
    CHECK(jumped.value()->profile_state() == profile);
    CHECK(history.retained_bytes() == bytes);

    // Replay the recorded branch from visit one with the recording's initial
    // Profile, not the durable progress accumulated by the live session.
    ScriptRuntime replay_runtime;
    REQUIRE(replay_runtime.initialize({&fixture.sources}));
    prepare_project_scripts(replay_runtime, fixture.project);
    RecordingScriptPort replay_scripts{replay_runtime};
    FakePresentationRuntime replay_presentation;
    core::TypedMemorySaveSlotStore replay_saves;
    auto replayed = held.prepare_rollback_candidate(visit->id, replay_scripts, replay_presentation,
                                                    replay_saves);
    REQUIRE(replayed);
    auto& replay = *replayed.value();
    REQUIRE(replay.publish_initial_state().diagnostics.empty());
    REQUIRE(replay
                .seed_profile_state(
                    {.properties = {{visits, core::PersistableValue{std::int64_t{10}}}}})
                .empty());
    const auto before_replay = replay.profile_state();
    run(replay, core::ReplayPlaybackInput{});
    CHECK(replay.profile_state().properties().at(visits) ==
          core::PersistableValue{std::int64_t{0}});
    run(replay, core::ContinueInput{});
    run(replay, core::SelectDialogueChoiceInput{again});
    run(replay, core::ContinueInput{});
    run(replay, core::SelectDialogueChoiceInput{finish});
    run(replay, core::AdvanceTimeInput{});
    run(replay, recorded);
    CHECK(replay.gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{9}});
    CHECK(replay.profile_state() == profile);
    run(replay, core::EndPlaybackInput{});
    CHECK(replay.profile_state() == before_replay);
    CHECK(live.profile_state() == profile);
}

} // namespace noveltea::script::test
