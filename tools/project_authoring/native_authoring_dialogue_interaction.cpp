#include "native_authoring_programs.hpp"
#include <noveltea/core/json_access.hpp>

#include "native_authoring_messages.hpp"
#include "native_authoring_shared.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace noveltea::cli {
namespace {
using Json = jsoncons::json;
namespace json_access = core::json_access;

const Json& object(const Json& source, std::string_view key)
{
    static const Json empty = Json::object();
    if (!source.is_object())
        return empty;
    const auto* it = json_access::member(source, key);
    return it && it->is_object() ? *it : empty;
}

const Json& array(const Json& source, std::string_view key)
{
    static const Json empty = Json::array();
    if (!source.is_object())
        return empty;
    const auto* it = json_access::member(source, key);
    return it && it->is_array() ? *it : empty;
}

Json optional(const Json& source, std::string_view key)
{
    if (!source.is_object())
        return nullptr;
    const auto* it = json_access::member(source, key);
    return !it ? Json(nullptr) : *it;
}

std::string str(const Json& source, std::string_view key)
{
    const auto value = optional(source, key);
    return value.is_string() ? value.as<std::string>() : "";
}

std::string escape(std::string_view source)
{
    std::string output;
    for (const auto c : source) {
        if (c == '~')
            output += "~0";
        else if (c == '/')
            output += "~1";
        else
            output += c;
    }
    return output;
}

Json reference(const Json& authored, std::string_view kind)
{
    if (authored.is_null())
        return nullptr;
    return Json::object({{"kind", kind}, {"id", object(authored, "$ref").at("id")}});
}

Json fields(const Json& source, std::initializer_list<std::string_view> names)
{
    Json result = Json::object();
    for (const auto name : names)
        if (source.contains(std::string(name)))
            result[std::string(name)] = source.at(std::string(name));
    return result;
}

Json flow_target(const Json& source)
{
    const auto kind = str(source, "kind");
    if (kind == "return" || kind == "end")
        return Json::object({{"kind", kind}});
    if (kind == "scene" || kind == "dialogue" || kind == "room")
        return Json::object(
            {{"kind", kind}, {kind, Json::object({{"kind", kind}, {"id", source.at("id")}})}});
    throw std::runtime_error("Unsupported Flow target '" + kind + "'.");
}

Json commands(const Json& project, const NativeMessageProjection& messages, const Json& items,
              const std::string& path)
{
    Json result = Json::array();
    for (const auto& item : items.array_range()) {
        const auto at = path + "/@" + escape(str(item, "id"));
        try {
            result.push_back(lower_gameplay_command(project, messages, item, at));
        } catch (const std::exception& error) {
            if (std::string_view(error.what()).starts_with("at /"))
                throw;
            throw std::runtime_error("at " + at + ": " + error.what());
        }
    }
    return result;
}

Json program(const Json& project, const NativeMessageProjection& messages, const Json& source,
             const std::string& path)
{
    return Json::object({{"instructions", commands(project, messages, array(source, "instructions"),
                                                   path + "/instructions")},
                         {"completion", flow_target(source.at("completion"))},
                         {"outcome", source.at("outcome")}});
}

Json stage_state(const Json& source)
{
    Json result = fields(source, {"profileId", "poseId", "expressionId", "appearanceId", "position",
                                  "offset", "scale", "visible"});
    result["character"] = reference(source.at("character"), "character");
    lower_expression_weight(source, result);
    return result;
}

Json media(const Json& source)
{
    const auto kind = str(source, "kind");
    if (kind == "image")
        return Json::object({{"kind", kind}, {"asset", reference(source.at("asset"), "asset")}});
    if (kind == "character") {
        Json result =
            fields(source, {"kind", "profileId", "poseId", "expressionId", "appearanceId"});
        result["character"] = reference(source.at("character"), "character");
        lower_expression_weight(source, result);
        return result;
    }
    throw std::runtime_error("Unsupported Dialogue media kind '" + kind + "'.");
}

Json stage_mutation(const Json& source)
{
    Json result = fields(source, {"slotId", "action", "profileId", "poseId", "expressionId",
                                  "appearanceId", "position", "offset", "scale"});
    if (source.contains("character"))
        result["character"] = reference(source.at("character"), "character");
    lower_expression_weight(source, result);
    return result;
}

Json semantic_cue(const Json& cue)
{
    const auto kind = str(cue, "kind");
    Json result = fields(cue, {"id", "kind", "position"});
    if (kind == "speaker-expression") {
        result["expressionId"] = cue.at("expressionId");
        lower_expression_weight(cue, result);
    } else if (kind == "stage") {
        result["mutation"] = stage_mutation(cue.at("mutation"));
    } else if (kind == "media") {
        const auto& mutation = cue.at("mutation");
        Json output = fields(mutation, {"slotId", "action"});
        if (mutation.contains("content"))
            output["content"] = media(mutation.at("content"));
        result["mutation"] = std::move(output);
    } else if (kind == "gesture") {
        result.merge_or_update(static_cast<const Json&>(
            fields(cue, {"slotId", "gestureId", "waitForCompletion", "skippable"})));
    } else if (kind == "voice" || kind == "sound-effect") {
        result.merge_or_update(static_cast<const Json&>(
            fields(cue, {"pausePolicy", "gain", "pan", "waitForCompletion", "skipBehavior",
                         "causality", "synchronized", "startMs"})));
        if (cue.contains("spatialBinding")) {
            auto binding = cue.at("spatialBinding");
            if (binding.contains("room"))
                binding["room"] = reference(binding.at("room"), "room");
            if (binding.contains("actor"))
                for (const auto* kind : {"room", "character"})
                    if (binding.at("actor").contains(kind))
                        binding["actor"][kind] = reference(binding.at("actor").at(kind), kind);
            result["spatialBinding"] = std::move(binding);
        }
        if (kind == "voice" && !json_access::value_or(cue, "speechSync", true))
            result["speechSync"] = false;
        result["asset"] = reference(cue.at("asset"), "asset");
        if (kind == "voice" && cue.contains("duck") && cue.at("duck") == false)
            result["duck"] = false;
    } else if (kind == "audio-filter") {
        result.merge_or_update(static_cast<const Json&>(lower_audio_filter_fields(cue)));
    } else if (kind == "model-playback") {
        result.merge_or_update(static_cast<const Json&>(fields(
            cue, {"owner",  "target",    "action",      "clip",        "loopMode",
                  "clock",  "rate",      "paused",      "replace",     "seconds",
                  "node",   "transform", "additive",    "layer",       "mode",
                  "weight", "mask",      "morphTarget", "morphWeight", "visible",
                  "fadeMs", "gaze",      "ik",          "expression",  "expressionWeight"})));
        if (cue.contains("clipAsset"))
            result["clipAsset"] = reference(cue.at("clipAsset"), "asset");
        if (json_access::value_or(result, "fadeMs", 0u) == 0)
            result.erase("fadeMs");
    } else if (kind == "camera") {
        result["emphasis"] = cue.at("emphasis");
    } else {
        throw std::runtime_error("Unsupported Dialogue semantic cue '" + kind + "'.");
    }
    return result;
}

// Copies optional fields that differ from their default, so omitted and default spellings compile
// to the same definition and Save Contract.
void copy_changed(const Json& source, Json& target,
                  std::initializer_list<std::pair<const char*, Json>> defaults)
{
    for (const auto& [name, value] : defaults)
        if (source.contains(name) && source.at(name) != value)
            target[name] = source.at(name);
}

Json interrupt_routes(const Json& project, const NativeMessageProjection& messages,
                      const Json& routes, const std::string& path)
{
    Json output = Json::array();
    for (const auto& route : routes.array_range()) {
        const auto at = path + "/@" + escape(str(route, "id"));
        try {
            Json result = Json::object({{"id", route.at("id")}, {"target", route.at("target")}});
            if (route.contains("condition"))
                result["condition"] = lower_gameplay_condition(route.at("condition"));
            result["effects"] =
                commands(project, messages, array(route, "effects"), at + "/effects");
            copy_changed(route, result, {{"dismissSource", false}, {"canReturn", false}});
            output.push_back(std::move(result));
        } catch (const std::exception& error) {
            if (std::string_view(error.what()).starts_with("at /"))
                throw;
            throw std::runtime_error("at " + at + ": " + error.what());
        }
    }
    return output;
}

void interrupt_overrides(const Json& project, const NativeMessageProjection& messages,
                         const Json& source, Json& target, const std::string& path)
{
    const auto& overrides = array(source, "interrupts");
    if (overrides.empty())
        return;
    Json output = Json::array();
    for (std::size_t index = 0; index < overrides.size(); ++index) {
        const auto& item = overrides.at(index);
        Json result = Json::object({{"interruptId", item.at("interruptId")}});
        copy_changed(item, result, {{"disabled", false}});
        if (!array(item, "routes").empty())
            result["routes"] =
                interrupt_routes(project, messages, array(item, "routes"),
                                 path + "/interrupts/" + std::to_string(index) + "/routes");
        output.push_back(std::move(result));
    }
    target["interrupts"] = std::move(output);
}

Json sequence_segments(const Json& project, const NativeMessageProjection& messages,
                       const Json& block, const std::string& block_path)
{
    Json output = Json::array();
    for (const auto& segment : array(block, "segments").array_range()) {
        const auto kind = str(segment, "type");
        if (kind == "comment")
            continue;
        const auto path = block_path + "/segments/@" + escape(str(segment, "id"));
        try {
            Json result = Json::object({{"id", segment.at("id")}});
            if (segment.contains("condition"))
                result["condition"] = lower_gameplay_condition(segment.at("condition"));
            if (kind == "run-lua") {
                result.merge_or_update(
                    static_cast<const Json&>(fields(segment, {"source", "mayYield"})));
                result["kind"] = "run-lua";
            } else if (kind == "call-scene") {
                result["kind"] = "call-scene";
                result["scene"] = reference(segment.at("scene"), "scene");
                Json inputs = Json::array();
                for (const auto& binding : array(segment, "inputs").array_range())
                    inputs.push_back(fields(binding, {"inputId", "value"}));
                result["inputs"] = std::move(inputs);
                result["uiPolicy"] = segment.at("uiPolicy");
            } else if (kind == "handoff") {
                result["kind"] = "handoff";
                if (segment.contains("payload"))
                    result["payload"] = segment.at("payload");
            } else if (kind == "clear-window") {
                result["kind"] = "clear-window";
            } else if (kind == "return-from-interrupt") {
                result["kind"] = "return-from-interrupt";
                result["position"] = segment.at("position");
            } else if (kind == "line") {
                result["kind"] = "line";
                interrupt_overrides(project, messages, segment, result, path);
                for (const auto* field : {"presentationMode", "windowPolicy", "meta", "clearWindow",
                                          "seenTracking", "seenKey", "blockRollback"})
                    if (segment.contains(field))
                        result[field] = segment.at(field);
                result["speaker"] = reference(optional(segment, "speaker"), "character");
                result["text"] =
                    lower_authoring_text(project, messages, segment.at("text"), path + "/text");
                Json cues = Json::array();
                for (const auto& cue : array(segment, "cues").array_range())
                    if (str(cue, "kind") != "active-text" && str(cue, "kind") != "invalid-markup")
                        cues.push_back(semantic_cue(cue));
                // Authored cue array order is not runtime order. Preserve both
                // position dimensions, then sort by stable semantic cue ID.
                std::sort(cues.array_range().begin(), cues.array_range().end(),
                          [](const Json& left, const Json& right) {
                              const auto& a = left.at("position");
                              const auto& b = right.at("position");
                              if (a.at("offset") != b.at("offset"))
                                  return a.at("offset") < b.at("offset");
                              if (a.at("order") != b.at("order"))
                                  return a.at("order") < b.at("order");
                              return left.at("id").as<std::string>() <
                                     right.at("id").as<std::string>();
                          });
                result["cues"] = std::move(cues);
                result["effects"] =
                    commands(project, messages, array(segment, "effects"), path + "/effects");
                result.merge_or_update(static_cast<const Json&>(
                    fields(segment, {"showOnce", "logged", "autosaveSafePoint"})));
            } else {
                throw std::runtime_error("Unsupported Dialogue segment '" + kind + "'.");
            }
            output.push_back(std::move(result));
        } catch (const std::exception& error) {
            if (std::string_view(error.what()).starts_with("at /"))
                throw;
            throw std::runtime_error("at " + path + ": " + error.what());
        }
    }
    return output;
}

void dialogue(const Json& project, const NativeMessageProjection& messages, const Json& data,
              Json& target, const std::string& path)
{
    Json blocks = Json::array();
    for (const auto& block : array(data, "blocks").array_range()) {
        const auto kind = str(block, "type");
        if (kind == "comment")
            continue;
        Json item = Json::object({{"id", block.at("id")}});
        if (kind == "choice") {
            item["kind"] = "choice";
        } else if (kind == "redirect") {
            item["kind"] = "redirect";
            item["targetBlockId"] = block.at("targetBlockId");
            copy_changed(block, item, {{"interruptContinuations", "preserve"}});
        } else if (kind == "sequence") {
            item["kind"] = "sequence";
            item["defaultSpeaker"] = reference(optional(block, "defaultSpeaker"), "character");
            item["segments"] = sequence_segments(project, messages, block,
                                                 path + "/blocks/@" + escape(str(block, "id")));
            interrupt_overrides(project, messages, block, item,
                                path + "/blocks/@" + escape(str(block, "id")));
            // An explicit false overrides an inherited true, so it is not a default spelling.
            if (block.contains("manualAdvance"))
                item["manualAdvance"] = block.at("manualAdvance");
            if (block.contains("statementNavigation")) {
                Json navigation = Json::object();
                copy_changed(block.at("statementNavigation"), navigation, {{"wrap", false}});
                item["statementNavigation"] = std::move(navigation);
            }
        } else {
            throw std::runtime_error("at " + path + "/blocks/@" + escape(str(block, "id")) +
                                     ": Unsupported Dialogue block '" + kind + "'.");
        }
        for (const auto* field : {"presentationMode", "windowPolicy", "meta"})
            if (block.contains(field))
                item[field] = block.at(field);
        blocks.push_back(std::move(item));
    }
    Json edges = Json::array();
    for (const auto& edge : array(data, "edges").array_range()) {
        const auto kind = str(edge, "kind");
        Json result = fields(edge, {"id", "kind", "fromBlockId", "toBlockId"});
        copy_changed(edge, result, {{"interruptContinuations", "preserve"}});
        if (kind == "choice") {
            const auto at = path + "/edges/@" + escape(str(edge, "id"));
            result["label"] =
                lower_authoring_text(project, messages, edge.at("label"), at + "/label");
            if (edge.contains("condition"))
                result["condition"] = lower_gameplay_condition(edge.at("condition"));
            result["effects"] =
                commands(project, messages, array(edge, "effects"), at + "/effects");
            result.merge_or_update(
                static_cast<const Json&>(fields(edge, {"logged", "autosaveSafePoint"})));
            for (const auto* field : {"seenTracking", "seenKey"})
                if (edge.contains(field))
                    result[field] = edge.at(field);
        } else if (kind != "next") {
            throw std::runtime_error("Unsupported Dialogue edge '" + kind + "'.");
        }
        edges.push_back(std::move(result));
    }
    Json stage = Json::array();
    for (const auto& slot : array(data, "stageSlots").array_range())
        stage.push_back(Json::object(
            {{"id", slot.at("id")},
             {"speakerSync", slot.at("speakerSync")},
             {"initial", optional(slot, "initial").is_null() ? Json(nullptr)
                                                             : stage_state(slot.at("initial"))}}));
    Json media_slots = Json::array();
    for (const auto& slot : array(data, "mediaSlots").array_range())
        media_slots.push_back(Json::object(
            {{"id", slot.at("id")},
             {"visible", slot.at("visible")},
             {"initial",
              optional(slot, "initial").is_null() ? Json(nullptr) : media(slot.at("initial"))}}));
    target["stageSlots"] = std::move(stage);
    target["mediaSlots"] = std::move(media_slots);
    target["program"] = Json::object({{"entryBlockId", data.at("entryBlockId")},
                                      {"blocks", std::move(blocks)},
                                      {"edges", std::move(edges)}});
    target["completion"] = flow_target(data.at("completion"));
    for (const auto* field :
         {"presentationMode", "windowPolicy", "meta", "includeChoicesInWindow", "maxWindowEntries"})
        if (data.contains(field))
            target[field] = data.at(field);
    copy_changed(data, target, {{"manualAdvance", false}});
    Json interrupts = Json::array();
    for (const auto& interrupt : array(data, "interrupts").array_range()) {
        Json sources = Json::array();
        for (const auto& source : array(interrupt, "sources").array_range()) {
            Json item = source;
            if (str(source, "kind") == "layout-signal")
                item["layout"] = reference(source.at("layout"), "layout");
            sources.push_back(std::move(item));
        }
        Json lowered = Json::object(
            {{"id", interrupt.at("id")},
             {"payload", array(interrupt, "payload")},
             {"sources", std::move(sources)},
             {"routes", interrupt_routes(project, messages, array(interrupt, "routes"),
                                         path + "/interrupts/@" + escape(str(interrupt, "id")) +
                                             "/routes")}});
        if (interrupt.contains("label") && !interrupt.at("label").is_null())
            lowered["label"] = lower_authoring_text(project, messages, interrupt.at("label"),
                                                    path + "/interrupts/@" +
                                                        escape(str(interrupt, "id")) + "/label");
        if (interrupt.contains("icon") && !interrupt.at("icon").is_null())
            lowered["icon"] = reference(interrupt.at("icon"), "asset");
        copy_changed(interrupt, lowered, {{"hideFromBuiltIn", false}});
        interrupts.push_back(std::move(lowered));
    }
    if (!interrupts.empty())
        target["interrupts"] = std::move(interrupts);
    if (data.contains("layout") && !data.at("layout").is_null())
        target["layout"] = reference(data.at("layout"), "layout");
}

} // namespace

Json lower_dialogue_interaction_programs(const Json& project,
                                         const NativeMessageProjection& messages, Json draft)
{
    const Json& authored = messages.lowered_project;
    for (auto& target : draft.at("definitions").at("dialogues").array_range()) {
        const auto id = str(target, "id");
        const auto path = "/dialogues/" + escape(id) + "/data";
        const auto& data = object(object(authored.at("dialogues"), id), "data");
        if (data.empty())
            throw std::runtime_error("at " + path + ": Validated Dialogue data is missing.");
        try {
            dialogue(project, messages, data, target, path);
        } catch (const std::exception& error) {
            if (std::string_view(error.what()).starts_with("at /"))
                throw;
            throw std::runtime_error("at " + path + ": " + error.what());
        }
    }
    for (auto& verb : draft.at("definitions").at("verbs").array_range()) {
        const auto id = str(verb, "id");
        const auto path = "/verbs/" + escape(id) + "/data";
        const auto& data = object(object(authored.at("verbs"), id), "data");
        if (data.empty())
            throw std::runtime_error("at " + path + ": Validated Verb data is missing.");
        const auto& offers = array(data, "offers");
        for (std::size_t i = 0; i < verb["offers"].size(); ++i)
            if (i < offers.size() && offers[i].contains("condition"))
                verb["offers"][i]["condition"] =
                    lower_gameplay_condition(offers[i].at("condition"));
        verb["availability"] = lower_gameplay_condition(data.at("availability"));
        verb["defaultProgram"] =
            program(project, messages, data.at("defaultProgram"), path + "/defaultProgram");
    }
    for (auto& target : draft.at("definitions").at("interactions").array_range()) {
        const auto id = str(target, "id");
        const auto path = "/interactions/" + escape(id) + "/data";
        const auto& data = object(object(authored.at("interactions"), id), "data");
        if (data.empty())
            throw std::runtime_error("at " + path + ": Validated Interaction data is missing.");
        Json rules = Json::array();
        for (const auto& rule : array(data, "rules").array_range()) {
            const auto at = path + "/rules/@" + escape(str(rule, "id"));
            Json slots = Json::array();
            for (const auto& slot : array(rule, "slots").array_range()) {
                Json selectors = Json::array();
                for (const auto& source : array(slot, "selectors").array_range())
                    selectors.push_back(lower_subject_selector(source));
                slots.push_back(Json::object(
                    {{"slotId", slot.at("slotId")}, {"selectors", std::move(selectors)}}));
            }
            Json offer = nullptr;
            if (!optional(rule, "offer").is_null()) {
                const auto& authored_offer = rule.at("offer");
                offer = fields(authored_offer, {"slotId", "rank", "primary"});
                if (authored_offer.contains("condition"))
                    offer["condition"] = lower_gameplay_condition(authored_offer.at("condition"));
            }
            rules.push_back(Json::object(
                {{"id", rule.at("id")},
                 {"verb", reference(rule.at("verb"), "verb")},
                 {"slots", std::move(slots)},
                 {"offer", std::move(offer)},
                 {"guard", lower_gameplay_condition(rule.at("guard"))},
                 {"priority", rule.at("priority")},
                 {"program", program(project, messages, rule.at("program"), at + "/program")}}));
        }
        target["rules"] = std::move(rules);
    }
    if (!optional(authored, "undefinedInteractionProgram").is_null())
        draft["undefinedInteractionProgram"] =
            program(project, messages, authored.at("undefinedInteractionProgram"),
                    "/undefinedInteractionProgram");
    return draft;
}
} // namespace noveltea::cli
