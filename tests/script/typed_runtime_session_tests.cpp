#include "../support/json_catch_string_makers.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/save_state.hpp"
#include "noveltea/core/save_state_text_codec.hpp"
#include "noveltea/script/script_runtime.hpp"
#include "noveltea/script/stage_controller_context.hpp"
#include "noveltea/runtime/runtime_session.hpp"
#include "noveltea/presentation/room_stage_projection.hpp"
#include "noveltea/presentation/presentation_operation_requests.hpp"
#include "fake_script_source.hpp"
#include "runtime_test_services.hpp"
#include "../support/phase5a_rollback_fixture.hpp"

#include <fstream>
#include <algorithm>
#include <functional>
#include <chrono>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>

#include <noveltea/core/json_access.hpp>

namespace noveltea::script::test {
namespace {

using TypedRuntimeSession = runtime::RuntimeSession;

jsoncons::json load_document(std::string_view filename)
{
    const std::string path = std::string(NOVELTEA_SOURCE_DIR) +
                             "/editor/src/renderer/test/fixtures/compiled-project-golden/" +
                             std::string(filename);
    std::ifstream input(path);
    REQUIRE(input.good());
    const std::string source((std::istreambuf_iterator<char>(input)),
                             std::istreambuf_iterator<char>());
    const auto document = noveltea::core::json_access::parse(source).value();

    return document;
}

core::CompiledProject decode_document(jsoncons::json document, std::string source)
{
    auto decoded = core::decode_compiled_project(document, std::move(source));
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message + " " +
                          diagnostic.json_pointer);
    REQUIRE(decoded);
    return std::move(decoded).value();
}

core::CompiledProject load_project(std::string_view filename,
                                   const std::function<void(jsoncons::json&)>& amend = {})
{
    auto document = load_document(filename);
    if (amend)
        amend(document);
    return decode_document(std::move(document), std::string(filename));
}

core::compiled::InventoryLocation player_inventory_location()
{
    auto inventory = core::InventoryId::create("player");
    REQUIRE(inventory);
    return core::compiled::InventoryLocation{core::compiled::InventoryRef{
        core::compiled::ProjectInventoryOwner{}, std::move(inventory).value()}};
}

jsoncons::json scene_events(jsoncons::json instructions)
{
    jsoncons::json events = jsoncons::json::array();
    for (auto& instruction : (instructions).array_range()) {
        const auto id = instruction.at("id");
        events.push_back(jsoncons::json::object(
            {{"id", id},
             {"timeline",
              jsoncons::json::object({{"trackId", "main"},
                                      {"startMs", 0},
                                      {"durationMs", noveltea::core::json_access::value_or(
                                                         instruction, "durationMs", 0)}})},
             {"completionDependencies", jsoncons::json::array()},
             {"instruction", std::move(instruction)}}));
    }
    return events;
}

jsoncons::json set_global_property_instruction(std::string_view id, std::string_view property,
                                               jsoncons::json value)
{
    return jsoncons::json::object(
        {{"id", id},
         {"kind", "gameplay-effect-batch"},
         {"operations",
          jsoncons::json::array({jsoncons::json::object(
              {{"id", id},
               {"kind", "set-global-property"},
               {"property", jsoncons::json::object({{"kind", "property"}, {"id", property}})},
               {"value", std::move(value)}})})}});
}

core::CompiledProject make_immediate_audio_project(std::string source_name)
{
    auto document = load_document("scene-program.json");
    auto& opening = document["definitions"]["scenes"][1];
    opening["program"]["events"] = scene_events(jsoncons::json::array(
        {jsoncons::json::object({{"id", "audio"},
                                 {"kind", "run-lua"},
                                 {"autosaveSafePoint", false},
                                 {"mayYield", false},
                                 {"source", "local ok, err = audio.play('audio-voice', 'voice'); "
                                            "assert(ok and err == nil)"}})}));
    return decode_document(std::move(document), std::move(source_name));
}

core::CompiledProject make_awaited_audio_cue_project(std::string source_name)
{
    auto document = load_document("scene-program.json");
    auto& opening = document["definitions"]["scenes"][1];
    opening["program"]["events"] = scene_events(jsoncons::json::array({jsoncons::json::object(
        {{"id", "audio"},
         {"kind", "audio-cue"},
         {"owner", "invocation"},
         {"action", "fade-in"},
         {"purpose", "voice"},
         {"lifetime", "one-shot"},
         {"pausePolicy", "gameplay"},
         {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "audio-voice"}})},
         {"fadeMs", 25},
         {"gain", 0.5},
         {"pan", 0.0},
         {"panSource", nullptr},
         {"waitForCompletion", true},
         {"causality", "causal"},
         {"synchronized", false},
         {"skipBehavior", "stop"},
         {"instanceId", nullptr},
         {"replacementGroup", nullptr}})}));
    return decode_document(std::move(document), std::move(source_name));
}

core::CompiledProject make_audio_semantic_wait_project(std::string source_name)
{
    auto document = load_document("scene-program.json");
    auto& opening = document["definitions"]["scenes"][1];
    opening["program"]["events"] = scene_events(jsoncons::json::array(
        {jsoncons::json::object(
             {{"id", "audio"},
              {"kind", "audio-cue"},
              {"owner", "invocation"},
              {"action", "play"},
              {"purpose", "sound-effect"},
              {"lifetime", "one-shot"},
              {"pausePolicy", "gameplay"},
              {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "audio-voice"}})},
              {"fadeMs", 0},
              {"gain", 1.0},
              {"pan", 0.0},
              {"panSource", nullptr},
              {"waitForCompletion", false},
              {"causality", "causal"},
              {"synchronized", false},
              {"skipBehavior", "stop"},
              {"instanceId", nullptr},
              {"replacementGroup", nullptr}}),
         jsoncons::json::object({{"id", "wait-audio"},
                                 {"kind", "wait-audio"},
                                 {"eventId", "audio"},
                                 {"skippable", false}}),
         set_global_property_instruction("after-audio", "count", 9)}));
    return decode_document(std::move(document), std::move(source_name));
}

core::CompiledProject make_transition_group_project(std::string source_name,
                                                    bool wait_for_completion)
{
    auto document = load_document("scene-program.json");
    auto& opening = document["definitions"]["scenes"][1];
    opening["program"]["events"] = scene_events(jsoncons::json::array(
        {jsoncons::json::object({{"id", "transition"},
                                 {"kind", "transition-group"},
                                 {"owner", "invocation"},
                                 {"children", jsoncons::json::array({jsoncons::json::object(
                                                  {{"id", "background"},
                                                   {"kind", "set-background"},
                                                   {"asset", nullptr},
                                                   {"material", nullptr},
                                                   {"color", "#556677"},
                                                   {"fit", "cover"}})})},
                                 {"transitionKind", "fade"},
                                 {"durationMs", 250},
                                 {"color", "#000000"},
                                 {"skippable", true},
                                 {"waitForCompletion", wait_for_completion}}),
         set_global_property_instruction("after-transition", "count", 9)}));
    return decode_document(std::move(document), std::move(source_name));
}

core::CompiledProject make_transition_dependency_project(std::string source_name)
{
    auto document = load_document("scene-program.json");
    auto& opening = document["definitions"]["scenes"][1];
    opening["program"]["events"] = scene_events(jsoncons::json::array(
        {jsoncons::json::object({{"id", "transition"},
                                 {"kind", "transition-group"},
                                 {"owner", "invocation"},
                                 {"children", jsoncons::json::array({jsoncons::json::object(
                                                  {{"id", "background"},
                                                   {"kind", "set-background"},
                                                   {"asset", nullptr},
                                                   {"material", nullptr},
                                                   {"color", "#556677"},
                                                   {"fit", "cover"}})})},
                                 {"transitionKind", "fade"},
                                 {"durationMs", 250},
                                 {"color", "#000000"},
                                 {"skippable", true},
                                 {"waitForCompletion", false}}),
         set_global_property_instruction("overlap", "count", 5),
         set_global_property_instruction("dependent", "count", 9)}));
    opening["program"]["events"][2]["completionDependencies"] =
        jsoncons::json::array({"transition"});
    return decode_document(std::move(document), std::move(source_name));
}

core::CompiledProject make_transition_operation_wait_project(std::string source_name)
{
    auto document = load_document("scene-program.json");
    auto& opening = document["definitions"]["scenes"][1];
    opening["program"]["events"] = scene_events(jsoncons::json::array(
        {jsoncons::json::object({{"id", "transition"},
                                 {"kind", "transition-group"},
                                 {"owner", "invocation"},
                                 {"children", jsoncons::json::array({jsoncons::json::object(
                                                  {{"id", "background"},
                                                   {"kind", "set-background"},
                                                   {"asset", nullptr},
                                                   {"material", nullptr},
                                                   {"color", "#556677"},
                                                   {"fit", "cover"}})})},
                                 {"transitionKind", "fade"},
                                 {"durationMs", 250},
                                 {"color", "#000000"},
                                 {"skippable", true},
                                 {"waitForCompletion", false}}),
         jsoncons::json::object({{"id", "wait-transition"},
                                 {"kind", "wait-operation"},
                                 {"eventId", "transition"},
                                 {"skippable", false}}),
         set_global_property_instruction("after-transition", "count", 9)}));
    return decode_document(std::move(document), std::move(source_name));
}

core::CompiledProject make_animated_room_project(std::string source_name, bool cut = false)
{
    auto document = load_document("comprehensive.json");
    document["settings"]["roomNavigationTransition"] = jsoncons::json::object({
        {"kind", cut ? "cut" : "fade"},
        {"durationMs", cut ? 0 : 250},
        {"color", cut ? jsoncons::json(nullptr) : jsoncons::json("#000000")},
        {"skippable", true},
    });
    document["resources"]["scripts"].push_back(jsoncons::json::object(
        {{"id", "animated-room-hooks"},
         {"source",
          jsoncons::json::object(
              {{"kind", "inline-lua"},
               {"source", "return { after_enter_start = function() "
                          "local ok, err = Game.set_prop('count', 7); assert(ok, err) end, "
                          "before_enter_hall = function() "
                          "local ok, err = Game.set_prop('count', 70); assert(ok, err); "
                          "ok, err = noveltea.presentation.set_background({owner='session', "
                          "color='#123456'}); "
                          "assert(ok, err) end, "
                          "after_enter_hall = function() "
                          "local ok, err = Game.set_prop('count', 8); assert(ok, err) end }"}})}}));
    for (auto& room : (document["definitions"]["rooms"]).array_range()) {
        const auto room_id = room["id"].as<std::string>();
        if (room_id != "start" && room_id != "hall")
            continue;
        auto& hooks = room["scriptHooks"];
        hooks.erase(std::remove_if(
                        hooks.array_range().begin(), hooks.array_range().end(),
                        [](const jsoncons::json& hook) { return hook["hook"] == "after-enter"; }),
                    hooks.array_range().end());
        hooks.push_back(jsoncons::json::object(
            {{"hook", "after-enter"},
             {"handler",
              jsoncons::json::object(
                  {{"module",
                    jsoncons::json::object({{"kind", "script"}, {"id", "animated-room-hooks"}})},
                   {"export", room_id == "start" ? "after_enter_start" : "after_enter_hall"}})}}));
        if (room_id == "hall") {
            hooks.erase(std::remove_if(hooks.array_range().begin(), hooks.array_range().end(),
                                       [](const jsoncons::json& hook) {
                                           return hook["hook"] == "before-enter";
                                       }),
                        hooks.array_range().end());
            hooks.push_back(jsoncons::json::object(
                {{"hook", "before-enter"},
                 {"handler",
                  jsoncons::json::object(
                      {{"module", jsoncons::json::object(
                                      {{"kind", "script"}, {"id", "animated-room-hooks"}})},
                       {"export", "before_enter_hall"}})}}));
        }
    }
    return decode_document(std::move(document), std::move(source_name));
}

core::CompiledProject make_faulting_scene_project(std::string source_name)
{
    auto document = load_document("scene-program.json");
    auto& opening = document["definitions"]["scenes"][1];
    opening["program"]["events"] = scene_events(jsoncons::json::array(
        {jsoncons::json::object({{"id", "fault"},
                                 {"kind", "run-lua"},
                                 {"autosaveSafePoint", false},
                                 {"mayYield", false},
                                 {"source", "error('intentional runtime fault')"}})}));
    return decode_document(std::move(document), std::move(source_name));
}

void configure_detached_duration_flow(jsoncons::json& document, std::string_view owner)
{
    auto& closing = document["definitions"]["scenes"][0];
    auto& opening = document["definitions"]["scenes"][1];
    REQUIRE(closing["id"] == "closing");
    REQUIRE(opening["id"] == "opening");
    closing["program"]["events"] = scene_events(
        jsoncons::json::array({jsoncons::json::object({{"id", "delay"},
                                                       {"kind", "wait-duration"},
                                                       {"durationMs", 1000},
                                                       {"skippable", true}}),
                               set_global_property_instruction("detached-effect", "count", 9)}));
    closing["terminal"] = jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
    opening["program"]["events"] = scene_events(jsoncons::json::array(
        {jsoncons::json::object(
             {{"id", "start-detached"},
              {"kind", "start-detached-scene"},
              {"autosaveSafePoint", false},
              {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})},
              {"inputs", jsoncons::json::array()},
              {"owner", owner}}),
         set_global_property_instruction("foreground-effect", "count", 7),
         jsoncons::json::object(
             {{"id", "foreground-input"}, {"kind", "wait-input"}, {"skippable", false}})}));
    opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
}

void configure_scene_fast_forward_flow(jsoncons::json& document)
{
    auto& opening = document["definitions"]["scenes"][1];
    REQUIRE(opening["id"] == "opening");
    opening["program"]["events"] = scene_events(jsoncons::json::array(
        {jsoncons::json::object(
             {{"id", "intro-text"},
              {"kind", "show-text"},
              {"autosaveSafePoint", true},
              {"speaker", nullptr},
              {"text",
               jsoncons::json::object(
                   {{"markup", "plain"},
                    {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Intro"}})}})},
              {"wait", "input"}}),
         jsoncons::json::object(
             {{"id", "skipped-audio"},
              {"kind", "audio-cue"},
              {"owner", "invocation"},
              {"action", "play"},
              {"purpose", "sound-effect"},
              {"lifetime", "one-shot"},
              {"pausePolicy", "gameplay"},
              {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "audio-voice"}})},
              {"fadeMs", 0},
              {"gain", 1.0},
              {"pan", 0.0},
              {"panSource", nullptr},
              {"waitForCompletion", true},
              {"causality", "causal"},
              {"synchronized", false},
              {"skipBehavior", "stop"},
              {"instanceId", nullptr},
              {"replacementGroup", nullptr}}),
         set_global_property_instruction("semantic-effect", "count", 7),
         jsoncons::json::object({{"id", "skippable-delay"},
                                 {"kind", "wait-duration"},
                                 {"durationMs", 1500},
                                 {"skippable", true}}),
         jsoncons::json::object(
             {{"id", "real-barrier"}, {"kind", "wait-input"}, {"skippable", false}}),
         set_global_property_instruction("after-barrier", "count", 9)}));
    opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
}

core::CompiledProject make_dialogue_cue_project(jsoncons::json cues, std::string source_name,
                                                std::optional<std::string> active_text = {},
                                                std::optional<std::string> default_speaker = {})
{
    auto document = load_document("dialogue-program.json");
    for (auto& dialogue : (document["definitions"]["dialogues"]).array_range()) {
        if (dialogue["id"] != "intro")
            continue;
        dialogue["stageSlots"] = jsoncons::json::array();
        dialogue["mediaSlots"] = jsoncons::json::array();
        dialogue["program"] = jsoncons::json::object({
            {"blocks",
             jsoncons::json::array({jsoncons::json::object(
                 {{"id", "start"},
                  {"kind", "sequence"},
                  {"defaultSpeaker", default_speaker
                                         ? jsoncons::json(jsoncons::json::object(
                                               {{"kind", "character"}, {"id", *default_speaker}}))
                                         : jsoncons::json(nullptr)},
                  {"segments",
                   jsoncons::json::array({jsoncons::json::object(
                       {{"id", "line"},
                        {"kind", "line"},
                        {"autosaveSafePoint", false},
                        {"effects", jsoncons::json::array()},
                        {"logged", true},
                        {"showOnce", false},
                        {"speaker", nullptr},
                        {"text", jsoncons::json::object(
                                     {{"markup", "plain"},
                                      {"source", jsoncons::json::object(
                                                     {{"kind", "inline"}, {"text", "ABCDE"}})}})},
                        {"cues", std::move(cues)}})})}})})},
            {"edges", jsoncons::json::array()},
            {"entryBlockId", "start"},
        });
        if (active_text) {
            auto& segments = dialogue["program"]["blocks"][0]["segments"];
            segments[0]["text"] = jsoncons::json::object(
                {{"markup", "active-text"},
                 {"source", jsoncons::json::object({{"kind", "inline"}, {"text", *active_text}})}});
            auto next = jsoncons::json(segments[0]);
            next["id"] = "history";
            next["text"] = jsoncons::json::object(
                {{"markup", "plain"},
                 {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Next line"}})}});
            next["cues"] = jsoncons::json::array();
            segments.push_back(std::move(next));
        }
        dialogue["completion"] = jsoncons::json::object({{"kind", "end"}});
    }
    document["entrypoint"] = jsoncons::json::object(
        {{"kind", "dialogue"},
         {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "intro"}})}});
    return decode_document(std::move(document), std::move(source_name));
}

core::CompiledProject make_localized_lua_dialogue_project(
    std::string lua_source = "lua_localized_runs = (lua_localized_runs or 0) + 1; "
                             "return Text.__message(23, { name = 'Ada' })")
{
    auto document = load_document("dialogue-program.json");
    for (auto& dialogue : document["definitions"]["dialogues"].array_range()) {
        if (dialogue["id"] != "intro")
            continue;
        auto& line = dialogue["program"]["blocks"][0]["segments"][0];
        line["cues"] = jsoncons::json::array();
        line["text"] = jsoncons::json::object(
            {{"markup", "plain"},
             {"source", jsoncons::json::object(
                            {{"kind", "lua-expression"}, {"source", std::move(lua_source)}})}});
    }
    const jsoncons::json arguments =
        jsoncons::json::array({jsoncons::json::object({{"name", "name"}, {"type", "printable"}})});
    for (auto& catalog : document["localization"]["catalogs"].array_range()) {
        if (catalog["locale"] == "en") {
            for (auto& entry : catalog["entries"].array_range()) {
                if (entry["messageId"] != 23)
                    continue;
                entry["value"] = "Hello {name}";
                entry["arguments"] = arguments;
            }
        } else if (catalog["locale"] == "es") {
            catalog["entries"].push_back(jsoncons::json::object(
                {{"messageId", 23}, {"value", "Hola {name}"}, {"arguments", arguments}}));
        }
    }
    document["entrypoint"] = jsoncons::json::object(
        {{"kind", "dialogue"},
         {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "intro"}})}});
    return decode_document(std::move(document), "localized-lua-dialogue.json");
}

core::CompiledProject make_localized_lua_scene_choice_project()
{
    auto document = load_document("scene-program.json");
    auto& opening = document["definitions"]["scenes"][1];
    opening["program"]["events"] = scene_events(jsoncons::json::array(
        {jsoncons::json::object(
             {{"id", "choice"},
              {"kind", "choice"},
              {"autosaveSafePoint", false},
              {"prompt",
               jsoncons::json::object(
                   {{"markup", "plain"},
                    {"source", jsoncons::json::object({{"kind", "message"}, {"id", 5}})}})},
              {"options",
               jsoncons::json::array({jsoncons::json::object(
                   {{"id", "pick"},
                    {"effects", jsoncons::json::array()},
                    {"label",
                     jsoncons::json::object(
                         {{"markup", "plain"},
                          {"source",
                           jsoncons::json::object(
                               {{"kind", "lua-expression"},
                                {"source",
                                 "lua_scene_choice_runs = (lua_scene_choice_runs or 0) + 1; "
                                 "return Text.__message(23, { name = 'Ada' })"}})}})},
                    {"targetInstructionId", "done"}})})}}),
         set_global_property_instruction("done", "count", 9)}));
    const jsoncons::json arguments =
        jsoncons::json::array({jsoncons::json::object({{"name", "name"}, {"type", "printable"}})});
    for (auto& catalog : document["localization"]["catalogs"].array_range()) {
        if (catalog["locale"] == "en") {
            for (auto& entry : catalog["entries"].array_range()) {
                if (entry["messageId"] == 5)
                    entry["value"] = "Choose a path.";
                else if (entry["messageId"] == 23) {
                    entry["value"] = "Pick {name}";
                    entry["arguments"] = arguments;
                }
            }
        } else if (catalog["locale"] == "es") {
            bool has_prompt = false;
            for (auto& entry : catalog["entries"].array_range()) {
                if (entry["messageId"] == 5) {
                    entry["value"] = "Elige un camino.";
                    has_prompt = true;
                }
            }
            if (!has_prompt)
                catalog["entries"].push_back(
                    jsoncons::json::object({{"messageId", 5}, {"value", "Elige un camino."}}));
            catalog["entries"].push_back(jsoncons::json::object(
                {{"messageId", 23}, {"value", "Elige {name}"}, {"arguments", arguments}}));
        }
    }
    document["entrypoint"] = jsoncons::json::object(
        {{"kind", "scene"},
         {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})}});
    return decode_document(std::move(document), "localized-lua-scene-choice.json");
}

core::CompiledProject
make_localized_lua_dialogue_choice_project(std::optional<bool> retained_window = std::nullopt)
{
    auto document = load_document("dialogue-program.json");
    for (auto& dialogue : document["definitions"]["dialogues"].array_range()) {
        if (dialogue["id"] != "intro")
            continue;
        dialogue["settings"]["logMode"] = "everything";
        dialogue["program"] = jsoncons::json::object({
            {"blocks",
             jsoncons::json::array(
                 {jsoncons::json::object({{"id", "choice"}, {"kind", "choice"}}),
                  jsoncons::json::object(
                      {{"id", "final"},
                       {"kind", "sequence"},
                       {"defaultSpeaker", nullptr},
                       {"segments",
                        jsoncons::json::array({jsoncons::json::object(
                            {{"id", "done"},
                             {"kind", "line"},
                             {"autosaveSafePoint", false},
                             {"cues", jsoncons::json::array()},
                             {"effects", jsoncons::json::array()},
                             {"logged", false},
                             {"showOnce", false},
                             {"speaker", nullptr},
                             {"text", jsoncons::json::object(
                                          {{"markup", "plain"},
                                           {"source", jsoncons::json::object(
                                                          {{"kind", "inline"},
                                                           {"text", "Done"}})}})}})})}})})},
            {"edges",
             jsoncons::json::array({jsoncons::json::object(
                 {{"id", "pick"},
                  {"kind", "choice"},
                  {"fromBlockId", "choice"},
                  {"toBlockId", "final"},
                  {"autosaveSafePoint", false},
                  {"condition", jsoncons::json::object({{"kind", "always"}})},
                  {"effects", jsoncons::json::array()},
                  {"logged", true},
                  {"label",
                   jsoncons::json::object(
                       {{"markup", "plain"},
                        {"source",
                         jsoncons::json::object(
                             {{"kind", "lua-expression"},
                              {"source", "lua_choice_runs = (lua_choice_runs or 0) + 1; "
                                         "return Text.__message(23, { name = 'Ada' })"}})}})}})})},
            {"entryBlockId", "choice"},
        });
        dialogue["completion"] = jsoncons::json::object({{"kind", "end"}});
        if (retained_window) {
            dialogue["windowPolicy"] = "append";
            dialogue["presentationMode"] = "nvl";
            dialogue["includeChoicesInWindow"] = true;
            dialogue["layout"] = jsoncons::json::object({{"kind", "layout"}, {"id", "hud-inline"}});
            auto& program = dialogue["program"];
            auto localized = jsoncons::json(program["blocks"][1]["segments"][0]);
            localized["id"] = "localized";
            localized["logged"] = true;
            localized["text"]["source"] = jsoncons::json::object(
                {{"kind", "lua-expression"},
                 {"source", "window_localized_runs = (window_localized_runs or 0) + 1; "
                            "return Text.__message(23, { name = 'Ada' })"}});
            auto frozen = localized;
            frozen["id"] = "frozen";
            frozen["text"]["source"]["source"] =
                "window_frozen_runs = (window_frozen_runs or 0) + 1; return 'Frozen Lua'";
            const auto start = jsoncons::json(
                jsoncons::json::object({{"id", "start"},
                                        {"kind", "sequence"},
                                        {"defaultSpeaker", nullptr},
                                        {"segments", jsoncons::json::array({localized, frozen})}}));
            program["blocks"][1]["segments"].insert(
                program["blocks"][1]["segments"].array_range().begin(),
                jsoncons::json(jsoncons::json::object(
                    {{"id", "child"},
                     {"kind", "call-scene"},
                     {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "opening"}})},
                     {"inputs", jsoncons::json::array()},
                     {"uiPolicy", *retained_window ? "preserve" : "conceal"}})));
            program["blocks"].insert(program["blocks"].array_range().begin(), start);
            program["entryBlockId"] = "start";
            program["edges"].push_back(jsoncons::json::object({{"id", "start-choice"},
                                                               {"kind", "next"},
                                                               {"fromBlockId", "start"},
                                                               {"toBlockId", "choice"}}));
        }
    }
    if (retained_window)
        for (auto& scene : document["definitions"]["scenes"].array_range())
            if (scene["id"] == "opening")
                scene["terminal"] =
                    jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
    const jsoncons::json arguments =
        jsoncons::json::array({jsoncons::json::object({{"name", "name"}, {"type", "printable"}})});
    for (auto& catalog : document["localization"]["catalogs"].array_range()) {
        if (catalog["locale"] == "en") {
            for (auto& entry : catalog["entries"].array_range()) {
                if (entry["messageId"] != 23)
                    continue;
                entry["value"] = "Choose {name}";
                entry["arguments"] = arguments;
            }
        } else if (catalog["locale"] == "es") {
            catalog["entries"].push_back(jsoncons::json::object(
                {{"messageId", 23}, {"value", "Elige {name}"}, {"arguments", arguments}}));
        }
    }
    document["entrypoint"] = jsoncons::json::object(
        {{"kind", "dialogue"},
         {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "intro"}})}});
    return decode_document(std::move(document), "localized-lua-dialogue-choice.json");
}

core::CompiledProject make_localized_lua_dialogue_cue_project()
{
    auto document = load_document("dialogue-program.json");
    const auto cue = jsoncons::json(jsoncons::json::object(
        {{"id", "localized-sfx"},
         {"kind", "sound-effect"},
         {"position", jsoncons::json::object({{"offset", 8}, {"order", 0}})},
         {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "audio-voice"}})},
         {"pausePolicy", "gameplay"},
         {"gain", 1.0},
         {"pan", 0.0},
         {"waitForCompletion", false},
         {"causality", "causal"},
         {"synchronized", false},
         {"skipBehavior", "play"}}));
    for (auto& dialogue : document["definitions"]["dialogues"].array_range()) {
        if (dialogue["id"] != "intro")
            continue;
        auto& line = dialogue["program"]["blocks"][0]["segments"][0];
        line["cues"] = jsoncons::json::array({cue});
        line["text"] = jsoncons::json::object(
            {{"markup", "active-text"},
             {"source", jsoncons::json::object({{"kind", "lua-expression"},
                                                {"source", "return Text.__message(23, {})"}})}});
    }
    for (auto& catalog : document["localization"]["catalogs"].array_range()) {
        if (catalog["locale"] == "en") {
            for (auto& entry : catalog["entries"].array_range()) {
                if (entry["messageId"] != 23)
                    continue;
                entry["value"] = "0123456789";
                entry["dialogueCues"] = jsoncons::json::array({jsoncons::json::object(
                    {{"id", "localized-sfx"},
                     {"position", jsoncons::json::object({{"offset", 8}, {"order", 0}})}})});
            }
        } else if (catalog["locale"] == "es") {
            catalog["entries"].push_back(jsoncons::json::object(
                {{"messageId", 23},
                 {"value", "abcdefghij"},
                 {"dialogueCues",
                  jsoncons::json::array({jsoncons::json::object(
                      {{"id", "localized-sfx"},
                       {"position", jsoncons::json::object({{"offset", 2}, {"order", 0}})}})})}}));
        }
    }
    document["entrypoint"] = jsoncons::json::object(
        {{"kind", "dialogue"},
         {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "intro"}})}});
    return decode_document(std::move(document), "localized-lua-dialogue-cues.json");
}

core::CompiledProject make_localized_dialogue_cue_project()
{
    auto document = load_document("dialogue-program.json");
    const auto cue = jsoncons::json(jsoncons::json::object(
        {{"id", "localized-sfx"},
         {"kind", "sound-effect"},
         {"position", jsoncons::json::object({{"offset", 8}, {"order", 0}})},
         {"asset", jsoncons::json::object({{"kind", "asset"}, {"id", "audio-voice"}})},
         {"pausePolicy", "gameplay"},
         {"gain", 1.0},
         {"pan", 0.0},
         {"waitForCompletion", false},
         {"causality", "causal"},
         {"synchronized", false},
         {"skipBehavior", "play"}}));
    for (auto& dialogue : document["definitions"]["dialogues"].array_range()) {
        if (dialogue["id"] != "intro")
            continue;
        auto& line = dialogue["program"]["blocks"][0]["segments"][0];
        line["cues"] = jsoncons::json::array({cue});
        line["text"] = jsoncons::json::object(
            {{"markup", "active-text"},
             {"source", jsoncons::json::object({{"kind", "message"}, {"id", 23}})}});
    }
    for (auto& catalog : document["localization"]["catalogs"].array_range()) {
        if (catalog["locale"] == "en") {
            for (auto& entry : catalog["entries"].array_range()) {
                if (entry["messageId"] != 23)
                    continue;
                entry["value"] = "0123456789";
                entry["dialogueCues"] = jsoncons::json::array({jsoncons::json::object(
                    {{"id", "localized-sfx"},
                     {"position", jsoncons::json::object({{"offset", 8}, {"order", 0}})}})});
            }
        } else if (catalog["locale"] == "es") {
            catalog["entries"].push_back(jsoncons::json::object(
                {{"messageId", 23},
                 {"value", "abcdefghij"},
                 {"dialogueCues",
                  jsoncons::json::array({jsoncons::json::object(
                      {{"id", "localized-sfx"},
                       {"position", jsoncons::json::object({{"offset", 2}, {"order", 0}})}})})}}));
        }
    }
    document["entrypoint"] = jsoncons::json::object(
        {{"kind", "dialogue"},
         {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "intro"}})}});
    return decode_document(std::move(document), "localized-dialogue-cues.json");
}

template<class T> core::StrongId<T> make_id(std::string value)
{
    auto id = core::StrongId<T>::create(std::move(value));
    REQUIRE(id);
    return std::move(id).value();
}

class FakePresentationRuntime final : public runtime::PresentationRuntimePort {
public:
    struct FakeCinematic {
        core::PresentationOperationId operation;
        core::PresentationOwner owner;
        core::AssetId video;
        StageMotionPosition position;
        float volume = 1.0F;
        bool muted = false;
        double source_duration_ms = 1000.0;
        std::vector<StagePlaybackMarker> source_markers;
    };
    std::vector<FakeCinematic> cinematics;
    std::vector<core::CinematicPlaybackTerminal> cinematic_terminals;
    std::vector<core::PresentationOperationId> detached_completions;
    std::map<std::string, std::vector<StagePlaybackMarker>> cinematic_markers_by_video;

    void detach_operation_completion(core::PresentationOperationId operation) noexcept override
    {
        detached_completions.push_back(operation);
    }

    std::vector<core::CinematicPlaybackTerminal> take_cinematic_terminals() override
    {
        return std::exchange(cinematic_terminals, {});
    }

    core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_playback(const core::CinematicPlaybackFilter& filter,
                       const PlaybackIdentity* expected, const StageMotionControl* control) override
    {
        using Result = core::Result<core::CinematicPlaybackStatus, core::Diagnostics>;
        FakeCinematic* entry = nullptr;
        for (auto it = cinematics.rbegin(); it != cinematics.rend(); ++it) {
            if (filter.operation && it->operation != *filter.operation)
                continue;
            if (filter.video && it->video != *filter.video)
                continue;
            if (filter.owner && it->owner != *filter.owner)
                continue;
            entry = &*it;
            break;
        }
        if (!entry) {
            return Result::failure({{expected ? "playback.stale" : "playback.unavailable",
                                     expected ? "Cinematic playback handle is stale."
                                              : "No active cinematic playback."}});
        }
        if (expected && expected != entry->position.identity.get())
            return Result::failure({{"playback.stale", "Replaced cinematic playback."}});
        auto& position = entry->position;
        if (control) {
            if (const auto* seek = std::get_if<StageMotionSeekTime>(control)) {
                if (!std::isfinite(seek->time_ms) || seek->time_ms < 0.0 ||
                    seek->time_ms > position.duration_ms)
                    return Result::failure({{"playback.invalid", "Out of range seek."}});
                position.time_ms = seek->time_ms;
                position.stopped = false;
                position.completed = !position.loop && position.time_ms >= position.duration_ms;
            } else if (const auto* seek_marker = std::get_if<StageMotionSeekMarker>(control)) {
                auto target = position.marker_time(seek_marker->marker);
                if (!target)
                    return Result::failure({{"playback.invalid", "Unknown cinematic marker."}});
                position.time_ms = *target;
                position.stopped = false;
                position.completed = !position.loop && position.time_ms >= position.duration_ms;
            } else if (std::holds_alternative<StageMotionPlay>(*control)) {
                position.paused = false;
                position.stopped = false;
                if (position.completed) {
                    position.time_ms = 0.0;
                    position.completed = false;
                }
            } else if (std::holds_alternative<StageMotionResume>(*control)) {
                position.paused = false;
                position.stopped = false;
            } else if (std::holds_alternative<StageMotionRestart>(*control)) {
                position.time_ms = 0.0;
                position.paused = false;
                position.stopped = false;
                position.completed = false;
            } else if (std::holds_alternative<StageMotionStop>(*control)) {
                position.time_ms = 0.0;
                position.paused = true;
                position.stopped = true;
                position.completed = false;
            } else if (std::holds_alternative<StageMotionPause>(*control)) {
                position.paused = true;
            } else if (std::holds_alternative<StageMotionCancelWaits>(*control)) {
                // Non-destructive no-op.
            } else if (const auto* speed = std::get_if<StageMotionSpeed>(control)) {
                if (!std::isfinite(speed->speed) || speed->speed <= 0.0 || speed->speed > 64.0)
                    return Result::failure({{"playback.invalid", "Invalid speed."}});
                position.speed = speed->speed;
            } else if (const auto* range = std::get_if<StageMotionRange>(control)) {
                if (range->start_ms >= range->end_ms ||
                    static_cast<double>(range->end_ms) > entry->source_duration_ms)
                    return Result::failure({{"playback.invalid", "Invalid range."}});
                position.range = *range;
                position.duration_ms = static_cast<double>(range->end_ms - range->start_ms);
                position.loop_end_ms = position.duration_ms;
                position.time_ms = 0.0;
                position.completed = false;
                position.markers.clear();
                for (const auto& m : entry->source_markers) {
                    if (m.time_ms >= static_cast<double>(range->start_ms) &&
                        m.time_ms <= static_cast<double>(range->end_ms)) {
                        position.markers.push_back(
                            {m.id, m.time_ms - static_cast<double>(range->start_ms)});
                    }
                }
            } else if (const auto* loop = std::get_if<StageMotionLoop>(control)) {
                position.loop = loop->loop;
                if (loop->loop)
                    position.completed = false;
            } else {
                return Result::failure({{"playback.unsupported", "Unsupported command."}});
            }
        }
        return Result::success(core::CinematicPlaybackStatus{
            .operation = entry->operation,
            .position = position,
            .volume = entry->volume,
            .muted = entry->muted,
            .autoplay_blocked = false,
            .master_clock = entry->muted || std::abs(position.speed - 1.0) > 1e-6
                                ? core::CinematicMasterClock::Gameplay
                                : core::CinematicMasterClock::Audio,
        });
    }

    core::Result<core::CinematicPlaybackStatus, core::Diagnostics>
    cinematic_audio_control(core::PresentationOperationId operation,
                            const PlaybackIdentity* expected, std::optional<float> volume,
                            std::optional<bool> muted) override
    {
        using Result = core::Result<core::CinematicPlaybackStatus, core::Diagnostics>;
        auto found = std::ranges::find_if(
            cinematics, [&](const FakeCinematic& entry) { return entry.operation == operation; });
        if (found == cinematics.end()) {
            return Result::failure({{expected ? "playback.stale" : "playback.unavailable",
                                     "Cinematic playback is unavailable."}});
        }
        if (expected && expected != found->position.identity.get())
            return Result::failure({{"playback.stale", "Replaced cinematic playback."}});
        if (volume)
            found->volume = *volume;
        if (muted)
            found->muted = *muted;
        return cinematic_playback({.operation = operation}, expected, nullptr);
    }

    void finish_cinematic(core::PresentationOperationId operation, PlaybackWaitOutcomeKind outcome,
                          std::optional<core::Diagnostic> failure = std::nullopt)
    {
        auto found = std::ranges::find_if(
            cinematics, [&](const FakeCinematic& entry) { return entry.operation == operation; });
        if (found == cinematics.end())
            return;
        auto final_pos = found->position;
        if (outcome == PlaybackWaitOutcomeKind::Completed) {
            final_pos.time_ms = final_pos.duration_ms;
            final_pos.completed = true;
            final_pos.paused = false;
            final_pos.stopped = false;
        }
        cinematic_terminals.push_back(core::CinematicPlaybackTerminal{
            .operation = found->operation,
            .identity = found->position.identity,
            .final_position = std::move(final_pos),
            .outcome = outcome,
            .failure = std::move(failure),
        });
        cinematics.erase(found);
        std::erase(active_presentation_operations, operation);
    }

    std::map<std::string, StageMotionPosition> playback;
    std::map<std::string, core::Diagnostic> playback_failures;
    core::Result<StageMotionPosition, core::Diagnostics>
    stage_playback(const core::StageNodeKey& key, core::StageOccurrenceId,
                   const PlaybackIdentity* expected, const StageMotionControl* control) override
    {
        using Result = core::Result<StageMotionPosition, core::Diagnostics>;
        const auto slot = key.mount.slot.text();
        if (const auto failed = playback_failures.find(slot); failed != playback_failures.end())
            return Result::failure({failed->second});
        auto& position = playback[slot];
        if (!position.identity)
            position.identity = std::make_shared<PlaybackIdentity>();
        if (expected && expected != position.identity.get())
            return Result::failure({{"playback.stale", "Replaced playback."}});
        if (control) {
            if (const auto* seek = std::get_if<StageMotionSeekTime>(control)) {
                position.time_ms = seek->time_ms;
                position.stopped = false;
                if (!position.loop && position.duration_ms > 0 &&
                    position.time_ms >= position.duration_ms)
                    position.completed = true;
            } else if (const auto* seek_marker = std::get_if<StageMotionSeekMarker>(control)) {
                auto target = position.marker_time(seek_marker->marker);
                if (!target)
                    return Result::failure({{"playback.invalid", "Unknown playback marker."}});
                position.time_ms = *target;
                position.stopped = false;
                if (!position.loop && position.duration_ms > 0 &&
                    position.time_ms >= position.duration_ms)
                    position.completed = true;
            } else if (std::holds_alternative<StageMotionPlay>(*control)) {
                position.paused = false;
                position.stopped = false;
                if (position.completed) {
                    position.time_ms = 0;
                    position.completed = false;
                }
            } else if (std::holds_alternative<StageMotionResume>(*control)) {
                position.paused = false;
                position.stopped = false;
            } else if (std::holds_alternative<StageMotionRestart>(*control)) {
                position.time_ms = 0;
                position.paused = false;
                position.stopped = false;
                position.completed = false;
            } else if (std::holds_alternative<StageMotionStop>(*control)) {
                position.time_ms = 0;
                position.paused = true;
                position.stopped = true;
                position.completed = false;
            } else if (std::holds_alternative<StageMotionPause>(*control))
                position.paused = true;
            else if (std::holds_alternative<StageMotionCancelWaits>(*control)) {
                // Non-destructive no-op.
            } else if (const auto* speed = std::get_if<StageMotionSpeed>(control);
                       speed && speed->speed > 0)
                position.speed = speed->speed;
            else if (const auto* range = std::get_if<StageMotionRange>(control)) {
                position.range = *range;
                position.duration_ms = static_cast<double>(range->end_ms - range->start_ms);
                position.time_ms = 0;
            } else if (const auto* loop = std::get_if<StageMotionLoop>(control))
                position.loop = loop->loop;
            else
                return Result::failure({{"playback.unsupported", "Unsupported test command."}});
        }
        return Result::success(position);
    }
    std::function<core::ModelPoseInputMap(const core::StageSnapshot&)> model_pose_source;
    [[nodiscard]] core::ModelPoseInputMap
    model_pose_inputs(const core::StageSnapshot& snapshot) const override
    {
        return model_pose_source ? model_pose_source(snapshot) : core::ModelPoseInputMap{};
    }
    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconcile_operation_snapshot(const core::RuntimePresentationSnapshot& snapshot,
                                 core::PresentationOperationId operation) override
    {
        last_candidate_operation = operation;
        return reconcile_snapshot(snapshot);
    }
    std::optional<core::PresentationOperationId> last_candidate_operation;
    [[nodiscard]] bool
    operation_publication_pending(core::PresentationOperationId) const noexcept override
    {
        return defer_operation_publication;
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    reconcile_snapshot(const core::RuntimePresentationSnapshot& snapshot) override
    {
        reconciled_snapshots.push_back(snapshot);
        if (snapshot.stages)
            for (const auto& [key, saved] : snapshot.stages->controlled_playback) {
                auto [it, inserted] = playback.try_emplace(key.mount.slot.text());
                if (inserted)
                    it->second.time_ms = saved.time_ms;
            }
        if (reject_reconcile ||
            (reject_reconcile_call && reconciled_snapshots.size() == *reject_reconcile_call))
            return core::Result<void, core::Diagnostics>::failure(
                {{.code = "presentation.test_reconcile_failed",
                  .message = "Test presentation service rejected snapshot reconciliation"}});
        return core::Result<void, core::Diagnostics>::success();
    }

    [[nodiscard]] core::Result<runtime::PresentationAcceptance, core::Diagnostics>
    accept(const core::PresentationOperation& operation) override
    {
        presentation_operations.push_back(operation);
        if (track_presentation_liveness) {
            active_presentation_operations.push_back(
                std::visit([](const auto& value) { return value.common.id; }, operation));
        }
        if (const auto* video = std::get_if<core::PlayVideoOperation>(&operation)) {
            const double dur = static_cast<double>(video->common.duration.count());
            std::vector<StagePlaybackMarker> markers;
            if (auto found = cinematic_markers_by_video.find(video->video.text());
                found != cinematic_markers_by_video.end())
                markers = found->second;
            FakeCinematic entry{
                .operation = video->common.id,
                .owner = video->owner,
                .video = video->video,
                .position =
                    StageMotionPosition{
                        .time_ms = 0.0,
                        .frame_index = 0,
                        .frame_count = 0,
                        .paused = false,
                        .duration_ms = dur,
                        .speed = 1.0,
                        .loop = false,
                        .stopped = false,
                        .completed = false,
                        .identity = video->identity ? video->identity
                                                    : std::make_shared<PlaybackIdentity>(),
                        .range = std::nullopt,
                        .loop_count = 0,
                        .markers = markers,
                        .loop_start_ms = 0.0,
                        .loop_end_ms = dur,
                    },
                .volume = static_cast<float>(video->volume),
                .muted = video->muted,
                .source_duration_ms = dur,
                .source_markers = markers,
            };
            cinematics.push_back(std::move(entry));
            if (const auto& saved = video->restored) {
                if (saved->transport.range) {
                    const StageMotionControl range = *saved->transport.range;
                    (void)cinematic_playback({.operation = video->common.id}, nullptr, &range);
                }
                auto& position = cinematics.back().position;
                position.time_ms = saved->transport.time_ms;
                position.speed = saved->transport.speed;
                position.paused = saved->transport.paused;
                position.stopped = saved->transport.stopped;
                position.loop = saved->transport.loop;
                position.loop_count = saved->loop_count;
            }
            for (const auto& ctrl : video->initial_controls)
                (void)cinematic_playback({.operation = video->common.id}, nullptr, &ctrl);
        }
        if (reject_presentation)
            return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::failure(
                {{.code = "presentation.test_rejected",
                  .message = "Test presentation service rejected finite work"}});
        if (install_barrier_on_presentation_accept) {
            const auto* group = std::get_if<core::SceneTransitionGroupOperation>(&operation);
            const auto* room = std::get_if<core::RoomNavigationTransitionOperation>(&operation);
            const auto* video = std::get_if<core::PlayVideoOperation>(&operation);
            const auto operation_id =
                group != nullptr && group->completion   ? std::optional{group->common.id}
                : room != nullptr                       ? std::optional{room->common.id}
                : video != nullptr && video->completion ? std::optional{video->common.id}
                                                        : std::nullopt;
            if (operation_id) {
                status.revision = core::CheckpointStatusRevision::from_number(2);
                status.active_barriers = {
                    {core::CheckpointBarrierId::from_number(1),
                     core::PresentationCheckpointBarrierSource{*operation_id},
                     core::CheckpointBarrierKind::PresentationCausalOperation}};
            }
        }
        return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::success({true});
    }

    [[nodiscard]] core::Result<runtime::PresentationAcceptance, core::Diagnostics>
    accept(const core::AudioOperation& operation) override
    {
        audio_operations.push_back(operation);
        if (reject_audio) {
            return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::failure(
                {{.code = "presentation.test_rejected",
                  .message = "Test presentation service rejected audio"}});
        }
        if (install_barrier_on_audio_accept) {
            status.revision = core::CheckpointStatusRevision::from_number(2);
            status.active_barriers = {{core::CheckpointBarrierId::from_number(1),
                                       core::PresentationCheckpointBarrierSource{operation.id},
                                       core::CheckpointBarrierKind::PresentationCausalOperation}};
        }
        if (reentrant_session && !nested_dispatch)
            nested_dispatch =
                reentrant_session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
        return core::Result<runtime::PresentationAcceptance, core::Diagnostics>::success({true});
    }

    core::Result<std::size_t, core::Diagnostics>
    seek_audio(const core::AudioSeekOperation& operation) override
    {
        audio_seeks.push_back(operation);
        return core::Result<std::size_t, core::Diagnostics>::success(
            std::holds_alternative<core::DesiredAudioOperationTarget>(operation.target) ? 1 : 2);
    }

    void set_audio_replay(bool active) override { audio_replay = active; }
    core::Result<void, core::Diagnostics>
    settle_audio_replay(core::AudioOperationId operation,
                        core::AudioBoundaryOutcome outcome) override
    {
        if (!audio_replay)
            return core::Result<void, core::Diagnostics>::failure(
                {{.code = "test.replay_inactive", .message = "Replay is not active"}});
        replayed_audio.emplace_back(operation, outcome);
        return core::Result<void, core::Diagnostics>::success();
    }

    [[nodiscard]] const core::PresentationCheckpointStatus&
    checkpoint_status() const noexcept override
    {
        return status;
    }

    [[nodiscard]] bool
    presentation_operation_active(core::PresentationOperationId operation) const noexcept override
    {
        return std::find(active_presentation_operations.begin(),
                         active_presentation_operations.end(),
                         operation) != active_presentation_operations.end();
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor(std::string name) override
    {
        cursor_name = std::move(name);
        cursor_asset.reset();
        ++cursor_set_calls;
        return core::Result<void, core::Diagnostics>::success();
    }

    [[nodiscard]] core::Result<void, core::Diagnostics>
    set_gameplay_cursor_image(core::AssetId asset, std::optional<std::uint32_t> hotspot_x,
                              std::optional<std::uint32_t> hotspot_y) override
    {
        cursor_name.reset();
        cursor_asset = std::move(asset);
        cursor_hotspot_x = hotspot_x;
        cursor_hotspot_y = hotspot_y;
        ++cursor_set_calls;
        return core::Result<void, core::Diagnostics>::success();
    }

    [[nodiscard]] core::Result<void, core::Diagnostics> clear_gameplay_cursor() override
    {
        cursor_name.reset();
        cursor_asset.reset();
        cursor_hotspot_x.reset();
        cursor_hotspot_y.reset();
        ++cursor_clear_calls;
        return core::Result<void, core::Diagnostics>::success();
    }

    void terminate(core::PresentationCancellationReason reason) override
    {
        terminations.push_back(reason);
    }

    core::PresentationCheckpointStatus status{core::CheckpointStatusRevision::from_number(1), {}};
    std::vector<core::RuntimePresentationSnapshot> reconciled_snapshots;
    std::vector<core::PresentationOperation> presentation_operations;
    std::vector<core::PresentationOperationId> active_presentation_operations;
    std::vector<core::AudioOperation> audio_operations;
    std::vector<core::AudioSeekOperation> audio_seeks;
    bool audio_replay = false;
    std::vector<std::pair<core::AudioOperationId, core::AudioBoundaryOutcome>> replayed_audio;
    std::vector<core::PresentationCancellationReason> terminations;
    std::optional<std::string> cursor_name;
    std::optional<core::AssetId> cursor_asset;
    std::optional<std::uint32_t> cursor_hotspot_x;
    std::optional<std::uint32_t> cursor_hotspot_y;
    std::size_t cursor_set_calls = 0;
    std::size_t cursor_clear_calls = 0;
    bool reject_audio = false;
    bool reject_presentation = false;
    bool reject_reconcile = false;
    bool defer_operation_publication = false;
    std::optional<std::size_t> reject_reconcile_call;
    bool install_barrier_on_audio_accept = false;
    bool install_barrier_on_presentation_accept = false;
    bool track_presentation_liveness = false;
    TypedRuntimeSession* reentrant_session = nullptr;
    std::optional<runtime::RuntimeDispatchResult> nested_dispatch;
};

template<class T>
concept HasPublicBeginDispatchTransaction =
    requires(T& value) { value.begin_dispatch_transaction(); };

template<class T>
concept HasPublicSettleDispatchTransaction =
    requires(T& value) { value.settle_dispatch_transaction(); };

enum class DispatchArtifactKind {
    Publication,
    Notification,
    SaveOutcome,
    Observation
};

bool has_output_kind(const runtime::RuntimeDispatchResult& result, DispatchArtifactKind kind)
{
    switch (kind) {
    case DispatchArtifactKind::Publication:
        return result.publication.has_value();
    case DispatchArtifactKind::Notification:
        return std::any_of(result.events.begin(), result.events.end(), [](const auto& event) {
            return std::holds_alternative<runtime::NotificationEvent>(event);
        });
    case DispatchArtifactKind::SaveOutcome:
        return std::any_of(result.events.begin(), result.events.end(), [](const auto& event) {
            return std::holds_alternative<runtime::SaveOutcomeEvent>(event);
        });
    case DispatchArtifactKind::Observation:
        return std::any_of(result.events.begin(), result.events.end(), [](const auto& event) {
            return std::holds_alternative<runtime::ObservationEvent>(event);
        });
    }
    return false;
}

bool diagnostics_have_code(const core::Diagnostics& diagnostics, std::string_view code)
{
    for (const auto& diagnostic : diagnostics) {
        if (diagnostic.code == code || diagnostics_have_code(diagnostic.causes, code))
            return true;
    }
    return false;
}

runtime::RuntimeDispatchResult dispatch_settled(TypedRuntimeSession& session,
                                                core::RuntimeInputMessage input)
{
    return session.dispatch(input);
}

const core::TypedRuntimeUIViewState& published_view(const runtime::RuntimeDispatchResult& result)
{
    REQUIRE(result.publication.has_value());
    return result.publication->gameplay_ui;
}

class RecordingScriptPort final : public runtime::ScriptInvocationPort {
public:
    explicit RecordingScriptPort(ScriptRuntime& delegate) noexcept : m_delegate(delegate) {}

    [[nodiscard]] core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
    invoke(const runtime::ScriptInvocationRequest& request,
           const runtime::RuntimeCapabilitySet& capabilities) override
    {
        return m_delegate.invoke(request, capabilities);
    }

    [[nodiscard]] core::Result<runtime::ScriptInvocationOutcome, runtime::ScriptInvocationError>
    resume(const core::ScriptInvocationHandle& invocation,
           const runtime::RuntimeCapabilitySet& capabilities) override
    {
        return m_delegate.resume(invocation, capabilities);
    }

    [[nodiscard]] core::Result<runtime::ProjectHookInvocationResult, runtime::ScriptInvocationError>
    invoke_project_hook(const runtime::ProjectHookInvocationRequest& request,
                        const runtime::RuntimeCapabilitySet& capabilities) override
    {
        return m_delegate.invoke_project_hook(request, capabilities);
    }

    [[nodiscard]] core::Result<void, runtime::ScriptInvocationError>
    run_project_on_game_ready(const runtime::RuntimeCapabilitySet& capabilities) override
    {
        ++ready_calls;
        ready_profiles.push_back(capabilities.profile());
        ready_locales.push_back(runtime_locale);
        if (fail_next_ready) {
            fail_next_ready = false;
            return core::Result<void, runtime::ScriptInvocationError>::failure(
                {.code = runtime::ScriptInvocationErrorCode::RuntimeFailed,
                 .message = "On Game Ready failed for test",
                 .chunk = "module:test#on_ready",
                 .traceback = "module:test#on_ready: failure"});
        }
        return m_delegate.run_project_on_game_ready(capabilities);
    }

    [[nodiscard]] core::Result<void, runtime::ScriptInvocationError>
    invoke_playback_callback(const PlaybackEventPayload& payload,
                             const runtime::RuntimeCapabilitySet& capabilities) override
    {
        return m_delegate.invoke_playback_callback(payload, capabilities);
    }

    void disconnect_playback_callback(std::uint64_t subscription_id) noexcept override
    {
        m_delegate.disconnect_playback_callback(subscription_id);
    }

    void cancel(const core::ScriptInvocationHandle& invocation,
                runtime::ScriptCancellationReason reason) override
    {
        m_delegate.cancel(invocation, reason);
    }

    void invalidate_capabilities(runtime::CapabilityGeneration generation) noexcept override
    {
        m_delegate.invalidate_capabilities(generation);
    }

    void set_runtime_locale(std::string_view locale) noexcept override
    {
        runtime_locale = locale;
        m_delegate.set_runtime_locale(locale);
    }

    std::size_t ready_calls = 0;
    bool fail_next_ready = false;
    std::vector<runtime::RuntimeCapabilityProfile> ready_profiles;
    std::vector<std::string> ready_locales;
    std::string runtime_locale;

private:
    ScriptRuntime& m_delegate;
};

struct Fixture {
    core::CompiledProject project;
    test_support::MemoryScriptSource sources;
    ScriptRuntime runtime;
    RecordingScriptPort script_port{runtime};
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    std::unique_ptr<TypedRuntimeSession> session;
    runtime::RuntimeBudgetConfiguration runtime_budget;
    TypedRuntimeSession::VideoDurationLookup video_duration_lookup;

    explicit Fixture(std::string_view filename = "comprehensive.json",
                     runtime::RuntimeBudgetConfiguration budget = {},
                     const std::function<void(jsoncons::json&)>& amend = {},
                     TypedRuntimeSession::MotionDurationLookup motion_duration_lookup = {},
                     TypedRuntimeSession::VideoDurationLookup video_lookup = {})
        : project(load_project(filename, amend)), runtime_budget(budget),
          video_duration_lookup(std::move(video_lookup))
    {
        sources.add("project:/scripts/layout.lua", "return { fixture = true }\n");
        sources.add("project:/scripts/bootstrap.lua", "return {}\n");
        REQUIRE(runtime.initialize({&sources}));
        REQUIRE(runtime.execute("function initialize_fixture() end\n"
                                "function after_enter_start() end\n"
                                "function before_leave_start() end\n"
                                "function can_leave_start() return true end\n"
                                "function can_unlock() return true end\n"
                                "function combine_items() end\n"
                                "function hall_description() return 'Hall' end\n"
                                "function key_label() return 'Key' end\n"
                                "function tower_open() return true end\n"
                                "function show_hero() return true end\n"
                                "function dynamic_line() return 'Dynamic line.' end\n"
                                "function run_scene_effect() end\n"
                                "function take_layout_branch() return false end\n"
                                "function can_transition() return true end\n"
                                "function prepare_transition() end\n"
                                "function transition_label() return 'Transition' end\n",
                                "typed-session-fixture"));
        REQUIRE(runtime.prepare_project_modules(project));
        auto bootstrapped = runtime.run_project_bootstrap();
        const auto bootstrap_error = bootstrapped ? std::string{} : bootstrapped.error().message;
        INFO(bootstrap_error);
        REQUIRE(static_cast<bool>(bootstrapped));
        REQUIRE(runtime.freeze_project_hooks());
        auto created = test_support::create_runtime_session(
            project, script_port, presentation, saves, "en", runtime_budget,
            std::move(motion_duration_lookup), runtime::RuntimeProfileContext{},
            video_duration_lookup);
        REQUIRE(created);
        session = std::move(created).value();
    }
};

void commit_reset_candidate(Fixture& fixture)
{
    auto replacement = test_support::create_runtime_session(fixture.project, fixture.script_port,
                                                            fixture.presentation, fixture.saves,
                                                            "en", fixture.runtime_budget);
    REQUIRE(replacement);
    auto started =
        (*replacement.value_if())->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE_FALSE(started.session_replacement_request);
    fixture.session = std::move(*replacement.value_if());
}

void commit_load_candidate(Fixture& fixture, core::TypedSaveSlotId slot)
{
    auto replacement = runtime::RuntimeSession::restore(
        fixture.project, fixture.script_port, test_support::presentation_model(),
        fixture.presentation, fixture.saves, slot, "en", fixture.runtime_budget, {}, {},
        fixture.video_duration_lookup);
    REQUIRE(replacement);
    auto initial = (*replacement.value_if())->publish_initial_state();
    REQUIRE(initial.diagnostics.empty());
    REQUIRE_FALSE(initial.session_replacement_request);
    fixture.session = std::move(*replacement.value_if());
}

void prepare_project_scripts(ScriptRuntime& runtime, const core::CompiledProject& project)
{
    REQUIRE(
        runtime.execute("function initialize_fixture() end", "direct-session-bootstrap-fixture"));
    REQUIRE(runtime.prepare_project_modules(project));
    auto bootstrapped = runtime.run_project_bootstrap();
    const auto bootstrap_error = bootstrapped ? std::string{} : bootstrapped.error().message;
    INFO(bootstrap_error);
    REQUIRE(static_cast<bool>(bootstrapped));
    REQUIRE(runtime.freeze_project_hooks());
}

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

TEST_CASE("locale commit uses captured Lua Message identity for translated Dialogue Cue positions")
{
    auto project = make_localized_lua_dialogue_cue_project();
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

    auto changed = session->commit_locale("es");
    REQUIRE(changed.diagnostics.empty());
    CHECK(presentation.audio_operations.empty());
    auto reconciled = session->reconcile_committed_locale_cues();
    REQUIRE(reconciled.diagnostics.empty());
    REQUIRE(presentation.audio_operations.size() == 1);
    CHECK(presentation.audio_operations.back().purpose ==
          core::compiled::AudioPurpose::SoundEffect);
}

TEST_CASE("Runtime publishes and rolls back a finite World Camera pose blend", "[spatial]")
{
    Fixture fixture("minimal.json", {}, [](auto& project) {
        project["resources"]["scripts"][0]["source"] =
            jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}});
        project["stages"] = noveltea::core::json_access::parse(R"JSON([
          {"id":"world","space":"world-3d","nodes":[
            {"id":"camera","camera":{"projection":"perspective-3d","fovDeg":60,"near":1,"far":20}},
            {"id":"box","transform":{"position":[0,0,-4]},
             "mesh":{"primitive":"box","size":[2,2,2]}}
          ]}
        ])JSON")
                                .value();
        project["roomStageMounts"] =
            noveltea::core::json_access::parse(
                R"({"start":[{"slotId":"world","stage":{"kind":"stage","id":"world"}}]})")
                .value();
    });
    auto started = fixture.session->dispatch(core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto stages = started.publication->stages;
    const auto stage = std::ranges::find_if(
        stages->stages, [](const auto& stage) { return stage.space == core::StageSpace::World3D; });
    REQUIRE(stage != stages->stages.end());
    const auto node = std::ranges::find_if(stage->nodes, [](const auto& node) {
        return std::ranges::any_of(node.attachments, [](const auto& attachment) {
            return std::holds_alternative<core::Camera>(attachment);
        });
    });
    REQUIRE(node != stage->nodes.end());
    const auto key = node->key;
    const core::TransformOverride target{.position = Vec3{4, 0, 0},
                                         .rotation = core::euler_yxz_degrees({0, 120, 0}),
                                         .scale = std::nullopt,
                                         .pivot = std::nullopt,
                                         .billboard = std::nullopt};
    fixture.presentation.defer_operation_publication = true;
    const core::BlendWorldCameraInput request{key, target, std::chrono::milliseconds{100}};
    const auto pending = fixture.session->dispatch(request);
    REQUIRE(pending.diagnostics.empty());
    REQUIRE(pending.publication);
    REQUIRE(pending.presentation_predecessor);
    REQUIRE_FALSE(fixture.presentation.presentation_operations.empty());
    const auto* operation = std::get_if<core::WorldCameraPoseOperation>(
        &fixture.presentation.presentation_operations.back());
    REQUIRE(operation);
    CHECK(operation->target.mount == key.mount);
    CHECK(operation->target.address == key.address);
    CHECK(operation->common.revisions.source == started.publication->presentation.revision);
    CHECK(operation->common.revisions.target == pending.publication->presentation.revision);
    const auto lowered = core::lower_finite_operation(*operation);
    const auto* effect = std::get_if<core::StageNodeFiniteEffect>(&lowered.effect);
    REQUIRE(effect);
    CHECK(std::holds_alternative<core::WorldCameraPoseBlend>(effect->effect));
    REQUIRE(pending.publication->stages);
    const auto desired = pending.publication->stages->desired.find(key);
    REQUIRE(desired != pending.publication->stages->desired.end());
    CHECK(desired->second == target);
    REQUIRE(fixture.session->settle_presentation_publication(operation->common.id, false));
    CHECK_FALSE(fixture.session->presentation_state().stage_desired_state().contains(key));
    fixture.presentation.defer_operation_publication = false;
    const auto accepted = fixture.session->dispatch(request);
    REQUIRE(accepted.diagnostics.empty());
    REQUIRE(accepted.publication);
    const auto& desired_state = fixture.session->presentation_state().stage_desired_state();
    REQUIRE(desired_state.contains(key));
    CHECK(desired_state.find(key)->second == target);
}

const core::MountedStageNode& stage_node_named(const core::StageSnapshot& snapshot,
                                               std::string_view id)
{
    for (const auto& stage : snapshot.stages)
        for (const auto& node : stage.nodes)
            if (node.key.address.terminal.back().text() == id)
                return node;
    FAIL("Missing Stage Node " << id);
    std::abort();
}

TEST_CASE("Stage Controller public transient handles admit whole trees and isolate durable state",
          "[spatial][controller-transients]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        document["compositions"] = noveltea::core::json_access::parse(R"json([
          {"id":"badge","nodes":[{"id":"face","children":[{"id":"detail"}]}]}
        ])json")
                                       .value();
        for (auto& stage : document["stages"].array_range())
            for (auto& node : stage["nodes"].array_range())
                if (node["id"] == "camera")
                    node["controller"] = noveltea::core::json_access::parse(R"json({
                      "script":{"kind":"script","id":"controller"},
                      "maxTransientNodes":5,
                      "dependencies":{"assets":[{"kind":"asset","id":"image-main"}],
                                      "audio":[{"kind":"asset","id":"audio-voice"}],
                                      "compositions":[{"kind":"composition","id":"badge"}]}
                    })json")
                                             .value();
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto base = started.publication->stages;
    const auto& camera = stage_node_named(*base, "camera");
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    auto published = *base;
    bool reject_admission = false;
    std::size_t admissions = 0;
    auto forest =
        std::make_shared<StageControllerTransientForest>([&](const core::StageSnapshot& candidate) {
            if (reject_admission)
                return core::Result<void, core::Diagnostics>::failure(
                    {{.code = "test.reject_transient", .message = "Candidate rejected"}});
            ++admissions;
            published = candidate;
            return core::Result<void, core::Diagnostics>::success();
        });
    std::size_t sfx_calls = 0;
    auto context = std::make_shared<StageControllerContext>(
        camera.occurrence, &fixture.project, nullptr, forest,
        [&](core::StageOccurrenceId owner, const core::AssetId& asset,
            core::LayoutClockDomain clock, double gain, double pan) {
            CHECK(owner == camera.occurrence);
            CHECK(asset.text() == "audio-voice");
            CHECK(clock == core::LayoutClockDomain::UnscaledPresentation);
            CHECK(gain == 0.5);
            CHECK(pan == -0.25);
            ++sfx_calls;
            return core::Result<void, core::Diagnostic>::success();
        });
    core::StageEvaluationSamples samples;
    samples.finite[camera.occurrence].position = Vec3{20, 0, 0};
    const auto invoke = [&](std::string source, const core::StageSnapshot& snapshot) {
        auto result = controllers.invoke_controller_callback(
            environment.value(), {.source = std::move(source), .chunk_name = "controller-spawn"},
            issuer, core::ControllerCommandBatchInput{camera.occurrence, camera.key, {}}, context,
            &snapshot, &samples);
        if (!result)
            UNSCOPED_INFO(result.error().message);
        REQUIRE(result);
        return std::move(result).value();
    };
    const auto before = fixture.session->presentation_state().stage_desired_state();
    auto initial = invoke(R"(
        local ctx = __nt_controller_ctx
        root = assert(ctx:root())
        child = assert(ctx:spawn_node())
        assert(root:set_position(50, 0, 0))
        assert(child:set_position(3, 0, 0))
        assert(root:position().x == 50 and child:position().x == 3)
        assert(not child:commit_transform())
        badge = assert(ctx:spawn_composition({composition="badge", parent=child}))
        detail = assert(badge:node("face/detail"))
        assert(detail:set_position(7, 0, 0))
        region = assert(ctx:spawn_input_region({parent=child, id="hit",
            bounds={x=0,y=0,width=10,height=10}}))
        local extra, err = ctx:spawn_node()
        assert(extra == nil and err == "spatial.node_limit")
        local invalid, why = ctx:spawn_sprite({asset="binary-blob"})
        assert(invalid == nil and why == "spatial.resource_not_admitted")
        local wrong_kind, kind_error = ctx:spawn_sprite({asset="audio-voice"})
        assert(wrong_kind == nil and kind_error == "spatial.resource_kind")
        assert(ctx:play_sfx("audio-voice", {clock="unscaled",gain=0.5,pan=-0.25}))
        assert(not ctx:play_sfx("image-main"))
        assert(not ctx:play_sfx("binary-blob"))
    )",
                          *base);
    CHECK_FALSE((initial.batch && !initial.batch->commands.empty()));
    CHECK(admissions == 3);
    CHECK(sfx_calls == 1);
    REQUIRE(published.stages.size() == base->stages.size());
    const auto& stage = published.stages.front();
    CHECK(stage.nodes.size() == base->stages.front().nodes.size() + 5);
    CHECK(fixture.session->presentation_state().stage_desired_state() == before);
    samples.controllers = context->samples();
    const auto evaluated = core::evaluate_stage(stage, published.desired, samples);
    REQUIRE(evaluated);
    const auto transient_region = std::ranges::find_if(stage.nodes, [](const auto& node) {
        return node.transient && std::ranges::any_of(node.attachments, [](const auto& item) {
                   const auto* input = std::get_if<core::InputRegion>(&item);
                   return input && input->id.text() == "hit";
               });
    });
    REQUIRE(transient_region != stage.nodes.end());
    const auto transform = std::ranges::find(evaluated.value(), transient_region->occurrence,
                                             &core::EvaluatedStageNode::occurrence);
    REQUIRE(transform != evaluated.value().end());
    const auto& region = std::get<core::InputRegion>(transient_region->attachments.front());
    const auto center = core::transform_point(transform->transform.world, {5, 5, 0});
    CHECK(core::pick_canvas_region(transient_region->occurrence, region, {center.x, center.y},
                                   transform->transform.world));
    const auto previous = published;
    reject_admission = true;
    (void)invoke(R"(
        local ok, err = child:destroy()
        assert(ok == nil and err == "test.reject_transient")
        assert(child:position().x == 3 and detail:position().x == 7)
    )",
                 *base);
    CHECK(published == previous);
    reject_admission = false;
    (void)invoke(R"(
        assert(child:destroy())
        assert(not child:position() and not detail:position() and not region:position())
        assert(not child:destroy() and not child:commit_transform())
        sprite = assert(__nt_controller_ctx:spawn_sprite({asset="image-main"}))
        assert(sprite:set_visible(false))
        local text = assert(__nt_controller_ctx:spawn_text({text="literal [b]",
            bounds={x=0,y=0,width=100,height=30}}))
        assert(text:set_text_content("updated"))
        assert(not text:commit_transform())
        assert(text:destroy())
        assert(not text:position())
    )",
                 *base);
    CHECK(published.stages.front().nodes.size() == base->stages.front().nodes.size() + 1);
    auto committed = invoke(R"(
        assert(root:set_position(12,0,0))
        assert(root:commit_transform())
        assert(root:set_position(50,0,0))
    )",
                            *base);
    REQUIRE(committed.batch);
    REQUIRE(committed.batch->commands.size() == 1);
    CHECK(fixture.session->presentation_state().stage_desired_state() == before);
    const auto settled = fixture.session->dispatch(*committed.batch);
    REQUIRE(settled.diagnostics.empty());
    const auto& desired = fixture.session->presentation_state().stage_desired_state();
    REQUIRE(desired.contains(camera.key));
    CHECK(desired.at(camera.key).position == Vec3{12, 0, 0});
    const auto slot = core::TypedSaveSlotId::manual(37);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    const auto encoded = fixture.saves.read_slot(slot);
    REQUIRE(encoded);
    CHECK(encoded.value().find("nt-transient-") == std::string::npos);
    const auto decoded =
        core::decode_save_state_text(fixture.project, encoded.value(), "controller");
    REQUIRE(decoded);
    REQUIRE(decoded.value().stage_desired.size() == 1);
    CHECK(decoded.value().stage_desired.begin()->second.position == Vec3{12, 0, 0});
    (void)invoke("assert(sprite:visible() == false and root:position().x == 50)", *base);
    context->retire();
    CHECK(forest->empty());
    CHECK(context->samples().empty());
    CHECK_FALSE(context->resolve(camera.occurrence));
    // Rollback can restore the same canonical occurrence, unlike Load.
    // Retirement must not allow any old handle to acquire authority again.
    context->begin(*base, samples, nullptr);
    CHECK_FALSE(context->resolve(camera.occurrence));
    context->end();
    commit_load_candidate(fixture, slot);
    REQUIRE_FALSE(fixture.presentation.reconciled_snapshots.empty());
    const auto restored = fixture.presentation.reconciled_snapshots.back().stages;
    REQUIRE(restored);
    const auto& restored_camera = stage_node_named(*restored, "camera");
    CHECK(restored_camera.occurrence != camera.occurrence);
    context->begin(*restored, samples, nullptr);
    CHECK_FALSE(context->resolve(camera.occurrence));
    CHECK_FALSE(context->resolve(restored_camera.occurrence));
    context->end();
    const auto new_context =
        std::make_shared<StageControllerContext>(restored_camera.occurrence, &fixture.project);
    core::StageEvaluationSamples restored_samples;
    new_context->begin(*restored, restored_samples, nullptr);
    REQUIRE(new_context->transform(restored_camera.occurrence));
    CHECK(new_context->transform(restored_camera.occurrence)->position == Vec3{12, 0, 0});
    new_context->end();
    // A load publishes a new live occurrence without dispatching Start.
    // Subsequent Controller gameplay writes must be admitted by that Session.
    const auto count = make_id<core::PropertyIdTag>("count");
    const auto write = dispatch_settled(
        *fixture.session, core::ControllerCommandBatchInput{
                              restored_camera.occurrence,
                              restored_camera.key,
                              {core::ControllerPropertyCommand{
                                  std::nullopt, count, core::RuntimeValue{std::int64_t{17}}}}});
    REQUIRE(write.diagnostics.empty());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{17}});
}

TEST_CASE("Stage Controller transient budget is shared by all mounted owners",
          "[spatial][controller-transients]")
{
    core::SpatialDefinitions definitions;
    const auto stage_id = core::StageId::create("stage").value();
    const auto composition_id = core::CompositionId::create("large").value();
    const auto a = core::StageNodeId::create("owner-a").value();
    const auto b = core::StageNodeId::create("owner-b").value();
    core::StageNode root{.id = core::StageNodeId::create("root").value()};
    root.composition = composition_id;
    core::Composition composition{composition_id, {}};
    for (std::size_t i = 0; i < 1023; ++i)
        composition.nodes.push_back(
            {.id = core::StageNodeId::create("leaf-" + std::to_string(i)).value()});
    definitions.compositions.emplace(composition_id, std::move(composition));
    definitions.stages.emplace(
        stage_id, core::Stage{stage_id, core::StageSpace::Canvas2D, {{.id = a}, {.id = b}}, {}});
    const core::StageMount mount{
        {core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)},
         core::StageMountSlotId::create("main").value()},
        stage_id};
    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {mount}));
    const auto& base = occurrences.snapshot();
    const auto owner_a = base.stages.front().nodes[0].occurrence;
    const auto owner_b = base.stages.front().nodes[1].occurrence;
    std::size_t admissions = 0;
    StageControllerTransientForest forest([&](const core::StageSnapshot&) {
        ++admissions;
        return core::Result<void, core::Diagnostics>::success();
    });
    const auto first = forest.spawn(definitions, base, owner_a, owner_a, root, 2048);
    REQUIRE(first);
    const auto second = forest.spawn(definitions, base, owner_b, owner_b, root, 2048);
    REQUIRE(second);
    CHECK(forest.compose(base).stages.front().nodes.size() == 2050);
    CHECK_FALSE(forest.resolve(owner_b, first.value()));
    const auto exhausted = forest.spawn(definitions, base, owner_a, owner_a, root, 2048);
    REQUIRE_FALSE(exhausted);
    CHECK(exhausted.error().front().code == "spatial.node_limit");
    CHECK(admissions == 2);
    REQUIRE(forest.destroy(base, owner_a, first.value()));
    REQUIRE(forest.spawn(definitions, base, owner_a, owner_a, root, 2048));
    CHECK_FALSE(forest.resolve(owner_a, first.value()));
    forest.retire(owner_a);
    CHECK(forest.compose(base).stages.front().nodes.size() == 1026);
    forest.retire(owner_b);
    CHECK(forest.empty());
}

TEST_CASE("Stage Controller public world spawn methods construct mesh and input geometry",
          "[spatial][controller-transients]")
{
    Fixture fixture("minimal.json", {}, [](auto& project) {
        project["resources"]["scripts"][0]["source"] =
            jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}});
        project["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
        project["stages"] = noveltea::core::json_access::parse(R"JSON([
          {"id":"world","space":"world-3d","nodes":[
            {"id":"camera","camera":{"projection":"perspective-3d","fovDeg":60,"near":1,"far":20},
             "controller":{"script":{"kind":"script","id":"controller"}}}
          ]}
        ])JSON")
                                .value();
        project["roomStageMounts"] =
            noveltea::core::json_access::parse(
                R"({"start":[{"slotId":"world","stage":{"kind":"stage","id":"world"}}]})")
                .value();
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto base = started.publication->stages;
    const auto& owner = stage_node_named(*base, "camera");
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    auto published = *base;
    auto forest =
        std::make_shared<StageControllerTransientForest>([&](const core::StageSnapshot& candidate) {
            published = candidate;
            return core::Result<void, core::Diagnostics>::success();
        });
    auto context = std::make_shared<StageControllerContext>(owner.occurrence, &fixture.project,
                                                            nullptr, forest);
    core::StageEvaluationSamples samples;
    auto result = controllers.invoke_controller_callback(
        environment.value(),
        {.source = R"(
        local ctx=__nt_controller_ctx
        local box=assert(ctx:spawn_mesh({primitive="box",position={x=0,y=0,z=-4},
            size={x=2,y=3,z=4}}))
        local plane=assert(ctx:spawn_mesh({primitive="plane",parent=box}))
        local region=assert(ctx:spawn_input_region({parent=box,shape="box",id="hit",
            minimum={x=-1,y=-1,z=-1},maximum={x=1,y=1,z=1}}))
        assert(box:position().z==-4)
        assert(not box:commit_transform())
        assert(not plane:commit_transform())
        assert(not region:commit_transform())
        assert(not ctx:spawn_mesh({primitive="unknown"}))
        )",
         .chunk_name = "controller-world-spawn"},
        issuer, core::ControllerCommandBatchInput{owner.occurrence, owner.key, {}}, context,
        base.get(), &samples);
    if (!result)
        UNSCOPED_INFO(result.error().message);
    REQUIRE(result);
    CHECK_FALSE((result.value().batch && !result.value().batch->commands.empty()));
    const auto& nodes = published.stages.front().nodes;
    REQUIRE(nodes.size() == base->stages.front().nodes.size() + 3);
    const auto& box = nodes[nodes.size() - 3];
    const auto& plane = nodes[nodes.size() - 2];
    const auto& region = nodes.back();
    CHECK(std::get<core::Mesh>(box.attachments.front()).primitive == core::MeshPrimitive::Box);
    CHECK(std::get<core::Mesh>(box.attachments.front()).size == Vec3{2, 3, 4});
    CHECK(std::get<core::Mesh>(plane.attachments.front()).primitive == core::MeshPrimitive::Plane);
    CHECK(plane.parent == box.occurrence);
    CHECK(region.parent == box.occurrence);
    CHECK(std::holds_alternative<core::InputBox>(
        std::get<core::InputRegion>(region.attachments.front()).shape));
}

TEST_CASE("Stage Controller transient budgets release orphaned authored-parent subtrees",
          "[spatial][controller-transients]")
{
    core::SpatialDefinitions definitions;
    const auto stage_id = core::StageId::create("stage").value();
    core::StageNode owner{.id = core::StageNodeId::create("owner").value()};
    owner.children.push_back({.id = core::StageNodeId::create("parent").value()});
    definitions.stages.emplace(stage_id,
                               core::Stage{stage_id, core::StageSpace::Canvas2D, {owner}, {}});
    const core::StageMount mount{
        {core::ShellPresentationOwner{core::ShellPresentationScopeId::from_number(1)},
         core::StageMountSlotId::create("main").value()},
        stage_id};
    core::StageOccurrences occurrences;
    REQUIRE(occurrences.recompose(definitions, {mount}));
    const auto base = occurrences.snapshot();
    const auto owner_id = base.stages.front().nodes[0].occurrence;
    const auto parent_id = base.stages.front().nodes[1].occurrence;
    StageControllerTransientForest forest([](const core::StageSnapshot&) {
        return core::Result<void, core::Diagnostics>::success();
    });
    const core::StageNode root{.id = core::StageNodeId::create("spawn").value()};
    const auto child = forest.spawn(definitions, base, owner_id, parent_id, root, 2);
    REQUIRE(child);
    const auto grandchild = forest.spawn(definitions, base, owner_id, child.value(), root, 2);
    REQUIRE(grandchild);
    auto removed = base;
    removed.stages.front().nodes.pop_back();
    CHECK(forest.compose(removed).stages.front().nodes.size() == 1);
    CHECK(forest.resolve(owner_id, child.value())); // Uncommitted candidates do not retire.
    forest.prune(removed);
    CHECK_FALSE(forest.resolve(owner_id, child.value()));
    CHECK_FALSE(forest.resolve(owner_id, grandchild.value()));
    CHECK(forest.empty());
    CHECK(forest.compose(base) == base);
    REQUIRE(forest.spawn(definitions, removed, owner_id, owner_id, root, 2));
}

TEST_CASE("Stage Controller callback property and transform batches commit atomically")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        for (auto& stage : document["stages"].array_range())
            for (auto& node : stage["nodes"].array_range())
                if (node["id"] == "camera")
                    node["controller"] = jsoncons::json::object(
                        {{"script",
                          jsoncons::json::object({{"kind", "script"}, {"id", "controller"}})}});
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    REQUIRE(fixture.session->dispatch(core::BeginPlaybackInput{}).diagnostics.empty());
    const auto& camera = stage_node_named(*started.publication->stages, "camera");
    const auto count = make_id<core::PropertyIdTag>("count");
    auto& gateway = fixture.session->gateway();
    const auto before = gateway.global_property(count);
    REQUIRE(before);
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    auto occurrence = controllers.create_controller_environment();
    REQUIRE(occurrence);
    const auto batch = [&] {
        return core::ControllerCommandBatchInput{camera.occurrence, camera.key, {}};
    };
    const auto invoke = [&](std::string source,
                            std::optional<core::ControllerCommandBatchInput> commands) {
        return controllers.invoke_controller_callback(
            occurrence.value(), {.source = std::move(source), .chunk_name = "controller-test"},
            issuer, std::move(commands));
    };
    CHECK_FALSE(issuer.issue(runtime::RuntimeCapabilityProfile::StageControllerAmbient));
    auto read_only =
        invoke("local before = Game.prop('count'); local ok, err = Game.set_prop('count', 7); "
               "assert(not ok and err and Game.prop('count') == before)",
               std::nullopt);
    REQUIRE(read_only);
    CHECK_FALSE(read_only.value().batch);
    auto clean = invoke("local before = Game.prop('count'); assert(Game.set_prop('count', 7)); "
                        "assert(Game.prop('count') == before)",
                        batch());
    REQUIRE(clean);
    REQUIRE(clean.value().batch);
    REQUIRE(clean.value().batch->commands.size() == 1);
    CHECK(gateway.global_property(count).value() == before.value());

    auto invalid = *clean.value().batch;
    core::TransformOverride transform{};
    transform.position = Vec3{3, 4, 0};
    invalid.commands.emplace_back(core::ControllerTransformCommand{
        core::StageOccurrenceId::from_number(camera.occurrence.number() + 10000), camera.key,
        transform});
    auto rejected = fixture.session->dispatch(invalid);
    CHECK(rejected.disposition == runtime::RuntimeInputDisposition::Failed);
    CHECK(gateway.global_property(count).value() == before.value());
    CHECK_FALSE(fixture.session->presentation_state().stage_desired_state().contains(camera.key));
    CHECK(fixture.session->recorded_controller_batches().empty());

    auto valid = *clean.value().batch;
    valid.commands.emplace_back(
        core::ControllerTransformCommand{camera.occurrence, camera.key, transform});
    auto accepted = fixture.session->dispatch(valid);
    REQUIRE(accepted.diagnostics.empty());
    REQUIRE(fixture.session->recorded_controller_batches().size() == 1);
    CHECK(fixture.session->recorded_controller_batches().front().input == valid);
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{7}});
    CHECK(fixture.session->presentation_state().stage_desired_state().at(camera.key) == transform);

    auto fault = invoke("assert(Game.set_prop('count', 99)); error('fault')", batch());
    REQUIRE_FALSE(fault);
    CHECK(fixture.session->recorded_controller_batches().size() == 1);
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{7}});
    CHECK_FALSE(invoke("return", batch()));
}

TEST_CASE("Stage Controller state commands validate atomically and roll back on Stage admission")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        auto stage = jsoncons::json(document["stages"][0]);
        stage["id"] = "controller-overlay";
        const auto camera = std::ranges::find_if(
            stage["nodes"].array_range().begin(), stage["nodes"].array_range().end(),
            [](const auto& node) { return node["id"] == "camera"; });
        REQUIRE(camera != stage["nodes"].array_range().end());
        const auto camera_node = *camera;
        stage["nodes"] = jsoncons::json::array({camera_node});
        stage.erase("cast");
        stage.erase("motionTracks");
        document["stages"].push_back(std::move(stage));
        auto undeclared = jsoncons::json(document["stages"][document["stages"].size() - 1]);
        undeclared["id"] = "undeclared-overlay";
        document["stages"].push_back(std::move(undeclared));
        for (auto& item : document["stages"].array_range())
            for (auto& node : item["nodes"].array_range())
                if (node["id"] == "camera")
                    node["controller"] = jsoncons::json::object(
                        {{"script",
                          jsoncons::json::object({{"kind", "script"}, {"id", "controller"}})},
                         {"dependencies",
                          jsoncons::json::object(
                              {{"stages",
                                jsoncons::json::array({jsoncons::json::object(
                                    {{"kind", "stage"}, {"id", "controller-overlay"}})})}})}});
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    REQUIRE(fixture.session->dispatch(core::BeginPlaybackInput{}).diagnostics.empty());
    const auto& camera = stage_node_named(*started.publication->stages, "camera");
    const auto count = make_id<core::PropertyIdTag>("count");
    auto& gateway = fixture.session->gateway();
    const auto before = gateway.global_property(count);
    REQUIRE(before);
    const auto character = core::CharacterId::create("hero").value();
    const auto character_before = gateway.character_location(character);
    REQUIRE(character_before);
    const auto interactable = core::InteractableInstanceId::create("coin").value();
    const auto interactable_before = gateway.interactable_location(interactable);
    REQUIRE(interactable_before);
    const auto layouts_before = fixture.session->presentation_state().mounted_layouts();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    const auto invoke = [&](std::string source, bool ambient) {
        return controllers.invoke_controller_callback(
            environment.value(),
            {.source = std::move(source), .chunk_name = "controller-state-test"}, issuer,
            ambient ? std::optional{core::ControllerCommandBatchInput{
                          camera.occurrence, camera.key, {}}}
                    : std::nullopt);
    };
    auto read_only = invoke(
        "assert(not noveltea.stages.mount('overlay', 'controller-overlay', {owner='session'}))",
        false);
    REQUIRE(read_only);
    auto buffered = invoke(R"(
        local before = Game.prop('count')
        assert(Game.set_prop('count', 123))
        assert(noveltea.characters.set_location('hero', {kind='room', room='hall'}))
        assert(noveltea.interactables.set_location('coin', {kind='unplaced'}))
        assert(noveltea.stages.mount('overlay', 'controller-overlay', {owner='session'}))
        assert(noveltea.layouts.mount('controller-hud', 'hud-assets', {owner='session'}))
        assert(audio.set_music('audio-voice', {owner='session'}))
        assert(audio.play('audio-voice', 'voice'))
        assert(not audio.set_filter({kind='bus', purpose='music'}, {kind='low-pass', cutoff_hz=200}))
        assert(not audio.clear_filter({kind='bus', purpose='music'}, nil))
        assert(Game.prop('count') == before)
        assert(not noveltea.stages.mount('invalid', 'missing-stage', {owner='session'}))
        assert(not noveltea.stages.mount('invalid', 'undeclared-overlay', {owner='session'}))
    )",
                           true);
    if (!buffered)
        UNSCOPED_INFO(buffered.error().message);
    REQUIRE(buffered);
    REQUIRE(buffered.value().batch);
    REQUIRE(buffered.value().batch->commands.size() == 7);
    CHECK(gateway.global_property(count).value() == before.value());
    CHECK(gateway.character_location(character).value() == character_before.value());
    CHECK(gateway.interactable_location(interactable).value() == interactable_before.value());
    CHECK(fixture.session->presentation_state().mounted_layouts() == layouts_before);
    CHECK(fixture.session->presentation_state().desired_mounted_stages().empty());
    const auto audio_before = fixture.session->presentation_state().desired_audio();
    const auto operations_before = fixture.presentation.audio_operations.size();
    auto invalid = *buffered.value().batch;
    auto undeclared_batch = *buffered.value().batch;
    for (auto& command : undeclared_batch.commands)
        if (auto* state = std::get_if<core::ControllerStateCommand>(&command))
            if (auto* mount = std::get_if<core::ControllerMountStage>(state))
                mount->mount.stage = core::StageId::create("undeclared-overlay").value();
    CHECK(fixture.session->dispatch(undeclared_batch).disposition ==
          runtime::RuntimeInputDisposition::Failed);
    CHECK(gateway.global_property(count).value() == before.value());
    CHECK(fixture.session->presentation_state().desired_mounted_stages().empty());
    invalid.commands.emplace_back(core::ControllerStateCommand{
        core::ControllerMoveCharacter{core::CharacterId::create("missing-character").value(),
                                      core::compiled::UnplacedLocation{}}});
    CHECK(fixture.session->dispatch(invalid).disposition ==
          runtime::RuntimeInputDisposition::Failed);
    CHECK(gateway.global_property(count).value() == before.value());
    CHECK(gateway.character_location(character).value() == character_before.value());
    CHECK(gateway.interactable_location(interactable).value() == interactable_before.value());
    CHECK(fixture.session->presentation_state().mounted_layouts() == layouts_before);
    CHECK(fixture.session->presentation_state().desired_mounted_stages().empty());
    CHECK(fixture.session->presentation_state().desired_audio() == audio_before);
    CHECK(fixture.presentation.audio_operations.size() == operations_before);
    fixture.presentation.defer_operation_publication = true;
    auto pending = fixture.session->dispatch(*buffered.value().batch);
    REQUIRE(pending.diagnostics.empty());
    REQUIRE(fixture.presentation.last_candidate_operation);
    CHECK(fixture.session->recorded_controller_batches().empty());
    CHECK(fixture.presentation.audio_operations.size() == operations_before);
    REQUIRE(fixture.session->settle_presentation_publication(
        *fixture.presentation.last_candidate_operation, false));
    CHECK(gateway.global_property(count).value() == before.value());
    CHECK(gateway.character_location(character).value() == character_before.value());
    CHECK(gateway.interactable_location(interactable).value() == interactable_before.value());
    CHECK(fixture.session->presentation_state().mounted_layouts() == layouts_before);
    CHECK(fixture.session->presentation_state().desired_mounted_stages().empty());
    CHECK(fixture.session->presentation_state().desired_audio() == audio_before);
    CHECK(fixture.presentation.audio_operations.size() == operations_before);
    auto accepted = fixture.session->dispatch(*buffered.value().batch);
    REQUIRE(accepted.diagnostics.empty());
    CHECK(fixture.session->recorded_controller_batches().empty());
    REQUIRE(fixture.presentation.last_candidate_operation);
    const auto operation = *fixture.presentation.last_candidate_operation;
    REQUIRE(fixture.session->settle_presentation_publication(operation, true));
    CHECK_FALSE(fixture.session->settle_presentation_publication(operation, true));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    CHECK(fixture.presentation.audio_operations.size() == operations_before + 1);
    REQUIRE(fixture.session->recorded_controller_batches().size() == 1);
    CHECK(fixture.session->recorded_controller_batches().front().input == *buffered.value().batch);
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{123}});
    CHECK(gateway.character_location(character).value() ==
          core::CharacterWorldLocation{
              core::compiled::RoomLocation{core::RoomId::create("hall").value()}});
    REQUIRE(fixture.session->presentation_state().desired_mounted_stages().size() == 1);
    CHECK(gateway.interactable_location(interactable).value() ==
          core::compiled::InteractableLocation{core::compiled::UnplacedLocation{}});
    CHECK(fixture.session->presentation_state().mounted_layouts() != layouts_before);
    CHECK(fixture.session->presentation_state().desired_audio() != audio_before);

    const auto mount = fixture.session->presentation_state().desired_mounted_stages().front().key;
    REQUIRE(fixture.session->dispatch(core::EndPlaybackInput{}).diagnostics.empty());
    REQUIRE(fixture.session->dispatch(core::ReplayPlaybackInput{}).diagnostics.empty());
    auto replay = core::ControllerCommandBatchInput{
        camera.occurrence,
        camera.key,
        {core::ControllerPropertyCommand{std::nullopt, count,
                                         core::RuntimeValue{std::int64_t{321}}},
         core::ControllerStateCommand{core::ControllerUnmountStage{mount}}},
        0};
    REQUIRE(fixture.session->dispatch(replay).diagnostics.empty());
    CHECK(fixture.session->controller_replay_position() == 0);
    REQUIRE(fixture.presentation.last_candidate_operation);
    CHECK(fixture.session->dispatch(replay).disposition ==
          runtime::RuntimeInputDisposition::Unhandled);
    REQUIRE(fixture.session->settle_presentation_publication(
        *fixture.presentation.last_candidate_operation, false));
    CHECK(fixture.session->controller_replay_position() == 0);
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{123}});
    REQUIRE(fixture.session->dispatch(replay).diagnostics.empty());
    REQUIRE(fixture.presentation.last_candidate_operation);
    REQUIRE(fixture.session->settle_presentation_publication(
        *fixture.presentation.last_candidate_operation, true));
    CHECK(fixture.session->controller_replay_position() == 1);
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{321}});
    CHECK(fixture.session->dispatch(replay).disposition ==
          runtime::RuntimeInputDisposition::Failed);
    CHECK(fixture.session->recorded_controller_batches().size() == 1);
}

TEST_CASE("Stage Controller world mutations predict identities and defer audio until admission")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        for (auto& stage : document["stages"].array_range())
            for (auto& node : stage["nodes"].array_range())
                if (node["id"] == "camera")
                    node["controller"] = jsoncons::json::object(
                        {{"script",
                          jsoncons::json::object({{"kind", "script"}, {"id", "controller"}})}});
        for (auto& definition : document["definitions"]["interactables"].array_range())
            if (definition["id"] == "credits") {
                definition["stackable"] = true;
                definition["stackLimit"] = 100;
            }
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    REQUIRE(fixture.session->dispatch(core::BeginPlaybackInput{}).diagnostics.empty());
    const auto& camera = stage_node_named(*started.publication->stages, "camera");
    const auto count = make_id<core::PropertyIdTag>("count");
    auto& gateway = fixture.session->gateway();
    const auto before = gateway.global_property(count).value();
    const auto interactables_before = fixture.session->presentation_state().interactables().size();
    const auto characters_before = fixture.session->presentation_state().character_world().size();
    const auto audio_before = fixture.presentation.audio_operations.size();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    const auto invoke = [&](std::string source, bool ambient) {
        return controllers.invoke_controller_callback(
            environment.value(), {.source = std::move(source), .chunk_name = "controller-world"},
            issuer,
            ambient ? std::optional{core::ControllerCommandBatchInput{
                          camera.occurrence, camera.key, {}}}
                    : std::nullopt);
    };
    REQUIRE(invoke(R"(
        assert(not noveltea.interactables.create_quantity('credits', 4, {kind='unplaced'}))
        assert(not noveltea.instances.create('character', 'compiled', 'hero'))
        assert(not audio.play('audio-voice', 'voice'))
    )",
                   false));
    const auto buffered = invoke(R"(
        local before = Game.prop('count')
        assert(Game.set_prop('count', 123))
        local result = assert(noveltea.interactables.create_quantity('credits', 4, {kind='unplaced'}))
        assert(#result.created == 1)
        local id = result.created[1]
        assert(not noveltea.interactables.quantity(id))
        local split = assert(noveltea.interactables.split(id, 1))
        assert(#split.created == 1)
        assert(noveltea.interactables.merge(id, split.created[1]))
        assert(noveltea.interactables.consume(id, 2))
        local character = assert(noveltea.instances.create('character', 'compiled', 'hero'))
        assert(noveltea.characters.set_location(character, {kind='room', room='hall'}))
        assert(audio.play('audio-voice', 'voice'))
        assert(not audio.play_and_wait('audio-voice', 'voice'))
        assert(Game.prop('count') == before)
    )",
                                 true);
    if (!buffered)
        UNSCOPED_INFO(buffered.error().message);
    REQUIRE(buffered);
    REQUIRE(buffered.value().batch);
    const auto& batch = *buffered.value().batch;
    REQUIRE(batch.commands.size() == 8);
    const auto& create = std::get<core::ControllerWorldCommand>(
        std::get<core::ControllerStateCommand>(batch.commands[1]));
    const auto id = std::get<core::InteractableQuantityMutation>(create.expected).created.front();
    const auto& create_character = std::get<core::ControllerWorldCommand>(
        std::get<core::ControllerStateCommand>(batch.commands[5]));
    const auto character = std::get<core::CharacterId>(create_character.expected);
    CHECK_FALSE(gateway.interactable_quantity(id));
    CHECK_FALSE(gateway.character_location(character));
    CHECK(gateway.global_property(count).value() == before);
    CHECK(fixture.presentation.audio_operations.size() == audio_before);
    auto forged = batch;
    auto& forged_create = std::get<core::ControllerWorldCommand>(
        std::get<core::ControllerStateCommand>(forged.commands[1]));
    std::get<core::InteractableQuantityMutation>(forged_create.expected).quantity = 999;
    CHECK(fixture.session->dispatch(forged).disposition ==
          runtime::RuntimeInputDisposition::Failed);
    CHECK(gateway.global_property(count).value() == before);
    CHECK(fixture.session->presentation_state().interactables().size() == interactables_before);
    CHECK(fixture.session->presentation_state().character_world().size() == characters_before);
    CHECK(fixture.presentation.audio_operations.size() == audio_before);
    CHECK(fixture.session->recorded_controller_batches().empty());
    auto accepted = fixture.session->dispatch(batch);
    for (const auto& diagnostic : accepted.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(accepted.diagnostics.empty());
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    CHECK(gateway.interactable_quantity(id).value() == 2);
    CHECK(gateway.character_location(character).value() ==
          core::CharacterWorldLocation{
              core::compiled::RoomLocation{make_id<core::RoomIdTag>("hall")}});
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{123}});
    CHECK(fixture.presentation.audio_operations.size() == audio_before + 1);
    REQUIRE(fixture.session->recorded_controller_batches().size() == 1);
    CHECK(fixture.session->recorded_controller_batches().front().input == batch);
}

TEST_CASE("Stage Controller trailing navigation rolls back the entire callback on rejection")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        document["settings"]["roomNavigationTransition"] = jsoncons::json::object(
            {{"kind", "cut"}, {"durationMs", 0}, {"color", nullptr}, {"skippable", true}});
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller-before-enter"},
             {"source",
              jsoncons::json::object(
                  {{"kind", "inline-lua"},
                   {"source", "return {run=function() assert(Game.set_prop('ratio', 0.875)); "
                              "assert(not audio.play('audio-voice', 'voice')) end}"}})}}));
        for (auto& room : document["definitions"]["rooms"].array_range())
            if (room["id"] == "hall")
                room["scriptHooks"].push_back(jsoncons::json::object(
                    {{"hook", "before-enter"},
                     {"handler",
                      jsoncons::json::object(
                          {{"module", jsoncons::json::object(
                                          {{"kind", "script"}, {"id", "controller-before-enter"}})},
                           {"export", "run"}})}}));
        for (auto& stage : document["stages"].array_range())
            for (auto& node : stage["nodes"].array_range())
                if (node["id"] == "camera")
                    node["controller"] = jsoncons::json::object(
                        {{"script",
                          jsoncons::json::object({{"kind", "script"}, {"id", "controller"}})}});
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    REQUIRE(fixture.session->dispatch(core::BeginPlaybackInput{}).diagnostics.empty());
    const auto& camera = stage_node_named(*started.publication->stages, "camera");
    const auto count = make_id<core::PropertyIdTag>("count");
    const auto flag = make_id<core::PropertyIdTag>("flag");
    const auto ratio = make_id<core::PropertyIdTag>("ratio");
    const auto start = make_id<core::RoomIdTag>("start");
    const auto hall = make_id<core::RoomIdTag>("hall");
    auto& gateway = fixture.session->gateway();
    const auto count_before = gateway.global_property(count).value();
    const auto flag_before = gateway.global_property(flag).value();
    const auto ratio_before = gateway.global_property(ratio).value();
    const auto audio_before = fixture.presentation.audio_operations.size();
    const auto visits_before = fixture.session->presentation_state().room_visits(hall);
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    const auto invoke = [&](std::string source) {
        return controllers.invoke_controller_callback(
            environment.value(),
            {.source = std::move(source), .chunk_name = "controller-navigation"}, issuer,
            core::ControllerCommandBatchInput{camera.occurrence, camera.key, {}});
    };
    auto blocked = invoke(R"(
        assert(Game.set_prop('count', 99))
        assert(Game.set_prop('flag', false))
        assert(noveltea.navigation.via_exit('start', 'north-exit'))
        assert(not Game.set_prop('count', 100))
        assert(not noveltea.navigation.via_exit('start', 'north-exit'))
    )");
    if (!blocked)
        UNSCOPED_INFO(blocked.error().message);
    REQUIRE(blocked);
    REQUIRE(blocked.value().batch);
    REQUIRE(blocked.value().batch->commands.size() == 3);
    auto guard_rejected = fixture.session->dispatch(*blocked.value().batch);
    CHECK(guard_rejected.disposition == runtime::RuntimeInputDisposition::Failed);
    CHECK(fixture.session->recorded_controller_batches().empty());
    CHECK(diagnostics_have_code(guard_rejected.diagnostics,
                                "runtime.controller_navigation_rejected"));
    CHECK_FALSE(guard_rejected.publication);
    CHECK(gateway.global_property(count).value() == count_before);
    CHECK(gateway.global_property(flag).value() == flag_before);
    REQUIRE(std::holds_alternative<core::RoomMode>(fixture.session->presentation_state().mode()));
    CHECK(std::get<core::RoomMode>(fixture.session->presentation_state().mode()).room == start);
    auto transient = invoke("assert(Game.set_prop('count', 456)); "
                            "assert(noveltea.flow.start_transient_scene('opening')); "
                            "assert(not noveltea.navigation.via_exit('start', 'north-exit'))");
    if (!transient)
        UNSCOPED_INFO(transient.error().message);
    REQUIRE(transient);
    REQUIRE(transient.value().batch);
    fixture.presentation.defer_operation_publication = true;
    auto scene_candidate = fixture.session->dispatch(*transient.value().batch);
    for (const auto& diagnostic : scene_candidate.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(scene_candidate.diagnostics.empty());
    REQUIRE(fixture.presentation.last_candidate_operation);
    REQUIRE_FALSE(fixture.session->presentation_state().flow_stack().empty());
    const auto* scene =
        std::get_if<core::SceneFrame>(&fixture.session->presentation_state().flow_stack().back());
    REQUIRE(scene);
    CHECK(scene->position.stage_initialized);
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{456}});
    REQUIRE(fixture.session->settle_presentation_publication(
        *fixture.presentation.last_candidate_operation, false));
    CHECK(fixture.session->recorded_controller_batches().empty());
    CHECK(fixture.session->presentation_state().flow_stack().empty());
    CHECK(gateway.global_property(count).value() == count_before);
    CHECK(std::get<core::RoomMode>(fixture.session->presentation_state().mode()).room == start);
    fixture.presentation.defer_operation_publication = false;
    auto buffered = invoke(R"(
        local before = Game.prop('count')
        assert(Game.set_prop('count', 123))
        assert(Game.set_prop('flag', true))
        assert(noveltea.layouts.mount('room-fade-a', 'hud-assets',
            {owner='session', transition='fade', duration_ms=100}))
        assert(noveltea.layouts.mount('room-fade-b', 'hud-assets',
            {owner='session', transition='fade', duration_ms=200}))
        assert(noveltea.navigation.via_exit('start', 'north-exit'))
        assert(not noveltea.flow.start_transient_scene('opening'))
        assert(not noveltea.stages.unmount('overlay', {owner='session'}))
        assert(Game.prop('count') == before)
    )");
    if (!buffered)
        UNSCOPED_INFO(buffered.error().message);
    REQUIRE(buffered);
    REQUIRE(buffered.value().batch);
    REQUIRE(buffered.value().batch->commands.size() == 5);
    auto invalid = *buffered.value().batch;
    invalid.commands.emplace_back(core::ControllerPropertyCommand{
        std::nullopt, count, core::RuntimeValue{std::int64_t{555}}});
    auto rejected = fixture.session->dispatch(invalid);
    CHECK(rejected.disposition == runtime::RuntimeInputDisposition::Failed);
    CHECK(diagnostics_have_code(rejected.diagnostics, "runtime.controller_transition_not_last"));
    CHECK(gateway.global_property(count).value() == count_before);
    CHECK(gateway.global_property(flag).value() == flag_before);
    const auto layouts_before = fixture.session->presentation_state().mounted_layouts();
    const auto operations_before = fixture.presentation.presentation_operations.size();
    fixture.presentation.defer_operation_publication = true;
    auto pending = fixture.session->dispatch(*buffered.value().batch);
    for (const auto& diagnostic : pending.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(pending.diagnostics.empty());
    REQUIRE(fixture.presentation.last_candidate_operation);
    CHECK_FALSE(fixture.session->controller_snapshot_settled());
    CHECK(fixture.session->recorded_controller_batches().empty());
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{123}});
    CHECK(gateway.global_property(ratio).value() == core::RuntimeValue{0.875});
    REQUIRE(fixture.presentation.presentation_operations.size() == operations_before + 2);
    CHECK(fixture.presentation.audio_operations.size() == audio_before);
    REQUIRE(fixture.session->settle_presentation_publication(
        *fixture.presentation.last_candidate_operation, false));
    CHECK(fixture.session->recorded_controller_batches().empty());
    CHECK(fixture.session->controller_snapshot_settled());
    CHECK(gateway.global_property(count).value() == count_before);
    CHECK(gateway.global_property(flag).value() == flag_before);
    CHECK(gateway.global_property(ratio).value() == ratio_before);
    CHECK(fixture.session->presentation_state().mounted_layouts() == layouts_before);
    CHECK(fixture.session->presentation_state().room_visits(hall) == visits_before);
    CHECK(std::get<core::RoomMode>(fixture.session->presentation_state().mode()).room == start);
    fixture.presentation.defer_operation_publication = false;
    auto accepted = fixture.session->dispatch(*buffered.value().batch);
    REQUIRE(accepted.diagnostics.empty());
    REQUIRE(fixture.session->recorded_controller_batches().size() == 1);
    CHECK(fixture.session->recorded_controller_batches().front().input == *buffered.value().batch);
    // The fixture's After Leave hook runs only after admission and writes count = 3.
    CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{3}});
    CHECK(gateway.global_property(flag).value() == core::RuntimeValue{true});
    CHECK(gateway.global_property(ratio).value() == core::RuntimeValue{0.875});
    CHECK(fixture.presentation.audio_operations.size() == audio_before);
    CHECK(fixture.session->presentation_state().room_visits(hall) == visits_before + 1);
    CHECK(std::get<core::RoomMode>(fixture.session->presentation_state().mode()).room == hall);
}

TEST_CASE("Stage Controller signals validate their own Composition and roll back with navigation")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        document["compositions"] = noveltea::core::json_access::parse(R"json([{
            "id":"badge", "inputs":{"count":{"type":"integer","default":1}},
            "signals":{"selected":{"count":{"type":"integer"}}},
            "nodes":[{"id":"button","controller":{"script":{"kind":"script","id":"controller"}}}]
        }])json")
                                       .value();
        for (auto& stage : document["stages"].array_range())
            if (stage["id"] == "room:start:default") {
                stage["nodes"].push_back(jsoncons::json::object(
                    {{"id", "badge-a"},
                     {"composition",
                      jsoncons::json::object({{"kind", "composition"}, {"id", "badge"}})}}));
                stage["nodes"].push_back(jsoncons::json::object(
                    {{"id", "badge-b"},
                     {"composition",
                      jsoncons::json::object({{"kind", "composition"}, {"id", "badge"}})}}));
            }
        document["roomStageMounts"]["start"][0]["signalBindings"] =
            noveltea::core::json_access::parse(R"json([
            {"instance":{"compositionInstances":[],"terminal":["badge-a"]},
             "signalId":"selected","target":{"kind":"exit","id":"north-exit"}}
        ])json")
                .value();
        for (auto& scene : document["definitions"]["scenes"].array_range())
            if (scene["id"] == "opening") {
                scene["stage"] = jsoncons::json::object({{"kind", "inherited"}});
                scene["terminal"] =
                    jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
                scene["program"]["events"] = noveltea::core::json_access::parse(R"json([
                    {"id":"wait","timeline":{"trackId":"main","startMs":0,"durationMs":0},"completionDependencies":[],
                     "instruction":{"id":"wait","kind":"wait-composition-signal","owner":"active-room",
                     "target":{"kind":"instance","slotId":"default","address":{"compositionInstances":[],"terminal":["badge-a"]}},
                     "signalId":"selected","skippable":false}},
                    {"id":"after","timeline":{"trackId":"main","startMs":0,"durationMs":0},"completionDependencies":[],
                     "instruction":{"id":"after","kind":"wait-input","skippable":false}}
                ])json")
                                                 .value();
            }
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto& snapshot = *started.publication->stages;
    const core::MountedStageNode* a = nullptr;
    const core::MountedStageNode* b = nullptr;
    for (const auto& stage : snapshot.stages)
        for (const auto& node : stage.nodes)
            if (!node.key.address.composition_instances.empty()) {
                const auto& instance = node.key.address.composition_instances.back().back().text();
                if (instance == "badge-a")
                    a = &node;
                if (instance == "badge-b")
                    b = &node;
            }
    REQUIRE(a);
    REQUIRE(b);
    auto context = std::make_shared<StageControllerContext>(a->occurrence, &fixture.project);
    core::StageEvaluationSamples samples;
    auto& gateway = fixture.session->gateway();
    const auto count = make_id<core::PropertyIdTag>("count");
    const auto before = gateway.global_property(count).value();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    const auto invoke = [&](std::string source, bool ambient) {
        return controllers.invoke_controller_callback(
            environment.value(), {.source = std::move(source), .chunk_name = "controller-signal"},
            issuer,
            ambient ? std::optional{core::ControllerCommandBatchInput{a->occurrence, a->key, {}}}
                    : std::nullopt,
            context, &snapshot, &samples);
    };
    REQUIRE(invoke("assert(not __nt_controller_ctx:emit_signal('selected', {count=2}))", false));
    auto emitted = invoke(R"(
        local ctx = __nt_controller_ctx
        assert(not ctx:emit_signal('unknown', {}))
        assert(not ctx:emit_signal('selected', {}))
        assert(not ctx:emit_signal('selected', {count='2'}))
        assert(not ctx:emit_signal('selected', {count=2, extra=true}))
        assert(Game.set_prop('count', 123))
        assert(ctx:emit_signal('selected', {count=42}))
    )",
                          true);
    if (!emitted)
        UNSCOPED_INFO(emitted.error().message);
    REQUIRE(emitted);
    REQUIRE(emitted.value().batch);
    REQUIRE(emitted.value().batch->commands.size() == 2);
    const auto& signal =
        std::get<core::MountedCompositionSignal>(emitted.value().batch->commands.back());
    CHECK(signal.payload.at("count") == core::CompositionValue{std::int64_t{42}});
    CHECK(gateway.global_property(count).value() == before);
    auto forged = *emitted.value().batch;
    auto sibling = core::resolve_mounted_composition_signal(
        snapshot, b->key,
        core::CompositionSignalEmission{"selected",
                                        {{"count", core::CompositionValue{std::int64_t{42}}}}},
        false);
    REQUIRE(sibling);
    forged.commands.back() = *sibling;
    auto rejected = fixture.session->dispatch(forged);
    CHECK(rejected.disposition == runtime::RuntimeInputDisposition::Failed);
    CHECK(diagnostics_have_code(rejected.diagnostics, "composition.controller_signal_owner"));
    CHECK(gateway.global_property(count).value() == before);
    auto invalid = *emitted.value().batch;
    invalid.commands.emplace_back(core::ControllerTransformCommand{
        core::StageOccurrenceId::from_number(a->occurrence.number() + 10000), a->key, {}});
    CHECK(fixture.session->dispatch(invalid).disposition ==
          runtime::RuntimeInputDisposition::Failed);
    CHECK(gateway.global_property(count).value() == before);
    SECTION("Scene semantic wait takes precedence over a Room exit binding")
    {
        const auto enter_scene =
            invoke("assert(noveltea.flow.start_transient_scene('opening'))", true);
        REQUIRE(enter_scene);
        REQUIRE(enter_scene.value().batch);
        const auto entered = fixture.session->dispatch(*enter_scene.value().batch);
        for (const auto& diagnostic : entered.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(entered.diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
        const auto waiting = [&] {
            return std::get<core::SceneFrame>(
                       fixture.session->presentation_state().flow_stack().back())
                .position.next_step;
        };
        CHECK(waiting() == core::SceneStepId::create("wait").value());
        CHECK(fixture.session->dispatch(invalid).disposition ==
              runtime::RuntimeInputDisposition::Failed);
        CHECK(waiting() == core::SceneStepId::create("wait").value());
        CHECK(gateway.global_property(count).value() == before);
        REQUIRE(fixture.session->dispatch(*emitted.value().batch).diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
        CHECK(waiting() == core::SceneStepId::create("after").value());
        CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{123}});
        CHECK(fixture.session->presentation_state().room_visit()->room ==
              make_id<core::RoomIdTag>("start"));
    }
    SECTION("Room exit binding uses the pre-batch rollback boundary")
    {
        fixture.presentation.defer_operation_publication = true;
        const auto pending = fixture.session->dispatch(*emitted.value().batch);
        for (const auto& diagnostic : pending.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(pending.diagnostics.empty());
        REQUIRE(fixture.presentation.last_candidate_operation);
        CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{123}});
        REQUIRE(fixture.session->settle_presentation_publication(
            *fixture.presentation.last_candidate_operation, false));
        CHECK(gateway.global_property(count).value() == before);
        CHECK(std::get<core::RoomMode>(fixture.session->presentation_state().mode()).room ==
              make_id<core::RoomIdTag>("start"));
        fixture.presentation.defer_operation_publication = false;
        REQUIRE(fixture.session->dispatch(*emitted.value().batch).diagnostics.empty());
        CHECK(std::get<core::RoomMode>(fixture.session->presentation_state().mode()).room ==
              make_id<core::RoomIdTag>("hall"));
        CHECK(fixture.session->dispatch(*emitted.value().batch).disposition ==
              runtime::RuntimeInputDisposition::Failed);
    }
}

TEST_CASE("Stage Controller Room Feature signal and Layout fade admission are transactional")
{
    Fixture fixture("interaction-program.json", {}, [](jsoncons::json& document) {
        for (auto& interaction : document["definitions"]["interactions"].array_range())
            for (auto& rule : interaction["rules"].array_range())
                if (rule.contains("offer") && !rule["offer"].is_null())
                    rule["offer"]["primary"] = false;
        document["compositions"] = noveltea::core::json_access::parse(R"json([{
            "id":"badge","inputs":{},"signals":{"selected":{}},
            "nodes":[{"id":"button","controller":{"script":{"kind":"script","id":"controller"}}}]
        }])json")
                                       .value();
        for (auto& stage : document["stages"].array_range())
            if (stage["id"] == "room:start:default")
                stage["nodes"].push_back(jsoncons::json::object(
                    {{"id", "badge"},
                     {"composition",
                      jsoncons::json::object({{"kind", "composition"}, {"id", "badge"}})}}));
        document["roomStageMounts"]["start"][0]["signalBindings"] =
            noveltea::core::json_access::parse(R"json([
            {"instance":{"compositionInstances":[],"terminal":["badge"]},
             "signalId":"selected","target":{"kind":"feature","id":"door"}}
        ])json")
                .value();
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto& snapshot = *started.publication->stages;
    const auto& node = stage_node_named(snapshot, "button");
    auto context = std::make_shared<StageControllerContext>(node.occurrence, &fixture.project);
    core::StageEvaluationSamples samples;
    auto& gateway = fixture.session->gateway();
    const auto count = make_id<core::PropertyIdTag>("count");
    const auto before = gateway.global_property(count).value();
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    REQUIRE(fixture.session->dispatch(core::BeginPlaybackInput{}).accepted());
    const auto invoke = [&](std::string source) {
        return controllers.invoke_controller_callback(
            environment.value(), {.source = std::move(source), .chunk_name = "controller-feature"},
            issuer, core::ControllerCommandBatchInput{node.occurrence, node.key, {}}, context,
            &snapshot, &samples);
    };
    SECTION("Feature activation rolls back its selection and writes")
    {
        auto emitted = invoke("assert(Game.set_prop('count', 456)); "
                              "assert(__nt_controller_ctx:emit_signal('selected', {}))");
        if (!emitted)
            UNSCOPED_INFO(emitted.error().message);
        REQUIRE(emitted);
        REQUIRE(emitted.value().batch);
        fixture.presentation.defer_operation_publication = true;
        auto pending = fixture.session->dispatch(*emitted.value().batch);
        for (const auto& diagnostic : pending.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(pending.diagnostics.empty());
        REQUIRE(fixture.presentation.last_candidate_operation);
        REQUIRE(fixture.session->settle_presentation_publication(
            *fixture.presentation.last_candidate_operation, false));
        CHECK(gateway.global_property(count).value() == before);
        CHECK(fixture.session->recorded_controller_batches().empty());
        fixture.presentation.defer_operation_publication = false;
        auto accepted = dispatch_settled(*fixture.session, *emitted.value().batch);
        REQUIRE(accepted.diagnostics.empty());
        REQUIRE(accepted.publication);
        CHECK(accepted.publication->gameplay_ui.verb_menu_open);
        CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{456}});
        CHECK(fixture.session->recorded_controller_batches().size() == 1);
    }
    SECTION("Multiple Layout fades share one admission")
    {
        const auto layouts = fixture.session->presentation_state().mounted_layouts();
        auto emitted = invoke(R"(
            assert(Game.set_prop('count', 456))
            assert(noveltea.layouts.mount('fade', 'hud-assets',
                {owner='session', transition='fade', duration_ms=100}))
            assert(noveltea.layouts.mount('second-fade', 'hud-assets',
                {owner='session', transition='fade', duration_ms=200}))
        )");
        if (!emitted)
            UNSCOPED_INFO(emitted.error().message);
        REQUIRE(emitted);
        REQUIRE(emitted.value().batch);
        REQUIRE(emitted.value().batch->commands.size() == 3);
        const auto operations_before = fixture.presentation.presentation_operations.size();
        fixture.presentation.defer_operation_publication = true;
        auto pending = fixture.session->dispatch(*emitted.value().batch);
        for (const auto& diagnostic : pending.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(pending.diagnostics.empty());
        REQUIRE(fixture.presentation.last_candidate_operation);
        REQUIRE(fixture.presentation.presentation_operations.size() == operations_before + 2);
        const auto& first = std::get<core::LayoutFinitePresentationOperation>(
            fixture.presentation.presentation_operations[operations_before]);
        const auto& second = std::get<core::LayoutFinitePresentationOperation>(
            fixture.presentation.presentation_operations[operations_before + 1]);
        CHECK(first.common.id == *fixture.presentation.last_candidate_operation);
        CHECK(first.common.id != second.common.id);
        CHECK(first.common.revisions == second.common.revisions);
        CHECK(first.common.duration == std::chrono::milliseconds{100});
        CHECK(second.common.duration == std::chrono::milliseconds{200});
        REQUIRE(fixture.session->settle_presentation_publication(
            *fixture.presentation.last_candidate_operation, false));
        CHECK(gateway.global_property(count).value() == before);
        CHECK(fixture.session->presentation_state().mounted_layouts() == layouts);
        CHECK(fixture.session->recorded_controller_batches().empty());
    }
    SECTION("Command Builder capture rolls back with the Layout candidate")
    {
        auto begun = dispatch_settled(*fixture.session, core::BeginCommandBuilderInput{{}});
        REQUIRE(begun.diagnostics.empty());
        REQUIRE(begun.publication);
        REQUIRE(begun.publication->gameplay_ui.command_builder.active);
        auto emitted = invoke(R"(
            assert(Game.set_prop('count', 456))
            assert(noveltea.layouts.mount('fade', 'hud-assets',
                {owner='session', transition='fade', duration_ms=100}))
            assert(__nt_controller_ctx:emit_signal('selected', {}))
        )");
        if (!emitted)
            UNSCOPED_INFO(emitted.error().message);
        REQUIRE(emitted);
        REQUIRE(emitted.value().batch);
        fixture.presentation.defer_operation_publication = true;
        auto pending = fixture.session->dispatch(*emitted.value().batch);
        for (const auto& diagnostic : pending.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(pending.diagnostics.empty());
        REQUIRE(fixture.presentation.last_candidate_operation);
        REQUIRE(fixture.session->settle_presentation_publication(
            *fixture.presentation.last_candidate_operation, false));
        CHECK(gateway.global_property(count).value() == before);
        CHECK(fixture.session->recorded_controller_batches().empty());
        fixture.presentation.defer_operation_publication = false;
        auto accepted = dispatch_settled(*fixture.session, *emitted.value().batch);
        REQUIRE(accepted.diagnostics.empty());
        REQUIRE(accepted.publication);
        const auto& builder = accepted.publication->gameplay_ui.command_builder;
        CHECK(builder.active);
        CHECK(builder.capture_revision == 1);
        REQUIRE(builder.captured_subject);
        CHECK_FALSE(accepted.publication->gameplay_ui.verb_menu_open);
        CHECK(gateway.global_property(count).value() == core::RuntimeValue{std::int64_t{456}});
        CHECK(fixture.session->recorded_controller_batches().size() == 1);
    }
}

TEST_CASE("Stage Controller cursor images require an occurrence allowlist and live callback")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        for (auto& stage : document["stages"].array_range())
            for (auto& node : stage["nodes"].array_range())
                if (node["id"] == "camera")
                    node["controller"] = jsoncons::json::object(
                        {{"script",
                          jsoncons::json::object({{"kind", "script"}, {"id", "controller"}})},
                         {"dependencies",
                          jsoncons::json::object(
                              {{"assets", jsoncons::json::array({jsoncons::json::object(
                                              {{"kind", "asset"}, {"id", "image-main"}})})}})}});
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
        for (const auto& asset : document["resources"]["assets"].array_range())
            if (asset["id"] == "image-main") {
                auto other = asset;
                other["id"] = "other-image";
                other["path"] = "other-image.png";
                document["resources"]["assets"].push_back(std::move(other));
                break;
            }
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto& snapshot = *started.publication->stages;
    const auto& camera = stage_node_named(snapshot, "camera");
    auto context = std::make_shared<StageControllerContext>(camera.occurrence, &fixture.project);
    core::StageEvaluationSamples samples;
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    auto invoked =
        controllers.invoke_controller_callback(environment.value(),
                                               {.source = R"(
        local ctx = __nt_controller_ctx
        assert(ctx.cursor.set('crosshair'))
        assert(not ctx.cursor.set('missing'))
        assert(not ctx.cursor.set_image('other-image'))
        assert(not ctx.cursor.set_image('image-main', {hotspot_x=1920,hotspot_y=0}))
        assert(not ctx.cursor.set_image('image-main', {hotspot_x=1}))
        assert(not ctx.cursor.set_image('image-main', {hotspot_x=0.5,hotspot_y=0}))
        assert(ctx.cursor.set_image('image-main', {hotspot_x=3,hotspot_y=4}))
        saved_cursor = ctx.cursor
    )",
                                                .chunk_name = "controller-cursor"},
                                               issuer, std::nullopt, context, &snapshot, &samples);
    if (!invoked)
        UNSCOPED_INFO(invoked.error().message);
    REQUIRE(invoked);
    REQUIRE_FALSE(invoked.value().batch);
    REQUIRE(context->cursor());
    CHECK(*context->cursor() == core::StageControllerCursor{core::StageControllerCursorImage{
                                    core::AssetId::create("image-main").value(), 3, 4}});
    CHECK_FALSE(context->clear_cursor());
    CHECK_FALSE(context->set_cursor("wait"));
    context->retire();
    CHECK_FALSE(context->cursor());
}

TEST_CASE("Stage Controller Material samples validate declared types and remain disposable")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        auto& interfaces = document["resources"]["materialInterfaces"];
        const auto material = std::ranges::find_if(
            interfaces.array_range().begin(), interfaces.array_range().end(),
            [](const auto& value) { return value["id"] == "sprite-material"; });
        REQUIRE(material != interfaces.array_range().end());
        (*material)["parameters"].push_back(jsoncons::json::object(
            {{"name", "u_runtime"}, {"type", "float"}, {"rendererBinding", nullptr}}));
        (*material)["parameters"].push_back(jsoncons::json::object(
            {{"name", "u_index"}, {"type", "int"}, {"rendererBinding", nullptr}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    auto snapshot = *started.publication->stages;
    auto& node = snapshot.stages.front().nodes.front();
    core::compiled::MaterialApplication application{
        core::MaterialId::create("sprite-material").value(),
        {{"u_runtime", core::compiled::MaterialParameterType::Float,
          core::compiled::MaterialApplicationLiteralSource{0.25}}},
        {}};
    node.attachments.clear();
    node.flatten_material.reset();
    node.attachments.emplace_back(
        core::Visual{.source = std::nullopt, .material = application, .color = std::nullopt});
    auto context = std::make_shared<StageControllerContext>(node.occurrence, &fixture.project);
    core::StageEvaluationSamples samples;
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    core::StageMotionNodeSamples motion;
    motion.opacity.emplace(node.occurrence, std::pair{core::MotionBlend::Replace, 0.5});
    motion.material_parameters[node.occurrence].push_back(
        {core::MotionBlend::Additive, "u_runtime", core::MotionValue{0.125}});
    motion.evaluated_material_parameters[node.occurrence].emplace("u_runtime", 0.625);
    context->set_motion_sample(&motion);
    auto invoked =
        controllers.invoke_controller_callback(environment.value(),
                                               {.source = R"(
            local node = assert(__nt_controller_ctx:root())
            assert(node:material_parameter('u_runtime') == 0.625)
            assert(node:opacity() == 0.5)
            assert(node:set_opacity(0.8))
            assert(math.abs(node:opacity() - 0.8) < 1e-6)
            assert(not node:set_rotation({x=0,y=0,z=0,w='invalid'}))
            assert(node:set_material_parameter('u_runtime', 0.75))
            assert(node:material_parameter('u_runtime') == 0.75)
            assert(not node:set_material_parameter('u_runtime', true))
            assert(not node:set_material_parameter('u_runtime', '1'))
            assert(not node:set_material_parameter('missing', 1))
            assert(node:set_material_parameter('u_index', 16777216))
            assert(not node:set_material_parameter('u_index', 16777217))
            assert(not node:set_material_parameter('u_index', 1.5))
        )",
                                                .chunk_name = "controller-material-test"},
                                               issuer, std::nullopt, context, &snapshot, &samples);
    if (!invoked)
        UNSCOPED_INFO(invoked.error().message);
    REQUIRE(invoked);
    CHECK_FALSE(invoked.value().batch);
    const auto& values = context->samples().at(node.occurrence).material_parameters;
    CHECK(values.at("u_runtime") == core::compiled::MaterialParameterValue{0.75});
    CHECK(values.at("u_index") == core::compiled::MaterialParameterValue{std::int64_t{16777216}});
    CHECK_FALSE(context->material_parameter(node.occurrence, "u_runtime"));
    context->retire();
    CHECK(context->samples().empty());
}

TEST_CASE("Stage Controller Light patches are sparse and disposable", "[lighting]")
{
    Fixture fixture("comprehensive.json");
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    auto snapshot = *started.publication->stages;
    auto& node = snapshot.stages.front().nodes.front();
    node.attachments.clear();
    node.attachments.emplace_back(core::Light{.kind = core::LightKind::Spot});
    auto context = std::make_shared<StageControllerContext>(node.occurrence, &fixture.project);
    core::StageEvaluationSamples samples;
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    auto invoked =
        controllers.invoke_controller_callback(environment.value(),
                                               {.source = R"(
            local node = assert(__nt_controller_ctx:root())
            assert(node:set_light({intensity=2, range=8, color='#ff0000'}))
            assert(node:set_light({enabled=false, intensity=-2}))
            assert(not node:set_light({groundColor='#ffffff'}))
            assert(not node:set_light({range='5'}))
            assert(not node:set_light({castShadows=true}))
            assert(not node:commit_light({intensity=4}))
        )",
                                                .chunk_name = "controller-light-test"},
                                               issuer, std::nullopt, context, &snapshot, &samples);
    if (!invoked)
        UNSCOPED_INFO(invoked.error().message);
    REQUIRE(invoked);
    CHECK_FALSE(invoked.value().batch);
    const auto& light = context->samples().at(node.occurrence).light;
    CHECK(light.intensity == -2.f);
    CHECK(light.range == 8.f);
    CHECK(light.enabled == false);
    CHECK(light.color == Color{1, 0, 0});
    context->clear_light_samples();
    CHECK(context->samples().empty());
    context->retire();
    CHECK(context->samples().empty());
}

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

TEST_CASE("runtime publication carries authoritative non-global prediction condition facts")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        auto& slice = document["flowPrediction"]["slices"][0];
        slice["condition"] = jsoncons::json::object({
            {"kind", "trait-presence"},
            {"owner", jsoncons::json::object(
                          {{"kind", "interactable"},
                           {"interactable", jsoncons::json::object(
                                                {{"kind", "interactable"}, {"id", "wallet"}})}})},
            {"trait", jsoncons::json::object({{"kind", "trait"}, {"id", "currency"}})},
            {"present", true},
        });
        // This resident-only Condition is structurally valid prediction metadata but is unrelated
        // to the active Scene root. Prediction Context construction must not scan the whole index
        // and publish its authoritative value merely because some other Flow could need it later.
        auto& resident =
            document["flowPrediction"]["slices"][document["flowPrediction"]["slices"].size() - 1];
        REQUIRE(resident["point"]["kind"] == "verb-default");
        resident["condition"] = jsoncons::json::object({
            {"kind", "global-property-comparison"},
            {"property", jsoncons::json::object({{"kind", "property"}, {"id", "ratio"}})},
            {"operator", "greater"},
            {"value", 0.0},
        });
    });

    auto initial = fixture.session->publish_initial_state();
    REQUIRE(initial.diagnostics.empty());
    REQUIRE(initial.publication);
    const auto& facts = initial.publication->prediction_context.condition_facts;
    const auto found = std::ranges::find_if(facts, [](const auto& fact) {
        const auto* trait = std::get_if<core::TraitPresenceCondition>(&fact.condition.value);
        return trait != nullptr && trait->trait == make_id<core::TraitIdTag>("currency");
    });
    REQUIRE(found != facts.end());
    CHECK(found->value);

    const auto& globals = initial.publication->prediction_context.global_properties;
    CHECK(std::ranges::any_of(globals, [](const auto& property) {
        return property.property == make_id<core::PropertyIdTag>("count");
    }));
    CHECK_FALSE(std::ranges::any_of(globals, [](const auto& property) {
        return property.property == make_id<core::PropertyIdTag>("ratio");
    }));
}

TEST_CASE("prediction requirements change when the active Scene advances past a frontier")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        document["entrypoint"] = jsoncons::json::object(
            {{"kind", "scene"},
             {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})}});
        document["flowPrediction"]["slices"][0]["condition"] = jsoncons::json::object(
            {{"kind", "global-property-comparison"},
             {"property", jsoncons::json::object({{"kind", "property"}, {"id", "count"}})},
             {"operator", "greater-equal"},
             {"value", 0}});
        document["flowPrediction"]["slices"][2]["condition"] = jsoncons::json::object(
            {{"kind", "global-property-comparison"},
             {"property", jsoncons::json::object({{"kind", "property"}, {"id", "ratio"}})},
             {"operator", "greater-equal"},
             {"value", 0.0}});
    });
    auto initial = fixture.session->publish_initial_state();
    REQUIRE(initial.diagnostics.empty());
    REQUIRE(initial.publication);
    const auto count = make_id<core::PropertyIdTag>("count");
    const auto ratio = make_id<core::PropertyIdTag>("ratio");
    CHECK(std::ranges::any_of(initial.publication->prediction_context.global_properties,
                              [&](const auto& property) { return property.property == count; }));
    auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    const auto& properties = started.publication->prediction_context.global_properties;
    CHECK_FALSE(std::ranges::any_of(
        properties, [&](const auto& property) { return property.property == count; }));
    CHECK(std::ranges::any_of(properties,
                              [&](const auto& property) { return property.property == ratio; }));
}

TEST_CASE("prediction requirements retain fresh global and Condition values across clock ticks")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        document["entrypoint"] = jsoncons::json::object(
            {{"kind", "scene"},
             {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})}});
        document["flowPrediction"]["slices"][2]["condition"] = jsoncons::json::object(
            {{"kind", "all"},
             {"conditions",
              jsoncons::json::array(
                  {jsoncons::json::object(
                       {{"kind", "global-property-comparison"},
                        {"property",
                         jsoncons::json::object({{"kind", "property"}, {"id", "count"}})},
                        {"operator", "greater-equal"},
                        {"value", 0}}),
                   jsoncons::json::object(
                       {{"kind", "property-comparison"},
                        {"owner",
                         jsoncons::json::object(
                             {{"kind", "interactable"},
                              {"interactable", jsoncons::json::object(
                                                   {{"kind", "interactable"}, {"id", "key"}})}})},
                        {"propertyId", "enabled"},
                        {"operator", "truthy"}})})}});
    });
    const auto count = make_id<core::PropertyIdTag>("count");
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    const auto enabled = make_id<core::PropertyIdTag>("enabled");
    const auto check_values = [&](const runtime::RuntimeDispatchResult& result,
                                  std::int64_t expected_count, bool expected_enabled) {
        REQUIRE(result.diagnostics.empty());
        REQUIRE(result.publication);
        const auto& context = result.publication->prediction_context;
        const auto property = std::ranges::find(context.global_properties, count,
                                                &runtime::FlowPredictionGlobalProperty::property);
        REQUIRE(property != context.global_properties.end());
        CHECK(property->value == core::RuntimeValue{expected_count});
        REQUIRE(context.condition_facts.size() == 1);
        CHECK(context.condition_facts.front().value == expected_enabled);
    };
    const auto initial = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(initial.publication);
    REQUIRE(initial.publication->active_scene);
    REQUIRE(fixture.session->gateway().set_global_property(count, std::int64_t{7}));
    check_values(fixture.session->dispatch(core::RuntimeInputMessage{
                     core::AdvanceTimeInput{std::chrono::milliseconds{16}}}),
                 7, true);
    REQUIRE(fixture.session->gateway().set_global_property(count, std::int64_t{9}));
    REQUIRE(fixture.session->gateway().set_property(key, enabled, false));
    check_values(fixture.session->dispatch(core::RuntimeInputMessage{
                     core::AdvanceTimeInput{std::chrono::milliseconds{16}}}),
                 9, false);
}

core::Result<void, ScriptError> execute_session_lua(TypedRuntimeSession& session,
                                                    ScriptRuntime& runtime, std::string source,
                                                    std::string chunk_name)
{
    runtime::RuntimeCapabilityIssuer issuer(session.gateway(), session.gateway().generation());
    auto capabilities = issuer.issue(runtime::RuntimeCapabilityProfile::GameplayScript);
    REQUIRE(capabilities.has_value());
    auto invoked = runtime.invoke(
        runtime::ScriptInvocationRequest{.source = std::move(source),
                                         .chunk_name = std::move(chunk_name),
                                         .owner = std::nullopt,
                                         .invocation = std::nullopt,
                                         .source_context =
                                             session.gateway().current_source_context(),
                                         .result_kind = runtime::ScriptInvocationResultKind::None},
        *capabilities);
    if (!invoked)
        return core::Result<void, ScriptError>::failure(invoked.error());
    if (!std::holds_alternative<runtime::ScriptInvocationCompleted>(*invoked.value_if())) {
        return core::Result<void, ScriptError>::failure(
            ScriptError{.code = ScriptErrorCode::YieldForbidden,
                        .message = "Immediate test script unexpectedly suspended",
                        .chunk = "session-test",
                        .traceback = {}});
    }
    return core::Result<void, ScriptError>::success();
}

core::Result<void, ScriptError> execute_session_lua(Fixture& fixture, std::string source,
                                                    std::string chunk_name)
{
    return execute_session_lua(*fixture.session, fixture.runtime, std::move(source),
                               std::move(chunk_name));
}

core::Result<void, ScriptError>
execute_session_lua_with_profile(Fixture& fixture, std::string source, std::string chunk_name,
                                 runtime::RuntimeCapabilityProfile profile)
{
    runtime::RuntimeCapabilityIssuer issuer(fixture.session->gateway(),
                                            fixture.session->gateway().generation());
    auto capabilities = issuer.issue(profile);
    REQUIRE(capabilities.has_value());
    auto invoked = fixture.runtime.invoke(
        runtime::ScriptInvocationRequest{.source = std::move(source),
                                         .chunk_name = std::move(chunk_name),
                                         .owner = std::nullopt,
                                         .invocation = std::nullopt,
                                         .source_context =
                                             fixture.session->gateway().current_source_context(),
                                         .result_kind = runtime::ScriptInvocationResultKind::None},
        *capabilities);
    if (!invoked)
        return core::Result<void, ScriptError>::failure(invoked.error());
    if (!std::holds_alternative<runtime::ScriptInvocationCompleted>(*invoked.value_if())) {
        return core::Result<void, ScriptError>::failure(
            ScriptError{.code = ScriptErrorCode::YieldForbidden,
                        .message = "Layout event test script unexpectedly suspended",
                        .chunk = "layout-event-test",
                        .traceback = {}});
    }
    return core::Result<void, ScriptError>::success();
}

} // namespace

TEST_CASE("gameplay Lua cursor commands are immediate validated transient presentation intent")
{
    Fixture fixture;

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.cursor.set('pointer'); assert(ok and err == nil)",
        "typed-cursor-set"));
    REQUIRE(fixture.presentation.cursor_name);
    CHECK(*fixture.presentation.cursor_name == "pointer");
    CHECK(fixture.presentation.cursor_set_calls == 1);

    REQUIRE(
        execute_session_lua(fixture,
                            "local ok, err = noveltea.presentation.cursor.set_image('image-main'); "
                            "assert(ok and err == nil)",
                            "typed-cursor-image"));
    REQUIRE(fixture.presentation.cursor_asset);
    CHECK(fixture.presentation.cursor_asset->text() == "image-main");
    REQUIRE(fixture.presentation.cursor_hotspot_x);
    REQUIRE(fixture.presentation.cursor_hotspot_y);
    CHECK(*fixture.presentation.cursor_hotspot_x == 960);
    CHECK(*fixture.presentation.cursor_hotspot_y == 540);
    CHECK(fixture.presentation.cursor_set_calls == 2);

    REQUIRE(
        execute_session_lua(fixture,
                            "local ok, err = noveltea.presentation.cursor.set_image('image-main', "
                            "{hotspot_x=12, hotspot_y=34}); assert(ok and err == nil)",
                            "typed-cursor-hotspot"));
    CHECK(*fixture.presentation.cursor_hotspot_x == 12);
    CHECK(*fixture.presentation.cursor_hotspot_y == 34);
    CHECK(fixture.presentation.cursor_set_calls == 3);

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.cursor.set('auto'); assert(not ok and err ~= nil)",
        "typed-cursor-invalid-name"));
    REQUIRE(fixture.presentation.cursor_asset);
    CHECK(fixture.presentation.cursor_asset->text() == "image-main");
    CHECK(fixture.presentation.cursor_set_calls == 3);

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.cursor.set_image('audio-voice'); "
        "assert(not ok and err ~= nil)",
        "typed-cursor-invalid-asset"));
    REQUIRE(
        execute_session_lua(fixture,
                            "local ok, err = noveltea.presentation.cursor.set_image('image-main', "
                            "{hotspot_x=1920, hotspot_y=0}); assert(not ok and err ~= nil)",
                            "typed-cursor-invalid-hotspot"));
    CHECK(fixture.presentation.cursor_set_calls == 3);
    REQUIRE(fixture.presentation.cursor_asset);
    CHECK(fixture.presentation.cursor_asset->text() == "image-main");

    REQUIRE(execute_session_lua(
        fixture, "local ok, err = noveltea.presentation.cursor.hide(); assert(ok and err == nil)",
        "typed-cursor-hide"));
    REQUIRE(fixture.presentation.cursor_name);
    CHECK(*fixture.presentation.cursor_name == "none");
    CHECK(fixture.presentation.cursor_set_calls == 4);

    REQUIRE(execute_session_lua(
        fixture, "local ok, err = noveltea.presentation.cursor.clear(); assert(ok and err == nil)",
        "typed-cursor-clear"));
    CHECK_FALSE(fixture.presentation.cursor_name);
    CHECK_FALSE(fixture.presentation.cursor_asset);
    CHECK(fixture.presentation.cursor_clear_calls == 1);

    REQUIRE(execute_session_lua_with_profile(
        fixture,
        "local cursor = noveltea.presentation.cursor; "
        "local ok, err = cursor.set('wait'); assert(ok and err == nil); "
        "ok, err = cursor.set_image('image-main', {hotspot_x=5, hotspot_y=6}); "
        "assert(ok and err == nil); "
        "ok, err = cursor.hide(); assert(ok and err == nil); "
        "ok, err = cursor.clear(); assert(ok and err == nil)",
        "typed-shell-layout-cursor", runtime::RuntimeCapabilityProfile::ShellLayoutEvent));
    CHECK(fixture.presentation.cursor_set_calls == 7);
    CHECK(fixture.presentation.cursor_clear_calls == 2);
    CHECK_FALSE(fixture.presentation.cursor_name);
    CHECK_FALSE(fixture.presentation.cursor_asset);
}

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
        std::get_if<core::LoadRuntimeInput>(&*failed_load_request.session_replacement_request);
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
        std::get_if<core::LoadRuntimeInput>(&*load_request.session_replacement_request);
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
    CHECK(std::holds_alternative<core::ResetRuntimeInput>(
        *reset_request.session_replacement_request));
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
    CHECK(std::holds_alternative<core::ResetRuntimeInput>(
        *reset_request.session_replacement_request));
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

TEST_CASE("typed runtime session starts a representative Room session")
{
    Fixture fixture("minimal.json");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    CHECK(started.disposition == runtime::RuntimeInputDisposition::Handled);
    const auto& view = published_view(started);
    REQUIRE(view.room);
    CHECK(view.room->room.text() == "start");
}

TEST_CASE("Room descriptions are transient ActiveText messages for each Room visit")
{
    Fixture fixture("minimal.json");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.publication);
    REQUIRE(started.publication->gameplay_ui.room);
    CHECK(started.publication->gameplay_ui.room->description == "Minimal room.");
    CHECK(started.publication->gameplay_ui.can_continue);

    auto dismissed = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(dismissed.disposition == runtime::RuntimeInputDisposition::Handled);
    REQUIRE(dismissed.publication);
    REQUIRE(dismissed.publication->gameplay_ui.room);
    CHECK(dismissed.publication->gameplay_ui.room->description.empty());
    CHECK_FALSE(dismissed.publication->gameplay_ui.can_continue);

    auto redundant = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(redundant.disposition == runtime::RuntimeInputDisposition::Unhandled);
    CHECK_FALSE(redundant.publication);
}

TEST_CASE("typed Room navigation input commits the default Cut transition")
{
    Fixture fixture("comprehensive.json");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->gameplay_ui.room);
    CHECK(started.publication->gameplay_ui.room->room == make_id<core::RoomIdTag>("start"));
    REQUIRE(started.publication->prediction_context.current_room);
    CHECK(*started.publication->prediction_context.current_room ==
          make_id<core::RoomIdTag>("start"));
    REQUIRE(started.publication->resident_room_prediction);
    CHECK(std::ranges::find(started.publication->resident_room_prediction->layouts,
                            make_id<core::LayoutIdTag>("hud-assets")) !=
          started.publication->resident_room_prediction->layouts.end());
    const auto prospective = std::ranges::find_if(
        started.publication->prediction_context.prospective_room_entries, [](const auto& root) {
            return root.source_room == make_id<core::RoomIdTag>("start") &&
                   root.target_room == make_id<core::RoomIdTag>("hall");
        });
    REQUIRE(prospective != started.publication->prediction_context.prospective_room_entries.end());
    REQUIRE(prospective->source_exit);
    CHECK(*prospective->source_exit == make_id<core::RoomExitIdTag>("north-exit"));
    REQUIRE(prospective->source_can_leave);
    REQUIRE(prospective->exit_condition);
    REQUIRE(prospective->target_can_enter);

    auto navigated = fixture.session->dispatch(core::RuntimeInputMessage{
        core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit")}});
    REQUIRE(navigated.diagnostics.empty());
    CHECK(navigated.disposition == runtime::RuntimeInputDisposition::Handled);
    REQUIRE(navigated.publication);
    REQUIRE(navigated.publication->gameplay_ui.room);
    CHECK(navigated.publication->gameplay_ui.room->room == make_id<core::RoomIdTag>("hall"));
    REQUIRE(navigated.publication->prediction_context.current_room);
    CHECK(*navigated.publication->prediction_context.current_room ==
          make_id<core::RoomIdTag>("hall"));
    CHECK_FALSE(navigated.publication->prediction_context.active_room_transition);
    REQUIRE(navigated.publication->resident_room_prediction);
    CHECK(navigated.publication->resident_room_prediction->room ==
          make_id<core::RoomIdTag>("hall"));
    CHECK(std::ranges::count_if(navigated.publication->prediction_context.prospective_room_entries,
                                [](const auto& root) {
                                    return root.source_room == make_id<core::RoomIdTag>("hall") &&
                                           root.target_room == make_id<core::RoomIdTag>("start");
                                }) == 1);
    CHECK(navigated.publication->presentation.current_room == make_id<core::RoomIdTag>("hall"));
    CHECK(fixture.presentation.presentation_operations.empty());
}

TEST_CASE("Room navigation dismisses an open contextual Verb Menu before composing the destination")
{
    Fixture fixture("comprehensive.json");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);

    const core::compiled::InteractionSubject key = core::compiled::InteractableInteractionSubject{
        make_id<core::InteractableInstanceIdTag>("key")};
    auto opened = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::OpenVerbMenuInput{
                              key, core::TriggerContext{.pointer = core::TriggerPoint{0.5, 0.5}}}});
    REQUIRE(opened.diagnostics.empty());
    REQUIRE(opened.publication);
    REQUIRE(opened.publication->gameplay_ui.verb_menu_open);

    auto navigated = fixture.session->dispatch(core::RuntimeInputMessage{
        core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit")}});
    REQUIRE(navigated.diagnostics.empty());
    REQUIRE(navigated.publication);
    REQUIRE(navigated.publication->gameplay_ui.room);
    CHECK(navigated.publication->gameplay_ui.room->room == make_id<core::RoomIdTag>("hall"));
    CHECK_FALSE(navigated.publication->gameplay_ui.verb_menu_open);
    CHECK(navigated.publication->gameplay_ui.selected_subjects.empty());
    CHECK(std::none_of(fixture.session->presentation_state().mounted_layouts().begin(),
                       fixture.session->presentation_state().mounted_layouts().end(),
                       [](const auto& mounted) {
                           const auto* key = std::get_if<core::ScopedLayoutMountKey>(&mounted.key);
                           return key != nullptr && key->instance.text() == "verb-menu-ui";
                       }));

    auto returned = fixture.session->dispatch(core::RuntimeInputMessage{
        core::NavigateRoomInput{make_id<core::RoomExitIdTag>("south-exit")}});
    REQUIRE(returned.diagnostics.empty());
    REQUIRE(returned.publication);
    REQUIRE(returned.publication->gameplay_ui.room);
    CHECK(returned.publication->gameplay_ui.room->room == make_id<core::RoomIdTag>("start"));
}

TEST_CASE("failed Room recomposition republishes diagnostics with the prior complete target")
{
    auto document = load_document("minimal.json");
    document["properties"] =
        jsoncons::json::array({jsoncons::json::object({{"id", "flag"},
                                                       {"label", "Flag"},
                                                       {"description", ""},
                                                       {"type", "boolean"},
                                                       {"nullable", false},
                                                       {"defaultValue", false},
                                                       {"enumValues", jsoncons::json::array()},
                                                       {"scope", "global"}})});
    document["definitions"]["rooms"][0]["description"] = jsoncons::json::object(
        {{"markup", "plain"},
         {"source", jsoncons::json::object(
                        {{"kind", "lua-expression"}, {"source", "return room_description()"}})}});
    auto project = decode_document(std::move(document), "room-recomposition-failure.json");
    test_support::MemoryScriptSource sources;
    sources.add("project:/scripts/bootstrap.lua", "return {}\n");
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.execute("function room_description() return 'Stable room.' end",
                            "room-recomposition-stable"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.publication);
    REQUIRE(started.publication->gameplay_ui.room);
    CHECK(started.publication->gameplay_ui.room->description == "Stable room.");
    const auto previous = *started.publication;

    REQUIRE(scripts.execute("function room_description() error('composition failed') end",
                            "room-recomposition-failure"));
    auto failed = session->dispatch(core::RuntimeInputMessage{
        core::SetVariableDebugInput{make_id<core::PropertyIdTag>("flag"), true}});
    REQUIRE(failed.publication);
    CHECK(failed.disposition == runtime::RuntimeInputDisposition::Handled);
    CHECK(failed.publication->revision.number() == previous.revision.number() + 1);
    CHECK(failed.publication->gameplay_ui.mode == previous.gameplay_ui.mode);
    CHECK(failed.publication->gameplay_ui.gameplay_paused == previous.gameplay_ui.gameplay_paused);
    CHECK(failed.publication->gameplay_ui.can_continue == previous.gameplay_ui.can_continue);
    REQUIRE(failed.publication->gameplay_ui.room);
    REQUIRE(previous.gameplay_ui.room);
    CHECK(failed.publication->gameplay_ui.room->room == previous.gameplay_ui.room->room);
    CHECK(failed.publication->gameplay_ui.room->visits == previous.gameplay_ui.room->visits);
    CHECK(failed.publication->gameplay_ui.room->description ==
          previous.gameplay_ui.room->description);
    CHECK(failed.publication->presentation == previous.presentation);
    const auto diagnostic = std::find_if(
        failed.publication->observations.values.begin(),
        failed.publication->observations.values.end(), [](const auto& observation) {
            return std::holds_alternative<core::RoomPresentationDiagnosticObservation>(observation);
        });
    REQUIRE(diagnostic != failed.publication->observations.values.end());
    const auto& room_diagnostic =
        std::get<core::RoomPresentationDiagnosticObservation>(*diagnostic);
    CHECK(room_diagnostic.room == make_id<core::RoomIdTag>("start"));
    REQUIRE_FALSE(room_diagnostic.diagnostics.empty());
}

TEST_CASE("typed runtime session captures only at settled dirty transaction boundaries")
{
    Fixture fixture("minimal.json");
    REQUIRE(fixture.session->checkpoint_service().latest_checkpoint());
    const auto creation = *fixture.session->checkpoint_service().latest_checkpoint();
    CHECK(creation.revision.number() == 1);

    auto started =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.disposition == runtime::RuntimeInputDisposition::Handled);
    REQUIRE(fixture.session->checkpoint_service().latest_checkpoint());
    const auto initial = *fixture.session->checkpoint_service().latest_checkpoint();
    CHECK(initial.revision.number() >= creation.revision.number());

    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().latest_checkpoint()->revision == initial.revision);
    const auto idle_readiness = fixture.session->checkpoint_service().readiness().revision;
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().readiness().revision == idle_readiness);

    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::AdvanceTimeInput{
                                                   std::chrono::milliseconds{500}}})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().latest_checkpoint()->revision == initial.revision);
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::AdvanceTimeInput{
                                                   std::chrono::milliseconds{500}}})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().latest_checkpoint()->revision.number() ==
          initial.revision.number() + 1);
    CHECK(fixture.session->checkpoint_service().generations().time_generation == 2);
    CHECK(fixture.session->checkpoint_service().generations().captured_time_generation == 2);
}

TEST_CASE("runtime checkpoint settlement consumes coordinator-owned presentation status")
{
    Fixture fixture("minimal.json");
    const auto operation = core::PresentationOperationId::from_number(44);
    core::PresentationCheckpointStatus status{
        core::CheckpointStatusRevision::from_number(2),
        {{core::CheckpointBarrierId::from_number(1),
          core::PresentationCheckpointBarrierSource{operation},
          core::CheckpointBarrierKind::PresentationCausalOperation}}};
    fixture.presentation.status = status;

    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    CHECK_FALSE(fixture.session->checkpoint_service().readiness().can_capture());

    fixture.presentation.status.active_barriers.clear();
    fixture.presentation.status.revision = core::CheckpointStatusRevision::from_number(3);
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().readiness().can_capture());
}

TEST_CASE("internal runtime commands settle before checkpoint evaluation")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}})
                .diagnostics.empty());
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto use = make_id<core::VerbIdTag>("use");
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    auto invoked = dispatch_settled(*fixture.session,
                                    core::RuntimeInputMessage{core::InvokeInteractionInput{
                                        use,
                                        {{make_id<core::VerbSlotIdTag>("target"),
                                          core::compiled::InteractableInteractionSubject{key}}}}});
    REQUIRE(invoked.disposition == runtime::RuntimeInputDisposition::Handled);
    CHECK(fixture.session->pending_command_count() == 0);
    const auto location = fixture.session->gateway().interactable_location(key);
    REQUIRE(location);
    CHECK(std::holds_alternative<core::compiled::InventoryLocation>(location.value()));
    const auto& issues = fixture.session->checkpoint_service().readiness().issues;
    CHECK(std::none_of(issues.begin(), issues.end(), [](const auto& issue) {
        return issue.reason == core::CheckpointReadinessReason::RuntimeQueueUnsettled;
    }));
}

TEST_CASE(
    "runtime publication retains suspended Interaction continuation while awaited Dialogue runs")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());

    const auto unlock = make_id<core::VerbIdTag>("unlock");
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    auto invoked = dispatch_settled(*fixture.session,
                                    core::RuntimeInputMessage{core::InvokeInteractionInput{
                                        unlock,
                                        {{make_id<core::VerbSlotIdTag>("target"),
                                          core::compiled::InteractableInteractionSubject{key}}}}});
    REQUIRE(invoked.diagnostics.empty());
    REQUIRE(invoked.publication);
    REQUIRE(invoked.publication->active_dialogue);
    CHECK(invoked.publication->active_dialogue->dialogue == make_id<core::DialogueIdTag>("intro"));

    const auto& suspended = invoked.publication->prediction_context.suspended_interactions;
    REQUIRE(suspended.size() == 1);
    const auto* rule = std::get_if<core::InteractionRuleProgramRef>(&suspended.front().program);
    REQUIRE(rule != nullptr);
    CHECK(rule->interaction == make_id<core::InteractionIdTag>("actions"));
    CHECK(rule->rule == make_id<core::InteractionRuleIdTag>("placement-context"));
    CHECK_FALSE(suspended.front().position.next_instruction.has_value());
    CHECK_FALSE(suspended.front().position.awaiting_completion);
}

TEST_CASE("runtime publication retains suspended Room transition continuation while awaited "
          "Dialogue runs")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        for (auto& room : document["definitions"]["rooms"].array_range()) {
            if (room["id"] != "hall")
                continue;
            room["lifecycle"]["afterEnter"] = jsoncons::json::array(
                {jsoncons::json::object({{"id", "after-enter-dialogue"},
                                         {"kind", "call-dialogue"},
                                         {"dialogue", jsoncons::json::object({{"kind", "dialogue"},
                                                                              {"id", "intro"}})}}),
                 jsoncons::json::object(
                     {{"id", "after-dialogue-count"},
                      {"kind", "set-global-property"},
                      {"property", jsoncons::json::object({{"kind", "property"}, {"id", "count"}})},
                      {"value", 11}})});
        }
    });
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());

    auto navigated =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::NavigateRoomInput{
                                               make_id<core::RoomExitIdTag>("north-exit")}});
    REQUIRE(navigated.diagnostics.empty());
    REQUIRE(navigated.publication);
    REQUIRE(navigated.publication->active_dialogue);
    CHECK(navigated.publication->active_dialogue->dialogue ==
          make_id<core::DialogueIdTag>("intro"));

    const auto& suspended = navigated.publication->prediction_context.suspended_room_transitions;
    REQUIRE(suspended.size() == 1);
    const auto& transition = suspended.front();
    REQUIRE(transition.source_room);
    CHECK(*transition.source_room == make_id<core::RoomIdTag>("start"));
    CHECK(transition.target_room == make_id<core::RoomIdTag>("hall"));
    REQUIRE(transition.source_exit);
    CHECK(*transition.source_exit == make_id<core::RoomExitIdTag>("north-exit"));
    CHECK(transition.stage == core::RoomTransitionStage::AfterEnter);
    REQUIRE(transition.command_id);
    CHECK(transition.command_id->text() == "after-dialogue-count");
    CHECK_FALSE(transition.awaiting_completion);
    REQUIRE(navigated.publication->resident_room_prediction);
    CHECK(navigated.publication->resident_room_prediction->room ==
          make_id<core::RoomIdTag>("hall"));
    CHECK(std::ranges::any_of(navigated.publication->prediction_context.prospective_room_entries,
                              [](const auto& root) {
                                  return root.source_room == make_id<core::RoomIdTag>("hall") &&
                                         root.target_room == make_id<core::RoomIdTag>("start");
                              }));
}

TEST_CASE("active Interaction prediction scopes authoritative slot-bound Condition facts")
{
    const jsoncons::json slot_condition = jsoncons::json::object(
        {{"kind", "property-comparison"},
         {"owner", jsoncons::json::object({{"kind", "interaction-slot"}, {"slotId", "target"}})},
         {"propertyId", "enabled"},
         {"operator", "truthy"}});
    Fixture fixture("interaction-program.json", {}, [&](jsoncons::json& document) {
        for (auto& interaction : document["definitions"]["interactions"].array_range()) {
            if (interaction["id"] != "actions")
                continue;
            for (auto& rule : interaction["rules"].array_range()) {
                if (rule["id"] != "placement-context")
                    continue;
                rule["program"]["instructions"] = jsoncons::json::array(
                    {jsoncons::json::object(
                         {{"id", "wait"},
                          {"kind", "run-lua"},
                          {"source", "local ok, err = audio.play_and_wait('audio-voice', 'voice'); "
                                     "assert(ok and err == nil)"}}),
                     jsoncons::json::object({{"id", "slot-branch"},
                                             {"kind", "if"},
                                             {"condition", slot_condition},
                                             {"then", jsoncons::json::array()},
                                             {"else", jsoncons::json::array()}})});
            }
        }
        for (auto& slice : document["flowPrediction"]["slices"].array_range()) {
            const auto& point = slice["point"];
            if (point["kind"] != "interaction-rule" || point["ruleId"] != "placement-context")
                continue;
            slice["program"] = jsoncons::json::array(
                {jsoncons::json::object({{"commandId", "wait"}, {"kind", "opaque"}}),
                 jsoncons::json::object({{"commandId", "slot-branch"},
                                         {"kind", "if"},
                                         {"condition", slot_condition},
                                         {"thenCommands", jsoncons::json::array()},
                                         {"elseCommands", jsoncons::json::array()}})});
        }
    });
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());

    const auto unlock = make_id<core::VerbIdTag>("unlock");
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    auto invoked = fixture.session->dispatch(core::RuntimeInputMessage{
        core::InvokeInteractionInput{unlock,
                                     {{make_id<core::VerbSlotIdTag>("target"),
                                       core::compiled::InteractableInteractionSubject{key}}}}});
    REQUIRE(invoked.diagnostics.empty());
    REQUIRE(invoked.publication);
    REQUIRE(invoked.publication->prediction_context.active_interaction);
    const auto& root = *invoked.publication->prediction_context.active_interaction;
    CHECK(root.position.awaiting_completion);
    REQUIRE(root.position.next_instruction);
    CHECK(root.position.next_instruction->text() == "wait");
    REQUIRE(root.condition_facts.size() == 1);
    CHECK(root.condition_facts.front().value);
    CHECK(invoked.publication->prediction_context.condition_facts.empty());

    const auto projection = runtime::FlowPredictor(fixture.project)
                                .predict(root, invoked.publication->prediction_context);
    CHECK(projection.context_requirements.condition_facts.empty());

    auto ticked = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{16}}});
    REQUIRE(ticked.diagnostics.empty());
    REQUIRE(ticked.publication);
    REQUIRE(ticked.publication->prediction_context.active_interaction);
    CHECK(*ticked.publication->prediction_context.active_interaction == root);
    REQUIRE(fixture.session->gateway().set_property(key, make_id<core::PropertyIdTag>("enabled"),
                                                    false));
    auto changed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{16}}});
    REQUIRE(changed.diagnostics.empty());
    REQUIRE(changed.publication);
    REQUIRE(changed.publication->prediction_context.active_interaction);
    const auto& changed_root = *changed.publication->prediction_context.active_interaction;
    CHECK(changed_root.position == root.position);
    REQUIRE(changed_root.condition_facts.size() == 1);
    CHECK_FALSE(changed_root.condition_facts.front().value);
    CHECK(changed.publication->prediction_context.condition_facts.empty());
}

TEST_CASE("semantic Verb menu publication never auto-selects a primary Offer")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    const core::compiled::InteractionSubject subject =
        core::compiled::InteractableInteractionSubject{key};

    auto opened = dispatch_settled(*fixture.session,
                                   core::RuntimeInputMessage{core::OpenVerbMenuInput{subject}});
    REQUIRE(opened.diagnostics.empty());
    REQUIRE(opened.publication);
    const auto& view = opened.publication->gameplay_ui;
    CHECK(view.verb_menu_open);
    REQUIRE(view.selected_subjects == std::vector<core::compiled::InteractionSubject>{subject});
    const auto use =
        std::find_if(view.verb_offers.begin(), view.verb_offers.end(), [](const auto& offer) {
            return offer.verb == make_id<core::VerbIdTag>("use");
        });
    REQUIRE(use != view.verb_offers.end());
    CHECK(use->primary);
    CHECK(view.mode == "room");
    const auto location = fixture.session->gateway().interactable_location(key);
    REQUIRE(location);
    CHECK(std::holds_alternative<core::compiled::RoomLocation>(location.value()));
}

TEST_CASE("contextual Verb Menu dismisses when its semantic target becomes unavailable")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    const core::compiled::InteractionSubject subject =
        core::compiled::InteractableInteractionSubject{key};

    auto opened = dispatch_settled(
        *fixture.session,
        core::RuntimeInputMessage{core::OpenVerbMenuInput{
            subject, core::TriggerContext{.pointer = core::TriggerPoint{0.5, 0.5}}}});
    REQUIRE(opened.diagnostics.empty());
    REQUIRE(opened.publication);
    REQUIRE(opened.publication->gameplay_ui.verb_menu_open);

    REQUIRE(fixture.session->gateway().request_interactable_state(key, std::nullopt, std::nullopt,
                                                                  false));
    auto invalidated =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::AdvanceTimeInput{}});
    REQUIRE(invalidated.diagnostics.empty());
    REQUIRE(invalidated.publication);
    CHECK_FALSE(invalidated.publication->gameplay_ui.verb_menu_open);
    CHECK(invalidated.publication->gameplay_ui.selected_subjects.empty());
    CHECK(std::none_of(fixture.session->presentation_state().mounted_layouts().begin(),
                       fixture.session->presentation_state().mounted_layouts().end(),
                       [](const auto& mounted) {
                           const auto* key = std::get_if<core::ScopedLayoutMountKey>(&mounted.key);
                           return key != nullptr && key->instance.text() == "verb-menu-ui";
                       }));
}

TEST_CASE("Primary Activate executes the unique primary Verb Offer")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    const core::compiled::InteractionSubject subject =
        core::compiled::InteractableInteractionSubject{key};

    auto activated = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::PrimaryActivateInput{subject}});
    REQUIRE(activated.diagnostics.empty());
    const auto location = fixture.session->gateway().interactable_location(key);
    REQUIRE(location);
    CHECK(std::holds_alternative<core::compiled::InventoryLocation>(location.value()));
    REQUIRE(activated.publication);
    CHECK_FALSE(activated.publication->gameplay_ui.verb_menu_open);
}

TEST_CASE("Distant approach uses the ordinary Exit guard", "[reachability]")
{
    Fixture fixture("interaction-program.json", {}, [](auto& document) {
        for (auto& room : document["definitions"]["rooms"].array_range())
            if (room["id"] == "start") {
                room["reachability"] = noveltea::core::json_access::parse(R"([
                    {"match":{"subject":{"kind":"interactable","interactable":{"kind":"interactable","id":"key"}}},
                     "mode":"distant","approachExit":"north-exit"}
                ])")
                                           .value();
                room["exits"][0]["condition"] = jsoncons::json::object(
                    {{"kind", "not"}, {"condition", jsoncons::json::object({{"kind", "always"}})}});
            }
    });
    auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    const core::compiled::InteractionSubject subject =
        core::compiled::InteractableInteractionSubject{
            make_id<core::InteractableInstanceIdTag>("key")};
    auto activated = dispatch_settled(*fixture.session, core::PrimaryActivateInput{subject});
    REQUIRE(activated.diagnostics.empty());
    REQUIRE(activated.publication);
    REQUIRE(activated.publication->gameplay_ui.room);
    CHECK(activated.publication->gameplay_ui.room->room.text() == "start");
    CHECK_FALSE(activated.publication->gameplay_ui.verb_menu_open);
}

TEST_CASE("Room-qualified Exit input cannot dispatch a sibling Room's Exit", "[reachability]")
{
    Fixture fixture("interaction-program.json");
    auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    auto rejected = dispatch_settled(
        *fixture.session, core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit"),
                                                  make_id<core::RoomIdTag>("hall")});
    REQUIRE_FALSE(rejected.diagnostics.empty());
    REQUIRE(fixture.session->presentation_state().room_visit());
    CHECK(fixture.session->presentation_state().room_visit()->room.text() == "start");
}

TEST_CASE("Continuous Stage claims project sibling presence and gate offscreen relocation",
          "[reachability][spatial]")
{
    bool conflict = false;
    SECTION("distinct claims") {}
    SECTION("conflicting claims") { conflict = true; }
    const auto amend = [&](jsoncons::json& document) {
        document["stages"] = noveltea::core::json_access::parse(R"([
          {"id":"shared","space":"canvas-2d","continuity":"continuous","nodes":[
            {"id":"camera","camera":{"projection":"canvas-2d"}},
            {"id":"near","transform":{"position":[10,10,0]},"bounds":{"x":0,"y":0,"width":192,"height":108}},
            {"id":"far","transform":{"position":[1700,0,0]},"bounds":{"x":0,"y":0,"width":192,"height":108},"painterOrder":1,"motion":{"track":{"kind":"motion-track","id":"offscreen"}}}
          ],"outputs":[{"camera":{"compositionInstances":[],"terminal":["camera"]},
                        "target":{"kind":"viewport"}}]}
        ])")
                                 .value();
        document["roomStageMounts"] = noveltea::core::json_access::parse(R"({
          "start":[{"slotId":"main","stage":{"kind":"stage","id":"shared"},
                    "slotClaims":[{"node":["near"],"placementId":"key-placement","occupants":[{"id":"key","interactable":{"kind":"interactable","id":"key"},"condition":{"kind":"always"},"visible":true}]}]}],
          "hall":[{"slotId":"main","stage":{"kind":"stage","id":"shared"},
                   "slotClaims":[{"node":["far"],"placementId":"coin-placement","occupants":[{"id":"coin","interactable":{"kind":"interactable","id":"coin"},"condition":{"kind":"always"},"visible":true}]}]}],
          "tower":[]
        })")
                                          .value();
        document["motionTracks"] = noveltea::core::json_access::parse(R"([
          {"id":"offscreen","durationMs":1000,"loop":"ping-pong","root":{"type":"keyframes","durationMs":1000,
           "target":"self","property":"position","frames":[{"timeMs":0,"value":[100000,0,0]},{"timeMs":1000,"value":[100000,0,0]}]}}
        ])")
                                       .value();
        if (conflict)
            document["roomStageMounts"]["hall"][0]["slotClaims"][0]["node"][0] = "near";
        for (auto& instance : document["interactableInstances"].array_range())
            if (instance["id"] == "coin")
                instance["location"] = jsoncons::json::object(
                    {{"kind", "room"},
                     {"room", jsoncons::json::object({{"kind", "room"}, {"id", "hall"}})}});
    };
    if (conflict) {
        std::ifstream input(
            std::string(NOVELTEA_SOURCE_DIR) +
            "/editor/src/renderer/test/fixtures/compiled-project-golden/interaction-program.json");
        REQUIRE(input.good());
        auto document = noveltea::core::json_access::parse(input).value();
        amend(document);
        CHECK_FALSE(core::decode_compiled_project(document, "conflicting-slot-claims"));
        return;
    }
    Fixture fixture("interaction-program.json", {}, amend);
    auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto& stages = *started.publication->stages;
    REQUIRE(stages.stages.size() == 1);
    const auto coin = make_id<core::InteractableInstanceIdTag>("coin");
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    CHECK(std::ranges::any_of(stages.semantic_bindings, [&](const auto& entry) {
        const auto* binding = std::get_if<core::StageInteractableBinding>(&entry.second);
        return binding && binding->interactable == coin;
    }));
    const core::compiled::InteractionSubject coin_subject =
        core::compiled::InteractableInteractionSubject{coin};
    auto inaccessible = dispatch_settled(
        *fixture.session,
        core::InvokeInteractionInput{make_id<core::VerbIdTag>("inspect"),
                                     {{make_id<core::VerbSlotIdTag>("target"), coin_subject}}});
    CHECK_FALSE(inaccessible.diagnostics.empty());
    auto visible = fixture.session->gateway().interactable_visibility(key);
    REQUIRE(visible);
    CHECK(visible.value().visible);
    CHECK_FALSE(fixture.session->gateway().move_interactable_offscreen(
        key, make_id<core::RoomIdTag>("hall"), make_id<core::StageMountSlotIdTag>("main"),
        {make_id<core::StageNodeIdTag>("far")}, visible.value().revision));
    auto offscreen = fixture.session->gateway().interactable_visibility(coin);
    REQUIRE(offscreen);
    CHECK_FALSE(offscreen.value().visible);
    REQUIRE(
        execute_session_lua(fixture,
                            "local v, err = noveltea.interactables.canonical_visibility('coin')\n"
                            "assert(v and not v.visible and err == nil)\n"
                            "local ok; ok, err = noveltea.interactables.move_offscreen('coin', "
                            "'start', 'main', {'missing'}, v.revision)\n"
                            "assert(not ok and err)\n"
                            "ok, err = noveltea.interactables.move_offscreen('coin', 'start', "
                            "'main', {'near'}, v.revision)\n"
                            "assert(ok and not err)",
                            "offscreen-move"));
    const auto location = fixture.session->gateway().interactable_location(coin);
    REQUIRE(location);
    CHECK(std::get<core::compiled::RoomLocation>(location.value()).room.text() == "start");
    CHECK_FALSE(fixture.session->gateway().move_interactable_offscreen(
        coin, make_id<core::RoomIdTag>("hall"), make_id<core::StageMountSlotIdTag>("main"),
        {make_id<core::StageNodeIdTag>("far")}, offscreen.value().revision));
    auto moved = dispatch_settled(*fixture.session, core::AdvanceTimeInput{});
    REQUIRE(moved.diagnostics.empty());
    auto after = fixture.session->gateway().interactable_visibility(coin);
    REQUIRE(after);
    CHECK(after.value().visible);
    CHECK(after.value().revision != offscreen.value().revision);
}

TEST_CASE("Continuous Stage cast resolves independently of tracked Location",
          "[reachability][spatial]")
{
    bool condition = true;
    SECTION("Stage cast visible") {}
    SECTION("False Stage cast condition suppresses appearance") { condition = false; }
    Fixture fixture("interaction-program.json", {}, [&](auto& document) {
        document["definitions"]["characters"][0]["initialWorldState"]["location"] =
            jsoncons::json::object(
                {{"kind", "room"},
                 {"room", jsoncons::json::object({{"kind", "room"}, {"id", "tower"}})}});
        document["stages"] = noveltea::core::json_access::parse(R"([
          {"id":"shared","space":"canvas-2d","continuity":"continuous","nodes":[
            {"id":"camera","camera":{"projection":"canvas-2d"}},{"id":"far","bounds":{"x":0,"y":0,"width":192,"height":108}}
          ],"cast":[{"id":"default-hero","node":["far"],
                     "character":{"kind":"character","id":"hero"},"condition":{"kind":"always"}}],
            "outputs":[{"camera":{"compositionInstances":[],"terminal":["camera"]},
                        "target":{"kind":"viewport"}}]}
        ])")
                                 .value();
        document["roomStageMounts"] = noveltea::core::json_access::parse(R"({
          "start":[{"slotId":"main","stage":{"kind":"stage","id":"shared"}}],
          "hall":[{"slotId":"main","stage":{"kind":"stage","id":"shared"},
                   "slotClaims":[{"node":["far"],"placementId":"coin-placement"}]}],
          "tower":[]
        })")
                                          .value();
        if (!condition)
            document["stages"][0]["cast"][0]["condition"] = jsoncons::json::object(
                {{"kind", "not"}, {"condition", jsoncons::json::object({{"kind", "always"}})}});
    });
    auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto& bindings = started.publication->stages->semantic_bindings;
    const auto hero = make_id<core::CharacterIdTag>("hero");
    const auto is_hero = [&](const auto& entry) {
        const auto* actor = std::get_if<core::StageCharacterBinding>(&entry.second);
        return actor && actor->character == hero;
    };
    CHECK(std::ranges::count_if(bindings, is_hero) == (condition ? 1 : 0));
    if (condition) {
        const auto found = std::ranges::find_if(bindings, is_hero);
        REQUIRE(found != bindings.end());
        const auto& actor = std::get<core::StageCharacterBinding>(found->second);
        CHECK_FALSE(actor.placement.has_value());
    }
    auto navigated = dispatch_settled(
        *fixture.session, core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit")});
    REQUIRE(navigated.diagnostics.empty());
    REQUIRE(navigated.publication);
    REQUIRE(navigated.publication->stages);
    REQUIRE(navigated.publication->gameplay_ui.room);
    CHECK(navigated.publication->gameplay_ui.room->room.text() == "hall");
    CHECK(std::ranges::count_if(navigated.publication->stages->semantic_bindings, is_hero) ==
          (condition ? 1 : 0));
}

TEST_CASE("Semantic replay of a Stage Hotspot ignores disposable visual offsets", "[spatial]")
{
    std::vector<core::RuntimeInputMessage> recording;
    std::optional<core::SpatialHitResult> captured_hit;
    std::optional<core::RoomId> destination;
    {
        Fixture fixture("interaction-program.json");
        auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
        REQUIRE(started.diagnostics.empty());
        REQUIRE(started.publication);
        REQUIRE(started.publication->stages);
        REQUIRE_FALSE(fixture.presentation.reconciled_snapshots.empty());
        CHECK(fixture.presentation.reconciled_snapshots.back().stages ==
              started.publication->stages);
        CHECK(started.publication->presentation.stages == started.publication->stages);
        const auto& stages = *started.publication->stages;
        REQUIRE(stages.stages.size() == 1);
        const auto& stage = stages.stages.front();
        const auto node = std::ranges::find_if(stage.nodes, [](const auto& candidate) {
            return candidate.key.address.terminal.size() == 1 &&
                   candidate.key.address.terminal.front().text() == "background";
        });
        REQUIRE(node != stage.nodes.end());
        const auto region = std::ranges::find_if(node->attachments, [](const auto& attachment) {
            const auto* input = std::get_if<core::InputRegion>(&attachment);
            return input && input->id.text() == "north-door";
        });
        REQUIRE(region != node->attachments.end());
        const auto& input = std::get<core::InputRegion>(*region);
        REQUIRE(input.admits_input);
        const auto bounds = std::get<Rect>(input.shape);
        const Vec3 local{bounds.x + bounds.width / 2, bounds.y + bounds.height / 2, 0};
        const core::ReactiveDriver driver{core::ReactiveProperty::Position,
                                          {},
                                          core::LayoutClockDomain::Gameplay,
                                          core::PointerParallax{Vec3{10000, 0, 0}, 10000, 0}};
        core::ReactiveFilterState filter;
        const auto seed = core::reactive_driver_seed(node->key, 0);
        CHECK(std::get<Vec3>(core::step_reactive_driver(driver, filter, Vec3{}, {1, 0}, 0, seed)) ==
              Vec3{});
        const auto driven =
            std::get<Vec3>(core::step_reactive_driver(driver, filter, Vec3{}, {1, 0}, 0.1, seed));
        const core::StageTransformSamples offset{{node->occurrence, {.position = driven}}};
        auto moved = core::evaluate_stage(stage, {}, {}, offset);
        auto neutral = core::evaluate_stage(stage, {}, {}, {});
        REQUIRE(moved);
        REQUIRE(neutral);
        const auto world_for = [&](const auto& evaluated) {
            const auto found = std::ranges::find_if(evaluated.value(), [&](const auto& item) {
                return item.occurrence == node->occurrence;
            });
            REQUIRE(found != evaluated.value().end());
            return found->transform.world;
        };
        const auto displaced = core::transform_point(world_for(moved), local);
        CHECK_FALSE(core::pick_canvas_region(node->occurrence, input, {displaced.x, displaced.y},
                                             world_for(neutral)));
        const auto visually_displaced_hit = core::pick_canvas_region(
            node->occurrence, input, {displaced.x, displaced.y}, world_for(moved));
        REQUIRE(visually_displaced_hit);
        const auto neutral_position = core::transform_point(world_for(neutral), local);
        captured_hit = core::pick_canvas_region(
            node->occurrence, input, {neutral_position.x, neutral_position.y}, world_for(neutral));
        REQUIRE(captured_hit);
        const auto target = core::RoomStageProjection::semantic_hotspot_target(
            stages, started.publication->presentation, *captured_hit);
        REQUIRE(target);
        CHECK(core::RoomStageProjection::semantic_hotspot_target(
                  stages, started.publication->presentation, *visually_displaced_hit) == target);
        REQUIRE(std::holds_alternative<core::compiled::RoomExitRef>(*target));
        recording.emplace_back(
            core::NavigateRoomInput{std::get<core::compiled::RoomExitRef>(*target).exit_id});
        auto navigated = dispatch_settled(*fixture.session, recording.front());
        REQUIRE(navigated.diagnostics.empty());
        REQUIRE(navigated.publication);
        CHECK(navigated.publication->presentation.stages == navigated.publication->stages);
        CHECK(fixture.presentation.reconciled_snapshots.back().stages ==
              navigated.publication->stages);
        REQUIRE(navigated.publication->gameplay_ui.room);
        destination = navigated.publication->gameplay_ui.room->room;
        CHECK(destination->text() == "hall");
        // The captured pointer is invalid after its owning Room is unmounted.
        CHECK_FALSE(core::RoomStageProjection::semantic_hotspot_target(
            *navigated.publication->stages, navigated.publication->presentation, *captured_hit));
    }
    {
        Fixture fixture("interaction-program.json");
        auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
        REQUIRE(started.diagnostics.empty());
        REQUIRE(started.publication);
        REQUIRE(started.publication->stages);
        // Replay carries the typed command, not the disposable pointer or
        // session-local occurrence number.
        REQUIRE(fixture.session->dispatch(core::BeginPlaybackInput{}).diagnostics.empty());
        auto replayed = dispatch_settled(*fixture.session, recording.front());
        REQUIRE(replayed.diagnostics.empty());
        REQUIRE(replayed.publication);
        REQUIRE(replayed.publication->gameplay_ui.room);
        CHECK(replayed.publication->gameplay_ui.room->room == destination);
        REQUIRE(fixture.session->dispatch(core::EndPlaybackInput{}).diagnostics.empty());
    }
}

TEST_CASE("ambiguous primary Verb Offers diagnose and open the ordinary menu")
{
    Fixture fixture("interaction-program.json", {}, [](jsoncons::json& document) {
        auto& verbs = document["definitions"]["verbs"];
        auto inspect = std::find_if(verbs.array_range().begin(), verbs.array_range().end(),
                                    [](const auto& verb) { return verb["id"] == "inspect"; });
        REQUIRE(inspect != verbs.array_range().end());
        (*inspect)["offers"].push_back(jsoncons::json::object(
            {{"id", "inspect-key"},
             {"slotId", "target"},
             {"selectors", jsoncons::json::array({jsoncons::json::object(
                               {{"kind", "exact"},
                                {"subject", jsoncons::json::object(
                                                {{"kind", "interactable"},
                                                 {"interactable",
                                                  jsoncons::json::object({{"kind", "interactable"},
                                                                          {"id", "key"}})}})}})})},
             {"rank", 1},
             {"primary", true}}));
    });
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    const core::compiled::InteractionSubject subject =
        core::compiled::InteractableInteractionSubject{key};

    auto activated = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::PrimaryActivateInput{subject}});
    REQUIRE(activated.diagnostics.empty());
    REQUIRE(activated.publication);
    CHECK(activated.publication->gameplay_ui.verb_menu_open);
    const auto location = fixture.session->gateway().interactable_location(key);
    REQUIRE(location);
    CHECK(std::holds_alternative<core::compiled::RoomLocation>(location.value()));
    const auto ambiguity =
        std::find_if(activated.events.begin(), activated.events.end(), [](const auto& event) {
            const auto* observation = std::get_if<runtime::ObservationEvent>(&event);
            return observation && std::holds_alternative<core::VerbOfferAmbiguityObservation>(
                                      observation->observation);
        });
    REQUIRE(ambiguity != activated.events.end());
    const auto& detail = std::get<core::VerbOfferAmbiguityObservation>(
        std::get<runtime::ObservationEvent>(*ambiguity).observation);
    CHECK(detail.primary_verbs.size() == 2);
}

TEST_CASE(
    "Command Builder publishes watched references rejects stale occurrences and submits atomically")
{
    Fixture fixture("interaction-program.json", {}, [](jsoncons::json& document) {
        for (auto& verb : document["definitions"]["verbs"].array_range()) {
            if (verb["id"] != "combine")
                continue;
            verb["offers"].push_back(jsoncons::json::object(
                {{"id", "combine-key"},
                 {"slotId", "first"},
                 {"selectors", jsoncons::json::array({jsoncons::json::object(
                                   {{"kind", "exact"},
                                    {"subject", jsoncons::json::object(
                                                    {{"kind", "interactable"},
                                                     {"interactable", jsoncons::json::object(
                                                                          {{"kind", "interactable"},
                                                                           {"id", "key"}})}})}})})},
                 {"rank", 0},
                 {"primary", false}}));
        }
        for (auto& interaction : document["definitions"]["interactions"].array_range()) {
            if (interaction["id"] != "actions")
                continue;
            for (auto& rule : interaction["rules"].array_range()) {
                if (rule["id"] == "predicate-context") {
                    rule["slots"][1]["selectors"][0]["subject"]["interactable"]["id"] = "key";
                    rule["program"]["instructions"] = jsoncons::json::array();
                    rule["program"]["outcome"] = "handled";
                }
            }
        }
    });
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());

    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    const core::compiled::InteractionSubject key_subject =
        core::compiled::InteractableInteractionSubject{key};
    REQUIRE(dispatch_settled(
                *fixture.session,
                core::RuntimeInputMessage{core::SelectInteractionSubjectsInput{{key_subject}}})
                .diagnostics.empty());

    auto begun = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::BeginCommandBuilderInput{{key_subject}}});
    REQUIRE(begun.diagnostics.empty());
    REQUIRE(begun.publication);
    REQUIRE(begun.publication->gameplay_ui.command_builder.active);
    REQUIRE(begun.publication->gameplay_ui.command_builder.occurrence);
    const auto occurrence = *begun.publication->gameplay_ui.command_builder.occurrence;
    REQUIRE(begun.publication->gameplay_ui.command_builder.watched.size() == 1);
    const auto& watched_key = begun.publication->gameplay_ui.command_builder.watched.front();
    CHECK(watched_key.subject == key_subject);
    CHECK(watched_key.live);
    CHECK(watched_key.available);
    CHECK(watched_key.enabled);
    CHECK(watched_key.visible);
    REQUIRE(watched_key.effective_room);
    CHECK(*watched_key.effective_room == make_id<core::RoomIdTag>("start"));
    CHECK(std::any_of(watched_key.offers.begin(), watched_key.offers.end(), [](const auto& offer) {
        return offer.verb == make_id<core::VerbIdTag>("combine");
    }));

    auto captured = dispatch_settled(
        *fixture.session,
        core::RuntimeInputMessage{core::CommandBuilderSubjectPressInput{occurrence, key_subject}});
    REQUIRE(captured.diagnostics.empty());
    REQUIRE(captured.publication);
    REQUIRE(captured.publication->gameplay_ui.command_builder.captured_subject);
    CHECK(*captured.publication->gameplay_ui.command_builder.captured_subject == key_subject);
    CHECK(captured.publication->gameplay_ui.command_builder.capture_revision == 1);

    auto watched = dispatch_settled(*fixture.session,
                                    core::RuntimeInputMessage{core::UpdateCommandBuilderWatchInput{
                                        occurrence, {key_subject, key_subject}}});
    REQUIRE(watched.diagnostics.empty());
    REQUIRE(watched.publication);
    CHECK(watched.publication->gameplay_ui.command_builder.watched.size() == 1);

    REQUIRE(fixture.session->gateway().request_interactable_state(key, std::nullopt, std::nullopt,
                                                                  false));
    auto hidden =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::AdvanceTimeInput{}});
    REQUIRE(hidden.diagnostics.empty());
    REQUIRE(hidden.publication);
    REQUIRE(hidden.publication->gameplay_ui.command_builder.watched.size() == 1);
    CHECK_FALSE(hidden.publication->gameplay_ui.command_builder.watched.front().visible);

    REQUIRE(fixture.session->gateway().request_interactable_state(key, std::nullopt, std::nullopt,
                                                                  true));
    auto restored =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::AdvanceTimeInput{}});
    REQUIRE(restored.diagnostics.empty());
    REQUIRE(restored.publication);
    REQUIRE(restored.publication->gameplay_ui.command_builder.watched.size() == 1);
    CHECK(restored.publication->gameplay_ui.command_builder.watched.front().visible);

    const auto stale_occurrence =
        core::CommandBuilderOccurrenceId::from_number(occurrence.number() + 1);
    auto stale = dispatch_settled(*fixture.session,
                                  core::RuntimeInputMessage{core::CommandBuilderSubjectPressInput{
                                      stale_occurrence, key_subject}});
    REQUIRE_FALSE(stale.diagnostics.empty());
    CHECK(stale.diagnostics.front().code == "runtime.stale_command_builder_occurrence");

    auto submitted = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::SubmitCommandBuilderInput{
                              occurrence,
                              make_id<core::VerbIdTag>("combine"),
                              {{make_id<core::VerbSlotIdTag>("first"), key_subject},
                               {make_id<core::VerbSlotIdTag>("second"), key_subject}}}});
    if (!submitted.diagnostics.empty())
        INFO(submitted.diagnostics.front().code << ": " << submitted.diagnostics.front().message);
    REQUIRE(submitted.diagnostics.empty());
    REQUIRE(submitted.publication);
    CHECK_FALSE(submitted.publication->gameplay_ui.command_builder.active);
    CHECK_FALSE(submitted.publication->gameplay_ui.command_builder.occurrence);
}

TEST_CASE("Command Builder captures Inventory Interactables and submits them as named bindings")
{
    Fixture fixture("interaction-program.json", {}, [](jsoncons::json& document) {
        for (auto& verb : document["definitions"]["verbs"].array_range()) {
            if (verb["id"] != "combine")
                continue;
            verb["offers"].push_back(jsoncons::json::object(
                {{"id", "combine-key"},
                 {"slotId", "first"},
                 {"selectors", jsoncons::json::array({jsoncons::json::object(
                                   {{"kind", "exact"},
                                    {"subject", jsoncons::json::object(
                                                    {{"kind", "interactable"},
                                                     {"interactable", jsoncons::json::object(
                                                                          {{"kind", "interactable"},
                                                                           {"id", "key"}})}})}})})},
                 {"rank", 0},
                 {"primary", false}}));
        }
        for (auto& interaction : document["definitions"]["interactions"].array_range()) {
            if (interaction["id"] != "actions")
                continue;
            for (auto& rule : interaction["rules"].array_range()) {
                if (rule["id"] != "predicate-context")
                    continue;
                rule["slots"][1]["selectors"][0]["subject"]["interactable"]["id"] = "wallet";
                rule["program"]["instructions"] = jsoncons::json::array();
                rule["program"]["outcome"] = "handled";
            }
        }
    });
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());

    const core::compiled::InteractionSubject key_subject =
        core::compiled::InteractableInteractionSubject{
            make_id<core::InteractableInstanceIdTag>("key")};
    const core::compiled::InteractionSubject wallet_subject =
        core::compiled::InteractableInteractionSubject{
            make_id<core::InteractableInstanceIdTag>("wallet")};
    REQUIRE(dispatch_settled(
                *fixture.session,
                core::RuntimeInputMessage{core::SelectInteractionSubjectsInput{{key_subject}}})
                .diagnostics.empty());

    auto begun = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::BeginCommandBuilderInput{{key_subject}}});
    REQUIRE(begun.diagnostics.empty());
    REQUIRE(begun.publication);
    REQUIRE(begun.publication->gameplay_ui.command_builder.occurrence);
    const auto occurrence = *begun.publication->gameplay_ui.command_builder.occurrence;

    auto captured = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::PrimaryActivateInput{wallet_subject}});
    REQUIRE(captured.diagnostics.empty());
    REQUIRE(captured.publication);
    REQUIRE(captured.publication->gameplay_ui.command_builder.captured_subject);
    CHECK(*captured.publication->gameplay_ui.command_builder.captured_subject == wallet_subject);

    auto submitted = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::SubmitCommandBuilderInput{
                              occurrence,
                              make_id<core::VerbIdTag>("combine"),
                              {{make_id<core::VerbSlotIdTag>("first"), key_subject},
                               {make_id<core::VerbSlotIdTag>("second"), wallet_subject}}}});
    REQUIRE(submitted.diagnostics.empty());
    REQUIRE(submitted.publication);
    CHECK_FALSE(submitted.publication->gameplay_ui.command_builder.active);
}

TEST_CASE("Command Builder submission preserves the activation Trigger Context")
{
    Fixture fixture("interaction-program.json", {}, [](jsoncons::json& document) {
        document["settings"]["inventory"] = jsoncons::json::object({
            {"playerInventory", "player"},
            {"defaultLayout", nullptr},
        });
        for (auto& interaction : document["definitions"]["interactions"].array_range()) {
            if (interaction["id"] != "actions")
                continue;
            for (auto& rule : interaction["rules"].array_range()) {
                if (rule["id"] != "predicate-context")
                    continue;
                rule["slots"][1]["selectors"][0]["subject"]["interactable"]["id"] = "key";
                rule["program"] = jsoncons::json::object({
                    {"instructions", jsoncons::json::array({jsoncons::json::object(
                                         {{"id", "show-player-inventory"},
                                          {"kind", "present-inventory"},
                                          {"inventory", jsoncons::json::object(
                                                            {{"kind", "player-inventory"}})}})})},
                    {"outcome", "handled"},
                    {"completion", jsoncons::json::object({{"kind", "return"}})},
                });
            }
        }
    });
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());

    const core::compiled::InteractionSubject key_subject =
        core::compiled::InteractableInteractionSubject{
            make_id<core::InteractableInstanceIdTag>("key")};
    const core::TriggerContext trigger{
        .pointer = core::TriggerPoint{0.25, 0.75},
        .source_bounds = core::TriggerRect{0.2, 0.7, 0.1, 0.15},
    };
    auto opened = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::OpenVerbMenuInput{key_subject, trigger}});
    REQUIRE(opened.diagnostics.empty());

    auto begun = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::BeginCommandBuilderInput{{key_subject}}});
    REQUIRE(begun.diagnostics.empty());
    REQUIRE(begun.publication);
    REQUIRE(begun.publication->gameplay_ui.command_builder.occurrence);
    const auto occurrence = *begun.publication->gameplay_ui.command_builder.occurrence;

    auto captured = dispatch_settled(
        *fixture.session,
        core::RuntimeInputMessage{core::CommandBuilderSubjectPressInput{occurrence, key_subject}});
    REQUIRE(captured.diagnostics.empty());

    auto submitted = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::SubmitCommandBuilderInput{
                              occurrence,
                              make_id<core::VerbIdTag>("combine"),
                              {{make_id<core::VerbSlotIdTag>("first"), key_subject},
                               {make_id<core::VerbSlotIdTag>("second"), key_subject}}}});
    REQUIRE(submitted.diagnostics.empty());

    const auto& layouts = fixture.session->presentation_state().mounted_layouts();
    const auto inventory = std::find_if(layouts.begin(), layouts.end(), [](const auto& mounted) {
        const auto* key = std::get_if<core::ScopedLayoutMountKey>(&mounted.key);
        return key != nullptr && key->instance.text() == "inventory-ui";
    });
    REQUIRE(inventory != layouts.end());
    CHECK(inventory->trigger_context == trigger);
}

TEST_CASE("Command Builder is transient and terminates on runtime lifecycle changes")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const core::compiled::InteractionSubject subject =
        core::compiled::InteractableInteractionSubject{
            make_id<core::InteractableInstanceIdTag>("key")};
    REQUIRE(
        dispatch_settled(*fixture.session,
                         core::RuntimeInputMessage{core::SelectInteractionSubjectsInput{{subject}}})
            .diagnostics.empty());

    auto begun = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::BeginCommandBuilderInput{{subject}}});
    REQUIRE(begun.diagnostics.empty());
    REQUIRE(begun.publication);
    REQUIRE(begun.publication->gameplay_ui.command_builder.occurrence);
    const auto occurrence = *begun.publication->gameplay_ui.command_builder.occurrence;

    const auto require_stale_occurrence = [&]() {
        auto stale = dispatch_settled(
            *fixture.session,
            core::RuntimeInputMessage{core::CancelCommandBuilderInput{occurrence}});
        REQUIRE_FALSE(stale.diagnostics.empty());
        CHECK(stale.diagnostics.front().code == "runtime.stale_command_builder_occurrence");
    };

    SECTION("stop")
    {
        auto stopped =
            dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
        REQUIRE(stopped.diagnostics.empty());
        require_stale_occurrence();
    }

    SECTION("reset")
    {
        auto reset = dispatch_settled(*fixture.session,
                                      core::RuntimeInputMessage{core::ResetRuntimeInput{}});
        REQUIRE(reset.diagnostics.empty());
        REQUIRE(reset.session_replacement_request);
        require_stale_occurrence();
    }

    SECTION("load")
    {
        const auto slot = core::TypedSaveSlotId::manual(6);
        REQUIRE(dispatch_settled(*fixture.session,
                                 core::RuntimeInputMessage{core::SaveRuntimeInput{slot}})
                    .diagnostics.empty());
        REQUIRE_FALSE(fixture.session->take_checkpoint_save_outcomes().empty());
        auto load = dispatch_settled(*fixture.session,
                                     core::RuntimeInputMessage{core::LoadRuntimeInput{slot}});
        REQUIRE(load.diagnostics.empty());
        REQUIRE(load.session_replacement_request);
        require_stale_occurrence();
    }

    SECTION("Room transition")
    {
        REQUIRE(
            dispatch_settled(*fixture.session,
                             core::RuntimeInputMessage{core::SetVariableDebugInput{
                                 make_id<core::PropertyIdTag>("flag"), core::RuntimeValue{true}}})
                .diagnostics.empty());
        auto navigated =
            dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::NavigateRoomInput{
                                                   make_id<core::RoomExitIdTag>("north-exit")}});
        REQUIRE(navigated.diagnostics.empty());
        REQUIRE(navigated.publication);
        REQUIRE(navigated.publication->gameplay_ui.room);
        CHECK(navigated.publication->gameplay_ui.room->room == make_id<core::RoomIdTag>("hall"));
        CHECK_FALSE(navigated.publication->gameplay_ui.command_builder.active);
        require_stale_occurrence();
    }
}

TEST_CASE("Command Builder enforces runtime capture authority")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const core::compiled::InteractionSubject key_subject =
        core::compiled::InteractableInteractionSubject{
            make_id<core::InteractableInstanceIdTag>("key")};
    const core::compiled::InteractionSubject unauthorized_subject =
        core::compiled::InteractableInteractionSubject{
            make_id<core::InteractableInstanceIdTag>("coin")};
    const core::compiled::InteractionSubject door_subject =
        core::compiled::FeatureInteractionSubject{core::RoomFeatureRef{
            make_id<core::RoomIdTag>("start"), make_id<core::FeatureIdTag>("door")}};
    REQUIRE(dispatch_settled(
                *fixture.session,
                core::RuntimeInputMessage{core::SelectInteractionSubjectsInput{{key_subject}}})
                .diagnostics.empty());

    auto begun = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::BeginCommandBuilderInput{{key_subject}}});
    REQUIRE(begun.diagnostics.empty());
    REQUIRE(begun.publication);
    REQUIRE(begun.publication->gameplay_ui.command_builder.occurrence);
    const auto occurrence = *begun.publication->gameplay_ui.command_builder.occurrence;

    auto unauthorized_watch = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::UpdateCommandBuilderWatchInput{
                              occurrence, {key_subject, unauthorized_subject}}});
    REQUIRE_FALSE(unauthorized_watch.diagnostics.empty());
    CHECK(unauthorized_watch.diagnostics.front().code ==
          "runtime.command_builder_unauthorized_subject");

    auto world_capture = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::PrimaryActivateInput{door_subject}});
    REQUIRE(world_capture.diagnostics.empty());
    REQUIRE(world_capture.publication);
    REQUIRE(world_capture.publication->gameplay_ui.command_builder.captured_subject);
    CHECK(*world_capture.publication->gameplay_ui.command_builder.captured_subject == door_subject);

    auto authorized_watch = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::UpdateCommandBuilderWatchInput{
                              occurrence, {key_subject, door_subject}}});
    REQUIRE(authorized_watch.diagnostics.empty());
    REQUIRE(authorized_watch.publication);
    CHECK(authorized_watch.publication->gameplay_ui.command_builder.watched.size() == 2);

    auto unauthorized_submit = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::SubmitCommandBuilderInput{
                              occurrence,
                              make_id<core::VerbIdTag>("combine"),
                              {{make_id<core::VerbSlotIdTag>("first"), key_subject},
                               {make_id<core::VerbSlotIdTag>("second"), unauthorized_subject}}}});
    REQUIRE_FALSE(unauthorized_submit.diagnostics.empty());
    CHECK(unauthorized_submit.diagnostics.front().code ==
          "runtime.command_builder_unauthorized_subject");
}

TEST_CASE("Command Builder transient Draft state does not change saved gameplay")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto baseline_slot = core::TypedSaveSlotId::manual(6);
    REQUIRE(dispatch_settled(*fixture.session,
                             core::RuntimeInputMessage{core::SaveRuntimeInput{baseline_slot}})
                .diagnostics.empty());
    REQUIRE_FALSE(fixture.session->take_checkpoint_save_outcomes().empty());
    const auto baseline_save = fixture.saves.read_slot(baseline_slot);
    REQUIRE(baseline_save);

    const core::compiled::InteractionSubject key_subject =
        core::compiled::InteractableInteractionSubject{
            make_id<core::InteractableInstanceIdTag>("key")};
    REQUIRE(dispatch_settled(
                *fixture.session,
                core::RuntimeInputMessage{core::SelectInteractionSubjectsInput{{key_subject}}})
                .diagnostics.empty());
    auto begun = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::BeginCommandBuilderInput{{key_subject}}});
    REQUIRE(begun.diagnostics.empty());
    REQUIRE(begun.publication);
    CHECK(begun.publication->gameplay_ui.command_builder.active);

    const auto builder_slot = core::TypedSaveSlotId::manual(7);
    REQUIRE(dispatch_settled(*fixture.session,
                             core::RuntimeInputMessage{core::SaveRuntimeInput{builder_slot}})
                .diagnostics.empty());
    REQUIRE_FALSE(fixture.session->take_checkpoint_save_outcomes().empty());
    const auto builder_save = fixture.saves.read_slot(builder_slot);
    REQUIRE(builder_save);
    CHECK(*builder_save.value_if() == *baseline_save.value_if());
}

TEST_CASE("Command Builder terminates after an accepted direct control command")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const core::compiled::InteractionSubject key_subject =
        core::compiled::InteractableInteractionSubject{
            make_id<core::InteractableInstanceIdTag>("key")};
    REQUIRE(dispatch_settled(
                *fixture.session,
                core::RuntimeInputMessage{core::SelectInteractionSubjectsInput{{key_subject}}})
                .diagnostics.empty());
    auto begun = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::BeginCommandBuilderInput{{key_subject}}});
    REQUIRE(begun.diagnostics.empty());
    REQUIRE(begun.publication);
    REQUIRE(begun.publication->gameplay_ui.command_builder.occurrence);
    const auto occurrence = *begun.publication->gameplay_ui.command_builder.occurrence;

    auto invoked = dispatch_settled(*fixture.session,
                                    core::RuntimeInputMessage{core::InvokeInteractionInput{
                                        make_id<core::VerbIdTag>("use"),
                                        {{make_id<core::VerbSlotIdTag>("target"), key_subject}}}});
    REQUIRE(invoked.diagnostics.empty());
    REQUIRE(invoked.publication);
    CHECK_FALSE(invoked.publication->gameplay_ui.command_builder.active);

    auto stale = dispatch_settled(
        *fixture.session, core::RuntimeInputMessage{core::CancelCommandBuilderInput{occurrence}});
    REQUIRE_FALSE(stale.diagnostics.empty());
    CHECK(stale.diagnostics.front().code == "runtime.stale_command_builder_occurrence");
}

TEST_CASE("deferred runtime commands execute inside one outer transaction")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    auto invoked = fixture.session->dispatch(core::RuntimeInputMessage{
        core::InvokeInteractionInput{make_id<core::VerbIdTag>("use"),
                                     {{make_id<core::VerbSlotIdTag>("target"),
                                       core::compiled::InteractableInteractionSubject{
                                           make_id<core::InteractableInstanceIdTag>("key")}}}}});
    REQUIRE(invoked.diagnostics.empty());
    CHECK(fixture.session->pending_command_count() == 0);
    const auto location = fixture.session->gateway().interactable_location(
        make_id<core::InteractableInstanceIdTag>("key"));
    REQUIRE(location);
    CHECK(std::holds_alternative<core::compiled::InventoryLocation>(location.value()));
    CHECK(std::none_of(
        fixture.session->checkpoint_service().readiness().issues.begin(),
        fixture.session->checkpoint_service().readiness().issues.end(), [](const auto& issue) {
            return issue.reason == core::CheckpointReadinessReason::RuntimeQueueUnsettled;
        }));
}

TEST_CASE("detached Scene duration work is non-awaited and advances beside foreground Flow")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        configure_detached_duration_flow(document, "flow");
        document["definitions"]["scenes"][0]["stage"] = jsoncons::json::object(
            {{"kind", "staged-room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
    });
    const auto count = make_id<core::PropertyIdTag>("count");

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->prediction_context.detached_scenes.size() == 1);
    REQUIRE(started.publication->stages);
    const auto detached_stage =
        std::ranges::find_if(started.publication->stages->stages, [](const auto& stage) {
            const auto* owner = std::get_if<core::ScenePresentationOwner>(&stage.key.owner);
            return owner && owner->scene.text() == "closing";
        });
    REQUIRE(detached_stage != started.publication->stages->stages.end());
    REQUIRE(detached_stage->outputs.size() == 1);
    CHECK_FALSE(std::get<core::ViewportOutput>(detached_stage->outputs.front().target).visible);
    CHECK_FALSE(
        std::get<core::ViewportOutput>(detached_stage->outputs.front().target).admits_input);
    CHECK(detached_stage->stage.text() == "room:start:default");
    // Work the detached invocation starts must outlive the next publication.
    REQUIRE_FALSE(fixture.presentation.reconciled_snapshots.empty());
    CHECK(std::ranges::count(fixture.presentation.reconciled_snapshots.back().active_audio_owners,
                             detached_stage->key.owner) == 1);
    const auto foreground =
        std::ranges::find_if(started.publication->stages->stages, [](const auto& stage) {
            const auto* owner = std::get_if<core::ScenePresentationOwner>(&stage.key.owner);
            return owner && owner->scene.text() == "opening";
        });
    REQUIRE(foreground != started.publication->stages->stages.end());
    CHECK(std::get<core::ViewportOutput>(foreground->outputs.front().target).visible);
    CHECK(started.publication->prediction_context.detached_scenes.front().scene ==
          make_id<core::SceneIdTag>("closing"));
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(
        *fixture.session->presentation_state().blocker()));

    const auto slot = core::TypedSaveSlotId::manual(1);
    auto save = fixture.session->dispatch(core::RuntimeInputMessage{core::SaveRuntimeInput{slot}});
    REQUIRE(save.diagnostics.empty());
    CHECK(save.disposition == runtime::RuntimeInputDisposition::Handled);
    const auto encoded = fixture.saves.read_slot(slot);
    REQUIRE(encoded);
    auto decoded =
        core::decode_save_state_text(fixture.project, encoded.value(), "detached-scene-save.json");
    REQUIRE(decoded);
    REQUIRE(decoded.value().detached_flows.size() == 1);
    REQUIRE(decoded.value().detached_flows.front().blocker);
    CHECK(std::holds_alternative<core::SavedDurationBlocker>(
        *decoded.value().detached_flows.front().blocker));
    CHECK_FALSE(decoded.value().execution_provenance.empty());
    const auto detached_provenance = std::ranges::find_if(
        decoded.value().execution_provenance, [](const core::SavedExecutionProvenance& provenance) {
            return provenance.relationship == core::ExecutionRelationship::Detached;
        });
    REQUIRE(detached_provenance != decoded.value().execution_provenance.end());
    REQUIRE(detached_provenance->source);
    CHECK(detached_provenance->state == core::ExecutionState::Waiting);

    commit_load_candidate(fixture, slot);
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(
        *fixture.session->presentation_state().blocker()));

    auto advanced = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{1000}}});
    REQUIRE(advanced.diagnostics.empty());
    REQUIRE(advanced.publication);
    CHECK(advanced.publication->prediction_context.detached_scenes.empty());
    REQUIRE(advanced.publication->stages);
    CHECK_FALSE(std::ranges::any_of(advanced.publication->stages->stages, [](const auto& stage) {
        const auto* owner = std::get_if<core::ScenePresentationOwner>(&stage.key.owner);
        return owner && owner->scene.text() == "closing";
    }));
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(
        *fixture.session->presentation_state().blocker()));
}

TEST_CASE("detached awaited child publication retains its caller continuation")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        auto& closing = document["definitions"]["scenes"][0];
        auto& opening = document["definitions"]["scenes"][1];
        REQUIRE(closing["id"] == "closing");
        REQUIRE(opening["id"] == "opening");

        auto child = closing;
        child["id"] = "detached-child";
        child["program"]["events"] =
            scene_events(jsoncons::json::array({jsoncons::json::object({{"id", "child-delay"},
                                                                        {"kind", "wait-duration"},
                                                                        {"durationMs", 1000},
                                                                        {"skippable", true}})}));
        child["terminal"] = jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});

        closing["program"]["events"] = scene_events(jsoncons::json::array(
            {jsoncons::json::object(
                 {{"id", "await-child"},
                  {"kind", "call-scene"},
                  {"autosaveSafePoint", false},
                  {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "detached-child"}})},
                  {"inputs", jsoncons::json::array()}}),
             jsoncons::json::object({{"id", "parent-delay"},
                                     {"kind", "wait-duration"},
                                     {"durationMs", 1000},
                                     {"skippable", true}})}));
        closing["terminal"] = jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});

        opening["program"]["events"] = scene_events(jsoncons::json::array(
            {jsoncons::json::object(
                 {{"id", "start-detached"},
                  {"kind", "start-detached-scene"},
                  {"autosaveSafePoint", false},
                  {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})},
                  {"inputs", jsoncons::json::array()},
                  {"owner", "flow"}}),
             jsoncons::json::object(
                 {{"id", "foreground-input"}, {"kind", "wait-input"}, {"skippable", false}})}));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["definitions"]["scenes"].push_back(std::move(child));

        // This regression is about canonical Runtime Session Flow positions, not prediction-index
        // lowering. Avoid carrying stale golden optimization metadata after changing the Scene
        // graph.
        document["flowPrediction"] = nullptr;
    });

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->prediction_context.detached_scenes.size() == 1);
    CHECK(started.publication->prediction_context.detached_scenes.front().scene ==
          make_id<core::SceneIdTag>("detached-child"));
    REQUIRE(started.publication->prediction_context.detached_suspended_scenes.size() == 1);
    const auto& caller = started.publication->prediction_context.detached_suspended_scenes.front();
    CHECK(caller.scene == make_id<core::SceneIdTag>("closing"));
    REQUIRE(caller.position.next_step);
    CHECK(caller.position.next_step->text() == "parent-delay");
}

TEST_CASE(
    "Scene fast-forward commits semantic work once suppresses one-shots and stops at barriers")
{
    Fixture fixture("scene-program.json", {},
                    [](jsoncons::json& document) { configure_scene_fast_forward_flow(document); });
    const auto count = make_id<core::PropertyIdTag>("count");

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(
        *fixture.session->presentation_state().blocker()));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{2}});
    CHECK(fixture.presentation.audio_operations.empty());

    auto skipped = fixture.session->dispatch(core::RuntimeInputMessage{core::FastForwardInput{}});
    REQUIRE(skipped.diagnostics.empty());
    CHECK(skipped.disposition == runtime::RuntimeInputDisposition::Handled);
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
    CHECK(fixture.presentation.audio_operations.empty());
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(
        *fixture.session->presentation_state().blocker()));
    REQUIRE_FALSE(fixture.session->presentation_state().flow_stack().empty());
    const auto& scene =
        std::get<core::SceneFrame>(fixture.session->presentation_state().flow_stack().back());
    REQUIRE(scene.position.next_step);
    CHECK(scene.position.next_step->text() == "real-barrier");
    const auto checkpoint_outcomes = fixture.session->take_checkpoint_save_outcomes();
    CHECK(std::ranges::any_of(checkpoint_outcomes, [](const core::CheckpointSaveOutcome& outcome) {
        const auto* written = std::get_if<core::CheckpointWriteSucceeded>(&outcome);
        return written != nullptr && written->slot.is_autosave();
    }));

    auto stopped = fixture.session->dispatch(core::RuntimeInputMessage{core::FastForwardInput{}});
    REQUIRE(stopped.diagnostics.empty());
    CHECK(stopped.disposition == runtime::RuntimeInputDisposition::Unhandled);
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
    CHECK(fixture.presentation.audio_operations.empty());

    auto continued = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    REQUIRE(continued.diagnostics.empty());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});
    CHECK(fixture.session->presentation_state().game_completed());
}

TEST_CASE("runtime-session detached Scene save omits causal Flow owner")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        configure_detached_duration_flow(document, "runtime-session");
    });

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());

    const auto slot = core::TypedSaveSlotId::manual(24);
    auto saved = dispatch_settled(*fixture.session, core::SaveRuntimeInput{.slot = slot});
    REQUIRE(saved.diagnostics.empty());
    auto checkpoint = fixture.saves.read_checkpoint(slot);
    REQUIRE(checkpoint);
    const auto encoded =
        noveltea::core::json_access::parse(checkpoint.value_if()->encoded_save).value();
    REQUIRE(encoded["detachedFlows"].size() == 1);
    CHECK(encoded["detachedFlows"][0]["owner"] == "runtime-session");
    CHECK(encoded["detachedFlows"][0]["flowOwner"].is_null());
}

TEST_CASE("Flow-owned detached Scene is cancelled when its initiating Flow ends")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        configure_detached_duration_flow(document, "flow");
        auto& opening = document["definitions"]["scenes"][1];
        opening["program"]["events"].erase(opening["program"]["events"].array_range().begin() + 2);
    });
    const auto count = make_id<core::PropertyIdTag>("count");

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    CHECK(fixture.session->presentation_state().game_completed());
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});

    auto advanced = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{1000}}});
    REQUIRE(advanced.diagnostics.empty());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
}

TEST_CASE("detached Scene failure terminates only its branch and leaves foreground resumable")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        configure_detached_duration_flow(document, "runtime-session");
        auto& closing = document["definitions"]["scenes"][0];
        closing["program"]["events"] = scene_events(jsoncons::json::array(
            {jsoncons::json::object({{"id", "detached-fault"},
                                     {"kind", "run-lua"},
                                     {"autosaveSafePoint", false},
                                     {"mayYield", false},
                                     {"source", "error('detached failure')"}})}));
    });
    const auto count = make_id<core::PropertyIdTag>("count");

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    CHECK(started.disposition == runtime::RuntimeInputDisposition::Failed);
    REQUIRE_FALSE(started.diagnostics.empty());
    CHECK_FALSE(fixture.session->presentation_state().execution_fault());
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(
        *fixture.session->presentation_state().blocker()));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});

    const auto failed_detached = std::ranges::find_if(
        fixture.session->presentation_state().execution_provenance(),
        [](const core::ExecutionProvenance& provenance) {
            return provenance.relationship == core::ExecutionRelationship::Detached &&
                   provenance.state == core::ExecutionState::Failed;
        });
    REQUIRE(failed_detached != fixture.session->presentation_state().execution_provenance().end());

    auto continued = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    REQUIRE(continued.diagnostics.empty());
    CHECK(fixture.session->presentation_state().game_completed());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
}

TEST_CASE("deferred command self-enqueue is bounded by the transaction command budget")
{
    Fixture fixture(
        "comprehensive.json",
        runtime::RuntimeBudgetConfiguration{.instruction_limit = 100'000, .command_limit = 1},
        [](jsoncons::json& document) {
            document["resources"]["scripts"].push_back(jsoncons::json::object(
                {{"id", "self-enqueue-hooks"},
                 {"source",
                  jsoncons::json::object(
                      {{"kind", "inline-lua"},
                       {"source",
                        "return { before_leave = function()\n"
                        "  local ok, err = noveltea.interactables.set_location('key', {\n"
                        "    kind = 'inventory',\n"
                        "    inventory = { owner = { kind = 'project' }, id = 'player' }\n"
                        "  })\n"
                        "  assert(ok and err == nil)\n"
                        "end }"}})}}));
            for (auto& room : document["definitions"]["rooms"].array_range()) {
                if (room["id"] != "start")
                    continue;
                for (auto& hook : room["scriptHooks"].array_range()) {
                    if (hook["hook"] != "before-leave")
                        continue;
                    hook["handler"] = jsoncons::json::object(
                        {{"module", jsoncons::json::object(
                                        {{"kind", "script"}, {"id", "self-enqueue-hooks"}})},
                         {"export", "before_leave"}});
                }
            }
        });
    REQUIRE(fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());

    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    REQUIRE(fixture.session->gateway().request_navigation(core::compiled::RoomExitRef{
        make_id<core::RoomIdTag>("start"), make_id<core::RoomExitIdTag>("north-exit")}));
    auto drained = fixture.session->dispatch(core::RuntimeInputMessage{core::BeginPlaybackInput{}});
    REQUIRE_FALSE(drained.diagnostics.empty());
    CHECK(drained.diagnostics.front().code == "runtime.command_budget_exhausted");
    CHECK(drained.budget.kind == runtime::RuntimeBudgetOutcomeKind::CycleRejected);
    CHECK(drained.budget.exhausted == runtime::RuntimeBudgetKind::Command);
    CHECK(drained.budget.consumed == 1);
    CHECK(fixture.session->pending_command_count() == 0);

    const auto location = fixture.session->gateway().interactable_location(key);
    REQUIRE(location);
    CHECK(std::holds_alternative<core::compiled::RoomLocation>(location.value()));
}

TEST_CASE("runtime dispatch distinguishes instruction budget yield from execution fault")
{
    Fixture yielding("scene-program.json", runtime::RuntimeBudgetConfiguration{
                                               .instruction_limit = 1, .command_limit = 4'096});
    auto yielded = yielding.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(yielded.diagnostics.empty());
    REQUIRE(yielded.publication);
    CHECK(yielded.budget.kind == runtime::RuntimeBudgetOutcomeKind::Yielded);
    CHECK(yielded.budget.exhausted == runtime::RuntimeBudgetKind::Instruction);
    CHECK(yielded.budget.consumed == 1);

    auto project = make_faulting_scene_project("budget-fault.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    REQUIRE_FALSE(session->presentation_state().flow_stack().empty());
    const auto faulting_frame =
        core::flow_frame_id(session->presentation_state().flow_stack().back());
    auto faulted = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    CHECK(faulted.disposition == runtime::RuntimeInputDisposition::Failed);
    REQUIRE_FALSE(faulted.diagnostics.empty());
    CHECK(faulted.budget.kind == runtime::RuntimeBudgetOutcomeKind::Faulted);
    CHECK_FALSE(faulted.budget.exhausted.has_value());
    REQUIRE(session->presentation_state().execution_fault());
    REQUIRE_FALSE(session->presentation_state().flow_stack().empty());
    const auto& faulting_scene =
        std::get<core::SceneFrame>(session->presentation_state().flow_stack().back());
    REQUIRE(faulting_scene.position.next_step);
    CHECK(faulting_scene.position.next_step->text() == "fault");
    const auto provenance =
        std::ranges::find_if(session->presentation_state().execution_provenance(),
                             [faulting_frame](const core::ExecutionProvenance& item) {
                                 return item.frame == faulting_frame;
                             });
    REQUIRE(provenance != session->presentation_state().execution_provenance().end());
    CHECK(provenance->state == core::ExecutionState::Failed);
}

TEST_CASE("frame-destructive commands make later commands from the old owner stale")
{
    Fixture fixture("scene-program.json");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    const auto key = make_id<core::InteractableInstanceIdTag>("key");
    REQUIRE(fixture.session->gateway().request_tail_replacement(
        core::FlowTarget{make_id<core::SceneIdTag>("closing")}));
    REQUIRE(
        fixture.session->gateway().request_interactable_location(key, player_inventory_location()));

    auto drained = fixture.session->dispatch(core::RuntimeInputMessage{core::BeginPlaybackInput{}});
    REQUIRE_FALSE(drained.diagnostics.empty());
    CHECK(drained.diagnostics.front().code == "runtime.stale_command_source");
    CHECK(drained.diagnostics.front().runtime_context != nullptr);
    CHECK(fixture.session->pending_command_count() == 0);
    const auto& view = published_view(drained);
    REQUIRE(view.scene);
    CHECK(view.scene->scene.text() == "closing");

    const auto location = fixture.session->gateway().interactable_location(key);
    REQUIRE(location);
    CHECK(std::holds_alternative<core::compiled::RoomLocation>(location.value()));
}

TEST_CASE("successful structural mutations capture once and true no-ops stay clean")
{
    Fixture fixture("comprehensive.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    REQUIRE(fixture.session->checkpoint_service().latest_checkpoint());
    const auto count = make_id<core::PropertyIdTag>("count");
    const auto before = fixture.session->checkpoint_service().generations();

    REQUIRE(dispatch_settled(
                *fixture.session,
                core::RuntimeInputMessage{core::SetVariableDebugInput{count, std::int64_t{7}}})
                .diagnostics.empty());
    const auto changed = fixture.session->checkpoint_service().generations();
    CHECK(changed.structural_generation == before.structural_generation + 1);
    CHECK(changed.captured_structural_generation == changed.structural_generation);
    const auto checkpoint = fixture.session->checkpoint_service().latest_checkpoint()->revision;

    REQUIRE(dispatch_settled(
                *fixture.session,
                core::RuntimeInputMessage{core::SetVariableDebugInput{count, std::int64_t{7}}})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().generations() == changed);
    CHECK(fixture.session->checkpoint_service().latest_checkpoint()->revision == checkpoint);
}

TEST_CASE("runtime dispatch publishes coherent envelopes with independent target revision")
{
    STATIC_REQUIRE_FALSE(HasPublicBeginDispatchTransaction<TypedRuntimeSession>);
    STATIC_REQUIRE_FALSE(HasPublicSettleDispatchTransaction<TypedRuntimeSession>);

    Fixture fixture;
    auto initial = fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(initial.publication);
    CHECK(initial.publication->presentation.revision.number() == 1);

    auto no_op = fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    CHECK_FALSE(no_op.publication.has_value());

    auto changed = fixture.session->dispatch(core::RuntimeInputMessage{
        core::SetVariableDebugInput{make_id<core::PropertyIdTag>("count"), std::int64_t{7}}});
    REQUIRE(changed.publication);
    CHECK(changed.publication->revision.number() == initial.publication->revision.number() + 1);
    CHECK(changed.publication->presentation.revision == initial.publication->presentation.revision);
}

TEST_CASE("presentation acceptance installs its checkpoint barrier before dispatch settlement")
{
    auto project = make_immediate_audio_project("presentation-barrier.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    presentation.install_barrier_on_audio_accept = true;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(presentation.audio_operations.size() == 1);
    CHECK_FALSE(session->checkpoint_service().readiness().can_capture());
    CHECK(std::any_of(
        session->checkpoint_service().readiness().issues.begin(),
        session->checkpoint_service().readiness().issues.end(), [](const auto& issue) {
            return issue.reason == core::CheckpointReadinessReason::PresentationBarrierActive;
        }));
}

TEST_CASE("presentation acceptance failure is diagnosed without retaining an invalid blocker")
{
    auto project = make_awaited_audio_cue_project("presentation-rejection.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    presentation.reject_audio = true;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    const auto before = session->checkpoint_service().generations();

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    CHECK(started.disposition == runtime::RuntimeInputDisposition::Failed);
    CHECK(diagnostics_have_code(started.diagnostics, "presentation.test_rejected"));
    CHECK_FALSE(session->presentation_state().blocker().has_value());
    CHECK(presentation.status.active_barriers.empty());
    REQUIRE(started.publication);
    const auto after = session->checkpoint_service().generations();
    CHECK(after.structural_generation == before.structural_generation);
    CHECK(after.captured_structural_generation == before.captured_structural_generation);
}

TEST_CASE("atomic TransitionGroup publishes once and installs its causal barrier before settlement")
{
    auto project = make_transition_group_project("transition-group-awaited.json", true);
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.execute("function initialize_fixture() end", "transition-group-startup"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    presentation.install_barrier_on_presentation_accept = true;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(presentation.presentation_operations.size() == 1);
    const auto* operation = std::get_if<core::SceneTransitionGroupOperation>(
        &presentation.presentation_operations.front());
    REQUIRE(operation != nullptr);
    REQUIRE(operation->completion);
    CHECK(operation->common.revisions.source.number() == 1);
    CHECK(operation->common.revisions.target == started.publication->presentation.revision);
    CHECK(presentation.reconciled_snapshots.size() == 2);
    CHECK(session->gateway().global_property(make_id<core::PropertyIdTag>("count")).value() ==
          core::RuntimeValue{std::int64_t{2}});
    CHECK_FALSE(session->checkpoint_service().readiness().can_capture());
    CHECK(std::any_of(
        session->checkpoint_service().readiness().issues.begin(),
        session->checkpoint_service().readiness().issues.end(), [](const auto& issue) {
            return issue.reason == core::CheckpointReadinessReason::PresentationBarrierActive;
        }));

    presentation.status = {core::CheckpointStatusRevision::from_number(3), {}};
    auto completed = session->dispatch(core::RuntimeInputMessage{core::CompletePresentationInput{
        operation->common.id, operation->completion->owner, operation->completion->blocker}});
    REQUIRE(completed.diagnostics.empty());
    CHECK(session->gateway().global_property(make_id<core::PropertyIdTag>("count")).value() ==
          core::RuntimeValue{std::int64_t{9}});
}

TEST_CASE("disposable TransitionGroup emits and ends the transaction before adjacent instructions")
{
    auto project = make_transition_group_project("transition-group-disposable.json", false);
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.execute("function initialize_fixture() end", "transition-group-startup"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(presentation.presentation_operations.size() == 1);
    const auto* operation = std::get_if<core::SceneTransitionGroupOperation>(
        &presentation.presentation_operations.front());
    REQUIRE(operation != nullptr);
    CHECK_FALSE(operation->completion);
    CHECK(presentation.status.active_barriers.empty());
    CHECK(session->gateway().global_property(make_id<core::PropertyIdTag>("count")).value() ==
          core::RuntimeValue{std::int64_t{2}});

    auto continued = session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(continued.diagnostics.empty());
    CHECK(session->gateway().global_property(make_id<core::PropertyIdTag>("count")).value() ==
          core::RuntimeValue{std::int64_t{9}});
}

TEST_CASE("Scene completion dependencies wait only for the referenced non-blocking operation")
{
    auto project = make_transition_dependency_project("transition-group-dependency.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.execute("function initialize_fixture() end", "transition-dependency-startup"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    presentation.track_presentation_liveness = true;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    const auto count = make_id<core::PropertyIdTag>("count");

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(presentation.presentation_operations.size() == 1);
    REQUIRE(presentation.active_presentation_operations.size() == 1);
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{2}});

    auto overlapped = session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(overlapped.diagnostics.empty());
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{5}});

    presentation.active_presentation_operations.clear();
    auto completed = session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(completed.diagnostics.empty());
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{9}});
}

TEST_CASE(
    "Scene exact audio wait catches same-pass playback and resumes on its terminal acknowledgement")
{
    auto project = make_audio_semantic_wait_project("audio-semantic-wait.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.execute("function initialize_fixture() end", "audio-semantic-wait-startup"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    const auto count = make_id<core::PropertyIdTag>("count");

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(presentation.audio_operations.size() == 1);
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{2}});
    REQUIRE(session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(*session->presentation_state().blocker()));

    auto ignored_continue = session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(ignored_continue.disposition == runtime::RuntimeInputDisposition::Unhandled);
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{2}});

    auto completed = session->dispatch(core::RuntimeInputMessage{
        core::AcknowledgeAudioTerminationInput{presentation.audio_operations.front().id}});
    REQUIRE(completed.diagnostics.empty());
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{9}});
}

TEST_CASE("Scene exact operation wait blocks only on its referenced finite operation")
{
    auto project = make_transition_operation_wait_project("transition-operation-wait.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(
        scripts.execute("function initialize_fixture() end", "transition-operation-wait-startup"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    presentation.track_presentation_liveness = true;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    const auto count = make_id<core::PropertyIdTag>("count");

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(presentation.presentation_operations.size() == 1);
    REQUIRE(presentation.active_presentation_operations.size() == 1);

    auto waiting = session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(waiting.diagnostics.empty());
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{2}});
    REQUIRE(session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(*session->presentation_state().blocker()));

    auto ignored_continue = session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(ignored_continue.disposition == runtime::RuntimeInputDisposition::Unhandled);
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{2}});

    presentation.active_presentation_operations.clear();
    auto completed = session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(completed.diagnostics.empty());
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{9}});
}

TEST_CASE("finite target reconciliation failure restores the source before operation acceptance")
{
    auto project = make_transition_group_project("transition-group-reconcile.json", false);
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.execute("function initialize_fixture() end", "transition-group-startup"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    presentation.reject_reconcile_call = 2;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    const auto source_nodes = session->presentation_state().stage_feature_state();

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    CHECK(started.disposition == runtime::RuntimeInputDisposition::Failed);
    CHECK(diagnostics_have_code(started.diagnostics, "presentation.test_reconcile_failed"));
    CHECK_FALSE(started.publication);
    CHECK(presentation.presentation_operations.empty());
    CHECK(session->presentation_state().stage_feature_state() == source_nodes);
    REQUIRE(presentation.reconciled_snapshots.size() == 2);
    CHECK(presentation.reconciled_snapshots.front().revision.number() == 1);
    CHECK(presentation.reconciled_snapshots.back().revision.number() == 2);
}

TEST_CASE("Room navigation publishes the prepared target before transition completion and delays "
          "after hooks")
{
    auto project = make_animated_room_project("room-navigation.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.execute("function initialize_fixture() end\n"
                            "function can_leave_start() return true end\n"
                            "function before_leave_start() end\n"
                            "function hall_description() return 'Hall' end\n"
                            "function key_label() return 'Key' end\n"
                            "function tower_open() return true end\n",
                            "room-navigation-startup"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    presentation.install_barrier_on_presentation_accept = true;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    const auto count = make_id<core::PropertyIdTag>("count");

    auto entered = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(entered.diagnostics.empty());
    REQUIRE(entered.publication);
    CHECK_FALSE(entered.presentation_predecessor);
    CHECK(presentation.presentation_operations.empty());
    CHECK(entered.publication->presentation.current_room == make_id<core::RoomIdTag>("start"));
    CHECK(session->gateway().global_property(count).value() == core::RuntimeValue{std::int64_t{7}});
    presentation.defer_operation_publication = true;
    const auto future_hall = std::ranges::find_if(
        entered.publication->prediction_context.future_resident_rooms,
        [](const auto& resident) { return resident.room == make_id<core::RoomIdTag>("hall"); });
    REQUIRE(future_hall != entered.publication->prediction_context.future_resident_rooms.end());
    CHECK(std::ranges::any_of(future_hall->actions, [](const auto& action) {
        const auto* fallback = std::get_if<core::VerbDefaultProgramRef>(&action.program);
        return fallback != nullptr && fallback->verb == make_id<core::VerbIdTag>("look");
    }));

    presentation.status = {core::CheckpointStatusRevision::from_number(3), {}};
    REQUIRE(session->gateway().request_navigation(core::compiled::RoomExitRef{
        make_id<core::RoomIdTag>("start"), make_id<core::RoomExitIdTag>("north-exit")}));
    auto navigated = session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(navigated.diagnostics.empty());
    REQUIRE(navigated.presentation_predecessor);
    REQUIRE(navigated.publication);
    REQUIRE(presentation.presentation_operations.size() == 1);
    const auto* navigation = std::get_if<core::RoomNavigationTransitionOperation>(
        &presentation.presentation_operations.back());
    REQUIRE(navigation != nullptr);
    REQUIRE(navigation->target.source_room);
    CHECK(navigated.presentation_predecessor->revision == navigation->common.revisions.source);
    CHECK(navigated.publication->presentation.revision == navigation->common.revisions.target);
    CHECK(*navigation->target.source_room == make_id<core::RoomIdTag>("start"));
    CHECK(navigation->target.target_room == make_id<core::RoomIdTag>("hall"));
    CHECK(navigated.publication->presentation.current_room == make_id<core::RoomIdTag>("hall"));
    REQUIRE(navigated.publication->prediction_context.active_room_transition);
    const auto& transition_prediction =
        *navigated.publication->prediction_context.active_room_transition;
    REQUIRE(transition_prediction.source_room);
    CHECK(*transition_prediction.source_room == make_id<core::RoomIdTag>("start"));
    CHECK(transition_prediction.target_room == make_id<core::RoomIdTag>("hall"));
    REQUIRE(transition_prediction.source_exit);
    CHECK(*transition_prediction.source_exit == make_id<core::RoomExitIdTag>("north-exit"));
    CHECK(transition_prediction.stage == core::RoomTransitionStage::CommitRoomSwitch);
    CHECK_FALSE(transition_prediction.command_id);
    CHECK(transition_prediction.awaiting_completion);
    REQUIRE(navigated.publication->resident_room_prediction);
    CHECK(navigated.publication->resident_room_prediction->room ==
          make_id<core::RoomIdTag>("hall"));
    CHECK(std::ranges::any_of(
        navigated.publication->resident_room_prediction->actions, [](const auto& action) {
            const auto* fallback = std::get_if<core::VerbDefaultProgramRef>(&action.program);
            return fallback != nullptr && fallback->verb == make_id<core::VerbIdTag>("look");
        }));
    const auto onward = std::ranges::find_if(
        navigated.publication->prediction_context.prospective_room_entries, [](const auto& root) {
            return root.source_room == make_id<core::RoomIdTag>("hall") &&
                   root.target_room == make_id<core::RoomIdTag>("start");
        });
    REQUIRE(onward != navigated.publication->prediction_context.prospective_room_entries.end());
    REQUIRE(onward->source_exit);
    CHECK(*onward->source_exit == make_id<core::RoomExitIdTag>("south-exit"));
    REQUIRE(navigated.publication->gameplay_ui.room);
    CHECK(navigated.publication->gameplay_ui.room->room == make_id<core::RoomIdTag>("hall"));
    CHECK(navigated.publication->gameplay_ui.room->description.empty());
    CHECK(session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{70}});
    REQUIRE(std::ranges::distance(session->presentation_state().background_overrides()) == 1);
    CHECK(session->presentation_state().background_overrides().front().background.color ==
          "#123456");
    CHECK(std::none_of(navigated.publication->presentation.layouts.begin(),
                       navigated.publication->presentation.layouts.end(), [](const auto& layout) {
                           const auto* overlay =
                               std::get_if<core::RoomOverlayLayoutMountKey>(&layout.key);
                           return overlay != nullptr &&
                                  overlay->room == make_id<core::RoomIdTag>("start");
                       }));
    CHECK(std::any_of(navigated.publication->presentation.layouts.begin(),
                      navigated.publication->presentation.layouts.end(), [](const auto& layout) {
                          const auto* overlay =
                              std::get_if<core::RoomOverlayLayoutMountKey>(&layout.key);
                          return overlay != nullptr &&
                                 overlay->room == make_id<core::RoomIdTag>("hall");
                      }));

    SECTION("host admission failure restores the source Room and permits another attempt")
    {
        const auto operation = navigation->common.id;
        presentation.status = {core::CheckpointStatusRevision::from_number(5), {}};
        session->settle_presentation_publication(operation, false);
        CHECK(session->presentation_state().flow_stack().empty());
        CHECK_FALSE(session->presentation_state().blocker());
        CHECK(std::get<core::RoomMode>(session->presentation_state().mode()).room ==
              make_id<core::RoomIdTag>("start"));
        CHECK(session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{7}});
        CHECK(session->presentation_state().background_overrides().empty());

        auto retried = session->dispatch(core::RuntimeInputMessage{
            core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit")}});
        for (const auto& diagnostic : retried.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(retried.diagnostics.empty());
        REQUIRE(retried.presentation_predecessor);
        CHECK(*retried.presentation_predecessor == entered.publication->presentation);
        REQUIRE(presentation.presentation_operations.size() == 2);
        CHECK(std::get<core::RoomNavigationTransitionOperation>(
                  presentation.presentation_operations.back())
                  .common.id != operation);
    }
    SECTION("host admission keeps the destination and completion runs the after hooks")
    {
        session->settle_presentation_publication(navigation->common.id, true);

        auto navigation_during_transition = session->dispatch(core::RuntimeInputMessage{
            core::NavigateRoomInput{make_id<core::RoomExitIdTag>("return-exit")}});
        CHECK(navigation_during_transition.disposition ==
              runtime::RuntimeInputDisposition::Unhandled);
        CHECK(navigation_during_transition.diagnostics.empty());

        presentation.status = {core::CheckpointStatusRevision::from_number(5), {}};
        auto navigation_completed = session->dispatch(core::RuntimeInputMessage{
            core::CompletePresentationInput{navigation->common.id, navigation->completion.owner,
                                            navigation->completion.blocker}});
        REQUIRE(navigation_completed.diagnostics.empty());
        CHECK(session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{8}});
        REQUIRE(navigation_completed.publication);
        REQUIRE(navigation_completed.publication->gameplay_ui.room);
        CHECK(navigation_completed.publication->gameplay_ui.room->room ==
              make_id<core::RoomIdTag>("hall"));
        CHECK(navigation_completed.publication->gameplay_ui.room->description == "Hall");
        CHECK(navigation_completed.publication->gameplay_ui.can_continue);
    }
}

TEST_CASE("Cut Room navigation waits for admission and rolls back precommit writes")
{
    auto project = make_animated_room_project("cut-admission.json", true);
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    REQUIRE(scripts.execute("function initialize_fixture() end\n"
                            "function can_leave_start() return true end\n"
                            "function before_leave_start() end\n"
                            "function hall_description() return 'Hall' end\n"
                            "function key_label() return 'Key' end\n"
                            "function tower_open() return true end\n",
                            "cut-admission-startup"));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    const auto count = make_id<core::PropertyIdTag>("count");
    const auto start = make_id<core::RoomIdTag>("start");
    const auto hall = make_id<core::RoomIdTag>("hall");
    const auto entered = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(entered.diagnostics.empty());
    REQUIRE(entered.publication);
    REQUIRE(session->gateway().global_property(count).value() ==
            core::RuntimeValue{std::int64_t{7}});
    presentation.defer_operation_publication = true;
    auto navigate = [&] {
        return session->dispatch(core::RuntimeInputMessage{
            core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit")}});
    };
    const auto candidate = navigate();
    REQUIRE(candidate.diagnostics.empty());
    REQUIRE(presentation.last_candidate_operation);
    const auto operation = *presentation.last_candidate_operation;
    CHECK(presentation.presentation_operations.empty());
    CHECK_FALSE(candidate.presentation_predecessor);
    CHECK(session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{70}});
    REQUIRE(candidate.publication);
    REQUIRE(std::ranges::distance(session->presentation_state().background_overrides()) == 1);
    CHECK(session->presentation_state().background_overrides().front().background.color ==
          "#123456");
    CHECK(session
              ->dispatch(
                  core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}})
              .disposition == runtime::RuntimeInputDisposition::Unhandled);
    SECTION("rejected candidate restores source and permits retry")
    {
        REQUIRE(session->settle_presentation_publication(operation, false));
        CHECK(std::get<core::RoomMode>(session->presentation_state().mode()).room == start);
        CHECK(session->presentation_state().room_visits(hall) == 0);
        CHECK(session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{7}});
        CHECK(session->presentation_state().background_overrides().empty());
        presentation.defer_operation_publication = false;
        REQUIRE(navigate().diagnostics.empty());
        CHECK(std::get<core::RoomMode>(session->presentation_state().mode()).room == hall);
        CHECK(session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{8}});
    }
    SECTION("admission allows after-enter to execute")
    {
        REQUIRE(session->settle_presentation_publication(operation, true));
        presentation.defer_operation_publication = false;
        REQUIRE(session
                    ->dispatch(core::RuntimeInputMessage{
                        core::AdvanceTimeInput{std::chrono::milliseconds{0}}})
                    .diagnostics.empty());
        CHECK(std::get<core::RoomMode>(session->presentation_state().mode()).room == hall);
        CHECK(session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{8}});
    }
}

TEST_CASE("reentrant public runtime dispatch is rejected without disturbing the outer operation")
{
    auto project = make_immediate_audio_project("reentrant-dispatch.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&sources}));
    prepare_project_scripts(scripts, project);
    FakePresentationRuntime presentation;
    core::TypedMemorySaveSlotStore saves;
    auto created =
        test_support::create_runtime_session(project, scripts, presentation, saves, "en");
    REQUIRE(created);
    auto session = std::move(created).value();
    presentation.reentrant_session = session.get();

    auto started = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(presentation.nested_dispatch);
    CHECK(presentation.nested_dispatch->disposition == runtime::RuntimeInputDisposition::Failed);
    REQUIRE(presentation.nested_dispatch->diagnostics.size() == 1);
    CHECK(presentation.nested_dispatch->diagnostics.front().code == "runtime.reentrant_dispatch");
    REQUIRE(started.publication);
}

TEST_CASE("typed runtime session reports unhandled operations deterministically")
{
    Fixture fixture;
    auto continued = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(continued.disposition == runtime::RuntimeInputDisposition::Unhandled);
    CHECK(has_output_kind(continued, DispatchArtifactKind::Publication));
}

TEST_CASE("typed runtime session returns playback observations beside one coherent publication")
{
    Fixture fixture;
    auto begun = fixture.session->dispatch(core::RuntimeInputMessage{core::BeginPlaybackInput{}});
    REQUIRE(begun.publication);
    REQUIRE_FALSE(fixture.presentation.reconciled_snapshots.empty());
    CHECK(fixture.presentation.reconciled_snapshots.back() == begun.publication->presentation);
    REQUIRE(begun.events.size() == 3);
    CHECK(std::all_of(begun.events.begin(), begun.events.end(), [](const auto& event) {
        return std::holds_alternative<runtime::ObservationEvent>(event);
    }));
    CHECK(begun.publication->observations.values.size() == 3);
    CHECK(std::holds_alternative<core::CheckpointRuntimeObservation>(
        begun.publication->observations.values.back()));
}

TEST_CASE("runtime notifications are ordered events and require no acknowledgement")
{
    Fixture fixture;
    REQUIRE(fixture.session->gateway().request_notification("first"));
    REQUIRE(fixture.session->gateway().request_notification("second"));
    auto drained = fixture.session->dispatch(core::RuntimeInputMessage{core::BeginPlaybackInput{}});
    REQUIRE(drained.diagnostics.empty());
    std::vector<std::string> notifications;
    for (const auto& event : drained.events) {
        if (const auto* notification = std::get_if<runtime::NotificationEvent>(&event))
            notifications.push_back(notification->message);
    }
    CHECK(notifications == std::vector<std::string>{"first", "second"});
    CHECK(fixture.session->pending_command_count() == 0);
}

TEST_CASE("runtime events retain order while script audio is accepted directly")
{
    Fixture fixture;
    REQUIRE(fixture.session->gateway().request_notification("before"));
    REQUIRE(fixture.session->gateway().request_audio(
        core::compiled::AudioAction::Play, core::compiled::AudioPurpose::SoundEffect,
        make_id<core::AssetIdTag>("audio-voice"), std::chrono::milliseconds{0}, false, 1.0, false));
    REQUIRE(fixture.session->gateway().request_notification("after"));

    auto drained = fixture.session->dispatch(core::RuntimeInputMessage{core::BeginPlaybackInput{}});
    REQUIRE(drained.diagnostics.empty());
    REQUIRE(fixture.presentation.audio_operations.size() == 1);
    std::vector<std::string> notifications;
    for (const auto& event : drained.events) {
        if (const auto* notification = std::get_if<runtime::NotificationEvent>(&event))
            notifications.push_back(notification->message);
    }
    CHECK(notifications == std::vector<std::string>{"before", "after"});
}

TEST_CASE(
    "runtime script API routes load through session replacement without kernel-owned closures")
{
    Fixture fixture;
    const auto count = make_id<core::PropertyIdTag>("count");
    REQUIRE(execute_session_lua(
        fixture, "local ok, err = Game.set_prop('count', 12); assert(ok and err == nil)",
        "script-api-before-reset"));
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{12}});
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}})
                .diagnostics.empty());

    const auto slot = core::TypedSaveSlotId::manual(7);
    REQUIRE(execute_session_lua(fixture, "local ok = Game.save(7); assert(ok)",
                                "script-api-queued-save"));
    CHECK_FALSE(fixture.saves.has_slot(slot).value());
    auto drained =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    CHECK(fixture.saves.has_slot(slot).value());
    CHECK_FALSE(fixture.session->take_checkpoint_save_outcomes().empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = Game.restart({scenario='rooms', nested={7, Data.null}}); "
        "assert(ok and err == nil)",
        "script-api-queued-restart"));
    auto reset_request =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(reset_request.diagnostics.empty());
    REQUIRE(reset_request.session_replacement_request);
    const auto* requested_reset =
        std::get_if<core::ResetRuntimeInput>(&*reset_request.session_replacement_request);
    REQUIRE(requested_reset);
    CHECK_FALSE(requested_reset->show_title);
    const core::PersistableValue expected_context{core::PersistableValue::Object{
        {"nested",
         core::PersistableValue{core::PersistableValue::Array{
             core::PersistableValue{std::int64_t{7}}, core::PersistableValue{std::monostate{}}}}},
        {"scenario", core::PersistableValue{std::string("rooms")}}}};
    CHECK(requested_reset->startup_context == expected_context);
    commit_reset_candidate(fixture);
    REQUIRE(execute_session_lua(
        fixture, "local ok, err = Game.set_prop('count', 21); assert(ok and err == nil)",
        "script-api-after-reset"));
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{21}});

    REQUIRE(execute_session_lua(fixture, "local ok = Game.load(7); assert(ok)",
                                "script-api-queued-load"));
    auto load_request =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(load_request.diagnostics.empty());
    REQUIRE(load_request.session_replacement_request);
    const auto* requested_load =
        std::get_if<core::LoadRuntimeInput>(&*load_request.session_replacement_request);
    REQUIRE(requested_load);
    CHECK(requested_load->slot == slot);
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{21}});

    commit_load_candidate(fixture, slot);
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{12}});
}

TEST_CASE("runtime script API remains attached when a requested load candidate fails")
{
    Fixture fixture;
    const auto bad_slot = core::TypedSaveSlotId::manual(9);
    REQUIRE(fixture.saves.write_slot(bad_slot, "not a valid typed save"));

    REQUIRE(execute_session_lua(fixture, "local ok, err = Game.load(9); assert(ok and err == nil)",
                                "script-api-failed-load-request"));
    auto requested = fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(requested.diagnostics.empty());
    REQUIRE(requested.session_replacement_request);
    auto failed = runtime::RuntimeSession::restore(
        fixture.project, fixture.script_port, test_support::presentation_model(),
        fixture.presentation, fixture.saves, bad_slot, "en", fixture.runtime_budget);
    REQUIRE_FALSE(failed);

    REQUIRE(execute_session_lua(
        fixture, "local ok, err = Game.set_prop('count', 33); assert(ok and err == nil)",
        "script-api-after-failed-load"));
    const auto count = make_id<core::PropertyIdTag>("count");
    REQUIRE(fixture.session->gateway().global_property(count));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{33}});
}

TEST_CASE("runtime script API lowers indexed navigation to the current stable exit ID")
{
    Fixture fixture;
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    const auto& started_view = published_view(started);
    REQUIRE(started_view.room);
    REQUIRE(started_view.room->room.text() == "start");
    REQUIRE(started_view.room->exits.size() == 1);
    CHECK(started_view.room->exits.front().exit.text() == "north-exit");

    auto invalid =
        execute_session_lua(fixture,
                            "local ok, err = Game.navigate(-1); assert(not ok and err ~= nil)\n"
                            "ok, err = Game.navigate(1); assert(not ok and err ~= nil)",
                            "script-api-navigation-range");
    REQUIRE(invalid);

    REQUIRE(execute_session_lua(fixture,
                                "local ok, err = Game.navigate(0); assert(ok and err == nil)",
                                "script-api-navigation"));
    auto drained =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(drained.diagnostics.empty());
    const auto& drained_view = published_view(drained);
    REQUIRE(drained_view.room);
    CHECK(drained_view.room->room.text() == "hall");
}

TEST_CASE(
    "runtime script API drains commands queued by Lua reached during the same outer operation")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "save-on-leave-hooks"},
             {"source",
              jsoncons::json::object(
                  {{"kind", "inline-lua"},
                   {"source",
                    "return { before_leave = function() "
                    "local ok, err = Game.save(8); assert(ok and err == nil) end }"}})}}));
        for (auto& room : document["definitions"]["rooms"].array_range()) {
            if (room["id"] != "start")
                continue;
            for (auto& hook : room["scriptHooks"].array_range()) {
                if (hook["hook"] != "before-leave")
                    continue;
                hook["handler"] = jsoncons::json::object(
                    {{"module",
                      jsoncons::json::object({{"kind", "script"}, {"id", "save-on-leave-hooks"}})},
                     {"export", "before_leave"}});
            }
        }
    });
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}})
                .diagnostics.empty());
    const auto slot = core::TypedSaveSlotId::manual(8);

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    CHECK_FALSE(fixture.saves.has_slot(slot).value());
    REQUIRE(execute_session_lua(fixture,
                                "local ok, err = Game.navigate(0); assert(ok and err == nil)",
                                "script-api-nested-command-navigation"));
    auto drained =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(drained.diagnostics.empty());
    CHECK(fixture.saves.has_slot(slot).value());
    CHECK_FALSE(fixture.session->take_checkpoint_save_outcomes().empty());
}

TEST_CASE("runtime script API routes autosave and rejects malformed interaction bindings")
{
    Fixture fixture("interaction-program.json");
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}})
                .diagnostics.empty());
    REQUIRE(execute_session_lua(fixture,
                                "local ok, err = Game.run_action('use', { target = 5 })\n"
                                "assert(not ok and err ~= nil)\n"
                                "ok, err = Game.autosave()\n"
                                "assert(ok and err == nil)",
                                "script-api-validation"));

    CHECK_FALSE(fixture.saves.has_slot(core::TypedSaveSlotId::autosave()).value());
    auto queued =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(queued.diagnostics.empty());
    CHECK_FALSE(fixture.saves.has_slot(core::TypedSaveSlotId::autosave()).value());
    CHECK_FALSE(has_output_kind(queued, DispatchArtifactKind::SaveOutcome));

    auto promoted =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(promoted.diagnostics.empty());
    CHECK(fixture.saves.has_slot(core::TypedSaveSlotId::autosave()).value());
    CHECK_FALSE(has_output_kind(promoted, DispatchArtifactKind::SaveOutcome));
    const auto outcomes = fixture.session->take_checkpoint_save_outcomes();
    REQUIRE_FALSE(outcomes.empty());
    CHECK(std::holds_alternative<core::CheckpointWriteSucceeded>(outcomes.back()));
}

TEST_CASE("runtime script API uses owner-qualified Feature subjects and Properties")
{
    Fixture fixture("interaction-program.json");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(published_view(started).room);

    REQUIRE(execute_session_lua(
        fixture,
        "local value, present, err = noveltea.properties.get_feature('room', 'start', 'door', "
        "'enabled')\n"
        "assert(present and value == true and err == nil)\n"
        "local ok\n"
        "ok, err = noveltea.properties.set_feature('room', 'start', 'door', 'enabled', false)\n"
        "assert(ok and err == nil)\n"
        "value, present, err = noveltea.properties.get_feature('room', 'start', 'door', "
        "'enabled')\n"
        "assert(present and value == false and err == nil)\n"
        "ok, err = noveltea.properties.unset_feature('room', 'start', 'door', 'enabled')\n"
        "assert(ok and err == nil)\n"
        "ok, err = Game.run_action('inspect', {target={kind='feature', ownerKind='room', "
        "ownerId='start', featureId='door'}})\n"
        "assert(ok and err == nil)",
        "script-api-feature"));
    auto drained = fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(drained.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = Game.run_action('inspect', {target={kind='feature', ownerKind='unknown', "
        "ownerId='start', featureId='door'}})\n"
        "assert(not ok and err ~= nil)",
        "script-api-feature-invalid-owner"));
}

TEST_CASE("runtime Lua rejects the retired Item Stack API surface")
{
    Fixture fixture;
    REQUIRE(execute_session_lua(
        fixture,
        "assert(noveltea.item_stacks == nil)\n"
        "assert(noveltea.properties.get_item_stack == nil)\n"
        "local ok = pcall(function() return noveltea.item_stacks.get('coins') end)\n"
        "assert(not ok)",
        "retired-item-stack-api"));
}

TEST_CASE("runtime script API teardown leaves inert bindings without a stale target")
{
    Fixture fixture;
    fixture.session.reset();
    REQUIRE(fixture.runtime.execute("local value, present, variable_error = Game.prop('count')\n"
                                    "local ok, save_error = Game.save(1)\n"
                                    "teardown_inert = value == nil and not present and "
                                    "type(variable_error) == 'string' and not ok and "
                                    "type(save_error) == 'string'",
                                    "script-api-after-teardown"));
    auto cleared = fixture.runtime.evaluate_bool("teardown_inert", "script-api-after-teardown");
    REQUIRE(cleared);
    CHECK(cleared.value());
}

TEST_CASE("runtime Lua random state is deterministic across save load and invalid ranges")
{
    Fixture fixture;
    REQUIRE(
        execute_session_lua(fixture,
                            "local ok, err = noveltea.random.seed(77); assert(ok and err == nil)\n"
                            "random_first = assert(noveltea.random.integer(-20, 20))",
                            "typed-random-seed"));
    REQUIRE(dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}})
                .diagnostics.empty());
    REQUIRE(execute_session_lua(fixture, "local ok, err = Game.save(12); assert(ok and err == nil)",
                                "typed-random-save"));
    (void)dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});

    REQUIRE(execute_session_lua(
        fixture,
        "random_expected = assert(noveltea.random.integer(-20, 20))\n"
        "local before = assert(noveltea.random.number())\n"
        "local value, err = noveltea.random.integer(5, 4); assert(value == nil and err ~= nil)\n"
        "random_after_invalid = assert(noveltea.random.number())",
        "typed-random-after-save"));
    auto expected = fixture.runtime.evaluate("random_expected", "typed-random-expected");
    REQUIRE(expected);

    REQUIRE(
        execute_session_lua(fixture, "local ok = Game.load(12); assert(ok)", "typed-random-load"));
    auto load_request =
        fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(load_request.diagnostics.empty());
    REQUIRE(load_request.session_replacement_request);
    commit_load_candidate(fixture, core::TypedSaveSlotId::manual(12));
    REQUIRE(execute_session_lua(fixture,
                                "random_restored = assert(noveltea.random.integer(-20, 20))",
                                "typed-random-restored"));
    auto restored = fixture.runtime.evaluate("random_restored", "typed-random-restored-value");
    REQUIRE(restored);
    CHECK(restored.value() == expected.value());

    REQUIRE(execute_session_lua(
        fixture,
        "noveltea.random.seed(991)\n"
        "local value, err = noveltea.random.integer(2, 1); assert(value == nil and err ~= nil)\n"
        "random_after_failure = assert(noveltea.random.integer(1, 1000))\n"
        "noveltea.random.seed(991)\n"
        "random_without_failure = assert(noveltea.random.integer(1, 1000))",
        "typed-random-atomic"));
    auto atomic = fixture.runtime.evaluate_bool("random_after_failure == random_without_failure",
                                                "typed-random-atomic-result");
    REQUIRE(atomic);
    CHECK(atomic.value());

    REQUIRE(execute_session_lua(
        fixture,
        "math.randomseed(31337); math_random = math.random(1, 100000)\n"
        "noveltea.random.seed(31337); typed_random = assert(noveltea.random.integer(1, 100000))",
        "typed-math-random"));
    auto math_matches =
        fixture.runtime.evaluate_bool("math_random == typed_random", "typed-math-random-result");
    REQUIRE(math_matches);
    CHECK(math_matches.value());
}

TEST_CASE("runtime Lua Map activation and layout controls use typed state and validated navigation")
{
    Fixture fixture;
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    const auto& started_view = published_view(started);
    REQUIRE(started_view.room);
    CHECK(started_view.room->room.text() == "start");

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.layouts.set('custom', 'hud-assets'); assert(ok and err == nil)",
        "typed-map-layout"));
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    const auto& view = published_view(flushed);
    REQUIRE(view.maps.size() == 1);
    CHECK(view.maps.front().map.text() == "house");
    REQUIRE(view.scene == std::nullopt);
    auto layout_value = fixture.session->gateway().layout(core::compiled::LayoutSlot::Custom);
    REQUIRE(layout_value);
    REQUIRE(layout_value.value());
    CHECK(*layout_value.value() == core::LayoutId::create("hud-assets").value());
    CHECK(flushed.publication.has_value());

    auto stopped = fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(stopped.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.map.activate('missing', 'start-hall'); assert(not ok and err ~= "
        "nil)\n"
        "ok, err = noveltea.layouts.set('custom', 'missing'); assert(not ok and err ~= nil)\n"
        "assert(noveltea.layouts.get('custom') == 'hud-assets')\n"
        "ok, err = noveltea.map.activate('house', 'start-hall'); assert(ok and err == nil)",
        "typed-map-layout-atomic"));
    auto navigated =
        fixture.session->dispatch(core::RuntimeInputMessage{core::BeginPlaybackInput{}});
    REQUIRE(navigated.diagnostics.empty());
    CHECK(fixture.session->pending_command_count() == 0);
    const auto& navigated_view = published_view(navigated);
    REQUIRE(navigated_view.room);
    CHECK(navigated_view.room->room.text() == "hall");

    REQUIRE(execute_session_lua(
        fixture, "local ok, err = noveltea.layouts.clear('custom'); assert(ok and err == nil)",
        "typed-map-layout-clear"));
    auto cleared = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(cleared.diagnostics.empty());
    auto cleared_layout = fixture.session->gateway().layout(core::compiled::LayoutSlot::Custom);
    REQUIRE(cleared_layout);
    CHECK_FALSE(cleared_layout.value());
    const auto& cleared_view = published_view(cleared);
    REQUIRE(cleared_view.maps.size() == 1);
}

TEST_CASE("runtime Lua environment controls enqueue typed long-lived desired state")
{
    Fixture fixture;
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.set_environment('rain', 'sprite-material', "
        "{owner='session', asset='image-main', stop_key='weather', "
        "plane='world-overlay', order=9, clock='gameplay', scroll_y=0.2, opacity=0.7}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_environment('rain', 'sprite-material', "
        "{owner='session', asset='image-main', stop_key='weather', "
        "plane='world-overlay', order=10, scroll_y=0.3, opacity=0.4}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_environment('mist', 'sprite-material', "
        "{owner='session', stop_key='weather', plane='world-background'}); "
        "assert(ok and err == nil)",
        "typed-presentation-environment"));
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    REQUIRE(flushed.publication);
    const auto find_environment = [](const core::RuntimePresentationSnapshot& snapshot,
                                     std::string_view name) -> const core::MountedStageNode* {
        if (!snapshot.stages)
            return nullptr;
        for (const auto& [key, binding] : snapshot.stages->semantic_bindings) {
            const auto* environment =
                std::get_if<core::PresentationEnvironmentInstanceId>(&binding);
            if (environment && environment->text() == name)
                return core::mounted_stage_node(*snapshot.stages, key);
        }
        return nullptr;
    };
    const auto& presentation = flushed.publication->presentation;
    REQUIRE(core::stage_semantic_counts(presentation.stages.get()).environments == 2);
    const auto* rain = find_environment(presentation, "rain");
    REQUIRE(rain);
    CHECK(rain->canvas.painter_order == 10);
    const auto sprite = std::ranges::find_if(rain->attachments, [](const auto& attachment) {
        return std::holds_alternative<core::Visual>(attachment);
    });
    REQUIRE(sprite != rain->attachments.end());
    const auto& visual = std::get<core::Visual>(*sprite);
    CHECK(visual.scroll_per_second.y == Catch::Approx(0.3));
    REQUIRE(visual.color);
    CHECK(visual.color->a == Catch::Approx(0.4));
    auto environments = fixture.session->presentation_state().presentation_environments();
    CHECK(std::ranges::any_of(environments, [](const auto& value) {
        return value.instance.text() == "rain" && value.stop_key.text() == "weather";
    }));

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.set_environment('invalid', 'sprite-material', "
        "{owner='session', asset='missing'}); assert(ok and err == nil)",
        "typed-presentation-environment-invalid"));
    auto rejected = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    CHECK_FALSE(rejected.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.set_environment('rain', 'sprite-material', "
        "{owner='session', asset='image-main', stop_key='weather', "
        "plane='world-overlay', order=11}); assert(ok and err == nil)",
        "typed-presentation-environment-after-rejection"));
    auto recovered = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(recovered.diagnostics.empty());
    REQUIRE(recovered.publication);
    REQUIRE(core::stage_semantic_counts(recovered.publication->presentation.stages.get())
                .environments == 2);
    CHECK(find_environment(recovered.publication->presentation, "mist"));

    REQUIRE(
        execute_session_lua(fixture,
                            "local ok, err = noveltea.presentation.stop_environments('weather', "
                            "{owner='session'}); assert(ok and err == nil)",
                            "typed-presentation-environment-stop"));
    auto cleared = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(cleared.diagnostics.empty());
    REQUIRE(cleared.publication);
    CHECK(
        core::stage_semantic_counts(cleared.publication->presentation.stages.get()).environments ==
        0);
}

TEST_CASE("runtime Lua Material Parameters and postprocess effects stay semantic and queryable")
{
    Fixture fixture("scene-program.json");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.set_background({owner='session', "
        "material='sprite-material', color='#ffffff'}); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_postprocess('lua-grade', "
        "'scene-postprocess-material', {owner='session', scope='world', order=7, "
        "clock='unscaled-presentation'}); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_material_parameter({kind='postprocess', "
        "instance_id='lua-grade'}, 'scene-postprocess-material', 'u_tint', "
        "{r=0.75,g=0.75,b=0.75,a=1.0}, "
        "{owner='session', clock='unscaled-presentation'}); assert(ok and err == nil)",
        "typed-material-presentation-set"));
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    REQUIRE(flushed.publication);
    REQUIRE(flushed.publication->presentation.material_parameters.size() == 1);
    REQUIRE(flushed.publication->presentation.postprocess_effects.size() == 1);

    REQUIRE(execute_session_lua(
        fixture,
        "local parameter, err = noveltea.presentation.material_parameter({kind='postprocess', "
        "instance_id='lua-grade'}, 'scene-postprocess-material', 'u_tint', "
        "{owner='session'}); assert(parameter ~= nil and err == nil and "
        "parameter.clock == 'unscaled-presentation' and parameter.value.r == 0.75)\n"
        "local effect; effect, err = noveltea.presentation.postprocess('lua-grade', "
        "{owner='session'}); assert(effect ~= nil and err == nil and "
        "effect.material == 'scene-postprocess-material' and effect.scope == 'world' and "
        "effect.order == 7 and effect.clock == 'unscaled-presentation' and "
        "effect.visible == true)",
        "typed-material-presentation-query"));

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.clear_material_parameter({kind='postprocess', "
        "instance_id='lua-grade'}, 'scene-postprocess-material', 'u_tint', "
        "{owner='session'}); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.clear_postprocess('lua-grade', {owner='session'}); "
        "assert(ok and err == nil)",
        "typed-material-presentation-clear"));
    auto cleared = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(cleared.diagnostics.empty());
    CHECK(fixture.session->presentation_state().material_parameters().empty());
    CHECK(fixture.session->presentation_state().postprocess_effects().empty());
}

TEST_CASE("Scene and Lua Stage playback target independent mounted occurrences")
{
    const bool video = GENERATE(false, true);
    Fixture fixture("scene-program.json", {}, [video](jsoncons::json& document) {
        document["resources"]["animations"] =
            core::json_access::parse(
                R"([{"id":"rain","canvas":{"width":64,"height":32},"defaultMotionId":"idle","motions":[{"id":"idle","kind":"sprite-sequence","markers":[],"frames":[{"image":{"kind":"asset","id":"image-main"},"durationMs":100}]}]}])")
                .value();
        document["stages"].push_back(core::json_access::parse(R"({
 "id":"rain-stage","space":"canvas-2d","nodes":[{"id":"camera","camera":{"projection":"canvas-2d"}},
 {"id":"rain","bounds":{"x":0,"y":0,"width":64,"height":32},"visual":{"kind":"animation","animation":{"kind":"animation","id":"rain"},"motionId":null,"playback":null}}],
 "outputs":[{"camera":{"compositionInstances":[],"terminal":["camera"]},"target":{"kind":"viewport"}}]})")
                                         .value());
        if (video) {
            document["resources"]["assets"].push_back(
                core::json_access::parse(
                    R"({"id":"video-source","kind":"video","path":"assets/video/source.mp4","aliases":[]})")
                    .value());
            document["stages"][document["stages"].size() - 1]["nodes"][1]["visual"] =
                core::json_access::parse(
                    R"({"kind":"video","video":{"kind":"asset","id":"video-source"},"startMs":0,"endMs":100,"autoplay":true,"speed":1,"loop":true})")
                    .value();
        }
        document["sessionStages"] =
            core::json_access::parse(
                R"([{"slotId":"left","stage":{"kind":"stage","id":"rain-stage"}},{"slotId":"right","stage":{"kind":"stage","id":"rain-stage"}},{"slotId":"ambient","stage":{"kind":"stage","id":"rain-stage"}}])")
                .value();
        auto& opening = document["definitions"]["scenes"][1];
        opening["program"]["events"] = scene_events(core::json_access::parse(R"([
 {"id":"seek","kind":"stage-playback","owner":"runtime-session","target":{"slotId":"left","address":{"compositionInstances":[],"terminal":["rain"]}},"command":{"action":"seek","timeMs":35}},
 {"id":"seek-right","kind":"stage-playback","owner":"runtime-session","target":{"slotId":"right","address":{"compositionInstances":[],"terminal":["rain"]}},"command":{"action":"seek","timeMs":42}},
 {"id":"pause-right","kind":"stage-playback","owner":"runtime-session","target":{"slotId":"right","address":{"compositionInstances":[],"terminal":["rain"]}},"command":{"action":"pause"}},
 {"id":"hold","kind":"show-text","text":{"markup":"plain","source":{"kind":"inline","text":"Clue"}},"speaker":null,"autosaveSafePoint":false,"wait":"input"},
 {"id":"next","kind":"show-text","text":{"markup":"plain","source":{"kind":"inline","text":"Next"}},"speaker":null,"autosaveSafePoint":false,"wait":"input"}])")
                                                        .value());
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    for (const auto& diag : started.diagnostics)
        UNSCOPED_INFO(diag.code + " " + diag.message);
    REQUIRE(started.diagnostics.empty());
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    REQUIRE(fixture.presentation.playback.at("left").time_ms == 35);
    REQUIRE(execute_session_lua(fixture, R"(
 local function get(slot)
 return assert(noveltea.presentation.stage_playback(slot,{terminal={'rain'}},{owner='session'}))
 end
 local left=get('left')
 local right=get('right')
 assert(left:status().position_ms==35)
 assert(get('ambient'):status())
 assert(left:set_range(10,80) and left:set_speed(2) and left:set_loop(true) and left:seek(35))
 assert(right:set_range(5,95) and right:set_speed(0.5))
 assert(right:seek(70))
 assert(right:pause())
 assert(right:status().state=='paused' and right:status().position_ms==70)
 assert(left:status().state=='playing' and left:status().position_ms==35)
 assert(not right:seek_frame(-1))
 assert(not left:set_speed(0))
 assert(not noveltea.presentation.stage_playback('missing',{terminal={'rain'}},{owner='session'}))
 saved_playback=left
 )",
                                "stage-playback"));
    // Manual saves use the latest settled checkpoint. The backend has advanced past the seek.
    fixture.presentation.playback.at("left").time_ms = 45;
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{std::chrono::seconds{1}})
                .diagnostics.empty());
    const auto slot = core::TypedSaveSlotId::manual(37);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    const auto encoded = fixture.saves.read_slot(slot);
    REQUIRE(encoded);
    const auto decoded =
        core::decode_save_state_text(fixture.project, encoded.value(), "stage-playback");
    REQUIRE(decoded);
    REQUIRE(decoded.value().controlled_playback.size() == 2);
    auto invalid = decoded.value();
    invalid.controlled_playback.begin()->second.range = StageMotionRange{50, 40};
    CHECK_FALSE(core::encode_save_state_text(fixture.project, invalid));
    ScriptRuntime load_runtime;
    REQUIRE(load_runtime.initialize({&fixture.sources}));
    prepare_project_scripts(load_runtime, fixture.project);
    RecordingScriptPort load_scripts{load_runtime};
    FakePresentationRuntime loaded;
    auto restored = runtime::RuntimeSession::restore(
        fixture.project, load_scripts, test_support::presentation_model(), loaded, fixture.saves,
        slot, "en", fixture.runtime_budget);
    REQUIRE(restored);
    REQUIRE(restored.value()->publish_initial_state().diagnostics.empty());
    REQUIRE_FALSE(loaded.reconciled_snapshots.empty());
    const auto& controls = loaded.reconciled_snapshots.back().stages->controlled_playback;
    REQUIRE(controls.size() == 2);
    for (const auto& [key, value] : controls) {
        if (key.mount.slot.text() == "left")
            CHECK(value ==
                  ControlledStagePlayback{45, 2, false, false, true, StageMotionRange{10, 80}});
        else {
            CHECK(key.mount.slot.text() == "right");
            CHECK(value ==
                  ControlledStagePlayback{70, 0.5, true, false, false, StageMotionRange{5, 95}});
        }
    }
    REQUIRE(dispatch_settled(*fixture.session, core::ContinueInput{}).diagnostics.empty());
    const auto* target =
        fixture.session->checkpoint_service().rollback_history().backward_target(1);
    REQUIRE(target);
    ScriptRuntime rollback_runtime;
    REQUIRE(rollback_runtime.initialize({&fixture.sources}));
    prepare_project_scripts(rollback_runtime, fixture.project);
    RecordingScriptPort rollback_scripts{rollback_runtime};
    FakePresentationRuntime rewound;
    auto rollback = fixture.session->prepare_rollback_candidate(target->id, rollback_scripts,
                                                                rewound, fixture.saves);
    REQUIRE(rollback);
    REQUIRE(rollback.value()->publish_initial_state().diagnostics.empty());
    REQUIRE_FALSE(rewound.reconciled_snapshots.empty());
    const auto& prior = rewound.reconciled_snapshots.back().stages->controlled_playback;
    REQUIRE(prior.size() == 2);
    for (const auto& [key, value] : prior) {
        const bool left = key.mount.slot.text() == "left";
        CHECK(value.time_ms == (left ? 35 : 42));
        CHECK(value.paused == !left);
        CHECK_FALSE(value.range);
    }
    fixture.presentation.playback.erase("left");
    REQUIRE(execute_session_lua(
        fixture, "local ok,err=saved_playback:pause(); assert(not ok and err)", "stale-playback"));
}

TEST_CASE("runtime Lua motion selection settles into owner-scoped semantic desired presentation")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        document["resources"]["animations"] =
            noveltea::core::json_access::parse(
                R"([{"id":"key-motion","canvas":{"width":64,"height":32},"defaultMotionId":"idle","motions":[{"id":"idle","kind":"sprite-sequence","markers":[{"id":"open","timeMs":50}],"frames":[{"image":{"kind":"asset","id":"image-main"},"durationMs":100}]}]}])")
                .value();
        auto key =
            std::ranges::find_if(document["definitions"]["interactables"].array_range().begin(),
                                 document["definitions"]["interactables"].array_range().end(),
                                 [](const auto& value) { return value["id"] == "key"; });
        REQUIRE(key != document["definitions"]["interactables"].array_range().end());
        (*key)["presentation"]["visual"] =
            noveltea::core::json_access::parse(
                R"({"kind":"animation","animation":{"kind":"animation","id":"key-motion"},"motionId":null,"playback":null})")
                .value();
    });
    REQUIRE(fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto motion_script = execute_session_lua(
        fixture,
        "local policy = {['repeat']='loop', rate=0.5, clock='unscaled-presentation', "
        "initial_marker='open', loop_range={start='open', ['end']='end'}}\n"
        "local ok, err = noveltea.presentation.set_motion_selection({kind='interactable', "
        "id='key'}, 'idle', policy, {owner='session'}); assert(ok, tostring(err))\n"
        "ok, err = noveltea.presentation.set_motion_selection({kind='actor', id='key'}, 'idle', "
        "policy, {owner='session'}); assert(not ok and err ~= nil)\n"
        "policy['repeat'] = 'once'; ok, err = "
        "noveltea.presentation.set_motion_selection({kind='interactable', id='key'}, 'idle', "
        "policy, {owner='session'}); assert(not ok and err ~= nil); policy['repeat'] = 'loop'\n"
        "policy.elapsedMs = 10; ok, err = "
        "noveltea.presentation.set_motion_selection({kind='interactable', id='key'}, 'idle', "
        "policy, {owner='session'}); assert(not ok and err ~= nil); policy.elapsedMs = nil\n"
        "policy.rate = 0; ok, err = "
        "noveltea.presentation.set_motion_selection({kind='interactable', id='key'}, 'idle', "
        "policy, {owner='session'}); assert(not ok and err ~= nil)",
        "typed-motion-selection-set");
    if (!motion_script)
        FAIL_CHECK(motion_script.error().message);
    REQUIRE(motion_script);
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    REQUIRE(fixture.session->presentation_state().motion_selections().size() == 1);
    CHECK(fixture.session->presentation_state().motion_selections().front().policy.initial_marker ==
          "open");
    REQUIRE(fixture.session->presentation_state().motion_selections().front().policy.loop_range);
    CHECK(fixture.session->presentation_state()
              .motion_selections()
              .front()
              .policy.loop_range->start == "open");
    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.clear_motion_selection({kind='interactable', "
        "id='key'}, {owner='session'}); assert(ok and err == nil)",
        "typed-motion-selection-clear"));
    flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    CHECK(fixture.session->presentation_state().motion_selections().empty());
}

TEST_CASE("runtime finite video motion uses prepared media endpoint instead of sprite frames")
{
    const auto prepare_project = [](jsoncons::json& document) {
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "video-source"},
                                    {"kind", "video"},
                                    {"path", "assets/video/source.mp4"},
                                    {"aliases", jsoncons::json::array()}}));
        document["resources"]["animations"] =
            noveltea::core::json_access::parse(
                R"([{"id":"key-motion","canvas":{"width":64,"height":32},"defaultMotionId":"idle","motions":[{"id":"idle","kind":"video","video":{"kind":"asset","id":"video-source"},"markers":[{"id":"middle","timeMs":50}]}]}])")
                .value();
        auto key =
            std::ranges::find_if(document["definitions"]["interactables"].array_range().begin(),
                                 document["definitions"]["interactables"].array_range().end(),
                                 [](const auto& value) { return value["id"] == "key"; });
        REQUIRE(key != document["definitions"]["interactables"].array_range().end());
        (*key)["presentation"]["visual"] =
            noveltea::core::json_access::parse(
                R"({"kind":"animation","animation":{"kind":"animation","id":"key-motion"},"motionId":null,"playback":null})")
                .value();
    };
    const auto media_duration = [](const core::AnimationId& animation,
                                   const core::AnimationMotionId& motion,
                                   std::string_view locale) -> std::optional<std::uint64_t> {
        if (animation.text() == "key-motion" && motion.text() == "idle")
            return locale == "es" ? 301 : 167;
        return std::nullopt;
    };
    Fixture fixture("comprehensive.json", {}, prepare_project, media_duration);
    REQUIRE(fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const runtime::MotionRequest motion{make_id<core::InteractableInstanceIdTag>("key"),
                                        *core::AnimationMotionId::create("idle").value_if(),
                                        {.repeat = core::MotionRepeat::Once,
                                         .rate = 1.0,
                                         .clock = core::LayoutClockDomain::Gameplay,
                                         .initial_marker = "middle"},
                                        std::nullopt,
                                        false,
                                        true};
    const bool translated = GENERATE(false, true);
    if (translated)
        REQUIRE(fixture.session->commit_locale("es").diagnostics.empty());
    const auto requested = fixture.session->gateway().request_motion(motion);
    const std::string request_error = requested ? "" : requested.error().front().message;
    INFO(request_error);
    REQUIRE(requested);
    auto updated = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(updated.diagnostics.empty());
    REQUIRE_FALSE(fixture.presentation.presentation_operations.empty());
    const auto* operation = std::get_if<core::PlayMotionOperation>(
        &fixture.presentation.presentation_operations.back());
    REQUIRE(operation);
    CHECK(operation->common.duration == std::chrono::milliseconds{translated ? 251 : 117});
    CHECK(operation->motion == motion.motion);

    Fixture unavailable("comprehensive.json", {}, prepare_project);
    REQUIRE(unavailable.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                .diagnostics.empty());
    const auto rejected = unavailable.session->gateway().request_motion(motion);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().front().code == "runtime.motion_request_invalid");
    const auto selection = execute_session_lua(
        unavailable,
        "local ok, err = noveltea.presentation.set_motion_selection({kind='interactable', "
        "id='key'}, 'idle', {['repeat']='loop', rate=1, clock='gameplay', initial_marker='middle', "
        "loop_range={start='middle', ['end']='end'}}, {owner='session'}); "
        "assert(ok, tostring(err))",
        "typed-video-motion-selection");
    const std::string selection_error = selection ? "" : selection.error().message;
    INFO(selection_error);
    REQUIRE(selection);
    const auto settled = unavailable.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    for (const auto& diagnostic : settled.diagnostics)
        WARN(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(settled.diagnostics.empty());
    REQUIRE(unavailable.session->presentation_state().motion_selections().size() == 1);
    CHECK(unavailable.session->presentation_state()
              .motion_selections()
              .front()
              .policy.loop_range->end == "end");
}

TEST_CASE("rejected host publication of an awaited Lua motion cancels the suspended script")
{
    const auto prepare_project = [](jsoncons::json& document) {
        document["resources"]["assets"].push_back(
            jsoncons::json::object({{"id", "video-source"},
                                    {"kind", "video"},
                                    {"path", "assets/video/source.mp4"},
                                    {"aliases", jsoncons::json::array()}}));
        document["resources"]["animations"] =
            noveltea::core::json_access::parse(
                R"([{"id":"key-motion","canvas":{"width":64,"height":32},"defaultMotionId":"idle","motions":[{"id":"idle","kind":"video","video":{"kind":"asset","id":"video-source"},"markers":[{"id":"middle","timeMs":50}]}]}])")
                .value();
        auto key =
            std::ranges::find_if(document["definitions"]["interactables"].array_range().begin(),
                                 document["definitions"]["interactables"].array_range().end(),
                                 [](const auto& value) { return value["id"] == "key"; });
        REQUIRE(key != document["definitions"]["interactables"].array_range().end());
        (*key)["presentation"]["visual"] =
            noveltea::core::json_access::parse(
                R"({"kind":"animation","animation":{"kind":"animation","id":"key-motion"},"motionId":null,"playback":null})")
                .value();
        // Cancellation advances to closing. Keep its background to one Visual attachment.
        document["definitions"]["scenes"][0]["stage"]["background"]["color"] = nullptr;
        auto& opening = document["definitions"]["scenes"][1];
        opening["stage"] = jsoncons::json::object(
            {{"kind", "staged-room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
        opening["program"]["events"] = scene_events(jsoncons::json::array(
            {jsoncons::json::object({{"id", "publish-stage"},
                                     {"kind", "wait-duration"},
                                     {"durationMs", 10},
                                     {"skippable", true}}),
             jsoncons::json::object(
                 {{"id", "motion-lua"},
                  {"kind", "run-lua"},
                  {"autosaveSafePoint", false},
                  {"mayYield", true},
                  {"source",
                   "local ok, err = noveltea.presentation.play_motion_and_wait('key', 'idle', "
                   "{['repeat']='once', rate=1, clock='gameplay'}); assert(ok, tostring(err)); "
                   "Game.set_prop('count', 99)"}}),
             set_global_property_instruction("after-motion", "count", 42)}));
    };
    const auto media_duration = [](const core::AnimationId& animation,
                                   const core::AnimationMotionId& motion,
                                   std::string_view) -> std::optional<std::uint64_t> {
        if (animation.text() == "key-motion" && motion.text() == "idle")
            return 167;
        return std::nullopt;
    };
    Fixture fixture("scene-program.json", {}, prepare_project, media_duration);
    fixture.presentation.defer_operation_publication = true;

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());

    auto triggered = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{10}}});
    for (const auto& diagnostic : triggered.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(triggered.diagnostics.empty());
    REQUIRE(fixture.presentation.presentation_operations.size() == 1);
    const auto* operation = std::get_if<core::PlayMotionOperation>(
        &fixture.presentation.presentation_operations.front());
    REQUIRE(operation);
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::ScriptFlowBlocker>(
        *fixture.session->presentation_state().blocker()));

    CHECK(fixture.session->settle_presentation_publication(operation->common.id, false));
    CHECK_FALSE(fixture.session->presentation_state().blocker());

    auto resumed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    for (const auto& diagnostic : resumed.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(resumed.diagnostics.empty());
    CHECK(
        fixture.session->gateway().global_property(make_id<core::PropertyIdTag>("count")).value() ==
        core::RuntimeValue{std::int64_t{42}});
}

TEST_CASE("runtime Lua Material Parameters support Material Definition and Interactable scopes")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        auto material = std::ranges::find_if(
            document["resources"]["materialInterfaces"].array_range().begin(),
            document["resources"]["materialInterfaces"].array_range().end(),
            [](const auto& value) { return value["id"] == "sprite-material"; });
        REQUIRE(material != document["resources"]["materialInterfaces"].array_range().end());
        (*material)["parameters"].push_back(jsoncons::json::object(
            {{"name", "u_runtime"}, {"type", "float"}, {"rendererBinding", nullptr}}));
        auto alternate = *material;
        alternate["id"] = "alternate-material";
        document["resources"]["materialInterfaces"].push_back(std::move(alternate));
    });
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local opts = {owner='session'}\n"
        "local ok, err = noveltea.presentation.set_material_parameter({kind='material'}, "
        "'sprite-material', 'u_runtime', 0.2, opts); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.bind_material_parameter("
        "{kind='interactable-definition', id='key'}, 'sprite-material', 'u_runtime', "
        "{kind='standard-facet', facet='paint-width'}, opts); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_material_parameter({kind='interactable', id='key'}, "
        "'sprite-material', 'u_runtime', 0.8, opts); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_material_parameter({kind='interactable', id='key'}, "
        "'alternate-material', 'u_runtime', 0.6, opts); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_material_selection("
        "{kind='interactable-definition', id='key'}, 'alternate-material', opts); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_material_selection({kind='interactable', id='key'}, "
        "'sprite-material', opts); assert(ok and err == nil)",
        "typed-scoped-material-parameters-set"));

    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    REQUIRE(fixture.session->presentation_state().material_parameters().size() == 4);
    REQUIRE(fixture.session->presentation_state().material_selections().size() == 2);

    REQUIRE(execute_session_lua(
        fixture,
        "local opts = {owner='session'}\n"
        "local value, err = noveltea.presentation.material_parameter({kind='material'}, "
        "'sprite-material', 'u_runtime', opts); assert(err == nil and value.value == 0.2)\n"
        "value, err = noveltea.presentation.material_parameter("
        "{kind='interactable-definition', id='key'}, 'sprite-material', 'u_runtime', opts); "
        "assert(err == nil and value.binding.kind == 'standard-facet' and "
        "value.binding.facet == 'paint-width')\n"
        "value, err = noveltea.presentation.material_parameter({kind='interactable', id='key'}, "
        "'sprite-material', 'u_runtime', opts); assert(err == nil and value.value == 0.8)\n"
        "local selection; selection, err = noveltea.presentation.material_selection("
        "{kind='interactable-definition', id='key'}, opts); "
        "assert(err == nil and selection.material == 'alternate-material')\n"
        "selection, err = noveltea.presentation.material_selection({kind='interactable', "
        "id='key'}, "
        "opts); assert(err == nil and selection.material == 'sprite-material')",
        "typed-scoped-material-parameters-query"));

    REQUIRE(execute_session_lua(
        fixture,
        "local opts = {owner='session'}\n"
        "local ok, err = noveltea.presentation.clear_material_selection("
        "{kind='interactable', id='key'}, opts); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.clear_material_selection("
        "{kind='interactable-definition', id='key'}, opts); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.clear_material_parameter("
        "{kind='interactable', id='key'}, 'sprite-material', 'u_runtime', opts); "
        "assert(ok and err == nil)",
        "typed-scoped-material-parameters-clear"));
    flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    REQUIRE(fixture.session->presentation_state().material_parameters().size() == 3);
    CHECK(fixture.session->presentation_state().material_selections().empty());
    REQUIRE(execute_session_lua(
        fixture,
        "local value, err = noveltea.presentation.material_parameter("
        "{kind='interactable', id='key'}, 'sprite-material', 'u_runtime', {owner='session'}); "
        "assert(value == nil and err == nil)",
        "typed-scoped-material-parameters-cleared-query"));
}

TEST_CASE("runtime Lua Material integers enforce the exact float-backed ABI boundary")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        auto& interfaces = document["resources"]["materialInterfaces"];
        auto material = std::ranges::find_if(
            interfaces.array_range().begin(), interfaces.array_range().end(),
            [](const auto& value) { return value["id"] == "sprite-material"; });
        REQUIRE(material != interfaces.array_range().end());
        (*material)["parameters"].push_back(jsoncons::json::object(
            {{"name", "u_index"}, {"type", "int"}, {"rendererBinding", nullptr}}));
    });
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local opts = {owner='session'}\n"
        "local ok, err = noveltea.presentation.set_material_parameter({kind='material'}, "
        "'sprite-material', 'u_index', 16777216, opts); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_material_parameter({kind='material'}, "
        "'sprite-material', 'u_index', 16777217, opts); assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.presentation.set_material_parameter({kind='material'}, "
        "'sprite-material', 'u_index', -16777217, opts); assert(not ok and err ~= nil)",
        "typed-material-integer-range"));
}

namespace {
void add_model_playback_stage(jsoncons::json& document)
{
    document["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "model-prop"},
                                {"kind", "model"},
                                {"path", "assets/.prepared-models/model-prop/model.ntpm"},
                                {"aliases", jsoncons::json::array()}}));
    document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"model-world","space":"world-3d","nodes":[
            {"id":"prop","model":{"asset":{"kind":"asset","id":"model-prop"},"scene":0,
              "ozzClipCount":2,"structureHash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
              "excludedClips":[1],"clipKeys":{"open":0,"excluded":1},"nodeKeys":{"door":0},
              "playbackCatalog":{"nodeCount":1,"writableNodes":[0],"clips":[
                {"duration":2,"channels":[{"node":0,"property":"translation"}]},
                {"duration":1,"channels":[{"node":0,"property":"scale"}]}]},
              "clips":[{"clip":0,"loopMode":"ping-pong","rate":1,"paused":false,"clock":"gameplay"}]}},
            {"id":"camera","camera":{"projection":"perspective-3d"}}
          ],"outputs":[{"camera":{"compositionInstances":[],"terminal":["camera"]},"target":{"kind":"viewport"}}]
        })")
                                     .value());
}

// Expression-only VRMA keeps these semantic tests independent of a GPU
// or Ozz archive. The prepared-pose and backend suites certify the actual
// evaluator and CPU-only asset admission separately.
void add_humanoid_playback_catalog(jsoncons::json& document)
{
    document["resources"]["assets"].push_back(jsoncons::json::object(
        {{"id", "model-motion"},
         {"kind", "model"},
         {"path", "assets/.prepared-models/model-motion/model.ntpm"},
         {"aliases", jsoncons::json::array()},
         {"modelVrm",
          jsoncons::json::object({{"animationOnly", true}, {"hasBoneTracks", false}})}}));
    auto& catalog = document.at("stages")
                        .at(document.at("stages").size() - 1)
                        .at("nodes")
                        .at(0)
                        .at("model")
                        .at("playbackCatalog");
    catalog["vrmExpressionKeys"] = jsoncons::json::array({"happy"});
    catalog["externalClips"]["model-motion"] = noveltea::core::json_access::parse(R"([
      {"duration":2,"channels":[],"expressionChannels":["happy"],"lookAt":true}
    ])")
                                                   .value();
    catalog["externalClipKeys"]["model-motion"]["Happy"] = 0;
    catalog["externalClipDependencies"] = jsoncons::json::array({"model-motion"});
}

jsoncons::json model_playback_mounts()
{
    return noveltea::core::json_access::parse(R"([
          {"slotId":"left","stage":{"kind":"stage","id":"model-world"}},
          {"slotId":"right","stage":{"kind":"stage","id":"model-world"}}
        ])")
        .value();
}

jsoncons::json model_instruction(const char* id, const char* action, const char* slot)
{
    return jsoncons::json::object(
        {{"id", id},
         {"kind", "model-playback"},
         {"owner", "invocation"},
         {"action", action},
         {"clip", "open"},
         {"target", jsoncons::json::object(
                        {{"slotId", slot},
                         {"address", jsoncons::json::object(
                                         {{"compositionInstances", jsoncons::json::array()},
                                          {"terminal", jsoncons::json::array({"prop"})}})}})}});
}

const core::ModelPlayback& playback_at(const TypedRuntimeSession& session, std::string_view slot)
{
    const auto& playback = session.presentation_state().model_playback_state();
    const auto found = std::ranges::find_if(
        playback, [&](const auto& item) { return item.first.mount.slot.text() == slot; });
    REQUIRE(found != playback.end());
    return found->second;
}

void bind_test_model_pose_source(FakePresentationRuntime& presentation,
                                 core::ModelMorphPose defaults = {})
{
    auto model = std::make_shared<core::PreparedModel>();
    model->nodes.resize(1);
    model->scenes = {{"world", {0}}};
    model->clips.resize(2);
    const auto bounds = std::make_shared<std::vector<std::optional<core::PreparedModelBounds>>>();
    presentation.model_pose_source =
        [model, bounds, defaults = std::move(defaults)](const core::StageSnapshot& snapshot) {
            core::ModelPoseInputMap result;
            for (const auto& stage : snapshot.stages)
                for (const auto& node : stage.nodes)
                    if (std::ranges::any_of(node.attachments, [](const auto& attachment) {
                            return std::holds_alternative<core::Model>(attachment);
                        })) {
                        auto pose = core::sample_model_pose_inputs(
                            snapshot, node, model, bounds,
                            [](auto, auto, float seconds) {
                                return core::ModelClipPose{{.position = Vec3{seconds, 0, 0}}};
                            },
                            {}, defaults);
                        REQUIRE(pose);
                        result.emplace(node.occurrence, std::move(pose).value());
                    }
            return result;
        };
}
} // namespace

TEST_CASE("Runtime tracked Model clickability reconstructs after Load and semantic Replay",
          "[model-motion]")
{
    bool bound_track = false;
    SECTION("Durable gameplay Model Clip") {}
    SECTION("Durable gameplay Model Motion Track") { bound_track = true; }
    const auto amend = [&](jsoncons::json& document) {
        add_model_playback_stage(document);
        auto& prop = document["stages"][document["stages"].size() - 1]["nodes"][0];
        prop["transform"] =
            jsoncons::json::object({{"position", jsoncons::json::array({0, 0, -6})}});
        prop["model"]["playbackCatalog"]["nodeParents"] = jsoncons::json::array({nullptr});
        prop["model"]["clips"][0]["loopMode"] = "once";
        if (bound_track) {
            prop["model"].erase("clips");
            document["motionTracks"] = noveltea::core::json_access::parse(R"([
                {"id":"open-door","durationMs":2000,"loop":"ping-pong","clock":"gameplay",
                 "root":{"type":"keyframes","durationMs":2000,"target":"self","modelNode":"door",
                    "property":"position","frames":[{"timeMs":0,"value":[0,0,0]},
                                                   {"timeMs":2000,"value":[2,0,0]}]}}
            ])")
                                           .value();
            prop["motion"] = jsoncons::json::object(
                {{"track",
                  jsoncons::json::object({{"kind", "motion-track"}, {"id", "open-door"}})}});
        }
        prop["inputRegions"] = noveltea::core::json_access::parse(R"([
            {"id":"handle","modelNode":"door","shape":"rect",
             "rect":{"x":-0.25,"y":-0.25,"width":0.5,"height":0.5}}
        ])")
                                   .value();
        auto& mounts = document["roomStageMounts"]["start"];
        auto& bindings = mounts[0]["regionBindings"];
        bindings.erase(
            std::remove_if(bindings.array_range().begin(), bindings.array_range().end(),
                           [](const auto& entry) { return entry["regionId"] == "north-door"; }),
            bindings.array_range().end());
        mounts.push_back(noveltea::core::json_access::parse(R"(
            {"slotId":"main","stage":{"kind":"stage","id":"model-world"},
             "regionBindings":[{"node":{"compositionInstances":[],"terminal":["prop"]},
             "regionId":"handle","target":{"kind":"exit","exitId":"north-exit"}}]}
        )")
                             .value());
    };
    const core::compiled::ResolvedHotspotTarget target = core::compiled::RoomExitRef{
        make_id<core::RoomIdTag>("start"), make_id<core::RoomExitIdTag>("north-exit")};
    const auto check = [](const auto& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    const auto witness = [&](TypedRuntimeSession& session) {
        const auto clickable = session.spatial_clickability(target);
        REQUIRE(clickable.verdict == core::SpatialClickabilityVerdict::Verified);
        REQUIRE(clickable.witness);
        return *clickable.witness;
    };
    Fixture fixture("interaction-program.json", {}, amend);
    bind_test_model_pose_source(fixture.presentation);
    check(dispatch_settled(*fixture.session, core::StartRuntimeInput{}));
    const auto initial = witness(*fixture.session);
    check(dispatch_settled(*fixture.session,
                           core::AdvanceTimeInput{std::chrono::milliseconds{1000}}));
    const auto live = witness(*fixture.session);
    CHECK(live.x > initial.x);
    REQUIRE(execute_session_lua(fixture, "assert(Game.pause())", "model-motion-pause"));
    check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
    check(
        dispatch_settled(*fixture.session, core::AdvanceTimeInput{std::chrono::milliseconds{500}}));
    CHECK(witness(*fixture.session) == live);
    REQUIRE(execute_session_lua(fixture, "assert(Game.resume())", "model-motion-resume"));
    check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
    if (bound_track) {
        const auto& phases = fixture.session->presentation_state().model_motion_phases();
        REQUIRE(phases.size() == 1);
        CHECK(phases.begin()->second.elapsed_us == 1000000);
        CHECK(phases.begin()->second.track.id.text() == "open-door");
    }
    const auto slot = core::TypedSaveSlotId::manual(1);
    check(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}));
    commit_load_candidate(fixture, slot);
    CHECK(witness(*fixture.session) == live);
    if (bound_track)
        CHECK(fixture.session->presentation_state()
                  .model_motion_phases()
                  .begin()
                  ->second.elapsed_us == 1000000);
    check(dispatch_settled(
        *fixture.session,
        core::NavigateRoomInput{std::get<core::compiled::RoomExitRef>(target).exit_id}));
    REQUIRE(fixture.session->presentation_state().room_visit());
    CHECK(fixture.session->presentation_state().room_visit()->room.text() == "hall");

    Fixture replay("interaction-program.json", {}, amend);
    bind_test_model_pose_source(replay.presentation);
    check(dispatch_settled(*replay.session, core::StartRuntimeInput{}));
    check(replay.session->dispatch(core::BeginPlaybackInput{}));
    for (unsigned i = 0; i < 4; ++i)
        check(dispatch_settled(*replay.session,
                               core::AdvanceTimeInput{std::chrono::milliseconds{250}}));
    CHECK(witness(*replay.session) == live);
    if (bound_track)
        CHECK(
            replay.session->presentation_state().model_motion_phases().begin()->second.elapsed_us ==
            1000000);
    check(dispatch_settled(
        *replay.session,
        core::NavigateRoomInput{std::get<core::compiled::RoomExitRef>(target).exit_id}));
    REQUIRE(replay.session->presentation_state().room_visit());
    CHECK(replay.session->presentation_state().room_visit()->room.text() == "hall");
    check(replay.session->dispatch(core::EndPlaybackInput{}));
}

TEST_CASE("Stage Controller Model queries and commits preserve callback and durable boundaries",
          "[model-controller]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        document["sessionStages"] = model_playback_mounts();
        auto& prop = document["stages"][document["stages"].size() - 1]["nodes"][0];
        auto& catalog = prop["model"]["playbackCatalog"];
        catalog["morphChannels"] =
            jsoncons::json::array({jsoncons::json::object({{"node", 0}, {"target", 0}}),
                                   jsoncons::json::object({{"node", 0}, {"target", 1}})});
        catalog["morphKeys"]["smile"] = jsoncons::json(catalog.at("morphChannels"));
        prop["controller"] = jsoncons::json::object(
            {{"script", jsoncons::json::object({{"kind", "script"}, {"id", "controller"}})}});
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto snapshot = started.publication->stages;
    const core::MountedStageNode* left = nullptr;
    const core::MountedStageNode* right = nullptr;
    for (const auto& stage : snapshot->stages)
        for (const auto& node : stage.nodes)
            if (node.authored.path.back().text() == "prop") {
                if (stage.key.slot.text() == "left")
                    left = &node;
                if (stage.key.slot.text() == "right")
                    right = &node;
            }
    REQUIRE(left);
    REQUIRE(right);
    auto prepared = std::make_shared<core::PreparedModel>();
    prepared->scenes = {{"world", {0}}};
    prepared->nodes.resize(1);
    prepared->nodes[0].local[12] = 2;
    prepared->clips.resize(2);
    auto bounds = std::make_shared<std::vector<std::optional<core::PreparedModelBounds>>>();
    core::StageEvaluationSamples samples;
    for (auto* target : {left, right}) {
        auto input = std::make_shared<core::ModelPoseInputs>(
            core::ModelPoseInputs{prepared,
                                  bounds,
                                  {},
                                  {},
                                  [](std::span<const std::byte>, std::uint32_t count, float time) {
                                      core::ModelClipPose pose(count);
                                      pose[0].position = Vec3{6 + time, 0, 0};
                                      return std::optional{pose};
                                  }});
        input->morph_defaults = {{{0, 0}, .25f}, {{0, 1}, .125f}};
        samples.model_pose_inputs[target->occurrence] = std::move(input);
    }
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    auto context = std::make_shared<StageControllerContext>(left->occurrence, &fixture.project);
    const auto invoked = controllers.invoke_controller_callback(
        environment.value(),
        {.source = R"(
            local root = assert(__nt_controller_ctx:root())
            door = assert(root:model_node("door"))
            assert(not root:model_node("absent"))
            assert(root:morph_weight("smile") == 0.25)
            assert(root:node_visibility("door") == true)
            local missing, err = root:morph_weight("missing")
            assert(missing == nil and type(err) == "string")
            local ok, why = root:set_morph_weight("smile", 5)
            assert(ok == false and type(why) == "string")
            assert(root:set_morph_weight("smile", 0.5))
            assert(root:morph_weight("smile") == 0.5)
            assert(root:set_morph_weight("missing", 0) == false)
            assert(root:set_node_visibility("door", false))
            assert(root:node_visibility("door") == false)
            assert(root:set_node_visibility("door", "false") == false)
            assert(root:set_node_visibility("missing", false) == false)
            assert(root:commit_morph_weight("smile", 0.75))
            assert(root:commit_node_visibility("door", false))
            assert(door:local_matrix()[13] == 2)
            assert(root:model_clip({action="play", clip="open"}))
            assert(door:local_matrix()[13] == 6)
            assert(root:model_clip({action="seek", clip="open", seconds=1}))
            assert(door:local_matrix()[13] == 7)
            assert(not root:model_clip({action="play", clip="excluded", replace=true}))
            assert(door:local_matrix()[13] == 7)
            assert(root:model_clip({action="stop", clip="open"}))
            assert(door:local_matrix()[13] == 2)
            assert(root:set_position(10, 0, 0))
            assert(door:set_position(4, 0, 0))
            assert(door:local_matrix()[13] == 4)
            assert(door:world_matrix()[13] == 14)
            assert(not door:set_scale(0, 1, 1))
            assert(door:world_matrix()[13] == 14)
            assert(door:commit_transform())
            assert(root:commit_model_clip({action="seek", clip="open", seconds=1}))
            assert(root:commit_model_clip({action="pause", clip="open"}))
            assert(not root:commit_model_clip({action="play", clip="excluded"}))
        )",
         .chunk_name = "controller-model"},
        issuer, core::ControllerCommandBatchInput{left->occurrence, left->key, {}}, context,
        snapshot.get(), &samples);
    if (!invoked)
        UNSCOPED_INFO(invoked.error().message);
    REQUIRE(invoked);
    REQUIRE(invoked.value().batch);
    CHECK(invoked.value().batch->commands.size() == 5);
    CHECK_FALSE(context->model_pose(left->occurrence, 0)); // Outside callback.
    CHECK(context->samples().at(left->occurrence).model_clip_morphs ==
          core::ModelMorphPose{{{0, 0}, .5f}, {{0, 1}, .5f}});
    const auto before = fixture.session->presentation_state().model_playback_state();
    CHECK(before.at(left->key).overrides().empty());
    CHECK(before.at(left->key).morph_weights().empty());
    CHECK(before.at(left->key).node_visibility().empty());
    auto second = std::make_shared<StageControllerContext>(left->occurrence, &fixture.project);
    second->begin(*snapshot, samples, {});
    REQUIRE(second->model_pose(left->occurrence, 0));
    CHECK(second->model_pose(left->occurrence, 0)->world[12] == 2);
    CHECK_FALSE(second->model_pose(right->occurrence, 0));
    second->end();
    merge_controller_samples(samples.controllers, context->samples());
    second->begin(*snapshot, samples, {});
    REQUIRE(second->model_pose(left->occurrence, 0));
    CHECK(second->model_pose(left->occurrence, 0)->world[12] == 14);
    CHECK_FALSE(second->commit_model_node(left->occurrence, 0));
    second->end();
    const auto read_only = controllers.invoke_controller_callback(
        environment.value(),
        {.source = R"(
            local root = assert(__nt_controller_ctx:root())
            assert(root:commit_morph_weight("smile", 1) == false)
            assert(root:commit_node_visibility("door", true) == false)
            assert(root:set_morph_weight("smile", -0.5))
            assert(root:morph_weight("smile") == -0.5)
            assert(root:set_node_visibility("door", true))
            assert(root:node_visibility("door") == true)
        )",
         .chunk_name = "controller-model-read-only"},
        issuer, std::nullopt, second, snapshot.get(), &samples);
    if (!read_only)
        UNSCOPED_INFO(read_only.error().message);
    REQUIRE(read_only);
    CHECK_FALSE(read_only.value().batch);
    auto accepted = dispatch_settled(*fixture.session, *invoked.value().batch);
    REQUIRE(accepted.diagnostics.empty());
    const auto& committed = fixture.session->presentation_state().model_playback_state();
    REQUIRE(committed.at(left->key).overrides().contains(0));
    CHECK(committed.at(left->key).morph_weights().at("smile") == .75);
    CHECK_FALSE(committed.at(left->key).node_visibility().at(0));
    CHECK(committed.at(left->key).overrides().at(0).transform.position == Vec3{4, 0, 0});
    const auto entry = committed.at(left->key).find_clip(0);
    REQUIRE(entry);
    CHECK(committed.at(left->key).time(*entry) == 1);
    CHECK(committed.at(left->key).entries().at(*entry).request.paused);
    CHECK(committed.at(right->key) == before.at(right->key));
    const auto saved = committed.at(left->key).save_snapshot();
    const auto slot = core::TypedSaveSlotId::manual(1);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    context->retire();
    CHECK(context->samples().empty());
    commit_load_candidate(fixture, slot);
    CHECK(playback_at(*fixture.session, "left").save_snapshot() == saved);
}

TEST_CASE("Durable Model Controller batches reconstruct through semantic Rollback",
          "[model-controller]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        document["sessionStages"] = model_playback_mounts();
        auto& prop = document["stages"][document["stages"].size() - 1]["nodes"][0];
        prop["controller"] = jsoncons::json::object(
            {{"script", jsoncons::json::object({{"kind", "script"}, {"id", "controller"}})}});
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
        auto& opening = document["definitions"]["scenes"][1];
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
        opening["program"]["events"] =
            scene_events(jsoncons::json::array({text("first"), text("second"), text("third")}));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const auto check = [](const auto& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    const auto settle = [&](std::uint64_t id) {
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        for (unsigned tick = 0; tick < 16 && !history.find(id); ++tick)
            check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
        REQUIRE(history.find(id));
    };
    auto start = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    check(start);
    settle(1);
    REQUIRE(start.publication);
    REQUIRE(start.publication->stages);
    const auto snapshot = start.publication->stages;
    const core::MountedStageNode* prop = nullptr;
    for (const auto& stage : snapshot->stages)
        if (stage.key.slot.text() == "left")
            for (const auto& node : stage.nodes)
                if (node.authored.path.back().text() == "prop")
                    prop = &node;
    REQUIRE(prop);
    const auto apply = [&](float x, double time) {
        using Action = core::compiled::ModelPlaybackAction;
        core::compiled::ModelPlaybackCommand move{
            .target = {prop->key.mount.slot, prop->key.address}};
        move.action = Action::OverrideNode;
        move.node = std::uint32_t{0};
        move.transform = core::TransformOverride{};
        move.transform->position = Vec3{x, 0, 0};
        core::compiled::ModelPlaybackCommand seek{.target = move.target};
        seek.action = Action::Seek;
        seek.clip = std::uint32_t{0};
        seek.seconds = time;
        auto pause = seek;
        pause.action = Action::Pause;
        pause.seconds.reset();
        check(dispatch_settled(
            *fixture.session,
            core::ControllerCommandBatchInput{
                prop->occurrence,
                prop->key,
                {core::ControllerModelCommand{prop->occurrence, prop->key, move},
                 core::ControllerModelCommand{prop->occurrence, prop->key, seek},
                 core::ControllerModelCommand{prop->occurrence, prop->key, pause}}}));
    };
    apply(4, .5);
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(2);
    const auto saved = playback_at(*fixture.session, "left").save_snapshot();
    REQUIRE(saved.overrides.contains(0));
    CHECK(saved.overrides.at(0).transform.position == Vec3{4, 0, 0});
    apply(8, 1.5);
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(3);
    CHECK(playback_at(*fixture.session, "left").save_snapshot() != saved);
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
    check(rewound.value()->publish_initial_state());
    CHECK(playback_at(*rewound.value(), "left").save_snapshot() == saved);
}

TEST_CASE("Stage Controller Model spawning selects pinned subtrees and charges weighted budgets",
          "[model-controller]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        document["sessionStages"] = model_playback_mounts();
        auto& prop = document["stages"][document["stages"].size() - 1]["nodes"][0];
        prop["controller"] = noveltea::core::json_access::parse(R"({
            "script":{"kind":"script","id":"controller"},
            "maxTransientNodes":4,
            "dependencies":{"models":[{"kind":"asset","id":"model-prop"}]}
        })")
                                 .value();
        auto other = jsoncons::json(document["stages"][document["stages"].size() - 1]);
        other["id"] = "model-world-right";
        other["nodes"][0]["controller"].erase("dependencies");
        document["stages"].push_back(std::move(other));
        document["sessionStages"][1]["stage"]["id"] = "model-world-right";
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
        auto& asset = document["resources"]["assets"][document["resources"]["assets"].size() - 1];
        auto model = noveltea::core::json_access::parse(R"({
            "asset":{"kind":"asset","id":"model-prop"},"scene":0,"activeNodeCount":3,
            "ozzClipCount":2,"structureHash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
            "clipKeys":{"open":0,"excluded":1},"nodeKeys":{"door":0,"knob":1,"other":2},
            "textures":[{"slot":0,"channel":"baseColor","image":{"kind":"asset","id":"image-main"}}],
            "playbackCatalog":{"nodeCount":3,"writableNodes":[0,1,2],
                "nodeParents":[null,0,null],"clips":[
                {"duration":2,"channels":[{"node":0,"property":"translation"}]},
                {"duration":1,"channels":[{"node":2,"property":"scale"}]}]}
        })")
                         .value();
        asset["modelSpawn"] = jsoncons::json::object(
            {{"defaultScene", 0},
             {"sourceRevision", "sha256:" + std::string(64, 'a')},
             {"scenes",
              jsoncons::json::array({jsoncons::json::object(
                  {{"name", "world"},
                   {"model", model},
                   {"roots", jsoncons::json::array({0, 2})},
                   {"nodeMaterials", noveltea::core::json_access::parse(R"([
                 {"node":0,"slots":[0]},{"node":1,"slots":[]},{"node":2,"slots":[]}
             ])")
                                         .value()},
                   {"rootKeys", jsoncons::json::object({{"door", 0}, {"knob", 1}, {"other", 2}})},
                   {"unlitMaterials", jsoncons::json::array()},
                   {"textureKeys", jsoncons::json::object({{"paint", 0}})}})})}});
        auto second = jsoncons::json(asset["modelSpawn"]["scenes"][0]);
        second["model"]["scene"] = 1;
        asset["modelSpawn"]["scenes"].push_back(std::move(second));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto snapshot = started.publication->stages;
    const core::MountedStageNode* left = nullptr;
    const core::MountedStageNode* right = nullptr;
    for (const auto& stage : snapshot->stages)
        for (const auto& node : stage.nodes)
            if (node.authored.path.back().text() == "prop") {
                if (stage.key.slot.text() == "left")
                    left = &node;
                if (stage.key.slot.text() == "right")
                    right = &node;
            }
    REQUIRE(left);
    REQUIRE(right);
    const auto* graph = fixture.project.feature_contract();
    REQUIRE(graph);
    const auto allowlist = graph->controller_allowlist(*snapshot, left->occurrence);
    REQUIRE(allowlist);
    const auto image = core::AssetId::create("image-main").value();
    CHECK_FALSE(allowlist.value().admitted.contains(image));
    CHECK(allowlist.value().readiness.resources.contains(image));
    CHECK(allowlist.value().readiness.required_features.contains("model-3d-ozz"));
    const auto denied_scope = graph->controller_allowlist(*snapshot, right->occurrence);
    REQUIRE(denied_scope);
    CHECK_FALSE(
        denied_scope.value().admitted.contains(core::AssetId::create("model-prop").value()));
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    const auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    auto prepared = std::make_shared<core::PreparedModel>();
    prepared->scenes = {{"world", {0, 2}}, {"world", {0, 2}}};
    prepared->nodes.resize(3);
    prepared->nodes[0].children = {1};
    prepared->nodes[1].local[12] = 3;
    auto bounds = std::make_shared<std::vector<std::optional<core::PreparedModelBounds>>>();
    core::StageSnapshot published = *snapshot;
    core::ModelPoseInputMap inputs;
    bool reject = false;
    std::size_t admissions = 0;
    auto forest =
        std::make_shared<StageControllerTransientForest>([&](const core::StageSnapshot& candidate) {
            using Result = core::Result<void, core::Diagnostics>;
            if (reject)
                return Result::failure({{"test.reject", "Injected admission failure"}});
            ++admissions;
            published = candidate;
            inputs.clear();
            for (const auto& stage : candidate.stages)
                for (const auto& node : stage.nodes)
                    if (node.transient)
                        inputs.emplace(node.occurrence,
                                       std::make_shared<core::ModelPoseInputs>(
                                           core::ModelPoseInputs{prepared, bounds, {}, {}}));
            return Result::success();
        });
    forest->set_model_pose_lookup([&](core::StageOccurrenceId id) {
        const auto found = inputs.find(id);
        return found == inputs.end() ? std::shared_ptr<const core::ModelPoseInputs>{}
                                     : found->second;
    });
    auto context = std::make_shared<StageControllerContext>(left->occurrence, &fixture.project,
                                                            nullptr, forest);
    core::StageEvaluationSamples samples;
    const auto invoke = [&](std::string source) {
        const auto result = controllers.invoke_controller_callback(
            environment.value(), {.source = std::move(source), .chunk_name = "spawn-model"}, issuer,
            core::ControllerCommandBatchInput{left->occurrence, left->key, {}}, context,
            snapshot.get(), &samples);
        if (!result)
            UNSCOPED_INFO(result.error().message);
        REQUIRE(result);
        CHECK_FALSE((result.value().batch && !result.value().batch->commands.empty()));
    };
    invoke(R"(
        local ctx = __nt_controller_ctx
        local wrong, err = ctx:spawn_model({asset="image-main"})
        assert(not wrong and err == "spatial.resource_not_admitted")
        assert(not ctx:spawn_model({asset="model-prop", scene="missing"}))
        assert(not ctx:spawn_model({asset="model-prop", scene="world"}))
        local stale, reason = ctx:spawn_model({asset="model-prop",sceneOrdinal={index=1,sourceRevision="stale"}})
        assert(not stale and reason == "model.scene_stale")
        local revision = "sha256:" .. string.rep("a", 64)
        assert(not ctx:spawn_model({asset="model-prop",scene="world",sceneOrdinal={index=1,sourceRevision=revision}}))
        assert(not ctx:spawn_model({asset="model-prop",sceneOrdinal={index=1}}))
        assert(not ctx:spawn_model({asset="model-prop",sceneOrdinal={index=1,sourceRevision=revision,extra=true}}))
        assert(not ctx:spawn_model({asset="model-prop", roots={"door","knob"}}))
        assert(not ctx:spawn_model({asset="model-prop", textureOverrides={paint={baseColor="image-main"}}}))
        assert(not ctx:spawn_model({asset="model-prop", materialOverrides={paint={material="not-admitted"}}}))
        assert(not ctx:spawn_model({asset="model-prop", materialOverrides={paint={alphaCutoff=2}}}))
        first = assert(ctx:spawn_model({asset="model-prop",roots={"door"},
            materialOverrides={paint={alphaMode="mask", alphaCutoff=0.25, doubleSided=true}},
            inputRegions={{id="grab",modelNode="knob",shape="box"}}}))
        local knob = assert(first:model_node("knob"))
        assert(knob:local_matrix()[13] == 3)
        assert(not first:model_node("other"))
        assert(knob:set_position(5,0,0))
        assert(knob:local_matrix()[13] == 5)
        assert(not knob:commit_transform())
        second = assert(ctx:spawn_model({asset="model-prop",roots={"door"},sceneOrdinal={index=1,sourceRevision=revision}}))
        local full, why = ctx:spawn_model({asset="model-prop",roots={"other"}})
        assert(not full and why == "spatial.node_limit")
    )");
    CHECK(admissions == 2);
    bool found_override = false;
    for (const auto& stage : published.stages)
        for (const auto& node : stage.nodes)
            if (node.transient)
                for (const auto& attachment : node.attachments)
                    if (const auto* model = std::get_if<core::Model>(&attachment);
                        model && model->material_overrides.contains(0)) {
                        const auto& slot = model->material_overrides.at(0);
                        CHECK(slot.alpha_mode == core::ModelAlphaMode::Mask);
                        CHECK(slot.alpha_cutoff == 0.25f);
                        CHECK(slot.double_sided == true);
                        found_override = true;
                    }
    CHECK(found_override);
    {
        auto other = std::make_shared<StageControllerContext>(right->occurrence, &fixture.project,
                                                              nullptr, forest);
        const auto other_environment = controllers.create_controller_environment();
        REQUIRE(other_environment);
        auto denied = controllers.invoke_controller_callback(
            other_environment.value(),
            {.source = R"(
                local model, err = __nt_controller_ctx:spawn_model({asset="model-prop"})
                assert(not model and err == "spatial.resource_not_admitted")
            )",
             .chunk_name = "cross-controller-spawn"},
            issuer, core::ControllerCommandBatchInput{right->occurrence, right->key, {}}, other,
            snapshot.get(), &samples);
        if (!denied)
            UNSCOPED_INFO(denied.error().message);
        REQUIRE(denied);
        CHECK(admissions == 2);
    }
    {
        auto live_samples = samples;
        live_samples.controllers = context->samples();
        live_samples.model_pose_inputs = inputs;
        const auto stage =
            std::ranges::find(published.stages, left->key.mount, &core::MountedStage::key);
        const auto output = std::ranges::find(published.outputs, left->key.mount,
                                              &core::StageOutputSnapshot::stage);
        REQUIRE(stage != published.stages.end());
        REQUIRE(output != published.outputs.end());
        auto frame = core::evaluate_world_output(*stage, *output, {0, 0, 100, 100},
                                                 published.desired, live_samples);
        REQUIRE(frame);
        REQUIRE(frame.value().regions.size() == 1);
        CHECK(frame.value().regions.front().region.id.text() == "grab");
        // The Controller's disposable joint transform is visual only, even
        // on a transient Model. Explicit tracked geometry uses its rest pose.
        CHECK(frame.value().regions.front().world[12] == 3);
    }
    reject = true;
    const auto before = published;
    invoke(R"(
        assert(not first:destroy())
        assert(first:model_node("knob"))
    )");
    CHECK(published == before);
    reject = false;
    invoke(R"(
        local ctx = __nt_controller_ctx
        assert(first:destroy())
        assert(not first:model_node("knob"))
        third = assert(ctx:spawn_model({asset="model-prop",roots={"other"}}))
    )");
    CHECK(admissions == 4);
    CHECK(fixture.session->presentation_state().model_playback_state().size() == 2);
}

TEST_CASE("Scene Light cues reconstruct through semantic Rollback", "[lighting]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"light-world","space":"world-3d","nodes":[
            {"id":"lamp","light":{"kind":"point"}},
            {"id":"camera","camera":{"projection":"perspective-3d"}}
          ]
        })")
                                         .value());
        document["roomStageMounts"]["start"].push_back(noveltea::core::json_access::parse(R"(
          {"slotId":"lighting","stage":{"kind":"stage","id":"light-world"}}
        )")
                                                           .value());
        auto& opening = document["definitions"]["scenes"][1];
        opening["stage"] = jsoncons::json::object(
            {{"kind", "staged-room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
        auto cue = [](const char* id, float intensity) {
            return jsoncons::json(jsoncons::json::object(
                {{"id", id},
                 {"kind", "set-stage-light"},
                 {"owner", "invocation"},
                 {"target",
                  jsoncons::json::object(
                      {{"slotId", "lighting"},
                       {"address",
                        jsoncons::json::object({{"compositionInstances", jsoncons::json::array()},
                                                {"terminal", jsoncons::json::array({"lamp"})}})}})},
                 {"patch", jsoncons::json::object({{"intensity", intensity}})}}));
        };
        auto line = [](const char* id) {
            return jsoncons::json(jsoncons::json::object(
                {{"id", id},
                 {"kind", "show-text"},
                 {"autosaveSafePoint", true},
                 {"speaker", nullptr},
                 {"text",
                  jsoncons::json::object(
                      {{"markup", "plain"},
                       {"source", jsoncons::json::object({{"kind", "inline"}, {"text", id}})}})},
                 {"wait", "input"}}));
        };
        opening["program"]["events"] = scene_events(jsoncons::json::array(
            {cue("dim", 0.5f), line("first"), cue("bright", 4.f), line("second")}));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const auto check = [](const auto& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    const auto intensity = [](const TypedRuntimeSession& session) {
        const auto& state = session.presentation_state().stage_light_state();
        REQUIRE(state.size() == 1);
        REQUIRE(state.begin()->second.intensity);
        return *state.begin()->second.intensity;
    };
    const auto settle = [&](std::uint64_t id) {
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        for (unsigned tick = 0; tick < 16 && !history.find(id); ++tick)
            check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
        REQUIRE(history.find(id));
    };
    check(dispatch_settled(*fixture.session, core::StartRuntimeInput{}));
    settle(1);
    CHECK(intensity(*fixture.session) == 0.5f);
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(2);
    CHECK(intensity(*fixture.session) == 4.f);
    const auto* target = fixture.session->rollback_target(core::RollbackInput{1});
    REQUIRE(target);
    ScriptRuntime rollback_runtime;
    REQUIRE(rollback_runtime.initialize({&fixture.sources}));
    REQUIRE(rollback_runtime.execute("function key_label() return 'Key' end", "light-rollback"));
    prepare_project_scripts(rollback_runtime, fixture.project);
    RecordingScriptPort rollback_scripts{rollback_runtime};
    FakePresentationRuntime rollback_presentation;
    auto rewound = fixture.session->prepare_rollback_candidate(
        target->id, rollback_scripts, rollback_presentation, fixture.saves);
    REQUIRE(rewound);
    check(rewound.value()->publish_initial_state());
    CHECK(intensity(*rewound.value()) == 0.5f);
}

TEST_CASE("Runtime Lua Light writes merge in order and survive Save Load", "[lighting]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"light-world","space":"world-3d","nodes":[
            {"id":"lamp","light":{"kind":"spot","castShadows":true}},
            {"id":"camera","camera":{"projection":"perspective-3d"}}
          ]
        })")
                                         .value());
        document["sessionStages"] = noveltea::core::json_access::parse(R"([
          {"slotId":"lighting","stage":{"kind":"stage","id":"light-world"}}
        ])")
                                        .value();
    });
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    REQUIRE(execute_session_lua(fixture, R"(
        assert(noveltea.stages.set_light('light-world', 'lamp', {intensity=4}))
        assert(noveltea.stages.set_light('light-world', 'lamp', {enabled=false, range=20}))
        local ok, err = noveltea.stages.set_light('light-world', 'lamp', {outerConeAngleDeg=0})
        assert(not ok and err ~= nil)
        assert(not noveltea.stages.set_light('light-world', 'camera', {enabled=false}))
    )",
                                "stage-light-write"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    const auto& lights = fixture.session->presentation_state().stage_light_state();
    REQUIRE(lights.size() == 1);
    const auto expected = lights.begin()->second;
    CHECK(expected.intensity == 4);
    CHECK(expected.range == 20);
    CHECK(expected.enabled == false);
    const auto slot = core::TypedSaveSlotId::manual(1);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    REQUIRE(execute_session_lua(fixture,
                                "assert(noveltea.stages.set_light('light-world', 'lamp', {}))",
                                "stage-light-clear"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    CHECK(fixture.session->presentation_state().stage_light_state().empty());
    commit_load_candidate(fixture, slot);
    const auto& restored = fixture.session->presentation_state().stage_light_state();
    REQUIRE(restored.size() == 1);
    CHECK(restored.begin()->second == expected);
}

TEST_CASE("Runtime Lua Stage parameter writes merge, survive Save Load and keep explicit zeros",
          "[compositing][deformation]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"effects","space":"canvas-2d","nodes":[
            {"id":"group","flatten":true,"flattenBounds":{"x":0,"y":0,"width":10,"height":10},
             "gridMesh":{"columns":4,"rows":4},"compositing":{"blurRadius":8},
             "deformation":{"kind":"sway","amplitude":5}},
            {"id":"plain"}
          ]
        })")
                                         .value());
        document["sessionStages"] = noveltea::core::json_access::parse(R"([
          {"slotId":"effects","stage":{"kind":"stage","id":"effects"}}
        ])")
                                        .value();
    });
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    REQUIRE(execute_session_lua(fixture, R"(
        local set = noveltea.stages.set_parameters
        assert(set('effects', 'group', {['compositing.blurRadius']=20}))
        assert(set('effects', 'group', {['compositing.blurRadius']=0,
                                        ['deformation.sway.anchor']={x=0.5, y=1}}))
        for _, patch in ipairs({
            {['compositing.blurRadius']=65},
            {['compositing.blurRadius']={x=1, y=1}},
            {['compositing.mask.cutoff']=0.5},
            {['compositing.blendMode']=1},
            {['deformation.sway.anchor']={x=1}},
        }) do
            local ok, err = set('effects', 'group', patch)
            assert(not ok and err ~= nil)
        end
        assert(not set('effects', 'plain', {['compositing.blurRadius']=1}))
    )",
                                "stage-parameter-write"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    const core::StageParameterOverride expected{
        {"compositing.blurRadius", 0.}, {"deformation.sway.anchor", std::array<double, 2>{.5, 1}}};
    const auto& written = fixture.session->presentation_state().stage_parameter_state();
    REQUIRE(written.size() == 1);
    CHECK(written.begin()->second == expected);
    const auto slot = core::TypedSaveSlotId::manual(1);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    REQUIRE(execute_session_lua(fixture,
                                "assert(noveltea.stages.set_parameters('effects', 'group', {}))",
                                "stage-parameter-clear"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    CHECK(fixture.session->presentation_state().stage_parameter_state().empty());
    commit_load_candidate(fixture, slot);
    const auto& restored = fixture.session->presentation_state().stage_parameter_state();
    REQUIRE(restored.size() == 1);
    CHECK(restored.begin()->second == expected);
}

TEST_CASE("Finite Stage parameter Motion commits clamp on semantic skip and replay",
          "[compositing][motion-track]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"effects","space":"canvas-2d","nodes":[
            {"id":"group","flatten":true,"flattenBounds":{"x":0,"y":0,"width":10,"height":10},
             "gridMesh":{"columns":4,"rows":4},"deformation":{"kind":"sway","amplitude":4}}
          ]
        })")
                                         .value());
        document["roomStageMounts"]["start"].push_back(noveltea::core::json_access::parse(R"(
          {"slotId":"effects","stage":{"kind":"stage","id":"effects"}}
        )")
                                                           .value());
        document["motionTracks"] = noveltea::core::json_access::parse(R"([
          {"id":"soften","durationMs":1000,"loop":"once","blend":"additive",
           "root":{"type":"parallel","durationMs":1000,"children":[
             {"type":"keyframes","durationMs":1000,"target":"self","property":"stageParameter",
              "parameter":"deformation.sway.amplitude",
              "frames":[{"timeMs":0,"value":0},{"timeMs":1000,"value":-5}]},
             {"type":"keyframes","durationMs":1000,"target":"self","property":"stageParameter",
              "parameter":"compositing.blurRadius",
              "frames":[{"timeMs":0,"value":0},{"timeMs":1000,"value":100}]}
           ]}}
        ])")
                                       .value();
        auto& opening = document["definitions"]["scenes"][1];
        opening["stage"] = jsoncons::json::object(
            {{"kind", "staged-room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
        const auto motion = noveltea::core::json_access::parse(R"({
            "id":"soften-group","kind":"stage-motion","mode":"once","owner":"invocation",
            "target":{"slotId":"effects","address":{"compositionInstances":[],"terminal":["group"]}},
            "track":{"kind":"record","id":"soften"},"persistence":"commit",
            "await":true,"skippable":true,"playbackRate":1,"clock":"gameplay"
        })")
                                .value();
        const auto line = [](const char* id) {
            return jsoncons::json(jsoncons::json::object(
                {{"id", id},
                 {"kind", "show-text"},
                 {"autosaveSafePoint", true},
                 {"speaker", nullptr},
                 {"text",
                  jsoncons::json::object(
                      {{"markup", "plain"},
                       {"source", jsoncons::json::object({{"kind", "inline"}, {"text", id}})}})},
                 {"wait", "input"}}));
        };
        opening["program"]["events"] = scene_events(jsoncons::json::array(
            {line("first"),
             jsoncons::json::object({{"id", "delay"},
                                     {"kind", "wait-duration"},
                                     {"durationMs", 1000},
                                     {"skippable", true}}),
             motion,
             jsoncons::json::object(
                 {{"id", "barrier"}, {"kind", "wait-input"}, {"skippable", false}}),
             line("second")}));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const auto check = [](const auto& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    const auto settle = [&](std::uint64_t id) {
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        for (unsigned tick = 0; tick < 16 && !history.find(id); ++tick)
            check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
        REQUIRE(history.find(id));
    };
    const auto terminal_patch = [](const TypedRuntimeSession& session) {
        const auto& parameters = session.presentation_state().stage_parameter_state();
        REQUIRE(parameters.size() == 1);
        return parameters.begin()->second;
    };
    check(dispatch_settled(*fixture.session, core::StartRuntimeInput{}));
    settle(1);
    CHECK(fixture.session->presentation_state().stage_parameter_state().empty());
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    check(dispatch_settled(*fixture.session, core::FastForwardInput{}));
    const auto terminal = terminal_patch(*fixture.session);
    // Skip lands on the same constrained values that the last played sample would show.
    CHECK(terminal == core::StageParameterOverride{{"compositing.blurRadius", 64.},
                                                   {"deformation.sway.amplitude", 0.}});
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(2);
    const auto slot = core::TypedSaveSlotId::manual(1);
    check(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}));
    const auto* target = fixture.session->rollback_target(core::RollbackInput{1});
    REQUIRE(target);
    ScriptRuntime replay_runtime;
    REQUIRE(replay_runtime.initialize({&fixture.sources}));
    REQUIRE(
        replay_runtime.execute("function key_label() return 'Key' end", "parameter-motion-replay"));
    prepare_project_scripts(replay_runtime, fixture.project);
    RecordingScriptPort replay_scripts{replay_runtime};
    FakePresentationRuntime replay_presentation;
    auto rewound = fixture.session->prepare_rollback_candidate(target->id, replay_scripts,
                                                               replay_presentation, fixture.saves);
    REQUIRE(rewound);
    check(rewound.value()->publish_initial_state());
    CHECK(rewound.value()->presentation_state().stage_parameter_state().empty());
    check(dispatch_settled(*rewound.value(), core::ReplayPlaybackInput{}));
    check(dispatch_settled(*rewound.value(), core::ContinueInput{}));
    check(dispatch_settled(*rewound.value(), core::FastForwardInput{}));
    CHECK(terminal_patch(*rewound.value()) == terminal);
    check(dispatch_settled(*rewound.value(), core::EndPlaybackInput{}));
    commit_load_candidate(fixture, slot);
    CHECK(terminal_patch(*fixture.session) == terminal);
}

TEST_CASE("Finite Light Motion commits clamp on semantic skip and replay",
          "[lighting][motion-track]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"light-world","space":"world-3d","nodes":[
            {"id":"lamp","light":{"kind":"spot","intensity":4,"range":10,"castShadows":true}},
            {"id":"camera","camera":{"projection":"perspective-3d"}}
          ]
        })")
                                         .value());
        document["roomStageMounts"]["start"].push_back(noveltea::core::json_access::parse(R"(
          {"slotId":"lighting","stage":{"kind":"stage","id":"light-world"}}
        )")
                                                           .value());
        document["motionTracks"] = noveltea::core::json_access::parse(R"([
          {"id":"dim-lamp","durationMs":1000,"loop":"once","blend":"additive",
           "root":{"type":"parallel","durationMs":1000,"children":[
             {"type":"keyframes","durationMs":1000,"target":"self","property":"lightIntensity",
              "frames":[{"timeMs":0,"value":0},{"timeMs":1000,"value":-5}]},
             {"type":"keyframes","durationMs":1000,"target":"self","property":"lightRange",
              "frames":[{"timeMs":0,"value":0},{"timeMs":1000,"value":-20}]}
           ]}}
        ])")
                                       .value();
        auto& opening = document["definitions"]["scenes"][1];
        opening["stage"] = jsoncons::json::object(
            {{"kind", "staged-room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
        const auto motion = noveltea::core::json_access::parse(R"({
            "id":"dim","kind":"stage-motion","mode":"once","owner":"invocation",
            "target":{"slotId":"lighting","address":{"compositionInstances":[],"terminal":["lamp"]}},
            "track":{"kind":"record","id":"dim-lamp"},"persistence":"commit",
            "await":true,"skippable":true,"playbackRate":1,"clock":"gameplay"
        })")
                                .value();
        const auto line = [](const char* id) {
            return jsoncons::json(jsoncons::json::object(
                {{"id", id},
                 {"kind", "show-text"},
                 {"autosaveSafePoint", true},
                 {"speaker", nullptr},
                 {"text",
                  jsoncons::json::object(
                      {{"markup", "plain"},
                       {"source", jsoncons::json::object({{"kind", "inline"}, {"text", id}})}})},
                 {"wait", "input"}}));
        };
        opening["program"]["events"] = scene_events(jsoncons::json::array(
            {line("first"),
             jsoncons::json::object({{"id", "delay"},
                                     {"kind", "wait-duration"},
                                     {"durationMs", 1000},
                                     {"skippable", true}}),
             motion,
             jsoncons::json::object(
                 {{"id", "barrier"}, {"kind", "wait-input"}, {"skippable", false}}),
             line("second")}));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const auto check = [](const auto& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    const auto settle = [&](std::uint64_t id) {
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        for (unsigned tick = 0; tick < 16 && !history.find(id); ++tick)
            check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
        REQUIRE(history.find(id));
    };
    const auto terminal_patch = [](const TypedRuntimeSession& session) {
        const auto& lights = session.presentation_state().stage_light_state();
        REQUIRE(lights.size() == 1);
        return lights.begin()->second;
    };
    check(dispatch_settled(*fixture.session, core::StartRuntimeInput{}));
    settle(1);
    CHECK(fixture.session->presentation_state().stage_light_state().empty());
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    check(dispatch_settled(*fixture.session, core::FastForwardInput{}));
    const auto terminal = terminal_patch(*fixture.session);
    CHECK(terminal.intensity == 0.f);
    CHECK(terminal.range == .001f);
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(2);
    const auto slot = core::TypedSaveSlotId::manual(1);
    check(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}));
    const auto* target = fixture.session->rollback_target(core::RollbackInput{1});
    REQUIRE(target);
    ScriptRuntime replay_runtime;
    REQUIRE(replay_runtime.initialize({&fixture.sources}));
    REQUIRE(replay_runtime.execute("function key_label() return 'Key' end", "light-motion-replay"));
    prepare_project_scripts(replay_runtime, fixture.project);
    RecordingScriptPort replay_scripts{replay_runtime};
    FakePresentationRuntime replay_presentation;
    auto rewound = fixture.session->prepare_rollback_candidate(target->id, replay_scripts,
                                                               replay_presentation, fixture.saves);
    REQUIRE(rewound);
    check(rewound.value()->publish_initial_state());
    CHECK(rewound.value()->presentation_state().stage_light_state().empty());
    check(dispatch_settled(*rewound.value(), core::ReplayPlaybackInput{}));
    check(dispatch_settled(*rewound.value(), core::ContinueInput{}));
    check(dispatch_settled(*rewound.value(), core::FastForwardInput{}));
    CHECK(terminal_patch(*rewound.value()) == terminal);
    check(dispatch_settled(*rewound.value(), core::EndPlaybackInput{}));
    commit_load_candidate(fixture, slot);
    CHECK(terminal_patch(*fixture.session) == terminal);
}

TEST_CASE("Ambient Controller Light commands commit atomically and survive Save Load", "[lighting]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"light-world","space":"world-3d","nodes":[
            {"id":"lamp","light":{"kind":"spot"},
             "controller":{"script":{"kind":"script","id":"light-controller"}}},
            {"id":"camera","camera":{"projection":"perspective-3d"}}
          ]
        })")
                                         .value());
        document["sessionStages"] = noveltea::core::json_access::parse(R"([
          {"slotId":"lighting","stage":{"kind":"stage","id":"light-world"}}
        ])")
                                        .value();
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "light-controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto snapshot = started.publication->stages;
    const auto& lamp = stage_node_named(*snapshot, "lamp");
    auto context = std::make_shared<StageControllerContext>(lamp.occurrence, &fixture.project);
    core::StageEvaluationSamples samples;
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    auto environment = controllers.create_controller_environment();
    REQUIRE(environment);
    auto& gateway = fixture.session->gateway();
    runtime::RuntimeCapabilityIssuer issuer(gateway, gateway.generation());
    auto invoked = controllers.invoke_controller_callback(
        environment.value(),
        {.source = R"(
            local lamp = assert(__nt_controller_ctx:root())
            assert(lamp:commit_light({intensity=3, innerConeAngleDeg=20}))
            assert(not lamp:commit_light({outerConeAngleDeg=10}))
            assert(lamp:commit_light({outerConeAngleDeg=30, range=8}))
            assert(lamp:set_light({intensity=9}))
        )",
         .chunk_name = "ambient-light-controller"},
        issuer, core::ControllerCommandBatchInput{lamp.occurrence, lamp.key, {}}, context,
        snapshot.get(), &samples);
    if (!invoked)
        UNSCOPED_INFO(invoked.error().message);
    REQUIRE(invoked);
    REQUIRE(invoked.value().batch);
    REQUIRE(invoked.value().batch->commands.size() == 2);
    CHECK(fixture.session->presentation_state().stage_light_state().empty());
    auto invalid = *invoked.value().batch;
    invalid.commands.emplace_back(
        core::ControllerLightCommand{lamp.occurrence, lamp.key, {.range = -1.f}});
    CHECK(fixture.session->dispatch(invalid).disposition ==
          runtime::RuntimeInputDisposition::Failed);
    CHECK(fixture.session->presentation_state().stage_light_state().empty());
    REQUIRE(dispatch_settled(*fixture.session, *invoked.value().batch).diagnostics.empty());
    const auto expected = fixture.session->presentation_state().stage_light_state().at(lamp.key);
    CHECK(expected.intensity == 3.f);
    CHECK(expected.range == 8.f);
    CHECK(expected.inner_cone_angle_deg == 20.f);
    CHECK(expected.outer_cone_angle_deg == 30.f);
    CHECK(context->samples().at(lamp.occurrence).light.intensity == 9.f);
    const auto slot = core::TypedSaveSlotId::manual(1);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    context->retire();
    commit_load_candidate(fixture, slot);
    const auto& restored = fixture.session->presentation_state().stage_light_state();
    REQUIRE(restored.size() == 1);
    CHECK(restored.begin()->second == expected);
}

TEST_CASE("Durable Light Controller batches reconstruct through Rollback and Replay", "[lighting]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        document["stages"].push_back(noveltea::core::json_access::parse(R"({
          "id":"light-world","space":"world-3d","nodes":[
            {"id":"lamp","light":{"kind":"point"},
             "controller":{"script":{"kind":"script","id":"light-controller"}}},
            {"id":"camera","camera":{"projection":"perspective-3d"}}
          ]
        })")
                                         .value());
        document["sessionStages"] = noveltea::core::json_access::parse(R"([
          {"slotId":"lighting","stage":{"kind":"stage","id":"light-world"}}
        ])")
                                        .value();
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "light-controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
        auto& opening = document["definitions"]["scenes"][1];
        const auto line = [](const char* id) {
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
        opening["program"]["events"] =
            scene_events(jsoncons::json::array({line("first"), line("second"), line("third")}));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const auto check = [](const auto& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    const auto settle = [&](std::uint64_t id) {
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        for (unsigned tick = 0; tick < 16 && !history.find(id); ++tick)
            check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
        REQUIRE(history.find(id));
    };
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    check(started);
    settle(1);
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto& lamp = stage_node_named(*started.publication->stages, "lamp");
    const auto batch = [&](core::LightOverride patch) {
        return core::ControllerCommandBatchInput{
            lamp.occurrence,
            lamp.key,
            {core::ControllerLightCommand{lamp.occurrence, lamp.key, patch}}};
    };
    const auto light = [](const TypedRuntimeSession& session) {
        const auto& lights = session.presentation_state().stage_light_state();
        REQUIRE(lights.size() == 1);
        return lights.begin()->second;
    };
    check(dispatch_settled(*fixture.session, batch({.intensity = 3.f, .range = 8.f})));
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(2);
    const auto saved = light(*fixture.session);
    const auto changed = batch({.enabled = false, .intensity = 6.f});
    check(dispatch_settled(*fixture.session, changed));
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(3);
    const auto terminal = light(*fixture.session);
    CHECK(terminal != saved);
    CHECK(terminal.range == saved.range);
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
    check(rewound.value()->publish_initial_state());
    CHECK(light(*rewound.value()) == saved);
    check(dispatch_settled(*rewound.value(), core::ReplayPlaybackInput{}));
    auto replay = changed;
    replay.replay_ordinal = 0;
    check(dispatch_settled(*rewound.value(), replay));
    CHECK(rewound.value()->controller_replay_position() == 1);
    CHECK(light(*rewound.value()) == terminal);
    check(dispatch_settled(*rewound.value(), core::EndPlaybackInput{}));
}

TEST_CASE("Looping Model phases coalesce checkpoints without losing the authoritative pose",
          "[model-ozz]")
{
    using namespace std::chrono_literals;
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        document["sessionStages"] = model_playback_mounts();
    });
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    const auto& service = fixture.session->checkpoint_service();
    REQUIRE(service.latest_checkpoint());
    const auto initial = service.latest_checkpoint()->revision;
    const auto structural = service.generations().structural_generation;
    for (int i = 1; i <= 10; ++i) {
        REQUIRE(
            dispatch_settled(*fixture.session, core::AdvanceTimeInput{100ms}).diagnostics.empty());
        const auto& playback = playback_at(*fixture.session, "left");
        REQUIRE(playback.find_clip(0));
        CHECK(playback.time(*playback.find_clip(0)).value() == Catch::Approx(i * .1));
        CHECK(service.generations().structural_generation == structural);
        if (i < 10)
            CHECK(service.latest_checkpoint()->revision == initial);
    }
    CHECK(service.latest_checkpoint()->revision.number() == initial.number() + 1);
}

TEST_CASE("runtime Lua Model playback commands share ordered durable arbitration", "[model-ozz]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        auto& catalog = document["stages"][document["stages"].size() - 1]["nodes"][0]["model"]
                                ["playbackCatalog"];
        const auto targets =
            jsoncons::json::array({jsoncons::json::object({{"node", 0}, {"target", 0}}),
                                   jsoncons::json::object({{"node", 0}, {"target", 1}})});
        catalog["morphChannels"] = targets;
        catalog["morphKeys"] = jsoncons::json::object({{"smile", targets}});
        document["sessionStages"] = model_playback_mounts();
    });
    auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    REQUIRE(started.diagnostics.empty());
    const auto& initial = fixture.session->presentation_state().model_playback_state();
    REQUIRE(initial.size() == 2);
    REQUIRE(execute_session_lua(fixture, R"(
        local target = {terminal={'prop'}}
        local function command(action, extras)
            extras.owner = 'session'; extras.action = action
            return noveltea.models.command('left', target, extras)
        end
        assert(command('seek', {clip='open', seconds=3}))
        assert(command('pause', {clip='open'}))
        local ok, err = command('play', {clip='excluded', replace=true})
        assert(not ok and err ~= nil)
        assert(command('override-node', {node='door', transform={position={1,2,3}}}))
        assert(command('play', {clip='open', layer=2, mode='additive', weight=0.5, mask={'door'}}))
        assert(noveltea.models.set_layer('left', target, 2, {owner='session', weight=0.25}))
        assert(noveltea.models.set_node_visibility('left', target, 'door', false, {owner='session'}))
        assert(noveltea.models.set_morph_weight('left', target, 'smile', 0.5, {owner='session'}))
        assert(not command('set-layer', {layer=8}))
        assert(not command('set-layer', {layer=2, mask={'missing'}}))
        assert(not command('set-morph-weight', {morph_target='missing', morph_weight=1}))
        assert(not command('set-node-visibility', {node='missing', visible=false}))
        assert(not noveltea.models.set_node_visibility('left', target, 'door', 'false', {owner='session'}))
    )",
                                "model-playback-command"));
    auto flushed =
        dispatch_settled(*fixture.session, core::AdvanceTimeInput{std::chrono::milliseconds{0}});
    REQUIRE(flushed.diagnostics.empty());
    const auto& played = fixture.session->presentation_state().model_playback_state();
    REQUIRE(played.size() == 2);
    for (const auto& [key, playback] : played) {
        const auto entry = playback.find_clip(0);
        REQUIRE(entry);
        if (key.mount.slot.text() == "left") {
            CHECK(playback.time(*entry) == 1);
            CHECK(playback.entries().at(*entry).request.paused);
            REQUIRE(playback.overrides().contains(0));
            REQUIRE(playback.find_clip(0, 2));
            CHECK(playback.layers().at(2) ==
                  core::ModelLayerSettings{core::ModelLayerMode::Additive, 0.25, {0}});
            CHECK_FALSE(playback.node_visibility().at(0));
            CHECK(playback.morph_weights().at("smile") == 0.5);
        } else {
            CHECK(playback.time(*entry) == 0);
            CHECK_FALSE(playback.entries().at(*entry).request.paused);
            CHECK(playback.overrides().empty());
            CHECK(playback.layers().empty());
            CHECK(playback.node_visibility().empty());
            CHECK(playback.morph_weights().empty());
        }
    }
    const auto slot = core::TypedSaveSlotId::manual(1);
    const auto before = played;
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    commit_load_candidate(fixture, slot);
    const auto& restored = fixture.session->presentation_state().model_playback_state();
    REQUIRE(restored.size() == before.size());
    for (const auto& [key, playback] : restored) {
        // Save/Load allocates a fresh process-local PresentationSessionId;
        // logical slot/address and the complete playback record must match.
        const auto original = std::ranges::find_if(before, [&](const auto& item) {
            return item.first.mount.slot == key.mount.slot && item.first.address == key.address;
        });
        REQUIRE(original != before.end());
        CHECK(playback.save_snapshot() == original->second.save_snapshot());
    }

    REQUIRE(execute_session_lua(fixture, R"(
        local target = {terminal={'prop'}}
        assert(noveltea.models.command('left', target, {owner='session', action='resume', clip='open'}))
        assert(noveltea.models.command('left', target, {owner='session', action='stop', layer=2}))
        assert(noveltea.models.clear_node_visibility('left', target, 'door', {owner='session'}))
        assert(noveltea.models.clear_morph_weight('left', target, 'smile', {owner='session'}))
        assert(noveltea.models.command('right', target, {owner='session', action='play', clip='open',
            replace=true, clock='ambient', loop_mode='loop'}))
    )",
                                "model-clock-setup"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    REQUIRE(execute_session_lua(fixture, "assert(Game.pause())", "model-clock-pause"));
    REQUIRE(
        dispatch_settled(*fixture.session, core::AdvanceTimeInput{std::chrono::milliseconds{500},
                                                                  std::chrono::milliseconds{500}})
            .diagnostics.empty());
    for (const auto& [key, playback] :
         fixture.session->presentation_state().model_playback_state()) {
        const auto entry = playback.find_clip(0);
        REQUIRE(entry);
        CHECK(playback.time(*entry) == (key.mount.slot.text() == "left" ? 1.0 : 0.5));
    }
    REQUIRE(execute_session_lua(fixture, "assert(Game.resume())", "model-clock-resume"));
    REQUIRE(
        dispatch_settled(*fixture.session, core::AdvanceTimeInput{std::chrono::milliseconds{250}})
            .diagnostics.empty());
    for (const auto& [key, playback] :
         fixture.session->presentation_state().model_playback_state()) {
        const auto entry = playback.find_clip(0);
        REQUIRE(entry);
        CHECK(playback.time(*entry) == 0.75);
    }
}

TEST_CASE("Gameplay Lua humanoid commands validate, save and restore raw Model intents",
          "[vrm][model-ozz]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        document["sessionStages"] = model_playback_mounts();
        add_humanoid_playback_catalog(document);
    });
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    REQUIRE(execute_session_lua(fixture, R"(
        local node = {terminal={'prop'}}
        local opts = {owner='session'}
        assert(noveltea.models.command('left', node,
            {owner='session', action='play', clip='Happy', clip_asset='model-motion', layer=7}))
        assert(noveltea.models.command('left', node,
            {owner='session', action='seek', clip='Happy', clip_asset='model-motion', layer=7, seconds=0.5}))
        assert(not noveltea.models.command('left', node,
            {owner='session', action='play', clip='Happy', clip_asset='missing', layer=6}))
        assert(noveltea.models.set_expression('left', node, 'happy', 0.75, opts))
        assert(not noveltea.models.set_expression('left', node, 'missing', 0.5, opts))
        assert(noveltea.models.set_gaze('left', node,
            {kind='worldPoint', position={1,2,3}, smooth_ms=100}, opts))
        assert(not noveltea.models.set_gaze('left', node, {kind='pointer'}, opts))
        assert(not noveltea.models.set_gaze('left', node, {kind='none', extra=true}, opts))
        assert(noveltea.models.set_ik('left', node, {{
            binding={limb='leftArm'}, target={kind='worldPoint',position={4,5,6}},
            weight=0.5, smooth_ms=120}}, opts))
        assert(not noveltea.models.set_ik('left', node, {{
            binding={limb='leftArm'},target={kind='pointer'}}}, opts))
    )",
                                "humanoid-commands"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    const auto& playback = playback_at(*fixture.session, "left");
    const auto external = playback.find_clip(0, 7, core::AssetId::create("model-motion").value());
    REQUIRE(external);
    CHECK(playback.time(*external) == .5);
    CHECK(playback.expression_weights().at("happy") == .75);
    REQUIRE(playback.gaze());
    CHECK(std::get<core::ModelWorldPointTarget>(*playback.gaze()).position == Vec3{1, 2, 3});
    REQUIRE(playback.ik().size() == 1);
    CHECK(playback.ik()[0].chain.binding == core::ModelIkBinding{core::ModelHumanoidLimb::LeftArm});
    CHECK(playback_at(*fixture.session, "right").expression_weights().empty());
    const auto saved = playback.save_snapshot();
    const auto slot = core::TypedSaveSlotId::manual(1);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    commit_load_candidate(fixture, slot);
    CHECK(playback_at(*fixture.session, "left").save_snapshot() == saved);
    REQUIRE(execute_session_lua(fixture, R"(
        local node = {terminal={'prop'}}
        assert(noveltea.models.clear_gaze('left', node, {owner='session'}))
        assert(noveltea.models.clear_ik('left', node, {owner='session'}))
    )",
                                "clear-humanoid"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    CHECK_FALSE(playback_at(*fixture.session, "left").gaze());
    CHECK(playback_at(*fixture.session, "left").ik().empty());
    CHECK(playback_at(*fixture.session, "left").expression_weights().at("happy") == .75);
}

TEST_CASE("Runtime Lua Model fades interrupt atomically and Save Load settles the incoming clip",
          "[model-ozz]")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        document["sessionStages"] = model_playback_mounts();
    });
    bind_test_model_pose_source(fixture.presentation);
    REQUIRE(dispatch_settled(*fixture.session, core::StartRuntimeInput{}).diagnostics.empty());
    REQUIRE(
        dispatch_settled(*fixture.session, core::AdvanceTimeInput{std::chrono::milliseconds{500}})
            .diagnostics.empty());
    REQUIRE(execute_session_lua(fixture, R"(
        local target = {terminal={'prop'}}
        local function play(fade)
            return noveltea.models.command('left', target, {
                owner='session', action='play', clip='open', replace=true,
                loop_mode='loop', fade_ms=fade
            })
        end
        assert(not play(10001))
        assert(play(1000))
        )",
                                "model-start-fade"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    REQUIRE(playback_at(*fixture.session, "left").crossfades().size() == 1);
    CHECK(playback_at(*fixture.session, "right").crossfades().empty());
    REQUIRE(
        dispatch_settled(*fixture.session, core::AdvanceTimeInput{std::chrono::milliseconds{250}})
            .diagnostics.empty());
    REQUIRE(execute_session_lua(fixture, R"(
        assert(noveltea.models.command('left', {terminal={'prop'}}, {
            owner='session', action='play', clip='open', replace=true,
            loop_mode='loop', fade_ms=500
        }))
        )",
                                "model-interrupt-fade"));
    REQUIRE(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}).diagnostics.empty());
    const auto& interrupted = playback_at(*fixture.session, "left");
    REQUIRE(interrupted.crossfades().size() == 1);
    CHECK(interrupted.crossfades().begin()->second.snapshot.has_value());
    const auto settled = interrupted.save_snapshot();
    const auto slot = core::TypedSaveSlotId::manual(1);
    REQUIRE(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
    commit_load_candidate(fixture, slot);
    CHECK(playback_at(*fixture.session, "left").crossfades().empty());
    CHECK(playback_at(*fixture.session, "left").save_snapshot() == settled);
}

TEST_CASE(
    "Inherited Scene Model commands arbitrate on the foreground occurrence and restore checkpoints",
    "[model-ozz][model-motion]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        auto& prop = document["stages"][document["stages"].size() - 1]["nodes"][0];
        prop["transform"] =
            jsoncons::json::object({{"position", jsoncons::json::array({0, 0, -6})}});
        prop["model"]["playbackCatalog"]["nodeParents"] = jsoncons::json::array({nullptr});
        const auto targets =
            jsoncons::json::array({jsoncons::json::object({{"node", 0}, {"target", 0}}),
                                   jsoncons::json::object({{"node", 0}, {"target", 1}})});
        prop["model"]["playbackCatalog"]["morphChannels"] = targets;
        prop["model"]["playbackCatalog"]["morphKeys"]["smile"] = targets;
        prop["model"]["morphWeights"]["smile"] = .25;
        prop["inputRegions"] = noveltea::core::json_access::parse(R"([
            {"id":"handle","modelNode":"door","shape":"rect",
             "rect":{"x":-0.25,"y":-0.25,"width":0.5,"height":0.5}}
        ])")
                                   .value();
        document["motionTracks"] = noveltea::core::json_access::parse(R"([
            {"id":"nudge-door","durationMs":1000,"loop":"once","clock":"gameplay","blend":"additive",
             "root":{"type":"parallel","durationMs":1000,"children":[
                 {"type":"keyframes","durationMs":1000,"target":"self","modelNode":"door",
                  "property":"position","frames":[{"timeMs":0,"value":[0,0,0]},
                                                 {"timeMs":1000,"value":[1,0,0]}]},
                 {"type":"keyframes","durationMs":1000,"target":"self","modelMorph":"smile",
                  "property":"model-morph-weight","frames":[{"timeMs":0,"value":0},
                                                           {"timeMs":1000,"value":0.5}]}
             ]}}
        ])")
                                       .value();
        auto& mounts = document["roomStageMounts"]["start"];
        const auto playback_mounts = model_playback_mounts();
        for (const auto& mount : playback_mounts.array_range())
            mounts.push_back(mount);
        auto& opening = document["definitions"]["scenes"][1];
        auto& child = document["definitions"]["scenes"][0];
        opening["stage"] = jsoncons::json::object(
            {{"kind", "staged-room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
        child["stage"] = jsoncons::json::object({{"kind", "inherited"}});
        child["terminal"] = jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
        auto play = model_instruction("play-once", "play", "left");
        play["loopMode"] = "once";
        play["replace"] = true;
        auto seek = model_instruction("seek-left", "seek", "left");
        seek["seconds"] = 0.25;
        auto skip_play = play;
        skip_play["id"] = "skip-play";
        auto skip_replace = play;
        skip_replace["id"] = "skip-replace";
        auto nudge = noveltea::core::json_access::parse(R"({
            "id":"commit-model-motion","kind":"stage-motion","mode":"once","owner":"invocation",
            "target":{"slotId":"left","address":{"compositionInstances":[],"terminal":["prop"]}},
            "track":{"kind":"record","id":"nudge-door"},"persistence":"commit",
            "await":true,"skippable":true,"playbackRate":1,"clock":"gameplay"
        })")
                         .value();
        child["program"]["events"] = scene_events(jsoncons::json::array({seek}));
        auto text = [](const char* id) {
            return jsoncons::json(jsoncons::json::object(
                {{"id", id},
                 {"kind", "show-text"},
                 {"autosaveSafePoint", true},
                 {"speaker", nullptr},
                 {"text",
                  jsoncons::json::object(
                      {{"markup", "plain"},
                       {"source", jsoncons::json::object({{"kind", "inline"}, {"text", id}})}})},
                 {"wait", "input"}}));
        };
        opening["program"]["events"] = scene_events(jsoncons::json::array({
            play,
            jsoncons::json::object(
                {{"id", "child"},
                 {"kind", "call-scene"},
                 {"autosaveSafePoint", false},
                 {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})},
                 {"inputs", jsoncons::json::array()}}),
            text("first"),
            jsoncons::json::object({{"id", "delay"},
                                    {"kind", "wait-duration"},
                                    {"durationMs", 1000},
                                    {"skippable", true}}),
            skip_play,
            skip_replace,
            nudge,
            jsoncons::json::object(
                {{"id", "barrier"}, {"kind", "wait-input"}, {"skippable", false}}),
            text("second"),
        }));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const auto check = [](const runtime::RuntimeDispatchResult& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    const core::ModelMorphPose defaults{{{0, 0}, 0}, {{0, 1}, 0}};
    bind_test_model_pose_source(fixture.presentation, defaults);
    const auto hit_geometry = [](const FakePresentationRuntime& port) {
        REQUIRE_FALSE(port.reconciled_snapshots.empty());
        const auto& snapshot = *port.reconciled_snapshots.back().stages;
        const auto stage = std::ranges::find_if(
            snapshot.stages, [](const auto& mounted) { return mounted.key.slot.text() == "left"; });
        REQUIRE(stage != snapshot.stages.end());
        const auto output =
            std::ranges::find(snapshot.outputs, stage->key, &core::StageOutputSnapshot::stage);
        REQUIRE(output != snapshot.outputs.end());
        core::StageEvaluationSamples samples;
        samples.model_pose_inputs = port.model_pose_inputs(snapshot);
        // Staged Scenes intentionally disable exploration input. Inspect the same
        // geometry in a local copy without changing the admitted runtime snapshot.
        CHECK_FALSE(std::get<core::ViewportOutput>(output->target).admits_input);
        auto geometry_stage = *stage;
        auto geometry_output = *output;
        std::get<core::ViewportOutput>(geometry_output.target).admits_input = true;
        for (auto& node : geometry_stage.nodes)
            for (auto& attachment : node.attachments)
                if (auto* region = std::get_if<core::InputRegion>(&attachment))
                    region->admits_input = true;
        auto frame = core::evaluate_world_output(geometry_stage, geometry_output, {0, 0, 100, 100},
                                                 snapshot.desired, samples);
        REQUIRE(frame);
        REQUIRE(frame.value().regions.size() == 1);
        return frame.value().regions.front().world;
    };
    check(dispatch_settled(*fixture.session, core::StartRuntimeInput{}));
    const auto settle = [&](std::uint64_t id) {
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        for (unsigned tick = 0; tick < 16 && !history.find(id); ++tick)
            check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
        REQUIRE(history.find(id));
    };
    settle(1);
    REQUIRE(fixture.session->presentation_state().model_playback_state().size() == 2);
    const auto& first = playback_at(*fixture.session, "left");
    REQUIRE(first.find_clip(0));
    CHECK(first.time(*first.find_clip(0)) == 0.25);
    CHECK(first.last_id() == 2);
    const auto saved = first.save_snapshot();
    const auto saved_hit = hit_geometry(fixture.presentation);
    const auto slot = core::TypedSaveSlotId::manual(1);
    check(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}));
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    check(dispatch_settled(*fixture.session, core::FastForwardInput{}));
    const auto& finished = playback_at(*fixture.session, "left");
    REQUIRE(finished.find_clip(0));
    CHECK(finished.time(*finished.find_clip(0)) == 2.0);
    CHECK(finished.last_id() == 4);
    const auto& loop = playback_at(*fixture.session, "right");
    REQUIRE(loop.find_clip(0));
    CHECK(loop.time(*loop.find_clip(0)) == 0.0);
    const auto loop_entry = *loop.find_clip(0);
    const auto terminal = finished.save_snapshot();
    REQUIRE(terminal.overrides.contains(0));
    CHECK(terminal.overrides.at(0).additive);
    CHECK(terminal.overrides.at(0).transform.position == Vec3{1, 0, 0});
    CHECK(terminal.morph_weights.at("smile") == .75);
    const auto terminal_hit = hit_geometry(fixture.presentation);
    CHECK(terminal_hit[12] == Catch::Approx(3));
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(2);
    const auto* target = fixture.session->rollback_target(core::RollbackInput{1});
    REQUIRE(target);
    const auto prepare_staged_room_scripts = [&](ScriptRuntime& runtime) {
        REQUIRE(runtime.initialize({&fixture.sources}));
        REQUIRE(runtime.execute("function key_label() return 'Key' end", "model-rollback-fixture"));
        prepare_project_scripts(runtime, fixture.project);
    };
    ScriptRuntime rollback_runtime;
    prepare_staged_room_scripts(rollback_runtime);
    RecordingScriptPort rollback_scripts{rollback_runtime};
    FakePresentationRuntime rollback_presentation;
    bind_test_model_pose_source(rollback_presentation, defaults);
    auto rewound = fixture.session->prepare_rollback_candidate(
        target->id, rollback_scripts, rollback_presentation, fixture.saves);
    REQUIRE(rewound);
    check(rewound.value()->publish_initial_state());
    CHECK(playback_at(*rewound.value(), "left").save_snapshot() == saved);
    CHECK(hit_geometry(rollback_presentation) == saved_hit);
    const auto* future = rewound.value()->rollback_target(core::RollforwardInput{1});
    REQUIRE(future);
    ScriptRuntime forward_runtime;
    prepare_staged_room_scripts(forward_runtime);
    RecordingScriptPort forward_scripts{forward_runtime};
    FakePresentationRuntime forward_presentation;
    bind_test_model_pose_source(forward_presentation, defaults);
    auto forwarded = rewound.value()->prepare_rollback_candidate(
        future->id, forward_scripts, forward_presentation, fixture.saves);
    REQUIRE(forwarded);
    check(forwarded.value()->publish_initial_state());
    CHECK(playback_at(*forwarded.value(), "left").save_snapshot() == terminal);
    CHECK(hit_geometry(forward_presentation) == terminal_hit);
    check(dispatch_settled(*rewound.value(), core::ReplayPlaybackInput{}));
    check(dispatch_settled(*rewound.value(), core::ContinueInput{}));
    check(dispatch_settled(*rewound.value(), core::FastForwardInput{}));
    CHECK(playback_at(*rewound.value(), "left").save_snapshot() == terminal);
    CHECK(hit_geometry(rollback_presentation) == terminal_hit);
    CHECK(playback_at(*rewound.value(), "right").time(loop_entry) == 0.0);
    check(dispatch_settled(*rewound.value(), core::EndPlaybackInput{}));
    commit_load_candidate(fixture, slot);
    CHECK(playback_at(*fixture.session, "left").save_snapshot() == saved);
    CHECK(hit_geometry(fixture.presentation) == saved_hit);
}

TEST_CASE("Scene humanoid commands reconstruct external playback through rollback and replay",
          "[vrm][model-ozz]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        add_humanoid_playback_catalog(document);
        const auto mounts = model_playback_mounts();
        for (const auto& mount : mounts.array_range())
            document["roomStageMounts"]["start"].push_back(mount);
        auto& opening = document.at("definitions").at("scenes").at(1);
        opening["stage"] = jsoncons::json::object(
            {{"kind", "staged-room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
        auto play = model_instruction("vrma", "play", "left");
        play["clip"] = "Happy";
        play["clipAsset"] = jsoncons::json::object({{"kind", "asset"}, {"id", "model-motion"}});
        play["layer"] = 7;
        play["loopMode"] = "once";
        auto expression = model_instruction("expression", "set-expression", "left");
        expression.erase("clip");
        expression["expression"] = "happy";
        expression["expressionWeight"] = .25;
        auto gaze = model_instruction("gaze", "set-gaze", "left");
        gaze.erase("clip");
        gaze["gaze"] = jsoncons::json::object({{"kind", "worldPoint"},
                                               {"position", jsoncons::json::array({1, 2, 3})},
                                               {"smoothMs", 100}});
        auto ik = model_instruction("ik", "set-ik", "left");
        ik.erase("clip");
        ik["ik"] = noveltea::core::json_access::parse(R"([{"binding":{"limb":"leftArm"},
            "target":{"kind":"worldPoint","position":[4,5,6]},"smoothMs":150}])")
                       .value();
        const auto text = [](const char* id) {
            return jsoncons::json::object(
                {{"id", id},
                 {"kind", "show-text"},
                 {"autosaveSafePoint", true},
                 {"speaker", nullptr},
                 {"text",
                  jsoncons::json::object(
                      {{"markup", "plain"},
                       {"source", jsoncons::json::object({{"kind", "inline"}, {"text", id}})}})},
                 {"wait", "input"}});
        };
        auto terminal_play = play;
        terminal_play["id"] = "terminal-play";
        terminal_play["replace"] = true;
        auto terminal_expression = expression;
        terminal_expression["id"] = "terminal-expression";
        terminal_expression["expressionWeight"] = .75;
        auto terminal_gaze = gaze;
        terminal_gaze["id"] = "terminal-gaze";
        terminal_gaze["gaze"] = jsoncons::json::object({{"kind", "none"}});
        auto terminal_ik = ik;
        terminal_ik["id"] = "terminal-ik";
        terminal_ik["action"] = "clear-ik";
        terminal_ik.erase("ik");
        opening["program"]["events"] = scene_events(jsoncons::json::array(
            {play, expression, gaze, ik, text("first"),
             jsoncons::json::object({{"id", "delay"},
                                     {"kind", "wait-duration"},
                                     {"durationMs", 1000},
                                     {"skippable", true}}),
             terminal_play, terminal_expression, terminal_gaze, terminal_ik,
             jsoncons::json::object(
                 {{"id", "barrier"}, {"kind", "wait-input"}, {"skippable", false}}),
             text("second")}));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    const auto check = [](const runtime::RuntimeDispatchResult& result) {
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
    };
    check(dispatch_settled(*fixture.session, core::StartRuntimeInput{}));
    const auto settle = [&](std::uint64_t id) {
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        for (unsigned tick = 0; tick < 16 && !history.find(id); ++tick)
            check(dispatch_settled(*fixture.session, core::AdvanceTimeInput{}));
        REQUIRE(history.find(id));
    };
    settle(1);
    const auto saved = playback_at(*fixture.session, "left").save_snapshot();
    CHECK(saved.expression_weights.at("happy") == .25);
    REQUIRE(saved.gaze);
    CHECK(std::holds_alternative<core::ModelWorldPointTarget>(*saved.gaze));
    REQUIRE(saved.ik.size() == 1);
    CHECK(saved.entries.back().request.clip_asset == core::AssetId::create("model-motion").value());
    const auto slot = core::TypedSaveSlotId::manual(1);
    check(dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}));
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    check(dispatch_settled(*fixture.session, core::FastForwardInput{}));
    const auto terminal = playback_at(*fixture.session, "left").save_snapshot();
    CHECK(terminal.expression_weights.at("happy") == .75);
    REQUIRE(terminal.gaze);
    CHECK(std::holds_alternative<core::ModelGazeNone>(*terminal.gaze));
    CHECK(terminal.ik.empty());
    const auto clip = playback_at(*fixture.session, "left")
                          .find_clip(0, 7, core::AssetId::create("model-motion").value());
    REQUIRE(clip);
    CHECK(playback_at(*fixture.session, "left").time(*clip) == 2.0);
    check(dispatch_settled(*fixture.session, core::ContinueInput{}));
    settle(2);
    const auto* target = fixture.session->rollback_target(core::RollbackInput{1});
    REQUIRE(target);
    ScriptRuntime rollback_runtime;
    REQUIRE(rollback_runtime.initialize({&fixture.sources}));
    REQUIRE(rollback_runtime.execute("function key_label() return 'Key' end",
                                     "humanoid-rollback-fixture"));
    prepare_project_scripts(rollback_runtime, fixture.project);
    RecordingScriptPort rollback_scripts{rollback_runtime};
    FakePresentationRuntime rollback_presentation;
    auto rewound = fixture.session->prepare_rollback_candidate(
        target->id, rollback_scripts, rollback_presentation, fixture.saves);
    REQUIRE(rewound);
    check(rewound.value()->publish_initial_state());
    CHECK(playback_at(*rewound.value(), "left").save_snapshot() == saved);
    check(dispatch_settled(*rewound.value(), core::ReplayPlaybackInput{}));
    check(dispatch_settled(*rewound.value(), core::ContinueInput{}));
    check(dispatch_settled(*rewound.value(), core::FastForwardInput{}));
    CHECK(playback_at(*rewound.value(), "left").save_snapshot() == terminal);
    check(dispatch_settled(*rewound.value(), core::EndPlaybackInput{}));
    commit_load_candidate(fixture, slot);
    CHECK(playback_at(*fixture.session, "left").save_snapshot() == saved);
}

TEST_CASE("Dialogue Model cues share foreground arbitration and atomically cross reveal boundaries",
          "[model-ozz]")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        add_model_playback_stage(document);
        add_humanoid_playback_catalog(document);
        const auto playback_mounts = model_playback_mounts();
        for (const auto& mount : playback_mounts.array_range())
            document["roomStageMounts"]["start"].push_back(mount);
        auto& opening = document.at("definitions").at("scenes").at(1);
        opening["stage"] = jsoncons::json::object(
            {{"kind", "staged-room"},
             {"room", jsoncons::json::object({{"kind", "room"}, {"id", "start"}})}});
        opening["program"]["events"] = scene_events(jsoncons::json::array({
            jsoncons::json::object(
                {{"id", "dialogue"},
                 {"kind", "call-dialogue"},
                 {"autosaveSafePoint", false},
                 {"dialogue", jsoncons::json::object({{"kind", "dialogue"}, {"id", "intro"}})},
                 {"startBlockId", nullptr}}),
            jsoncons::json::object({{"id", "after"}, {"kind", "wait-input"}, {"skippable", false}}),
        }));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        auto dialogue =
            std::ranges::find_if(document["definitions"]["dialogues"].array_range().begin(),
                                 document["definitions"]["dialogues"].array_range().end(),
                                 [](const auto& value) { return value["id"] == "intro"; });
        REQUIRE(dialogue != document["definitions"]["dialogues"].array_range().end());
        (*dialogue)["stageSlots"] = jsoncons::json::array();
        (*dialogue)["mediaSlots"] = jsoncons::json::array();
        auto seek = model_instruction("cue-seek", "seek", "left");
        seek["seconds"] = 1.25;
        seek["position"] = jsoncons::json::object({{"offset", 1}, {"order", 0}});
        auto play = model_instruction("cue-play", "play", "right");
        play["replace"] = true;
        play["loopMode"] = "once";
        play["position"] = jsoncons::json::object({{"offset", 3}, {"order", 0}});
        auto expression = model_instruction("cue-expression", "set-expression", "left");
        expression.erase("clip");
        expression["expression"] = "happy";
        expression["expressionWeight"] = .25;
        expression["position"] = jsoncons::json::object({{"offset", 2}, {"order", 0}});
        auto gaze = model_instruction("cue-gaze", "set-gaze", "left");
        gaze.erase("clip");
        gaze["gaze"] = jsoncons::json::object({{"kind", "none"}});
        gaze["position"] = jsoncons::json::object({{"offset", 3}, {"order", 1}});
        auto ik = model_instruction("cue-ik", "set-ik", "left");
        ik.erase("clip");
        ik["ik"] = noveltea::core::json_access::parse(R"([{"binding":{"limb":"leftArm"},
            "target":{"kind":"worldPoint","position":[1,2,3]}}])")
                       .value();
        ik["position"] = jsoncons::json::object({{"offset", 3}, {"order", 2}});
        auto external = model_instruction("cue-vrma", "play", "left");
        external["clip"] = "Happy";
        external["clipAsset"] = jsoncons::json::object({{"kind", "asset"}, {"id", "model-motion"}});
        external["layer"] = 7;
        external["loopMode"] = "once";
        external["position"] = jsoncons::json::object({{"offset", 3}, {"order", 3}});
        (*dialogue)["program"] = jsoncons::json::object(
            {{"entryBlockId", "start"},
             {"edges", jsoncons::json::array()},
             {"blocks",
              jsoncons::json::array({jsoncons::json::object(
                  {{"id", "start"},
                   {"kind", "sequence"},
                   {"defaultSpeaker", nullptr},
                   {"segments",
                    jsoncons::json::array({jsoncons::json::object(
                        {{"id", "line"},
                         {"kind", "line"},
                         {"autosaveSafePoint", false},
                         {"effects", jsoncons::json::array()},
                         {"logged", true},
                         {"showOnce", false},
                         {"speaker", nullptr},
                         {"text", jsoncons::json::object(
                                      {{"markup", "plain"},
                                       {"source", jsoncons::json::object(
                                                      {{"kind", "inline"}, {"text", "ABCDE"}})}})},
                         {"cues", jsoncons::json::array(
                                      {seek, expression, play, gaze, ik, external})}})})}})})}});
        (*dialogue)["completion"] = jsoncons::json::object({{"kind", "end"}});
        document["flowPrediction"] = nullptr;
    });
    const auto started = dispatch_settled(*fixture.session, core::StartRuntimeInput{});
    for (const auto& diagnostic : started.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(started.diagnostics.empty());
    const auto& view = published_view(started);
    REQUIRE(view.dialogue);
    REQUIRE(view.dialogue->segment);
    auto reveal = core::AdvanceDialogueRevealInput{view.dialogue->frame, view.dialogue->dialogue,
                                                   *view.dialogue->segment, 0.4, false};
    REQUIRE(fixture.session->presentation_state().model_playback_state().size() == 2);
    const auto initial = playback_at(*fixture.session, "left").save_snapshot();
    fixture.presentation.reject_reconcile = true;
    auto rejected = fixture.session->dispatch(reveal);
    CHECK_FALSE(rejected.diagnostics.empty());
    CHECK(playback_at(*fixture.session, "left").save_snapshot() == initial);
    fixture.presentation.reject_reconcile = false;
    auto accepted = fixture.session->dispatch(reveal);
    for (const auto& diagnostic : accepted.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(accepted.diagnostics.empty());
    CHECK(playback_at(*fixture.session, "left")
              .time(*playback_at(*fixture.session, "left").find_clip(0)) == 1.25);
    CHECK(playback_at(*fixture.session, "left").last_id() == 1);
    CHECK(playback_at(*fixture.session, "left").expression_weights().at("happy") == .25);
    reveal.progress = 1.0;
    reveal.skipping = true;
    auto skipped = fixture.session->dispatch(reveal);
    for (const auto& diagnostic : skipped.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(skipped.diagnostics.empty());
    const auto& right = playback_at(*fixture.session, "right");
    REQUIRE(right.find_clip(0));
    CHECK(right.time(*right.find_clip(0)) == 2.0);
    CHECK(right.last_id() == 2);
    const auto& left = playback_at(*fixture.session, "left");
    REQUIRE(left.gaze());
    CHECK(std::holds_alternative<core::ModelGazeNone>(*left.gaze()));
    REQUIRE(left.ik().size() == 1);
    const auto clip = left.find_clip(0, 7, core::AssetId::create("model-motion").value());
    REQUIRE(clip);
    CHECK(left.time(*clip) == 2.0);
    const auto settled = left.save_snapshot();
    REQUIRE(fixture.session->dispatch(reveal).diagnostics.empty());
    CHECK(playback_at(*fixture.session, "left").save_snapshot() == settled);
    CHECK(playback_at(*fixture.session, "right").last_id() == 2);
    CHECK(fixture.session->presentation_state().model_playback_state().size() == 2);
}

TEST_CASE("runtime Lua Stage mounts resolve computed targets and preserve typed mount options")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        auto stage = jsoncons::json(document["stages"][0]);
        stage["id"] = "compass";
        const auto camera = std::ranges::find_if(
            stage["nodes"].array_range().begin(), stage["nodes"].array_range().end(),
            [](const auto& node) { return node["id"] == "camera"; });
        REQUIRE(camera != stage["nodes"].array_range().end());
        const auto camera_node = *camera;
        stage["nodes"] = jsoncons::json::array({camera_node});
        stage.erase("cast");
        stage.erase("motionTracks");
        document["stages"].push_back(std::move(stage));
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "stage-mount-module"},
             {"source",
              jsoncons::json::object(
                  {{"kind", "inline-lua"},
                   {"source",
                    "return { mount = function() "
                    "local stage = 'com' .. 'pass'; "
                    "local ok, err = noveltea.stages.mount('compass', stage, "
                    "{owner='session', order=3, bounds={x=0.75,y=0,width=0.25,height=0.25}, "
                    "admits_input=false, during_modal_activity='visible'}); assert(ok, err) end "
                    "}"}})}}));
        auto hall = std::ranges::find_if(document["definitions"]["rooms"].array_range().begin(),
                                         document["definitions"]["rooms"].array_range().end(),
                                         [](const auto& room) { return room["id"] == "hall"; });
        REQUIRE(hall != document["definitions"]["rooms"].array_range().end());
        (*hall)["scriptHooks"].push_back(jsoncons::json::object(
            {{"hook", "before-enter"},
             {"handler", jsoncons::json::object(
                             {{"module", jsoncons::json::object(
                                             {{"kind", "script"}, {"id", "stage-mount-module"}})},
                              {"export", "mount"}})}}));
    });
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(started.publication);
    REQUIRE(started.publication->stages);
    const auto source_stages = started.publication->stages;
    const auto advance = [&] {
        return fixture.session->dispatch(
            core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    };
    fixture.presentation.defer_operation_publication = true;
    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.stages.mount('rejected', 'compass', {owner='session'}); "
        "assert(ok and err == nil)",
        "stage-mount-rejected-admission"));
    const auto rejected = advance();
    REQUIRE(rejected.diagnostics.empty());
    REQUIRE(rejected.publication);
    REQUIRE(rejected.publication->stages);
    REQUIRE(fixture.presentation.last_candidate_operation);
    CHECK(fixture.session->presentation_state().desired_mounted_stages().size() == 1);
    CHECK(rejected.publication->revision != started.publication->revision);
    CHECK(advance().disposition == runtime::RuntimeInputDisposition::Unhandled);
    REQUIRE(fixture.session->settle_presentation_publication(
        *fixture.presentation.last_candidate_operation, false));
    CHECK(fixture.session->presentation_state().desired_mounted_stages().empty());
    fixture.presentation.defer_operation_publication = false;
    REQUIRE(execute_session_lua(
        fixture,
        "local stage = 'com' .. 'pass'\n"
        "local ok, err = noveltea.stages.mount('compass', stage, "
        "{owner='session', order=3, bounds={x=0.75,y=0,width=0.25,height=0.25}, "
        "admits_input=false, during_modal_activity='visible'}); assert(ok and err == nil)\n"
        "ok, err = noveltea.stages.mount('temporary', stage, {owner='current-room'}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.stages.mount('invalid', stage, {owner='session', "
        "bounds={x=0.9,y=0,width=0.2,height=1}}); assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.stages.mount('missing', 'missing-stage', {owner='session'}); "
        "assert(not ok and err ~= nil)",
        "typed-computed-stage-mount"));
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    REQUIRE(flushed.publication);
    REQUIRE(flushed.publication->stages);
    for (const auto& stage : source_stages->stages) {
        const auto retained = std::ranges::find(flushed.publication->stages->stages, stage.key,
                                                &core::MountedStage::key);
        REQUIRE(retained != flushed.publication->stages->stages.end());
        REQUIRE(retained->nodes.size() == stage.nodes.size());
        for (std::size_t i = 0; i < stage.nodes.size(); ++i)
            CHECK(retained->nodes[i].occurrence == stage.nodes[i].occurrence);
    }
    const auto& mounts = fixture.session->presentation_state().desired_mounted_stages();
    REQUIRE(mounts.size() == 2);
    CHECK(std::holds_alternative<core::SessionPresentationOwner>(mounts[0].key.owner));
    CHECK(std::holds_alternative<core::CurrentRoomPresentationOwner>(mounts[1].key.owner));
    REQUIRE(execute_session_lua(
        fixture,
        "local m, err = noveltea.stages.mounted('compass', {owner='session'}); "
        "assert(err == nil and m.stage == 'compass' and m.order == 3 "
        "and not m.admits_input and m.during_modal_activity == 'visible' "
        "and m.bounds.x == 0.75)\n"
        "local ok; ok, err = noveltea.stages.unmount('temporary', {owner='current-room'}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.stages.unmount('compass', {owner='session'}); "
        "assert(ok and err == nil)",
        "typed-stage-query-unmount"));
    flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    CHECK(fixture.session->presentation_state().desired_mounted_stages().empty());
    // Named Room ownership stays dormant until the target Room becomes active.
    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.stages.mount('named', 'compass', {owner='room', room='hall'}); "
        "assert(ok and err == nil)",
        "named-room-stage-mount"));
    REQUIRE(advance().diagnostics.empty());
    REQUIRE(fixture.session->presentation_state().desired_mounted_stages().size() == 1);
    CHECK(std::holds_alternative<core::RoomPresentationOwner>(
        fixture.session->presentation_state().desired_mounted_stages().front().key.owner));
    auto navigated = fixture.session->dispatch(core::RuntimeInputMessage{
        core::NavigateRoomInput{make_id<core::RoomExitIdTag>("north-exit")}});
    for (const auto& diagnostic : navigated.diagnostics)
        UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
    REQUIRE(navigated.diagnostics.empty());
    REQUIRE(advance().diagnostics.empty());
    const auto& after_navigation = fixture.session->presentation_state().desired_mounted_stages();
    REQUIRE(after_navigation.size() == 2);
    CHECK(
        std::holds_alternative<core::SessionPresentationOwner>(after_navigation.back().key.owner));
    CHECK(after_navigation.back().stage.text() == "compass");
}

TEST_CASE("Scene Stage mount instructions cut atomically and release invocation-owned mounts")
{
    Fixture fixture("scene-program.json", {}, [](jsoncons::json& document) {
        auto stage = jsoncons::json(document["stages"][0]);
        stage["id"] = "compass";
        const auto camera = std::ranges::find_if(
            stage["nodes"].array_range().begin(), stage["nodes"].array_range().end(),
            [](const auto& node) { return node["id"] == "camera"; });
        REQUIRE(camera != stage["nodes"].array_range().end());
        const auto camera_node = *camera;
        stage["nodes"] = jsoncons::json::array({camera_node});
        stage.erase("cast");
        stage.erase("motionTracks");
        document["stages"].push_back(std::move(stage));
        auto& opening = document.at("definitions").at("scenes").at(1);
        opening["program"]["events"] = scene_events(noveltea::core::json_access::parse(R"([
            {"id":"mount-session","kind":"mount-stage","owner":"runtime-session",
             "slotId":"default","stage":{"kind":"stage","id":"compass"}},
            {"id":"mount-scene","kind":"mount-stage","owner":"invocation",
             "slotId":"scene-overlay","stage":{"kind":"stage","id":"compass"}},
            {"id":"mount-temporary","kind":"mount-stage","owner":"invocation",
             "slotId":"temporary","stage":{"kind":"stage","id":"compass"}},
            {"id":"unmount-temporary","kind":"unmount-stage","owner":"invocation",
             "slotId":"temporary"},
            {"id":"wait","kind":"wait-duration","durationMs":10,"skippable":true}
        ])")
                                                        .value());
        opening["terminal"] = jsoncons::json::object(
            {{"kind", "continue-scene"},
             {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "closing"}})},
             {"inputs", jsoncons::json::array()}});
    });
    const auto advance = [&](int ms) {
        auto result = fixture.session->dispatch(
            core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{ms}}});
        for (const auto& diagnostic : result.diagnostics)
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message);
        REQUIRE(result.diagnostics.empty());
        return result;
    };
    const auto started =
        fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    for (int i = 0; i < 8; ++i)
        (void)advance(0);
    const auto& mounted = fixture.session->presentation_state().desired_mounted_stages();
    REQUIRE(mounted.size() == 2);
    CHECK(std::holds_alternative<core::SessionPresentationOwner>(mounted[0].key.owner));
    CHECK(std::holds_alternative<core::ScenePresentationOwner>(mounted[1].key.owner));
    REQUIRE(fixture.session->presentation_state().blocker());
    (void)advance(10);
    for (int i = 0; i < 4; ++i)
        (void)advance(0);
    const auto& remaining = fixture.session->presentation_state().desired_mounted_stages();
    REQUIRE(remaining.size() == 1);
    CHECK(std::holds_alternative<core::SessionPresentationOwner>(remaining[0].key.owner));
}

TEST_CASE("runtime Lua custom gameplay Layout mounts preserve typed policy owner and identity")
{
    Fixture fixture;
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.layouts.mount('room-menu', 'hud-assets', "
        "{owner='current-room', plane='menu-overlay', order=4, "
        "clock='unscaled-presentation', input='block-gameplay', pause='continue', "
        "visible=true, dismiss_on_escape=true, composition='interface'}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.layouts.mount('room-menu', 'hud-assets', "
        "{owner='current-room', plane='modal', order=9, clock='unscaled-presentation', "
        "input='modal', pause='pause-while-visible', visible=false, "
        "dismiss_on_escape=true, ui_scale='ignore', text_scale='inherit', "
        "transition='fade', duration_ms=180, skippable=false}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.layouts.mount('second-fade', 'hud-assets', "
        "{owner='session', transition='fade', duration_ms=50}); "
        "assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('session-hud', 'hud-assets', "
        "{owner='session', plane='game-ui', input='normal'}); assert(ok and err == nil)\n"
        "ok, err = noveltea.layouts.mount('room-overlay', 'hud-assets', "
        "{owner='room', room='start', plane='world-overlay', input='none', "
        "composition='world'}); assert(ok and err == nil)\n"
        "ok, err = noveltea.layouts.mount('bad-plane', 'hud-assets', {plane='invalid'}); "
        "assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('bad-clock', 'hud-assets', {clock='invalid'}); "
        "assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('bad-input', 'hud-assets', {input='invalid'}); "
        "assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('bad-pause', 'hud-assets', {pause='invalid'}); "
        "assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('bad-ui-scale', 'hud-assets', "
        "{ui_scale='enlarge'}); assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('bad-text-scale', 'hud-assets', "
        "{text_scale='shrink'}); assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('bad-transition', 'hud-assets', "
        "{transition='fade', duration_ms=0}); assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('bad-immediate', 'hud-assets', "
        "{transition='immediate', duration_ms=5}); assert(not ok and err ~= nil)\n"
        "ok, err = noveltea.layouts.mount('scene-menu', 'hud-assets', {owner='scene'}); "
        "assert(not ok and err ~= nil)",
        "typed-custom-layout-mounts"));

    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    const auto& layouts = fixture.session->presentation_state().mounted_layouts();
    const auto find_scoped = [&layouts](std::string_view name) {
        return std::find_if(layouts.begin(), layouts.end(), [name](const auto& layout) {
            const auto* scoped = std::get_if<core::ScopedLayoutMountKey>(&layout.key);
            return scoped != nullptr && scoped->instance.text() == name;
        });
    };
    const auto room_menu = find_scoped("room-menu");
    const auto session_hud = find_scoped("session-hud");
    const auto room_overlay = find_scoped("room-overlay");
    REQUIRE(room_menu != layouts.end());
    REQUIRE(session_hud != layouts.end());
    REQUIRE(room_overlay != layouts.end());
    CHECK(find_scoped("second-fade") == layouts.end());
    const auto room_menu_key = room_menu->key;
    CHECK(std::count_if(layouts.begin(), layouts.end(), [](const auto& layout) {
              const auto* scoped = std::get_if<core::ScopedLayoutMountKey>(&layout.key);
              return scoped != nullptr && scoped->instance.text() == "room-menu";
          }) == 1);
    CHECK(std::holds_alternative<core::CurrentRoomPresentationOwner>(room_menu->owner));
    CHECK(std::holds_alternative<core::SessionPresentationOwner>(session_hud->owner));
    CHECK(std::holds_alternative<core::RoomPresentationOwner>(room_overlay->owner));
    CHECK(room_menu->policy.plane == core::PresentationPlane::Modal);
    REQUIRE(room_menu->scale_overrides.ui);
    REQUIRE(room_menu->scale_overrides.text);
    CHECK(*room_menu->scale_overrides.ui == core::LayoutScaleInheritance::Ignore);
    CHECK(*room_menu->scale_overrides.text == core::LayoutScaleInheritance::Inherit);
    CHECK(room_menu->policy.local_order == 9);
    CHECK(room_menu->policy.clock == core::LayoutClockDomain::UnscaledPresentation);
    CHECK(room_menu->policy.input == core::LayoutInputMode::Modal);
    CHECK(room_menu->policy.gameplay_pause == core::GameplayPausePolicy::PauseWhileVisible);
    CHECK(room_menu->policy.visibility == core::LayoutVisibility::Hidden);
    CHECK(room_menu->policy.escape_dismissal == core::EscapeDismissalPolicy::Dismiss);
    CHECK(room_overlay->composition_group == core::PresentationCompositionGroup::World);
    REQUIRE(fixture.presentation.presentation_operations.size() == 1);
    const auto* entrance = std::get_if<core::LayoutFinitePresentationOperation>(
        &fixture.presentation.presentation_operations.back());
    REQUIRE(entrance);
    CHECK(entrance->common.duration == std::chrono::milliseconds{180});
    CHECK_FALSE(entrance->common.skippable);
    CHECK(entrance->target.layout == room_menu_key);
    CHECK_FALSE(entrance->completion.has_value());

    REQUIRE(
        execute_session_lua(fixture,
                            "local mounted, err = noveltea.layouts.mounted('room-menu', "
                            "{owner='current-room'}); assert(mounted ~= nil and err == nil); "
                            "assert(mounted.layout == 'hud-assets' and mounted.order == 9 and "
                            "mounted.plane == 'modal' and "
                            "mounted.ui_scale == 'ignore' and "
                            "mounted.text_scale == 'inherit' and "
                            "mounted.clock == 'unscaled-presentation' and "
                            "mounted.input == 'modal' and "
                            "mounted.pause == 'pause-while-visible' and "
                            "mounted.visible == false and mounted.dismiss_on_escape == true and "
                            "mounted.composition == 'interface')\n"
                            "local ok; ok, err = Game.save(23); assert(ok and err == nil)",
                            "typed-custom-layout-query-save"));
    (void)dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    CHECK(fixture.saves.has_slot(core::TypedSaveSlotId::manual(23)).value());

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.layouts.unmount('room-menu', {owner='current-room', "
        "transition='fade', duration_ms=90}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.layouts.unmount('session-hud', {owner='session'}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.layouts.unmount('room-overlay', {owner='room', room='start'}); "
        "assert(ok and err == nil)",
        "typed-custom-layout-unmount"));
    auto removed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(removed.diagnostics.empty());
    CHECK(find_scoped("room-menu") ==
          fixture.session->presentation_state().mounted_layouts().end());
    REQUIRE(fixture.presentation.presentation_operations.size() == 2);
    const auto* exit = std::get_if<core::LayoutFinitePresentationOperation>(
        &fixture.presentation.presentation_operations.back());
    REQUIRE(exit);
    CHECK(exit->common.duration == std::chrono::milliseconds{90});
    CHECK(exit->common.skippable);
    CHECK(exit->target.layout == room_menu_key);

    REQUIRE(execute_session_lua(fixture, "local ok, err = Game.load(23); assert(ok and err == nil)",
                                "typed-custom-layout-load"));
    auto load_request =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(load_request.diagnostics.empty());
    REQUIRE(load_request.session_replacement_request);
    commit_load_candidate(fixture, core::TypedSaveSlotId::manual(23));
    const auto& restored = fixture.session->presentation_state().mounted_layouts();
    CHECK(std::ranges::any_of(restored, [](const auto& layout) {
        const auto* scoped = std::get_if<core::ScopedLayoutMountKey>(&layout.key);
        return scoped != nullptr && scoped->instance.text() == "room-menu" &&
               layout.policy.plane == core::PresentationPlane::Modal &&
               layout.scale_overrides.ui == core::LayoutScaleInheritance::Ignore &&
               layout.scale_overrides.text == core::LayoutScaleInheritance::Inherit &&
               layout.policy.gameplay_pause == core::GameplayPausePolicy::PauseWhileVisible;
    }));
}

TEST_CASE("runtime Lua custom Layout mounts accept typed contract bindings and signal connections")
{
    Fixture fixture("comprehensive.json", {}, [](jsoncons::json& document) {
        auto& layouts = document["resources"]["layouts"];
        auto source =
            std::find_if(layouts.array_range().begin(), layouts.array_range().end(),
                         [](const jsoncons::json& value) { return value["id"] == "hud-assets"; });
        REQUIRE(source != layouts.array_range().end());
        auto layout = *source;
        layout["id"] = "contract-layout";
        layout["contract"] = jsoncons::json::object({
            {"inputs", jsoncons::json::array({
                           jsoncons::json::object({{"id", "count"},
                                                   {"type", "integer"},
                                                   {"nullable", false},
                                                   {"hasDefault", false},
                                                   {"defaultValue", nullptr}}),
                           jsoncons::json::object({{"id", "mood"},
                                                   {"type", "string"},
                                                   {"nullable", false},
                                                   {"hasDefault", false},
                                                   {"defaultValue", nullptr}}),
                           jsoncons::json::object({{"id", "paused"},
                                                   {"type", "boolean"},
                                                   {"nullable", false},
                                                   {"hasDefault", false},
                                                   {"defaultValue", nullptr}}),
                           jsoncons::json::object({{"id", "title"},
                                                   {"type", "string"},
                                                   {"nullable", false},
                                                   {"hasDefault", false},
                                                   {"defaultValue", nullptr}}),
                       })},
            {"signals", jsoncons::json::array({jsoncons::json::object(
                            {{"id", "confirm"}, {"fields", jsoncons::json::array()}})})},
            {"state", nullptr},
        });
        layouts.push_back(std::move(layout));
    });
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.layouts.mount('contract-widget', 'contract-layout', {"
        "owner='session', inputs={"
        "count={variable='count'}, "
        "mood={property='mood', target={kind='room', id='start'}}, "
        "paused={facet='gameplay-paused'}, title='Status'}, "
        "signals={'confirm'}}); assert(ok and err == nil)",
        "typed-layout-contract-mount"));
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    const auto& layouts = fixture.session->presentation_state().mounted_layouts();
    const auto mounted = std::ranges::find_if(layouts, [](const auto& value) {
        const auto* key = std::get_if<core::ScopedLayoutMountKey>(&value.key);
        return key && key->instance.text() == "contract-widget";
    });
    REQUIRE(mounted != layouts.end());
    REQUIRE(mounted->occurrence);
    CHECK(mounted->inputs.size() == 4);
    CHECK(mounted->connected_signals ==
          std::vector<core::LayoutSignalId>{core::LayoutSignalId::create("confirm").value()});
    CHECK(std::ranges::any_of(mounted->inputs, [](const auto& input) {
        return input.input.text() == "count" &&
               std::holds_alternative<core::LayoutVariableBinding>(input.source);
    }));
    CHECK(std::ranges::any_of(mounted->inputs, [](const auto& input) {
        return input.input.text() == "mood" &&
               std::holds_alternative<core::LayoutPropertyBinding>(input.source);
    }));
    CHECK(std::ranges::any_of(mounted->inputs, [](const auto& input) {
        return input.input.text() == "paused" &&
               std::holds_alternative<core::LayoutStandardFacetBinding>(input.source);
    }));
    CHECK(std::ranges::any_of(mounted->inputs, [](const auto& input) {
        const auto* literal = std::get_if<core::LayoutLiteralInput>(&input.source);
        return input.input.text() == "title" && literal &&
               literal->value == core::RuntimeValue{std::string{"Status"}};
    }));
}

TEST_CASE("runtime Lua custom gameplay Layouts can use active Scene ownership")
{
    Fixture fixture("scene-program.json");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    auto owner = fixture.session->gateway().presentation_owner(
        runtime::RuntimePresentationOwnerScope::Scene);
    REQUIRE(owner);
    CHECK(std::holds_alternative<core::ScenePresentationOwner>(*owner.value_if()));

    REQUIRE(
        execute_session_lua(fixture,
                            "local ok, err = noveltea.layouts.mount('scene-overlay', 'hud-assets', "
                            "{owner='scene', plane='world-overlay', composition='world'}); "
                            "assert(ok and err == nil)",
                            "typed-scene-layout-owner"));
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    const auto& layouts = fixture.session->presentation_state().mounted_layouts();
    const auto found = std::ranges::find_if(layouts, [](const auto& layout) {
        const auto* scoped = std::get_if<core::ScopedLayoutMountKey>(&layout.key);
        return scoped != nullptr && scoped->instance.text() == "scene-overlay";
    });
    REQUIRE(found != layouts.end());
    CHECK(std::holds_alternative<core::ScenePresentationOwner>(found->owner));
    CHECK(found->composition_group == core::PresentationCompositionGroup::World);
}

TEST_CASE("runtime Lua scoped presentation families share typed owner commands and queries")
{
    Fixture fixture;
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.set_background({owner='current-room', "
        "color='#223344', fit='contain'}); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_actor('speaker', 'hero', 'stage', 'default', "
        "'neutral', "
        "{owner='current-room', position='left', offset_x=0.1, offset_y=-0.2, scale=1.2}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_prop('lantern', {owner='current-room', "
        "asset='image-main', material='sprite-material', x=0.2, y=0.3, width=0.1, "
        "height=0.2, plane='world-overlay', order=6}); assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.set_environment('rain-query', 'sprite-material', "
        "{owner='current-room', asset='image-main', stop_key='weather-query', order=7}); "
        "assert(ok and err == nil)",
        "typed-scoped-presentation-set"));
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());

    REQUIRE(execute_session_lua(
        fixture,
        "local background, err = noveltea.presentation.background({owner='current-room'}); "
        "assert(background ~= nil and err == nil and background.color == '#223344')\n"
        "local actor; actor, err = noveltea.presentation.actor('speaker', "
        "{owner='current-room'}); assert(actor ~= nil and err == nil and "
        "actor.character == 'hero' and actor.pose == 'default' and actor.scale == 1.2)\n"
        "local prop; prop, err = noveltea.presentation.prop('lantern', "
        "{owner='current-room'}); assert(prop ~= nil and err == nil and prop.asset == "
        "'image-main' and prop.order == 6 and prop.visible == true)\n"
        "local environment; environment, err = noveltea.presentation.environment("
        "'rain-query', {owner='current-room'}); assert(environment ~= nil and err == nil and "
        "environment.stop_key == 'weather-query' and environment.order == 7)",
        "typed-scoped-presentation-query"));

    REQUIRE(execute_session_lua(
        fixture,
        "local ok, err = noveltea.presentation.clear_background({owner='current-room'}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.clear_actor('speaker', {owner='current-room'}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.clear_prop('lantern', {owner='current-room'}); "
        "assert(ok and err == nil)\n"
        "ok, err = noveltea.presentation.clear_environment('rain-query', "
        "{owner='current-room'}); assert(ok and err == nil)",
        "typed-scoped-presentation-clear"));
    auto cleared = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(cleared.diagnostics.empty());
    CHECK(fixture.session->presentation_state().background_overrides().empty());
    CHECK(fixture.session->presentation_state().actors().empty());
    CHECK(fixture.session->presentation_state().presentation_props().empty());
    CHECK(fixture.session->presentation_state().presentation_environments().empty());
}

TEST_CASE("Layout event capability profiles admit gameplay presentation and deny shell mutation")
{
    Fixture fixture;
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(execute_session_lua_with_profile(
        fixture,
        "local ok, err = noveltea.layouts.mount('event-menu', 'hud-assets', "
        "{owner='current-room', plane='menu-overlay'}); assert(ok and err == nil)",
        "gameplay-layout-event", runtime::RuntimeCapabilityProfile::GameplayLayoutEvent));
    REQUIRE(execute_session_lua_with_profile(
        fixture,
        "local ok, err = noveltea.layouts.mount('forbidden-menu', 'hud-assets', "
        "{owner='session'}); shell_layout_denied = (not ok and err ~= nil and "
        "string.find(err, 'not admitted', 1, true) ~= nil)",
        "shell-layout-event", runtime::RuntimeCapabilityProfile::ShellLayoutEvent));
    auto denied = fixture.runtime.evaluate_bool("shell_layout_denied", "shell-layout-denied");
    REQUIRE(denied);
    CHECK(denied.value());
    auto flushed = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::milliseconds{0}}});
    REQUIRE(flushed.diagnostics.empty());
    CHECK(std::ranges::any_of(
        fixture.session->presentation_state().mounted_layouts(), [](const auto& layout) {
            const auto* scoped = std::get_if<core::ScopedLayoutMountKey>(&layout.key);
            return scoped != nullptr && scoped->instance.text() == "event-menu";
        }));
    CHECK_FALSE(std::ranges::any_of(
        fixture.session->presentation_state().mounted_layouts(), [](const auto& layout) {
            const auto* scoped = std::get_if<core::ScopedLayoutMountKey>(&layout.key);
            return scoped != nullptr && scoped->instance.text() == "forbidden-menu";
        }));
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

TEST_CASE("runtime Lua pause blocks gameplay and is reset by typed load")
{
    Fixture fixture;
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(execute_session_lua(fixture,
                                "local ok, err = Game.pause(); assert(ok and err == nil)\n"
                                "ok, err = Game.pause(); assert(ok and err == nil)\n"
                                "paused_value = assert(Game.paused())\n"
                                "ok, err = Game.save(13); assert(ok and err == nil)",
                                "typed-pause"));
    auto paused =
        dispatch_settled(*fixture.session, core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(paused.diagnostics.empty());
    CHECK(published_view(paused).gameplay_paused);
    auto paused_value = fixture.runtime.evaluate_bool("paused_value", "typed-pause-value");
    REQUIRE(paused_value);
    CHECK(paused_value.value());

    auto blocked = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(blocked.disposition == runtime::RuntimeInputDisposition::Unhandled);
    CHECK_FALSE(blocked.publication.has_value());
    CHECK(published_view(paused).gameplay_paused);

    REQUIRE(
        execute_session_lua(fixture, "local ok = Game.load(13); assert(ok)", "typed-pause-load"));
    auto load_request =
        fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(load_request.diagnostics.empty());
    REQUIRE(load_request.session_replacement_request);
    commit_load_candidate(fixture, core::TypedSaveSlotId::manual(13));
    CHECK_FALSE(fixture.session->explicit_gameplay_paused());
    REQUIRE(execute_session_lua(fixture,
                                "local ok, err = Game.resume(); assert(ok and err == nil); "
                                "assert(Game.paused() == false)",
                                "typed-pause-resume"));
}

TEST_CASE("Lua profile APIs are transaction-bound and enforce read-only capabilities", "[profile]")
{
    auto document = load_document("scene-program.json");
    document["unlocks"] =
        jsoncons::json::object({{"ending", jsoncons::json::object({{"kind", "ending"}})}});
    document["profileProperties"] = noveltea::core::json_access::parse(R"json({
        "count":{"type":"integer","nullable":false,"hasDefault":true,"defaultValue":0},
        "data":{"type":"object","nullable":false,"hasDefault":true,
            "defaultValue":{"items":[]},
            "fields":[{"id":"items","required":true,"shape":
                {"type":"array","nullable":false,"hasDefault":false,"defaultValue":null,
                 "items":{"type":"string","nullable":true,"hasDefault":false,"defaultValue":null}}}]}
    })json")
                                        .value();
    std::string source = R"lua(
        assert(Game.profile == noveltea.profile)
        assert(Game.profile.get('count') == 0)
        assert(Game.profile.is_unlocked('ending') == false)
        assert(Game.profile.set('count', 3))
        assert(Game.profile.unlock('ending'))
        assert(noveltea.profile.get('count') == 3)
        assert(noveltea.profile.is_unlocked('ending'))
        assert(Game.profile.set('data', {items={}}))
        assert(Game.profile.set('data', {items={'x', Data.null}}))
        local copy = Game.profile.get('data')
        assert(copy.items[1] == 'x' and copy.items[2] == Data.null)
        copy.items[1] = 'changed'
        assert(Game.profile.get('data').items[1] == 'x')
        local cyclic = {}; cyclic.items = cyclic
        for _, bad in ipairs({cyclic, {items={[2]='gap'}}, {items={false}}, {items={}, extra=true}}) do
            local ok, err = Game.profile.set('data', bad)
            assert(not ok and type(err) == 'string')
        end
        local unknown = 'miss' .. 'ing'
        local value, err = Game.profile.get(unknown)
        assert(value == nil and type(err) == 'string')
        local unlocked, unlock_err = Game.profile.is_unlocked(unknown)
        assert(unlocked == nil and type(unlock_err) == 'string')
        assert(not Game.profile.unlock(unknown))
        assert(not Game.profile.set(unknown, 1))
        assert(not Game.profile.clear(unknown))
        assert(not Game.profile.set('count', 'bad'))
        assert(not Game.profile.set('count', math.huge))
        assert(Game.profile.clear('count'))
        assert(Game.profile.get('count') == 0)
        assert(Game.profile.set('count', 7))
    )lua";
    bool fail = false;
    SECTION("Accepted script transaction persists") { fail = false; }
    SECTION("A script fault discards every pending profile mutation")
    {
        fail = true;
        source += "\nerror('reject profile transaction')";
    }
    document["definitions"]["scenes"][1]["program"]["events"] = scene_events(jsoncons::json::array(
        {jsoncons::json::object({{"id", "profile-script"},
                                 {"kind", "run-lua"},
                                 {"autosaveSafePoint", false},
                                 {"mayYield", false},
                                 {"source", source}}),
         jsoncons::json::object({{"id", "wait"}, {"kind", "wait-input"}, {"skippable", false}})}));
    auto project = decode_document(std::move(document), "lua-profile.json");
    test_support::MemoryScriptSource sources;
    ScriptRuntime runtime;
    REQUIRE(runtime.initialize({&sources}));
    prepare_project_scripts(runtime, project);
    FakePresentationRuntime presentation;
    core::MemoryPlayerProfileStorage storage;
    core::Diagnostics recovery;
    auto opened = core::PlayerProfileRepository::open(storage, project.profile_declarations(),
                                                      project.settings().accessibility, recovery);
    REQUIRE(opened);
    auto& repository = opened.value();
    auto created = runtime::RuntimeSession::create(
        project, runtime, test_support::presentation_model(), presentation, repository.save_slots(),
        "en", {}, {}, {.repository = &repository});
    REQUIRE(created);
    auto session = std::move(created).value();
    const auto count = core::ProfilePropertyId::create("count").value();
    const auto ending = core::UnlockId::create("ending").value();
    auto started = session->dispatch(core::StartRuntimeInput{});
    INFO((started.diagnostics.empty() ? "" : started.diagnostics.front().message));
    if (fail) {
        CHECK(started.disposition == runtime::RuntimeInputDisposition::Failed);
        CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{0}});
        CHECK_FALSE(repository.state().unlocked().contains(ending));
        return;
    }
    REQUIRE(started.accepted());
    CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{7}});
    CHECK(repository.state().unlocked().contains(ending));

    runtime::RuntimeCapabilityIssuer issuer(session->gateway(), session->gateway().generation());
    for (const auto profile : {runtime::RuntimeCapabilityProfile::SynchronousExpression,
                               runtime::RuntimeCapabilityProfile::StageControllerActivity,
                               runtime::RuntimeCapabilityProfile::StaticLayoutInitialization,
                               runtime::RuntimeCapabilityProfile::OnGameReady,
                               runtime::RuntimeCapabilityProfile::GameplayLayoutEvent,
                               runtime::RuntimeCapabilityProfile::ShellLayoutEvent,
                               runtime::RuntimeCapabilityProfile::Tooling}) {
        auto capabilities = issuer.issue(profile);
        REQUIRE(capabilities);
        CHECK(capabilities->can_query(runtime::RuntimeCapabilityGroup::Profile));
        CHECK_FALSE(capabilities->can_command(runtime::RuntimeCapabilityGroup::Profile));
        auto invoked = runtime.invoke({.source = R"lua(
                assert(Game.profile.get('count') == 7)
                assert(Game.profile.is_unlocked('ending'))
                local ok, err = Game.profile.set('count', 99)
                assert(not ok and type(err) == 'string')
                assert(not Game.profile.clear('count'))
                assert(not Game.profile.unlock('ending'))
            )lua",
                                       .chunk_name = "profile-read-only",
                                       .result_kind = runtime::ScriptInvocationResultKind::None},
                                      *capabilities);
        INFO((invoked ? "" : invoked.error().message));
        REQUIRE(invoked);
    }
    REQUIRE(runtime.execute(R"lua(
        local value, err = Game.profile.get('count')
        assert(value == nil and type(err) == 'string')
        assert(not Game.profile.set('count', 99))
    )lua"));
    CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{7}});

    // Ordinary Layout issuance remains read-only; the owner-thread callback
    // scope is revocable, and never writes merely because the handler returned.
    session->bind_profile_host_admission();
    const auto capture = [&](std::int64_t value, bool succeeded,
                             std::vector<core::RuntimeInputMessage> inputs = {},
                             bool shell = false) {
        auto scope = session->begin_layout_profile_event();
        REQUIRE(scope);
        auto caps = issuer.issue_layout_profile_event(scope);
        REQUIRE(caps.can_command(runtime::RuntimeCapabilityGroup::Profile));
        auto invoked = runtime.invoke(
            {.source = "assert(Game.profile.set('count', " + std::to_string(value) +
                       ")); assert(Game.profile.get('count') == " + std::to_string(value) + ")",
             .chunk_name = "layout-profile-write",
             .result_kind = runtime::ScriptInvocationResultKind::None},
            caps);
        REQUIRE(invoked);
        CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{7}});
        core::Diagnostics diagnostics;
        auto transaction =
            session->finish_layout_profile_event(scope, succeeded, inputs, shell, diagnostics);
        CHECK_FALSE(caps.can_command(runtime::RuntimeCapabilityGroup::Profile));
        CHECK_FALSE(caps.set_profile_property(count, core::PersistableValue{std::int64_t{999}}));
        CHECK(inputs.empty());
        if (shell && succeeded)
            REQUIRE_FALSE(diagnostics.empty());
        else
            CHECK(diagnostics.empty());
        return transaction;
    };
    CHECK_FALSE(capture(10, false));
    CHECK_FALSE(capture(11, true, {}, true));
    {
        auto dropped = capture(12, true);
        REQUIRE(dropped);
    }
    const auto invalid_choice = core::SceneChoiceOptionId::create("not-a-choice").value();
    auto rejected = capture(13, true, {core::SelectSceneChoiceInput{invalid_choice}});
    REQUIRE(rejected);
    CHECK_FALSE(session->dispatch(*rejected).accepted());
    (void)session->settle_profile_host_transaction(false);
    CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{7}});
    auto host_rejected = capture(14, true);
    REQUIRE(host_rejected);
    REQUIRE(session->dispatch(*host_rejected).accepted());
    CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{7}});
    (void)session->settle_profile_host_transaction(false);
    auto accepted = capture(15, true);
    REQUIRE(accepted);
    REQUIRE(session->dispatch(*accepted).accepted());
    CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{7}});
    CHECK(session->settle_profile_host_transaction(true).empty());
    CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{15}});
    CHECK_FALSE(session->dispatch(*accepted).accepted());
    CHECK(repository.state().properties().at(count) == core::PersistableValue{std::int64_t{15}});
}

TEST_CASE("runtime Lua pause takes effect before the next typed instruction")
{
    auto document = load_document("scene-program.json");
    auto& opening = document.at("definitions").at("scenes").at(1);
    opening["program"]["events"] = scene_events(jsoncons::json::array(
        {jsoncons::json::object(
             {{"id", "pause"},
              {"kind", "run-lua"},
              {"autosaveSafePoint", false},
              {"mayYield", false},
              {"source", "local ok, err = Game.pause(); assert(ok and err == nil)"}}),
         set_global_property_instruction("after-pause", "count", 77)}));
    auto project = decode_document(std::move(document), "typed-pause-in-flow.json");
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

    auto paused = session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(paused.diagnostics.empty());
    CHECK(published_view(paused).gameplay_paused);
    CHECK(session->gateway().global_property(make_id<core::PropertyIdTag>("count")).value() ==
          core::RuntimeValue{std::int64_t{2}});

    runtime::RuntimeCapabilityIssuer issuer(session->gateway(), session->gateway().generation());
    auto capabilities = issuer.issue(runtime::RuntimeCapabilityProfile::GameplayScript);
    REQUIRE(capabilities.has_value());
    auto invoked = runtime.invoke(
        runtime::ScriptInvocationRequest{
            .source = "local ok, err = Game.resume(); assert(ok and err == nil)",
            .chunk_name = "typed-pause-in-flow-resume",
            .source_context = session->gateway().current_source_context(),
            .result_kind = runtime::ScriptInvocationResultKind::None},
        *capabilities);
    REQUIRE(invoked);
    auto resumed = session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::microseconds{0}}});
    REQUIRE(resumed.diagnostics.empty());
    CHECK_FALSE(published_view(resumed).gameplay_paused);
    CHECK(session->gateway().global_property(make_id<core::PropertyIdTag>("count")).value() ==
          core::RuntimeValue{std::int64_t{77}});
}

TEST_CASE("effective Layout pause gates gameplay without changing Lua pause state")
{
    Fixture fixture;
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    fixture.session->set_effective_gameplay_pause(
        {.paused = true,
         .active_sources = {{.kind = core::GameplayPauseSourceKind::MountedLayout,
                             .layout_instance = core::MountedLayoutInstanceId::from_number(41)}}});

    auto blocked = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(blocked.disposition == runtime::RuntimeInputDisposition::Unhandled);
    const auto& blocked_view = published_view(blocked);
    CHECK_FALSE(blocked_view.gameplay_paused);
    CHECK(blocked_view.effective_gameplay_pause.paused);
    REQUIRE(blocked_view.effective_gameplay_pause.active_sources.size() == 1);

    REQUIRE(execute_session_lua(fixture,
                                "assert(Game.paused() == false); "
                                "local ok, err = Game.resume(); assert(ok and err == nil)",
                                "typed-effective-pause"));
    auto lifecycle = fixture.session->dispatch(core::RuntimeInputMessage{core::StopRuntimeInput{}});
    REQUIRE(lifecycle.diagnostics.empty());
    CHECK_FALSE(lifecycle.publication.has_value());
    CHECK(blocked_view.effective_gameplay_pause.paused);

    fixture.session->set_effective_gameplay_pause({});
    auto admitted = fixture.session->dispatch(
        core::RuntimeInputMessage{core::AdvanceTimeInput{std::chrono::microseconds{0}}});
    CHECK(admitted.disposition != runtime::RuntimeInputDisposition::Unhandled);
    CHECK_FALSE(published_view(admitted).effective_gameplay_pause.paused);
}

TEST_CASE("effective pause derives explicit state from the authoritative runtime session")
{
    Fixture fixture;
    CHECK_FALSE(fixture.session->explicit_gameplay_paused());
    REQUIRE(execute_session_lua(fixture, "local ok, err = Game.pause(); assert(ok and err == nil)",
                                "typed-explicit-pause-source"));
    CHECK(fixture.session->explicit_gameplay_paused());
    REQUIRE(execute_session_lua(fixture, "local ok, err = Game.resume(); assert(ok and err == nil)",
                                "typed-explicit-resume-source"));
    CHECK_FALSE(fixture.session->explicit_gameplay_paused());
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
                  {"position", jsoncons::json::object({{"offset", 1}, {"order", 0}})},
                  {"action", "upsert"},
                  {"filterKind", "low-pass"},
                  {"target", jsoncons::json::object({{"kind", "bus"}, {"purpose", "voice"}})},
                  {"params",
                   jsoncons::json::object({{"cutoffHz", 500}, {"order", 2}, {"wet", 1.0}})},
                  {"fadeMs", 120}}),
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
                 {{"id", "clear"},
                  {"kind", "audio-filter"},
                  {"position", jsoncons::json::object({{"offset", 4}, {"order", 0}})},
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
                  {"gain", 0.75},
                  {"pan", -0.25},
                  {"waitForCompletion", true},
                  {"speechSync", speech_sync},
                  {"skipBehavior", "stop"}}),
             jsoncons::json::object(
                 {{"id", "sfx-after"},
                  {"kind", "sound-effect"},
                  {"position", jsoncons::json::object({{"offset", 3}, {"order", 0}})},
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
    REQUIRE(presentation.audio_operations.size() == 2);
    const auto awaited = presentation.audio_operations.back();
    CHECK(awaited.purpose == core::compiled::AudioPurpose::Voice);
    CHECK(awaited.speaker == make_id<core::CharacterIdTag>("hero"));
    CHECK(awaited.speech_sync == speech_sync);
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
                const auto& advance = std::get<core::AdvanceDialogueRevealInput>(recorded[i]);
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
        std::get_if<core::CameraPunchOperation>(&presentation.presentation_operations.front());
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

TEST_CASE("Stage Activity retains the pre-entry checkpoint and settles typed mock outcomes",
          "[stage-activity]")
{
    const bool allow_rollback = GENERATE(true, false);
    CAPTURE(allow_rollback);
    Fixture fixture("scene-program.json", {}, [allow_rollback](jsoncons::json& document) {
        document["settings"]["rollback"] =
            jsoncons::json::object({{"allowAcrossStageActivities", allow_rollback}});
        document["resources"]["scripts"].push_back(jsoncons::json::object(
            {{"id", "activity-controller"},
             {"source",
              jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
        document["stages"].push_back(noveltea::core::json_access::parse(R"JSON(
          {"id":"activity","space":"world-3d","nodes":[
            {"id":"camera","camera":{"projection":"perspective-3d","fovDeg":60,"near":1,"far":20}},
            {"id":"controller","controller":{"script":{"kind":"script","id":"activity-controller"},
              "activityContract":{"inputs":{"count":{"type":"integer"}},
              "outcomes":{"done":{"payload":{"type":"integer"}}},"allowCancel":true}}}
          ]}
        )JSON")
                                         .value());
        auto& opening = document.at("definitions").at("scenes").at(1);
        auto instructions =
            jsoncons::json::array({set_global_property_instruction("before", "count", 7)});
        instructions.push_back(noveltea::core::json_access::parse(R"JSON({
          "id":"activity","kind":"run-stage-activity","stage":{"kind":"stage","id":"activity"},
          "inputs":{"count":{"globalProperty":{"kind":"property","id":"count"}}},
          "outcomes":{"done":{"targetInstructionId":"finished","payloadProperty":{"kind":"property","id":"count"}}},
          "onCancel":"cancelled","onFault":"faulted"
        })JSON")
                                   .value());
        for (const auto* step : {"finished", "cancelled", "faulted"})
            instructions.push_back(jsoncons::json::object(
                {{"id", step}, {"kind", "wait-input"}, {"skippable", false}}));
        opening["program"]["events"] = scene_events(std::move(instructions));
        opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
        document["flowPrediction"] = nullptr;
    });
    auto start = fixture.session->dispatch(core::StartRuntimeInput{});
    REQUIRE(start.diagnostics.empty());
    const auto count = make_id<core::PropertyIdTag>("count");
    REQUIRE(fixture.session->gateway().global_property(count).value() ==
            core::RuntimeValue{std::int64_t{7}});
    REQUIRE(fixture.session->checkpoint_service().latest_checkpoint());
    const auto retained = fixture.session->checkpoint_service().latest_checkpoint()->encoded_save;
    auto decoded = core::decode_save_state_text(fixture.project, retained, "activity-pre-entry");
    REQUIRE(decoded);
    REQUIRE_FALSE(decoded.value().flow_stack.empty());
    const auto& frame = std::get<core::SavedSceneFrame>(decoded.value().flow_stack.back());
    CHECK(std::holds_alternative<core::SceneActivityPreEntryPosition>(frame.position.substate));
    REQUIRE(fixture.session->checkpoint_service().rollback_history().find(1));
    const auto entered = fixture.session->dispatch(core::AdvanceTimeInput{});
    REQUIRE(entered.diagnostics.empty());
    REQUIRE(entered.publication);
    REQUIRE(entered.publication->stages);
    REQUIRE(entered.publication->stages->activity);
    const auto snapshot = entered.publication->stages;
    const auto& state = fixture.session->presentation_state();
    REQUIRE(state.blocker());
    const auto* activity = std::get_if<core::StageActivityFlowBlocker>(&*state.blocker());
    REQUIRE(activity);
    CHECK(static_cast<bool>(fixture.session->checkpoint_service().rollback_history().find(1)) ==
          allow_rollback);
    CHECK_FALSE(fixture.session->checkpoint_service().rollback_history().find(2));
    CHECK_FALSE(fixture.session->prepare_rollback_candidate(1, fixture.script_port,
                                                            fixture.presentation, fixture.saves));
    const auto owner = activity->owner;
    const auto handle = activity->handle;
    const auto activity_session = state.presentation_session_id();
    CHECK(snapshot->activity->session == activity_session);
    CHECK(snapshot->activity->inputs == activity->inputs);
    CHECK(state.desired_mounted_stages().empty());
    const auto mounted =
        std::ranges::find(snapshot->stages, snapshot->activity->mount, &core::MountedStage::key);
    REQUIRE(mounted != snapshot->stages.end());
    CHECK(mounted->stage.text() == "activity");
    for (const auto& output : snapshot->outputs)
        if (const auto* viewport = std::get_if<core::ViewportOutput>(&output.target))
            if (output.stage != snapshot->activity->mount)
                CHECK_FALSE(viewport->admits_input);
    const auto primary = std::ranges::find_if(mounted->nodes, [](const auto& node) {
        return std::ranges::any_of(node.attachments, [](const auto& raw) {
            const auto* controller = std::get_if<core::StageControllerAttachment>(&raw);
            return controller && controller->activity_contract.has_value();
        });
    });
    REQUIRE(primary != mounted->nodes.end());
    const auto& primary_node = *primary;
    CHECK(activity->inputs.at("count") == core::CompositionValue{std::int64_t{7}});
    CHECK(fixture.session->checkpoint_service().latest_checkpoint()->encoded_save == retained);
    CHECK(fixture.session->dispatch(core::FastForwardInput{}).disposition ==
          runtime::RuntimeInputDisposition::Unhandled);
    auto rejected_batch = fixture.session->dispatch(core::ControllerCommandBatchInput{
        primary_node.occurrence,
        primary_node.key,
        {core::ControllerPropertyCommand{std::nullopt, count,
                                         core::RuntimeValue{std::int64_t{88}}}}});
    CHECK(diagnostics_have_code(rejected_batch.diagnostics, "runtime.controller_modal_activity"));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
    auto invalid = fixture.session->dispatch(
        core::MockStageActivityOutcomeInput{"done", core::CompositionValue{std::int64_t{9}},
                                            core::CompositionInputs{{"count", std::int64_t{8}}}});
    CHECK(diagnostics_have_code(invalid.diagnostics, "execution.activity_expected_inputs"));
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::StageActivityFlowBlocker>(
        *fixture.session->presentation_state().blocker()));
    const auto slot = core::TypedSaveSlotId::manual(44);
    REQUIRE(fixture.session->dispatch(core::SaveRuntimeInput{slot}).diagnostics.empty());
    CHECK(fixture.saves.read_slot(slot).value() == retained);
    REQUIRE(fixture.session->dispatch(core::SaveRuntimeInput{core::TypedSaveSlotId::autosave()})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().pending_deferred_autosave());
    // Exercise the actual Lua callback buffer, including fault after finish.
    ScriptRuntime controllers;
    REQUIRE(controllers.initialize({&fixture.sources}));
    REQUIRE(controllers.prepare_project_modules(fixture.project));
    runtime::RuntimeCapabilityIssuer issuer(fixture.session->gateway(),
                                            fixture.session->gateway().generation());
    const core::StageEvaluationSamples samples;
    const auto invoke = [&](const std::shared_ptr<StageControllerContext>& context,
                            std::string source) {
        auto environment = controllers.create_controller_environment();
        REQUIRE(environment);
        return controllers.invoke_controller_callback(
            environment.value(), {.source = std::move(source), .chunk_name = "activity-callback"},
            issuer, std::nullopt, context, snapshot.get(), &samples);
    };
    auto faulted =
        std::make_shared<StageControllerContext>(primary_node.occurrence, &fixture.project);
    CHECK_FALSE(invoke(
        faulted, "assert(__nt_controller_ctx:finish('done', 99)); error('fault after finish')"));
    CHECK_FALSE(faulted->take_activity_completion());
    auto context =
        std::make_shared<StageControllerContext>(primary_node.occurrence, &fixture.project);
    auto clean = invoke(
        context, "local ctx = __nt_controller_ctx; assert(ctx.inputs.count == 7); "
                 "assert(not Game.set_prop('count', 100)); assert(not ctx:finish('bad', 9)); "
                 "assert(ctx:finish('done', 9)); assert(not ctx:cancel())");
    REQUIRE(clean);
    CHECK_FALSE(clean.value().batch);
    auto completion = context->take_activity_completion();
    REQUIRE(completion);
    REQUIRE(fixture.session->dispatch(core::BeginPlaybackInput{}).diagnostics.empty());
    auto finish = fixture.session->dispatch(*completion);
    REQUIRE(finish.diagnostics.empty());
    REQUIRE(finish.publication);
    REQUIRE(finish.publication->stages);
    CHECK_FALSE(finish.publication->stages->activity);
    CHECK_FALSE(fixture.session->checkpoint_service().pending_deferred_autosave());
    const auto recorded = fixture.session->recorded_stage_activity_outcomes();
    REQUIRE(recorded.size() == 1);
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});
    const auto post_exit = fixture.session->checkpoint_service().latest_checkpoint()->encoded_save;
    if (allow_rollback) {
        ScriptRuntime candidate_runtime;
        REQUIRE(candidate_runtime.initialize({&fixture.sources}));
        prepare_project_scripts(candidate_runtime, fixture.project);
        RecordingScriptPort candidate_scripts{candidate_runtime};
        FakePresentationRuntime candidate_presentation;
        const auto& history = fixture.session->checkpoint_service().rollback_history();
        REQUIRE(history.backward_target(1));
        CHECK(history.backward_target(1)->id == 1);
        auto candidate = fixture.session->prepare_rollback_candidate(
            1, candidate_scripts, candidate_presentation, fixture.saves);
        REQUIRE(candidate);
        REQUIRE(candidate.value()->publish_initial_state().diagnostics.empty());
        REQUIRE(candidate.value()->dispatch(core::AdvanceTimeInput{}).diagnostics.empty());
        CHECK_FALSE(candidate.value()->presentation_state().blocker());
        CHECK(candidate.value()->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{7}});
        REQUIRE(candidate.value()->dispatch(core::ContinueInput{}).diagnostics.empty());
        REQUIRE(candidate.value()->presentation_state().blocker());
        CHECK(std::holds_alternative<core::StageActivityFlowBlocker>(
            *candidate.value()->presentation_state().blocker()));
        CHECK(fixture.session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{9}});
    } else {
        CHECK_FALSE(fixture.session->checkpoint_service().rollback_history().backward_target(1));
    }
    auto stale = fixture.session->dispatch(
        core::CompleteStageActivityInput{activity_session,
                                         owner,
                                         handle,
                                         core::StageActivitySettlement::Finished,
                                         "done",
                                         core::CompositionValue{std::int64_t{99}},
                                         {}});
    CHECK(diagnostics_have_code(stale.diagnostics, "execution.stale_stage_activity"));
    commit_load_candidate(fixture, slot);
    REQUIRE(fixture.session->dispatch(core::AdvanceTimeInput{}).diagnostics.empty());
    REQUIRE(fixture.session->presentation_state().blocker());
    CHECK(std::holds_alternative<core::StageActivityFlowBlocker>(
        *fixture.session->presentation_state().blocker()));
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{7}});
    CHECK(diagnostics_have_code(fixture.session->dispatch(*completion).diagnostics,
                                "execution.stale_stage_activity"));
    REQUIRE(fixture.session->dispatch(core::ReplayPlaybackInput{}).diagnostics.empty());
    REQUIRE(fixture.session->dispatch(recorded.front().input).diagnostics.empty());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});
    CHECK(fixture.session->checkpoint_service().latest_checkpoint()->encoded_save == post_exit);
    commit_load_candidate(fixture, slot);
    REQUIRE(fixture.session->dispatch(core::AdvanceTimeInput{}).diagnostics.empty());
    REQUIRE(fixture.session
                ->dispatch(core::MockStageActivityOutcomeInput{
                    "done", core::CompositionValue{std::int64_t{9}},
                    core::CompositionInputs{{"count", std::int64_t{7}}}})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().latest_checkpoint()->encoded_save == post_exit);
    // Distinct cancellation and fault targets must not apply a payload write.
    const auto settle = [&](core::StageActivitySettlement settlement, std::string_view target) {
        commit_load_candidate(fixture, slot);
        REQUIRE(fixture.session->dispatch(core::AdvanceTimeInput{}).diagnostics.empty());
        const auto& live = fixture.session->presentation_state();
        REQUIRE(live.blocker());
        const auto* active = std::get_if<core::StageActivityFlowBlocker>(&*live.blocker());
        REQUIRE(active);
        auto exited = fixture.session->dispatch(core::CompleteStageActivityInput{
            live.presentation_session_id(), active->owner, active->handle, settlement, {}, {}, {}});
        REQUIRE(exited.diagnostics.empty());
        REQUIRE_FALSE(live.flow_stack().empty());
        const auto& resumed = std::get<core::SceneFrame>(live.flow_stack().back());
        REQUIRE(resumed.position.next_step);
        CHECK(resumed.position.next_step->text() == target);
        CHECK(fixture.session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{7}});
        REQUIRE(exited.publication);
        REQUIRE(exited.publication->stages);
        CHECK_FALSE(exited.publication->stages->activity);
    };
    settle(core::StageActivitySettlement::Cancelled, "cancelled");
    settle(core::StageActivitySettlement::Faulted, "faulted");

    // An asynchronous admission rejection returns to the pre-entry source,
    // then advances down the authored fault branch instead of retrying entry.
    commit_load_candidate(fixture, slot);
    fixture.presentation.defer_operation_publication = true;
    const auto pending = fixture.session->dispatch(core::AdvanceTimeInput{});
    REQUIRE(pending.diagnostics.empty());
    REQUIRE(fixture.presentation.last_candidate_operation);
    REQUIRE_FALSE(fixture.session->controller_snapshot_settled());
    REQUIRE(fixture.session->settle_presentation_publication(
        *fixture.presentation.last_candidate_operation, false));
    fixture.presentation.defer_operation_publication = false;
    REQUIRE(fixture.session->dispatch(core::AdvanceTimeInput{}).diagnostics.empty());
    const auto& rejected = fixture.session->presentation_state();
    REQUIRE_FALSE(rejected.flow_stack().empty());
    const auto& resumed = std::get<core::SceneFrame>(rejected.flow_stack().back());
    REQUIRE(resumed.position.next_step);
    CHECK(resumed.position.next_step->text() == "faulted");
    REQUIRE(rejected.blocker());
    CHECK(std::holds_alternative<core::InputFlowBlocker>(*rejected.blocker()));
}

TEST_CASE("blocking Scene play-video defers saves until next checkpoint, restores to replay "
          "movie, and recovers safely from failure",
          "[cinematic]")
{
    std::optional<std::uint64_t> video_duration = 800;
    Fixture fixture(
        "scene-program.json", {},
        [](jsoncons::json& document) {
            document["resources"]["assets"].push_back(
                jsoncons::json::object({{"id", "intro-video"},
                                        {"kind", "video"},
                                        {"path", "assets/video/intro.mp4"},
                                        {"aliases", jsoncons::json::array()}}));
            auto& opening = document["definitions"]["scenes"][1];
            REQUIRE(opening["id"] == "opening");
            opening["program"]["events"] = scene_events(jsoncons::json::array(
                {set_global_property_instruction("before-movie", "count", 2),
                 jsoncons::json::object(
                     {{"id", "wait-before"}, {"kind", "wait-input"}, {"skippable", false}}),
                 jsoncons::json::object(
                     {{"id", "play-intro"},
                      {"kind", "play-video"},
                      {"owner", "invocation"},
                      {"video", jsoncons::json::object({{"kind", "asset"}, {"id", "intro-video"}})},
                      {"audioSource", "embedded"},
                      {"volume", 1.0},
                      {"muted", false},
                      {"backgroundAudioMix", "pause"},
                      {"waitForCompletion", true},
                      {"fit", "fit"},
                      {"targetRect", jsoncons::json::null()},
                      {"background", "#000000"},
                      {"skipPolicy", "always"},
                      {"allowPlayerControls", true},
                      {"order", 0}}),
                 set_global_property_instruction("after-movie", "count", 9),
                 jsoncons::json::object(
                     {{"id", "wait-after"}, {"kind", "wait-input"}, {"skippable", false}})}));
            document["flowPrediction"] = nullptr;
        },
        {},
        [&](const core::AssetId& id, std::string_view) -> std::optional<std::uint64_t> {
            return id.text() == "intro-video" ? video_duration : std::nullopt;
        });
    fixture.presentation.install_barrier_on_presentation_accept = true;

    const auto count = make_id<core::PropertyIdTag>("count");
    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{2}});
    REQUIRE(fixture.session->checkpoint_service().latest_checkpoint());
    const auto pre_movie_checkpoint =
        fixture.session->checkpoint_service().latest_checkpoint()->encoded_save;
    const auto pre_slot = core::TypedSaveSlotId::manual(31);
    REQUIRE(
        dispatch_settled(*fixture.session, core::SaveRuntimeInput{pre_slot}).diagnostics.empty());

    // Advance from pre-movie checkpoint into blocking play-video.
    auto played = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    REQUIRE(played.diagnostics.empty());
    REQUIRE(fixture.presentation.presentation_operations.size() == 1);
    const auto* op =
        std::get_if<core::PlayVideoOperation>(&fixture.presentation.presentation_operations.back());
    REQUIRE(op != nullptr);
    CHECK(op->video.text() == "intro-video");
    CHECK(op->background_audio_mix == core::compiled::CinematicBackgroundAudioMix::Pause);
    CHECK(op->common.duration == std::chrono::milliseconds{800});
    CHECK(op->common.skippable);
    CHECK(op->presentation.fit == core::CinematicFitMode::Fit);
    CHECK_FALSE(op->presentation.target_rect.has_value());
    REQUIRE(op->presentation.background.has_value());
    CHECK(op->presentation.skip_policy == core::CinematicSkipPolicy::Always);
    CHECK(op->presentation.allow_player_controls);
    CHECK(std::holds_alternative<core::ScenePresentationOwner>(op->owner));
    REQUIRE(op->completion.has_value());

    // Blocking play-video holds CausalBarrier preventing checkpoint capture.
    CHECK(fixture.session->dispatch(core::FastForwardInput{}).disposition ==
          runtime::RuntimeInputDisposition::Unhandled);
    CHECK_FALSE(fixture.session->checkpoint_service().readiness().can_capture());
    CHECK(std::any_of(
        fixture.session->checkpoint_service().readiness().issues.begin(),
        fixture.session->checkpoint_service().readiness().issues.end(), [](const auto& issue) {
            return issue.reason == core::CheckpointReadinessReason::PresentationBarrierActive;
        }));

    // Save requests during blocking playback defer autosave and retain the preceding checkpoint.
    const auto mid_slot = core::TypedSaveSlotId::manual(32);
    REQUIRE(fixture.session->dispatch(core::SaveRuntimeInput{mid_slot}).diagnostics.empty());
    CHECK(fixture.saves.read_slot(mid_slot).value() == pre_movie_checkpoint);
    REQUIRE(fixture.session->dispatch(core::SaveRuntimeInput{core::TypedSaveSlotId::autosave()})
                .diagnostics.empty());
    CHECK(fixture.session->checkpoint_service().pending_deferred_autosave());

    // Completing playback clears the barrier, executes after-movie, reaches wait-after checkpoint,
    // and flushes the deferred autosave.
    const auto op_id = op->common.id;
    const auto op_completion = *op->completion;
    fixture.presentation.status = {core::CheckpointStatusRevision::from_number(10), {}};
    auto completed = fixture.session->dispatch(core::RuntimeInputMessage{
        core::CompletePresentationInput{op_id, op_completion.owner, op_completion.blocker}});
    REQUIRE(completed.diagnostics.empty());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});
    CHECK_FALSE(fixture.session->checkpoint_service().pending_deferred_autosave());
    const auto autosaved = fixture.saves.read_slot(core::TypedSaveSlotId::autosave());
    REQUIRE(autosaved.has_value());
    CHECK(autosaved.value() != pre_movie_checkpoint);

    // Restoring the preceding checkpoint starts the movie again cleanly.
    fixture.presentation.presentation_operations.clear();
    commit_load_candidate(fixture, pre_slot);
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{2}});
    auto replayed = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    REQUIRE(replayed.diagnostics.empty());
    REQUIRE(fixture.presentation.presentation_operations.size() == 1);
    const auto* replay_op =
        std::get_if<core::PlayVideoOperation>(&fixture.presentation.presentation_operations.back());
    REQUIRE(replay_op != nullptr);
    REQUIRE(replay_op->completion.has_value());

    // Runtime playback failure surfaces a warning diagnostic and resolves the Scene caller safely.
    const auto replay_id = replay_op->common.id;
    const auto replay_completion = *replay_op->completion;
    fixture.presentation.status = {core::CheckpointStatusRevision::from_number(20), {}};
    auto failed = fixture.session->dispatch(core::RuntimeInputMessage{core::CancelPresentationInput{
        replay_id, replay_completion.owner, replay_completion.blocker,
        core::Diagnostic{.code = "presentation.cinematic_playback_failed",
                         .message = "Simulated decode failure"}}});
    CHECK(diagnostics_have_code(failed.diagnostics, "presentation.cinematic_playback_failed"));
    CHECK_FALSE(fixture.session->presentation_state().execution_fault().has_value());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});

    // Missing prepared media surfaces failure immediately and advances safely without stranding.
    fixture.presentation.presentation_operations.clear();
    commit_load_candidate(fixture, pre_slot);
    video_duration.reset();
    auto missing = fixture.session->dispatch(core::RuntimeInputMessage{core::ContinueInput{}});
    CHECK(diagnostics_have_code(missing.diagnostics, "presentation.cinematic_playback_failed"));
    CHECK(fixture.presentation.presentation_operations.empty());
    CHECK_FALSE(fixture.session->presentation_state().execution_fault().has_value());
    CHECK(fixture.session->gateway().global_property(count).value() ==
          core::RuntimeValue{std::int64_t{9}});
}

TEST_CASE("Lua noveltea.presentation.play_video defaults to blocking Scene Invocation and "
          "resolves completion and failure cleanly",
          "[cinematic]")
{
    const auto run_lua_case = [](bool fail_playback) {
        Fixture fixture(
            "scene-program.json", {},
            [](jsoncons::json& document) {
                document["resources"]["assets"].push_back(
                    jsoncons::json::object({{"id", "intro-video"},
                                            {"kind", "video"},
                                            {"path", "assets/video/intro.mp4"},
                                            {"aliases", jsoncons::json::array()},
                                            {"cinematic", true}}));
                auto& opening = document["definitions"]["scenes"][1];
                REQUIRE(opening["id"] == "opening");
                opening["program"]["events"] = scene_events(jsoncons::json::array(
                    {jsoncons::json::object(
                         {{"id", "lua-play"},
                          {"kind", "run-lua"},
                          {"autosaveSafePoint", false},
                          {"mayYield", true},
                          {"source", "local ok, err, outcome = "
                                     "noveltea.presentation.play_video('intro-video')\n"
                                     "if ok and err == nil and outcome == 'completed' then\n"
                                     "  assert(Game.set_prop('count', 11))\n"
                                     "elseif (not ok) and err ~= nil and outcome == 'failed' then\n"
                                     "  assert(Game.set_prop('count', 13))\n"
                                     "else\n"
                                     "  error('unexpected outcome: ' .. tostring(outcome))\n"
                                     "end\n"}}),
                     jsoncons::json::object(
                         {{"id", "wait-end"}, {"kind", "wait-input"}, {"skippable", false}})}));
                document["flowPrediction"] = nullptr;
            },
            {},
            [](const core::AssetId& id, std::string_view) -> std::optional<std::uint64_t> {
                return id.text() == "intro-video" ? std::optional<std::uint64_t>{600}
                                                  : std::nullopt;
            });
        fixture.presentation.install_barrier_on_presentation_accept = true;

        const auto count = make_id<core::PropertyIdTag>("count");
        auto started =
            fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
        REQUIRE(started.diagnostics.empty());
        REQUIRE(fixture.presentation.presentation_operations.size() == 1);
        const auto* op = std::get_if<core::PlayVideoOperation>(
            &fixture.presentation.presentation_operations.back());
        REQUIRE(op != nullptr);
        CHECK(op->video.text() == "intro-video");
        CHECK(op->background_audio_mix == core::compiled::CinematicBackgroundAudioMix::Pause);
        CHECK(std::holds_alternative<core::ScenePresentationOwner>(op->owner));
        REQUIRE(op->completion.has_value());
        CHECK_FALSE(fixture.session->checkpoint_service().readiness().can_capture());

        const auto op_id = op->common.id;
        const auto op_completion = *op->completion;
        fixture.presentation.status = {core::CheckpointStatusRevision::from_number(10), {}};
        if (fail_playback) {
            auto failed =
                fixture.session->dispatch(core::RuntimeInputMessage{core::CancelPresentationInput{
                    op_id, op_completion.owner, op_completion.blocker,
                    core::Diagnostic{.code = "presentation.cinematic_playback_failed",
                                     .message = "Simulated Lua playback failure"}}});
            CHECK(diagnostics_have_code(failed.diagnostics,
                                        "presentation.cinematic_playback_failed"));
            CHECK_FALSE(fixture.session->presentation_state().execution_fault().has_value());
            CHECK(fixture.session->gateway().global_property(count).value() ==
                  core::RuntimeValue{std::int64_t{13}});
        } else {
            auto completed =
                fixture.session->dispatch(core::RuntimeInputMessage{core::CompletePresentationInput{
                    op_id, op_completion.owner, op_completion.blocker}});
            REQUIRE(completed.diagnostics.empty());
            CHECK(fixture.session->gateway().global_property(count).value() ==
                  core::RuntimeValue{std::int64_t{11}});
        }
    };

    run_lua_case(false);
    run_lua_case(true);
}

TEST_CASE("Lua play_video passes external audio, mix policy, volume, mute and queues runtime "
          "controls",
          "[cinematic]")
{
    Fixture fixture(
        "scene-program.json", {},
        [](jsoncons::json& document) {
            document["resources"]["assets"].push_back(
                jsoncons::json::object({{"id", "intro-video"},
                                        {"kind", "video"},
                                        {"path", "assets/video/intro.mp4"},
                                        {"aliases", jsoncons::json::array()},
                                        {"cinematic", true}}));
            document["resources"]["assets"].push_back(
                jsoncons::json::object({{"id", "intro-dub"},
                                        {"kind", "audio"},
                                        {"path", "assets/audio/intro-dub.flac"},
                                        {"aliases", jsoncons::json::array()}}));
            auto& opening = document["definitions"]["scenes"][1];
            REQUIRE(opening["id"] == "opening");
            opening["program"]["events"] = scene_events(jsoncons::json::array(
                {jsoncons::json::object(
                     {{"id", "lua-play"},
                      {"kind", "run-lua"},
                      {"autosaveSafePoint", false},
                      {"mayYield", true},
                      {"source",
                       "local ok, err, outcome = noveltea.presentation.play_video('intro-video', "
                       "{wait = false, audio_source = 'external', audio_asset = 'intro-dub', "
                       "volume = 0.5, muted = true, background_audio_mix = 'duck'})\n"
                       "assert(ok and err == nil and outcome == 'started')\n"
                       "assert(noveltea.presentation.set_video_volume(0.85, 'intro-video'))\n"
                       "assert(noveltea.presentation.set_video_muted(false, 'intro-video'))\n"}}),
                 jsoncons::json::object(
                     {{"id", "wait-end"}, {"kind", "wait-input"}, {"skippable", false}})}));
            document["flowPrediction"] = nullptr;
        },
        {},
        [](const core::AssetId& id, std::string_view) -> std::optional<std::uint64_t> {
            return id.text() == "intro-video" ? std::optional<std::uint64_t>{600} : std::nullopt;
        });

    auto started = fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}});
    REQUIRE(started.diagnostics.empty());
    REQUIRE(fixture.presentation.presentation_operations.size() == 1);
    const auto* op =
        std::get_if<core::PlayVideoOperation>(&fixture.presentation.presentation_operations.back());
    REQUIRE(op != nullptr);
    CHECK(op->audio_source == core::compiled::CinematicAudioSource::External);
    REQUIRE(op->audio_asset.has_value());
    CHECK(op->audio_asset->text() == "intro-dub");
    CHECK(op->volume == Catch::Approx(0.5));
    CHECK(op->muted == true);
    CHECK(op->background_audio_mix == core::compiled::CinematicBackgroundAudioMix::Duck);
    const auto controls = fixture.session->take_cinematic_controls();
    REQUIRE(controls.size() == 2);
    CHECK(controls[0].kind == runtime::CinematicControlKind::SetVolume);
    CHECK(controls[0].volume == Catch::Approx(0.85f));
    CHECK(controls[0].video == core::AssetId::create("intro-video").value());
    CHECK(controls[1].kind == runtime::CinematicControlKind::SetMuted);
    CHECK(controls[1].muted == false);
}

TEST_CASE(
    "Stage playback waits handle completion, loop, position, marker, conflicts, cancellation, "
    "stop, replacement, skip, and failure")
{
    const auto count = core::PropertyId::create("count").value();
    auto make_stage_wait_fixture = [](const std::string& events_json) {
        return std::make_unique<Fixture>(
            "scene-program.json", runtime::RuntimeBudgetConfiguration{},
            [&](jsoncons::json& document) {
                document["resources"]["animations"] =
                    core::json_access::parse(
                        R"([{"id":"clip","canvas":{"width":64,"height":32},"defaultMotionId":"idle","motions":[{"id":"idle","kind":"sprite-sequence","markers":[{"id":"cue","timeMs":400}],"frames":[{"image":{"kind":"asset","id":"image-main"},"durationMs":1000}]}]}])")
                        .value();
                document["stages"].push_back(core::json_access::parse(R"({
 "id":"clip-stage","space":"canvas-2d","nodes":[{"id":"camera","camera":{"projection":"canvas-2d"}},
 {"id":"screen","bounds":{"x":0,"y":0,"width":64,"height":32},"visual":{"kind":"animation","animation":{"kind":"animation","id":"clip"},"motionId":null,"playback":null}}],
 "outputs":[{"camera":{"compositionInstances":[],"terminal":["camera"]},"target":{"kind":"viewport"}}]})")
                                                 .value());
                document["sessionStages"] =
                    core::json_access::parse(
                        R"([{"slotId":"main","stage":{"kind":"stage","id":"clip-stage"}}])")
                        .value();
                auto& opening = document["definitions"]["scenes"][1];
                opening["program"]["events"] =
                    scene_events(core::json_access::parse(events_json).value());
                opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
                document["flowPrediction"] = nullptr;
            });
    };

    SECTION(
        "Scene Wait for Completion, Wait for Loop, Wait for Position/Marker, and seek resolution")
    {
        auto fixture = make_stage_wait_fixture(R"json([
 {"id":"play-wait-marker","kind":"stage-playback","owner":"runtime-session","target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["screen"]}},"command":{"action":"play"},"wait":{"kind":"marker","marker":"cue","skippable":true}},
 {"id":"wait-complete","kind":"wait-playback","target":{"kind":"stage","owner":"runtime-session","target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["screen"]}}},"wait":{"kind":"completion","skippable":true}},
 {"id":"enable-loop","kind":"stage-playback","owner":"runtime-session","target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["screen"]}},"command":{"action":"set-loop","loop":true},"wait":{"kind":"loop","skippable":true}},
 {"id":"done","kind":"run-lua","autosaveSafePoint":false,"mayYield":false,"source":"assert(Game.set_prop('count', 42))"},
 {"id":"hold","kind":"wait-input","skippable":false}])json");
        auto& pos = fixture->presentation.playback["main"];
        pos.duration_ms = 1000.0;
        pos.loop = false;
        pos.markers = {{.id = "cue", .time_ms = 400.0}};

        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        // Blocked on play-wait-marker (position = 0 < 400).
        CHECK(fixture->session->gateway().global_property(count).value() !=
              core::RuntimeValue{std::int64_t{42}});

        // Seeking across marker resolves the position/marker wait immediately.
        pos.time_ms = 500.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{16}})
                    .diagnostics.empty());
        // Now blocked on wait-complete (position = 500 < 1000).
        CHECK(fixture->session->gateway().global_property(count).value() !=
              core::RuntimeValue{std::int64_t{42}});

        // Reach completion -> advances to enable-loop and blocks on Wait for Loop.
        pos.time_ms = 1000.0;
        pos.completed = true;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{16}})
                    .diagnostics.empty());
        CHECK(pos.loop == true);
        CHECK(fixture->session->gateway().global_property(count).value() !=
              core::RuntimeValue{std::int64_t{42}});

        // Next loop iteration boundary resolves Wait for Loop while keeping playback running.
        pos.loop_count = 1;
        pos.time_ms = 20.0;
        pos.completed = false;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{16}})
                    .diagnostics.empty());
        CHECK_FALSE(pos.paused);
        CHECK_FALSE(pos.stopped);
        CHECK(fixture->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{42}});
    }

    SECTION("Conflict rejection without mutating state, cancel_waits without rewind, stop, "
            "replacement, and skip outcomes in Lua")
    {
        auto fixture = make_stage_wait_fixture(
            R"json([{"id":"pub","kind":"stage-playback","owner":"runtime-session","target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["screen"]}},"command":{"action":"resume"}},{"id":"lua-wait","kind":"run-lua","autosaveSafePoint":false,"mayYield":true,"source":"local h = assert(noveltea.presentation.stage_playback('main',{terminal={'screen'}},{owner='session'}))\nlocal ok_bad, err_bad, out_bad = h:wait_for_loop()\nassert(not ok_bad and err_bad ~= nil and out_bad == 'failed')\nlocal ok1, err1, out1 = h:wait_for_completion()\nassert(ok1 and err1 == nil and out1 == 'cancelled')\nassert(h:set_loop(true))\nlocal ok2, err2, out2 = h:wait_for_loop()\nassert(ok2 and err2 == nil and out2 == 'stopped')\nassert(h:play())\nlocal ok3, err3, out3 = h:wait_for_position(500)\nassert(ok3 and err3 == nil and out3 == 'replaced')\nassert(Game.set_prop('count', 77))\n"},{"id":"hold","kind":"wait-input","skippable":false}])json");
        auto& pos = fixture->presentation.playback["main"];
        pos.duration_ms = 1000.0;
        pos.time_ms = 250.0;
        pos.loop = false;
        pos.markers = {{.id = "cue", .time_ms = 400.0}};

        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());
        // Lua is yielded on wait_for_completion().
        // Attempting set_loop(true) must be rejected without mutating playback!
        StageMotionControl enable_loop = StageMotionLoop{true};
        const core::StageNodeKey key{
            core::StageMountKey{
                core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)},
                core::StageMountSlotId::create("main").value()},
            core::StageNodeAddress{{}, {core::StageNodeId::create("screen").value()}}};
        auto conflict = fixture->session->control_stage_playback(
            key, core::StageOccurrenceId::from_number(1), pos.identity.get(), &enable_loop);
        CHECK_FALSE(conflict.has_value());
        CHECK(pos.loop == false);
        CHECK(pos.time_ms == 250.0);

        // Explicit cancel_waits resolves wait_for_completion with 'cancelled' WITHOUT rewinding!
        StageMotionControl cancel_waits = StageMotionCancelWaits{};
        auto cancelled = fixture->session->control_stage_playback(
            key, core::StageOccurrenceId::from_number(1), pos.identity.get(), &cancel_waits);
        REQUIRE(cancelled.has_value());
        CHECK(pos.time_ms == 250.0);
        // Pump one step so Lua resumes, sets loop=true, and yields on wait_for_loop().
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{1}})
                    .diagnostics.empty());
        CHECK(pos.loop == true);

        // Attempting set_loop(false) during active wait_for_loop must be rejected without mutating!
        StageMotionControl disable_loop = StageMotionLoop{false};
        CHECK_FALSE(fixture->session
                        ->control_stage_playback(key, core::StageOccurrenceId::from_number(1),
                                                 pos.identity.get(), &disable_loop)
                        .has_value());
        CHECK(pos.loop == true);

        // Stop resolves wait_for_loop with 'stopped' in the same step!
        StageMotionControl stop_cmd = StageMotionStop{};
        REQUIRE(fixture->session
                    ->control_stage_playback(key, core::StageOccurrenceId::from_number(1),
                                             pos.identity.get(), &stop_cmd)
                    .has_value());
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{1}})
                    .diagnostics.empty());
        // Now Lua called play() and yielded on wait_for_position(500).
        // Replacing the PlaybackIdentity must resolve the wait with 'replaced' and the new
        // instance must never acquire the old wait!
        pos.identity = std::make_shared<PlaybackIdentity>();
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{1}})
                    .diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{77}});
    }

    SECTION("Skip resolves skippable Stage playback wait with 'skipped'")
    {
        auto fixture = make_stage_wait_fixture(
            R"json([{"id":"pub","kind":"stage-playback","owner":"runtime-session","target":{"slotId":"main","address":{"compositionInstances":[],"terminal":["screen"]}},"command":{"action":"resume"}},{"id":"lua-skip","kind":"run-lua","autosaveSafePoint":false,"mayYield":true,"source":"local h = assert(noveltea.presentation.stage_playback('main',{terminal={'screen'}},{owner='session'}))\nlocal ok, err, outcome = h:wait_for_completion({skippable = true})\nassert(ok and err == nil and outcome == 'skipped')\nassert(Game.set_prop('count', 99))\n"},{"id":"hold","kind":"wait-input","skippable":false}])json");
        auto& pos = fixture->presentation.playback["main"];
        pos.duration_ms = 1000.0;
        pos.loop = false;
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count).value() !=
              core::RuntimeValue{std::int64_t{99}});
        REQUIRE(dispatch_settled(*fixture->session, core::FastForwardInput{}).diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{99}});
    }
}

TEST_CASE("Cinematic play_video distinguishes skipped, stopped, replaced, cancelled, and failed "
          "outcomes in Lua")
{
    const auto count = core::PropertyId::create("count").value();
    const auto cases = std::array{
        std::pair{PlaybackWaitOutcomeKind::Skipped, std::string("skipped")},
        std::pair{PlaybackWaitOutcomeKind::Stopped, std::string("stopped")},
        std::pair{PlaybackWaitOutcomeKind::Replaced, std::string("replaced")},
        std::pair{PlaybackWaitOutcomeKind::Cancelled, std::string("cancelled")},
        std::pair{PlaybackWaitOutcomeKind::Failed, std::string("failed")},
    };
    for (const auto& [kind, expected_name] : cases) {
        DYNAMIC_SECTION("outcome=" << expected_name)
        {
            const bool is_fail = (kind == PlaybackWaitOutcomeKind::Failed);
            const std::string lua_source =
                "local ok, err, outcome = noveltea.presentation.play_video('intro-video')\n"
                "assert(outcome == '" +
                expected_name + "')\n" +
                (is_fail ? "assert(not ok and err ~= nil)\n" : "assert(ok and err == nil)\n") +
                "assert(Game.set_prop('count', 55))\n";
            Fixture fixture(
                "scene-program.json", {},
                [&](jsoncons::json& document) {
                    document["resources"]["assets"].push_back(
                        core::json_access::parse(
                            R"({"id":"intro-video","kind":"video","path":"assets/video/intro.webm","aliases":[]})")
                            .value());
                    auto& opening = document["definitions"]["scenes"][1];
                    opening["program"]["events"] = scene_events(jsoncons::json::array(
                        {jsoncons::json::object({{"id", "lua-play"},
                                                 {"kind", "run-lua"},
                                                 {"autosaveSafePoint", false},
                                                 {"mayYield", true},
                                                 {"source", lua_source}}),
                         jsoncons::json::object(
                             {{"id", "hold"}, {"kind", "wait-input"}, {"skippable", false}})}));
                    document["flowPrediction"] = nullptr;
                },
                {},
                [](const core::AssetId& id, std::string_view) -> std::optional<std::uint64_t> {
                    return id.text() == "intro-video" ? std::optional<std::uint64_t>{600}
                                                      : std::nullopt;
                });
            REQUIRE(fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                        .diagnostics.empty());
            REQUIRE(fixture.presentation.presentation_operations.size() == 1);
            const auto& op = std::get<core::PlayVideoOperation>(
                fixture.presentation.presentation_operations.back());
            REQUIRE(op.completion.has_value());
            core::RuntimeInputMessage msg =
                kind == PlaybackWaitOutcomeKind::Skipped
                    ? core::RuntimeInputMessage{core::CompletePresentationInput{
                          op.common.id, op.completion->owner, op.completion->blocker, kind}}
                    : core::RuntimeInputMessage{core::CancelPresentationInput{
                          op.common.id, op.completion->owner, op.completion->blocker,
                          is_fail ? std::optional{core::Diagnostic{.code = "video.decode_failed",
                                                                   .message = "Decode failed"}}
                                  : std::nullopt,
                          kind}};
            auto settled = fixture.session->dispatch(msg);
            if (is_fail) {
                REQUIRE_FALSE(settled.diagnostics.empty());
                CHECK(settled.diagnostics.front().severity == core::ErrorSeverity::Warning);
            } else {
                CHECK(settled.diagnostics.empty());
            }
            CHECK(fixture.session->gateway().global_property(count).value() ==
                  core::RuntimeValue{std::int64_t{55}});
        }
    }
}

TEST_CASE("cinematic skip policies respect Player Profile viewing history, isolation, and "
          "distinct skip outcome",
          "[cinematic][skip][profile]")
{
    const auto make_scene_fixture = [](std::string_view skip_policy, bool allow_controls,
                                       const core::PlayerProfileState& initial_profile) {
        auto fixture = std::make_unique<Fixture>(
            "scene-program.json", runtime::RuntimeBudgetConfiguration{},
            [&](jsoncons::json& document) {
                document["resources"]["assets"].push_back(
                    jsoncons::json::object({{"id", "intro-video"},
                                            {"kind", "video"},
                                            {"path", "assets/video/intro.mp4"},
                                            {"aliases", jsoncons::json::array()},
                                            {"cinematic", true}}));
                auto& opening = document["definitions"]["scenes"][1];
                REQUIRE(opening["id"] == "opening");
                opening["program"]["events"] = scene_events(jsoncons::json::array(
                    {jsoncons::json::object(
                         {{"id", "play-intro"},
                          {"kind", "play-video"},
                          {"owner", "invocation"},
                          {"video",
                           jsoncons::json::object({{"kind", "asset"}, {"id", "intro-video"}})},
                          {"audioSource", "embedded"},
                          {"volume", 1.0},
                          {"muted", false},
                          {"backgroundAudioMix", "pause"},
                          {"waitForCompletion", true},
                          {"fit", "fill"},
                          {"targetRect",
                           jsoncons::json::object(
                               {{"x", 0.1}, {"y", 0.1}, {"width", 0.8}, {"height", 0.8}})},
                          {"background", jsoncons::json::null()},
                          {"skipPolicy", std::string(skip_policy)},
                          {"allowPlayerControls", allow_controls},
                          {"order", 0}}),
                     set_global_property_instruction("after-movie", "count", 42),
                     jsoncons::json::object(
                         {{"id", "wait-end"}, {"kind", "wait-input"}, {"skippable", false}})}));
                document["flowPrediction"] = nullptr;
            },
            TypedRuntimeSession::MotionDurationLookup{},
            [](const core::AssetId& id, std::string_view) -> std::optional<std::uint64_t> {
                return id.text() == "intro-video" ? std::optional<std::uint64_t>{800}
                                                  : std::nullopt;
            });
        // Re-seed profile state via public seed API if video was already seen.
        if (!initial_profile.seen().empty()) {
            core::ProfileStateSeed seed;
            seed.seen.assign(initial_profile.seen().begin(), initial_profile.seen().end());
            REQUIRE(fixture->session->seed_profile_state(seed).empty());
        }
        return fixture;
    };

    const auto seen_intro =
        core::SeenContentId{core::SeenVideoAsset{core::AssetId::create("intro-video").value()}};
    const auto count = make_id<core::PropertyIdTag>("count");

    // 1. after-viewed first viewing: NOT skippable; natural completion credits Player Profile.
    auto profile_a = core::PlayerProfileState::defaults({});
    {
        auto fixture = make_scene_fixture("after-viewed", true, profile_a);
        REQUIRE(fixture->session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                    .diagnostics.empty());
        const auto* op = std::get_if<core::PlayVideoOperation>(
            &fixture->presentation.presentation_operations.back());
        REQUIRE(op != nullptr);
        CHECK_FALSE(op->common.skippable);
        CHECK(op->presentation.fit == core::CinematicFitMode::Fill);
        REQUIRE(op->presentation.target_rect.has_value());
        CHECK_FALSE(op->presentation.background.has_value());

        auto done =
            fixture->session->dispatch(core::RuntimeInputMessage{core::CompletePresentationInput{
                op->common.id, op->completion->owner, op->completion->blocker,
                PlaybackWaitOutcomeKind::Completed}});
        REQUIRE(done.diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{42}});
        CHECK(fixture->session->profile_state().seen().contains(seen_intro));
        profile_a = fixture->session->profile_state();
    }

    // 2. after-viewed replay in profile A: skippable; skip completes Event normally and preserves
    // distinct Skipped outcome.
    {
        auto fixture = make_scene_fixture("after-viewed", true, profile_a);
        REQUIRE(fixture->session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                    .diagnostics.empty());
        const auto* op = std::get_if<core::PlayVideoOperation>(
            &fixture->presentation.presentation_operations.back());
        REQUIRE(op != nullptr);
        CHECK(op->common.skippable);

        auto skipped =
            fixture->session->dispatch(core::RuntimeInputMessage{core::CompletePresentationInput{
                op->common.id, op->completion->owner, op->completion->blocker,
                PlaybackWaitOutcomeKind::Skipped}});
        REQUIRE(skipped.diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{42}});
        const auto outcome = fixture->session->gateway().take_last_play_video_outcome();
        REQUIRE(outcome.has_value());
        CHECK(outcome->kind == runtime::PlayVideoOutcomeKind::Skipped);
    }

    // 3. Profile isolation: fresh profile B does NOT inherit viewing history from profile A.
    {
        const auto profile_b = core::PlayerProfileState::defaults({});
        auto fixture = make_scene_fixture("after-viewed", true, profile_b);
        REQUIRE(fixture->session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                    .diagnostics.empty());
        const auto* op = std::get_if<core::PlayVideoOperation>(
            &fixture->presentation.presentation_operations.back());
        REQUIRE(op != nullptr);
        CHECK_FALSE(op->common.skippable);
    }

    // 4. Skipping an 'always' cinematic must NOT credit viewing history as watched.
    {
        auto fixture = make_scene_fixture("always", true, core::PlayerProfileState::defaults({}));
        REQUIRE(fixture->session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                    .diagnostics.empty());
        const auto* op = std::get_if<core::PlayVideoOperation>(
            &fixture->presentation.presentation_operations.back());
        REQUIRE(op != nullptr);
        CHECK(op->common.skippable);

        auto skipped =
            fixture->session->dispatch(core::RuntimeInputMessage{core::CompletePresentationInput{
                op->common.id, op->completion->owner, op->completion->blocker,
                PlaybackWaitOutcomeKind::Skipped}});
        REQUIRE(skipped.diagnostics.empty());
        CHECK_FALSE(fixture->session->profile_state().seen().contains(seen_intro));
    }

    // 5. never and allowPlayerControls=false are unskippable even when previously viewed.
    {
        auto never_fix = make_scene_fixture("never", true, profile_a);
        REQUIRE(never_fix->session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                    .diagnostics.empty());
        const auto* never_op = std::get_if<core::PlayVideoOperation>(
            &never_fix->presentation.presentation_operations.back());
        REQUIRE(never_op != nullptr);
        CHECK_FALSE(never_op->common.skippable);

        auto locked_fix = make_scene_fixture("always", false, profile_a);
        REQUIRE(locked_fix->session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                    .diagnostics.empty());
        const auto* locked_op = std::get_if<core::PlayVideoOperation>(
            &locked_fix->presentation.presentation_operations.back());
        REQUIRE(locked_op != nullptr);
        CHECK_FALSE(locked_op->common.skippable);
    }

    // 6. Lua play_video exposes presentation/skip options and returns 'skipped' distinctly.
    {
        Fixture fixture(
            "scene-program.json", {},
            [](jsoncons::json& document) {
                document["resources"]["assets"].push_back(
                    jsoncons::json::object({{"id", "intro-video"},
                                            {"kind", "video"},
                                            {"path", "assets/video/intro.mp4"},
                                            {"aliases", jsoncons::json::array()},
                                            {"cinematic", true}}));
                auto& opening = document["definitions"]["scenes"][1];
                opening["program"]["events"] = scene_events(jsoncons::json::array(
                    {jsoncons::json::object(
                         {{"id", "lua-play"},
                          {"kind", "run-lua"},
                          {"autosaveSafePoint", false},
                          {"mayYield", true},
                          {"source",
                           "for _, order in ipairs({ 1.5, 2^40, 'top' }) do\n"
                           "  local ok, err = noveltea.presentation.play_video("
                           "'intro-video', { wait = false, order = order })\n"
                           "  assert(ok == false and err:find('32%-bit integer'))\n"
                           "end\n"
                           "local ok, err, outcome = noveltea.presentation.play_video("
                           "'intro-video', { order = -2, fit = 'stretch', background = false, "
                           "target_rect = { x = 0.2, y = 0.2, width = 0.6, height = 0.6 "
                           "}, skip_policy = 'always', allow_player_controls = true })\n"
                           "assert(ok and err == nil and outcome == 'skipped')\n"
                           "assert(Game.set_prop('count', 77))\n"}}),
                     jsoncons::json::object(
                         {{"id", "wait-end"}, {"kind", "wait-input"}, {"skippable", false}})}));
                document["flowPrediction"] = nullptr;
            },
            {},
            [](const core::AssetId& id, std::string_view) -> std::optional<std::uint64_t> {
                return id.text() == "intro-video" ? std::optional<std::uint64_t>{600}
                                                  : std::nullopt;
            });
        REQUIRE(fixture.session->dispatch(core::RuntimeInputMessage{core::StartRuntimeInput{}})
                    .diagnostics.empty());
        const auto* op = std::get_if<core::PlayVideoOperation>(
            &fixture.presentation.presentation_operations.back());
        REQUIRE(op != nullptr);
        CHECK(op->presentation.order == -2);
        CHECK(op->presentation.fit == core::CinematicFitMode::Stretch);
        CHECK_FALSE(op->presentation.background.has_value());
        REQUIRE(op->presentation.target_rect.has_value());
        CHECK(op->common.skippable);
        auto skipped =
            fixture.session->dispatch(core::RuntimeInputMessage{core::CompletePresentationInput{
                op->common.id, op->completion->owner, op->completion->blocker,
                PlaybackWaitOutcomeKind::Skipped}});
        REQUIRE(skipped.diagnostics.empty());
        CHECK(fixture.session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{77}});
        CHECK_FALSE(fixture.session->profile_state().seen().contains(seen_intro));
    }
}

TEST_CASE("Stage playback Lua callbacks cover lifecycle, dropped-frame markers, seek suppression, "
          "independence, owner expiry, replacement, errors, and non-persistence",
          "[playback][lua][callbacks]")
{
    const auto make_fixture = [](jsoncons::json events) {
        return std::make_unique<Fixture>(
            "scene-program.json", runtime::RuntimeBudgetConfiguration{},
            [&](jsoncons::json& document) {
                document["resources"]["animations"] =
                    core::json_access::parse(
                        R"([{"id":"clip","canvas":{"width":64,"height":32},"defaultMotionId":"idle","motions":[{"id":"idle","kind":"sprite-sequence","markers":[{"id":"m1","timeMs":200},{"id":"m2","timeMs":500},{"id":"m3","timeMs":800}],"frames":[{"image":{"kind":"asset","id":"image-main"},"durationMs":1000}]}]}])")
                        .value();
                document["stages"].push_back(core::json_access::parse(R"({
 "id":"clip-stage","space":"canvas-2d","nodes":[{"id":"camera","camera":{"projection":"canvas-2d"}},
 {"id":"screen","bounds":{"x":0,"y":0,"width":64,"height":32},"visual":{"kind":"animation","animation":{"kind":"animation","id":"clip"},"motionId":null,"playback":null}}],
 "outputs":[{"camera":{"compositionInstances":[],"terminal":["camera"]},"target":{"kind":"viewport"}}]})")
                                                 .value());
                document["sessionStages"] =
                    core::json_access::parse(
                        R"([{"slotId":"main","stage":{"kind":"stage","id":"clip-stage"}}])")
                        .value();
                auto& opening = document["definitions"]["scenes"][1];
                opening["program"]["events"] = scene_events(std::move(events));
                opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
                document["flowPrediction"] = nullptr;
            });
    };
    const auto stage_cmd = [](std::string_view id, std::string_view slot, std::string_view action) {
        return jsoncons::json::object(
            {{"id", id},
             {"kind", "stage-playback"},
             {"owner", "runtime-session"},
             {"target", jsoncons::json::object(
                            {{"slotId", slot},
                             {"address", jsoncons::json::object(
                                             {{"compositionInstances", jsoncons::json::array()},
                                              {"terminal", jsoncons::json::array({"screen"})}})}})},
             {"command", jsoncons::json::object({{"action", action}})}});
    };
    const auto lua_event = [](std::string_view id, std::string_view source, bool may_yield) {
        return jsoncons::json::object({{"id", id},
                                       {"kind", "run-lua"},
                                       {"autosaveSafePoint", false},
                                       {"mayYield", may_yield},
                                       {"source", source}});
    };
    const auto hold_event = []() {
        return jsoncons::json::object(
            {{"id", "hold"}, {"kind", "wait-input"}, {"skippable", false}});
    };

    SECTION("All 8 event kinds, payload shape, marker filter, and manual unsubscribe")
    {
        auto fixture = make_fixture(jsoncons::json::array({stage_cmd("pub", "main", "stop"),
                                                           lua_event("lua-sub", R"lua(
_G.pb_log = {}
_G.pb_m2_only = 0
_G.pb_unsub_hits = 0
local h = assert(noveltea.presentation.stage_playback('main',{terminal={'screen'}},{owner='session'}))
assert(not h:on('unknown', function() end))
assert(not h:on('pause', 'not-a-fn'))
assert(not h:on('pause', function() end, {marker='m1'}))
local function rec(ev)
  assert(type(ev.subscription_id) == 'number')
  assert(type(ev.event) == 'string')
  assert(type(ev.position_ms) == 'number')
  assert(type(ev.duration_ms) == 'number')
  assert(type(ev.speed) == 'number')
  assert(type(ev.loop) == 'boolean')
  assert(type(ev.loop_count) == 'number')
  assert(type(ev.state) == 'string')
  assert(ev.owner == 'session')
  _G.pb_log[#_G.pb_log + 1] = ev.event .. (ev.marker and (':' .. ev.marker) or '')
end
for _, name in ipairs({'start','pause','resume','marker','loop','complete','stop','fail'}) do
  assert(h:on(name, rec))
end
assert(h:on('marker', function(ev)
  assert(ev.marker == 'm2' and ev.position_ms == 500)
  _G.pb_m2_only = _G.pb_m2_only + 1
end, {marker = 'm2'}))
local drop_id = assert(h:on('pause', function() _G.pb_unsub_hits = _G.pb_unsub_hits + 1 end))
local removed, rem_err = h:off(drop_id)
assert(removed == true and rem_err == nil)
local removed2, rem_err2 = h:off(drop_id)
assert(removed2 == false and rem_err2 == nil)
assert(h:play())
assert(h:pause())
assert(h:resume())
)lua",
                                                                     false),
                                                           hold_event()}));
        auto& pos = fixture->presentation.playback["main"];
        pos.duration_ms = 1000.0;
        pos.loop = false;
        pos.frame_index = 0;
        pos.frame_count = 30;
        pos.markers = {{.id = "m1", .time_ms = 200.0},
                       {.id = "m2", .time_ms = 500.0},
                       {.id = "m3", .time_ms = 800.0}};

        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        // Pump once so lua-sub executes after the initial stage-playback command commits.
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());

        // Advance forward across all markers to completion.
        pos.time_ms = 1000.0;
        pos.completed = true;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{1000}})
                    .diagnostics.empty());

        // Restart -> loop wrap -> stop -> fail.
        const core::StageNodeKey key{
            core::StageMountKey{
                core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)},
                core::StageMountSlotId::create("main").value()},
            core::StageNodeAddress{{}, {core::StageNodeId::create("screen").value()}}};
        StageMotionControl set_loop = StageMotionLoop{true};
        StageMotionControl restart = StageMotionRestart{};
        REQUIRE(fixture->session
                    ->control_stage_playback(key, core::StageOccurrenceId::from_number(1),
                                             pos.identity.get(), &set_loop)
                    .has_value());
        REQUIRE(fixture->session
                    ->control_stage_playback(key, core::StageOccurrenceId::from_number(1),
                                             pos.identity.get(), &restart)
                    .has_value());
        pos.loop_count = 1;
        pos.time_ms = 250.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{1250}})
                    .diagnostics.empty());
        StageMotionControl stop_cmd = StageMotionStop{};
        REQUIRE(fixture->session
                    ->control_stage_playback(key, core::StageOccurrenceId::from_number(1),
                                             pos.identity.get(), &stop_cmd)
                    .has_value());

        // Inject a failure and confirm fail fires exactly once (not spammed on repeat polls).
        fixture->presentation.playback_failures["main"] =
            core::Diagnostic{.code = "video.decode_failed", .message = "Decoder error"};
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{16}})
                    .diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{16}})
                    .diagnostics.empty());

        const auto log = fixture->runtime.evaluate_string("table.concat(_G.pb_log, ',')");
        REQUIRE(log.has_value());
        CHECK(log.value() == "start,pause,resume,marker:m1,marker:m2,marker:m3,complete,start,"
                             "marker:m1,marker:m2,marker:m3,loop,marker:m1,stop,fail");
        CHECK(fixture->runtime.evaluate_bool("_G.pb_m2_only == 2").value());
        CHECK(fixture->runtime.evaluate_bool("_G.pb_unsub_hits == 0").value());
    }

    SECTION("Dropped frames across multiple loop wraps deliver crossed markers and loops in exact "
            "order")
    {
        auto fixture = make_fixture(jsoncons::json::array({stage_cmd("pub", "main", "resume"),
                                                           lua_event("lua-drop", R"lua(
_G.drop_log = {}
local h = assert(noveltea.presentation.stage_playback('main',{terminal={'screen'}},{owner='session'}))
assert(h:on('marker', function(ev)
  _G.drop_log[#_G.drop_log + 1] = ev.loop_count .. ':' .. ev.marker
end))
assert(h:on('loop', function(ev)
  _G.drop_log[#_G.drop_log + 1] = 'loop:' .. ev.loop_count
end))
)lua",
                                                                     false),
                                                           hold_event()}));
        auto& pos = fixture->presentation.playback["main"];
        pos.duration_ms = 1000.0;
        pos.loop = true;
        pos.time_ms = 300.0;
        pos.loop_count = 0;
        pos.markers = {{.id = "m1", .time_ms = 100.0},
                       {.id = "m2", .time_ms = 500.0},
                       {.id = "m3", .time_ms = 800.0}};
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());

        // Single huge dropped frame: 300 (loop 0) -> 600 (loop 2).
        pos.loop_count = 2;
        pos.time_ms = 600.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{2300}})
                    .diagnostics.empty());

        const auto log = fixture->runtime.evaluate_string("table.concat(_G.drop_log, ',')");
        REQUIRE(log.has_value());
        CHECK(log.value() == "0:m2,0:m3,loop:1,1:m1,1:m2,1:m3,loop:2,2:m1,2:m2");
    }

    SECTION("Seeking bypasses crossed marker callbacks while still satisfying reached waits")
    {
        auto fixture = make_fixture(jsoncons::json::array({stage_cmd("pub", "main", "resume"),
                                                           lua_event("lua-seek", R"lua(
_G.seek_markers = {}
_G.wait_ok = false
local h = assert(noveltea.presentation.stage_playback('main',{terminal={'screen'}},{owner='session'}))
assert(h:on('marker', function(ev)
  _G.seek_markers[#_G.seek_markers + 1] = ev.marker
end))
local ok, err, outcome = h:wait_for_marker('m2')
assert(ok and err == nil and outcome == 'completed')
_G.wait_ok = true
)lua",
                                                                     true),
                                                           hold_event()}));
        auto& pos = fixture->presentation.playback["main"];
        pos.duration_ms = 1000.0;
        pos.loop = false;
        pos.time_ms = 0.0;
        pos.markers = {{.id = "m1", .time_ms = 200.0},
                       {.id = "m2", .time_ms = 500.0},
                       {.id = "m3", .time_ms = 800.0}};
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        // Pump once so lua-seek registers its callback and yields on wait_for_marker('m2').
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());
        REQUIRE(fixture->runtime.evaluate_bool("_G.wait_ok == false").value());

        const core::StageNodeKey key{
            core::StageMountKey{
                core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)},
                core::StageMountSlotId::create("main").value()},
            core::StageNodeAddress{{}, {core::StageNodeId::create("screen").value()}}};
        // Seek from 0 to 600: skips m1 and m2 callbacks while resolving wait_for_marker('m2').
        StageMotionControl seek = StageMotionSeekTime{600.0};
        REQUIRE(fixture->session
                    ->control_stage_playback(key, core::StageOccurrenceId::from_number(1),
                                             pos.identity.get(), &seek)
                    .has_value());
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{1}})
                    .diagnostics.empty());

        CHECK(fixture->runtime.evaluate_bool("_G.wait_ok == true").value());
        CHECK(fixture->runtime.evaluate_bool("#_G.seek_markers == 0").value());

        // Normal forward progress from 600 to 900 still fires m3.
        pos.time_ms = 900.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{300}})
                    .diagnostics.empty());
        const auto log = fixture->runtime.evaluate_string("table.concat(_G.seek_markers, ',')");
        REQUIRE(log.has_value());
        CHECK(log.value() == "m3");
    }

    SECTION("Callbacks disconnect on owner expiry and ignore stale replacement; independent "
            "occurrences")
    {
        auto fixture = std::make_unique<Fixture>(
            "scene-program.json", runtime::RuntimeBudgetConfiguration{},
            [&](jsoncons::json& document) {
                document["resources"]["animations"] =
                    core::json_access::parse(
                        R"([{"id":"clip","canvas":{"width":64,"height":32},"defaultMotionId":"idle","motions":[{"id":"idle","kind":"sprite-sequence","markers":[{"id":"m1","timeMs":200},{"id":"m2","timeMs":500},{"id":"m3","timeMs":800}],"frames":[{"image":{"kind":"asset","id":"image-main"},"durationMs":1000}]}]}])")
                        .value();
                document["stages"].push_back(core::json_access::parse(R"({
 "id":"clip-stage","space":"canvas-2d","nodes":[{"id":"camera","camera":{"projection":"canvas-2d"}},
 {"id":"screen","bounds":{"x":0,"y":0,"width":64,"height":32},"visual":{"kind":"animation","animation":{"kind":"animation","id":"clip"},"motionId":null,"playback":null}}],
 "outputs":[{"camera":{"compositionInstances":[],"terminal":["camera"]},"target":{"kind":"viewport"}}]})")
                                                 .value());
                document["sessionStages"] =
                    core::json_access::parse(
                        R"([{"slotId":"main","stage":{"kind":"stage","id":"clip-stage"}},{"slotId":"alt","stage":{"kind":"stage","id":"clip-stage"}}])")
                        .value();
                auto child = document["definitions"]["scenes"][1];
                child["id"] = "sub-scene";
                child["stage"] = core::json_access::parse(R"({"kind":"inherited"})").value();
                child["program"]["events"] =
                    scene_events(jsoncons::json::array({lua_event("lua-own", R"lua(
_G.scene_hits = 0
_G.alt_hits = 0
local h_main = assert(noveltea.presentation.stage_playback('main',{terminal={'screen'}},{owner='session'}))
local h_alt = assert(noveltea.presentation.stage_playback('alt',{terminal={'screen'}},{owner='session'}))
assert(h_main:on('marker', function() _G.scene_hits = _G.scene_hits + 1 end, {owner='scene'}))
assert(h_alt:on('marker', function(ev) _G.alt_hits = _G.alt_hits + 1; _G.alt_last = ev.marker end, {owner='session'}))
)lua",
                                                                  false)}));
                child["terminal"] =
                    jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
                document["definitions"]["scenes"].push_back(std::move(child));
                auto& opening = document["definitions"]["scenes"][1];
                opening["program"]["events"] = scene_events(jsoncons::json::array(
                    {stage_cmd("pub-a", "main", "resume"), stage_cmd("pub-b", "alt", "resume"),
                     jsoncons::json::object(
                         {{"id", "call-sub"},
                          {"kind", "call-scene"},
                          {"autosaveSafePoint", false},
                          {"scene",
                           jsoncons::json::object({{"kind", "scene"}, {"id", "sub-scene"}})},
                          {"inputs", jsoncons::json::array()}}),
                     hold_event()}));
                opening["terminal"] = jsoncons::json::object({{"kind", "complete-game"}});
                document["flowPrediction"] = nullptr;
            });
        auto& main_pos = fixture->presentation.playback["main"];
        auto& alt_pos = fixture->presentation.playback["alt"];
        main_pos.duration_ms = alt_pos.duration_ms = 1000.0;
        main_pos.markers = alt_pos.markers = {{.id = "m1", .time_ms = 200.0}};

        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());
        // Confirm sub-scene actually ran and returned before advancing playback.
        REQUIRE(fixture->runtime.evaluate_bool("_G.scene_hits == 0").value());
        // sub-scene returned while opening is at hold_event; the scene-owned subscription on
        // 'main' is expired while the session-owned subscription on 'alt' stays live.
        main_pos.time_ms = 400.0;
        alt_pos.time_ms = 400.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{400}})
                    .diagnostics.empty());

        CHECK(fixture->runtime.evaluate_bool("_G.scene_hits == 0").value());
        CHECK(fixture->runtime.evaluate_bool("_G.alt_hits == 1").value());
        CHECK(fixture->runtime.evaluate_string("_G.alt_last").value() == "m1");

        // Replace 'alt' identity; stale subscription must NOT fire on the replacement instance.
        alt_pos.identity = std::make_shared<PlaybackIdentity>();
        alt_pos.time_ms = 0.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{16}})
                    .diagnostics.empty());
        alt_pos.time_ms = 500.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{500}})
                    .diagnostics.empty());
        CHECK(fixture->runtime.evaluate_bool("_G.alt_hits == 1").value());
    }

    SECTION("Callback errors surface Warning diagnostic without blocking remaining callbacks")
    {
        auto fixture = make_fixture(jsoncons::json::array({stage_cmd("pub", "main", "resume"),
                                                           lua_event("lua-err", R"lua(
_G.after_err = 0
local h = assert(noveltea.presentation.stage_playback('main',{terminal={'screen'}},{owner='session'}))
assert(h:on('marker', function() error('boom-cb') end))
assert(h:on('marker', function() _G.after_err = _G.after_err + 1 end))
)lua",
                                                                     false),
                                                           hold_event()}));
        auto& pos = fixture->presentation.playback["main"];
        pos.duration_ms = 1000.0;
        pos.markers = {{.id = "m1", .time_ms = 200.0}};
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());
        REQUIRE(fixture->runtime.evaluate_bool("_G.after_err == 0").value());

        pos.time_ms = 300.0;
        auto ticked = dispatch_settled(*fixture->session,
                                       core::AdvanceTimeInput{std::chrono::milliseconds{300}});
        REQUIRE_FALSE(ticked.diagnostics.empty());
        CHECK(ticked.diagnostics.front().code == "playback.callback_failed");
        CHECK(ticked.diagnostics.front().severity == core::ErrorSeverity::Warning);
        CHECK(fixture->runtime.evaluate_bool("_G.after_err == 1").value());
    }

    SECTION("Re-entrant unsubscribe and Game mutation inside a callback")
    {
        auto count = core::PropertyId::create("count").value();
        auto fixture = make_fixture(jsoncons::json::array({stage_cmd("pub", "main", "resume"),
                                                           lua_event("lua-re", R"lua(
_G.re_hits = 0
local h = assert(noveltea.presentation.stage_playback('main',{terminal={'screen'}},{owner='session'}))
local id
id = assert(h:on('marker', function(ev)
  _G.re_hits = _G.re_hits + 1
  assert(Game.set_prop('count', 88))
  assert(h:off(id))
end))
)lua",
                                                                     false),
                                                           hold_event()}));
        auto& pos = fixture->presentation.playback["main"];
        pos.duration_ms = 1000.0;
        pos.markers = {{.id = "m1", .time_ms = 200.0}, {.id = "m2", .time_ms = 400.0}};
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());
        REQUIRE(fixture->runtime.evaluate_bool("_G.re_hits == 0").value());

        pos.time_ms = 500.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{500}})
                    .diagnostics.empty());
        CHECK(fixture->runtime.evaluate_bool("_G.re_hits == 1").value());
        CHECK(fixture->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{88}});
    }
}

TEST_CASE("Control cinematics from Scenes and Lua (#890)", "[runtime][cinematic][lua]")
{
    auto make_cinematic_fixture = [](jsoncons::json instructions,
                                     jsoncons::json extra_scenes = jsoncons::json::array()) {
        auto fixture = std::make_unique<Fixture>(
            "scene-program.json", runtime::RuntimeBudgetConfiguration{},
            [&](jsoncons::json& document) {
                document["resources"]["assets"].push_back(jsoncons::json::object(
                    {{"id", "intro-video"},
                     {"kind", "video"},
                     {"path", "assets/video/intro.mp4"},
                     {"aliases", jsoncons::json::array()},
                     {"cinematic", true},
                     {"markers",
                      jsoncons::json::array(
                          {jsoncons::json::object({{"id", "beat-1"}, {"timeMs", 250}}),
                           jsoncons::json::object({{"id", "beat-2"}, {"timeMs", 600}})})}}));
                for (auto& prop : document["properties"].array_range()) {
                    if (prop["id"] == "count")
                        prop["defaultValue"] = 0;
                }
                auto& opening = document["definitions"]["scenes"][1];
                REQUIRE(opening["id"] == "opening");
                const auto scene_template = opening;
                opening["program"]["events"] = scene_events(std::move(instructions));
                for (auto& extra : extra_scenes.array_range()) {
                    auto scene = scene_template;
                    scene["id"] = extra["id"];
                    scene["stage"] = jsoncons::json::object({{"kind", "inherited"}});
                    scene["inputs"] = jsoncons::json::array();
                    scene["outcomes"] = jsoncons::json::array();
                    scene["program"]["events"] = extra["events"];
                    scene["terminal"] =
                        jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
                    document["definitions"]["scenes"].push_back(std::move(scene));
                }
                document["flowPrediction"] = nullptr;
            },
            runtime::RuntimeSession::MotionDurationLookup{},
            [](const core::AssetId& id, std::string_view) -> std::optional<std::uint64_t> {
                return id.text() == "intro-video" ? std::optional<std::uint64_t>{1000}
                                                  : std::nullopt;
            });
        fixture->presentation.track_presentation_liveness = true;
        fixture->presentation.cinematic_markers_by_video["intro-video"] = {
            {.id = "beat-1", .time_ms = 250.0},
            {.id = "beat-2", .time_ms = 600.0},
        };
        return fixture;
    };

    auto set_count = [](std::string id, std::int64_t value) {
        return jsoncons::json::object(
            {{"id", std::move(id)},
             {"kind", "run-lua"},
             {"autosaveSafePoint", false},
             {"mayYield", false},
             {"source", "assert(Game.set_prop('count', " + std::to_string(value) + "))"}});
    };

    SECTION("Scene video-playback targets earlier Play Video Event with range, seek, loop, audio, "
            "and waits")
    {
        auto instructions = jsoncons::json::array(
            {jsoncons::json::object(
                 {{"id", "movie"},
                  {"kind", "play-video"},
                  {"owner", "invocation"},
                  {"video", jsoncons::json::object({{"kind", "asset"}, {"id", "intro-video"}})},
                  {"audioSource", "embedded"},
                  {"volume", 1.0},
                  {"muted", false},
                  {"backgroundAudioMix", "pause"},
                  {"waitForCompletion", false},
                  {"fit", "fit"},
                  {"targetRect", jsoncons::json::null()},
                  {"background", "#000000"},
                  {"skipPolicy", "always"},
                  {"allowPlayerControls", true},
                  {"order", 0}}),
             jsoncons::json::object(
                 {{"id", "trim"},
                  {"kind", "video-playback"},
                  {"eventId", "movie"},
                  {"command", jsoncons::json::object(
                                  {{"action", "set-range"}, {"startMs", 200}, {"endMs", 700}})}}),
             jsoncons::json::object({{"id", "vol"},
                                     {"kind", "video-playback"},
                                     {"eventId", "movie"},
                                     {"command", jsoncons::json::object({{"action", "set-volume"},
                                                                         {"volume", 0.5}})}}),
             jsoncons::json::object(
                 {{"id", "loop-on"},
                  {"kind", "video-playback"},
                  {"eventId", "movie"},
                  {"command", jsoncons::json::object({{"action", "set-loop"}, {"loop", true}})},
                  {"wait", jsoncons::json::object({{"kind", "loop"}, {"skippable", true}})}}),
             set_count("after-loop", 1),
             jsoncons::json::object(
                 {{"id", "loop-off"},
                  {"kind", "video-playback"},
                  {"eventId", "movie"},
                  {"command", jsoncons::json::object({{"action", "set-loop"}, {"loop", false}})}}),
             jsoncons::json::object(
                 {{"id", "wait-marker"},
                  {"kind", "wait-playback"},
                  {"target",
                   jsoncons::json::object({{"kind", "video-event"}, {"eventId", "movie"}})},
                  {"wait", jsoncons::json::object(
                               {{"kind", "marker"}, {"marker", "beat-2"}, {"skippable", true}})}}),
             set_count("after-marker", 2),
             jsoncons::json::object(
                 {{"id", "hold"}, {"kind", "wait-input"}, {"skippable", false}})});

        auto fixture = make_cinematic_fixture(std::move(instructions));
        const auto count_prop = make_id<core::PropertyIdTag>("count");
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        // Pump to execute trim, vol, loop-on (which blocks on loop wait).
        REQUIRE(dispatch_settled(*fixture->session, core::AdvanceTimeInput{}).diagnostics.empty());
        REQUIRE(fixture->presentation.cinematics.size() == 1);
        auto& cin = fixture->presentation.cinematics.front();
        CHECK(cin.position.duration_ms == Catch::Approx(500.0));
        CHECK(cin.volume == Catch::Approx(0.5F));
        CHECK(cin.position.loop);
        CHECK(fixture->session->gateway().global_property(count_prop).value() ==
              core::RuntimeValue{std::int64_t{0}});

        // Complete one loop iteration -> Scene resumes past loop wait, turns loop off, and waits
        // on marker beat-2 (source 600 = clip-relative 400 ms).
        cin.position.loop_count = 1;
        cin.position.time_ms = 50.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{16}})
                    .diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count_prop).value() ==
              core::RuntimeValue{std::int64_t{1}});
        CHECK_FALSE(cin.position.loop);

        // Reach clip-relative 400 ms (beat-2 at source 600 in [200, 700]) -> Scene completes marker
        // wait and sets count = 2.
        cin.position.time_ms = 400.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{16}})
                    .diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count_prop).value() ==
              core::RuntimeValue{std::int64_t{2}});
    }

    SECTION("Lua play_video handle, callbacks, seek marker suppression, and stale handle rejection")
    {
        auto instructions = jsoncons::json::array(
            {jsoncons::json::object({{"id", "lua-drive"},
                                     {"kind", "run-lua"},
                                     {"autosaveSafePoint", false},
                                     {"mayYield", true},
                                     {"source", R"lua(
_G.log = {}
local ok, err, outcome, h = noveltea.presentation.play_video('intro-video', { wait = false })
assert(ok and err == nil and outcome == 'started' and h ~= nil)
assert(h:set_range(200, 800))
local st = assert(h:status())
assert(st.duration_ms == 600 and st.position_ms == 0 and st.state == 'playing')
assert(h:on('start', function() table.insert(_G.log, 'start') end))
assert(h:on('pause', function() table.insert(_G.log, 'pause') end))
assert(h:on('resume', function() table.insert(_G.log, 'resume') end))
assert(h:on('marker', function(ev) table.insert(_G.log, 'marker:' .. ev.marker) end))
assert(h:on('complete', function() table.insert(_G.log, 'complete') end))
assert(h:pause())
assert(assert(h:status()).state == 'paused')
assert(h:resume())
-- Seek past beat-1 (source 250 = clip 50) to clip 200 without firing skipped beat-1 marker.
assert(h:seek(200))
assert(h:set_volume(0.3))
assert(h:set_muted(true))
local st2 = assert(h:status())
assert(st2.position_ms == 200 and st2.muted == true and math.abs(st2.volume - 0.3) < 0.01)
local ok_w, err_w, out_w = h:wait_for_completion()
assert(ok_w and err_w == nil and out_w == 'completed')
-- After completion the handle is stale and rejected.
local stale_st, stale_err = h:status()
assert(stale_st == nil and stale_err ~= nil)
assert(Game.set_prop('count', 42))
)lua"}}),
             jsoncons::json::object(
                 {{"id", "hold"}, {"kind", "wait-input"}, {"skippable", false}})});

        auto fixture = make_cinematic_fixture(std::move(instructions));
        const auto count_prop = make_id<core::PropertyIdTag>("count");
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        REQUIRE(fixture->presentation.cinematics.size() == 1);
        const auto op_id = fixture->presentation.cinematics.front().operation;

        // Advance forward across beat-2 (clip 400 = source 600) and then complete naturally.
        fixture->presentation.cinematics.front().position.time_ms = 450.0;
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{250}})
                    .diagnostics.empty());

        fixture->presentation.finish_cinematic(op_id, PlaybackWaitOutcomeKind::Completed);
        REQUIRE(dispatch_settled(*fixture->session,
                                 core::AdvanceTimeInput{std::chrono::milliseconds{150}})
                    .diagnostics.empty());

        CHECK(fixture->session->gateway().global_property(count_prop).value() ==
              core::RuntimeValue{std::int64_t{42}});
        // beat-1 was skipped by seek(200) and never fired; beat-2 and complete fired in order.
        CHECK(
            fixture->runtime
                .evaluate_bool("table.concat(_G.log, ',') == 'pause,resume,marker:beat-2,complete'")
                .value());
    }

    SECTION("Other active owner controls blocking cinematic, enforces invalid-wait protection, and "
            "resumes waiting caller exactly once")
    {
        auto helper_scene = jsoncons::json::object(
            {{"id", "controller"},
             {"events", scene_events(jsoncons::json::array(
                            {jsoncons::json::object({{"id", "delay"},
                                                     {"kind", "wait-duration"},
                                                     {"durationMs", 100},
                                                     {"skippable", false}}),
                             jsoncons::json::object({{"id", "control-lua"},
                                                     {"kind", "run-lua"},
                                                     {"autosaveSafePoint", false},
                                                     {"mayYield", false},
                                                     {"source", R"lua(
local h = assert(noveltea.presentation.video_playback({ video = 'intro-video' }))
-- Blocking play_video holds an active completion wait: enabling loop must be rejected.
local bad_loop, loop_err = h:set_loop(true)
assert(not bad_loop and loop_err ~= nil)
assert(assert(h:status()).loop == false)
-- Compatible controls succeed while the initiating caller keeps waiting.
assert(h:pause())
assert(assert(h:status()).state == 'paused')
assert(h:resume())
assert(h:seek(300))
assert(h:set_volume(0.25))
-- Stopping releases the blocking caller exactly once with 'stopped'.
assert(h:stop())
assert(assert(h:status()).state == 'stopped')
)lua"}})}))}});

        auto main_instructions = jsoncons::json::array(
            {jsoncons::json::object(
                 {{"id", "spawn-helper"},
                  {"kind", "start-detached-scene"},
                  {"autosaveSafePoint", false},
                  {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "controller"}})},
                  {"owner", "runtime-session"},
                  {"inputs", jsoncons::json::array()}}),
             jsoncons::json::object({{"id", "blocking-play"},
                                     {"kind", "run-lua"},
                                     {"autosaveSafePoint", false},
                                     {"mayYield", true},
                                     {"source", R"lua(
local ok, err, outcome = noveltea.presentation.play_video('intro-video')
assert(ok and err == nil and outcome == 'stopped')
local prev = Game.prop('count') or 0
assert(Game.set_prop('count', prev + 1))
)lua"}}),
             jsoncons::json::object(
                 {{"id", "hold"}, {"kind", "wait-input"}, {"skippable", false}})});

        auto fixture = make_cinematic_fixture(std::move(main_instructions),
                                              jsoncons::json::array({std::move(helper_scene)}));
        const auto count_prop = make_id<core::PropertyIdTag>("count");
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        // Foreground Lua is blocked on play_video('intro-video'); detached helper is waiting 100
        // ms.
        REQUIRE(fixture->presentation.cinematics.size() == 1);
        CHECK(fixture->session->gateway().global_property(count_prop).value() ==
              core::RuntimeValue{std::int64_t{0}});

        // Advance 100 ms so detached helper runs, tests wait-conflict rejection,
        // pauses/resumes/seeks, and calls stop() -> foreground blocking caller resumes ONCE with
        // outcome 'stopped'.
        auto advanced = dispatch_settled(*fixture->session,
                                         core::AdvanceTimeInput{std::chrono::milliseconds{100}});
        INFO((advanced.diagnostics.empty() ? std::string{}
                                           : advanced.diagnostics.front().code + ": " +
                                                 advanced.diagnostics.front().message));
        REQUIRE(advanced.diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count_prop).value() ==
              core::RuntimeValue{std::int64_t{1}});
        CHECK(fixture->presentation.detached_completions.size() == 1);
        // Stopped playback must NOT mark the video as viewed in Player Profile.
        CHECK_FALSE(fixture->session->profile_state().seen().contains(
            core::SeenVideoAsset{core::AssetId::create("intro-video").value()}));
    }

    SECTION("cancel_waits unlocks set_loop on a blocking cinematic without rewinding")
    {
        auto helper_scene = jsoncons::json::object(
            {{"id", "unblocker"},
             {"events", scene_events(jsoncons::json::array(
                            {jsoncons::json::object({{"id", "delay"},
                                                     {"kind", "wait-duration"},
                                                     {"durationMs", 50},
                                                     {"skippable", false}}),
                             jsoncons::json::object({{"id", "unblock-lua"},
                                                     {"kind", "run-lua"},
                                                     {"autosaveSafePoint", false},
                                                     {"mayYield", false},
                                                     {"source", R"lua(
local h = assert(noveltea.presentation.video_playback())
assert(h:seek(400))
assert(h:cancel_waits())
-- After cancelling waits, loop can be enabled without rewinding position.
assert(h:set_loop(true))
local st = assert(h:status())
assert(st.loop == true and st.position_ms == 400 and st.state == 'playing')
)lua"}})}))}});

        auto main_instructions = jsoncons::json::array(
            {jsoncons::json::object(
                 {{"id", "spawn-helper"},
                  {"kind", "start-detached-scene"},
                  {"autosaveSafePoint", false},
                  {"scene", jsoncons::json::object({{"kind", "scene"}, {"id", "unblocker"}})},
                  {"owner", "runtime-session"},
                  {"inputs", jsoncons::json::array()}}),
             jsoncons::json::object({{"id", "blocking-play"},
                                     {"kind", "run-lua"},
                                     {"autosaveSafePoint", false},
                                     {"mayYield", true},
                                     {"source", R"lua(
local ok, err, outcome = noveltea.presentation.play_video('intro-video', { owner = 'session' })
assert(ok and err == nil and outcome == 'cancelled')
assert(Game.set_prop('count', 1))
)lua"}}),
             jsoncons::json::object(
                 {{"id", "hold"}, {"kind", "wait-input"}, {"skippable", false}})});

        auto fixture = make_cinematic_fixture(std::move(main_instructions),
                                              jsoncons::json::array({std::move(helper_scene)}));
        const auto count_prop = make_id<core::PropertyIdTag>("count");
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        auto advanced = dispatch_settled(*fixture->session,
                                         core::AdvanceTimeInput{std::chrono::milliseconds{50}});
        INFO((advanced.diagnostics.empty() ? std::string{}
                                           : advanced.diagnostics.front().code + ": " +
                                                 advanced.diagnostics.front().message));
        REQUIRE(advanced.diagnostics.empty());
        CHECK(fixture->session->gateway().global_property(count_prop).value() ==
              core::RuntimeValue{std::int64_t{1}});
        REQUIRE(fixture->presentation.cinematics.size() == 1);
        CHECK(fixture->presentation.cinematics.front().position.loop);
        CHECK(fixture->presentation.cinematics.front().position.time_ms == Catch::Approx(400.0));
    }
}

TEST_CASE("Asynchronous cinematics survive Save, Load and Rollback (#891)",
          "[runtime][cinematic][save]")
{
    using json = jsoncons::json;
    const auto movie = [](std::string id, std::string owner = "invocation") {
        return json::object(
            {{"id", std::move(id)},
             {"kind", "play-video"},
             {"owner", std::move(owner)},
             {"video", json::object({{"kind", "asset"}, {"id", "intro-video"}})},
             {"audioSource", "external"},
             {"audioAsset", json::object({{"kind", "asset"}, {"id", "intro-dub"}})},
             {"volume", 1.0},
             {"muted", false},
             {"backgroundAudioMix", "duck"},
             {"waitForCompletion", false},
             {"fit", "fill"},
             {"targetRect",
              json::object({{"x", 0.25}, {"y", 0.125}, {"width", 0.5}, {"height", 0.5}})},
             {"background", "#102030"},
             {"skipPolicy", "always"},
             {"allowPlayerControls", true},
             {"order", 0}});
    };
    const auto control = [](std::string id, json command, json wait = json::null()) {
        json result(json::object({{"id", std::move(id)},
                                  {"kind", "video-playback"},
                                  {"eventId", "movie"},
                                  {"command", std::move(command)}}));
        if (!wait.is_null())
            result["wait"] = std::move(wait);
        return result;
    };
    const auto line = [](std::string id, std::string text) {
        return json::object(
            {{"id", std::move(id)},
             {"kind", "show-text"},
             {"text", json::object({{"markup", "plain"},
                                    {"source", json::object({{"kind", "inline"},
                                                             {"text", std::move(text)}})}})},
             {"speaker", nullptr},
             {"autosaveSafePoint", false},
             {"wait", "input"}});
    };
    const auto lua = [](std::string id, std::string source) {
        return json::object({{"id", std::move(id)},
                             {"kind", "run-lua"},
                             {"autosaveSafePoint", false},
                             {"mayYield", false},
                             {"source", std::move(source)}});
    };
    const auto count = make_id<core::PropertyIdTag>("count");

    std::optional<std::uint64_t> duration = 1000;
    const auto lookup = [&duration](const core::AssetId& id,
                                    std::string_view) -> std::optional<std::uint64_t> {
        return id.text() == "intro-video" ? duration : std::nullopt;
    };
    const std::vector<StagePlaybackMarker> markers{{.id = "beat-1", .time_ms = 250.0},
                                                   {.id = "beat-2", .time_ms = 600.0}};
    const auto prepare = [&](FakePresentationRuntime& presentation) {
        presentation.track_presentation_liveness = true;
        presentation.cinematic_markers_by_video["intro-video"] = markers;
    };
    const auto make = [&](json instructions) {
        auto fixture = std::make_unique<Fixture>(
            "scene-program.json", runtime::RuntimeBudgetConfiguration{},
            [&](json& document) {
                document["resources"]["assets"].push_back(json::object(
                    {{"id", "intro-video"},
                     {"kind", "video"},
                     {"path", "assets/video/intro.mp4"},
                     {"aliases", json::array()},
                     {"cinematic", true},
                     {"markers",
                      json::array({json::object({{"id", "beat-1"}, {"timeMs", 250}}),
                                   json::object({{"id", "beat-2"}, {"timeMs", 600}})})}}));
                document["resources"]["assets"].push_back(
                    json::object({{"id", "intro-dub"},
                                  {"kind", "audio"},
                                  {"path", "assets/audio/intro-dub.flac"},
                                  {"aliases", json::array()}}));
                for (auto& prop : document["properties"].array_range()) {
                    if (prop["id"] == "count")
                        prop["defaultValue"] = 0;
                }
                auto& opening = document["definitions"]["scenes"][1];
                REQUIRE(opening["id"] == "opening");
                opening["program"]["events"] = scene_events(std::move(instructions));
                document["flowPrediction"] = nullptr;
            },
            runtime::RuntimeSession::MotionDurationLookup{}, lookup);
        prepare(fixture->presentation);
        return fixture;
    };

    // A second, independent Player: nothing from the first VM or backend can leak into it.
    struct Player {
        ScriptRuntime runtime;
        RecordingScriptPort scripts{runtime};
        FakePresentationRuntime presentation;
        std::unique_ptr<TypedRuntimeSession> session;
    };
    const auto boot = [&](Fixture& fixture) {
        auto player = std::make_unique<Player>();
        REQUIRE(player->runtime.initialize({&fixture.sources}));
        prepare_project_scripts(player->runtime, fixture.project);
        prepare(player->presentation);
        return player;
    };
    const auto load = [&](Fixture& fixture, core::TypedSaveSlotId slot) {
        auto player = boot(fixture);
        auto restored = runtime::RuntimeSession::restore(
            fixture.project, player->scripts, test_support::presentation_model(),
            player->presentation, fixture.saves, slot, "en", fixture.runtime_budget, {}, {},
            lookup);
        REQUIRE(restored);
        player->session = std::move(restored).value();
        return player;
    };
    const auto save = [](Fixture& fixture, std::uint32_t number) {
        const auto slot = core::TypedSaveSlotId::manual(number);
        REQUIRE(
            dispatch_settled(*fixture.session, core::SaveRuntimeInput{slot}).diagnostics.empty());
        return slot;
    };
    const auto tick = [](TypedRuntimeSession& session, int ms = 0) {
        auto result =
            dispatch_settled(session, core::AdvanceTimeInput{std::chrono::milliseconds{ms}});
        INFO((result.diagnostics.empty()
                  ? std::string{}
                  : result.diagnostics.front().code + ": " + result.diagnostics.front().message));
        REQUIRE(result.diagnostics.empty());
    };

    // Position alone refreshes the retained checkpoint once per second.
    constexpr int checkpoint_refresh = 1000;

    SECTION("a movie behind dialogue restores its excerpt, mix, placement and later targets")
    {
        const bool paused = GENERATE(false, true);
        auto events = json::array(
            {movie("movie"),
             control("trim",
                     json::object({{"action", "set-range"}, {"startMs", 200}, {"endMs", 700}})),
             control("speed", json::object({{"action", "set-speed"}, {"speed", 0.5}})),
             control("volume", json::object({{"action", "set-volume"}, {"volume", 0.25}})),
             control("mute", json::object({{"action", "set-muted"}, {"muted", true}}))});
        if (paused)
            events.push_back(control("pause", json::object({{"action", "pause"}})));
        events.push_back(line("talk", "The rain has not stopped."));
        events.push_back(control("resume", json::object({{"action", "resume"}})));
        events.push_back(json::object(
            {{"id", "wait-beat"},
             {"kind", "wait-playback"},
             {"target", json::object({{"kind", "video-event"}, {"eventId", "movie"}})},
             {"wait",
              json::object({{"kind", "marker"}, {"marker", "beat-2"}, {"skippable", false}})}}));
        events.push_back(set_global_property_instruction("after-beat", "count", 7));
        events.push_back(line("end", "Done."));
        auto fixture = make(std::move(events));
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        tick(*fixture->session);
        REQUIRE(fixture->presentation.cinematics.size() == 1);
        // Unlike a blocking movie, the dialogue line is an ordinary checkpoint.
        CHECK(fixture->session->checkpoint_service().readiness().can_capture());
        fixture->presentation.cinematics.front().position.time_ms = 120.0;
        tick(*fixture->session, checkpoint_refresh);
        const auto slot = save(*fixture, 41);

        const auto encoded = fixture->saves.read_slot(slot);
        REQUIRE(encoded);
        const auto decoded =
            core::decode_save_state_text(fixture->project, encoded.value(), "async-cinematic");
        REQUIRE(decoded);
        REQUIRE(decoded.value().cinematics.size() == 1);

        auto player = load(*fixture, slot);
        REQUIRE(player->session->publish_initial_state().diagnostics.empty());
        REQUIRE(player->presentation.presentation_operations.size() == 1);
        const auto& operation = std::get<core::PlayVideoOperation>(
            player->presentation.presentation_operations.front());
        const auto& original = std::get<core::PlayVideoOperation>(
            fixture->presentation.presentation_operations.front());
        CHECK_FALSE(operation.completion);
        CHECK(operation.identity != original.identity);
        CHECK(operation.audio_source == core::compiled::CinematicAudioSource::External);
        CHECK(operation.audio_asset == original.audio_asset);
        CHECK(operation.background_audio_mix == core::compiled::CinematicBackgroundAudioMix::Duck);
        CHECK(operation.presentation == original.presentation);
        CHECK(operation.common.skippable);
        CHECK(operation.volume == Catch::Approx(0.25));
        CHECK(operation.muted);
        REQUIRE(operation.restored);
        CHECK(operation.restored->transport == ControlledStagePlayback{120.0, 0.5, paused, false,
                                                                       false,
                                                                       StageMotionRange{200, 700}});
        // The restored owner is the restored Scene invocation, not the saved frame.
        const auto& frame =
            std::get<core::SceneFrame>(player->session->presentation_state().flow_stack().back());
        CHECK(operation.owner ==
              core::PresentationOwner{core::ScenePresentationOwner{frame.frame_id, frame.scene}});

        // Later Events still reach the movie their Scene started before the save.
        REQUIRE(dispatch_settled(*player->session, core::ContinueInput{}).diagnostics.empty());
        tick(*player->session);
        REQUIRE(player->presentation.cinematics.size() == 1);
        CHECK_FALSE(player->presentation.cinematics.front().position.paused);
        CHECK(player->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{0}});
        player->presentation.cinematics.front().position.time_ms = 410.0;
        tick(*player->session, 16);
        CHECK(player->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{7}});
        // The movie was reconstructed, never started again.
        CHECK(player->presentation.presentation_operations.size() == 1);
    }

    SECTION("overlapping movies restore their own owner, order, mix and position (#892)")
    {
        json lasting(movie("lasting", "runtime-session"));
        lasting["order"] = 3;
        lasting["backgroundAudioMix"] = "pause";
        lasting["allowPlayerControls"] = false;
        auto fixture = make(json::array(
            {lasting, movie("movie"),
             control("volume", json::object({{"action", "set-volume"}, {"volume", 0.25}})),
             line("one", "First."), line("two", "Second."), line("three", "Third.")}));
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        tick(*fixture->session);
        auto& live = fixture->presentation.cinematics;
        REQUIRE(live.size() == 2);
        live[0].position.time_ms = 700.0;
        live[1].position.time_ms = 150.0;
        tick(*fixture->session, checkpoint_refresh);
        const auto slot = save(*fixture, 46);
        live[0].position.time_ms = 800.0;
        live[1].position.time_ms = 250.0;
        REQUIRE(dispatch_settled(*fixture->session, core::ContinueInput{}).diagnostics.empty());
        tick(*fixture->session, checkpoint_refresh);

        const auto check_restored = [&](Player& player, double lasting_ms, double scene_ms) {
            REQUIRE(player.session->publish_initial_state().diagnostics.empty());
            const auto& operations = player.presentation.presentation_operations;
            REQUIRE(operations.size() == 2);
            const auto& first = std::get<core::PlayVideoOperation>(operations[0]);
            const auto& second = std::get<core::PlayVideoOperation>(operations[1]);
            CHECK(std::holds_alternative<core::SessionPresentationOwner>(first.owner));
            CHECK(std::holds_alternative<core::ScenePresentationOwner>(second.owner));
            CHECK(first.presentation.order == 3);
            CHECK(second.presentation.order == 0);
            CHECK_FALSE(first.presentation.allow_player_controls);
            CHECK(second.presentation.allow_player_controls);
            CHECK(first.background_audio_mix == core::compiled::CinematicBackgroundAudioMix::Pause);
            CHECK(second.background_audio_mix == core::compiled::CinematicBackgroundAudioMix::Duck);
            CHECK(first.volume == Catch::Approx(1.0));
            CHECK(second.volume == Catch::Approx(0.25));
            REQUIRE(first.restored);
            REQUIRE(second.restored);
            CHECK(first.restored->transport.time_ms == Catch::Approx(lasting_ms));
            CHECK(second.restored->transport.time_ms == Catch::Approx(scene_ms));
        };
        auto loaded = load(*fixture, slot);
        check_restored(*loaded, 700.0, 150.0);

        const auto* target =
            fixture->session->checkpoint_service().rollback_history().backward_target(1);
        REQUIRE(target);
        auto player = boot(*fixture);
        auto rewound = fixture->session->prepare_rollback_candidate(
            target->id, player->scripts, player->presentation, fixture->saves);
        REQUIRE(rewound);
        player->session = std::move(rewound).value();
        check_restored(*player, 700.0, 150.0);
    }

    SECTION("a looping movie crosses checkpoints and Rollback returns to the earlier pass")
    {
        auto fixture = make(
            json::array({movie("movie"),
                         control("loop", json::object({{"action", "set-loop"}, {"loop", true}})),
                         line("one", "First."), line("two", "Second."), line("three", "Third.")}));
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        tick(*fixture->session);
        auto& position = fixture->presentation.cinematics.front().position;
        position.time_ms = 300.0;
        tick(*fixture->session, checkpoint_refresh);
        const auto first = save(*fixture, 42);
        position.time_ms = 100.0;
        position.loop_count = 1;
        REQUIRE(dispatch_settled(*fixture->session, core::ContinueInput{}).diagnostics.empty());
        position.time_ms = 450.0;
        position.loop_count = 2;
        tick(*fixture->session, checkpoint_refresh);
        const auto second = save(*fixture, 43);
        REQUIRE(dispatch_settled(*fixture->session, core::ContinueInput{}).diagnostics.empty());

        const auto restored_playback = [&](Player& player) {
            REQUIRE(player.presentation.presentation_operations.size() == 1);
            const auto& operation = std::get<core::PlayVideoOperation>(
                player.presentation.presentation_operations.front());
            REQUIRE(operation.restored);
            CHECK(operation.restored->transport.loop);
            return *operation.restored;
        };
        for (const auto& [slot, time, loops] :
             {std::tuple{first, 300.0, 0U}, std::tuple{second, 450.0, 2U}}) {
            auto player = load(*fixture, slot);
            REQUIRE(player->session->publish_initial_state().diagnostics.empty());
            const auto playback = restored_playback(*player);
            CHECK(playback.transport.time_ms == Catch::Approx(time));
            CHECK(playback.loop_count == loops);
        }

        const auto* target =
            fixture->session->checkpoint_service().rollback_history().backward_target(1);
        REQUIRE(target);
        auto player = boot(*fixture);
        auto rewound = fixture->session->prepare_rollback_candidate(
            target->id, player->scripts, player->presentation, fixture->saves);
        REQUIRE(rewound);
        REQUIRE(rewound.value()->publish_initial_state().diagnostics.empty());
        const auto playback = restored_playback(*player);
        CHECK(playback.loop_count == 1);
        CHECK(playback.transport.time_ms == Catch::Approx(100.0));
    }

    SECTION("Lua callbacks belong to the old VM and skipped markers do not fire after Load")
    {
        auto fixture = make(json::array({movie("movie"), lua("listen", R"lua(
_G.hits = {}
local h = assert(noveltea.presentation.video_playback({ video = 'intro-video' }))
assert(h:on('marker', function(ev) table.insert(_G.hits, ev.marker) end))
_G.old_handle = h
)lua"),
                                         line("talk", "Listen."), line("end", "Done.")}));
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        tick(*fixture->session);
        fixture->presentation.cinematics.front().position.time_ms = 300.0;
        tick(*fixture->session, checkpoint_refresh);
        CHECK(fixture->runtime.evaluate_string("table.concat(_G.hits, ',')").value() == "beat-1");
        const auto slot = save(*fixture, 44);

        auto player = load(*fixture, slot);
        REQUIRE(player->session->publish_initial_state().diagnostics.empty());
        CHECK(player->runtime.evaluate_bool("_G.hits == nil and _G.old_handle == nil").value());
        tick(*player->session, 16);
        // Re-registering after Load observes only what plays from here on.
        REQUIRE(execute_session_lua(*player->session, player->runtime, R"lua(
_G.hits = {}
local h = assert(noveltea.presentation.video_playback({ video = 'intro-video' }))
assert(assert(h:status()).position_ms == 300)
assert(h:on('marker', function(ev) table.insert(_G.hits, ev.marker) end))
)lua",
                                    "listen-again"));
        player->presentation.cinematics.front().position.time_ms = 650.0;
        tick(*player->session, 16);
        CHECK(player->runtime.evaluate_string("table.concat(_G.hits, ',')").value() == "beat-2");
    }

    SECTION("a finished movie is not restored")
    {
        auto fixture = make(json::array({movie("movie"), line("talk", "Over.")}));
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        tick(*fixture->session);
        REQUIRE(fixture->session->presentation_state().cinematics().size() == 1);
        fixture->presentation.finish_cinematic(fixture->presentation.cinematics.front().operation,
                                               PlaybackWaitOutcomeKind::Completed);
        tick(*fixture->session, 16);
        CHECK(fixture->session->presentation_state().cinematics().empty());
        auto player = load(*fixture, save(*fixture, 45));
        REQUIRE(player->session->publish_initial_state().diagnostics.empty());
        CHECK(player->presentation.presentation_operations.empty());
    }

    SECTION("unavailable media drops the movie with a warning and keeps the Load playable")
    {
        auto fixture = make(json::array({movie("movie"), line("talk", "Still here."),
                                         set_global_property_instruction("after", "count", 5),
                                         line("end", "Done.")}));
        REQUIRE(dispatch_settled(*fixture->session, core::StartRuntimeInput{}).diagnostics.empty());
        tick(*fixture->session);
        const auto slot = save(*fixture, 46);
        duration.reset();
        auto player = load(*fixture, slot);
        const auto initial = player->session->publish_initial_state();
        REQUIRE(initial.publication);
        REQUIRE(diagnostics_have_code(initial.diagnostics,
                                      "presentation.cinematic_restore_unavailable"));
        CHECK(std::ranges::all_of(initial.diagnostics, [](const auto& value) {
            return value.severity == core::ErrorSeverity::Warning;
        }));
        CHECK(player->session->presentation_state().cinematics().empty());
        REQUIRE(dispatch_settled(*player->session, core::ContinueInput{}).diagnostics.empty());
        CHECK(player->session->gateway().global_property(count).value() ==
              core::RuntimeValue{std::int64_t{5}});
    }
}

} // namespace noveltea::script::test
