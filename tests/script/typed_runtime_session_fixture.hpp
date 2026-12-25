#pragma once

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


namespace noveltea::script::test::runtime_session_fixture {


using TypedRuntimeSession = runtime::RuntimeSession;

inline jsoncons::json load_document(std::string_view filename)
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

inline core::CompiledProject decode_document(jsoncons::json document, std::string source)
{
    auto decoded = core::decode_compiled_project(document, std::move(source));
    if (!decoded)
        for (const auto& diagnostic : decoded.error())
            UNSCOPED_INFO(diagnostic.code + ": " + diagnostic.message + " " +
                          diagnostic.json_pointer);
    REQUIRE(decoded);
    return std::move(decoded).value();
}

inline core::CompiledProject load_project(std::string_view filename,
                                   const std::function<void(jsoncons::json&)>& amend = {})
{
    auto document = load_document(filename);
    if (amend)
        amend(document);
    return decode_document(std::move(document), std::string(filename));
}

inline core::compiled::InventoryLocation player_inventory_location()
{
    auto inventory = core::InventoryId::create("player");
    REQUIRE(inventory);
    return core::compiled::InventoryLocation{core::compiled::InventoryRef{
        core::compiled::ProjectInventoryOwner{}, std::move(inventory).value()}};
}

inline jsoncons::json scene_events(jsoncons::json instructions)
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

inline jsoncons::json set_global_property_instruction(std::string_view id, std::string_view property,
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

inline core::CompiledProject make_immediate_audio_project(std::string source_name)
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

inline core::CompiledProject make_awaited_audio_cue_project(std::string source_name)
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

inline core::CompiledProject make_audio_semantic_wait_project(std::string source_name)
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

inline core::CompiledProject make_transition_group_project(std::string source_name,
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

inline core::CompiledProject make_transition_dependency_project(std::string source_name)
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

inline core::CompiledProject make_transition_operation_wait_project(std::string source_name)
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

inline core::CompiledProject make_animated_room_project(std::string source_name, bool cut = false)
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

inline core::CompiledProject make_faulting_scene_project(std::string source_name)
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

inline void configure_detached_duration_flow(jsoncons::json& document, std::string_view owner)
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

inline void configure_scene_fast_forward_flow(jsoncons::json& document)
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

inline core::CompiledProject make_dialogue_cue_project(jsoncons::json cues, std::string source_name,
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

inline core::CompiledProject make_localized_lua_dialogue_project(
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

inline core::CompiledProject make_localized_lua_scene_choice_project()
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

inline core::CompiledProject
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

inline core::CompiledProject make_localized_lua_dialogue_cue_project()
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

inline core::CompiledProject make_localized_dialogue_cue_project()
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

inline bool has_output_kind(const runtime::RuntimeDispatchResult& result, DispatchArtifactKind kind)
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

inline bool diagnostics_have_code(const core::Diagnostics& diagnostics, std::string_view code)
{
    for (const auto& diagnostic : diagnostics) {
        if (diagnostic.code == code || diagnostics_have_code(diagnostic.causes, code))
            return true;
    }
    return false;
}

inline runtime::RuntimeDispatchResult dispatch_settled(TypedRuntimeSession& session,
                                                core::RuntimeInputMessage input)
{
    return session.dispatch(input);
}

inline const core::TypedRuntimeUIViewState& published_view(const runtime::RuntimeDispatchResult& result)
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

inline void commit_reset_candidate(Fixture& fixture)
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

inline void commit_load_candidate(Fixture& fixture, core::TypedSaveSlotId slot)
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

inline void prepare_project_scripts(ScriptRuntime& runtime, const core::CompiledProject& project)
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

inline const core::MountedStageNode& stage_node_named(const core::StageSnapshot& snapshot,
                                               std::string_view id)
{
    for (const auto& stage : snapshot.stages)
        for (const auto& node : stage.nodes)
            if (node.key.address.terminal.back().text() == id)
                return node;
    FAIL("Missing Stage Node " << id);
    std::abort();
}

inline core::Result<void, ScriptError> execute_session_lua(TypedRuntimeSession& session,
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

inline core::Result<void, ScriptError> execute_session_lua(Fixture& fixture, std::string source,
                                                    std::string chunk_name)
{
    return execute_session_lua(*fixture.session, fixture.runtime, std::move(source),
                               std::move(chunk_name));
}

inline core::Result<void, ScriptError>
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

} // namespace noveltea::script::test::runtime_session_fixture
