#include "room_session.hpp"
#include "character_archetype_semantics.hpp"
#include "semantic_graph_dependencies.hpp"
#include "inline_icon_source.hpp"
#include "localization_semantics.hpp"
#include "validation_work_instrumentation.hpp"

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

constexpr std::array<std::string_view, 19> collections = {
    "assets",       "animations", "variables",    "materials",     "layouts",
    "archetypes",   "characters", "rooms",        "interactables", "verbs",
    "interactions", "dialogues",  "scenes",       "maps",          "scripts",
    "tests",        "stages",     "compositions", "motion-tracks"};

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

// Discover explicit BBCode dependencies without interpreting playback or
// formatting. The native content compiler owns grammar validation; the
// standalone authoring host must not link the runtime to pin these sources.
template<class Visitor> void visit_rich_text_references(std::string_view text, Visitor&& visit)
{
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] != '[') {
            ++i;
            continue;
        }
        if (i + 1 < text.size() && text[i + 1] == '[') {
            i += 2;
            continue;
        }
        if (text.substr(i + 1).starts_with("say=")) {
            std::size_t pos = i + 5;
            if (pos < text.size() && text[pos] == '"') {
                ++pos;
                while (pos < text.size()) {
                    if (text[pos] == '\\' && pos + 1 < text.size()) {
                        pos += 2;
                        continue;
                    }
                    if (text[pos] == '"') {
                        ++pos;
                        break;
                    }
                    ++pos;
                }
                const auto end = pos < text.size() && text[pos] == ']' ? pos : text.find(']', pos);
                if (end == std::string_view::npos)
                    break;
                i = end + 1;
                continue;
            }
        }
        const auto end = text.find(']', i + 1);
        if (end == std::string_view::npos)
            break;
        const auto tag = text.substr(i + 1, end - i - 1);
        const auto equals = tag.find('=');
        if (equals != std::string_view::npos) {
            const auto name = tag.substr(0, equals);
            auto id = tag.substr(equals + 1);
            if (name == "fx" || name == "icon") {
                const auto start = id.find_first_not_of(" \t");
                id = start == std::string_view::npos ? std::string_view{} : id.substr(start);
                id = id.substr(0, id.find_first_of(" \t"));
            }
            if (!id.empty() &&
                (name == "fx" || name == "font" || name == "style" || name == "icon"))
                visit(name, id);
        }
        i = end + 1;
    }
}

// Initial-world queries need identity, traits, property contracts, features,
// inventories and locations, not the presentation of every entity in the
// Project. Use the generated canonical configuration defaults for the latter;
// do not invent a second gameplay model or remove any queryable state.
bool focused_query_data_field(std::string_view field)
{
    return field == "kind" || field == "displayName" || field == "features" ||
           field == "inventories" || field == "initialWorldState" || field == "stackable" ||
           field == "stackLimit";
}

Json focused_query_data(const Json& effective)
{
    const auto kind = member_string(effective, "kind");
    const auto defaults = archetype_template_json(kind);
    if (!defaults)
        throw std::runtime_error("Cannot project static Room query configuration: " + kind);
    auto data = Json::parse(*defaults).at("data");
    for (const auto& field : effective.object_range())
        if (focused_query_data_field(field.key()))
            data.insert_or_assign(field.key(), field.value());
    return data;
}

// Preserve the authored archetype and property override authority. Replace
// only its data configuration, using the existing effective resolver rather
// than interpreting inheritance a second time.
void focused_replace_archetype_data(Json& overrides, const Json& data)
{
    std::vector<std::string> erase;
    for (const auto& field : overrides.object_range())
        if (field.key() == "/data" || field.key().starts_with("/data/"))
            erase.emplace_back(field.key());
    for (const auto& key : erase)
        overrides.erase(key);
    overrides.insert_or_assign("/data", data);
}

// Diagnostics on discarded visual fields of a query-only owner cannot
// revoke the state projection. Keep record-wide/ambiguous diagnostics,
// and all identity, property, inventory, location and inheritance errors.
bool focused_query_diagnostic(std::string_view relative)
{
    constexpr std::string_view effective = "/data/effectiveConfiguration";
    if (relative.starts_with(effective))
        relative.remove_prefix(effective.size());
    for (const std::string_view prefix : {"/data/overrides/", "/archetypeOverrides/"}) {
        if (!relative.starts_with(prefix))
            continue;
        const auto encoded = relative.substr(prefix.size());
        if (encoded.starts_with("~1data~1")) {
            const auto tail = encoded.substr(8);
            return focused_query_data_field(tail.substr(0, tail.find_first_of("~/")));
        }
        return true;
    }
    if (!relative.starts_with("/data/"))
        return true;
    const auto field = relative.substr(6);
    const auto name = field.substr(0, field.find('/'));
    return name == "instanceKind" || name == "base" || name == "overrides" ||
           name == "effectiveConfiguration" || focused_query_data_field(name);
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
    if (path.ends_with("/clipAsset/$ref") &&
        (path.starts_with("/motion-tracks/") || has("/motionTracks/")))
        return "motion-clip-asset";
    if ((path.starts_with("/stages/") || path.starts_with("/compositions/") ||
         (path.starts_with("/rooms/") && has("/data/stages/"))) &&
        (path.ends_with("/visual/image/$ref") || path.ends_with("/visual/video/$ref") ||
         path.ends_with("/visual/animation/$ref")))
        return "stage-visual";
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
    if (has("/typography/fontFamilies/"))
        return "font-stack";
    if (target_collection == "stages" &&
        (path.starts_with("/sessionStages/") || has("/controller/dependencies/stages/") ||
         (path.starts_with("/scenes/") && has("/data/events/") && path.ends_with("/stage/$ref"))))
        return "stage-mount";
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
                                                      "stage-visual",
                                                      "motion-clip-asset",
                                                      "stage-text-icon",
                                                      "active-text-icon",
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
        if (role == "interactable-visual" || role == "stage-visual") {
            fields.push_back(std::string(target) + "/data/motions");
            fields.push_back(std::string(target) + "/data/defaultMotionId");
        }
        return fields;
    }
    if (role == "condition-variable" || role == "variable-ref")
        return {std::string(target) + "/data/type", std::string(target) + "/data/value",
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
    if (role == "test-seen-target")
        return {std::string(target) + "/@identity", std::string(target) + "/data/events",
                std::string(target) + "/data/blocks", std::string(target) + "/data/edges"};
    if (role == "test-profile-declaration")
        return {std::string(target)};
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
                                 selected_role == "lua-recognized-reference" ||
                                 selected_role == "lua-explicit-reference";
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
            if (source_kind == "lua-focused-query" || selected_role == "lua-explicit-reference")
                item["facets"].push_back("preview-ui");
            if (source_kind == "lua-stage-mount") {
                item["facets"].push_back("resource");
                item["facets"].push_back("preview-visual");
                item["facets"].push_back("reference-integrity");
            }
        }
        if (selected_role == "stage-mount") {
            item["facets"].push_back("preview-visual");
            item["facets"].push_back("resource");
        }
        if (selected_role == "localization-text") {
            item["facets"] = Json::array({"tooling-reference", "preview-ui", "validation"});
        }
        if (selected_role == "active-text-icon") {
            item["facets"].push_back("preview-ui");
            item["facets"].push_back("resource");
        }
        if (selected_role == "room-background" || selected_role == "room-prop-asset" ||
            selected_role == "room-environment-asset" || selected_role == "material-texture" ||
            selected_role == "character-pose-visual" ||
            selected_role == "character-expression-visual" ||
            selected_role == "interactable-visual" || selected_role == "room-background-material" ||
            selected_role == "room-prop-material" || selected_role == "room-environment-material" ||
            selected_role == "material-base" || selected_role == "room-cast-character" ||
            selected_role == "stage-text-material" || selected_role == "stage-text-icon" ||
            selected_role == "stage-visual" || selected_role == "motion-clip-asset")
            item["facets"].push_back("preview-visual");
        if (selected_role == "system-layout" || selected_role == "room-overlay-layout" ||
            selected_role == "room-placement-layout" || selected_role.starts_with("layout-") ||
            selected_role == "default-font" || selected_role == "font-stack" ||
            selected_role == "room-script-hook" || selected_role == "room-compose-script" ||
            selected_role == "variable-ref" || selected_role == "condition-variable")
            item["facets"].push_back("preview-ui");
        if (selected_role == "room-background" || selected_role.starts_with("layout-") ||
            selected_role == "material-texture" || selected_role == "default-font" ||
            selected_role == "font-stack" || selected_role == "stage-text-material" ||
            selected_role == "stage-text-icon" || selected_role == "stage-visual" ||
            selected_role == "motion-clip-asset")
            item["facets"].push_back("resource");
        item["targetImpactPaths"] = Json::array();
        std::vector<std::string> consumed = impact_paths(selected_role, target_path);
        if (source_edge) {
            consumed = {target_path + "/@identity"};
            if (source_kind == "lua-focused-query" || selected_role == "lua-explicit-reference") {
                const auto family = member_string(target, "collection");
                if (family == "variables")
                    consumed = impact_paths("variable-ref", target_path);
                else
                    consumed = {target_path + "/@identity",
                                target_path + "/data/displayName",
                                target_path + "/localProperties",
                                target_path + "/defaultProperties",
                                target_path + "/traits",
                                target_path + "/archetype",
                                target_path + "/archetypeOverrides"};
                if (member_string(target, "kind") == "project-field")
                    consumed = {target_path};
            }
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
        if (source_kind == "lua-stage-mount" || selected_role == "stage-mount")
            consumed = {target_path + "/@identity", target_path + "/data"};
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

void message_icon_edges(Builder& graph, const Json& entry, const Json& owner,
                        const std::string& base, std::string_view text_field)
{
    const auto append = [&](std::string_view text, const std::string& path) {
        visit_inline_icon_ids(text, [&](std::string_view reference, std::size_t) {
            const std::string id(reference);
            graph.edge(owner, record_key("assets", id), path, "/assets/" + escape_pointer(id),
                       "active-text-icon");
        });
    };
    append(member_string(entry, text_field), base + "/" + std::string(text_field));
    const auto pattern = [&](const auto& self, const Json& value, const std::string& path) -> void {
        if (member_string(value, "kind") == "text")
            append(member_string(value, "text"), path + "/text");
        if (value.is_object() && value.contains("cases") && value.at("cases").is_object())
            for (const auto& item : value.at("cases").object_range())
                self(self, item.value(), path + "/cases/" + escape_pointer(item.key()));
    };
    if (entry.is_object() && entry.contains("pattern"))
        pattern(pattern, entry.at("pattern"), base + "/pattern");
}

Builder localization_icon_contribution(const Json& value, bool catalog, const std::string& locale,
                                       const std::map<std::string, std::string>& labels,
                                       const std::set<std::string>& active_ids)
{
    Builder graph;
    const Json* messages = &value;
    if (catalog) {
        if (!value.is_object() || !value.contains("messages"))
            return graph;
        messages = &value.at("messages");
    }
    if (!messages->is_object())
        return graph;
    for (const auto& item : messages->object_range()) {
        const auto id = item.key();
        if (!active_ids.contains(id))
            continue;
        const auto owner = localization_key(locale, id);
        const auto base = catalog ? "/localization/messages/" + escape_pointer(id)
                                  : "/localization/translations/" + escape_pointer(locale) + "/" +
                                        escape_pointer(id);
        const auto count = graph.edges.size();
        message_icon_edges(graph, item.value(), owner, base, catalog ? "source" : "text");
        if (graph.edges.size() != count) {
            const auto key = catalog               ? member_string(item.value(), "key")
                             : labels.contains(id) ? labels.at(id)
                                                   : std::string{};
            graph.node(owner, catalog ? base + "/source" : base, key.empty() ? id : key);
        }
    }
    return graph;
}

void test_seen_edge(const Json& target, const std::string& path, const Json& owner, Builder& graph)
{
    const auto kind = member_string(target, "kind");
    const auto id = member_string(target, "recordId");
    if (id.empty())
        return;
    const auto family =
        kind == "dialogue-line" || kind == "dialogue-choice" ? "dialogues" : "scenes";
    graph.edge(owner, record_key(family, id), path + "/recordId",
               "/" + std::string(family) + "/" + escape_pointer(id), "test-seen-target");
}

void test_profile_edge(std::string_view family, const std::string& path, const Json& owner,
                       Builder& graph)
{
    const auto target = "/" + std::string(family);
    graph.edge(owner, project_key(target), path, target, "test-profile-declaration");
}

void test_seed_edges(const Json& step, const std::string& path, const Json& owner, Builder& graph)
{
    if (member_string(step, "input") != "set-profile-state" ||
        (step.contains("enabled") && step.at("enabled") == false) ||
        !step.contains("setProfileState"))
        return;
    const auto& seed = step.at("setProfileState");
    const auto base = path + "/setProfileState";
    if (seed.contains("unlocks"))
        test_profile_edge("unlocks", base + "/unlocks", owner, graph);
    if (seed.contains("properties"))
        test_profile_edge("profileProperties", base + "/properties", owner, graph);
    if (seed.contains("seen") && seed.at("seen").is_array())
        for (std::size_t i = 0; i < seed.at("seen").size(); ++i)
            test_seen_edge(seed.at("seen").at(i), base + "/seen/" + std::to_string(i), owner,
                           graph);
}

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
    const auto audio_owner = [&](const Json& selector, const std::string& suffix) {
        const auto kind = member_string(selector, "kind");
        if (kind == "named-room")
            add("rooms", member_string(selector, "room"), suffix + "/room");
        else if (kind == "scene")
            add("scenes", member_string(selector, "scene"), suffix + "/scene");
        else if (kind == "dialogue")
            add("dialogues", member_string(selector, "dialogue"), suffix + "/dialogue");
    };
    if (type == "expect-seen") {
        if (const auto* data = field("seenContent"); data && data->contains("target"))
            test_seen_edge(data->at("target"), path + "/seenContent/target", owner, graph);
    } else if (type == "expect-profile-unlocked") {
        test_profile_edge("unlocks", path + "/profileUnlocked/id", owner, graph);
    } else if (type == "expect-profile-property") {
        test_profile_edge("profileProperties", path + "/profileProperty/id", owner, graph);
    } else if (type == "expect-audio-filter") {
        if (const auto* data = field("audioFilter")) {
            if (data->contains("target") && data->at("target").is_object() &&
                data->at("target").contains("instanceOwner"))
                audio_owner(data->at("target").at("instanceOwner"),
                            "/audioFilter/target/instanceOwner");
            if (data->contains("declaringOwner"))
                audio_owner(data->at("declaringOwner"), "/audioFilter/declaringOwner");
        }
    } else if (type == "expect-desired-audio") {
        if (const auto* data = field("desiredAudio")) {
            if (data->contains("instanceOwner"))
                audio_owner(data->at("instanceOwner"), "/desiredAudio/instanceOwner");
            add("assets", member_string(*data, "asset"), "/desiredAudio/asset");
        }
    } else if (type == "current-room" && equality) {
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
    } else if (type == "spatial-clickable") {
        if (const auto* data = field("spatialClickable"))
            if (member_string(*data, "targetKind") != "interactable")
                add("rooms", member_string(*data, "roomId"), "/spatialClickable/roomId");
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
        if ((family == "stages" || family == "compositions" || family == "rooms") &&
            has("/reactiveDrivers/") && path.ends_with("/speaker")) {
            target_family = "characters";
        } else if (family == "rooms" && path.ends_with("/data/background/asset")) {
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
    // These are schema-typed explicit dependencies, not ordinary Lua string
    // literals. The preview query edge must consume the value as well as the
    // identity so computed lookups refresh after a working edit.
    if (const auto pos = path.rfind("/additionalDependencies/targets/");
        pos != path.npos &&
        path.find('/', pos + std::string_view("/additionalDependencies/targets/").size()) ==
            path.npos) {
        const auto kind = member_string(value, "kind");
        std::string family, id;
        if (kind == "record") {
            family = member_string(value, "collection");
            id = member_string(value, "id");
        } else if (kind == "property-value" && value.contains("owner")) {
            family = member_string(value.at("owner"), "kind") + "s";
            id = member_string(value.at("owner"), "id");
        }
        if (kind == "property-value" && family == "interactables" && !id.empty()) {
            // Interactable properties belong to manifest instances, not the
            // similarly named Definition record. Observe the instance registry.
            graph.edge(owner, project_key("/interactableInstances"), path, "/interactableInstances",
                       "lua-explicit-reference", "blocked", "lua-focused-query");
            return;
        }
        if (collection_known(family) && !id.empty())
            graph.edge(owner, record_key(family, id), path, "/" + family + "/" + escape_pointer(id),
                       "lua-explicit-reference", "blocked",
                       family == "stages" ? "lua-stage-mount" : "lua-focused-query");
        return;
    }
    if (member_string(owner, "collection") == "tests" && value.contains("type") &&
        (path.find("/data/steps/") != std::string::npos &&
             path.find("/expectations/") != std::string::npos ||
         path.find("/data/finalExpectations/") != std::string::npos))
        test_expectation_edges(value, path, owner, graph);
    if (member_string(owner, "collection") == "tests" && value.contains("input") &&
        path.find("/data/steps/") != std::string::npos)
        test_seed_edges(value, path, owner, graph);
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
    // Output filters and Composition mount inputs bind Global Properties by scalar ID; owner-scoped
    // Material bindings do not.
    const auto mount_input = [&] {
        const auto parent = path.substr(0, path.rfind('/'));
        return parent.ends_with("/inputs") && parent.find("/nodes/") != parent.npos;
    };
    if (member_string(value, "kind") == "property" &&
        ((path.find("/postprocess/") != path.npos && path.ends_with("/source")) || mount_input())) {
        const auto id = member_string(value, "property");
        if (!id.empty())
            graph.edge(owner, record_key("variables", id), path + "/property",
                       "/variables/" + escape_pointer(id), "variable-ref");
    }
    // Composition Text Style values address the project Typography registry,
    // rather than a record collection. Retain the complete closed domain even
    // when the non-default style is not otherwise referenced.
    const auto collection = member_string(owner, "collection");
    if (member_string(value, "markup") == "active-text" && value.contains("source") &&
        member_string(value.at("source"), "kind") == "inline") {
        const auto source_path = path + "/source/text";
        const bool stage = (collection == "stages" || collection == "compositions") &&
                           path.ends_with("/text/content");
        visit_inline_icon_ids(member_string(value.at("source"), "text"),
                              [&](std::string_view reference, std::size_t) {
                                  const std::string id(reference);
                                  graph.edge(owner, record_key("assets", id), source_path,
                                             "/assets/" + escape_pointer(id),
                                             stage ? "stage-text-icon" : "active-text-icon");
                              });
    }
    const bool controller_field = path.find("/controller/") != path.npos;
    if (collection == "stages" || collection == "compositions" || collection == "motion-tracks" ||
        collection == "scenes" || (collection == "rooms" && controller_field)) {
        const auto add_style_edge = [&](const std::string& id, const std::string& source) {
            if (!id.empty()) {
                const auto target = "/typography/styles/" + escape_pointer(id);
                graph.edge(owner, project_key(target), source, target, "typography-style");
            }
        };
        if (member_string(value, "kind") == "text-style" &&
            (path.find("/inputs/") != path.npos || path.find("/set/") != path.npos ||
             path.ends_with("/literal")))
            add_style_edge(member_string(value, "id"), path + "/id");
        if ((collection == "stages" || collection == "compositions") && path.ends_with("/text") &&
            value.contains("content"))
            add_style_edge(member_string(value, "style"), path + "/style");
        if ((collection == "stages" || collection == "compositions") &&
            path.ends_with("/text/content") && member_string(value, "markup") == "active-text" &&
            value.contains("source") && member_string(value.at("source"), "kind") == "inline") {
            const auto& source = value.at("source");
            const auto source_path = path + "/source/text";
            visit_rich_text_references(
                member_string(source, "text"),
                [&](std::string_view tag, std::string_view reference) {
                    const std::string id(reference);
                    if (tag == "fx")
                        graph.edge(owner, record_key("materials", id), source_path,
                                   "/materials/" + escape_pointer(id), "stage-text-material");
                    else if (tag == "style")
                        add_style_edge(id, source_path);
                    else if (tag == "font" && id != "sys") {
                        const auto target = "/typography/fontFamilies/" + escape_pointer(id);
                        graph.edge(owner, project_key(target), source_path, target,
                                   "typography-family");
                    }
                });
        }
        if ((collection == "compositions" || controller_field) &&
            member_string(value, "type") == "text-style" && value.contains("allowedStyles") &&
            value.at("allowedStyles").is_array()) {
            std::size_t index = 0;
            for (const auto& style : value.at("allowedStyles").array_range()) {
                if (style.is_string())
                    add_style_edge(style.as<std::string>(),
                                   path + "/allowedStyles/" + std::to_string(index));
                ++index;
            }
        }
        if (path.ends_with("/controller/dependencies") && value.contains("textStyles") &&
            value.at("textStyles").is_array()) {
            std::size_t index = 0;
            for (const auto& style : value.at("textStyles").array_range()) {
                if (style.is_string())
                    add_style_edge(style.as<std::string>(),
                                   path + "/textStyles/" + std::to_string(index));
                ++index;
            }
        }
    }
    if (value.contains("room") && value.contains("placement") && value.at("room").is_string() &&
        value.at("placement").is_string()) {
        const auto room = value.at("room").as<std::string>();
        const auto placement = value.at("placement").as<std::string>();
        graph.edge(owner, nested_key("rooms", room, "room-placement", placement), path,
                   "/rooms/" + escape_pointer(room) + "/data/stages");
    }
    if (value.contains("room") && value.contains("exit") && value.at("exit").is_string() &&
        (value.at("room").is_string() || path.ends_with("/inputRegion/target") ||
         (path.find("/inputRegions/") != std::string::npos && path.ends_with("/target")))) {
        const auto& room_ref = value.at("room");
        const auto room = room_ref.is_string() ? room_ref.as<std::string>()
                          : room_ref.is_object() && room_ref.contains("$ref")
                              ? member_string(room_ref.at("$ref"), "id")
                              : std::string{};
        const auto exit = value.at("exit").as<std::string>();
        if (!room.empty())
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
            (member.key() == "exits" || member.key() == "features");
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
    // Placement is a stable gameplay address; its authoring owner is now a
    // mounted Stage's slot claim. Outgoing references are already walked as
    // part of the enclosing Room, so only register the nested identity here.
    if (family == "rooms" && data.contains("stages") && data.at("stages").is_array()) {
        const auto& mounts = data.at("stages");
        for (std::size_t mi = 0; mi < mounts.size(); ++mi) {
            const auto& mount = mounts[mi];
            if (!mount.is_object() || !mount.contains("slotClaims") ||
                !mount.at("slotClaims").is_array())
                continue;
            const auto& claims = mount.at("slotClaims");
            for (std::size_t ci = 0; ci < claims.size(); ++ci) {
                const auto placement = member_string(claims[ci], "placementId");
                if (!placement.empty())
                    graph.node(nested_key(family, id, "room-placement", placement),
                               base + "/stages/" + std::to_string(mi) + "/slotClaims/" +
                                   std::to_string(ci),
                               placement);
            }
        }
    }
    // Room placements are authored exclusively by mounted Stage slot claims.
    // Retired Room/Interactable hotspot arrays are not independent graph owners;
    // Input Regions live on Stage nodes or Interactable presentation.
    const std::array<std::pair<std::string_view, std::string_view>, 2> groups = {
        {{"exits", "room-exit"},
         {"features", family == "rooms" ? "room-feature" : "interactable-feature"}}};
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
    bool present = true;
    std::string input;
    bool valid = false;
    Json record;
    Builder graph;
    std::map<std::string, std::string> text_inputs;
};

RecordGraphContribution record_contribution(const std::string& owner,
                                            const RoomSessionSnapshot& state)
{
    count_validation_work<WorkCounter::GraphRecordContributions>();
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
    if (family == "rooms")
        for (const char* field : {"/settings/display", "/settings/accessibility",
                                  "/settings/ui/systemLayouts/game-hud"})
            result.graph.edge(key, project_key(field), "/" + owner, field, "explicit-ref");
    if (family == "dialogues")
        for (const char* field :
             {"/settings/ui/systemLayouts/dialogue", "/settings/dialogueLineMetaShape"})
            result.graph.edge(key, project_key(field), "/" + owner, field, "explicit-ref");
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

void canonicalize_source_maps(Json& body)
{
    for (const auto* field : {"sourceRevisions", "textSourceRevisions", "sourceOwners"}) {
        std::map<std::string, Json> ordered;
        for (const auto& item : body.at(field).object_range())
            ordered.emplace(item.key(), item.value());
        body[field] = Json::object();
        for (auto& [path, value] : ordered)
            body[field][path] = std::move(value);
    }
}

std::string diagnostic_order(const Json& issue)
{
    return issue.at("path").as<std::string>() + "|" + issue.at("code").as<std::string>() + "|" +
           issue.at("message").as<std::string>();
}

std::string occurrence_order(const Json& item)
{
    return item.at("sourceUrl").as<std::string>() + "|" + item.at("ownerPath").as<std::string>() +
           "|" + item.at("target").to_string() + "|" +
           std::to_string(item.at("line").as<std::size_t>()) + "|" +
           std::to_string(item.at("column").as<std::size_t>()) + "|" +
           item.at("classification").as<std::string>();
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

std::set<std::string> source_target_paths(const std::string& owner,
                                          const RecordGraphContribution& contribution)
{
    std::set<std::string> paths;
    if (!contribution.present || !contribution.record.is_object())
        return paths;
    if (owner.starts_with("assets/") || owner.starts_with("scripts/")) {
        if (const auto source = record_source_target(contribution); source && source->is_object()) {
            const auto path = member_string(*source, "path");
            if (!path.empty())
                paths.insert(path);
        }
    } else if (owner.starts_with("layouts/")) {
        for (const char* ext : {"lua", "rml", "rcss"})
            paths.insert("records/" + owner + "/layout." + ext);
    }
    return paths;
}
struct ManifestGraphContribution {
    bool valid = true;
    Builder graph;
    std::map<std::string, std::string> named_cursors;
};

struct TraitGraphContribution {
    bool valid = true;
    std::string input;
    Builder graph;
};

TraitGraphContribution trait_contribution(const std::optional<RoomSessionSnapshot>& state)
{
    TraitGraphContribution result;
    if (!state)
        return result;
    result.valid = state->valid;
    result.input = state->normalized_json;
    if (state->normalized_json.empty())
        return result;
    const auto value = Json::parse(state->normalized_json);
    if (value.is_object())
        for (const auto& trait : value.object_range()) {
            result.graph.node(trait_key(trait.key()), "/traits/" + escape_pointer(trait.key()),
                              trait.key());
            if (trait.value().is_object() && trait.value().contains("properties") &&
                trait.value().at("properties").is_array()) {
                const auto& definitions = trait.value().at("properties");
                for (std::size_t i = 0; i < definitions.size(); ++i) {
                    const auto property = member_string(definitions[i], "id");
                    if (property.empty())
                        continue;
                    const auto pointer = "/traits/" + escape_pointer(trait.key()) + "/properties/" +
                                         std::to_string(i);
                    result.graph.node(project_key(pointer), pointer, property);
                    result.graph.edge(trait_key(trait.key()), project_key(pointer), pointer,
                                      pointer, "trait-property");
                }
            }
        }
    return result;
}

void add_locale_typography(Builder& graph, const Json& config)
{
    if (config.contains("locales") && config.at("locales").is_object())
        for (const auto& locale : config.at("locales").object_range()) {
            const auto path = "/localization/locales/" + escape_pointer(locale.key());
            const auto key = project_key(path);
            graph.node(key, path, std::string(locale.key()));
            if (!locale.value().contains("fontStack") || !locale.value().at("fontStack").is_array())
                continue;
            std::size_t index = 0;
            for (const auto& family : locale.value().at("fontStack").array_range()) {
                if (!family.is_string())
                    continue;
                const auto target =
                    "/typography/fontFamilies/" + escape_pointer(family.as<std::string>());
                graph.edge(key, project_key(target), path + "/fontStack/" + std::to_string(index++),
                           target, "typography-family");
            }
        }
}

ManifestGraphContribution manifest_contribution(const RoomSessionSnapshot& manifest)
{
    ManifestGraphContribution result;
    if (!manifest.valid)
        result.valid = false;
    if (!manifest.source_json.empty()) {
        try {
            const auto manifest_json = Json::parse(
                manifest.valid && !manifest.normalized_json.empty() ? manifest.normalized_json
                                                                    : manifest.source_json);
            for (const auto* field : {"settings", "project", "localization", "profiles", "unlocks",
                                      "profileProperties", "inputActions"}) {
                if (manifest_json.contains(field)) {
                    result.graph.node(project_key("/" + std::string(field)),
                                      "/" + std::string(field), field);
                    walk(manifest_json.at(field), "/" + std::string(field),
                         project_key("/" + std::string(field)), result.graph);
                }
            }
            // Every fixed Project setting has a stable path independent of
            // whether the authored YAML explicitly includes its default.
            for (const char* field :
                 {"/settings/display", "/settings/accessibility",
                  "/settings/ui/systemLayouts/game-hud", "/settings/ui/systemLayouts/pause-menu",
                  "/settings/ui/systemLayouts/dialogue", "/settings/dialogueLineMetaShape",
                  "/settings/inventory/defaultLayout",
                  "/settings/interaction/defaultVerbMenuLayout", "/localization/defaultLocale",
                  "/localization/sourceLocale", "/interactableInstances"}) {
                result.graph.node(project_key(field), field, field);
            }
            if (manifest_json.contains("entrypoint")) {
                const auto& entry = manifest_json.at("entrypoint");
                const auto family = member_string(entry, "kind");
                const auto id = member_string(entry, "id");
                result.graph.node(project_key("/entrypoint"), "/entrypoint", "Entry point");
                const auto collection = family == "room"       ? "rooms"
                                        : family == "scene"    ? "scenes"
                                        : family == "dialogue" ? "dialogues"
                                                               : "";
                if (*collection && !id.empty())
                    result.graph.edge(
                        project_key("/entrypoint"), record_key(collection, id), "/entrypoint",
                        "/" + std::string(collection) + "/" + escape_pointer(id), "entrypoint");
            }
            if (manifest_json.contains("bootstrapModule")) {
                result.graph.node(project_key("/bootstrapModule"), "/bootstrapModule",
                                  "Bootstrap module");
                walk(manifest_json.at("bootstrapModule"), "/bootstrapModule",
                     project_key("/bootstrapModule"), result.graph);
            }
            if (manifest_json.contains("sessionStages")) {
                result.graph.node(project_key("/sessionStages"), "/sessionStages",
                                  "Session Stages");
                walk(manifest_json.at("sessionStages"), "/sessionStages",
                     project_key("/sessionStages"), result.graph);
            }
        } catch (...) {
            result.valid = false;
        }
    }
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
                    result.graph.node(project_key(pointer), pointer, id);
                    result.named_cursors[id] = pointer;
                }
            }
        }
    }
    return result;
}

struct TextGraphEnvironment {
    const Builder& environment;
    const std::map<std::string, std::string>& named_cursors;
    const std::map<std::string, std::vector<Json>>& source_targets;
    const std::map<std::string, std::string>& message_ids;
    const std::set<std::string>& locales;
    const std::string& source_locale;
};

struct TextGraphContribution {
    bool present = true;
    std::string revision;
    bool complete = true;
    std::set<std::string> owners;
    std::set<std::string> cursor_keys, path_keys, message_keys, literal_keys;
    Json bindings;
    Builder graph;
    Json occurrences = Json::array();
};

// Capture only lookup results the source recognizers actually consume,
// including absent/ambiguous targets and owner existence. This makes changes
// to unrelated record labels, localization entries or source paths irrelevant.
Json text_graph_bindings(const TextGraphContribution& contribution,
                         const TextGraphEnvironment& context)
{
    Json bindings = Json::object();
    for (const auto& owner : contribution.owners) {
        const auto split = owner.find('/');
        if (split != std::string::npos && collection_known(owner.substr(0, split)))
            bindings["owners"][owner] = context.environment.node_keys.contains(
                record_key(owner.substr(0, split), owner.substr(split + 1)).to_string());
    }
    for (const auto& name : contribution.cursor_keys)
        if (const auto found = context.named_cursors.find(name);
            found != context.named_cursors.end())
            bindings["cursors"][name] = found->second;
    for (const auto& path : contribution.path_keys)
        if (const auto found = context.source_targets.find(path);
            found != context.source_targets.end()) {
            bindings["paths"][path] = Json::array();
            for (const auto& target : found->second)
                bindings["paths"][path].push_back(target);
        }
    for (const auto& name : contribution.message_keys)
        if (const auto found = context.message_ids.find(name); found != context.message_ids.end()) {
            bindings["messages"][name] = Json::object();
            bindings["messages"][name]["id"] = found->second;
            bindings["messages"][name]["realizations"] = Json::object();
            for (const auto& locale : context.locales)
                if (context.environment.node_keys.contains(
                        localization_key(locale, found->second).to_string()))
                    bindings["messages"][name]["realizations"][locale] =
                        locale == context.source_locale;
        }
    for (const auto& literal : contribution.literal_keys)
        if (const auto found = context.environment.identities.find(literal);
            found != context.environment.identities.end()) {
            bindings["literals"][literal] = Json::array();
            for (const auto& target : found->second)
                bindings["literals"][literal].push_back(target);
        }
    return bindings;
}

TextGraphContribution project_text_graph(const std::string& path, const SourceAnalysis& analysis,
                                         const std::set<std::string>& owners,
                                         const TextGraphEnvironment& context)
{
    count_validation_work<WorkCounter::GraphTextContributions>();
    TextGraphContribution result;
    result.revision = analysis.source_revision;
    result.complete = analysis.complete;
    result.owners = owners;
    if (owners.empty()) {
        result.bindings = Json::object();
        return result;
    }
    for (const auto& cursor : analysis.cursors)
        result.cursor_keys.insert(cursor.name);
    for (const auto& reference : analysis.recognized_references)
        if (reference.collection == "cursor")
            result.cursor_keys.insert(reference.id);
    for (const auto& reference : analysis.references)
        if (reference.target.starts_with("project:/"))
            result.path_keys.insert(reference.target.substr(sizeof("project:/") - 1));
    for (const auto& message : analysis.messages)
        if (message.lua_call && message.kind == "named")
            result.message_keys.insert(message.source);
    for (const auto& literal : analysis.lua_literals)
        result.literal_keys.insert(literal.value);
    result.bindings = text_graph_bindings(result, context);
    const auto& [environment, named_cursors, source_targets, message_ids, locales, source_locale] =
        context;
    for (const auto& cursor : analysis.cursors) {
        const auto found = named_cursors.find(cursor.name);
        if (found == named_cursors.end())
            continue; // system cursors are not named Project references
        const auto target = project_key(found->second);
        for (const auto& owner : owners) {
            const auto slash = owner.find('/');
            if (slash == std::string::npos || !collection_known(owner.substr(0, slash)))
                continue;
            const auto source_key = record_key(owner.substr(0, slash), owner.substr(slash + 1));
            if (!environment.node_keys.contains(source_key.to_string()))
                continue;
            result.graph.edge(source_key, target, "/" + owner, found->second,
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
            result.occurrences.push_back(std::move(occurrence));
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
        } else if (reference.collection == "textStyles" &&
                   reference.recognized_by == "noveltea.stage-controller-resource") {
            target_path = "/typography/styles/" + escape_pointer(reference.id);
            target = project_key(target_path);
        } else if (collection_known(reference.collection)) {
            target = record_key(reference.collection, reference.id);
            target_path = "/" + reference.collection + "/" + escape_pointer(reference.id);
        } else
            continue;
        bool recognized = false;
        for (const auto& owner : owners) {
            const auto slash = owner.find('/');
            if (slash == std::string::npos || !collection_known(owner.substr(0, slash)))
                continue;
            const bool imports = reference.recognized_by == "noveltea.script-module-import" ||
                                 reference.recognized_by == "noveltea.room-hook-module" ||
                                 reference.recognized_by == "noveltea.stage-hook-module";
            if (imports && !owner.starts_with("scripts/"))
                continue;
            const auto source_key = record_key(owner.substr(0, slash), owner.substr(slash + 1));
            if (!environment.node_keys.contains(source_key.to_string()))
                continue;
            recognized = true;
            result.graph.edge(
                source_key, target, "/" + owner, target_path, "lua-recognized-reference", "blocked",
                imports                                              ? "lua-import"
                : reference.recognized_by == "noveltea.stages.mount" ? "lua-stage-mount"
                                                                     : "lua-identity");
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
            if (!path.starts_with("inline/") && owners.size() == 1 && reference.expected_text &&
                reference.end_utf16 <= analysis.source_text.size() &&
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
            result.occurrences.push_back(std::move(occurrence));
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
            result.graph.diagnostic("/" + path, "native.graph.ambiguous_source_target",
                                    "Recognized Project text path resolves to multiple records.");
            continue;
        }
        const auto& target = found->second.front();
        const auto target_path = "/" + member_string(target, "collection") + "/" +
                                 escape_pointer(member_string(target, "id"));
        for (const auto& owner : owners) {
            const auto split = owner.find('/');
            if (split == std::string::npos || !collection_known(owner.substr(0, split)))
                continue;
            const auto origin = record_key(owner.substr(0, split), owner.substr(split + 1));
            if (!environment.node_keys.contains(origin.to_string()))
                continue;
            result.graph.edge(origin, target, "/" + owner, target_path,
                              "source-recognized-reference", "blocked", reference.kind);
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
            result.occurrences.push_back(std::move(occurrence));
        }
    }
    // Query-state dependencies have a separate aggregate edge from tooling
    // occurrences. They invalidate focused previews without promoting an
    // arbitrary lexical match to an executable or resource dependency.
    for (const auto& query : analysis.focused_queries) {
        if (query.kind == "location" || query.kind == "draft" ||
            !collection_known(query.collection))
            continue;
        const auto target = record_key(query.collection, query.id);
        if (!environment.node_keys.contains(target.to_string()))
            continue;
        const auto target_path = "/" + query.collection + "/" + escape_pointer(query.id);
        for (const auto& owner : owners) {
            const auto split = owner.find('/');
            if (split == owner.npos || !collection_known(owner.substr(0, split)))
                continue;
            const auto origin = record_key(owner.substr(0, split), owner.substr(split + 1));
            if (environment.node_keys.contains(origin.to_string()))
                result.graph.edge(origin, target, "/" + owner + "/@focused-query", target_path,
                                  "lua-recognized-reference", "blocked", "lua-focused-query");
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
        for (const auto& owner : owners) {
            const auto split = owner.find('/');
            if (split == std::string::npos || !collection_known(owner.substr(0, split)))
                continue;
            const auto source_key = record_key(owner.substr(0, split), owner.substr(split + 1));
            if (!environment.node_keys.contains(source_key.to_string()))
                continue;
            for (const auto& locale : locales) {
                const auto target = localization_key(locale, found->second);
                if (!environment.node_keys.contains(target.to_string()))
                    continue;
                const auto target_path =
                    locale == source_locale
                        ? "/localization/messages/" + escape_pointer(found->second) + "/source"
                        : "/localization/translations/" + escape_pointer(locale) + "/" +
                              escape_pointer(found->second);
                result.graph.edge(source_key, target, "/" + owner, target_path,
                                  "localization-text");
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
                if (!path.starts_with("inline/") && owners.size() == 1 &&
                    message.source_start_utf16 && message.source_end_utf16 &&
                    *message.source_end_utf16 <= analysis.source_text.size() &&
                    std::all_of(analysis.source_text.begin(),
                                analysis.source_text.begin() + *message.source_end_utf16,
                                [](unsigned char c) { return c < 128; })) {
                    const auto span = analysis.source_text.substr(*message.source_start_utf16,
                                                                  *message.source_end_utf16 -
                                                                      *message.source_start_utf16);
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
                result.occurrences.push_back(std::move(occurrence));
            }
        }
    }
    for (const auto& literal : analysis.lua_literals) {
        if (named_literal_starts.contains(literal.start_utf16) ||
            recognized_literal_starts.contains(literal.start_utf16))
            continue;
        const auto targets = environment.identities.find(literal.value);
        if (targets == environment.identities.end())
            continue;
        for (const auto& owner : owners)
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
                result.occurrences.push_back(std::move(occurrence));
            }
    }
    return result;
}

} // namespace

struct ProjectSession::ResidentSemanticGraph {
    bool valid = false;
    std::uint64_t revision = 0;
    std::uint64_t generation = 0;
    std::uint64_t source_generation = 0;
    std::uint64_t watch_epoch = 0;
    Json body;
    Json rebuilt_body;
    std::string encoded_body;
    std::string full_reply;
    std::optional<std::uint64_t> delta_base;
    std::string encoded_delta;
    std::map<std::string, std::string> supplemental_sources;
    std::map<std::string, RecordGraphContribution> records;
    ManifestGraphContribution manifest_graph;
    TraitGraphContribution trait_graph;
    struct LocalizationFragment {
        std::string identity;
        std::optional<Json> value;
        bool valid = false;
    };
    std::map<std::string, LocalizationFragment> localization_fragments;
    std::map<std::string, TextGraphContribution> text_contributions;
    std::map<std::string, std::set<std::string>> message_consumers, literal_consumers,
        cursor_consumers, path_consumers;
    Builder text_environment;
    std::map<std::string, std::string> named_cursors, message_ids;
    std::map<std::string, std::string> message_labels;
    bool has_localized_icon_candidates = false;
    std::map<std::string, std::set<std::string>> translation_ids;
    std::map<std::string, std::vector<Json>> source_targets;
    std::set<std::string> locales;
    std::string source_locale;
    std::set<std::string> nontext_edges;
    std::map<std::string, std::size_t> text_edge_counts;
    // The full builder deterministically chooses the first contributor for
    // equal edge IDs. Non-identical payload collisions require reassembly.
    std::set<std::string> ambiguous_edges;
    // Stable keyed assembly and reverse edges are retained independently of
    // the lazily serialized full response. A changed target need only revisit
    // the edges that name it.
    std::map<std::string, Json> nodes, edges;
    std::map<std::string, std::set<std::string>> incoming_edges;
    std::map<std::string, std::size_t> diagnostic_counts, occurrence_counts;
    std::set<std::string> incomplete;
    bool body_dirty = false;
    std::size_t full_body_size = 0;
    GraphProof proof;
    // Fixed-owner changes can alter the bindings of the same source as a
    // record edit in a single command. Defer source projection until all
    // final owner contributions are installed and publish one net delta.
    struct Batch {
        std::set<std::string> initial_incomplete;
        std::set<std::string> rebind_sources;
        std::vector<Json> changes;
    };
    std::optional<Batch> batch;
    bool force_full_readmission = false;

    static void index_text_keys(std::map<std::string, std::set<std::string>>& index,
                                const std::set<std::string>& keys, const std::string& path,
                                bool insert)
    {
        for (const auto& key : keys) {
            if (insert)
                index[key].insert(path);
            else if (const auto found = index.find(key); found != index.end()) {
                found->second.erase(path);
                if (found->second.empty())
                    index.erase(found);
            }
        }
    }

    void initialize_indexes()
    {
        nodes.clear();
        edges.clear();
        incoming_edges.clear();
        diagnostic_counts.clear();
        occurrence_counts.clear();
        text_edge_counts.clear();
        ambiguous_edges.clear();
        message_consumers.clear();
        literal_consumers.clear();
        cursor_consumers.clear();
        path_consumers.clear();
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
        for (const auto& item : body.at("occurrences").array_range())
            ++occurrence_counts[item.to_string()];
        for (const auto& [path, contribution] : text_contributions) {
            index_text_keys(message_consumers, contribution.message_keys, path, true);
            index_text_keys(literal_consumers, contribution.literal_keys, path, true);
            index_text_keys(cursor_consumers, contribution.cursor_keys, path, true);
            index_text_keys(path_consumers, contribution.path_keys, path, true);
            for (const auto& edge : contribution.graph.edges.array_range()) {
                const auto id = edge.at("id").as<std::string>();
                ++text_edge_counts[id];
                if (edges.at(id) != edge)
                    ambiguous_edges.insert(id);
            }
        }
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
        body["occurrences"] = Json::array();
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
        for (const auto& [encoded, count] : occurrence_counts) {
            const auto item = Json::parse(encoded);
            for (std::size_t i = 0; i < count; ++i)
                body["occurrences"].push_back(item);
        }
        for (const auto& owner : incomplete)
            body["incompleteOwners"].push_back(owner);
        sort_json_array(body["diagnostics"], diagnostic_order);
        sort_json_array(body["occurrences"], occurrence_order);
        canonicalize_source_maps(body);
        encoded_body = body.to_string();
        full_body_size = encoded_body.size();
        body_dirty = false;
    }

    // Preflight all shared indexes before committing a contribution change.
    bool apply_index_delta(Json& delta, Json removed_diagnostics, Json added_diagnostics)
    {
        const auto& removed_nodes = delta.at("nodes").at("removed");
        const auto& added_nodes = delta.at("nodes").at("added");
        const auto& removed_edges = delta.at("edges").at("removed");
        const auto& added_edges = delta.at("edges").at("added");
        const auto preflight = [](const auto& index, const Json& removed, const Json& added,
                                  const char* key) {
            std::set<std::string> removed_ids;
            std::set<std::string> added_ids;
            for (const auto& item : removed.array_range()) {
                const auto id = item.at(key).template as<std::string>();
                const auto previous = index.find(id);
                if (previous == index.end() || previous->second != item)
                    return false;
                removed_ids.insert(id);
            }
            for (const auto& item : added.array_range()) {
                const auto id = item.at(key).template as<std::string>();
                if (!added_ids.insert(id).second ||
                    (index.contains(id) && !removed_ids.contains(id)))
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

        return true;
    }

    bool
    replace_records(std::map<std::string, RecordGraphContribution>& replacements,
                    const std::map<std::string, SourceAnalysis>& analyses,
                    const std::map<std::string, std::set<std::string>>& text_owners,
                    const std::set<std::string>& changed_text_paths,
                    const std::map<std::string, std::optional<std::string>>& source_updates = {})
    {
        auto delta = empty_graph_delta();
        const auto append = [&](const char* name, const Json& changes) {
            for (const auto* operation : {"removed", "added"})
                for (const auto& item : changes.at(operation).array_range())
                    delta[name][operation].push_back(item);
        };
        Json removed_diagnostics = Json::array(), added_diagnostics = Json::array();
        std::set<std::string> affected_sources = changed_text_paths;
        if (batch)
            affected_sources.insert(batch->rebind_sources.begin(), batch->rebind_sources.end());
        std::set<std::string> ownership_paths = changed_text_paths;
        for (const auto& [owner, next] : replacements) {
            const auto found = records.find(owner);
            const RecordGraphContribution absent{.present = false};
            const auto& previous = found == records.end() ? absent : found->second;
            const auto old_targets = source_target_paths(owner, previous);
            const auto new_targets = source_target_paths(owner, next);
            std::set<std::string> changed_targets;
            std::set_symmetric_difference(old_targets.begin(), old_targets.end(),
                                          new_targets.begin(), new_targets.end(),
                                          std::inserter(changed_targets, changed_targets.end()));
            for (const auto& path : changed_targets) {
                const auto split = owner.find('/');
                const auto key = record_key(owner.substr(0, split), owner.substr(split + 1));
                auto& targets = source_targets[path];
                if (new_targets.contains(path)) {
                    targets.push_back(key);
                    std::sort(targets.begin(), targets.end(), [](const Json& a, const Json& b) {
                        return a.to_string() < b.to_string();
                    });
                } else {
                    std::erase(targets, key);
                    if (targets.empty())
                        source_targets.erase(path);
                }
                ownership_paths.insert(path);
                if (const auto consumers = path_consumers.find(path);
                    consumers != path_consumers.end())
                    affected_sources.insert(consumers->second.begin(), consumers->second.end());
            }
            append("nodes", array_delta(previous.graph.nodes, next.graph.nodes));
            append("edges", array_delta(previous.graph.edges, next.graph.edges));
            for (const auto& item : previous.graph.diagnostics.array_range())
                removed_diagnostics.push_back(item);
            for (const auto& item : next.graph.diagnostics.array_range())
                added_diagnostics.push_back(item);
            if (previous.present != next.present) {
                const auto split = owner.find('/');
                const auto id = owner.substr(split + 1);
                const auto key = record_key(owner.substr(0, split), id);
                auto& identities = text_environment.identities[id];
                if (next.present) {
                    text_environment.node_keys.insert(key.to_string());
                    identities.push_back(key);
                    std::sort(
                        identities.begin(), identities.end(),
                        [](const Json& a, const Json& b) { return a.to_string() < b.to_string(); });
                } else {
                    text_environment.node_keys.erase(key.to_string());
                    std::erase(identities, key);
                    if (identities.empty())
                        text_environment.identities.erase(id);
                }
                if (const auto consumers = literal_consumers.find(id);
                    consumers != literal_consumers.end())
                    affected_sources.insert(consumers->second.begin(), consumers->second.end());
            }
        }
        for (const auto* operation : {"removed", "added"})
            for (const auto& edge : delta.at("edges").at(operation).array_range())
                if (text_edge_counts.contains(edge.at("id").as<std::string>()))
                    return false;
        std::map<std::string, TextGraphContribution> text_replacements;
        for (const auto& path : affected_sources) {
            const auto previous = text_contributions.find(path);
            const auto analysis = analyses.find(path);
            const auto owners = text_owners.find(path);
            const std::set<std::string> empty;
            const auto& current_owners = owners == text_owners.end() ? empty : owners->second;
            if (analysis == analyses.end()) {
                if (previous != text_contributions.end())
                    text_replacements.emplace(path, TextGraphContribution{.present = false});
            } else if (previous == text_contributions.end() ||
                       previous->second.revision != analysis->second.source_revision ||
                       previous->second.owners != current_owners ||
                       previous->second.bindings !=
                           text_graph_bindings(previous->second, text_context()))
                text_replacements.emplace(path, project_text_graph(path, analysis->second,
                                                                   current_owners, text_context()));
        }
        const auto structural_edges = delta.at("edges");
        if (!replace_texts(text_replacements, delta, std::move(removed_diagnostics),
                           std::move(added_diagnostics)))
            return false;
        apply_source_updates(delta, source_updates);
        for (const auto& path : ownership_paths) {
            std::set<std::string> owners;
            if (const auto targets = source_targets.find(path); targets != source_targets.end())
                for (const auto& target : targets->second)
                    owners.insert("/" + member_string(target, "collection") + "/" +
                                  escape_pointer(member_string(target, "id")));
            if (const auto found = text_owners.find(path); found != text_owners.end())
                for (const auto& owner : found->second) {
                    const auto split = owner.find('/');
                    if (split != std::string::npos && collection_known(owner.substr(0, split)))
                        owners.insert("/" + owner.substr(0, split) + "/" +
                                      escape_pointer(owner.substr(split + 1)));
                }
            auto& values = body["sourceOwners"];
            if (owners.empty()) {
                if (values.contains(path)) {
                    values.erase(path);
                    delta["sourceOwners"]["removed"].push_back(path);
                }
            } else {
                auto next = Json::array();
                for (const auto& owner : owners)
                    next.push_back(owner);
                if (!values.contains(path) || values.at(path) != next) {
                    values[path] = next;
                    delta["sourceOwners"]["upserted"][path] = next;
                }
            }
        }
        for (const auto& edge : structural_edges.at("removed").array_range())
            nontext_edges.erase(edge.at("id").as<std::string>());
        for (const auto& edge : structural_edges.at("added").array_range())
            nontext_edges.insert(edge.at("id").as<std::string>());
        bool changed = false;
        for (const auto* name : {"nodes", "edges", "diagnostics", "occurrences"})
            changed |= !delta.at(name).at("removed").empty() || !delta.at(name).at("added").empty();
        for (const auto* name : {"sourceRevisions", "textSourceRevisions", "sourceOwners"})
            changed |=
                !delta.at(name).at("removed").empty() || !delta.at(name).at("upserted").empty();
        for (auto& [owner, next] : replacements) {
            const bool was_incomplete = incomplete.contains(owner);
            if (next.valid || !next.present)
                incomplete.erase(owner);
            else
                incomplete.insert(owner);
            changed |= was_incomplete != (next.present && !next.valid);
            if (next.present)
                records.insert_or_assign(owner, std::move(next));
            else
                records.erase(owner);
        }
        if (changed)
            publish_change(std::move(delta));
        return true;
    }

    bool apply_source_updates(Json& delta,
                              const std::map<std::string, std::optional<std::string>>& updates)
    {
        bool changed = false;
        for (const auto& [path, revision] : updates) {
            auto& values = body["sourceRevisions"];
            if (revision) {
                if (!values.contains(path) || values.at(path) != *revision) {
                    values[path] = *revision;
                    delta["sourceRevisions"]["upserted"][path] = *revision;
                    changed = true;
                }
            } else if (values.contains(path)) {
                values.erase(path);
                delta["sourceRevisions"]["removed"].push_back(path);
                changed = true;
            }
        }
        return changed;
    }

    void publish_change(Json delta)
    {
        if (batch) {
            batch->changes.push_back(std::move(delta));
            return;
        }
        delta["complete"] = incomplete.empty();
        delta["incompleteOwners"] = Json::array();
        for (const auto& owner : incomplete)
            delta["incompleteOwners"].push_back(owner);
        publish_delta(std::move(delta));
        ++generation;
        update_proof();
        body_dirty = true;
    }

    void begin_batch()
    {
        batch.emplace();
        batch->initial_incomplete = incomplete;
    }

    void abandon_batch()
    {
        // A preflight may have failed after a private intermediate update.
        // Never use that intermediate state as a published delta base.
        batch.reset();
        valid = false;
        force_full_readmission = true;
    }

    void finish_batch()
    {
        auto completed = std::move(*batch);
        batch.reset();
        auto delta = empty_graph_delta();
        bool changed = completed.initial_incomplete != incomplete;
        for (const auto* name : {"nodes", "edges", "occurrences", "diagnostics"}) {
            auto removed = Json::array(), added = Json::array();
            for (const auto& part : completed.changes) {
                for (const auto& item : part.at(name).at("removed").array_range())
                    removed.push_back(item);
                for (const auto& item : part.at(name).at("added").array_range())
                    added.push_back(item);
            }
            delta[name] = array_delta(removed, added);
            changed |= !delta.at(name).at("removed").empty() || !delta.at(name).at("added").empty();
        }
        // Fixed-owner steps only change structural evidence; the final
        // record/text step owns all source-map updates.
        for (const auto* name : {"sourceRevisions", "textSourceRevisions", "sourceOwners"})
            for (const auto& part : completed.changes) {
                const auto& value = part.at(name);
                if (value.at("removed").empty() && value.at("upserted").empty())
                    continue;
                if (!delta.at(name).at("removed").empty() || !delta.at(name).at("upserted").empty())
                    throw std::logic_error("Multiple source-map publishers in graph batch.");
                delta[name] = value;
                changed = true;
            }
        if (changed)
            publish_change(std::move(delta));
    }

    bool collect_rebindings(const std::set<std::string>& paths,
                            const std::map<std::string, SourceAnalysis>& analyses,
                            std::map<std::string, TextGraphContribution>& replacements)
    {
        if (batch) {
            batch->rebind_sources.insert(paths.begin(), paths.end());
            return true;
        }
        for (const auto& path : paths) {
            const auto& previous = text_contributions.at(path);
            const auto analysis = analyses.find(path);
            if (analysis == analyses.end() || analysis->second.source_revision != previous.revision)
                return false;
            if (previous.bindings != text_graph_bindings(previous, text_context()))
                replacements.emplace(path, project_text_graph(path, analysis->second,
                                                              previous.owners, text_context()));
        }
        return true;
    }

    TextGraphEnvironment text_context() const
    {
        return {text_environment, named_cursors, source_targets,
                message_ids,      locales,       source_locale};
    }

    bool replace_texts(std::map<std::string, TextGraphContribution>& replacements, Json& delta,
                       Json old_diagnostics = Json::array(), Json new_diagnostics = Json::array())
    {
        // Edges can be shared between multiple sources. Accumulate the net
        // multiplicity change across the entire transaction before deciding
        // which aggregate edges actually appear or disappear.
        std::map<std::string, int> count_changes;
        std::map<std::string, Json> new_edges;
        Json old_occurrences = Json::array(), new_occurrences = Json::array();
        for (const auto& [path, next] : replacements) {
            const auto found = text_contributions.find(path);
            const TextGraphContribution absent{.present = false};
            const auto& previous = found == text_contributions.end() ? absent : found->second;
            const auto changes = array_delta(previous.graph.edges, next.graph.edges);
            for (const auto& edge : changes.at("removed").array_range()) {
                const auto id = edge.at("id").as<std::string>();
                if (!text_edge_counts.contains(id) || ambiguous_edges.contains(id))
                    return false;
                --count_changes[id];
            }
            for (const auto& edge : changes.at("added").array_range()) {
                const auto id = edge.at("id").as<std::string>();
                const auto existing = edges.find(id);
                // Preserve the canonical winner of the full builder.
                if ((existing != edges.end() && existing->second != edge) ||
                    (new_edges.contains(id) && new_edges.at(id) != edge))
                    return false;
                ++count_changes[id];
                new_edges.insert_or_assign(id, edge);
            }
            for (const auto& item : previous.occurrences.array_range())
                old_occurrences.push_back(item);
            for (const auto& item : next.occurrences.array_range())
                new_occurrences.push_back(item);
            for (const auto& item : previous.graph.diagnostics.array_range())
                old_diagnostics.push_back(item);
            for (const auto& item : next.graph.diagnostics.array_range())
                new_diagnostics.push_back(item);
        }
        for (const auto& [id, change] : count_changes) {
            const auto previous = text_edge_counts.contains(id) ? text_edge_counts.at(id) : 0;
            if (change < 0 && previous < static_cast<std::size_t>(-change))
                return false;
            const auto next = change < 0 ? previous - static_cast<std::size_t>(-change)
                                         : previous + static_cast<std::size_t>(change);
            if (!nontext_edges.contains(id)) {
                if (previous != 0 && next == 0)
                    delta["edges"]["removed"].push_back(edges.at(id));
                if (previous == 0 && next != 0)
                    delta["edges"]["added"].push_back(new_edges.at(id));
            }
        }
        delta["occurrences"] = array_delta(old_occurrences, new_occurrences);
        std::map<std::string, std::size_t> removed_occurrences;
        for (const auto& item : delta.at("occurrences").at("removed").array_range())
            ++removed_occurrences[item.to_string()];
        for (const auto& [encoded, count] : removed_occurrences) {
            const auto retained = occurrence_counts.find(encoded);
            if (retained == occurrence_counts.end() || retained->second < count)
                return false;
        }
        if (!apply_index_delta(delta, std::move(old_diagnostics), std::move(new_diagnostics)))
            return false;
        for (const auto& [id, change] : count_changes) {
            auto& count = text_edge_counts[id];
            if (change < 0)
                count -= static_cast<std::size_t>(-change);
            else
                count += static_cast<std::size_t>(change);
            if (count == 0)
                text_edge_counts.erase(id);
        }
        for (const auto& [encoded, count] : removed_occurrences) {
            auto retained = occurrence_counts.find(encoded);
            retained->second -= count;
            if (retained->second == 0)
                occurrence_counts.erase(retained);
        }
        for (const auto& item : delta.at("occurrences").at("added").array_range())
            ++occurrence_counts[item.to_string()];
        for (auto& [path, next] : replacements) {
            const auto found = text_contributions.find(path);
            if (next.complete || !next.present)
                incomplete.erase(path);
            else
                incomplete.insert(path);
            if (!next.present) {
                body["textSourceRevisions"].erase(path);
                delta["textSourceRevisions"]["removed"].push_back(path);
            } else if (found == text_contributions.end() ||
                       found->second.revision != next.revision) {
                body["textSourceRevisions"][path] = next.revision;
                delta["textSourceRevisions"]["upserted"][path] = next.revision;
            }
            if (found != text_contributions.end()) {
                index_text_keys(message_consumers, found->second.message_keys, path, false);
                index_text_keys(literal_consumers, found->second.literal_keys, path, false);
                index_text_keys(cursor_consumers, found->second.cursor_keys, path, false);
                index_text_keys(path_consumers, found->second.path_keys, path, false);
            }
            index_text_keys(message_consumers, next.message_keys, path, true);
            index_text_keys(literal_consumers, next.literal_keys, path, true);
            index_text_keys(cursor_consumers, next.cursor_keys, path, true);
            index_text_keys(path_consumers, next.path_keys, path, true);
            if (next.present)
                text_contributions.insert_or_assign(path, std::move(next));
            else
                text_contributions.erase(path);
        }
        return true;
    }

    bool replace_text(const std::string& path, const SourceAnalysis& analysis)
    {
        const auto found = text_contributions.find(path);
        if (found == text_contributions.end())
            return false;
        if (found->second.revision == analysis.source_revision)
            return true;
        std::map<std::string, TextGraphContribution> replacements;
        replacements.emplace(
            path, project_text_graph(path, analysis, found->second.owners, text_context()));
        auto delta = empty_graph_delta();
        if (!replace_texts(replacements, delta))
            return false;
        publish_change(std::move(delta));
        return true;
    }

    bool replace_manifest(const RoomSessionSnapshot& state,
                          const std::map<std::string, SourceAnalysis>& analyses,
                          const std::map<std::string, std::optional<std::string>>& updates = {})
    {
        if (has_localized_icon_candidates)
            return false;
        auto next = manifest_contribution(state);
        auto delta = empty_graph_delta();
        delta["nodes"] = array_delta(manifest_graph.graph.nodes, next.graph.nodes);
        delta["edges"] = array_delta(manifest_graph.graph.edges, next.graph.edges);
        const auto structural_edges = delta.at("edges");
        for (const auto* operation : {"removed", "added"})
            for (const auto& edge : structural_edges.at(operation).array_range())
                if (text_edge_counts.contains(edge.at("id").as<std::string>()))
                    return false;
        std::set<std::string> affected_sources;
        const auto mark = [&](const std::string& name) {
            if (const auto consumers = cursor_consumers.find(name);
                consumers != cursor_consumers.end())
                affected_sources.insert(consumers->second.begin(), consumers->second.end());
        };
        for (const auto& [name, pointer] : named_cursors)
            if (!next.named_cursors.contains(name) || next.named_cursors.at(name) != pointer)
                mark(name);
        for (const auto& [name, pointer] : next.named_cursors)
            if (!named_cursors.contains(name) || named_cursors.at(name) != pointer)
                mark(name);
        for (const auto& node : delta.at("nodes").at("removed").array_range())
            text_environment.node_keys.erase(node.at("keyText").as<std::string>());
        for (const auto& node : delta.at("nodes").at("added").array_range())
            text_environment.node_keys.insert(node.at("keyText").as<std::string>());
        named_cursors = next.named_cursors;
        std::map<std::string, TextGraphContribution> replacements;
        if (!collect_rebindings(affected_sources, analyses, replacements))
            return false;
        if (!replace_texts(replacements, delta, manifest_graph.graph.diagnostics,
                           next.graph.diagnostics))
            return false;
        for (const auto& edge : structural_edges.at("removed").array_range())
            nontext_edges.erase(edge.at("id").as<std::string>());
        for (const auto& edge : structural_edges.at("added").array_range())
            nontext_edges.insert(edge.at("id").as<std::string>());
        bool changed = manifest_graph.valid != next.valid;
        for (const auto* name : {"nodes", "edges", "occurrences", "diagnostics"})
            changed |= !delta.at(name).at("removed").empty() || !delta.at(name).at("added").empty();
        if (next.valid)
            incomplete.erase("project");
        else
            incomplete.insert("project");
        manifest_graph = std::move(next);
        changed |= apply_source_updates(delta, updates);
        if (changed)
            publish_change(std::move(delta));
        return true;
    }

    bool replace_traits(const std::optional<RoomSessionSnapshot>& state,
                        const std::map<std::string, std::optional<std::string>>& updates = {})
    {
        auto next = trait_contribution(state);
        auto delta = empty_graph_delta();
        delta["nodes"] = array_delta(trait_graph.graph.nodes, next.graph.nodes);
        delta["edges"] = array_delta(trait_graph.graph.edges, next.graph.edges);
        for (const auto* operation : {"removed", "added"})
            for (const auto& edge : delta.at("edges").at(operation).array_range())
                if (text_edge_counts.contains(edge.at("id").as<std::string>()))
                    return false;
        if (!apply_index_delta(delta, Json::array(), Json::array()))
            return false;
        for (const auto& edge : delta.at("edges").at("removed").array_range())
            nontext_edges.erase(edge.at("id").as<std::string>());
        for (const auto& edge : delta.at("edges").at("added").array_range())
            nontext_edges.insert(edge.at("id").as<std::string>());
        for (const auto& node : delta.at("nodes").at("removed").array_range())
            text_environment.node_keys.erase(node.at("keyText").as<std::string>());
        for (const auto& node : delta.at("nodes").at("added").array_range())
            text_environment.node_keys.insert(node.at("keyText").as<std::string>());
        bool changed = trait_graph.valid != next.valid;
        for (const auto* field : {"nodes", "edges", "diagnostics"})
            changed |=
                !delta.at(field).at("removed").empty() || !delta.at(field).at("added").empty();
        if (next.valid)
            incomplete.erase("traits");
        else
            incomplete.insert("traits");
        trait_graph = std::move(next);
        changed |= apply_source_updates(delta, updates);
        if (changed)
            publish_change(std::move(delta));
        return true;
    }

    // A catalog or translation chunk owns localization realizations; the
    // reverse named-message index identifies exactly which analyzed sources
    // must be rebound when those realizations change.
    bool replace_localization(const std::string& path,
                              const std::optional<RoomSessionSnapshot>& state,
                              const std::map<std::string, SourceAnalysis>& analyses,
                              const std::map<std::string, std::optional<std::string>>& updates = {})
    {
        const bool catalog = path == "i18n/messages.yaml";
        constexpr std::string_view prefix = "i18n/locales/";
        if (!catalog && (!path.starts_with(prefix) || !path.ends_with(".yaml")))
            return false;
        const auto locale =
            catalog ? std::string{} : path.substr(prefix.size(), path.size() - prefix.size() - 5);
        if (!catalog && (!locales.contains(locale) || locale == source_locale))
            return false;
        std::optional<Json> parsed;
        if (state) {
            try {
                parsed = Json::parse(state->source_json);
            } catch (const std::exception&) {
                // Match the cold projection: an unreadable owner contributes
                // no realizations and carries a scoped graph diagnostic.
            }
        }
        const auto value = parsed && parsed->is_object() ? *parsed : Json::object();
        const bool was_incomplete = incomplete.contains(path);
        const bool now_incomplete = state ? !state->valid || !parsed : catalog;
        Builder unreadable;
        unreadable.diagnostic("/" + path, "native.graph.invalid_localization_source",
                              "Cannot parse this localized Project source.", "error");
        const auto old_fragment = localization_fragments.find(path);
        // Icon operands have their own source-owned edges. Reassemble only when
        // their contribution changes; ordinary translation edits keep using the
        // resident graph's incremental localization path.
        if ((catalog && has_localized_icon_candidates) ||
            (old_fragment != localization_fragments.end() && old_fragment->second.value &&
             old_fragment->second.value->to_string().find("[icon=") != std::string::npos) ||
            value.to_string().find("[icon=") != std::string::npos)
            return false;
        const bool was_unreadable = old_fragment != localization_fragments.end() &&
                                    !old_fragment->second.identity.empty() &&
                                    !old_fragment->second.value && !old_fragment->second.valid &&
                                    was_incomplete;
        std::set<std::string> changed_ids, changed_keys;
        auto next_labels = message_labels;
        auto next_ids = message_ids;
        std::set<std::string> next_translations;
        if (catalog) {
            next_labels.clear();
            next_ids.clear();
            if (value.contains("messages") && value.at("messages").is_object())
                for (const auto& entry : value.at("messages").object_range()) {
                    const auto key = member_string(entry.value(), "key");
                    if (!key.empty()) {
                        next_labels[entry.key()] = key;
                        next_ids[key] = entry.key();
                    }
                }
            for (const auto& [id, key] : message_labels)
                if (!next_labels.contains(id) || next_labels.at(id) != key) {
                    changed_ids.insert(id);
                    changed_keys.insert(key);
                }
            for (const auto& [id, key] : next_labels)
                if (!message_labels.contains(id) || message_labels.at(id) != key) {
                    changed_ids.insert(id);
                    changed_keys.insert(key);
                }
            for (const auto& [key, id] : message_ids)
                if (!next_ids.contains(key) || next_ids.at(key) != id)
                    changed_keys.insert(key);
            for (const auto& [key, id] : next_ids)
                if (!message_ids.contains(key) || message_ids.at(key) != id)
                    changed_keys.insert(key);
        } else {
            for (const auto& entry : value.object_range())
                next_translations.insert(entry.key());
            const auto previous = translation_ids.find(locale);
            const std::set<std::string> empty;
            const auto& old_ids = previous == translation_ids.end() ? empty : previous->second;
            std::set_symmetric_difference(old_ids.begin(), old_ids.end(), next_translations.begin(),
                                          next_translations.end(),
                                          std::inserter(changed_ids, changed_ids.end()));
            for (const auto& id : changed_ids)
                if (message_labels.contains(id))
                    changed_keys.insert(message_labels.at(id));
        }

        auto delta = empty_graph_delta();
        for (const auto& id : changed_ids) {
            for (const auto& lang : locales) {
                if (!catalog && lang != locale)
                    continue;
                const auto key = localization_key(lang, id);
                const auto identity = key.to_string();
                const auto existing = nodes.find(identity);
                const auto label = next_labels.find(id);
                const auto translations = translation_ids.find(lang);
                const bool translated = !catalog && lang == locale
                                            ? next_translations.contains(id)
                                            : translations != translation_ids.end() &&
                                                  translations->second.contains(id);
                Builder next;
                if (label != next_labels.end() && (lang == source_locale || translated))
                    next.node(key,
                              lang == source_locale
                                  ? "/localization/messages/" + escape_pointer(id) + "/source"
                                  : "/localization/translations/" + escape_pointer(lang) + "/" +
                                        escape_pointer(id),
                              label->second);
                if (existing != nodes.end() && !next.nodes.empty() &&
                    existing->second == next.nodes[0])
                    continue;
                if (existing != nodes.end()) {
                    delta["nodes"]["removed"].push_back(existing->second);
                    text_environment.node_keys.erase(identity);
                }
                if (!next.nodes.empty()) {
                    delta["nodes"]["added"].push_back(next.nodes[0]);
                    text_environment.node_keys.insert(identity);
                }
            }
        }
        message_ids = std::move(next_ids);
        std::set<std::string> affected_sources;
        for (const auto& key : changed_keys)
            if (const auto consumers = message_consumers.find(key);
                consumers != message_consumers.end())
                affected_sources.insert(consumers->second.begin(), consumers->second.end());
        std::map<std::string, TextGraphContribution> replacements;
        if (!collect_rebindings(affected_sources, analyses, replacements))
            return false;
        if (!replace_texts(replacements, delta,
                           was_unreadable ? unreadable.diagnostics : Json::array(),
                           state && !parsed ? unreadable.diagnostics : Json::array()))
            return false;
        message_labels = std::move(next_labels);
        if (!catalog)
            translation_ids.insert_or_assign(locale, std::move(next_translations));
        if (state)
            localization_fragments.insert_or_assign(
                path, LocalizationFragment{"working:" + state->source_json, std::move(parsed),
                                           state->valid && parsed.has_value()});
        else
            localization_fragments.erase(path);
        if (now_incomplete)
            incomplete.insert(path);
        else
            incomplete.erase(path);
        bool changed = was_incomplete != now_incomplete;
        for (const auto* name : {"nodes", "edges", "occurrences", "diagnostics"})
            changed |= !delta.at(name).at("removed").empty() || !delta.at(name).at("added").empty();
        changed |= apply_source_updates(delta, updates);
        if (changed)
            publish_change(std::move(delta));
        return true;
    }

    bool replace_localization_config(const RoomSessionSnapshot& state,
                                     std::map<std::string, std::set<std::string>> next_translations,
                                     const std::map<std::string, SourceAnalysis>& analyses)
    {
        const auto value = Json::parse(state.source_json);
        // Locale additions, removals and source changes may re-own icon edges.
        for (const auto& [path, fragment] : localization_fragments)
            if (fragment.value && path != "i18n/project.yaml" &&
                fragment.value->to_string().find("[icon=") != std::string::npos)
                return false;
        const bool was_incomplete = incomplete.contains("i18n/project.yaml");
        const auto old_fragment = localization_fragments.find("i18n/project.yaml");
        // Unreadable raw configuration has a distinct diagnostic and may
        // change every locale. Readmit it through the conservative path.
        if (was_incomplete && old_fragment != localization_fragments.end() &&
            !old_fragment->second.value)
            return false;
        const auto next_source = member_string(value, "sourceLocale");
        std::set<std::string> next_locales;
        if (value.contains("locales") && value.at("locales").is_object())
            for (const auto& locale : value.at("locales").object_range())
                next_locales.insert(locale.key());
        std::set<std::string> affected_locales, changed_keys;
        std::set_symmetric_difference(locales.begin(), locales.end(), next_locales.begin(),
                                      next_locales.end(),
                                      std::inserter(affected_locales, affected_locales.end()));
        if (source_locale != next_source) {
            affected_locales.insert(source_locale);
            affected_locales.insert(next_source);
        }
        for (const auto& locale : affected_locales)
            if (incomplete.contains("i18n/locales/" + locale + ".yaml"))
                return false;
        auto delta = empty_graph_delta();
        Builder previous_typography, next_typography;
        if (old_fragment != localization_fragments.end() && old_fragment->second.value)
            add_locale_typography(previous_typography, *old_fragment->second.value);
        add_locale_typography(next_typography, value);
        delta["nodes"] = array_delta(previous_typography.nodes, next_typography.nodes);
        delta["edges"] = array_delta(previous_typography.edges, next_typography.edges);
        const auto structural_edges = delta.at("edges");
        for (const auto* operation : {"removed", "added"})
            for (const auto& edge : structural_edges.at(operation).array_range())
                if (text_edge_counts.contains(edge.at("id").as<std::string>()))
                    return false;
        for (const auto& node : delta.at("nodes").at("removed").array_range())
            text_environment.node_keys.erase(node.at("keyText").as<std::string>());
        for (const auto& node : delta.at("nodes").at("added").array_range())
            text_environment.node_keys.insert(node.at("keyText").as<std::string>());
        for (const auto& locale : affected_locales) {
            for (const auto& [id, label] : message_labels) {
                const auto key = localization_key(locale, id);
                const auto identity = key.to_string();
                const auto existing = nodes.find(identity);
                Builder next;
                const auto translated = next_translations.find(locale);
                if (next_locales.contains(locale) &&
                    (locale == next_source ||
                     (translated != next_translations.end() && translated->second.contains(id))))
                    next.node(key,
                              locale == next_source
                                  ? "/localization/messages/" + escape_pointer(id) + "/source"
                                  : "/localization/translations/" + escape_pointer(locale) + "/" +
                                        escape_pointer(id),
                              label);
                if (existing != nodes.end() && !next.nodes.empty() &&
                    existing->second == next.nodes[0])
                    continue;
                if (existing != nodes.end()) {
                    delta["nodes"]["removed"].push_back(existing->second);
                    text_environment.node_keys.erase(identity);
                    changed_keys.insert(label);
                }
                if (!next.nodes.empty()) {
                    delta["nodes"]["added"].push_back(next.nodes[0]);
                    text_environment.node_keys.insert(identity);
                    changed_keys.insert(label);
                }
            }
        }
        locales = std::move(next_locales);
        source_locale = next_source;
        translation_ids = std::move(next_translations);
        std::set<std::string> affected_sources;
        for (const auto& key : changed_keys)
            if (const auto consumers = message_consumers.find(key);
                consumers != message_consumers.end())
                affected_sources.insert(consumers->second.begin(), consumers->second.end());
        std::map<std::string, TextGraphContribution> replacements;
        if (!collect_rebindings(affected_sources, analyses, replacements))
            return false;
        if (!replace_texts(replacements, delta))
            return false;
        for (const auto& edge : structural_edges.at("removed").array_range())
            nontext_edges.erase(edge.at("id").as<std::string>());
        for (const auto& edge : structural_edges.at("added").array_range())
            nontext_edges.insert(edge.at("id").as<std::string>());
        localization_fragments.insert_or_assign(
            "i18n/project.yaml",
            LocalizationFragment{"working:" + state.source_json, value, state.valid});
        if (state.valid)
            incomplete.erase("i18n/project.yaml");
        else
            incomplete.insert("i18n/project.yaml");
        bool changed = was_incomplete != !state.valid;
        for (const auto* name : {"nodes", "edges", "occurrences", "diagnostics"})
            changed |= !delta.at(name).at("removed").empty() || !delta.at(name).at("added").empty();
        if (changed)
            publish_change(std::move(delta));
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
            // Cold proofs defer full JSON serialization until reply() is asked;
            // no client can request a delta from a generation it has not fetched.
            if (encoded_body.empty()) {
                encoded_body = body.to_string();
                full_body_size = encoded_body.size();
            }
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

void ProjectSession::advance_semantic_graph_after_inspect(const std::string& owner)
{
    if (!semantic_graph_ || !semantic_graph_->valid)
        return;
    auto& resident = *semantic_graph_;
    if (resident.watch_epoch != source_authority_->watch_epoch() ||
        resident.revision != working_revision_) {
        resident.valid = false;
        return;
    }
    // A reconciliation may have just admitted a previously uninspected
    // physical owner. Its pending source delta is processed by the external
    // transaction, rather than discarding the entire resident index here.
    if (resident.source_generation != source_authority_->revision_generation())
        return;
    if (!source_authority_->fence(false) || !graph_pending_text_paths_.empty()) {
        resident.valid = false;
        return;
    }
    const auto state = record_snapshot(owner);
    if (!state) {
        resident.valid = false;
        return;
    }
    if (owner == "traits") {
        resident.valid = resident.trait_graph.valid == state->valid &&
                         resident.trait_graph.input == state->normalized_json;
    } else if (owner == "i18n/project.yaml" || owner == "i18n/messages.yaml" ||
               owner.starts_with("i18n/locales/")) {
        const auto cached = resident.localization_fragments.find(owner);
        if (cached != resident.localization_fragments.end())
            resident.valid = cached->second.valid == state->valid && cached->second.value &&
                             *cached->second.value == Json::parse(state->source_json);
        else
            resident.valid = state->disk_source_revision == "absent" && state->valid;
    } else if (owner == "editor" || owner.starts_with("i18n/")) {
        // These owners contribute only saved source-revision evidence.
        return;
    } else {
        const auto retained = resident.records.find(owner);
        const bool valid = state->valid && !state->normalized_json.empty();
        resident.valid =
            retained != resident.records.end() && retained->second.valid == valid &&
            retained->second.input == (valid ? state->normalized_json : state->source_json);
    }
}

void ProjectSession::ensure_semantic_graph(std::uint64_t expected_revision)
{
    if (expected_revision != working_revision_)
        throw std::runtime_error("Stale native semantic graph working revision.");
    if (!semantic_graph_)
        semantic_graph_ = std::make_shared<ResidentSemanticGraph>();
    auto& resident = *semantic_graph_;
    if (resident.valid && resident.revision == expected_revision &&
        resident.source_generation == source_authority_->revision_generation() &&
        resident.watch_epoch == source_authority_->watch_epoch() &&
        source_authority_->fence(false)) {
        // Untracked dependencies do not inherit the monitored source proof.
        for (const auto& [path, revision] : resident.supplemental_sources)
            if (exact_source_revision(read_contained_source(root_, path)) != revision) {
                resident.valid = false;
                throw std::runtime_error("Native graph additional source changed: " + path);
            }
        if (resident.supplemental_sources.empty() || source_authority_->fence(false))
            return;
    }
    if (resident.valid && resident.revision == expected_revision &&
        resident.watch_epoch == source_authority_->watch_epoch() &&
        resident.source_generation != source_authority_->revision_generation() &&
        advance_semantic_graph_external()) {
        for (const auto& [path, revision] : resident.supplemental_sources)
            if (exact_source_revision(read_contained_source(root_, path)) != revision) {
                resident.valid = false;
                throw std::runtime_error("Native graph additional source changed: " + path);
            }
        if (source_authority_->fence(false))
            return;
    }
    resident.valid = false;
    if (!resident.force_full_readmission)
        resident.materialize_body();
    rebuild_semantic_graph(expected_revision);
    auto body = std::move(resident.rebuilt_body);
    resident.rebuilt_body = Json::null();
    body.erase("workingRevision");
    const auto epoch = source_authority_->watch_epoch();
    const bool continuous = !resident.force_full_readmission && resident.generation != 0 &&
                            resident.watch_epoch == epoch;
    if (!continuous || resident.body != body) {
        resident.delta_base.reset();
        resident.encoded_delta.clear();
        std::string encoded;
        if (continuous) {
            encoded = body.to_string();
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
    }
    // Even an evidence-identical rebuild may redistribute contributor
    // ownership. Refresh the private indexes independently of generation.
    resident.initialize_indexes();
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
    graph_pending_text_paths_.clear();
    graph_pending_source_revisions_.clear();
    graph_pending_asset_owners_.clear();
    resident.source_generation = source_authority_->revision_generation();
    resident.watch_epoch = epoch;
    resident.stamp(expected_revision);
    resident.valid = true;
    resident.force_full_readmission = false;
}

std::string ProjectSession::semantic_graph(std::uint64_t expected_revision,
                                           std::optional<std::uint64_t> known_generation)
{
    ensure_semantic_graph(expected_revision);
    return semantic_graph_->reply(known_generation);
}

ProjectSession::GraphProof ProjectSession::semantic_graph_proof(std::uint64_t expected_revision)
{
    try {
        ensure_semantic_graph(expected_revision);
        return semantic_graph_->proof;
    } catch (const std::exception&) {
        // A committed edit cannot be rolled back merely because a concurrent
        // external source write revoked graph publication authority.
        return {};
    }
}

ProjectSession::FocusedWorkingPreparation ProjectSession::prepare_focused_working(
    std::uint64_t expected_revision, std::string_view subject, std::string_view id,
    std::string_view locale, const std::set<std::string>& input_owners, bool interactive_editor,
    std::string_view sample_text, std::string_view dialogue_line)
{
    FocusedWorkingPreparation result;
    result.working_revision = working_revision_;
    // Expected admission failures are result values, not exceptions. The
    // standalone macOS host CLI has previously aborted while unwinding such
    // failures; keep them on the ordinary structured-diagnostic path.
    const auto reject = [&](std::string message) {
        result.error = std::move(message);
        result.project_json.clear();
        return std::move(result);
    };
    try {
        const bool text_style = subject == "text-style";
        const bool dialogue_speech = subject == "dialogue-speech";
        const bool inline_stage = subject == "stage" && id.starts_with("room:");
        std::string source_id(id);
        std::string inline_local;
        if (inline_stage) {
            const auto separator = id.find(':', 5);
            if (separator == id.npos || separator == 5 || separator + 1 == id.size() ||
                id.find(':', separator + 1) != id.npos)
                return reject("Invalid focused inline Stage identity.");
            source_id = std::string(id.substr(5, separator - 5));
            inline_local = std::string(id.substr(separator + 1));
        }
        const std::string collection = text_style                  ? "typography"
                                       : inline_stage              ? "rooms"
                                       : subject == "model"        ? "assets"
                                       : subject == "character"    ? "characters"
                                       : dialogue_speech           ? "dialogues"
                                       : subject == "material"     ? "materials"
                                       : subject == "stage"        ? "stages"
                                       : subject == "animation"    ? "animations"
                                       : subject == "composition"  ? "compositions"
                                       : subject == "layout"       ? "layouts"
                                       : subject == "room"         ? "rooms"
                                       : subject == "motion-track" ? "motion-tracks"
                                                                   : "";
        if (collection.empty() || id.empty() ||
            (subject != "composition" && subject != "stage" && subject != "model" &&
             subject != "character" && subject != "motion-track" && !input_owners.empty()))
            return reject("Unsupported focused Project subject or empty ID.");
        const auto proof = semantic_graph_proof(expected_revision);
        if (!proof.generation)
            return reject("Cannot establish focused Project graph generation.");
        result.graph_generation = proof.generation;
        const auto& graph = *semantic_graph_;
        const auto physical = source_authority_->scoped_revisions();
        if (!physical)
            return reject("Cannot establish focused Project source authority.");
        const auto owner_of = [](const Json& key) -> std::string {
            const auto kind = member_string(key, "kind");
            if (kind == "record")
                return member_string(key, "collection") + "/" + member_string(key, "id");
            if (kind == "nested")
                return member_string(key, "ownerCollection") + "/" + member_string(key, "ownerId");
            if (kind == "trait-definition")
                return "traits";
            if (kind == "project-field" && member_string(key, "path").starts_with("/typography"))
                return "typography";
            return {};
        };
        const auto record_pointer = [](const std::string& owner) {
            const auto split = owner.find('/');
            return split == owner.npos ? "/" + owner
                                       : "/" + owner.substr(0, split) + "/" +
                                             escape_pointer(owner.substr(split + 1));
        };
        const auto within = [](std::string_view path, std::string_view prefix) {
            return path == prefix || (path.starts_with(prefix) && path.size() > prefix.size() &&
                                      path[prefix.size()] == '/');
        };
        std::string admission_error;
        const auto pin_record = [&](const std::string& owner,
                                    std::string& error) -> std::optional<RoomSessionSnapshot> {
            if (deleted_records_.contains(owner)) {
                error = "Focused dependency was deleted: " + owner;
                return std::nullopt;
            }
            if (const auto working = records_.find(owner); working != records_.end())
                return working->second->snapshot();
            if (const auto saved = validation_records_.find(owner);
                saved != validation_records_.end())
                return saved->second->snapshot();
            error = "Focused dependency has no admitted source: " + owner;
            return std::nullopt;
        };
        const auto normalized_record = [&](const std::string& owner,
                                           std::string& error) -> std::optional<Json> {
            const auto state = pin_record(owner, error);
            if (!state)
                return std::nullopt;
            if (!state->valid || state->normalized_json.empty() ||
                !state->conflicting_paths.empty()) {
                error = "Invalid focused dependency: " + owner;
                return std::nullopt;
            }
            return Json::parse(state->normalized_json);
        };
        const AuthoringRecordResolver resolve_record =
            [&](std::string_view family, std::string_view record_id) -> std::optional<std::string> {
            try {
                std::string error;
                const auto record =
                    normalized_record(std::string(family) + "/" + std::string(record_id), error);
                return record ? std::optional<std::string>{record->to_string()} : std::nullopt;
            } catch (const std::exception&) {
                return std::nullopt;
            }
        };
        const auto ref_id = [](const Json& value) {
            if (value.is_string())
                return value.as<std::string>();
            return value.is_object() && value.contains("$ref")
                       ? member_string(value.at("$ref"), "id")
                       : std::string{};
        };
        const auto effective_record = [&](const std::string& family,
                                          const Json& record) -> std::optional<Json> {
            if (!record.contains("archetype") || ref_id(record.at("archetype")).empty())
                return record;
            const auto effective =
                validate_archetype_owner(family, record.to_string(), resolve_record);
            if (effective.effective_json.empty()) {
                admission_error = "Cannot resolve focused " + family + " Archetype.";
                return std::nullopt;
            }
            return Json::parse(effective.effective_json);
        };
        std::optional<Json> inline_record;
        std::string inline_source_path;
        std::string inline_message_path;
        std::string inline_owner;
        if (inline_stage) {
            inline_owner = "rooms/" + source_id;
            const auto record = normalized_record(inline_owner, admission_error);
            if (!record)
                return reject(admission_error);
            // A focused edit must identify a physically Room-owned definition,
            // not an inherited Stage or another record with the same local ID.
            const auto& data = record->at("data");
            if (data.contains("stages")) {
                std::size_t index = 0;
                for (const auto& mount : data.at("stages").array_range()) {
                    if (mount.contains("inline") &&
                        member_string(mount.at("inline"), "id") == inline_local) {
                        const auto normalized =
                            normalize_inline_stage_data(mount.at("inline").to_string());
                        if (!normalized.accepted || inline_record)
                            return reject("Invalid or duplicate focused inline Stage.");
                        inline_record = Json::object();
                        inline_record->insert_or_assign("id", inline_local);
                        inline_record->insert_or_assign("label", inline_local);
                        inline_record->insert_or_assign("data",
                                                        Json::parse(normalized.effective_json));
                        inline_source_path = record_pointer(inline_owner) + "/data/stages/" +
                                             std::to_string(index) + "/inline";
                        inline_message_path = record_pointer(inline_owner) + "/data/stages/@" +
                                              escape_pointer(inline_local) + "/inline";
                    }
                    ++index;
                }
            }
            if (!inline_record)
                return reject("Focused inline Stage does not exist: " + std::string(id));
            result.inline_stage_origin =
                FocusedWorkingPreparation::InlineStageOrigin{source_id, inline_local};
        }
        const auto root_key =
            text_style ? project_key("/typography/styles/" + escape_pointer(id)).to_string()
                       : record_key(collection, source_id).to_string();
        if (!graph.nodes.contains(root_key))
            return reject("Focused " + std::string(subject) +
                          " does not exist: " + std::string(id));
        // Traverse existing semantic edges by owner, including nested nodes.
        // Project text settings are an explicit static presentation root;
        // entrypoint, gameplay bootstrap and unrelated shell Layouts are not.
        result.owners.insert(text_style ? "typography" : collection + "/" + source_id);
        const auto dialogue_owner = dialogue_speech ? "dialogues/" + source_id : std::string{};
        std::optional<Json> dialogue_record;
        std::string dialogue_text_path;
        if (dialogue_speech) {
            const auto record = normalized_record(dialogue_owner, admission_error);
            if (!record)
                return reject(admission_error);
            for (const auto& block : record->at("data").at("blocks").array_range()) {
                if (member_string(block, "type") != "sequence")
                    continue;
                for (const auto& line : block.at("segments").array_range()) {
                    if (member_string(line, "type") != "line" ||
                        member_string(line, "id") != dialogue_line)
                        continue;
                    if (dialogue_record)
                        return reject("Focused Dialogue Line identity is ambiguous.");
                    const auto speaker_field = [](const Json& value, const char* key) {
                        return value.contains(key) && !value.at(key).is_null() ? &value.at(key)
                                                                               : nullptr;
                    };
                    const auto* speaker_ref = speaker_field(line, "speaker");
                    if (!speaker_ref)
                        speaker_ref = speaker_field(block, "defaultSpeaker");
                    if (!speaker_ref)
                        speaker_ref = speaker_field(record->at("data"), "defaultSpeaker");
                    const auto speaker = speaker_ref ? ref_id(*speaker_ref) : std::string{};
                    if (!speaker.empty())
                        result.owners.insert("characters/" + speaker);
                    dialogue_text_path = record_pointer(dialogue_owner) + "/data/blocks/@" +
                                         escape_pointer(member_string(block, "id")) +
                                         "/segments/@" + escape_pointer(dialogue_line) + "/text";
                    dialogue_record = *record;
                    auto& data = dialogue_record->at("data");
                    const auto selected =
                        Json::object({{"id", dialogue_line},
                                      {"type", "line"},
                                      {"text", line.at("text")},
                                      {"speaker", speaker_ref ? *speaker_ref : Json::null()}});
                    data = Json::object(
                        {{"blocks",
                          Json::array({Json::object({{"id", block.at("id")},
                                                     {"type", "sequence"},
                                                     {"segments", Json::array({selected})}})})}});
                }
            }
            if (!dialogue_record)
                return reject("Focused Dialogue Line does not exist.");
        }
        if (!deleted_records_.contains("typography") &&
            (records_.contains("typography") || validation_records_.contains("typography")))
            result.owners.insert("typography");
        for (const auto& owner : input_owners) {
            const auto split = owner.find('/');
            const auto family = owner.substr(0, split);
            if (split == owner.npos ||
                (family != "assets" && family != "materials" &&
                 (family != "motion-tracks" ||
                  (subject != "composition" && subject != "stage" && subject != "model")) &&
                 (subject != "composition" || family != "animations") &&
                 (subject != "stage" || inline_stage || family != "rooms")) ||
                !graph.nodes.contains(record_key(family, owner.substr(split + 1)).to_string()))
                return reject("Missing focused preview input dependency: " + owner);
            result.owners.insert(owner);
        }
        std::map<std::string, std::vector<const Json*>> outgoing;
        std::vector<const Json*> settings_edges;
        for (const auto& [_, edge] : graph.edges) {
            const auto owner = owner_of(edge.at("source"));
            if (inline_stage && owner == inline_owner &&
                !within(member_string(edge, "sourcePath"), inline_source_path))
                continue;
            if (!owner.empty())
                outgoing[owner].push_back(&edge);
            else if (within(member_string(edge, "sourcePath"), "/typography") ||
                     (interactive_editor &&
                      within(member_string(edge, "sourcePath"), "/settings/cursors")) ||
                     (interactive_editor && subject == "room" &&
                      within(member_string(edge, "sourcePath"),
                             "/settings/ui/systemLayouts/game-hud")) ||
                     (subject == "room" &&
                      (within(member_string(edge, "sourcePath"), "/bootstrapModule") ||
                       within(member_string(edge, "sourcePath"), "/settings/cursors") ||
                       (!interactive_editor &&
                        within(member_string(edge, "sourcePath"),
                               "/settings/presentation/roomNavigationTransition")))))
                settings_edges.push_back(&edge);
        }
        // Room predicates can observe the initial declared world, including
        // characters not listed in cast and inventory instances not listed
        // in Room presentation. These state roots are mandatory, unlike
        // the unrelated shell Layouts or authored gameplay entrypoint.
        Builder initial_world;
        std::set<std::string> presentation_owners;
        std::map<std::string, Json> query_records;
        if (subject == "room") {
            const auto selected_owner = "rooms/" + std::string(id);
            const auto selected_record = normalized_record(selected_owner, admission_error);
            if (!selected_record)
                return reject(admission_error);
            const auto selected = effective_record("rooms", *selected_record);
            if (!selected)
                return reject(admission_error);
            const auto& selected_data = selected->at("data");
            presentation_owners.insert(selected_owner);
            std::set<std::string> cast, placed_instances;
            // V1 Room presentation is owned by mounted Stages. Legacy Room
            // cast/occurrences are not sufficient to establish the focused
            // resource closure: retain complete Character presentation data
            // for Stage cast, and definitions for slot-claimed occupants.
            for (const auto& mount : selected_data.at("stages").array_range()) {
                Json stage;
                if (mount.contains("inline")) {
                    stage = mount.at("inline");
                } else if (mount.contains("stage")) {
                    const auto stage_id = ref_id(mount.at("stage"));
                    const auto record = normalized_record("stages/" + stage_id, admission_error);
                    if (!record)
                        return reject(admission_error);
                    stage = record->at("data");
                }
                if (stage.is_object() && stage.contains("cast"))
                    for (const auto& entry : stage.at("cast").array_range())
                        cast.insert(ref_id(entry.at("character")));
                if (mount.contains("slotClaims"))
                    for (const auto& claim : mount.at("slotClaims").array_range())
                        if (claim.contains("occupants"))
                            for (const auto& occupant : claim.at("occupants").array_range())
                                placed_instances.insert(ref_id(occupant.at("interactable")));
            }
            const auto in_room = [&](const Json& location) {
                return member_string(location, "kind") == "room" &&
                       ref_id(location.at("room")) == id;
            };
            for (const auto& [_, node] : graph.nodes) {
                const auto owner = owner_of(node.at("key"));
                if (owner.starts_with("characters/") || owner.starts_with("variables/") ||
                    owner == "traits")
                    result.owners.insert(owner);
                if (member_string(node.at("key"), "kind") != "record")
                    continue;
                if (owner.starts_with("characters/")) {
                    const auto character = normalized_record(owner, admission_error);
                    if (!character)
                        return reject(admission_error);
                    if (cast.contains(member_string(*character, "id")) ||
                        in_room(character->at("data").at("initialWorldState").at("location")))
                        presentation_owners.insert(owner);
                } else if (owner.starts_with("rooms/")) {
                    // Other valid Room identities are observable by arbitrary
                    // read-only property queries. An unrelated malformed Room
                    // is not admitted; a referenced one still fails closed.
                    const auto state = pin_record(owner, admission_error);
                    if (!state)
                        return reject(admission_error);
                    if (state->valid && !state->normalized_json.empty() &&
                        state->conflicting_paths.empty())
                        result.owners.insert(owner);
                }
            }
            const auto manifest = source_->snapshot();
            if (!manifest.valid || manifest.normalized_json.empty())
                return reject("Focused Room manifest is invalid.");
            const auto project = Json::parse(manifest.normalized_json);
            if (project.contains("interactableInstances")) {
                walk(project.at("interactableInstances"), "/interactableInstances",
                     project_key("/interactableInstances"), initial_world);
                for (const auto& instance : project.at("interactableInstances").object_range())
                    if (placed_instances.contains(std::string(instance.key())) ||
                        in_room(instance.value().at("location")))
                        presentation_owners.insert("interactables/" +
                                                   ref_id(instance.value().at("definition")));
            }
            // An Archetype used by a possible rendered occurrence must
            // retain its full configuration and all inherited resources.
            std::vector<std::string> visible(presentation_owners.begin(),
                                             presentation_owners.end());
            for (std::size_t i = 0; i < visible.size(); ++i) {
                const auto record = normalized_record(visible[i], admission_error);
                if (!record)
                    return reject(admission_error);
                const auto& configuration =
                    visible[i].starts_with("archetypes/") ? record->at("data") : *record;
                const auto field = visible[i].starts_with("archetypes/") ? "base" : "archetype";
                const auto archetype =
                    configuration.contains(field) ? ref_id(configuration.at(field)) : std::string{};
                if (!archetype.empty()) {
                    const auto owner = "archetypes/" + archetype;
                    if (presentation_owners.insert(owner).second)
                        visible.push_back(owner);
                }
            }
            for (const auto& edge : initial_world.edges.array_range())
                settings_edges.push_back(&edge);
        }
        std::vector<std::string> pending(result.owners.begin(), result.owners.end());
        std::set<std::string> identity_owners;
        std::map<std::string, std::set<std::string>> query_exits;
        const auto admit_edge = [&](const Json& edge) {
            // The host's scoped Room query-state projection consumes these
            // identities independently; never traverse their gameplay body
            // as a Stage/Layout resource dependency.
            if (member_string(edge, "sourcePath").ends_with("/@focused-query"))
                return true;
            if (member_string(edge, "role") == "lua-explicit-reference") {
                if (subject != "room" || !interactive_editor)
                    return true;
                const auto family = member_string(edge.at("target"), "collection");
                if (family != "rooms" && family != "characters" && family != "interactables" &&
                    family != "variables")
                    return true; // query-only identity is admitted below
                if (!graph.nodes.contains(edge.at("target").to_string()))
                    return true; // an Interactable query can address a manifest instance
            }
            const auto& target = edge.at("target");
            if (!graph.nodes.contains(target.to_string())) {
                admission_error =
                    "Missing focused dependency: " + member_string(edge, "targetPath");
                return false;
            }
            const auto owner = owner_of(target);
            // A retained Dialogue program is still structurally validated,
            // even though a focused Room never executes its entry lifecycle.
            // Its Character pose/profile references must resolve against
            // complete configurations, not the query-only template.
            if (subject == "room" &&
                ((owner.starts_with("characters/") &&
                  member_string(edge, "sourcePath").starts_with("/dialogues/")) ||
                 (owner.starts_with("archetypes/") &&
                  std::any_of(presentation_owners.begin(), presentation_owners.end(),
                              [&](const auto& visible) {
                                  return member_string(edge, "sourcePath")
                                      .starts_with(record_pointer(visible) + "/");
                              })))) {
                if (presentation_owners.insert(owner).second && query_records.erase(owner))
                    pending.push_back(owner);
            }
            if (subject == "room" && !presentation_owners.contains(owner) &&
                member_string(target, "kind") == "nested" &&
                member_string(target, "family") == "room-exit" &&
                query_exits[owner].insert(member_string(target, "id")).second) {
                // A static Stage cannot dispatch its input target, but the
                // compiled contract still checks the exact exit identity.
                // If its query-only Room was already projected, revisit it.
                if (query_records.erase(owner))
                    pending.push_back(owner);
            }
            // Static Stage previews never dispatch Input Regions or evaluate
            // Character world locations. A cast Character's initial Room
            // is an identity dependency, not a presentation dependency:
            // following it would pull unrelated Rooms and their Stages into
            // the single-Stage document (and can cycle back to its owner).
            // Focused Room documents still admit the world state below.
            if (subject != "room" && owner.starts_with("rooms/") &&
                (member_string(edge, "sourcePath").find("/inputRegion/target") !=
                     std::string::npos ||
                 (member_string(edge, "sourcePath").find("/inputRegions/") != std::string::npos &&
                  member_string(edge, "sourcePath").find("/target") != std::string::npos) ||
                 (member_string(edge, "sourcePath").starts_with("/characters/") &&
                  member_string(edge, "sourcePath").find("/initialWorldState/location/room") !=
                      std::string::npos))) {
                identity_owners.insert(owner);
                return true;
            }
            if (!owner.empty() && result.owners.insert(owner).second)
                pending.push_back(owner);
            return true;
        };
        for (const auto* edge : settings_edges)
            if (!admit_edge(*edge))
                return reject(admission_error);
        for (std::size_t i = 0; i < pending.size(); ++i) {
            const auto owner = pending[i];
            if (owner == dialogue_owner)
                continue;
            // Only the Stage mounts of a chosen Room context are presented.
            const bool room_context =
                subject == "stage" && owner.starts_with("rooms/") && input_owners.contains(owner);
            if (room_context ||
                (subject == "room" && !presentation_owners.contains(owner) &&
                 (owner.starts_with("rooms/") || owner.starts_with("characters/") ||
                  owner.starts_with("interactables/") || owner.starts_with("archetypes/")))) {
                // Only traverse retained state fields of query-only owners.
                // Their original bytes remain pinned, including inherited
                // Archetype sources. The compiled worker receives an
                // ordinary canonical configuration, not a partial record.
                auto normalized = normalized_record(owner, admission_error);
                if (!normalized)
                    return reject(admission_error);
                auto record = std::move(*normalized);
                const auto slash = owner.find('/');
                const auto family = owner.substr(0, slash);
                const auto record_id = owner.substr(slash + 1);
                if (family == "archetypes") {
                    const auto effective = validate_archetype_dependencies(
                        record_id, record.to_string(), resolve_record);
                    if (effective.effective_json.empty())
                        return reject("Cannot resolve focused query Archetype: " + owner);
                    const auto configuration = Json::parse(effective.effective_json);
                    focused_replace_archetype_data(record.at("data").at("overrides"),
                                                   focused_query_data(configuration.at("data")));
                } else {
                    const auto effective = effective_record(family, record);
                    if (!effective)
                        return reject(admission_error);
                    auto data = focused_query_data(effective->at("data"));
                    if (room_context) {
                        auto mounts = effective->at("data").at("stages");
                        for (auto& mount : mounts.array_range())
                            mount.erase("slotClaims");
                        data.insert_or_assign("stages", std::move(mounts));
                    }
                    if (family == "rooms" && query_exits.contains(owner))
                        for (const auto& exit : effective->at("data").at("exits").array_range()) {
                            if (!query_exits.at(owner).contains(member_string(exit, "id")))
                                continue;
                            auto identity = exit;
                            identity.insert_or_assign("condition",
                                                      Json::parse(R"({"kind":"always"})"));
                            identity.insert_or_assign("onRejected", Json::array());
                            identity.insert_or_assign("transition", Json::null());
                            data.at("exits").push_back(std::move(identity));
                        }
                    if (record.contains("archetype") && !ref_id(record.at("archetype")).empty()) {
                        auto override_data = data;
                        if (family == "characters")
                            override_data.erase("initialWorldState");
                        focused_replace_archetype_data(record.at("archetypeOverrides"),
                                                       override_data);
                    }
                    record.insert_or_assign("data", std::move(data));
                }
                Builder projected;
                const auto key = record_key(family, record_id);
                walk(record, record_pointer(owner), key, projected);
                if (family == "rooms" || family == "interactables")
                    collect_nested(record, family, record_id, projected);
                for (const auto& edge : projected.edges.array_range())
                    if (!admit_edge(edge))
                        return reject(admission_error);
                query_records.emplace(owner, std::move(record));
                continue;
            }
            if (const auto found = outgoing.find(pending[i]); found != outgoing.end())
                for (const auto* edge : found->second)
                    if (!admit_edge(*edge))
                        return reject(admission_error);
        }

        if (subject == "room" && interactive_editor) {
            // Exact typed lookup evidence is a detached identity dependency,
            // not an invitation to traverse the queried definition's gameplay
            // implementation. Host admission still filters to executable Room
            // sources and the selected compose hook.
            const auto add_query_definition = [&](const std::string& family,
                                                  const std::string& record_id) {
                if (family != "scenes" && family != "dialogues" && family != "verbs" &&
                    family != "interactions" && family != "maps")
                    return;
                const auto owner = family + "/" + record_id;
                if (result.owners.contains(owner) ||
                    !graph.nodes.contains(record_key(family, record_id).to_string()))
                    return;
                std::string error;
                const auto state = pin_record(owner, error);
                if (!state || !state->valid || state->normalized_json.empty() ||
                    !state->conflicting_paths.empty())
                    return;
                query_records.emplace(owner, Json::parse(state->normalized_json));
                result.owners.insert(owner);
            };
            const auto& analyses = text_analysis_cache_;
            for (const auto& [path, analysis] : analyses) {
                const auto owners = text_source_owners_.find(path);
                if (!analysis.complete || owners == text_source_owners_.end() ||
                    std::none_of(
                        owners->second.begin(), owners->second.end(), [&](const auto& owner) {
                            return result.owners.contains(owner) && !query_records.contains(owner);
                        }))
                    continue;
                for (const auto& query : analysis.focused_queries) {
                    if (query.kind == "definition")
                        add_query_definition(query.collection, query.id);
                }
            }
            const auto collect_explicit = [&](const auto& self, const Json& value) -> void {
                if (value.is_object()) {
                    if (value.contains("additionalDependencies"))
                        for (const auto& target :
                             value.at("additionalDependencies").at("targets").array_range())
                            if (member_string(target, "kind") == "record")
                                add_query_definition(member_string(target, "collection"),
                                                     member_string(target, "id"));
                    for (const auto& field : value.object_range())
                        if (field.key() != "additionalDependencies")
                            self(self, field.value());
                } else if (value.is_array()) {
                    for (const auto& child : value.array_range())
                        self(self, child);
                }
            };
            const auto admitted_owners = result.owners;
            for (const auto& owner : admitted_owners) {
                if (query_records.contains(owner) ||
                    !(owner.starts_with("rooms/") || owner.starts_with("interactables/") ||
                      owner.starts_with("layouts/") || owner.starts_with("archetypes/")))
                    continue;
                const auto normalized = normalized_record(owner, admission_error);
                if (!normalized)
                    return reject(admission_error);
                collect_explicit(collect_explicit, *normalized);
            }
        }

        std::set<std::string> paths{"project.yaml", "typography.yaml"};
        const auto manifest = source_->snapshot();
        if (!manifest.valid || manifest.normalized_json.empty())
            return reject("Focused Project manifest is invalid.");
        auto project = Json::parse(manifest.normalized_json);
        project.erase("schemaVersion");
        project.insert_or_assign("schema", "noveltea.authoring.project");
        if (!project.contains("prefetchHints"))
            project.insert_or_assign("prefetchHints", Json::object());
        // Whole-Project validation can stop at an unrelated malformed owner
        // before constructing its localization cache. Obtain the effective
        // catalog independently under the same observed source generation.
        std::optional<ValidationResult> focused_localization;
        if (!localization_cache_ || localization_cache_->effective_json.empty()) {
            ScopedVerifiedProjectSources observed(*source_authority_);
            focused_localization = validate_working_localization();
        }
        const auto& localization =
            focused_localization ? *focused_localization : *localization_cache_;
        if (localization.effective_json.empty())
            return reject("Focused Project localization is unavailable.");
        project.insert_or_assign("localization", Json::parse(localization.effective_json));
        const auto& model = project.at("localization");
        const auto& locales = model.at("locales");
        result.locale =
            locale.empty() ? member_string(model, "defaultLocale") : std::string(locale);
        const auto physical_locale = interactive_editor && result.locale == "__noveltea_pseudo__"
                                         ? member_string(model, "sourceLocale")
                                         : result.locale;
        if (!locales.contains(physical_locale))
            return reject("Unknown focused locale: " + result.locale);
        // The normalized localization catalog is admitted separately from
        // record contributions. Inline text may acquire translated markup,
        // and named Messages may have no literal markup in the Stage record.
        // Admit only the Materials and icons of the selected text occurrences and walk
        // their ordinary graph edges before resolving localized Assets.
        const auto add_text_resources = [&](std::string_view text) {
            visit_rich_text_references(text, [&](std::string_view tag, std::string_view id) {
                if (tag != "fx" && tag != "icon")
                    return;
                const auto family = tag == "fx" ? "materials" : "assets";
                const auto owner = std::string(family) + "/" + std::string(id);
                if (!graph.nodes.contains(record_key(family, id).to_string())) {
                    admission_error = (tag == "fx" ? "Missing focused text Material: "
                                                   : "Missing focused text icon Asset: ") +
                                      std::string(id);
                    return;
                }
                if (tag == "icon") {
                    const auto record = normalized_record(owner, admission_error);
                    if (!record)
                        return;
                    if (!record->contains("data") ||
                        member_string(record->at("data"), "kind") != "image") {
                        admission_error =
                            "Focused text icon requires an Image Asset: " + std::string(id);
                        return;
                    }
                }
                if (result.owners.insert(owner).second)
                    pending.push_back(owner);
            });
        };
        const auto add_pattern_resources = [&](const auto& self, const Json& pattern) -> void {
            if (member_string(pattern, "kind") == "text")
                add_text_resources(member_string(pattern, "text"));
            else if (pattern.is_object() && pattern.contains("cases") &&
                     pattern.at("cases").is_object())
                for (const auto& branch : pattern.at("cases").object_range())
                    self(self, branch.value());
        };
        const auto add_message_resources = [&](const std::string& message_id) {
            const auto& messages = model.at("messages");
            if (messages.contains(message_id)) {
                const auto& entry = messages.at(message_id);
                add_text_resources(member_string(entry, "source"));
                if (entry.contains("pattern"))
                    add_pattern_resources(add_pattern_resources, entry.at("pattern"));
            }
            // The detached document carries the full locale catalog. Keep
            // all translations of this occurrence, not unrelated Messages.
            for (const auto& translation : model.at("translations").object_range())
                if (translation.value().contains(message_id)) {
                    const auto& entry = translation.value().at(message_id);
                    add_text_resources(member_string(entry, "text"));
                    if (entry.contains("pattern"))
                        add_pattern_resources(add_pattern_resources, entry.at("pattern"));
                }
        };
        const auto scan = [&](const auto& self, const Json& value,
                              const std::string& path) -> void {
            if (value.is_object()) {
                if ((path.ends_with("/text/content") || path == dialogue_text_path) &&
                    member_string(value, "markup") == "active-text" && value.contains("source")) {
                    const auto& source = value.at("source");
                    const auto kind = member_string(source, "kind");
                    if (kind == "inline") {
                        const auto& tracked = model.at("structuredMessageIds");
                        add_message_resources(
                            tracked.contains(path)
                                ? tracked.at(path).as<std::string>()
                                : native_localization_structured_message_id(path));
                    } else if (kind == "localized") {
                        const auto key = member_string(source, "key");
                        for (const auto& message : model.at("messages").object_range())
                            if (member_string(message.value(), "kind") == "named" &&
                                member_string(message.value(), "key") == key)
                                add_message_resources(std::string(message.key()));
                    }
                    return;
                }
                for (const auto& field : value.object_range())
                    self(self, field.value(), path + "/" + escape_pointer(field.key()));
            } else if (value.is_array()) {
                std::size_t index = 0;
                for (const auto& child : value.array_range()) {
                    const auto child_id = path.ends_with("/data/stages") && child.is_object() &&
                                                  child.contains("inline")
                                              ? member_string(child.at("inline"), "id")
                                              : member_string(child, "id");
                    self(self, child,
                         path + "/" +
                             (child_id.empty() ? std::to_string(index)
                                               : "@" + escape_pointer(child_id)));
                    ++index;
                }
            }
        };
        const auto text_owners = result.owners;
        const auto first_new_owner = pending.size();
        admission_error.clear();
        for (const auto& owner : text_owners) {
            if (!owner.starts_with("stages/") && !owner.starts_with("compositions/") &&
                !(owner.starts_with("rooms/") && (subject == "room" || owner == inline_owner)))
                continue;
            const auto record = normalized_record(owner, admission_error);
            if (!record)
                return reject(admission_error);
            if (owner == inline_owner && inline_record) {
                // Use the source path rather than the detached catalogue ID.
                scan(scan, inline_record->at("data"), inline_message_path);
            } else
                scan(scan, *record, record_pointer(owner));
        }
        if (text_style)
            add_text_resources(sample_text);
        if (dialogue_record)
            scan(scan,
                 dialogue_record->at("data").at("blocks").at(0).at("segments").at(0).at("text"),
                 dialogue_text_path);
        if (!admission_error.empty())
            return reject(admission_error);
        for (auto i = first_new_owner; i < pending.size(); ++i)
            if (const auto found = outgoing.find(pending[i]); found != outgoing.end())
                for (const auto* edge : found->second)
                    if (!admit_edge(*edge))
                        return reject(admission_error);
        // Localization mappings are Project fields, not edges outgoing from
        // a base Asset record. Select the realization along the declared
        // parent chain, stopping on an explicit useSource, exactly as the
        // runtime asset resolver does. Do not follow a variant's own mapping
        // unless that variant is independently referenced by the Stage.
        const auto base_owners = result.owners;
        for (const auto& owner : base_owners) {
            if (!owner.starts_with("assets/"))
                continue;
            const auto base_id = owner.substr(7);
            const auto& mappings = model.at("assets");
            std::set<std::string> visited;
            auto current = physical_locale;
            while (!current.empty() && visited.insert(current).second) {
                if (mappings.contains(current) && mappings.at(current).contains(base_id)) {
                    const auto& target = mappings.at(current).at(base_id);
                    if (!target.contains("useSource")) {
                        const auto variant = member_string(target.at("asset").at("$ref"), "id");
                        const auto variant_owner = "assets/" + variant;
                        if (variant.empty() ||
                            !graph.nodes.contains(record_key("assets", variant).to_string()))
                            return reject("Missing focused localized Asset: " + variant);
                        result.localized_assets.emplace(base_id, variant);
                        result.owners.insert(variant_owner);
                    }
                    break;
                }
                if (current == member_string(model, "sourceLocale") || !locales.contains(current))
                    break;
                current = member_string(locales.at(current), "parentLocale");
            }
        }
        // Font Family declarations own their faces; the typography owner is
        // already traversed above. Locale stacks name families, not Assets.
        {
            const auto& definition = locales.at(physical_locale);
            if (definition.contains("fontStack") && definition.at("fontStack").is_array())
                for (const auto& font : definition.at("fontStack").array_range()) {
                    const auto family_id = font.as<std::string>();
                    if (family_id != "sys" &&
                        !graph.nodes.contains(
                            project_key("/typography/fontFamilies/" + escape_pointer(family_id))
                                .to_string()))
                        return reject("Missing focused locale Font Family: " + family_id);
                }
        }
        for (const auto& owner : identity_owners) {
            if (result.owners.contains(owner))
                continue;
            const auto state = pin_record(owner, admission_error);
            if (!state)
                return reject(admission_error);
            if (!state->valid || state->normalized_json.empty() ||
                !state->conflicting_paths.empty())
                return reject("Invalid focused target identity: " + owner);
            paths.insert("records/" + owner + ".yaml");
        }
        for (const auto& owner : result.owners) {
            const auto state = pin_record(owner, admission_error);
            if (!state)
                return reject(admission_error);
            if (!state->valid || state->normalized_json.empty() ||
                !state->conflicting_paths.empty())
                return reject("Invalid focused dependency: " + owner);
            if (owner == "traits" || owner == "typography") {
                project.insert_or_assign(owner, Json::parse(state->normalized_json));
                paths.insert(owner + ".yaml");
                continue;
            }
            const auto split = owner.find('/');
            const auto family = owner.substr(0, split);
            const auto record_id = owner.substr(split + 1);
            auto record = query_records.contains(owner) ? query_records.at(owner)
                                                        : Json::parse(state->normalized_json);
            if (owner == dialogue_owner)
                record = *dialogue_record;
            if (inline_record && owner == inline_owner) {
                paths.insert("records/" + owner + ".yaml");
                if (!project.contains("stages"))
                    project.insert_or_assign("stages", Json::object());
                project["stages"].insert_or_assign(inline_local, *inline_record);
                // The detached Stage catalogue is private. Preserve the
                // original structured Message identities in its local view.
                auto& tracked = project["localization"]["structuredMessageIds"];
                const auto alias = "/stages/" + escape_pointer(inline_local) + "/data";
                const auto bind_text = [&](const auto& self, const Json& value,
                                           const std::string& suffix) -> void {
                    if (value.is_object()) {
                        if (value.contains("markup") && value.contains("source") &&
                            member_string(value.at("source"), "kind") == "inline") {
                            const auto original = inline_message_path + suffix;
                            const auto stable =
                                tracked.contains(original)
                                    ? tracked.at(original).as<std::string>()
                                    : native_localization_structured_message_id(original);
                            tracked.insert_or_assign(alias + suffix, stable);
                            return;
                        }
                        for (const auto& field : value.object_range())
                            self(self, field.value(), suffix + "/" + escape_pointer(field.key()));
                    } else if (value.is_array()) {
                        std::size_t index = 0;
                        for (const auto& child : value.array_range()) {
                            const auto child_id = member_string(child, "id");
                            self(self, child,
                                 suffix + "/" +
                                     (child_id.empty() ? std::to_string(index)
                                                       : "@" + escape_pointer(child_id)));
                            ++index;
                        }
                    }
                };
                bind_text(bind_text, inline_record->at("data"), "");
                continue;
            }
            if (family == "layouts") {
                const auto prefix = "records/layouts/" + record_id + "/layout.";
                paths.insert(prefix + "yaml");
                for (const auto* channel : {"rml", "rcss", "lua"}) {
                    const auto path = prefix + channel;
                    if (const auto overlay = text_source_overlays_.find(path);
                        overlay != text_source_overlays_.end()) {
                        auto& selector = record["data"][channel];
                        if (selector.at("sourceMode") == "inline")
                            selector.insert_or_assign("sourceText", overlay->second);
                        paths.insert(path);
                    }
                }
            } else {
                paths.insert("records/" + owner + ".yaml");
            }
            if (!project.contains(family))
                project.insert_or_assign(family, Json::object());
            project[family].insert_or_assign(record_id, std::move(record));
        }
        // Detached Controllers can compute query IDs at runtime. Admit the
        // initial authored query world separately from the render closure:
        // no query-only entity contributes its scripts, Stages or assets.
        std::set<std::string> controller_query_paths;
        if (interactive_editor &&
            (subject == "stage" || subject == "composition" || subject == "room")) {
            const auto has_controller = [](const auto& self, const Json& value) -> bool {
                if (value.is_object()) {
                    if (value.contains("controller") && !value.at("controller").is_null())
                        return true;
                    for (const auto& field : value.object_range())
                        if (self(self, field.value()))
                            return true;
                } else if (value.is_array()) {
                    for (const auto& child : value.array_range())
                        if (self(self, child))
                            return true;
                }
                return false;
            };
            if ((project.contains("stages") &&
                 has_controller(has_controller, project.at("stages"))) ||
                (project.contains("compositions") &&
                 has_controller(has_controller, project.at("compositions"))) ||
                (project.contains("rooms") &&
                 has_controller(has_controller, project.at("rooms")))) {
                Json queries = Json::object();
                if (project.contains("interactableInstances"))
                    queries.insert_or_assign("interactableInstances",
                                             project.at("interactableInstances"));
                std::string query_error;
                if (const auto traits = normalized_record("traits", query_error)) {
                    queries.insert_or_assign("traits", *traits);
                    if (paths.insert("traits.yaml").second)
                        controller_query_paths.insert("traits.yaml");
                }
                const auto add_query = [&](const std::string& owner) {
                    const auto slash = owner.find('/');
                    if (slash == owner.npos || deleted_records_.contains(owner))
                        return;
                    const auto family = owner.substr(0, slash);
                    if (family != "rooms" && family != "characters" && family != "interactables" &&
                        family != "archetypes" && family != "variables" && family != "scenes" &&
                        family != "dialogues" && family != "verbs" && family != "interactions" &&
                        family != "maps")
                        return;
                    std::string ignored;
                    const auto record = normalized_record(owner, ignored);
                    if (!record)
                        return; // An invalid unrelated record is not query authority.
                    if (!queries.contains(family))
                        queries.insert_or_assign(family, Json::object());
                    const auto record_id = owner.substr(slash + 1);
                    queries[family].insert_or_assign(record_id, *record);
                    const auto path = "records/" + owner + ".yaml";
                    if (paths.insert(path).second)
                        controller_query_paths.insert(path);
                };
                for (const auto& [owner, _] : validation_records_)
                    add_query(owner);
                for (const auto& [owner, _] : records_)
                    if (!validation_records_.contains(owner))
                        add_query(owner);
                project.insert_or_assign("focusedControllerQueryProject", std::move(queries));
            }
        }
        // Physical dependencies are already attributed by the graph's source
        // ownership table. Include localization inputs and the shader include
        // inventory when Materials are admitted (the shader compiler owns
        // further include resolution).
        const bool uses_materials =
            std::any_of(result.owners.begin(), result.owners.end(),
                        [](const auto& owner) { return owner.starts_with("materials/"); });
        for (const auto& [path, _] : *physical)
            if (path.starts_with("i18n/") || (uses_materials && path.starts_with("shaders/")))
                paths.insert(path);
        std::set<std::string> required_paths;
        // External glTF buffers and images belong to the pinned Model snapshot,
        // even when they have no independent Asset record. Audio Assets that
        // declare a Speech Sidecar also pin `speech/<id>.json`.
        if (project.contains("assets"))
            for (const auto& asset : project.at("assets").object_range()) {
                const auto& data = asset.value().at("data");
                if (data.contains("speechSidecar"))
                    paths.insert("speech/" + std::string(asset.key()) + ".json");
                if (!data.contains("modelDependencies"))
                    continue;
                for (const auto& dependency : data.at("modelDependencies").array_range()) {
                    const auto path = dependency.as<std::string>();
                    paths.insert(path);
                    required_paths.insert(path);
                }
            }
        // materialize_body refreshes only the serialized index, not the graph
        // generation. Its source ownership table includes file-backed Assets.
        semantic_graph_->materialize_body();
        for (const auto& entry : graph.body.at("sourceOwners").object_range()) {
            if (std::string_view(entry.key()).starts_with("inline/"))
                continue;
            for (const auto& owner_path : entry.value().array_range())
                for (const auto& owner : result.owners)
                    if (!query_records.contains(owner) &&
                        owner_path.as<std::string>() == record_pointer(owner)) {
                        paths.insert(entry.key());
                        if (owner.starts_with("assets/") || owner.starts_with("scripts/"))
                            required_paths.insert(entry.key());
                    }
        }
        for (const auto& [path, owners] : text_source_owners_)
            for (const auto& owner : owners)
                if (result.owners.contains(owner) && !query_records.contains(owner) &&
                    !path.starts_with("inline/"))
                    paths.insert(path);
        for (const auto& incomplete : proof.incomplete_owners) {
            if (incomplete == "project" ||
                (result.owners.contains(incomplete) && !query_records.contains(incomplete)) ||
                identity_owners.contains(incomplete) ||
                (paths.contains(incomplete) && !controller_query_paths.contains(incomplete)))
                return reject("Incomplete focused dependency: " + incomplete);
            if (const auto found = text_source_owners_.find(incomplete);
                found != text_source_owners_.end())
                for (const auto& owner : found->second)
                    if (result.owners.contains(owner) && !query_records.contains(owner))
                        return reject("Incomplete focused text source: " + incomplete);
        }
        const auto in_scope = [&](const Diagnostic& diagnostic) {
            if (dialogue_speech &&
                (within(diagnostic.path, record_pointer(dialogue_owner)) ||
                 diagnostic.source_path == "records/" + dialogue_owner + ".yaml"))
                return within(diagnostic.path, dialogue_text_path);
            for (const auto& [owner, _] : query_records) {
                const auto prefix = record_pointer(owner);
                if (within(diagnostic.path, prefix))
                    return focused_query_diagnostic(
                        std::string_view(diagnostic.path).substr(prefix.size()));
            }
            if ((paths.contains(diagnostic.source_path) &&
                 !controller_query_paths.contains(diagnostic.source_path)) ||
                (paths.contains(diagnostic.path) &&
                 !controller_query_paths.contains(diagnostic.path)) ||
                within(diagnostic.path, "/typography") ||
                within(diagnostic.path, "/settings/display") ||
                within(diagnostic.path, "/settings/accessibility"))
                return true;
            for (const auto& owner : result.owners)
                if (within(diagnostic.path, record_pointer(owner)))
                    return true;
            return false;
        };
        if (validation_snapshot_)
            for (const auto& diagnostic : validation_snapshot_->diagnostics)
                if (in_scope(diagnostic))
                    result.diagnostics.push_back(diagnostic);
        if (focused_localization)
            for (const auto& diagnostic : focused_localization->diagnostics)
                if (in_scope(diagnostic))
                    result.diagnostics.push_back(diagnostic);
        for (const auto& [encoded, _] : graph.diagnostic_counts) {
            const auto issue = Json::parse(encoded);
            Diagnostic diagnostic{.path = member_string(issue, "path"),
                                  .code = member_string(issue, "code"),
                                  .message = member_string(issue, "message"),
                                  .severity = member_string(issue, "severity")};
            if (in_scope(diagnostic))
                result.diagnostics.push_back(std::move(diagnostic));
        }
        if (std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                        [](const auto& d) { return d.severity == "error"; }))
            return reject("Focused Project closure has validation errors.");

        for (const auto& path : paths) {
            if (const auto overlay = text_source_overlays_.find(path);
                overlay != text_source_overlays_.end())
                result.text_overlays.emplace(*overlay);
            if (const auto overlay = shader_overlays_.find(path); overlay != shader_overlays_.end())
                result.shader_overlays.emplace(*overlay);
            const auto found = physical->find(path);
            const auto& graph_revisions = graph.body.at("sourceRevisions");
            const auto revision = found != physical->end() ? found->second
                                  : graph_revisions.contains(path)
                                      ? graph_revisions.at(path).as<std::string>()
                                      : std::string("absent");
            if (revision == "absent") {
                // A new unsaved record or companion may have no saved bytes.
                // Missing file-backed Assets and Scripts are never optional.
                if (required_paths.contains(path) && !result.text_overlays.contains(path))
                    return reject("Missing focused physical dependency: " + path);
                if (std::filesystem::exists(root_ / path) ||
                    std::filesystem::is_symlink(root_ / path))
                    return reject("Unproven focused physical source: " + path);
                result.source_revisions.emplace(path, "absent");
                continue;
            }
            if (revision.starts_with("physical:")) {
                const auto file = root_ / path;
                std::error_code size_error;
                const auto size = std::filesystem::file_size(file, size_error);
                if (size_error)
                    return reject("Cannot inspect focused physical source: " + path);
                if (size > 128U * 1024U * 1024U)
                    return reject("Focused source exceeds resource limit: " + path);
                result.source_revisions.emplace(
                    path, exact_source_revision(read_contained_source(root_, path)));
            } else {
                result.source_revisions.emplace(path, revision);
            }
        }
        const auto observed = observe_sources();
        if (observed.full_rescan || (!observed.authoritative && !observed.scoped_authority) ||
            !observed.delta_revisions.empty() || working_revision_ != expected_revision ||
            source_authority_->scoped_revisions() != physical ||
            semantic_graph_proof(expected_revision).generation != proof.generation)
            return reject("Focused Project source revision changed during preparation.");
        result.project_json = project.to_string();
        result.accepted = true;
    } catch (const std::exception& error) {
        result.error = error.what();
        result.project_json.clear();
    }
    return result;
}

bool ProjectSession::advance_semantic_graph_records(const std::set<std::string>& affected,
                                                    bool external)
{
    auto& resident = *semantic_graph_;
    const auto* verified = external ? source_authority_->verified_revisions_view()
                                    : source_authority_->scoped_revisions_view();
    if (!verified)
        return false;
    std::map<std::string, RecordGraphContribution> replacements;
    auto paths = graph_pending_text_paths_;
    for (const auto& owner : affected) {
        const auto family = owner.substr(0, owner.find('/'));
        if (!collection_known(family))
            return false;
        auto state = record_snapshot(owner);
        if (external && !state && !deleted_records_.contains(owner))
            if (const auto disk = validation_records_.find(owner);
                disk != validation_records_.end())
                state = disk->second->snapshot();
        const auto old = resident.records.find(owner);
        RecordGraphContribution next{.present = false};
        if (state) {
            next = record_contribution(owner, *state);
            if (const auto inputs = graph_text_owner_inputs_.find(owner);
                inputs != graph_text_owner_inputs_.end())
                next.text_inputs = inputs->second;
            if (!next.record.is_object())
                return false;
        }
        if (old != resident.records.end()) {
            if (!old->second.record.is_object())
                return false;
        }
        const RecordGraphContribution absent{.present = false};
        if (resident.has_localized_icon_candidates) {
            const auto bindings = [&](const RecordGraphContribution& contribution) {
                return contribution.present && contribution.record.is_object()
                           ? native_active_text_bindings(contribution.record.to_string(),
                                                         "/" + owner)
                           : NativeActiveTextBindings{};
            };
            if (bindings(old == resident.records.end() ? absent : old->second) != bindings(next))
                return false;
        }
        const auto old_targets =
            source_target_paths(owner, old == resident.records.end() ? absent : old->second);
        const auto new_targets = source_target_paths(owner, next);
        std::set_symmetric_difference(old_targets.begin(), old_targets.end(), new_targets.begin(),
                                      new_targets.end(), std::inserter(paths, paths.end()));
        if (old == resident.records.end() && !next.present)
            continue;
        replacements.emplace(owner, std::move(next));
    }
    std::map<std::string, std::optional<std::string>> source_updates;
    if (external) {
        // Compare the authoritative revision map, including absent entries
        // which the observer's public delta intentionally omits.
        for (const auto& [path, revision] : *verified) {
            if (!resident.body.at("sourceRevisions").contains(path) ||
                resident.body.at("sourceRevisions").at(path) != revision)
                source_updates[path] = revision;
        }
        for (const auto& item : resident.body.at("sourceRevisions").object_range())
            if (!verified->contains(std::string(item.key())) &&
                !resident.supplemental_sources.contains(std::string(item.key())))
                source_updates[std::string(item.key())] = std::nullopt;
        for (const auto& [path, _] : graph_pending_source_revisions_)
            if (path.ends_with(".lua") || path.ends_with(".rml") || path.ends_with(".rcss"))
                paths.insert(path);
    }
    // Validation normally retains the analyzer cache. Membership changes
    // additionally prune deleted inline/companion entries and admit new ones.
    const auto& analyses = paths.empty() ? text_analysis_cache_ : source_analyses();
    auto supplemental = resident.supplemental_sources;
    if (!paths.empty()) {
        const auto staged = staged_layout_text_sources();
        for (const auto& path : paths) {
            const auto analysis = analyses.find(path);
            const auto observed = verified->find(path);
            const bool extra = observed == verified->end();
            const bool physical = !extra && observed->second.starts_with("physical:");
            const bool working = inline_text_sources_.contains(path) ||
                                 text_source_overlays_.contains(path) || staged.contains(path);
            if (analysis == analyses.end() || working) {
                if (supplemental.erase(path) && extra)
                    source_updates[path] = std::nullopt;
                continue;
            }
            const auto& revision = analysis->second.source_revision;
            if (physical || extra) {
                if (exact_source_revision(read_contained_source(root_, path)) != revision)
                    return false;
                supplemental.insert_or_assign(path, revision);
                if (extra)
                    source_updates[path] = revision;
            } else {
                if (observed->second != revision)
                    return false;
                supplemental.erase(path);
            }
        }
    }
    if (!source_authority_->fence(false) ||
        !resident.replace_records(replacements, analyses, text_source_owners_, paths,
                                  source_updates))
        return false;
    resident.supplemental_sources = std::move(supplemental);
    resident.source_generation = source_authority_->revision_generation();
    graph_pending_text_paths_.clear();
    graph_pending_source_revisions_.clear();
    graph_pending_asset_owners_.clear();
    resident.stamp(working_revision_);
    return true;
}

bool ProjectSession::advance_semantic_graph_external(const std::set<std::string>& reconciled)
{
    if (!semantic_graph_ || !semantic_graph_->valid)
        return false;
    auto& resident = *semantic_graph_;
    if (resident.watch_epoch != source_authority_->watch_epoch() ||
        resident.source_generation == source_authority_->revision_generation() ||
        (reconciled.empty() ? resident.revision != working_revision_
                            : resident.revision + 1 != working_revision_) ||
        graph_pending_source_revisions_.empty())
        return false;
    const auto generation = source_authority_->revision_generation();
    const auto revision = working_revision_;
    validate_project();
    const auto* verified = source_authority_->verified_revisions_view();
    if (!verified || resident.watch_epoch != source_authority_->watch_epoch() ||
        generation != source_authority_->revision_generation() || revision != working_revision_)
        return false;
    const auto current_baseline = [&](const RoomSession& session) {
        const auto path = session.source_path().lexically_relative(root_).generic_string();
        const auto observed = verified->find(path);
        return session.snapshot().disk_source_revision ==
               (observed == verified->end() ? "absent" : observed->second);
    };
    if (!current_baseline(*source_))
        throw std::runtime_error("Native graph manifest requires source reconciliation.");
    for (const auto& [_, session] : records_)
        if (!current_baseline(*session))
            throw std::runtime_error("Native graph owner requires source reconciliation.");
    for (const auto& [_, session] : deleted_records_)
        if (!current_baseline(*session))
            throw std::runtime_error("Native graph deleted owner requires source reconciliation.");
    std::set<std::string> affected = reconciled;
    affected.insert(graph_pending_asset_owners_.begin(), graph_pending_asset_owners_.end());
    for (const auto& [path, _] : graph_pending_source_revisions_) {
        if (path == "project.yaml" || path == "traits.yaml" || path == "editor.yaml" ||
            path == "typography.yaml") {
            affected.insert(path.substr(0, path.size() - sizeof(".yaml") + 1));
            continue;
        }
        if (path.starts_with("i18n/")) {
            affected.insert(path);
            continue;
        }
        if (!path.starts_with("records/") || !path.ends_with(".yaml"))
            continue;
        auto owner = path.substr(sizeof("records/") - 1);
        if (owner.starts_with("layouts/")) {
            if (!owner.ends_with("/layout.yaml"))
                return false;
            owner.resize(owner.size() - sizeof("/layout.yaml") + 1);
        } else {
            owner.resize(owner.size() - sizeof(".yaml") + 1);
        }
        const auto split = owner.find('/');
        if (split == std::string::npos || !collection_known(owner.substr(0, split)) ||
            owner.find('/', split + 1) != std::string::npos)
            return false;
        affected.insert(std::move(owner));
    }
    try {
        const auto advanced = advance_semantic_graph_owners(affected, true);
        if (!advanced)
            resident.valid = false;
        return advanced;
    } catch (...) {
        resident.valid = false;
        throw;
    }
}

bool ProjectSession::advance_semantic_graph_owners(const std::set<std::string>& affected,
                                                   bool external)
{
    auto& resident = *semantic_graph_;
    // Optional root membership and its complete dependency contribution are
    // rebuilt together. Typography edits are infrequent configuration edits.
    if (affected.contains("typography"))
        return false;
    std::set<std::string> structural, fixed;
    for (const auto& owner : affected) {
        if (owner == "project" || owner == "traits" || owner == "editor" ||
            owner.starts_with("i18n/"))
            fixed.insert(owner);
        else if (!owner.starts_with("speech/")) // Sidecars add no graph nodes.
            structural.insert(owner);
    }
    if (fixed.empty())
        return advance_semantic_graph_records(structural, external);
    if (!source_authority_->fence(false))
        return false;
    const auto* verified = external ? source_authority_->verified_revisions_view()
                                    : source_authority_->scoped_revisions_view();
    if (!verified)
        return false;
    const auto state_for = [&](const std::string& owner) -> std::optional<RoomSessionSnapshot> {
        auto state = record_snapshot(owner);
        if (!state && external && !deleted_records_.contains(owner))
            if (const auto disk = validation_records_.find(owner);
                disk != validation_records_.end())
                state = disk->second->snapshot();
        // Localization source fragments are not ordinary record owners in
        // every validation mode. Admit their verified bytes directly.
        if (!state && external && owner.starts_with("i18n/") && !deleted_records_.contains(owner)) {
            const auto proof = verified->find(owner);
            if (proof != verified->end() && proof->second != "absent") {
                const auto* admitted = source_authority_->verified_source(owner);
                if (!admitted || admitted->revision != proof->second || !admitted->yaml)
                    throw std::runtime_error("Native graph localization lost proof: " + owner);
                RoomSessionSnapshot snapshot;
                snapshot.valid = admitted->yaml->accepted;
                snapshot.source_json = admitted->yaml->source_json;
                snapshot.disk_source_revision = proof->second;
                state = std::move(snapshot);
            }
        }
        return state;
    };
    resident.begin_batch();
    const auto fail = [&] {
        resident.abandon_batch();
        return false;
    };
    try {
        // Establish locale membership first. Catalog and translation changes
        // then see the final configured set, without projecting intermediate
        // named-message or cursor bindings.
        if (fixed.contains("i18n/project.yaml")) {
            const auto state = state_for("i18n/project.yaml");
            if (!state)
                return fail();
            const auto config = Json::parse(state->source_json);
            const auto next_source = member_string(config, "sourceLocale");
            auto translations = resident.translation_ids;
            if (config.contains("locales") && config.at("locales").is_object())
                for (const auto& locale : config.at("locales").object_range()) {
                    if (locale.key() == next_source || translations.contains(locale.key()))
                        continue;
                    const auto path = "i18n/locales/" + locale.key() + ".yaml";
                    if (deleted_records_.contains(path))
                        continue;
                    std::optional<Json> fragment;
                    if (const auto working = state_for(path)) {
                        if (!working->valid)
                            return fail();
                        fragment = Json::parse(working->source_json);
                    } else if (const auto proof = verified->find(path);
                               proof != verified->end() && proof->second != "absent") {
                        const auto* admitted = source_authority_->verified_source(path);
                        if (!admitted || admitted->revision != proof->second || !admitted->yaml ||
                            !admitted->yaml->accepted)
                            return fail();
                        fragment = Json::parse(admitted->yaml->source_json);
                    }
                    if (fragment && fragment->is_object())
                        for (const auto& entry : fragment->object_range())
                            translations[locale.key()].insert(entry.key());
                }
            std::erase_if(translations, [&](const auto& entry) {
                return entry.first == next_source || !config.contains("locales") ||
                       !config.at("locales").contains(entry.first);
            });
            if (!resident.replace_localization_config(*state, std::move(translations),
                                                      text_analysis_cache_))
                return fail();
            fixed.erase("i18n/project.yaml");
        }
        for (const auto& owner : fixed) {
            if (owner == "project") {
                if (!resident.replace_manifest(source_->snapshot(), text_analysis_cache_))
                    return fail();
            } else if (owner == "traits") {
                if (!resident.replace_traits(state_for(owner)))
                    return fail();
            } else if (owner == "i18n/messages.yaml" || owner.starts_with("i18n/locales/")) {
                if (owner.starts_with("i18n/locales/") && owner.ends_with(".yaml")) {
                    const auto locale = owner.substr(sizeof("i18n/locales/") - 1,
                                                     owner.size() - (sizeof("i18n/locales/") - 1) -
                                                         sizeof(".yaml") + 1);
                    if (!resident.locales.contains(locale) || locale == resident.source_locale)
                        continue;
                }
                if (!resident.replace_localization(owner, state_for(owner), text_analysis_cache_))
                    return fail();
            } else if (owner != "editor" && owner != "i18n/usage-notes.yaml" &&
                       owner != "i18n/tracking.yaml" && owner != "i18n/orphans.yaml" &&
                       !owner.starts_with("i18n/assets/")) {
                return fail();
            }
        }
        if (!advance_semantic_graph_records(structural, external))
            return fail();
        resident.finish_batch();
        return true;
    } catch (...) {
        resident.abandon_batch();
        throw;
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
    if (!advance_semantic_graph_owners(affected, false))
        resident.valid = false;
}

void ProjectSession::advance_semantic_graph_after_text(const std::string& path)
{
    if (!semantic_graph_ || !semantic_graph_->valid)
        return;
    auto& resident = *semantic_graph_;
    try {
        if (resident.revision + 1 != working_revision_ ||
            resident.source_generation != source_authority_->revision_generation() ||
            resident.watch_epoch != source_authority_->watch_epoch() ||
            !source_authority_->fence(false)) {
            resident.valid = false;
            return;
        }
        const auto* revisions = source_authority_->scoped_revisions_view();
        const auto analysis = text_analysis_cache_.find(path);
        const auto owners = text_source_owners_.find(path);
        const auto previous = resident.text_contributions.find(path);
        const std::set<std::string> empty;
        const auto& current_owners = owners == text_source_owners_.end() ? empty : owners->second;
        if (!revisions || !revisions->contains(path) || analysis == text_analysis_cache_.end() ||
            previous == resident.text_contributions.end() ||
            previous->second.owners != current_owners) {
            graph_pending_text_paths_.insert(path);
            if (!advance_semantic_graph_records({}, false))
                resident.valid = false;
            return;
        }
        const bool physical = revisions->at(path).starts_with("physical:");
        if (!text_source_overlays_.contains(path)) {
            const auto actual = physical ? exact_source_revision(read_contained_source(root_, path))
                                         : revisions->at(path);
            if (actual != analysis->second.source_revision) {
                resident.valid = false;
                return;
            }
        }
        if (!source_authority_->fence(false) || !resident.replace_text(path, analysis->second)) {
            resident.valid = false;
            return;
        }
        if (physical && !text_source_overlays_.contains(path))
            resident.supplemental_sources.insert_or_assign(path, analysis->second.source_revision);
        else
            resident.supplemental_sources.erase(path);
        resident.stamp(working_revision_);
    } catch (const std::exception&) {
        // An optional graph optimization must not reject a committed edit.
        resident.valid = false;
    }
}

void ProjectSession::rebuild_semantic_graph(std::uint64_t expected_revision)
{
    count_validation_work<WorkCounter::GraphFullAssemblies>();
    if (expected_revision != working_revision_)
        throw std::runtime_error("Stale native semantic graph working revision.");
    // The observer is authoritative for external mutations, independently of
    // whether the editor has yet received a worker watch notification.
    const auto first = observe_sources();
    if (first.full_rescan || (!first.authoritative && !first.scoped_authority) ||
        !first.delta_revisions.empty())
        throw std::runtime_error("Native semantic graph source generation changed.");
    if (!validation_snapshot_ && !validation_pending_uncertain_ &&
        validation_pending_source_revisions_.empty() && try_hydrate_working_from_clean_cache()) {
        // Cold read-only hydration from the clean-validation ledger avoids
        // re-validating every record in the Project without taking a writer lock.
    } else {
        validate_project();
    }
    if (expected_revision != working_revision_)
        throw std::runtime_error("Native semantic graph working revision advanced.");
    auto verified = source_authority_->scoped_revisions();
    if (!verified || source_authority_->uncertain())
        throw std::runtime_error("Native semantic graph has no complete source proof.");
    // The saved-source observer can be newer than an opened editor owner.
    // Do not combine that owner's previous working value with a newer disk
    // proof. The normal reconciliation command must settle it first.
    const auto require_current_baseline = [&](const RoomSession& session) {
        const auto path = session.source_path().lexically_relative(root_).generic_string();
        const auto observed = verified->find(path);
        const auto revision = observed == verified->end() ? "absent" : observed->second;
        if (session.snapshot().disk_source_revision != revision)
            throw std::runtime_error("Native graph owner requires source reconciliation: " + path);
    };
    require_current_baseline(*source_);
    for (const auto& [_, session] : records_)
        require_current_baseline(*session);
    for (const auto& [_, session] : deleted_records_)
        require_current_baseline(*session);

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
    std::map<std::string, std::string> message_labels;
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
                message_labels[id] = key;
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
    const auto add_icons = [&](const Builder& icons) {
        for (const auto& node : icons.nodes.array_range())
            graph.node(node.at("key"), member_string(node, "owningPath"),
                       member_string(node, "label"));
        for (const auto& edge : icons.edges.array_range())
            graph.edge(edge.at("source"), edge.at("target"), member_string(edge, "sourcePath"),
                       member_string(edge, "targetPath"), "active-text-icon");
    };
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
    bool has_localized_icon_candidates = false;
    for (const auto& [path, fragment] : semantic_graph_->localization_fragments)
        if (fragment.value && path != "i18n/project.yaml" &&
            fragment.value->to_string().find("[icon=") != std::string::npos)
            has_localized_icon_candidates = true;
    if (has_localized_icon_candidates) {
        NativeActiveTextBindings bindings;
        for (const auto& [owner, record] : records)
            bindings.merge(native_active_text_bindings(record.to_string(), "/" + owner));
        const auto manifest = source_->snapshot();
        if (!manifest.normalized_json.empty())
            bindings.merge(native_active_text_bindings(manifest.normalized_json, ""));
        if (const auto messages = localization_source("i18n/messages.yaml")) {
            const auto active_ids = native_active_text_message_ids(bindings, messages->to_string());
            add_icons(localization_icon_contribution(*messages, true, source_locale, message_labels,
                                                     active_ids));
            for (const auto& locale : locales)
                if (locale != source_locale)
                    if (const auto translations =
                            localization_source("i18n/locales/" + locale + ".yaml", false))
                        add_icons(localization_icon_contribution(*translations, false, locale,
                                                                 message_labels, active_ids));
        }
    }
    // Schema-admitted Trait definitions and fixed Project fields are distinct
    // graph identities; they are not synthesized from lexical source matches.
    const auto trait_state = [&]() -> std::optional<RoomSessionSnapshot> {
        if (const auto traits = records_.find("traits"); traits != records_.end())
            return traits->second->snapshot();
        if (const auto disk = disk_records.find("traits"); disk != disk_records.end())
            return disk->second;
        return std::nullopt;
    }();
    auto traits_graph = trait_contribution(trait_state);
    if (!traits_graph.valid)
        incomplete.push_back("traits");
    for (const auto& node : traits_graph.graph.nodes.array_range())
        if (graph.node_keys.insert(node.at("keyText").as<std::string>()).second)
            graph.nodes.push_back(node);
    for (const auto& edge : traits_graph.graph.edges.array_range())
        if (graph.edge_ids.insert(edge.at("id").as<std::string>()).second)
            graph.edges.push_back(edge);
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
    auto manifest_graph = manifest_contribution(source_->snapshot());
    if (!manifest_graph.valid)
        incomplete.push_back("project");
    for (const auto& node : manifest_graph.graph.nodes.array_range())
        if (graph.node_keys.insert(node.at("keyText").as<std::string>()).second)
            graph.nodes.push_back(node);
    for (const auto& edge : manifest_graph.graph.edges.array_range())
        if (graph.edge_ids.insert(edge.at("id").as<std::string>()).second)
            graph.edges.push_back(edge);
    const auto typography_state = [&]() -> std::optional<RoomSessionSnapshot> {
        if (deleted_records_.contains("typography"))
            return std::nullopt;
        if (const auto working = records_.find("typography"); working != records_.end())
            return working->second->snapshot();
        if (const auto disk = disk_records.find("typography"); disk != disk_records.end())
            return disk->second;
        return std::nullopt;
    }();
    const auto system_font_path = std::string("/typography/fontFamilies/sys");
    graph.node(project_key(system_font_path), system_font_path, "System font");
    if (typography_state) {
        if (!typography_state->valid || typography_state->normalized_json.empty()) {
            incomplete.push_back("typography");
        } else {
            const auto typography = Json::parse(typography_state->normalized_json);
            const auto root = project_key("/typography");
            graph.node(root, "/typography", "Typography");
            const auto family_path = [](const std::string& id) {
                return "/typography/fontFamilies/" + escape_pointer(id);
            };
            const auto style_path = [](const std::string& id) {
                return "/typography/styles/" + escape_pointer(id);
            };
            for (const auto& family : typography.at("fontFamilies").object_range()) {
                const auto path = family_path(std::string(family.key()));
                graph.node(project_key(path), path, std::string(family.key()));
                graph.edge(root, project_key(path), path, path, "typography-family");
                walk(family.value(), path, project_key(path), graph);
            }
            for (const auto& style : typography.at("styles").object_range()) {
                const auto path = style_path(std::string(style.key()));
                graph.node(project_key(path), path, std::string(style.key()));
                graph.edge(root, project_key(path), path, path, "typography-style");
                walk(style.value(), path, project_key(path), graph);
                const auto family_edge = [&](const Json& fields, const std::string& source) {
                    const auto family = member_string(fields, "fontFamily");
                    if (!family.empty()) {
                        const auto target = family_path(family);
                        graph.edge(project_key(path), project_key(target), source + "/fontFamily",
                                   target, "explicit-ref");
                    }
                };
                family_edge(style.value(), path);
                const auto parent = member_string(style.value(), "extends");
                if (!parent.empty()) {
                    const auto target = style_path(parent);
                    graph.edge(project_key(path), project_key(target), path + "/extends", target,
                               "explicit-ref");
                }
                if (style.value().contains("localeOverrides"))
                    for (const auto& locale : style.value().at("localeOverrides").object_range())
                        family_edge(locale.value(),
                                    path + "/localeOverrides/" + escape_pointer(locale.key()));
            }
            const auto default_family = member_string(typography, "defaultFontFamily");
            if (!default_family.empty()) {
                const auto target = family_path(default_family);
                graph.edge(root, project_key(target), "/typography/defaultFontFamily", target,
                           "explicit-ref");
            }
            const auto default_style = member_string(typography, "defaultStyle");
            if (!default_style.empty()) {
                const auto target = style_path(default_style);
                graph.edge(root, project_key(target), "/typography/defaultStyle", target,
                           "explicit-ref");
            }
            std::size_t index = 0;
            for (const auto& fallback : typography.at("fallbackFontStack").array_range()) {
                const auto target = family_path(fallback.as<std::string>());
                graph.edge(root, project_key(target),
                           "/typography/fallbackFontStack/" + std::to_string(index++), target,
                           "explicit-ref");
            }
        }
    }
    if (const auto config = localization_source("i18n/project.yaml"))
        add_locale_typography(graph, *config);
    Json occurrences = Json::array();
    std::map<std::string, std::string> supplemental_sources;
    const auto& named_cursors = manifest_graph.named_cursors;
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
    semantic_graph_->nontext_edges = graph.edge_ids;
    std::set<std::string> admitted_text;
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
        const std::set<std::string> empty;
        const auto& owners = owner_it == text_source_owners_.end() ? empty : owner_it->second;
        admitted_text.insert(path);
        const TextGraphEnvironment context{graph,       named_cursors, source_targets,
                                           message_ids, locales,       source_locale};
        auto& cached = semantic_graph_->text_contributions[path];
        if (cached.revision != analysis.source_revision || cached.owners != owners ||
            cached.bindings != text_graph_bindings(cached, context))
            cached = project_text_graph(path, analysis, owners, context);
        for (const auto& edge : cached.graph.edges.array_range())
            if (graph.edge_ids.insert(edge.at("id").as<std::string>()).second)
                graph.edges.push_back(edge);
        for (const auto& diagnostic : cached.graph.diagnostics.array_range())
            graph.diagnostics.push_back(diagnostic);
        for (const auto& occurrence : cached.occurrences.array_range())
            occurrences.push_back(occurrence);
    }
    std::erase_if(semantic_graph_->text_contributions,
                  [&](const auto& entry) { return !admitted_text.contains(entry.first); });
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
    sort_json_array(occurrences, occurrence_order);
    auto& resident = *semantic_graph_;
    resident.text_environment.node_keys = std::move(graph.node_keys);
    resident.text_environment.identities = std::move(graph.identities);
    resident.named_cursors = named_cursors;
    resident.manifest_graph = std::move(manifest_graph);
    resident.trait_graph = std::move(traits_graph);
    resident.source_targets = std::move(source_targets);
    resident.message_ids = std::move(message_ids);
    resident.message_labels = std::move(message_labels);
    resident.has_localized_icon_candidates = has_localized_icon_candidates;
    resident.translation_ids = std::move(actual_translations);
    resident.locales = std::move(locales);
    resident.source_locale = std::move(source_locale);
    response["incompleteOwners"] = std::move(incomplete);
    response["nodes"] = std::move(graph.nodes);
    response["edges"] = std::move(graph.edges);
    response["diagnostics"] = std::move(graph.diagnostics);
    response["occurrences"] = std::move(occurrences);
    canonicalize_source_maps(response);
    resident.rebuilt_body = std::move(response);
}
} // namespace noveltea::authoring
