#include "typed_runtime_session_fixture.hpp"

#include "noveltea/runtime/runtime_command_gateway.hpp"
#include "runtime_test_services.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>

namespace noveltea::script::test {
using namespace runtime_session_fixture;

TEST_CASE("runtime Lua Audio Filter mutations and queries preserve owner scope and fade intent")
{
    Fixture fixture;
    REQUIRE(execute_session_lua(fixture, R"(
        local music = {kind='bus', purpose='music'}
        local ok, err = audio.set_filter(music, {kind='low-pass', cutoff_hz=800})
        assert(ok and err == nil)
        assert(audio.set_filter('radio', {kind='high-pass', cutoff_hz=150, order=4}))
        assert(audio.set_filter(music, {kind='reverb', room_size=0.6, damping=0.2}))
        assert(not audio.set_filter({kind='bus', purpose='ui-sound'}, {kind='low-pass', cutoff_hz=200}))
        assert(not audio.set_filter(music, {kind='low-pass', cutoff_hz=19}))
        assert(not audio.set_filter(music, {kind='low-pass', cutoff_hz=200, order=3}))
        assert(not audio.set_filter(music, {kind='low-pass', cutoff_hz='200'}))
        assert(not audio.set_filter(music, {kind='low-pass', cutoff_hz=200, wet=2}))
        assert(not audio.set_filter(music, {kind='low-pass', cutoff_hz=200, unknown=true}))
        assert(not audio.set_filter(music, {kind='low-pass', cutoff_hz=200}, {fade_ms=30001}))
        assert(not audio.clear_filter(music, 'all'))
        local bad, e = audio.filter_state(music, nil, {scope='bogus'})
        assert(bad == nil and e ~= nil)
    )",
                                "audio-filter-mutation"));
    auto published = dispatch_settled(
        *fixture.session,
        core::SetVariableDebugInput{make_id<core::PropertyIdTag>("count"), std::int64_t{2}});
    REQUIRE(published.diagnostics.empty());
    REQUIRE(fixture.session->presentation_state().desired_audio_filters().size() == 3);
    REQUIRE(execute_session_lua(fixture, R"(
        local music = {kind='bus', purpose='music'}
        local filter, err = audio.filter_state(music, 'low-pass')
        assert(filter and err == nil and filter.cutoff_hz == 800 and filter.order == 2 and filter.wet == 1)
        local filters, e = audio.filter_state(music)
        assert(e == nil and filters['low-pass'] and filters.reverb)
        assert(filters.reverb.wet == 0.35 and filters.reverb.width == 1)
        local absent, absent_error = audio.filter_state('radio', 'high-pass')
        assert(absent == nil and absent_error == nil)
        local empty = audio.filter_state('radio', nil)
        assert(type(empty) == 'table' and next(empty) == nil)
        local stored = audio.filter_state('radio', nil, {scope='owner'})
        assert(stored['high-pass'].cutoff_hz == 150 and stored['high-pass'].order == 4)
        assert(audio.set_loop('radio', 'audio-voice', 'ambience'))
        assert(audio.set_filter(music, {kind='low-pass', cutoff_hz=600}))
        assert(audio.set_filter(music, {kind='low-pass', cutoff_hz=300, wet=0.7}, {fade_ms=180}))
    )",
                                "audio-filter-query"));
    published = dispatch_settled(
        *fixture.session,
        core::SetVariableDebugInput{make_id<core::PropertyIdTag>("count"), std::int64_t{3}});
    REQUIRE(published.diagnostics.empty());
    CHECK(std::ranges::any_of(fixture.presentation.reconciled_snapshots, [](const auto& snapshot) {
        return std::ranges::any_of(snapshot.audio_filter_transitions, [](const auto& hint) {
            return hint.kind == core::AudioFilterKind::LowPass && hint.fade_ms == 180 &&
                   hint.from && hint.to &&
                   std::get<core::AudioPassFilter>(hint.from->params).cutoff_hz == 800 &&
                   std::get<core::AudioPassFilter>(hint.to->params).cutoff_hz == 300;
        });
    }));
    REQUIRE(execute_session_lua(fixture, R"(
        local filter = audio.filter_state({kind='instance', instance_id='radio', instance_owner='session'}, 'high-pass')
        assert(filter and filter.cutoff_hz == 150)
        assert(audio.clear_filter({kind='bus', purpose='music'}, nil, {fade_ms=90}))
    )",
                                "audio-filter-clear"));
    published = dispatch_settled(
        *fixture.session,
        core::SetVariableDebugInput{make_id<core::PropertyIdTag>("count"), std::int64_t{4}});
    REQUIRE(published.diagnostics.empty());
    REQUIRE(fixture.session->presentation_state().desired_audio_filters().size() == 1);
    CHECK(std::ranges::any_of(fixture.presentation.reconciled_snapshots, [](const auto& snapshot) {
        return std::ranges::any_of(snapshot.audio_filter_transitions, [](const auto& hint) {
            return hint.kind == core::AudioFilterKind::LowPass && hint.fade_ms == 90 && hint.from &&
                   !hint.to;
        });
    }));
    REQUIRE(execute_session_lua(fixture, R"(
        local filters, err = audio.filter_state({kind='bus', purpose='music'})
        assert(err == nil and next(filters) == nil)
    )",
                                "audio-filter-cleared"));
}

TEST_CASE("runtime audio seek replay returns a recorded receipt without touching the backend",
          "[audio-seek]")
{
    Fixture fixture;
    REQUIRE(fixture.session->dispatch(core::RuntimeInputMessage{core::BeginPlaybackInput{}})
                .diagnostics.empty());
    REQUIRE(execute_session_lua(fixture,
                                "local receipt, err = audio.seek('voice', 500); "
                                "assert(receipt and receipt.matched == 2 and err == nil)",
                                "audio-seek-record"));
    REQUIRE(fixture.presentation.audio_seeks.size() == 1);
    REQUIRE(fixture.session->dispatch(core::RuntimeInputMessage{core::EndPlaybackInput{}})
                .diagnostics.empty());
    REQUIRE(fixture.session->dispatch(core::RuntimeInputMessage{core::ReplayPlaybackInput{}})
                .diagnostics.empty());
    REQUIRE(execute_session_lua(
        fixture,
        "local receipt, err = audio.seek('voice', 500); "
        "assert(receipt and receipt.matched == 2 and err == nil); "
        "receipt, err = audio.seek('voice', 500); assert(receipt == nil and err ~= nil)",
        "audio-seek-replay"));
    CHECK(fixture.presentation.audio_seeks.size() == 1);
}

TEST_CASE("semantic audio replay rebinds recorded completion and cancellation to the new waiter",
          "[audio-seek]")
{
    const bool cancel = GENERATE(false, true);
    const auto amend = [](jsoncons::json& document) {
        auto& opening = document.at("definitions").at("scenes").at(1);
        opening["program"]["events"] = scene_events(jsoncons::json::array({jsoncons::json::object(
            {{"id", "lua"},
             {"kind", "run-lua"},
             {"autosaveSafePoint", false},
             {"mayYield", true},
             {"source", "local ok, err = audio.play_and_wait('audio-voice', 'voice'); "
                        "assert(ok and err == nil); Game.set_prop('count', 50)"}})}));
    };
    const auto count = make_id<core::PropertyIdTag>("count");
    Fixture live("scene-program.json", {}, amend);
    REQUIRE(live.session->dispatch(core::BeginPlaybackInput{}).diagnostics.empty());
    REQUIRE(live.session->dispatch(core::StartRuntimeInput{}).diagnostics.empty());
    REQUIRE(live.presentation.audio_operations.size() == 1);
    const auto awaited = live.presentation.audio_operations.front();
    REQUIRE(awaited.completion_owner);
    REQUIRE(awaited.completion);
    const auto live_input = cancel
                                ? core::RuntimeInputMessage{core::CancelAudioInput{
                                      awaited.id, *awaited.completion_owner, *awaited.completion}}
                                : core::RuntimeInputMessage{core::CompleteAudioInput{
                                      awaited.id, *awaited.completion_owner, *awaited.completion}};
    REQUIRE(live.session->dispatch(live_input).diagnostics.empty());
    const auto after = live.session->gateway().global_property(count).value();
    CHECK(after == core::RuntimeValue{std::int64_t{cancel ? 2 : 50}});
    REQUIRE(live.session->recorded_audio_boundaries().size() == 1);
    const auto recorded = live.session->recorded_audio_boundaries().front().input;
    CHECK(recorded.outcome ==
          (cancel ? core::AudioBoundaryOutcome::Cancelled : core::AudioBoundaryOutcome::Completed));

    Fixture replay("scene-program.json", {}, amend);
    // Consume an unrelated disposable operation ID before Replay; the
    // semantic recording must not contain or depend on old session handles.
    REQUIRE(execute_session_lua(replay, "assert(audio.play_ui('audio-voice'))", "unrelated-audio"));
    REQUIRE(replay.session
                ->dispatch(core::ReplayPlaybackInput{live.session->recorded_audio_seek_receipts()})
                .diagnostics.empty());
    REQUIRE(replay.session->dispatch(core::StartRuntimeInput{}).diagnostics.empty());
    REQUIRE(replay.presentation.audio_operations.size() == 2);
    const auto rebound = replay.presentation.audio_operations.back();
    REQUIRE(rebound.id != awaited.id);
    REQUIRE(rebound.completion_owner);
    REQUIRE(rebound.completion);
    CHECK_FALSE(replay.session->dispatch(live_input).accepted());
    const auto early_live =
        core::CompleteAudioInput{rebound.id, *rebound.completion_owner, *rebound.completion};
    CHECK_FALSE(replay.session->dispatch(early_live).accepted());
    auto wrong = recorded;
    ++wrong.operation.ordinal;
    CHECK_FALSE(replay.session->dispatch(wrong).accepted());
    REQUIRE(replay.presentation.replayed_audio.empty());
    REQUIRE(replay.session->dispatch(recorded).diagnostics.empty());
    CHECK(replay.session->gateway().global_property(count).value() == after);
    REQUIRE(replay.presentation.replayed_audio.size() == 1);
    CHECK(replay.presentation.replayed_audio.front().first == rebound.id);
    CHECK(replay.presentation.replayed_audio.front().second == recorded.outcome);
    CHECK_FALSE(replay.session->dispatch(recorded).accepted());
}

TEST_CASE(
    "runtime Lua audio emits typed operations and awaited completion resumes exact invocation",
    "[speech-signal]")
{
    Fixture immediate;
    REQUIRE(execute_session_lua(
        immediate,
        "local ok, err = audio.set_music('audio-voice', "
        "{fade_in_ms=10, fade_out_ms=20, gain=0.6, start_ms=120, "
        "loop_range={startMs=200,endMs=900}}); assert(ok and err == nil)\n"
        "ok, err = audio.play('audio-voice', 'voice', "
        "{fade_ms=25, gain=0.5, start_ms=75, speaker='hero', speech_sync=false, duck=false}); "
        "assert(ok and "
        "err == nil)\n"
        "assert(not audio.play('audio-voice', 'voice', {start_ms=-1}))\n"
        "assert(not audio.play('audio-voice', 'voice', {start_ms=1.5}))\n"
        "assert(not audio.play('audio-voice', 'voice', {start_ms=math.huge}))\n"
        "assert(not audio.play('audio-voice', 'voice', {loop_range='full'}))\n"
        "assert(not audio.set_music('audio-voice', {loop_range={startMs=900,endMs=200}}))\n"
        "assert(not audio.set_music('audio-voice', "
        "{loop_range={startMs=200,endMs=900,extra=true}}))\n"
        "ok, err = audio.play('audio-voice', 'voice', {speaker='missing'}); assert(not ok and err "
        "~= nil)\n"
        "ok, err = audio.play('audio-voice', 'voice', {speaker=42}); assert(not ok and err ~= "
        "nil)\n"
        "ok, err = audio.play('audio-voice', 'voice', {speech_sync='false'}); assert(not ok and "
        "err ~= nil)\n"
        "ok, err = audio.play('audio-voice', 'sound-effect', {speaker='hero'}); assert(not ok and "
        "err ~= nil)\n"
        "ok, err = audio.play('audio-voice', 'voice', {duck=1}); assert(not ok and err ~= nil)\n"
        "ok, err = audio.play('audio-voice', 'sound-effect', {duck=false}); assert(not ok and err "
        "~= nil)\n"
        "ok, err = audio.play('missing', 'voice'); assert(not ok and err ~= nil)\n"
        "ok, err = audio.play('image-main', 'voice'); assert(not ok and err ~= nil)\n"
        "ok, err = audio.play_ui('audio-voice'); assert(ok and err == nil)",
        "typed-audio-immediate"));
    auto settled = immediate.session->dispatch(core::RuntimeInputMessage{
        core::SetVariableDebugInput{make_id<core::PropertyIdTag>("count"), std::int64_t{2}}});
    REQUIRE(settled.diagnostics.empty());
    REQUIRE(execute_session_lua(
        immediate,
        "local state, err = audio.state('background-music'); assert(state and err == nil)\n"
        "assert(state.asset == 'audio-voice' and state.purpose == 'music' and "
        "state.gain == 0.6 and state.fade_in_ms == 10 and state.fade_out_ms == 20); "
        "assert(state.loop_range.startMs == 200 and state.loop_range.endMs == 900 and "
        "state.start_ms == nil)",
        "typed-audio-desired-state"));
    REQUIRE(execute_session_lua(immediate, R"(
        local receipt, err = noveltea.audio.seek('background-music', 200)
        assert(receipt and receipt.ok and receipt.matched == 1 and err == nil)
        receipt, err = audio.seek({instance='background-music', owner='session'}, 300)
        assert(receipt and receipt.matched == 1 and err == nil)
        receipt, err = audio.seek({purpose='voice'}, 400)
        assert(receipt and receipt.matched == 2 and err == nil)
        receipt, err = audio.seek('missing-instance', 200)
        assert(receipt == nil and err ~= nil)
        for _, time in ipairs({-1, 1.5, math.huge, 0/0, '200'}) do
            receipt, err = audio.seek('voice', time)
            assert(receipt == nil and err ~= nil)
        end
        receipt, err = audio.seek({purpose='voice', instance='background-music'}, 100)
        assert(receipt == nil and err ~= nil)
    )",
                                "typed-audio-seek"));
    REQUIRE(immediate.presentation.audio_seeks.size() == 3);
    const auto& seek = immediate.presentation.audio_seeks.front();
    CHECK(seek.time_ms == 200);
    CHECK(std::holds_alternative<core::DesiredAudioOperationTarget>(seek.target));
    CHECK(immediate.presentation.audio_seeks[1].generation > seek.generation);
    CHECK(std::holds_alternative<core::AudioPurposeOperationTarget>(
        immediate.presentation.audio_seeks.back().target));
    auto emitted = immediate.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(emitted.diagnostics.empty());
    REQUIRE(immediate.presentation.audio_operations.size() == 2);
    const auto* immediate_operation = &immediate.presentation.audio_operations.front();
    CHECK(immediate_operation->action == core::compiled::AudioAction::FadeIn);
    CHECK(immediate_operation->purpose == core::compiled::AudioPurpose::Voice);
    CHECK_FALSE(immediate_operation->duck);
    CHECK(immediate_operation->asset == make_id<core::AssetIdTag>("audio-voice"));
    REQUIRE(immediate_operation->audio_owner);
    CHECK(immediate_operation->causality == core::compiled::AudioCausality::Causal);
    CHECK(immediate_operation->pause_policy == core::compiled::AudioPausePolicy::Gameplay);
    CHECK(immediate_operation->start_ms == 75);
    CHECK(immediate_operation->speaker == make_id<core::CharacterIdTag>("hero"));
    CHECK_FALSE(immediate_operation->speech_sync);
    CHECK_FALSE(immediate_operation->completion_owner);
    CHECK_FALSE(immediate_operation->completion);
    CHECK(std::holds_alternative<core::NewAudioPlaybackTarget>(immediate_operation->target));
    const auto& ui_operation = immediate.presentation.audio_operations.back();
    CHECK(ui_operation.action == core::compiled::AudioAction::Play);
    CHECK(ui_operation.purpose == core::compiled::AudioPurpose::UiSound);
    CHECK(ui_operation.asset == make_id<core::AssetIdTag>("audio-voice"));
    REQUIRE(ui_operation.audio_owner);
    CHECK(ui_operation.causality == core::compiled::AudioCausality::Disposable);
    CHECK(ui_operation.pause_policy == core::compiled::AudioPausePolicy::Unscaled);
    CHECK_FALSE(ui_operation.completion_owner);
    CHECK_FALSE(ui_operation.completion);
    CHECK(std::holds_alternative<core::NewAudioPlaybackTarget>(ui_operation.target));

    auto document = load_document("scene-program.json");
    auto& opening = document.at("definitions").at("scenes").at(1);
    opening["program"]["events"] = scene_events(jsoncons::json::array({jsoncons::json::object(
        {{"id", "lua"},
         {"kind", "run-lua"},
         {"autosaveSafePoint", false},
         {"mayYield", true},
         {"source", "local ok, err = audio.play_and_wait('audio-voice', 'voice', {gain=0.4, "
                    "start_ms=50, speaker='hero', duck=false}); "
                    "assert(ok and err == nil); Game.set_prop('count', 50); "
                    "ok, err = audio.stop_and_wait('voice', {fade_ms=5}); "
                    "assert(ok and err == nil); Game.set_prop('count', 77)"}})}));
    auto project = decode_document(std::move(document), "typed-audio-await.json");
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

    auto blocked = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(blocked.diagnostics.empty());
    REQUIRE(presentation.audio_operations.size() == 1);
    const auto* awaited = &presentation.audio_operations.front();
    CHECK(awaited->start_ms == 50);
    CHECK(awaited->speaker == make_id<core::CharacterIdTag>("hero"));
    CHECK(awaited->speech_sync);
    CHECK_FALSE(awaited->duck);
    REQUIRE(awaited->completion_owner);
    REQUIRE(awaited->completion);
    REQUIRE(std::holds_alternative<core::ScriptInvocationHandle>(*awaited->completion));
    const auto owner = *awaited->completion_owner;
    const auto completion = *awaited->completion;
    const auto operation = awaited->id;

    auto stale = session->dispatch(core::RuntimeInputMessage{core::CompleteAudioInput{
        core::AudioOperationId::from_number(operation.number() + 1), owner, completion}});
    CHECK(stale.disposition == runtime::RuntimeInputDisposition::Failed);
    REQUIRE(stale.diagnostics.size() == 1);
    CHECK(stale.diagnostics.front().code == "runtime.stale_audio_completion");
    CHECK(session->gateway().global_property(make_id<core::PropertyIdTag>("count")).value() ==
          core::RuntimeValue{std::int64_t{2}});

    auto completed = session->dispatch(
        core::RuntimeInputMessage{core::CompleteAudioInput{operation, owner, completion}});
    REQUIRE(completed.diagnostics.empty());
    CHECK(session->gateway().global_property(make_id<core::PropertyIdTag>("count")).value() ==
          core::RuntimeValue{std::int64_t{50}});
    REQUIRE(presentation.audio_operations.size() == 2);
    const auto* second = &presentation.audio_operations.back();
    CHECK(second->action == core::compiled::AudioAction::FadeOut);
    REQUIRE(second->completion_owner);
    REQUIRE(second->completion);
    const auto second_operation = second->id;
    const auto second_owner = *second->completion_owner;
    const auto second_completion = *second->completion;
    auto stopped = session->dispatch(core::RuntimeInputMessage{
        core::CompleteAudioInput{second_operation, second_owner, second_completion}});
    REQUIRE(stopped.diagnostics.empty());
    CHECK(session->gateway().global_property(make_id<core::PropertyIdTag>("count")).value() ==
          core::RuntimeValue{std::int64_t{77}});
}

TEST_CASE("Scene-only Voice emits an attributed speech operation", "[speech-signal]")
{
    const bool speech_sync = GENERATE(true, false);
    auto document = load_document("scene-program.json");
    auto& events = document["definitions"]["scenes"][1]["program"]["events"];
    auto cue = jsoncons::json(events[6]["instruction"]);
    cue["speaker"] = jsoncons::json::object({{"kind", "character"}, {"id", "hero"}});
    cue["speechSync"] = speech_sync;
    events = scene_events(jsoncons::json::array({std::move(cue)}));
    auto project = decode_document(std::move(document), "scene-speech-attribution.json");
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
    const auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(presentation.audio_operations.size() == 1);
    const auto& operation = presentation.audio_operations.front();
    CHECK(operation.purpose == core::compiled::AudioPurpose::Voice);
    CHECK(operation.speaker == make_id<core::CharacterIdTag>("hero"));
    CHECK(operation.speech_sync == speech_sync);
}

TEST_CASE("A Scene cue with an unmounted spatial target faults before it waits or is dropped",
          "[spatial-audio]")
{
    const bool disposable = GENERATE(true, false);
    auto document = load_document("scene-program.json");
    auto& events = document["definitions"]["scenes"][1]["program"]["events"];
    auto cue = jsoncons::json(events[6]["instruction"]);
    cue["spatialBinding"] =
        jsoncons::json::object({{"kind", "scene-actor"}, {"slotId", "hero-slot"}});
    cue["waitForCompletion"] = !disposable;
    cue["causality"] = disposable ? "disposable" : "causal";
    events = scene_events(jsoncons::json::array(
        {std::move(cue), set_global_property_instruction("after-audio", "count", 9)}));
    auto project = decode_document(std::move(document), "scene-spatial-target.json");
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
    const auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    CHECK(presentation.audio_operations.empty());
    REQUIRE(started.diagnostics.size() == 1);
    CHECK(started.diagnostics.front().code == "runtime.audio_spatial_binding_unavailable");
    CHECK((started.diagnostics.front().severity == core::ErrorSeverity::Warning) == disposable);
    CHECK((started.disposition == runtime::RuntimeInputDisposition::Failed) == !disposable);
}

TEST_CASE("Dialogue cues resolve their spatial target before they wait", "[spatial-audio]")
{
    struct Case {
        const char* kind;
        const char* causality;
        bool mounted;
    };
    const auto item = GENERATE(
        Case{"voice", "", true}, Case{"voice", "", false}, Case{"sound-effect", "causal", true},
        Case{"sound-effect", "causal", false}, Case{"sound-effect", "disposable", false});
    CAPTURE(item.kind, item.causality, item.mounted);
    const bool voice = std::string_view{item.kind} == "voice";
    const bool disposable = std::string_view{item.causality} == "disposable";
    auto cue = jsoncons::json::parse(R"({"id":"bound","position":{"start":1,"order":0},
        "asset":{"kind":"asset","id":"audio-voice"},"pausePolicy":"gameplay","gain":1.0,"pan":0.0,
        "skipBehavior":"stop","spatialBinding":{"kind":"character-presentation",
        "actor":{"kind":"dialogue-slot","slotId":"speaker"}}})");
    cue["kind"] = item.kind;
    cue["waitForCompletion"] = !disposable;
    if (!voice) {
        cue["causality"] = item.causality;
        cue["synchronized"] = !disposable;
    }
    auto slots = jsoncons::json::parse(R"([{"id":"speaker","speakerSync":false,"initial":null}])");
    if (item.mounted)
        slots[0]["initial"] =
            jsoncons::json::parse(R"({"character":{"kind":"character","id":"hero"},
            "profileId":"stage","poseId":"default","expressionId":"neutral","appearanceId":null,
            "position":"left","offset":{"x":0,"y":0},"scale":1,"visible":true})");
    auto project = make_dialogue_cue_project(jsoncons::json::array({std::move(cue)}),
                                             "dialogue-binding.json", {}, "hero", std::move(slots));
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
    const auto view = *published_view(started).dialogue;
    const auto revealed = session->dispatch(core::RuntimeInputMessage{
        core::AdvanceDialogueRevealInput{view.frame, view.dialogue, *view.segment, 1.0, false}});
    if (item.mounted) {
        REQUIRE(revealed.diagnostics.empty());
        REQUIRE(presentation.audio_operations.size() == 1);
        const auto& operation = presentation.audio_operations.front();
        REQUIRE(operation.spatial);
        CHECK(std::holds_alternative<core::ActorAudioOrigin>(*operation.spatial->origin));
        // Placement changes neither who owns the sound nor how speech and waits work.
        CHECK(std::holds_alternative<core::DialoguePresentationOwner>(*operation.audio_owner));
        CHECK(operation.completion.has_value());
        CHECK(operation.speech_sync);
        CHECK(operation.duck);
        return;
    }
    CHECK(presentation.audio_operations.empty());
    REQUIRE(revealed.diagnostics.size() == 1);
    CHECK(revealed.diagnostics.front().code == "runtime.audio_spatial_binding_unavailable");
    CHECK((revealed.diagnostics.front().severity == core::ErrorSeverity::Warning) == disposable);
    CHECK((revealed.disposition == runtime::RuntimeInputDisposition::Failed) == !disposable);
}

TEST_CASE("Scene Audio Filter instructions commit and clear scoped overrides")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        auto& opening = document.at("definitions").at("scenes").at(1);
        const jsoncons::json bus = jsoncons::json::object({{"kind", "bus"}, {"purpose", "music"}});
        auto filter = [&](std::string id, std::string owner, double cutoff) {
            return jsoncons::json(jsoncons::json::object(
                {{"id", id},
                 {"kind", "audio-filter"},
                 {"owner", owner},
                 {"action", "upsert"},
                 {"target", bus},
                 {"filterKind", "low-pass"},
                 {"params",
                  jsoncons::json::object({{"cutoffHz", cutoff}, {"order", 2}, {"wet", 1.0}})},
                 {"fadeMs", 120}}));
        };
        opening["program"]["events"] = scene_events(jsoncons::json::array(
            {filter("session-filter", "runtime-session", 1800),
             filter("scene-filter", "invocation", 400),
             jsoncons::json::object({{"id", "wait"}, {"kind", "wait-input"}, {"skippable", true}}),
             jsoncons::json::object({{"id", "clear"},
                                     {"kind", "audio-filter"},
                                     {"owner", "invocation"},
                                     {"action", "remove"},
                                     {"target", bus},
                                     {"filterKind", "all"},
                                     {"params", nullptr},
                                     {"fadeMs", 250}}),
             jsoncons::json::object(
                 {{"id", "end"}, {"kind", "wait-input"}, {"skippable", true}})}));
    });
    auto result = fixture.session->dispatch(core::StartRuntimeInput{});
    REQUIRE(result.diagnostics.empty());
    for (int i = 0; i < 4; ++i) {
        result = fixture.session->dispatch(core::AdvanceTimeInput{});
        REQUIRE(result.diagnostics.empty());
    }
    const core::AudioFilterTarget target =
        core::AudioFilterBusTarget{core::compiled::AudioPurpose::Music};
    const auto& state = fixture.session->presentation_state();
    REQUIRE(state.desired_audio_filters().size() == 2);
    const auto* effective = state.effective_audio_filter(target, core::AudioFilterKind::LowPass);
    REQUIRE(effective);
    CHECK(std::get<core::AudioPassFilter>(effective->params).cutoff_hz == 400);
    const bool skipping = GENERATE(false, true);
    if (skipping) {
        fixture.presentation.reconciled_snapshots.clear();
        result = fixture.session->dispatch(core::FastForwardInput{});
        REQUIRE(result.diagnostics.empty());
        REQUIRE(state.desired_audio_filters().size() == 1);
        CHECK(std::ranges::any_of(
            fixture.presentation.reconciled_snapshots, [](const auto& snapshot) {
                return snapshot.snap_audio_filters &&
                       std::ranges::any_of(snapshot.audio_filter_transitions, [](const auto& hint) {
                           return hint.kind == core::AudioFilterKind::LowPass &&
                                  hint.fade_ms == 0 && hint.from && hint.to &&
                                  std::get<core::AudioPassFilter>(hint.to->params).cutoff_hz ==
                                      1800;
                       });
            }));
        return;
    }
    fixture.presentation.reject_reconcile = true;
    auto rejected = fixture.session->dispatch(core::ContinueInput{});
    CHECK_FALSE(rejected.diagnostics.empty());
    REQUIRE(state.desired_audio_filters().size() == 2);
    fixture.presentation.reject_reconcile = false;
    result = fixture.session->dispatch(core::AdvanceTimeInput{});
    REQUIRE(result.diagnostics.empty());
    REQUIRE(state.desired_audio_filters().size() == 1);
    effective = state.effective_audio_filter(target, core::AudioFilterKind::LowPass);
    REQUIRE(effective);
    CHECK(std::get<core::AudioPassFilter>(effective->params).cutoff_hz == 1800);
    CHECK(std::ranges::any_of(fixture.presentation.reconciled_snapshots, [](const auto& snapshot) {
        return std::ranges::any_of(snapshot.audio_filter_transitions, [](const auto& hint) {
            return hint.fade_ms == 250 && hint.from && hint.to &&
                   std::get<core::AudioPassFilter>(hint.from->params).cutoff_hz == 400 &&
                   std::get<core::AudioPassFilter>(hint.to->params).cutoff_hz == 1800;
        });
    }));
}

TEST_CASE("Phase 5B semantic checkpoint restores scoped filters and loop intent across rollback",
          "[phase5b][rollback]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        auto& opening = document.at("definitions").at("scenes").at(1);
        const auto text = [](const char* id) {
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
        const auto lua = [](const char* id, const char* source) {
            return jsoncons::json(jsoncons::json::object({{"id", id},
                                                          {"kind", "run-lua"},
                                                          {"autosaveSafePoint", false},
                                                          {"mayYield", false},
                                                          {"source", source}}));
        };
        opening["program"]["events"] = scene_events(jsoncons::json::array({
            lua("first-audio", R"(
                assert(audio.set_loop('radio', 'audio-voice', 'ambience',
                    {owner='session', start_ms=40, loop_range={startMs=100,endMs=900}}))
                local bus = {kind='bus', purpose='ambience'}
                assert(audio.set_filter(bus, {kind='low-pass', cutoff_hz=1800}, {owner='session'}))
                assert(audio.set_filter(bus, {kind='low-pass', cutoff_hz=400}, {owner='scene', fade_ms=200}))
                assert(audio.set_filter({kind='instance', instance_id='radio', instance_owner='session'},
                    {kind='high-pass', cutoff_hz=120}, {owner='scene'}))
            )"),
            lua("first-seek", R"(
                assert(audio.seek('radio', 300))
                assert(audio.play_ui('audio-voice'))
            )"),
            text("first"),
            lua("second-audio", R"(
                assert(audio.clear_filter({kind='bus', purpose='ambience'}, 'low-pass',
                    {owner='scene', fade_ms=300}))
                assert(audio.set_filter({kind='instance', instance_id='radio', instance_owner='session'},
                    {kind='high-pass', cutoff_hz=240}, {owner='scene', fade_ms=200}))
                assert(audio.set_loop('radio', 'audio-voice', 'ambience',
                    {owner='session', loop_range={startMs=200,endMs=800}}))
            )"),
            lua("second-seek", R"(
                assert(audio.seek('radio', 500))
            )"),
            text("second"),
        }));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const core::AudioFilterTarget bus =
        core::AudioFilterBusTarget{core::compiled::AudioPurpose::Ambience};
    const auto radio_id = make_id<core::DesiredAudioInstanceTag>("radio");
    const auto check_state = [&](const TypedRuntimeSession& session, bool first) {
        const auto& state = session.presentation_state();
        const core::PresentationOwner owner = state.session_presentation_owner();
        const core::AudioFilterTarget radio = core::AudioFilterInstanceTarget{owner, radio_id};
        const auto* bus_filter = state.effective_audio_filter(bus, core::AudioFilterKind::LowPass);
        REQUIRE(bus_filter);
        CHECK(std::get<core::AudioPassFilter>(bus_filter->params).cutoff_hz ==
              (first ? 400 : 1800));
        const auto* radio_filter =
            state.effective_audio_filter(radio, core::AudioFilterKind::HighPass);
        REQUIRE(radio_filter);
        CHECK(std::get<core::AudioPassFilter>(radio_filter->params).cutoff_hz ==
              (first ? 120 : 240));
        CHECK(std::holds_alternative<core::ScenePresentationOwner>(radio_filter->owner));
        const auto* loop = state.desired_audio(radio_id, owner);
        REQUIRE(loop);
        CHECK((loop->loop_range == core::compiled::AudioLoopOverride{
                                       first ? core::compiled::AudioLoopRange{100, 900}
                                             : core::compiled::AudioLoopRange{200, 800}}));
    };
    const auto check_dispatch = [](const runtime::RuntimeDispatchResult& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    const auto settle_checkpoint = [&](std::uint64_t id) {
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        for (unsigned tick = 0; tick < 16 && !history.find(id); ++tick)
            check_dispatch(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
        REQUIRE(history.find(id));
    };
    check_dispatch(dispatch_settled(*fixture.session, core::StartRuntimeInput{}));
    settle_checkpoint(1);
    check_state(*fixture.session, true);
    REQUIRE(fixture.presentation.audio_seeks.size() == 1);
    const auto slot = core::TypedSaveSlotId::manual(1);
    check_dispatch(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}));
    check_dispatch(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle_checkpoint(2);
    check_state(*fixture.session, false);
    REQUIRE(fixture.presentation.audio_seeks.size() == 2);
    const auto* target = fixture.session->rollback_target(core::RollbackInput{1});
    REQUIRE(target);

    ScriptRuntime rollback_runtime;
    REQUIRE(rollback_runtime.initialize({&fixture.sources}));
    prepare_project_scripts(rollback_runtime, fixture.project);
    RecordingScriptPort rollback_scripts{rollback_runtime};
    FakePresentationRuntime rollback_presentation;
    auto rewound = fixture.session->prepare_rollback_candidate(
        target->id, rollback_scripts, rollback_presentation, fixture.saves);
    REQUIRE(rewound);
    REQUIRE(rewound.value()->publish_initial_state().diagnostics.empty());
    check_state(*rewound.value(), true);
    CHECK(rollback_presentation.audio_seeks.empty());
    CHECK(rollback_presentation.audio_operations.empty());
    const auto* future = rewound.value()->rollback_target(core::RollforwardInput{1});
    REQUIRE(future);

    ScriptRuntime forward_runtime;
    REQUIRE(forward_runtime.initialize({&fixture.sources}));
    prepare_project_scripts(forward_runtime, fixture.project);
    RecordingScriptPort forward_scripts{forward_runtime};
    FakePresentationRuntime forward_presentation;
    auto forwarded = rewound.value()->prepare_rollback_candidate(
        future->id, forward_scripts, forward_presentation, fixture.saves);
    REQUIRE(forwarded);
    REQUIRE(forwarded.value()->publish_initial_state().diagnostics.empty());
    check_state(*forwarded.value(), false);
    CHECK(forward_presentation.audio_seeks.empty());
    CHECK(forward_presentation.audio_operations.empty());

    fixture.presentation.audio_seeks.clear();
    fixture.presentation.audio_operations.clear();
    commit_load_candidate(fixture, slot);
    check_state(*fixture.session, true);
    CHECK(fixture.presentation.audio_seeks.empty());
    CHECK(fixture.presentation.audio_operations.empty());
    const auto& loaded_state = fixture.session->presentation_state();
    const auto* loaded_loop =
        loaded_state.desired_audio(radio_id, loaded_state.session_presentation_owner());
    REQUIRE(loaded_loop);
    CHECK_FALSE(loaded_loop->start_ms);
}

TEST_CASE("Dialogue Audio Filter cues publish before later audio and roll back a rejected cue")
{
    auto project = make_dialogue_cue_project(
        jsoncons::json::array(
            {jsoncons::json::object(
                 {{"id", "muffle"},
                  {"kind", "audio-filter"},
                  {"position", jsoncons::json::object({{"start", 1}, {"order", 0}})},
                  {"action", "upsert"},
                  {"filterKind", "low-pass"},
                  {"target", jsoncons::json::object({{"kind", "bus"}, {"purpose", "voice"}})},
                  {"params",
                   jsoncons::json::object({{"cutoffHz", 500}, {"order", 2}, {"wet", 1.0}})},
                  {"fadeMs", 120}}),
             jsoncons::json::object(
                 {{"id", "voice"},
                  {"kind", "voice"},
                  {"position", jsoncons::json::object({{"start", 2}, {"order", 0}})},
                  {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "audio-voice"}})},
                  {"pausePolicy", "gameplay"},
                  {"gain", 1.0},
                  {"pan", 0.0},
                  {"waitForCompletion", false},
                  {"skipBehavior", "stop"}}),
             jsoncons::json::object(
                 {{"id", "clear"},
                  {"kind", "audio-filter"},
                  {"position", jsoncons::json::object({{"start", 4}, {"order", 0}})},
                  {"action", "remove"},
                  {"filterKind", "all"},
                  {"target", jsoncons::json::object({{"kind", "bus"}, {"purpose", "voice"}})},
                  {"params", nullptr},
                  {"fadeMs", 200}})}),
        "dialogue-cue-filter.json");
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
    auto started = session->dispatch(core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    // Dialogue scope is intentional for Audio Filters, not a new scope for
    // every presentation binding that happens to share the owner parser.
    runtime::RuntimeCapabilityIssuer issuer(session->gateway(), session->gateway().generation());
    auto caps = issuer.issue(runtime::RuntimeCapabilityProfile::GameplayScript);
    REQUIRE(caps);
    auto scope_check = runtime.invoke(
        runtime::ScriptInvocationRequest{.source = R"(
                local music = {kind='bus', purpose='music'}
                local filter, err = audio.filter_state(music, 'low-pass',
                    {owner='dialogue', scope='owner'})
                assert(filter == nil and err == nil)
                local ok, e = audio.set_music('audio-voice', {owner='dialogue'})
                assert(not ok and e ~= nil)
            )",
                                         .chunk_name = "audio-filter-dialogue-scope",
                                         .owner = std::nullopt,
                                         .invocation = std::nullopt,
                                         .source_context =
                                             session->gateway().current_source_context(),
                                         .result_kind = runtime::ScriptInvocationResultKind::None},
        *caps);
    REQUIRE(scope_check);
    REQUIRE(std::holds_alternative<runtime::ScriptInvocationCompleted>(*scope_check.value_if()));
    const auto& view = published_view(started);
    REQUIRE(view.dialogue);
    REQUIRE(view.dialogue->segment);
    const auto reveal = core::AdvanceDialogueRevealInput{
        view.dialogue->frame, view.dialogue->dialogue, *view.dialogue->segment, 0.5, false};
    presentation.reject_reconcile = true;
    auto rejected = session->dispatch(reveal);
    CHECK_FALSE(rejected.diagnostics.empty());
    CHECK(session->presentation_state().desired_audio_filters().empty());
    CHECK(presentation.audio_operations.empty());
    presentation.reject_reconcile = false;
    auto accepted = session->dispatch(reveal);
    REQUIRE(accepted.diagnostics.empty());
    REQUIRE(session->presentation_state().desired_audio_filters().size() == 1);
    CHECK(std::holds_alternative<core::DialoguePresentationOwner>(
        session->presentation_state().desired_audio_filters().front().owner));
    CHECK(presentation.audio_operations.size() == 1);
    auto repeated = session->dispatch(reveal);
    REQUIRE(repeated.diagnostics.empty());
    CHECK(presentation.audio_operations.size() == 1);
    auto skipped = reveal;
    skipped.progress = 1.0;
    skipped.skipping = true;
    presentation.reconciled_snapshots.clear();
    auto cleared = session->dispatch(skipped);
    REQUIRE(cleared.diagnostics.empty());
    CHECK(session->presentation_state().desired_audio_filters().empty());
    CHECK(std::ranges::any_of(presentation.reconciled_snapshots, [](const auto& snapshot) {
        return snapshot.snap_audio_filters &&
               std::ranges::any_of(snapshot.audio_filter_transitions, [](const auto& hint) {
                   return hint.from && !hint.to && hint.fade_ms == 0;
               });
    }));
    presentation.reconciled_snapshots.clear();
    auto continued = session->dispatch(core::ContinueInput{});
    REQUIRE(continued.diagnostics.empty());
    CHECK(std::ranges::none_of(presentation.reconciled_snapshots,
                               [](const auto& snapshot) { return snapshot.snap_audio_filters; }));
}

TEST_CASE("Dialogue reveal crosses audio cues exactly once and resumes after cancellation",
          "[speech-signal]")
{
    const bool speech_sync = GENERATE(true, false);
    auto project = make_dialogue_cue_project(
        jsoncons::json::array(
            {jsoncons::json::object(
                 {{"id", "sfx-before"},
                  {"kind", "sound-effect"},
                  {"position", jsoncons::json::object({{"start", 1}, {"order", 0}})},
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
                  {"position", jsoncons::json::object({{"start", 2}, {"order", 0}})},
                  {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "audio-voice"}})},
                  {"pausePolicy", "gameplay"},
                  {"gain", 0.75},
                  {"pan", -0.25},
                  {"waitForCompletion", true},
                  {"speechSync", speech_sync},
                  {"skipBehavior", "stop"}}),
             jsoncons::json::object(
                 {{"id", "sfx-after"},
                  {"kind", "sound-effect"},
                  {"position", jsoncons::json::object({{"start", 3}, {"order", 0}})},
                  {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "audio-voice"}})},
                  {"pausePolicy", "gameplay"},
                  {"gain", 0.5},
                  {"pan", 0.25},
                  {"waitForCompletion", false},
                  {"causality", "causal"},
                  {"synchronized", false},
                  {"skipBehavior", "suppress"}})}),
        "dialogue-cue-audio.json", {}, "hero");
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
    const auto& start_view = published_view(started);
    REQUIRE(start_view.dialogue);
    REQUIRE(start_view.dialogue->segment);
    const auto frame = start_view.dialogue->frame;
    const auto dialogue = start_view.dialogue->dialogue;
    const auto segment = *start_view.dialogue->segment;

    auto first = session->dispatch(core::RuntimeInputMessage{
        core::AdvanceDialogueRevealInput{frame, dialogue, segment, 0.2, false}});
    REQUIRE(first.diagnostics.empty());
    REQUIRE(presentation.audio_operations.size() == 1);
    CHECK(session->current_line_voice_operations().empty());
    CHECK(presentation.audio_operations.front().purpose ==
          core::compiled::AudioPurpose::SoundEffect);
    CHECK(presentation.audio_operations.front().causality ==
          core::compiled::AudioCausality::Disposable);
    REQUIRE(presentation.audio_operations.front().audio_owner);
    const auto* cue_owner = std::get_if<core::DialoguePresentationOwner>(
        &*presentation.audio_operations.front().audio_owner);
    REQUIRE(cue_owner != nullptr);
    CHECK(cue_owner->invocation == frame);
    CHECK(cue_owner->dialogue == dialogue);

    auto repeated = session->dispatch(core::RuntimeInputMessage{
        core::AdvanceDialogueRevealInput{frame, dialogue, segment, 0.2, false}});
    REQUIRE(repeated.diagnostics.empty());
    CHECK(presentation.audio_operations.size() == 1);

    auto voice = session->dispatch(core::RuntimeInputMessage{
        core::AdvanceDialogueRevealInput{frame, dialogue, segment, 1.0, false}});
    REQUIRE(voice.diagnostics.empty());
    if (speech_sync) {
        // A synchronized Voice cue's waitForCompletion gates Line completion without
        // blocking subsequent mid-line cues during that Voice's span.
        REQUIRE(presentation.audio_operations.size() == 3);
        const auto awaited = presentation.audio_operations[1];
        CHECK(awaited.purpose == core::compiled::AudioPurpose::Voice);
        CHECK(awaited.speaker == make_id<core::CharacterIdTag>("hero"));
        CHECK(awaited.speech_sync);
        CHECK(presentation.audio_operations[2].purpose ==
              core::compiled::AudioPurpose::SoundEffect);
        CHECK(presentation.audio_operations[2].causality == core::compiled::AudioCausality::Causal);
        REQUIRE(session->current_line_voice_operations().size() == 1);
        CHECK(session->current_line_voice_operations().front() == awaited.id);
        CHECK(awaited.gain == Catch::Approx(0.75));
        CHECK(awaited.pan == Catch::Approx(-0.25));
        REQUIRE(awaited.completion_owner);
        REQUIRE(awaited.completion);
        REQUIRE(std::holds_alternative<core::AudioFlowBlockerHandle>(*awaited.completion));
        CHECK_FALSE(published_view(voice).can_continue);
        CHECK(session->dispatch(core::ContinueInput{}).disposition ==
              runtime::RuntimeInputDisposition::Unhandled);

        auto cancelled = session->dispatch(core::RuntimeInputMessage{
            core::CancelAudioInput{awaited.id, *awaited.completion_owner, *awaited.completion}});
        REQUIRE(cancelled.diagnostics.empty());
        CHECK(presentation.audio_operations.size() == 3);
        CHECK(published_view(cancelled).can_continue);
        REQUIRE(session->current_line_voice_operations().size() == 1);
        CHECK(session->current_line_voice_operations().front() == awaited.id);
        REQUIRE(session->dispatch(core::ContinueInput{}).diagnostics.empty());
        CHECK(session->current_line_voice_operations().empty());
        return;
    }

    REQUIRE(presentation.audio_operations.size() == 2);
    const auto awaited = presentation.audio_operations.back();
    CHECK(awaited.purpose == core::compiled::AudioPurpose::Voice);
    CHECK(awaited.speaker == make_id<core::CharacterIdTag>("hero"));
    CHECK_FALSE(awaited.speech_sync);
    REQUIRE(session->current_line_voice_operations().size() == 1);
    CHECK(session->current_line_voice_operations().front() == awaited.id);
    CHECK(awaited.gain == Catch::Approx(0.75));
    CHECK(awaited.pan == Catch::Approx(-0.25));
    REQUIRE(awaited.completion_owner);
    REQUIRE(awaited.completion);
    REQUIRE(std::holds_alternative<core::AudioFlowBlockerHandle>(*awaited.completion));

    auto while_waiting = session->dispatch(core::RuntimeInputMessage{
        core::AdvanceDialogueRevealInput{frame, dialogue, segment, 1.0, false}});
    REQUIRE(while_waiting.diagnostics.empty());
    CHECK(presentation.audio_operations.size() == 2);

    auto cancelled = session->dispatch(core::RuntimeInputMessage{
        core::CancelAudioInput{awaited.id, *awaited.completion_owner, *awaited.completion}});
    REQUIRE(cancelled.diagnostics.empty());
    CHECK(presentation.audio_operations.size() == 2);

    auto resumed = session->dispatch(core::RuntimeInputMessage{
        core::AdvanceDialogueRevealInput{frame, dialogue, segment, 1.0, false}});
    REQUIRE(resumed.diagnostics.empty());
    REQUIRE(presentation.audio_operations.size() == 3);
    CHECK(presentation.audio_operations.back().purpose ==
          core::compiled::AudioPurpose::SoundEffect);
    CHECK(presentation.audio_operations.back().causality == core::compiled::AudioCausality::Causal);
    REQUIRE(session->current_line_voice_operations().size() == 1);
    CHECK(session->current_line_voice_operations().front() == awaited.id);
    REQUIRE(session->dispatch(core::ContinueInput{}).diagnostics.empty());
    CHECK(session->current_line_voice_operations().empty());
}

TEST_CASE("A Session loop follows one Room across visits, Save, Load and Rollback",
          "[spatial-audio][rollback]")
{
    // Both Rooms mount a Stage in slot "default" with a Node called "fountain".
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        document["settings"]["rollback"] =
            jsoncons::json::object({{"allowAcrossRoomTransitions", true}});
        for (auto& stage : document["stages"].array_range())
            if (stage["id"] == "room:start:default" || stage["id"] == "room:hall:default")
                stage["nodes"].push_back(jsoncons::json::object({{"id", "fountain"}}));
    });
    const auto water = make_id<core::DesiredAudioInstanceTag>("water");
    const auto bell = make_id<core::DesiredAudioInstanceTag>("bell");
    const auto origin = [&](const FakePresentationRuntime& presentation,
                            const core::DesiredAudioInstanceId& loop) {
        REQUIRE_FALSE(presentation.reconciled_snapshots.empty());
        const auto& loops = presentation.reconciled_snapshots.back().desired_audio;
        const auto found =
            std::ranges::find(loops, loop, &core::PresentationDesiredAudio::instance);
        REQUIRE(found != loops.end());
        REQUIRE(found->spatial);
        const auto& target =
            std::get<core::compiled::StageNodeAudioSpatialBinding>(found->spatial->binding.target);
        CHECK(target.owner == core::compiled::AudioSpatialNodeOwner::Room);
        return found->dormant() ? std::nullopt : found->spatial->origin;
    };
    const auto visit = [](const std::optional<core::AudioSpatialOrigin>& source) {
        REQUIRE(source);
        return std::get<core::CurrentRoomPresentationOwner>(
            std::get<core::StageNodeKey>(*source).mount.owner);
    };
    const auto go = [&](const char* exit) {
        const auto moved = dispatch_settled(
            *fixture.session, core::NavigateRoomInput{make_id<core::RoomExitIdTag>(exit)});
        for (const auto& diagnostic : moved.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(moved.diagnostics.empty());
    };
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    REQUIRE(execute_session_lua(fixture, R"(
        local function node(owner, room)
            return {kind='stage-node', owner=owner, room=room, slot_id='default',
                    address={terminal={'fountain'}}}
        end
        assert(audio.set_loop('water', 'audio-voice', 'ambience',
            {spatial_binding=node('active-room')}))
        -- The hall is not mounted, so this loop starts dormant.
        assert(audio.set_loop('bell', 'audio-voice', 'ambience',
            {spatial_binding=node('room', 'hall')}))

        local function refused(ok, err) assert(not ok and err ~= nil) end
        local bound = node('active-room')
        bound.sampling = 'snapshot'
        refused(audio.set_loop('x', 'audio-voice', 'ambience', {spatial_binding=bound}))
        bound = node('active-room')
        bound.mode, bound.cone = 'pan', {inner_degrees=30}
        refused(audio.set_music('audio-voice', {spatial_binding=bound}))
        bound = node('active-room')
        bound.mode = 'spatial'
        refused(audio.play('audio-voice', 'sound-effect', {pan=0.5, spatial_binding=bound}))
        bound = node('active-room')
        bound.slotId = 'default'
        refused(audio.play('audio-voice', 'sound-effect', {spatial_binding=bound}))
        refused(audio.play('audio-voice', 'sound-effect', {spatial_binding=node('room')}))
        refused(audio.play('audio-voice', 'sound-effect', {spatial_binding='fountain'}))
        refused(audio.play_ui('audio-voice', {spatial_binding=node('active-room')}))
        refused(audio.stop('sound-effect', {spatial_binding=node('active-room')}))

        assert(audio.play('audio-voice', 'sound-effect', {spatial_binding=node('active-room')}))
        -- A causal line fails before it plays. A disposable effect is only dropped.
        refused(audio.play('audio-voice', 'voice', {spatial_binding=node('room', 'hall')}))
        assert(audio.play('audio-voice', 'sound-effect', {spatial_binding=node('room', 'hall')}))
    )",
                                "spatial-options"));
    const auto applied = dispatch_settled(*fixture.session, core::AdvanceTimeInput{});
    REQUIRE(applied.diagnostics.size() == 1);
    CHECK(applied.diagnostics.front().code == "runtime.audio_spatial_binding_unavailable");
    CHECK(applied.diagnostics.front().severity == core::ErrorSeverity::Warning);
    REQUIRE(fixture.presentation.audio_operations.size() == 1);
    REQUIRE(fixture.presentation.audio_operations.front().spatial);
    CHECK(fixture.presentation.audio_operations.front().spatial->origin);

    const auto first = visit(origin(fixture.presentation, water));
    CHECK_FALSE(origin(fixture.presentation, bell));
    const auto near = core::TypedSaveSlotId::manual(1), far = core::TypedSaveSlotId::manual(2);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{near}).diagnostics.empty());
    go("north-exit");
    CHECK_FALSE(origin(fixture.presentation, water));
    CHECK(origin(fixture.presentation, bell));
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{far}).diagnostics.empty());
    go("south-exit");
    CHECK(visit(origin(fixture.presentation, water)) != first);
    CHECK_FALSE(origin(fixture.presentation, bell));

    // Rollback reaches the dormant checkpoint in the hall and the active one before it.
    const auto* target = fixture.session->rollback_target(core::RollbackInput{1});
    REQUIRE(target);
    ScriptRuntime runtime;
    REQUIRE(runtime.initialize({&fixture.sources}));
    prepare_project_scripts(runtime, fixture.project);
    REQUIRE(runtime.execute("function hall_description() return 'Hall' end "
                            "function tower_open() return true end",
                            "room-hooks"));
    RecordingScriptPort scripts{runtime};
    FakePresentationRuntime presentation;
    auto rewound = fixture.session->prepare_rollback_candidate(target->id, scripts, presentation,
                                                               fixture.saves);
    REQUIRE(rewound);
    const auto published = rewound.value()->publish_initial_state();
    for (const auto& diagnostic : published.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(published.diagnostics.empty());
    CHECK_FALSE(origin(presentation, water));
    CHECK(origin(presentation, bell));

    commit_load_candidate(fixture, far);
    CHECK_FALSE(origin(fixture.presentation, water));
    go("south-exit");
    CHECK(origin(fixture.presentation, water));
    commit_load_candidate(fixture, near);
    CHECK(origin(fixture.presentation, water));
    CHECK_FALSE(origin(fixture.presentation, bell));
}

TEST_CASE("Synchronized Dialogue Voice cues start at offset 0, auto-cover single line-start, "
          "serialize without overlap, and obey Continue, Skip, teardown, and Replay",
          "[voice-playhead][speech-signal]")
{
    const auto make_voice = [](const char* id, std::uint64_t offset, bool wait_for_completion,
                               const char* skip_behavior = "stop", bool speech_sync = true) {
        return jsoncons::json::object(
            {{"id", id},
             {"kind", "voice"},
             {"position", jsoncons::json::object({{"start", offset}, {"order", 0}})},
             {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "audio-voice"}})},
             {"pausePolicy", "gameplay"},
             {"gain", 1.0},
             {"pan", 0.0},
             {"waitForCompletion", wait_for_completion},
             {"speechSync", speech_sync},
             {"skipBehavior", skip_behavior}});
    };
    const auto make_sfx = [](const char* id, std::uint64_t offset) {
        return jsoncons::json::object(
            {{"id", id},
             {"kind", "sound-effect"},
             {"position", jsoncons::json::object({{"start", offset}, {"order", 0}})},
             {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "audio-voice"}})},
             {"pausePolicy", "gameplay"},
             {"gain", 0.5},
             {"pan", 0.0},
             {"waitForCompletion", false},
             {"causality", "causal"},
             {"synchronized", false},
             {"skipBehavior", "suppress"}});
    };

    SECTION("Single line-start synchronized Voice starts at offset 0, auto-covers Line, and gates "
            "only Line completion")
    {
        auto project = make_dialogue_cue_project(
            jsoncons::json::array({make_voice("v0", 0, true), make_sfx("mid-sfx", 2)}),
            "dialogue-voice-offset0.json", {}, "hero");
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
        const auto& start_view = published_view(started);
        REQUIRE(start_view.dialogue);
        REQUIRE(start_view.dialogue->segment);
        const auto frame = start_view.dialogue->frame;
        const auto dialogue = start_view.dialogue->dialogue;
        const auto segment = *start_view.dialogue->segment;

        // Crossing offset 0 starts the Voice immediately before any reveal progress > 0.
        auto at_zero = session->dispatch(core::RuntimeInputMessage{
            core::AdvanceDialogueRevealInput{frame, dialogue, segment, 0.0, false}});
        REQUIRE(at_zero.diagnostics.empty());
        REQUIRE(presentation.audio_operations.size() == 1);
        const auto v0 = presentation.audio_operations.front();
        CHECK(v0.purpose == core::compiled::AudioPurpose::Voice);
        CHECK(v0.synchronized);
        REQUIRE(v0.completion_owner);
        REQUIRE(v0.completion);
        const auto active_voice = session->active_synchronized_line_voice();
        REQUIRE(active_voice);
        CHECK(active_voice->cue_id == make_id<core::DialogueCueIdTag>("v0"));
        CHECK(active_voice->operation == v0.id);
        CHECK(active_voice->covers_line);
        CHECK(active_voice->wait_for_completion);
        CHECK(active_voice->queued_count == 0);
        CHECK_FALSE(session->has_queued_line_voice_operations());

        // Mid-line SFX still crosses during v0's span while Continue stays gated.
        auto revealed = session->dispatch(core::RuntimeInputMessage{
            core::AdvanceDialogueRevealInput{frame, dialogue, segment, 1.0, false}});
        REQUIRE(revealed.diagnostics.empty());
        REQUIRE(presentation.audio_operations.size() == 2);
        CHECK(presentation.audio_operations.back().purpose ==
              core::compiled::AudioPurpose::SoundEffect);
        CHECK_FALSE(published_view(revealed).can_continue);
        CHECK(session->dispatch(core::ContinueInput{}).disposition ==
              runtime::RuntimeInputDisposition::Unhandled);

        // Save File V1 stays clean of live audio handles/timestamps.
        const auto save_state = core::make_save_state(project, session->presentation_state());
        REQUIRE(save_state);
        CHECK(save_state.value().flow_stack.size() == 1);

        // Completing v0 unblocks Continue.
        auto done = session->dispatch(core::RuntimeInputMessage{
            core::CompleteAudioInput{v0.id, *v0.completion_owner, *v0.completion}});
        REQUIRE(done.diagnostics.empty());
        CHECK_FALSE(session->active_synchronized_line_voice().has_value());
        CHECK(published_view(done).can_continue);
        REQUIRE(session->dispatch(core::ContinueInput{}).diagnostics.empty());
    }

    SECTION("Multiple synchronized Voices serialize without overlap and Manual Continue stops "
            "remaining recordings when none requires completion")
    {
        auto project = make_dialogue_cue_project(
            jsoncons::json::array({make_voice("v1", 0, false), make_voice("v2", 2, false),
                                   make_sfx("mid-sfx", 3), make_voice("v3", 4, false)}),
            "dialogue-voice-serialize.json", {}, "hero");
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
        const auto frame = view.dialogue->frame;
        const auto dialogue = view.dialogue->dialogue;
        const auto segment = *view.dialogue->segment;

        // Instant reveal to 1.0 starts ONLY v1 (plus mid-sfx) and queues v2 and v3.
        auto fast = session->dispatch(core::RuntimeInputMessage{
            core::AdvanceDialogueRevealInput{frame, dialogue, segment, 1.0, false}});
        REQUIRE(fast.diagnostics.empty());
        REQUIRE(presentation.audio_operations.size() == 2);
        const auto v1 = presentation.audio_operations[0];
        CHECK(v1.purpose == core::compiled::AudioPurpose::Voice);
        CHECK(presentation.audio_operations[1].purpose ==
              core::compiled::AudioPurpose::SoundEffect);
        const auto active1 = session->active_synchronized_line_voice();
        REQUIRE(active1);
        CHECK(active1->cue_id == make_id<core::DialogueCueIdTag>("v1"));
        CHECK_FALSE(active1->covers_line);
        CHECK(active1->queued_count == 2);
        CHECK(session->has_queued_line_voice_operations());

        // Ending v1 starts v2; stale v1 termination does not advance again.
        REQUIRE(
            session->dispatch(core::AcknowledgeAudioTerminationInput{v1.id}).diagnostics.empty());
        REQUIRE(presentation.audio_operations.size() == 3);
        const auto v2 = presentation.audio_operations[2];
        CHECK(v2.purpose == core::compiled::AudioPurpose::Voice);
        const auto active2 = session->active_synchronized_line_voice();
        REQUIRE(active2);
        CHECK(active2->cue_id == make_id<core::DialogueCueIdTag>("v2"));
        CHECK(active2->operation == v2.id);
        CHECK(active2->queued_count == 1);
        REQUIRE(
            session->dispatch(core::AcknowledgeAudioTerminationInput{v1.id}).diagnostics.empty());
        CHECK(presentation.audio_operations.size() == 3);

        // Manual Continue stops v2 and discards queued v3.
        auto continued = session->dispatch(core::ContinueInput{});
        REQUIRE(continued.diagnostics.empty());
        REQUIRE(presentation.audio_operations.size() == 4);
        const auto stop_op = presentation.audio_operations.back();
        CHECK(stop_op.action == core::compiled::AudioAction::Stop);
        CHECK(stop_op.purpose == core::compiled::AudioPurpose::Voice);
        REQUIRE(std::holds_alternative<core::AudioPlaybackOperationTarget>(stop_op.target));
        CHECK(std::get<core::AudioPlaybackOperationTarget>(stop_op.target).operation == v2.id);
        CHECK_FALSE(session->active_synchronized_line_voice().has_value());
        CHECK_FALSE(session->has_queued_line_voice_operations());
    }

    SECTION("Queued waitForCompletion blocks Manual Continue; Skip honors stop/suppress/play; "
            "StopRuntimeInput tears down queue")
    {
        auto project = make_dialogue_cue_project(
            jsoncons::json::array({make_voice("v1", 0, false, "stop"),
                                   make_voice("v2", 2, true, "play"),
                                   make_voice("v3", 4, false, "suppress")}),
            "dialogue-voice-skip.json", {}, "hero");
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
        const auto frame = view.dialogue->frame;
        const auto dialogue = view.dialogue->dialogue;
        const auto segment = *view.dialogue->segment;

        REQUIRE(
            session
                ->dispatch(core::AdvanceDialogueRevealInput{frame, dialogue, segment, 1.0, false})
                .diagnostics.empty());
        REQUIRE(presentation.audio_operations.size() == 1);
        // Queued v2 requires completion -> Manual Continue is rejected.
        CHECK(session->dispatch(core::ContinueInput{}).disposition ==
              runtime::RuntimeInputDisposition::Unhandled);

        // FastForward stops skippable v1, drops queued suppress v3, starts play v2, and stays gated
        // because v2 is skipBehavior=play + waitForCompletion=true.
        auto skipped = session->dispatch(core::FastForwardInput{});
        REQUIRE(skipped.diagnostics.empty());
        REQUIRE(presentation.audio_operations.size() == 3);
        CHECK(presentation.audio_operations[1].action == core::compiled::AudioAction::Stop);
        const auto v2 = presentation.audio_operations[2];
        CHECK(v2.action == core::compiled::AudioAction::Play);
        REQUIRE(v2.completion_owner);
        REQUIRE(v2.completion);
        const auto active = session->active_synchronized_line_voice();
        REQUIRE(active);
        CHECK(active->cue_id == make_id<core::DialogueCueIdTag>("v2"));
        CHECK(active->queued_count == 0);
        CHECK_FALSE(published_view(skipped).can_continue);

        // Completing v2 unlocks the Line; StopRuntimeInput tears down cleanly.
        auto done = session->dispatch(
            core::CompleteAudioInput{v2.id, *v2.completion_owner, *v2.completion});
        REQUIRE(done.diagnostics.empty());
        CHECK(published_view(done).can_continue);
        REQUIRE(session->dispatch(core::StopRuntimeInput{}).diagnostics.empty());
        CHECK_FALSE(session->active_synchronized_line_voice().has_value());
    }

    SECTION("Replay matches serialized synchronized Voice boundaries deterministically")
    {
        auto project = make_dialogue_cue_project(
            jsoncons::json::array({make_voice("v1", 0, false), make_voice("v2", 2, true)}),
            "dialogue-voice-replay.json", {}, "hero");
        struct ReplayHarness {
            std::unique_ptr<test_support::MemoryScriptSource> sources;
            std::unique_ptr<ScriptRuntime> runtime;
            std::unique_ptr<FakePresentationRuntime> presentation;
            std::unique_ptr<core::TypedMemorySaveSlotStore> saves;
            std::unique_ptr<runtime::RuntimeSession> session;
        };
        const auto run_session = [&] {
            ReplayHarness h{std::make_unique<test_support::MemoryScriptSource>(),
                            std::make_unique<ScriptRuntime>(),
                            std::make_unique<FakePresentationRuntime>(),
                            std::make_unique<core::TypedMemorySaveSlotStore>(), nullptr};
            REQUIRE(h.runtime->initialize({h.sources.get()}));
            prepare_project_scripts(*h.runtime, project);
            auto created = test_support::create_runtime_session(project, *h.runtime,
                                                                *h.presentation, *h.saves, "en");
            REQUIRE(created);
            h.session = std::move(created).value();
            return h;
        };

        auto live_h = run_session();
        auto& live = live_h.session;
        auto& live_pres = live_h.presentation;
        REQUIRE(live->dispatch(core::BeginPlaybackInput{}).diagnostics.empty());
        auto live_start = live->dispatch(core::StartRuntimeInput{});
        REQUIRE(live_start.diagnostics.empty());
        const auto live_dlg = *published_view(live_start).dialogue;
        REQUIRE(live->dispatch(core::AdvanceDialogueRevealInput{live_dlg.frame, live_dlg.dialogue,
                                                                *live_dlg.segment, 1.0, false})
                    .diagnostics.empty());
        REQUIRE(live_pres->audio_operations.size() == 1);
        const auto live_v1 = live_pres->audio_operations.front();
        REQUIRE(
            live->dispatch(core::AcknowledgeAudioTerminationInput{live_v1.id}).diagnostics.empty());
        REQUIRE(live_pres->audio_operations.size() == 2);
        const auto live_v2 = live_pres->audio_operations.back();
        REQUIRE(live_v2.completion_owner);
        REQUIRE(live_v2.completion);
        REQUIRE(live->dispatch(core::CompleteAudioInput{live_v2.id, *live_v2.completion_owner,
                                                        *live_v2.completion})
                    .diagnostics.empty());
        REQUIRE(live->dispatch(core::ContinueInput{}).diagnostics.empty());
        REQUIRE(live->recorded_audio_boundaries().size() == 2);

        auto rep_h = run_session();
        auto& replay = rep_h.session;
        auto& rep_pres = rep_h.presentation;
        REQUIRE(replay->dispatch(core::ReplayPlaybackInput{live->recorded_audio_seek_receipts()})
                    .diagnostics.empty());
        auto rep_start = replay->dispatch(core::StartRuntimeInput{});
        REQUIRE(rep_start.diagnostics.empty());
        const auto rep_dlg = *published_view(rep_start).dialogue;
        REQUIRE(replay
                    ->dispatch(core::AdvanceDialogueRevealInput{rep_dlg.frame, rep_dlg.dialogue,
                                                                *rep_dlg.segment, 1.0, false})
                    .diagnostics.empty());
        REQUIRE(rep_pres->audio_operations.size() == 1);
        // Replay boundary 0 (Terminated v1) starts v2 deterministically.
        REQUIRE(replay->dispatch(live->recorded_audio_boundaries()[0].input).diagnostics.empty());
        REQUIRE(rep_pres->audio_operations.size() == 2);
        CHECK(replay->dispatch(core::ContinueInput{}).disposition ==
              runtime::RuntimeInputDisposition::Unhandled);
        // Replay boundary 1 (Completed v2) unlocks Continue.
        auto rep_done = replay->dispatch(live->recorded_audio_boundaries()[1].input);
        REQUIRE(rep_done.diagnostics.empty());
        CHECK(published_view(rep_done).can_continue);
        REQUIRE(replay->dispatch(core::ContinueInput{}).diagnostics.empty());
    }

    SECTION("Queued synchronized Dialogue Voice allocates its operation ID before a concurrent "
            "Lua Voice yet emits later for actual playback-start ordering")
    {
        auto project = make_dialogue_cue_project(
            jsoncons::json::array({make_voice("v1", 0, false), make_voice("v2", 1, false)}),
            "dialogue-voice-queue-order.json", {}, "hero");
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
        const auto dlg = *published_view(started).dialogue;
        REQUIRE(session
                    ->dispatch(core::AdvanceDialogueRevealInput{dlg.frame, dlg.dialogue,
                                                                *dlg.segment, 1.0, false})
                    .diagnostics.empty());
        // v1 started immediately; v2 is queued with its AudioOperationId already allocated.
        REQUIRE(presentation.audio_operations.size() == 1);
        const auto v1_id = presentation.audio_operations.front().id;

        REQUIRE(execute_session_lua(
            *session, runtime,
            "local ok, err = audio.play('audio-voice', 'voice', {speaker='hero'}); "
            "assert(ok and err == nil)",
            "concurrent-lua-voice"));
        REQUIRE(presentation.audio_operations.size() == 2);
        const auto lua_op = presentation.audio_operations.back();
        CHECK(lua_op.purpose == core::compiled::AudioPurpose::Voice);
        CHECK(lua_op.speech_sync);
        CHECK(lua_op.speaker == make_id<core::CharacterIdTag>("hero"));

        REQUIRE(
            session->dispatch(core::AcknowledgeAudioTerminationInput{v1_id}).diagnostics.empty());
        REQUIRE(presentation.audio_operations.size() == 3);
        const auto v2_op = presentation.audio_operations.back();
        CHECK(v2_op.purpose == core::compiled::AudioPurpose::Voice);
        CHECK(v2_op.speech_sync);
        CHECK(v2_op.id.number() < lua_op.id.number());
    }
}

} // namespace noveltea::script::test
