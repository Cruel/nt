#pragma once

#include <algorithm>
#include <string_view>
#include <utility>
#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>

namespace noveltea::test_support {

// Shared compiled W2 workload. The host and graphics-free session execute
// the same authored Dialogue loop and nested Activity, not independent approximations.
inline void prepare_phase5a_rollback_fixture(jsoncons::json& document)
{
    using Json = jsoncons::json;
    const auto scene_events = [](Json instructions) {
        Json events = Json::array();
        for (auto& instruction : (instructions).array_range())
            events.push_back(jsoncons::json::object(
                {{"id", instruction.at("id")},
                 {"timeline",
                  jsoncons::json::object({{"trackId", "main"}, {"startMs", 0}, {"durationMs", 0}})},
                 {"completionDependencies", Json::array()},
                 {"instruction", std::move(instruction)}}));
        return events;
    };
    const Json set_count = jsoncons::json::object(
        {{"id", "before"},
         {"kind", "gameplay-effect-batch"},
         {"operations",
          Json::array({jsoncons::json::object(
              {{"id", "before"},
               {"kind", "set-global-property"},
               {"property", jsoncons::json::object({{"kind", "property"}, {"id", "count"}})},
               {"value", 7}})})}});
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
            for (auto& member : value.object_range())
                self(self, member.value());
        } else if (value.is_array()) {
            for (auto& child : value.array_range())
                self(self, child);
        }
    };
    remove_materials(remove_materials, document);
    document["resources"]["materialInterfaces"] = Json::array();
    document["flowPrediction"] = nullptr;
    document["unlocks"] =
        jsoncons::json::object({{"ending", jsoncons::json::object({{"kind", "ending"}})}});
    document["profileProperties"] = noveltea::core::json_access::parse(R"({
        "visits":{"type":"integer","nullable":false,"hasDefault":true,"defaultValue":0}
    })")
                                        .value();
    document["resources"]["scripts"].push_back(jsoncons::json::object(
        {{"id", "activity-controller"},
         {"source", jsoncons::json::object({{"kind", "inline-lua"}, {"source", "return {}"}})}}));
    document["stages"].push_back(noveltea::core::json_access::parse(R"({
      "id":"activity","space":"world-3d","nodes":[
        {"id":"camera","camera":{"projection":"perspective-3d","fovDeg":60,"near":1,"far":20}},
        {"id":"controller","controller":{"script":{"kind":"script","id":"activity-controller"},
          "activityContract":{"inputs":{"count":{"type":"integer"}},
          "outcomes":{"done":{"payload":{"type":"integer"}}},"allowCancel":true}}}
      ]
    })")
                                     .value());
    auto& dialogues = document["definitions"]["dialogues"];
    auto found = std::find_if((dialogues).array_range().begin(), (dialogues).array_range().end(),
                              [](const auto& item) { return item["id"] == "intro"; });
    REQUIRE(found != (dialogues).array_range().end());
    auto& dialogue = *found;
    auto line = jsoncons::json(dialogue["program"]["blocks"][0]["segments"][0]);
    line["id"] = "repeat";
    line["showOnce"] = false;
    line["autosaveSafePoint"] = false;
    line["effects"] = Json::array();
    line["text"] = jsoncons::json::object(
        {{"markup", "plain"},
         {"source", jsoncons::json::object({{"kind", "inline"}, {"text", "Repeat"}})}});
    auto done = line;
    done["id"] = "done";
    done["text"]["source"]["text"] = "Done";
    dialogue["program"] = jsoncons::json::object(
        {{"entryBlockId", "start"},
         {"blocks",
          Json::array(
              {jsoncons::json::object({{"id", "start"},
                                       {"kind", "sequence"},
                                       {"defaultSpeaker", nullptr},
                                       {"segments", Json::array({line})}}),
               jsoncons::json::object({{"id", "choice"}, {"kind", "choice"}}),
               jsoncons::json::object(
                   {{"id", "finish"},
                    {"kind", "sequence"},
                    {"defaultSpeaker", nullptr},
                    {"segments",
                     Json::array({jsoncons::json::object(
                                      {{"id", "child"},
                                       {"kind", "call-scene"},
                                       {"scene", jsoncons::json::object(
                                                     {{"kind", "scene"}, {"id", "opening"}})},
                                       {"inputs", Json::array()},
                                       {"uiPolicy", "conceal"}}),
                                  done})}})})},
         {"edges", Json::array({jsoncons::json::object({{"id", "next"},
                                                        {"kind", "next"},
                                                        {"fromBlockId", "start"},
                                                        {"toBlockId", "choice"}})})}});
    for (const auto* edge : {"again", "finish"}) {
        dialogue["program"]["edges"].push_back(jsoncons::json::object(
            {{"id", edge},
             {"kind", "choice"},
             {"fromBlockId", "choice"},
             {"toBlockId", std::string_view(edge) == "again" ? "start" : "finish"},
             {"autosaveSafePoint", false},
             {"condition", jsoncons::json::object({{"kind", "always"}})},
             {"logged", false},
             {"label",
              jsoncons::json::object(
                  {{"markup", "plain"},
                   {"source", jsoncons::json::object({{"kind", "inline"}, {"text", edge}})}})},
             {"effects",
              Json::array({jsoncons::json::object(
                  {{"id", "progress"},
                   {"kind", "run-lua"},
                   {"source", "assert(Game.profile.set('visits', Game.profile.get('visits') + 1)); "
                              "assert(Game.profile.unlock('ending'))"}})})}}));
    }
    dialogue["completion"] = jsoncons::json::object({{"kind", "end"}});
    auto& opening = document["definitions"]["scenes"][0];
    REQUIRE(opening["id"] == "opening");
    opening["program"]["events"] = scene_events(Json::array(
        {set_count,
         noveltea::core::json_access::parse(R"({
          "id":"activity","kind":"run-stage-activity","stage":{"kind":"stage","id":"activity"},
          "inputs":{"count":{"globalProperty":{"kind":"property","id":"count"}}},
          "outcomes":{"done":{"targetInstructionId":"finished","payloadProperty":{"kind":"property","id":"count"}}},
          "onCancel":"finished","onFault":"finished"
        })")
             .value(),
         jsoncons::json::object(
             {{"id", "finished"},
              {"kind", "show-text"},
              {"text", jsoncons::json::object(
                           {{"markup", "plain"},
                            {"source", jsoncons::json::object({{"kind", "inline"},
                                                               {"text", "Activity completed"}})}})},
              {"speaker", nullptr},
              {"autosaveSafePoint", false},
              {"wait", "input"}})}));
    opening["terminal"] = jsoncons::json::object({{"kind", "return"}, {"outcome", nullptr}});
}

} // namespace noveltea::test_support
