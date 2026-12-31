#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/json_access.hpp"
#include "runtime_test_services.hpp"

#include <catch2/catch_approx.hpp>

namespace noveltea::script::test {
using namespace runtime_session_fixture;

TEST_CASE(
    "runtime locale commit republishes supported locale metadata without replacing the session")
{
    Fixture fixture;
    auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    const auto& initial = published_view(started);
    CHECK(initial.locale.active_locale == "en");
    REQUIRE(initial.locale.available_locales.size() == 2);
    CHECK(initial.locale.available_locales[0].locale == "en");
    CHECK(initial.locale.available_locales[0].native_name == "English");
    CHECK(initial.locale.available_locales[0].display_name == "English");
    CHECK(initial.locale.available_locales[1].locale == "es");
    CHECK(initial.locale.available_locales[1].native_name == "español");
    CHECK(initial.locale.available_locales[1].display_name == "español");

    auto changed = fixture.session->commit_locale("es");
    REQUIRE(changed.diagnostics.empty());
    REQUIRE(changed.publication);
    CHECK(changed.publication->gameplay_ui.locale.active_locale == "es");
    CHECK(fixture.session->runtime_locale() == "es");

    auto rejected = fixture.session->commit_locale("de");
    CHECK(rejected.disposition == runtime::RuntimeInputDisposition::Failed);
    CHECK(diagnostics_have_code(rejected.diagnostics, "runtime.locale_unsupported"));
    CHECK(fixture.session->runtime_locale() == "es");
}

TEST_CASE("locale commit re-realizes active Dialogue text and fires newly due Cues exactly once")
{
    auto project = make_localized_dialogue_cue_project();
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
    const auto& initial = published_view(started);
    REQUIRE(initial.dialogue);
    REQUIRE(initial.dialogue->segment);
    REQUIRE(initial.dialogue->line);
    CHECK(initial.dialogue->line->text == "0123456789");
    const auto frame = initial.dialogue->frame;
    const auto dialogue = initial.dialogue->dialogue;
    const auto segment = *initial.dialogue->segment;

    auto halfway = session->dispatch(core::RuntimeInputMessage{
        core::AdvanceDialogueRevealInput{frame, dialogue, segment, 0.5, false}});
    REQUIRE(halfway.diagnostics.empty());
    CHECK(presentation.audio_operations.empty());

    auto changed = session->commit_locale("es");
    REQUIRE(changed.diagnostics.empty());
    REQUIRE(changed.publication);
    REQUIRE(changed.publication->gameplay_ui.dialogue);
    REQUIRE(changed.publication->gameplay_ui.dialogue->line);
    CHECK(changed.publication->gameplay_ui.dialogue->line->text == "abcdefghij");
    CHECK(changed.publication->gameplay_ui.dialogue->reveal_progress == Catch::Approx(0.5));
    CHECK(presentation.audio_operations.empty());

    auto reconciled = session->reconcile_committed_locale_cues();
    REQUIRE(reconciled.diagnostics.empty());
    REQUIRE(presentation.audio_operations.size() == 1);
    CHECK(presentation.audio_operations.back().purpose ==
          core::compiled::AudioPurpose::SoundEffect);

    auto unchanged = session->commit_locale("es");
    REQUIRE(unchanged.diagnostics.empty());
    CHECK(presentation.audio_operations.size() == 1);

    auto restored_source = session->commit_locale("en");
    REQUIRE(restored_source.diagnostics.empty());
    REQUIRE(restored_source.publication);
    REQUIRE(restored_source.publication->gameplay_ui.dialogue);
    REQUIRE(restored_source.publication->gameplay_ui.dialogue->line);
    CHECK(restored_source.publication->gameplay_ui.dialogue->line->text == "0123456789");
    CHECK(restored_source.publication->gameplay_ui.dialogue->reveal_progress == Catch::Approx(0.5));
    CHECK(presentation.audio_operations.size() == 1);

    auto completed = session->dispatch(core::RuntimeInputMessage{
        core::AdvanceDialogueRevealInput{frame, dialogue, segment, 1.0, false}});
    REQUIRE(completed.diagnostics.empty());
    CHECK(presentation.audio_operations.size() == 1);
}

TEST_CASE("rolled-back locale preparation does not consume newly due Dialogue Cues")
{
    auto project = make_localized_dialogue_cue_project();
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
    const auto& initial = published_view(started);
    REQUIRE(initial.dialogue);
    REQUIRE(initial.dialogue->segment);
    const auto frame = initial.dialogue->frame;
    const auto dialogue = initial.dialogue->dialogue;
    const auto segment = *initial.dialogue->segment;
    auto halfway = session->dispatch(core::RuntimeInputMessage{
        core::AdvanceDialogueRevealInput{frame, dialogue, segment, 0.5, false}});
    REQUIRE(halfway.diagnostics.empty());
    CHECK(presentation.audio_operations.empty());

    auto prepared = session->commit_locale("es");
    REQUIRE(prepared.diagnostics.empty());
    CHECK(presentation.audio_operations.empty());
    auto rolled_back = session->commit_locale("en");
    REQUIRE(rolled_back.diagnostics.empty());
    CHECK(presentation.audio_operations.empty());

    auto accepted = session->commit_locale("es");
    REQUIRE(accepted.diagnostics.empty());
    CHECK(presentation.audio_operations.empty());
    auto reconciled = session->reconcile_committed_locale_cues();
    REQUIRE(reconciled.diagnostics.empty());
    REQUIRE(presentation.audio_operations.size() == 1);
}

TEST_CASE("failed locale commit restores localized causal presentation state atomically")
{
    auto project = make_localized_lua_dialogue_project();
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
    REQUIRE(published_view(started).dialogue);
    REQUIRE(published_view(started).dialogue->line);
    CHECK(published_view(started).dialogue->line->text == "Hello Ada");
    REQUIRE(published_view(started).text_log.entries.size() == 1);
    CHECK(published_view(started).text_log.entries.front().text == "Hello Ada");

    presentation.reject_reconcile = true;
    auto rejected = session->commit_locale("es");
    CHECK(rejected.disposition == runtime::RuntimeInputDisposition::Failed);
    CHECK(diagnostics_have_code(rejected.diagnostics, "presentation.test_reconcile_failed"));
    CHECK_FALSE(rejected.publication.has_value());

    presentation.reject_reconcile = false;
    auto current = session->publish_initial_state();
    REQUIRE(current.diagnostics.empty());
    REQUIRE(current.publication);
    CHECK(current.publication->gameplay_ui.locale.active_locale == "en");
    REQUIRE(current.publication->gameplay_ui.dialogue);
    REQUIRE(current.publication->gameplay_ui.dialogue->line);
    CHECK(current.publication->gameplay_ui.dialogue->line->text == "Hello Ada");
    REQUIRE(current.publication->gameplay_ui.text_log.entries.size() == 1);
    CHECK(current.publication->gameplay_ui.text_log.entries.front().text == "Hello Ada");
    auto unchanged_runs =
        runtime.evaluate_bool("lua_localized_runs == 1", "localized-rollback-run-count");
    REQUIRE(unchanged_runs);
    CHECK(unchanged_runs.value());
}

TEST_CASE(
    "locale commit re-realizes captured Lua managed Message arguments without re-executing Lua")
{
    auto project = make_localized_lua_dialogue_project();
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
    REQUIRE(published_view(started).dialogue->line);
    CHECK(published_view(started).dialogue->line->text == "Hello Ada");
    auto initial_runs = runtime.evaluate_bool("lua_localized_runs == 1", "localized-run-count");
    REQUIRE(initial_runs);
    CHECK(initial_runs.value());

    auto changed = session->commit_locale("es");
    REQUIRE(changed.diagnostics.empty());
    REQUIRE(changed.publication);
    REQUIRE(changed.publication->gameplay_ui.dialogue);
    REQUIRE(changed.publication->gameplay_ui.dialogue->line);
    CHECK(changed.publication->gameplay_ui.dialogue->line->text == "Hola Ada");
    auto unchanged_runs = runtime.evaluate_bool("lua_localized_runs == 1", "localized-run-count");
    REQUIRE(unchanged_runs);
    CHECK(unchanged_runs.value());
}

TEST_CASE("locale commit re-realizes the returned Lua Message when other managed calls are ignored")
{
    auto project =
        make_localized_lua_dialogue_project("lua_localized_runs = (lua_localized_runs or 0) + 1; "
                                            "local ignored = Text.__message(0); "
                                            "return Text.__message(23, { name = 'Ada' })");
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
    REQUIRE(published_view(started).dialogue->line);
    CHECK(published_view(started).dialogue->line->text == "Hello Ada");
    auto initial_runs = runtime.evaluate_bool("lua_localized_runs == 1", "localized-run-count");
    REQUIRE(initial_runs);
    CHECK(initial_runs.value());

    auto changed = session->commit_locale("es");
    REQUIRE(changed.diagnostics.empty());
    REQUIRE(changed.publication);
    REQUIRE(changed.publication->gameplay_ui.dialogue);
    REQUIRE(changed.publication->gameplay_ui.dialogue->line);
    CHECK(changed.publication->gameplay_ui.dialogue->line->text == "Hola Ada");
    auto unchanged_runs = runtime.evaluate_bool("lua_localized_runs == 1", "localized-run-count");
    REQUIRE(unchanged_runs);
    CHECK(unchanged_runs.value());
}

TEST_CASE("translated Expression spans do not reorder Dialogue events across a locale change")
{
    auto project = make_repositioned_expression_span_project();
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
    const auto& initial = published_view(started);
    REQUIRE(initial.dialogue);
    REQUIRE(initial.dialogue->segment);
    const auto frame = initial.dialogue->frame;
    const auto dialogue = initial.dialogue->dialogue;
    const auto segment = *initial.dialogue->segment;

    // The Spanish span starts at 5, after the later sound at 2, and must not hold it back.
    REQUIRE(session->commit_locale("es").diagnostics.empty());
    REQUIRE(session->reconcile_committed_locale_cues().diagnostics.empty());
    const auto reveal = [&](double progress) {
        const auto result = session->dispatch(core::RuntimeInputMessage{
            core::AdvanceDialogueRevealInput{frame, dialogue, segment, progress, false}});
        CHECK(result.diagnostics.empty());
        return presentation.audio_operations.size();
    };
    CHECK(reveal(0.1) == 0);
    CHECK(reveal(0.2) == 1);

    // English places the sound at 8, but the crossed cue stays crossed.
    REQUIRE(session->commit_locale("en").diagnostics.empty());
    REQUIRE(session->reconcile_committed_locale_cues().diagnostics.empty());
    CHECK(reveal(0.2) == 1);
    CHECK(reveal(1.0) == 1);
}

TEST_CASE("locale commit re-realizes an active Scene choice without re-executing Lua")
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
    REQUIRE(published_view(started).scene->choice->prompt);
    CHECK(*published_view(started).scene->choice->prompt == "Choose a path.");
    REQUIRE(published_view(started).scene->choice->options.size() == 1);
    CHECK(published_view(started).scene->choice->options.front().label == "Pick Ada");
    auto initial_runs =
        runtime.evaluate_bool("lua_scene_choice_runs == 1", "localized-scene-choice-run-count");
    REQUIRE(initial_runs);
    CHECK(initial_runs.value());

    presentation.reject_reconcile = true;
    auto rejected = session->commit_locale("es");
    CHECK(rejected.disposition == runtime::RuntimeInputDisposition::Failed);
    CHECK(diagnostics_have_code(rejected.diagnostics, "presentation.test_reconcile_failed"));
    presentation.reject_reconcile = false;
    auto after_rejection = session->publish_initial_state();
    REQUIRE(after_rejection.diagnostics.empty());
    REQUIRE(after_rejection.publication);
    REQUIRE(after_rejection.publication->gameplay_ui.scene);
    REQUIRE(after_rejection.publication->gameplay_ui.scene->choice);
    REQUIRE(after_rejection.publication->gameplay_ui.scene->choice->prompt);
    CHECK(*after_rejection.publication->gameplay_ui.scene->choice->prompt == "Choose a path.");
    CHECK(after_rejection.publication->gameplay_ui.scene->choice->options.front().label ==
          "Pick Ada");

    auto changed = session->commit_locale("es");
    REQUIRE(changed.diagnostics.empty());
    REQUIRE(changed.publication);
    REQUIRE(changed.publication->gameplay_ui.scene);
    REQUIRE(changed.publication->gameplay_ui.scene->choice);
    REQUIRE(changed.publication->gameplay_ui.scene->choice->prompt);
    CHECK(*changed.publication->gameplay_ui.scene->choice->prompt == "Elige un camino.");
    REQUIRE(changed.publication->gameplay_ui.scene->choice->options.size() == 1);
    CHECK(changed.publication->gameplay_ui.scene->choice->options.front().label == "Elige Ada");
    auto unchanged_runs =
        runtime.evaluate_bool("lua_scene_choice_runs == 1", "localized-scene-choice-run-count");
    REQUIRE(unchanged_runs);
    CHECK(unchanged_runs.value());

    const auto slot = core::TypedSaveSlotId::manual(3);
    auto saved = dispatch_settled(*session, core::SaveRuntimeInput{.slot = slot});
    REQUIRE(saved.diagnostics.empty());
    auto checkpoint = saves.read_checkpoint(slot);
    REQUIRE(checkpoint);
    const auto checkpoint_json =
        noveltea::core::json_access::parse(checkpoint.value_if()->encoded_save).value();
    CHECK(checkpoint_json["presentation"]["activeChoice"]["prompt"] == "Choose a path.");
    CHECK(checkpoint_json["presentation"]["activeChoice"]["options"][0]["label"] == "Pick Ada");
    REQUIRE(checkpoint_json["presentation"]["activeChoice"]["localizedPrompt"].is_object());
    REQUIRE(checkpoint_json["presentation"]["activeChoice"]["options"][0]["localizedMessage"]
                .is_object());

    auto restored = runtime::RuntimeSession::restore(
        project, runtime, test_support::presentation_model(), presentation, saves, slot, "en", {});
    REQUIRE(restored);
    auto publication = (*restored.value_if())->publish_initial_state();
    REQUIRE(publication.diagnostics.empty());
    REQUIRE(publication.publication);
    REQUIRE(publication.publication->gameplay_ui.scene);
    REQUIRE(publication.publication->gameplay_ui.scene->choice);
    REQUIRE(publication.publication->gameplay_ui.scene->choice->prompt);
    CHECK(*publication.publication->gameplay_ui.scene->choice->prompt == "Choose a path.");
    CHECK(publication.publication->gameplay_ui.scene->choice->options.front().label == "Pick Ada");
    auto restored_runs =
        runtime.evaluate_bool("lua_scene_choice_runs == 1", "localized-scene-choice-run-count");
    REQUIRE(restored_runs);
    CHECK(restored_runs.value());
}

TEST_CASE(
    "locale commit re-realizes an active Lua-managed Dialogue choice without re-executing Lua")
{
    auto project = make_localized_lua_dialogue_choice_project();
    test_support::MemoryScriptSource sources;
    ScriptRuntime runtime;
    REQUIRE(runtime.initialize({&sources}));
    prepare_project_scripts(runtime, project);
    const auto* dialogue_definition =
        project.find_dialogue(core::DialogueId::create("intro").value());
    REQUIRE(dialogue_definition);
    REQUIRE(dialogue_definition->program.edges.size() == 1);
    const auto* choice_edge = std::get_if<core::compiled::DialogueChoiceEdge>(
        &dialogue_definition->program.edges.front());
    REQUIRE(choice_edge);
    CHECK(choice_edge->logged);
    CHECK(dialogue_definition->settings.log_mode == core::compiled::DialogueLogMode::Everything);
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
    REQUIRE(published_view(started).dialogue->choice->options.size() == 1);
    CHECK(published_view(started).dialogue->choice->options.front().label == "Choose Ada");
    auto initial_runs = runtime.evaluate_bool("lua_choice_runs == 1", "localized-choice-run-count");
    REQUIRE(initial_runs);
    CHECK(initial_runs.value());

    auto changed = session->commit_locale("es");
    REQUIRE(changed.diagnostics.empty());
    REQUIRE(changed.publication);
    REQUIRE(changed.publication->gameplay_ui.dialogue);
    REQUIRE(changed.publication->gameplay_ui.dialogue->choice);
    REQUIRE(changed.publication->gameplay_ui.dialogue->choice->options.size() == 1);
    CHECK(changed.publication->gameplay_ui.dialogue->choice->options.front().label == "Elige Ada");
    const auto edge = changed.publication->gameplay_ui.dialogue->choice->options.front().edge;
    auto unchanged_runs =
        runtime.evaluate_bool("lua_choice_runs == 1", "localized-choice-run-count");
    REQUIRE(unchanged_runs);
    CHECK(unchanged_runs.value());

    const auto choice_slot = core::TypedSaveSlotId::manual(3);
    auto choice_saved = dispatch_settled(*session, core::SaveRuntimeInput{.slot = choice_slot});
    REQUIRE(choice_saved.diagnostics.empty());
    auto choice_checkpoint = saves.read_checkpoint(choice_slot);
    REQUIRE(choice_checkpoint);
    const auto choice_json =
        noveltea::core::json_access::parse(choice_checkpoint.value_if()->encoded_save).value();
    REQUIRE(choice_json["presentation"]["activeChoice"]["options"].size() == 1);
    CHECK(choice_json["presentation"]["activeChoice"]["options"][0]["label"] == "Choose Ada");
    REQUIRE(
        choice_json["presentation"]["activeChoice"]["options"][0]["localizedMessage"].is_object());

    auto selected =
        session->dispatch(core::RuntimeInputMessage{core::SelectDialogueChoiceInput{edge}});
    REQUIRE(selected.diagnostics.empty());
    REQUIRE(selected.publication);

    const auto log_slot = core::TypedSaveSlotId::manual(4);
    auto log_saved = dispatch_settled(*session, core::SaveRuntimeInput{.slot = log_slot});
    REQUIRE(log_saved.diagnostics.empty());
    auto log_checkpoint = saves.read_checkpoint(log_slot);
    REQUIRE(log_checkpoint);
    const auto log_json =
        noveltea::core::json_access::parse(log_checkpoint.value_if()->encoded_save).value();
    REQUIRE(log_json["textLog"].size() == 1);
    CHECK(log_json["textLog"][0]["text"] == "Choose Ada");
    REQUIRE(log_json["textLog"][0]["localizedMessage"].is_object());

    auto english_again = session->commit_locale("en");
    REQUIRE(english_again.diagnostics.empty());
    REQUIRE(english_again.publication);
    REQUIRE(english_again.publication->gameplay_ui.text_log.entries.size() == 1);
    CHECK(english_again.publication->gameplay_ui.text_log.entries.front().text == "Choose Ada");

    auto restored =
        runtime::RuntimeSession::restore(project, runtime, test_support::presentation_model(),
                                         presentation, saves, choice_slot, "en", {});
    REQUIRE(restored);
    auto restored_publication = (*restored.value_if())->publish_initial_state();
    REQUIRE(restored_publication.diagnostics.empty());
    REQUIRE(restored_publication.publication);
    REQUIRE(restored_publication.publication->gameplay_ui.dialogue);
    REQUIRE(restored_publication.publication->gameplay_ui.dialogue->choice);
    REQUIRE(restored_publication.publication->gameplay_ui.dialogue->choice->options.size() == 1);
    CHECK(restored_publication.publication->gameplay_ui.dialogue->choice->options.front().label ==
          "Choose Ada");
    auto restore_runs = runtime.evaluate_bool("lua_choice_runs == 1", "localized-choice-run-count");
    REQUIRE(restore_runs);
    CHECK(restore_runs.value());
}

TEST_CASE("checkpoint restore re-realizes captured Lua Message text in the current locale without "
          "re-executing Lua")
{
    auto project = make_localized_lua_dialogue_project();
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
    REQUIRE(published_view(started).dialogue->line);
    CHECK(published_view(started).dialogue->line->text == "Hello Ada");
    REQUIRE(runtime.evaluate_bool("lua_localized_runs == 1", "localized-restore-run-count"));
    CHECK(runtime.evaluate_bool("lua_localized_runs == 1", "localized-restore-run-count").value());

    const auto slot = core::TypedSaveSlotId::manual(1);
    auto saved = dispatch_settled(*session, core::SaveRuntimeInput{.slot = slot});
    REQUIRE(saved.diagnostics.empty());
    auto english_checkpoint = saves.read_checkpoint(slot);
    REQUIRE(english_checkpoint);
    const auto english_json =
        noveltea::core::json_access::parse(english_checkpoint.value_if()->encoded_save).value();
    REQUIRE(english_json["presentation"]["presentedText"]["localizedMessage"].is_object());
    CHECK(english_json["presentation"]["presentedText"]["text"] == "Hello Ada");
    REQUIRE(english_json["flowStack"][0]["window"]["entries"].size() == 1);
    CHECK(english_json["flowStack"][0]["window"]["entries"][0]["rawText"] == "Hello Ada");
    REQUIRE(published_view(started).dialogue->window_entries.size() == 1);
    CHECK(published_view(started).dialogue->window_entries.front().text == "Hello Ada");

    auto localized = session->commit_locale("es");
    REQUIRE(localized.diagnostics.empty());
    REQUIRE(localized.publication);
    REQUIRE(localized.publication->gameplay_ui.dialogue);
    REQUIRE(localized.publication->gameplay_ui.dialogue->line);
    CHECK(localized.publication->gameplay_ui.dialogue->line->text == "Hola Ada");
    REQUIRE(localized.publication->gameplay_ui.dialogue->window_entries.size() == 1);
    CHECK(localized.publication->gameplay_ui.dialogue->window_entries.front().text == "Hola Ada");
    const auto spanish_slot = core::TypedSaveSlotId::manual(2);
    auto spanish_saved = dispatch_settled(*session, core::SaveRuntimeInput{.slot = spanish_slot});
    REQUIRE(spanish_saved.diagnostics.empty());
    auto spanish_checkpoint = saves.read_checkpoint(spanish_slot);
    REQUIRE(spanish_checkpoint);
    const auto spanish_json =
        noveltea::core::json_access::parse(spanish_checkpoint.value_if()->encoded_save).value();
    CHECK(spanish_json["presentation"]["presentedText"]["text"] == "Hello Ada");
    CHECK(spanish_json["presentation"]["presentedText"]["localizedMessage"] ==
          english_json["presentation"]["presentedText"]["localizedMessage"]);

    auto restored = runtime::RuntimeSession::restore(
        project, runtime, test_support::presentation_model(), presentation, saves, slot, "es", {});
    REQUIRE(restored);
    auto publication = (*restored.value_if())->publish_initial_state();
    REQUIRE(publication.diagnostics.empty());
    REQUIRE(publication.publication);
    REQUIRE(publication.publication->gameplay_ui.dialogue);
    REQUIRE(publication.publication->gameplay_ui.dialogue->line);
    CHECK(publication.publication->gameplay_ui.locale.active_locale == "es");
    CHECK(publication.publication->gameplay_ui.dialogue->line->text == "Hola Ada");
    REQUIRE(publication.publication->gameplay_ui.dialogue->window_entries.size() == 1);
    CHECK(publication.publication->gameplay_ui.dialogue->window_entries.front().text == "Hola Ada");
    auto unchanged_runs =
        runtime.evaluate_bool("lua_localized_runs == 1", "localized-restore-run-count");
    REQUIRE(unchanged_runs);
    CHECK(unchanged_runs.value());
}

TEST_CASE("checkpoint restore uses the current runtime locale rather than saved locale state")
{
    Fixture fixture;
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    REQUIRE(fixture.session->commit_locale("es").diagnostics.empty());

    auto saved = dispatch_settled(*fixture.session,
                                  core::SaveRuntimeInput{.slot = core::TypedSaveSlotId::manual(1)});
    REQUIRE(saved.diagnostics.empty());

    auto restored = runtime::RuntimeSession::restore(
        fixture.project, fixture.script_port, test_support::presentation_model(),
        fixture.presentation, fixture.saves, core::TypedSaveSlotId::manual(1), "en",
        fixture.runtime_budget);
    REQUIRE(restored);
    auto publication = (*restored.value_if())->publish_initial_state();
    REQUIRE(publication.diagnostics.empty());
    REQUIRE(publication.publication);
    CHECK(publication.publication->gameplay_ui.locale.active_locale == "en");
}

TEST_CASE("On Game Ready observes the requested runtime locale before candidate construction")
{
    Fixture fixture;
    REQUIRE(fixture.script_port.ready_locales == std::vector<std::string>{"en"});

    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto slot = core::TypedSaveSlotId::manual(18);
    REQUIRE(
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::SaveRuntimeInput{slot}})
            .diagnostics.empty());

    auto spanish = test_support::create_runtime_session(fixture.project, fixture.script_port,
                                                        fixture.presentation, fixture.saves, "es",
                                                        fixture.runtime_budget);
    REQUIRE(spanish);
    REQUIRE(fixture.script_port.ready_locales.size() == 2);
    CHECK(fixture.script_port.ready_locales.back() == "es");

    auto restored = runtime::RuntimeSession::restore(
        fixture.project, fixture.script_port, test_support::presentation_model(),
        fixture.presentation, fixture.saves, slot, "en", fixture.runtime_budget);
    REQUIRE(restored);
    REQUIRE(fixture.script_port.ready_locales.size() == 3);
    CHECK(fixture.script_port.ready_locales.back() == "en");
}

TEST_CASE("runtime Lua exposes the active locale as a read-only Game query")
{
    Fixture fixture;
    REQUIRE(fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    REQUIRE(execute_session_lua(fixture, "locale_value = assert(Game.locale())", "typed-locale"));
    auto initial = fixture.runtime.evaluate_string("locale_value", "typed-locale-value");
    REQUIRE(initial);
    CHECK(initial.value() == "en");

    REQUIRE(fixture.session->commit_locale("es").diagnostics.empty());
    REQUIRE(
        execute_session_lua(fixture, "locale_value = assert(Game.locale())", "typed-locale-es"));
    auto changed = fixture.runtime.evaluate_string("locale_value", "typed-locale-es-value");
    REQUIRE(changed);
    CHECK(changed.value() == "es");
}

} // namespace noveltea::script::test
