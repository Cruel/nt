#include <catch2/catch_test_macros.hpp>

#include "noveltea/core/compiled_project_codec.hpp"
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

namespace noveltea::script::test {
namespace {

using TypedExecutionKernel = runtime::RuntimeExecutor;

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

core::CompiledProject decode_document(jsoncons::json document, std::string_view source_name)
{
    auto decoded = core::decode_compiled_project(document, std::string(source_name));
    REQUIRE(decoded);
    return std::move(decoded).value();
}

jsoncons::json& definition_by_id(jsoncons::json& definitions, std::string_view collection,
                                 std::string_view id)
{
    for (auto& definition : (definitions[std::string(collection)]).array_range()) {
        if (definition["id"].as<std::string>() == id)
            return definition;
    }
    FAIL("Compiled fixture definition is missing");
    return definitions;
}

struct RuntimeFixture {
    test_support::MemoryScriptSource sources;
    ScriptRuntime runtime;

    RuntimeFixture() { REQUIRE(runtime.initialize({&sources})); }
};

void install_dialogue_functions(ScriptRuntime& runtime, bool can_finish = true)
{
    const std::string finish = can_finish ? "true" : "false";
    REQUIRE(runtime.execute("function after_localized_line() noveltea.notify('localized') end\n"
                            "function show_lua_line() return true end\n"
                            "function dialogue_line() return 'Lua line.' end\n"
                            "function yielding_dialogue_effect() noveltea.notify('segment-start'); "
                            "coroutine.yield(); noveltea.notify('segment-end') end\n"
                            "function can_finish_dialogue() return " +
                                finish +
                                " end\n"
                                "function final_choice_label() return 'Finish' end\n"
                                "function finish_dialogue() noveltea.notify('finished') end",
                            "dialogue-test-setup"));
}

const core::DialogueFrame& active_dialogue(const TypedExecutionKernel& kernel)
{
    REQUIRE_FALSE(kernel.state().flow_stack().empty());
    const auto* frame = std::get_if<core::DialogueFrame>(&kernel.state().flow_stack().back());
    REQUIRE(frame != nullptr);
    return *frame;
}

core::FlowBlocker active_blocker(const TypedExecutionKernel& kernel)
{
    REQUIRE(kernel.state().blocker());
    return *kernel.state().blocker();
}

void complete_input(TypedExecutionKernel& kernel)
{
    const auto blocker = active_blocker(kernel);
    REQUIRE(core::flow_blocker_kind(blocker) == core::FlowBlockerKind::Input);
    REQUIRE(kernel.complete(core::flow_blocker_owner(blocker), core::flow_blocker_handle(blocker)));
}

void resume_active_script(TypedExecutionKernel& kernel)
{
    const auto blocker = active_blocker(kernel);
    const auto* script = std::get_if<core::ScriptFlowBlocker>(&blocker);
    REQUIRE(script != nullptr);
    auto resumed = kernel.resume_script(script->owner, script->handle);
    REQUIRE(resumed);
    REQUIRE(std::holds_alternative<ScriptInvocationCompleted>(resumed.value()));
}

const core::InputFlowBlocker& require_input_blocker(const core::FlowRunOutcome& outcome)
{
    const auto* blocked = std::get_if<core::FlowBlockedOutcome>(&outcome);
    REQUIRE(blocked != nullptr);
    const auto* input = std::get_if<core::InputFlowBlocker>(&blocked->blocker);
    REQUIRE(input != nullptr);
    return *input;
}

void progress_intro_to_choice(TypedExecutionKernel& kernel)
{
    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(kernel.run_until_blocked(100, "en")));
    complete_input(kernel);
    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(kernel.run_until_blocked(100, "en")));
    complete_input(kernel);
    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(kernel.run_until_blocked(100, "en")));
    complete_input(kernel);
    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(kernel.run_until_blocked(100, "en")));
    REQUIRE(core::flow_blocker_kind(active_blocker(kernel)) == core::FlowBlockerKind::Script);
    resume_active_script(kernel);
    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(kernel.run_until_blocked(100, "en")));
    REQUIRE(core::flow_blocker_kind(active_blocker(kernel)) == core::FlowBlockerKind::Input);
}

jsoncons::json minimal_dialogue_program(std::string_view log_mode, bool line_logged,
                                        bool choice_logged,
                                        std::string_view line_effect_source = {})
{
    auto program = noveltea::core::json_access::parse(
                       R"json({
          "blocks": [
            {
              "defaultSpeaker": null,
              "id": "start",
              "kind": "sequence",
              "segments": [
                {
                  "autosaveSafePoint": false,
                  "effects": [],
                  "id": "line",
                  "kind": "line",
                  "logged": true,
                  "cues": [],
                  "showOnce": false,
                  "speaker": null,
                  "text": {"markup": "plain", "source": {"kind": "inline", "text": "Line"}}
                }
              ]
            },
            {"id": "decision", "kind": "choice"},
            {
              "defaultSpeaker": null,
              "id": "final",
              "kind": "sequence",
              "segments": [
                {
                  "autosaveSafePoint": false,
                  "effects": [],
                  "id": "done",
                  "kind": "line",
                  "logged": false,
                  "cues": [],
                  "showOnce": false,
                  "speaker": null,
                  "text": {"markup": "plain", "source": {"kind": "inline", "text": "Done"}}
                }
              ]
            }
          ],
          "edges": [
            {"fromBlockId": "start", "id": "next", "kind": "next", "toBlockId": "decision"},
            {
              "autosaveSafePoint": false,
              "effects": [],
              "fromBlockId": "decision",
              "id": "choose",
              "kind": "choice",
              "label": {"markup": "active-text", "source": {"kind": "inline", "text": "Choice"}},
              "logged": true,
              "toBlockId": "final"
            }
          ],
          "entryBlockId": "start"
        })json")
                       .value();

    program["blocks"][0]["segments"][0]["logged"] = line_logged;
    program["edges"][1]["logged"] = choice_logged;
    if (!line_effect_source.empty()) {
        program["blocks"][0]["segments"][0]["effects"] = jsoncons::json::array(
            {jsoncons::json::object({{"id", "line-effect"},
                                     {"kind", "run-lua"},
                                     {"source", std::string(line_effect_source)}})});
    }
    program["settings"] =
        jsoncons::json::object({{"logMode", std::string(log_mode)}, {"showDisabledChoices", true}});
    return program;
}

core::CompiledProject make_minimal_dialogue_project(std::string_view log_mode, bool line_logged,
                                                    bool choice_logged,
                                                    std::string_view line_effect_source = {})
{
    auto document = load_document("dialogue-program.json");
    auto& intro = definition_by_id(document["definitions"], "dialogues", "intro");
    auto program =
        minimal_dialogue_program(log_mode, line_logged, choice_logged, line_effect_source);
    intro["program"] = std::move(program);
    intro["settings"] = jsoncons::json(intro.at("program").at("settings"));
    intro["program"].erase("settings");
    intro["completion"] = jsoncons::json::object({{"kind", "end"}});
    document["entrypoint"] = jsoncons::json::object(
        {{"kind", "dialogue"},
         {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "intro"}})}});
    return decode_document(std::move(document), "minimal-dialogue-runtime.json");
}

} // namespace

TEST_CASE("typed Dialogue execution covers blocks segments edges waits history and typed view")
{
    RuntimeFixture fixture;
    install_dialogue_functions(fixture.runtime);
    auto project = decode_document(load_document("dialogue-program.json"), "dialogue-program.json");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();

    auto first = kernel->run_until_blocked(100, "en");
    require_input_blocker(first);
    auto view = kernel->dialogue_view();
    REQUIRE(view);
    REQUIRE(view.value().line);
    CHECK(view.value().line->text == "Inline dialogue.");
    CHECK(view.value().line->speaker == core::CharacterId::create("hero").value());
    auto runtime_ui = kernel->runtime_ui_view("en");
    REQUIRE(runtime_ui);
    CHECK(runtime_ui.value().mode == "dialogue");
    REQUIRE(runtime_ui.value().dialogue);
    REQUIRE(runtime_ui.value().dialogue->line);
    CHECK(runtime_ui.value().dialogue->line->text == view.value().line->text);
    CHECK_FALSE(runtime_ui.value().scene);
    CHECK_FALSE(runtime_ui.value().room);
    CHECK_FALSE(runtime_ui.value().interaction);
    CHECK(kernel->state().dialogue_line_visits(
              {core::DialogueId::create("intro").value(),
               core::DialogueSegmentId::create("inline-line").value()}) == 1);
    CHECK(kernel->state().text_log().size() == 1);

    complete_input(*kernel);
    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(kernel->run_until_blocked(100, "en")));
    CHECK(kernel->gateway().global_property(core::PropertyId::create("flag").value()).value() ==
          core::RuntimeValue{true});
    CHECK(kernel->state().presented_text()->text == "Welcome.");
    view = kernel->dialogue_view("en");
    REQUIRE(view);
    REQUIRE(view.value().window_entries.size() == 1);
    CHECK(view.value().window_entries.front().text == "Welcome.");
    CHECK(view.value().window_entries.front().is_current);
    REQUIRE(view.value().previous_line);
    CHECK(view.value().previous_line->text == "Inline dialogue.");
    CHECK_FALSE(view.value().previous_line->is_current);
    REQUIRE(kernel->gateway().command_queue().size() == 1);
    auto first_autosave = kernel->gateway().command_queue().pop_front();
    REQUIRE(first_autosave.has_value());
    CHECK((first_autosave->payload).holds<runtime::RequestAutosaveCommand>());

    complete_input(*kernel);
    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(kernel->run_until_blocked(100, "en")));
    CHECK(kernel->state().presented_text()->text == "Lua line.");
    complete_input(*kernel);

    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(kernel->run_until_blocked(100, "en")));
    REQUIRE(core::flow_blocker_kind(active_blocker(*kernel)) == core::FlowBlockerKind::Script);
    const auto suspended_position = active_dialogue(*kernel).position;
    resume_active_script(*kernel);
    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(kernel->run_until_blocked(100, "en")));
    CHECK(suspended_position.awaiting_completion);

    view = kernel->dialogue_view();
    REQUIRE(view);
    REQUIRE(view.value().choice);
    REQUIRE(view.value().choice->options.size() == 2);
    const auto blocker = active_blocker(*kernel);
    const auto* input = std::get_if<core::InputFlowBlocker>(&blocker);
    REQUIRE(input != nullptr);
    REQUIRE(kernel->choose_dialogue_option(
        input->owner, input->handle, core::DialogueEdgeId::create("choice-redirect").value()));
    CHECK(kernel->state().dialogue_choice_visits(
              {core::DialogueId::create("intro").value(),
               core::DialogueEdgeId::create("choice-redirect").value()}) == 1);
    CHECK(kernel->state().text_log().size() == 2);

    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(kernel->run_until_blocked(100, "en")));
    CHECK(kernel->gateway().global_property(core::PropertyId::create("count").value()).value() ==
          core::RuntimeValue{std::int64_t{4}});
    CHECK(kernel->state().presented_text()->text == "Final line.");
    REQUIRE(kernel->gateway().command_queue().size() == 1);
    auto second_autosave = kernel->gateway().command_queue().pop_front();
    REQUIRE(second_autosave.has_value());
    CHECK((second_autosave->payload).holds<runtime::RequestAutosaveCommand>());

    complete_input(*kernel);
    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(kernel->run_until_blocked(100, "en")));
    CHECK(active_dialogue(*kernel).dialogue == core::DialogueId::create("epilogue").value());
    CHECK(kernel->state().presented_text()->text == "Epilogue.");
}

TEST_CASE("Dialogue Window retains inherited presentation and bounds entries independently of log")
{
    RuntimeFixture fixture;
    install_dialogue_functions(fixture.runtime);
    auto document = load_document("dialogue-program.json");
    auto& dialogue = definition_by_id(document["definitions"], "dialogues", "intro");
    dialogue["presentationMode"] = "nvl";
    dialogue["windowPolicy"] = "append";
    dialogue["includeChoicesInWindow"] = true;
    dialogue["maxWindowEntries"] = 3;
    dialogue["meta"] = jsoncons::json::object({{"base", true}, {"tone", "dialogue"}});
    auto& block = dialogue["program"]["blocks"][0];
    block["meta"] = jsoncons::json::object({{"tone", "block"}});
    block["segments"][2]["meta"] = jsoncons::json::object({{"tone", "line"}});
    SECTION("clear-before-append on the next line")
    {
        dialogue["program"]["blocks"][3]["segments"][0]["clearWindow"] = true;
    }
    SECTION("explicit clear-window segment")
    {
        auto& segments = dialogue["program"]["blocks"][3]["segments"];
        segments.insert((segments).array_range().begin(),
                        jsoncons::json(jsoncons::json::object(
                            {{"id", "clear-window"}, {"kind", "clear-window"}})));
    }
    auto project = decode_document(std::move(document), "dialogue-window.json");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();
    for (int i = 0; i < 3; ++i) {
        require_input_blocker(kernel->run_until_blocked(100, "en"));
        REQUIRE(active_dialogue(*kernel).window.entries.size() == static_cast<std::size_t>(i + 1));
        if (i != 2)
            complete_input(*kernel);
    }
    auto view = kernel->dialogue_view("en");
    REQUIRE(view);
    REQUIRE(view.value().window_entries.size() == 3);
    CHECK(view.value().presentation_mode == "nvl");
    CHECK(view.value().window_entries[0].text == "Inline dialogue.");
    CHECK(view.value().window_entries[1].text == "Welcome.");
    CHECK(view.value().window_entries[2].text == "Lua line.");
    CHECK_FALSE(view.value().window_entries[0].is_current);
    CHECK(view.value().window_entries[2].is_current);
    const auto& metadata = view.value().window_entries[2].entry.meta;
    REQUIRE(metadata.size() == 2);
    CHECK(metadata[0].first == "base");
    CHECK(metadata[1].first == "tone");
    CHECK(metadata[0].second == core::PersistableValue{true});
    CHECK(metadata[1].second == core::PersistableValue{std::string{"line"}});
    complete_input(*kernel);
    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(kernel->run_until_blocked(100, "en")));
    resume_active_script(*kernel);
    require_input_blocker(kernel->run_until_blocked(100, "en"));
    const auto blocker = active_blocker(*kernel);
    const auto* input = std::get_if<core::InputFlowBlocker>(&blocker);
    REQUIRE(input);
    REQUIRE(kernel->choose_dialogue_option(
        input->owner, input->handle, core::DialogueEdgeId::create("choice-redirect").value()));
    const auto& chosen = active_dialogue(*kernel).window.entries;
    REQUIRE(chosen.size() == 3);
    CHECK(chosen.front().sequence == 2);
    CHECK(chosen.back().kind == core::DialogueWindowEntryKind::Choice);
    CHECK(chosen.back().sequence == 4);
    require_input_blocker(kernel->run_until_blocked(100, "en"));
    const auto& cleared = active_dialogue(*kernel).window.entries;
    REQUIRE(cleared.size() == 1);
    CHECK(cleared.front().sequence == 5);
    CHECK(cleared.front().raw_text == "Final line.");
    CHECK(kernel->state().text_log().size() >= 2);
}

TEST_CASE("Dialogue nested If resumes a yielding command without re-evaluating the branch")
{
    RuntimeFixture fixture;
    install_dialogue_functions(fixture.runtime);

    auto document = load_document("dialogue-program.json");
    auto& intro = definition_by_id(document["definitions"], "dialogues", "intro");
    auto program = minimal_dialogue_program("everything", true, true);
    program["blocks"][0]["segments"][0]["effects"] = jsoncons::json::array({
        jsoncons::json::object(
            {{"id", "branch"},
             {"kind", "if"},
             {"condition", jsoncons::json::object({{"kind", "always"}})},
             {"then", jsoncons::json::array({
                          jsoncons::json::object({{"id", "yield"},
                                                  {"kind", "run-lua"},
                                                  {"source", "yielding_dialogue_effect()"}}),
                          jsoncons::json::object(
                              {{"id", "nested-after"},
                               {"kind", "notify"},
                               {"message", jsoncons::json::object(
                                               {{"markup", "plain"},
                                                {"source", jsoncons::json::object(
                                                               {{"kind", "inline"},
                                                                {"text", "nested-after"}})}})}}),
                      })},
             {"else", jsoncons::json::array()}}),
        jsoncons::json::object(
            {{"id", "root-after"},
             {"kind", "notify"},
             {"message", jsoncons::json::object(
                             {{"markup", "plain"},
                              {"source", jsoncons::json::object(
                                             {{"kind", "inline"}, {"text", "root-after"}})}})}}),
    });
    intro["program"] = std::move(program);
    intro["settings"] = jsoncons::json(intro.at("program").at("settings"));
    intro["program"].erase("settings");
    intro["completion"] = jsoncons::json::object({{"kind", "end"}});
    document["entrypoint"] = jsoncons::json::object(
        {{"kind", "dialogue"},
         {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "intro"}})}});

    auto project = decode_document(std::move(document), "nested-dialogue-command.json");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();

    require_input_blocker(kernel->run_until_blocked(100, "en"));
    complete_input(*kernel);
    auto yielded = kernel->run_until_blocked(100, "en");
    REQUIRE(std::holds_alternative<core::FlowBlockedOutcome>(yielded));
    REQUIRE(core::flow_blocker_kind(active_blocker(*kernel)) == core::FlowBlockerKind::Script);
    const auto& suspended = active_dialogue(*kernel).position;
    REQUIRE(suspended.effect_command);
    CHECK(suspended.effect_command->text() == "yield");
    CHECK(suspended.awaiting_completion);

    resume_active_script(*kernel);
    auto next = kernel->run_until_blocked(100, "en");
    require_input_blocker(next);

    std::vector<std::string> notifications;
    for (const auto& event : kernel->gateway().events())
        if (const auto* notification = std::get_if<runtime::NotificationEvent>(&event))
            notifications.push_back(notification->message);
    CHECK(std::ranges::count(notifications, "segment-start") == 1);
    CHECK(std::ranges::count(notifications, "segment-end") == 1);
    CHECK(std::ranges::count(notifications, "nested-after") == 1);
    CHECK(std::ranges::count(notifications, "root-after") == 1);
}

TEST_CASE("Dialogue child Scene UI policy preserves or conceals the exact caller Dialogue")
{
    const auto run_case = [](bool preserve) {
        RuntimeFixture fixture;
        auto project =
            decode_document(load_document("dialogue-program.json"), "dialogue-child-scene-ui.json");
        auto created = test_support::create_execution_kernel(project, fixture.runtime);
        REQUIRE(created);
        auto kernel = std::move(created).value();
        REQUIRE(std::holds_alternative<core::DialogueFrame>(kernel->state().flow_stack().back()));
        const auto caller_id = core::flow_frame_id(kernel->state().flow_stack().back());
        const auto caller_position =
            std::get<core::DialogueFrame>(kernel->state().flow_stack().back()).position;

        REQUIRE(kernel->flow().call_child(core::SceneId::create("opening").value(), {},
                                          caller_position, preserve));
        REQUIRE(kernel->state().flow_stack().size() == 2);
        const auto& scene = std::get<core::SceneFrame>(kernel->state().flow_stack().back());
        CHECK(scene.preserved_dialogue_caller ==
              (preserve ? std::optional<core::FlowFrameId>{caller_id} : std::nullopt));

        auto ui = kernel->runtime_ui_view("en");
        REQUIRE(ui);
        REQUIRE(ui.value().scene);
        if (preserve) {
            REQUIRE(ui.value().dialogue);
            CHECK(ui.value().dialogue->frame == caller_id);
            CHECK(ui.value().dialogue->dialogue == core::DialogueId::create("intro").value());
        } else {
            CHECK_FALSE(ui.value().dialogue);
        }
    };

    SECTION("preserve") { run_case(true); }
    SECTION("conceal") { run_case(false); }
}

TEST_CASE("typed Dialogue show-once and disabled-choice policy are deterministic")
{
    SECTION("show-once line is skipped after its first recorded presentation")
    {
        RuntimeFixture fixture;
        install_dialogue_functions(fixture.runtime);
        auto project =
            decode_document(load_document("dialogue-program.json"), "dialogue-show-once.json");
        auto created = test_support::create_execution_kernel(project, fixture.runtime);
        REQUIRE(created);
        auto kernel = std::move(created).value();
        REQUIRE(
            std::holds_alternative<core::FlowBlockedOutcome>(kernel->run_until_blocked(100, "en")));
        complete_input(*kernel);
        REQUIRE(kernel->flow().apply_target(core::DialogueId::create("intro").value()));
        REQUIRE(
            std::holds_alternative<core::FlowBlockedOutcome>(kernel->run_until_blocked(100, "en")));
        CHECK(kernel->state().presented_text()->text == "Welcome.");
        CHECK(kernel->state().dialogue_line_visits(
                  {core::DialogueId::create("intro").value(),
                   core::DialogueSegmentId::create("inline-line").value()}) == 1);
    }

    SECTION("hidden disabled choices are omitted")
    {
        RuntimeFixture fixture;
        install_dialogue_functions(fixture.runtime, false);
        auto project =
            decode_document(load_document("dialogue-program.json"), "dialogue-hidden-choice.json");
        auto created = test_support::create_execution_kernel(project, fixture.runtime);
        REQUIRE(created);
        auto kernel = std::move(created).value();
        progress_intro_to_choice(*kernel);
        auto view = kernel->dialogue_view();
        REQUIRE(view);
        REQUIRE(view.value().choice);
        REQUIRE(view.value().choice->options.size() == 1);
        CHECK(view.value().choice->options.front().enabled);
    }

    SECTION("shown disabled choices remain unselectable without consuming the blocker")
    {
        RuntimeFixture fixture;
        install_dialogue_functions(fixture.runtime, false);
        auto document = load_document("dialogue-program.json");
        auto& intro = definition_by_id(document["definitions"], "dialogues", "intro");
        intro["settings"]["showDisabledChoices"] = true;
        auto project = decode_document(std::move(document), "dialogue-disabled-choice.json");
        auto created = test_support::create_execution_kernel(project, fixture.runtime);
        REQUIRE(created);
        auto kernel = std::move(created).value();
        progress_intro_to_choice(*kernel);
        auto view = kernel->dialogue_view();
        REQUIRE(view);
        REQUIRE(view.value().choice);
        REQUIRE(view.value().choice->options.size() == 2);
        CHECK_FALSE(view.value().choice->options[1].enabled);
        const auto blocker = active_blocker(*kernel);
        const auto* input = std::get_if<core::InputFlowBlocker>(&blocker);
        REQUIRE(input != nullptr);
        CHECK_FALSE(kernel->choose_dialogue_option(
            input->owner, input->handle, core::DialogueEdgeId::create("choice-final").value()));
        REQUIRE(kernel->state().blocker());
        REQUIRE(kernel->choose_dialogue_option(
            input->owner, input->handle, core::DialogueEdgeId::create("choice-redirect").value()));
    }
}

TEST_CASE("typed Dialogue Stage and Media Slots are self-contained retained presentation")
{
    RuntimeFixture fixture;
    install_dialogue_functions(fixture.runtime);
    auto document = load_document("dialogue-program.json");
    auto& hero = definition_by_id(document["definitions"], "characters", "hero");
    auto angry = jsoncons::json(hero["expressions"][0]);
    angry["id"] = "angry";
    hero["expressions"].push_back(std::move(angry));
    auto rival = hero;
    rival["id"] = "rival";
    document["definitions"]["characters"].push_back(std::move(rival));

    auto& intro = definition_by_id(document["definitions"], "dialogues", "intro");
    intro["stageSlots"] = jsoncons::json::array({
        jsoncons::json::object(
            {{"id", "speaker-left"},
             {"speakerSync", true},
             {"initial",
              jsoncons::json::object(
                  {{"character", jsoncons::json::object({{"kind", "character"}, {"id", "hero"}})},
                   {"profileId", "stage"},
                   {"poseId", "default"},
                   {"expressionId", "neutral"},
                   {"appearanceId", nullptr},
                   {"position", "left"},
                   {"offset", jsoncons::json::object({{"x", 0.0}, {"y", 0.0}})},
                   {"scale", 1.0},
                   {"visible", true},
                   {"weight", 0.75}})}}),
    });
    intro["mediaSlots"] = jsoncons::json::array({
        jsoncons::json::object(
            {{"id", "portrait"},
             {"visible", true},
             {"initial",
              jsoncons::json::object(
                  {{"kind", "character"},
                   {"character", jsoncons::json::object({{"kind", "character"}, {"id", "hero"}})},
                   {"profileId", "stage"},
                   {"poseId", "default"},
                   {"expressionId", "neutral"},
                   {"appearanceId", nullptr},
                   {"weight", 0.25}})}}),
    });
    auto& first_line = intro["program"]["blocks"][0]["segments"][0];
    first_line["cues"] = jsoncons::json::array({
        jsoncons::json::object(
            {{"id", "stage-update"},
             {"kind", "stage"},
             {"position", jsoncons::json::object({{"offset", 0}, {"order", 0}})},
             {"mutation",
              jsoncons::json::object({{"slotId", "speaker-left"},
                                      {"action", "update"},
                                      {"position", "right"},
                                      {"offset", jsoncons::json::object({{"x", 5.0}, {"y", -3.0}})},
                                      {"scale", 1.2}})}}),
        jsoncons::json::object({{"id", "speaker-expression"},
                                {"kind", "speaker-expression"},
                                {"position", jsoncons::json::object({{"offset", 0}, {"order", 1}})},
                                {"expressionId", "angry"},
                                {"weight", 0.4}}),
        jsoncons::json::object(
            {{"id", "media-hide"},
             {"kind", "media"},
             {"position", jsoncons::json::object({{"offset", 0}, {"order", 2}})},
             {"mutation", jsoncons::json::object({{"slotId", "portrait"}, {"action", "hide"}})}}),
    });
    auto& second_line = intro["program"]["blocks"][0]["segments"][1];
    second_line["cues"] = jsoncons::json::array({
        jsoncons::json::object(
            {{"id", "stage-rival"},
             {"kind", "stage"},
             {"position", jsoncons::json::object({{"offset", 0}, {"order", 0}})},
             {"mutation",
              jsoncons::json::object(
                  {{"slotId", "speaker-left"},
                   {"action", "update"},
                   {"character", jsoncons::json::object({{"kind", "character"}, {"id", "rival"}})},
                   {"position", "center"}})}}),
    });

    auto project = decode_document(std::move(document), "dialogue-presentation.json");
    auto created = test_support::create_execution_kernel(project, fixture.runtime);
    REQUIRE(created);
    auto kernel = std::move(created).value();

    const auto& initial = active_dialogue(*kernel);
    REQUIRE(initial.stage_slots.size() == 1);
    REQUIRE(initial.stage_slots[0].value);
    CHECK(initial.stage_slots[0].value->character == core::CharacterId::create("hero").value());
    CHECK(initial.stage_slots[0].value->position == core::compiled::ActorPosition::Left);
    REQUIRE(initial.media_slots.size() == 1);
    REQUIRE(initial.media_slots[0].content);
    CHECK(initial.media_slots[0].visible);
    CHECK(initial.stage_slots[0].value->expression_weight == 0.75);
    CHECK(std::get<core::compiled::DialogueCharacterMedia>(*initial.media_slots[0].content)
              .expression_weight == 0.25);

    require_input_blocker(kernel->run_until_blocked(100, "en"));
    const auto* compiled_intro = project.find_dialogue(core::DialogueId::create("intro").value());
    REQUIRE(compiled_intro != nullptr);
    const auto* sequence =
        std::get_if<core::compiled::DialogueSequenceBlock>(&compiled_intro->program.blocks[0]);
    REQUIRE(sequence != nullptr);
    const auto* first_compiled_line =
        std::get_if<core::compiled::DialogueLineSegment>(&sequence->segments[0]);
    REQUIRE(first_compiled_line != nullptr);
    auto position = active_dialogue(*kernel).position;
    REQUIRE(kernel->flow().apply_dialogue_cues(active_dialogue(*kernel).dialogue, position,
                                               core::CharacterId::create("hero").value(),
                                               first_compiled_line->cues));
    auto view = kernel->dialogue_view();
    REQUIRE(view);
    REQUIRE(view.value().stage_slots.size() == 1);
    REQUIRE(view.value().stage_slots[0].presentation);
    CHECK(view.value().stage_slots[0].presentation->character ==
          core::CharacterId::create("hero").value());
    CHECK(view.value().stage_slots[0].presentation->expression_id ==
          core::CharacterExpressionId::create("angry").value());
    CHECK(view.value().stage_slots[0].presentation->expression_weight == 0.4);

    const auto angry_id = core::CharacterExpressionId::create("angry").value();
    const auto stage_weight = [&](std::optional<core::CharacterExpressionId> expression,
                                  std::optional<double> weight) {
        core::compiled::DialogueStageMutation mutation{
            .slot_id = core::DialogueStageSlotId::create("speaker-left").value(),
            .expression_id = std::move(expression),
            .expression_weight = weight};
        const std::vector<core::compiled::DialogueSemanticCue> cues{
            core::compiled::DialogueStageCue{
                core::DialogueCueId::create("weight").value(), {}, std::move(mutation)}};
        REQUIRE(kernel->flow().apply_dialogue_cues(active_dialogue(*kernel).dialogue, position,
                                                   core::CharacterId::create("hero").value(),
                                                   cues));
        const auto& value = active_dialogue(*kernel).stage_slots[0].value;
        REQUIRE(value);
        CHECK(value->expression_id == angry_id);
        return value->expression_weight;
    };
    CHECK(stage_weight(std::nullopt, std::nullopt) == 0.4); // Omitting both preserves both.
    CHECK(stage_weight(std::nullopt, 0.2) == 0.2);          // A weight alone adjusts intensity.
    CHECK(stage_weight(angry_id, 0.6) == 0.6);
    CHECK(stage_weight(angry_id, std::nullopt) == 1.0); // An ID alone resets it.
    CHECK(stage_weight(std::nullopt, 0.3) == 0.3);
    CHECK(view.value().stage_slots[0].presentation->position ==
          core::compiled::ActorPosition::Right);
    CHECK(view.value().stage_slots[0].presentation->offset.x == 5.0);
    CHECK(view.value().stage_slots[0].presentation->offset.y == -3.0);
    CHECK(view.value().stage_slots[0].presentation->scale == 1.2);
    CHECK(view.value().stage_slots[0].speaking);
    REQUIRE(view.value().media_slots.size() == 1);
    REQUIRE(view.value().media_slots[0].content);
    CHECK_FALSE(view.value().media_slots[0].visible);

    complete_input(*kernel);
    require_input_blocker(kernel->run_until_blocked(100, "en"));
    const auto* second_compiled_line =
        std::get_if<core::compiled::DialogueLineSegment>(&sequence->segments[1]);
    REQUIRE(second_compiled_line != nullptr);
    position = active_dialogue(*kernel).position;
    REQUIRE(kernel->flow().apply_dialogue_cues(active_dialogue(*kernel).dialogue, position,
                                               core::CharacterId::create("hero").value(),
                                               second_compiled_line->cues));
    view = kernel->dialogue_view();
    REQUIRE(view);
    REQUIRE(view.value().stage_slots[0].presentation);
    CHECK(view.value().stage_slots[0].presentation->character ==
          core::CharacterId::create("rival").value());
    CHECK(view.value().stage_slots[0].presentation->expression_weight == 1.0);
    CHECK(view.value().stage_slots[0].presentation->profile_id ==
          core::CharacterPresentationProfileId::create("stage").value());
    CHECK(view.value().stage_slots[0].presentation->pose_id ==
          core::CharacterPoseId::create("default").value());
    CHECK(view.value().stage_slots[0].presentation->position ==
          core::compiled::ActorPosition::Center);
    CHECK_FALSE(view.value().stage_slots[0].speaking);
    CHECK_FALSE(view.value().media_slots[0].visible);
}

TEST_CASE("typed Dialogue logging modes and per-item suppression are closed policies")
{
    struct Case {
        const char* mode;
        bool line_logged;
        bool choice_logged;
        std::size_t expected_after_line;
        std::size_t expected_after_choice;
    };
    const Case cases[] = {
        {"everything", true, true, 1, 2},   {"nothing", true, true, 0, 0},
        {"only-lines", true, true, 1, 1},   {"only-choices", true, true, 0, 1},
        {"everything", false, false, 0, 0},
    };

    for (const auto& item : cases) {
        RuntimeFixture fixture;
        auto project =
            make_minimal_dialogue_project(item.mode, item.line_logged, item.choice_logged);
        auto created = test_support::create_execution_kernel(project, fixture.runtime);
        REQUIRE(created);
        auto kernel = std::move(created).value();
        REQUIRE(
            std::holds_alternative<core::FlowBlockedOutcome>(kernel->run_until_blocked(100, "en")));
        CHECK(kernel->state().text_log().size() == item.expected_after_line);
        complete_input(*kernel);
        auto choice = kernel->run_until_blocked(100, "en");
        const auto& input = require_input_blocker(choice);
        REQUIRE(kernel->choose_dialogue_option(input.owner, input.handle,
                                               core::DialogueEdgeId::create("choose").value()));
        CHECK(kernel->state().text_log().size() == item.expected_after_choice);
        if (!kernel->state().text_log().empty())
            CHECK(kernel->state().text_log().back().markup <= core::TextMarkup::ActiveText);
    }
}

TEST_CASE("typed Dialogue nested Return resumes its caller and failed effects do not advance")
{
    SECTION("Dialogue completion Return resumes a Scene caller")
    {
        RuntimeFixture fixture;
        auto document = load_document("dialogue-program.json");
        auto& intro = definition_by_id(document["definitions"], "dialogues", "intro");
        intro["program"] = minimal_dialogue_program("nothing", false, false);
        intro["program"].erase("settings");
        intro["settings"] =
            jsoncons::json::object({{"logMode", "nothing"}, {"showDisabledChoices", true}});
        intro["completion"] = jsoncons::json::object({{"kind", "return"}});
        auto& opening = definition_by_id(document["definitions"], "scenes", "opening");
        opening["program"]["events"] = jsoncons::json::array({
            jsoncons::json::object(
                {{"id", "call"},
                 {"timeline",
                  jsoncons::json::object({{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}})},
                 {"completionDependencies", jsoncons::json::array()},
                 {"instruction",
                  jsoncons::json::object({{"autosaveSafePoint", false},
                                          {"dialogue", jsoncons::json::object({{"kind", "dialogue"},
                                                                               {"id", "intro"}})},
                                          {"id", "call"},
                                          {"kind", "call-dialogue"},
                                          {"startBlockId", "final"}})}}),
        });
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["entrypoint"] = jsoncons::json::object(
            {{"kind", "scene"},
             {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})}});
        auto project = decode_document(std::move(document), "dialogue-nested-return.json");
        auto created = test_support::create_execution_kernel(project, fixture.runtime);
        REQUIRE(created);
        auto kernel = std::move(created).value();
        REQUIRE(
            std::holds_alternative<core::FlowBlockedOutcome>(kernel->run_until_blocked(100, "en")));
        REQUIRE(kernel->state().flow_stack().size() == 2);
        CHECK(kernel->state().presented_text()->text == "Done");
        complete_input(*kernel);
        auto completed = kernel->run_until_blocked(100, "en");
        const auto* mode = std::get_if<core::FlowModeChangedOutcome>(&completed);
        REQUIRE(mode != nullptr);
        CHECK(std::holds_alternative<core::EndedMode>(mode->mode));
    }

    SECTION("a failing line effect preserves its exact effect cursor")
    {
        RuntimeFixture fixture;
        auto project = make_minimal_dialogue_project("everything", true, true,
                                                     "error('dialogue effect failed')");
        auto created = test_support::create_execution_kernel(project, fixture.runtime);
        REQUIRE(created);
        auto kernel = std::move(created).value();
        REQUIRE(
            std::holds_alternative<core::FlowBlockedOutcome>(kernel->run_until_blocked(100, "en")));
        complete_input(*kernel);
        const auto before = active_dialogue(*kernel).position;
        auto failed = kernel->run_until_blocked(1, "en");
        REQUIRE(std::holds_alternative<core::FlowFaultOutcome>(failed));
        CHECK(active_dialogue(*kernel).position == before);
        CHECK(active_dialogue(*kernel).position.next_effect == 0);
        CHECK(kernel->state().execution_fault());
    }

    SECTION("an invalid child start block leaves the caller position and stack unchanged")
    {
        RuntimeFixture fixture;
        install_dialogue_functions(fixture.runtime);
        auto project = decode_document(load_document("dialogue-program.json"),
                                       "dialogue-invalid-child-target.json");
        auto created = test_support::create_execution_kernel(project, fixture.runtime);
        REQUIRE(created);
        auto kernel = std::move(created).value();
        const auto before = active_dialogue(*kernel).position;
        const auto stack_size = kernel->state().flow_stack().size();
        auto called =
            kernel->flow().call_child(core::DialogueId::create("intro").value(),
                                      core::DialogueBlockId::create("missing-block").value(),
                                      core::FlowFramePosition{before});
        REQUIRE_FALSE(called);
        REQUIRE(kernel->state().flow_stack().size() == stack_size);
        CHECK(active_dialogue(*kernel).position == before);
        CHECK(kernel->state().execution_fault());
    }
}

} // namespace noveltea::script::test
