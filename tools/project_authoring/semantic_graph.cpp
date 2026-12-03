#include "room_session.hpp"
#include "semantic_graph_dependencies.hpp"

#include "source_authority.hpp"
#include "yaml_codec.hpp"

#include <jsoncons/json.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::authoring {
namespace {
using Json = jsoncons::ojson;

constexpr std::array<std::string_view, 18> collections = {
    "assets",     "animations", "variables",     "materials", "layouts",      "archetypes",
    "characters", "rooms",      "interactables", "verbs",     "interactions", "dialogues",
    "scenes",     "maps",       "scripts",       "tests",     "stages",       "compositions"};

bool collection_known(std::string_view family)
{
    return std::find(collections.begin(), collections.end(), family) != collections.end();
}

std::string escape_pointer(std::string_view segment)
{
    std::string out;
    for (char c : segment) {
        if (c == '~')
            out += "~0";
        else if (c == '/')
            out += "~1";
        else
            out += c;
    }
    return out;
}

std::string member_string(const Json& value, std::string_view key)
{
    const auto name = std::string(key);
    return value.is_object() && value.contains(name) && value.at(name).is_string()
               ? value.at(name).as<std::string>()
               : std::string{};
}

Json record_key(std::string_view family, std::string_view id)
{
    Json key = Json::object();
    key["kind"] = "record";
    key["collection"] = std::string(family);
    key["id"] = std::string(id);
    return key;
}

Json nested_key(std::string_view family, std::string_view owner, std::string_view kind,
                std::string_view id)
{
    Json key = Json::object();
    key["kind"] = "nested";
    key["ownerCollection"] = std::string(family);
    key["ownerId"] = std::string(owner);
    key["family"] = std::string(kind);
    key["id"] = std::string(id);
    return key;
}

Json trait_key(std::string_view id)
{
    Json key = Json::object();
    key["kind"] = "trait-definition";
    key["id"] = std::string(id);
    return key;
}

Json project_key(std::string_view path)
{
    Json key = Json::object();
    key["kind"] = "project-field";
    key["path"] = std::string(path);
    return key;
}

template<typename Key> void sort_json_array(Json& values, Key key)
{
    std::vector<Json> sorted;
    sorted.reserve(values.size());
    for (const auto& value : values.array_range())
        sorted.push_back(value);
    std::stable_sort(sorted.begin(), sorted.end(), [&](const Json& a, const Json& b) {
        const auto left = key(a), right = key(b);
        return left != right ? left < right : a.to_string() < b.to_string();
    });
    values = Json::array();
    for (auto& value : sorted)
        values.push_back(std::move(value));
}

Json localization_key(std::string_view locale, std::string_view id)
{
    Json key = Json::object();
    key["kind"] = "localization-message";
    key["locale"] = std::string(locale);
    key["messageId"] = std::string(id);
    return key;
}

std::string reference_role(std::string_view path, std::string_view target_collection)
{
    const auto has = [&](std::string_view segment) { return path.find(segment) != path.npos; };
    if (path.starts_with("/tests/"))
        return path.ends_with("/runInteraction/verb/$ref") ? "test-verb-bindings" : "test-identity";
    if (path.ends_with("/data/base/material/$ref"))
        return "material-base";
    if (has("/data/background/asset/$ref"))
        return "room-background";
    if (has("/data/background/material/$ref"))
        return "room-background-material";
    if (has("/data/cast/") && path.ends_with("/character/$ref"))
        return "room-cast-character";
    if (has("/data/overlays/") && path.ends_with("/layout/$ref"))
        return "room-overlay-layout";
    if (has("/data/placements/") && path.ends_with("/layout/$ref"))
        return "room-placement-layout";
    if (has("/data/props/") && path.ends_with("/asset/$ref"))
        return "room-prop-asset";
    if (has("/data/props/") && path.ends_with("/material/$ref"))
        return "room-prop-material";
    if (has("/data/environments/") && path.ends_with("/asset/$ref"))
        return "room-environment-asset";
    if (has("/data/environments/") && path.ends_with("/material/$ref"))
        return "room-environment-material";
    if (has("/data/compose/") && path.ends_with("/script/$ref"))
        return "room-compose-script";
    if (has("/data/scriptHooks/") && path.ends_with("/module/$ref"))
        return "room-script-hook";
    if (has("/data/exits/") && path.ends_with("/target/$ref"))
        return "room-exit-target";
    if (has("/data/profiles/") && path.ends_with("/visual/image/$ref"))
        return "character-pose-visual";
    if (has("/data/profiles/") && path.ends_with("/visual/animation/$ref"))
        return "character-pose-visual";
    if (has("/data/expressions/") && has("/visual/") && path.ends_with("/$ref"))
        return "character-expression-visual";
    if (has("/data/presentation/visual/") && path.ends_with("/$ref"))
        return "interactable-visual";
    if (has("/data/presentation/material/$ref"))
        return "interactable-material";
    if (has("/data/textures/") && path.ends_with("/source/$ref"))
        return "material-texture";
    if (has("/layouts/") && has("/data/rml/sourceAsset/$ref"))
        return "layout-rml-source";
    if (has("/layouts/") && has("/data/rcss/sourceAsset/$ref"))
        return "layout-rcss-source";
    if (has("/layouts/") && has("/data/dependencies/images/"))
        return "layout-image";
    if (has("/layouts/") && has("/data/dependencies/fonts/"))
        return "layout-font";
    if (has("/layouts/") && has("/data/dependencies/templates/"))
        return "layout-template";
    if (has("/layouts/") && has("/data/dependencies/stylesheets/"))
        return "layout-stylesheet";
    if (has("/layouts/") && has("/data/dependencies/materials/"))
        return "layout-material";
    if (has("/settings/ui/systemLayouts/") || has("/settings/inventory/defaultLayout/"))
        return "system-layout";
    if (has("/settings/text/defaultFont/"))
        return "default-font";
    if (has("/settings/text/fontStack/") || has("/localization/locales/") && has("/fontStack/"))
        return "font-stack";
    if (target_collection == "variables")
        return "variable-ref";
    return "explicit-ref";
}

std::vector<std::string> impact_paths(std::string_view role, std::string_view target)
{
    static const std::set<std::string_view> assets = {"room-background",
                                                      "room-prop-asset",
                                                      "room-environment-asset",
                                                      "character-pose-visual",
                                                      "character-expression-visual",
                                                      "interactable-visual",
                                                      "material-texture",
                                                      "layout-rml-source",
                                                      "layout-rcss-source",
                                                      "layout-image",
                                                      "layout-font",
                                                      "layout-stylesheet",
                                                      "layout-template",
                                                      "default-font",
                                                      "font-stack"};
    if (assets.contains(role)) {
        std::vector<std::string> fields;
        for (const char* part : {"/data/source/path", "/data/contentHash", "/data/kind",
                                 "/data/extension", "/data/sampling", "/data/imageMetadata"})
            fields.push_back(std::string(target) + part);
        // Hotspot validation follows an Interactable Animation's selected
        // raster motion and its default motion, not just the Asset kind.
        if (role == "interactable-visual") {
            fields.push_back(std::string(target) + "/data/motions");
            fields.push_back(std::string(target) + "/data/defaultMotionId");
        }
        return fields;
    }
    if (role == "condition-variable" || role == "variable-ref")
        return {std::string(target) + "/data/type", std::string(target) + "/data/defaultValue",
                std::string(target) + "/data/enumValues"};
    if (role == "animation-frame" || role == "animation-video")
        return {std::string(target) + "/data/kind"};
    // Identity-only checks consume the existence of an admitted record, not
    // its content or label. The synthetic pointer is intentionally never a
    // normalized record field; a whole-owner change on removal/restoration
    // still overlaps it.
    if (role == "test-identity" || role == "room-exit-target")
        return {std::string(target) + "/@identity"};
    if (role == "test-feature")
        return {std::string(target) + "/data/features"};
    if (role == "test-verb-bindings")
        return {std::string(target) + "/data/bindingOrder"};
    if (role == "flow-call-scene")
        return {std::string(target) + "/data/inputs", std::string(target) + "/data/events",
                std::string(target) + "/data/terminal"};
    if (role == "interaction-verb")
        return {std::string(target) + "/data/slots", std::string(target) + "/data/offers",
                std::string(target) + "/data/defaultProgram"};
    if (role == "room-cast-character")
        return {std::string(target) + "/data/defaults", std::string(target) + "/data/profiles",
                std::string(target) + "/data/expressions",
                std::string(target) + "/data/appearances", std::string(target) + "/data/idles"};
    if (role == "room-compose-script" || role == "room-script-hook")
        return {std::string(target) + "/data/source"};
    if (role == "system-layout" || role == "room-overlay-layout" || role == "room-placement-layout")
        return {std::string(target) + "/data/rml", std::string(target) + "/data/rcss",
                std::string(target) + "/data/lua", std::string(target) + "/data/dependencies",
                std::string(target) + "/data/target"};
    if (role.ends_with("-material") || role == "material-base" || role == "layout-material")
        return {std::string(target) + "/data"};
    return {std::string(target)};
}

struct Builder {
    Json nodes = Json::array();
    Json edges = Json::array();
    Json diagnostics = Json::array();
    std::set<std::string> node_keys;
    std::set<std::string> edge_ids;
    std::map<std::string, std::vector<Json>> identities;

    void node(const Json& key, std::string_view path, std::string_view label)
    {
        const auto identity = key.to_string();
        if (!node_keys.insert(identity).second)
            return;
        Json item = Json::object();
        item["key"] = key;
        item["keyText"] = identity;
        item["owningPath"] = std::string(path);
        item["label"] = std::string(label);
        nodes.push_back(std::move(item));
        if (key.at("kind") == "record")
            identities[member_string(key, "id")].push_back(key);
    }

    void diagnostic(std::string_view path, std::string_view code, std::string_view message,
                    std::string_view severity = "warning")
    {
        Json item = Json::object();
        item["severity"] = std::string(severity);
        item["code"] = std::string(code);
        item["path"] = std::string(path);
        item["message"] = std::string(message);
        diagnostics.push_back(std::move(item));
    }

    void edge(const Json& source, const Json& target, const std::string& path,
              const std::string& target_path, std::string_view role = "explicit-ref",
              std::string_view repair_kind = "blocked", std::string_view source_kind = {})
    {
        const auto selected_role = role == "explicit-ref"
                                       ? reference_role(path, member_string(target, "collection"))
                                       : std::string(role);
        const auto identity =
            source.to_string() + "|" + path + "|" + target.to_string() + "|" + selected_role;
        if (!edge_ids.insert(identity).second)
            return;
        Json item = Json::object();
        item["id"] = identity;
        item["source"] = source;
        item["target"] = target;
        item["sourcePath"] = path;
        item["targetPath"] = target_path;
        item["role"] = selected_role;
        item["facets"] = Json::array({"reference-integrity", "tooling-reference"});
        const bool source_edge = selected_role == "source-recognized-reference" ||
                                 selected_role == "lua-recognized-reference";
        if (source_edge) {
            // Physical resource and Lua lookup edges describe reference
            // management, packaging and preview/runtime impact, not a
            // semantic validation dependency on the target's implementation.
            item["facets"] = Json::array({"tooling-reference", "runtime-only"});
            if (source_kind == "script" || source_kind == "stylesheet" ||
                source_kind.starts_with("template") || source_kind == "lua-import") {
                item["facets"].push_back("resource");
                item["facets"].push_back("preview-ui");
            }
        }
        if (selected_role == "localization-text") {
            item["facets"] = Json::array({"tooling-reference", "preview-ui", "validation"});
        }
        if (selected_role == "room-background" || selected_role == "room-prop-asset" ||
            selected_role == "room-environment-asset" || selected_role == "material-texture" ||
            selected_role == "character-pose-visual" ||
            selected_role == "character-expression-visual" ||
            selected_role == "interactable-visual" || selected_role == "room-background-material" ||
            selected_role == "room-prop-material" || selected_role == "room-environment-material" ||
            selected_role == "material-base" || selected_role == "room-cast-character")
            item["facets"].push_back("preview-visual");
        if (selected_role == "system-layout" || selected_role == "room-overlay-layout" ||
            selected_role == "room-placement-layout" || selected_role.starts_with("layout-") ||
            selected_role == "default-font" || selected_role == "font-stack")
            item["facets"].push_back("preview-ui");
        if (selected_role == "room-background" || selected_role.starts_with("layout-") ||
            selected_role == "material-texture" || selected_role == "default-font" ||
            selected_role == "font-stack")
            item["facets"].push_back("resource");
        item["targetImpactPaths"] = Json::array();
        std::vector<std::string> consumed = impact_paths(selected_role, target_path);
        if (source_edge) {
            consumed = {target_path + "/@identity"};
            if (source_kind == "lua-import" || source_kind == "script" ||
                source_kind == "stylesheet" || source_kind.starts_with("template")) {
                const auto family = member_string(target, "collection");
                if (family == "assets")
                    consumed = impact_paths("layout-stylesheet", target_path);
                else if (family == "scripts")
                    consumed = {target_path + "/data/source"};
                else if (family == "layouts")
                    consumed = {target_path + "/data/rml", target_path + "/data/rcss",
                                target_path + "/data/dependencies"};
            }
        }
        for (const auto& field : consumed)
            item["targetImpactPaths"].push_back(field);
        item["repair"] = Json::object();
        // Only schema-proven nullable reference fields can be cleared. The
        // reference edge points at /$ref when the admitted value is a typed
        // reference object; the repair must replace its containing nullable
        // field rather than corrupting the inner reference identity.
        const bool nullable_reference =
            selected_role == "room-background" || selected_role == "room-background-material" ||
            selected_role == "room-prop-asset" || selected_role == "room-prop-material" ||
            selected_role == "room-environment-asset" || selected_role == "room-compose-script" ||
            selected_role == "system-layout";
        const auto repair_action = nullable_reference ? "set-null" : repair_kind;
        item["repair"]["kind"] = std::string(repair_action);
        if (repair_action == "blocked")
            item["repair"]["reason"] = "No proven native automatic repair for this reference.";
        else if (repair_action == "set-null" && path.ends_with("/$ref"))
            item["repair"]["path"] = path.substr(0, path.size() - 5);
        else
            item["repair"]["path"] = path;
        edges.push_back(std::move(item));
    }
};

// The Test validator interprets the discriminant and operator of each
// expectation before checking its scalar reference IDs. Mirror those typed
// positions here: scanning arbitrary strings (or all fields of inactive
// expectations) would create a competing dependency authority.
void test_expectation_edges(const Json& value, const std::string& path, const Json& owner,
                            Builder& graph)
{
    const auto type = member_string(value, "type");
    const auto op = member_string(value, "operator");
    const auto equality = op == "eq" || op == "ne";
    const auto field = [&](std::string_view key) -> const Json* {
        const auto name = std::string(key);
        return value.contains(name) && value.at(name).is_object() ? &value.at(name) : nullptr;
    };
    const auto add = [&](std::string_view family, std::string_view id,
                         std::string_view source_suffix) {
        if (id.empty() || !collection_known(family))
            return;
        const auto target = "/" + std::string(family) + "/" + escape_pointer(id);
        graph.edge(owner, record_key(family, id), path + std::string(source_suffix), target,
                   "test-identity");
    };
    if (type == "current-room" && equality) {
        if (const auto* data = field("currentRoom"))
            add("rooms", member_string(*data, "roomId"), "/currentRoom/roomId");
    } else if (type == "active-flow" && equality) {
        if (const auto* data = field("activeFlow"))
            add(member_string(*data, "kind") == "scene" ? "scenes" : "dialogues",
                member_string(*data, "flowId"), "/activeFlow/flowId");
    } else if (type == "location") {
        if (const auto* data = field("location")) {
            if (member_string(*data, "entityKind") == "character")
                add("characters", member_string(*data, "entityId"), "/location/entityId");
            if (member_string(*data, "locationKind") == "room")
                add("rooms", member_string(*data, "roomId"), "/location/roomId");
        }
    } else if (type == "trait") {
        if (const auto* data = field("trait")) {
            const auto kind = member_string(*data, "ownerKind");
            if (kind == "room" || kind == "character")
                add(kind == "room" ? "rooms" : "characters", member_string(*data, "ownerId"),
                    "/trait/ownerId");
        }
    } else if (type == "entity-state") {
        if (const auto* data = field("entityState"))
            if (member_string(*data, "entityKind") == "character")
                add("characters", member_string(*data, "entityId"), "/entityState/entityId");
    } else if (type == "layout") {
        if (const auto* data = field("layout"))
            add("layouts", member_string(*data, "layoutId"), "/layout/layoutId");
    } else if (type == "property") {
        if (const auto* data = field("property")) {
            const auto scope = member_string(*data, "scope");
            if (scope == "global")
                add("variables", member_string(*data, "propertyId"), "/property/propertyId");
            else if (scope == "room" || scope == "character")
                add(scope == "room" ? "rooms" : "characters", member_string(*data, "ownerId"),
                    "/property/ownerId");
        }
    }
    // Other Test expectation identities live in Project-owned
    // interactableInstances/traits and are covered by manifest/Trait-wide
    // invalidation, not by fictitious record nodes.
}

void walk(const Json& value, const std::string& path, const Json& owner, Builder& graph)
{
    if (value.is_array()) {
        for (std::size_t i = 0; i < value.size(); ++i)
            walk(value[i], path + "/" + std::to_string(i), owner, graph);
        return;
    }
    if (value.is_string()) {
        // Current authored YAML retains several schema-typed references as
        // scalar IDs. Never infer an edge from the literal value alone: both
        // its owning collection and its recognized field path are required.
        const auto family = member_string(owner, "collection").empty()
                                ? member_string(owner, "ownerCollection")
                                : member_string(owner, "collection");
        const auto id = value.as<std::string>();
        if (id.empty())
            return;
        const auto has = [&](std::string_view part) { return path.find(part) != path.npos; };
        std::string target_family, role;
        if (family == "rooms" && path.ends_with("/data/background/asset")) {
            target_family = "assets";
            role = "room-background";
        } else if (family == "rooms" && path.ends_with("/data/background/material")) {
            target_family = "materials";
            role = "room-background-material";
        } else if (family == "rooms" && has("/data/props/") && path.ends_with("/asset")) {
            target_family = "assets";
            role = "room-prop-asset";
        } else if (family == "rooms" && has("/data/props/") && path.ends_with("/material")) {
            target_family = "materials";
            role = "room-prop-material";
        } else if (family == "rooms" && has("/data/environments/") && path.ends_with("/asset")) {
            target_family = "assets";
            role = "room-environment-asset";
        } else if (family == "rooms" && has("/data/environments/") && path.ends_with("/material")) {
            target_family = "materials";
            role = "room-environment-material";
        } else if (family == "maps" && has("/data/locations/") && path.ends_with("/room")) {
            target_family = "rooms";
        } else if ((family == "dialogues" || family == "scenes") && has("/data/") &&
                   path.ends_with("/asset")) {
            target_family = "assets";
        } else if ((family == "dialogues" || family == "scenes") && has("/data/") &&
                   path.ends_with("/scene")) {
            target_family = "scenes";
            role = "flow-call-scene";
        } else if ((family == "dialogues" || family == "scenes") && has("/data/") &&
                   path.ends_with("/dialogue")) {
            target_family = "dialogues";
        } else if ((family == "dialogues" || family == "scenes") && has("/data/") &&
                   path.ends_with("/room")) {
            target_family = "rooms";
        } else if (family == "interactions" && has("/data/rules/") && path.ends_with("/verb")) {
            target_family = "verbs";
            role = "interaction-verb";
        } else if ((family == "dialogues" || family == "scenes" || family == "interactions") &&
                   has("/data/") && path.ends_with("/character")) {
            target_family = "characters";
        } else if (family == "interactions" && has("/data/") && path.ends_with("/layout")) {
            target_family = "layouts";
        } else if (family == "interactions" && has("/data/") && path.ends_with("/room")) {
            target_family = "rooms";
        } else if ((family == "rooms" || family == "characters" || family == "interactables") &&
                   path.ends_with("/archetype")) {
            target_family = "archetypes";
        } else if (family == "archetypes" && path.ends_with("/data/base")) {
            target_family = "archetypes";
        } else if (family == "animations" && has("/data/motions/") && has("/frames/") &&
                   path.ends_with("/image")) {
            target_family = "assets";
            role = "animation-frame";
        } else if (family == "animations" && has("/data/motions/") && path.ends_with("/video")) {
            target_family = "assets";
            role = "animation-video";
        }
        if (!target_family.empty())
            graph.edge(owner, record_key(target_family, id), path,
                       "/" + target_family + "/" + escape_pointer(id),
                       role.empty() ? "explicit-ref" : role);
        return;
    }
    if (!value.is_object())
        return;
    if (member_string(owner, "collection") == "tests" && value.contains("type") &&
        (path.find("/data/steps/") != std::string::npos &&
             path.find("/expectations/") != std::string::npos ||
         path.find("/data/finalExpectations/") != std::string::npos))
        test_expectation_edges(value, path, owner, graph);
    // Both Test and Interaction validators read a feature's existence from
    // the normalized Room data, in addition to the typed Room $ref.
    if ((member_string(owner, "collection") == "tests" ||
         member_string(owner, "collection") == "verbs" ||
         member_string(owner, "collection") == "interactions") &&
        member_string(value, "ownerKind") == "room" && value.contains("featureId") &&
        value.contains("room") && value.at("room").is_object()) {
        const auto& room = value.at("room");
        if (room.contains("$ref") && room.at("$ref").is_object()) {
            const auto id = member_string(room.at("$ref"), "id");
            if (!id.empty())
                graph.edge(owner, record_key("rooms", id), path + "/featureId",
                           "/rooms/" + escape_pointer(id), "test-feature");
        }
    }
    if (value.contains("$ref") && value.at("$ref").is_object()) {
        const auto& ref = value.at("$ref");
        auto family = member_string(ref, "collection");
        if (family.empty())
            family = member_string(ref, "registry");
        const auto id = member_string(ref, "id");
        if (collection_known(family) && !id.empty()) {
            const auto target = record_key(family, id);
            const auto target_path = "/" + family + "/" + escape_pointer(id);
            graph.edge(owner, target, path + "/$ref", target_path);
        }
    }
    if (value.contains("$var") && value.at("$var").is_string()) {
        const auto id = value.at("$var").as<std::string>();
        if (!id.empty())
            graph.edge(owner, record_key("variables", id), path + "/$var",
                       "/variables/" + escape_pointer(id), "variable-ref");
    }
    if (value.contains("room") && value.contains("placement") && value.at("room").is_string() &&
        value.at("placement").is_string()) {
        const auto room = value.at("room").as<std::string>();
        const auto placement = value.at("placement").as<std::string>();
        graph.edge(owner, nested_key("rooms", room, "room-placement", placement), path,
                   "/rooms/" + escape_pointer(room) + "/data/placements");
    }
    if (value.contains("room") && value.contains("exit") && value.at("room").is_string() &&
        value.at("exit").is_string()) {
        const auto room = value.at("room").as<std::string>();
        const auto exit = value.at("exit").as<std::string>();
        graph.edge(owner, nested_key("rooms", room, "room-exit", exit), path,
                   "/rooms/" + escape_pointer(room) + "/data/exits");
    }
    // Flow discriminants are authoritative only in explicitly typed target
    // positions. An arbitrary {kind,id} object is not a reference.
    if ((path.ends_with("/target") || path.ends_with("/next") || path.ends_with("/entrypoint") ||
         path.ends_with("/continuation") || path.ends_with("/completion")) &&
        value.contains("kind")) {
        const auto kind = member_string(value, "kind");
        const auto id = member_string(value, "id");
        const auto family = kind == "room"       ? "rooms"
                            : kind == "scene"    ? "scenes"
                            : kind == "dialogue" ? "dialogues"
                                                 : "";
        if (*family && !id.empty())
            graph.edge(owner, record_key(family, id), path,
                       "/" + std::string(family) + "/" + escape_pointer(id), "flow-target");
    }
    for (const auto& member : value.object_range()) {
        // A nested element is represented by its own semantic owner. Do not
        // also attach its same outgoing references to the enclosing Room:
        // that would double Find Usages and deletion counts.
        const auto collection = member_string(owner, "collection");
        const bool direct_nested =
            owner.at("kind") == "record" &&
            (collection == "rooms" || collection == "interactables") &&
            path == "/" + collection + "/" + escape_pointer(member_string(owner, "id")) + "/data" &&
            (member.key() == "placements" || member.key() == "exits" ||
             member.key() == "hotspots" || member.key() == "features");
        if (direct_nested) {
            const auto& entries = member.value();
            const auto all_have_identity = [&]() {
                if (entries.is_array()) {
                    for (const auto& item : entries.array_range())
                        if (member_string(item, "id").empty())
                            return false;
                    return true;
                }
                if (entries.is_object()) {
                    for (const auto& item : entries.object_range())
                        if (member_string(item.value(), "id").empty())
                            return false;
                    return true;
                }
                return false;
            }();
            if (all_have_identity)
                continue;
        }
        walk(member.value(), path + "/" + escape_pointer(member.key()), owner, graph);
    }
}

void collect_nested(const Json& record, std::string_view family, std::string_view id,
                    Builder& graph)
{
    if (!record.is_object() || !record.contains("data") || !record.at("data").is_object())
        return;
    const auto& data = record.at("data");
    const auto base = "/" + std::string(family) + "/" + escape_pointer(id) + "/data";
    const std::array<std::pair<std::string_view, std::string_view>, 4> groups = {
        {{"placements", "room-placement"},
         {"exits", "room-exit"},
         {"features", family == "rooms" ? "room-feature" : "interactable-feature"},
         {"hotspots", family == "rooms" ? "room-hotspot" : "interactable-hotspot"}}};
    for (const auto& [property, kind] : groups) {
        if (!data.contains(std::string(property)))
            continue;
        const auto& values = data.at(std::string(property));
        const auto add = [&](const Json& value, const std::string& path) {
            const auto nested_id = member_string(value, "id");
            if (nested_id.empty())
                return;
            const auto key = nested_key(family, id, kind, nested_id);
            graph.node(key, path,
                       member_string(value, "label").empty() ? nested_id
                                                             : member_string(value, "label"));
            walk(value, path, key, graph);
        };
        if (values.is_array()) {
            for (std::size_t i = 0; i < values.size(); ++i)
                add(values[i], base + "/" + std::string(property) + "/" + std::to_string(i));
        } else if (values.is_object()) {
            for (const auto& entry : values.object_range())
                add(entry.value(),
                    base + "/" + std::string(property) + "/" + escape_pointer(entry.key()));
        }
    }
}

std::string read_contained_source(const std::filesystem::path& root, const std::string& relative)
{
    const auto candidate = root / relative;
    const auto inside = std::filesystem::weakly_canonical(candidate).lexically_relative(
        std::filesystem::weakly_canonical(root));
    if (inside.empty() || *inside.begin() == ".." || std::filesystem::is_symlink(candidate) ||
        !std::filesystem::is_regular_file(candidate))
        throw std::runtime_error("Untrusted native graph text source: " + relative);
    const auto size = std::filesystem::file_size(candidate);
    const auto timestamp = std::filesystem::last_write_time(candidate);
    std::ifstream input(candidate, std::ios::binary);
    if (!input)
        throw std::runtime_error("Cannot read native graph source: " + relative);
    std::string bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    if (input.bad() || bytes.size() != size || std::filesystem::file_size(candidate) != size ||
        std::filesystem::last_write_time(candidate) != timestamp)
        throw std::runtime_error("Native graph text source changed during read: " + relative);
    return bytes;
}
} // namespace

std::vector<SemanticGraphDependency>
semantic_graph_record_dependencies(std::string_view owner, std::string_view normalized_json)
{
    std::vector<SemanticGraphDependency> dependencies;
    const auto slash = owner.find('/');
    if (slash == owner.npos || normalized_json.empty())
        return dependencies;
    const auto family = owner.substr(0, slash);
    const auto id = owner.substr(slash + 1);
    if (!collection_known(family))
        return dependencies;
    const auto record = Json::parse(normalized_json);
    Builder graph;
    const auto key = record_key(family, id);
    walk(record, "/" + std::string(owner), key, graph);
    if (family == "rooms" || family == "interactables")
        collect_nested(record, family, id, graph);
    for (const auto& edge : graph.edges.array_range()) {
        const auto& target = edge.at("target");
        const auto kind = member_string(target, "kind");
        std::string target_owner;
        if (kind == "record")
            target_owner = member_string(target, "collection") + "/" + member_string(target, "id");
        else if (kind == "nested")
            target_owner =
                member_string(target, "ownerCollection") + "/" + member_string(target, "ownerId");
        if (target_owner.empty())
            continue;
        SemanticGraphDependency dependency;
        dependency.target_owner = std::move(target_owner);
        if (kind == "nested")
            dependency.target_impact_paths.push_back(edge.at("targetPath").as<std::string>());
        else
            for (const auto& path : edge.at("targetImpactPaths").array_range())
                dependency.target_impact_paths.push_back(path.as<std::string>());
        // The public graph describes preview impact as well. Validation of a
        // typed reference never consumes another record's display metadata;
        // an unqualified graph root therefore means its semantic data and
        // inherited configuration, not its label or description.
        if (kind == "record" &&
            dependency.target_impact_paths ==
                std::vector<std::string>{edge.at("targetPath").as<std::string>()}) {
            const auto& root = dependency.target_impact_paths.front();
            dependency.target_impact_paths = {root + "/data", root + "/traits",
                                              root + "/archetype"};
        }
        dependencies.push_back(std::move(dependency));
    }
    return dependencies;
}

namespace {
struct RecordGraphContribution {
    std::string input;
    bool valid = false;
    Json record;
    Builder graph;
    std::map<std::string, std::string> text_inputs;
};

RecordGraphContribution record_contribution(const std::string& owner,
                                            const RoomSessionSnapshot& state)
{
    RecordGraphContribution result;
    result.valid = state.valid && !state.normalized_json.empty();
    result.input = result.valid ? state.normalized_json : state.source_json;
    try {
        result.record = Json::parse(result.input);
    } catch (...) {
        result.graph.diagnostic("/" + owner, "native.graph.invalid_owner",
                                "Native record cannot be structurally read.", "error");
        return result;
    }
    if (!result.record.is_object())
        return result;
    const auto separator = owner.find('/');
    const auto family = owner.substr(0, separator);
    const auto id = owner.substr(separator + 1);
    const auto key = record_key(family, id);
    const auto path = "/" + family + "/" + escape_pointer(id);
    result.graph.node(key, "/" + owner, member_string(result.record, "label"));
    walk(result.record, path, key, result.graph);
    if (family == "rooms" || family == "interactables")
        collect_nested(result.record, family, id, result.graph);
    if (result.record.contains("traits") && result.record.at("traits").is_array()) {
        std::size_t index = 0;
        for (const auto& value : result.record.at("traits").array_range()) {
            if (value.is_string()) {
                const auto trait = value.as<std::string>();
                result.graph.edge(key, trait_key(trait), path + "/traits/" + std::to_string(index),
                                  "/traits/" + escape_pointer(trait), "trait-attachment");
            }
            ++index;
        }
    }
    return result;
}

// Multiset differences preserve duplicate diagnostic/occurrence evidence.
Json array_delta(const Json& before, const Json& after)
{
    std::map<std::string, std::ptrdiff_t> counts;
    for (const auto& item : before.array_range())
        --counts[item.to_string()];
    for (const auto& item : after.array_range())
        ++counts[item.to_string()];
    Json result = Json::object();
    result["removed"] = Json::array();
    result["added"] = Json::array();
    for (const auto& [encoded, count] : counts) {
        if (count == 0)
            continue;
        auto& values = result[count < 0 ? "removed" : "added"];
        const auto item = Json::parse(encoded);
        for (std::ptrdiff_t i = 0; i < (count < 0 ? -count : count); ++i)
            values.push_back(item);
    }
    return result;
}

Json object_delta(const Json& before, const Json& after)
{
    Json result = Json::object();
    result["removed"] = Json::array();
    result["upserted"] = Json::object();
    for (const auto& item : before.object_range())
        if (!after.contains(item.key()))
            result["removed"].push_back(item.key());
    for (const auto& item : after.object_range())
        if (!before.contains(item.key()) || before.at(item.key()) != item.value())
            result["upserted"][item.key()] = item.value();
    return result;
}

std::string diagnostic_order(const Json& issue)
{
    return issue.at("path").as<std::string>() + "|" + issue.at("code").as<std::string>() + "|" +
           issue.at("message").as<std::string>();
}

Json missing_target_diagnostic(const Json& edge)
{
    Builder diagnostic;
    diagnostic.diagnostic(edge.at("sourcePath").as<std::string>(), "native.graph.missing_target",
                          "Referenced target is not present in the admitted Project.");
    return diagnostic.diagnostics[0];
}

Json empty_graph_delta()
{
    Json result = Json::object();
    for (const auto* name : {"nodes", "edges", "occurrences", "diagnostics"})
        result[name] = array_delta(Json::array(), Json::array());
    for (const auto* name : {"sourceRevisions", "textSourceRevisions", "sourceOwners"})
        result[name] = object_delta(Json::object(), Json::object());
    return result;
}

std::optional<Json> record_source_target(const RecordGraphContribution& contribution)
{
    const auto& record = contribution.record;
    if (record.is_object() && record.contains("data") && record.at("data").is_object() &&
        record.at("data").contains("source"))
        return record.at("data").at("source");
    return std::nullopt;
}
} // namespace

struct ProjectSession::ResidentSemanticGraph {
    bool valid = false;
    std::uint64_t revision = 0;
    std::uint64_t generation = 0;
    std::uint64_t source_generation = 0;
    std::uint64_t watch_epoch = 0;
    Json body;
    std::string encoded_body;
    std::string full_reply;
    std::optional<std::uint64_t> delta_base;
    std::string encoded_delta;
    std::map<std::string, std::string> supplemental_sources;
    std::map<std::string, RecordGraphContribution> records;
    struct LocalizationFragment {
        std::string identity;
        std::optional<Json> value;
        bool valid = false;
    };
    std::map<std::string, LocalizationFragment> localization_fragments;
    // Stable keyed assembly and reverse edges are retained independently of
    // the lazily serialized full response. A changed target need only revisit
    // the edges that name it.
    std::map<std::string, Json> nodes, edges;
    std::map<std::string, std::set<std::string>> incoming_edges;
    std::map<std::string, std::size_t> diagnostic_counts;
    std::set<std::string> incomplete;
    bool body_dirty = false;
    std::size_t full_body_size = 0;
    GraphProof proof;

    void initialize_indexes()
    {
        nodes.clear();
        edges.clear();
        incoming_edges.clear();
        diagnostic_counts.clear();
        incomplete.clear();
        for (const auto& node : body.at("nodes").array_range())
            nodes.emplace(node.at("keyText").as<std::string>(), node);
        for (const auto& edge : body.at("edges").array_range()) {
            const auto id = edge.at("id").as<std::string>();
            edges.emplace(id, edge);
            incoming_edges[edge.at("target").to_string()].insert(id);
        }
        for (const auto& item : body.at("diagnostics").array_range())
            ++diagnostic_counts[item.to_string()];
        for (const auto& owner : body.at("incompleteOwners").array_range())
            incomplete.insert(owner.as<std::string>());
        update_proof();
        body_dirty = false;
        full_body_size = encoded_body.size();
    }

    void update_proof()
    {
        proof.generation = generation;
        proof.complete = incomplete.empty();
        proof.incomplete_owners.assign(incomplete.begin(), incomplete.end());
    }

    void materialize_body()
    {
        if (!body_dirty)
            return;
        body["nodes"] = Json::array();
        body["edges"] = Json::array();
        body["diagnostics"] = Json::array();
        body["incompleteOwners"] = Json::array();
        body["complete"] = incomplete.empty();
        for (const auto& [_, node] : nodes)
            body["nodes"].push_back(node);
        for (const auto& [_, edge] : edges)
            body["edges"].push_back(edge);
        for (const auto& [encoded, count] : diagnostic_counts) {
            const auto item = Json::parse(encoded);
            for (std::size_t i = 0; i < count; ++i)
                body["diagnostics"].push_back(item);
        }
        for (const auto& owner : incomplete)
            body["incompleteOwners"].push_back(owner);
        sort_json_array(body["diagnostics"], diagnostic_order);
        encoded_body = body.to_string();
        full_body_size = encoded_body.size();
        body_dirty = false;
    }

    // Returns false before mutating anything if a contribution would collide
    // with evidence owned by another assembly layer.
    bool replace_records(std::map<std::string, RecordGraphContribution>& replacements)
    {
        auto delta = empty_graph_delta();
        const auto append = [&](const char* name, const Json& changes) {
            for (const auto* operation : {"removed", "added"})
                for (const auto& item : changes.at(operation).array_range())
                    delta[name][operation].push_back(item);
        };
        Json removed_diagnostics = Json::array(), added_diagnostics = Json::array();
        for (const auto& [owner, next] : replacements) {
            const auto& previous = records.at(owner);
            append("nodes", array_delta(previous.graph.nodes, next.graph.nodes));
            append("edges", array_delta(previous.graph.edges, next.graph.edges));
            for (const auto& item : previous.graph.diagnostics.array_range())
                removed_diagnostics.push_back(item);
            for (const auto& item : next.graph.diagnostics.array_range())
                added_diagnostics.push_back(item);
        }

        const auto& removed_nodes = delta.at("nodes").at("removed");
        const auto& added_nodes = delta.at("nodes").at("added");
        const auto& removed_edges = delta.at("edges").at("removed");
        const auto& added_edges = delta.at("edges").at("added");
        const auto preflight = [](const auto& index, const Json& removed, const Json& added,
                                  const char* key) {
            std::set<std::string> removed_ids;
            for (const auto& item : removed.array_range()) {
                const auto id = item.at(key).template as<std::string>();
                const auto previous = index.find(id);
                if (previous == index.end() || previous->second != item)
                    return false;
                removed_ids.insert(id);
            }
            for (const auto& item : added.array_range()) {
                const auto id = item.at(key).template as<std::string>();
                if (index.contains(id) && !removed_ids.contains(id))
                    return false;
            }
            return true;
        };
        if (!preflight(nodes, removed_nodes, added_nodes, "keyText") ||
            !preflight(edges, removed_edges, added_edges, "id"))
            return false;

        // A label replacement retains node existence and cannot change the
        // missing-target state of its incoming edges.
        std::map<std::string, int> membership;
        for (const auto& node : removed_nodes.array_range())
            --membership[node.at("keyText").as<std::string>()];
        for (const auto& node : added_nodes.array_range())
            ++membership[node.at("keyText").as<std::string>()];
        std::set<std::string> affected_edges;
        for (const auto& [key, change] : membership)
            if (change != 0)
                if (const auto consumers = incoming_edges.find(key);
                    consumers != incoming_edges.end())
                    affected_edges.insert(consumers->second.begin(), consumers->second.end());
        for (const auto& edge : removed_edges.array_range())
            affected_edges.insert(edge.at("id").as<std::string>());
        for (const auto& edge : added_edges.array_range())
            affected_edges.insert(edge.at("id").as<std::string>());
        for (const auto& id : affected_edges)
            if (const auto edge = edges.find(id);
                edge != edges.end() && !nodes.contains(edge->second.at("target").to_string()))
                removed_diagnostics.push_back(missing_target_diagnostic(edge->second));

        std::map<std::string, const Json*> next_edges;
        for (const auto& edge : removed_edges.array_range())
            next_edges[edge.at("id").as<std::string>()] = nullptr;
        for (const auto& edge : added_edges.array_range())
            next_edges[edge.at("id").as<std::string>()] = &edge;
        for (const auto& id : affected_edges) {
            const Json* edge = nullptr;
            if (const auto next = next_edges.find(id); next != next_edges.end())
                edge = next->second;
            else if (const auto previous = edges.find(id); previous != edges.end())
                edge = &previous->second;
            if (!edge)
                continue;
            const auto target = edge->at("target").to_string();
            const auto change = membership.find(target);
            const bool present = change == membership.end() || change->second == 0
                                     ? nodes.contains(target)
                                     : change->second > 0;
            if (!present)
                added_diagnostics.push_back(missing_target_diagnostic(*edge));
        }
        delta["diagnostics"] = array_delta(removed_diagnostics, added_diagnostics);
        std::map<std::string, std::size_t> required_removals;
        for (const auto& item : delta.at("diagnostics").at("removed").array_range())
            ++required_removals[item.to_string()];
        for (const auto& [encoded, count] : required_removals) {
            const auto found = diagnostic_counts.find(encoded);
            if (found == diagnostic_counts.end() || found->second < count)
                return false;
        }

        for (const auto& node : removed_nodes.array_range())
            nodes.erase(node.at("keyText").as<std::string>());
        for (const auto& node : added_nodes.array_range())
            nodes.insert_or_assign(node.at("keyText").as<std::string>(), node);
        for (const auto& edge : removed_edges.array_range()) {
            const auto id = edge.at("id").as<std::string>();
            const auto target = edge.at("target").to_string();
            auto consumers = incoming_edges.find(target);
            consumers->second.erase(id);
            if (consumers->second.empty())
                incoming_edges.erase(consumers);
            edges.erase(id);
        }
        for (const auto& edge : added_edges.array_range()) {
            const auto id = edge.at("id").as<std::string>();
            edges.insert_or_assign(id, edge);
            incoming_edges[edge.at("target").to_string()].insert(id);
        }
        for (const auto& item : delta.at("diagnostics").at("removed").array_range()) {
            const auto found = diagnostic_counts.find(item.to_string());
            if (--found->second == 0)
                diagnostic_counts.erase(found);
        }
        for (const auto& item : delta.at("diagnostics").at("added").array_range())
            ++diagnostic_counts[item.to_string()];

        bool changed = !removed_nodes.empty() || !added_nodes.empty() || !removed_edges.empty() ||
                       !added_edges.empty() || !delta.at("diagnostics").at("removed").empty() ||
                       !delta.at("diagnostics").at("added").empty();
        for (auto& [owner, next] : replacements) {
            const bool was_incomplete = incomplete.contains(owner);
            if (next.valid)
                incomplete.erase(owner);
            else
                incomplete.insert(owner);
            changed |= was_incomplete != !next.valid;
            records.at(owner) = std::move(next);
        }
        if (changed) {
            delta["complete"] = incomplete.empty();
            delta["incompleteOwners"] = Json::array();
            for (const auto& owner : incomplete)
                delta["incompleteOwners"].push_back(owner);
            publish_delta(std::move(delta));
            ++generation;
            update_proof();
            body_dirty = true;
        }
        return true;
    }

    void publish_delta(Json delta)
    {
        delta_base.reset();
        encoded_delta.clear();
        auto encoded = delta.to_string();
        if (encoded.size() < full_body_size / 2) {
            delta_base = generation;
            encoded_delta = std::move(encoded);
        }
    }

    void stamp(std::uint64_t working_revision)
    {
        revision = working_revision;
        full_reply.clear();
    }

    std::string reply(std::optional<std::uint64_t> known)
    {
        const auto envelope = [&](std::string_view mode) {
            return "{\"mode\":\"" + std::string(mode) +
                   "\",\"workingRevision\":" + std::to_string(revision) +
                   ",\"graphGeneration\":" + std::to_string(generation);
        };
        if (known && *known == generation)
            return envelope("unchanged") + "}";
        if (known && delta_base && *known == *delta_base)
            return envelope("delta") + ",\"baseGraphGeneration\":" + std::to_string(*delta_base) +
                   "," + encoded_delta.substr(1);
        if (full_reply.empty()) {
            materialize_body();
            full_reply = envelope("full") + "," + encoded_body.substr(1);
        }
        return full_reply;
    }
};

void ProjectSession::invalidate_semantic_graph()
{
    if (semantic_graph_)
        semantic_graph_->valid = false;
}

std::string ProjectSession::semantic_graph(std::uint64_t expected_revision,
                                           std::optional<std::uint64_t> known_generation)
{
    if (expected_revision != working_revision_)
        throw std::runtime_error("Stale native semantic graph working revision.");
    if (!semantic_graph_)
        semantic_graph_ = std::make_shared<ResidentSemanticGraph>();
    auto& resident = *semantic_graph_;
    if (resident.valid && resident.revision == expected_revision &&
        resident.source_generation == source_authority_->revision_generation() &&
        resident.watch_epoch == source_authority_->watch_epoch() && source_authority_->fence()) {
        // Untracked dependencies do not inherit the monitored source proof.
        for (const auto& [path, revision] : resident.supplemental_sources)
            if (exact_source_revision(read_contained_source(root_, path)) != revision) {
                resident.valid = false;
                throw std::runtime_error("Native graph additional source changed: " + path);
            }
        if (resident.supplemental_sources.empty() || source_authority_->fence())
            return resident.reply(known_generation);
    }
    resident.valid = false;
    resident.materialize_body();
    auto body = Json::parse(rebuild_semantic_graph(expected_revision));
    body.erase("workingRevision");
    const auto epoch = source_authority_->watch_epoch();
    const bool continuous = resident.generation != 0 && resident.watch_epoch == epoch;
    if (!continuous || resident.body != body) {
        resident.delta_base.reset();
        resident.encoded_delta.clear();
        auto encoded = body.to_string();
        if (continuous) {
            Json delta = Json::object();
            delta["complete"] = body.at("complete");
            delta["incompleteOwners"] = body.at("incompleteOwners");
            for (const auto* name : {"nodes", "edges", "occurrences", "diagnostics"})
                delta[name] = array_delta(resident.body.at(name), body.at(name));
            for (const auto* name : {"sourceRevisions", "textSourceRevisions", "sourceOwners"})
                delta[name] = object_delta(resident.body.at(name), body.at(name));
            auto encoded_delta = delta.to_string();
            if (encoded_delta.size() < encoded.size() / 2) {
                resident.delta_base = resident.generation;
                resident.encoded_delta = std::move(encoded_delta);
            }
        }
        ++resident.generation;
        resident.body = std::move(body);
        resident.encoded_body = std::move(encoded);
        resident.initialize_indexes();
    }
    resident.supplemental_sources.clear();
    const auto verified = source_authority_->scoped_revisions();
    if (!verified)
        throw std::runtime_error("Native graph source proof was revoked.");
    for (const auto& entry : resident.body.at("sourceRevisions").object_range())
        if (!verified->contains(std::string(entry.key())))
            resident.supplemental_sources.emplace(entry.key(), entry.value().as<std::string>());
    for (const auto& entry : resident.body.at("textSourceRevisions").object_range()) {
        const auto path = std::string(entry.key());
        const auto physical = verified->find(path);
        if (physical != verified->end() && physical->second.starts_with("physical:") &&
            !text_source_overlays_.contains(path) && !inline_text_sources_.contains(path))
            resident.supplemental_sources.emplace(path, entry.value().as<std::string>());
    }
    resident.source_generation = source_authority_->revision_generation();
    resident.watch_epoch = epoch;
    resident.stamp(expected_revision);
    resident.valid = true;
    return resident.reply(known_generation);
}

ProjectSession::GraphProof ProjectSession::semantic_graph_proof(std::uint64_t expected_revision)
{
    try {
        semantic_graph(expected_revision,
                       semantic_graph_ ? semantic_graph_->proof.generation : std::nullopt);
        return semantic_graph_->proof;
    } catch (const std::exception&) {
        // A committed edit cannot be rolled back merely because a concurrent
        // external source write revoked graph publication authority.
        return {};
    }
}

void ProjectSession::advance_semantic_graph_after_patch(const std::set<std::string>& affected)
{
    if (!semantic_graph_ || !semantic_graph_->valid)
        return;
    auto& resident = *semantic_graph_;
    if (resident.revision + 1 != working_revision_ ||
        resident.source_generation != source_authority_->revision_generation() ||
        resident.watch_epoch != source_authority_->watch_epoch()) {
        resident.valid = false;
        return;
    }
    // Existing records with unchanged source inputs can replace their
    // structural contribution without rebuilding text-source assembly.
    // New/deleted identities, manifest, localization and source ownership
    // changes require re-evaluation of their other contributors.
    std::map<std::string, RecordGraphContribution> replacements;
    for (const auto& owner : affected) {
        const auto family = owner.substr(0, owner.find('/'));
        if (!collection_known(family)) {
            resident.valid = false;
            return;
        }
        const auto old = resident.records.find(owner);
        const auto state = record_snapshot(owner);
        if (old == resident.records.end() || !state) {
            resident.valid = false;
            return;
        }
        auto next = record_contribution(owner, *state);
        if (const auto inputs = graph_text_owner_inputs_.find(owner);
            inputs != graph_text_owner_inputs_.end())
            next.text_inputs = inputs->second;
        if (!old->second.record.is_object() || !next.record.is_object() ||
            old->second.text_inputs != next.text_inputs ||
            ((family == "assets" || family == "scripts") &&
             (old->second.valid != next.valid ||
              record_source_target(old->second) != record_source_target(next))) ||
            (family == "layouts" && state->disk_source_revision == "absent")) {
            resident.valid = false;
            return;
        }
        replacements.emplace(owner, std::move(next));
    }
    if (!resident.replace_records(replacements)) {
        resident.valid = false;
        return;
    }
    resident.stamp(working_revision_);
}

std::string ProjectSession::rebuild_semantic_graph(std::uint64_t expected_revision)
{
    if (expected_revision != working_revision_)
        throw std::runtime_error("Stale native semantic graph working revision.");
    // The observer is authoritative for external mutations, independently of
    // whether the editor has yet received a worker watch notification.
    const auto first = observe_sources();
    if (first.full_rescan || (!first.authoritative && !first.scoped_authority) ||
        !first.delta_revisions.empty())
        throw std::runtime_error("Native semantic graph source generation changed.");
    validate_project();
    if (expected_revision != working_revision_)
        throw std::runtime_error("Native semantic graph working revision advanced.");
    auto verified = source_authority_->scoped_revisions();
    if (!verified || source_authority_->uncertain())
        throw std::runtime_error("Native semantic graph has no complete source proof.");

    Json response = Json::object();
    response["workingRevision"] = working_revision_;
    response["sourceRevisions"] = Json::object();
    response["textSourceRevisions"] = Json::object();
    response["sourceOwners"] = Json::object();
    for (const auto& [path, revision] : *verified)
        response["sourceRevisions"][path] = revision;
    Builder graph;
    Json incomplete = Json::array();
    for (const auto& path : source_authority_->invalid_source_paths()) {
        incomplete.push_back(path);
        graph.diagnostic("/" + path, "native.graph.invalid_source_owner",
                         "Native source observer could not admit this owner.", "error");
    }
    std::map<std::string, Json> records;
    const auto disk_records = reconciliation_disk_record_snapshots();
    std::map<std::string, std::string> message_ids;
    std::set<std::string> locales;
    std::string source_locale;
    const auto localization_source = [&](const std::string& path,
                                         bool required = true) -> const Json* {
        // Working i18n fragments are native owners just like ordinary records.
        if (deleted_records_.contains(path)) {
            if (required)
                incomplete.push_back(path);
            return nullptr;
        }
        auto& fragment = semantic_graph_->localization_fragments[path];
        if (const auto working = records_.find(path); working != records_.end()) {
            const auto state = working->second->snapshot();
            const auto identity = std::string("working:") + state.source_json;
            if (fragment.identity != identity || fragment.valid != state.valid) {
                fragment = {identity, std::nullopt, state.valid};
                try {
                    fragment.value = Json::parse(state.source_json);
                } catch (...) {
                    fragment.valid = false;
                }
            }
        } else {
            const auto proof = verified->find(path);
            if (proof == verified->end() || proof->second == "absent") {
                if (required)
                    incomplete.push_back(path);
                return nullptr;
            }
            if (fragment.identity != proof->second) {
                const auto* admitted = source_authority_->verified_source(path);
                if (!admitted || admitted->revision != proof->second || !admitted->yaml)
                    throw std::runtime_error("Native graph localization lost proof: " + path);
                fragment = {proof->second, std::nullopt, admitted->yaml->accepted};
                if (fragment.valid)
                    fragment.value = Json::parse(admitted->yaml->source_json);
            }
        }
        if (!fragment.valid)
            incomplete.push_back(path);
        if (!fragment.value) {
            graph.diagnostic("/" + path, "native.graph.invalid_localization_source",
                             "Cannot parse this localized Project source.", "error");
            return nullptr;
        }
        return &*fragment.value;
    };
    if (const auto config = localization_source("i18n/project.yaml")) {
        const auto& data = *config;
        source_locale = member_string(data, "sourceLocale");
        if (data.contains("locales") && data.at("locales").is_object())
            for (const auto& locale : data.at("locales").object_range())
                locales.insert(locale.key());
    }
    std::map<std::string, std::set<std::string>> actual_translations;
    for (const auto& locale : locales) {
        if (locale == source_locale)
            continue;
        if (const auto data = localization_source("i18n/locales/" + locale + ".yaml", false))
            if (data->is_object())
                for (const auto& entry : data->object_range())
                    actual_translations[locale].insert(entry.key());
    }
    if (const auto message_file = localization_source("i18n/messages.yaml")) {
        const auto& data = *message_file;
        if (data.contains("messages") && data.at("messages").is_object()) {
            for (const auto& message : data.at("messages").object_range()) {
                const auto id = message.key();
                const auto key = member_string(message.value(), "key");
                if (key.empty())
                    continue;
                message_ids[key] = id;
                for (const auto& locale : locales)
                    if (locale == source_locale || actual_translations[locale].contains(id))
                        graph.node(localization_key(locale, id),
                                   locale == source_locale
                                       ? "/localization/messages/" + escape_pointer(id) + "/source"
                                       : "/localization/translations/" + escape_pointer(locale) +
                                             "/" + escape_pointer(id),
                                   key);
            }
        }
    }
    auto& contributions = semantic_graph_->records;
    std::set<std::string> admitted_owners;
    const auto admit_record = [&](const std::string& owner, const RoomSessionSnapshot& state) {
        if (deleted_records_.contains(owner))
            return;
        const auto slash = owner.find('/');
        if (slash == std::string::npos || !collection_known(owner.substr(0, slash)))
            return;
        admitted_owners.insert(owner);
        const bool valid = state.valid && !state.normalized_json.empty();
        if (!valid)
            incomplete.push_back(owner);
        const auto& input = valid ? state.normalized_json : state.source_json;
        auto contribution = contributions.find(owner);
        if (contribution == contributions.end() || contribution->second.input != input ||
            contribution->second.valid != valid)
            contribution =
                contributions.insert_or_assign(owner, record_contribution(owner, state)).first;
        contribution->second.text_inputs.clear();
        if (const auto inputs = graph_text_owner_inputs_.find(owner);
            inputs != graph_text_owner_inputs_.end())
            contribution->second.text_inputs = inputs->second;
        if (contribution->second.record.is_object())
            records.emplace(owner, contribution->second.record);
        for (const auto& diagnostic : contribution->second.graph.diagnostics.array_range())
            graph.diagnostics.push_back(diagnostic);
    };
    for (const auto& [owner, state] : disk_records) {
        if (!records_.contains(owner))
            admit_record(owner, state);
    }
    for (const auto& [owner, state] : record_snapshots())
        admit_record(owner, state);
    std::erase_if(contributions,
                  [&](const auto& entry) { return !admitted_owners.contains(entry.first); });
    for (const auto& [owner, record] : records) {
        const auto separator = owner.find('/');
        const auto family = owner.substr(0, separator);
        const auto id = owner.substr(separator + 1);
        const auto key = record_key(family, id);
        graph.node(key, "/" + owner, member_string(record, "label"));
    }
    // Schema-admitted Trait definitions and fixed Project fields are distinct
    // graph identities; they are not synthesized from lexical source matches.
    if (const auto traits = records_.find("traits"); traits != records_.end()) {
        const auto& state = traits->second->snapshot();
        if (!state.valid)
            incomplete.push_back("traits");
        if (!state.normalized_json.empty()) {
            const auto value = Json::parse(state.normalized_json);
            if (value.is_object())
                for (const auto& trait : value.object_range()) {
                    graph.node(trait_key(trait.key()), "/traits/" + escape_pointer(trait.key()),
                               trait.key());
                    if (trait.value().is_object() && trait.value().contains("properties") &&
                        trait.value().at("properties").is_array()) {
                        const auto& definitions = trait.value().at("properties");
                        for (std::size_t i = 0; i < definitions.size(); ++i) {
                            const auto property = member_string(definitions[i], "id");
                            if (property.empty())
                                continue;
                            const auto pointer = "/traits/" + escape_pointer(trait.key()) +
                                                 "/properties/" + std::to_string(i);
                            graph.node(project_key(pointer), pointer, property);
                            graph.edge(trait_key(trait.key()), project_key(pointer), pointer,
                                       pointer, "trait-property");
                        }
                    }
                }
        }
    } else if (const auto disk = disk_records.find("traits");
               disk != disk_records.end() && !disk->second.normalized_json.empty()) {
        // Disk contributor existence and shape are covered by native validation.
        const auto value = Json::parse(disk->second.normalized_json);
        if (value.is_object())
            for (const auto& trait : value.object_range())
                graph.node(trait_key(trait.key()), "/traits/" + escape_pointer(trait.key()),
                           trait.key());
    }
    for (const auto& [owner, contribution] : contributions) {
        for (const auto& node : contribution.graph.nodes.array_range())
            if (graph.node_keys.insert(node.at("keyText").as<std::string>()).second)
                graph.nodes.push_back(node);
        for (const auto& edge : contribution.graph.edges.array_range())
            if (graph.edge_ids.insert(edge.at("id").as<std::string>()).second)
                graph.edges.push_back(edge);
    }
    // ProjectSession::snapshot() aggregates validation of all working records.
    // A malformed Room must not make manifest-owned references appear
    // incomplete: the manifest has its own independent validation state.
    const auto manifest = source_->snapshot();
    if (!manifest.valid)
        incomplete.push_back("project");
    if (!manifest.source_json.empty()) {
        try {
            const auto manifest_json = Json::parse(
                manifest.valid && !manifest.normalized_json.empty() ? manifest.normalized_json
                                                                    : manifest.source_json);
            for (const auto* field : {"settings", "project", "localization"}) {
                if (manifest_json.contains(field)) {
                    graph.node(project_key("/" + std::string(field)), "/" + std::string(field),
                               field);
                    walk(manifest_json.at(field), "/" + std::string(field),
                         project_key("/" + std::string(field)), graph);
                }
            }
            // Every fixed Project setting has a stable path independent of
            // whether the authored YAML explicitly includes its default.
            for (const char* field :
                 {"/settings/display", "/settings/accessibility", "/settings/text/defaultFont",
                  "/settings/text/fontStack", "/settings/ui/systemLayouts/game-hud",
                  "/settings/ui/systemLayouts/pause-menu", "/settings/inventory/defaultLayout",
                  "/settings/interaction/defaultVerbMenuLayout", "/localization/defaultLocale",
                  "/localization/sourceLocale"}) {
                graph.node(project_key(field), field, field);
            }
            if (manifest_json.contains("entrypoint")) {
                const auto& entry = manifest_json.at("entrypoint");
                const auto family = member_string(entry, "kind");
                const auto id = member_string(entry, "id");
                graph.node(project_key("/entrypoint"), "/entrypoint", "Entry point");
                const auto collection = family == "room"       ? "rooms"
                                        : family == "scene"    ? "scenes"
                                        : family == "dialogue" ? "dialogues"
                                                               : "";
                if (*collection && !id.empty())
                    graph.edge(
                        project_key("/entrypoint"), record_key(collection, id), "/entrypoint",
                        "/" + std::string(collection) + "/" + escape_pointer(id), "entrypoint");
            }
            if (manifest_json.contains("bootstrapModule")) {
                graph.node(project_key("/bootstrapModule"), "/bootstrapModule", "Bootstrap module");
                walk(manifest_json.at("bootstrapModule"), "/bootstrapModule",
                     project_key("/bootstrapModule"), graph);
            }
            for (const auto& [owner, record] : records) {
                if (!owner.starts_with("rooms/"))
                    continue;
                const auto key = record_key("rooms", owner.substr(sizeof("rooms/") - 1));
                for (const char* field :
                     {"/settings/display", "/settings/accessibility", "/settings/text/defaultFont",
                      "/settings/text/fontStack", "/settings/ui/systemLayouts/game-hud"})
                    graph.edge(key, project_key(field), "/" + owner, field, "explicit-ref");
            }
        } catch (...) {
            incomplete.push_back("project");
        }
    }
    Json occurrences = Json::array();
    std::map<std::string, std::string> supplemental_sources;
    std::map<std::string, std::string> named_cursors;
    if (!manifest.normalized_json.empty()) {
        const auto effective = Json::parse(manifest.normalized_json);
        if (effective.contains("settings") && effective.at("settings").is_object()) {
            const auto& settings = effective.at("settings");
            if (settings.contains("cursors") && settings.at("cursors").is_object() &&
                settings.at("cursors").contains("named") &&
                settings.at("cursors").at("named").is_array()) {
                const auto& named = settings.at("cursors").at("named");
                for (std::size_t i = 0; i < named.size(); ++i) {
                    const auto id = member_string(named[i], "id");
                    if (id.empty())
                        continue;
                    const auto pointer = "/settings/cursors/named/" + std::to_string(i) + "/id";
                    graph.node(project_key(pointer), pointer, id);
                    named_cursors[id] = pointer;
                }
            }
        }
    }
    std::map<std::string, std::vector<Json>> source_targets;
    for (const auto& [owner, record] : records) {
        const auto slash = owner.find('/');
        const auto family = owner.substr(0, slash);
        const auto id = owner.substr(slash + 1);
        if ((family == "assets" || family == "scripts") && record.contains("data") &&
            record.at("data").is_object()) {
            const auto& data = record.at("data");
            if (data.contains("source") && data.at("source").is_object()) {
                const auto path = member_string(data.at("source"), "path");
                if (!path.empty())
                    source_targets[path].push_back(record_key(family, id));
            }
        }
        if (family == "layouts") {
            for (const char* ext : {"lua", "rml", "rcss"})
                source_targets["records/layouts/" + id + "/layout." + ext].push_back(
                    record_key(family, id));
        }
    }
    std::map<std::string, std::set<std::string>> source_owners;
    for (const auto& [path, targets] : source_targets)
        for (const auto& target : targets)
            source_owners[path].insert("/" + member_string(target, "collection") + "/" +
                                       escape_pointer(member_string(target, "id")));
    for (const auto& [path, owners] : text_source_owners_)
        for (const auto& owner : owners) {
            const auto slash = owner.find('/');
            if (slash != std::string::npos && collection_known(owner.substr(0, slash)))
                source_owners[path].insert("/" + owner.substr(0, slash) + "/" +
                                           escape_pointer(owner.substr(slash + 1)));
        }
    for (const auto& [path, owners] : source_owners) {
        response["sourceOwners"][path] = Json::array();
        for (const auto& owner : owners)
            response["sourceOwners"][path].push_back(owner);
    }
    const auto staged_text_sources = staged_layout_text_sources();
    for (const auto& [path, analysis] : source_analyses()) {
        const auto inlined = inline_text_sources_.find(path);
        const auto overlay = text_source_overlays_.find(path);
        const auto observed = verified->find(path);
        if (inlined == inline_text_sources_.end() && overlay == text_source_overlays_.end() &&
            !staged_text_sources.contains(path)) {
            if (observed != verified->end()) {
                // Asset-backed text uses the observer's physical identity
                // (mtime/size proof), not the SHA256 content identity used by
                // the source analyzer. Verify both, independently.
                if (!observed->second.starts_with("physical:") &&
                    observed->second != analysis.source_revision)
                    throw std::runtime_error("Native graph text source proof is stale: " + path);
                if (observed->second.starts_with("physical:") &&
                    exact_source_revision(read_contained_source(root_, path)) !=
                        analysis.source_revision)
                    throw std::runtime_error("Native graph Asset text bytes are stale: " + path);
            } else {
                // Some declared Layout/Asset text dependencies are not yet in
                // the YAML observer's tracked-source set. Independently prove
                // their exact bytes here; do not silently treat them as watched.
                const auto bytes = read_contained_source(root_, path);
                if (exact_source_revision(bytes) != analysis.source_revision)
                    throw std::runtime_error("Native graph extra source is stale: " + path);
                supplemental_sources.emplace(path, analysis.source_revision);
            }
        }
        response["textSourceRevisions"][path] = analysis.source_revision;
        if (!analysis.complete)
            incomplete.push_back(path);
        const auto owner_it = text_source_owners_.find(path);
        if (owner_it == text_source_owners_.end())
            continue;
        for (const auto& cursor : analysis.cursors) {
            const auto found = named_cursors.find(cursor.name);
            if (found == named_cursors.end())
                continue; // system cursors are not named Project references
            const auto target = project_key(found->second);
            for (const auto& owner : owner_it->second) {
                const auto slash = owner.find('/');
                if (slash == std::string::npos || !collection_known(owner.substr(0, slash)))
                    continue;
                const auto source_key = record_key(owner.substr(0, slash), owner.substr(slash + 1));
                if (!graph.node_keys.contains(source_key.to_string()))
                    continue;
                graph.edge(source_key, target, "/" + owner, found->second,
                           "source-recognized-reference");
                Json occurrence = Json::object();
                occurrence["ownerPath"] = "/" + owner;
                occurrence["sourceUrl"] = "project:/" + path;
                occurrence["sourceRevision"] = analysis.source_revision;
                occurrence["line"] = cursor.line;
                occurrence["column"] = cursor.column;
                occurrence["value"] = cursor.name;
                occurrence["classification"] = "exact-manual";
                occurrence["recognizedBy"] = "native.rcss-named-cursor";
                occurrence["target"] = target;
                occurrences.push_back(std::move(occurrence));
            }
        }
        std::set<std::size_t> recognized_literal_starts;
        for (const auto& reference : analysis.recognized_references) {
            if (reference.id.empty())
                continue;
            Json target = Json::null();
            std::string target_path;
            if (reference.collection == "cursor") {
                const auto cursor = named_cursors.find(reference.id);
                if (cursor == named_cursors.end())
                    continue;
                target_path = cursor->second;
                target = project_key(target_path);
            } else if (collection_known(reference.collection)) {
                target = record_key(reference.collection, reference.id);
                target_path = "/" + reference.collection + "/" + escape_pointer(reference.id);
            } else
                continue;
            bool recognized = false;
            for (const auto& owner : owner_it->second) {
                const auto slash = owner.find('/');
                if (slash == std::string::npos || !collection_known(owner.substr(0, slash)))
                    continue;
                if ((reference.recognized_by == "noveltea.script-module-import" ||
                     reference.recognized_by == "noveltea.room-hook-module") &&
                    !owner.starts_with("scripts/"))
                    continue;
                const auto source_key = record_key(owner.substr(0, slash), owner.substr(slash + 1));
                if (!graph.node_keys.contains(source_key.to_string()))
                    continue;
                recognized = true;
                const bool imports = reference.recognized_by == "noveltea.script-module-import" ||
                                     reference.recognized_by == "noveltea.room-hook-module";
                graph.edge(source_key, target, "/" + owner, target_path, "lua-recognized-reference",
                           "blocked", imports ? "lua-import" : "lua-identity");
                Json occurrence = Json::object();
                occurrence["ownerPath"] = "/" + owner;
                occurrence["sourceUrl"] = "project:/" + path;
                occurrence["sourceRevision"] = analysis.source_revision;
                occurrence["line"] = reference.line;
                occurrence["column"] = reference.column;
                occurrence["startUtf16"] = reference.start_utf16;
                occurrence["endUtf16"] = reference.end_utf16;
                occurrence["value"] = reference.id;
                occurrence["classification"] = "exact-manual";
                occurrence["recognizedBy"] = reference.recognized_by;
                occurrence["target"] = target;
                // The existing source rewrite mutator requires exact inner
                // UTF-16 offsets and expected text. Only unescaped text
                // literals in a single-owned physical file are eligible.
                if (!path.starts_with("inline/") && owner_it->second.size() == 1 &&
                    reference.expected_text && reference.end_utf16 <= analysis.source_text.size() &&
                    std::all_of(analysis.source_text.begin(),
                                analysis.source_text.begin() + reference.end_utf16,
                                [](unsigned char c) { return c < 128; }) &&
                    analysis.source_text.substr(reference.start_utf16,
                                                reference.end_utf16 - reference.start_utf16) ==
                        *reference.expected_text) {
                    occurrence["classification"] = "exact-rewriteable";
                    occurrence["rewriteRange"] = Json::object();
                    occurrence["rewriteRange"]["startUtf16"] = reference.start_utf16;
                    occurrence["rewriteRange"]["endUtf16"] = reference.end_utf16;
                    occurrence["rewriteRange"]["expectedText"] = *reference.expected_text;
                }
                occurrences.push_back(std::move(occurrence));
            }
            if (recognized)
                recognized_literal_starts.insert(reference.expected_text ? reference.start_utf16 - 1
                                                                         : reference.start_utf16);
        }
        for (const auto& reference : analysis.references) {
            // A Project-absolute URL recognized by the analyzer can bind to
            // a unique native record source. Relative RML template names
            // and ambiguous shared paths never acquire authoritative edges.
            if (!reference.target.starts_with("project:/"))
                continue;
            const auto source_path = reference.target.substr(sizeof("project:/") - 1);
            const auto found = source_targets.find(source_path);
            if (found == source_targets.end())
                continue;
            if (found->second.size() != 1) {
                graph.diagnostic("/" + path, "native.graph.ambiguous_source_target",
                                 "Recognized Project text path resolves to multiple records.");
                continue;
            }
            const auto& target = found->second.front();
            const auto target_path = "/" + member_string(target, "collection") + "/" +
                                     escape_pointer(member_string(target, "id"));
            for (const auto& owner : owner_it->second) {
                const auto split = owner.find('/');
                if (split == std::string::npos || !collection_known(owner.substr(0, split)))
                    continue;
                const auto origin = record_key(owner.substr(0, split), owner.substr(split + 1));
                if (!graph.node_keys.contains(origin.to_string()))
                    continue;
                graph.edge(origin, target, "/" + owner, target_path, "source-recognized-reference",
                           "blocked", reference.kind);
                Json occurrence = Json::object();
                occurrence["ownerPath"] = "/" + owner;
                occurrence["sourceUrl"] = "project:/" + path;
                occurrence["sourceRevision"] = analysis.source_revision;
                occurrence["line"] = reference.line;
                occurrence["column"] = reference.column;
                occurrence["value"] = reference.target;
                occurrence["classification"] = "exact-manual";
                occurrence["recognizedBy"] = "native." + reference.kind;
                occurrence["target"] = target;
                occurrences.push_back(std::move(occurrence));
            }
        }
        std::set<std::size_t> named_literal_starts;
        for (const auto& message : analysis.messages) {
            if (!message.lua_call || message.kind != "named")
                continue;
            const auto found = message_ids.find(message.source);
            if (found == message_ids.end())
                continue;
            if (message.source_start_utf16)
                named_literal_starts.insert(*message.source_start_utf16);
            for (const auto& owner : owner_it->second) {
                const auto split = owner.find('/');
                if (split == std::string::npos || !collection_known(owner.substr(0, split)))
                    continue;
                const auto source_key = record_key(owner.substr(0, split), owner.substr(split + 1));
                if (!graph.node_keys.contains(source_key.to_string()))
                    continue;
                for (const auto& locale : locales) {
                    const auto target = localization_key(locale, found->second);
                    if (!graph.node_keys.contains(target.to_string()))
                        continue;
                    const auto target_path =
                        locale == source_locale
                            ? "/localization/messages/" + escape_pointer(found->second) + "/source"
                            : "/localization/translations/" + escape_pointer(locale) + "/" +
                                  escape_pointer(found->second);
                    graph.edge(source_key, target, "/" + owner, target_path, "localization-text");
                    Json occurrence = Json::object();
                    occurrence["ownerPath"] = "/" + owner;
                    occurrence["sourceUrl"] = "project:/" + path;
                    occurrence["sourceRevision"] = analysis.source_revision;
                    occurrence["line"] = message.line;
                    occurrence["column"] = message.column;
                    if (message.source_start_utf16 && message.source_end_utf16) {
                        occurrence["startUtf16"] = *message.source_start_utf16;
                        occurrence["endUtf16"] = *message.source_end_utf16;
                    }
                    occurrence["value"] = message.source;
                    occurrence["classification"] = "exact-manual";
                    occurrence["recognizedBy"] = "native.Text.msg";
                    // A safe rewrite range is an analyzer-owned literal in a
                    // single-owner physical source, with an exact unescaped
                    // quoted lexeme. Multi-owner/inline/Unicode-offset cases
                    // remain manual rather than guessing at YAML byte offsets.
                    if (!path.starts_with("inline/") && owner_it->second.size() == 1 &&
                        message.source_start_utf16 && message.source_end_utf16 &&
                        *message.source_end_utf16 <= analysis.source_text.size() &&
                        std::all_of(analysis.source_text.begin(),
                                    analysis.source_text.begin() + *message.source_end_utf16,
                                    [](unsigned char c) { return c < 128; })) {
                        const auto span = analysis.source_text.substr(
                            *message.source_start_utf16,
                            *message.source_end_utf16 - *message.source_start_utf16);
                        if (span == "'" + message.source + "'" ||
                            span == "\"" + message.source + "\"") {
                            occurrence["classification"] = "exact-rewriteable";
                            occurrence["rewriteRange"] = Json::object();
                            occurrence["rewriteRange"]["startUtf16"] = *message.source_start_utf16;
                            occurrence["rewriteRange"]["endUtf16"] = *message.source_end_utf16;
                            occurrence["rewriteRange"]["expectedText"] = span;
                        }
                    }
                    occurrence["target"] = target;
                    occurrences.push_back(std::move(occurrence));
                }
            }
        }
        for (const auto& literal : analysis.lua_literals) {
            if (named_literal_starts.contains(literal.start_utf16) ||
                recognized_literal_starts.contains(literal.start_utf16))
                continue;
            const auto targets = graph.identities.find(literal.value);
            if (targets == graph.identities.end())
                continue;
            for (const auto& owner : owner_it->second)
                for (const auto& target : targets->second) {
                    Json occurrence = Json::object();
                    occurrence["ownerPath"] = "/" + owner;
                    occurrence["sourceUrl"] = "project:/" + path;
                    occurrence["sourceRevision"] = analysis.source_revision;
                    occurrence["line"] = literal.line;
                    occurrence["column"] = literal.column;
                    occurrence["startUtf16"] = literal.start_utf16;
                    occurrence["endUtf16"] = literal.end_utf16;
                    occurrence["value"] = literal.value;
                    occurrence["classification"] = "possible-lexical";
                    occurrence["target"] = target;
                    occurrences.push_back(std::move(occurrence));
                }
        }
    }
    const auto last = observe_sources();
    if (last.full_rescan || (!last.authoritative && !last.scoped_authority) ||
        !last.delta_revisions.empty() || source_authority_->scoped_revisions() != verified ||
        working_revision_ != expected_revision)
        throw std::runtime_error("Native semantic graph source proof changed during query.");
    for (const auto& [path, revision] : supplemental_sources) {
        if (exact_source_revision(read_contained_source(root_, path)) != revision)
            throw std::runtime_error("Native graph additional source changed during query: " +
                                     path);
        response["sourceRevisions"][path] = revision;
    }
    for (const auto& [path, analysis] : source_analyses()) {
        const auto monitored = verified->find(path);
        if (monitored != verified->end() && monitored->second.starts_with("physical:") &&
            !inline_text_sources_.contains(path) && !text_source_overlays_.contains(path) &&
            !staged_text_sources.contains(path) &&
            exact_source_revision(read_contained_source(root_, path)) != analysis.source_revision)
            throw std::runtime_error("Native graph Asset text source changed during query: " +
                                     path);
    }
    // Assembly diagnostics only after all native record and source-recognized
    // edges exist; a forward reference must not be mistaken for a missing
    // target based on map iteration order.
    for (const auto& edge : graph.edges.array_range())
        if (!graph.node_keys.contains(edge.at("target").to_string()))
            graph.diagnostic(edge.at("sourcePath").as<std::string>(), "native.graph.missing_target",
                             "Referenced target is not present in the admitted Project.");
    std::vector<std::string> incomplete_list;
    for (const auto& owner : incomplete.array_range())
        incomplete_list.push_back(owner.as<std::string>());
    std::sort(incomplete_list.begin(), incomplete_list.end());
    incomplete_list.erase(std::unique(incomplete_list.begin(), incomplete_list.end()),
                          incomplete_list.end());
    incomplete = Json::array();
    for (const auto& owner : incomplete_list)
        incomplete.push_back(owner);
    response["complete"] = incomplete_list.empty();
    sort_json_array(graph.nodes,
                    [](const Json& node) { return node.at("keyText").as<std::string>(); });
    sort_json_array(graph.edges, [](const Json& edge) { return edge.at("id").as<std::string>(); });
    sort_json_array(graph.diagnostics, diagnostic_order);
    sort_json_array(occurrences, [](const Json& item) {
        return item.at("sourceUrl").as<std::string>() + "|" +
               item.at("ownerPath").as<std::string>() + "|" + item.at("target").to_string() + "|" +
               std::to_string(item.at("line").as<std::size_t>()) + "|" +
               std::to_string(item.at("column").as<std::size_t>()) + "|" +
               item.at("classification").as<std::string>();
    });
    response["incompleteOwners"] = std::move(incomplete);
    response["nodes"] = std::move(graph.nodes);
    response["edges"] = std::move(graph.edges);
    response["diagnostics"] = std::move(graph.diagnostics);
    response["occurrences"] = std::move(occurrences);
    return response.to_string();
}
} // namespace noveltea::authoring
