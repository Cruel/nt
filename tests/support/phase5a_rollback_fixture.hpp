#pragma once

#include <algorithm>
#include <string_view>
#include <utility>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

namespace noveltea::test_support {

// Shared compiled W2 workload. The host and graphics-free session execute
// the same authored Dialogue loop and nested Activity, not independent approximations.
inline void prepare_phase5a_rollback_fixture(nlohmann::json& document)
{
    using Json = nlohmann::json;
    const auto scene_events = [](Json instructions) {
        auto events = Json::array();
        for (auto& instruction : instructions)
            events.push_back(
                {{"id", instruction.at("id")},
                 {"timeline", {{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}}},
                 {"completionDependencies", Json::array()},
                 {"instruction", std::move(instruction)}});
        return events;
    };
    const Json set_count = {
        {"id", "before"},
        {"kind", "gameplay-effect-batch"},
        {"operations", Json::array({{{"id", "before"},
                                     {"kind", "set-global-property"},
                                     {"property", {{"kind", "property"}, {"id", "count"}}},
                                     {"value", 7}}})}};
    // The golden project also exercises unrelated shader materials. This
    // graphics-free witness has no material package, so retain the default
    // rendering paths without those optional dependencies.
    const auto remove_materials = [](auto&& self, Json& value) -> void {
        if (value.is_object()) {
            value.erase("materialApplication");
            if (value.contains("material") && value["material"].is_object())
                value["material"] = nullptr;
            if (value.contains("materials") && value["materials"].is_array())
                value["materials"] = Json::array();
        }
        if (value.is_structured())
            for (auto& child : value)
                self(self, child);
    };
    remove_materials(remove_materials, document);
    document["resources"]["materialInterfaces"] = Json::array();
    document["flowPrediction"] = nullptr;
    document["unlocks"] = {{"ending", {{"kind", "ending"}}}};
    document["profileProperties"] = Json::parse(R"({
        "visits":{"type":"integer","nullable":false,"hasDefault":true,"defaultValue":0}
    })");
    document["resources"]["scripts"].push_back(
        {{"id", "activity-controller"},
         {"source", {{"kind", "inline-lua"}, {"source", "return {}"}}}});
    document["stages"].push_back(Json::parse(R"({
      "id":"activity","space":"world-3d","nodes":[
        {"id":"camera","camera":{"projection":"perspective-3d","fovDeg":60,"near":1,"far":20}},
        {"id":"controller","controller":{"script":{"kind":"script","id":"activity-controller"},
          "activityContract":{"inputs":{"count":{"type":"integer"}},
          "outcomes":{"done":{"payload":{"type":"integer"}}},"allowCancel":true}}}
      ]
    })"));
    auto& dialogues = document["definitions"]["dialogues"];
    auto found =
        std::ranges::find_if(dialogues, [](const auto& item) { return item["id"] == "intro"; });
    REQUIRE(found != dialogues.end());
    auto& dialogue = *found;
    auto line = dialogue["program"]["blocks"][0]["segments"][0];
    line["id"] = "repeat";
    line["showOnce"] = false;
    line["autosaveSafePoint"] = false;
    line["effects"] = Json::array();
    line["text"] = {{"markup", "plain"}, {"source", {{"kind", "inline"}, {"text", "Repeat"}}}};
    auto done = line;
    done["id"] = "done";
    done["text"]["source"]["text"] = "Done";
    dialogue["program"] = {
        {"entryBlockId", "start"},
        {"blocks",
         Json::array({{{"id", "start"},
                       {"kind", "sequence"},
                       {"defaultSpeaker", nullptr},
                       {"segments", Json::array({line})}},
                      {{"id", "choice"}, {"kind", "choice"}},
                      {{"id", "finish"},
                       {"kind", "sequence"},
                       {"defaultSpeaker", nullptr},
                       {"segments", Json::array({{{"id", "child"},
                                                  {"kind", "call-scene"},
                                                  {"scene", {{"kind", "scene"}, {"id", "opening"}}},
                                                  {"inputs", Json::array()},
                                                  {"uiPolicy", "conceal"}},
                                                 done})}}})},
        {"edges", Json::array({{{"id", "next"},
                                {"kind", "next"},
                                {"fromBlockId", "start"},
                                {"toBlockId", "choice"}}})}};
    for (const auto* edge : {"again", "finish"}) {
        dialogue["program"]["edges"].push_back(
            {{"id", edge},
             {"kind", "choice"},
             {"fromBlockId", "choice"},
             {"toBlockId", std::string_view(edge) == "again" ? "start" : "finish"},
             {"autosaveSafePoint", false},
             {"condition", {{"kind", "always"}}},
             {"logged", false},
             {"label", {{"markup", "plain"}, {"source", {{"kind", "inline"}, {"text", edge}}}}},
             {"effects",
              Json::array({{{"id", "progress"},
                            {"kind", "run-lua"},
                            {"source",
                             "assert(Game.profile.set('visits', Game.profile.get('visits') + 1)); "
                             "assert(Game.profile.unlock('ending'))"}}})}});
    }
    dialogue["completion"] = {{"kind", "end"}};
    auto& opening = document["definitions"]["scenes"][0];
    REQUIRE(opening["id"] == "opening");
    opening["program"]["events"] = scene_events(Json::array(
        {set_count,
         Json::parse(R"({
          "id":"activity","kind":"run-stage-activity","stage":{"kind":"stage","id":"activity"},
          "inputs":{"count":{"globalProperty":{"kind":"property","id":"count"}}},
          "outcomes":{"done":{"targetInstructionId":"finished","payloadProperty":{"kind":"property","id":"count"}}},
          "onCancel":"finished","onFault":"finished"
        })"),
         {{"id", "finished"},
          {"kind", "show-text"},
          {"text",
           {{"markup", "plain"}, {"source", {{"kind", "inline"}, {"text", "Activity completed"}}}}},
          {"speaker", nullptr},
          {"autosaveSafePoint", false},
          {"wait", "input"}}}));
    opening["terminal"] = {{"kind", "return"}, {"outcome", nullptr}};
}

} // namespace noveltea::test_support
