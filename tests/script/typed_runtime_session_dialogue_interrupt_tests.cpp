#include "typed_runtime_session_fixture.hpp"

#include "noveltea/core/compiled_project_codec.hpp"
#include "runtime_test_services.hpp"

#include <catch2/generators/catch_generators.hpp>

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

TEST_CASE("Interrupt and Statement Navigation capture the destination under outgoing ActiveText",
          "[dialogue-interrupt][rollback]")
{
    using enum core::StatementNavigationDirection;
    const auto destination = GENERATE("aside-line", "fourth", "second");
    CAPTURE(destination);
    auto fixture = make_session();
    start(fixture);
    const auto reveal = [&](double progress) {
        const auto& frame = *dialogue_frame(fixture);
        REQUIRE(handled(dispatch(
            fixture, core::AdvanceDialogueRevealInput{frame.frame_id, frame.dialogue,
                                                      *frame.position.segment, progress, false})));
    };
    const auto text = core::PresentationOperationId::from_number(1);
    fixture.presentation.active_text_operation = text;
    fixture.presentation.active_text_line_wait = occurrence(fixture).wait;
    fixture.presentation.status.active_barriers.push_back(
        {core::CheckpointBarrierId::from_number(1), core::PresentationCheckpointBarrierSource{text},
         core::CheckpointBarrierKind::PresentationCausalOperation});
    REQUIRE(handled(dispatch(fixture, core::AdvanceTimeInput{})));
    const auto& checkpoints = fixture.session->checkpoint_service();
    CHECK_FALSE(checkpoints.readiness().can_capture());
    reveal(0.25);
    const std::string_view target = destination;
    if (target == "aside-line")
        REQUIRE(handled(dispatch(fixture, interrupt("press"))));
    else
        REQUIRE(handled(dispatch(
            fixture, core::StatementNavigationInput{target == "fourth" ? Previous : Next})));
    REQUIRE(active_segment(fixture) == target);
    const auto occurrence_id =
        fixture.session->presentation_state().text_log().back().occurrence_id;
    fixture.presentation.active_text_line_wait = occurrence(fixture).wait;
    reveal(0.5);
    fixture.presentation.status.active_barriers.clear();
    REQUIRE(handled(dispatch(fixture, core::ContinueInput{})));
    const auto& history = checkpoints.rollback_history();
    const auto* entry = history.backward_target(1);
    REQUIRE(entry);
    CHECK(history.text_log_target(occurrence_id) == entry);
    const auto& saved = std::get<core::SavedDialogueFrame>(entry->state->flow_stack.back());
    REQUIRE(saved.position.segment);
    CHECK(saved.position.segment->text() == target);
    CHECK(saved.position.reveal_progress == 0.0);
    CHECK(saved.position.next_cue == 0);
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
    const auto text = core::PresentationOperationId::from_number(1);
    fixture.presentation.active_text_operation = text;
    fixture.presentation.active_text_line_wait = occurrence(fixture).wait;
    fixture.presentation.status.active_barriers.push_back(
        {core::CheckpointBarrierId::from_number(2), core::PresentationCheckpointBarrierSource{text},
         core::CheckpointBarrierKind::PresentationCausalOperation});
    REQUIRE(handled(dispatch(
        fixture, core::StatementNavigationInput{core::StatementNavigationDirection::Next})));
    REQUIRE(active_segment(fixture) == "second");
    CHECK_FALSE(fixture.session->checkpoint_service().readiness().can_capture());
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
          "feeds":[],
          "inputs":[],
          "signals":[{"id":"present_evidence","fields":[
            {"id":"item","type":"string","required":true,"nullable":false}]}],
          "state":null,
          "hud":null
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

namespace {

// The first Line cuts at 1, dollies at 2, turns and waits at 3, and cuts back at 4. The Session
// Stage outlives the Dialogue.
Json stage_cues(bool skippable)
{
    auto cues = parse(R"json([
      {"id":"cut","kind":"set-stage-camera","position":{"start":1,"order":0},
       "owner":"runtime-session","target":{"slotId":"set"},"selectionOwner":"invocation",
       "camera":{"compositionInstances":[],"terminal":["close"]},"durationMs":0,
       "easing":"linear","clock":"gameplay","skippable":true,"await":false},
      {"id":"dolly","kind":"set-stage-transform","position":{"start":2,"order":0},
       "owner":"runtime-session",
       "target":{"slotId":"set","address":{"compositionInstances":[],"terminal":["close"]}},
       "set":{"position":[0,0,4],"lens":{"fovDeg":20}},"clear":[],"resetAll":false,
       "durationMs":500,"easing":"ease-out","clock":"gameplay","skippable":true,"await":false},
      {"id":"aim","kind":"set-stage-transform","position":{"start":3,"order":0},
       "owner":"runtime-session",
       "target":{"slotId":"set","address":{"compositionInstances":[],"terminal":["wide"]}},
       "set":{"lookAt":{"worldPoint":[10,0,0],"up":[0,1,0]}},"clear":[],"resetAll":false,
       "durationMs":700,"easing":"linear","clock":"gameplay","await":true},
      {"id":"back","kind":"set-stage-camera","position":{"start":4,"order":0},
       "owner":"runtime-session","target":{"slotId":"set"},"selectionOwner":"invocation",
       "camera":{"compositionInstances":[],"terminal":["wide"]},"durationMs":300,
       "easing":"linear","clock":"unscaled","skippable":true,"await":false}])json");
    cues[2]["skippable"] = skippable;
    return cues;
}

void session_stage(Json& document)
{
    document["stages"].push_back(parse(R"json({"id":"set","space":"world-3d","nodes":[
        {"id":"wide","camera":{"projection":"perspective-3d","fovDeg":60,"near":1,"far":20}},
        {"id":"close","camera":{"projection":"perspective-3d","fovDeg":30,"near":1,"far":20}}],
      "outputs":[{"id":"view","camera":{"compositionInstances":[],"terminal":["wide"]},
        "target":{"kind":"viewport"}}]})json"));
    document["sessionStages"] =
        parse(R"json([{"slotId":"set","stage":{"kind":"stage","id":"set"}}])json");
}

Fixture stage_session(bool skippable, const std::function<void(Json&, Json&)>& amend = {})
{
    return make_session([&](Json& document, Json& dialogue) {
        session_stage(document);
        dialogue["program"]["blocks"][0]["segments"][0]["cues"] = stage_cues(skippable);
        if (amend)
            amend(document, dialogue);
    });
}

runtime::RuntimeDispatchResult reveal(Fixture& fixture, double progress)
{
    const auto& frame = *dialogue_frame(fixture);
    return dispatch(fixture,
                    core::AdvanceDialogueRevealInput{frame.frame_id, frame.dialogue,
                                                     *frame.position.segment, progress, false});
}

std::string shown_camera(const core::SessionState& state)
{
    const core::StageMountKey mount{state.session_presentation_owner(),
                                    make_id<core::StageMountSlotIdTag>("set")};
    const auto* camera = state.selected_stage_camera(mount, {});
    return camera ? camera->terminal.back().text() : "";
}
std::string shown_camera(const Fixture& fixture)
{
    return shown_camera(fixture.session->presentation_state());
}

std::size_t changed_nodes(const Fixture& fixture)
{
    return fixture.session->presentation_state().stage_desired_state().size();
}

template<class Operation> std::vector<Operation> operations(const Fixture& fixture)
{
    std::vector<Operation> result;
    for (const auto& operation : fixture.presentation.presentation_operations)
        if (const auto* value = operation.get_if<Operation>())
            result.push_back(*value);
    return result;
}

} // namespace

TEST_CASE("Stage cues commit at their point and hold later cues only while awaited",
          "[dialogue-interrupt][spatial][camera]")
{
    auto fixture = stage_session(true);
    start(fixture);
    REQUIRE(handled(reveal(fixture, 0.3)));
    CHECK(shown_camera(fixture) == "close");
    CHECK(changed_nodes(fixture) == 0);

    REQUIRE(handled(reveal(fixture, 1.0)));
    const auto eases = operations<core::DirectTransformOperation>(fixture);
    REQUIRE(eases.size() == 2);
    CHECK(eases[0].write.set ==
          std::set{core::StageNodeChannel::Position, core::StageNodeChannel::Lens});
    CHECK_FALSE(eases[0].completion);
    CHECK(eases[1].write.set == std::set{core::StageNodeChannel::Rotation});
    REQUIRE(eases[1].completion);
    CHECK(eases[1].completion->owner == dialogue_frame(fixture)->frame_id);
    CHECK(changed_nodes(fixture) == 2);
    // The cursor is past the awaited cue, and the last cut waits behind it.
    CHECK(dialogue_frame(fixture)->position.next_cue == 3);
    CHECK(shown_camera(fixture) == "close");
    CHECK(dispatch(fixture, core::ContinueInput{}).disposition ==
          runtime::RuntimeInputDisposition::Unhandled);

    REQUIRE(handled(dispatch(
        fixture, core::CompletePresentationInput{eases[1].common.id, eases[1].completion->owner,
                                                 eases[1].completion->blocker})));
    CHECK(shown_camera(fixture) == "wide");
    const auto blends = operations<core::CameraSelectionOperation>(fixture);
    REQUIRE(blends.size() == 1);
    CHECK_FALSE(blends[0].completion);
    CHECK(blends[0].common.clock == core::LayoutClockDomain::UnscaledPresentation);
    CHECK(dialogue_frame(fixture)->position.reveal_progress == 1.0);

    REQUIRE(handled(dispatch(fixture, interrupt("press"))));
    CHECK(shown_camera(fixture) == "wide");

    // Leaving the Dialogue drops its selection and keeps what it did to the mount.
    auto ended = stage_session(true, [](Json&, Json& dialogue) {
        auto& program = dialogue["program"];
        program["entryBlockId"] = "verdict";
        program["blocks"][3]["segments"][0]["cues"] = stage_cues(true);
        program["blocks"][0]["segments"][0]["cues"] = Json::array();
    });
    REQUIRE(dispatch(ended, core::StartRuntimeInput{}).diagnostics.empty());
    REQUIRE(active_segment(ended) == "verdict-line");
    REQUIRE(handled(dispatch(ended, core::FastForwardInput{})));
    REQUIRE(handled(dispatch(ended, core::AdvanceTimeInput{std::chrono::milliseconds{1}})));
    CHECK(dialogue_frame(ended) == nullptr);
    CHECK(ended.session->presentation_state().stage_cameras().empty());
    CHECK(changed_nodes(ended) == 2);
}

TEST_CASE("Leaving a Line settles only skippable awaited Stage cues",
          "[dialogue-interrupt][spatial][camera]")
{
    const bool skippable = GENERATE(true, false);
    const bool navigate = GENERATE(true, false);
    CAPTURE(skippable, navigate);
    auto fixture = stage_session(skippable);
    start(fixture);
    REQUIRE(handled(reveal(fixture, 1.0)));
    const auto ease = operations<core::DirectTransformOperation>(fixture).back();
    REQUIRE(ease.completion);
    const auto leave = [&] {
        return navigate
                   ? dispatch(fixture,
                              core::StatementNavigationInput{
                                  core::StatementNavigationDirection::Next, occurrence(fixture)})
                   : dispatch(fixture, interrupt("press"));
    };
    const core::CompletePresentationInput completion{ease.common.id, ease.completion->owner,
                                                     ease.completion->blocker};
    const std::string next = navigate ? "second" : "aside-line";
    const auto left = leave();
    if (!skippable) {
        CHECK(left.disposition == runtime::RuntimeInputDisposition::Unhandled);
        CHECK(active_segment(fixture) == "first");
        REQUIRE(handled(dispatch(fixture, completion)));
        REQUIRE(handled(leave()));
        CHECK(active_segment(fixture) == next);
        return;
    }
    REQUIRE(handled(left));
    CHECK(active_segment(fixture) == next);
    // Crossed cues stay, and the last cut never runs.
    CHECK(shown_camera(fixture) == "close");
    CHECK(changed_nodes(fixture) == 2);
    CHECK(operations<core::CameraSelectionOperation>(fixture).empty());
    const auto stale = dispatch(fixture, completion);
    REQUIRE(stale.diagnostics.size() == 1);
    CHECK(stale.diagnostics.front().code == "runtime.stale_presentation_completion");
    CHECK(active_segment(fixture) == next);
}

TEST_CASE("Skip commits Stage cues in order and stops at a required one",
          "[dialogue-interrupt][spatial][camera]")
{
    const bool skippable = GENERATE(true, false);
    CAPTURE(skippable);
    auto fixture = stage_session(skippable);
    start(fixture);
    REQUIRE(handled(dispatch(fixture, core::FastForwardInput{})));
    CHECK(changed_nodes(fixture) == 2);
    CHECK(operations<core::DirectTransformOperation>(fixture).size() == (skippable ? 0u : 1u));
    CHECK(operations<core::CameraSelectionOperation>(fixture).empty());
    CHECK(shown_camera(fixture) == (skippable ? "wide" : "close"));
    CHECK((active_segment(fixture) == "first") == !skippable);
}

TEST_CASE("A Handoff suspends the Camera a Dialogue cue selected",
          "[dialogue-interrupt][spatial][camera]")
{
    auto fixture = stage_session(true, [](Json& document, Json&) {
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
    REQUIRE(handled(reveal(fixture, 0.5)));
    REQUIRE(shown_camera(fixture) == "close");
    REQUIRE(
        handled(dispatch(fixture, interrupt("adjourn", {payload("item", std::string("key"))}))));
    CHECK(shown_camera(fixture).empty());
    CHECK(changed_nodes(fixture) == 1);
    REQUIRE(handled(dispatch(fixture, core::AdvanceTimeInput{std::chrono::milliseconds{16}})));
    REQUIRE(handled(dispatch(fixture, core::ContinueInput{})));
    REQUIRE(handled(dispatch(fixture, core::AdvanceTimeInput{std::chrono::milliseconds{16}})));
    REQUIRE(active_segment(fixture) == "skip-line");
    CHECK(shown_camera(fixture) == "close");
}

TEST_CASE("Compiled Stage cues are points with a target that can exist",
          "[dialogue-interrupt][spatial][compiled-project]")
{
    struct Case {
        std::size_t cue;
        const char* field;
        const char* value;
        const char* code;
    };
    const auto test = GENERATE(
        Case{0, "position", R"({"start":1,"end":2,"order":0})",
             "compiled_project.invalid_dialogue_cue_placement"},
        Case{0, "camera", R"({"compositionInstances":[],"terminal":["gone"]})",
             "spatial.invalid_camera_selection"},
        Case{0, "selectionOwner", R"("active-room")", "spatial.invalid_camera_selection_owner"},
        Case{1, "set", R"({"lens":{"zoom":2}})", "spatial.camera_lens_projection_mismatch"},
        Case{1, "target",
             R"({"slotId":"set","address":{"compositionInstances":[],"terminal":["gone"]}})",
             "spatial.invalid_transform_target"});
    CAPTURE(test.cue, test.field);
    auto document = load_document("dialogue-program.json");
    session_stage(document);
    for (auto& dialogue : document["definitions"]["dialogues"].array_range()) {
        if (dialogue["id"] != "intro")
            continue;
        dialogue["program"] = interrupt_program();
        dialogue["interrupts"] = interrupts();
        auto cues = stage_cues(true);
        cues[test.cue][test.field] = parse(test.value);
        dialogue["program"]["blocks"][0]["segments"][0]["cues"] = std::move(cues);
    }
    const auto decoded = core::decode_compiled_project(document, "invalid-stage-cues.json");
    REQUIRE_FALSE(decoded);
    CHECK(diagnostics_have_code(decoded.error(), test.code));
}

} // namespace dialogue_interrupt_tests
} // namespace noveltea::script::test
