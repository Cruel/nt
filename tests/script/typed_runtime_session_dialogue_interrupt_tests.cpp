#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/compiled_project_codec.hpp"
#include "runtime_test_services.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::script::test {
using namespace runtime_session_fixture;
namespace dialogue_interrupt_tests {

using Json = jsoncons::json;

Json parse(std::string_view text) { return Json::parse(text); }

Json line(std::string_view id)
{
    Json result = parse(R"({"kind":"line","autosaveSafePoint":false,"effects":[],"cues":[],
        "logged":true,"showOnce":false,"speaker":null})");
    result["id"] = id;
    result["text"] = Json::object(
        {{"markup", "plain"}, {"source", Json::object({{"kind", "inline"}, {"text", id}})}});
    return result;
}

Json sequence(std::string_view id, std::vector<Json> segments)
{
    Json result = parse(R"({"kind":"sequence","defaultSpeaker":null,"segments":[]})");
    result["id"] = id;
    for (auto& segment : segments)
        result["segments"].push_back(std::move(segment));
    return result;
}

Json return_segment(std::string_view id, std::string_view position)
{
    return Json::object({{"id", id}, {"kind", "return-from-interrupt"}, {"position", position}});
}

// "press" pushes a continuation and visits `aside`. "present" carries a typed payload.
Json interrupt_program()
{
    auto testimony =
        sequence("testimony", {line("first"), line("second"), line("third"), line("fourth")});
    testimony["statementNavigation"] = Json::object({{"wrap", true}});
    testimony["segments"][1]["condition"] = parse(R"({"kind":"global-property-comparison",
        "property":{"kind":"property","id":"count"},"operator":"less","value":5})");
    Json program = parse(R"({"entryBlockId":"testimony","blocks":[]})");
    program["blocks"].push_back(std::move(testimony));
    program["blocks"].push_back(
        sequence("aside", {line("aside-line"), return_segment("aside-return", "current-line")}));
    program["blocks"].push_back(
        sequence("skip", {line("skip-line"), return_segment("skip-return", "next-line")}));
    program["blocks"].push_back(sequence("verdict", {line("verdict-line")}));
    program["edges"] =
        parse(R"([{"id":"after","kind":"next","fromBlockId":"testimony","toBlockId":"verdict"}])");
    return program;
}

Json interrupts()
{
    return parse(R"json([
      {"id":"press","payload":[],"sources":[{"kind":"dialogue-control"}],"routes":[
        {"id":"press-aside","effects":[],"canReturn":true,
         "target":{"kind":"block","blockId":"aside"}}]},
      {"id":"present","payload":[{"id":"item","type":"interactable-instance"},
                                 {"id":"note","type":"string"}],"sources":[],"routes":[
        {"id":"present-key","condition":{"kind":"interrupt-payload-comparison","fieldId":"item",
           "operator":"equal","value":{"interactable":{"kind":"interactable","id":"key"}}},
         "effects":[
           {"id":"interlude","kind":"call-scene","scene":{"kind":"scene","id":"opening"}},
           {"id":"note","kind":"set-global-property",
            "property":{"kind":"property","id":"player-name"},
            "value":{"kind":"interrupt-payload","fieldId":"note"}},
           {"id":"hide","kind":"set-visible","visible":false,
            "subject":{"kind":"interrupt-payload","fieldId":"item"}}],
         "target":{"kind":"block","blockId":"verdict"}}]},
      {"id":"adjourn","payload":[{"id":"item","type":"interactable-instance"}],"sources":[],
       "routes":[{"id":"adjourn-handoff","effects":[],"canReturn":true,
         "target":{"kind":"handoff","resumeBlockId":"skip",
                   "payload":{"kind":"interrupt-payload","fieldId":"item"}}}]}
    ])json");
}

Fixture make_session(const std::function<void(Json&, Json&)>& amend = {})
{
    return Fixture("dialogue-program.json", {}, [&](Json& document) {
        for (auto& dialogue : document["definitions"]["dialogues"].array_range()) {
            if (dialogue["id"] != "intro")
                continue;
            dialogue["program"] = interrupt_program();
            dialogue["interrupts"] = interrupts();
            dialogue["settings"]["logMode"] = "everything";
            dialogue["completion"] = Json::object({{"kind", "end"}});
            if (amend)
                amend(document, dialogue);
        }
    });
}

const core::DialogueFrame* dialogue_frame(const Fixture& fixture)
{
    const auto& stack = fixture.session->presentation_state().flow_stack();
    return stack.empty() ? nullptr : std::get_if<core::DialogueFrame>(&stack.back());
}

std::string active_segment(const Fixture& fixture)
{
    const auto* frame = dialogue_frame(fixture);
    return frame && frame->position.segment ? frame->position.segment->text() : std::string{};
}

core::DialogueLineOccurrence occurrence(const Fixture& fixture)
{
    const auto& blocker = fixture.session->presentation_state().blocker();
    REQUIRE(blocker);
    const auto* input = std::get_if<core::InputFlowBlocker>(&*blocker);
    REQUIRE(input);
    return {input->owner, input->handle};
}

core::DialogueInterruptInput interrupt(std::string_view id,
                                       std::vector<core::InterruptPayloadInput> payload = {})
{
    return {make_id<core::DialogueInterruptIdTag>(std::string(id)), std::move(payload)};
}

core::InterruptPayloadInput payload(std::string_view field, core::RuntimeValue value)
{
    auto id = core::DialogueInterruptFieldId::create(std::string(field));
    REQUIRE(id);
    return {std::move(*id.value_if()), std::move(value)};
}

runtime::RuntimeDispatchResult dispatch(Fixture& fixture, core::RuntimeInputMessage input)
{
    return dispatch_settled(*fixture.session, std::move(input));
}

void start(Fixture& fixture)
{
    REQUIRE(dispatch(fixture, core::StartRuntimeInput{}).diagnostics.empty());
    REQUIRE(active_segment(fixture) == "first");
}

bool handled(const runtime::RuntimeDispatchResult& result)
{
    for (const auto& diagnostic : result.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    return result.disposition == runtime::RuntimeInputDisposition::Handled &&
           std::ranges::none_of(result.diagnostics, [](const auto& diagnostic) {
               return diagnostic.severity == core::ErrorSeverity::Error;
           });
}

std::uint64_t completed_visits(const Fixture& fixture, std::string_view segment)
{
    return fixture.session->presentation_state().dialogue_line_visits(
        {make_id<core::DialogueIdTag>("intro"),
         make_id<core::DialogueSegmentIdTag>(std::string(segment))});
}

TEST_CASE("Line Interrupts nest and return to a fresh visit of the interrupted Line",
          "[dialogue-interrupt]")
{
    auto fixture = make_session();
    start(fixture);
    REQUIRE(handled(dispatch(fixture, core::ContinueInput{})));
    REQUIRE(active_segment(fixture) == "second");
    const auto first_visit = occurrence(fixture);
    const auto log_size = fixture.session->presentation_state().text_log().size();

    REQUIRE(handled(dispatch(fixture, interrupt("press"))));
    CHECK(active_segment(fixture) == "aside-line");
    REQUIRE(dialogue_frame(fixture)->interrupt_continuations.size() == 1);
    CHECK_FALSE(dialogue_frame(fixture)->active_interrupt);
    CHECK(fixture.session->presentation_state().text_log().size() == log_size + 1);

    auto stale = interrupt("press");
    stale.occurrence = first_visit;
    CHECK(dispatch(fixture, stale).disposition == runtime::RuntimeInputDisposition::Unhandled);

    for (std::size_t depth = 2; depth <= core::max_interrupt_continuations; ++depth)
        REQUIRE(handled(dispatch(fixture, interrupt("press"))));
    const auto deepest = occurrence(fixture);
    const auto overflow = dispatch(fixture, interrupt("press"));
    CHECK(overflow.disposition == runtime::RuntimeInputDisposition::Unhandled);
    CHECK(diagnostics_have_code(overflow.diagnostics, "runtime.interrupt_continuation_overflow"));
    CHECK(occurrence(fixture) == deepest);
    CHECK(dialogue_frame(fixture)->interrupt_continuations.size() ==
          core::max_interrupt_continuations);

    for (std::size_t depth = core::max_interrupt_continuations; depth > 1; --depth) {
        REQUIRE(handled(dispatch(fixture, core::ContinueInput{})));
        CHECK(active_segment(fixture) == "aside-line");
    }
    REQUIRE(handled(dispatch(fixture, core::ContinueInput{})));
    CHECK(active_segment(fixture) == "second");
    CHECK(occurrence(fixture) != first_visit);
    CHECK(dialogue_frame(fixture)->interrupt_continuations.empty());
}

TEST_CASE("Line Interrupt payloads are typed and survive a suspended route", "[dialogue-interrupt]")
{
    auto fixture = make_session([](Json& document, Json&) {
        document["definitions"]["scenes"][0]["terminal"] =
            parse(R"({"kind":"return","outcome":null})");
    });
    start(fixture);
    const auto visit = occurrence(fixture);
    const std::vector<core::DialogueInterruptInput> rejected{
        interrupt("unknown"),
        interrupt("press", {payload("item", std::string("key"))}),
        interrupt("present"),
        interrupt("present",
                  {payload("item", std::string("missing")), payload("note", std::string("n"))}),
        interrupt("present",
                  {payload("item", std::string("key")), payload("note", std::int64_t{1})}),
        interrupt("present",
                  {payload("item", std::string("coin")), payload("note", std::string("n"))}),
    };
    for (const auto& input : rejected) {
        const auto result = dispatch(fixture, input);
        CHECK(result.disposition == runtime::RuntimeInputDisposition::Unhandled);
        CHECK(occurrence(fixture) == visit);
    }

    REQUIRE(handled(
        dispatch(fixture, interrupt("present", {payload("item", std::string("key")),
                                                payload("note", std::string("Phoenix"))}))));
    const auto slot = core::TypedSaveSlotId::manual(1);
    REQUIRE(handled(dispatch(fixture, core::SaveRuntimeInput{slot})));
    commit_load_candidate(fixture, slot);
    const auto& stack = fixture.session->presentation_state().flow_stack();
    REQUIRE(stack.size() == 2);
    const auto& suspended = std::get<core::DialogueFrame>(stack.front());
    REQUIRE(suspended.active_interrupt);
    CHECK(suspended.active_interrupt->payload.size() == 2);
    REQUIRE(handled(dispatch(fixture, core::ContinueInput{})));
    CHECK(active_segment(fixture) == "verdict-line");
    CHECK_FALSE(dialogue_frame(fixture)->active_interrupt);
    CHECK(dialogue_frame(fixture)->interrupt_continuations.empty());
    CHECK(fixture.session->gateway()
              .global_property(make_id<core::PropertyIdTag>("player-name"))
              .value() == core::RuntimeValue{std::string("Phoenix")});
}

TEST_CASE("Line Interrupt scopes select, disable and discard", "[dialogue-interrupt]")
{
    auto fixture = make_session([](Json&, Json& dialogue) {
        auto& testimony = dialogue["program"]["blocks"][0];
        testimony["interrupts"] = parse(R"([{"interruptId":"press","routes":[
          {"id":"high-count","condition":{"kind":"global-property-comparison","operator":"greater",
             "property":{"kind":"property","id":"count"},"value":100},
           "effects":[],"target":{"kind":"block","blockId":"verdict"}}]}])");
        testimony["segments"][0]["interrupts"] = parse(R"([{"interruptId":"press","routes":[
          {"id":"line-skip","effects":[],"canReturn":true,
           "target":{"kind":"block","blockId":"skip"}}]}])");
        testimony["segments"][2]["interrupts"] =
            parse(R"([{"interruptId":"press","disabled":true}])");
        auto& aside = dialogue["program"]["blocks"][1];
        aside["segments"].erase(aside["segments"].array_range().begin() + 1);
        dialogue["program"]["edges"].push_back(
            parse(R"({"id":"leave-aside","kind":"next","fromBlockId":"aside",
                      "toBlockId":"verdict","interruptContinuations":"discard-all"})"));
    });
    start(fixture);
    REQUIRE(handled(dispatch(fixture, interrupt("press"))));
    CHECK(active_segment(fixture) == "skip-line");
    REQUIRE(handled(dispatch(fixture, core::ContinueInput{})));
    CHECK(active_segment(fixture) == "second");
    REQUIRE(handled(dispatch(fixture, core::ContinueInput{})));
    REQUIRE(active_segment(fixture) == "third");
    CHECK(dispatch(fixture, interrupt("press")).disposition ==
          runtime::RuntimeInputDisposition::Unhandled);
    REQUIRE(handled(dispatch(fixture, core::ContinueInput{})));
    // The unmatched Sequence route falls through to the Dialogue route.
    REQUIRE(handled(dispatch(fixture, interrupt("press"))));
    CHECK(active_segment(fixture) == "aside-line");
    CHECK(dialogue_frame(fixture)->interrupt_continuations.size() == 1);
    REQUIRE(handled(dispatch(fixture, core::ContinueInput{})));
    CHECK(active_segment(fixture) == "verdict-line");
    CHECK(dialogue_frame(fixture)->interrupt_continuations.empty());
}

TEST_CASE("Returning past the last eligible Line follows the Next edge", "[dialogue-interrupt]")
{
    auto fixture = make_session([](Json&, Json& dialogue) {
        dialogue["interrupts"][0]["routes"][0]["target"]["blockId"] = "skip";
        dialogue["program"]["blocks"].erase(dialogue["program"]["blocks"].array_range().begin() +
                                            1);
    });
    start(fixture);
    for (int step = 0; step < 3; ++step)
        REQUIRE(handled(dispatch(fixture, core::ContinueInput{})));
    REQUIRE(active_segment(fixture) == "fourth");
    REQUIRE(handled(dispatch(fixture, interrupt("press"))));
    REQUIRE(handled(dispatch(fixture, core::ContinueInput{})));
    CHECK(active_segment(fixture) == "verdict-line");
}

TEST_CASE("Statement Navigation visits other eligible Lines", "[dialogue-interrupt]")
{
    auto fixture = make_session();
    start(fixture);
    const auto navigate = [&](core::StatementNavigationDirection direction) {
        return dispatch(fixture, core::StatementNavigationInput{direction});
    };
    using enum core::StatementNavigationDirection;
    REQUIRE(handled(navigate(Previous)));
    CHECK(active_segment(fixture) == "fourth");
    REQUIRE(handled(navigate(Next)));
    CHECK(active_segment(fixture) == "first");
    REQUIRE(handled(navigate(Next)));
    CHECK(active_segment(fixture) == "second");
    REQUIRE(
        handled(dispatch(fixture, core::SetVariableDebugInput{make_id<core::PropertyIdTag>("count"),
                                                              std::int64_t{9}})));
    REQUIRE(handled(navigate(Previous)));
    REQUIRE(handled(navigate(Next)));
    CHECK(active_segment(fixture) == "third");
    REQUIRE(handled(navigate(Next)));
    // Continue leaves through the Next edge instead of wrapping.
    REQUIRE(handled(dispatch(fixture, core::ContinueInput{})));
    CHECK(active_segment(fixture) == "verdict-line");
    CHECK(navigate(Next).disposition == runtime::RuntimeInputDisposition::Unhandled);
}

TEST_CASE("Manual advance keeps Skip on the Line after revealing it", "[dialogue-interrupt]")
{
    auto fixture = make_session([](Json&, Json& dialogue) {
        dialogue["manualAdvance"] = true;
        dialogue["program"]["blocks"][3]["manualAdvance"] = false;
    });
    start(fixture);
    REQUIRE(handled(dispatch(fixture, core::FastForwardInput{})));
    CHECK(active_segment(fixture) == "first");
    CHECK(dialogue_frame(fixture)->position.reveal_progress == 1.0);
    CHECK(dispatch(fixture, core::FastForwardInput{}).disposition ==
          runtime::RuntimeInputDisposition::Unhandled);
    REQUIRE(handled(dispatch(fixture, core::ContinueInput{})));
    CHECK(active_segment(fixture) == "second");
}

TEST_CASE("Leaving a Line drops its pending work and Rollback restores its entry",
          "[dialogue-interrupt][rollback]")
{
    auto fixture = make_session([](Json&, Json& dialogue) {
        auto& first = dialogue["program"]["blocks"][0]["segments"][0];
        first["effects"] = parse(R"([{"id":"finish","kind":"set-global-property",
            "property":{"kind":"property","id":"flag"},"value":true}])");
        first["cues"] = parse(R"([
          {"id":"voice","kind":"voice","position":{"start":1,"order":0},
           "asset":{"kind":"asset","id":"audio-voice"},"pausePolicy":"gameplay","gain":1.0,
           "pan":0.0,"waitForCompletion":false,"skipBehavior":"stop"},
          {"id":"late","kind":"sound-effect","position":{"start":4,"order":0},
           "asset":{"kind":"asset","id":"audio-voice"},"pausePolicy":"gameplay","gain":1.0,
           "pan":0.0,"waitForCompletion":false,"causality":"disposable","synchronized":false,
           "skipBehavior":"suppress"}])");
    });
    start(fixture);
    const auto& frame = *dialogue_frame(fixture);
    REQUIRE(handled(
        dispatch(fixture, core::AdvanceDialogueRevealInput{frame.frame_id, frame.dialogue,
                                                           *frame.position.segment, 0.5, false})));
    REQUIRE(fixture.presentation.audio_operations.size() == 1);
    REQUIRE(handled(dispatch(fixture, interrupt("press"))));
    CHECK(active_segment(fixture) == "aside-line");
    REQUIRE(fixture.presentation.audio_operations.size() == 2);
    CHECK(fixture.presentation.audio_operations.back().action == core::compiled::AudioAction::Stop);
    const auto flag = make_id<core::PropertyIdTag>("flag");
    CHECK(fixture.session->gateway().global_property(flag).value() == core::RuntimeValue{false});
    CHECK_FALSE(fixture.session->profile_state().seen().contains(core::SeenDialogueLine{
        make_id<core::DialogueIdTag>("intro"), make_id<core::DialogueSegmentIdTag>("first")}));
    CHECK(completed_visits(fixture, "first") == 1);

    const auto& history = fixture.session->checkpoint_service().rollback_history();
    REQUIRE(history.backward_target(1));
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&fixture.sources}));
    prepare_project_scripts(scripts, fixture.project);
    RecordingScriptPort port{scripts};
    FakePresentationRuntime presentation;
    auto restored =
        fixture.session->prepare_rollback_candidate(1, port, presentation, fixture.saves);
    REQUIRE(restored);
    REQUIRE(restored.value()->publish_initial_state().diagnostics.empty());
    const auto& stack = restored.value()->presentation_state().flow_stack();
    const auto* entry = std::get_if<core::DialogueFrame>(&stack.back());
    REQUIRE(entry);
    CHECK(entry->position.segment->text() == "first");
    CHECK(entry->position.next_cue == 0);
    CHECK(entry->position.reveal_progress == 0.0);
    CHECK(entry->interrupt_continuations.empty());
    const auto& candidate = restored.value()->checkpoint_service().rollback_history();
    CHECK(candidate.forward_depth() == 1);
    REQUIRE(handled(dispatch_settled(*restored.value(), interrupt("press"))));
    CHECK(candidate.forward_depth() == 0);
}

TEST_CASE("A barrier at Line entry never leaves a partial Rollback entry",
          "[dialogue-interrupt][rollback]")
{
    auto fixture = make_session();
    start(fixture);
    const auto& history = fixture.session->checkpoint_service().rollback_history();
    REQUIRE(history.backward_target(1) == nullptr);
    // The stopped Voice of the previous Line is still causal when the next Line begins.
    fixture.presentation.status.active_barriers.push_back(
        {core::CheckpointBarrierId::from_number(1),
         core::PresentationCheckpointBarrierSource{core::AudioOperationId::from_number(1)},
         core::CheckpointBarrierKind::PresentationCausalOperation});
    REQUIRE(handled(dispatch(
        fixture, core::StatementNavigationInput{core::StatementNavigationDirection::Next})));
    REQUIRE(active_segment(fixture) == "second");
    const auto reveal = [&](double progress) {
        const auto& frame = *dialogue_frame(fixture);
        REQUIRE(handled(dispatch(
            fixture, core::AdvanceDialogueRevealInput{frame.frame_id, frame.dialogue,
                                                      *frame.position.segment, progress, false})));
    };
    reveal(0.25);
    fixture.presentation.status.active_barriers.clear();
    reveal(0.5);
    // Rollback skips the hidden visit and goes back to the last complete entry.
    REQUIRE(history.backward_target(1));
    const auto& saved =
        std::get<core::SavedDialogueFrame>(history.backward_target(1)->state->flow_stack.back());
    CHECK(saved.position.segment->text() == "first");
    CHECK(saved.position.reveal_progress == 0.0);
}

TEST_CASE("Discarding the current continuation makes a later return fault", "[dialogue-interrupt]")
{
    auto fixture = make_session([](Json&, Json& dialogue) {
        auto& blocks = dialogue["program"]["blocks"];
        blocks[1] = sequence("aside", {line("aside-line")});
        dialogue["program"]["edges"].push_back(
            parse(R"({"id":"leave","kind":"next","fromBlockId":"aside","toBlockId":"skip",
                      "interruptContinuations":"discard-current"})"));
    });
    start(fixture);
    REQUIRE(handled(dispatch(fixture, interrupt("press"))));
    REQUIRE(handled(dispatch(fixture, interrupt("press"))));
    REQUIRE(dialogue_frame(fixture)->interrupt_continuations.size() == 2);
    dispatch(fixture, core::ContinueInput{});
    REQUIRE(active_segment(fixture) == "skip-line");
    CHECK(dialogue_frame(fixture)->interrupt_continuations.size() == 1);
    dispatch(fixture, core::ContinueInput{}); // Pops the last one and resumes after "first".
    REQUIRE(active_segment(fixture) == "second");
    REQUIRE(handled(dispatch(fixture, interrupt("press"))));
    dispatch(fixture, core::ContinueInput{});
    REQUIRE(active_segment(fixture) == "skip-line");
    const auto underflow = dispatch(fixture, core::ContinueInput{});
    CHECK(diagnostics_have_code(underflow.diagnostics, "execution.interrupt_return_unavailable"));
}

TEST_CASE("Interrupt Continuations survive Handoff and Save V1", "[dialogue-interrupt]")
{
    auto fixture = make_session([](Json& document, Json&) {
        document["entrypoint"] =
            parse(R"({"kind":"scene","scene":{"kind":"scene","id":"opening"}})");
        auto& events = document["definitions"]["scenes"][0]["program"]["events"];
        const auto text = Json(events[0]);
        const auto event = [&](std::string_view id, std::string_view instruction) {
            auto result = text;
            result["id"] = id;
            result["instruction"] = parse(instruction);
            return result;
        };
        events = Json::array();
        events.push_back(event("call", R"({"id":"call","kind":"call-dialogue",
            "autosaveSafePoint":false,"startBlockId":"testimony",
            "dialogue":{"kind":"dialogue","id":"intro"}})"));
        events.push_back(text);
        events.push_back(event(
            "resume", R"({"id":"resume","kind":"resume-dialogue","autosaveSafePoint":true})"));
    });
    start(fixture);
    REQUIRE(
        handled(dispatch(fixture, interrupt("adjourn", {payload("item", std::string("key"))}))));
    const auto* scene =
        std::get_if<core::SceneFrame>(&fixture.session->presentation_state().flow_stack().back());
    REQUIRE(scene);
    REQUIRE(scene->dialogue_handoff);
    CHECK(scene->dialogue_handoff->payload == core::RuntimeValue{std::string("key")});

    REQUIRE(handled(dispatch(fixture, core::AdvanceTimeInput{std::chrono::milliseconds{16}})));

    const auto slot = core::TypedSaveSlotId::manual(1);
    REQUIRE(handled(dispatch(fixture, core::SaveRuntimeInput{slot})));
    commit_load_candidate(fixture, slot);
    REQUIRE(handled(dispatch(fixture, core::ContinueInput{})));
    REQUIRE(handled(dispatch(fixture, core::AdvanceTimeInput{std::chrono::milliseconds{16}})));
    REQUIRE(active_segment(fixture) == "skip-line");
    REQUIRE(dialogue_frame(fixture)->interrupt_continuations.size() == 1);
    REQUIRE(handled(dispatch(fixture, core::ContinueInput{})));
    CHECK(active_segment(fixture) == "second");
    CHECK(dialogue_frame(fixture)->interrupt_continuations.empty());
}

TEST_CASE("Compiled Dialogue interrupts reject invalid contracts", "[dialogue-interrupt]")
{
    struct Case {
        std::string_view code;
        std::function<void(Json&)> amend;
    };
    const std::vector<Case> cases{
        {"compiled_project.interrupt_return_unreachable",
         [](Json& value) {
             value["interrupts"][0]["routes"][0]["canReturn"] = false;
             value["interrupts"][2]["routes"][0]["canReturn"] = false;
         }},
        {"compiled_project.unresolved_nested_reference",
         [](Json& value) { value["interrupts"][0]["routes"][0]["target"]["blockId"] = "missing"; }},
        {"compiled_project.duplicate_nested_id",
         [](Json& value) { value["interrupts"][0]["routes"][0]["id"] = "present-key"; }},
        {"compiled_project.interrupt_payload_type_mismatch",
         [](Json& value) {
             value["interrupts"][1]["routes"][0]["effects"][2]["subject"]["fieldId"] = "note";
         }},
        {"compiled_project.interrupt_source_payload_unavailable",
         [](Json& value) {
             value["interrupts"][1]["sources"].push_back(parse(R"({"kind":"dialogue-control"})"));
         }},
        {"compiled_project.invalid_interrupt_override",
         [](Json& value) {
             value["program"]["blocks"][0]["interrupts"] =
                 parse(R"([{"interruptId":"press","disabled":true,"routes":[
                 {"id":"extra","effects":[],"target":{"kind":"block","blockId":"aside"}}]}])");
         }},
        {"compiled_project.invalid_statement_navigation",
         [](Json& value) {
             value["program"]["blocks"][1]["statementNavigation"] = Json::object();
         }},
    };
    for (const auto& item : cases) {
        CAPTURE(item.code);
        auto document = load_document("dialogue-program.json");
        for (auto& dialogue : document["definitions"]["dialogues"].array_range())
            if (dialogue["id"] == "intro") {
                dialogue["program"] = interrupt_program();
                dialogue["interrupts"] = interrupts();
                item.amend(dialogue);
            }
        const auto decoded = core::decode_compiled_project(document, "invalid-interrupts.json");
        REQUIRE_FALSE(decoded);
        CHECK(diagnostics_have_code(decoded.error(), item.code));
    }
}

TEST_CASE("Coexisting Layout Signals route into Line Interrupts and dismiss only their Mount",
          "[dialogue-interrupt]")
{
    auto fixture = make_session([](Json& document, Json& dialogue) {
        auto& layouts = document["resources"]["layouts"];
        REQUIRE_FALSE(layouts.empty());
        Json layout = layouts[0];
        layout["id"] = "court-record";
        layout["contract"] = parse(R"json({
          "inputs":[],
          "signals":[{"id":"present_evidence","fields":[
            {"id":"item","type":"string","required":true,"nullable":false}]}],
          "state":null
        })json");
        layouts.push_back(std::move(layout));
        dialogue["interrupts"][1]["sources"] = parse(
            R"([{"kind":"layout-signal","layout":{"kind":"layout","id":"court-record"},"signalId":"present_evidence"}])");
        dialogue["interrupts"][1]["payload"] =
            parse(R"([{"id":"item","type":"interactable-instance"}])");
        dialogue["interrupts"][1]["routes"] = parse(R"json([
          {"id":"present-key","condition":{"kind":"interrupt-payload-comparison","fieldId":"item",
             "operator":"equal","value":{"interactable":{"kind":"interactable","id":"key"}}},
           "dismissSource":true,"effects":[],"target":{"kind":"block","blockId":"verdict"}},
          {"id":"present-wrong","dismissSource":true,"effects":[],
           "target":{"kind":"block","blockId":"aside"}}
        ])json");
    });
    auto started = dispatch(fixture, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(execute_session_lua(fixture,
                                "assert(noveltea.layouts.mount('picker-a', 'court-record', "
                                "{owner='session', signals={'present_evidence'}})) "
                                "assert(noveltea.layouts.mount('picker-b', 'court-record', "
                                "{owner='session', signals={'present_evidence'}}))",
                                "mount-pickers"));
    REQUIRE(dispatch(fixture, core::AdvanceTimeInput{std::chrono::milliseconds{0}})
                .diagnostics.empty());

    const auto find_mount = [&](std::string_view instance) {
        const auto& mounts = fixture.session->presentation_state().mounted_layouts();
        return std::ranges::find_if(mounts, [&](const core::DesiredMountedLayout& value) {
            const auto* key = std::get_if<core::ScopedLayoutMountKey>(&value.key);
            return key && key->instance.text() == instance;
        });
    };
    const auto mount_a = find_mount("picker-a");
    const auto mount_b = find_mount("picker-b");
    REQUIRE(mount_a != fixture.session->presentation_state().mounted_layouts().end());
    REQUIRE(mount_b != fixture.session->presentation_state().mounted_layouts().end());
    const auto owner_a = mount_a->owner;
    const auto key_a = mount_a->key;
    const auto occ_a = *mount_a->occurrence;

    const auto signal_id = core::LayoutSignalId::create("present_evidence").value();
    const auto field_id = core::LayoutSignalFieldId::create("item").value();

    // Pause blocks signal delivery and leaves both Mounts open and Line untouched.
    REQUIRE(execute_session_lua(fixture, "assert(Game.pause())", "pause-game"));
    const auto paused_result = dispatch(
        fixture, core::LayoutSignalInput{owner_a,
                                         key_a,
                                         occ_a,
                                         signal_id,
                                         {{field_id, core::RuntimeValue{std::string{"key"}}}}});
    CHECK(paused_result.disposition == runtime::RuntimeInputDisposition::Unhandled);
    CHECK(active_segment(fixture) == "first");
    CHECK(find_mount("picker-a") != fixture.session->presentation_state().mounted_layouts().end());
    CHECK(find_mount("picker-b") != fixture.session->presentation_state().mounted_layouts().end());
    REQUIRE(execute_session_lua(fixture, "assert(Game.resume())", "resume-game"));

    // Accepted wrong-evidence fallback route with dismissSource=true closes ONLY picker-a.
    const auto accepted = dispatch(
        fixture,
        core::LayoutSignalInput{owner_a,
                                key_a,
                                occ_a,
                                signal_id,
                                {{field_id, core::RuntimeValue{std::string{"not-a-live-item"}}}}});
    CHECK(accepted.disposition == runtime::RuntimeInputDisposition::Unhandled);
    CHECK(active_segment(fixture) == "first");
    CHECK(find_mount("picker-a") != fixture.session->presentation_state().mounted_layouts().end());

    const auto submitted = dispatch(
        fixture, core::LayoutSignalInput{owner_a,
                                         key_a,
                                         occ_a,
                                         signal_id,
                                         {{field_id, core::RuntimeValue{std::string{"key"}}}}});
    REQUIRE(handled(submitted));
    CHECK(active_segment(fixture) == "verdict-line");
    CHECK(find_mount("picker-a") == fixture.session->presentation_state().mounted_layouts().end());
    CHECK(find_mount("picker-b") != fixture.session->presentation_state().mounted_layouts().end());
}

TEST_CASE("Dialogue interrupts settle skippable presentation waits and reject non-skippable ones",
          "[dialogue-interrupt]")
{
    for (const bool skippable : {false, true}) {
        CAPTURE(skippable);
        auto fixture = make_session([skippable](Json&, Json& dialogue) {
            dialogue["program"]["blocks"][0]["segments"][0]["cues"] = parse(
                std::string(R"json([{"id":"cam","kind":"camera","position":{"start":0,"order":0},
                  "emphasis":{"kind":"flash","durationMs":500,"waitForCompletion":true,
                  "skippable":)json") +
                (skippable ? "true" : "false") + R"json(,"color":"#ffffff","opacity":0.5}}])json");
        });
        REQUIRE(dispatch(fixture, core::StartRuntimeInput{}).diagnostics.empty());
        const auto* frame = dialogue_frame(fixture);
        REQUIRE(frame);
        const auto reveal = dispatch(
            fixture, core::AdvanceDialogueRevealInput{frame->frame_id, frame->dialogue,
                                                      *frame->position.segment, 1.0, false});
        REQUIRE(reveal.diagnostics.empty());
        const auto result = dispatch(
            fixture,
            core::DialogueInterruptInput{
                core::DialogueInterruptId::create("press").value(), {}, occurrence(fixture)});
        if (skippable) {
            REQUIRE(handled(result));
            CHECK(active_segment(fixture) == "aside-line");
        } else {
            CHECK(result.disposition == runtime::RuntimeInputDisposition::Unhandled);
            CHECK(active_segment(fixture) == "first");
        }
    }
}

} // namespace dialogue_interrupt_tests
} // namespace noveltea::script::test
