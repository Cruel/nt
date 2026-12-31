#include "dialogue_scene_semantics.hpp"

#include "dialogue_cue_placement.hpp"

#include <jsoncons/json.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace noveltea::authoring {
namespace {
using Json = jsoncons::ojson;

const Json* field(const Json* value, std::string_view key)
{
    return value && value->is_object() && value->contains(key) ? &value->at(key) : nullptr;
}

std::string str(const Json* value, std::string_view key)
{
    const auto* member = field(value, key);
    return member && member->is_string() ? member->as<std::string>() : std::string{};
}

std::string ref(const Json* value) { return str(field(value, "$ref"), "id"); }

void issue(ValidationResult& result, std::string path, std::string code, std::string message,
           std::string severity = "error")
{
    if (severity == "error")
        result.accepted = false;
    result.diagnostics.push_back(
        {std::move(path), std::move(code), std::move(message), std::move(severity)});
}

std::map<std::string, const Json*> index(const Json* values)
{
    std::map<std::string, const Json*> result;
    if (values && values->is_array())
        for (const auto& entry : values->array_range())
            result.emplace(str(&entry, "id"), &entry);
    return result;
}

void unique(ValidationResult& result, const Json* values, const std::string& base,
            const std::string& type)
{
    if (!values || !values->is_array())
        return;
    std::set<std::string> seen;
    for (std::size_t i = 0; i < values->size(); ++i) {
        const auto name = str(&values->at(i), "id");
        if (!seen.insert(name).second)
            issue(result, base + "/" + std::to_string(i) + "/id", "flow.duplicate-id",
                  "Duplicate " + type + " ID '" + name + "'.");
    }
}

template<class Visit> void each(const Json* items, const std::string& path, Visit&& visit)
{
    if (items && items->is_array())
        for (std::size_t i = 0; i < items->size(); ++i)
            visit(items->at(i), path + "/" + std::to_string(i));
}

std::string route_target(const Json& route)
{
    const auto* target = field(&route, "target");
    return str(target, str(target, "kind") == "handoff" ? "resumeBlockId" : "blockId");
}

void interrupt_targets(const Json& data, const Json& sequence, std::vector<std::string>& output)
{
    bool has_line = false;
    const auto scope = [&](const Json& owner) {
        each(field(&owner, "interrupts"), "", [&](const Json& interrupt, const auto&) {
            each(field(&interrupt, "routes"), "",
                 [&](const Json& route, const auto&) { output.push_back(route_target(route)); });
        });
    };
    each(field(&sequence, "segments"), "", [&](const Json& segment, const auto&) {
        if (str(&segment, "type") != "line")
            return;
        has_line = true;
        scope(segment);
    });
    if (has_line) {
        scope(data);
        scope(sequence);
    }
}

// Reports payload operands that are outside a route, undeclared, or not an Interactable Instance
// where one is required. `payload` is null outside a route.
void interrupt_operands(ValidationResult& result, const Json& value, const Json* payload,
                        const std::string& path, bool scalar = false)
{
    if (value.is_array())
        return each(&value, path, [&](const Json& child, const std::string& child_path) {
            interrupt_operands(result, child, payload, child_path);
        });
    if (!value.is_object())
        return;
    const auto kind = str(&value, "kind");
    if (kind == "interrupt-payload" || kind == "interrupt-payload-comparison") {
        const auto id = str(&value, "fieldId");
        std::string type;
        each(payload, "", [&](const Json& declared, const auto&) {
            if (str(&declared, "id") == id)
                type = str(&declared, "type");
        });
        if (type.empty())
            issue(result, path + "/fieldId", "dialogue.interrupt.payload-out-of-scope",
                  "Line Interrupt payload field '" + id + "' is not in scope here.");
        else if (kind == "interrupt-payload" && !scalar && type != "interactable-instance")
            issue(result, path + "/fieldId", "dialogue.interrupt.payload-type",
                  "Line Interrupt payload field '" + id + "' is not an Interactable Instance.");
    }
    for (const auto& member : value.object_range())
        interrupt_operands(result, member.value(), payload, path + "/" + std::string(member.key()),
                           member.key() == "value" || member.key() == "payload");
}

void dialogue_interrupts(ValidationResult& result, const Json& data, const Json& blocks,
                         const std::map<std::string, const Json*>& block_by_id)
{
    std::set<std::string> route_ids;
    bool returnable = false;
    const auto routes = [&](const Json& owner, const Json* payload, const std::string& path) {
        each(field(&owner, "routes"), path + "/routes",
             [&](const Json& route, const std::string& route_path) {
                 if (!route_ids.insert(str(&route, "id")).second)
                     issue(result, route_path + "/id", "dialogue.interrupt.duplicate-route",
                           "Line Interrupt route IDs must be unique across the Dialogue.");
                 if (const auto* value = field(&route, "canReturn"))
                     returnable |= *value == true;
                 interrupt_operands(result, route, payload, route_path);
                 const auto target = route_target(route);
                 const auto found = block_by_id.find(target);
                 if (found == block_by_id.end())
                     issue(result, route_path + "/target", "dialogue.interrupt.target-missing",
                           "Missing Line Interrupt target block '" + target + "'.");
                 else if (str(found->second, "type") == "comment")
                     issue(result, route_path + "/target", "dialogue.interrupt.comment-target",
                           "A Line Interrupt route cannot target a Comment block.");
             });
    };
    const auto* interrupts = field(&data, "interrupts");
    unique(result, interrupts, "/data/interrupts", "Line Interrupt");
    each(interrupts, "/data/interrupts", [&](const Json& interrupt, const std::string& path) {
        const auto* payload = field(&interrupt, "payload");
        unique(result, payload, path + "/payload", "payload field");
        each(field(&interrupt, "sources"), path + "/sources",
             [&](const Json& source, const std::string& source_path) {
                 if (str(&source, "kind") != "layout-signal" && payload && !payload->empty())
                     issue(result, source_path, "dialogue.interrupt.source-payload",
                           "Only a Layout Signal can supply a Line Interrupt payload.");
             });
        routes(interrupt, payload, path);
    });
    const auto declared = index(interrupts);
    const auto overrides = [&](const Json& owner, const std::string& path) {
        std::set<std::string> seen;
        each(field(&owner, "interrupts"), path + "/interrupts",
             [&](const Json& item, const std::string& item_path) {
                 const auto id = str(&item, "interruptId");
                 const auto found = declared.find(id);
                 if (found == declared.end())
                     issue(result, item_path + "/interruptId", "dialogue.interrupt.undeclared",
                           "Line Interrupt '" + id + "' is not declared by this Dialogue.");
                 if (!seen.insert(id).second)
                     issue(result, item_path + "/interruptId",
                           "dialogue.interrupt.duplicate-override",
                           "Line Interrupt '" + id + "' is overridden more than once here.");
                 const auto* disabled = field(&item, "disabled");
                 const auto* own_routes = field(&item, "routes");
                 if (disabled && *disabled == true && own_routes && !own_routes->empty())
                     issue(result, item_path + "/routes", "dialogue.interrupt.disabled-routes",
                           "A disabled Line Interrupt cannot declare routes.");
                 routes(item, found == declared.end() ? nullptr : field(found->second, "payload"),
                        item_path);
             });
    };
    std::vector<std::string> returns;
    each(&blocks, "/data/blocks", [&](const Json& block, const std::string& path) {
        if (str(&block, "type") != "sequence")
            return;
        overrides(block, path);
        const bool navigable = field(&block, "statementNavigation") != nullptr;
        each(field(&block, "segments"), path + "/segments",
             [&](const Json& segment, const std::string& segment_path) {
                 const auto type = str(&segment, "type");
                 if (type == "return-from-interrupt")
                     returns.push_back(segment_path);
                 if (type != "line") {
                     if (navigable && type != "comment")
                         issue(result, segment_path, "dialogue.navigation.lines-only",
                               "A Sequence with Statement Navigation may contain only Lines and "
                               "comments.");
                 } else {
                     overrides(segment, segment_path);
                     const auto* once = field(&segment, "showOnce");
                     if (navigable && once && *once == true)
                         issue(result, segment_path + "/showOnce", "dialogue.navigation.show-once",
                               "Statement Navigation cannot return to a show-once Line after it "
                               "was seen.",
                               "warning");
                 }
                 for (const auto* key : {"condition", "effects"})
                     if (const auto* value = field(&segment, key))
                         interrupt_operands(result, *value, nullptr, segment_path + "/" + key);
             });
    });
    each(field(&data, "edges"), "/data/edges", [&](const Json& edge, const std::string& path) {
        for (const auto* key : {"condition", "effects"})
            if (const auto* value = field(&edge, key))
                interrupt_operands(result, *value, nullptr, path + "/" + key);
    });
    if (!returnable)
        for (const auto& path : returns)
            issue(result, path, "dialogue.interrupt.return-unreachable",
                  "No Line Interrupt route in this Dialogue can return.");
}

void dialogue_local(ValidationResult& result, const Json& data)
{
    const auto* blocks = field(&data, "blocks");
    const auto* edges = field(&data, "edges");
    unique(result, field(&data, "stageSlots"), "/data/stageSlots", "stage slot");
    unique(result, field(&data, "mediaSlots"), "/data/mediaSlots", "media slot");
    unique(result, blocks, "/data/blocks", "block");
    unique(result, edges, "/data/edges", "edge");
    const auto block_by_id = index(blocks);
    const auto entry_id = str(&data, "entryBlockId");
    const auto entry = block_by_id.find(entry_id);
    if (entry == block_by_id.end())
        issue(result, "/data/entryBlockId", "dialogue.entry.missing",
              "Missing entry block '" + entry_id + "'.");
    else if (str(entry->second, "type") == "comment")
        issue(result, "/data/entryBlockId", "dialogue.entry.comment",
              "A Comment block cannot be the entry block.");

    std::set<std::string> segments;
    std::set<std::string> cue_ids;
    std::map<std::string, std::vector<const Json*>> outgoing;
    if (edges && edges->is_array())
        for (std::size_t i = 0; i < edges->size(); ++i) {
            const auto& edge = edges->at(i);
            const auto base = "/data/edges/" + std::to_string(i);
            const auto from = str(&edge, "fromBlockId");
            const auto to = str(&edge, "toBlockId");
            outgoing[from].push_back(&edge);
            const auto source = block_by_id.find(from);
            const auto target = block_by_id.find(to);
            if (source == block_by_id.end())
                issue(result, base + "/fromBlockId", "dialogue.edge.source-missing",
                      "Missing source block '" + from + "'.");
            if (target == block_by_id.end())
                issue(result, base + "/toBlockId", "dialogue.edge.target-missing",
                      "Missing target block '" + to + "'.");
            else if (str(target->second, "type") == "comment")
                issue(result, base + "/toBlockId", "dialogue.edge.comment-target",
                      "An edge cannot target a Comment block.");
            const auto source_type = source == block_by_id.end() ? "" : str(source->second, "type");
            const auto kind = str(&edge, "kind");
            if (source_type == "sequence" && kind != "next")
                issue(result, base + "/kind", "dialogue.edge.sequence-kind",
                      "Sequence blocks only emit Next edges.");
            else if (source_type == "choice" && kind != "choice")
                issue(result, base + "/kind", "dialogue.edge.choice-kind",
                      "Choice blocks only emit Choice edges.");
            else if (source_type == "redirect" || source_type == "comment")
                issue(result, base + "/fromBlockId", "dialogue.edge.forbidden-source",
                      "Redirect and Comment blocks cannot emit edges.");
        }

    if (!blocks || !blocks->is_array())
        return;
    dialogue_interrupts(result, data, *blocks, block_by_id);
    for (std::size_t i = 0; i < blocks->size(); ++i) {
        const auto& block = blocks->at(i);
        const auto base = "/data/blocks/" + std::to_string(i);
        const auto kind = str(&block, "type");
        const auto id = str(&block, "id");
        const auto& from = outgoing[id];
        if (kind == "sequence") {
            if (from.size() > 1)
                issue(result, base, "dialogue.sequence.outgoing",
                      "Sequence blocks admit at most one Next edge.");
            const auto* children = field(&block, "segments");
            if (children && children->is_array())
                for (std::size_t j = 0; j < children->size(); ++j) {
                    const auto& segment = children->at(j);
                    const auto path = base + "/segments/" + std::to_string(j);
                    if (!segments.insert(str(&segment, "id")).second)
                        issue(result, path + "/id", "dialogue.segment.duplicate",
                              "Dialogue segment IDs must be unique across blocks.");
                    if (str(&segment, "type") != "line")
                        continue;
                    const auto* text = field(&segment, "text");
                    const auto* source = field(text, "source");
                    if (str(source, "kind") == "inline" && str(text, "markup") == "active-text") {
                        // The player shows malformed tags as literal text.
                        const auto parsed = core::parse_rich_text(str(source, "text"));
                        if (!parsed.diagnostics.empty())
                            issue(result, path + "/text", "dialogue.line.markup-invalid",
                                  "Malformed ActiveText: " + parsed.diagnostics.front().message);
                    }
                    const auto* cues = field(&segment, "cues");
                    if (!cues || !cues->is_array())
                        continue;
                    for (std::size_t k = 0; k < cues->size(); ++k)
                        if (!cue_ids.insert(str(&cues->at(k), "id")).second)
                            issue(result, path + "/cues/" + std::to_string(k) + "/id",
                                  "dialogue.cue.duplicate",
                                  "Dialogue cue ID must be unique across the graph.");
                    // Localization validation owns the range of a named Message. Generated text
                    // has no authored coordinates beyond the line start.
                    std::optional<std::size_t> length;
                    if (str(source, "kind") == "inline")
                        length = dialogue_text_length(str(source, "text"), str(text, "markup"));
                    else if (str(source, "kind") == "lua-expression")
                        length = 0;
                    std::vector<core::DialogueCuePlacementInput> placements;
                    for (std::size_t k = 0; k < cues->size(); ++k) {
                        const auto& cue = cues->at(k);
                        placements.push_back(dialogue_cue_placement(cue));
                        const auto* fade_in = field(&cue, "fadeInMs");
                        const auto* fade_out = field(&cue, "fadeOutMs");
                        const auto easing = str(&cue, "easing");
                        if (str(&cue, "kind") == "speaker-expression" && !placements.back().end &&
                            ((fade_in && fade_in->as<double>() != 0) ||
                             (fade_out && fade_out->as<double>() != 0) ||
                             (!easing.empty() && easing != "linear")))
                            issue(result, path + "/cues/" + std::to_string(k),
                                  "dialogue.cue.fade-unsupported",
                                  "Only an Expression span can fade.");
                    }
                    for (const auto& found :
                         core::validate_dialogue_cue_placements(placements, length, false))
                        issue(result, path + "/cues/" + std::to_string(found.index) + "/position",
                              dialogue_cue_placement_code(found.error),
                              std::string(core::dialogue_cue_placement_message(found.error)));
                }
        } else if (kind == "choice" && from.empty()) {
            issue(result, base, "dialogue.choice.no-edges", "Choice blocks require Choice edges.");
        } else if (kind == "redirect") {
            const auto target_id = str(&block, "targetBlockId");
            const auto target = block_by_id.find(target_id);
            if (target == block_by_id.end())
                issue(result, base + "/targetBlockId", "dialogue.redirect.target-missing",
                      "Missing redirect target '" + target_id + "'.");
            else if (str(target->second, "type") == "comment")
                issue(result, base + "/targetBlockId", "dialogue.redirect.comment-target",
                      "Redirect cannot target a Comment block.");
            std::set<std::string> visited{id};
            auto following = target_id;
            while (block_by_id.contains(following) &&
                   str(block_by_id.at(following), "type") == "redirect") {
                if (!visited.insert(following).second) {
                    issue(result, "/data/blocks", "dialogue.redirect.cycle",
                          "Redirect-only cycle detected.");
                    break;
                }
                following = str(block_by_id.at(following), "targetBlockId");
            }
        }
    }
    if (entry != block_by_id.end()) {
        std::set<std::string> reached;
        std::vector<std::string> pending{entry_id};
        while (!pending.empty()) {
            auto id = std::move(pending.back());
            pending.pop_back();
            if (!reached.insert(id).second || !block_by_id.contains(id))
                continue;
            const auto* block = block_by_id.at(id);
            if (str(block, "type") == "redirect")
                pending.push_back(str(block, "targetBlockId"));
            for (const auto* edge : outgoing[id])
                pending.push_back(str(edge, "toBlockId"));
            if (str(block, "type") == "sequence")
                interrupt_targets(data, *block, pending);
        }
        for (std::size_t i = 0; i < blocks->size(); ++i) {
            const auto& block = blocks->at(i);
            if (str(&block, "type") != "comment" && !reached.contains(str(&block, "id")))
                issue(result, "/data/blocks/" + std::to_string(i), "dialogue.block.unreachable",
                      "Block is unreachable from entry.", "warning");
        }
    }
}

bool accepts(const Json& input, const Json& value)
{
    if (value.is_null())
        return input.at("nullable") == true;
    const auto type = str(&input, "type");
    if (type == "boolean")
        return value.is_bool();
    if (type == "string")
        return value.is_string();
    if (type == "integer")
        return value.is_number() && std::isfinite(value.as<double>()) &&
               std::trunc(value.as<double>()) == value.as<double>();
    return value.is_number();
}

void scene_commands(ValidationResult& result, const Json* commands, const std::string& base,
                    bool choice, bool top_level, std::set<std::string>& seen)
{
    if (!commands || !commands->is_array())
        return;
    for (std::size_t i = 0; i < commands->size(); ++i) {
        const auto& command = commands->at(i);
        const auto path = base + "/" + std::to_string(i);
        const auto id = str(&command, "id");
        const auto kind = str(&command, "kind");
        if (!seen.insert(id).second)
            issue(result, path + "/id", "scene.command.duplicate-id",
                  "Gameplay Command ID must be unique within a Scene effect program.");
        static const std::set<std::string> forbidden{"call-scene",        "call-dialogue",
                                                     "present-inventory", "navigate-exit",
                                                     "change-room",       "notify"};
        if (forbidden.contains(kind) || (kind == "run-lua" && (!choice || !top_level)))
            issue(result, path + "/kind", "scene.command.forbidden",
                  "Gameplay Command is not admitted in this Scene mutation context.");
        if (choice && field(&command, "result") &&
            (kind == "create-room" || kind == "create-character" || kind == "create-interactable" ||
             kind == "split-quantity" ||
             (kind == "transfer-quantity" && str(&command, "mode") == "exact")))
            issue(result, path + "/result", "scene.command.choice-result",
                  "Scene Choice effects cannot bind command results across a yielding choice.");
        if (kind == "if") {
            scene_commands(result, field(&command, "then"), path + "/then", choice, false, seen);
            scene_commands(result, field(&command, "else"), path + "/else", choice, false, seen);
        }
    }
}

void scene_local(ValidationResult& result, const Json& data)
{
    const auto* inputs = field(&data, "inputs");
    const auto* outcomes = field(&data, "outcomes");
    const auto* events = field(&data, "events");
    unique(result, inputs, "/data/inputs", "Scene input");
    unique(result, outcomes, "/data/outcomes", "Scene Outcome");
    unique(result, events, "/data/events", "Scene Event");
    const auto event_ids = index(events);
    if (inputs && inputs->is_array())
        for (std::size_t i = 0; i < inputs->size(); ++i) {
            const auto& input = inputs->at(i);
            if (const auto* fallback = field(&input, "defaultValue");
                fallback && !accepts(input, *fallback))
                issue(result, "/data/inputs/" + std::to_string(i) + "/defaultValue",
                      "scene.input.default-type", "Default value does not match Scene input type.");
        }
    if (events && events->is_array()) {
        std::set<std::string> earlier;
        for (std::size_t i = 0; i < events->size(); ++i) {
            const auto& event = events->at(i);
            const auto base = "/data/events/" + std::to_string(i);
            const auto kind = str(&event, "type");
            if (kind == "comment")
                continue;
            const auto* deps = field(&event, "completionDependencies");
            if (deps && deps->is_array())
                for (std::size_t j = 0; j < deps->size(); ++j) {
                    const auto target = deps->at(j).as<std::string>();
                    if (!earlier.contains(target))
                        issue(result, base + "/completionDependencies/" + std::to_string(j),
                              "scene.dependency.not-earlier",
                              "Completion dependency must refer to an earlier enabled Event.");
                }
            if (kind == "wait" &&
                (str(&event, "waitKind") == "audio" || str(&event, "waitKind") == "operation")) {
                const auto id = str(&event, "eventId");
                const auto target = event_ids.find(id);
                if (!earlier.contains(id))
                    issue(result, base + "/eventId", "scene.wait.not-earlier",
                          "Wait must target an earlier Event.");
                else if (target != event_ids.end()) {
                    const auto target_kind = str(target->second, "type");
                    const auto wait_kind = str(&event, "waitKind");
                    const bool valid =
                        wait_kind == "audio"
                            ? target_kind == "audio-cue"
                            : (target_kind == "set-background" || target_kind == "actor-cue" ||
                               target_kind == "set-layout" || target_kind == "material-parameter" ||
                               (target_kind == "stage-motion" &&
                                str(target->second, "mode") == "once") ||
                               target_kind == "play-video" || target_kind == "transition-group");
                    if (!valid)
                        issue(result, base + "/eventId", "scene.wait.wrong-type",
                              "Wait targets an Event with an incompatible kind.");
                }
            }
            if (kind == "stage-motion") {
                if (str(&event, "mode") == "ambient") {
                    const auto action = str(&event, "action");
                    const auto* track = field(&event, "track");
                    const bool has_track = track && !track->is_null();
                    if (action == "set" && str(&event, "entry").empty())
                        issue(result, base + "/entry", "scene.stage-motion.entry-required",
                              "Ambient stage-motion set requires an Ambient Motion Entry ID.");
                    if (action == "set" && !has_track)
                        issue(result, base + "/track", "scene.stage-motion.track-required",
                              "Ambient stage-motion set requires a Motion Track.");
                    if (action != "set" && has_track)
                        issue(
                            result, base + "/track", "scene.stage-motion.track-forbidden",
                            "Ambient stage-motion disable/clear cannot configure a Motion Track.");
                }
            }
            if (kind == "gameplay-effect-batch") {
                std::set<std::string> command_ids;
                scene_commands(result, field(&event, "operations"), base + "/operations", false,
                               true, command_ids);
            }
            if (kind == "conditional-branch" || kind == "choice") {
                const auto* arms = field(&event, kind == "choice" ? "options" : "branches");
                const auto name = kind == "choice" ? "options" : "branches";
                unique(result, arms, base + "/" + name, "branch");
                if (arms && arms->is_array())
                    for (std::size_t j = 0; j < arms->size(); ++j) {
                        if (kind == "choice") {
                            std::set<std::string> command_ids;
                            scene_commands(result, field(&arms->at(j), "effects"),
                                           base + "/options/" + std::to_string(j) + "/effects",
                                           true, true, command_ids);
                        }
                        const auto target = str(&arms->at(j), "targetStepId");
                        if (!event_ids.contains(target))
                            issue(result,
                                  base + "/" + name + "/" + std::to_string(j) + "/targetStepId",
                                  "scene.branch.target-missing",
                                  "Branch target Event does not exist.");
                    }
                if (kind == "conditional-branch" &&
                    !event_ids.contains(str(&event, "fallbackStepId")))
                    issue(result, base + "/fallbackStepId", "scene.branch.fallback-missing",
                          "Fallback Event does not exist.");
            }
            if (field(&event, "enabled") && event.at("enabled") == true)
                earlier.insert(str(&event, "id"));
        }
    }
    const auto* terminal = field(&data, "terminal");
    if (str(terminal, "kind") == "return" && field(terminal, "outcome") &&
        !terminal->at("outcome").is_null() && !index(outcomes).contains(str(terminal, "outcome")))
        issue(result, "/data/terminal/outcome", "scene.outcome.missing",
              "Return Outcome is not declared by this Scene.");
}

} // namespace

ValidationResult validate_dialogue_scene_local(std::string_view family,
                                               std::string_view normalized_record)
{
    ValidationResult result{true};
    try {
        const Json record = Json::parse(normalized_record);
        const auto* data = field(&record, "data");
        if (!data)
            return result;
        if (family == "dialogues")
            dialogue_local(result, *data);
        else if (family == "scenes")
            scene_local(result, *data);
    } catch (const std::exception& e) {
        issue(result, "/data", "flow.validation-failure", e.what());
    }
    return result;
}

ValidationResult validate_dialogue_scene_entrypoint(std::string_view family,
                                                    std::string_view normalized_record,
                                                    std::string_view manifest_json)
{
    ValidationResult result{true};
    try {
        const Json manifest = Json::parse(manifest_json);
        const Json record = Json::parse(normalized_record);
        const auto* entrypoint = field(&manifest, "entrypoint");
        const auto selected = family == "scenes" ? "scene" : "dialogue";
        if (str(entrypoint, "kind") != selected || str(entrypoint, "id") != str(&record, "id"))
            return result;
        const auto& data = record.at("data");
        if (family == "dialogues") {
            if (str(field(&data, "completion"), "kind") == "return")
                issue(result, "/data/completion", "dialogue.entrypoint.return",
                      "A direct Dialogue entrypoint cannot complete with Return.");
        } else {
            const auto terminal = str(field(&data, "terminal"), "kind");
            if (terminal == "return" || terminal == "release-to-exploration")
                issue(result, "/data/terminal", "scene.entrypoint.invalid-terminal",
                      "An entrypoint Scene cannot Return or release before a Current Room exists.");
            const auto* inputs = field(&data, "inputs");
            if (inputs && inputs->is_array())
                for (std::size_t i = 0; i < inputs->size(); ++i) {
                    const auto& input = inputs->at(i);
                    if (input.at("nullable") == false && !field(&input, "defaultValue"))
                        issue(result, "/data/inputs/" + std::to_string(i),
                              "scene.entrypoint.required-input",
                              "Entrypoint Scene input needs a default value or nullable type.");
                }
        }
    } catch (const std::exception& e) {
        issue(result, "/data", "flow.entrypoint-failure", e.what());
    }
    return result;
}

static void interrupt_signal(ValidationResult& result, const Json& interrupt, const Json& source,
                             const AuthoringRecordResolver& resolve, const std::string& path)
{
    if (str(&source, "kind") != "layout-signal")
        return;
    const auto layout_source = resolve("layouts", ref(field(&source, "layout")));
    if (!layout_source)
        return;
    const auto layout = Json::parse(*layout_source);
    const auto id = str(&source, "signalId");
    const auto* signal =
        field(field(field(field(&layout, "data"), "contract"), "signals"), id.c_str());
    if (!signal) {
        issue(result, path + "/signalId", "dialogue.interrupt.signal-missing",
              "Missing Layout Signal '" + id + "'.");
        return;
    }
    each(field(&interrupt, "payload"), "", [&](const Json& declared, const auto&) {
        const auto field_id = str(&declared, "id");
        const auto type = str(&declared, "type");
        const auto* shape = field(field(signal, "fields"), field_id.c_str());
        const auto actual = str(shape, "type");
        const auto* required = field(shape, "required");
        const auto* nullable = field(shape, "nullable");
        const bool compatible = actual == (type == "interactable-instance" ? "string" : type) ||
                                (type == "number" && actual == "integer");
        if (!compatible || (required && *required == false) || (nullable && *nullable == true))
            issue(result, path + "/signalId", "dialogue.interrupt.signal-payload",
                  "Layout Signal '" + id + "' does not supply required payload field '" + field_id +
                      "' with a compatible type.");
    });
}

ValidationResult validate_dialogue_scene_dependencies(
    std::string_view family, std::string_view normalized_record,
    const AuthoringRecordResolver& resolve,
    const std::function<bool(std::string_view, std::string_view)>& exists)
{
    ValidationResult result{true};
    try {
        const Json record = Json::parse(normalized_record);
        const auto* data = field(&record, "data");
        if (!data)
            return result;
        const auto visit = [&](auto&& self, const Json& value, const std::string& path) -> void {
            if (value.is_array()) {
                for (std::size_t i = 0; i < value.size(); ++i)
                    self(self, value.at(i), path + "/" + std::to_string(i));
            } else if (value.is_object()) {
                if (const auto* ref_obj = field(&value, "$ref")) {
                    const auto collection = str(ref_obj, "collection");
                    const auto registry = str(ref_obj, "registry");
                    const auto id = str(ref_obj, "id");
                    const auto target = collection.empty() ? registry : collection;
                    if (!target.empty() && !exists(target, id))
                        issue(result, path, "reference.missing",
                              "Missing " + target + " record '" + id + "'.");
                }
                for (const auto& field : value.object_range()) {
                    std::string key = field.key();
                    std::string escaped;
                    for (char c : key) {
                        if (c == '~')
                            escaped += "~0";
                        else if (c == '/')
                            escaped += "~1";
                        else
                            escaped += c;
                    }
                    if (key != "$ref")
                        self(self, field.value(), path + "/" + escaped);
                }
            }
        };
        visit(visit, *data, "/data");

        if (family == "dialogues") {
            const auto layout_id = ref(field(data, "layout"));
            if (!layout_id.empty()) {
                if (const auto source = resolve("layouts", layout_id)) {
                    const auto layout = Json::parse(*source);
                    const auto* contract = field(field(&layout, "data"), "contract");
                    const auto* inputs = field(contract, "inputs");
                    const auto* signals = field(contract, "signals");
                    const auto* state = field(contract, "state");
                    if ((inputs && !inputs->empty()) || (signals && !signals->empty()) ||
                        (state && !state->is_null()))
                        issue(result, "/data/layout", "dialogue.layout.custom-contract",
                              "Dialogue Layout overrides use the fixed Dialogue Layout contract.");
                }
            }
            // Flow completion uses a compact target ID rather than a $ref;
            // it therefore needs an explicit Project inventory lookup.
            const auto* completion = field(data, "completion");
            const auto kind = str(completion, "kind");
            const auto id = str(completion, "id");
            const auto target = kind == "scene"      ? "scenes"
                                : kind == "dialogue" ? "dialogues"
                                : kind == "room"     ? "rooms"
                                                     : "";
            if (*target && !exists(target, id))
                issue(result, "/data/completion/id", "reference.missing",
                      "Flow completion targets a missing " + std::string(target) + " record '" +
                          id + "'.");
        }

        const auto validate_bindings = [&](const Json& call, const std::string& path) {
            const auto target_id = ref(field(&call, "scene"));
            const auto source = resolve("scenes", target_id);
            if (!source)
                return; // Invalid dependency is diagnosed at its own physical source.
            const auto target = Json::parse(*source);
            const auto inputs = index(field(field(&target, "data"), "inputs"));
            const auto* bindings = field(&call, "inputs");
            std::set<std::string> seen;
            if (bindings && bindings->is_array())
                for (std::size_t j = 0; j < bindings->size(); ++j) {
                    const auto& binding = bindings->at(j);
                    const auto id = str(&binding, "inputId");
                    const auto base = path + "/inputs/" + std::to_string(j);
                    if (!seen.insert(id).second)
                        issue(result, base + "/inputId", "scene.input.duplicate-binding",
                              "Scene '" + target_id + "' input is bound more than once.");
                    if (!inputs.contains(id))
                        issue(result, base + "/inputId", "scene.input.undeclared",
                              "Scene '" + target_id + "' has no input '" + id + "'.");
                    else if (!accepts(*inputs.at(id), binding.at("value")))
                        issue(result, base + "/value", "scene.input.type-mismatch",
                              "Scene '" + target_id + "' input value has an incompatible type.");
                }
            for (const auto& [id, input] : inputs)
                if (input->at("nullable") == false && !field(input, "defaultValue") &&
                    !seen.contains(id))
                    issue(result, path + "/inputs", "scene.input.required",
                          "Missing required Scene '" + target_id + "' input '" + id + "'.");
        };
        if (family == "dialogues") {
            each(field(data, "interrupts"), "/data/interrupts",
                 [&](const Json& interrupt, const std::string& path) {
                     if (const auto* icon = field(&interrupt, "icon")) {
                         const auto icon_id = ref(icon);
                         if (icon_id.empty() || !exists("assets", icon_id))
                             issue(result, path + "/icon", "dialogue.interrupt.icon-missing",
                                   "Missing assets record '" + icon_id + "'.");
                         else if (const auto asset_source = resolve("assets", icon_id)) {
                             const auto asset = Json::parse(*asset_source);
                             const auto kind = str(field(&asset, "data"), "kind");
                             if (!kind.empty() && kind != "image")
                                 issue(result, path + "/icon", "dialogue.interrupt.icon-kind",
                                       "Line Interrupt icon must reference an image asset.");
                         }
                     }
                     each(field(&interrupt, "sources"), path + "/sources",
                          [&](const Json& source, const std::string& source_path) {
                              interrupt_signal(result, interrupt, source, resolve, source_path);
                          });
                 });
            const auto* blocks = field(data, "blocks");
            if (blocks && blocks->is_array())
                for (std::size_t i = 0; i < blocks->size(); ++i) {
                    const auto* segments = field(&blocks->at(i), "segments");
                    if (!segments || !segments->is_array())
                        continue;
                    for (std::size_t j = 0; j < segments->size(); ++j) {
                        const auto& segment = segments->at(j);
                        if (str(&segment, "type") == "call-scene")
                            validate_bindings(segment, "/data/blocks/" + std::to_string(i) +
                                                           "/segments/" + std::to_string(j));
                    }
                }
        } else if (family == "scenes") {
            const auto* events = field(data, "events");
            const auto this_id = str(&record, "id");
            std::map<std::string, Json> referenced_scenes;
            const auto scene = [&](const std::string& id) -> const Json* {
                if (id == this_id)
                    return &record;
                if (const auto found = referenced_scenes.find(id); found != referenced_scenes.end())
                    return &found->second;
                const auto source = resolve("scenes", id);
                if (!source)
                    return nullptr;
                return &referenced_scenes.emplace(id, Json::parse(*source)).first->second;
            };
            const auto detached_safe = [&](auto&& self, const std::string& id,
                                           std::set<std::string>& visiting) -> bool {
                const auto* candidate = scene(id);
                if (!candidate)
                    return false;
                if (!visiting.insert(id).second)
                    return true;
                const auto* candidate_data = field(candidate, "data");
                const auto* candidate_events = field(candidate_data, "events");
                bool safe = true;
                if (candidate_events && candidate_events->is_array())
                    for (const auto& step : candidate_events->array_range()) {
                        const auto type = str(&step, "type");
                        if (type == "choice" || type == "call-dialogue" ||
                            type == "call-interaction" || type == "directed-room-change" ||
                            type == "navigation-attempt" ||
                            (type == "show-text" && str(&step, "wait") == "input") ||
                            (type == "run-lua" && field(&step, "mayYield") &&
                             step.at("mayYield") == true) ||
                            (type == "wait" && (str(&step, "waitKind") == "input" ||
                                                str(&step, "waitKind") == "operation" ||
                                                str(&step, "waitKind") == "audio" ||
                                                str(&step, "waitKind") == "layout-signal" ||
                                                str(&step, "waitKind") == "composition-signal"))) {
                            safe = false;
                            break;
                        }
                        if (type == "wait" && str(&step, "waitKind") == "playback") {
                            safe = false;
                            break;
                        }
                        if ((type == "stage-playback" || type == "video-playback") &&
                            field(&step, "wait") && !field(&step, "wait")->is_null()) {
                            safe = false;
                            break;
                        }
                        static const std::set<std::string> presentation{
                            "set-background",   "actor-cue",  "set-layout", "material-parameter",
                            "transition-group", "play-video", "audio-cue"};
                        if (presentation.contains(type) &&
                            ((field(&step, "waitForCompletion") &&
                              step.at("waitForCompletion") == true) ||
                             (type == "play-video" && !field(&step, "waitForCompletion")))) {
                            safe = false;
                            break;
                        }
                        if (((type == "stage-motion" && str(&step, "mode") == "once") ||
                             type == "set-composition-inputs" || type == "set-stage-transform" ||
                             type == "set-camera-lens" || type == "set-stage-camera") &&
                            field(&step, "await") && step.at("await") == true) {
                            safe = false;
                            break;
                        }
                        if ((type == "call-scene" || type == "start-detached-scene") &&
                            !self(self, ref(field(&step, "scene")), visiting)) {
                            safe = false;
                            break;
                        }
                    }
                const auto* terminal = field(candidate_data, "terminal");
                const auto kind = str(terminal, "kind");
                if (safe)
                    safe =
                        kind == "return" || (kind == "continue-scene" &&
                                             self(self, ref(field(terminal, "scene")), visiting));
                visiting.erase(id);
                return safe;
            };
            if (events && events->is_array())
                for (std::size_t i = 0; i < events->size(); ++i) {
                    const auto& event = events->at(i);
                    if (str(&event, "type") == "audio-cue" &&
                        ((!ref(field(&event, "speaker")).empty() ||
                          (field(&event, "speechSync") && event.at("speechSync") == false)) &&
                         (str(&event, "purpose") != "voice" ||
                          (str(&event, "action") != "play" && str(&event, "action") != "fade-in"))))
                        issue(result, "/data/events/" + std::to_string(i) + "/speaker",
                              "scene.audio.invalid_speech_options",
                              "Speech options require Voice playback.");
                    if (str(&event, "type") == "play-video") {
                        const auto event_path = "/data/events/" + std::to_string(i);
                        const auto video_id = ref(field(&event, "video"));
                        const auto source = resolve("assets", video_id);
                        if (source) {
                            const auto parsed = Json::parse(*source);
                            if (str(field(&parsed, "data"), "kind") != "video")
                                issue(result, event_path + "/video",
                                      "scene.play-video.invalid-asset-kind",
                                      "Play Video requires a Video Asset.");
                        }
                        const auto audio_source =
                            field(&event, "audioSource") ? str(&event, "audioSource") : "embedded";
                        if (audio_source != "embedded" && audio_source != "external") {
                            issue(result, event_path + "/audioSource",
                                  "scene.play-video.invalid-audio-source",
                                  "Cinematic audio source must be 'embedded' or 'external'.");
                        }
                        const auto* audio_asset_field = field(&event, "audioAsset");
                        const bool has_audio_asset =
                            audio_asset_field && !audio_asset_field->is_null();
                        if (audio_source == "external") {
                            if (!has_audio_asset) {
                                issue(result, event_path + "/audioAsset",
                                      "scene.play-video.missing-audio-asset",
                                      "External cinematic audio requires an Audio Asset.");
                            } else {
                                const auto audio_id = ref(audio_asset_field);
                                const auto audio_source_json = resolve("assets", audio_id);
                                if (!audio_source_json) {
                                    issue(result, event_path + "/audioAsset/$ref",
                                          "scene.play-video.missing-audio-asset",
                                          "Missing audio asset '" + audio_id + "'.");
                                } else {
                                    const auto parsed = Json::parse(*audio_source_json);
                                    if (str(field(&parsed, "data"), "kind") != "audio")
                                        issue(result, event_path + "/audioAsset",
                                              "scene.play-video.invalid-audio-asset-kind",
                                              "External cinematic audio requires an Audio Asset.");
                                }
                            }
                        } else if (has_audio_asset) {
                            issue(result, event_path + "/audioAsset",
                                  "scene.play-video.unexpected-audio-asset",
                                  "Embedded cinematic audio cannot configure an external Audio "
                                  "Asset.");
                        }
                        if (const auto* volume = field(&event, "volume")) {
                            if (!volume->is_number() || !std::isfinite(volume->as<double>()) ||
                                volume->as<double>() < 0.0 || volume->as<double>() > 1.0)
                                issue(result, event_path + "/volume",
                                      "scene.play-video.invalid-volume",
                                      "Cinematic volume must be between 0 and 1.");
                        }
                        if (const auto* mix = field(&event, "backgroundAudioMix")) {
                            const auto mix_name = mix->is_string() ? mix->as<std::string>() : "";
                            if (mix_name != "pause" && mix_name != "duck" && mix_name != "continue")
                                issue(result, event_path + "/backgroundAudioMix",
                                      "scene.play-video.invalid-background-audio-mix",
                                      "Background audio mix must be 'pause', 'duck', or "
                                      "'continue'.");
                        }
                        if (const auto* bg = field(&event, "background"); bg && !bg->is_null()) {
                            bool valid_hex = false;
                            if (bg->is_string()) {
                                const std::string text = bg->as<std::string>();
                                valid_hex =
                                    (text.size() == 7 || text.size() == 9) && text.front() == '#' &&
                                    std::all_of(text.begin() + 1, text.end(), [](unsigned char ch) {
                                        return (ch >= '0' && ch <= '9') ||
                                               (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
                                    });
                            }
                            if (!valid_hex)
                                issue(result, event_path + "/background",
                                      "scene.play-video.invalid-background",
                                      "Play Video background must be #RRGGBB, #RRGGBBAA, or null.");
                        }
                        if (const auto* rect = field(&event, "targetRect");
                            rect && !rect->is_null()) {
                            const auto num = [&](const char* key) -> std::optional<double> {
                                const auto* item = field(rect, key);
                                if (!item || !item->is_number())
                                    return std::nullopt;
                                const double value = item->as<double>();
                                return std::isfinite(value) ? std::optional<double>{value}
                                                            : std::nullopt;
                            };
                            const auto x = num("x");
                            const auto y = num("y");
                            const auto w = num("width");
                            const auto h = num("height");
                            if (!x || !y || !w || !h || *x < 0.0 || *y < 0.0 || *w <= 0.0 ||
                                *h <= 0.0 || *x + *w > 1.0 || *y + *h > 1.0)
                                issue(result, event_path + "/targetRect",
                                      "scene.play-video.invalid-target-rect",
                                      "Play Video targetRect must fit within normalized [0, 1] "
                                      "screen bounds.");
                        }
                    }
                    if (str(&event, "type") == "video-playback") {
                        const auto event_path = "/data/events/" + std::to_string(i);
                        const auto target_id = str(&event, "eventId");
                        const Json* target_event = nullptr;
                        for (std::size_t prev = 0; prev < i; ++prev) {
                            const auto& candidate = events->at(prev);
                            if (str(&candidate, "id") == target_id &&
                                str(&candidate, "type") != "comment" &&
                                (!field(&candidate, "enabled") ||
                                 candidate.at("enabled") == true)) {
                                target_event = &candidate;
                                break;
                            }
                        }
                        if (!target_event) {
                            issue(result, event_path + "/eventId",
                                  "scene.video-playback.invalid-target",
                                  "Video playback control must name an earlier enabled Play Video "
                                  "Event.");
                        } else if (str(target_event, "type") != "play-video") {
                            issue(result, event_path + "/eventId",
                                  "scene.video-playback.invalid-target",
                                  "Video playback control must name a Play Video Event.");
                        }
                        const auto* cmd = field(&event, "command");
                        const auto* wait = field(&event, "wait");
                        if (cmd && wait && !wait->is_null()) {
                            const auto action = str(cmd, "action");
                            const auto wait_kind = str(wait, "kind");
                            if (action == "stop" || action == "pause" || action == "cancel-waits") {
                                issue(result, event_path + "/wait",
                                      "scene.video-playback.invalid-wait",
                                      "Video playback wait cannot be combined with stop, pause, "
                                      "or cancel-waits.");
                            } else if (action == "set-loop") {
                                const auto* loop_field = field(cmd, "loop");
                                const bool loop = loop_field && *loop_field == true;
                                if (loop && wait_kind == "completion")
                                    issue(result, event_path + "/wait",
                                          "scene.video-playback.invalid-wait",
                                          "Wait for Completion is invalid when enabling loop.");
                                else if (!loop && wait_kind == "loop")
                                    issue(result, event_path + "/wait",
                                          "scene.video-playback.invalid-wait",
                                          "Wait for Loop is invalid when disabling loop.");
                            }
                        }
                    }
                    if (str(&event, "type") == "call-scene" ||
                        str(&event, "type") == "start-detached-scene")
                        validate_bindings(event, "/data/events/" + std::to_string(i));
                    if (str(&event, "type") == "start-detached-scene") {
                        std::set<std::string> visiting;
                        const auto target_id = ref(field(&event, "scene"));
                        if (!detached_safe(detached_safe, target_id, visiting))
                            issue(result, "/data/events/" + std::to_string(i) + "/scene",
                                  "scene.detached.unsafe",
                                  "Detached Scene '" + target_id +
                                      "' contains foreground-only or exclusive player-input work.");
                    }
                }
            const auto* terminal = field(data, "terminal");
            if (str(terminal, "kind") == "continue-scene")
                validate_bindings(*terminal, "/data/terminal");
            std::set<std::string> visiting;
            std::set<std::string> visited;
            const auto cyclic = [&](auto&& self, const std::string& id) -> bool {
                if (visiting.contains(id))
                    return true;
                if (visited.contains(id))
                    return false;
                const auto* candidate = scene(id);
                if (!candidate)
                    return false;
                visiting.insert(id);
                const auto* candidate_data = field(candidate, "data");
                const auto* candidate_events = field(candidate_data, "events");
                bool dynamic = false;
                if (candidate_events && candidate_events->is_array())
                    for (const auto& step : candidate_events->array_range())
                        dynamic |= str(&step, "type") == "choice" ||
                                   str(&step, "type") == "conditional-branch";
                if (!dynamic && candidate_events && candidate_events->is_array())
                    for (const auto& step : candidate_events->array_range())
                        if (str(&step, "type") == "call-scene" && field(&step, "enabled") &&
                            step.at("enabled") == true && !field(&step, "condition") &&
                            self(self, ref(field(&step, "scene"))))
                            return true;
                const auto* candidate_terminal = field(candidate_data, "terminal");
                if (str(candidate_terminal, "kind") == "continue-scene" &&
                    self(self, ref(field(candidate_terminal, "scene"))))
                    return true;
                visiting.erase(id);
                visited.insert(id);
                return false;
            };
            if (cyclic(cyclic, this_id))
                issue(result, "/data/terminal", "scene.unconditional-cycle",
                      "Scene participates in a statically unconditional call/continue cycle.");
        }
    } catch (const std::exception& e) {
        issue(result, "/data", "flow.reference-failure", e.what());
    }
    return result;
}

} // namespace noveltea::authoring
